#!/usr/bin/env python3
"""Validate Lovelock Wii U / Aroma build artifacts without running Cemu.

Checks performed (stdlib only, deterministic):
  * RPX: ELF-like header, 32-bit big-endian PowerPC (Wii U Espresso) and a
    plausible non-trivial size.
  * WUHB: ``WUHB`` magic, embedded menu metadata (Lovelock long/short name and
    author), icon/TV/DRC boot images, embedded ``/code/root.rpx`` and (unless
    ``--no-content-check``) every user-supplied SimEarth file needed by the
    runtime.
  * Aroma zip: top-level ``wiiu/apps/Lovelock/Lovelock.wuhb`` and its README,
    with the bundled WUHB byte-identical to the flat output artifact.

Usage:
  py -3.14 tools/check_wiiu_build.py --rpx build/wiiu/Lovelock.rpx \
      --wuhb build/wiiu/Lovelock.wuhb --zip out/wiiu/Lovelock-WiiU-Aroma.zip
  py -3.14 tools/check_wiiu_build.py --selftest
"""
from __future__ import annotations

import argparse
import hashlib
import io
import sys
import tempfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

REQUIRED_CONTENT = (
    "SIMEARTH.EXE",
    "GR.OVL",
    "GLOBE.OVL",
    "MAP.OVL",
    "SIM.OVL",
    "SHARED.DAT",
    "SHARED.NDX",
    "HCEGAIA.DAT",
    "HCEGAIA.NDX",
    "SIMEARTH.CFG",
)
OPTIONAL_CONTENT = ("SIMEARTH.WIN",)
META_MARKERS = (
    b"[menu]\nlongname=Lovelock",
    b"shortname=Lovelock",
    b"author=Lovelock contributors",
)
ASSET_MARKERS = (b"iconTex.", b"bootTvTex.", b"bootDrcTex.")
ZIP_APP_PATH = "wiiu/apps/Lovelock/Lovelock.wuhb"
ZIP_README_PATH = "wiiu/apps/Lovelock/README.txt"


class CheckError(Exception):
    pass


def _read(path: str | Path, label: str) -> bytes:
    p = Path(path)
    try:
        return p.read_bytes()
    except OSError as exc:
        raise CheckError(f"{label}: cannot read {p}: {exc}") from exc


def check_rpx_bytes(data: bytes, min_size: int = 256 * 1024) -> None:
    if len(data) < 64:
        raise CheckError("RPX: file is too small")
    if data[:4] != b"\x7fELF":
        raise CheckError("RPX: missing ELF-like header")
    if data[4] != 1:
        raise CheckError("RPX: expected 32-bit ELF class (Wii U Espresso)")
    if data[5] != 2:
        raise CheckError("RPX: expected big-endian byte order (Wii U Espresso)")
    machine = int.from_bytes(data[18:20], "big")
    if machine != 20:
        raise CheckError(f"RPX: expected PowerPC e_machine 20, got {machine}")
    if len(data) < min_size:
        raise CheckError(f"RPX: size {len(data)} below sanity floor {min_size}")


def check_rpx(path: str | Path) -> int:
    data = _read(path, "RPX")
    check_rpx_bytes(data)
    return len(data)


def check_wuhb_bytes(
    data: bytes,
    *,
    require_content: bool = True,
    require_meta: bool = True,
) -> None:
    if len(data) < 1024:
        raise CheckError("WUHB: file is too small")
    if data[:4] != b"WUHB":
        raise CheckError("WUHB: bad magic (expected 'WUHB')")
    if b"root.rpx" not in data:
        raise CheckError("WUHB: /code/root.rpx entry not found")
    if require_meta:
        for marker in META_MARKERS:
            if marker not in data:
                raise CheckError(f"WUHB: missing metadata marker {marker!r}")
        for marker in ASSET_MARKERS:
            if marker not in data:
                raise CheckError(f"WUHB: missing boot asset {marker!r}")
    if require_content:
        for name in REQUIRED_CONTENT:
            if name.encode("ascii") not in data:
                raise CheckError(f"WUHB: missing content entry {name}")


def check_wuhb(
    path: str | Path,
    *,
    require_content: bool = True,
    require_meta: bool = True,
) -> int:
    data = _read(path, "WUHB")
    check_wuhb_bytes(data, require_content=require_content,
                     require_meta=require_meta)
    return len(data)


def check_zip(path: str | Path, expected_wuhb: bytes | None = None) -> list[str]:
    p = Path(path)
    try:
        with zipfile.ZipFile(p, "r") as zf:
            names = zf.namelist()
            if ZIP_APP_PATH not in names:
                raise CheckError(f"zip: missing {ZIP_APP_PATH}")
            if ZIP_README_PATH not in names:
                raise CheckError(f"zip: missing {ZIP_README_PATH}")
            bundled = zf.read(ZIP_APP_PATH)
            check_wuhb_bytes(bundled)
            if expected_wuhb is not None and bundled != expected_wuhb:
                raise CheckError("zip: bundled WUHB differs from flat WUHB")
            return names
    except zipfile.BadZipFile as exc:
        raise CheckError(f"zip: invalid archive {p}: {exc}") from exc
    except OSError as exc:
        raise CheckError(f"zip: cannot read {p}: {exc}") from exc


