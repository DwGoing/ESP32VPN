<h1 align="center">ESP32 VPN Gateway</h1>

<p align="center">
  <img src="https://img.shields.io/badge/license-MIT-08C?style=flat" alt="License: MIT" />
  <img src="https://img.shields.io/badge/ESP--IDF-5.5.6-4493F8?style=flat" alt="ESP-IDF 5.5.6" />
  <img src="https://img.shields.io/badge/target-esp32s3-4493F8?style=flat" alt="Target: esp32s3" />
  <img src="https://img.shields.io/badge/web%20console-vanilla%20JS%2C%20no%20build-08C?style=flat" alt="Web console: vanilla JS, no build" />
</p>

<p align="center">
  <sub><a href="docs/readme/README.zh-CN.md">中文</a></sub>
</p>

<h2 align="center">A pocket proxy gateway: over USB, or on Wi-Fi standalone.</h2>

<p align="center">
  A Waveshare ESP32-S3-LCD-1.47 that serves SOCKS5 / HTTP CONNECT with Clash-subset
  rule routing, subscription-backed nodes and latency probing — plugged into a machine
  over USB, or connected to Wi-Fi as a standalone gateway. Zero-dependency web console,
  no framework, no build step, no cloud.
</p>

<p align="center">
  <img src="docs/assets/readme-hero.png" alt="Overview page of the web console: link topology, KPI cards, egress switch and quick actions" width="960" />
</p>

## Features

- **Two ways to run** — USB gateway over NCM (powered and configured by the same
  cable, no Wi-Fi required) or standalone 2.4 GHz Wi-Fi STA with an onboard hotspot
  for configuration; LAN clients may use either.
- **Proxy always on** — SOCKS5, HTTP CONNECT and plain HTTP absolute-URI proxy on `:1080` (`192.168.88.1` over USB),
  pinned to core 1; UI task on core 0 with PSRAM relay stacks.
- **Rule routing** — Clash-subset rules (`DOMAIN*`, `IP-CIDR*`, `DST-PORT`, `GEOIP`,
  `MATCH`, 256 in NVS), a global PROXY switch that bypasses them, and a CN-only
  embedded GEOIP blob with lazy DNS + LRU cache. The LittleFS overlay self-heals on
  boot (restoring a manual update mirrored in `nodecache` `geoip_blob_v1`, or
  materializing the embedded blob) so `storage` resets stay on `littlefs`.
- **Subscriptions and probing** — Clash YAML (SS / VLESS / AnyTLS) and Base64 SS,
  proxies-only parsing, PSRAM node table cached in NVS across upgrades; per-node and
  batch latency probes with cached results.
- **Zero-build web console** — two files served from littlefs: Overview / Nodes /
  Routing / Network & System, dark and light themes, drawers and modals, optimistic
  updates with rollback.
- **LCD and auditability** — 172×320 status page (link, live Mbps, node + flag,
  latency, egress, PROXY, hotspot key); every NVS key auditable against runtime state.

## Hardware

| Item | Value |
| --- | --- |
| Board | Waveshare ESP32-S3-LCD-1.47 (ESP32-S3R8, 16 MB flash, 8 MB PSRAM) |
| USB mode | Driverless CDC-NCM (MS OS 2.0 `WINNCM` on Win 10/11, native on macOS & Linux) + CDC console; board `192.168.88.1/24`, serves host `192.168.88.2/24` via DHCP (no router/DNS in offer; manual static still supported) |
| Wi-Fi mode | 2.4 GHz STA (optional) + onboard config hotspot, both switchable in the console |
| Buttons | BOOT = ROM download mode / reset, RESET = hardware reset |

Host-side USB DHCP, static fallback, NAT and egress switching: [docs/HOST-SETUP.md](docs/HOST-SETUP.md).

## Quick start

Requires ESP-IDF v5.5.6 with submodules initialized; examples assume `~/esp`.

```sh
export IDF_PYTHON_ENV_PATH="$HOME/esp/idf-venv" && . "$IDF_PYTHON_ENV_PATH/bin/activate" && . ~/esp/esp-idf/export.sh
idf.py set-target esp32s3 && idf.py build && test/run.sh
idf.py -p /dev/cu.usbmodem14301 flash
```

After flashing the port becomes the NCM console (`ls /dev/cu.usbmodem*` for the new
port). Re-enter download mode by holding BOOT and tapping RESET. Open
<http://192.168.88.1/> once the link is up.

## Using the proxy

