<h1 align="center">ESP32 USB VPN Gateway</h1>

<p align="center">
  <img src="https://img.shields.io/badge/license-MIT-08C?style=flat" alt="License: MIT" />
  <img src="https://img.shields.io/badge/ESP--IDF-5.5.6-4493F8?style=flat" alt="ESP-IDF 5.5.6" />
  <img src="https://img.shields.io/badge/target-esp32s3-4493F8?style=flat" alt="Target: esp32s3" />
  <img src="https://img.shields.io/badge/web%20console-vanilla%20JS%2C%20no%20build-08C?style=flat" alt="Web console: vanilla JS, no build" />
</p>

<p align="center">
  <sub><a href="docs/readme/README.zh-CN.md">中文</a></sub>
</p>

<h2 align="center">A USB-powered proxy gateway that lives in your laptop.</h2>

<p align="center">
  Plug a Waveshare ESP32-S3-LCD-1.47 into any machine over USB and it becomes a
  SOCKS5 / HTTP CONNECT proxy with Clash-subset rule routing, a subscription-backed
  node list, latency probing, and a zero-dependency web console. No framework, no
  build step for the frontend, no cloud.
</p>

<p align="center">
  <img src="docs/assets/readme-hero.png" alt="Overview page of the web console: link topology, KPI cards, egress switch and quick actions" width="960" />
</p>

## Features

- **USB gateway, not a Wi-Fi client by default** — the board talks to the host over
  USB NCM (`192.168.88.1/24`, host `192.168.88.2/24`, no DHCP) and gets power from
  the same cable. 2.4 GHz Wi-Fi STA is optional for a standalone egress.
- **Proxy entry always on** — `SOCKS5` and `HTTP CONNECT` on `192.168.88.1:1080`,
  pinned to core 1; the UI task runs on core 0 with 32 KiB PSRAM relay stacks.
- **Clash-subset rule routing** — `DOMAIN`, `DOMAIN-SUFFIX`, `DOMAIN-KEYWORD`,
  `IP-CIDR`, `IP-CIDR6`, `DST-PORT`, `GEOIP` and `MATCH`, up to 256 rules in NVS,
  tolerant of pasted Clash YAML lists, plus a global PROXY switch that bypasses rules.
- **CN-only GEOIP database** — embedded `GEO1` binary blob (4134 IPv4 + 1293 IPv6
  entries) with lazy DNS resolution and a 64-slot LRU cache; overridable by downloading
  a plain-text CIDR list over USB.
- **Subscriptions, proxies-only** — Clash YAML (`SS AEAD`, `VLESS TCP`, `AnyTLS`) and
  Base64 SS URIs; only the `proxies:` list is parsed; node table lives in PSRAM with
  an NVS-cached `NODE` blob that survives firmware upgrades.
- **Latency probing** — per-node or batch probe to `generate_204` with a 2850 ms
  deadline, cached latency keyed by node config CRC32.
- **Vanilla web console** — HTML5 + CSS + ES6 in two files served from littlefs;
  four modules (Overview / Nodes / Routing / Network & System), dark and light themes,
  drawer-and-modal overlays, optimistic updates with rollback and toasts.
- **LCD status page** — 172×320 single page: link state, live up/down Mbps, node with
  country flag, latency, egress, PROXY indicator and the hotspot SSID/KEY; BOOT and
  RESET stay pure hardware buttons.
- **Persistence you can audit** — every NVS key is compared against its runtime value
  in the web console (`?audit=1`).

## Hardware

| Item | Value |
| --- | --- |
| Board | Waveshare ESP32-S3-LCD-1.47 (ESP32-S3R8, 16 MB flash, 8 MB PSRAM) |
| Host link | USB NCM + CDC console; static `192.168.88.1/24` on the board |
| Buttons | BOOT = ROM download mode / reset, RESET = hardware reset |
| Wi-Fi | 2.4 GHz only, optional STA |

See [docs/HOST-SETUP.md](docs/HOST-SETUP.md) for host-side static address, NAT and
egress switching on macOS / Linux / Windows.

## Quick start

Requires ESP-IDF v5.5.6 with submodules initialized. The examples below assume the
IDF and its virtualenv live under `~/esp`.

```sh
export IDF_PYTHON_ENV_PATH="$HOME/esp/idf-venv" && . "$IDF_PYTHON_ENV_PATH/bin/activate" && . ~/esp/esp-idf/export.sh
idf.py set-target esp32s3 && idf.py build && test/run.sh
idf.py -p /dev/cu.usbmodem14301 flash
```

