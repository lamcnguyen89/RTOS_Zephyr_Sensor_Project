#!/usr/bin/env python3
"""Live terminal dashboard and JSON client for the ESP32 sensor project."""
"""To run this dashboard app, use the command from the project root: .venv/bin/python scripts/sensorctl.py"""

import argparse
import curses
import datetime as dt
import fcntl
import json
import math
import struct
import sys
import termios
import time
from typing import NamedTuple

import serial
from serial.tools.list_ports import comports

PREFIX = b"@sensor "
SENSOR_NAMES = ("Weather", "Light/proximity", "Motion", "GPS", "Compass")
PAGES = ("Overview", "Environment", "GPS and compass", "Tracking", "Settings")
PAGE_KEYS = "oegts"

# Bright foregrounds and dark text on filled labels keep the palette legible
# on both light and dark terminal themes.
RAINBOW = {
    "red": (203, curses.COLOR_RED),
    "orange": (215, curses.COLOR_YELLOW),
    "yellow": (227, curses.COLOR_YELLOW),
    "green": (120, curses.COLOR_GREEN),
    "cyan": (87, curses.COLOR_CYAN),
    "blue": (111, curses.COLOR_BLUE),
    "violet": (183, curses.COLOR_MAGENTA),
}
TAB_COLORS = ("red", "orange", "cyan", "green", "violet")
PANEL_COLORS = {
    "Weather": "orange",
    "Light and proximity": "yellow",
    "Motion": "green",
    "GPS position and time": "cyan",
    "GPS motion": "blue",
    "Compass and calibration": "violet",
    "Trip": "red",
    "Elevation gain and loss": "orange",
    "Walking distance": "green",
    "Return to start": "blue",
    "Sensor switches": "violet",
    "Device preferences": "cyan",
    "Bluetooth": "blue",
}

OVERVIEW_MOON = (
    '    ####',
    '  ####',
    ' ###',
    ' ###',
    ' ###',
    '  ####',
    '    ####',
)


class Palette:
    def __init__(self):
        self.pairs = {}
        if not curses.has_colors() or curses.COLOR_PAIRS <= 2 * len(RAINBOW):
            return

        extended_palette = curses.COLORS >= 256
        dark = 234 if extended_palette else curses.COLOR_BLACK
        for i, (name, (extended, basic)) in enumerate(RAINBOW.items(), 1):
            color = extended if extended_palette else basic
            text = curses.COLOR_BLACK
            if not extended_palette and name in ("red", "blue", "violet"):
                text = curses.COLOR_WHITE
            curses.init_pair(i, color, dark)
            curses.init_pair(i + len(RAINBOW), text, color)
            self.pairs[name] = (curses.color_pair(i), curses.color_pair(i + len(RAINBOW)))

    def accent(self, color, filled=False):
        if not self.pairs:
            return curses.A_BOLD | (curses.A_REVERSE if filled else 0)
        return self.pairs[color][filled] | curses.A_BOLD


class StatusLine(NamedTuple):
    text: str
    color: str


def sensor_status(state, text=None):
    colors = {
        "ok": "green",
        "fix": "green",
        "no_fix": "yellow",
        "saturated": "orange",
        "disabled": "violet",
    }
    return StatusLine(text or f"Status       {state_name(state)}", colors.get(state, "red"))


class SensorSerial(serial.Serial):
    """Keep the CP2102's two ESP32 auto-reset lines inactive together."""

    def _update_dtr_state(self):
        lines = termios.TIOCM_DTR | termios.TIOCM_RTS
        fcntl.ioctl(self.fd, termios.TIOCMBIC, struct.pack("I", lines))

    def _update_rts_state(self):
        # A separate line transition can reboot the ESP32 when opening UART0.
        pass


