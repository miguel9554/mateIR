#!/usr/bin/env python3
"""Generate testbench files (uut_if.sv, tb.sv, uut_recorder.sv) from RTL + domains.yaml."""

import re
import sys
from dataclasses import dataclass
from pathlib import Path

import pyslang
import yaml


@dataclass
class Parameter:
    name: str
    default: str
    type_str: str = ""       # e.g. "rv32m_e", "int unsigned", "" for implicit
    unpacked_dims: str = ""  # unpacked dimensions on the declarator, e.g. "[PMP_MAX_REGIONS]"


@dataclass
class Port:
    name: str
    direction: str  # "input" or "output"
    is_signed: bool
    param_dims: str  # e.g. "[WL-1:0]" or "" for scalar
    resolved_dims: str  # e.g. "[16-1:0]" with params substituted
    named_struct_type: str  # preserved named type text for struct ports
    struct_leaves: list[tuple[str, str]]  # [("field.sub", "logic [N:0]"), ...]
    unpacked_dims: str = ""  # unpacked dimensions on the declarator, e.g. "[IC_NUM_WAYS]"
    # Packed dims written after a struct type name (`rsp_t [1:0] x`); other
    # named types fold them into param_dims.
    struct_packed_dims: str = ""
    resolved_unpacked_dims: str = ""  # unpacked dims with params substituted
    resolved_struct_packed_dims: str = ""  # struct_packed_dims with params substituted
    interface_type: str = ""  # interface type for interface ports, e.g. "my_if"
    interface_modport: str = ""  # optional modport on interface ports, e.g. "master"
    # True for pseudo-ports representing interface-port members ("bus.data"),
    # used for domains validation and stimulus recording only. They are never
    # declared as uut_if signals or connected as real ports.
    iface_member: bool = False


@dataclass
class ModuleInfo:
    name: str
    parameters: list[Parameter]
    ports: list[Port]
    imports: list[str]  # e.g. ["import ibex_pkg::*;"]


