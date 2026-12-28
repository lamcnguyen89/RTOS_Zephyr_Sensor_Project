"use strict";

const byId = (id) => document.getElementById(id);
const selectAll = (selector) => [...document.querySelectorAll(selector)];
const write = (id, value) => { byId(id).textContent = value; };
const dash = "—";
const unitOptions = [
  ["°C / hPa", "°F / inHg"], ["Feet", "Meters"], ["Lux", "Foot-candles"],
  ["g", "m/s²", "ft/s²"], ["deg/s", "rad/s", "RPM"],
  ["Decimal degrees", "Degrees & decimal minutes", "MGRS"], ["m / km/h", "ft / mph", "ft / knots"],
  ["Degrees", "Radians", null, "Cardinal"], ["µT", "mG"],
];
const fusionOptions = [
  ["Metric", "Imperial"], ["Degrees", "Radians", "Cardinal"],
  ["Metric", "Imperial"], ["Meters", "Feet"], ["Metric", "Imperial"],
];
const titles = {
  overview: "Overview", navigation: "GPS & Compass", tracking: "Tracking", settings: "Settings",
};
const chartOptions = {
  temperature: {key: "temperature_c", source: "weather", color: "--orange"},
  humidity: {key: "humidity_pct", source: "weather", color: "--cyan"},
  pressure: {key: "pressure_pa", source: "weather", color: "--mint"},
  light: {key: "lux", source: "light", color: "--yellow"},
};
const foot = .3048;
const mile = 1609.344;
const pi = Math.PI;
const directions = ["N", "NE", "E", "SE", "S", "SW", "W", "NW"];
const sensorControls = selectAll("[data-sensor]");
const unitControls = selectAll("[data-unit], [data-fusion]");
const commandButtons = selectAll("[data-op]:is(button)");
const preferenceForms = selectAll("form[data-op]");
const settingsFields = ["step", "utc-offset"].map(byId);
const declinationForm = byId("declination-form");
const {direction: declinationDirection, degrees: declinationDegrees, minutes: declinationMinutes} = declinationForm.elements;
const controls = [...sensorControls, ...unitControls, ...commandButtons, ...settingsFields,
  declinationDirection, declinationDegrees, declinationMinutes,
  ...selectAll("form button"), byId("clock-hours"), byId("oled-inverted"),
  byId("known-altitude"), byId("known-altitude-unit"), byId("calibrate-altitude-button")];
const history = [];
let snapshot;
let poll;
let commanding = false;
let online = false;
let requestId = 0;
// Android serves these same files at a local WebView origin and supplies a BLE message port.
const androidDashboard = location.origin === "https://esp32-dashboard.invalid";
let androidPort;
let androidRequest;

if (androidDashboard) {
  document.title = "Midnight Sensor Display";
  const brand = byId("dashboard-brand");
  brand.replaceChildren(brand.firstElementChild, document.title);
  window.addEventListener("message", (event) => {
    if (androidPort || event.data !== "esp32-dashboard" || event.ports.length !== 1) return;
    androidPort = event.ports[0];
    androidPort.onmessage = ({data}) => {
      const request = androidRequest;
      androidRequest = null;
      if (request) {
        try {
          const {response, error} = JSON.parse(data);
          if (error) request.reject(new Error(error));
          else request.resolve(JSON.parse(response));
        } catch (error) {
          request.reject(error);
        }
      }
    };
    refresh();
  });
}

function bluetoothApi(command) {
  if (!androidPort) throw new Error("Waiting for the Android Bluetooth connection.");
  return new Promise((resolve, reject) => {
    androidRequest = {resolve, reject};
    androidPort.postMessage(JSON.stringify(command));
  });
}

function rows(id, values) {
  byId(id).replaceChildren(...values.map(([label, content]) => {
    const row = document.createElement("div");
    const term = document.createElement("dt");
    const value = document.createElement("dd");
    term.textContent = label;
    value.textContent = content;
    row.append(term, value);
    return row;
  }));
}

function metric(value, unit, scale = 1, offset = 0, digits = 1) {
  return Number.isFinite(value) ? [(value * scale + offset).toFixed(digits), unit] : [dash, ""];
}

function display(parts) {
  return parts.filter(Boolean).join(" ");
}