class SensorLink:
    def __init__(self, port):
        self.port = port
        self.request_id = 0
        self.pending = bytearray()

    def request(self, operation, **arguments):
        self.request_id += 1
        request = {"v": 1, "id": self.request_id, "op": operation, **arguments}
        self.port.write(PREFIX + json.dumps(request, separators=(",", ":")).encode() + b"\n")
        deadline = time.monotonic() + 1.8
        while time.monotonic() < deadline:
            chunk = self.port.read_until(size=4200)
            self.pending.extend(chunk)
            if len(self.pending) > 4200:
                self.pending.clear()
                continue
            if not self.pending.endswith(b"\n"):
                continue
            line = bytes(self.pending)
            self.pending.clear()
            if not line.startswith(PREFIX):
                continue
            try:
                reply = json.loads(line[len(PREFIX):])
            except (ValueError, UnicodeError):
                continue
            if reply.get("id") == self.request_id:
                if reply.get("v") != 1:
                    raise ValueError("Unsupported protocol version")
                return reply
        raise TimeoutError("Waiting for an ESP32 API reply")


def first_snapshot(link, group="all"):
    """A USB bridge can reset the ESP32 when the port first opens."""
    for attempt in range(3):
        try:
            reply = link.request("get_state", group=group)
        except TimeoutError:
            if attempt == 2:
                raise
            continue
        if reply.get("error") != "starting" or attempt == 2:
            return reply
        time.sleep(.3)


def detect_port():
    matches = [port.device for port in comports() if (port.vid, port.pid) == (0x10C4, 0xEA60)]
    if len(matches) != 1:
        raise ValueError("Specify --port when there is not exactly one CP2102 adapter")
    return matches[0]


def measure(value, unit, scale=1, offset=0, precision=2):
    if value is None:
        return "--"
    return f"{value * scale + offset:.{precision}f} {unit}"


def axes(values, unit, scale=1):
    if values is None:
        return "--"
    return "  ".join(f"{axis} {value * scale:+.2f}" for axis, value in zip("XYZ", values)) + f" {unit}"


def distance(value, imperial):
    if value is None:
        return "--"
    if imperial:
        return measure(value, "mi", 1 / 1609.344) if value >= 1609.344 else measure(value, "ft", 1 / .3048)
    return measure(value, "km", .001) if value >= 1000 else measure(value, "m")


def heading(value, unit, tilt=False):
    if value is None:
        return "--"
    if unit == 1:
        return measure(value, "rad", math.pi / 180)
    if unit == (2 if tilt else 3):
        return ("N", "NE", "E", "SE", "S", "SW", "W", "NW")[int((value + 22.5) / 45) % 8]
    return measure(value, "deg", precision=1)


def coordinate(value, labels, mode):
    if value is None:
        return "--"
    direction = labels[value < 0]
    if mode == 1:
        whole, minutes = divmod(math.floor(abs(value) * 60000 + .5), 60000)
        return f"{whole}° {minutes / 1000:06.3f}′ {direction}"
    return f"{abs(value):.5f}° {direction}"


def state_name(state):
    return state.replace("_", " ")


def format_declination(arcminutes):
    """Display the signed arcminutes from the protocol as degrees and minutes."""
    degrees, minutes = divmod(abs(arcminutes), 60)
    direction = " W" if arcminutes < 0 else " E" if arcminutes > 0 else ""
    return f"{degrees}° {minutes:02d}′{direction}"


def environment_panels(data):
    weather, light, motion = (data[key] for key in ("weather", "light", "motion"))
    units = data["settings"]["units"]
    imperial = units[0] == 1
    feet = units[1] == 0
    altitude_calibration = data["settings"].get("altitude_calibration", {})
    altitude_unit, altitude_scale = ("ft", 1 / .3048) if feet else ("m", 1)
    source = "manual" if altitude_calibration.get("active") else "default"
    pressure = weather.get("pressure_pa")
    accel_unit, accel_scale = (("g", 1), ("m/s²", 9.80665), ("ft/s²", 9.80665 / .3048))[units[3]]
    gyro_unit, gyro_scale = (("deg/s", 1), ("rad/s", math.pi / 180), ("rpm", 1 / 6))[units[4]]
    lux = light.get("lux")
    proximity = "saturated" if light.get("saturated") else light.get("proximity", "--")
    return [
        ("Weather", [
            sensor_status(weather["status"]),
            f"Temperature  {measure(weather.get('temperature_c'), '°F' if imperial else '°C', 1.8 if imperial else 1, 32 if imperial else 0)}",
            f"Humidity     {measure(weather.get('humidity_pct'), '% RH')}",
            f"Pressure     {measure(pressure, 'inHg' if imperial else 'hPa', 1/3386.389 if imperial else .01)}",
            f"Altitude est {measure(weather.get('altitude_m'), 'ft' if feet else 'm', 1/.3048 if feet else 1)}",
            f"Sea level    {measure(altitude_calibration.get('reference_pa', weather.get('reference_pa')), 'hPa', .01)} ({source})",
            f"Saved alt    {measure(altitude_calibration.get('altitude_m'), altitude_unit, altitude_scale)}",
            f"Saved press  {measure(altitude_calibration.get('pressure_pa'), 'hPa', .01)}",
        ]),
        ("Light and proximity", [
            sensor_status(light["status"]),
            f"Illuminance  {measure(lux, 'fc' if units[2] else 'lx', .3048**2 if units[2] else 1)}",
            f"Proximity    {proximity} / 2047",
        ]),
        ("Motion", [
            sensor_status(motion["status"]),
            f"Accel  {axes(motion.get('accel_g'), accel_unit, accel_scale)}",
            f"Gyro   {axes(motion.get('gyro_dps'), gyro_unit, gyro_scale)}",
        ]),
    ]