def parse_module(filepath: Path) -> ModuleInfo:
    tree = pyslang.SyntaxTree.fromFile(str(filepath))
    root = tree.root
    module = None
    stem_name = filepath.stem
    for member in root.members:
        if 'ModuleDeclaration' not in str(member.kind):
            continue
        if not hasattr(member, 'header'):
            continue
        header = member.header
        if header.name.valueText == stem_name:
            module = member
            break
        if module is None:
            module = member
    if module is None:
        raise ValueError(f"No module declaration found in {filepath}")

    header = module.header
    mod_name = header.name.valueText

    # Parse package imports from the module header (e.g. "import ibex_pkg::*;")
    imports: list[str] = []
    try:
        for imp in header.imports:
            imp_text = str(imp).strip()
            if imp_text:
                imports.append(imp_text)
    except (AttributeError, TypeError):
        pass

    # Parse parameters
    params = []
    if header.parameters is not None:
        for decl in header.parameters.declarations:
            if not hasattr(decl, 'declarators'):
                continue  # skip comma tokens
            # Header localparams are not overridable and must not appear in
            # the instantiation's parameter list.
            try:
                if decl.keyword.valueText == 'localparam':
                    continue
            except AttributeError:
                pass
            type_str = ""
            try:
                if 'Implicit' not in str(decl.type.kind):
                    type_str = str(decl.type).strip()
            except AttributeError:
                pass
            for d in decl.declarators:
                unpacked_dims = ""
                try:
                    parts = [str(dim).strip() for dim in d.dimensions]
                    unpacked_dims = ' '.join(parts)
                except (AttributeError, TypeError):
                    pass
                params.append(Parameter(
                    name=d.name.valueText,
                    default=str(d.initializer.expr).strip(),
                    type_str=type_str,
                    unpacked_dims=unpacked_dims,
                ))

    # Build param substitution map (sorted by descending name length for correct replacement)
    param_map = {p.name: p.default for p in params}
    sorted_param_names = sorted(param_map.keys(), key=len, reverse=True)

    def resolve_dims(dims_str: str) -> str:
        result = dims_str
        for name in sorted_param_names:
            result = re.sub(rf'\b{name}\b', param_map[name], result)
        return result

    # Collect typedef definitions from all *_pkg.sv files in the same RTL directory
    # so that enum-typed ports (NamedType) can be resolved to their base dimensions.
    typedef_map: dict[str, tuple[str, bool, str]] = {}  # name -> (kind, is_signed, dims_str)
    struct_leaves_map: dict[str, list[tuple[str, str]]] = {}

    def _extract_base_dims(type_node) -> tuple[bool, str]:
        """Return (is_signed, dims_str) for a DataTypeSyntax, recursing into EnumType."""
        kind_name = str(type_node.kind)
        if 'EnumType' in kind_name:
            base = type_node.baseType
            if base is not None:
                return _extract_base_dims(base)
            return False, ''   # plain `enum { ... }` — treated as 1-bit
        # ImplicitType / LogicType / RegType / IntegerType all have .signing and .dimensions
        try:
            is_signed = (type_node.signing.kind == pyslang.TokenKind.SignedKeyword)
        except AttributeError:
            is_signed = False
        try:
            dims = ' '.join(str(d).strip() for d in type_node.dimensions)
        except AttributeError:
            dims = ''
        return is_signed, dims

    def _collect_typedefs_from_members(members) -> None:
        for m in members:
            kind_name = str(m.kind)
            if 'TypedefDeclaration' in kind_name:
                try:
                    td_name = str(m.name.valueText)
                    is_signed, dims = _extract_base_dims(m.type)
                    kind = str(m.type.kind)
                    typedef_map[td_name] = (kind, is_signed, dims)
                    if 'StructType' in kind:
                        leaves: list[tuple[str, str]] = []
                        for member in m.type.members:
                            member_kind = str(member.type.kind)
                            if 'NamedType' in member_kind:
                                nested_type_name = str(member.type.name).strip()
                                nested_lookup = nested_type_name.split("::")[-1]
                                nested_leaves = struct_leaves_map.get(nested_type_name) or struct_leaves_map.get(nested_lookup) or []
                                for declarator in member.declarators:
                                    field_name = declarator.name.valueText
                                    for nested_leaf, nested_type in nested_leaves:
                                        leaves.append((f'{field_name}.{nested_leaf}', nested_type))
                            else:
                                m_signed, m_dims = _extract_base_dims(member.type)
                                type_parts = ['logic']
                                if m_signed:
                                    type_parts.append('signed')
                                if m_dims:
                                    type_parts.append(m_dims)
                                leaf_type = ' '.join(type_parts)
                                for declarator in member.declarators:
                                    leaves.append((declarator.name.valueText, leaf_type))
                        struct_leaves_map[td_name] = leaves
                except Exception:
                    pass
            # Descend into packages and modules
            if hasattr(m, 'members'):
                _collect_typedefs_from_members(m.members)

    for pkg_file in filepath.parent.glob('*_pkg.sv'):
        try:
            pkg_tree = pyslang.SyntaxTree.fromFile(str(pkg_file))
            _collect_typedefs_from_members(pkg_tree.root.members)
        except Exception:
            pass
    # Also scan the module's own file (typedefs defined at file/module scope)
    _collect_typedefs_from_members(root.members)

    # Parse ports
    ports = []
    if header.ports is not None:
        for port in header.ports.ports:
            if not hasattr(port, 'header'):
                continue  # skip comma tokens
            port_name = port.declarator.name.valueText

            if 'InterfacePortHeader' in str(port.header.kind):
                modport = ""
                try:
                    modport = port.header.modport.member.valueText
                except AttributeError:
                    pass
                ports.append(Port(
                    name=port_name,
                    direction="",
                    is_signed=False,
                    param_dims="",
                    resolved_dims="",
                    named_struct_type="",
                    struct_leaves=[],
                    unpacked_dims="",
                    interface_type=port.header.nameOrKeyword.valueText,
                    interface_modport=modport,
                ))
                continue

            direction = port.header.direction.rawText

            dt = port.header.dataType
            kind_name = str(dt.kind)

            if 'NamedType' in kind_name:
                # Port type is a user-defined typedef (e.g. an enum).
                # Resolve via the typedef_map built above.
                try:
                    type_name = str(dt.name).strip()
                except AttributeError:
                    type_name = ''
                # Packed dims after the type name (`T [3:0] p`) arrive as
                # selectors on the name; split them from the type name.
                name_match = re.fullmatch(
                    r'([A-Za-z_$][\w$]*(?:\s*::\s*[A-Za-z_$][\w$]*)*)\s*((?:\[.*\])?)',
                    type_name, re.DOTALL)
                if name_match is None:
                    raise ValueError(
                        f"Cannot parse type name '{type_name}' of port '{port_name}'")
                type_name = re.sub(r'\s+', '', name_match.group(1))
                named_packed_dims = ' '.join(
                    re.findall(r'\[[^\]]*\]', name_match.group(2)))
                named_struct_type = ""
                struct_packed_dims = ""
                struct_leaves: list[tuple[str, str]] = []
                unqualified_name = type_name.split("::")[-1]
                lookup_name = type_name if type_name in typedef_map else unqualified_name
                if lookup_name in typedef_map:
                    td_kind, is_signed, param_dims = typedef_map[lookup_name]
                    if 'StructType' in td_kind:
                        named_struct_type = type_name
                        struct_packed_dims = named_packed_dims
                        struct_leaves = struct_leaves_map.get(lookup_name, [])
                    elif named_packed_dims:
                        # Port dims are the outer (leftmost) packed dims.
                        param_dims = ' '.join(
                            d for d in (named_packed_dims, param_dims) if d)
                    interface_type = ""
                    interface_modport = ""
                elif not direction:
                    # Slang's Python bindings expose a plain interface ANSI port
                    # like `my_if p` as a directionless NamedType port.
                    is_signed, param_dims = False, ''
                    named_struct_type = ""
                    struct_leaves = []
                    interface_type = type_name
                    interface_modport = ""
                else:
                    # Unknown typedef — fall back to scalar logic
                    is_signed, param_dims = False, ''
                    named_struct_type = ""
                    struct_leaves = []
                    interface_type = ""
                    interface_modport = ""
                resolved_dims = resolve_dims(param_dims)
            else:
                if not direction:
                    raise ValueError(f"Unsupported directionless port '{port_name}'")
                # Standard integer / implicit / logic type
                try:
                    is_signed = (dt.signing.kind == pyslang.TokenKind.SignedKeyword)
                except AttributeError:
                    is_signed = False
                dim_parts = []
                for dim in dt.dimensions:
                    dim_parts.append(str(dim).strip())
                param_dims = ' '.join(dim_parts)
                resolved_dims = resolve_dims(param_dims)
                named_struct_type = ""
                struct_packed_dims = ""
                struct_leaves = []
                interface_type = ""
                interface_modport = ""

            port_unpacked_dims = ""
            try:
                parts = [str(dim).strip() for dim in port.declarator.dimensions]
                port_unpacked_dims = ' '.join(parts)
            except (AttributeError, TypeError):
                pass

            ports.append(Port(
                name=port_name,
                direction=direction,
                is_signed=is_signed,
                param_dims=param_dims,
                resolved_dims=resolved_dims,
                named_struct_type=named_struct_type,
                struct_packed_dims=struct_packed_dims,
                resolved_struct_packed_dims=resolve_dims(struct_packed_dims),
                struct_leaves=struct_leaves,
                unpacked_dims=port_unpacked_dims,
                resolved_unpacked_dims=resolve_dims(port_unpacked_dims),
                interface_type=interface_type,
                interface_modport=interface_modport,
            ))

    return ModuleInfo(name=mod_name, parameters=params, ports=ports, imports=imports)


