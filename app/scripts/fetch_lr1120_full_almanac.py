#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0

"""Fetch a full LR1120/LR1110 almanac image from Traxmate."""

from __future__ import annotations

import argparse
import base64
import json
import os
import pathlib
import sys
import urllib.error
import urllib.parse
import urllib.request


FULL_ALMANAC_SIZE = 2580
DEFAULT_URL = "https://lw.traxmate.io/api/v1/almanac/full"


def fetch_almanac(token: str, gps_time: str | None, url: str) -> bytes:
    params = {}
    if gps_time:
        params["toa"] = gps_time

    request_url = url
    if params:
        request_url += "?" + urllib.parse.urlencode(params)

    request = urllib.request.Request(request_url, headers={"Authorization": token})
    try:
        with urllib.request.urlopen(request, timeout=30) as response:
            body = response.read()
    except urllib.error.HTTPError as exc:
        detail = exc.read().decode("utf-8", errors="replace")
        raise SystemExit(f"almanac fetch failed: HTTP {exc.code}: {detail}") from exc
    except urllib.error.URLError as exc:
        raise SystemExit(f"almanac fetch failed: {exc}") from exc

    data = json.loads(body)
    image = data.get("result", {}).get("almanac_image")
    if not isinstance(image, str):
        raise SystemExit("almanac response has no result.almanac_image string")

    raw = base64.b64decode(image)
    if len(raw) != FULL_ALMANAC_SIZE:
        raise SystemExit(f"decoded almanac is {len(raw)} bytes; expected {FULL_ALMANAC_SIZE}")

    return raw


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Fetch a Traxmate full almanac image and write LR1120-ready files"
    )
    parser.add_argument("--token", help="Traxmate Cloud for LoRaWAN token")
    parser.add_argument(
        "--token-env",
        default="TRAXMATE_TOKEN",
        help="environment variable containing token when --token is omitted",
    )
    parser.add_argument("--gps-time", help="optional GPS time reference for almanac TOA")
    parser.add_argument("--url", default=DEFAULT_URL, help="Traxmate full-almanac endpoint")
    parser.add_argument("-o", "--output-prefix", default="full_almanac", help="output prefix")
    args = parser.parse_args(argv)

    token = args.token or os.environ.get(args.token_env)
    if not token:
        raise SystemExit(f"provide --token or set ${args.token_env}")

    raw = fetch_almanac(token, args.gps_time, args.url)
    prefix = pathlib.Path(args.output_prefix)
    bin_path = prefix.with_suffix(".bin")
    hex_path = prefix.with_suffix(".hex")

    bin_path.write_bytes(raw)
    hex_path.write_text(raw.hex() + "\n", encoding="utf-8")

    print(f"wrote {bin_path} ({len(raw)} bytes)")
    print(f"wrote {hex_path}")
    print("use --full-almanac-file with make_lr1120_gnss_service_conf.py")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
