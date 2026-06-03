#!/usr/bin/env python3
"""
motor_test.py — APM32 motor-controller bench test / calibration over the debug UART.

Talks to the APM32 slave's USART1 debug port (PA9 TX / PA10 RX, 115200 8N1) via a
USB-UART bridge. It both *streams every debug line the firmware prints* and drives
the TEST_BUILD command shell, so you can calibrate, move, and watch the MT6701
encoder + protection state from one place.

Two firmware builds matter here:
  * Any build streams debug output (RUN status, "MT6701 raw=...", "CALIB ..."),
    so `monitor` and `angle` work on the production app too.
  * The command shell (`calib`, `move`, `status`, `ping`, `send`, `stop`) needs
    the TEST_BUILD firmware (cmake -DBUILD_TEST_FIRMWARE=ON), which prints "[TS] "
    replies. Build/flash it with flash_bootloader_and_app.command after
    `cmake -S app -B app/build-testfw ... -DBUILD_TEST_FIRMWARE=ON`.
  * To check the encoder before driving the motor, flash the MT6701_DIAG build
    (-DMT6701_DIAG=ON) and use `monitor` / `angle` — it scans the I2C bus and
    streams the raw angle without starting the motor.

Wiring (host USB-UART ↔ APM32):
    APM32 PA9 (TX) ── RX  bridge       APM32 PA10 (RX) ── TX  bridge       GND ── GND
  If `status`/`calib` get no "[TS]" reply, the bridge-TX → PA10 (RX) line is the
  usual suspect (TX/PA9 still streams, so you'll still see debug output).

Usage (auto-detects /dev/cu.wchusbserial* / /dev/tty.usbserial* / /dev/ttyUSB*):
    tools/motor_test.py monitor                 # stream everything (Ctrl-C to stop)
    tools/motor_test.py monitor --seconds 10
    tools/motor_test.py angle  --seconds 10     # capture MT6701 angle + analysis
    tools/motor_test.py status                  # one parsed STATUS (TEST_BUILD)
    tools/motor_test.py ping                    # shell liveness check (TEST_BUILD)
    tools/motor_test.py calib  --seconds 25     # run calibration, capture + verdict
    tools/motor_test.py move 45 3000            # MOVE to 45.00 deg at speed/pwm 3000
    tools/motor_test.py stop                    # emergency stop
    tools/motor_test.py send "CAN_CFG B2 0 0 0" # send a raw shell line

    --port /dev/cu.usbserial-XYZ                # override autodetect
    --quiet                                     # only show parsed/relevant lines

Requires pyserial (in the apm32-dev conda env, or `pip install pyserial`).
"""
import argparse
import glob
import re
import sys
import time

try:
    import serial
except ImportError:
    sys.exit("pyserial not found — `conda activate apm32-dev` or `pip install pyserial`")

DEFAULT_BAUD = 115200
PORT_GLOBS = ("/dev/cu.wchusbserial*", "/dev/cu.usbserial*",
              "/dev/tty.usbserial*", "/dev/ttyUSB*", "/dev/ttyACM*")

# ---- firmware debug-line parsers ------------------------------------------
RE_RAW   = re.compile(r"MT6701 raw=(\d+) angle_x100=(\d+) err=(\d+)")
RE_FAIL  = re.compile(r"MT6701 read_failed last_raw=(\d+) err=(\d+)")
RE_DONE  = re.compile(r"CALIB done fwdDeg=([\-0-9.]+) revDeg=([\-0-9.]+) span=([\-0-9.]+)")
RE_CSTATE= re.compile(r"CALIB state=(\w+) cycle=(\d+) stable=(\d+)/(\d+) raw=(\d+)")
RE_TS    = re.compile(r"\[TS\] (.*)")
RE_KV    = re.compile(r"(\w+)=(-?[0-9.]+)")


def find_port(explicit):
    if explicit:
        return explicit
    for pat in PORT_GLOBS:
        hits = sorted(glob.glob(pat))
        if hits:
            return hits[0]
    sys.exit("no serial port found (tried %s); pass --port" % ", ".join(PORT_GLOBS))


def open_serial(port, baud):
    # Open WITHOUT asserting DTR/RTS — harmless on the APM32 debug UART and avoids
    # disturbing a no-auto-reset bridge (matches ota_flash.py).
    ser = serial.Serial()
    ser.port = port
    ser.baudrate = baud
    ser.timeout = 0.05
    ser.dtr = False
    ser.rts = False
    ser.open()
    time.sleep(0.1)
    ser.reset_input_buffer()
    return ser