def parse_interfaces(rtl_dir: Path) -> dict:
    """Parse interface declarations in the RTL dir.

    Returns {name: {"signals": [(name, type_str)], "modports": {mp: {sig: dir}}}}.
    """
    interfaces = {}
    for f in sorted(list(rtl_dir.glob('*.sv')) + list(rtl_dir.glob('*.v'))):
        tree = pyslang.SyntaxTree.fromFile(str(f))
        for member in tree.root.members:
            if 'InterfaceDeclaration' not in str(member.kind):
                continue
            name = member.header.name.valueText
            signals = []
            modports = {}
            params = {}
            header = member.header
            if header.parameters is not None:
                for decl in header.parameters.declarations:
                    if not hasattr(decl, 'declarators'):
                        continue  # skip comma tokens
                    for d in decl.declarators:
                        if d.initializer is not None:
                            params[d.name.valueText] = str(d.initializer.expr).strip()
            for m in member.members:
                kind = str(m.kind)
                if 'DataDeclaration' in kind or 'NetDeclaration' in kind:
                    type_str = str(m.type).strip()
                    for decl in m.declarators:
                        signals.append((decl.name.valueText, type_str))
                elif 'ModportDeclaration' in kind:
                    for item in m.items:
                        dirs = {}
                        for plist in item.ports.ports:
                            if 'ModportSimplePortList' not in str(plist.kind):
                                continue
                            direction = plist.direction.valueText
                            for p in plist.ports:
                                dirs[p.name.valueText] = direction
                        modports[item.name.valueText] = dirs
            interfaces[name] = {"signals": signals, "modports": modports,
                                "params": params}
    return interfaces


def add_iface_member_ports(module: ModuleInfo, interfaces: dict) -> None:
    """Append pseudo-ports for interface-port members that the UUT reads.

    A member is an input of the UUT when the port's modport marks it 'input'.
    These pseudo-ports drive domains validation and stimulus recording; they
    are skipped everywhere a real port would be declared or connected.
    """
    for port in list(module.ports):
        if not port.interface_type or port.iface_member:
            continue
        iface = interfaces.get(port.interface_type)
        if iface is None:
            continue
        dirs = iface["modports"].get(port.interface_modport, {})
        for sig_name, type_str in iface["signals"]:
            direction = dirs.get(sig_name)
            if direction not in ('input', 'output'):
                continue
            dims_match = re.search(r'\[[^\]]+\]', type_str)
            dims = dims_match.group(0) if dims_match else ''
            # The TB instantiates interfaces with default parameters, so
            # substitute parameter defaults into parameterized member dims
            # (e.g. "[W-1:0]" with W=8 becomes "[8-1:0]").
            resolved = dims
            for pname, pdefault in iface.get("params", {}).items():
                resolved = re.sub(rf'\b{re.escape(pname)}\b', pdefault, resolved)
            module.ports.append(Port(
                name=f'{port.name}.{sig_name}',
                direction=direction,
                is_signed=False,
                param_dims=resolved,
                resolved_dims=resolved,
                named_struct_type='',
                struct_leaves=[],
                unpacked_dims='',
                interface_type='',
                interface_modport='',
                iface_member=True,
            ))


def port_type_str(port: Port, use_resolved: bool = False) -> str:
    """Build type string like 'logic signed [WL-1:0]' or 'logic [8-1:0]'."""
    if port.interface_type:
        if port.interface_modport:
            return f'{port.interface_type}.{port.interface_modport}'
        return port.interface_type
    if port.named_struct_type:
        dims = port.resolved_struct_packed_dims if use_resolved else port.struct_packed_dims
        if dims:
            return f'{port.named_struct_type} {dims}'
        return port.named_struct_type
    parts = ['logic']
    if port.is_signed:
        parts.append('signed')
    dims = port.resolved_dims if use_resolved else port.param_dims
    if dims:
        parts.append(dims)
    return ' '.join(parts)


def _eval_dim_expr(text: str) -> int | None:
    """Evaluate a dimension bound: an integer expression over + - * / ( )."""
    text = text.strip()
    if not re.fullmatch(r"[\d\s()+\-*/]+", text):
        return None
    try:
        return int(eval(compile(text, "<dim>", "eval"), {"__builtins__": {}}, {}))
    except Exception:
        return None


