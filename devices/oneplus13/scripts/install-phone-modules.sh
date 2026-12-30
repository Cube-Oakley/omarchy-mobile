#!/bin/bash
# install-phone-modules.sh SYSTEM_MAP MODULE.ko...: install modules into the
# phone's private module tree (/opt/oneplus13-audio/root), in-tree ones at
# their path in the kernel tree and our own under extra/, then depmod
# against the running image's System.map and refresh the tree's SHA256SUMS.
# The previous copies are kept in /root/op13-dev/modules-before/. The
# modules load by hand (modprobe -d).
set -euo pipefail
here=$(cd "$(dirname "$0")/.." && pwd)
K=${K:-$here/out/linux-op13}    # the running image's tree (K=... to choose)
S=$here/out/native-probe17/arch-session/ssh
rel=$(cat "$K/include/config/kernel.release")
map=$1; shift
paths=()
for ko in "$@"; do
    name=$(basename "$ko")
    rel_path=$(cd "$K" && find drivers sound net -name "$name" -print -quit)
    # Our own modules (kernel/controls, kernel/fingerprint...) go to extra/.
    dest=extra/$name
    [[ -n $rel_path ]] && dest=kernel/$rel_path
    [[ $(modinfo -F vermagic "$ko" | cut -d' ' -f1) == "$rel" ]] || { echo "$name: not built for $rel" >&2; exit 1; }
    $S "cat > /root/op13-dev/$name" < "$ko"
    paths+=("$dest")
done
$S 'cat > /root/op13-dev/System.map-install' < "$map"
timeout 120 $S "set -e; cd /opt/oneplus13-audio; sha256sum --quiet -c SHA256SUMS
R=root/lib/modules/$rel; mkdir -p /root/op13-dev/modules-before
for p in ${paths[*]}; do
    [ -f \$R/\$p ] && cp \$R/\$p /root/op13-dev/modules-before/
    mkdir -p \$R/\$(dirname \$p); install -m644 /root/op13-dev/\$(basename \$p) \$R/\$p
done
depmod -b /opt/oneplus13-audio/root -e -F /root/op13-dev/System.map-install $rel 2>&1 | head
{ awk '{print \$2}' SHA256SUMS; for p in ${paths[*]}; do echo ./\$R/\$p; done; } | sort -u | xargs sha256sum > SHA256SUMS.new
mv SHA256SUMS.new SHA256SUMS; sha256sum --quiet -c SHA256SUMS && echo modules-installed; sync"
