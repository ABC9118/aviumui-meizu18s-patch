#!/system/bin/sh
# Avium vibhal takeover helper (run as root)
#   takeover.sh               -> stop QC vibrator HAL, start avium vibhal
#   takeover.sh restart-zygote-> same, then soft reboot so framework rebinds the HAL
BIN=/data/adb/vibhal/vibhal-arm64
LOG=/data/adb/vibhal/vibhal.log

setprop ctl.stop vendor.qti.vibrator 2>/dev/null
setprop ctl.stop vendor.qti.hardware.vibrator.service 2>/dev/null
sleep 1

pkill -f vibhal-arm64 2>/dev/null
sleep 0.3

if [ ! -x "$BIN" ]; then
  echo "missing $BIN"
  exit 1
fi

nohup "$BIN" >> "$LOG" 2>&1 &
sleep 1

echo "--- vibrator services ---"
service list 2>/dev/null | grep -i vibrator
echo "--- hal log ---"
tail -n 5 "$LOG" 2>/dev/null

if [ "$1" = "restart-zygote" ]; then
  echo "restarting zygote"
  setprop ctl.restart zygote
fi
