#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0

"""Generate LR1120 GNSS service-message config and full-almanac includes."""

from __future__ import annotations

import argparse
import datetime as dt
import pathlib
import re
import sys


HEX_RE = re.compile(r"^[0-9a-fA-F]*$")
SEPARATORS_RE = re.compile(r"[\s:_,-]+")
HEX_BYTE_TOKEN_RE = re.compile(r"0[xX]([0-9a-fA-F]{2})")
FULL_ALMANAC_SIZE = 2580
DEFAULT_FULL_ALMANAC_HEADER = "src/lr1120_full_almanac.inc"
DEFAULT_ALMANAC_READ_COUNT = 4


def read_text_arg(value: str | None, file_value: str | None, label: str) -> str | None:
    if value and file_value:
        raise SystemExit(f"use only one of --{label}-hex or --{label}-file")

    if file_value:
        return pathlib.Path(file_value).read_text(encoding="utf-8")

    return value


def read_binary_hex_arg(file_value: str | None, label: str) -> str | None:
    if file_value is None:
        return None

    raw = pathlib.Path(file_value).read_bytes()
    if not raw:
        raise SystemExit(f"{label} payload is empty")

    return raw.hex()


def normalize_hex(text: str | None, label: str, max_bytes: int | None = 255) -> str | None:
    if text is None:
        return None

    cleaned = text.strip()
    byte_tokens = HEX_BYTE_TOKEN_RE.findall(cleaned)
    if byte_tokens:
        cleaned = "".join(byte_tokens)
    else:
        cleaned = re.sub(r"0[xX]", "", cleaned)
    cleaned = SEPARATORS_RE.sub("", cleaned)

    if not cleaned:
        raise SystemExit(f"{label} payload is empty")

    if len(cleaned) % 2:
        raise SystemExit(f"{label} payload has odd hex length")

    if not HEX_RE.fullmatch(cleaned):
        raise SystemExit(f"{label} payload contains non-hex characters")

    if max_bytes is not None and len(cleaned) // 2 > max_bytes:
        raise SystemExit(f"{label} payload is {len(cleaned) // 2} bytes; max is {max_bytes}")

    return cleaned.lower()