def unpacked_index_suffixes(unpacked_dims: str) -> list[str]:
    """Declaration-order index suffixes for (possibly multi-dim) unpacked
    ranges, e.g. "[0:1][0:1]" -> ["[0][0]", "[0][1]", "[1][0]", "[1][1]"].
    Bounds may be integer arithmetic (params already substituted). Empty list
    when any dimension cannot be evaluated."""
    if not unpacked_dims:
        return []
    bodies = re.findall(r"\[([^\]]*)\]", unpacked_dims)
    if not bodies:
        return []
    per_dim: list[list[int]] = []
    for body in bodies:
        if ':' in body:
            left_text, right_text = body.split(':', 1)
            left = _eval_dim_expr(left_text)
            right = _eval_dim_expr(right_text)
            if left is None or right is None:
                return []
            step = 1 if left <= right else -1
            per_dim.append(list(range(left, right + step, step)))
        else:
            count = _eval_dim_expr(body)
            if count is None:
                return []
            per_dim.append(list(range(count)))
    suffixes = ['']
    for indices in per_dim:
        suffixes = [s + f'[{i}]' for s in suffixes for i in indices]
    return suffixes


def single_unpacked_indices(unpacked_dims: str) -> list[int]:
    """Return declaration-order indices for a simple one-dimensional unpacked range."""
    if not unpacked_dims or unpacked_dims.count('[') != 1:
        return []
    text = unpacked_dims.strip()
    if not text.startswith('[') or not text.endswith(']'):
        return []
    body = text[1:-1].strip()
    if ':' in body:
        left_text, right_text = [part.strip() for part in body.split(':', 1)]
        if not re.fullmatch(r'-?\d+', left_text) or not re.fullmatch(r'-?\d+', right_text):
            return []
        left = int(left_text)
        right = int(right_text)
        step = 1 if left <= right else -1
        return list(range(left, right + step, step))
    if not re.fullmatch(r'\d+', body):
        return []
    return list(range(int(body)))


@dataclass
class DomainConfig:
    module_name: str
    resets: list[str]                    # actual reset port names
    clock_domains: dict[str, list[str]]  # clock_port -> [signal_names] (wildcards expanded)
    async_domain: list[str]              # async port names (wildcards expanded)


def _normalize_signal_refs(signal_refs: list[object]) -> list[str]:
    """Extract signal names from schema-valid string forms."""
    result = []
    for signal_ref in signal_refs:
        if isinstance(signal_ref, str):
            result.append(signal_ref)
            continue
        if isinstance(signal_ref, dict):
            raise ValueError(
                "synchronized_into is no longer supported in domains YAML; "
                "use <module_name>.cdc.yaml synchronizer_flops instead"
            )
        raise ValueError(f"Expected signal reference string, got: {signal_ref!r}")
    return result


def _expand_patterns(signal_refs: list[object], port_names: set[str]) -> list[str]:
    """Expand exact names and wildcard prefixes against known port names."""
    result = []
    for pattern in _normalize_signal_refs(signal_refs):
        if pattern.endswith('*'):
            prefix = pattern[:-1]
            result.extend(n for n in port_names if n.startswith(prefix))
        else:
            result.append(pattern)
    return result


def load_domains(filepath: Path, port_names: set[str]) -> DomainConfig:
    with open(filepath) as f:
        data = yaml.safe_load(f)

    module_name = data['module_name']

    # resets: object {name: {polarity, signal_name?}} — extract actual port name
    resets = []
    for reset_name, reset_cfg in (data.get('resets') or {}).items():
        port = reset_cfg.get('signal_name', reset_name)
        resets.append(port)

    # clock_domains: object {name: {polarity, input_name?, inputs_outputs: [...]}}
    # Multiple domain entries (e.g. posedge/negedge) can share one physical
    # clock port via input_name; merge their signal lists rather than letting
    # a later entry silently overwrite an earlier one under the same key.
    clock_domains = {}
    for domain_name, domain_cfg in (data.get('clock_domains') or {}).items():
        clock_port = domain_cfg.get('input_name', domain_name)
        raw_signals = domain_cfg.get('inputs_outputs') or []
        clock_domains.setdefault(clock_port, [])
        clock_domains[clock_port].extend(_expand_patterns(raw_signals, port_names))

    # async_domain: list of names/wildcards
    raw_async = data.get('async_domain') or []
    async_domain = _expand_patterns(raw_async, port_names)

    return DomainConfig(
        module_name=module_name,
        resets=resets,
        clock_domains=clock_domains,
        async_domain=async_domain,
    )


def validate(module: ModuleInfo, domains: DomainConfig):
    port_names = {p.name for p in module.ports}
    port_dirs = {p.name: p.direction for p in module.ports}
    all_clocks = set(domains.clock_domains.keys())
    all_resets = set(domains.resets)
    all_async = set(domains.async_domain)
    special_signals = all_clocks | all_resets | all_async

    # Clocks and resets must be input ports
    for sig in all_clocks | all_resets:
        if sig not in port_names:
            raise ValueError(f"Async signal '{sig}' is not a port of module '{module.name}'")
        if port_dirs[sig] != 'input':
            raise ValueError(f"Async signal '{sig}' must be an input port")

    # All non-special input ports must appear in exactly one clock domain.
    domain_signals = set()
    for clk, sigs in domains.clock_domains.items():
        for sig in sigs:
            if sig in domain_signals:
                raise ValueError(f"Signal '{sig}' appears in multiple clock domains")
            domain_signals.add(sig)

    # The domains file specifies the whole interface, so every port -- input and
    # output -- must be classified. An interface container port carries no
    # direction of its own (its members are separate ports, classified
    # individually as '<port>.<member>'), so it is not a data port itself.
    for port in module.ports:
        if port.direction not in ('input', 'output'):
            continue
        if port.name not in special_signals and port.name not in domain_signals:
            raise ValueError(
                f"Port '{port.name}' is not in any clock domain, reset, or async_domain"
            )

    # All domain signals must be actual ports; either direction is allowed.
    for clk, sigs in domains.clock_domains.items():
        for sig in sigs:
            if sig not in port_names:
                raise ValueError(f"Domain signal '{sig}' is not a port of module '{module.name}'")


