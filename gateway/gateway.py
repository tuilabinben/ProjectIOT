"""SmartGarden PC gateway.

T08  reads the hub over the local network, sends the data to CoreIOT and passes commands back
T10  local monitoring and control page on http://localhost:8080
T15  uses the CoreIOT gateway API, so the hub and node appear there as child devices

Readings are also saved to readings.csv, and held while CoreIOT is unreachable.
"""
import csv
import json
import threading
import time
import urllib.parse
import urllib.request
from collections import deque
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

import paho.mqtt.client as mqtt

HERE = Path(__file__).parent
PERIOD = 5  # seconds between readings
SUMMARY_EVERY = 60  # seconds between "telemetry sent" lines: one per reading would bury the button presses
HUB, NODE = "Garden_hub_gw", "Garden_node_gw"  # child devices

KEYS = {HUB: {"temperature": "t", "humidity": "h", "pump": "pump"},
        NODE: {"soil_moisture": "soil", "water_level": "water", "valve": "valve"}}
# RPC method or shared attribute
COMMANDS = {"setValve": "valve", "van_a": "valve", "setPump": "pump", "bom": "pump"}
CSV_COLUMNS = ["temperature", "humidity", "soil_moisture", "water_level", "valve", "pump"]


def split(data):
    """Readings per child device. A device with no sensor value is offline (the node can go silent)."""
    devices = {}
    for name, keys in KEYS.items():
        values = {key: data[src] for key, src in keys.items() if isinstance(data.get(src), (int, float, bool))}
        if set(values) - {"valve", "pump"}:
            devices[name] = values
    return devices


def is_on(value):
    return str(value).lower() in ("true", "1")


def parse_command(name, value):
    """('valve' | 'pump', on) for a method or attribute we know, else None."""
    if name not in COMMANDS:
        return None
    return COMMANDS[name], is_on(value)


def auto_watering(data, now):
    """Should the valve and pump run? Same limits as the CoreIOT rule chain."""
    soil, water = data.get("soil"), data.get("water")
    if soil is None or water is None or water < 20:  # node silent or tank empty: stop
        return False
    if soil < 30:
        return True
    if soil >= 60:
        return False
    return now  # in between: keep, so it does not flicker


def selftest():
    assert auto_watering({"soil": 10, "water": 50}, False) and not auto_watering({"soil": 70, "water": 50}, True)
    assert auto_watering({"soil": 45, "water": 50}, True) and not auto_watering({"soil": 45, "water": 50}, False)
    assert not auto_watering({"soil": 10, "water": 5}, True) and not auto_watering({}, True)
    assert split({"t": 30.5, "h": None, "pump": False, "valve": True}) == {HUB: {"temperature": 30.5, "pump": False}}
    assert split({"soil": 6, "valve": True})[NODE] == {"soil_moisture": 6, "valve": True}
    assert parse_command("setValve", True) == ("valve", True)
    assert parse_command("bom", "false") == ("pump", False)
    assert parse_command("reboot", True) is None