function putMetric(id, parts) {
  write(id, parts[0]);
  write(id + "-unit", parts[1]);
}

function friendly(status) {
  const names = {
    ok: "Online", fix: "Satellite fix", no_fix: "No satellite fix", no_data: "No recent data",
    disabled: "Disabled", unavailable: "Unavailable", saturated: "Saturated", error: "Sensor error",
    ready: "Ready", weak_fix: "Weak GPS fix",
  };
  return names[status] || status || dash;
}

function duration(seconds) {
  if (!Number.isFinite(seconds) || seconds < 0) return dash;
  const whole = Math.floor(seconds);
  return [Math.floor(whole / 3600), Math.floor(whole / 60) % 60, whole % 60]
    .map((part) => String(part).padStart(2, "0")).join(":");
}

function distance(value, imperial) {
  if (imperial) return display(value >= mile ? metric(value, "mi", 1 / mile, 0, 2) : metric(value, "ft", 1 / foot));
  return display(value >= 1000 ? metric(value, "km", .001, 0, 2) : metric(value, "m"));
}

function heading(value, unit, compass = false) {
  if (!Number.isFinite(value)) return dash;
  const direction = directions[Math.floor((value + 22.5) / 45) % directions.length];
  if (unit === (compass ? 3 : 2)) return direction;
  const angle = display(unit === 1 ? metric(value, "rad", pi / 180, 0, 2) : metric(value, "°"));
  return `${angle} ${direction}`;
}

function coordinate(value, hemispheres, unit) {
  if (!Number.isFinite(value)) return dash;
  const direction = hemispheres[value < 0 ? 1 : 0];
  if (unit !== 1) return `${Math.abs(value).toFixed(5)}° ${direction}`;
  const thousandths = Math.round(Math.abs(value) * 60000);
  return `${Math.floor(thousandths / 60000)}° ${((thousandths % 60000) / 1000).toFixed(3).padStart(6, "0")}′ ${direction}`;
}

function localClock(utc, settings) {
  if (!utc) return dash;
  const shifted = new Date(Date.parse(utc) + settings.utc_offset_minutes * 60000);
  return new Intl.DateTimeFormat(undefined, {
    timeZone: "UTC", year: "numeric", month: "short", day: "numeric",
    hour: "numeric", minute: "2-digit", second: "2-digit", hour12: settings.clock_hours === 12,
  }).format(shifted);
}

function chartFormat(series, imperial, lightUnit) {
  return {
    temperature: imperial ? ["°F", 1.8, 32] : ["°C", 1, 0],
    humidity: ["% RH", 1, 0],
    pressure: imperial ? ["inHg", 1 / 3386.389, 0] : ["hPa", .01, 0],
    light: lightUnit ? ["fc", foot ** 2, 0] : ["lx", 1, 0],
  }[series];
}

function renderEnvironment(data) {
  const {weather, light, motion, gps, settings: {units}} = data;
  const imperial = units[0] === 1;
  const pressure = display(metric(weather.pressure_pa, ...chartFormat("pressure", imperial), imperial ? 2 : 1));
  putMetric("temp", metric(weather.temperature_c, ...chartFormat("temperature", imperial)));
  write("humidity", metric(weather.humidity_pct, "")[0]);
  putMetric("light-level", metric(light.lux, ...chartFormat("light", imperial, units[2])));
  write("weather-state", friendly(weather.status));
  write("pressure-summary", pressure === dash ? "" : `${pressure} pressure`);
  write("light-state", light.saturated ? "Proximity saturated" : friendly(light.status));
  write("gps-summary", friendly(gps.status));
  write("gps-note", gps.received ? `Receiving NMEA · ${gps.satellites ?? 0} satellites` : "");
  rows("environment-data", [
    ["Pressure", pressure],
    ["Estimated altitude", display(units[1] === 0 ? metric(weather.altitude_m, "ft", 1 / foot) : metric(weather.altitude_m, "m"))],
    ["Sea-level reference", display(metric(weather.reference_pa, "hPa", .01, 0, 2))],
    ["Proximity", light.saturated ? "Saturated" : light.proximity == null ? dash : `${light.proximity} / 2047`],
  ]);
  const {altitude_calibration: calibration} = data.settings;
  const feet = units[1] === 0;
  rows("altitude-calibration-data", [
    ["Source", calibration?.active ? "Manual calibration" : "Default reference"],
    ["Saved altitude", display(metric(calibration?.altitude_m, feet ? "ft" : "m", feet ? 1 / foot : 1))],
    ["Saved pressure", display(metric(calibration?.pressure_pa, "hPa", .01, 0, 2))],
  ]);
  write("altitude-calibration-help", data.elevation.running
    ? "Stop Elevation tracking before changing the reference."
    : "Enter the known elevation at your current location.");
  const [accelUnit, accelScale] = [["g", 1], ["m/s²", 9.80665], ["ft/s²", 9.80665 / foot]][units[3]];
  const [gyroUnit, gyroScale] = [["deg/s", 1], ["rad/s", pi / 180], ["RPM", 1 / 6]][units[4]];
  write("motion-state", motion.status === "ok" ? "Accelerometer & gyroscope" : friendly(motion.status));
  byId("motion-data").replaceChildren(
    axisGroup("Acceleration", motion.accel_g, accelUnit, accelScale),
    axisGroup("Gyroscope", motion.gyro_dps, gyroUnit, gyroScale),
  );
}

