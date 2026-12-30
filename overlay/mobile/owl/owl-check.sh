#!/bin/bash
# owl-check, as omalauncher's (github.com/SimonSchubert/omalauncher, MIT: LICENSE-omalauncher) for the coding agents
# that write widgets: the same usage and output. omalauncher asks the running launcher; Omarchy Mobile draws each
# file itself, in an offscreen Quickshell running the home screen's OWL renderer (apps/owl/check.qml) with live
# data, and writes the pictures where omalauncher's go (.preview/<file>.png and .screen.png).
set -u
dir="$HOME/.config/omalauncher/widgets"
check="${XDG_CONFIG_HOME:-$HOME/.config}/quickshell/omarchy-mobile-apps/owl/check.qml"
# Quickshell itself, never a wrapper earlier on PATH: one on the owner's
# laptop cleared instance directories it took for stale and removed the
# desktop shell's IPC socket (October 20; omarchy-menu stopped answering).
qs=/usr/bin/quickshell
[[ -x $qs ]] || qs=quickshell

if [ $# -eq 0 ] || [ "$1" = -h ] || [ "$1" = --help ]; then
  cat >&2 <<EOF
usage: owl-check <file.owl>...

Prints each file's errors and the path of a PNG of it, drawn with live
data: a widget's tile at its size on the home screen (and its screen { },
if it has one), an app's, a panel's or a face's view at the phone's size.
Exits 1 if a file doesn't compile or reports problems.
EOF
  exit 2
fi
if [ ! -f "$check" ]; then
  echo "owl-check: the OWL renderer isn't installed ($check)" >&2
  exit 2
fi

status=0
for arg in "$@"; do
  f=$(realpath -- "$arg" 2>/dev/null)
  if [ -z "$f" ] || [ ! -f "$f" ]; then
    echo "$arg: no such file"
    status=1
    continue
  fi
  name=$(basename -- "$f")
  if [ "$(dirname -- "$f")" != "$(realpath -- "$dir")" ] || [[ $name != *.owl ]] || [[ $name == .* ]]; then
    echo "$arg: the launcher only loads *.owl files directly in $dir"
    status=1
    continue
  fi
  mkdir -p "$dir/.preview"
  rm -f "$dir/.preview/$name.png" "$dir/.preview/$name.screen.png"
  # Its own Quickshell, off the screen and away from the compositor; the widget's commands see the session's
  # environment otherwise, as on home.
  out=$(env -u WAYLAND_DISPLAY -u HYPRLAND_INSTANCE_SIGNATURE -u DISPLAY -u QT_QPA_PLATFORMTHEME -u QT_STYLE_OVERRIDE \
        QT_QPA_PLATFORM=offscreen \
        QT_QUICK_BACKEND=software OWL_CHECK_FILE="$f" OWL_CHECK_OUT="$dir/.preview" \
        timeout 40 "$qs" --no-color -p "$check" 2>&1 | sed -n 's/.*OWL_CHECK //p')
  result=$(printf '%s\n' "$out" | sed -n 's/^result //p' | head -1)
  case $result in
    ok) ;;
    error*)
      echo "$name: doesn't compile"
      printf '%s\n' "$out" | sed -n 's/^problem /  /p'
      status=1
      continue
      ;;
    *)
      echo "$name: the renderer didn't answer; run owl-check again"
      status=1
      continue
      ;;
  esac
  echo "$name: compiles"
  if line=$(printf '%s\n' "$out" | grep -m1 '^preview '); then
    read -r _ cells px <<<"$line"
    echo "  preview: $dir/.preview/$name.png ($cells cells, $px px, with live data); look at it to check the layout"
  elif line=$(printf '%s\n' "$out" | grep -m1 '^view '); then
    read -r _ px <<<"$line"
    echo "  screen: $dir/.preview/$name.png ($px px, full screen, with live data); look at it to check the layout"
  fi
  if line=$(printf '%s\n' "$out" | grep -m1 '^screen '); then
    read -r _ px <<<"$line"
    echo "  screen: $dir/.preview/$name.screen.png ($px px, opened full screen, with live data); look at it to check the layout"
  fi
  # Problems while running: values that failed to evaluate, commands that failed.
  problems=$(printf '%s\n' "$out" | sed -n 's/^problem //p')
  if [ -n "$problems" ]; then
    printf '%s\n' "$problems" | sed 's/^/  /'
    printf '%s\n' "$problems" | grep -qv '^warning:' && status=1
  fi
done
exit $status
