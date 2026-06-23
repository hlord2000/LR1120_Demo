#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0

"""Capture machine-readable LR1120 GNSS scan output from the demo console.

This does not solve LR1120 GNSS payloads into latitude/longitude by itself.
It captures the radio's raw GNSS result, classifies the destination byte, and
writes the solver payload bytes into JSON/bin files for later solver work.
"""

from __future__ import annotations

import argparse
import datetime as dt
import json
import pathlib
import re
import sys
import time
from typing import Iterable


KV_RE = re.compile(r"([A-Za-z0-9_]+)=([^ \r\n]+)")
RAW_RE = re.compile(r"LR1120_GNSS_RAW_HEX\s+([0-9a-fA-F]+)")
TIMING_RE = re.compile(r"LR1120_GNSS_CUMULATIVE_TIMING_HEX\s+([0-9a-fA-F]+)")
ALMANAC_RECORD_RE = re.compile(r"LR1120_GNSS_ALMANAC_RECORD_HEX\s+id=([0-9]+)\s+([0-9a-fA-F]+)")

DESTINATION_NAMES = {
    0: "host",
    1: "solver",
    2: "dmc",
}

HOST_STATUS_NAMES = {
    0x00: "ok",
    0x01: "unexpected_command",
    0x02: "unimplemented_command",
    0x03: "invalid_parameters",
    0x04: "message_sanity_check_error",
    0x05: "iq_capture_failed",
    0x06: "no_time",
    0x07: "no_satellite_detected",
    0x08: "almanac_in_flash_too_old",
    0x09: "almanac_update_crc_error",
    0x0A: "almanac_update_flash_integrity_error",
    0x0C: "almanac_update_not_allowed",
    0x0D: "almanac_crc_error",
    0x0E: "almanac_version_not_supported",
    0x10: "not_enough_sv_for_nav_message",
    0x11: "time_demodulation_failed",
    0x12: "almanac_demodulation_failed",
    0x13: "detected_sv_deactivated",
    0x14: "assistance_position_possibly_wrong",
    0x15: "scan_aborted",
    0x16: "nav_message_interval_too_large",
}

GPS_EPOCH = dt.datetime(1980, 1, 6, tzinfo=dt.timezone.utc)


def parse_kv(text: str) -> dict[str, str | int]:
    parsed: dict[str, str | int] = {}
    for key, value in KV_RE.findall(text):
        try:
            parsed[key] = int(value, 0)
        except ValueError:
            parsed[key] = value
    return parsed


def build_satellite_demod_summary(
    constellations_override: dict[str, str | int],
    almanac_events: list[dict[str, str | int]],
    almanac_wait: list[dict[str, str | int]],
    almanac_wait_done: list[dict[str, str | int]],
    almanac_update_done: dict[str, str | int],
    demod_status: dict[str, str | int],
    decoded: dict[str, str | int | None],
) -> dict[str, str | int | bool | None]:
    latest_almanac = almanac_events[-1] if almanac_events else {}
    latest_wait = almanac_wait[-1] if almanac_wait else {}
    host_status_name = decoded.get("host_status_name")
    gps_status_name = latest_almanac.get("gps_status_name")
    demod_status_name = demod_status.get("status_name")
    update_ret = almanac_update_done.get("ret")
    wait_skipped = latest_wait.get("skipped")
    wait_reason = latest_wait.get("reason")

    recommendation = "inspect_capture"
    if host_status_name in ("almanac_in_flash_too_old", "almanac_crc_error"):
        recommendation = "continue_satellite_demod_or_load_full_almanac"
    if wait_skipped == 0:
        recommendation = "wait_completed_then_check_update_result"
    if gps_status_name in ("no_sat_to_update", "at_least_one_sat_must_be_updated"):
        recommendation = "continue_outdoor_periodic_run"
    if demod_status_name in (
        "almanac_found_but_not_saved",
        "half_almanac_found_and_saved",
        "almanac_found_and_saved",
    ):
        recommendation = "satellite_demod_progress_seen"
    if host_status_name is None and decoded.get("destination_name") in ("solver", "dmc"):
        recommendation = "gnss_payload_ready"

    return {
        "constellation_override_mask": constellations_override.get("mask"),
        "gps_only": constellations_override.get("mask") == 1,
        "wait_attempted": bool(almanac_wait),
        "wait_completed": bool(almanac_wait_done),
        "wait_skipped": wait_skipped,
        "wait_reason": wait_reason,
        "wait_ms": latest_wait.get("wait_ms"),
        "almanac_update_ret": update_ret,
        "latest_almanac_phase": latest_almanac.get("phase"),
        "latest_gps_status_name": gps_status_name,
        "latest_gps_to_update": latest_almanac.get("gps_to_update"),
        "latest_gps_next_time_ms": latest_almanac.get("gps_next_time_ms"),
        "demod_status_name": demod_status_name,
        "host_status_name": host_status_name,
        "recommendation": recommendation,
    }


