#!/usr/bin/env python3
"""Shared helpers for ESP32-driven APM32 OTA HIL scripts."""

from __future__ import annotations

import binascii
import json
import os
import pathlib
import shutil
import subprocess
import sys
import time
from dataclasses import dataclass
from typing import Iterable

try:
    import serial
    from serial.tools import list_ports
except ImportError:
    serial = None
    list_ports = None


TOOLS_DIR = pathlib.Path(__file__).resolve().parent
BLE_ROOT = TOOLS_DIR.parent
REPO_ROOT = BLE_ROOT.parent
APM32_DIR = REPO_ROOT / "motor_control_apm32"
OTA_FLASH = APM32_DIR / "tools" / "ota_flash.py"
APP_SOURCE = APM32_DIR / "app"
BOOT_SOURCE = APM32_DIR / "bootloader"
TOOLCHAIN = APM32_DIR / "cmake" / "arm-none-eabi.cmake"
OPENOCD_CFG = APM32_DIR / "openocd" / "apm32f103cb.cfg"

APP_BASE = 0x08004000
APP_CAPACITY = 0xD800
STAGING_BASE = 0x08011800
STAGING_CAPACITY = 0xD800
OTA_META_BASE = 0x0801F000
OTA_META_SIZE = 0xC00
CALIB_BASE = 0x0801FC00
CALIB_SIZE = 0x400


@dataclass
class VersionQuery:
    versions: dict[int, str]
    present_mask: int
    expected_nodes: list[int]
    events: list[dict]
    holder_uids: dict[int, str]


def require_serial() -> None:
    if serial is None:
        raise SystemExit("pyserial not found. Run `pip install pyserial` or activate the project env.")


def parse_version(text: str) -> tuple[int, int, int]:
    parts = text.split(".")
    if len(parts) != 3:
        raise ValueError(f"version must be MAJOR.MINOR.PATCH, got {text!r}")
    vals = tuple(int(p, 10) for p in parts)
    if any(v < 0 or v > 255 for v in vals):
        raise ValueError("each version component must be 0..255")
    return vals


def bump_patch(version: str, delta: int) -> str:
    major, minor, patch = parse_version(version)
    patch += delta
    if patch > 255:
        raise ValueError("patch version exceeded 255; choose a lower --start-version")
    return f"{major}.{minor}.{patch}"


def parse_nodes(text: str | None) -> list[int] | None:
    if text is None or text.strip().lower() == "auto":
        return None
    nodes = []
    for part in text.split(","):
        node = int(part.strip(), 10)
        if node < 1 or node > 6:
            raise ValueError("--nodes entries must be in 1..6")
        nodes.append(node)
    return sorted(set(nodes))


def mask_to_nodes(mask: int) -> list[int]:
    return [idx + 1 for idx in range(6) if mask & (1 << idx)]


def nodes_to_mask(nodes: Iterable[int]) -> int:
    mask = 0
    for node in nodes:
        if 1 <= node <= 6:
            mask |= 1 << (node - 1)
    return mask


def run_cmd(cmd: list[str], *, cwd: pathlib.Path = REPO_ROOT, check: bool = True) -> subprocess.CompletedProcess:
    print(" ".join(str(c) for c in cmd))
    cp = subprocess.run(cmd, cwd=str(cwd), text=True)
    if check and cp.returncode != 0:
        raise SystemExit(cp.returncode)
    return cp


def _cmake_configure(source: pathlib.Path, build: pathlib.Path, defs: dict[str, str]) -> None:
    cmd = [
        "cmake",
        "-S", str(source),
        "-B", str(build),
        f"-DCMAKE_TOOLCHAIN_FILE={TOOLCHAIN}",
    ]
    if not (build / "CMakeCache.txt").exists():
        cmd.extend(["-G", "Ninja"])
    for key, value in defs.items():
        cmd.append(f"-D{key}={value}")
    run_cmd(cmd)


def build_app_version(version: str, build_dir: pathlib.Path | str | None = None,
                      build_type: str = "RelWithDebInfo") -> pathlib.Path:
    major, minor, patch = parse_version(version)
    build = pathlib.Path(build_dir) if build_dir else APM32_DIR / "app" / "build"
    if not build.is_absolute():
        build = REPO_ROOT / build
    _cmake_configure(APP_SOURCE, build, {
        "CMAKE_BUILD_TYPE": build_type,
        "WITH_BOOTLOADER": "ON",
        "APM32_APP_VERSION_MAJOR": str(major),
        "APM32_APP_VERSION_MINOR": str(minor),
        "APM32_APP_VERSION_PATCH": str(patch),
    })
    run_cmd(["cmake", "--build", str(build)])
    app_bin = build / "motor_control_apm32.bin"
    if not app_bin.exists():
        raise SystemExit(f"missing app bin: {app_bin}")
    return app_bin


