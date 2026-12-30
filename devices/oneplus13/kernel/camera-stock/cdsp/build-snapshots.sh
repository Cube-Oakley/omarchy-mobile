#!/bin/bash
# Exact diagnostic kernel + loaded driver source, output must be private.
set -euo pipefail
[[ $# == 3 ]] || { echo "usage: $0 BUILT_PROBE21_KERNEL SIGNAL_DRIVER_SOURCE NEW_OUT" >&2; exit 2; }
here=$(cd -- "$(dirname -- "$0")" && pwd)
tree=$(realpath "$1")
driver=$(realpath "$2")
out=$(realpath -m "$3")
[[ ! -e $out ]] || { echo "Output exists: $out" >&2; exit 1; }
git -C "$here" check-ignore -q "$out/Makefile"
python3 - "$tree" "$driver" "$out" <<'PY'
from pathlib import Path
import hashlib, re, sys
tree, driver, out = map(Path, sys.argv[1:])
source = driver.read_bytes()
drivers = {
 '1383f7b57c134c04d28429af2ec066488a4570be0c4da0f09292db1c34561702': 'omarchy,fastrpc-cdsp-signal',
 'cf1d11a1086f3d7213842a305a0d5404b9d1b740fac3c4718558eb25c8395f42': 'omarchy,fastrpc-cdsp-release',
}
driver_name = drivers[hashlib.sha256(source).hexdigest()]
assert '"7.3.0-rc2-omarchy-oneplus13-probe21"' in (tree/'include/generated/utsrelease.h').read_text()
assert 'struct iommu_dma_cookie {\n\tstruct iova_domain iovad;' in (tree/'drivers/iommu/dma-iommu.c').read_text()
s = source.decode()
names = ('fastrpc_msg', 'fastrpc_invoke_ctx', 'fastrpc_session_ctx', 'fastrpc_channel_ctx', 'fastrpc_user')
constants = ('FASTRPC_MAX_VMIDS', 'FASTRPC_MAX_SESSIONS', 'FASTRPC_MAX_DSP_ATTRIBUTES', 'FASTRPC_SIGNAL_COUNT', 'FASTRPC_SIGNAL_GROUP', 'FASTRPC_SIGNAL_GROUPS')
header = '\n'.join(re.search(r'^#define '+name+r'\s+.*$',s,re.M)[0] for name in constants)
header += '\n' + '\n'.join(re.search(r'struct '+name+r' \{.*?\n\};',s,re.S)[0] for name in names) + '\n'
header += '#define APS_SNAPSHOT_DRIVER "' + driver_name + '"\n'
out.mkdir()
(out/'fastrpc-layout.h').write_text(header)
(out/'Makefile').write_text('obj-m += aps-iova-snapshot.o aps-fastrpc-snapshot.o aps-fastrpc-reap.o\n')
PY
cp "$here/aps-iova-snapshot.c" "$here/aps-fastrpc-snapshot.c" "$here/aps-fastrpc-reap.c" "$out/"
make -C "$tree" ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- M="$out" W=1 modules
