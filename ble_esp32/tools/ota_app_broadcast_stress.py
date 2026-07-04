#!/usr/bin/env python3
"""Loop app broadcast OTA and verify every online APM32 reports the new version."""

from __future__ import annotations

import argparse
import pathlib
import sys
import time

from apm_ota_hil_common import (
    build_app_version,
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
    ap.add_argument("--iterations", type=int, default=50)
    ap.add_argument("--start-version", default="1.0.0")
    ap.add_argument("--nodes", default="auto",
                    help="comma list such as 1,2,3; default auto from APMVER present_mask")
    ap.add_argument("--app-build", default=None,
                    help="APM32 app CMake build dir; default motor_control_apm32/app/build")
    ap.add_argument("--post-ota-wait", type=float, default=1.0,
                    help="initial quiet wait before polling APMVER")
    ap.add_argument("--verify-timeout", type=float, default=30.0,
                    help="max seconds to wait for all expected nodes to re-enumerate and report the new version")
    ap.add_argument("--pre-ota-timeout", type=float, default=20.0,
                    help="max seconds to wait for a stable node roster before the first OTA")
    args = ap.parse_args()

    if args.iterations <= 0:
        ap.error("--iterations must be > 0")

    port = resolve_master_port(args.port, args.baud)
    fixed_nodes = parse_nodes(args.nodes)
    discovered_nodes = fixed_nodes
    q0 = wait_for_present_nodes(port, nodes=discovered_nodes, baud=args.baud,
                                timeout=args.pre_ota_timeout)
    if discovered_nodes is None and q0.expected_nodes:
        discovered_nodes = q0.expected_nodes
        print(f"locked expected nodes before OTA: {discovered_nodes}")

    ota_failures = 0
    verify_failures = 0
    iteration_failures = 0
    per_node_failures: dict[int, int] = {}

    for idx in range(args.iterations):
        fw = bump_patch(args.start_version, idx)
        print(f"\n=== broadcast app OTA iteration {idx + 1}/{args.iterations}: {fw} ===")
        app_bin = build_app_version(fw, args.app_build)

        cp = run_ota_flash(port, node=255, app=app_bin, check=False)
        if cp.returncode != 0:
            ota_failures += 1
            iteration_failures += 1
            print(f"OTA failed in iteration {idx + 1}; continuing to next version")
            continue

        if args.post_ota_wait > 0:
            time.sleep(args.post_ota_wait)
        q = wait_for_versions(port, fw, nodes=discovered_nodes, baud=args.baud,
                              timeout=args.verify_timeout)
        if discovered_nodes is None and q.expected_nodes:
            discovered_nodes = q.expected_nodes
            print(f"locked expected nodes from APMVER: {discovered_nodes}")

        failures = version_failures(q, fw, discovered_nodes)
        if failures:
            verify_failures += 1
            iteration_failures += 1
            for item in failures:
                print("VERIFY FAIL:", item)
                if item.startswith("node "):
                    node = int(item.split()[1].rstrip(":"))
                    per_node_failures[node] = per_node_failures.get(node, 0) + 1
        else:
            print(f"VERIFY OK: nodes {discovered_nodes or sorted(q.versions)} all report {fw}")

    print("\n=== summary ===")
    print(f"iterations          : {args.iterations}")
    print(f"ota_failures        : {ota_failures}")
    print(f"verify_failures     : {verify_failures}")
    print(f"iteration_failures  : {iteration_failures}")
    print(f"per_node_failures   : {per_node_failures or {}}")
    return 1 if iteration_failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
