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
