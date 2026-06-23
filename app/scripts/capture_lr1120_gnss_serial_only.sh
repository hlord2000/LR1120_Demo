#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
APP_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"

LR1120_JLINK_SERIAL="${LR1120_JLINK_SERIAL:-001051228545}"
LR1120_SERIAL_PORT="${LR1120_SERIAL_PORT:-/dev/serial/by-id/usb-SEGGER_J-Link_${LR1120_JLINK_SERIAL}-if00}"
CAPTURE_SECONDS="${CAPTURE_SECONDS:-7200}"
BAUDRATE="${BAUDRATE:-115200}"

CAPTURE_DIR="${APP_DIR}/captures"
mkdir -p "${CAPTURE_DIR}"
STAMP="$(date +%Y%m%d_%H%M%S)"
LOG="${CAPTURE_DIR}/lr1120_gnss_serial_${STAMP}_console.log"

echo "Capturing ${LR1120_SERIAL_PORT} @ ${BAUDRATE} to ${LOG}"
echo "This does not build, flash, or reset. Firmware must already be running."

LR1120_SERIAL_PORT="${LR1120_SERIAL_PORT}" \
CAPTURE_SECONDS="${CAPTURE_SECONDS}" \
BAUDRATE="${BAUDRATE}" \
python3 - <<'PY' | tee "${LOG}"
import os
import time

try:
    import serial
except ImportError as exc:
    raise SystemExit("pyserial is required: python3 -m pip install pyserial") from exc

port = os.environ["LR1120_SERIAL_PORT"]
baudrate = int(os.environ["BAUDRATE"])
capture_seconds = float(os.environ["CAPTURE_SECONDS"])
deadline = time.monotonic() + capture_seconds

print(f"Opening serial port: {port} @ {baudrate}")
with serial.Serial(port, baudrate=baudrate, timeout=0.2) as ser:
    while time.monotonic() < deadline:
        raw = ser.readline()
        if raw:
            print(raw.decode(errors="replace"), end="")
PY

python3 "${SCRIPT_DIR}/capture_lr1120_gnss.py" \
	--input "${LOG}" \
	--output-dir "${CAPTURE_DIR}" \
	--prefix lr1120_gnss_serial
