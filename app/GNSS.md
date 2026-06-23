# LR1120 GNSS test path

This sample uses the native LR11xx radio driver to run one LR1120 GNSS scan and print
machine-readable records on the Zephyr console.

Build the app with `gnss.conf` to enable:

```conf
CONFIG_LORA_LR11XX_NATIVE_GNSS=y
CONFIG_LORA_LR11XX_NATIVE_SLEEP=n
CONFIG_APP_LR1120_GNSS_SCAN=y
```

The LR1120 devicetree overlay models LoRa and GNSS as functions of the same
LR11xx radio. The parent `semtech,lr1120` node owns SPI, reset, BUSY, IRQ,
RF-switch, TCXO, and power-management resources. The `semtech,lr11xx-gnss`
child carries raw GNSS scan defaults and is exposed through the `gnss0` alias:

```dts
lora_lr1120: lr1120@0 {
    compatible = "semtech,lr1120";
    ...

    lr1120_gnss: gnss {
        compatible = "semtech,lr11xx-gnss";
        constellations = <0x03>;          /* GPS + BeiDou */
        scan-mode = <0>;                  /* single scan */
        result-fields = <0x0b>;           /* Doppler + extended Doppler + demod time */
        frequency-search-space = <0>;     /* 250 Hz */
        max-satellites = <10>;
    };
};
```

This is not a generic Zephyr GNSS fix driver. LR1120 GNSS returns Semtech
geolocation payloads and status records, not standard fixes or NMEA sentences.
The public raw API is therefore `zephyr/drivers/lora/lr11xx_gnss.h`.

The shared parent/child plumbing lives in the MFD tree:

```text
include/zephyr/drivers/mfd/lr11xx.h
drivers/mfd/mfd_lr11xx.c
drivers/mfd/Kconfig.lr11xx
```

`CONFIG_LORA_LR11XX_NATIVE` selects `MFD_LR11XX`. The MFD helper resolves a
GNSS child device back to the shared LR11xx parent and forwards command/status
access to the native LR11xx HAL. This is the current upstreamable midpoint:
GNSS is a child function and the shared helper is under `drivers/mfd`, while the
existing LoRa driver still instantiates the physical LR11xx radio parent.

## USP geolocation mapping

The reference flow was taken from the USP Zephyr geolocation sample cloned at:

```text
/tmp/usp_zephyr/samples/usp/lbm/geolocation
```

The native sample intentionally does not pull in LoRa Basics Modem. Instead, it
ports the LR11xx GNSS pieces relevant for local bring-up:

```text
USP geolocation sample                         Native LR1120 path
--------------------------------------------------------------------------------
smtc_modem_gnss_set_constellations(GPS+BDS)    lr11xx_gnss_set_constellations()
smtc_modem_gnss_scan(..., MOBILE, delay)        lr11xx_gnss_scan()
GNSS_SCAN_DONE / GNSS_TERMINATED events         LR1120_GNSS_CYCLE_START/DONE logs
GNSS_ALMANAC_DEMOD_UPDATE progress              keep-sync, almanac, demod status logs
almanac_demodulation_start/stop                 lr11xx_gnss_almanac_update_from_sat()
service solver/DMC downlink responses           PUSH_SOLVER/PUSH_DMC build hooks
full almanac update tooling                     full-almanac include + update command
Store & Forward / LoRaWAN upload                not included in this local test app
Wi-Fi geolocation scan                          not included
```

The practical goal is to prove the LR1120 native driver can produce raw solver
or DMC payloads locally, then feed those bytes to the matching Semtech service
or tooling. Solving latitude/longitude locally is not currently implemented in
this repository because the LR1120 payload format and solver are Semtech
service-side/proprietary in the USP flow.

## Quick run helpers

For a one-cycle build/flash/capture on the LR1120 DK:

```bash
./scripts/run_lr1120_gnss_once.sh
```

For an outside/window test that keeps trying:

```bash
./scripts/run_lr1120_gnss_periodic.sh
```

The periodic helper defaults to the no-cloud GPS path:

```text
GNSS_CONSTELLATIONS=1
CONFIG_APP_LR1120_GNSS_WAIT_FOR_ALMANAC_SUBFRAME=y
```

This asks LR1120 to use GPS only, read its own almanac schedule, wait for the
next usable GPS almanac subframe when the schedule is valid, then run
`lr11xx_gnss_almanac_update_from_sat()`. The app seeds build-time GPS time once
at boot and then leaves LR1120 timekeeping alone for later cycles. This avoids a
Traxmate/LoRa Cloud full almanac blob, but it requires real outdoor GPS
visibility and may need a long capture. Public NAVCEN/CelesTrak YUMA/SEM files
are useful references, but they are not directly loadable by LR1120 because the
15-byte LR11xx `Almanac Content` record packing and global CRC are not publicly
specified.

