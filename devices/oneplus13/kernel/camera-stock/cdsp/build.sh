#!/bin/bash
# build.sh MATCHING_BUILT_KERNEL NEW_OUTPUT_DIRECTORY
set -euo pipefail
here=$(cd -- "$(dirname -- "$0")" && pwd)
tree=$(realpath "$1")
out=$(realpath -m "$2")
[[ ! -e $out ]] || { echo "Output already exists: $out" >&2; exit 1; }
git -C "$here" check-ignore -q "$out/Makefile"
mkdir -p "$out"
cp "$here/cdsp-probe-dt.c" "$out/"
cp "$here/cdsp-fastrpc-dt.c" "$out/"
# No -@: the boot DT has no exported symbols and every target uses a path.
dtc -I dts -O dtb -o "$out/cdsp-probe.dtbo" "$here/cdsp-probe-overlay.dts"
python3 - "$out" <<'PY'
from pathlib import Path
import sys
out = Path(sys.argv[1])
data = (out / 'cdsp-probe.dtbo').read_bytes()
lines = [', '.join(f'0x{v:02x}' for v in data[i:i+16]) for i in range(0, len(data), 16)]
(out / 'cdsp_probe_overlay.h').write_text(
    'static const unsigned char cdsp_probe_overlay[] __aligned(8) = {\n' +
    ',\n'.join(lines) + '\n};\n')
PY
printf 'obj-m += cdsp-probe-dt.o cdsp-fastrpc-dt.o\n' > "$out/Makefile"
make -C "$tree" ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- M="$out" W=1 modules
modinfo -F vermagic "$out/cdsp-probe-dt.ko"
cp "$tree/include/uapi/misc/fastrpc.h" "$out/fastrpc.h"
aarch64-linux-gnu-gcc -O2 -Wall -Wextra -Werror -static -I"$out" \
    "$here/fastrpc-capabilities.c" -o "$out/fastrpc-capabilities"
aarch64-linux-gnu-gcc -O2 -Wall -Wextra -Werror -static -pthread -I"$out" \
    "$here/fastrpc-create.c" -o "$out/fastrpc-create"