def gen_uut_if(module: ModuleInfo) -> str:
    lines = []

    import_clause = ' '.join(module.imports)
    if import_clause:
        import_clause = f' {import_clause}'

    # Header
    if module.parameters:
        lines.append(f'interface uut_if{import_clause} #(')
        param_lines = []
        for p in module.parameters:
            type_part = f' {p.type_str}' if p.type_str else ''
            dim_part = f' {p.unpacked_dims}' if p.unpacked_dims else ''
            param_lines.append(f'    parameter{type_part} {p.name}{dim_part}')
        lines.append(',\n'.join(param_lines))
        lines.append(');')
    else:
        lines.append(f'interface uut_if{import_clause};')

    # Input signals
    inputs = [p for p in module.ports if p.direction == 'input' and not p.iface_member]
    outputs = [p for p in module.ports if p.direction == 'output' and not p.iface_member]
    interfaces = [p for p in module.ports if p.interface_type]

    lines.append('    // Inputs')
    for p in inputs:
        dim_part = f' {p.unpacked_dims}' if p.unpacked_dims else ''
        lines.append(f'    {port_type_str(p)} {p.name}{dim_part};')

    lines.append('')
    lines.append('    // Outputs')
    for p in outputs:
        dim_part = f' {p.unpacked_dims}' if p.unpacked_dims else ''
        lines.append(f'    {port_type_str(p)} {p.name}{dim_part};')

    if interfaces:
        lines.append('')
        lines.append('    // Interfaces')
        for p in interfaces:
            lines.append(f'    {p.interface_type} {p.name}();')

    # Modports
    lines.append('')

    def modport_line(name: str, flip: bool) -> str:
        parts = []
        for p in module.ports:
            if p.interface_type or p.iface_member:
                continue
            if flip:
                d = 'output' if p.direction == 'input' else 'input'
            else:
                d = p.direction
            parts.append(f'{d} {p.name}')
        return f'    modport {name}({", ".join(parts)});'

    lines.append(modport_line('master', flip=True))
    lines.append('')
    lines.append(modport_line('slave', flip=False))

    lines.append('endinterface')
    lines.append('')

    return '\n'.join(lines)