class LineReader:
    """Buffers UART bytes into '\\n'-terminated lines with a relative timestamp."""

    def __init__(self, ser):
        self.ser = ser
        self.buf = b""
        self.t0 = time.time()

    def lines(self, seconds):
        """Yield (t, line) for `seconds` (<=0 means until Ctrl-C)."""
        end = (time.time() + seconds) if seconds > 0 else None
        while end is None or time.time() < end:
            chunk = self.ser.read(256)
            if not chunk:
                continue
            self.buf += chunk
            while b"\n" in self.buf:
                raw, self.buf = self.buf.split(b"\n", 1)
                s = raw.strip().decode("utf-8", "replace")
                if s:
                    yield (time.time() - self.t0, s)

    def send(self, cmd):
        self.ser.write((cmd + "\n").encode())
        self.ser.flush()
        print("  >>> %s" % cmd)


def show(t, s):
    print("  [%6.2f] %s" % (t, s))


# ---- subcommands -----------------------------------------------------------
def cmd_monitor(rd, args):
    print("monitor (Ctrl-C to stop)" if args.seconds <= 0 else
          "monitor for %ds" % args.seconds)
    try:
        for t, s in rd.lines(args.seconds):
            show(t, s)
    except KeyboardInterrupt:
        print("\nstopped.")


def cmd_angle(rd, args):
    print("capturing MT6701 angle for %ds — move the rotor...\n" % args.seconds)
    raws, errs, oks = [], [], []
    total = 0
    esp32 = 0
    for t, s in rd.lines(args.seconds):
        total += 1
        if "NimBLE" in s or re.match(r"I \(\d+\)", s) or '"motor":"DC"' in s:
            esp32 += 1
        m = RE_RAW.search(s)
        f = RE_FAIL.search(s)
        if m:
            raw, ax, err = int(m[1]), int(m[2]), int(m[3])
            raws.append(raw); errs.append(err); oks.append(1)
            if not args.quiet:
                show(t, "raw=%-5d angle=%7.2f deg err=%d" % (raw, ax / 100.0, err))
        elif f:
            errs.append(int(f[2])); oks.append(0)
            if not args.quiet:
                show(t, "READ_FAILED last_raw=%s err=%s" % (f[1], f[2]))
        elif not args.quiet:
            show(t, s)

    print("\n--- analysis ---")
    if esp32 > 0:
        print("  WRONG DEVICE: this port is the ESP32 master/gateway (NimBLE / gateway JSON),\n"
              "  not the APM32 debug UART. Connect the USB-UART to the APM32 USART1\n"
              "  (PA9 TX / PA10 RX / GND), or pass the correct --port.")
        return
    if total == 0:
        print("  NO UART output at all — board is silent. The board is hung/unpowered, or the\n"
              "  TX line (PA9 -> bridge RX) / GND is disconnected. (A working board streams a\n"
              "  RUN line ~2x/sec even with the sensor unplugged.)")
        return
    print("angle reads: %d  ok=%d  failed=%d  max_err=%d  (lines seen=%d)"
          % (len(oks), oks.count(1), oks.count(0), max(errs) if errs else 0, total))
    if not raws:
        print("  No successful angle reads, but the board IS talking -> MT6701 I2C is failing\n"
              "  (check SDA/SCL on PB10/PB11, sensor 3V3/GND, pull-ups).")
        return
    span = max(raws) - min(raws)
    print("raw range  : %d .. %d  (sweep %d counts = %.1f deg)"
          % (min(raws), max(raws), span, span * 360 / 16384))
    deltas = [abs(raws[i + 1] - raws[i]) for i in range(len(raws) - 1)]
    if deltas:
        nz = [d for d in deltas if d != 0]
        # ignore the absolute 0/360 wrap (one near-full-scale jump) when judging steps
        non_wrap = [d for d in deltas if d < 8192]
        print("steps      : max(non-wrap)=%d counts  zero-change=%d/%d"
              % (max(non_wrap) if non_wrap else 0, deltas.count(0), len(deltas)))
        staircase = nz and all(min(d % 64, 64 - d % 64) <= 2 for d in nz) and max(nz) >= 32
        if not nz:
            print("  -> angle NEVER changed: stuck / not reading.")
        elif staircase:
            print("  -> SUSPICIOUS ~64-count staircase (low byte not updating?).")
        else:
            print("  -> fine resolution, tracks smoothly (good).")


def _parse_ts_status(s):
    m = RE_TS.search(s)
    if not m or not m.group(1).startswith("STATUS"):
        return None
    return dict((k, v) for k, v in RE_KV.findall(m.group(1)))


def cmd_status(rd, args):
    rd.send("STATUS")
    for t, s in rd.lines(args.seconds or 1.5):
        if not args.quiet:
            show(t, s)
        kv = _parse_ts_status(s)
        if kv:
            print("\nSTATUS: " + "  ".join("%s=%s" % (k, kv[k]) for k in kv))
            return
    print("\nno [TS] STATUS reply — is the TEST_BUILD shell flashed and is PA10 (RX) wired?")


