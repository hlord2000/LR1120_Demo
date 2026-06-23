#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"

ZEPHYR_DIR="${ZEPHYR_DIR:?Set ZEPHYR_DIR to the Zephyr checkout to diff}"
NCS_ZEPHYR_PATCH_DIR="${NCS_ZEPHYR_PATCH_DIR:-}"

PATCH_NAME="drivers-lora-lr11xx-Add-LR1120-raw-GNSS-geolocation-support.patch"
PATCH_FILE="${SCRIPT_DIR}/patches/${PATCH_NAME}"
INSTALLED_PATCH_FILE="${NCS_ZEPHYR_PATCH_DIR:+${NCS_ZEPHYR_PATCH_DIR}/patches/${PATCH_NAME}}"
PROJECT_PATCHES_YML="${SCRIPT_DIR}/patches.yml"
INSTALLED_PATCHES_YML="${NCS_ZEPHYR_PATCH_DIR:+${NCS_ZEPHYR_PATCH_DIR}/patches.yml}"

FILES=(
	drivers/mfd/CMakeLists.txt
	drivers/mfd/Kconfig
	drivers/mfd/Kconfig.lr11xx
	drivers/mfd/mfd_lr11xx.c
	drivers/lora/native/lr11xx/CMakeLists.txt
	drivers/lora/native/lr11xx/Kconfig
	drivers/lora/native/lr11xx/lr11xx.c
	drivers/lora/native/lr11xx/lr11xx.h
	drivers/lora/native/lr11xx/lr11xx_gnss.c
	drivers/lora/native/lr11xx/lr11xx_gnss_dev.c
	dts/bindings/gnss/semtech,lr11xx-gnss.yaml
	dts/bindings/lora/semtech,lr1120.yaml
	include/zephyr/drivers/lora/lr11xx_gnss.h
	include/zephyr/drivers/mfd/lr11xx.h
)

NEW_FILES=(
	drivers/mfd/Kconfig.lr11xx
	drivers/mfd/mfd_lr11xx.c
	drivers/lora/native/lr11xx/lr11xx_gnss.c
	drivers/lora/native/lr11xx/lr11xx_gnss_dev.c
	dts/bindings/gnss/semtech,lr11xx-gnss.yaml
	include/zephyr/drivers/lora/lr11xx_gnss.h
	include/zephyr/drivers/mfd/lr11xx.h
)

restore_staging() {
	/usr/bin/git -C "${ZEPHYR_DIR}" restore --staged -- "${NEW_FILES[@]}" >/dev/null 2>&1 || true
}

trap restore_staging EXIT

mkdir -p "$(dirname "${PATCH_FILE}")"
if [ -n "${INSTALLED_PATCH_FILE}" ]; then
	mkdir -p "$(dirname "${INSTALLED_PATCH_FILE}")"
fi

for path in "${FILES[@]}"; do
	if [ ! -e "${ZEPHYR_DIR}/${path}" ]; then
		echo "Missing expected Zephyr file: ${ZEPHYR_DIR}/${path}" >&2
		exit 1
	fi
done

# Mark new files as intent-to-add so git diff emits full file additions.
/usr/bin/git -C "${ZEPHYR_DIR}" add -N -- "${NEW_FILES[@]}"

{
	cat <<'HEADER'
From 0000000000000000000000000000000000000000 Mon Sep 17 00:00:00 2001
From: Codex <codex@local>
Date: Mon, 22 Jun 2026 00:00:00 -0400
Subject: [PATCH] drivers: lora: lr11xx: add LR1120 raw GNSS geolocation API

Port the Semtech LR11xx GNSS/geolocation command surface used by the USP
geolocation flow into the native LR11xx driver.

The LR1120 GNSS block returns Semtech raw solver/status payloads rather
than local fixes or NMEA sentences, so expose this as an LR11xx-specific
raw geolocation API. Add an LR11xx MFD helper so GNSS can be represented
as a child function of the shared LR11xx radio while keeping the existing
native LoRa driver parent path intact.

Signed-off-by: Codex <codex@local>
---
HEADER
	/usr/bin/git -C "${ZEPHYR_DIR}" diff -- "${FILES[@]}"
} >"${PATCH_FILE}"

for path in "${NEW_FILES[@]}"; do
	if ! /usr/bin/grep -q "^diff --git a/${path} b/${path}$" "${PATCH_FILE}"; then
		echo "Patch is missing expected added file: ${path}" >&2
		exit 1
	fi
done

if [ -n "${INSTALLED_PATCH_FILE}" ]; then
	/bin/cp "${PATCH_FILE}" "${INSTALLED_PATCH_FILE}"
fi

SHA256="$(
	/usr/bin/sha256sum "${PATCH_FILE}" | /usr/bin/awk '{print $1}'
)"

/usr/bin/perl -0pi -e \
	"s/(path: ${PATCH_NAME}\\n  sha256sum: )[0-9a-f]+/\${1}${SHA256}/g" \
	"${PROJECT_PATCHES_YML}"

if [ -n "${INSTALLED_PATCHES_YML}" ] && [ -f "${INSTALLED_PATCHES_YML}" ]; then
	/usr/bin/perl -0pi -e \
		"s/(path: ${PATCH_NAME}\\n  sha256sum: )[0-9a-f]+/\${1}${SHA256}/g" \
		"${INSTALLED_PATCHES_YML}"
fi

echo "Updated ${PATCH_NAME}"
echo "sha256sum: ${SHA256}"