def gen_tb(module: ModuleInfo, include_rtl: bool = True, include_dpi: bool = False,
           include_recorder: bool = True) -> str:
    """Generates tb.sv with the RTL module and the DPI model.

    INCLUDE_SOURCE_RTL / INCLUDE_DPI_MODULE / INCLUDE_UUT_RECORDER are
    declared as localparams set directly from this function's arguments (no
    derived logic in the SV template), documenting exactly what's in this
    particular tb.sv. They are NOT used as SV `if` guards around the RTL
    module's own instantiation, though: Verilator's V3LinkDot cannot resolve
    a port connection that reaches into a nested interface member (e.g. a
    modport-typed sub-interface like "my_if.master", one of _if's members
    for an interface-port module) when that connection crosses a generate
    block boundary in *either* direction -- confirmed by isolating the
    failure ("No symbol for interface alias rhs") on tests/struct_top_ports
    and tests/iface_top_port both when uut alone was wrapped in a generate
    block referencing an outer _if, and when _if was moved inside the block
    and referenced from checker_dpi via a hierarchical name instead. So RTL
    inclusion is decided once, here in Python, by simply not emitting the
    _if/uut/checker_dpi text at all when include_rtl (or, for checker_dpi,
    include_rtl and include_dpi together) is False -- the DPI side doesn't
    hit this because dpi_if and dpi_uut are declared and connected within
    the same g_dpi scope, never crossing a boundary, so it can stay a true
    runtime `if (INCLUDE_DPI_MODULE) begin : g_dpi ... end`.
    """
    lines = []
    has_params = len(module.parameters) > 0
    include_checker = include_rtl and include_dpi

    lines.append('`timescale 1ns/1ps')
    lines.append('')
    import_clause = ' '.join(module.imports)
    if import_clause:
        lines.append(f'module tb {import_clause};')
    else:
        lines.append('module tb;')
    lines.append(f'    localparam bit INCLUDE_SOURCE_RTL = {1 if include_rtl else 0};')
    lines.append(f'    localparam bit INCLUDE_DPI_MODULE = {1 if include_dpi else 0};')
    lines.append(f'    localparam bit INCLUDE_UUT_RECORDER = {1 if include_recorder else 0};')

    inputs = [p for p in module.ports if p.direction == 'input' and not p.iface_member]
    outputs = [p for p in module.ports if p.direction == 'output' and not p.iface_member]

    # Parameters section
    if has_params:
        lines.append('    // Parameters')
        for p in module.parameters:
            type_part = f' {p.type_str}' if p.type_str else ''
            dim_part = f' {p.unpacked_dims}' if p.unpacked_dims else ''
            lines.append(f'    parameter{type_part} {p.name}{dim_part} = {p.default};')
        lines.append('')

    # Signal declarations
    lines.append('    // Inputs')
    for p in inputs:
        dim_part = f' {p.unpacked_dims}' if p.unpacked_dims else ''
        lines.append(f'    {port_type_str(p)} {p.name}{dim_part};')
    lines.append('')

    lines.append('    // Outputs')
    for p in outputs:
        dim_part = f' {p.unpacked_dims}' if p.unpacked_dims else ''
        lines.append(f'    {port_type_str(p)} {p.name}{dim_part};')
    lines.append('')

    # RTL: emitted only when include_rtl (see the function docstring for why
    # this is a Python-level omission rather than an SV `if` guard). Present
    # or absent, its shape is otherwise identical to before this file grew
    # RTL/DPI-only modes -- unconditional top-level declarations, exactly as
    # a plain testbench would have them.
    if include_rtl:
        if has_params:
            lines.append('    uut_if#(')
            param_conns = []
            for p in module.parameters:
                param_conns.append(f'        .{p.name}({p.name})')
            lines.append(',\n'.join(param_conns))
            lines.append('    ) _if();')
        else:
            lines.append('    uut_if _if();')
        lines.append('')

        if has_params:
            lines.append('    // Inputs assign')
        for p in inputs:
            lines.append(f'    assign {p.name} = _if.{p.name};')
        lines.append('')

        if has_params:
            lines.append('    // Outputs assign')
        for p in outputs:
            lines.append(f'    assign _if.{p.name} = {p.name};')
        lines.append('')

        lines.append('    // modules')
        port_conns = []
        for p in module.ports:
            if p.iface_member:
                continue
            if p.interface_type:
                port_conns.append(f'        .{p.name}(_if.{p.name})')
            else:
                port_conns.append(f'        .{p.name}({p.name})')
        if has_params:
            param_list = ', '.join(p.name for p in module.parameters)
            lines.append(f'    {module.name} #({param_list}) uut(')
        else:
            lines.append(f'    {module.name} uut(')
        lines.append(',\n'.join(port_conns))
        lines.append('    );')
        lines.append('    uut_tb uut_tb(.*);')
        lines.append('    if (INCLUDE_UUT_RECORDER) begin : g_recorder')
        lines.append('        uut_recorder u_recorder(.*);')
        lines.append('    end')
    lines.append('    tb_common u_tb_common();')

    # DPI: a true runtime `if`, unlike RTL above -- dpi_if and dpi_uut are
    # declared and connected entirely within this same g_dpi scope, so they
    # never cross a generate-block boundary and don't hit the Verilator
    # limitation described in the docstring.
    lines.append('')
    lines.append('    if (INCLUDE_DPI_MODULE) begin : g_dpi')
    if has_params:
        lines.append('        uut_if#(')
        param_conns = []
        for p in module.parameters:
            param_conns.append(f'            .{p.name}({p.name})')
        lines.append(',\n'.join(param_conns))
        lines.append('        ) dpi_if();')
    else:
        lines.append('        uut_if dpi_if();')
    lines.append('')
    lines.append(f'        {module.name}_dpi dpi_uut(')
    dpi_port_conns = [
        f'            .{p.name}(dpi_if.{p.name})'
        for p in module.ports
        if not p.iface_member
    ]
    lines.append(',\n'.join(dpi_port_conns))
    lines.append('        );')
    lines.append('')
    lines.append('        uut_tb dpi_tb(._if(dpi_if));')
    if include_checker:
        lines.append('')
        lines.append('        checker_dpi u_checker(')
        lines.append('            .dpi_if(dpi_if),')
        lines.append('            .rtl_if(_if)')
        lines.append('        );')
    lines.append('    end')

    lines.append('')
    lines.append('endmodule')
    lines.append('')

    return '\n'.join(lines)