def cmd_ping(rd, args):
    rd.send("PING")
    for t, s in rd.lines(2.0):
        if not args.quiet:
            show(t, s)
        if "[TS] PONG" in s:
            print("\nshell alive (PONG).")
            return
    print("\nno PONG — shell not responding (TEST_BUILD flashed? PA10/RX wired?).")


def cmd_calib(rd, args):
    print("starting calibration (motor will sweep BOTH end stops)...\n")
    rd.send("CALIB")
    started = done = None
    last_state = None
    for t, s in rd.lines(args.seconds):
        if not args.quiet:
            show(t, s)
        if "OK CALIB started" in s or "CALIB started" in s:
            started = t
        cs = RE_CSTATE.search(s)
        if cs and cs.group(1) != last_state:
            last_state = cs.group(1)
            if args.quiet:
                show(t, "state -> %s" % last_state)
        d = RE_DONE.search(s)
        if d:
            done = (float(d[1]), float(d[2]), float(d[3]))
            show(t, "CALIB DONE fwd=%.2f rev=%.2f span=%.2f" % done)
            break

    print("\n--- verdict ---")
    if done:
        print("SUCCESS: fwdDeg=%.2f revDeg=%.2f span=%.2f deg" % done)
    elif started:
        print("STARTED but did not finish within %ds — likely a sensor read failure "
              "(check 'angle'/'monitor' for MT6701 errors) or the motor never reached a stop."
              % args.seconds)
    else:
        print("NOT STARTED — no shell response. TEST_BUILD flashed? PA10 (RX) wired?")
    # confirm via STATUS
    rd.send("STATUS")
    for t, s in rd.lines(1.5):
        kv = _parse_ts_status(s)
        if kv:
            print("STATUS: calib_ok=%s sensor_err=%s status=%s fault=%s"
                  % (kv.get("calib_ok"), kv.get("sensor_err"),
                     kv.get("status"), kv.get("fault")))
            return


def cmd_move(rd, args):
    rd.send("MOVE %d %d" % (int(round(args.angle * 100)), args.speed))
    for t, s in rd.lines(args.seconds):
        show(t, s)


def cmd_stop(rd, args):
    rd.send("STOP")
    for t, s in rd.lines(1.0):
        show(t, s)


def cmd_send(rd, args):
    rd.send(args.line)
    for t, s in rd.lines(args.seconds):
        show(t, s)


# ---- CLI -------------------------------------------------------------------
def main():
    ap = argparse.ArgumentParser(
        description="APM32 motor-controller bench test / calibration over the debug UART.")
    ap.add_argument("--port", help="serial port (default: autodetect USB-UART)")
    ap.add_argument("--baud", type=int, default=DEFAULT_BAUD)
    ap.add_argument("--quiet", action="store_true",
                    help="show only parsed/relevant lines, not the full debug stream")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p = sub.add_parser("monitor", help="stream all debug output");        p.add_argument("--seconds", type=float, default=0)
    p = sub.add_parser("angle", help="capture MT6701 angle + analysis");  p.add_argument("--seconds", type=float, default=10)
    p = sub.add_parser("status", help="one parsed STATUS (TEST_BUILD)");  p.add_argument("--seconds", type=float, default=1.5)
    p = sub.add_parser("ping", help="shell liveness check (TEST_BUILD)")
    p = sub.add_parser("calib", help="run calibration + capture (TEST_BUILD)"); p.add_argument("--seconds", type=float, default=25)
    p = sub.add_parser("move", help="MOVE to angle (TEST_BUILD)")
    p.add_argument("angle", type=float, help="target angle in degrees")
    p.add_argument("speed", type=int, nargs="?", default=0, help="speed/pwm (0 = default)")
    p.add_argument("--seconds", type=float, default=6)
    p = sub.add_parser("stop", help="emergency stop (TEST_BUILD)")
    p = sub.add_parser("send", help="send a raw shell line (TEST_BUILD)")
    p.add_argument("line", help='e.g. "CAN_CFG B2 0 0 0"')
    p.add_argument("--seconds", type=float, default=2.0)

    args = ap.parse_args()
    port = find_port(args.port)
    ser = open_serial(port, args.baud)
    print("port: %s @ %d\n" % (port, args.baud))
    rd = LineReader(ser)
    try:
        {
            "monitor": cmd_monitor, "angle": cmd_angle, "status": cmd_status,
            "ping": cmd_ping, "calib": cmd_calib, "move": cmd_move,
            "stop": cmd_stop, "send": cmd_send,
        }[args.cmd](rd, args)
    finally:
        ser.close()


if __name__ == "__main__":
    main()
