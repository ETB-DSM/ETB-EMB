#!/usr/bin/env bash
# Read-only inspection. No settings are changed.
set -u
printf 'Architecture: '; uname -m
printf 'Userland bits: '; getconf LONG_BIT
printf 'Kernel: '; uname -r
printf 'C library: '; getconf GNU_LIBC_VERSION
printf '\nDevices (missing entries must be investigated):\n'
for device in /dev/i2c-1 /dev/serial0 /dev/gpiochip0 /dev/video0; do
    ls -l "$device" 2>/dev/null || printf 'missing: %s\n' "$device"
done
if command -v v4l2-ctl >/dev/null; then v4l2-ctl --list-devices; fi
if command -v timedatectl >/dev/null; then timedatectl status; fi
if command -v vcgencmd >/dev/null; then vcgencmd get_throttled; fi