def write_full_almanac_header(hex_payload: str, path: pathlib.Path) -> None:
    raw = bytes.fromhex(hex_payload)
    target_crc = (
        (raw[6] << 24)
        | (raw[5] << 16)
        | (raw[4] << 8)
        | raw[3]
    )
    path.parent.mkdir(parents=True, exist_ok=True)
    lines = [
        "/* SPDX-License-Identifier: Apache-2.0 */",
        "/* Generated full LR1120/LR1110 GNSS almanac image. */",
        f"/* Decoded length: {len(raw)} bytes. */",
        f"/* Target LR11xx almanac CRC: 0x{target_crc:08x}. */",
        "",
        "#include <stdint.h>",
        "",
        "#ifndef LR11XX_GNSS_FULL_ALMANAC_UPDATE_SIZE",
        '#error "include zephyr/drivers/lora/lr11xx_gnss.h before this file"',
        "#endif",
        "",
        "static const uint8_t gnss_full_almanac[LR11XX_GNSS_FULL_ALMANAC_UPDATE_SIZE] = {",
    ]
    for off in range(0, len(raw), 16):
        chunk = raw[off : off + 16]
        lines.append("\t" + ", ".join(f"0x{byte:02x}" for byte in chunk) + ",")
    lines.append("};")
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def emit_config(args: argparse.Namespace) -> str:
    solver = normalize_hex(
        read_text_arg(args.solver_hex, args.solver_file, "solver"), "solver"
    )
    dmc = normalize_hex(read_text_arg(args.dmc_hex, args.dmc_file, "dmc"), "dmc")
    full_almanac_sources = [
        args.full_almanac_hex is not None,
        args.full_almanac_file is not None,
        args.full_almanac_bin is not None,
    ]
    if sum(full_almanac_sources) > 1:
        raise SystemExit(
            "use only one of --full-almanac-hex, --full-almanac-file, "
            "or --full-almanac-bin"
        )

    almanac_text = read_binary_hex_arg(args.full_almanac_bin, "full-almanac")
    if almanac_text is None:
        almanac_text = read_text_arg(
            args.full_almanac_hex, args.full_almanac_file, "full-almanac"
        )
    almanac = normalize_hex(almanac_text, "full-almanac", max_bytes=None)
    if almanac is not None and len(almanac) // 2 != FULL_ALMANAC_SIZE:
        raise SystemExit(
            f"full-almanac payload is {len(almanac) // 2} bytes; expected {FULL_ALMANAC_SIZE}"
        )

    if solver is None and dmc is None and almanac is None:
        raise SystemExit(
            "provide --solver-hex/--solver-file, --dmc-hex/--dmc-file, "
            "--full-almanac-hex/--full-almanac-file, or a combination"
        )

    if args.almanac_read_count is not None and args.almanac_read_count < 1:
        raise SystemExit("--almanac-read-count must be at least 1")

    if args.almanac_read_count is not None and args.almanac_read_count > 16:
        raise SystemExit("--almanac-read-count must be 16 or lower")

    if args.almanac_read_start < 0 or args.almanac_read_start > 255:
        raise SystemExit("--almanac-read-start must be between 0 and 255")

    lines = [
        f"# Generated {dt.datetime.now(dt.timezone.utc).isoformat()}",
        "# LR1120 GNSS service-message injection config",
    ]

    if solver is not None:
        lines.extend(
            [
                "CONFIG_APP_LR1120_GNSS_PUSH_SOLVER=y",
                f'CONFIG_APP_LR1120_GNSS_SOLVER_HEX="{solver}"',
            ]
        )

    if dmc is not None:
        lines.extend(
            [
                "CONFIG_APP_LR1120_GNSS_PUSH_DMC=y",
                f'CONFIG_APP_LR1120_GNSS_DMC_HEX="{dmc}"',
            ]
        )

    if almanac is not None:
        raw_almanac = bytes.fromhex(almanac)
        target_crc = (
            (raw_almanac[6] << 24)
            | (raw_almanac[5] << 16)
            | (raw_almanac[4] << 8)
            | raw_almanac[3]
        )
        write_full_almanac_header(almanac, pathlib.Path(args.full_almanac_header))
        lines.extend(
            [
                "CONFIG_APP_LR1120_GNSS_FULL_ALMANAC_UPDATE=y",
                f"# Full almanac include written to {args.full_almanac_header}",
                f"# Full almanac length: {len(raw_almanac)} bytes",
                f"# Full almanac target CRC: 0x{target_crc:08x}",
            ]
        )

    if args.almanac_read_count is not None or (almanac is not None and args.no_almanac_readback is False):
        read_count = args.almanac_read_count or DEFAULT_ALMANAC_READ_COUNT
        lines.extend(
            [
                "CONFIG_APP_LR1120_GNSS_READ_ALMANAC_RECORDS=y",
                f"CONFIG_APP_LR1120_GNSS_ALMANAC_READ_START={args.almanac_read_start}",
                f"CONFIG_APP_LR1120_GNSS_ALMANAC_READ_COUNT={read_count}",
            ]
        )

    return "\n".join(lines) + "\n"


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Generate LR1120 GNSS service-message config and full-almanac includes"
    )
    parser.add_argument("--solver-hex", help="solver-response payload as hex")
    parser.add_argument("--solver-file", help="file containing solver-response hex")
    parser.add_argument("--dmc-hex", help="DMC/almanac payload as hex")
    parser.add_argument("--dmc-file", help="file containing DMC/almanac hex")
    parser.add_argument("--full-almanac-hex", help="full LR1120 almanac image as hex")
    parser.add_argument("--full-almanac-file", help="file containing full LR1120 almanac hex")
    parser.add_argument("--full-almanac-bin", help="file containing raw full LR1120 almanac bytes")
    parser.add_argument(
        "--full-almanac-header",
        default=DEFAULT_FULL_ALMANAC_HEADER,
        help="generated C include path for full almanac image",
    )
    parser.add_argument(
        "--almanac-read-start",
        type=int,
        default=0,
        help="first LR1120 almanac record to read back when readback is enabled",
    )
    parser.add_argument(
        "--almanac-read-count",
        type=int,
        help="number of LR1120 almanac records to read back; defaults to 4 with full almanac",
    )
    parser.add_argument(
        "--no-almanac-readback",
        action="store_true",
        help="do not enable default almanac readback when generating full-almanac config",
    )
    parser.add_argument("-o", "--output", help="output .conf path; stdout if omitted")
    args = parser.parse_args(argv)

    config = emit_config(args)
    if args.output:
        pathlib.Path(args.output).write_text(config, encoding="utf-8")
    else:
        sys.stdout.write(config)

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
