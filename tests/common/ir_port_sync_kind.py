#!/usr/bin/env python3
"""Assert that a module port in a MateIR JSON file has the given sync kind.

Usage: ir_port_sync_kind.py <mateir.json> <port> <sync kind>

Passes when some module in the hierarchy (top or any submodule) has an input or output node named
<port> whose sync_type.kind is <sync kind> (sync, clock, reset, async or static). Prints the match.
"""
import json
import sys


def modules(m, path):
    yield path, m
    for s in m["submodules"]:
        yield from modules(s, f"{path}.{s['instance_name']}" if path else s["instance_name"])


def main():
    if len(sys.argv) != 4:
        print(__doc__, file=sys.stderr)
        return 2
    ir_path, port, kind = sys.argv[1:]
    with open(ir_path) as f:
        ir = json.load(f)
    seen = []
    for path, m in modules(ir["top"], ""):
        for n in m["nodes"]:
            if n["name"] == port and n["role"] in ("input", "output"):
                got = n["sync_type"]["kind"]
                seen.append(f"{path or '<top>'}: {got}")
                if got == kind:
                    print(f"{path or '<top>'}: port '{port}' sync_kind {kind}")
                    return 0
    print(f"no port '{port}' with sync_kind '{kind}' in {ir_path}; found: {seen or 'none'}",
          file=sys.stderr)
    return 1


if __name__ == "__main__":
    sys.exit(main())