For a longer outdoor run:

```bash
CAPTURE_SECONDS=7200 SCAN_PERIOD_S=60 ./scripts/run_lr1120_gnss_periodic.sh
```

To force GPS + BeiDou again:

```bash
GNSS_CONSTELLATIONS=3 ./scripts/run_lr1120_gnss_periodic.sh
```

If the periodic firmware is already flashed and the outdoor laptop does not have
NCS installed, use the serial-only helper instead:

```bash
CAPTURE_SECONDS=7200 ./scripts/capture_lr1120_gnss_serial_only.sh
```

This helper does not build, flash, or reset the DK. It only logs UART and runs
the parser on the captured console output.

For a full-almanac injection test after `almanac_in_flash_too_old`:

```bash
TRAXMATE_TOKEN=... ./scripts/run_lr1120_gnss_full_almanac_once.sh
```

or with an existing 2580-byte image:

```bash
FULL_ALMANAC_BIN=/path/to/lr1120_full_almanac.bin \
  ./scripts/run_lr1120_gnss_full_almanac_once.sh
```

Defaults:

```text
LR1120_JLINK_SERIAL=001051228545
LR1120_SERIAL_PORT=/dev/serial/by-id/usb-SEGGER_J-Link_001051228545-if00
SCAN_PERIOD_S=300
CAPTURE_SECONDS=3600
```

The console emits:

```text
LR1120_GNSS_SCAN_CONFIG ...
LR1120_GNSS_SCAN_META ...
LR1120_GNSS_USED_CONSTELLATIONS ...
LR1120_GNSS_USED_CONSTELLATIONS_AFTER_SCAN ...
LR1120_GNSS_SET_FREQ_SEARCH_SPACE ...
LR1120_GNSS_FREQ_SEARCH_SPACE ...
LR1120_GNSS_RSSI_TEST ...
LR1120_GNSS_ASSISTANCE_RESET_DELAY_SET ...
LR1120_GNSS_ASSISTANCE_SET ...
LR1120_GNSS_ASSISTANCE_READ ...
LR1120_GNSS_ASSISTANCE_RESET_DELAY_READ ...
LR1120_GNSS_VISIBLE_SATS ...
LR1120_GNSS_VISIBLE_SATS_DOPPLER ...
LR1120_GNSS_VISIBLE_SAT ...
LR1120_GNSS_FETCH_TIME ...
LR1120_GNSS_WEEK_ROLLOVER ...
LR1120_GNSS_PUSH_SOLVER ...
LR1120_GNSS_PUSH_DMC ...
LR1120_GNSS_FULL_ALMANAC_UPDATE ...
LR1120_GNSS_ALMANAC_RECORDS ...
LR1120_GNSS_ALMANAC_RECORD_META ...
LR1120_GNSS_ALMANAC_RECORD_HEX ...
LR1120_GNSS_ALMANAC_UPDATE_CONFIG ...
LR1120_GNSS_ALMANAC_UPDATE_PERIOD ...
LR1120_GNSS_ALMANAC_WAIT ...
LR1120_GNSS_ALMANAC_WAIT_DONE ...
LR1120_GNSS_DESTINATION ...
LR1120_GNSS_RAW_HEX_BEGIN ...
LR1120_GNSS_RAW_HEX ...
LR1120_GNSS_RAW_HEX_END
LR1120_GNSS_TIME ...
LR1120_GNSS_CONTEXT ...
LR1120_GNSS_ALMANAC ...
LR1120_GNSS_DEMOD ...
LR1120_GNSS_CUMULATIVE_TIMING_HEX_BEGIN ...
LR1120_GNSS_CUMULATIVE_TIMING_HEX ...
LR1120_GNSS_CUMULATIVE_TIMING_HEX_END
LR1120_GNSS_LAST_SCAN_MODE ...
LR1120_GNSS_SAT ...
LR1120_GNSS_DOPPLER_SOLVER ...
LR1120_GNSS_REPORT_END
```

Capture the output from the LR1120 DK console:

```bash
./scripts/capture_lr1120_gnss.py --echo --output-dir captures
```

The script writes:

```text
lr1120_gnss_scan_<timestamp>.bin
lr1120_gnss_scan_<timestamp>_payload.bin
lr1120_gnss_scan_<timestamp>_timing.bin
lr1120_gnss_scan_<timestamp>.json
```

The JSON is written even when no raw solver payload is present. In that case,
check `scan_error`, `report_complete`, and the named status fields first.

The raw `.bin` includes the LR1120 destination byte:

```text
0 = host/status message
1 = GNSS solver payload
2 = DMC payload
```

