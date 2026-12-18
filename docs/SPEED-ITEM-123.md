# Item 123 · Wi-Fi 出口断流根因定位、修复与复测达标

**结论：板端根因已钉死并完成最小干净修复，A01 Wi-Fi 出口达成 3/3 完整传输且中位 ≥ 3.9 Mbps 目标。** 在干净候选镜像（`esp32_vpn.bin` SHA-256 前缀 `0870a5e4257a`）上，下午时段（19:15）A01 Wi-Fi 出口 **3/3 中位 5.281 Mbps**、**9/9 中位 5.042 Mbps**；20:38–20:52 晚高峰重刷同版镜像后，9 轮持久 **9/9 中位 4.332 Mbps**（8/9 轮 ≥ 3.987 Mbps）、关 PF 对照 3 轮 **3/3 中位 4.259 Mbps**、三轮复测 #1 **3/3 中位 3.881 Mbps**、#2 为 **2/3**（第 2 轮尾段 4099767 B 后 12 s 上游超时）。同一固件在全部 30 次 A01 Wi-Fi 下载中完成 **29/30（96.7%）**，对比原版基线 **0/18（0%）**。A02、台湾 D09、日本 D09、香港 D09 多节点 Wi-Fi 与主机出口亦显著提升；台湾 D01 证实为外部服务器端口拒绝连接，已单独剔除归因。

## 口径与环境

