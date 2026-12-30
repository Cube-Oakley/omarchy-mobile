#!/bin/bash
# Diagnostic only: build a CDSP-only copy without replacing the resident driver.
# Arguments: MATCHING_BUILT_KERNEL RESIDENT_FASTRPC_SOURCE NEW_OUTPUT_DIRECTORY
set -euo pipefail
here=$(cd -- "$(dirname -- "$0")" && pwd)
tree=$(realpath "$1")
resident=$(realpath "$2")
out=$(realpath -m "$3")
[[ ! -e $out ]] || { echo "Output already exists: $out" >&2; exit 1; }
git -C "$here" check-ignore -q "$out/Makefile"
mkdir -p "$out"
python3 - "$tree" "$resident" "$out" <<'PY'
from pathlib import Path
import re
import sys
tree, resident, out = map(Path, sys.argv[1:])
source = (tree / 'drivers/misc/fastrpc.c').read_text()
baseline = resident.read_text()
# The resident context-bank callbacks access these shared layouts. Refuse
# incompatible changes; this technique is only for the matching test kernel.
for name in ('fastrpc_channel_ctx', 'fastrpc_session_ctx', 'fastrpc_soc_data'):
    pattern = rf'struct {name} \{{.*?\n\}};'
    assert re.search(pattern, source, re.S).group() == re.search(pattern, baseline, re.S).group(), name
start = 'static int fastrpc_cb_probe('
end = 'static const struct of_device_id fastrpc_match_table'
assert source[source.index(start):source.index(end)] == baseline[baseline.index(start):baseline.index(end)]
source = source.replace('static struct platform_driver fastrpc_cb_driver =',
                        'static struct platform_driver fastrpc_cb_driver __maybe_unused =')
source = source.replace('static const struct fastrpc_soc_data kaanapali_soc_data =',
                        'static const struct fastrpc_soc_data kaanapali_soc_data __maybe_unused =')
source = source.replace('.name = "qcom,fastrpc",', '.name = "omarchy,fastrpc-cdsp-test",')
source = source.replace('{ .compatible = "qcom,kaanapali-fastrpc", .data = &kaanapali_soc_data },\n\t', '')
source = source.replace('.compatible = "qcom,fastrpc",', '.compatible = "omarchy,fastrpc-cdsp-test",')
needle = '\tdomain_id = fastrpc_get_domain_id(domain);'
assert source.count(needle) == 1
source = source.replace(needle, '\tif (strcmp(domain, "cdsp"))\n\t\treturn -ENODEV;\n\n' + needle)
a = source.index('static int fastrpc_init(void)')
b = source.index('MODULE_DESCRIPTION(', a)
source = source[:a] + '''/* Diagnostic: resident fastrpc owns unchanged context-bank callbacks. */
static int fastrpc_init(void)
{
	return register_rpmsg_driver(&fastrpc_driver);
}
module_init(fastrpc_init);
/* No unload: reboot restores the original binding and device tree. */

''' + source[b:]
(out / 'fastrpc-cdsp-test.c').write_text(source)
(out / 'Makefile').write_text('obj-m += fastrpc-cdsp-test.o\n')
PY
make -C "$tree" ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- M="$out" W=1 modules
modinfo -F vermagic "$out/fastrpc-cdsp-test.ko"
