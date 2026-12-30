#!/bin/bash
# Reproduce the tested CDSP-only last-close fix from the patched probe21 tree.
# This builds files only. Select the new driver only while CDSP is offline.
set -euo pipefail
[[ $# == 2 || $# == 3 ]] || {
    echo "usage: $0 BUILT_KERNEL [LEGACY_SIGNAL_DRIVER] NEW_OUT" >&2
    exit 2
}
here=$(cd -- "$(dirname -- "$0")" && pwd)
tree=$(realpath "$1")
out=$(realpath -m "${!#}")
[[ ! -e $out ]] || { echo "Output exists: $out" >&2; exit 1; }
git -C "$here" check-ignore -q "$out/Makefile" || {
    echo "Use an ignored output directory under devices/oneplus13/out/" >&2
    exit 1
}
if (( $# == 2 )); then
    # Rebuild from published Linux sources and the six kernel/fastrpc patches.
    driver=$tree/drivers/misc/fastrpc.c
    expected=c8457b3fe41c5150f329043c228eed99ff3106d58ec66d7f95b9ce021be2e774
    changes=$here/cdsp-only.patch
else
    # Historical invocation for developers who still have the probe source.
    driver=$(realpath "$2")
    expected=1383f7b57c134c04d28429af2ec066488a4570be0c4da0f09292db1c34561702
    changes=$here/../../fastrpc/0006-release-interrupted-contexts.patch
fi
read -r hash _ < <(sha256sum "$driver")
[[ $hash == "$expected" ]] || {
    echo "Wrong FastRPC source. Check v7.3-rc2 and kernel/fastrpc/0001 through 0006." >&2
    exit 1
}
read -r header_sha256 _ < <(sha256sum "$tree/include/uapi/misc/fastrpc.h")
[[ $header_sha256 == e67c7c85e392b866ab077c5461d6e215b01c0b52810029ad942f106d727c13a5 ]] || {
    echo "Unexpected FastRPC UAPI. Check kernel/fastrpc/0005." >&2
    exit 1
}
mkdir -p "$out"
patch --batch --silent --fuzz=0 --output "$out/fastrpc-cdsp-release.c" "$driver" "$changes"
python3 - "$driver" "$out/fastrpc-cdsp-release.c" <<'PY'
from pathlib import Path
import hashlib, re, sys
original, target = map(Path, sys.argv[1:])
before, after = original.read_text(), target.read_text()
for name in ('fastrpc_channel_ctx', 'fastrpc_session_ctx', 'fastrpc_soc_data'):
    pattern = rf'struct {name} \{{.*?\n\}};'
    assert re.search(pattern, before, re.S)[0] == re.search(pattern, after, re.S)[0]
start, end = 'static int fastrpc_cb_probe(', 'static const struct of_device_id fastrpc_match_table'
assert before[before.index(start):before.index(end)] == after[after.index(start):after.index(end)]
after = after.replace('omarchy,fastrpc-cdsp-signal', 'omarchy,fastrpc-cdsp-release')
if hashlib.sha256(after.encode()).hexdigest() != 'cf1d11a1086f3d7213842a305a0d5404b9d1b740fac3c4718558eb25c8395f42':
    raise SystemExit('The generated CDSP driver differs from the tested source')
target.write_text(after)
PY
cp "$here/cdsp-release-select.c" "$out/"
printf 'obj-m += fastrpc-cdsp-release.o cdsp-release-select.o\n' > "$out/Makefile"
make -C "$tree" ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- M="$out" W=1 modules