def parse_lines(lines: Iterable[str]) -> dict[str, object]:
    meta: dict[str, str | int] = {}
    config: dict[str, str | int] = {}
    config_source: dict[str, str | int] = {}
    constellations_override: dict[str, str | int] = {}
    scan_error: dict[str, str | int] = {}
    set_time: dict[str, str | int] = {}
    fetch_time: dict[str, str | int] = {}
    assistance_set: dict[str, str | int] = {}
    assistance_read: dict[str, str | int] = {}
    assistance_reset_delay_set: dict[str, str | int] = {}
    assistance_reset_delay_read: dict[str, str | int] = {}
    week_rollover: dict[str, str | int] = {}
    push_dmc: dict[str, str | int] = {}
    push_solver: dict[str, str | int] = {}
    full_almanac_update: dict[str, str | int] = {}
    used_constellations: dict[str, str | int] = {}
    used_constellations_after_scan: dict[str, str | int] = {}
    set_frequency_search_space: dict[str, str | int] = {}
    frequency_search_space: dict[str, str | int] = {}
    rssi_test: dict[str, str | int] = {}
    cycle_start: list[dict[str, str | int]] = []
    cycle_done: list[dict[str, str | int]] = []
    keep_sync_status: list[dict[str, str | int]] = []
    visible_sats: dict[str, str | int] = {}
    visible_sats_doppler: dict[str, str | int] = {}
    visible_satellites: list[dict[str, str | int]] = []
    almanac_update_config: dict[str, str | int] = {}
    almanac_update_periods: list[dict[str, str | int]] = []
    almanac_update_start: dict[str, str | int] = {}
    almanac_update_done: dict[str, str | int] = {}
    almanac_wait: list[dict[str, str | int]] = []
    almanac_wait_done: list[dict[str, str | int]] = []
    almanac_records_meta: dict[str, str | int] = {}
    almanac_record_hex: list[dict[str, str | int]] = []
    almanac_record_meta: list[dict[str, str | int]] = []
    destination_line: dict[str, str | int] = {}
    time_status: dict[str, str | int] = {}
    context_status: dict[str, str | int] = {}
    almanac_status: dict[str, str | int] = {}
    almanac_events: list[dict[str, str | int]] = []
    demod_status: dict[str, str | int] = {}
    last_scan_mode: dict[str, str | int] = {}
    doppler_solver: dict[str, str | int] = {}
    satellites: list[dict[str, str | int]] = []
    raw_chunks: list[str] = []
    timing_chunks: list[str] = []
    in_raw = False
    in_timing = False
    report_complete = False

    for line in lines:
        line = line.strip()
        if not line:
            continue

        if "LR1120_GNSS_SCAN_META" in line:
            meta.update(parse_kv(line))
            continue

        if "LR1120_GNSS_SCAN_CONFIG" in line:
            config.update(parse_kv(line))
            continue

        if "LR1120_GNSS_CONFIG_SOURCE" in line:
            config_source.update(parse_kv(line))
            continue

        if "LR1120_GNSS_CONSTELLATIONS_OVERRIDE" in line:
            constellations_override.update(parse_kv(line))
            continue

        if "LR1120_GNSS_SCAN_ERROR" in line:
            scan_error.update(parse_kv(line))
            continue

        if "LR1120_GNSS_SET_TIME" in line:
            set_time.update(parse_kv(line))
            continue

        if "LR1120_GNSS_FETCH_TIME" in line:
            fetch_time.update(parse_kv(line))
            continue

        if "LR1120_GNSS_ASSISTANCE_SET" in line:
            assistance_set.update(parse_kv(line))
            continue

        if "LR1120_GNSS_ASSISTANCE_READ" in line:
            assistance_read.update(parse_kv(line))
            continue

        if "LR1120_GNSS_ASSISTANCE_RESET_DELAY_SET" in line:
            assistance_reset_delay_set.update(parse_kv(line))
            continue

        if "LR1120_GNSS_ASSISTANCE_RESET_DELAY_READ" in line:
            assistance_reset_delay_read.update(parse_kv(line))
            continue

        if "LR1120_GNSS_WEEK_ROLLOVER" in line:
            week_rollover.update(parse_kv(line))
            continue

        if "LR1120_GNSS_PUSH_DMC" in line:
            push_dmc.update(parse_kv(line))
            continue

        if "LR1120_GNSS_PUSH_SOLVER" in line:
            push_solver.update(parse_kv(line))
            continue

        if "LR1120_GNSS_FULL_ALMANAC_UPDATE" in line:
            full_almanac_update.update(parse_kv(line))
            continue

        if "LR1120_GNSS_USED_CONSTELLATIONS_AFTER_SCAN" in line:
            used_constellations_after_scan.update(parse_kv(line))
            continue

        if "LR1120_GNSS_USED_CONSTELLATIONS" in line:
            used_constellations.update(parse_kv(line))
            continue

        if "LR1120_GNSS_SET_FREQ_SEARCH_SPACE" in line:
            set_frequency_search_space.update(parse_kv(line))
            continue

        if "LR1120_GNSS_FREQ_SEARCH_SPACE" in line:
            frequency_search_space.update(parse_kv(line))
            continue

        if "LR1120_GNSS_RSSI_TEST" in line:
            rssi_test.update(parse_kv(line))
            continue

        if "LR1120_GNSS_CYCLE_START" in line:
            cycle_start.append(parse_kv(line))
            continue

        if "LR1120_GNSS_CYCLE_DONE" in line:
            cycle_done.append(parse_kv(line))
            continue

        if "LR1120_GNSS_KEEP_SYNC" in line:
            keep_sync_status.append(parse_kv(line))
            continue

        if "LR1120_GNSS_VISIBLE_SATS_DOPPLER" in line:
            visible_sats_doppler.update(parse_kv(line))
            continue

        if "LR1120_GNSS_VISIBLE_SATS" in line:
            visible_sats.update(parse_kv(line))
            continue

        if "LR1120_GNSS_VISIBLE_SAT" in line:
            visible_satellites.append(parse_kv(line))
            continue

        if "LR1120_GNSS_ALMANAC_UPDATE_CONFIG" in line:
            almanac_update_config.update(parse_kv(line))
            continue

        if "LR1120_GNSS_ALMANAC_UPDATE_PERIOD" in line:
            almanac_update_periods.append(parse_kv(line))
            continue

        if "LR1120_GNSS_ALMANAC_UPDATE_START" in line:
            almanac_update_start.update(parse_kv(line))
            continue

        if "LR1120_GNSS_ALMANAC_UPDATE_DONE" in line:
            almanac_update_done.update(parse_kv(line))
            continue

        if "LR1120_GNSS_ALMANAC_WAIT_DONE" in line:
            almanac_wait_done.append(parse_kv(line))
            continue

        if "LR1120_GNSS_ALMANAC_WAIT" in line:
            almanac_wait.append(parse_kv(line))
            continue

        if "LR1120_GNSS_ALMANAC_RECORDS" in line:
            almanac_records_meta.update(parse_kv(line))
            continue

        if "LR1120_GNSS_ALMANAC_RECORD_META" in line:
            almanac_record_meta.append(parse_kv(line))
            continue

        if "LR1120_GNSS_ALMANAC_RECORD_HEX" in line:
            match = ALMANAC_RECORD_RE.search(line)
            if match:
                almanac_record_hex.append({"id": int(match.group(1)), "hex": match.group(2).lower()})
            continue

        if "LR1120_GNSS_DESTINATION" in line:
            destination_line.update(parse_kv(line))
            continue

        if "LR1120_GNSS_TIME" in line:
            time_status.update(parse_kv(line))
            continue

        if "LR1120_GNSS_CONTEXT" in line:
            context_status.update(parse_kv(line))
            continue

        if "LR1120_GNSS_ALMANAC" in line:
            almanac_status.update(parse_kv(line))
            almanac_events.append(parse_kv(line))
            continue

        if "LR1120_GNSS_DEMOD" in line:
            demod_status.update(parse_kv(line))
            continue

        if "LR1120_GNSS_LAST_SCAN_MODE" in line:
            last_scan_mode.update(parse_kv(line))
            continue

        if "LR1120_GNSS_DOPPLER_SOLVER" in line:
            doppler_solver.update(parse_kv(line))
            continue

        if "LR1120_GNSS_SAT" in line:
            satellites.append(parse_kv(line))
            continue

        if "LR1120_GNSS_RAW_HEX_BEGIN" in line:
            in_raw = True
            continue

        if "LR1120_GNSS_RAW_HEX_END" in line:
            in_raw = False
            continue

        if "LR1120_GNSS_REPORT_END" in line:
            report_complete = True
            continue

        if "LR1120_GNSS_CUMULATIVE_TIMING_HEX_BEGIN" in line:
            in_timing = True
            continue

        if "LR1120_GNSS_CUMULATIVE_TIMING_HEX_END" in line:
            in_timing = False
            continue

        if in_raw:
            match = RAW_RE.search(line)
            if match:
                raw_chunks.append(match.group(1))

        if in_timing:
            match = TIMING_RE.search(line)
            if match:
                timing_chunks.append(match.group(1))

    raw_hex = "".join(raw_chunks)
    if len(raw_hex) % 2:
        raise ValueError("captured raw hex has odd length")

    raw = bytes.fromhex(raw_hex) if raw_hex else b""
    timing_hex = "".join(timing_chunks)
    if len(timing_hex) % 2:
        raise ValueError("captured cumulative timing hex has odd length")
    cumulative_timing = bytes.fromhex(timing_hex) if timing_hex else b""
    expected_len = meta.get("raw_len")
    if isinstance(expected_len, int) and raw and expected_len != len(raw):
        raise ValueError(f"raw_len metadata says {expected_len}, captured {len(raw)} bytes")

    destination = raw[0] if raw else None
    payload = raw[1:] if raw else b""
    decoded: dict[str, str | int | None] = {
        "destination": destination,
        "destination_name": DESTINATION_NAMES.get(destination, "unknown")
        if destination is not None
        else None,
        "payload_len": len(payload),
    }

    if destination == 0 and payload:
        decoded["host_status"] = payload[0]
        decoded["host_status_name"] = HOST_STATUS_NAMES.get(payload[0], "unknown")
    elif destination == 1:
        decoded["solver_payload_len"] = len(payload)
    elif destination == 2 and payload:
        decoded["dmc_opcode"] = payload[0]

    satellite_demod_summary = build_satellite_demod_summary(
        constellations_override,
        almanac_events,
        almanac_wait,
        almanac_wait_done,
        almanac_update_done,
        demod_status,
        decoded,
    )

    return {
        "captured_at_utc": dt.datetime.now(dt.timezone.utc).isoformat(),
        "report_complete": report_complete,
        "config": config,
        "config_source": config_source,
        "constellations_override": constellations_override,
        "scan_error": scan_error,
        "set_time": set_time,
        "fetch_time": fetch_time,
        "assistance_set": assistance_set,
        "assistance_read": assistance_read,
        "assistance_reset_delay_set": assistance_reset_delay_set,
        "assistance_reset_delay_read": assistance_reset_delay_read,
        "week_rollover": week_rollover,
        "push_dmc": push_dmc,
        "push_solver": push_solver,
        "full_almanac_update": full_almanac_update,
        "used_constellations": used_constellations,
        "used_constellations_after_scan": used_constellations_after_scan,
        "set_frequency_search_space": set_frequency_search_space,
        "frequency_search_space": frequency_search_space,
        "rssi_test": rssi_test,
        "cycle_start": cycle_start,
        "cycle_done": cycle_done,
        "keep_sync_status": keep_sync_status,
        "visible_sats": visible_sats,
        "visible_sats_doppler": visible_sats_doppler,
        "visible_satellites": visible_satellites,
        "almanac_update_config": almanac_update_config,
        "almanac_update_periods": almanac_update_periods,
        "almanac_update_start": almanac_update_start,
        "almanac_update_done": almanac_update_done,
        "almanac_wait": almanac_wait,
        "almanac_wait_done": almanac_wait_done,
        "almanac_records": almanac_records_meta,
        "almanac_record_meta": almanac_record_meta,
        "almanac_record_hex": almanac_record_hex,
        "meta": meta,
        "destination_line": destination_line,
        "time": time_status,
        "context": context_status,
        "almanac": almanac_status,
        "almanac_events": almanac_events,
        "demod": demod_status,
        "last_scan_mode": last_scan_mode,
        "satellites": satellites,
        "doppler_solver": doppler_solver,
        "decoded": decoded,
        "satellite_demod_summary": satellite_demod_summary,
        "raw_hex": raw.hex(),
        "payload_hex": payload.hex(),
        "raw_len": len(raw),
        "cumulative_timing_hex": cumulative_timing.hex(),
        "cumulative_timing_len": len(cumulative_timing),
    }