def build_bootloader(build_dir: pathlib.Path | str | None = None,
                     build_type: str = "MinSizeRel") -> pathlib.Path:
    build = pathlib.Path(build_dir) if build_dir else APM32_DIR / "bootloader" / "build"
    if not build.is_absolute():
        build = REPO_ROOT / build
    _cmake_configure(BOOT_SOURCE, build, {
        "CMAKE_BUILD_TYPE": build_type,
    })
    run_cmd(["cmake", "--build", str(build)])
    bl_bin = build / "dc_motor_bootloader.bin"
    if not bl_bin.exists():
        raise SystemExit(f"missing bootloader bin: {bl_bin}")
    return bl_bin


def run_ota_flash(port: str, *, node: int, app: pathlib.Path | None = None,
                  bootloader: pathlib.Path | None = None,
                  extra: Iterable[str] = (), check: bool = True) -> subprocess.CompletedProcess:
    cmd = [sys.executable, str(OTA_FLASH), "--port", port, "--node", str(node)]
    if app is not None:
        cmd.extend(["--app", str(app)])
    if bootloader is not None:
        cmd.extend(["--bootloader", str(bootloader)])
    cmd.extend(list(extra))
    return run_cmd(cmd, check=check)


def open_serial(port: str, baud: int = 115200, timeout: float = 0.05):
    require_serial()
    ser = serial.Serial()
    ser.port = port
    ser.baudrate = baud
    ser.timeout = timeout
    ser.dtr = False
    ser.rts = False
    ser.open()
    time.sleep(0.15)
    ser.reset_input_buffer()
    return ser


def _read_lines(ser, seconds: float) -> list[str]:
    end = time.time() + seconds
    buf = b""
    lines: list[str] = []
    while time.time() < end:
        chunk = ser.read(512)
        if not chunk:
            continue
        buf += chunk
        while b"\n" in buf:
            raw, buf = buf.split(b"\n", 1)
            text = raw.strip().decode("utf-8", "replace")
            if text:
                lines.append(text)
    return lines


def parse_json_line(line: str) -> dict | None:
    start = line.find("{")
    if start < 0:
        return None
    try:
        return json.loads(line[start:])
    except json.JSONDecodeError:
        return None


def _probe_port(port: str, baud: int) -> bool:
    try:
        with open_serial(port, baud=baud) as ser:
            ser.write(b"\nVERSION\n")
            ser.flush()
            for line in _read_lines(ser, 1.5):
                obj = parse_json_line(line)
                if obj and obj.get("status") == "version":
                    return True
    except Exception:
        return False
    return False


def resolve_master_port(port: str | None, baud: int = 115200) -> str:
    if port:
        return port
    require_serial()
    hits = [p.device for p in list_ports.comports()]
    for candidate in hits:
        if _probe_port(candidate, baud):
            print(f"auto-selected ESP32 master port: {candidate}")
            return candidate
    raise SystemExit(
        "Could not auto-detect the ESP32 master UART. Pass --port COMx. "
        f"Ports seen: {', '.join(hits) if hits else '(none)'}"
    )


def send_gateway_command(port: str, line: str, *, baud: int = 115200,
                         timeout: float = 2.0) -> list[dict]:
    with open_serial(port, baud=baud) as ser:
        ser.write(("\n" + line + "\n").encode("ascii"))
        ser.flush()
        events: list[dict] = []
        for raw in _read_lines(ser, timeout):
            print(raw)
            obj = parse_json_line(raw)
            if obj:
                events.append(obj)
        return events