def gen_dpi_checker(module: ModuleInfo, domains: DomainConfig) -> str:
    lines = []
    primary_clk = list(domains.clock_domains.keys())[0]

    # Build checker entries: (port, leaf_name_or_None, leaf_type_or_None)
    entries: list[tuple[Port, str | None, str | None]] = []
    for port in module.ports:
        if port.direction != 'output':
            continue
        if port.struct_leaves and port.struct_packed_dims:
            # Packed array of structs: leaves are per element, like unpacked dims.
            packed_suffixes = unpacked_index_suffixes(
                port.resolved_struct_packed_dims or port.struct_packed_dims)
            if not packed_suffixes:
                raise ValueError(
                    f"checker_dpi: cannot enumerate packed dims "
                    f"'{port.struct_packed_dims}' of output port '{port.name}'")
            outer = ['']
            if port.unpacked_dims:
                outer = unpacked_index_suffixes(
                    port.resolved_unpacked_dims or port.unpacked_dims)
                if not outer:
                    raise ValueError(
                        f"checker_dpi: cannot enumerate unpacked dims "
                        f"'{port.unpacked_dims}' of output port '{port.name}'")
            for outer_suffix in outer:
                for packed_suffix in packed_suffixes:
                    for leaf_name, leaf_type in port.struct_leaves:
                        entries.append(
                            (port, f'{outer_suffix}{packed_suffix}.{leaf_name}', leaf_type))
            continue
        if port.unpacked_dims:
            suffixes = unpacked_index_suffixes(
                port.resolved_unpacked_dims or port.unpacked_dims)
            if not suffixes:
                raise ValueError(
                    f"checker_dpi: cannot enumerate unpacked dims "
                    f"'{port.unpacked_dims}' of output port '{port.name}'")
            if port.struct_leaves:
                for suffix in suffixes:
                    for leaf_name, leaf_type in port.struct_leaves:
                        entries.append((port, f'{suffix}.{leaf_name}', leaf_type))
            else:
                type_str = port_type_str(port, use_resolved=True)
                for suffix in suffixes:
                    entries.append((port, suffix, type_str))
            continue
        if port.struct_leaves:
            for leaf_name, leaf_type in port.struct_leaves:
                entries.append((port, leaf_name, leaf_type))
        else:
            entries.append((port, None, None))

    n = len(entries)

    all_imports = ['import tb_pkg::*;'] + list(module.imports)

    has_ifaces = any(p.interface_type for p in module.ports)
    lines.append('module checker_dpi')
    for imp in all_imports:
        lines.append(f'    {imp}')
    lines.append('(')
    # Nested interface instances are not reachable through a modport'd port.
    if has_ifaces:
        lines.append('    uut_if dpi_if,')
        lines.append('    uut_if rtl_if')
    else:
        lines.append('    uut_if.master dpi_if,')
        lines.append('    uut_if.master rtl_if')
    lines.append(');')
    lines.append(f'    localparam int N = {n};')
    lines.append('    int fails[N];')
    lines.append('')

    for i, (port, leaf_name, leaf_type) in enumerate(entries):
        if leaf_name is not None:
            leaf_suffix = (
                leaf_name.replace('.', '_')
                .replace('[', '_')
                .replace(']', '')
                .replace(':', '_')
                .strip('_')
            )
            if leaf_name.startswith('['):
                sig_name = f'{port.name}{leaf_name}'
            else:
                sig_name = f'{port.name}.{leaf_name}'
            inst = f'u_{port.name}_{leaf_suffix}'
            type_str = leaf_type
        else:
            sig_name = port.name
            inst = f"u_{port.name.replace('.', '_')}"
            type_str = port_type_str(port, use_resolved=True)
        lines.append(
            f'    signal_checker #(.TYPE({type_str}), .NAME("{sig_name}")) {inst}'
            f' (.clk(rtl_if.{primary_clk}), .a(dpi_if.{sig_name}), .b(rtl_if.{sig_name}),'
            f' .fail_count(fails[{i}]));'
        )

    lines.append('')
    lines.append('    final begin')
    lines.append('        int total_fail;')
    lines.append('        total_fail = 0;')
    lines.append('        foreach (fails[i]) total_fail += fails[i];')
    lines.append('        if (total_fail != 0) begin')
    lines.append('            $display("[%0t] %s", $realtime, red($sformatf("FAIL: DPI and RTL mismatched (%0d total failures)", total_fail)));')
    lines.append('            $fatal(1);')
    lines.append('        end else begin')
    lines.append('            $display("[%0t] %s", $realtime, green("PASS: 100% match between DPI and RTL"));')
    lines.append('        end')
    lines.append('    end')
    lines.append('endmodule')
    lines.append('')

    return '\n'.join(lines)


def gen_recorder(module: ModuleInfo, domains: DomainConfig) -> str:
    lines = []
    import_clause = (' ' + ' '.join(module.imports)) if module.imports else ''
    has_ifaces = any(p.interface_type for p in module.ports)
    lines.append(f'module uut_recorder{import_clause}(')
    # Nested interface instances are not reachable through a modport'd port,
    # so use a plain interface port when the UUT has interface ports.
    lines.append('    uut_if _if' if has_ifaces else '    uut_if.slave _if')
    lines.append(');')
    lines.append('    localparam string base_dir = "../custom-sim/stimuli";')
    lines.append('')
    lines.append('    let path(name) = {base_dir, "/", name};')

    input_ports = {p.name: p for p in module.ports if p.direction == 'input'}
    all_clocks = list(domains.clock_domains.keys())
    all_resets = list(domains.resets)
    async_signals = set(all_clocks) | set(all_resets) | set(domains.async_domain)

    def recorder_inst(inst_name, filepath_expr, type_str, is_sync, length_expr, clk_expr, data_expr):
        sync_val = '1' if is_sync else '0'
        clk_conn = f"_if.{clk_expr}" if is_sync else "'0"
        lines.append(f'    recorder#(')
        lines.append(f'        .filepath({filepath_expr}),')
        lines.append(f'        .TYPE({type_str}),')
        lines.append(f'        .IS_SYNC({sync_val}),')
        lines.append(f'        .LENGTH({length_expr})')
        lines.append(f'    ) {inst_name}(')
        lines.append(f'        .clk({clk_conn}),')
        lines.append(f'        .data({data_expr})')
        lines.append(f'    );')

    def length_and_data(port, signal_expr):
        """Return (length_expr, data_expr) for a scalar or single-dim unpacked port."""
        if port.unpacked_dims and port.unpacked_dims.count('[') == 1:
            length_expr = port.unpacked_dims[1:-1]
            return length_expr, signal_expr
        return '1', f"'{{ {signal_expr} }}"

    # Async recorders (clocks first, then resets, then async_domain)
    # Skip ports with struct leaves + unpacked dims or multi-dim unpacked arrays.
    def recordable(port):
        if port.struct_leaves and port.struct_packed_dims:
            return False
        if not port.unpacked_dims:
            return True
        return port.unpacked_dims.count('[') == 1 and not port.struct_leaves

    async_ports = []
    for clk in all_clocks:
        if clk in input_ports and recordable(input_ports[clk]):
            async_ports.append(clk)
    for rst in all_resets:
        if rst in input_ports and recordable(input_ports[rst]):
            async_ports.append(rst)
    for sig in domains.async_domain:
        if sig in input_ports and recordable(input_ports[sig]):
            async_ports.append(sig)

    if async_ports:
        lines.append('')
        lines.append('    // Async recorders')
        for sig in async_ports:
            inst_name = f'u_{sig.replace(".", "_")}_recorder'
            # Shorten reset instance name
            if sig in all_resets:
                inst_name = f'u_{sig.replace("_n", "").replace("rst", "rst")}_recorder'
            port = input_ports[sig]
            if port.struct_leaves:
                for leaf_name, leaf_type in port.struct_leaves:
                    leaf_suffix = leaf_name.replace('.', '_')
                    length_expr, data_expr = length_and_data(port, f'_if.{sig}.{leaf_name}')
                    recorder_inst(f'{inst_name}_{leaf_suffix}',
                                  f'path("{sig}.{leaf_name}.txt")',
                                  leaf_type, False, length_expr, None, data_expr)
            else:
                type_str = port_type_str(port, use_resolved=True)
                length_expr, data_expr = length_and_data(port, f'_if.{sig}')
                recorder_inst(inst_name, f'path("{sig}.txt")',
                              type_str, False, length_expr, None, data_expr)

    # Sync recorders - only for input signals in clock domains
    sync_entries = []
    for clk, sigs in domains.clock_domains.items():
        for sig in sigs:
            if sig in input_ports and recordable(input_ports[sig]):
                sync_entries.append((clk, input_ports[sig]))

    if sync_entries:
        lines.append('')
        lines.append('    // Sync recorders')
        for clk, port in sync_entries:
            if port.struct_leaves:
                for leaf_name, leaf_type in port.struct_leaves:
                    leaf_suffix = leaf_name.replace('.', '_')
                    length_expr, data_expr = length_and_data(port, f'_if.{port.name}.{leaf_name}')
                    recorder_inst(f'u_{port.name.replace(".", "_")}_{leaf_suffix}_recorder',
                                  f'path("{port.name}.{leaf_name}.txt")',
                                  leaf_type, True, length_expr, clk, data_expr)
            else:
                type_str = port_type_str(port, use_resolved=True)
                length_expr, data_expr = length_and_data(port, f'_if.{port.name}')
                recorder_inst(f'u_{port.name.replace(".", "_")}_recorder',
                              f'path("{port.name}.txt")',
                              type_str, True, length_expr, clk, data_expr)

    lines.append('')
    lines.append('endmodule')
    lines.append('')

    return '\n'.join(lines)


