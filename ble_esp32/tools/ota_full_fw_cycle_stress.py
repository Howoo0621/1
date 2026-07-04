#!/usr/bin/env python3
"""Loop full firmware updates: broadcast app first, then single-node bootloaders."""

from __future__ import annotations

import argparse
import pathlib
import time

from apm_ota_hil_common import (
    build_app_version,
    build_bootloader,
    bump_patch,
    parse_nodes,
    query_versions,
    resolve_master_port,
    run_ota_flash,
    wait_for_present_nodes,
    wait_for_versions,
    version_failures,
)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--port", help="ESP32 master UART, e.g. COM3; default auto-detects with VERSION")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--iterations", type=int, default=10)
    ap.add_argument("--start-version", default="1.0.0")
    ap.add_argument("--nodes", default="auto")
    ap.add_argument("--app-build", default=None)
    ap.add_argument("--boot-build", default=None)
    ap.add_argument("--bootloader-bin", default=None,
                    help="use an existing bootloader bin instead of building")
    ap.add_argument("--post-app-wait", type=float, default=1.0)
    ap.add_argument("--post-boot-wait", type=float, default=4.0)
    ap.add_argument("--pre-ota-timeout", type=float, default=20.0)
    ap.add_argument("--app-verify-timeout", type=float, default=30.0)
    args = ap.parse_args()

    if args.iterations <= 0:
        ap.error("--iterations must be > 0")

    port = resolve_master_port(args.port, args.baud)
    nodes = parse_nodes(args.nodes)
    q0 = wait_for_present_nodes(port, nodes=nodes, baud=args.baud,
                                timeout=args.pre_ota_timeout)
    if nodes is None and q0.expected_nodes:
        nodes = q0.expected_nodes
        print(f"locked expected nodes before OTA: {nodes}")
    boot_bin = pathlib.Path(args.bootloader_bin) if args.bootloader_bin else build_bootloader(args.boot_build)

    app_broadcast_failures = 0
    app_verify_failures = 0
    boot_ota_failures = 0
    boot_verify_failures = 0
    skipped_bootloader_rounds = 0
    iteration_failures = 0
    per_node_boot_failures: dict[int, int] = {}

    for idx in range(args.iterations):
        fw = bump_patch(args.start_version, idx)
        print(f"\n=== full firmware iteration {idx + 1}/{args.iterations}: app {fw} ===")
        app_bin = build_app_version(fw, args.app_build)

        cp = run_ota_flash(port, node=255, app=app_bin, check=False)
        if cp.returncode != 0:
            app_broadcast_failures += 1
            skipped_bootloader_rounds += 1
            iteration_failures += 1
            print("app broadcast OTA failed; skipping bootloader phase for this round")
            continue

        if args.post_app_wait > 0:
            time.sleep(args.post_app_wait)
        q = wait_for_versions(port, fw, nodes=nodes, baud=args.baud,
                              timeout=args.app_verify_timeout)
        if nodes is None and q.expected_nodes:
            nodes = q.expected_nodes
            print(f"locked expected nodes from APMVER: {nodes}")

        failures = version_failures(q, fw, nodes)
        if failures:
            app_verify_failures += 1
            skipped_bootloader_rounds += 1
            iteration_failures += 1
            for item in failures:
                print("APP VERIFY FAIL:", item)
            print("app version verification failed; skipping bootloader phase for this round")
            continue

        if not nodes:
            app_verify_failures += 1
            skipped_bootloader_rounds += 1
            iteration_failures += 1
            print("no nodes discovered; skipping bootloader phase")
            continue

        round_failed = False
        for node in nodes:
            print(f"\n--- bootloader OTA node {node} ---")
            cp = run_ota_flash(port, node=node, bootloader=boot_bin, check=False)
            if cp.returncode != 0:
                boot_ota_failures += 1
                per_node_boot_failures[node] = per_node_boot_failures.get(node, 0) + 1
                round_failed = True
                print(f"bootloader OTA failed on node {node}")
                continue

            time.sleep(args.post_boot_wait)
            qn = query_versions(port, nodes=[node], baud=args.baud, timeout=6.0)
            node_failures = version_failures(qn, fw, [node])
            if node_failures:
                boot_verify_failures += 1
                per_node_boot_failures[node] = per_node_boot_failures.get(node, 0) + 1
                round_failed = True
                for item in node_failures:
                    print("BOOT VERIFY FAIL:", item)
            else:
                print(f"node {node} alive after bootloader OTA, app version {fw}")

        if round_failed:
            iteration_failures += 1

    print("\n=== summary ===")
    print(f"iterations                 : {args.iterations}")
    print(f"app_broadcast_failures     : {app_broadcast_failures}")
    print(f"app_verify_failures        : {app_verify_failures}")
    print(f"boot_ota_failures          : {boot_ota_failures}")
    print(f"boot_verify_failures       : {boot_verify_failures}")
    print(f"skipped_bootloader_rounds  : {skipped_bootloader_rounds}")
    print(f"iteration_failures         : {iteration_failures}")
    print(f"per_node_boot_failures     : {per_node_boot_failures or {}}")
    return 1 if iteration_failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
