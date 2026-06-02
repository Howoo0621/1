"""
Pytest harness for hardware-in-the-loop testing of the ESP32-C3 master/gateway.

Unlike the APM32 slave (which exposes a ``[TS]`` debug shell), the master simply
prints its console log and JSON status reports on UART0 at 115200 baud, and
mirrors every ``ble_message`` to that same UART via ``printf``. So these tests
just observe the UART stream and occasionally inject a JSON command line.

Observable traffic on UART0:
  - Boot banner (once per reset):  "Gateway (ESP32-C3) Started. ..."
  - Periodic status (every report_s, default ~1 s):
        {"motor":"DC", "id":0, "status":"gateway_alive"}
  - Command responses, e.g. sending {"action":"query"} yields:
        {"motor":"DC", "id":0, "status":"queried"}

Fixtures
--------
master : MasterConsole
    Live serial connection to the master's UART0. Port resolution order:
    ``MASTER_PORT`` env var, else the first plausible USB-serial device that is
    NOT the known APM32 WCH bridge. Tests skip cleanly if none is found.
"""

from __future__ import annotations

import glob
import os
import re
import time

import pytest
import serial

DEFAULT_BAUD = 115200

# The APM32 slave console lives on this device (see the HIL setup notes); never
# auto-pick it as the master port.
APM32_HINT = "wchusbserial"


def _autodetect_port() -> str:
    env = os.environ.get("MASTER_PORT")
    if env:
        return env
    candidates = sorted(
        glob.glob("/dev/cu.usbmodem*")
        + glob.glob("/dev/cu.usbserial*")
        + glob.glob("/dev/cu.SLAB_USBtoUART*")
        + glob.glob("/dev/ttyUSB*")
        + glob.glob("/dev/ttyACM*")
    )
    candidates = [c for c in candidates if APM32_HINT not in c]
    if not candidates:
        pytest.skip(
            "no ESP32-C3 master serial port found. Connect the board's UART0 "
            "(or native USB) and/or set MASTER_PORT=/dev/cu.xxxx"
        )
    return candidates[0]


class MasterConsole:
    """Reads the master's UART0 log/JSON stream and injects command lines."""

    def __init__(self, port: str, baud: int = DEFAULT_BAUD, timeout: float = 0.2):
        self._ser = serial.Serial(port, baud, timeout=timeout)
        time.sleep(0.05)
        self._ser.reset_input_buffer()

    def close(self) -> None:
        if self._ser.is_open:
            self._ser.close()

    def reset(self) -> None:
        """Best-effort hardware reset via the bridge's DTR/RTS auto-reset circuit.

        Mirrors the esptool classic reset (RTS->EN). If the bridge does not wire
        DTR/RTS to EN/IO9 this is a no-op, and the boot-banner test will skip.
        """
        try:
            self._ser.setDTR(False)
            self._ser.setRTS(True)   # EN low -> hold in reset
            time.sleep(0.1)
            self._ser.setRTS(False)  # release reset
            time.sleep(0.05)
        except (OSError, serial.SerialException):
            pass
        self._ser.reset_input_buffer()

    def read_lines(self, duration: float) -> list[str]:
        """Collect decoded lines seen on the UART for ``duration`` seconds."""
        end = time.monotonic() + duration
        lines: list[str] = []
        while time.monotonic() < end:
            raw = self._ser.readline()
            if raw:
                lines.append(raw.decode("utf-8", errors="replace").rstrip("\r\n"))
        return lines

    def wait_for(self, pattern: str, *, timeout: float = 6.0) -> str | None:
        """Read lines until one matches ``pattern`` (regex). Returns it or None."""
        rx = re.compile(pattern)
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            raw = self._ser.readline()
            if not raw:
                continue
            line = raw.decode("utf-8", errors="replace").rstrip("\r\n")
            if rx.search(line):
                return line
        return None

    def send(self, line: str) -> None:
        self._ser.reset_input_buffer()
        self._ser.write((line.strip() + "\n").encode("ascii"))
        self._ser.flush()


@pytest.fixture(scope="session")
def master() -> MasterConsole:
    port = _autodetect_port()
    con = MasterConsole(port)
    # Sanity-check there is actually a live master: it should emit a periodic
    # gateway_alive report within a couple of report intervals.
    if con.wait_for(r'"status":\s*"gateway_alive"', timeout=8.0) is None:
        con.close()
        pytest.exit(
            f"No 'gateway_alive' seen on {port}. Is the ESP32-C3 master flashed, "
            "powered, and is this its UART0 console? (override with MASTER_PORT)",
            returncode=2,
        )
    yield con
    con.close()