def query_versions(port: str, *, nodes: list[int] | None = None,
                   baud: int = 115200, timeout: float = 6.0) -> VersionQuery:
    expected = list(nodes) if nodes else []
    versions: dict[int, str] = {}
    events: list[dict] = []
    present_mask = 0

    def handle_line(line: str) -> None:
        nonlocal expected, present_mask
        print(line)
        obj = parse_json_line(line)
        if not obj:
            return
        events.append(obj)
        if obj.get("status") == "apm_version_query":
            present_mask = int(obj.get("present_mask", 0))
            if not expected and present_mask:
                expected = mask_to_nodes(present_mask)
        elif obj.get("status") == "apm_version" and "id" in obj:
            versions[int(obj["id"])] = str(obj.get("fw", ""))

    def read_until(ser, deadline: float, stop_nodes: list[int] | None = None) -> None:
        buf = b""
        while time.time() < deadline:
            chunk = ser.read(512)
            if chunk:
                buf += chunk
            while b"\n" in buf:
                raw, buf = buf.split(b"\n", 1)
                line = raw.strip().decode("utf-8", "replace")
                if line:
                    handle_line(line)
            if stop_nodes and all(node in versions for node in stop_nodes):
                break

    with open_serial(port, baud=baud) as ser:
        if len(expected) > 1:
            per_node_timeout = max(1.0, timeout / len(expected))
            for node in expected:
                if node in versions:
                    continue
                ser.write(("\n" + f"APMVER,{node}" + "\n").encode("ascii"))
                ser.flush()
                read_until(ser, time.time() + per_node_timeout, [node])
        else:
            target = expected[0] if len(expected) == 1 else 0
            cmd = "APMVER" if target == 0 else f"APMVER,{target}"
            ser.write(("\n" + cmd + "\n").encode("ascii"))
            ser.flush()
            read_until(ser, time.time() + timeout, expected or None)

            if nodes is None and len(expected) > 1:
                per_node_timeout = max(1.0, timeout / len(expected))
                for node in expected:
                    if node in versions:
                        continue
                    ser.write(("\n" + f"APMVER,{node}" + "\n").encode("ascii"))
                    ser.flush()
                    read_until(ser, time.time() + per_node_timeout, [node])

    if not expected:
        expected = sorted(versions)
    holder_uids: dict[int, str] = {}
    for obj in events:
        if obj.get("status") != "apm_version_query":
            continue
        try:
            node = int(obj.get("target", 0))
        except (TypeError, ValueError):
            continue
        uid = str(obj.get("uid", "")).lower()
        if node > 0 and uid and uid != "00000000":
            holder_uids[node] = uid
    return VersionQuery(versions=versions, present_mask=present_mask,
                        expected_nodes=expected, events=events,
                        holder_uids=holder_uids)


def version_failures(query: VersionQuery, expected_fw: str,
                     nodes: list[int] | None = None) -> list[str]:
    expected_nodes = nodes or query.expected_nodes
    failures = []
    if not expected_nodes:
        failures.append("no APM32 version responses received")
        return failures
    for node in expected_nodes:
        got = query.versions.get(node)
        if got != expected_fw:
            failures.append(f"node {node}: expected {expected_fw}, got {got or 'missing'}")
    return failures


def identity_failures(query: VersionQuery, expected_uids: dict[int, str],
                      *, require_present: bool = False) -> list[str]:
    failures = []
    for node, expected_uid in expected_uids.items():
        got = query.holder_uids.get(node)
        if not expected_uid:
            continue
        if not got:
            if require_present:
                failures.append(f"node {node}: expected uid {expected_uid}, got missing")
            continue
        if got.lower() != expected_uid.lower():
            failures.append(f"node {node}: expected uid {expected_uid}, got {got}")
    return failures


def require_node_identity(port: str, node: int, expected_uid: str | None, *,
                          baud: int = 115200,
                          timeout: float = 6.0,
                          context: str = "identity check") -> VersionQuery:
    q = query_versions(port, nodes=[node], baud=baud, timeout=timeout)
    if not expected_uid:
        return q

    failures = identity_failures(q, {node: expected_uid}, require_present=True)
    if failures:
        detail = "; ".join(failures)
        raise SystemExit(f"{context}: target identity changed; aborting to avoid flashing the wrong board ({detail})")
    return q


def lock_node_identity(port: str, node: int, *,
                       baud: int = 115200,
                       timeout: float = 6.0) -> str | None:
    q = query_versions(port, nodes=[node], baud=baud, timeout=timeout)
    uid = q.holder_uids.get(node)
    if uid:
        print(f"locked node {node} identity uid={uid}")
    else:
        print(f"WARN: ESP32 did not report uid for node {node}; identity drift checks disabled")
    return uid