class Gateway:
    def __init__(self, hub_url, client=None, csv_path=HERE / "readings.csv"):
        self.hub_url = hub_url.rstrip("/")
        self.client = client            # None = local only (no token yet)
        self.csv_path = csv_path
        self.latest = {}                # last /data answer from the hub
        self.hub_online = None
        self.announced = set()          # child devices CoreIOT currently shows as connected
        self.waiting = deque(maxlen=20000)  # (time in ms, readings) not sent yet: about 27 h
        self.events = deque(maxlen=50)
        self.alerts = set()
        self.unsent_events = deque(maxlen=500)  # event log entries not yet copied to CoreIOT
        self.last_event_ms = 0
        self.last_summary = 0
        self.outputs = {}               # valve/pump state as last seen or set by us
        self.lock = threading.Lock()    # so our own command is never mistaken for a change made at the hub
        self.auto = False               # local automation: off until switched on from the page

    # ---- records ----
    def event(self, text):
        line = time.strftime("%H:%M:%S ") + text
        self.events.appendleft(line)
        # unique time per event: CoreIOT keeps only one value per key per millisecond
        self.last_event_ms = max(int(time.time() * 1000), self.last_event_ms + 1)
        entry = {"ts": self.last_event_ms, "values": {"event": text}}
        if self.cloud_online():  # at once, so the CoreIOT log does not lag behind the button
            self.client.publish("v1/devices/me/telemetry", json.dumps(entry), qos=1)
        else:
            self.unsent_events.append(entry)
        print(line, flush=True)

    def cloud_online(self):
        return bool(self.client and self.client.is_connected())

    def check_alerts(self, data):
        for text, key, limit in (("Dry soil", "soil", 25), ("Water tank almost empty", "water", 20)):
            value = data.get(key)
            if value is None:
                continue
            if value < limit and text not in self.alerts:
                self.alerts.add(text)
                self.event(f"WARNING: {text} ({value} %)")
            elif value >= limit + 10 and text in self.alerts:  # margin, so it does not flicker
                self.alerts.discard(text)
                self.event(f"Cleared: {text}")

    def save(self, devices):
        row = {key: value for values in devices.values() for key, value in values.items()}
        new = not self.csv_path.exists()
        with self.csv_path.open("a", newline="") as f:
            writer = csv.DictWriter(f, ["time"] + CSV_COLUMNS + ["cloud"])
            if new:
                writer.writeheader()
            writer.writerow({"time": time.strftime("%Y-%m-%d %H:%M:%S"), "cloud": int(self.cloud_online()), **row})

    # ---- local network side ----
    def read_hub(self):
        try:
            with urllib.request.urlopen(self.hub_url + "/data", timeout=4) as reply:
                data = json.load(reply)
            if not isinstance(data, dict):
                raise ValueError("not an object")
        except (OSError, ValueError):
            data = None
        online = data is not None
        if online != self.hub_online:
            self.event("Hub connected" if online else f"Hub not reachable at {self.hub_url}")
            self.hub_online = online
        self.latest = data or {}
        return data

    def command(self, what, on, source):
        body = urllib.parse.urlencode({"what": what, "on": int(on)}).encode()
        label = f"{what} {'ON' if on else 'OFF'} from {source}"
        with self.lock:
            try:
                urllib.request.urlopen(self.hub_url + "/set", body, timeout=5).close()
            except OSError:
                self.event(f"FAILED: {label} (hub not reachable)")
                return False
            self.outputs[what] = self.latest[what] = bool(on)
        self.event(label + self.report(what, bool(on)))
        return True

    def report(self, what, on):
        """Send one valve/pump change to CoreIOT now instead of at the next reading; say what happened."""
        if not self.client:
            return ""
        device = NODE if what == "valve" else HUB
        reading = (int(time.time() * 1000), {device: {what: on}})
        if self.cloud_online() and device in self.announced:
            self.publish("telemetry", {device: [{"ts": reading[0], "values": {what: on}}]})
            return ", sent to CoreIOT"
        self.waiting.append(reading)
        return ", waiting to send to CoreIOT"

    def note_outside_changes(self, data):
        """A change we did not make came from the hub's own page or the main (Hub_s3) dashboard."""
        for what in ("valve", "pump"):
            if what not in data:
                continue
            on = bool(data[what])
            if self.outputs.get(what, on) != on:
                self.event(f"{what} {'ON' if on else 'OFF'} at the hub (its web page or the main dashboard)")
            self.outputs[what] = on

    def set_auto(self, on, source="gateway page"):
        self.auto = on
        self.event(f"Auto mode {'ON' if on else 'OFF'} from {source}")
        if self.cloud_online() and HUB in self.announced:
            self.publish_auto()

    def publish_auto(self):
        """Keep CoreIOT's copy of the Auto mode switch the same as the local one (T15)."""
        self.publish("attributes", {HUB: {"auto": self.auto}})

    def run_auto(self, data):
        on = auto_watering(data, bool(data.get("valve")))
        for what in ("valve", "pump"):
            if bool(data.get(what)) != on:
                self.command(what, on, "gateway Auto mode")

    # ---- CoreIOT side (gateway API) ----
    def publish(self, topic, payload):
        self.client.publish("v1/gateway/" + topic, json.dumps(payload), qos=1)

    def sync(self, devices):
        """Mirror which child devices are alive, then send everything that is waiting."""
        if not self.cloud_online():
            return
        if self.unsent_events:  # on the gateway device itself, so it never marks a child device active
            batch = [self.unsent_events.popleft() for _ in range(len(self.unsent_events))]
            self.client.publish("v1/devices/me/telemetry", json.dumps(batch), qos=1)
        for name in set(devices) - self.announced:
            self.publish("connect", {"device": name})
            if name == HUB:
                self.publish_auto()  # it may have changed while CoreIOT was out of reach
        for name in self.announced - set(devices):
            self.publish("disconnect", {"device": name})
        self.announced = set(devices)
        backlog = len(self.waiting)
        while self.waiting:
            message = {}
            for _ in range(min(50, len(self.waiting))):
                ts, readings = self.waiting.popleft()
                for name, values in readings.items():
                    message.setdefault(name, []).append({"ts": ts, "values": values})
            self.publish("telemetry", message)
        if backlog > 1:
            self.event(f"Telemetry: uploaded {backlog} stored readings to CoreIOT")
        if devices and time.time() - self.last_summary >= SUMMARY_EVERY:
            self.last_summary = time.time()
            values = ", ".join(f"{key} {value}" for readings in devices.values() for key, value in readings.items()
                               if key not in ("valve", "pump"))
            self.event(f"Telemetry sent to CoreIOT: {values}")

    def step(self):
        with self.lock:
            data = self.read_hub()
            if data:
                self.note_outside_changes(data)
        devices = split(data) if data else {}
        if data:
            self.check_alerts(data)
            self.save(devices)
            if self.client and devices:
                self.waiting.append((int(time.time() * 1000), devices))
            if self.auto:
                self.run_auto(data)
        self.sync(devices)

    def on_connect(self, client, userdata, flags, reason_code, properties):
        if reason_code.is_failure:
            self.event(f"CoreIOT refused the connection: {reason_code} (check the token)")
            return
        self.event(f"CoreIOT connected, {len(self.waiting)} stored readings to send")
        self.announced = set()  # tell CoreIOT again which devices are alive
        client.subscribe([("v1/gateway/rpc", 1), ("v1/gateway/attributes", 1)])

    def on_disconnect(self, client, userdata, flags, reason_code, properties):
        self.event("CoreIOT connection lost, storing readings")

    def on_message(self, client, userdata, message):
        try:  # a bad message must not stop the MQTT thread
            body = json.loads(message.payload)
            data = body["data"]
            if message.topic == "v1/gateway/rpc":
                self.on_rpc(body["device"], data["id"], data["method"], data.get("params"))
            else:  # shared attributes changed, e.g. a dashboard switch
                for key, value in data.items():
                    found = parse_command(key, value)
                    if key == "auto":
                        self.set_auto(is_on(value), "CoreIOT dashboard")
                    elif found:
                        self.command(*found, "CoreIOT dashboard")
        except (ValueError, KeyError, TypeError, AttributeError) as error:
            self.event(f"Ignored a bad CoreIOT message: {error!r}")

    def on_rpc(self, device, request_id, method, params):
        found = parse_command(method, params)
        if method == "setAuto":
            self.set_auto(is_on(params), "CoreIOT dashboard")
            answer = {"success": True}
        elif method == "getAuto":
            answer = self.auto
        elif found:
            answer = {"success": self.command(*found, "CoreIOT dashboard")}
        elif method in ("getValve", "getPump"):
            answer = bool(self.latest.get(method[3:].lower()))
        else:
            answer = {"error": "unknown method"}
        self.publish("rpc", {"device": device, "id": request_id, "data": answer})

    def state(self):
        return {"hub": bool(self.hub_online), "cloud": self.cloud_online(), "waiting": len(self.waiting),
                "data": self.latest, "events": list(self.events), "alerts": list(self.alerts), "auto": self.auto}