function axisGroup(title, values, unit, scale) {
  const group = document.createElement("div");
  group.className = "axis-group";
  const name = document.createElement("h3");
  name.textContent = `${title} · ${unit}`;
  group.append(name);
  for (const [i, axis] of [..."XYZ"].entries()) {
    const cell = document.createElement("div");
    const label = document.createElement("span");
    const value = document.createElement("strong");
    label.textContent = axis;
    value.textContent = metric(values?.[i], "", scale, 0, 2)[0];
    cell.append(label, value);
    group.append(cell);
  }
  return group;
}

function renderNavigation({gps, compass, tilt, calibration, settings}) {
  const {units, fusion_units: fusion, declination_minutes: declination} = settings;
  const grid = gps.mgrs;
  const position = units[5] === 2
    ? [["MGRS", grid ? `${grid.zone ? String(grid.zone).padStart(2, "0") : ""}${grid.band} ${grid.square} ${String(grid.easting_dm).padStart(6, "0")} ${String(grid.northing_dm).padStart(6, "0")}` : dash]]
    : [["Latitude", coordinate(gps.latitude_deg, "NS", units[5])], ["Longitude", coordinate(gps.longitude_deg, "EW", units[5])]];
  const [speedUnit, speedScale] = [["km/h", 3.6], ["mph", 3600 / mile], ["knots", 3600 / 1852]][units[6]];
  write("gps-state", gps.received ? `Receiving NMEA · ${friendly(gps.status)}` : friendly(gps.status));
  rows("gps-data", [
    ...position, ["Altitude", display(units[6] ? metric(gps.altitude_m, "ft", 1 / foot) : metric(gps.altitude_m, "m"))],
    ["Ground speed", display(metric(gps.speed_mps, speedUnit, speedScale))],
    ["Satellites", gps.satellites ?? dash], ["HDOP", gps.hdop || dash],
    ["Local GPS time", localClock(gps.utc, settings)],
  ]);
  const [fieldUnit, fieldScale] = units[8] ? ["mG", 10] : ["µT", 1];
  const magnitude = Math.abs(declination);
  const hemisphere = declination < 0 ? " W" : declination > 0 ? " E" : "";
  write("compass-state", compass.status === "ok" ? (compass.true_north ? "True north" : "Magnetic north") : friendly(compass.status));
  rows("compass-data", [
    ["Level heading", heading(compass.heading_deg, units[7], true)],
    ["Tilt heading", tilt.status === "ok" ? heading(tilt.heading_deg, fusion[1]) : friendly(tilt.status)],
    ...[..."XYZ"].map((axis, i) => [`Field ${axis}`, display(metric(compass.field_ut?.[i], fieldUnit, fieldScale))]),
    ["Declination", `${Math.floor(magnitude / 60)}° ${magnitude % 60}′${hemisphere}`],
  ]);
  write("calibration-state", calibration.state === "idle" ? "Idle" :
    `${calibration.state === "tilt" ? "Tilt" : "Level"} calibration · ${Math.ceil(calibration.remaining_ms / 1000)} s remaining`);
  rows("calibration-data", [
    ["Level", calibration.level_result || (compass.level_calibrated ? "Calibrated" : "Uncalibrated")],
    ["Tilt", calibration.tilt_result || (tilt.calibrated ? "Calibrated" : "Uncalibrated")],
  ]);
}

