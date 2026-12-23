#!/usr/bin/env python3
"""Flatten the Cheshire sources (resolve `include) and patch known-bad sources.

Usage:
  flatten.py <work> <filelist>      flatten every source in <filelist> into <work>/flat/ and
                                    write <work>/flat.txt, then apply SOURCE_PATCHES
  flatten.py --patch-only <flatdir> apply only SOURCE_PATCHES to an already flattened directory
                                    (idempotent: an already patched file is recognised and left
                                    alone). Used on the server copy without re-flattening.

SOURCE_PATCHES is the table of edits applied to the flattened sources, keyed by the original file
basename (a flattened file is named <index>_<basename>). Each entry is (basename, exact old text,
new text). The file must be present exactly once, and the old text must occur exactly once in it
(or the new text exactly once, which means it is already patched); anything else is an error.

ariane_regfile_fpga.sv: its `initial` block only randomises the memory "to suppress assert
warnings on Questa". mate rejects `initial` blocks (no compiler change), so the block is guarded
out of synthesis with `ifndef SYNTHESIS (defined by defs_cva6_synth.svh).
"""
import glob
import os
import re
import sys

_ARIANE_INIT = """  // random initialization of the memory to suppress assert warnings on Questa.
  initial begin
    for (int i = 0; i < CVA6Cfg.NrCommitPorts; i++) begin
      for (int j = 0; j < NUM_WORDS; j++) begin
        if (!CVA6Cfg.FpgaAlteraEn)
          mem[i][j] = $random();  //quartus does not support this random statement on synthesis
        else mem[i][j] = '0;
      end
    end
  end
"""

# (file basename, exact old text, new text)
SOURCE_PATCHES = [
    ('ariane_regfile_fpga.sv',
     _ARIANE_INIT,
     "  // mate patch (flatten.py): simulation-only memory init, mate rejects `initial` blocks.\n"
     "`ifndef SYNTHESIS\n" + _ARIANE_INIT + "`endif\n"),
]


def patch_error(msg):
    print(f'flatten.py: PATCH ERROR: {msg}', file=sys.stderr)
    sys.exit(1)


def apply_source_patches(flat_dir):
    """Apply SOURCE_PATCHES to the flattened files in flat_dir; fail loudly on any mismatch."""
    for basename, old, new in SOURCE_PATCHES:
        files = [p for p in glob.glob(os.path.join(flat_dir, '*'))
                 if re.fullmatch(r'\d+_' + re.escape(basename), os.path.basename(p))]
        if not files:
            patch_error(f'{basename}: no flattened file in {flat_dir}')
        if len(files) != 1:
            patch_error(f'{basename}: {len(files)} flattened files in {flat_dir}: {files}')
        path = files[0]
        with open(path) as f:
            text = f.read()
        if text.count(new) == 1:
            print(f'patch {basename}: already applied ({path})')
            continue
        if text.count(old) != 1:
            patch_error(f'{path}: old text occurs {text.count(old)} times, expected exactly 1')
        with open(path, 'w') as f:
            f.write(text.replace(old, new))
        print(f'patch {basename}: applied ({path})')


if len(sys.argv) == 3 and sys.argv[1] == '--patch-only':
    apply_source_patches(sys.argv[2])
    sys.exit(0)
if len(sys.argv) != 3:
    sys.exit(__doc__)

work = sys.argv[1]
flist_path = sys.argv[2]

with open(flist_path) as f:
    lines = [l.strip() for l in f if l.strip()]

incdirs = [l[8:] for l in lines if l.startswith('+incdir+')]
sources = [l for l in lines if not l.startswith('+')]

include_re = re.compile(r'^\s*`include\s+"([^"]+)"')

def find_include(name, current_dir):
    p = os.path.join(current_dir, name)
    if os.path.exists(p):
        return p
    for d in incdirs:
        p = os.path.join(d, name)
        if os.path.exists(p):
            return p
    return None

seen = set()

def flatten(path, current_dir, depth=0):
    if depth > 20:
        return f'// ERROR: include depth exceeded for {path}\n'
    if path in seen:
        return ''
    seen.add(path)
    out = []
    with open(path) as f:
        for line in f:
            m = include_re.match(line)
            if m:
                inc = m.group(1)
                if 'uvm' in inc.lower():
                    out.append(line)
                    continue
                inc_path = find_include(inc, current_dir)
                if inc_path:
                    out.append(flatten(inc_path, os.path.dirname(inc_path), depth+1))
                else:
                    out.append(f'// ERROR: could not find include {inc}\n')
            else:
                out.append(line)
    return ''.join(out)

flat_dir = os.path.join(work, 'flat')
os.makedirs(flat_dir, exist_ok=True)
flat_list = []
for i, src in enumerate(sources):
    if not os.path.exists(src):
        print(f'Missing: {src}')
        continue
    text = flatten(src, os.path.dirname(src))
    base = os.path.basename(src)
    flat_name = f'{i:04d}_{base}'
    flat_path = os.path.join(flat_dir, flat_name)
    with open(flat_path, 'w') as f:
        f.write(text)
    flat_list.append(flat_path)

with open(os.path.join(work, 'flat.txt'), 'w') as f:
    for p in flat_list:
        f.write(p + '\n')

print(f'Flattened {len(flat_list)} files to {flat_dir}')
apply_source_patches(flat_dir)
