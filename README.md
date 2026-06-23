# LR1120 Native Driver Demo

This repository contains a Zephyr/NCS sample application for exercising
Semtech LoRa radios through Zephyr native drivers on nRF9151 DK hardware.

The application includes:

- LR1120 transmitter support using the native LR11xx driver.
- SX1262 receiver support using the native SX126x driver.
- Board overlays for nRF9151 DK Arduino-header radio wiring.
- West patches for the LR11xx native-driver work used by the sample.

The exact SDK installation path, toolchain path, board serial numbers, and
UART device names are intentionally not documented here. Configure those in
your local environment or pass them through your own build and flash workflow.

## App variants

Build the LR1120 transmitter with:

```bash
west build -b nrf9151dk/nrf9151 app -- \
  -DDTC_OVERLAY_FILE=boards/nrf9151dk_nrf9151_lr1120.overlay
```

Build the SX1262 receiver with:

```bash
west build -b nrf9151dk/nrf9151 app -- \
  -DEXTRA_CONF_FILE=rx.conf \
  -DDTC_OVERLAY_FILE=boards/nrf9151dk_nrf9151_sx1262.overlay
```

## West patches

Patch metadata lives in:

```text
zephyr/patches.yml
```

Local patch files live in:

```text
zephyr/patches/
```

Use `west patch` from an initialized workspace to apply the listed Zephyr
patches.