def main():
    import argparse
    parser = argparse.ArgumentParser()
    parser.add_argument('module_name')
    parser.add_argument('--dpi', action='store_true',
                        help='Set INCLUDE_DPI_MODULE=1 in tb.sv: instantiate both RTL and DPI '
                             'and compare them every cycle via checker_dpi.')
    parser.add_argument('--dpi-only', action='store_true',
                        help='Generate a tb.sv with only the DPI model instantiated -- no RTL '
                             'uut, no stimuli recorder, no checker_dpi comparison. For isolated '
                             'DPI simulation-performance measurement; pair with --rtl-only run '
                             'on the same module for an apples-to-apples comparison.')
    parser.add_argument('--rtl-only', action='store_true',
                        help='Generate a tb.sv with only the RTL module instantiated and no '
                             'stimuli recorder -- no DPI, no checker_dpi. For isolated RTL '
                             'simulation-performance measurement, symmetric with --dpi-only.')
    args = parser.parse_args()

    if sum([args.dpi, args.dpi_only, args.rtl_only]) > 1:
        parser.error('--dpi, --dpi-only, and --rtl-only are mutually exclusive')

    module_name = args.module_name
    project_root = Path(__file__).resolve().parent.parent

    rtl_dir = project_root / 'tests' / module_name / 'rtl'
    rtl_path = next((rtl_dir / f'{module_name}{ext}' for ext in ('.sv', '.v')
                     if (rtl_dir / f'{module_name}{ext}').exists()), None)
    domains_path = rtl_dir / f'{module_name}.domains.yaml'
    output_dir = project_root / 'tests' / module_name / 'tb' / 'generated'

    if rtl_path is None:
        raise FileNotFoundError(f"RTL file not found: {rtl_dir / module_name}(.sv|.v)")
    if not domains_path.exists():
        raise FileNotFoundError(f"Domains file not found: {domains_path}")

    output_dir.mkdir(parents=True, exist_ok=True)

    module = parse_module(rtl_path)
    interfaces = parse_interfaces(rtl_dir)
    add_iface_member_ports(module, interfaces)
    port_names = {p.name for p in module.ports}
    domains = load_domains(domains_path, port_names)
    validate(module, domains)

    def write(path: Path, content: str) -> None:
        if path.exists() and path.read_text() == content:
            return
        path.write_text(content)

    if args.dpi_only:
        tb_content = gen_tb(module, include_rtl=False, include_dpi=True, include_recorder=False)
    elif args.rtl_only:
        tb_content = gen_tb(module, include_rtl=True, include_dpi=False, include_recorder=False)
    else:
        tb_content = gen_tb(module, include_rtl=True, include_dpi=args.dpi,
                            include_recorder=not args.dpi)

    write(output_dir / 'uut_if.sv', gen_uut_if(module))
    write(output_dir / 'tb.sv', tb_content)
    write(output_dir / 'uut_recorder.sv', gen_recorder(module, domains))
    write(output_dir / 'checker_dpi.sv', gen_dpi_checker(module, domains))

    print(f"Generated testbench files in {output_dir}")


if __name__ == '__main__':
    main()
