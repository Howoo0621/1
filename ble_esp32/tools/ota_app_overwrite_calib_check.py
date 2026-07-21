#!/usr/bin/env python3
"""Repeatedly OTA one node, then dump flash to verify overwrite and calibration preservation."""

from __future__ import annotations

import argparse
import pathlib
import shutil
import tempfile
import time

from apm_ota_hil_common import (
    APM32_DIR,
    APP_BASE,
    APP_CAPACITY,
    CALIB_BASE,
    CALIB_SIZE,
    OTA_META_BASE,
    OTA_META_SIZE,
    STAGING_BASE,
    STAGING_CAPACITY,
    calib_record_valid,
    dump_flash,
    find_openocd,
    identity_failures,
    lock_node_identity,
    query_versions,
    require_node_identity,
    resolve_master_port,
    run_ota_flash,
)


def validate_slot_dump(slot_name: str, app_dump: bytes, app_image: bytes) -> list[str]:
    failures = []
    if len(app_image) > APP_CAPACITY:
        failures.append(f"app image too large: {len(app_image)} > {APP_CAPACITY}")
        return failures
    if app_dump[:len(app_image)] != app_image:
        failures.append(f"dumped {slot_name} prefix does not match app bin")
    tail = app_dump[len(app_image):]
    if any(b != 0xFF for b in tail):
        failures.append(f"{slot_name} after image is not erased 0xFF")
    return failures


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--port", help="ESP32 master UART, e.g. COM3; default auto-detects with VERSION")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--node", type=int, default=1)
    ap.add_argument("--iterations", type=int, default=5)
    ap.add_argument("--app-bin", default=str(APM32_DIR / "app" / "build" / "motor_control_apm32.bin"))
    ap.add_argument("--openocd", help="openocd executable; default PATH or OPENOCD env")
    ap.add_argument("--allow-empty-calib", action="store_true",
                    help="do not fail if the calibration page has no valid CRC before the test")
    ap.add_argument("--keep-dumps", action="store_true")
    ap.add_argument("--post-ota-wait", type=float, default=3.0)
    args = ap.parse_args()

    if args.node < 1 or args.node > 6:
        ap.error("--node must be 1..6")
    if args.iterations < 5:
        ap.error("--iterations must be at least 5")

    app_bin = pathlib.Path(args.app_bin)
    if not app_bin.exists():
        raise SystemExit(f"missing app bin: {app_bin}")
    app_image = app_bin.read_bytes()

    port = resolve_master_port(args.port, args.baud)
    expected_uid = lock_node_identity(port, args.node, baud=args.baud, timeout=4.0)
    if not expected_uid:
        raise SystemExit(
            f"node {args.node} identity is unavailable; aborting to avoid flashing the wrong board. "
            "Reflash ESP32 with UID-reporting firmware and wait for enumeration."
        )
    openocd = find_openocd(args.openocd)
    dump_root = pathlib.Path(tempfile.mkdtemp(prefix="apm32_ota_dump_"))
    failures = 0

    try:
        before_app = dump_root / "before_app.bin"
        before_calib = dump_root / "before_calib.bin"
        dump_flash(openocd, [
            (before_app, APP_BASE, APP_CAPACITY),
            (before_calib, CALIB_BASE, CALIB_SIZE),
        ])
        baseline_calib = before_calib.read_bytes()
        baseline_valid = calib_record_valid(baseline_calib)
        if not baseline_valid and not args.allow_empty_calib:
            raise SystemExit("calibration page CRC is not valid before test; calibrate first or pass --allow-empty-calib")
        print(f"baseline calibration valid: {baseline_valid}")

        for idx in range(args.iterations):
            print(f"\n=== overwrite/calib iteration {idx + 1}/{args.iterations}, node {args.node} ===")
            require_node_identity(
                port, args.node, expected_uid, baud=args.baud, timeout=5.0,
                context=f"before overwrite/calib iteration {idx + 1}",
            )
            cp = run_ota_flash(port, node=args.node, app=app_bin, check=False)
            if cp.returncode != 0:
                print("FAIL: OTA failed")
                failures += 1
                return 1

            time.sleep(args.post_ota_wait)
            require_node_identity(
                port, args.node, expected_uid, baud=args.baud, timeout=5.0,
                context=f"after overwrite/calib iteration {idx + 1}",
            )
            app_dump = dump_root / f"iter{idx + 1}_app.bin"
            staging_dump = dump_root / f"iter{idx + 1}_staging.bin"
            meta_dump = dump_root / f"iter{idx + 1}_metadata.bin"
            calib_dump = dump_root / f"iter{idx + 1}_calib.bin"
            dump_flash(openocd, [
                (app_dump, APP_BASE, APP_CAPACITY),
                (staging_dump, STAGING_BASE, STAGING_CAPACITY),
                (meta_dump, OTA_META_BASE, OTA_META_SIZE),
                (calib_dump, CALIB_BASE, CALIB_SIZE),
            ])

            app_failures = validate_slot_dump("active slot", app_dump.read_bytes(), app_image)
            app_failures += validate_slot_dump("staging slot", staging_dump.read_bytes(), app_image)
            if any(byte != 0xFF for byte in meta_dump.read_bytes()):
                app_failures.append("OTA metadata is not erased after successful commit")
            for item in app_failures:
                print("FAIL:", item)
            failures += len(app_failures)

            calib_page = calib_dump.read_bytes()
            if baseline_valid and not calib_record_valid(calib_page):
                print("FAIL: calibration page CRC is no longer valid")
                failures += 1
            if calib_page != baseline_calib:
                print("FAIL: calibration page bytes changed")
                failures += 1

            q = query_versions(port, nodes=[args.node], baud=args.baud, timeout=4.0)
            if args.node not in q.versions:
                print("WARN: node did not answer APMVER after flash")
            if expected_uid:
                id_failures = identity_failures(q, {args.node: expected_uid},
                                                require_present=True)
                for item in id_failures:
                    print("FAIL: identity changed:", item)
                failures += len(id_failures)
                if id_failures:
                    return 1
            if not app_failures and calib_page == baseline_calib:
                print("OK: active/staging match, slot tails and metadata erased, calibration preserved")

        print("\n=== summary ===")
        print(f"failures: {failures}")
        print(f"dumps: {dump_root if args.keep_dumps else '(removed; pass --keep-dumps to retain)'}")
        return 1 if failures else 0
    finally:
        if not args.keep_dumps:
            shutil.rmtree(dump_root, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