def gps_panels(data):
    gps, compass, tilt, cal = (data[key] for key in ("gps", "compass", "tilt", "calibration"))
    settings = data["settings"]
    units = settings["units"]
    position = [
        f"Latitude     {coordinate(gps.get('latitude_deg'), 'NS', units[5])}",
        f"Longitude    {coordinate(gps.get('longitude_deg'), 'EW', units[5])}",
    ]
    if units[5] == 2:
        grid = gps.get("mgrs")
        position = ["MGRS         --"]
        if grid:
            zone = f"{grid['zone']:02d}" if grid["zone"] else ""
            position = [
                f"MGRS         {zone}{grid['band']} {grid['square']}",
                f"E / N        {grid['easting_dm']:06d} / {grid['northing_dm']:06d}",
            ]
    local_time = "--"
    if gps.get("utc"):
        utc = dt.datetime.fromisoformat(gps["utc"].replace("Z", "+00:00"))
        local = utc + dt.timedelta(minutes=settings["utc_offset_minutes"])
        clock = "%I:%M:%S %p" if settings["clock_hours"] == 12 else "%H:%M:%S"
        local_time = local.strftime(f"%Y-%m-%d {clock}")
    speed_unit, scale = (("km/h", 3.6), ("mph", 3600 / 1609.344), ("kt", 3600 / 1852))[units[6]]
    north = "true" if compass.get("true_north") else "magnetic"
    received = "Receiving NMEA" if gps["received"] else "No recent NMEA"
    declination = settings["declination_minutes"]
    return [
        ("GPS position and time", [
            sensor_status(gps["status"], f"{received}  |  {state_name(gps['status'])}"),
            *position,
            f"Satellites   {gps.get('satellites', '--')}",
            f"HDOP         {gps.get('hdop') or '--'}",
            f"Local GPS    {local_time}",
        ]),
        ("GPS motion", [
            f"Altitude     {measure(gps.get('altitude_m'), 'ft' if units[6] else 'm', 1/.3048 if units[6] else 1)}",
            f"Speed        {measure(gps.get('speed_mps'), speed_unit, scale)}",
        ]),
        ("Compass and calibration", [
            sensor_status(compass["status"]),
            f"Level        {heading(compass.get('heading_deg'), units[7])} ({north})",
            f"Tilt         {heading(tilt['heading_deg'], settings['fusion_units'][1], tilt=True)}  {tilt['status']}",
            f"Field  {axes(compass.get('field_ut'), 'mG' if units[8] else 'µT', 10 if units[8] else 1)}",
            f"Declination  {format_declination(declination)}",
            f"Calibrated   Level {'yes' if compass.get('level_calibrated') else 'no'} / Tilt {'yes' if tilt['calibrated'] else 'no'}",
            f"Calibration  {cal['state']}  {math.ceil(cal['remaining_ms'] / 1000)}s",
            f"Last result  {cal['level_result'] or '--'} / {cal['tilt_result'] or '--'}",
        ]),
    ]


def session_name(session):
    return "running" if session["running"] else "stopped" if session["started"] else "ready"


def session_status(session, detail, waiting=False):
    color = "yellow" if waiting else "green" if session["running"] else "cyan"
    return StatusLine(f"{session_name(session)}{detail}", color)


