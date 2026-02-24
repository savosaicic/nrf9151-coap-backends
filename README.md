# nrf9151-lte-coap-gateway
A minimal end-to-end demo using an nRF9151 DK running Zephyr RTOS to send sensor data over LTE-M via CoAP to a lightweight C server. The project doubles as a practical comparison between the Zephyr native CoAP stack and libcoap3, both exposed through a common backend interface. Intended as a learning starter.

> **Note:** The firmware currently sends a hardcoded JSON stub.

## Architecture
**Data flow:**
- Board boots → connects to LTE-M network
- User presses Button 1
- Firmware sends a CoAP `POST /sensors` with a JSON payload
- CoAP server stores the data and responds with `2.01 Created`

## Repository Structure

```
nrf9151-lte-coap-gateway/
│
├── west.yml                   # West manifest — pins the nRF Connect SDK version
│
├── firmware/app/              # Zephyr application
│   ├── CMakeLists.txt         # Build system entry point
│   ├── Kconfig                # Custom Kconfig options (hostname, port, resource)
│   ├── prj.conf               # Default config — Zephyr native CoAP backend
│   ├── prj-libcoap.conf       # Config overlay — libcoap3 backend
│   ├── include/
│   │   └── coap_backend.h     # Backend interface (coap_backend_t)
│   └── src/
│       ├── main.c             # Entry point
│       ├── coap_zephyr.c      # Zephyr native CoAP backend
│       └── coap_libcoap.c     # libcoap3 backend
│
├── server/
│   ├── coap_sensor_server.c   # libcoap-based UDP server
│   ├── Makefile               # Native server build
│   └── Dockerfile             # Containerised server build
│
├── .gitignore
└── README.md
```

## CoAP Backend

The firmware supports two CoAP backends that can be selected at build time. Both implement the same `coap_backend_t` interface (`init` / `send` / `recv` / `cleanup`), so `main.c` is completely backend-agnostic.

| Backend             | File              | Config                 |
|---------------------|-------------------|------------------------|
| Zephyr native CoAP  | `coap_zephyr.c`   | default                |
| libcoap3            | `coap_libcoap.c`  | `CONFIG_USE_LIBCOAP=y` |

Only the selected backend is compiled into the firmware.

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

### Build & flash
```bash
cd nrf9151-lte-coap-gateway
west build -b nrf9151dk/nrf9151/ns firmware/app
west flash
```

**libcoap3 backend**

The libcoap3 backend is enabled by two things working together: `CONFIG_USE_LIBCOAP=y` (set by the overlay) selects the backend and switches off the Zephyr native CoAP stack, while the rest of `prj-libcoap.conf` enables the additional networking dependencies that libcoap3 requires (native IP stack, DNS resolver, larger heap, …).

Apply the overlay at build time with `-DEXTRA_CONF_FILE`:

```bash
west build -b nrf9151dk/nrf9151/ns firmware/app -- -DEXTRA_CONF_FILE=prj-libcoap.conf
west flash
```

## Server Setup
Make sure UDP port `5683` is reachable on your server (firewall / port forwarding).

### Native build

#### 1. Install dependencies
```bash
sudo apt install libcoap3-dev libcjson-dev libsqlite3-dev
```

#### 2. Build
```bash
cd server/
make
```

#### 3. Run
```bash
./coap_sensor_server
```

### Docker

#### 1. Build the image
```bash
cd server/
docker build -t coap-sensor-server .
```

#### 2. Run the container
```bash
docker run --rm -p 5683:5683/udp coap-sensor-server
```

---

Incoming POST payloads will be printed to stdout as they arrive and stored in sensors.db.
