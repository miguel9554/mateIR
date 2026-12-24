#pragma once

// Lossless, deterministic JSON serialization of a MateIR (format_version 3).
//
// Determinism: nodes in dfg->nodes order, std::map key order, no pointer values.
//
// Top level (keys in this order):
//   format_version, mate_version, frontend_module_count, source_files, loc_files,
//   clocks, resets, lang_metadata, top
//
// Conventions:
//  - A DFG edge is {"node": <index in that module's dfg->nodes>, "port": <int>}.
//    Bare node pointers in bindings (leaves, placeholders, Param::dfg_node) are the index only.
//    After dfg_inline a submodule has no DFG (dfg is null) and its bindings point into an
//    ancestor's DFG: such a reference is {"up": k, "node": index}, k >= 1 levels up the module
//    hierarchy (1 = parent). A reference into the module's own DFG never has "up".
//    A pointer that is null or not owned by its module's DFG throws, except a flop's
//    aggregate_leaves[].leaf, which is null by design (the flop's d_leaves/q_leaves are the bound
//    nodes) and is written as null.
//  - Bit vectors (BitVectorValue, ConstantBitVector) are {"width", "signed", "hex"} where hex is
//    the little-endian 64-bit words written most-significant word first, 16 lowercase hex digits
//    per word (never a JSON number). An aggregate BitVectorValue has "elements" instead of "hex".
//    A ConstantReal is its IEEE-754 bit pattern as 16 hex digits.
//  - SourceLoc {"file": <index into top-level loc_files>, "line", "column", "member_path"
//    (omitted when empty)}.
//  - DFG node "name", "instance_path", "loc" and "type" are omitted when empty / unset.
//  - Module port nodes can carry an optional "loc" with the port's source location.
//  - The DFG name maps (inputs, outputs, constants) are written explicitly as key -> node index:
//    they are not rebuildable from the nodes (a key can point at a replacement node whose own
//    instance_path/name differ, and unnamed or pruned entries have no marker on the node).
//  - Flop declarations: flop_resolve splits an aggregate flop into one flop per leaf. A module's
//    "flop_declarations" is an array of {"name", "type"} (the declared base name and full declared
//    type, e.g. {"name": "reg_s", "type": <struct type>}), in first-use order. Every flop has
//    "declaration": <index into that array>; the leaf's path inside the declared type is its
//    aggregate_leaves[0].path ({"kind":"field","name"} or {"kind":"index","value"}). A scalar/vector flop is the
//    one-leaf case: declaration name/type == flop name/type, empty path. The reader checks that
//    each path resolves in the declared type, name/type match the leaf, and every leaf of every
//    declaration is present exactly once.
//  - Derived state (DFGNode::input_cache_, runtime metadata) is not written.

#include "mateir/mateir.h"

#include <iosfwd>

namespace mate {

// Each type has kind, packed, width (total bits), and signed for packed levels.
// Arrays have one range and an element, enums have a base and constant members,
// and named shapes include type_name and type_identity. Struct fields and union
// members each have a name and a type. A width_only array preserves the legacy
// spelling of inferred integers. DFG node types retain their width-only format.
inline constexpr int kMateIRFormatVersion = 3;

void writeMateIRJson(const MateIR& ir, std::ostream& os);

// Reads a file written by writeMateIRJson (default overload; the options overload below can skip
// the mate_version check). Strict: throws CompilerError (message prefixed
// "readMateIRJson: " plus the module / node it was reading) on malformed JSON, unknown or missing
// keys, wrong types, out-of-range indices, unknown enums or ops, and a format_version or
// mate_version different from this build's (no compatibility path).
//
// Nodes are created first (so every DFG index is valid), then edges, name maps and binding
// pointers are resolved by index. debug_id and next_debug_id are restored exactly. After loading,
// the validators the pipeline runs on its final IR are run: DFG::validate, validateNoOrphans,
// validateStrictLiveDFG (every module with a DFG), validateModuleNodeNamespace (every module),
// validateNoCombLoops (top), validateLangMetadata, plus clock/reset id == position checks.
// Derived state needs no rebuild: DFGNode::input_cache_ is refilled lazily on every read.
MateIR readMateIRJson(std::istream& is);

struct MateIRReadOptions {
    // false: format_version is still checked, mate_version is not (for consumers such as mateq
    // that read IRs written by another build of the same format). All validators still run.
    bool check_mate_version = true;
};
MateIR readMateIRJson(std::istream& is, const MateIRReadOptions& options);

} // namespace mate
