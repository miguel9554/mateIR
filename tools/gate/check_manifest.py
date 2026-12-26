"""Check that existing regression manifest entries changed only where approved.

  check_manifest.py <old manifest> <new manifest> <file with the names of tests that may change>
"""

from pathlib import Path
import sys


def entries(path):
    return [line.rstrip() for line in Path(path).read_text().splitlines()
            if line.strip() and not line.lstrip().startswith("#")]


before, after = entries(sys.argv[1]), set(entries(sys.argv[2]))
approved = {line.strip() for line in Path(sys.argv[3]).read_text().splitlines() if line.strip()}
changed = [line for line in before if line not in after]
unexpected = [line for line in changed if line.split()[0] not in approved]
for line in unexpected:
    print(f"Changed or removed without approval: {line}")
print(f"{len(before)} old entries, {len(changed)} changed, {len(unexpected)} not approved")
raise SystemExit(bool(unexpected))