def serial_lines(port: str, baudrate: int, timeout_s: int, echo: bool) -> Iterable[str]:
    try:
        import serial
    except ImportError as exc:
        raise SystemExit("pyserial is required for serial capture: uv pip install pyserial") from exc

    deadline = time.monotonic() + timeout_s
    with serial.Serial(port, baudrate=baudrate, timeout=0.2) as ser:
        while time.monotonic() < deadline:
            raw = ser.readline()
            if not raw:
                continue
            line = raw.decode(errors="replace")
            if echo:
                print(line, end="")
            yield line
            if "LR1120_GNSS_REPORT_END" in line:
                return


def write_outputs(record: dict[str, object], output_dir: pathlib.Path, prefix: str) -> None:
    output_dir.mkdir(parents=True, exist_ok=True)
    stamp = dt.datetime.now().strftime("%Y%m%d_%H%M%S")
    base = output_dir / f"{prefix}_{stamp}"
    raw = bytes.fromhex(str(record["raw_hex"]))
    payload = bytes.fromhex(str(record["payload_hex"]))
    timing = bytes.fromhex(str(record.get("cumulative_timing_hex", "")))

    (base.with_suffix(".bin")).write_bytes(raw)
    (base.with_name(base.name + "_payload").with_suffix(".bin")).write_bytes(payload)
    if timing:
        (base.with_name(base.name + "_timing").with_suffix(".bin")).write_bytes(timing)
    (base.with_suffix(".json")).write_text(json.dumps(record, indent=2, sort_keys=True) + "\n")

    print(f"wrote {base.with_suffix('.bin')} ({len(raw)} bytes)")
    print(f"wrote {base.with_name(base.name + '_payload').with_suffix('.bin')} ({len(payload)} bytes)")
    if timing:
        print(f"wrote {base.with_name(base.name + '_timing').with_suffix('.bin')} ({len(timing)} bytes)")
    print(f"wrote {base.with_suffix('.json')}")