def make_minimal_wuhb(content: bool = True, meta: bool = True,
                      assets: bool = True) -> bytes:
    buf = bytearray(b"WUHB")
    buf += bytes(2048)
    buf += b"root.rpx\x00"
    if meta:
        buf += b"[menu]\nlongname=Lovelock\nshortname=Lovelock\n"
        buf += b"author=Lovelock contributors\n"
    if assets:
        buf += b"iconTex.tga.gz\x00bootTvTex.tga.gz\x00bootDrcTex.tga.gz\x00"
    if content:
        for name in REQUIRED_CONTENT:
            buf += name.encode("ascii") + b"\x00"
    return bytes(buf)


def make_minimal_rpx() -> bytes:
    data = bytearray(300 * 1024)
    data[:20] = b"\x7fELF\x01\x02\x01\xca" + bytes(10) + b"\x00\x14"
    return bytes(data)


def check_zip_bytes(blob: bytes, expected_wuhb: bytes | None = None) -> None:
    with tempfile.TemporaryDirectory(prefix="lovelock-wiiu-check-") as td:
        p = Path(td) / "pkg.zip"
        p.write_bytes(blob)
        check_zip(p, expected_wuhb)


def selftest() -> int:
    rpx = make_minimal_rpx()
    check_rpx_bytes(rpx)

    def expect_fail(fn, label: str) -> None:
        try:
            fn()
        except CheckError:
            return
        raise AssertionError(f"selftest: expected failure for {label}")

    expect_fail(lambda: check_rpx_bytes(b"NOPE" + rpx), "bad rpx magic")
    le = bytearray(rpx)
    le[5] = 1
    expect_fail(lambda: check_rpx_bytes(bytes(le)), "little-endian rpx")
    wuhb = make_minimal_wuhb()
    check_wuhb_bytes(wuhb)
    expect_fail(lambda: check_wuhb_bytes(b"XUHB" + wuhb[4:]), "bad wuhb magic")
    expect_fail(lambda: check_wuhb_bytes(make_minimal_wuhb(content=False)),
                "missing content")
    expect_fail(lambda: check_wuhb_bytes(make_minimal_wuhb(meta=False)),
                "missing metadata")
    expect_fail(lambda: check_wuhb_bytes(make_minimal_wuhb(assets=False)),
                "missing boot assets")

    zbuf = io.BytesIO()
    with zipfile.ZipFile(zbuf, "w") as zf:
        zf.writestr(ZIP_APP_PATH, wuhb)
        zf.writestr(ZIP_README_PATH, "readme\n")
    check_zip_bytes(zbuf.getvalue(), wuhb)
    bad = io.BytesIO()
    with zipfile.ZipFile(bad, "w") as zf:
        zf.writestr("wrong/path.wuhb", wuhb)
    expect_fail(lambda: check_zip_bytes(bad.getvalue()), "bad zip layout")
    other = make_minimal_wuhb()
    other += b"\x00different"
    expect_fail(lambda: check_zip_bytes(zbuf.getvalue(), other),
                "zip/flat mismatch")
    print("wiiu build check selftest: OK")
    return 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--rpx", help="path to Lovelock.rpx")
    ap.add_argument("--wuhb", help="path to Lovelock.wuhb")
    ap.add_argument("--zip", dest="zip_path", help="Aroma SD-layout zip")
    ap.add_argument("--rpx-only", action="store_true",
                    help="do not require content entries in WUHB")
    ap.add_argument("--no-meta-check", action="store_true")
    ap.add_argument("--sha256", action="store_true",
                    help="print SHA-256 for checked files")
    ap.add_argument("--selftest", action="store_true")
    args = ap.parse_args(argv)
    if args.selftest:
        return selftest()
    if not (args.rpx or args.wuhb or args.zip_path):
        ap.error("specify at least one of --rpx, --wuhb, --zip (or --selftest)")
    try:
        rpx_len = check_rpx(args.rpx) if args.rpx else None
        if args.rpx:
            print(f"OK RPX  {args.rpx} ({rpx_len} bytes, 32-bit BE PowerPC)")
        wuhb_bytes = None
        if args.wuhb:
            data = _read(args.wuhb, "WUHB")
            check_wuhb_bytes(data,
                             require_content=not args.rpx_only,
                             require_meta=not args.no_meta_check)
            wuhb_bytes = data
            print(f"OK WUHB {args.wuhb} ({len(data)} bytes, Aroma bundle)")
            if args.sha256:
                print(f"   sha256 {hashlib.sha256(data).hexdigest()}")
        if args.zip_path:
            names = check_zip(args.zip_path, wuhb_bytes)
            print(f"OK ZIP  {args.zip_path} ({len(names)} entries, Aroma SD layout)")
            if args.sha256:
                zb = _read(args.zip_path, "ZIP")
                print(f"   sha256 {hashlib.sha256(zb).hexdigest()}")
    except CheckError as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
