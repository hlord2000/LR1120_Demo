#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
APP_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"

NCS_SDK_DIR="${NCS_SDK_DIR:?Set NCS_SDK_DIR to your NCS workspace root}"
NCS_TOOLCHAINS_DIR="${NCS_TOOLCHAINS_DIR:?Set NCS_TOOLCHAINS_DIR to your NCS toolchains root}"
BOARD="${BOARD:-nrf9151dk/nrf9151}"
OVERLAY="${OVERLAY:-boards/nrf9151dk_nrf9151_lr1120.overlay}"
LR1120_JLINK_SERIAL="${LR1120_JLINK_SERIAL:?Set LR1120_JLINK_SERIAL to the target J-Link serial}"
LR1120_SERIAL_PORT="${LR1120_SERIAL_PORT:?Set LR1120_SERIAL_PORT to the target UART device path}"
CAPTURE_SECONDS="${CAPTURE_SECONDS:-260}"
RESET_DELAY="${RESET_DELAY:-0.3}"
EXTRA_GNSS_CONF_FILES="${EXTRA_GNSS_CONF_FILES:-}"
GNSS_CONSTELLATIONS="${GNSS_CONSTELLATIONS:-}"
WAIT_FOR_ALMANAC_SUBFRAME="${WAIT_FOR_ALMANAC_SUBFRAME:-0}"
ALMANAC_WAIT_LIMIT_MS="${ALMANAC_WAIT_LIMIT_MS:-900000}"

for sdk_dir in "${NCS_TOOLCHAINS_DIR}"/toolchains/*/opt/zephyr-sdk; do
	if [ -f "${sdk_dir}/cmake/Zephyr-sdkConfig.cmake" ]; then
		export ZEPHYR_SDK_INSTALL_DIR="${sdk_dir}"
		break
	fi
done

if [ -z "${ZEPHYR_SDK_INSTALL_DIR:-}" ] &&
	[ -f "${NCS_TOOLCHAINS_DIR}/cmake/Zephyr-sdkConfig.cmake" ]; then
	export ZEPHYR_SDK_INSTALL_DIR="${NCS_TOOLCHAINS_DIR}"
fi

if [ -z "${ZEPHYR_SDK_INSTALL_DIR:-}" ]; then
	echo "Error: could not locate Zephyr SDK under ${NCS_TOOLCHAINS_DIR}" >&2
	exit 1
fi

source "${NCS_SDK_DIR}/.venv/bin/activate"
source "${NCS_SDK_DIR}/zephyr/zephyr-env.sh"

GPS_TIME="$(python3 "${SCRIPT_DIR}/capture_lr1120_gnss.py" --print-gps-time)"
EXTRA_CONF="$(mktemp /tmp/lr1120_gnss_once.XXXXXX.conf)"
trap 'rm -f "${EXTRA_CONF}"' EXIT

cat >"${EXTRA_CONF}" <<EOF
CONFIG_APP_LR1120_GNSS_SET_TIME=y
CONFIG_APP_LR1120_GNSS_GPS_TIME=${GPS_TIME}
CONFIG_APP_LR1120_GNSS_TIME_ACCURACY_MS=1000
CONFIG_APP_LR1120_GNSS_ALMANAC_UPDATE_FROM_SAT=y
CONFIG_APP_LR1120_GNSS_PERIODIC=y
CONFIG_APP_LR1120_GNSS_MAX_CYCLES=1
EOF

if [ -n "${GNSS_CONSTELLATIONS}" ]; then
	cat >>"${EXTRA_CONF}" <<EOF
CONFIG_APP_LR1120_GNSS_CONSTELLATIONS_OVERRIDE=${GNSS_CONSTELLATIONS}
EOF
fi

if [ "${WAIT_FOR_ALMANAC_SUBFRAME}" = "1" ]; then
	cat >>"${EXTRA_CONF}" <<EOF
CONFIG_APP_LR1120_GNSS_WAIT_FOR_ALMANAC_SUBFRAME=y
CONFIG_APP_LR1120_GNSS_ALMANAC_SUBFRAME_WAIT_LIMIT_MS=${ALMANAC_WAIT_LIMIT_MS}
EOF
fi

cd "${APP_DIR}"
EXTRA_CONF_LIST="gnss.conf;${EXTRA_CONF}"
if [ -n "${EXTRA_GNSS_CONF_FILES}" ]; then
	EXTRA_CONF_LIST="${EXTRA_CONF_LIST};${EXTRA_GNSS_CONF_FILES}"
fi

west build -p always -b "${BOARD}" . -- \
	-DEXTRA_CONF_FILE="${EXTRA_CONF_LIST}" \
	-DDTC_OVERLAY_FILE="${OVERLAY}"

west flash --no-rebuild --dev-id "${LR1120_JLINK_SERIAL}"

CAPTURE_DIR="${APP_DIR}/captures"
mkdir -p "${CAPTURE_DIR}"
STAMP="$(date +%Y%m%d_%H%M%S)"
LOG="${CAPTURE_DIR}/lr1120_gnss_once_${STAMP}_console.log"

echo "Capturing ${LR1120_SERIAL_PORT} to ${LOG}"
LR1120_SERIAL_PORT="${LR1120_SERIAL_PORT}" \
LR1120_JLINK_SERIAL="${LR1120_JLINK_SERIAL}" \
CAPTURE_SECONDS="${CAPTURE_SECONDS}" \
RESET_DELAY="${RESET_DELAY}" \
python3 - <<'PY' | tee "${LOG}"
import os
import subprocess
import threading
import time

try:
    import serial
except ImportError as exc:
    raise SystemExit("pyserial is required in the active Python environment") from exc

port = os.environ["LR1120_SERIAL_PORT"]
serial_number = os.environ["LR1120_JLINK_SERIAL"]
capture_seconds = float(os.environ["CAPTURE_SECONDS"])
reset_delay = float(os.environ["RESET_DELAY"])
ready = threading.Event()


def reset_board() -> None:
    ready.wait()
    time.sleep(reset_delay)
    subprocess.run(
        [
            "nrfutil",
            "device",
            "reset",
            "--serial-number",
            serial_number,
            "--core",
            "Application",
        ],
        check=False,
    )


threading.Thread(target=reset_board, daemon=True).start()
deadline = time.monotonic() + capture_seconds

print(f"Opening serial port: {port} @ 115200")
with serial.Serial(port, baudrate=115200, timeout=0.2) as ser:
    ready.set()
    while time.monotonic() < deadline:
        raw = ser.readline()
        if not raw:
            continue
        line = raw.decode(errors="replace")
        print(line, end="")
        if "LR1120_GNSS_CYCLE_DONE" in line:
            break
PY

python3 "${SCRIPT_DIR}/capture_lr1120_gnss.py" \
	--input "${LOG}" \
	--output-dir "${CAPTURE_DIR}" \
	--prefix lr1120_gnss_once
