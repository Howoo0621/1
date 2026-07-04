#!/usr/bin/env python3
"""Run APM32 OTA fault-injection checks through the ESP32 master."""

from __future__ import annotations

import argparse
import pathlib
import time

from apm_ota_hil_common import (
    OPENOCD_CFG,
    build_app_version,
    bump_patch,
    find_openocd,
    query_versions,
    resolve_master_port,
    run_cmd,
    run_ota_flash,
    send_gateway_command,
    version_failures,
)


def verify_node(port: str, node: int, fw: str, baud: int) -> bool:
    q = query_versions(port, nodes=[node], baud=baud, timeout=6.0)
    failures = version_failures(q, fw, [node])
    for item in failures:
        print("VERIFY FAIL:", item)
    return not failures


def reset_with_openocd(openocd: str) -> None:
    run_cmd([
        openocd,
        "-f", str(OPENOCD_CFG),
        "-c", "reset_config none",
        "-c", "adapter speed 480",
        "-c", "init",
        "-c", "halt",
        "-c", "mww 0xE000ED0C 0x05FA0004",
        "-c", "sleep 150",
        "-c", "shutdown",
    ])


def arm_injection(port: str, mode: str, seq: int, baud: int) -> bool:
    events = send_gateway_command(port, f"OTAINJECT,{mode},{seq}", baud=baud, timeout=2.0)
    return any(e.get("otainject") == "armed" and e.get("mode") == mode for e in events)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--port", help="ESP32 master UART, e.g. COM3; default auto-detects with VERSION")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--node", type=int, default=1)
    ap.add_argument("--start-version", default="1.0.200")
    ap.add_argument("--app-build", default=None)
    ap.add_argument("--drop-seq", type=int, default=5)
    ap.add_argument("--abort-after-bytes", type=int, default=4096)
    ap.add_argument("--reset-mode", choices=("manual", "openocd", "none"), default="manual",
                    help="how to reset after the partial app write")
    ap.add_argument("--openocd", help="openocd executable for --reset-mode openocd")
    args = ap.parse_args()

    if args.node < 1 or args.node > 6:
        ap.error("--node must be 1..6")
    if args.drop_seq < 0 or args.drop_seq > 255:
        ap.error("--drop-seq must be 0..255")
    if args.abort_after_bytes <= 0:
        ap.error("--abort-after-bytes must be > 0")

    port = resolve_master_port(args.port, args.baud)
    failures = 0

    baseline = query_versions(port, nodes=[args.node], baud=args.baud, timeout=3.0).versions.get(args.node)
    print(f"baseline node {args.node} version: {baseline or 'unknown'}")

    print("\n=== bad END CRC should NAK and keep old app ===")
    bad_crc_fw = bump_patch(args.start_version, 0)
    bad_crc_bin = build_app_version(bad_crc_fw, args.app_build)
    cp = run_ota_flash(port, node=args.node, app=bad_crc_bin,
                       extra=["--corrupt-end-crc"], check=False)
    if cp.returncode == 0:
        print("FAIL: corrupt CRC OTA unexpectedly succeeded")
        failures += 1
    elif baseline:
        got = query_versions(port, nodes=[args.node], baud=args.baud, timeout=4.0).versions.get(args.node)
        if got != baseline:
            print(f"FAIL: bad CRC changed app version: baseline {baseline}, got {got}")
            failures += 1
        else:
            print("OK: bad CRC was rejected and old app is still running")
    else:
        print("OK: corrupt CRC transfer failed as expected; baseline version was unknown")

    print("\n=== recover with a clean OTA ===")
    cp = run_ota_flash(port, node=args.node, app=bad_crc_bin, check=False)
    if cp.returncode != 0 or not verify_node(port, args.node, bad_crc_fw, args.baud):
        print("FAIL: clean recovery OTA after bad CRC failed")
        failures += 1

    print("\n=== drop one DATA frame; timeout retransmit should recover ===")
    drop_data_fw = bump_patch(args.start_version, 1)
    drop_data_bin = build_app_version(drop_data_fw, args.app_build)
    if not arm_injection(port, "drop_data", args.drop_seq, args.baud):
        print("FAIL: could not arm drop_data injection")
        failures += 1
    cp = run_ota_flash(port, node=args.node, app=drop_data_bin, check=False)
    if cp.returncode != 0 or not verify_node(port, args.node, drop_data_fw, args.baud):
        print("FAIL: drop_data OTA did not recover")
        failures += 1
    else:
        print("OK: drop_data recovered through retransmission")

    print("\n=== drop one DATA ACK; duplicate DATA should be re-ACKed ===")
    drop_ack_fw = bump_patch(args.start_version, 2)
    drop_ack_bin = build_app_version(drop_ack_fw, args.app_build)
    if not arm_injection(port, "drop_ack", args.drop_seq, args.baud):
        print("FAIL: could not arm drop_ack injection")
        failures += 1
    cp = run_ota_flash(port, node=args.node, app=drop_ack_bin, check=False)
    if cp.returncode != 0 or not verify_node(port, args.node, drop_ack_fw, args.baud):
        print("FAIL: drop_ack OTA did not recover")
        failures += 1
    else:
        print("OK: drop_ack recovered through duplicate-frame ACK")

    print("\n=== Phase A partial app write, reset, then recover by OTA ===")
    partial_fw = bump_patch(args.start_version, 3)
    partial_bin = build_app_version(partial_fw, args.app_build)
    cp = run_ota_flash(port, node=args.node, app=partial_bin,
                       extra=["--abort-after-bytes", str(args.abort_after_bytes)],
                       check=False)
    if cp.returncode == 0:
        print("FAIL: partial write abort unexpectedly succeeded")
        failures += 1
    else:
        print("partial write aborted as expected")

    if args.reset_mode == "manual":
        input("Power-cycle or reset the APM32 now, then press Enter to continue recovery OTA...")
    elif args.reset_mode == "openocd":
        reset_with_openocd(find_openocd(args.openocd))
        time.sleep(1.0)
    else:
        print("reset skipped; recovery still tests fresh START after an aborted transfer")

    cp = run_ota_flash(port, node=args.node, app=partial_bin, check=False)
    if cp.returncode != 0 or not verify_node(port, args.node, partial_fw, args.baud):
        print("FAIL: recovery OTA after partial app write failed")
        failures += 1
    else:
        print("OK: node recovered after partial app write")

    print("\n=== summary ===")
    print(f"failures: {failures}")
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