PAGE = """<!doctype html>
<html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>SmartGarden gateway</title>
<style>
:root{--ink:#191919;--muted:#666;--line:#e3e5e8;--brand:#1c5fc4;--good:#0aac23;--warn:#fbb315;--bad:#dc3c3d}
*{box-sizing:border-box}
body{margin:0;background:#f4f5f7;color:var(--ink);font:14px/1.45 "Segoe UI",system-ui,sans-serif}
header{display:flex;flex-wrap:wrap;align-items:center;gap:16px;padding:12px 24px;background:#fff;border-bottom:3px solid var(--brand)}
header img{width:36px;height:36px;object-fit:cover;object-position:left}  /* square icon only, the wordmark is cut off */
h1{font-size:18px;margin:0}header p,small,.muted{margin:0;color:var(--muted);font-size:12px}
.chips{display:flex;flex-wrap:wrap;gap:8px;margin-left:auto}
.chip{display:flex;align-items:center;gap:6px;padding:4px 12px;border:1px solid var(--line);border-radius:99px;font-size:12px}
.chip i{width:8px;height:8px;border-radius:50%;background:var(--muted)}.chip.ok i{background:var(--good)}.chip.bad i{background:var(--bad)}
main{display:grid;grid-template-columns:320px 1fr;gap:16px;max-width:1040px;margin:0 auto;padding:20px}
section{background:#fff;border:1px solid var(--line);border-radius:8px;padding:16px;min-width:0}
.wide{grid-column:1/-1}
h2{margin:0 0 12px;color:var(--muted);font-size:12px;letter-spacing:.06em;text-transform:uppercase}
.tiles{display:grid;grid-template-columns:repeat(auto-fit,minmax(160px,1fr));gap:12px}
.tile{border:1px solid var(--line);border-radius:8px;padding:12px 14px}
.tile b{display:block;margin:2px 0;font-size:30px;font-weight:600}.tile b span{margin-left:4px;font-size:15px;font-weight:400;color:var(--muted)}
.mark{margin-right:5px;font-style:normal;font-weight:700}.ok .mark{color:var(--good)}.warn .mark{color:var(--warn)}.bad .mark{color:var(--bad)}.info .mark{color:var(--brand)}
.row{display:flex;align-items:center;gap:10px;padding:10px 0;border-top:1px solid var(--line)}
.row div{flex:1}.row strong,.row small{display:block}
.switch{position:relative;width:44px;height:24px;border:0;border-radius:99px;background:#b9bdc4;cursor:pointer}
.switch::after{content:"";position:absolute;top:3px;left:3px;width:18px;height:18px;border-radius:50%;background:#fff;transition:left .15s}
.switch[aria-checked=true]{background:var(--brand)}.switch[aria-checked=true]::after{left:23px}
.switch:disabled{opacity:.4;cursor:not-allowed}.switch:focus-visible{outline:2px solid var(--brand);outline-offset:2px}
.scroll{max-height:320px;overflow:auto}
table{width:100%;border-collapse:collapse}
th,td{padding:7px 8px;border-bottom:1px solid var(--line);text-align:left;vertical-align:top}
th{position:sticky;top:0;background:#fff;color:var(--muted);font-size:12px;font-weight:600}
td:nth-child(-n+2){white-space:nowrap}td:first-child{font-variant-numeric:tabular-nums}
footer{padding:0 20px 20px;text-align:center}
@media(max-width:720px){main{grid-template-columns:1fr;padding:12px}.chips{margin-left:0}}
</style>
<header>
  <img src="/logo.png" alt="CoreIOT">
  <div><h1>SmartGarden Gateway</h1><p>Local monitoring and control</p></div>
  <div class="chips" role="status">
    <span class="chip" id="hub"><i></i><span>Hub</span></span>
    <span class="chip" id="cloud"><i></i><span>CoreIOT</span></span>
    <span class="chip" id="queue"><i></i><span>Queue</span></span>
  </div>
</header>
<main>
  <section class="wide"><h2>Live readings</h2><div class="tiles">
    <div class="tile">Air temperature<b><output id="t">--</output><span>&deg;C</span></b><small id="t-state"></small></div>
    <div class="tile">Air humidity<b><output id="h">--</output><span>%</span></b><small id="h-state"></small></div>
    <div class="tile">Soil moisture<b><output id="soil">--</output><span>%</span></b><small id="soil-state"></small></div>
    <div class="tile">Tank level<b><output id="water">--</output><span>%</span></b><small id="water-state"></small></div>
  </div></section>
  <section><h2>Controls</h2>
    <div class="row"><div><strong>Auto mode</strong><small>Waters below 30 % soil, stops at 60 % or tank under 20 %</small></div><span id="auto-text"></span>
      <button class="switch" id="auto" role="switch" aria-label="Auto mode" aria-checked="false"></button></div>
    <div class="row"><div><strong>Watering valve</strong><small>Servo on the plant node</small></div><span id="valve-text"></span>
      <button class="switch" id="valve" role="switch" aria-label="Watering valve" aria-checked="false"></button></div>
    <div class="row"><div><strong>Pump</strong><small>Buzzer on the hub</small></div><span id="pump-text"></span>
      <button class="switch" id="pump" role="switch" aria-label="Pump" aria-checked="false"></button></div>
  </section>
  <section><h2>Event log</h2><div class="scroll"><table>
    <thead><tr><th>Time</th><th>Level</th><th>Event</th></tr></thead><tbody id="events"></tbody>
  </table></div></section>
</main>
<footer class="muted" id="updated">Loading...</footer>
<script>
const $ = id => document.getElementById(id);
const warnings = {t: '', h: '', soil: 'Dry soil', water: 'Water tank almost empty'};  // tile -> alert name
let data = {};

function el(tag, props, ...children) {  // textContent only: event text is never parsed as HTML
  const node = Object.assign(document.createElement(tag), props);
  node.append(...children);
  return node;
}
function badge(kind, icon, text) {
  return el('span', {className: kind}, el('i', {className: 'mark', textContent: icon}), text);
}
function chip(id, ok, text) {
  $(id).className = 'chip ' + (ok ? 'ok' : 'bad');
  $(id).lastElementChild.textContent = text;
}
function level(text) {
  if (text.startsWith('WARNING')) return badge('warn', '\\u26A0', 'Warning');
  if (/^(FAILED|CoreIOT refused|Ignored)/.test(text)) return badge('bad', '\\u2715', 'Error');
  if (/not reachable|connection lost/.test(text)) return badge('bad', '\\u2715', 'Offline');
  if (text.startsWith('Cleared')) return badge('ok', '\\u2713', 'Resolved');
  return badge('info', '\\u25CF', 'Info');
}
function show(state) {
  data = state.data;
  chip('hub', state.hub, 'Hub ' + (state.hub ? 'online' : 'offline'));
  chip('cloud', state.cloud, 'CoreIOT ' + (state.cloud ? 'online' : 'offline'));
  chip('queue', state.waiting === 0, state.waiting + ' readings queued');
  for (const [key, alert] of Object.entries(warnings)) {
    const known = data[key] != null;
    $(key).textContent = known ? data[key] : '--';
    $(key + '-state').replaceChildren(!known ? 'No data'
      : state.alerts.includes(alert) ? badge('warn', '\\u26A0', alert) : badge('ok', '\\u2713', 'Normal'));
  }
  for (const id of ['valve', 'pump']) {
    $(id).setAttribute('aria-checked', !!data[id]);
    $(id).disabled = !state.hub || state.auto;  // auto mode would undo a manual change
    $(id + '-text').textContent = !state.hub ? '--' : data[id] ? 'On' : 'Off';
  }
  $('auto').setAttribute('aria-checked', state.auto);
  $('auto').disabled = false;
  $('auto-text').textContent = state.auto ? 'On' : 'Off';
  $('events').replaceChildren(...state.events.map(line => {
    const text = line.slice(9);
    return el('tr', {}, el('td', {textContent: line.slice(0, 8)}), el('td', {}, level(text)),
              el('td', {textContent: text.replace('WARNING: ', '')}));
  }));
  $('updated').textContent = 'Updated ' + new Date().toLocaleTimeString() + ' \\u00B7 sensors are read every 5 seconds';
}
async function refresh() {
  try {
    show(await (await fetch('/state')).json());
  } catch (e) {
    chip('hub', false, 'Gateway script not running');
    $('valve').disabled = $('pump').disabled = $('auto').disabled = true;
  }
}
for (const id of ['valve', 'pump', 'auto']) $(id).onclick = async () => {
  const on = $(id).getAttribute('aria-checked') === 'true' ? 0 : 1;
  await fetch('/set', {method: 'POST', body: new URLSearchParams({what: id, on})});
  refresh();
};
setInterval(refresh, 2000);
refresh();
</script>
"""


