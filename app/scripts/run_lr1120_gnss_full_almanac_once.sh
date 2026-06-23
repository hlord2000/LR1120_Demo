#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
APP_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"

FULL_ALMANAC_FILE="${FULL_ALMANAC_FILE:-}"
FULL_ALMANAC_BIN="${FULL_ALMANAC_BIN:-}"
ALMANAC_OUTPUT_PREFIX="${ALMANAC_OUTPUT_PREFIX:-/tmp/lr1120_full_almanac}"
SERVICE_CONF="$(mktemp /tmp/lr1120_gnss_full_almanac.XXXXXX.conf)"

trap 'rm -f "${SERVICE_CONF}"' EXIT

cd "${APP_DIR}"

if [ -n "${FULL_ALMANAC_FILE}" ] && [ -n "${FULL_ALMANAC_BIN}" ]; then
	echo "Set only one of FULL_ALMANAC_FILE or FULL_ALMANAC_BIN" >&2
	exit 1
fi

if [ -n "${FULL_ALMANAC_FILE}" ]; then
	python3 "${SCRIPT_DIR}/make_lr1120_gnss_service_conf.py" \
		--full-almanac-file "${FULL_ALMANAC_FILE}" \
		--full-almanac-header src/lr1120_full_almanac.inc \
		-o "${SERVICE_CONF}"
elif [ -n "${FULL_ALMANAC_BIN}" ]; then
	python3 "${SCRIPT_DIR}/make_lr1120_gnss_service_conf.py" \
		--full-almanac-bin "${FULL_ALMANAC_BIN}" \
		--full-almanac-header src/lr1120_full_almanac.inc \
		-o "${SERVICE_CONF}"
else
	if [ -z "${TRAXMATE_TOKEN:-}" ]; then
		echo "Set TRAXMATE_TOKEN, FULL_ALMANAC_FILE, or FULL_ALMANAC_BIN" >&2
		exit 1
	fi

	GPS_TIME="$(python3 "${SCRIPT_DIR}/capture_lr1120_gnss.py" --print-gps-time)"
	python3 "${SCRIPT_DIR}/fetch_lr1120_full_almanac.py" \
		--gps-time "${GPS_TIME}" \
		-o "${ALMANAC_OUTPUT_PREFIX}"
	python3 "${SCRIPT_DIR}/make_lr1120_gnss_service_conf.py" \
		--full-almanac-bin "${ALMANAC_OUTPUT_PREFIX}.bin" \
		--full-almanac-header src/lr1120_full_almanac.inc \
		-o "${SERVICE_CONF}"
fi

echo "Generated ${SERVICE_CONF}"
EXTRA_GNSS_CONF_FILES="${SERVICE_CONF}" "${SCRIPT_DIR}/run_lr1120_gnss_once.sh"
