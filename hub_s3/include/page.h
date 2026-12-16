// The hub's web page. Layout follows the lab 4 dashboard: logo, blue card, pill buttons, Wi-Fi settings view
#pragma once
static const char PAGE[] PROGMEM = R"HTML(<!doctype html>
<html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>SmartGarden</title>
<style>
body{font-family:"Segoe UI",Arial,sans-serif;background:#f2f3f5;margin:0;min-height:100vh;display:flex;flex-direction:column;align-items:center;justify-content:center;text-align:center}
.logo{width:200px;margin:16px 0;padding:10px 15px;border-radius:20px;background:#fff;box-shadow:0 4px 10px rgba(0,0,0,.15)}
.card{background:linear-gradient(135deg,#1c5fc4,#2a7dec);color:#fff;width:92%;max-width:400px;box-sizing:border-box;padding:22px;border-radius:20px;box-shadow:0 4px 25px rgba(0,0,0,.15);margin-bottom:16px}
h1{font-size:1.5em;margin:0 0 16px}
.stats{display:grid;grid-template-columns:1fr 1fr;gap:10px;margin-bottom:10px}
.stat{background:#fff;color:#333;border-radius:12px;padding:10px;font-size:.9em}
.stat b{display:block;font-size:1.7em;color:#1c5fc4}
button,a.button{display:inline-block;text-decoration:none;margin:6px;background:#0fc;color:#000;font-weight:bold;border:0;border-radius:25px;padding:12px 20px;font-size:1em;cursor:pointer}
button:hover{background:#00e0b0}
button.plain,a.button.plain{background:#f2f3f5;color:#0056b3}
select,input{width:100%;box-sizing:border-box;padding:10px;margin-bottom:12px;border:0;border-radius:10px;font-size:1em}
label{display:block;text-align:left;margin-bottom:4px}
a{color:#fff}
[hidden]{display:none!important}
</style>
<img class="logo" src="/logo.png" alt="CoreIOT">

<div class="card" id="home">
  <h1>&#127793; SmartGarden</h1>
  <div class="stats">
    <div class="stat">&#127777;&#65039; Temperature<b id="t">--</b></div>
    <div class="stat">&#128167; Air humidity<b id="h">--</b></div>
    <div class="stat">&#129716; Soil moisture<b id="soil">--</b></div>
    <div class="stat">&#128688; Tank level<b id="water">--</b></div>
  </div>
  <button id="valve">Valve</button><button id="pump">Pump</button>
  <p id="net" role="status"></p>
  <button class="plain" id="toWifi">&#9881;&#65039; Wi-Fi settings</button>
  <p><a class="button plain" href="https://app.coreiot.io/dashboard/acbe7880-f2f1-11f1-8f3c-9d5fb269b645?publicId=b8b3a4b0-d4c6-11f1-9298-f795494fee72">&#128202; CoreIOT dashboard</a></p>
  <p id="offline" hidden>The dashboard needs internet: leave the SmartGarden network first.</p>
</div>

<form class="card" id="wifi" hidden>
  <h1>&#9881;&#65039; Wi-Fi settings</h1>
  <label for="list">Nearby networks</label>
  <select id="list"></select>
  <label for="ssid">Network name</label>
  <input id="ssid" maxlength="32" required>
  <label for="pass">Password (empty if open)</label>
  <input id="pass" type="password" maxlength="63">
  <button>Connect</button><button type="button" class="plain" id="scan">Scan again</button><button type="button" class="plain" id="back">Back</button>
  <p id="msg" role="status"></p>
</form>

<script>
const $ = id => document.getElementById(id);
const units = {t: ' °C', h: ' %', soil: ' %', water: ' %'};
let state = {};

async function refresh() {
  try {
    state = await (await fetch('/data')).json();
    for (const k in units) $(k).textContent = state[k] == null ? '--' : state[k] + units[k];
    $('valve').textContent = 'Valve: ' + (state.valve ? 'ON' : 'OFF');
    $('pump').textContent = 'Pump: ' + (state.pump ? 'ON' : 'OFF');
    $('net').textContent = (state.ssid ? 'Wi-Fi: ' + state.ssid + ' (' + state.ip + ')' : 'Wi-Fi: not connected')
      + ' · CoreIOT: ' + (state.cloud ? 'online' : 'offline');
    $('offline').hidden = !state.ap;  // a phone on the hub's own network has no internet
  } catch (e) {
    $('net').textContent = 'Hub not reachable';
  }
}

async function scan() {
  const show = (first, names = []) =>
    $('list').replaceChildren(new Option(first, ''), ...names.map(n => new Option(n, n)));
  show('Scanning...');
  try {
    for (let i = 0; i < 15; i++) {
      const r = await fetch('/scan');
      if (r.status === 200) {
        const names = await r.json();
        return show(names.length ? 'Choose a network' : 'No networks found', names);
      }
      await new Promise(done => setTimeout(done, 1000));
    }
  } catch (e) {}
  show('Scan failed, try again');
}

function view(wifi) {
  $('home').hidden = wifi;
  $('wifi').hidden = !wifi;
}

for (const id of ['valve', 'pump']) $(id).onclick = async () => {
  try {
    await fetch('/set', {method: 'POST', body: new URLSearchParams({what: id, on: state[id] ? 0 : 1})});
  } catch (e) {}
  refresh();
};
$('toWifi').onclick = () => { view(true); $('msg').textContent = ''; scan(); };
$('back').onclick = () => view(false);
$('scan').onclick = scan;
$('list').onchange = () => { $('ssid').value = $('list').value; $('pass').focus(); };
$('wifi').onsubmit = async e => {
  e.preventDefault();
  try {
    const r = await fetch('/wifi', {method: 'POST', body: new URLSearchParams({ssid: $('ssid').value, pass: $('pass').value})});
    $('msg').textContent = r.ok
      ? 'Connecting. Your phone may drop for a few seconds; rejoin SmartGarden, then press Back to see the result.'
      : await r.text();
  } catch (e) {
    $('msg').textContent = 'Hub not reachable';
  }
};
setInterval(refresh, 2000);
refresh();
</script>
)HTML";