function trackingState(session) {
  return session.running ? "Running" : session.started ? "Stopped" : "Ready";
}

function trackingButton(id, session, operation, label) {
  const button = byId(id);
  button.dataset.op = `${operation}_${session.running ? "stop" : "start"}`;
  button.textContent = `${session.running ? "Stop" : "Start"} ${label}`;
}

function renderTracking({trip, walking, elevation, return: target, settings}) {
  const units = settings.fusion_units;
  const [speed, scale] = units[0] ? ["mph", 3600 / mile] : ["km/h", 3.6];
  const [height, heightScale] = units[3] ? ["ft", 1 / foot] : ["m", 1];
  write("trip-state", `${trackingState(trip)} · GPS ${friendly(trip.gps).toLowerCase()}`);
  rows("trip-data", [
    ["Distance", distance(trip.distance_m, units[0])], ["Average speed", display(metric(trip.average_mps, speed, scale))],
    ["Moving average", display(metric(trip.moving_average_mps, speed, scale))],
    ["Elapsed", duration(trip.elapsed_ms / 1000)], ["Moving time", duration(trip.moving_ms / 1000)],
  ]);
  const source = walking.gps_active ? "GPS" : walking.motion_ready ? "Step estimate" : "Waiting for data";
  write("walking-state", trackingState(walking) + (walking.running ? ` · ${source}` : ""));
  rows("walking-data", [["Distance", distance(walking.distance_m, units[4])],
    ["Estimated distance", distance(walking.estimated_m, units[4])], ["Steps", walking.steps]]);
  write("elevation-state", `${trackingState(elevation)} · ${elevation.pressure_ready ? "Pressure available" : "Waiting for pressure"}`);
  rows("elevation-data", [
    ["Gain", display(metric(elevation.gain_m, height, heightScale))],
    ["Loss", display(metric(elevation.loss_m, height, heightScale))],
    ["Altitude", display(metric(elevation.altitude_m, height, heightScale))],
    ["Reference", elevation.gps_referenced ? "GPS and pressure" : "Pressure"],
  ]);
  write("return-state", target.marked ? "Start marked" : "No saved start");
  rows("return-data", [
    ["Distance", distance(target.distance_m, units[2])],
    ["Bearing", display(metric(target.bearing_deg, "° true"))],
    ["Turn", Number.isFinite(target.arrow_deg) ?
      `${Math.abs(target.arrow_deg).toFixed(0)}° ${target.arrow_deg < 0 ? "left" : "right"}` : dash],
  ]);
  trackingButton("trip-action", trip, "trip", "trip");
  trackingButton("walking-action", walking, "walk", "walk");
  trackingButton("elevation-action", elevation, "elevation", "tracking");
}

function syncControls() {
  const active = online && !commanding && Boolean(snapshot);
  controls.forEach((control) => { control.disabled = !active; });
  if (!snapshot) return;
  const {settings, calibration, trip} = snapshot;
  for (const control of unitControls) {
    const {unit, fusion} = control.dataset;
    const value = unit !== undefined ? settings.units[unit] : settings.fusion_units[fusion];
    control.value = [...control.options].some((option) => Number(option.value) === value) ? value : "";
  }
  for (const control of sensorControls) control.checked = !(settings.disabled_mask & (1 << Number(control.dataset.sensor)));
  byId("oled-inverted").checked = settings.oled_inverted;
  byId("clock-hours").value = settings.clock_hours;
  const values = [settings.step_cm, settings.utc_offset_minutes];
  settingsFields.forEach((field, i) => { if (!field.dataset.dirty) field.value = values[i]; });
  if (!declinationForm.dataset.dirty) {
    const saved = settings.declination_minutes;
    declinationDirection.value = saved < 0 ? "-1" : "1";
    declinationDegrees.value = Math.floor(Math.abs(saved) / 60);
    declinationMinutes.value = Math.abs(saved) % 60;
  }

  if (active) {
    const calibrating = calibration.state !== "idle";
    commandButtons.filter(({dataset}) => dataset.op === "cancel_calibration")
      .forEach((button) => { button.disabled = !calibrating; });
    commandButtons.filter(({dataset}) => ["calibrate_level", "calibrate_tilt"].includes(dataset.op))
      .forEach((button) => { button.disabled = calibrating; });
    byId("calibrate-altitude-button").disabled = snapshot.elevation.running ||
      !Number.isFinite(snapshot.weather.pressure_pa);
    document.querySelector('[data-op="reset_altitude_calibration"]').disabled =
      snapshot.elevation.running || !settings.altitude_calibration?.active;
    byId("trip-action").disabled = !trip.running && trip.gps !== "ready";
    document.querySelector('[data-op="mark_start"]').disabled = trip.gps !== "ready";
  }
}

