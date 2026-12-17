# SmartGarden

An IoT plant monitoring and watering system on [CoreIOT](https://app.coreiot.io/), built for the HCMUT Internet of Things course project.

**Demo videos:** [Google Drive folder](https://drive.google.com/drive/folders/1fzHLtAWJ9jVDVkPcUTJiBGGMqKFwhic3)

A node next to the plant measures soil moisture and tank level and drives the watering valve. A hub measures air temperature and humidity, drives the pump and connects to CoreIOT. A PC gateway aggregates the data, records events and offers local control.

```
Plant node (ESP32) <--ESP-NOW--> Hub (ESP32-S3) <--MQTT--> CoreIOT
                                      ^                       ^
                                      | HTTP (local network)  | MQTT Gateway API
                                  PC gateway -----------------+
```

## Features

- ESP-NOW link between node and hub, with acknowledgement, packet counting and command resend
- Web page served by the hub: readings, valve and pump buttons, Wi-Fi setup
- PC gateway with a local page, event log, CSV storage and store-and-forward
- CoreIOT dashboards, automatic watering (rule chain), alarms and notifications
- OTA firmware update of the hub

## Hardware

| Board | Pin | Part |
|---|---|---|
| Hub, ESP32-S3 N16R8 | GPIO 4 | DHT11 |
| | GPIO 6 | Buzzer (stands in for the pump) |
| Node, ESP32-WROOM-32 | GPIO 34 | Soil moisture sensor |
| | GPIO 32 | Water level sensor, signal |
| | GPIO 33 | Water level sensor, power (on only while reading) |
| | GPIO 13 | SG90 servo (valve), powered from the node's 5V |

Connect all grounds of a board together.

## Layout

```
hub_s3/       hub firmware (PlatformIO)
node_wroom/   plant node firmware (PlatformIO)
shared/       packet.h, the ESP-NOW message format used by both
gateway/      PC gateway (Python)
```

## Requirements

- VS Code with PlatformIO (Arduino-ESP32 core 3.3)
- Python 3 with `paho-mqtt` 2
- A CoreIOT account and a 2.4 GHz Wi-Fi network

## Setup

### 1. CoreIOT

1. Create the device `Hub_s3` with the device profile `Hub_s3_profile`, and copy its access token.
2. Add two alarm rules to the profile:

   | Alarm | Severity | Create | Clear |
   |---|---|---|---|
   | Dry soil | Warning | `soil_moisture < 25` | `soil_moisture >= 35` |
   | Water tank almost empty | Major | `water_level < 20` | `water_level >= 30` |

3. Add a notification rule for these alarms.
4. For automatic watering, create a rule chain and call it from the Root Rule Chain after *Save Timeseries*. It reads the shared attributes `van_a` and `auto`, stops unless `auto` is true, and saves `van_a` (valve) and `bom` (pump) as shared attributes: on when `soil_moisture < 30`, off when `soil_moisture >= 60` or `water_level < 20`.
5. Build a dashboard (ours started from the *Smart garden* solution template) with switches that write `van_a`, `bom` and `auto`.
6. For the gateway, create the gateway `garden_gateway` with the `default` device profile and copy its access token.

### 2. Secrets

Create `hub_s3/include/secrets.h` (not stored in Git):

```cpp
#define COREIOT_TOKEN "the Hub_s3 access token"
#define AP_PASS       "password of the SmartGarden network, 8 characters or more"
```

### 3. MAC addresses

Each board only listens to the other, so set both:

- `HUB_MAC` in `node_wroom/src/main.cpp`: the hub prints its address at startup.
- `NODE_MAC` in `hub_s3/src/node_link.cpp`: the node's address.

### 4. Upload

```
pio run -d hub_s3 -t upload
pio run -d node_wroom -t upload
```

### 5. Choose the Wi-Fi network

Join the `SmartGarden` network with a phone. The hub page opens (or go to `http://192.168.4.1`); choose your router there. The serial monitor (115200 baud) prints the hub's address on your network.

The `SmartGarden` network closes 15 seconds after the hub joins the router and nobody is on it. Press **BOOT** while the hub is running to open it again.

### 6. Gateway

Copy `gateway/config.example.json` to `gateway/config.json`, fill in the hub's address and the gateway token, then run:

```
pip install -r gateway/requirements.txt
python gateway/gateway.py
```

Open `http://localhost:8080`. Without a token the gateway still works locally.

`readings.csv` grows while the gateway runs. Do not keep it open in Excel at the same time.

## Check that it works

- The hub serial log shows a `node #... sent` line about every 5 seconds.
- The CoreIOT dashboard updates.
- The gateway page shows the hub and CoreIOT as online.

## OTA update

1. Raise `FW_VERSION` in `hub_s3/include/ota.h` and run `pio run -d hub_s3`.
2. In CoreIOT, under *OTA updates*, add `hub_s3/.pio/build/hub_s3/firmware.bin` with title `hub_s3`, the same version and checksum algorithm MD5.
3. Assign the package to the device and watch `fw_state` reach `UPDATED`.

## Limitations

The pump and valve are simulated (buzzer and servo), the local pages have no login, ESP-NOW is not encrypted, and there is no automatic rollback after an OTA update.

## Credits

- CoreIOT *Smart garden* solution template (dashboard layout)
- Course lab on the ESP32 web server (design of the hub page)
- PubSubClient, ArduinoJson, DHT sensor library, Adafruit Unified Sensor, Eclipse Paho

An AI assistant (Claude) was used extensively to write and debug the code and documentation.
