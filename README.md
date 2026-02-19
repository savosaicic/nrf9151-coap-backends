# nrf9151-lte-coap-gateway
A minimal end-to-end demo using an nRF9151 DK running Zephyr RTOS to send sensor data over LTE-M via CoAP to a lightweight C server. This project is intended as a learning starter.

> **Note:** The firmware currently sends a hardcoded JSON stub.

## Architecture
**Data flow:**
1. Board boots → connects to LTE-M network
2. User presses Button 1
3. Firmware sends a CoAP `POST /sensors` with a JSON payload
4. CoAP server stores the data and responds with `2.01 Created`

## Repository Structure

```
nrf9151-lte-coap-gateway/
│
├── west.yml                   # West manifest — pins the nRF Connect SDK version
│
├── firmware/app/              # Zephyr application
│   ├── CMakeLists.txt         # Build system entry point
│   ├── Kconfig                # Custom Kconfig options (hostname, port, resource)
│   ├── prj.conf               # Kconfig: enables modem, LTE, CoAP, GPIO…
│   └── src/
│       └── main.c             # Entry point
│
├── server/
│   ├── coap_sensor_server.c   # libcoap-based UDP server
│   └── Makefile               # Server build
│
├── .gitignore
└── README.md
```

## Prerequisites
### Hardware
- An nRF9151 DK with a SIM card

### Software
- Zephyr SDK / nRF Connect SDK toolchain (follow the [Getting Started](https://docs.zephyrproject.org/latest/develop/getting_started/index.html) guide)
- `libcoap-3`, `cJSON`, `SQLite3` (for the server — see Server Setup below)

## Firmware Setup
### 1. Prepare the workspace and initialise this repo

```bash
mkdir nrf9151-lte-coap-gateway-ws && cd nrf9151-lte-coap-gateway-ws
west init -m https://github.com/savosaicic/nrf9151-lte-coap-gateway --mr main
west update
pip install -r zephyr/scripts/requirements.txt
```

### 2. Configure the server hostname
Before building, open `firmware/app/prj.conf` and replace the hostname with your own server address:

```
CONFIG_COAP_SERVER_HOSTNAME="your-coap-server.example.com"
```

It can also be a raw IP address:
```
CONFIG_COAP_SERVER_HOSTNAME="203.0.113.10"
```

Alternatively, all options can be configured interactively via menuconfig under the **lte-coap-gateway** menu:

```bash
west build -b nrf9151dk/nrf9151/ns firmware/app -t menuconfig
```

The default port is `5683` (standard CoAP) and the default resource is `sensors`. Both can be changed in `prj.conf` or via menuconfig as well.

### 3. Build & flash
```bash
cd nrf9151-lte-coap-gateway
west build -b nrf9151dk/nrf9151/ns firmware/app
west flash
```

## Server Setup
Make sure UDP port `5683` is reachable on your server (firewall / port forwarding).

### 1. Install libcoap
```bash
sudo apt install libcoap3-dev libcjson-dev libsqlite3-dev
```

### 2. Build the server
```bash
cd server/
make
```

### 3. Run the server
```bash
./coap_sensor_server
```

Incoming POST payloads will be printed to stdout as they arrive and stored in sensors.db.
