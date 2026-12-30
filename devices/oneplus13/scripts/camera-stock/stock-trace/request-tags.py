#!/usr/bin/env python3
"""request-tags.py DUMP [N]: a request from `dumpsys media.camera` as the
lab probe's tag list (cam-client's CAM_PREVIEW_TAGS / CAM_CAPTURE_TAGS:
"section.name=v1:v2,..."). DUMP is a dumpsys text (plain or .gz); N picks the
Nth "Last request sent" in it (default the first, the open device's).
Only vendor tags of byte and int32 type are written (what the probe sets);
the others are listed on stderr. Standard tags come from the HAL's templates
and the probe's own code."""
import gzip
import re
import sys

path = sys.argv[1]
nth = int(sys.argv[2]) if len(sys.argv) > 2 else 1
text = (gzip.open if path.endswith('.gz') else open)(path, 'rt', errors='replace').read()
blocks = text.split('Last request sent:')
if len(blocks) <= nth:
    sys.exit('no request %d in %s' % (nth, path))
lines = blocks[nth].splitlines()
entry = re.compile(r'\s+([A-Za-z][\w.]+) \(([0-9a-f]+)\): (\w+)\[(\d+)\]')
tags, i = [], 0
while i < len(lines):
    m = entry.match(lines[i])
    if not m:
        if tags and re.match(r'\s{0,6}\S', lines[i]) and not lines[i].strip().startswith('['):
            break   # past the request's metadata
        i += 1
        continue
    name, tag, kind, count = m.group(1), int(m.group(2), 16), m.group(3), int(m.group(4))
    values, i = [], i + 1
    while i < len(lines) and lines[i].strip().startswith('['):
        values += lines[i].strip().strip('[]').split()
        i += 1
    if tag < 0x80000000:
        continue
    if kind in ('byte', 'int32') and len(values) == count and all(re.match(r'-?\d+$', v) for v in values):
        tags.append(name + '=' + ':'.join(values))
    else:
        print('skipped %s %s[%d]' % (name, kind, count), file=sys.stderr)
print(','.join(tags))
print('%d vendor tags' % len(tags), file=sys.stderr)
