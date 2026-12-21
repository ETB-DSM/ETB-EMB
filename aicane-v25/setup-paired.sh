#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")"
[[ $PWD == /home/elpis/aicane-v25 && $(id -un) == elpis && -t 1 ]] || { echo 'Use a private terminal as elpis in ~/aicane-v25'; exit 1; }
if pgrep -x 'aicane|hwtest' >/dev/null || systemctl is-active --quiet aicane-v24; then
  echo 'Stop old services and tests first'; exit 1
fi
if systemctl is-enabled --quiet aicane-v24; then
  echo 'To switch boot services first run: sudo systemctl disable --now aicane-v24'; exit 1
fi
for group in dialout video gpio i2c; do getent group "$group" >/dev/null; done
./selftest
systemd-analyze verify ./aicane-v25.service
if ! sudo test -s /etc/aicane-v25/phone; then
  if ! sudo test -s /etc/aicane-v24/phone; then
    echo "No registered phone. See README.md for --enroll first."; exit 1
  fi
  echo "Use the phone previously enrolled in v2.4. Confirm it below."
  previous=/etc/aicane-v24/phone
else
  previous=/etc/aicane-v25/phone
fi
address=$(sudo cat "$previous")
[[ "$address" =~ ^([A-F0-9]{2}:){5}[A-F0-9]{2}$ ]] || exit 1
LC_ALL=C bluetoothctl info "$address" | grep -E 'Name:|Bonded:' || true
LC_ALL=C bluetoothctl info "$address" | grep -E 'Bonded: yes' >/dev/null || { echo 'No matching bond. Stop.'; exit 1; }
read -rp "Is this your phone? Type YES to install: " choice
[[ "$choice" == YES ]] || exit 1
sudo install -d -m 0700 /etc/aicane-v25
if [[ "$previous" != /etc/aicane-v25/phone ]]; then
  sudo install -m 0600 "$previous" /etc/aicane-v25/phone
fi
if ! sudo test -e /etc/aicane-v25/pin; then
  sudo /usr/bin/python3 -I -c 'import os,secrets; f=os.open("/etc/aicane-v25/pin",os.O_WRONLY|os.O_CREAT|os.O_EXCL,0o600); os.write(f,("%08d" % secrets.randbelow(100000000)).encode()); os.close(f)'
fi
sudo install -m 0644 ./aicane-v25.service /etc/systemd/system/aicane-v25.service
sudo systemctl daemon-reload
sudo systemctl enable --now aicane-v25
sleep 5
systemctl is-active aicane-v25
echo "Phone PIN (private, keep for future connections)"
sudo cat /etc/aicane-v25/pin
echo
sudo journalctl -u aicane-v25 -n 15 --no-pager