def current_gps_time(utc_offset_s: int) -> int:
    now = dt.datetime.now(dt.timezone.utc)
    return int((now - GPS_EPOCH).total_seconds()) + utc_offset_s


def main() -> int:
    parser = argparse.ArgumentParser()
    source = parser.add_mutually_exclusive_group()
    source.add_argument("--input", type=pathlib.Path, help="parse an existing console log")
    source.add_argument("--port", help="serial port to capture")
    parser.add_argument("--baudrate", type=int, default=115200)
    parser.add_argument("--timeout-s", type=int, default=140)
    parser.add_argument("--output-dir", type=pathlib.Path, default=pathlib.Path("."))
    parser.add_argument("--prefix", default="lr1120_gnss_scan")
    parser.add_argument("--echo", action="store_true", help="echo serial lines while capturing")
    parser.add_argument(
        "--print-gps-time",
        action="store_true",
        help="print current GPS seconds and exit",
    )
    parser.add_argument(
        "--gps-utc-offset-s",
        type=int,
        default=18,
        help="GPS-UTC offset seconds used by --print-gps-time",
    )
    args = parser.parse_args()

    if args.print_gps_time:
        print(current_gps_time(args.gps_utc_offset_s))
        return 0

    if args.input:
        lines = args.input.read_text(errors="replace").splitlines()
    else:
        if args.port is None:
            parser.error("--port is required unless --input is used")
        lines = list(serial_lines(args.port, args.baudrate, args.timeout_s, args.echo))

    record = parse_lines(lines)
    if not record["raw_hex"]:
        print("warning: no LR1120_GNSS_RAW_HEX payload found", file=sys.stderr)

    write_outputs(record, args.output_dir, args.prefix)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