function collectHistory(data) {
  const time = data.sampled_ms;
  if (time < (history.at(-1)?.time ?? 0)) history.length = 0;
  if (time === history.at(-1)?.time) return;
  const sample = {time};
  for (const [name, {key, source}] of Object.entries(chartOptions)) {
    sample[name] = data[source].status === "ok" ? data[source][key] ?? null : null;
  }
  history.push(sample);
  if (history.length > 60) history.shift();
}

function drawChart() {
  const canvas = byId("chart");
  if (!canvas.clientWidth) return;
  const {clientWidth: width, clientHeight: height} = canvas;
  const ratio = Math.min(window.devicePixelRatio || 1, 2);
  canvas.width = Math.floor(width * ratio);
  canvas.height = Math.floor(height * ratio);
  const pen = canvas.getContext("2d");
  pen.scale(ratio, ratio);
  const series = byId("chart-select").value;
  const [unit, scale, offset] = chartFormat(series, snapshot?.settings.units[0] === 1, snapshot?.settings.units[2]);
  const values = history.map((sample) => Number.isFinite(sample[series]) ? sample[series] * scale + offset : null);
  const valid = values.filter(Number.isFinite);
  const frame = {left: 43, right: width - 13, top: 14, bottom: height - 16};
  byId("chart-empty").hidden = valid.length > 0;
  write("chart-empty", history.length > 1 ? "No recent readings for this sensor" : "Waiting for readings");
  write("chart-range", dash);
  if (!valid.length || frame.right <= frame.left) return;

  const low = Math.min(...valid);
  const high = Math.max(...valid);
  const padding = Math.max((high - low) * .1, .01, high === low ? Math.abs(high) * .015 : 0);
  const min = low - padding;
  const max = high + padding;
  const digits = unit === "inHg" || max - min < .3 ? 2 : 1;
  const fmt = (value) => value.toFixed(digits);
  write("chart-range", `${fmt(low)}–${fmt(high)} ${unit}`);
  canvas.setAttribute("aria-label", `${byId("chart-select").selectedOptions[0].text}: ${fmt(low)} to ${fmt(high)} ${unit}`);

  const palette = getComputedStyle(canvas);
  const colorValue = (token) => palette.getPropertyValue(token).trim();
  pen.strokeStyle = colorValue("--line");
  pen.fillStyle = colorValue("--muted");
  pen.setLineDash([3, 4]);
  pen.font = "10px monospace";
  pen.textAlign = "right";
  for (let i = 0; i <= 3; i++) {
    const y = frame.top + (frame.bottom - frame.top) * i / 3;
    pen.beginPath();
    pen.moveTo(frame.left, y);
    pen.lineTo(frame.right, y);
    pen.stroke();
    pen.fillText(fmt(max - (max - min) * i / 3), frame.left - 5, y + 3);
  }
  const first = history[0].time;
  const last = history.at(-1).time;
  const heightSpan = frame.bottom - frame.top;
  const widthSpan = frame.right - frame.left;
  const color = colorValue(chartOptions[series].color);
  pen.setLineDash([]);
  pen.fillStyle = pen.strokeStyle = color;
  pen.lineWidth = 2;
  pen.beginPath();
  let previous = null;
  let latest = null;
  for (const [i, value] of values.entries()) {
    if (value === null) {
      previous = null;
      continue;
    }
    const x = last === first ? frame.right : frame.left + widthSpan * (history[i].time - first) / (last - first);
    const y = frame.bottom - heightSpan * (value - min) / (max - min);
    if (previous) {
      pen.lineTo(x, previous[1]);
      pen.lineTo(x, y);
    } else {
      pen.moveTo(x, y);
    }
    previous = latest = [x, y];
  }
  pen.stroke();
  pen.fillRect(latest[0] - 3, latest[1] - 3, 6, 6);
}

