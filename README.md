# LR1120 Native Driver Demo

This workspace demo targets two nRF9151 DK setups:

- LR1120 native-driver board: J-Link `001051228545`
- SX1262 native-driver board: J-Link `001052082834`

The LR1120 path uses Zephyr's native LR11xx driver plus local west patches. The
important patch is:

```text
zephyr/patches/drivers-lora-lr11xx-Add-LR1120-raw-GNSS-geolocation-support.patch
```

It adds an LR11xx raw GNSS/geolocation API and an LR11xx MFD helper so the GNSS
engine can be modeled as a child function of the shared LR11xx radio parent.

Refresh the patch after changing the installed Zephyr LR11xx GNSS/MFD files:

```bash
./zephyr/refresh_lr1120_gnss_patch.sh
```

## Build environment

Use the installed workspace environment:

```bash
NCS_SDK_DIR="/opt/ncs/sdks/ncs-main"
NCS_TOOLCHAINS_DIR="/opt/ncs/toolchains/ncs-v3.2.1"

for sdk_dir in "${NCS_TOOLCHAINS_DIR}"/toolchains/*/opt/zephyr-sdk; do
    if [ -f "${sdk_dir}/cmake/Zephyr-sdkConfig.cmake" ]; then
        export ZEPHYR_SDK_INSTALL_DIR="${sdk_dir}"
        break
    fi
done

source "${NCS_SDK_DIR}/.venv/bin/activate"
source "${NCS_SDK_DIR}/zephyr/zephyr-env.sh"
```

## LR1120 GNSS

For a one-cycle laptop run:

```bash
cd app
./scripts/run_lr1120_gnss_once.sh
```

For a longer USP-style periodic scan/almanac-update run:

```bash
cd app
./scripts/run_lr1120_gnss_periodic.sh
```

Useful override for an outside/window test:

```bash
SCAN_PERIOD_S=120 CAPTURE_SECONDS=7200 ./scripts/run_lr1120_gnss_periodic.sh
```

If the firmware is already flashed and the outside laptop does not have NCS,
only capture UART:

```bash
cd app
CAPTURE_SECONDS=7200 ./scripts/capture_lr1120_gnss_serial_only.sh
```

If the radio reports `almanac_in_flash_too_old`, run a full-almanac injection
test with either `TRAXMATE_TOKEN`, `FULL_ALMANAC_FILE`, or `FULL_ALMANAC_BIN`:

```bash
cd app
TRAXMATE_TOKEN=... ./scripts/run_lr1120_gnss_full_almanac_once.sh
```

Details, parser output, service-message hooks, and full-almanac flow are in
[app/GNSS.md](app/GNSS.md).
