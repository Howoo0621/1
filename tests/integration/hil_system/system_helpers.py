"""Dual-board (system) HIL helpers for EMBD-22 (L3 integration + L4 acceptance).

The whole system is driven through the ESP32-C3 gateway: host command lines go
in over UART0 (or BLE), and the gateway mirrors every result — its own status
and each APM32 node's CAN feedback — as one-line JSON on UART0. So these helpers
wrap the gateway console (``MasterConsole`` from the hil_master suite) with
system-level verbs: enumerate nodes, drive a height move, watch per-node status,
collect queue/calibration events.

Reuses the hil_master console + BLE client by putting that sibling suite on the
import path (works whether or not hil_master is also being collected).
"""

from __future__ import annotations

import json
import pathlib
import re
import sys
import time

_HIL_MASTER = pathlib.Path(__file__).resolve().parent.parent / "hil_master"
if str(_HIL_MASTER) not in sys.path:
    sys.path.insert(0, str(_HIL_MASTER))

from master_console import MasterConsole  # noqa: E402  (path set above)

# --- gateway/firmware constants (keep in sync with ble_esp32 config) --------
HEIGHT_MIN = 0
HEIGHT_MAX = 254          # height_map.h HEIGHT_CMD_MAX
MOTOR_TOTAL = 6           # app_config.h MOTOR_TOTAL_COUNT
MOTOR_START_DELAY_MS = 800   # DEFAULT_MOTOR_START_DELAY
CALIBRATION_TIMEOUT_MS = 30000
ANGLE_OP_MIN_DEG = 1.5
ANGLE_OP_MAX_DEG = 71.5
# Node feedback status codes (data[0] >> 5) -> gateway JSON string.
NODE_STATUSES = {"standby", "running", "arrived", "error", "sensor_error"}

# A motion timestamp must strictly increase or the gateway rejects it.
_ts = [int(time.time() * 1000)]


def _next_ts() -> int:
    _ts[0] += 1
    return _ts[0]


def parse_json_objects(line: str) -> list[dict]:
    """Extract every ``{...}`` JSON object embedded in a console line."""
    out: list[dict] = []
    for m in re.finditer(r"\{[^{}]*\}", line):
        try:
            out.append(json.loads(m.group(0)))
        except ValueError:
            pass
    return out


def height_window_for_angle_tol(angle_tol_deg: float = 1.5) -> int:
    """Worst-case height counts spanned by ``angle_tol_deg`` of shaft error.

    The height<->angle map is a sin curve over [1.5, 71.5] deg -> [0, 254].
    The local slope dheight/dangle is steepest near mid-travel; we bound it
    with a coarse linear estimate (full span / full angle) times a fudge so the
    ±1.5 deg acceptance maps to a defensible height tolerance.
    """
    deg_span = ANGLE_OP_MAX_DEG - ANGLE_OP_MIN_DEG
    per_deg = HEIGHT_MAX / deg_span          # ~3.6 counts/deg average
    return int(round(angle_tol_deg * per_deg * 1.6)) + 1   # ~9 counts


class SystemGateway:
    """System-level driver over a gateway :class:`MasterConsole`."""

    def __init__(self, con: MasterConsole):
        self.con = con

    # ----- driving --------------------------------------------------------
    def send(self, line: str) -> None:
        self.con.send(line)

    def query(self) -> None:
        self.con.send('{"action":"query"}')

    def estop(self) -> None:
        self.con.send('{"action":"estop"}')

    def calibrate(self) -> None:
        self.con.send("CALIB")

    def move(self, heights, *, limit: float | None = None) -> int:
        """Send a CSV height move (-1 entries skip that motor). Returns the ts."""
        assert len(heights) == MOTOR_TOTAL, "need 6 height entries (-1 to skip)"
        ts = _next_ts()
        parts = [str(ts)] + [("%g" % h) for h in heights]
        if limit is not None:
            parts.append("%g" % limit)
        self.con.send(",".join(parts))
        return ts

    def move_one(self, node_id: int, height: float, others=-1,
                 *, limit: float | None = None) -> int:
        """Move a single node to ``height``; all other slots = ``others``."""
        heights = [others] * MOTOR_TOTAL
        heights[node_id - 1] = height
        return self.move(heights, limit=limit)

    # ----- observing ------------------------------------------------------
    def query_nodes(self, *, timeout: float = 5.0) -> dict[int, dict]:
        """Query and return {node_id: latest report obj} for ids 1..6."""
        self.query()
        nodes: dict[int, dict] = {}
        for line in self.con.read_lines(timeout):
            for obj in parse_json_objects(line):
                nid = obj.get("id")
                if (obj.get("motor") == "DC" and isinstance(nid, int)
                        and 1 <= nid <= MOTOR_TOTAL and obj.get("status") in NODE_STATUSES):
                    nodes[nid] = obj
        return nodes

    def wait_node(self, node_id: int, statuses, *, timeout: float = 12.0) -> dict | None:
        """Read the stream until node ``node_id`` reports one of ``statuses``."""
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            line = self.con.readline()
            if not line:
                continue
            for obj in parse_json_objects(line):
                if obj.get("id") == node_id and obj.get("status") in set(statuses):
                    return obj
        return None

    def collect_events(self, status_pattern: str, *, count: int,
                       timeout: float) -> list[tuple[float, dict]]:
        """Collect up to ``count`` (timestamp, obj) whose status matches the regex."""
        rx = re.compile(status_pattern)
        end = time.monotonic() + timeout
        out: list[tuple[float, dict]] = []
        while time.monotonic() < end and len(out) < count:
            line = self.con.readline()
            if not line:
                continue
            for obj in parse_json_objects(line):
                if isinstance(obj.get("status"), str) and rx.search(obj["status"]):
                    out.append((time.monotonic(), obj))
        return out

    def wait_status(self, status_pattern: str, *, timeout: float = 6.0) -> dict | None:
        got = self.collect_events(status_pattern, count=1, timeout=timeout)
        return got[0][1] if got else None
