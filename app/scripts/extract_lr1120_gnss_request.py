#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0

"""Extract LR1120 GNSS service-request payloads from capture JSON."""

from __future__ import annotations

import argparse
import datetime as dt
import json
import pathlib
import sys
from typing import Any


REQUEST_DESTINATIONS = {"solver", "dmc"}
RESPONSE_CONFIG_ARGS = {
    "solver": "--solver-file",
    "dmc": "--dmc-file",
}
SERVICE_NAMES = {
    "solver": "Semtech GNSS solver",
    "dmc": "Semtech GNSS DMC/almanac service",
}


def load_capture(path: pathlib.Path) -> dict[str, Any]:
    with path.open("r", encoding="utf-8") as fp:
        data = json.load(fp)

    if not isinstance(data, dict):
        raise SystemExit(f"{path}: expected a JSON object")

    return data


def extract_request(data: dict[str, Any]) -> tuple[str, str]:
    decoded = data.get("decoded")
    if not isinstance(decoded, dict):
        raise SystemExit("capture JSON has no decoded object")

    destination = decoded.get("destination_name")
    if destination not in REQUEST_DESTINATIONS:
        raise SystemExit(
            f"capture destination is {destination!r}; expected one of "
            f"{', '.join(sorted(REQUEST_DESTINATIONS))}"
        )

    payload_hex = data.get("payload_hex")
    if not isinstance(payload_hex, str) or not payload_hex:
        raise SystemExit("capture JSON has no non-empty payload_hex")

    return destination, payload_hex.lower()


def write_outputs(input_path: pathlib.Path, output_dir: pathlib.Path, prefix: str | None) -> None:
    data = load_capture(input_path)
    destination, payload_hex = extract_request(data)
    output_dir.mkdir(parents=True, exist_ok=True)

    stem = prefix if prefix else input_path.stem
    hex_path = output_dir / f"{stem}_{destination}_request.hex"
    bin_path = output_dir / f"{stem}_{destination}_request.bin"
    manifest_path = output_dir / f"{stem}_{destination}_request.json"
    response_arg = RESPONSE_CONFIG_ARGS[destination]
    response_placeholder = f"{stem}_{destination}_response.hex"

    manifest = {
        "created_at_utc": dt.datetime.now(dt.timezone.utc).isoformat(),
        "source_capture": str(input_path),
        "destination": destination,
        "service": SERVICE_NAMES[destination],
        "request_hex_path": str(hex_path),
        "request_bin_path": str(bin_path),
        "payload_hex": payload_hex,
        "payload_len": len(payload_hex) // 2,
        "response_expected": True,
        "response_file_placeholder": response_placeholder,
        "response_config_arg": response_arg,
        "response_config_command": (
            "./scripts/make_lr1120_gnss_service_conf.py "
            f"{response_arg} {response_placeholder} "
            "-o /tmp/lr1120_gnss_service_response.conf"
        ),
        "build_extra_conf": "gnss.conf;/tmp/lr1120_gnss_service_response.conf",
        "note": (
            "This is the LR1120 uplink/request payload for a Semtech "
            "geolocation service. Feed the service response back with "
            "make_lr1120_gnss_service_conf.py, not this request payload."
        ),
    }

    hex_path.write_text(payload_hex + "\n", encoding="utf-8")
    bin_path.write_bytes(bytes.fromhex(payload_hex))
    manifest_path.write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n", encoding="utf-8")

    print(f"wrote {hex_path} ({manifest['payload_len']} bytes)")
    print(f"wrote {bin_path} ({manifest['payload_len']} bytes)")
    print(f"wrote {manifest_path}")
    print(f"response config command: {manifest['response_config_command']}")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Extract solver/DMC request payloads from LR1120 GNSS capture JSON"
    )
    parser.add_argument("capture_json", help="capture JSON from capture_lr1120_gnss.py")
    parser.add_argument("-o", "--output-dir", default="captures", help="output directory")
    parser.add_argument("--prefix", help="output filename prefix; defaults to input stem")
    args = parser.parse_args(argv)

    write_outputs(pathlib.Path(args.capture_json), pathlib.Path(args.output_dir), args.prefix)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
