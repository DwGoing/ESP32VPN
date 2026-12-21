# macOS 全量验收覆盖(2026-12-21)

固件 = main `d42c802`(板面 HTML 已含 V1.1 排序改动,**未重烧**);宿主 = macOS(`en17` "Espressif Device",MAC `ba:1f:3f:d0:9c:fe`,USB Full-Speed `12000000` bps / `Device Speed=1`,`net.inet.ip.forwarding=1`);控制台 = `/dev/cu.usbmodem1234561`(115200 baud,禁用 1200 以免触发 `usb_gadget.c:97` 的 `esp_restart()`)。

## LEG 汇总

```text
LEG=host_tests rc=0 suites=13 assertions=166 fail=0 ignored=0 idf_build=0 esp32_vpn_bin=1697936B storage_bin=4063232B
LEG=link rc=0 iface=en17 ip=192.168.88.2 dhcp_server=192.168.88.1 chaddr=ba:1f:3f:d0:9c:fe usb_speed=12000000 ip_forwarding=1 router_opt=absent(by_design)
LEG=portal_html rc=0 http=200 bytes=61764 fast_selected=true has_default_order=false sort_options=3 total_options=3 proxy_socks5h=200/0.116s proxy_http=200/0.112s
LEG=status_api rc=0 usb_ip=192.168.88.1 node_count=161 proxy=ready->online geoip=littlefs/existing(v4=4134,v6=1293,total=5427) wifi=up/XX_Home_2.4G/rssi=-50/ch=1/11n=true egress=host egress_active=host reason=tolerance host_rtt_ms=3 sta_rtt_ms=16 boot_egress=host/att=1/2533ms selected=AU_A04(501ms)
LEG=proxy_legs rc=0 204_socks5h=204/1.825s 204_http=204/3.370s baidu=200/2443B/0.131s google=200/90090B/6.692s chatgpt=200/913329B/6.371s
LEG=node_sort_dom rc=0 sort=fast options=3 default_order=false cards=12/12 first=203ms last=504ms monotonic=true console_errors=0
LEG=speed rc=0 host_direct=3.060↓/1.996↑ wifi_direct=3.971↓/0.611↑ wifi_proxy_AU_A04=2.912↓/0.295↑ (all 200/rc=0; restored host/gproxy=false)
LEG=console rc=0 lines=163 queue_full=0 err=0 warn=0 boot_rst=absent(mid_uptime_attach,power_on=true,uptime=2005->2116s) ack_clock=cr=1,sq=11-14,us=874,mss=1440
LEG=geoip_selfheal rc=0 source=littlefs recovery=existing v4=4134 v6=1293 total=5427 error="" nvs_geoip_blob=true api_geoip_get=302/head=405(POST-only)
```

## 验收矩阵

