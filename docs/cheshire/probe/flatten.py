#!/usr/bin/env python3
import os
import re
import sys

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
