#!/bin/bash
# Run the shared client with the OnePlus 13 ultrasonic touch protocol.
# Usage: fp-client-oneplus13.sh LAB_DIR enroll|auth|list|props [ARGS...]
set -euo pipefail
dir=$(readlink -f "${1:?lab directory required}")
shift
export ENTER_KEEP="${ENTER_KEEP:+$ENTER_KEEP }TOUCH TOUCH_EVENTS BOARD_TOUCH BOARD_TOUCH_MODE BOARD_UI_READY LHBM SENSOR TOUCH_SCALE PANEL"
export TOUCH=/dev/input/touchscreen TOUCH_EVENTS=board
export BOARD_TOUCH=/sys/devices/platform/fingerprint/touch
export BOARD_TOUCH_MODE=/data/vendor/fingerprint/touch-mode
export BOARD_UI_READY=/sys/devices/platform/fingerprint/ui_ready
export LHBM= SENSOR=720,2353,111 TOUCH_SCALE=10 PANEL=1440,3168
exec bash "$dir/fp-hal-exec.sh" "$dir" /system/bin/fp-client "$@"
