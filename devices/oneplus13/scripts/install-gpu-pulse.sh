#!/bin/bash
# install-gpu-pulse.sh: build adapter/gpu-pulse.c on the OnePlus 13 and install
# it as /usr/local/lib/omarchy-mobile/oneplus13/gpu-pulse, which the app
# launcher runs beside each app it starts (adapter/mobile.json
# "launchGpuPulse"; see the helper's header for why).
set -euo pipefail
here=$(cd "$(dirname "$0")/.." && pwd)
S=$here/out/native-probe17/arch-session/ssh
$S 'cat > /var/tmp/gpu-pulse.c' <"$here/adapter/gpu-pulse.c"
$S 'gcc -O2 -Wall -o /var/tmp/gpu-pulse /var/tmp/gpu-pulse.c -ldl &&
    install -m755 /var/tmp/gpu-pulse /usr/local/lib/omarchy-mobile/oneplus13/gpu-pulse && sync &&
    echo "installed /usr/local/lib/omarchy-mobile/oneplus13/gpu-pulse"'