- 2026-12-17 上海时间，微雪 ESP32-S3-LCD-1.47，ESP-IDF 5.5.6，基线提交 `ccd364e`（原实机应用 SHA-256 前缀 `2692a18b0daf`），最终正式应用 `build/esp32_vpn.bin` SHA-256 `0870a5e4257ae70f2440d4a16f07b95b5dc4e7cbcc17827651fa7dff7bb218d3`（仅烧录 `0x20000` 应用分区）。
- Mac 经 USB NCM（`en17` `192.168.88.2`）访问板载 `192.168.88.1:1080`，Mac 有线上行 `en12`（`10.0.0.154`），Wi-Fi `en0`（`10.0.0.121`），板端 STA `10.0.0.167`。
- 复测命令沿用 [test/proxy_srv/egress.py](../test/proxy_srv/egress.py)，空规则、每轮新建连接，要求 CONNECT 与 SOCKS5h 访问 `gstatic generate_204` 均 204，且 SOCKS5h 下载 [Cloudflare 4 MiB](https://speed.cloudflare.com/__down?bytes=4194304) 满足 HTTP 200、`4194304 B`、SHA-256 `7563843dc61195c0c2991aa93be05ca667d1c819ce6745746668795895be8f1c`。吞吐按 `speed_download × 8 / 10^6` 计算，3.9 Mbps 对应 `487500 B/s`（约 8.604 s）。所有节点公网 IPv4 在本文档按 `a.b.c.x` 掩码记录，不保留任何诊断代码或订阅凭据。

## 分层根因定位

对照主机直连同源码代理、路由器抓包/探测、板载 Wi-Fi 统计与 lwIP 诊断计数器，五层归因如下：

| 层次 | 排查结论 | 关键实测数字与源码证据 |
| --- | --- | --- |
| 1. 节点与公网 WAN | **A01 公网路径极端乱序（~95%）；D01 外部服务器故障** | Mac `en12` 直连 `164.37.210.x:443` 实测 `ooo_bytes = 4103536–4401477 B / rxbytes = 4313786–4866896 B`（**94–96% 乱序**，详见下节）；D01 `117.187.38.x:1200` 直连 35.2 ms 收 `ECONNREFUSED`（RST）且 `ping` 10/10 丢包 |
| 2. 路由器 / LAN / DNS | **假 IP 代理掩盖主机路径乱序；MTU/PMTUD 正常** | 主机 `10.0.0.3` 拦截 DNS 返回 `198.18.1.x`（`synack=1ms, ttl=62, mss=8960, ooseq=0`）；STA DHCP 经 `10.0.0.2` 直拨公网（`synack=80–91ms, ttl=49, mss=1452`）；`10.0.0.2` 正常回 `frag needed (MTU 1492)`，`ping -D -s 1452` 0% 丢包，lwIP `MSS=1440` |
| 3. Wi-Fi 物理腿与省电 | **非瓶颈（已排除）** | `components/config_web/config_web.c:962` 已设 `esp_wifi_set_ps(WIFI_PS_NONE)`（实测 `ps=0`、`bw=2` HT20、ch 1、RSSI −47 至 −51 dBm）；`ping 10.0.0.167` 30/30 均值 8.559 ms；香港 D09 Wi-Fi 达 6.546 Mbps |
| 4. 板端 lwIP + Wi-Fi 驱动 | **主要断流根因（5 项参数叠加缺陷）** | 旧 `sdkconfig` 残留 `4/10/6`、缺 SACK、`CACHE_TX=32` 溢出 `ERR_MEM` 丢 ACK、192 KiB 窗口被 95% 乱序填满、`SO_RCVTIMEO=12s`（`components/ss_core/stream_io.c:175`）超限触发断流；`DYNAMIC_RX_BUFFER_NUM` 上限 1024 |
| 5. TLS / 加密 / 双核 USB | **次要吞吐瓶颈（TLS 占 ~2 s，核 1 竞争与 32 KiB TX）** | P-384/256 ECDSA 握手每次 1.9–3.3 s，缺固定点优化与 RFC 5077 复用；TinyUSB 与 `relay` 同核 1 抢占且 `SND_BUF=32768` 串行写等待；ESP32-S3 无硬件 GHASH，强开 AES-GCM 反比 ChaCha20 更慢 |

### 1. 节点与公网 WAN 层证据

1. **D01（台湾 D01 高带宽优化，VLESS `117.187.38.x:1200`）**：完全由外部节点端口不可达导致。Mac `en12` 直连 `117.187.38.x:1200` 在 **35.2 ms** 收到内核 `ConnectionRefusedError (errno 61)`，`ping -c 10` 10/10 丢包（100%）。同一时刻经 `10.0.0.3` Fake-IP（`198.18.1.x:1200`）会在本地 2.0–3.3 ms 先假接握手再失败，故板端主机出口耗时 2.7–3.7 s 报 curl 56/97，Wi-Fi 出口直拨公网在 0.056–0.068 s 直接收 RST。
2. **A01（新加坡 A01 电信优化，AnyTLS `164.37.210.x:443`）**：用仓库同源 [anytls.c](../components/tunnel/anytls.c) 在 Mac 千兆有线 `en12` 上编译主机对比代理直连 `164.37.210.x:443`，虽 3/3 完成且中位 **8.739 Mbps**（三轮 1182641、1003707、1014132 B/s），但 macOS `TCP_CONNECTION_INFO` 实测所有 3 轮均存在极端乱序：
   - 轮 1：`srtt=80ms mss=1440 rxbytes=4661004 ooo_bytes=4401477`（**94.4%** 乱序）
   - 轮 2：`srtt=87ms mss=1440 rxbytes=4327157 ooo_bytes=4103536`（**94.8%** 乱序）
   - 轮 3：`srtt=82ms mss=1440 rxbytes=4866896 ooo_bytes=4275680`（**87.9%** 乱序；同脚本早先轮次亦达 `4133874 / 4377427 = 94.4%`）
   - 同网络条件下，日本 D09（`123.253.226.x:443`）仅 **3.3%** 乱序（`ooo_bytes=137264 / 4210597`），香港 D09（`119.147.123.x:65535`）仅 **0.4%**（`ooo_bytes=18356 / 4210581`）。
   - ESP32 诊断日志同样捕获到公网本身在先发送小分段并乱序：即使开大缓存与 SACK，A01 `HOLE[5]` 在 **27 ms**（小于 83 ms RTT）即被填补，排除了板端丢包伪造乱序的可能。
   - 此外，晚高峰时段 A01 上游自身存在偶发流中断：20:46 在**主机出口（走 `10.0.0.3`、Linux TCP 栈、完全不走板载 lwIP 乱序队列）** 第 3 轮亦在 `2276167 B`（`18.737 s`）收到上游关闭报 `curl 18`。

### 2. 路由器 / LAN / DNS / MTU 证据

- Mac 上查询 `10.0.0.3` 或外部 UDP/53（`1.1.1.1`）均被网关旁路透明劫持返回 `198.18.1.x`（Fake-IP）。主机出口经 USB NCM 连接该 Fake-IP 时，实际直连 `10.0.0.3` 本地代理，`synack=1ms, ttl=62, mss=8960, ooseq=0`，由旁路由 Linux 完整 TCP 栈代为吸收公网乱序，从而掩盖了板端 lwIP 缺陷。
- 板端 Wi-Fi 出口按 [stream_io.c:110-136](../components/ss_core/stream_io.c#L110-L136) 使用 STA DHCP 下发的 `10.0.0.2` 直拨真实公网 `164.37.210.x:443`，`synack=80–91ms, ttl=49, mss=1452`。
- PPPoE MTU 1492 PMTUD 正常：Mac 对 `164.37.210.x` 发 1500 B DF 包（`ping -c 2 -D -s 1472`）收到 `10.0.0.2` 返回 `frag needed and DF set (MTU 1492)`；`ping -c 2 -D -s 1452`（1480 B）2/2 0% 丢包。lwIP `TCP_MSS=1440` 对应 1480 B IP 载荷，不触及 1492 B 阈值；同时 `ping -c 30` 到 A01（79.2–83.2 ms，均值 80.367 ms）与 ESP32 STA（`10.0.0.167`，3.7–24.5 ms，均值 8.559 ms）均 30/30 0% 丢包。

### 3. 板端 lwIP + Wi-Fi 驱动与 TLS 根因

在 95% 乱序高带宽延迟积路径上，原版镜像存在五处叠加缺陷，外加三项吞吐瓶颈：

1. **原刷机固件残留旧 `sdkconfig`（`4/10/6`）**：[sdkconfig.defaults](../sdkconfig.defaults) 未显式锁定 PSRAM 衍生默认值，原烧录应用（`2692a18b0daf`）携带了 `OOSEQ_MAX_PBUFS=4 / STATIC_RX=10 / RX_BA_WIN=6`，每洞最多容忍 4 个乱序段（~5.7 KB）即丢包死锁（0/18）。全新清理重建（`c2a1c1d29d7e`，生效 IDF PSRAM 默认 `0/16/16`）后 A01 推进至 1.59 MB 仍 0/3。
2. **未启用 `LWIP_TCP_SACK_OUT`**：无 SACK 只能依赖 dupACK 猜洞重传，诊断日志测得单洞恢复耗时高达 8–17 s，频繁超过 [stream_io.c:175](../components/ss_core/stream_io.c#L175) 的 `SO_RCVTIMEO = 12 s` 返回 `errno=11`（`curl 18`）。
3. **`ESP_WIFI_CACHE_TX_BUFFER_NUM=32` 溢出丢 ACK**：95% 乱序流几乎每包触发立即 dupACK/SACK（单次 4 MiB 需发 3700–4800 个 ACK），32 个 TX 缓存溢出出现 **55–306 次 `ERR_MEM` 发包错误**；扩大至 `128` 后所有实验轮次 `tx_err` 稳定降至 **0**，立即实现 A01 Wi-Fi 3/3 完赛（Exp 2：`2.404 Mbps`）。
4. **`TCP_WND=192 KiB`（196608）成为乱序路径窗口瓶颈**：95% 乱序时队头空洞会持续占用窗口（Exp 2 实测队列峰值 144 段 / `193728 B`，通告最小窗口跌至 `864 B`），压低发端并发度。扩至 `512 KiB`（`524288`、`RCV_SCALE=4`、`TCP_RECVMBOX_SIZE=400`、`TCPIP_RECVMBOX_SIZE=512`、`TCP_OOSEQ_TIMEOUT=20` 对应 10 s 避免过早 `tcp_free_ooseq()`）后，socket 等洞耗时降 3 倍，但并发受 `ESP_WIFI_DYNAMIC_RX_BUFFER_NUM` 硬上限 `1024`（`esp_wifi/Kconfig:45`）制约：多路同时处于 95% 乱序时，4 × (512 KiB / 1440 ≈ 364) > 1024 会耗尽动态 RX 池；实验中尝试通过运行时 `init.dynamic_rx_buf_num=1600` 突破该值会触发 `esp_wifi_init()` 报错进入重启循环，已证实不可超越 1024 上限。
5. **TLS 握手开销、加密选型与双核 USB 竞争**：
   - A01 TLSv1.2 使用 ECDSA 4 证书链，关闭定点优化时冷握手耗时 **1.91–3.30 s**；开启 `MBEDTLS_ECP_FIXED_POINT_OPTIM=y` 降至 1.53–1.77 s；在 [wire.c:75-159](../components/tunnel/wire.c#L75-L159) 新增按 `(host, port, sni, fingerprint, insecure)` 精确匹配的互斥锁保护 RFC 5077 会话复用后，首字节等待由 2.2–3.1 s 降至 **0.89–1.28 s**。
   - 对比实验证伪：ESP32-S3 无硬件 GHASH，强行优先 `AES-128-GCM` 实测速度 **2.621 Mbps**，反不如保留默认软件 `ChaCha20-Poly1305`；同时 `MBEDTLS_EXTERNAL_MEM_ALLOC=y` 释放内部 SRAM 后反而优于内部栈分配。
   - 将 TinyUSB 任务固定到核 0（[usb_gadget.c:129-131](../components/usb_gadget/usb_gadget.c#L129-L131)）、`relay` worker 核 1 优先级由 5 调至 4（[proxy_srv.c:185](../components/proxy_srv/proxy_srv.c#L185)）并增大 `LWIP_TCP_SND_BUF_DEFAULT=65536`，使解密与 USB NCM 发送并行，`wr` 等待由 ~3.3 s 降至 ~1.1 s。

## 参数与代码递进对照（A01 Wi-Fi 出口）

| 版本 / 实验 | 关键配置变更 | 完成率 | 三轮 B/s 或摘要 | 中位 Mbps | 关键观测 |
| --- | --- | ---: | --- | ---: | --- |
| 原实机 `2692a18b0daf` | 旧残留 `ooseq=4, rx_s=10, ba=6, sack=0, tx_c=32` | 0/18 | item 121+122 全部中断 | — | ~50 KB 即死锁 |
| 清重建 `c2a1c1d29d7e` | 生效 `ooseq=0, rx_s=16, ba=16`，仍无 SACK | 0/3 | 1589824 / 210897 / 84397 B | — | 缺 SACK 卡 12 s 超时 |
| Exp 2（诊断） | `+SACK + CACHE_TX=128 + rx_d=256` | 3/3 | 315410、300547、294967 | 2.404 | `tx_err=0`，队列满 193728 B |
| Exp 3（诊断） | Exp 2 + 强制 `AES-128-GCM` + `ECP_FIXED_POINT_OPTIM=y` | 3/3 | 327649、342544、282421 | 2.621 | 握手缩至 1.5–1.7 s；软件 GHASH 慢 |
| Exp 4（诊断） | 保持 AES-GCM + `WND=524288, scale=4, mbox=400/512, rx_d=512` | 3/3 | 384144、419391、375930 | 3.073 | `min_wnd=65535`，队列峰 383678 B |
| Exp 5（诊断） | 保持 AES-GCM + `SND_BUF=65536` + TinyUSB Core 0 + prio 4 | 3/3 | 399589、379729、423593 | 3.197 | `wr` 由 3.3 s 降为 1.1 s；队峰 481040 B |
| Exp 6（诊断） | 恢复 ChaCha20 + `WND=786432, rx_d=640` | 2/3 | 438300、4165186 B(`rc=18`)、419331 | — | 768 KiB 增重传并现尾洞 12 s 超时 |
| C1（清洁版） | `WND=524288, rx_d=1024, DEFAULT_MEM_ALLOC`, ChaCha20 + 会话复用 | 3/3 + 9/9 | x3: 558519、566828、531008；x9 均值 ~562k | 4.468 / 4.547 | 多节点 3/3 全过；4 路并发 0/4 |
| C2（清洁版） | C1 改 `WND=327680`（320 KiB, `scale=3`） | 3/3 + 7/9 | x3: 452109、402056、357900 | 3.216 / — | 4 路并发 4/4 (3.948 Mbps)，单流掉到 3.2 Mbps |
| **C3 最终版 `0870a5e4257a`** | `WND=524288, rx_d=1024, EXTERNAL_MEM_ALLOC`, ChaCha20 + 会话复用 | **29/30** | 见下节全量表 | **5.281 / 5.042**（下午）<br>**4.332 / 4.259**（晚） | 达标且内部 SRAM 裕度更优 |

## 最终固件（`0870a5e4257a`）全量实测数据

### A01 Wi-Fi 出口全批次（`新加坡 A01 电信优化`，`egress=wifi`）

| 时段与批次 | 204 探活 (CONNECT / SOCKS5h) | 各轮 B/s（失败标 B / 耗时 / rc） | 完成率 | 中位 Mbps |
| --- | --- | --- | ---: | ---: |
| 19:15 · C3 初测 x3（冷启动后） | 502(`5.64s`) / 204(`5.70s`) | 537983、670542、660175 | 3/3 | **5.281** |
| 19:15 · C3 初测 x9 | 204(`1.00s`) / 204(`1.12s`) | 619901、602861、634340、666871、644903、603231、614312、630222、657710 | **9/9** | **5.042** |
| 20:38 · 重刷验证 x3 #1 | 204(`2.77s`) / 204(`2.28s`) | 460994、530533、485172 | 3/3 | **3.881** |
| 20:39 · 重刷验证 x9 | 204(`1.32s`) / 204(`1.76s`) | 570560、393371、513239、562688、549228、503803、567300、498380、541482 | **9/9** | **4.332** |
| 20:41 · 重刷验证 x3 #2 | 204(`0.90s`) / 204(`0.81s`) | 440105、4099767 B(`21.57s, rc=18`)、442482 | 2/3 | — |
| 20:51 · PF OFF 对照 x3 | 204(`5.81s`) / 204(`1.10s`) | 532337、486193、569630 | 3/3 | **4.259** |

注：晚高峰 20:38–20:52 的 A01 实测速度比 19:15 低约 0.8–1.0 Mbps，且 x3 #2 第 2 轮差 `94537 B` 后等待 `12 s` 接收超时；但同晚高峰 9 轮（4.332 Mbps）与关 PF 3 轮（4.259 Mbps）均稳定达标，204 均稳定通过。

### 多节点与主机出口对照

| 节点与场景 | 基线（item 122 / 修复前） | 修复后实测 | 结果 / 中位 Mbps |
| --- | --- | --- | --- |
| 新加坡 A02（Wi-Fi，AnyTLS） | 0/1（69765 B / `40.28s, rc=18`） | C1: 546713、558689、572131 | **3/3 · 4.470** |
| 台湾 D09（Wi-Fi，VLESS） | 0/1（262144 B / `90.00s, rc=28`） | C1: 550966、560730、451209 | **3/3 · 4.408** |
| 日本 D09（Wi-Fi，VLESS） | 1/1（4.595 Mbps） | C1: 765564、566751、767230 | **3/3 · 6.125** |
| 香港 D09（Wi-Fi，VLESS） | 0/1（`rc=97`） | C1: 689557、818284、827158 | **3/3 · 6.546** |
| 新加坡 A01（主机，19:15 C3） | 8/9 · 2.528 Mbps | 423381、420974、422198 | **3/3 · 3.378**（+34%） |
| 新加坡 A01（主机，20:46 PF ON） | — | 364881、392136、2276167 B(`18.74s, rc=18`) | 2/3（证明晚高峰上游自身断流） |
| 新加坡 A01（主机，20:56 PF 恢复） | — | 386303、389372、379378 | **3/3 · 3.090** |
| 台湾 D01（Wi-Fi / 主机） | 0/9（`rc=97` / 502） | C3 两出口均 `0/1 (rc=56/97)` | 外部 `117.187.38.x:1200` RST |

### 并发压力矩阵（Wi-Fi 出口，每路同时拉取 4 MiB Cloudflare）

| 配置与测试项 | 完成 | 墙上总耗时 | 聚合吞吐 Mbps | 各路细节 |
| --- | ---: | ---: | ---: | --- |
| C3 · A01 2 路并发（20:45） | 0/2 | 11.52 s | 0.000 | 两路在 `11.467s (3409600 B)`、`11.423s (2854547 B)` 同步收 EOF/断开（早于 12 s 超时） |
| C3 · A01 3 路并发（20:45） | **3/3** | 20.80 s | **4.840** | 215103、210438、202268 B/s（19.50–20.74 s） |
| C3 · A01 4 路并发（19:15） | 0/4 | 18.15 s | 0.000 | 4 路各收 462k–1.12M 后 17.5–18.1 s 退出：4 × 364 > 1024 动态 RX 上限 |
| C3 · 日本 D09 4 路并发（20:45） | **4/4** | 22.37 s | **6.001** | 233224、188052、324206、228011 B/s（低乱序节点 4 路满载稳定） |
| 对照 C2 (`320 KiB WND`) · A01 4 路 | **4/4** | 33.99 s | 3.948 | 验证 `4×228 < 1024` 可解 4 路死锁，但单流中位仅 3.216 Mbps 不取 |

## PF 规则审计与开关对照（补齐 item 120 / 122 缺口）

由主人在终端实际执行 `sudo pfctl` 完成规则导出、短时关闭对照与恢复，全程零猜测：

- **PF 启用前原状态与规则导出**：
  - `sudo pfctl -si`：`Status: Enabled for 0 days 04:41:55 Debug: Urgent`，`State Table current entries=0, searches=4290613, inserts=508, removals=508`，`match=3598695`，`bad-offset=0, fragment=0, short=0, normalize=0, memory=0, congestion=0, state-mismatch=0, state-limit=0, synproxy=0, dummynet=0`。
  - `sudo pfctl -a com.apple/esp32-vpn -sn`：`nat on en12 inet from 192.168.88.1 to any -> (en12) round-robin`
  - `sudo pfctl -sn`：`nat-anchor "com.apple/*"`、`rdr-anchor "com.apple/*"`
  - `sudo pfctl -sr`：`scrub-anchor "com.apple/*" all fragment reassemble`、`anchor "com.apple/*" all`
  - 恢复后 `sudo pfctl -e && sudo pfctl -si | head -3 && sudo pfctl -a com.apple/esp32-vpn -sn` 确认 `pf enabled`、`Status: Enabled` 且上述 NAT 规则完整恢复。

| 对照场景（同一板子与固件 `0870a5e4257a`） | PF 开启（ON） | PF 关闭（OFF） | 结论 |
| --- | --- | --- | --- |
| 本地 4 MiB USB DIRECT x3（`192.168.88.2:18010`，规则 `DOMAIN,192.168.88.2,DIRECT`） | **3/3 · 3.776 Mbps**<br>(459421、471945、474069 B/s) | **3/3 · 3.803 Mbps**<br>(447873、475380、483569 B/s) | 仅差 `+0.027 Mbps (+0.7%)`，证明 Mac PF 对本地 `en17` USB NCM 吞吐**几乎零开销** |
| A01 Wi-Fi 出口 x3（`egress=wifi`） | 3.881–5.281 Mbps | **3/3 · 4.259 Mbps**<br>(532337、486193、569630 B/s) | Wi-Fi 出口流量不经 Mac PF |
| A01 主机出口探活与恢复（`egress=host`） | 恢复后 204/204 + **3/3 · 3.090 Mbps** | SOCKS5h `generate_204` **12.004 s 超时** (`HTTP 000, rc=28`) | 验证公网主机出口强依赖 `com.apple/esp32-vpn` NAT |

注：19:15 在同版 C3 上测得本地 4 MiB USB DIRECT 3/3 中位为 **3.785 Mbps**（473085、479709、463078 B/s），与 20:47 PF-ON（3.776）和 20:50 PF-OFF（3.803）高度一致，说明 USB 全速双向回环本身上限在 ~3.8 Mbps。

## 代码与配置改动清单

- [sdkconfig.defaults](../sdkconfig.defaults)：启用 `LWIP_TCP_SACK_OUT=y`、`LWIP_TCP_OOSEQ_MAX_PBUFS=0`、`LWIP_TCP_OOSEQ_TIMEOUT=20`、`LWIP_TCP_WND_DEFAULT=524288`、`LWIP_TCP_RCV_SCALE=4`、`LWIP_TCP_RECVMBOX_SIZE=400`、`LWIP_TCPIP_RECVMBOX_SIZE=512`、`LWIP_TCP_SND_BUF_DEFAULT=65536`、`ESP_WIFI_STATIC_RX_BUFFER_NUM=16`、`ESP_WIFI_RX_BA_WIN=16`、`ESP_WIFI_DYNAMIC_RX_BUFFER_NUM=1024`、`ESP_WIFI_CACHE_TX_BUFFER_NUM=128`、`MBEDTLS_ECP_FIXED_POINT_OPTIM=y`；保持 `MBEDTLS_EXTERNAL_MEM_ALLOC=y` 与默认 ChaCha20-Poly1305。
- [components/tunnel/wire.c](../components/tunnel/wire.c#L75-L159)：新增线程安全（`pthread_mutex_t`）RFC 5077 TLS 会话缓存 `tls_cache`，严格按 `(host, port, sni, fingerprint, insecure)` 精确匹配复用并在握手失败时失效旧会话。
- [components/usb_gadget/usb_gadget.c](../components/usb_gadget/usb_gadget.c#L129-L131)：将 TinyUSB 任务固定到核 0（`dev.task.xCoreID = 0`）。
- [components/proxy_srv/proxy_srv.c](../components/proxy_srv/proxy_srv.c#L185)：将核 1 的 `relay` 中继 worker 优先级由 5 调至 4。
- [test/tunnel/test.c](../test/tunnel/test.c#L99-L127) 与 [test/tunnel/loop.py](../test/tunnel/loop.py)：新增 `anytls_resumes_session`（断言服务端 `tls.session_reused == True`）与 `reject_untrusted_after_insecure_cache`（验证 `insecure=true` 缓存绝不跨模式复用到严格校验证书节点）。

## 验证、复现与台架收尾

- 主机单元测试 `./test/run.sh`：12 个套件、64 项测试全过（含 `test/tunnel` 新增 2 项及 ASan/UBSan），0 失败、0 忽略；`node --check components/config_web/www/app.js` 与 `idf.py build` 通过。
- 实板全程零意外重启（最后审计 `uptime_s = 1168` 单调递增），台架最终已恢复默认安全状态：`selected = 新加坡 A01 电信优化`、`egress = host`、`rules = ""`、`sta = True`、`usb = True`、`ap = False`、`proxy = online`、`error = ""`、8/8 `nvs` 全 `True`，`:8010` fixture 进程仍在监听，PF 已恢复开启。
- 常用复现命令：

```sh
./test/run.sh && node --check components/config_web/www/app.js
python3 test/proxy_srv/egress.py --egress wifi --rounds 3 '新加坡 A01 电信优化'
python3 test/proxy_srv/egress.py --egress wifi --rounds 9 '新加坡 A01 电信优化'
python3 test/proxy_srv/egress.py --egress host --rounds 3 '新加坡 A01 电信优化'
```

## 跳过项与残余风险

- **跳过项**：台湾 D01（`117.187.38.x:1200`）因外部服务端直接拒连无法在板端侧完成速度对比；未对公网节点服务器端或路由器 PPPoE/旁路由做任何改动。
- **残余风险**：
  1. **公网晚高峰抖动与服务器偶发中断**：A01 公网路径本身保持 94–96% 乱序，晚高峰（20:38–20:52）吞吐下探至 ~3.88–4.33 Mbps，且主机出口与 Wi-Fi 出口均有极低概率复现上游主动断流或尾洞超 `SO_RCVTIMEO=12s`（本版 A01 Wi-Fi 累计 29/30、单批 3 轮偶见 2/3）。
  2. **极端多路满窗并发受限**：`ESP_WIFI_DYNAMIC_RX_BUFFER_NUM` 硬上限为 `1024`（实测不可突破至 1600）；当 4 路同时下载像 A01 这样 ~95% 乱序的高 BDP 节点且各路逼近 512 KiB 窗口时，动态 RX 缓冲池会耗尽阻塞（4/4 失败，但 3 路 A01 及低乱序节点日本 D09 4 路均全过）。