def wait_for_versions(port: str, expected_fw: str, *,
                      nodes: list[int] | None = None,
                      baud: int = 115200,
                      timeout: float = 30.0,
                      query_timeout: float = 8.0,
                      stable_polls: int = 2) -> VersionQuery:
    """Poll APMVER until expected nodes are present and report expected_fw.

    Broadcast app OTA reboots all APM32 nodes together, so enumeration can pass
    through short-lived partial masks. This helper waits for both the target
    versions and, when nodes are known, a stable present_mask before declaring
    the verification result.
    """
    deadline = time.time() + timeout
    expected_nodes = list(nodes) if nodes else None
    required_mask = nodes_to_mask(expected_nodes) if expected_nodes else 0
    stable = 0
    last_query = VersionQuery(versions={}, present_mask=0,
                              expected_nodes=expected_nodes or [], events=[],
                              holder_uids={})

    while time.time() < deadline:
        last_query = query_versions(port, nodes=expected_nodes, baud=baud,
                                    timeout=query_timeout)
        if expected_nodes is None and last_query.expected_nodes:
            expected_nodes = last_query.expected_nodes
            required_mask = nodes_to_mask(expected_nodes)

        failures = version_failures(last_query, expected_fw, expected_nodes)
        mask_ok = True
        if required_mask:
            mask_ok = (last_query.present_mask & required_mask) == required_mask

        if not failures and mask_ok:
            stable += 1
            if stable >= max(1, stable_polls):
                return last_query
        else:
            stable = 0

        time.sleep(1.0)

    return last_query


def wait_for_present_nodes(port: str, *, nodes: list[int] | None = None,
                           baud: int = 115200,
                           timeout: float = 20.0,
                           query_timeout: float = 6.0,
                           stable_polls: int = 2) -> VersionQuery:
    """Wait until the expected enumeration mask is present and stable."""
    deadline = time.time() + timeout
    expected_nodes = list(nodes) if nodes else None
    required_mask = nodes_to_mask(expected_nodes) if expected_nodes else 0
    stable = 0
    last_mask = -1
    best_mask = 0
    best_query: VersionQuery | None = None
    last_query = VersionQuery(versions={}, present_mask=0,
                              expected_nodes=expected_nodes or [], events=[],
                              holder_uids={})

    while time.time() < deadline:
        last_query = query_versions(port, nodes=expected_nodes, baud=baud,
                                    timeout=query_timeout)
        if expected_nodes is None:
            mask = last_query.present_mask
            if bin(mask).count("1") >= bin(best_mask).count("1"):
                best_mask = mask
                best_query = last_query
            if mask == 0x3F and mask == last_mask:
                stable += 1
                if stable >= max(1, stable_polls):
                    last_query.expected_nodes = mask_to_nodes(mask)
                    return last_query
            else:
                stable = 1 if mask == 0x3F else 0
            last_mask = mask
            time.sleep(1.0)
            continue

        mask = last_query.present_mask
        mask_ok = (mask != 0) if required_mask == 0 else (mask & required_mask) == required_mask
        if mask_ok and mask == last_mask:
            stable += 1
            if stable >= max(1, stable_polls):
                return last_query
        elif mask_ok:
            stable = 1
        else:
            stable = 0
        last_mask = mask
        time.sleep(1.0)

    if expected_nodes is None and best_query is not None:
        best_query.expected_nodes = mask_to_nodes(best_mask)
        return best_query
    return last_query


def find_openocd(explicit: str | None = None) -> str:
    if explicit:
        return explicit
    env = os.environ.get("OPENOCD")
    if env:
        return env
    found = shutil.which("openocd") or shutil.which("openocd.exe")
    if found:
        return found
    raise SystemExit("openocd not found. Pass --openocd or set OPENOCD.")


def dump_flash(openocd: str, outputs: list[tuple[pathlib.Path, int, int]],
               cfg: pathlib.Path = OPENOCD_CFG) -> None:
    cmd = [
        openocd,
        "-f", str(cfg),
        "-c", "reset_config none",
        "-c", "adapter speed 480",
        "-c", "init",
        "-c", "halt",
    ]
    for path, addr, size in outputs:
        path.parent.mkdir(parents=True, exist_ok=True)
        # OpenOCD parses -c arguments as Tcl. Use forward slashes and quotes so
        # Windows paths like C:\Users\... are not consumed as escape sequences.
        safe_path = path.resolve().as_posix()
        cmd.extend(["-c", f'dump_image "{safe_path}" 0x{addr:08x} 0x{size:x}'])
    cmd.extend(["-c", "resume", "-c", "shutdown"])
    run_cmd(cmd)


def crc32(data: bytes) -> int:
    return binascii.crc32(data) & 0xFFFFFFFF


def calib_record_valid(page: bytes) -> bool:
    if len(page) < 28:
        return False
    magic = int.from_bytes(page[0:4], "little")
    version = int.from_bytes(page[4:8], "little")
    stored = int.from_bytes(page[24:28], "little")
    return magic == 0x43414C31 and version == 1 and crc32(page[:24]) == stored