After flashing, the port switches to the NCM console. Find the new port with
`ls /dev/cu.usbmodem*`, then `idf.py -p /dev/cu.usbmodem1234561 monitor --no-reset`
(Ctrl+] to quit). To re-enter download mode, hold BOOT and tap RESET, or
`python -c 'import serial; serial.Serial("/dev/cu.usbmodem1234561",1200).close()'`.

Open <http://192.168.88.1/> once the host link is up (`ping -c 3 192.168.88.1`).

## Using the proxy

The host can point any tool at the board without configuration:

```sh
export http_proxy=http://192.168.88.1:1080   # HTTP CONNECT
export https_proxy=http://192.168.88.1:1080
export all_proxy=socks5h://192.168.88.1:1080 # SOCKS5
```

Devices on the same LAN may also reach the web console and port 1080 through the
board's STA address; connect trusted Wi-Fi only. The egress selector (host network
vs the board's own Wi-Fi) is persisted in NVS and only affects newly opened tunnels.

## Web console

<p align="center">
  <img src="docs/assets/readme-nodes.png" alt="Nodes module: search, type pills, node grid with latency classes and pagination" width="960" />
</p>

- **Overview** — link topology (client → USB gateway → egress → node), KPI cards,
  egress switch, global proxy toggle, quick actions.
- **Nodes** — subscription drawer, search/type filter/sort, grid and table views,
  per-node latency classes, pagination, batch and single probing with progress.
- **Routing** — global PROXY switch card, CN GEOIP card, rule editor with a live
  `N/256` counter, revert and save.
- **Network & System** — USB egress, STA Wi-Fi (join / forget), hotspot toggle with
  SSID/KEY display and copy buttons, system state and the NVS audit table.

The frontend is two files (`index.html`, `app.js`) burned into a littlefs image;
inline SVG sprite icons, no CDN, no fonts, no bundler.

## Subscriptions, rules and probing

- Subscription download is capped at 1 MiB; node names up to 95 bytes, host/SNI/password
  up to 255 bytes; the parsed table grows from 16 slots and lands in PSRAM.
- Rules: empty list or no match falls back to `DIRECT`; `MATCH` sorts last; a pasted
  Clash list with `- ` prefixes, quoted fields, escapes and `#` comments is accepted.
- Probing measures from DNS resolution of the node host through TCP and the node's
  protocol to `http://www.gstatic.com/generate_204`; positive values are milliseconds,
  `-1` timeout, `-2` failure, `0` untested; progress is committed every 16 nodes.

## LCD status page

<p align="center">
  <img src="docs/assets/readme-lcd.png" alt="LCD status page render: READY header, throughput card, node row with flag, egress, proxy indicator, USB gateway address, Wi-Fi state and hotspot key" width="280" />
</p>

Single fixed page (`PAGE_STATUS`, 172×320): ONLINE/READY/OFFLINE header, uptime,
1 Hz up/down Mbps, node name with country flag and stripped emoji, latency, egress,
`PROXY ON/OFF`, the USB gateway address, Wi-Fi state and the hotspot SSID with its
8-digit rotating key, plus the latest error. See [docs/LCD-ITEM-126.md](docs/LCD-ITEM-126.md).

## Development

```sh
test/run.sh          # 13 host suites, 124 tests (fixture-dependent ones skip gracefully)
test/run.sh board    # host-side board tests
```

The shadowsocks loop-back test needs `brew install shadowsocks-libev mbedtls@3`
(or `MBEDTLS_PREFIX`); see the [Chinese README](docs/readme/README.zh-CN.md) for the
full loop-back procedure. VLESS/REALITY host tests additionally need libsodium.

## Documentation

Design and plan documents are Chinese-first: [AP switch](docs/DESIGN-AP-SWITCH.md),
[CN GEOIP](docs/DESIGN-GEOIP-CN.md), [subscriptions & rules](docs/DESIGN-SUB-RULES.md),
[host setup](docs/HOST-SETUP.md), [LCD page](docs/LCD-ITEM-126.md),
[persistence audit](docs/PERSIST-AUDIT.md),
[V1 baseline](docs/DESIGN-USB-GATEWAY-V1.md).

## License

[MIT](LICENSE) © 2026 DwGoing