def make_server(gateway, port):
    class Page(BaseHTTPRequestHandler):
        def reply(self, code, kind="text/plain", body=b""):
            self.send_response(code)
            self.send_header("Content-Type", kind + "; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def do_GET(self):
            if self.path == "/state":
                self.reply(200, "application/json", json.dumps(gateway.state()).encode())
            elif self.path == "/":
                self.reply(200, "text/html", PAGE.encode())
            elif self.path == "/logo.png" and (HERE / "logo.png").exists():
                self.reply(200, "image/png", (HERE / "logo.png").read_bytes())
            else:
                self.reply(404)

        def do_POST(self):
            origin = self.headers.get("Origin")  # stops other web sites in the same browser sending commands
            if origin and urllib.parse.urlsplit(origin).netloc != self.headers.get("Host"):
                return self.reply(403)
            length = min(int(self.headers.get("Content-Length") or 0), 200)
            form = dict(urllib.parse.parse_qsl(self.rfile.read(length).decode(errors="replace")))
            if self.path != "/set" or form.get("what") not in ("valve", "pump", "auto") or form.get("on") not in ("0", "1"):
                return self.reply(400)
            if form["what"] == "auto":
                gateway.set_auto(form["on"] == "1")
                return self.reply(204)
            ok = gateway.command(form["what"], form["on"] == "1", "gateway page")
            self.reply(204 if ok else 502)

        def log_message(self, *args):
            pass

    return ThreadingHTTPServer(("127.0.0.1", port), Page)  # this computer only


def main():
    selftest()
    try:
        config = json.loads((HERE / "config.json").read_text())
    except (OSError, ValueError) as error:
        raise SystemExit(f"config.json: {error}\nCopy config.example.json to config.json and fill it in.")
    token = config.get("token", "")
    client = None
    if token and not token.startswith("PASTE"):
        client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)
        client.username_pw_set(token)
    gateway = Gateway(config["hub_url"], client)

    server = make_server(gateway, config.get("ui_port", 8080))
    threading.Thread(target=server.serve_forever, daemon=True).start()
    gateway.event(f"Local page: http://localhost:{server.server_port}")

    if client:
        client.on_connect, client.on_disconnect = gateway.on_connect, gateway.on_disconnect
        client.on_message = gateway.on_message
        client.connect_async(config.get("host", "app.coreiot.io"), config.get("port", 1883), keepalive=30)
        client.loop_start()  # reconnects by itself
    else:
        gateway.event("No gateway token in config.json: local page only")

    try:
        while True:
            gateway.step()
            time.sleep(PERIOD)
    except KeyboardInterrupt:
        print("stopped")


if __name__ == "__main__":
    main()
