#!/usr/bin/env python3
"""Add a private APS namespace to a generated stock linker config, on stdout."""
import pathlib
import sys

if len(sys.argv) != 2:
    raise SystemExit("usage: aps-linker-config.py STOCK_LD_CONFIG")
source = pathlib.Path(sys.argv[1]).read_text()
if "namespace.omarchy_aps." in source:
    raise SystemExit("input already contains the APS namespace")

# A configured namespace has no inherited runtime library group. Sharing only
# Bionic avoids both a duplicate libc and ART's system Binder/graphics ABI.
settings = """namespace.omarchy_aps.isolated = false
namespace.omarchy_aps.visible = true
namespace.omarchy_aps.search.paths = /odm/${LIB}:/vendor/${LIB}:/vendor/${LIB}/hw:/system/${LIB}:/system_ext/${LIB}
namespace.omarchy_aps.links = default
namespace.omarchy_aps.link.default.shared_libs = libc.so:libm.so:libdl.so:libdl_android.so"""
section = None
changed = set()
output = []
for line in source.splitlines():
    if line.startswith("["):
        section = line
    if line.startswith("additional.namespaces = ") and section in ("[system]", "[unrestricted]"):
        line += ",omarchy_aps"
        output.extend((line, settings))
        changed.add(section)
    else:
        output.append(line)
if "[system]" not in changed:
    raise SystemExit("unsupported stock linker config: no system section")
print("\n".join(output))