function renderBluetooth(bluetooth) {
  const states = {
    disabled: "Disabled", starting: "Starting", advertising: "Advertising",
    connected: "Connected · waiting for subscription", streaming: "Streaming",
    init_error: "Initialization failed", advertising_error: "Advertising failed · retrying",
  };
  if (!bluetooth) {
    rows("bluetooth-data", [["Status", "Unavailable"]]);
    return;
  }
  const fields = [["Status", states[bluetooth.state] ?? bluetooth.state]];
  if (bluetooth.state !== "disabled") {
    fields.push(
      ["Device name", bluetooth.name],
      ["Notifications queued", bluetooth.notifications_queued],
      ["Notification errors", bluetooth.notify_errors],
      ["Last Bluetooth error", bluetooth.last_error || dash],
      ["Last disconnect (HCI)", bluetooth.disconnect_reason ? `0x${bluetooth.disconnect_reason.toString(16).padStart(2, "0")}` : dash],
    );
  }
  rows("bluetooth-data", fields);
}

function render() {
  if (!snapshot) return;
  write("uptime", duration(snapshot.sampled_ms / 1000));
  renderEnvironment(snapshot);
  renderNavigation(snapshot);
  renderTracking(snapshot);
  renderBluetooth(snapshot.bluetooth);
  syncControls();
  drawChart();
}

function connection(mode, text) {
  byId("connection").className = `badge ${mode}`;
  write("connection", text);
}

function feedback(text, failed = false) {
  const block = byId("feedback");
  block.hidden = !text;
  block.className = failed ? "feedback error" : "feedback";
  block.textContent = text;
}

// Both transports use the same request envelope, response checks, and error messages.
async function api(command) {
  const id = command ? ++requestId : 0;
  const abort = new AbortController();
  const timeout = setTimeout(() => abort.abort(), 4000);
  try {
    let reply;
    if (androidDashboard) {
      reply = await bluetoothApi({v: 1, id, ...(command || {op: "get_state"})});
    } else {
      const response = await fetch("/api/v1", {
        cache: "no-store", signal: abort.signal,
        ...(command ? {
          method: "POST", headers: {"Content-Type": "application/json"},
          body: JSON.stringify({v: 1, id, ...command}),
        } : {}),
      });
      if (!response.ok) throw new Error(`ESP32 returned HTTP ${response.status}`);
      reply = await response.json();
    }
    if (reply.v !== 1) throw new Error("Unsupported API version");
    if (reply.id !== id) throw new Error("Unexpected response from the ESP32");
    if (!reply.ok) throw new Error({
      gps_fix_required: "A usable GPS fix is required.",
      walking_running: "Stop walking before changing the step length.",
      compass_unavailable: "The compass is unavailable.",
      motion_unavailable: "The motion sensor is unavailable.",
      weather_disabled: "Enable the weather sensor first.",
      pressure_unavailable: "Pressure readings are unavailable.",
      elevation_running: "Stop Elevation tracking before changing the reference.",
      altitude_out_of_range: "Enter an altitude between −2,000 and 20,000 meters.",
    }[reply.error] || String(reply.error).replaceAll("_", " "));
    return reply.data;
  } finally {
    clearTimeout(timeout);
  }
}

// A poll reads fresh data while commands temporarily pause polling.
function refresh() {
  if (poll || commanding) return;
  poll = (async () => {
    try {
      snapshot = await api();
      const age = Math.max(0, snapshot.age_ms);
      online = age < 2500;
      connection(online ? "" : "waiting", online ? "Live" : "Stale");
      write("freshness", online ? "Readings refresh about once a second." : `Last sample is ${Math.round(age / 1000)} s old.`);
      collectHistory(snapshot);
      render();
    } catch (error) {
      online = false;
      connection("offline", "Disconnected");
      write("freshness", snapshot ? "Connection lost. Showing the last readings." :
        androidDashboard ? error.message : "Waiting for the ESP32. Check your Wi-Fi connection.");
      syncControls();
    } finally {
      poll = null;
    }
  })();
}