```sh
export http_proxy=http://192.168.88.1:1080    # HTTP proxy (absolute-URI) & CONNECT
export https_proxy=http://192.168.88.1:1080
export all_proxy=socks5h://192.168.88.1:1080  # SOCKS5
```

On a new computer, set only the proxy above if the board already has a working
node and can join its saved 2.4 GHz network. On every boot the board runs a
DNS-free literal-IP TCP probe (`223.5.5.5:53` / `1.1.1.1:53`, 3 s budget, one
30 s retry) over USB and writes `host` or `wifi` to NVS while keeping runtime
`host→STA` fallback active. Manual `wifi→host` switches open a confirmation
modal with a live probe and copyable Windows NAT recipe; `host→wifi` applies
immediately. In `host` mode, paired TCP probes compare USB and STA every
60 s with a 50 ms tolerance. A confirmed route change closes existing proxy
relays (except USB-local DIRECT). Clients can reconnect on the new route.
See [dual-path selection and bench results](docs/PLAN-DUALPATH-RTT-INTERRUPT.md)
for recovery rules and the live `/api/status` fields.

Windows can keep `ProxyOverride=<local>`. The board serves its HTTP portal
on the proxy port and sends IPv4 literals on the USB or connected STA subnet
directly over that interface, even in global PROXY mode. See the
[Windows routing tests](docs/PLAN-BAIDU-DIRECT-FIX.md) and
[Edge cold-start measurements](docs/PLAN-COLDSTART-CAPACITY.md).
Idle relays close after 15 s. With clients queued, a relay can give up its
worker after 3 s of inactivity if the last data came from upstream.
An unused CONNECT or SOCKS tunnel closing without application data leaves
the proxy indicator unchanged. After 32 KiB of upload, a Wi-Fi relay can
increase its upstream TCP send buffer to 12 MSS. See the
[status and throughput retest](docs/PLAN-RESIDUAL-RETEST.md).

## Web console

<p align="center">
  <img src="docs/assets/readme-nodes.png" alt="Nodes module sorted by latency ascending: search, type pills, node grid with latency classes and pagination" width="960" />
</p>

- **Overview** — link topology, KPI cards, egress and global-proxy switches, quick actions.
- **Nodes** — subscription drawer, search / type filter / sort, grid and table views,
  latency classes, pagination, probing with progress.
- **Routing** — global PROXY card, CN GEOIP card, rule editor with a live `N/256` counter.
- **Network & System** — USB egress, STA Wi-Fi, hotspot with SSID/KEY copy, NVS audit.

Frontend = `index.html` + `app.js` in a littlefs image: inline SVG icons, no CDN,
no fonts, no bundler.

## LCD status page

<p align="center">
  <img src="docs/assets/readme-lcd.png" alt="LCD status page render: READY header, throughput card, node row with flag, egress, proxy indicator, USB gateway address, Wi-Fi state and hotspot key" width="280" />
</p>

Single fixed 172×320 page: link state, uptime, live up/down Mbps, node with country
flag and stripped emoji, latency, egress, `PROXY ON/OFF`, gateway address, Wi-Fi state,
hotspot SSID and rotating key, last error. See [docs/LCD-ITEM-126.md](docs/LCD-ITEM-126.md).

## Development

```sh
test/run.sh          # 13 host suites, 166 tests (fixture-dependent ones skip gracefully)
test/run.sh board    # host-side board tests
```

SS loop-back tests need `shadowsocks-libev` + mbedTLS 3 (`MBEDTLS_PREFIX` to
override); VLESS / REALITY host tests additionally need libsodium.

## Documentation

Design and plan documents are Chinese-first: [AP switch](docs/DESIGN-AP-SWITCH.md) ·
[CN GEOIP](docs/DESIGN-GEOIP-CN.md) · [GEOIP overlay recovery](docs/PLAN-GEOIP-OVERLAY.md) · [subscriptions & rules](docs/DESIGN-SUB-RULES.md) ·
[host setup](docs/HOST-SETUP.md) · [LCD page](docs/LCD-ITEM-126.md) ·
[persistence audit](docs/PERSIST-AUDIT.md) · [V1 baseline](docs/DESIGN-USB-GATEWAY-V1.md) ·
[seal record](docs/SEAL-V1.md) · [Windows full coverage](docs/ACCEPTANCE-WINDOWS-COVERAGE.md) ·
[node TLS & upload analysis](docs/ANALYSIS-NODE-TLS-UPLOAD.md).

## License

[MIT](LICENSE) © 2026 DwGoing