The `_payload.bin` file strips the destination byte. If the destination is `solver`,
this is the payload to feed into a GNSS solver. The Semtech USP tree does not include
a standalone host-side Python solver for this proprietary payload. The local script
only captures and classifies data; it does not convert LR1120 NAV payloads to a
latitude/longitude fix.

When a capture produces a `solver` or `dmc` destination, extract the request payload
for a Semtech geolocation service:

```bash
./scripts/extract_lr1120_gnss_request.py captures/lr1120_gnss_scan_<timestamp>.json
```

This writes `<capture>_solver_request.hex` or `<capture>_dmc_request.hex` plus a
binary copy and a manifest. Do not push that request payload straight back into
the LR1120; send it to the matching service/tool first, then feed the response
back with `make_lr1120_gnss_service_conf.py`. The manifest includes a
`response_config_command` field showing the exact generator command to use once
the service response hex exists.

For example, after sending a solver request to the service and receiving
`solver_response.hex`:

```bash
./scripts/make_lr1120_gnss_service_conf.py \
  --solver-file solver_response.hex \
  -o /tmp/lr1120_gnss_service_response.conf

west build -p always -b nrf9151dk/nrf9151 . -- \
  -DEXTRA_CONF_FILE="gnss.conf;/tmp/lr1120_gnss_service_response.conf" \
  -DDTC_OVERLAY_FILE=boards/nrf9151dk_nrf9151_lr1120.overlay
```

The JSON also includes LR1120 status records:

```text
time.error            0 = valid, 1 = 32 kHz stopped, 2 = WN/TOW not set
last_scan_mode.mode   Semtech last launched scan mode enum
context.error         LR1120 GNSS context/almanac error enum
almanac.gps_status    GPS almanac update status enum
almanac.beidou_status BeiDou almanac update status enum
demod.status          Word sync/time/almanac demodulation status enum
doppler_solver.error  LR1120 internal doppler-solver error enum
rssi_test.rssi_dbm    LR1120 GNSS front-end RSSI-test result
assistance_read       Assistance position read back from LR1120
week_rollover         LR1120 week-number rollover status/value
visible_sats.count    Predicted visible SV count for seeded time/position
```

Most status records also include a `_name` field, for example
`decoded.host_status_name`, `time.error_name`, `context.error_name`,
`almanac.gps_status_name`, and `doppler_solver.error_name`.

If the result is `destination_name=host`, check `decoded.host_status_name` first.
If it is `no_time`, `almanac_in_flash_too_old`, or `not_enough_sv_for_nav_message`,
the radio path is working but the scan did not produce a solver payload.

To test with host-seeded time, get a GPS seconds value:

```bash
./scripts/capture_lr1120_gnss.py --print-gps-time
```

Then rebuild with:

```bash
cat >/tmp/lr1120_gnss_time.conf <<EOF
CONFIG_APP_LR1120_GNSS_SET_TIME=y
CONFIG_APP_LR1120_GNSS_GPS_TIME=<gps_seconds>
CONFIG_APP_LR1120_GNSS_TIME_ACCURACY_MS=1000
EOF

west build -p always -b nrf9151dk/nrf9151 . -- \
  -DEXTRA_CONF_FILE="gnss.conf;/tmp/lr1120_gnss_time.conf" \
  -DDTC_OVERLAY_FILE=boards/nrf9151dk_nrf9151_lr1120.overlay
```

Build the secure `nrf9151dk/nrf9151` target for direct flashing to a recovered
DK. The `/ns` target produces a TF-M merged image starting at `0x10000`; it is
not the right image after a full erase unless a compatible secure boot image is
already present at `0x0`.

`CONFIG_LORA_LR11XX_NATIVE_SLEEP=n` is intentional for the GNSS test path. The
current native driver sleep path stops LR1120 GNSS timekeeping, which makes a
host-seeded `SetTime -> Scan` sequence report `32k_stopped` or fail busy waits.

As an alternative to host-seeded time, enable LR1120 satellite time demodulation:

```bash
west build -p always -b nrf9151dk/nrf9151 . -- \
  -DEXTRA_CONF_FILE=gnss.conf \
  -DCONFIG_APP_LR1120_GNSS_FETCH_TIME=y \
  -DCONFIG_APP_LR1120_GNSS_FETCH_TIME_OPTION=2 \
  -DDTC_OVERLAY_FILE=boards/nrf9151dk_nrf9151_lr1120.overlay
```

USP normally receives geolocation-service messages over LoRaWAN and feeds them
back into the LR11xx middleware. For local testing without LoRaWAN, solver and
DMC payloads can be injected at build time:

