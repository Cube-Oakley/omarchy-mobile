#!/usr/bin/env python3
"""wmi-log-decode.py <wmi.h> <log> [start_s]: name the WMI command or event IDs
in a qcacld debugfs WMI log (wmi_command_log, wmi_event_log, ...: "CMD ID = <hex>",
"CMD TIME = [<s>]", "CMD = <4 dwords>"), oldest first, optionally only entries
at or after start_s (seconds of uptime). <wmi.h> is ath12k's wmi.h or the
vendor fw-api wmi_unified.h (more complete)."""
import re, sys

def enum_ids(src, name, grp_macro):
    m = re.search(r'enum %s \{(.*?)\n\};' % name, src, re.S) or \
        re.search(r'typedef enum \{((?:(?!typedef enum).)*?)\}\s*%s;' % name, src, re.S)
    body = re.sub(r'/\*.*?\*/', '', m.group(1), flags=re.S)
    body = '\n'.join(l for l in body.splitlines() if not l.strip().startswith('#'))
    ids, cur = {}, -1
    for line in body.splitlines():
        line = re.sub(r'/\*.*?\*/|//.*', '', line).strip().rstrip(',')
        if not line:
            continue
        m = re.match(r'(\w+)\s*=\s*(.+)', line)
        if m:
            sym, val = m.groups()
            g = re.match(grp_macro + r'\((\w+)\)', val)
            if g:
                grp = GROUPS.get(g.group(1))
                cur = ((grp << 12) | 1) if grp is not None else cur + 1
            elif val.strip() in ids_by_name:
                cur = ids_by_name[val.strip()]
            else:
                try:
                    cur = int(val, 0)
                except ValueError:
                    cur += 1
        else:
            sym = line
            cur += 1
        ids.setdefault(cur, sym)
        ids_by_name[sym] = cur
    return ids

src = open(sys.argv[1]).read()
GROUPS = {}
grp = re.search(r'enum wmi_cmd_group \{(.*?)\};', src, re.S) or \
    re.search(r'typedef enum \{((?:(?!typedef enum).)*?)\}\s*WMI_GRP_ID;', src, re.S)
cur = -1
for line in re.sub(r'/\*.*?\*/', '', grp.group(1), flags=re.S).splitlines():
    m = re.match(r'\s*(WMI_GRP_\w+)\s*(?:=\s*(\w+))?', line)
    if not m:
        continue
    v = m.group(2)
    cur = (int(v, 0) if v[0].isdigit() else GROUPS[v]) if v else cur + 1
    GROUPS[m.group(1)] = cur
ids_by_name = {}
if 'WMI_CMD_GRP_START_ID' in src:
    cmd_names = enum_ids(src, 'WMI_CMD_ID', 'WMI_CMD_GRP_START_ID')
    event_names = enum_ids(src, 'WMI_EVT_ID', 'WMI_EVT_GRP_START_ID')
else:
    cmd_names = enum_ids(src, 'wmi_tlv_cmd_id', 'WMI_TLV_CMD')
    event_names = enum_ids(src, 'wmi_tlv_event_id', 'WMI_TLV_EV')
start = float(sys.argv[3]) if len(sys.argv) > 3 else 0
text = open(sys.argv[2]).read()
entries = re.findall(r'(CMD|Event) ID = ([0-9a-fA-F]+)\s*\n\s*\w+ TIME = \[([0-9.]+)\]\s*\n\s*\w+ = ([^\n]*)', text)
for kind, cid, t, data in sorted(entries, key=lambda e: float(e[2])):
    names = event_names if kind == 'Event' else cmd_names
    if float(t) < start:
        continue
    i = int(cid, 16)
    print(f'{float(t):11.6f} {i:#07x} {names.get(i, "?"):45s} {data.strip()}')