def tracking_panels(data):
    trip, elevation, walk, target = (data[key] for key in ("trip", "elevation", "walking", "return"))
    units = data["settings"]["fusion_units"]
    speed_unit, speed_scale = ("mph", 3600 / 1609.344) if units[0] else ("km/h", 3.6)
    altitude_unit, altitude_scale = ("ft", 1 / .3048) if units[3] else ("m", 1)
    walk_source = "GPS" if walk["gps_active"] else "steps" if walk["motion_ready"] else "paused"
    return [
        ("Trip", [
            session_status(trip, f"  |  GPS {state_name(trip['gps'])}", trip["gps"] != "ready"),
            f"Distance     {distance(trip['distance_m'], units[0])}",
            f"Average      {measure(trip['average_mps'], speed_unit, speed_scale)}",
            f"Moving avg   {measure(trip['moving_average_mps'], speed_unit, speed_scale)}",
            f"Elapsed      {trip['elapsed_ms'] / 1000:.0f} s  |  Moving {trip['moving_ms'] / 1000:.0f} s",
        ]),
        ("Elevation gain and loss", [
            session_status(elevation, "  |  pressure ready" if elevation["pressure_ready"]
                           else "  |  waiting for pressure", not elevation["pressure_ready"]),
            f"Gain / loss  {measure(elevation['gain_m'], altitude_unit, altitude_scale)} / {measure(elevation['loss_m'], altitude_unit, altitude_scale)}",
            f"Altitude     {measure(elevation['altitude_m'], altitude_unit, altitude_scale)}",
            f"Reference    {'GPS and pressure' if elevation['gps_referenced'] else 'pressure'}",
        ]),
        ("Walking distance", [
            session_status(walk, f"  |  {walk_source}" if walk["running"] else "",
                           walk["running"] and walk_source == "paused"),
            f"Distance     {distance(walk['distance_m'], units[4])}",
            f"Estimated    {distance(walk['estimated_m'], units[4])}",
            f"Steps        {walk['steps']}",
        ]),
        ("Return to start", [
            f"Start        {'marked' if target['marked'] else 'not marked'}",
            f"Distance     {distance(target['distance_m'], units[2])}",
            f"Bearing      {measure(target['bearing_deg'], 'deg true', precision=1)}",
            f"Turn         {measure(target['arrow_deg'], 'deg', precision=1)}",
        ]),
    ]


def settings_panels(data):
    settings = data["settings"]
    switches = []
    for i, name in enumerate(SENSOR_NAMES):
        enabled = not settings["disabled_mask"] & (1 << i)
        switches.append(StatusLine(f"{i + 1}  {name:<17} {'on' if enabled else 'off'}",
                                   "green" if enabled else "violet"))
    # Earlier firmware can return a settings snapshot without BLE diagnostics.
    bluetooth = data.get("bluetooth", {})
    state = bluetooth.get("state", "unavailable")
    status = {
        "connected": "Connected, waiting for subscription",
        "advertising_error": "Advertising failed, retrying",
        "init_error": "Initialization failed",
    }.get(state, state.capitalize())
    bluetooth_lines = [status]
    if bluetooth and state != "disabled":
        reason = bluetooth["disconnect_reason"]
        bluetooth_lines.extend([
            f"Device name     {bluetooth['name']}",
            f"Queued          {bluetooth['notifications_queued']}",
            f"Notify errors   {bluetooth['notify_errors']}",
            f"Last BLE error  {bluetooth['last_error'] or '—'}",
            f"Last disconnect {f'0x{reason:02x}' if reason else '—'} (HCI)",
        ])
    return [
        ("Sensor switches", switches),
        ("Device preferences", [
            f"Step length  {settings['step_cm']} cm",
            f"Clock        {settings['clock_hours']}-hour",
            f"UTC offset   {settings['utc_offset_minutes']:+d} min",
            f"Declination  {format_declination(settings['declination_minutes'])}",
            f"OLED invert  {'on' if settings['oled_inverted'] else 'off'}",
        ]),
        ("Bluetooth", bluetooth_lines),
    ]


