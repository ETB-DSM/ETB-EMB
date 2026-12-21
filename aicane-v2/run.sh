#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")"
if [[ $(uname -m) != aarch64 || $(getconf LONG_BIT) != 64 ]]; then
  echo "Needs a 64-bit ARM Linux system"; exit 1
fi
if pgrep -x 'aicane|hwtest' >/dev/null; then
  echo "Already running. Check: ps -C aicane,hwtest -o pid,args"; exit 1
fi
exec 9< ./run.sh
flock -n 9 || { echo "A second launch was blocked"; exit 1; }
if ! /usr/bin/python3 -B -c 'import dbus; from gi.repository import GLib'; then
  echo "Install bluez python3-dbus python3-gi"; exit 1
fi
if [[ "${1:-}" != "--paired" ]]; then
  ./selftest
fi
exec /usr/bin/python3 -Bu ble/live.py "$@"
