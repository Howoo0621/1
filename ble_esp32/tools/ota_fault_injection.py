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
    identity_failures,
    lock_node_identity,
    query_versions,
    require_node_identity,
    resolve_master_port,
    run_cmd,
    run_ota_flash,
    send_gateway_command,
    wait_for_versions,
    version_failures,
)


def verify_node(port: str, node: int, fw: str, baud: int,
                expected_uid: str | None = None) -> bool:
    q = wait_for_versions(port, fw, nodes=[node], baud=baud, timeout=15.0,
                          query_timeout=4.0, stable_polls=1)
    failures = version_failures(q, fw, [node])
    if expected_uid:
        id_failures = identity_failures(q, {node: expected_uid}, require_present=True)
        for item in id_failures:
            print("VERIFY FAIL:", item)
        if id_failures:
            raise SystemExit("target identity changed during verification; aborting before any further OTA")
    for item in failures:
        print("VERIFY FAIL:", item)
    return not failures


def ensure_target_identity(port: str, node: int, expected_uid: str | None,
                           baud: int, context: str) -> None:
    require_node_identity(port, node, expected_uid, baud=baud, timeout=5.0,
                          context=context)


def reset_with_openocd(openocd: str) -> None:
    try:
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
    except OSError as exc:
        raise SystemExit(
            f"Could not execute OpenOCD {openocd!r}: {exc}. Pass --openocd or set OPENOCD."
        ) from exc
    except SystemExit as exc:
        raise SystemExit(
            f"OpenOCD reset failed (exit {exc.code}). Check SWD wiring, target power, "
            f"and OpenOCD config: {OPENOCD_CFG}"
        ) from None


