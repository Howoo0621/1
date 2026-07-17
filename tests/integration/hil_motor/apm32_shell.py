"""
HIL harness for the APM32F103 slave (helpers only; fixtures live in conftest.py).

Talks to the firmware's UART1 debug shell (compiled in with
-DBUILD_TEST_FIRMWARE=ON). The shell parses one ASCII command per line
and replies with one or more lines prefixed `[TS] `. Production debug
output on the same UART is filtered out by that prefix.

Named uniquely (not ``conftest``) so this suite can be collected in the
same pytest run as hil_master without a sys.modules['conftest'] clash.
"""

from __future__ import annotations

import glob
import os
import re
import time
from dataclasses import dataclass

import pytest
import serial


DEFAULT_BAUD = 115200
SHELL_PREFIX = "[TS] "
STATUS_RE = re.compile(r"\s(\w+)=(-?\d+)")


def _autodetect_port() -> str:
    env = os.environ.get("APM32_PORT")
    if env:
        return env
    candidates = sorted(
        glob.glob("/dev/cu.wchusbserial*")
        + glob.glob("/dev/cu.usbserial*")
        + glob.glob("/dev/ttyUSB*")
    )
    if not candidates:
        pytest.skip("no USB-UART found under /dev/cu.* — connect the WCH bridge")
    return candidates[0]


@dataclass
class ShellReply:
    """One [TS]-prefixed line returned from the firmware."""
    line: str           # full line minus the prefix and trailing \r\n

    @property
    def ok(self) -> bool:
        return self.line.startswith("OK")

    @property
    def err(self) -> bool:
        return self.line.startswith("ERR")


class DebugShell:
    """Thin wrapper around pyserial that drops non-shell traffic."""

    def __init__(self, port: str, baud: int = DEFAULT_BAUD,
                 timeout: float = 1.0):
        self._ser = serial.Serial(port, baud, timeout=timeout)
        # The firmware polls USART1 RX (single-byte register, no FIFO/IRQ) only
        # once per ~10 ms control-loop tick, so a burst write overruns and bytes
        # are dropped. Pace TX one byte at a time with a gap > one poll period.
        self._tx_byte_gap = 0.0
        # Terminate any partial line stuck in the firmware RX accumulator, then
        # drain so each session starts on a clean line.
        time.sleep(0.05)
        self._ser.write(b"\n")
        self._ser.flush()
        time.sleep(0.1)
        self._ser.reset_input_buffer()

    # ----- low-level I/O -------------------------------------------------

    def close(self) -> None:
        if self._ser.is_open:
            self._ser.close()

    def _readline_filtered(self, deadline: float) -> str | None:
        """Read lines until one is prefixed with SHELL_PREFIX or we time out."""
        while time.monotonic() < deadline:
            remaining = max(0.0, deadline - time.monotonic())
            self._ser.timeout = remaining
            raw = self._ser.readline()
            if not raw:
                return None
            try:
                line = raw.decode("utf-8", errors="replace").rstrip("\r\n")
            except UnicodeDecodeError:
                continue
            if line.startswith(SHELL_PREFIX):
                return line[len(SHELL_PREFIX):]
        return None

    def send(self, cmd: str, *, timeout: float = 2.0,
             expect_lines: int = 1) -> list[ShellReply]:
        """Send a command, wait for `expect_lines` [TS] replies."""
        self._ser.reset_input_buffer()
        payload = (cmd.strip() + "\n").encode("ascii")
        for _b in payload:
            self._ser.write(bytes((_b,)))
            self._ser.flush()
            time.sleep(self._tx_byte_gap)
        deadline = time.monotonic() + timeout
        replies: list[ShellReply] = []
        while len(replies) < expect_lines:
            line = self._readline_filtered(deadline)
            if line is None:
                break
            replies.append(ShellReply(line))
        return replies

    # ----- high-level helpers -------------------------------------------

    def ping(self, *, timeout: float = 1.0) -> bool:
        r = self.send("PING", timeout=timeout)
        return len(r) == 1 and r[0].line == "PONG"

    def status(self, *, timeout: float = 1.0) -> dict[str, int]:
        replies = self.send("STATUS", timeout=timeout)
        if not replies or not replies[0].line.startswith("STATUS"):
            pytest.fail(f"no STATUS reply: {replies}")
        return {m.group(1): int(m.group(2))
                for m in STATUS_RE.finditer(replies[0].line)}

    def move(self, deg: float, speed: int = 0, *,
             timeout: float = 1.0) -> ShellReply:
        cmd = f"MOVE {int(round(deg * 100))} {speed}"
        replies = self.send(cmd, timeout=timeout)
        if not replies:
            pytest.fail(f"no reply to {cmd!r}")
        return replies[0]

    def stop(self, *, timeout: float = 1.0) -> ShellReply:
        return self.send("STOP", timeout=timeout)[0]

    def fault_clear(self, *, timeout: float = 1.0) -> ShellReply:
        return self.send("FAULT_CLR", timeout=timeout)[0]

    def can(self, verb: str, *args, timeout: float = 1.0) -> ShellReply:
        cmd = " ".join(["CAN_" + verb.upper(), *map(str, args)])
        return self.send(cmd, timeout=timeout)[0]

    def calibrate(self, *, timeout: float = 1.0) -> ShellReply:
        """Kick off calibration through the production CAN CONFIG path
        (ext_cmd 0xA5 == CAN_CONFIG_CMD_CALIBRATE), the same branch a real
        master broadcast hits — not the bare CALIB shortcut."""
        return self.can("cfg", f"{CAN_CONFIG_CMD_CALIBRATE:02X}", 0, 0, 0,
                        timeout=timeout)

    def current_ma_avg(self, *, samples: int = 12,
                       gap: float = 0.05) -> tuple[float, list[int]]:
        """Average the firmware's current_ma reading over several STATUS
        snapshots (the per-tick ADC read is noisy). Returns (mean, raw list)."""
        vals: list[int] = []
        for _ in range(samples):
            vals.append(self.status()["current_ma"])
            time.sleep(gap)
        return (sum(vals) / len(vals), vals)

    # ----- polling helpers ----------------------------------------------

    def wait_for(self, predicate, *, timeout: float = 5.0,
                 poll: float = 0.1) -> dict[str, int]:
        """Poll STATUS until predicate(status) is truthy. Returns final status."""
        end = time.monotonic() + timeout
        last: dict[str, int] = {}
        while time.monotonic() < end:
            last = self.status()
            if predicate(last):
                return last
            time.sleep(poll)
        pytest.fail(f"wait_for timeout after {timeout}s. last status={last}")

    def reset_to_idle(self) -> None:
        """Best-effort: stop motion, clear faults. Used in fixture teardown."""
        try:
            self.stop()
        except Exception:
            pass
        try:
            self.fault_clear()
        except Exception:
            pass