```bash
cat >/tmp/lr1120_gnss_service_msgs.conf <<EOF
CONFIG_APP_LR1120_GNSS_PUSH_SOLVER=y
CONFIG_APP_LR1120_GNSS_SOLVER_HEX="001122334455"
CONFIG_APP_LR1120_GNSS_PUSH_DMC=y
CONFIG_APP_LR1120_GNSS_DMC_HEX="aabbccddeeff"
EOF

west build -p always -b nrf9151dk/nrf9151 . -- \
  -DEXTRA_CONF_FILE="gnss.conf;/tmp/lr1120_gnss_service_msgs.conf" \
  -DDTC_OVERLAY_FILE=boards/nrf9151dk_nrf9151_lr1120.overlay
```

Replace the placeholder hex with actual Semtech solver-response and DMC/almanac
service messages. The sample prints `LR1120_GNSS_PUSH_SOLVER ...` and
`LR1120_GNSS_PUSH_DMC ...` before the scan so parser output records whether each
message was accepted by the LR1120.

The helper script normalizes service-message hex and writes the config fragment:

```bash
./scripts/make_lr1120_gnss_service_conf.py \
  --solver-file solver_response.hex \
  --dmc-file dmc_response.hex \
  -o /tmp/lr1120_gnss_service_msgs.conf
```

The legacy Semtech `SWL2001` geolocation application includes a
`main_full_almanac_update` path. Its `get_full_almanac.py` script fetches a
base64 `almanac_image` from Traxmate and emits a 2580-byte image: one 20-byte
header block plus 128 20-byte satellite almanac blocks. The native driver now
exposes `lr11xx_gnss_almanac_update()` for that same block-write flow.
The demo reads the LR1120 context CRC first and skips the write when the image
CRC already matches, printing `skipped=1`.

To inject a full almanac image locally:

```bash
./scripts/fetch_lr1120_full_almanac.py \
  --token "$TRAXMATE_TOKEN" \
  -o /tmp/lr1120_full_almanac

./scripts/make_lr1120_gnss_service_conf.py \
  --full-almanac-file /tmp/lr1120_full_almanac.hex \
  --full-almanac-header src/lr1120_full_almanac.inc \
  -o /tmp/lr1120_gnss_full_almanac.conf

west build -p always -b nrf9151dk/nrf9151 . -- \
  -DEXTRA_CONF_FILE="gnss.conf;/tmp/lr1120_gnss_full_almanac.conf" \
  -DDTC_OVERLAY_FILE=boards/nrf9151dk_nrf9151_lr1120.overlay
```

`--full-almanac-file` also accepts Semtech's generated C header form, for example
the `almanac.h` emitted by legacy `get_full_almanac.py`. The helper extracts
`0xNN` byte tokens, validates the decoded size is 2580 bytes, and writes
`src/lr1120_full_almanac.inc` for this app.
Use `--full-almanac-bin` instead when passing raw 2580-byte binary almanac data,
such as the `.bin` output from `fetch_lr1120_full_almanac.py`.
That include is generated local input data and is intentionally ignored by git.
The generated include and config comments include the target almanac CRC from
bytes 3..6 of the image, which should match the `target_crc` printed at boot.
The generated config also enables a four-record almanac readback by default and
prints `LR1120_GNSS_ALMANAC_RECORD_META` and
`LR1120_GNSS_ALMANAC_RECORD_HEX` lines. The `date` field in the metadata line is
the raw LR11xx almanac date from bytes 1..2 of each 22-byte record. Use
`--almanac-read-start`, `--almanac-read-count`, or `--no-almanac-readback` to
adjust that debug readback.
If full-almanac update is enabled without that include, CMake stops with a
message pointing back to the generator command.

If the scan reports stale/missing almanac data, the sample has an opt-in
satellite almanac update step:

```bash
west build -p always -b nrf9151dk/nrf9151 . -- \
  -DEXTRA_CONF_FILE=gnss.conf \
  -DCONFIG_APP_LR1120_GNSS_ALMANAC_UPDATE_FROM_SAT=y \
  -DDTC_OVERLAY_FILE=boards/nrf9151dk_nrf9151_lr1120.overlay
```

The driver also exposes raw `push_solver_msg`, `push_dmc_msg`,
`set_almanac_update`, `read_almanac_update`, `config_almanac_update_period`,
`read_almanac_update_period`, `read_rssi_test`, `read_assistance_position`,
`read_week_number_rollover`, `config_delay_reset_assistance_position`,
`read_delay_reset_assistance_position`, `set_gps_satellite_search_mask`,
`set_beidou_satellite_search_mask`, `get_sv_sync`,
`get_nb_visible_satellites`, `read_visible_satellites`, `almanac_update`,
`read_almanac_per_satellites`, `read_almanac_date_for_satellite`, and
`almanac_update_from_sat` hooks. Those are the integration points for later
solver responses, DMC/almanac messages, full-image almanac loads, per-SV
almanac search/readback/keep-sync control, or a satellite-broadcast almanac
refresh path.
