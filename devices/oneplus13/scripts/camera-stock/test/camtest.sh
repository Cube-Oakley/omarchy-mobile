#!/bin/bash
# camtest.sh start|stop|shot NAME (phone, dev harness): Omarchy Camera from
# /tmp/camtest/shell.qml (its QML beside it) with the plugin built in the
# harness (claude-v1/imports, before the installed one) and the harness
# bridge, for tests driven over the app's IPC (quickshell ipc -p
# /tmp/camtest/shell.qml call camera ...). Run it through as-shell.sh, so the
# app has the session's environment (Hyprland, Wayland). Screenshots in
# /tmp/camtest/NAME.png (the lock screen while the phone is locked).
cp=/root/op13-dev/cdsp-probe-20261016
export XDG_RUNTIME_DIR=/run/user/0 WAYLAND_DISPLAY=wayland-1
case $1 in
start)
	pgrep -f "^quickshell -n -p /tmp/camtest/shell.qml" >/dev/null && exit 0
	# Its own settings (not the owner's camera.json), with the owner's
	# permission grants
	rm -rf /tmp/camtest/state/omarchy-mobile/grants; mkdir -p /tmp/camtest/state/omarchy-mobile
	cp -a /root/.local/state/omarchy-mobile/grants /tmp/camtest/state/omarchy-mobile/
	setsid bash "$cp/native-aps-v2/handoff-bridge-v2.sh" > /tmp/camtest/bridge.log 2>&1 < /dev/null &
	echo $! > /tmp/camtest/bridge.pid
	for i in $(seq 50); do [[ -S /run/cam-hal/omarchy/aps-handoff-v2.sock ]] && break; sleep 0.1; done
	APS_OVERLAP_INIT=1 APS_SHARED_RAW=1 APS_SESSION_FIRST=1 APS_REFRESH_DECISION=1 APS_SHARED_WORKER=1 \
	HOME=/root XDG_STATE_HOME=/tmp/camtest/state OMARCHY_CAMERA_IGNORE_SCREEN=${OMARCHY_CAMERA_IGNORE_SCREEN:-1} OMARCHY_CAMERA_APS_LIVE_PREVIEW=1 OMARCHY_CAMERA_APS_SESSION=1 OMARCHY_CAMERA_APS_PREWARM=1 \
	APS_KEEP_JOBS=1 APS_PIPELINE=1 APS_FAST_SHUTTER=1 APS_DRM_ASYNC_SUBMIT=1 APS_CL_COHERENT_IMPORT=1 \
	APS_FULLSIZE_RAW=1 APS_ANY_LENS=1 APS_ANY_LENS_TELE=1 \
	OMARCHY_CAMERA_BRIDGE=/run/cam-hal/omarchy/aps-handoff-v2.sock \
	OMARCHY_CAMERA_APS_SUPERVISOR=$cp/claude-helpers-v1/aps-photo-supervisor.py \
	QML_IMPORT_PATH=$cp/claude-v1/imports:/root/.local/share/omarchy-mobile/qml QML2_IMPORT_PATH=$cp/claude-v1/imports:/root/.local/share/omarchy-mobile/qml LD_LIBRARY_PATH=/opt/oneplus13-mesa/lib GBM_BACKENDS_PATH=/opt/oneplus13-mesa/lib/gbm \
	QT_FORCE_STDERR_LOGGING=1 \
	setsid quickshell -n -p /tmp/camtest/shell.qml > /tmp/camtest/app.log 2>&1 < /dev/null &
	echo started;;
stop)
	pkill -f "^quickshell -n -p /tmp/camtest/shell.qml"
	sleep 2
	# The stock session's teardown done before anything opens a camera again
	# (an open during a close times out and aborts the provider)
	for i in $(seq 75); do pgrep -f "aps-photo-supervisor.py|/cam-aps-burst" >/dev/null || break; sleep 0.2; done
	[[ -f /tmp/camtest/bridge.pid ]] && kill -TERM -- -$(cat /tmp/camtest/bridge.pid) 2>/dev/null
	echo stopped;;
shot)
	grim -s 0.35 /tmp/camtest/$2.png && echo /tmp/camtest/$2.png;;
esac