| LEG | 结果 | 关键证据 |
| --- | --- | --- |
| `host_tests` | 绿 | `test/run.sh` 13 suites **166 Tests / 0 Failures / 0 Ignored**;`idf.py build` `rc=0`(未 `fullclean`),`build/esp32_vpn.bin` `1,697,936 B`(SHA-256 `87e8de3f8bdf32c6620bb3fb63ad2085f03758f2a4e8d853052f6ed33f114918`),`build/storage.bin` `4,063,232 B`(SHA-256 `cd5219b80da1933694f831da04e9ec4d8ce1afe95d81c3959e76d0c143773318`),工作区零代码改动 |
| `link` | 绿(注①) | `ifconfig en17` `status: active` / `inet 192.168.88.2 netmask 0xffffff00`;`ipconfig getpacket en17` `yiaddr=192.168.88.2` / `server_identifier=192.168.88.1` / `chaddr=ba:1f:3f:d0:9c:fe` / `perform_router_discovery=FALSE`;`ioreg` `UsbLinkSpeed=12000000` / `Device Speed=1`;默认路由保留在 `en12`/`en0`(`10.0.0.3`),`192.168.88` 走 `en17` |
| `portal_html` | 绿 | 直连 `http://192.168.88.1/` `200` / `61,764 B` / `0.139 s`;含 `<option value="fast" selected>`,不含「默认顺序」;`#sort` 与全页均为恰 3 个 `<option>`(`fast`/`slow`/`name`)。代理口(PR #7):`socks5h` `200 / 61,764 B / 0.116 s`,`http` `200 / 61,764 B / 0.112 s` |
| `status_api` | 绿 | `usb=true`、`usb_ip=192.168.88.1`、`node_count=161`、`proxy=ready` → 代理请求后转 `online`;`geoip` `source=littlefs recovery=existing v4=4134 v6=1293 total=5427 error=""`;`wifi` `state=up ssid=XX_Home_2.4G rssi=-50 channel=1 phy_11n=true`;`egress=host egress_active=host egress_reason=tolerance host_rtt_ms=3 sta_rtt_ms=16`、`boot_egress={state:host,attempts:1,host_ok:true,ms:2533}`、`selected=🇦🇺 澳大利亚 A04 IEPL专线`(VLESS,`active_ms=501`)、`gproxy=false`、`heap_min_free=6888452`、`internal_min_free=39828` |
| `proxy_legs` | 绿 | `204` socks5h `204 / 1.825 s`(`action=PROXY via=USB_NCM`)、http `204 / 3.370 s`(`action=PROXY via=USB_NCM`);`baidu` `200 / 2,443 B / 0.131 s`(`action=DIRECT via=USB_NCM`);`google` `200 / 90,090 B / 6.692 s`(`action=PROXY via=USB_NCM`);`chatgpt` `200 / 913,329 B / 6.371 s`(`action=PROXY via=USB_NCM`),全部 `rc=0` |
| `node_sort_dom` | 绿 | 预构建 `gstack browse` 访问 `http://192.168.88.1/` 切至节点页(`#nav button[data-view="nodes"]`):`#sort` 值 `fast`,3 个选项(`延迟 ↑ 升序` selected / `延迟 ↓ 降序` / `名称 A–Z`),无「默认顺序」;第 1 页 12 张卡(`第 1 / 14 页 · 161 条`)全部已测速,首卡 `🇭🇰 香港 D05 高带宽优化` `203 ms` ≤ 末卡 `🇯🇵 日本 D17 高带宽优化` `504 ms`,单调不降;控制台 0 条错误 |
| `speed` | 绿(注②) | 全部 `200 / rc=0`,详见下表。测试后已恢复 `egress=host`、`egress_active=host`、`gproxy=false`、节点 `AU A04` 不变 |
| `console` | 绿(注③) | `/dev/cu.usbmodem1234561`(115200)实时捕获 `163` 行:`queue_full=0`、`E=0`、`W=0`;观察到 `route: decide`、`relay close on switch via=WIFI_STA fd=23`、`egress: host_ms=3 sta_ms=10 reason=tolerance` 及 AU A04 上传 `proxy_up: tick`(`cr=1`、`sq=11–14`、`us=874`、`mss=1440`、`err=0`) |
| `geoip_selfheal` | 绿(注④) | `/api/nodes?audit=1` 与 `/api/status` 返回 `source=littlefs recovery=existing v4=4134 v6=1293 total=5427 error=""`、`nvs.geoip_blob=true`、`nvs.geoip_url=true` |

## 速度对照(Cloudflare 5 MiB 下载 + 1 MiB 上传)

| 场景 | 下载 5 MiB | 上传 1 MiB | 对比 Windows 基线 |
| --- | --- | --- | --- |
| Phase A:mac 默认 `egress=host` / `gproxy=false`(2× USB FS 跳,DIRECT CF) | **3.060 Mbps**(`382,513 B/s`, `13.706 s`, `200`) | **1.996 Mbps**(`249,494 B/s`, `4.203 s`, `200`) | USB 双向串行(与 item 124 lx 两跳 `2.71×2=5.42 Mbps` 同量级);host 直连上传绕开高 RTT Wi-Fi `SND_BUF` 耦合 |
| Phase B1:`egress=wifi` / `gproxy=false`(1× USB FS 跳,DIRECT CF) | **3.971 Mbps**(`496,372 B/s`, `10.562 s`, `200`) | **0.611 Mbps**(`76,421 B/s`, `13.721 s`, `200`) | 下载略低于 Windows ~`4.9 Mbps` USB 帽(单样本波动/Wi-Fi);上传与 Windows DIRECT 中位 `0.566 Mbps` 吻合 |
| Phase B2:`egress=wifi` / `gproxy=true`(1× USB FS 跳,PROXY **AU A04**, `501 ms`) | **2.912 Mbps**(`364,018 B/s`, `14.403 s`, `200`) | **0.295 Mbps**(`36,930 B/s`, `28.393 s`, `200`) | 显著低于 Windows HK D07(`345 ms`)中位 `~3.7 Mbps`,因当前选中节点为高 RTT `AU A04`(`501 ms`),受已知 ACK 时钟耦合限制(`12×MSS` ≈ 17 KB/RTT;串口实证 `cr=1`、`sq=11–14`、`us=874`、`mss=1440`) |

## 诚实缺口与差异说明

1. **注① DHCP 无 router option(设计如此)**:`ipconfig getpacket en17` 无 `router`/`DNS` 字段(仅 `server_identifier=192.168.88.1`、`perform_router_discovery=FALSE`),避免抢占宿主默认网关;板子在 README 中已明确该行为。
2. **宿主 IP 转发状态与预期差异**:本机 `net.inet.ip.forwarding=1`(非默认关闭态),故 `boot_egress` 字面量 IP 探测第 1 次即通过(`state=host`, `host_ok=true`, `ms=2533`),运行期 `egress_active=host`(`host_rtt_ms=3`, `sta_rtt_ms=16`)。这与 [RESEARCH-CLASH-ZEROCONFIG.md](RESEARCH-CLASH-ZEROCONFIG.md) 中「默认关闭转发的 macOS 判 `wifi`」假设不同,但不构成回归;Phase B 已显式切换 `egress=wifi` 补测 Wi-Fi 出口并恢复 `host`。
3. **注② 速度基线不可逐项等价于 HK D07**:mac 本轮保持板面原选中节点 `AU A04`(`501 ms`),未擅自改节点;下载 `3.971 Mbps`(`wifi` DIRECT)低于 Windows ~`4.9 Mbps` USB 帽(单样本),AU A04 上传 `0.295 Mbps` 明显低于 Windows HK D07 `~3.7 Mbps`(符合 ACK 时钟模型与 `proxy_up: tick` 实证)。未做 4 路并发与重复中位数采样。
4. **注③ 控制台缺 `rst:`/`boot:` 启动行**:串口在板子运行 `uptime_s=2005` 时接入(避免复位打断板面状态),启动行早已滚过;`/api/status` 显示 `power_on=true`,全程 `uptime_s` 从 `2005` 增至 `2116` 无重启。未做 reboot 捕启动日志。
5. **注④ `/api/geoip` 为 POST-only**:`components/config_web/config_web.c:2015` 仅注册 `POST /api/geoip`(`GET` 返回 `302`,`HEAD` 返回 `405`);本轮为不改动板面状态未发 POST,仅从只读 `GET /api/status` 与 `GET /api/nodes?audit=1` 验证 `geoip.source=littlefs`、`recovery=existing`、`nvs.geoip_blob=true`,未在 mac 侧重新触发 `recovery=backup` 或擦除自愈路径。
6. **未覆盖范围**:Linux 硬件格仍 open;默认关闭 `net.inet.ip.forwarding` 的裸机 macOS 首次插板 `boot_egress=wifi` 回落路径未在本机实测(本机已开启转发)。

## mac 验收后补遗(2026-12-21)

基线 `09eee5f`(板面 App `221d5e2-dirty`, 构建时间 `Dec 20 2026 22:04:16`, 代码同码); 测速全部走 `curl --noproxy '' -sS --max-time 90 -x socks5h://192.168.88.1:1080`, 测试完毕已恢复板面初始态(`egress=host`、`gproxy=false`、`selected=🇯🇵 日本 D10 IPV6双栈本地路由`), 并重烧洁净 baseline `09eee5f`(`1,697,936 B`, SHA-256 `83f40fd7433f523ae1598330e4b7dd96fe6b92d905eb8de9ee01ef093e2514b1`)。

### 补遗 LEG 汇总

```text
LEG=speed_multisample rc=0 host_direct=3.043/3.054↓,2.240/2.667↑,par4=3.345(4/4) wifi_direct=4.010/4.249↓,0.691/0.736↑ wifi_proxy_HK_D07=4.415/4.575↓,3.532/3.889↑,par4=5.688(4/4)
LEG=reset_reason rc=0 dl_enum=/dev/cu.usbmodem1234561@1200->/dev/cu.usbmodem14301(1.26s) rst=0x15(USB_UART_CHIP_RESET) boot=0x0 power_on=true->false uptime=3399->7s reenum=0.98s
LEG=usb_pcb_wnd rc=0 verdict=negative action=reverted dir_up=0.691->0.628(-9.1%) prx_up=3.532->3.338(-5.5%) dir_dn=4.010->4.112(+2.5%) prx_dn=4.415->4.558(+3.2%) par4=5.688->5.842(+2.7%) cr1=3/15->0/18(dir_ticks)
LEG=forwarding0 rc=0 current=1 sudo_nopass=false gap=owner_manual
```

### 1. 多样本测速与 4 路并发(`speed_multisample`)

所有样本均 `rc=0 / HTTP 200`、长度完整(`5,242,880 B` 下载 / `1,048,576 B` 上传)。

| 场景 | 5 MiB↓ ×3 (med / peak) | 1 MiB↑ ×3 (med / peak) | 4 路并发 5 MiB↓ (agg) | 对照九腿单样本 / Windows |
| --- | --- | --- | --- | --- |
| `host_direct` (`egress=host`, `gproxy=false`, 2× USB FS 跳) | `3.043 / 3.042 / 3.054` (**3.043** / 3.054) | `2.667 / 2.240 / 0.479` (**2.240** / 2.667) | **3.345 Mbps**(`4/4`, `50.155 s`; 单路 `0.847/0.844/0.842/0.837`) | 九腿 `3.060↓ / 1.996↑`: 下行一致(`−0.6%`), 上行中位 `+12.2%`(第 3 样本掉至 `0.479`) |
| `wifi_direct` (`egress=wifi`, `gproxy=false`, 1× USB FS 跳) | `4.010 / 4.249 / 3.893` (**4.010** / 4.249) | `0.676 / 0.691 / 0.736` (**0.691** / 0.736) | 未单测 | 九腿 `3.971↓ / 0.611↑`: 下行 `+1.0%`, 上行 `+13.1%`(与 Windows DIRECT 中位 `0.566` 同带) |
| `wifi_proxy HK D07` (`egress=wifi`, `gproxy=true`, `345 ms`) | `4.377 / 4.415 / 4.575` (**4.415** / 4.575) | `3.889 / 3.532 / 3.389` (**3.532** / 3.889) | **5.688 Mbps**(`4/4`, `29.495 s`; 单路 `1.426/1.515/1.510/1.424`) | 九腿 `AU A04 (501 ms)` 单样本为 `2.912↓ / 0.295↑`; 切回同款 `HK D07` 后下载 `+51.6%`, 上传 `12.0×`, 贴近 Windows `HK D07` (`~4.9↓ / 3.694↑ / par 5.9 agg`) |

差异说明: 九腿 `wifi_proxy` 使用高 RTT `AU A04 (501 ms)`, 本轮改用与 Windows 基线一致的 `HK D07 (345 ms)`, 差异主要由节点 RTT 与 ACK 时钟耦合决定; 4 路并发 `5.688 Mbps` 证明 mac 侧同样贴合 USB FS 有效带宽帽(~`5–6 Mbps`)。

### 2. macOS 下载口枚举与重启原因实抓(`reset_reason`)

- **端口枚举规则(与 Windows `COM6@1200 → COM3` 同构)**: 触发前 `/dev/cu.usbmodem*` 仅 `['/dev/cu.usbmodem1234561']`; 以 `1200 baud` 打开 100 ms 后关闭(触发 `usb_gadget.c:97` 写 `RTC_CNTL_FORCE_DOWNLOAD_BOOT` 并 `esp_restart()`), `1.26 s` 后枚举出 ROM 下载口 **`/dev/cu.usbmodem14301`**(USB-Serial/JTAG, MAC `b8:1f:3f:d0:9c:fc`); `esptool.py --chip esp32s3 -p /dev/cu.usbmodem14301 run` 拉起应用后 `0.98 s` 重新枚举回 `/dev/cu.usbmodem1234561`。
- **ROM 原文与重启字段**:
  - 于 `/dev/cu.usbmodem14301` (`115200`)直接 RTS 脉冲抓获: `ESP-ROM:esp32s3-20210327` / `Build:Mar 27 2021` / **`rst:0x15 (USB_UART_CHIP_RESET),boot:0x0 (DOWNLOAD(USB/UART0))`** / `Saved PC:0x40041a76` / `waiting for download`(因 DTR 默认态/下载标志仍进 `boot:0x0`, 随后由 `esptool.py run` 正常拉起应用)。
  - `esptool.py run` 真重启(200 ms delay 后接入 `/dev/cu.usbmodem14301`): 抓获 `I (113) esp_image: segment 1` → `I (358) boot: Loaded app from partition at offset 0x20000` → `I (778) app_init: App version: 221d5e2-dirty` / `ESP-IDF: v5.5.6` → `I (783) gateway: version=221d5e2-dirty esp_psram_get_size()=8388608 bytes`。
  - `/api/status` 前后对照: `power_on` **`true → false`**(`esp_reset_reason() != ESP_RST_POWERON`), `uptime_s` **`3399 → 7`**(二次复核 `20 → 6`), `boot_egress` 重探 `attempt 1 OK (2570ms) -> host`。
- **机制说明**: ESP32-S3 共享 USB PHY 下 ROM `rst:` 行仅在 USB-Serial/JTAG 口(`/dev/cu.usbmodem14301`)发出, `usb_gadget_start()` 接管后才切换至 TinyUSB CDC(`/dev/cu.usbmodem1234561`)。

### 3. `usb_pcb_wnd` 单变量实验(候选 (a): 判定 **negative**, 已回退)

在不改 `sdkconfig.defaults`(`524288 / 5760 / 4 / 128`)的前提下, 仅在 `components/proxy_srv/handshake.h` 与 `proxy_srv.c` 对 `local_ip == USB_IP (192.168.88.1)` 的 client PCB 于 `serve()` 前将 `rcv_wnd`/`rcv_ann_wnd` 钳位至 `131072 B`(128 KiB, `< 128×1440 = 184,320 B` 且 `> 65535 B`), 并在 `close(fd)` 前按 `debit` 还原以避免 `tcp_close_shutdown` 误发 `RST`; 上游 Wi-Fi PCB 维持 `524288 B`。实验 bin `1,698,192 B`(SHA-256 `c47a34cc3460d4985f86051afc7421cdb340f6e712bfea1ef61034e4fca077f8`), `idf.py build` `rc=0`, 全程无 `rc=56` / panic / `queue_full`。

| 指标(`egress=wifi`, `HK D07`) | A 基线 `09eee5f` (`524288`) | B 实验 `usb_pcb_wnd` (`131072`) | 变化 |
| --- | --- | --- | --- |
| DIRECT 上传 1 MiB (×3 med / peak) | `0.676/0.691/0.736` (**0.691** / 0.736) | `0.577/0.628/0.644` (**0.628** / 0.644) | **−9.1%**(未达 `≥+30%` 门槛) |
| PROXY 上传 1 MiB (×3 med / peak) | `3.889/3.532/3.389` (**3.532** / 3.889) | `3.179/3.751/3.338` (**3.338** / 3.751) | **−5.5%** |
| DIRECT 下载 5 MiB (×3 med / peak) | `4.010/4.249/3.893` (**4.010** / 4.249) | `4.159/3.696/4.112` (**4.112** / 4.159) | +2.5% |
| PROXY 下载 5 MiB (×3 med / peak) | `4.377/4.415/4.575` (**4.415** / 4.575) | `4.559/4.428/4.558` (**4.558** / 4.559) | +3.2% |
| PROXY 4 路并发 5 MiB 下载 | **5.688 Mbps** (`4/4`, `29.495 s`) | **5.842 Mbps** (`4/4`, `28.719 s`) | +2.7% |
| CDC `proxy_up: tick` `cr=1` | **3/15** DIRECT (`3/18` 总上传 tick) | **0/18** DIRECT (**0/21** 总上传 tick; 全日志 `0`) | 清零 `refused_data` |
| CDC DIRECT `cw` / `us` / `sq` | `336,032–462,920` / `416–14,944` / `2–15` | `416–131,072` / `144–16,800` / `0–16` | 窗钳位生效但 `sq` 仍顶 16 |

- **结论(参照 plan C credit knob 先例)**: 机制假设成立(`cr=1 → 0` 且零下载/并发回归, `queue_full=0`, `E=0`, `W=0`), 但 DIRECT 稳态上传仍被 `TCP_SND_QUEUELEN=16 × MSS 1400 / RTT` 锁死, 中位未升反降 `−9.1%`, 未过 `≥+30%` 保留门槛。故已 **revert** 全部代码变动, 重烧洁净 baseline `09eee5f`(`Hash of data verified.`), 保持 `test/run.sh` 13 套件 **166/0** 与 `idf.py build rc=0`。

### 4. `net.inet.ip.forwarding=0` 复测(`forwarding0`, non-blocking gap)

- 实测 `sysctl net.inet.ip.forwarding` → **`1`**; `sudo -n sysctl net.inet.ip.forwarding` → `sudo: a password is required`(本机无免密 sudo)。
- 待主人手动执行复测并按需恢复:

```sh
sudo sysctl -w net.inet.ip.forwarding=0
# 重启/插拔板子触发冷启动 boot_egress 探测, 预期 boot_egress.state="wifi" / egress="wifi"
curl --noproxy '*' -sS http://192.168.88.1/api/status | python3 -c 'import sys,json; d=json.load(sys.stdin); print(d["boot_egress"], d["egress"], d["egress_active"])'
# 验证完如需继续用主机转发, 恢复:
sudo sysctl -w net.inet.ip.forwarding=1
```

### 补遗后诚实缺口

1. Linux 硬件格仍 open(主人自测)。
2. macOS `net.inet.ip.forwarding=0` 冷启动 `boot_egress=wifi` 回落路径待主人手动跑上方 sudo 命令。
3. 历史 Windows Edge 退出后的一次非预期重启未复现, 不可追溯其当时的 reset reason(本次仅验证了 macOS 上通过 USB-Serial/JTAG 下载口可捕获 ROM `rst:` 与 `power_on` 字段)。