def wait_for_identity_after_reset(port: str, node: int, expected_uid: str | None,
                                  baud: int, timeout: float = 20.0) -> None:
    if not expected_uid:
        time.sleep(1.0)
        return

    deadline = time.time() + timeout
    last_present_mask = 0
    while time.time() < deadline:
        q = query_versions(port, nodes=[node], baud=baud, timeout=3.0)
        last_present_mask = q.present_mask
        got = q.holder_uids.get(node)
        if got and got.lower() == expected_uid.lower():
            print(f"target identity recovered after reset: node {node} uid={got}")
            return
        if got:
            raise SystemExit(
                "after OpenOCD reset: target identity changed; aborting to avoid "
                f"flashing the wrong board (node {node}: expected uid {expected_uid}, got {got})"
            )
        time.sleep(1.0)

    raise SystemExit(
        "after OpenOCD reset: target identity did not recover before recovery OTA; "
        f"node {node} expected uid {expected_uid}, last present_mask={last_present_mask}"
    )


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
    ap.add_argument("--reset-mode", choices=("manual", "openocd", "none"), default="openocd",
                    help="how to reset after the partial app write; default uses SWD/OpenOCD")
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
    expected_uid = lock_node_identity(port, args.node, baud=args.baud, timeout=4.0)
    if not expected_uid:
        raise SystemExit(
            f"node {args.node} identity is unavailable; aborting to avoid flashing the wrong board. "
            "Reflash ESP32 with UID-reporting firmware and wait for enumeration."
        )

    baseline = query_versions(port, nodes=[args.node], baud=args.baud, timeout=3.0).versions.get(args.node)
    print(f"baseline node {args.node} version: {baseline or 'unknown'}")

    print("\n=== bad END CRC should NAK and keep old app ===")
    bad_crc_fw = bump_patch(args.start_version, 0)
    bad_crc_bin = build_app_version(bad_crc_fw, args.app_build)
    ensure_target_identity(port, args.node, expected_uid, args.baud, "before bad CRC OTA")
    cp = run_ota_flash(port, node=args.node, app=bad_crc_bin,
                       extra=["--corrupt-end-crc"], check=False)
    if cp.returncode == 0:
        print("FAIL: corrupt CRC OTA unexpectedly succeeded")
        failures += 1
    elif baseline:
        q_after_bad_crc = wait_for_versions(
            port, baseline, nodes=[args.node], baud=args.baud,
            timeout=20.0, query_timeout=4.0, stable_polls=1,
        )
        id_failures = identity_failures(
            q_after_bad_crc, {args.node: expected_uid}, require_present=True)
        if id_failures:
            detail = "; ".join(id_failures)
            raise SystemExit(
                "after bad CRC OTA: target identity changed; aborting to avoid "
                f"flashing the wrong board ({detail})")
        got = q_after_bad_crc.versions.get(args.node)
        if got != baseline:
            print(f"FAIL: bad CRC changed app version: baseline {baseline}, got {got}")
            failures += 1
        else:
            print("OK: bad CRC was rejected and old app is still running")
    else:
        print("OK: corrupt CRC transfer failed as expected; baseline version was unknown")

    print("\n=== recover with a clean OTA ===")
    ensure_target_identity(port, args.node, expected_uid, args.baud, "before clean recovery OTA")
    cp = run_ota_flash(port, node=args.node, app=bad_crc_bin, check=False)
    if cp.returncode != 0 or not verify_node(port, args.node, bad_crc_fw, args.baud, expected_uid):
        print("FAIL: clean recovery OTA after bad CRC failed")
        failures += 1

    print("\n=== drop one DATA frame; timeout retransmit should recover ===")
    drop_data_fw = bump_patch(args.start_version, 1)
    drop_data_bin = build_app_version(drop_data_fw, args.app_build)
    ensure_target_identity(port, args.node, expected_uid, args.baud, "before drop_data injection")
    if not arm_injection(port, "drop_data", args.drop_seq, args.baud):
        print("FAIL: could not arm drop_data injection")
        failures += 1
    ensure_target_identity(port, args.node, expected_uid, args.baud, "before drop_data OTA")
    cp = run_ota_flash(port, node=args.node, app=drop_data_bin, check=False)
    if cp.returncode != 0 or not verify_node(port, args.node, drop_data_fw, args.baud, expected_uid):
        print("FAIL: drop_data OTA did not recover")
        failures += 1
    else:
        print("OK: drop_data recovered through retransmission")

    print("\n=== drop one DATA ACK; duplicate DATA should be re-ACKed ===")
    drop_ack_fw = bump_patch(args.start_version, 2)
    drop_ack_bin = build_app_version(drop_ack_fw, args.app_build)
    ensure_target_identity(port, args.node, expected_uid, args.baud, "before drop_ack injection")
    if not arm_injection(port, "drop_ack", args.drop_seq, args.baud):
        print("FAIL: could not arm drop_ack injection")
        failures += 1
    ensure_target_identity(port, args.node, expected_uid, args.baud, "before drop_ack OTA")
    cp = run_ota_flash(port, node=args.node, app=drop_ack_bin, check=False)
    if cp.returncode != 0 or not verify_node(port, args.node, drop_ack_fw, args.baud, expected_uid):
        print("FAIL: drop_ack OTA did not recover")
        failures += 1
    else:
        print("OK: drop_ack recovered through duplicate-frame ACK")

    print("\n=== Phase A partial app write, reset, then recover by OTA ===")
    partial_fw = bump_patch(args.start_version, 3)
    partial_bin = build_app_version(partial_fw, args.app_build)
    ensure_target_identity(port, args.node, expected_uid, args.baud, "before partial write OTA")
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
        openocd = find_openocd(args.openocd)
        print(f"resetting target through SWD/OpenOCD: {openocd}")
        reset_with_openocd(openocd)
        time.sleep(1.0)
        wait_for_identity_after_reset(port, args.node, expected_uid, args.baud)
    else:
        print("reset skipped; recovery still tests fresh START after an aborted transfer")

    ensure_target_identity(port, args.node, expected_uid, args.baud,
                           "before partial write recovery OTA")
    cp = run_ota_flash(port, node=args.node, app=partial_bin, check=False)
    if cp.returncode != 0 or not verify_node(port, args.node, partial_fw, args.baud, expected_uid):
        print("FAIL: recovery OTA after partial app write failed")
        failures += 1
    else:
        print("OK: node recovered after partial app write")

    print("\n=== summary ===")
    print(f"failures: {failures}")
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