async function send(operation, arguments_ = {}, field) {
  if (commanding || !online) return;
  commanding = true;
  syncControls();
  feedback("");
  try {
    // Finish an in-flight read before sending a write over the single BLE request channel.
    await poll;
    await api({op: operation, ...arguments_});
    if (field) delete field.dataset.dirty;
    if (operation === "reset_settings") {
      [...settingsFields, declinationForm].forEach((control) => { delete control.dataset.dirty; });
    }
    feedback("Command applied.");
  } catch (error) {
    feedback(error.name === "AbortError" ? "The ESP32 did not confirm the command. Check device state before retrying." : error.message, true);
  } finally {
    commanding = false;
    refresh();
  }
}

function changeView() {
  const requested = location.hash.slice(1);
  const id = Object.hasOwn(titles, requested) ? requested : "overview";
  for (const view of selectAll(".view")) view.hidden = view.id !== id;
  for (const link of selectAll(".navigation a")) {
    if (link.hash === `#${id}`) link.setAttribute("aria-current", "page");
    else link.removeAttribute("aria-current");
  }
  write("view-title", titles[id]);
  drawChart();
}

for (const select of unitControls) {
  const {unit, fusion} = select.dataset;
  const names = unit !== undefined ? unitOptions[unit] : fusionOptions[fusion];
  for (const [index, name] of names.entries()) if (name) select.add(new Option(name, index));
  select.addEventListener("change", () => send(unit !== undefined ? "set_units" : "set_fusion_units",
    {slot: Number(unit ?? fusion), value: Number(select.value)}));
}
for (const checkbox of sensorControls) {
  checkbox.addEventListener("change", () => send("set_enabled", {slot: Number(checkbox.dataset.sensor), value: Number(checkbox.checked)}));
}
for (const button of commandButtons) {
  button.addEventListener("click", () => {
    const operation = button.dataset.op;
    if (operation === "reset_settings") {
      if (!window.confirm("Reset saved sensor settings, including compass and altitude calibration?")) return;
      send(operation, {value: 1});
    } else {
      send(operation);
    }
  });
}
for (const form of preferenceForms) {
  const field = form.elements.value;
  field.addEventListener("input", () => { field.dataset.dirty = "true"; });
  form.addEventListener("submit", (event) => {
    event.preventDefault();
    send(form.dataset.op, {value: field.valueAsNumber}, field);
  });
}
declinationForm.addEventListener("input", () => { declinationForm.dataset.dirty = "true"; });
declinationForm.addEventListener("submit", (event) => {
  event.preventDefault();
  const magnitude = declinationDegrees.valueAsNumber * 60 + declinationMinutes.valueAsNumber;
  if (magnitude > 180 * 60) {
    feedback("Enter a magnetic declination of 180° 0′ or less.", true);
    return;
  }
  send("set_declination_minutes", {value: Number(declinationDirection.value) * magnitude}, declinationForm);
});
byId("altitude-calibration-form").addEventListener("submit", (event) => {
  event.preventDefault();
  const input = byId("known-altitude");
  const meters = input.valueAsNumber * (byId("known-altitude-unit").value === "ft" ? foot : 1);
  if (!Number.isFinite(meters) || meters < -2000 || meters > 20000) {
    feedback("Enter an altitude between −2,000 and 20,000 meters, or the equivalent in feet.", true);
    return;
  }
  send("calibrate_altitude", {value: Math.round(meters * 100)});
});
byId("clock-hours").addEventListener("change", (event) => send("set_clock_hours", {value: Number(event.target.value)}));
byId("oled-inverted").addEventListener("change", (event) => send("set_oled_inverted", {value: Number(event.target.checked)}));
byId("chart-select").addEventListener("change", drawChart);
window.addEventListener("hashchange", changeView);
window.addEventListener("resize", drawChart);
syncControls();
changeView();
refresh();
setInterval(refresh, 1000);