def dashboard_panels(data, page):
    if page == 0:
        environment = environment_panels(data)
        return environment + [gps_panels(data)[0]] + tracking_panels(data)[:1]
    return (environment_panels, gps_panels, tracking_panels, settings_panels)[page - 1](data)


FOOTERS = (
    "",
    "Units  1 Weather  2 Altitude  3 Light  4 Accel  5 Gyro    A Calibrate altitude  Z Reset",
    "Units  1 Position  2 Speed  3 Heading  4 Field  5 Tilt    c Level  v Tilt  x Cancel cal",
    "1–5 Units: Trip/Tilt/Return/Elevation/Walk    T Trip  E Elevation  W Walk  M Mark start",
    "1–5 Sensors    +/- Step    [/] UTC offset    h Clock    d Declination    i OLED    R Reset",
)


class Dashboard:
    def __init__(self, screen, link):
        self.screen = screen
        self.link = link
        self.tab = 0
        self.scroll = 0
        self.data = None
        self.notice = StatusLine("Connecting to ESP32...", "yellow")
        self.link_error = ""
        self.confirm_reset = False

    def draw(self):
        screen = self.screen
        screen.erase()
        height, width = screen.getmaxyx()
        accent = self.palette.accent

        def draw_line(y, x, line, span, attr=0):
            if 0 <= y < height and 0 <= x < width - 1 and span > 0:
                screen.addnstr(y, x, line, min(span, width - x - 1), attr)

        x = 0
        for text, color in ((" ESP32 ", "red"), (" SENSOR ", "orange"), (" MONITOR ", "yellow")):
            draw_line(0, x, text, len(text), accent(color, filled=True))
            x += len(text)
        if self.data and width >= 48:
            seconds = (self.data["sampled_ms"] + self.data["age_ms"]) / 1000
            uptime = f" USB · Up {dt.timedelta(seconds=int(seconds))} "
            draw_line(0, width - len(uptime) - 1, uptime, len(uptime), accent("cyan"))

        x = 0
        names = PAGES if width >= 90 else ("Overview", "Env", "GPS", "Track", "Setup")
        for i, (key, name, color) in enumerate(zip(PAGE_KEYS, names, TAB_COLORS)):
            label = f" [{key}] {name} " if width >= 60 else f" [{key}] "
            draw_line(1, x, label, len(label), accent(color, filled=i == self.tab))
            x += len(label) + 1
            if x >= width - 1:
                break

        for i, color in enumerate(RAINBOW):
            left = i * (width - 1) // len(RAINBOW)
            right = (i + 1) * (width - 1) // len(RAINBOW)
            draw_line(2, left, "━" * (right - left), right - left, accent(color))

        body_end = max(3, height - 3)
        if self.data:
            panels = dashboard_panels(self.data, self.tab)
            columns = 2 if width >= 92 else 1
            span = width // columns
            total_rows = sum(max(len(rows) for _, rows in panels[start:start + columns]) + 2
                             for start in range(0, len(panels), columns))
            if self.tab == 0:
                total_rows += len(OVERVIEW_MOON) + 1
            self.max_scroll = max(0, total_rows - (body_end - 3) - 1)
            self.scroll = min(self.scroll, self.max_scroll)
            y = 3 - self.scroll
            for start in range(0, len(panels), columns):
                row_height = 0
                for column, (title, rows) in enumerate(panels[start:start + columns]):
                    x = column * span
                    color = PANEL_COLORS[title]
                    label = f" {title} "
                    if 3 <= y < body_end:
                        draw_line(y, x, label, span - 1, accent(color, filled=True))
                        rule_width = span - len(label) - 1
                        draw_line(y, x + len(label), "─" * rule_width, rule_width, accent(color))
                    for i, row in enumerate(rows, 1):
                        if 3 <= y + i < body_end:
                            if isinstance(row, StatusLine):
                                draw_line(y + i, x, "▌", 1, accent(row.color))
                                row = row.text
                            draw_line(y + i, x + 2, row, span - 3)
                    row_height = max(row_height, len(rows))
                y += row_height + 2
            if self.tab == 0:
                moon_width = max(map(len, OVERVIEW_MOON))
                left = max(0, (width - moon_width) // 2)
                for i, line in enumerate(OVERVIEW_MOON):
                    if 3 <= y + i < body_end:
                        draw_line(y + i, left, line, moon_width, accent("yellow"))
        else:
            self.max_scroll = 0

        if height >= 6:
            draw_line(height - 3, 0, FOOTERS[self.tab], width)
            draw_line(height - 2, 0, " o/e/g/t/s Tabs   ↑/↓ Scroll   q Quit ", width, accent("violet"))
        if height >= 4:
            status = StatusLine(self.link_error, "red") if self.link_error else self.notice
            draw_line(height - 1, 0, f" {status.text} ", width, accent(status.color, filled=True))
        screen.refresh()

    def key_action(self, key):
        if key in map(ord, PAGE_KEYS):
            self.tab = PAGE_KEYS.index(chr(key))
            self.scroll = 0
        elif key == curses.KEY_UP:
            self.scroll = max(0, self.scroll - 1)
        elif key == curses.KEY_DOWN:
            self.scroll = min(self.max_scroll, self.scroll + 1)
        elif self.data:
            command = self.command_for(key)
            if command:
                operation, arguments = command
                try:
                    response = self.link.request(operation, **arguments)
                    self.notice = (StatusLine("Command applied", "green") if response["ok"]
                                   else StatusLine(state_name(response["error"]), "red"))
                except (TimeoutError, ValueError) as error:
                    self.notice = StatusLine(str(error), "red")

    def command_for(self, key):
        settings = self.data["settings"]
        if self.tab == 1 and key in (ord("A"), ord("Z")):
            if self.data["elevation"]["running"]:
                self.notice = StatusLine("Stop Elevation tracking before changing the reference.", "yellow")
                return None
            if key == ord("Z"):
                return "reset_altitude_calibration", {}
            feet = settings["units"][1] == 0
            unit = "ft" if feet else "m"
            altitude = self.read_number(f"Known altitude ({unit}): ", float, "Enter a numeric altitude")
            if altitude is None:
                return None
            meters = altitude * (.3048 if feet else 1)
            if not math.isfinite(meters) or not -2000 <= meters <= 20000:
                self.notice = StatusLine("Use -2000 to 20000 m or the equivalent in feet.", "yellow")
                return None
            return "calibrate_altitude", {"value": round(meters * 100)}
        digit = key - ord("1")
        if 0 <= digit < 5:
            if self.tab == 1:
                slot = digit
                count = (2, 2, 2, 3, 3)[digit]
            elif self.tab == 2 and digit < 4:
                slot = (5, 6, 7, 8)[digit]
                options = ((0, 1, 2), (0, 1, 2), (0, 1, 3), (0, 1))[digit]
                current = settings["units"][slot]
                value = options[(options.index(current) + 1) % len(options)] if current in options else 0
                return "set_units", {"slot": slot, "value": value}
            elif self.tab == 2 and digit == 4:
                return "set_fusion_units", {"slot": 1, "value": (settings["fusion_units"][1] + 1) % 3}
            elif self.tab == 3:
                count = 3 if digit == 1 else 2
                return "set_fusion_units", {"slot": digit, "value": (settings["fusion_units"][digit] + 1) % count}
            elif self.tab == 4:
                return "set_enabled", {"slot": digit, "value": int(bool(settings["disabled_mask"] & (1 << digit)))}
            else:
                return None
            return "set_units", {"slot": slot, "value": (settings["units"][slot] + 1) % count}
        if self.tab == 2:
            ops = {ord("c"): "calibrate_level", ord("v"): "calibrate_tilt", ord("x"): "cancel_calibration"}
            if key in ops:
                return ops[key], {}
        if self.tab == 3:
            if key == ord("M"):
                return "mark_start", {}
            sessions = {ord("T"): ("trip", "trip"), ord("E"): ("elevation", "elevation"),
                        ord("W"): ("walking", "walk")}
            if key in sessions:
                name, op = sessions[key]
                return op + ("_stop" if self.data[name]["running"] else "_start"), {}
        if self.tab == 4:
            return self.settings_action(key, settings)
        return None

    def settings_action(self, key, settings):
        was_confirmed = self.confirm_reset
        self.confirm_reset = key == ord("R") and not was_confirmed
        if key in (ord("+"), ord("-")):
            return "set_step_cm", {"value": settings["step_cm"] + (1 if key == ord("+") else -1)}
        if key in (ord("["), ord("]")):
            return "set_utc_offset_minutes", {"value": settings["utc_offset_minutes"] + (15 if key == ord("]") else -15)}
        if key == ord("h"):
            return "set_clock_hours", {"value": 24 if settings["clock_hours"] == 12 else 12}
        if key == ord("i"):
            return "set_oled_inverted", {"value": int(not settings["oled_inverted"])}
        if key == ord("d"):
            value = self.read_number("Declination in signed arcminutes (east +, west -): ",
                                     int, "Enter signed whole arcminutes")
            if value is not None:
                return "set_declination_minutes", {"value": value}
        if key == ord("R"):
            if was_confirmed:
                return "reset_settings", {"value": 1}
            self.notice = StatusLine("Press R again to reset stored preferences and calibration.", "yellow")
        return None

    def read_number(self, prompt, parse, error):
        screen = self.screen
        height, width = screen.getmaxyx()
        if width <= len(prompt) + 8:
            self.notice = StatusLine("Widen terminal to enter a value", "yellow")
            return None
        screen.move(height - 1, 0)
        screen.clrtoeol()
        screen.addstr(prompt)
        screen.timeout(-1)
        curses.echo()
        try:
            value = screen.getstr(min(16, width - len(prompt) - 1)).decode()
            return parse(value) if value else None
        except ValueError:
            self.notice = StatusLine(error, "yellow")
            return None
        finally:
            curses.noecho()
            screen.timeout(100)

    def run(self):
        try:
            curses.curs_set(0)
        except curses.error:
            pass
        self.palette = Palette()
        self.screen.timeout(100)
        next_read = 0
        while True:
            self.draw()
            key = self.screen.getch()
            if key in (ord("q"), 27):
                return
            if key >= 0:
                self.key_action(key)
                if self.tab != 4:
                    self.confirm_reset = False
            if time.monotonic() >= next_read:
                try:
                    reply = self.link.request("get_state")
                    if reply["ok"]:
                        self.data = reply["data"]
                        self.link_error = ""
                        if self.notice.text == "Connecting to ESP32...":
                            self.notice = StatusLine("Live", "green")
                    else:
                        self.link_error = state_name(reply["error"])
                except (TimeoutError, ValueError) as error:
                    self.link_error = str(error) + (" | showing last sample" if self.data else "")
                next_read = time.monotonic() + .65


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", help="ESP32 port, e.g. /dev/ttyUSB0 (auto-detected by default)")
    modes = parser.add_subparsers(dest="mode")
    modes.add_parser("watch", help="open the full-screen dashboard (default)")
    dump = modes.add_parser("json", help="read JSON snapshots")
    dump.add_argument("--group", choices=("all", "environment", "gps", "tools", "settings", "bluetooth"),
                      default="all")
    dump.add_argument("--follow", action="store_true", help="print one snapshot per line until Ctrl-C")
    action = modes.add_parser("command", help="send one protocol operation")
    action.add_argument("operation")
    action.add_argument("--slot", type=int)
    action.add_argument("--value", type=int)
    args = parser.parse_args()
    try:
        port = SensorSerial(None, 115200, timeout=.12, write_timeout=1, exclusive=True)
        port.dtr = False
        port.rts = False
        port.port = args.port or detect_port()
        port.open()
        with port:
            link = SensorLink(port)
            if args.mode == "command":
                startup = first_snapshot(link, "settings")
                if not startup["ok"]:
                    print(json.dumps(startup))
                    return 1
                arguments = {field: getattr(args, field) for field in ("slot", "value")
                             if getattr(args, field) is not None}
                reply = link.request(args.operation, **arguments)
                print(json.dumps(reply))
                return 0 if reply["ok"] else 1
            if args.mode == "json":
                reply = first_snapshot(link, args.group)
                while True:
                    print(json.dumps(reply), flush=True)
                    if not args.follow:
                        return 0 if reply["ok"] else 1
                    time.sleep(1)
                    reply = link.request("get_state", group=args.group)
            else:
                curses.wrapper(lambda screen: Dashboard(screen, link).run())
    except KeyboardInterrupt:
        return 0
    except (serial.SerialException, TimeoutError, ValueError, curses.error) as error:
        print(f"sensorctl: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