# --------------------------------------------------------------------------- #
# Hardware-range constants — keep in sync with app_config.h                   #
# --------------------------------------------------------------------------- #


ANGLE_CALIB_MIN_DEG = 0.0     # ANGLE_CALIB_MIN_DEG in app_config.h
ANGLE_CALIB_MAX_DEG = 60.0    # ANGLE_CALIB_MAX_DEG in app_config.h
ANGLE_OP_MIN_DEG = 1.5        # ANGLE_CALIB_MIN_DEG + ANGLE_LIMIT_MARGIN_REV_DEG
ANGLE_OP_MAX_DEG = 60.0       # ANGLE_CALIB_MAX_DEG - ANGLE_LIMIT_MARGIN_FWD_DEG
POSITION_TOLERANCE_DEG = 1.5  # POSITION_TOLERANCE in app_config.h
POSITION_ARRIVE_DEADBAND_DEG = 0.3   # POSITION_ARRIVE_DEADBAND in app_config.h
STALL_TRIP_MS = 500           # STALL_CURRENT_TRIP_MS

# Trajectory profile limits (app_config.h) — the M08 pass/fail thresholds.
TRAJ_MAX_VEL_DPS = 120.0      # TRAJ_MAX_VEL_DPS
TRAJ_MAX_ACCEL_DPS2 = 360.0   # TRAJ_MAX_ACCEL_DPS2

# Command-execution watchdog: a move stuck in RUNNING this long faults TIMEOUT.
DEFAULT_TIMEOUT_MS = 6000     # DEFAULT_TIMEOUT_MS

# CAN CONFIG ext_cmd that starts the limit-sweep calibration (the 0xA5 path).
CAN_CONFIG_CMD_CALIBRATE = 0xA5

MOTOR_STATUS_IDLE = 0
MOTOR_STATUS_RUNNING = 1
MOTOR_STATUS_ARRIVED = 2
MOTOR_STATUS_ERROR = 3
MOTOR_FAULT_NONE = 0
MOTOR_FAULT_STALL = 1
MOTOR_FAULT_TIMEOUT = 2
MOTOR_FAULT_SENSOR = 3
MOTOR_FAULT_OVERCURRENT = 4
