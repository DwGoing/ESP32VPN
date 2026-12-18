# ESP32-S3 VPN 网关设计评估（DESIGN-EVALUATION）

> **评估目标**：基于带 8MB PSRAM 的 ESP32-S3 开发板（N8R8 / N16R8 级），构建一个可配置 Clash/机场订阅、可切换节点/路径、开启 SoftAP 给设备接入（默认 4 台，最多 10 台）、经 STA 上行出海的小型透明代理 VPN 网关。  
> **文档状态**：设计评估期（本轮仅定架构、工具链、选型、预算与里程碑，不写固件代码）。

---

## 0. 执行摘要与已知先例核实

### 0.1 已拍板前提
- **主控硬件**：ESP32-S3（双核 Xtensa LX7 @ 240 MHz，512 KB 内部 SRAM，外挂 8 MB Octal PSRAM，即 N8R8 / N16R8 级；带硬件 AES / SHA 加速外设与 2.4 GHz 802.11n 1T1R Wi-Fi）。
- **订阅与协议需求**：兼容 Clash / 机场订阅链接（Shadowsocks / VLESS 节点列表），支持用户在 Web 端切换节点/线路。
- **组网形态**：STA 连上游 Wi-Fi，SoftAP 供下游设备免客户端配置接入（默认 `max_connection = 4`，最高支持 `10`）。

### 0.2 一页结论速览

| 评估维度 | 最终推荐方案 | 核心理由与关键约束 |
| :--- | :--- | :--- |
| **工具链** | **ESP-IDF 5.x 原生（建议 v5.3 LTS / v5.4+）** | `arduino-esp32` 的 `liblwip.a`/`libmbedtls.a` 为预编译静态库，`sdkconfig.defaults` 对底层无效；原生 ESP-IDF 可源码注入 lwIP Hook 并把 mbedTLS 迁至 PSRAM。 |
| **代理核** | **原生 C/C++ 轻量代理核**（非 Mihomo） | 完整 Mihomo/Clash 核（Go 编译、20–40 MB+ 二进制、30–80 MB+ 内存）已证伪无法在 ESP32-S3 运行。 |
| **一期/二期协议** | 一期 **SS AEAD**（优先 `aes-128/256-gcm`）<br>二期 **VLESS + TLS / WS+TLS** | `aes-gcm` 可直通 ESP32-S3 硬件 AES 加速且无每连接 TLS 会话内存税；VLESS+TLS 单连接占 35–48 KB RAM；**VLESS+REALITY 列为高难度远期项**。 |
| **数据路径** | **lwIP Hook 透明截获 + 本地 DNS Fake-IP + Fail-Closed** | SS/VLESS 属 L4/L5 应用层代理，不可直接把 L3 IP 包当 WireGuard 路由；Fake-IP (`198.18.0.0/15`) 天然透传域名、免客户端证书、断网阻断防泄漏。 |
| **订阅与存储** | **流式 Clash YAML（仅读 `proxies:`）+ Base64 URI**<br>小配置存 **NVS**，节点库存 **LittleFS** | 完整 Clash YAML 动辄 100–800 KB（90% 为 `rules:`），必须按块流式解析并在 `rules:`/`proxy-groups:` 前终止，峰值解析内存 < 32 KB。 |
| **配置 UX** | **`esp_http_server` 极简单页 + 状态机 Captive Portal** | 仅在配网态劫持 DNS 弹窗；正常网关态严禁全局 DNS 劫持，避免 iOS/Android 判定「无互联网」而切回蜂窝网络。 |
| **内存红区** | **512 KB 内部 SRAM**（启动后可用 ~300–350 KB） | 8 MB Octal PSRAM 绰绰有余；内部 SRAM 需承载 Wi-Fi DMA、FreeRTOS 栈与 lwIP 核心，必须严禁「每连接一线程」并把 mbedTLS 迁入 PSRAM。 |
| **预期吞吐** | **SS AEAD：~3–8 Mbps**<br>**VLESS + WS + TLS：~1–3 Mbps** | 受限于单射频 2.4G AP+STA 同信道时分折半 + 双侧 TCP 终结；定位轻量办公/聊天/IoT/480p–720p 出海，非高速多端 4K 路由。 |

### 0.3 已知先例核实与边界分析

在方案敲定前，对以下开源与工程先例做了独立核实：

| 先例项目 | 核实技术栈与实际能力 | 可借鉴之处 | 不可照抄处与边界差异 |
| :--- | :--- | :--- | :--- |
| **`martin-ger/esp32_nat_router`**<br>（含 WireGuard 上行 / VPN Gateway 变体） | • 基于 **ESP-IDF** + lwIP IP Forwarding / **NAPT**<br>• 支持 AP↔STA / Ethernet，配置存 **NVS**<br>• 自带 Web UI / CLI / 防火墙 ACL / Kill Switch / MSS Clamping / PCAP 实时抓包<br>• WireGuard 上行版支持全流量或分流（ESP32-S3 实测约 **5–15 Mbps**）；VPN Gateway 变体作 WireGuard 服务端，支持最多 **8 台**设备拨入并机上生成密钥/配置/二维码 | • ESP-IDF + lwIP NAPT + NVS 配置体系<br>• Web 管理页与 Kill Switch 状态管理模式<br>• SoftAP + STA 共存的工程调优经验 | WireGuard 属于 **L3 IP 隧道**（经虚拟 netif + NAPT 即可转发原始 IP 包），**不兼容机场 Clash SS/VLESS 订阅**；SS/VLESS 必须走 L4/L5 透明代理截获。 |
| **`sidelobe-labs/esp32-openvpn`**<br>（v1.0.1） | • 将 **OpenVPN 3 Core** 封装进 **Arduino-ESP32**（测试于 3.3.12，原版 ESP32，支持 PlatformIO / Arduino IDE）<br>• 仅支持 **TCP 传输、单 IPv4 peer、STA 客户端模式**，通过独立 lwIP tunnel 接口访问私网 | • 确认了 Arduino-ESP32 的适用边界：仅适合单连接客户端或外设调试 | **非多设备 AP 透明网关**；OpenVPN 协议重、握手慢，且 Arduino 预编译核无法满足本项目的深度 lwIP Hook 需求。 |
| **ESP32-P4 WireGuard**<br>（dnim.dev，2026-12） | • 《Twelve bytes in a function that never runs》：百兆有线口 WireGuard 网关经指令对齐、临界区与向量优化后，从 22 Mbit/s 提升至 **80 Mbit/s 双向并发** | • 验证了 Espressif 新一代芯片加密流水线与内存对齐对转发性能的上限影响 | **ESP32-P4 无自带 Wi-Fi 射频**（双核 RISC-V + 以太网 MAC），且跑的是有线 WireGuard，仅作纯芯片加解密吞吐上限参照，非本项目硬件候选。 |
| **`yanxke/ESP32-VPN-Transparent-Proxy-Router`**<br>（补充核实） | • 基于 **ESP-IDF** 在 ESP32-S3（如 ESP32-S3 Zero）上实现透明代理旅行路由<br>• 采用 **自定义 lwIP IPv4 TCP/UDP Hook + TLS ClientHello SNI 提取 + 本地 DNS 缓存 + VLESS (TCP / XUDP) + 可选 smux + Captive Portal + OTA + Fail-Closed**<br>• 实际吞吐约 **~1 Mbps** | • **与本项目目标形态最接近的先例**：证明了 ESP-IDF + lwIP Hook + 透明截获 + Fail-Closed 在 ESP32-S3 上端到端可跑通 | 该项目实测 ~1 Mbps 是 VLESS 透明代理下的真实性能锚点；且 Zero 板仅 2 MB PSRAM，本项目选用 8 MB Octal PSRAM + SS AEAD 硬件加速可进一步拉开余量与带宽空间。 |

---

## 1. 架构与数据路径

### 1.1 核心辨析：为什么不能照搬 WireGuard 的「NAPT 直接转发」？
- **L3 VPN（WireGuard / OpenVPN）**：隧道内部传输的是完整 IPv4 数据包。ESP32 只需在 lwIP 注册一个虚拟 TUN `netif`，配合 `IP_FORWARD + NAPT` 即可把 SoftAP 收到的 IP 包原封不动送进隧道。
- **L4/L5 代理（Shadowsocks / VLESS / Trojan）**：机场协议只传输 **TCP 字节流或带目标地址头的 UDP 报文**（要求先发目标 `域名/IP + 端口` 协议头），不承载原始 IP/TCP 头部。
- **架构结论**：要实现「手机/电脑连上 ESP32 SoftAP 后零配置自动翻墙」，必须在 lwIP 层做 **L3 → L4 透明代理截获**：
  1. 在 IP 层通过 `lwIP Hook` 拦截客户端发往非局域网的 TCP SYN 包；
  2. 由本地 lwIP 栈以 Raw `tcp_pcb` 接管并终结来自 AP 客户端的 TCP 连接；
  3. 从本地 **Fake-IP 映射表**（或首包 TLS ClientHello SNI）还原出真实 `域名:端口`；
  4. 代理核在 STA 侧发起上游 socket 连接，封装 SS/VLESS 协议头并做 AEAD/TLS 加密；
  5. 在本地 `tcp_pcb` 与上游加密 socket 之间通过非阻塞事件循环双向泵送数据。

### 1.2 数据面与控制面架构图

```mermaid
flowchart LR
    subgraph ClientSide["AP 客户端侧 (192.168.4.2 ~ 192.168.4.11)"]
        DEV["手机 / 电脑 / IoT 设备 (默认 4 台, 上限 10 台)"]
    end

    subgraph ESP32S3["ESP32-S3 (N8R8 / N16R8)"]
        AP["SoftAP Netif (192.168.4.1)"]
        DNS["本地 DNS 服务 (:53) + Fake-IP 表 (198.18.0.0/15)"]
        WEB["Web 管理页 (:80) esp_http_server + Captive Portal"]
        HOOK["lwIP IP4 Hook (L3->L4 截获 + Kill Switch)"]
        PCB["本地 Raw tcp_pcb 池 (终结客户端 TCP)"]
        CORE["代理核 (SS AEAD / VLESS+TLS + 硬件 AES)"]
        SUB["控制面: 订阅流式解析器 + NVS/LittleFS + TCPing"]
        STA["STA Netif (DHCP 上游地址)"]

        AP -->|"UDP :53"| DNS
        AP -->|"TCP 192.168.4.1:80"| WEB
        AP -->|"TCP 公网/Fake-IP"| HOOK
        HOOK -->|"节点不可用: Fail-Closed 丢弃"| HOOK
        HOOK -->|"截获重定向"| PCB
        DNS -.->|"Fake-IP 反查域名"| CORE
        PCB <-->|"双向零拷贝/环形缓冲"| CORE
        WEB <--> SUB
        CORE -->|"加密上行 TCP"| STA
        SUB -->|"拉取订阅 HTTP/HTTPS"| STA
    end

    subgraph Upstream["上游网络"]
        ROUTER["上游 Wi-Fi 路由器"]
        NODE["机场节点 (SS / VLESS)"]
        STA -->|"802.11n 同信道分时"| ROUTER --> NODE
    end
```

### 1.3 DNS Fake-IP 与 UDP/QUIC 策略
1. **本地 DNS + Fake-IP (`198.18.0.0/15`)**：
   - AP 客户端发起域名解析时，本地 DNS 立即在内存中分配一个 `198.18.x.x` 保留地址返回给客户端（TTL 设短，如 60s），并在 PSRAM 环形表记录 `Fake-IP ↔ 原始域名`。
   - **收益**：客户端随后向 `198.18.x.x:443` 建连时，代理核直接拿到**原始域名**交给机场节点在远端解析（DNS-over-Proxy），彻底避开本地 DNS 污染，也无需在客户端安装 CA 证书做 TLS MITM。
   - **直连 IP 兜底**：若客户端绕过 DNS 直接访问硬编码公网 IP，则直接将目标 IP 传入代理头；对于无 Fake-IP 记录的 443 端口流量，还可选嗅探首包 TLS `ClientHello` 中的 `SNI` 字段增强兼容性。
2. **UDP 与 QUIC (UDP 443) 实用取舍**：
   - 现代浏览器与 App 默认优先尝试 **HTTP/3 (QUIC, UDP 443)**。但在 ESP32 上维护海量短生命周期 UDP NAT 会话表与 XUDP 封装会快速耗尽 socket 与 SRAM。
   - **推荐策略**：**一期仅代理 TCP 流量 + 本地接管 UDP 53 (DNS)**；对其余发往公网的 UDP 443 直接返回 ICMP Port Unreachable 或静默丢弃，迫使客户端毫秒级无缝回退到 HTTPS/TCP（主流浏览器与移动端 App 均原生支持该回退）。通用 UDP / VLESS XUDP 留待二期按需开启。
3. **Fail-Closed（断线防泄漏 Kill Switch）**：
   - 当 STA 未连接、未选中有效节点或代理心跳失败时，Hook 层默认丢弃公网转发请求，**绝不自动回退为明文 lwIP NAPT 直连**（仅保留 `192.168.4.1` Web 管理页可达），同时在 Web UI 提供显式的 Kill Switch 开关。

### 1.4 过渡验证模式 vs 终态模式对比
- **模式 A（推荐终态：透明代理网关）**：AP 客户端零配置即用，支持无代理设置入口的 IoT 设备、电视盒子、游戏机。
- **模式 B（M1a 第一刀过渡：显式 SOCKS5 `192.168.4.1:1080`）**：先绕开 lwIP Hook 与 Fake-IP 的复杂性，直接在 AP 上起一个轻量 SOCKS5 监听器连代理核，用于独立验证 SS/VLESS 加解密、硬件 AES 与吞吐基线，验证通过后再切入模式 A。

---

## 2. 工具链评估与本机环境核查

### 2.1 三种工具链方案对比

| 评估维度 | Arduino IDE / `arduino-cli` / PIO (`framework = arduino`) | **ESP-IDF 5.x 原生（推荐，v5.3 LTS / v5.4+）** | PlatformIO (`pioarduino`) + `framework = espidf` |
| :--- | :--- | :--- | :--- |
| **底层可控性** | **致命瓶颈**：`liblwip.a`、`libmbedtls.a` 为预编译静态库，`sdkconfig.defaults` 对底层组件**基本无效**。 | **源码级全可控**：`esp-lwip`、`mbedTLS`、`Wi-Fi` 参数均由 `menuconfig` / `sdkconfig.defaults` 现场编译生效。 | 底层同样走 ESP-IDF 编译，但官方 PlatformIO `espressif32` 平台滞后（仅 IDF 4.4），必须换社区 **`pioarduino`**。 |
| **lwIP 透明 Hook 支持** | 无法直接注入 `ESP_IDF_LWIP_HOOK_FILENAME`，除非自己用 `esp32-arduino-lib-builder` 重编整个核心，维护成本极高。 | **原生 CMake 一行注入**，可直接挂接 `LWIP_HOOK_IP4_INPUT` / `LWIP_HOOK_IP4_ROUTE` 并使用 Raw `tcp_pcb`。 | 支持，但多一层 PIO SCons/CMake 包装，排查定制 lwIP 编译定义与分区表不如原生直观。 |
| **PSRAM 与网络调优** | 难以自由开启 `CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC`、调大 `CONFIG_LWIP_MAX_SOCKETS` 等关键开关。 | 原生支持把 mbedTLS 堆切入 Octal PSRAM，精细控制内部 SRAM 与外部 SPIRAM 阈值。 | 支持，需通过 `sdkconfig.defaults` 或 `pio run -t menuconfig`。 |
| **生态与现有组件** | 第三方传感器库丰富，但**无可用且健壮的多端 SS/VLESS 透明代理库**（先例多为单连接示例）。 | 内置 `esp_http_server`、`esp_http_client`、`nvs_flash`、`esp_littlefs`、`esp_https_ota`；如有需要还可把 `arduino-esp32` 作为 IDF component 引入。 | 可复用 PIO 库管理，但对本项目核心网络组件价值有限。 |
| **调试手段** | 主要靠 `Serial.print`，崩溃回溯需额外配置解析工具。 | 原生 `idf.py monitor` 自动解码 Backtrace；ESP32-S3 自带硬件 USB-JTAG，支持 OpenOCD + GDB 源码断点、Task/Heap 实时快照。 | 集成 VS Code 调试，但配置繁琐度高于原生 `idf.py`。 |
| **适配主人 Arduino 背景** | 零学习成本。 | 应用层可用 C++ 编写清晰模块化接口，日常仅需 `idf.py build flash monitor` 三步，学习曲线可控（1–2 天即可上手）。 | 居中，但多一层抽象反而增加排错心智负担。 |

**推荐结论**：坚决采用 **ESP-IDF 5.x 原生（建议 v5.3 LTS 或 v5.4+）**。用 Arduino 做透明代理网关会在预编译 `liblwip.a` 与无法把 `mbedTLS` 搬出内部 SRAM 上卡死；而在原生 ESP-IDF 中用 C/C++ 混合组织业务模块，既保留简洁代码结构，又彻底解锁底层可控性。

### 2.2 本机开发工具链实测现状

以下为本机环境直接检测结果（记录于 2026-12-14）：

| 工具 / 目录 | 实测状态 | 路径 / 版本详情 | 备注与安装建议 |
| :--- | :--- | :--- | :--- |
| `arduino-cli` | **已安装（缺少 ESP32 core）** | `/opt/homebrew/bin/arduino-cli` (`1.6.0`) | `core list` 仅见 `arduino:avr 1.8.6`，无 `esp32:esp32`，无任何库。 |
| `pio` / `platformio` | **未安装** | — | `~/.platformio`、`~/.vscode/extensions/*platformio*` 均不存在。 |
| `idf.py` (`esp-idf`) | **未安装** | — | `~/esp/esp-idf`、`~/.espressif` 均不存在。 |
| `xtensa-esp32s3-elf-gcc` | **未安装** | — | 需随 ESP-IDF `install.sh esp32s3` 一并安装。 |
| `esptool` / `esptool.py` | **未安装** | — | 需随 ESP-IDF 一并安装（或 `pip`/`brew`）。 |
| `ninja` | **未安装** | — | 建议开工前 `brew install ninja`（ESP-IDF 必需构建器）。 |
| `cmake` | **已安装** | `/opt/homebrew/bin/cmake` (`4.5.1`) | 满足要求。 |
| `python3` | **已安装** | `/opt/homebrew/bin/python3` (`3.15.3`) | Homebrew 另装有 `python@3.11` 与 `python@3.14`。 |
| `git` / `brew` | **已安装** | `git 2.54.0` / `Homebrew 7.0.21` | 满足要求。 |
| USB 串口设备 (`/dev/cu.*`) | **未检测到开发板** | 仅系统自带 `Bluetooth-Incoming-Port`、`debug-console` | 尚未接入 ESP32-S3 实体板。 |

> **本机安装避坑提示**：当前系统默认 `python3` 为 `3.15.3`，ESP-IDF 5.x 安装脚本部分依赖包在 Python 3.15 上可能缺少预编译 wheel。建议安装 ESP-IDF 时显式指定本机已有的 **`python3.11`** 运行 `install.sh`（同时执行 `brew install ninja`）。

---

## 3. 代理核选型与 Mihomo 核可行性验证

### 3.1 完整 Mihomo (Clash.Meta) 核在 8MB PSRAM 上能跑吗？（证伪与硬证据）

**结论：完全放不下，工程上不可行。** 列出四项硬证据：

1. **编译器与 CPU 架构硬障碍**：Mihomo 使用标准 Go (`gc`) 编写。Go 官方编译器**不支持 Xtensa ISA**（ESP32-S3 为双核 Xtensa LX7），且标准 Go 运行时假设目标具备完整 OS 内核进程/虚拟内存模型；实验性的 TinyGo 虽支持 ESP32-S3 Wi-Fi (`espradio`)，但缺失完整反射、`crypto/tls`、`net/http` 及 gVisor 栈，**无法编译 Mihomo 源码**。
2. **Flash 二进制体积远超芯片容量**：常见平台（Linux/OpenWrt）编译后的 Mihomo 可执行文件大小通常在 **20 MB – 40 MB+**（开启 gVisor / QUIC 等标签更大）。而 ESP32-S3 N8R8 总 Flash 为 **8 MB**、N16R8 总 Flash 为 **16 MB**（划出双 OTA 分区 + Bootloader + NVS + LittleFS 后，单个 App 槽位通常仅 **3 MB – 6 MB**），物理上装不下。
3. **RAM 占用量级差一个数量级**：Mihomo 启动并加载常见 Clash 规则集、GeoIP/GeoSite 数据库及连接追踪表后，常规常驻内存高达 **30 MB – 80 MB+**，且 Go GC 在无 MMU 的 512 KB SRAM + 外部 SPI PSRAM 模型上极易触发抖动与 OOM。
4. **工程替代方案**：**完全不移植 Go 核，改用原生 C/C++ 实现「精简协议核 + 流转发引擎」**，把重型规则引擎（GeoIP/GeoSite）移出芯片。

### 3.2 候选代理协议多维对比

| 协议 / 传输组合 | 加密原语与 S3 CPU 开销 | 单连接 RAM 税 | ESP-IDF 实现复杂度与现成组件 | 机场订阅兼容度 | 阶段推荐 |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **Shadowsocks AEAD**<br>(`aes-128-gcm` / `aes-256-gcm`) | 走 ESP32-S3 **硬件 AES 加速器**（通过 mbedTLS，比纯软快 4–8×），CPU 开销极低 | **~8–16 KB**<br>（无 TLS 握手与会话上下文） | **低**（内置 `mbedTLS` AEAD/HKDF/SHA1，协议帧极简，核心仅 ~400–600 行 C 代码） | **极高**（绝大多数老牌与主流机场仍保留 SS 节点） | **一期主力推荐** |
| **Shadowsocks AEAD**<br>(`chacha20-poly1305`) | **无硬件加速**，纯软件运行在 240 MHz Xtensa LX7 上，CPU 负载明显高于 AES-GCM | **~8–16 KB** | **低**（可用 mbedTLS 软件 ChaCha20-Poly1305 或轻量 C 实现） | **极高**（不少机场默认 SS cipher 即为 ChaCha20） | **一期兼容必选**（性能低于 AES-GCM） |
| **Shadowsocks 2022**<br>(`2022-blake3-aes-128/256-gcm`) | 硬件 AES-GCM + 极轻 BLAKE3 密钥派生，抗重放强 | **~8–16 KB** | **低-中**（需集成单文件 BLAKE3 C 实现 + mbedTLS AES-GCM） | **中高**（新式机场/自建常见） | **一期/二期加分项** |
| **VLESS + TLS**<br>或 **VLESS + WS + TLS** | 每条连接独立 TLS 1.3 握手（约 150–400 ms @ 240 MHz）+ 对称加密；建议选 AES-GCM cipher suite | **~35–48 KB**<br>（**必须**把 mbedTLS 堆迁至 PSRAM） | **中**（VLESS 协议头极简，TLS 直接复用 `mbedTLS`/`esp-tls`，WS 握手手写仅 ~150 行） | **高**（主流 VLESS 节点形态之一） | **二期核心扩展** |
| **Trojan**<br>(`TLS 1.3 + SHA224 + SOCKS5`) | 同 VLESS+TLS，需逐连接 TLS 握手 | **~35–48 KB**（PSRAM） | **中**（TLS 复用 mbedTLS，协议头比 VLESS 更简单） | **中高** | **二期顺带支持** |
| **VLESS + XTLS-Reality**<br>（及 Vision 流控） | 依赖 **uTLS 浏览器指纹伪造** + X25519 派生 shortId 注入 ClientHello SessionID | **~40–60 KB+** | **极高**（标准 `mbedTLS` **不支持**任意伪造 Chrome/Safari TLS 指纹与扩展序列，需深度魔改 TLS 栈，极易被服务端拒连） | **高**（近年新建节点趋势） | **高难度远期项，一期不承诺** |
| **VMess (AEAD)** | 强依赖 SNTP 精确对时（误差 ≤ ±90s），KDF/MD5/SHAKE128 头解析繁琐 | **~16–48 KB** | **中-高**（协议历史包袱重，调试繁琐） | **中**（逐步被 VLESS/SS 替代） | **不推荐优先投入** |
| **WireGuard**（对照项） | ChaCha20-Poly1305 + Curve25519（单隧道固定开销，非逐流握手） | 全局仅 ~20–40 KB | 高现成度（如 `esp_wireguard` / `esp32_nat_router`） | **极低**（机场 Clash 订阅极少直接发 WG 节点） | **仅作自建 VPS 备选对比** |

### 3.3 代理核推荐结论
1. **一期（M1–M2）锁定 Shadowsocks AEAD**（优先硬件加速的 `aes-128-gcm` / `aes-256-gcm`，同时支持 `chacha20-poly1305` 防机场部分节点不可用，并预留 SS-2022 扩展位）：实现可控、内存开销最小（单流 8–16 KB）、无 TLS 握手首包延迟，吞吐表现最佳。
2. **二期（M3）扩展 VLESS + TLS / WS+TLS（及顺带 Trojan）**：满足无 SS 节点的新式机场需求，前提是开启 `CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC=y` 将所有 TLS 会话缓冲放入 8 MB PSRAM。
3. **明确边界**：若用户的核心机场**仅提供 VLESS+REALITY 或 Hysteria2（QUIC）**，ESP32-S3 原生直接对接的研发风险与维护成本极高，需在开工前拍板是切换/自建中转还是放弃 ESP32 转向 Linux 路由器。

---

## 4. 订阅解析与存储方案

### 4.1 格式策略对比（Clash YAML vs Base64 URI vs JSON）

| 订阅格式 | 机场覆盖度 | 数据体积特征 | ESP32-S3 解析方案与内存峰值 |
| :--- | :--- | :--- | :--- |
| **Clash / Mihomo YAML**<br>（请求带 `User-Agent: mihomo/1.18` 或 `clash.meta`） | **最高**（绝大多数机场默认支持） | **100 KB – 800 KB**<br>（其中 **90%+** 是数千行 `rules:` 与 `proxy-groups:`，真正 `proxies:` 通常仅 10–150 条） | **必须流式状态机解析**：`esp_http_client` 按 2–4 KB 分块读入逐行扫描；进入 `proxies:` 段才提取节点，遇到 `proxy-groups:` / `rules:` **立即中止读取并关闭 HTTP 流**！峰值解析 RAM **< 32 KB**。**严禁**整份读入后上全量 YAML DOM 解析器（如 libyaml 全树）。 |
| **Base64 节点 URI 列表**<br>（`ss://`、`vless://`、`trojan://` 按行拼接） | **高**（不带 Clash UA 时常返回此格式） | **2 KB – 20 KB**<br>（纯节点列表，无冗余规则） | **流式 Base64 解码 + 按行 URI 解析**：ESP-IDF 自带 `mbedtls_base64_decode`，按行提取协议/UUID/密码/参数，解析极为轻量，峰值 RAM **< 16 KB**。 |
| **JSON（sing-box / subconverter）** | **低**（多数机场不原生提供，通常需第三方转换） | **20 KB – 200 KB** | ESP-IDF 内置 `cJSON` 可直接解析（配合 PSRAM）；可作为**可选补充**，但不能作为唯一格式。 |

**推荐做法**：拉取订阅时默认携带 Clash UA 拿 YAML，并在解析入口自动嗅探首段字符——若以 `proxies:` / YAML 注释开头则走**流式 Clash YAML 状态机**；否则尝试 Base64 解码走 **URI 列表解析器**（若输入为 JSON 对象且包含 `outbounds` 可选兼容）。

### 4.2 必解析字段与兼容性过滤规则

- **公共必填字段**：
  - `name`：节点显示名称（UTF-8 截断保留 48–64 字节）
  - `type`：`ss` / `vless` / `trojan`
  - `server`：域名或 IP（截断上限 128 字节）
  - `port`：目标端口（`1–65535`）
  - `udp`：布尔值（记录能力位）
- **Shadowsocks (`type: ss`) 专属字段**：
  - `cipher`：加密方法（校验是否在支持列表：`aes-128-gcm`、`aes-256-gcm`、`chacha20-poly1305`、`2022-blake3-*`）
  - `password`：密钥（截断上限 128 字节）
  - `plugin` / `plugin-opts`：若检测到暂不支持的插件（如 `v2ray-plugin`），**保留条目但标记 `supported=false` 并在 UI 置灰提示**，避免用户选上后报错。
- **VLESS (`type: vless`) 专属字段**：
  - `uuid`：16 字节二进制存储（解析时直接将 36 位字符串转为 16B `uint8_t[16]`）
  - `tls`、`servername` / `sni`、`skip-cert-verify`
  - `network`：`tcp` / `ws`（如为 `grpc`/`h2` 标记暂不支持）
  - `ws-opts.path`、`ws-opts.headers.Host`
  - `reality-opts` / `flow`：检测到 `reality-opts` 时**显式标记「不支持（REALITY）」**并过滤，防止系统崩坏。
- **订阅 HTTP 响应头加分项**：读取 `subscription-userinfo`（提取 `upload` / `download` / `total` / `expire` 展示剩余流量与到期时间）和 `profile-update-interval`。

### 4.3 更新机制、失败回退与「鸡生蛋」困局
1. **双路径拉取与本地上传兜底（破解「没节点连不上订阅」死锁）**：
   - 拉取策略支持选择：**① 先走 STA 直连拉取**（国内多数机场提供直连或中转订阅域名）；**② 若超时/被阻断，回退为通过当前已可用节点走代理拉取**；**③ 若首启尚无任何节点且订阅直连被墙，Web UI 提供「本地粘贴 YAML 片段 / 单条 `ss://`/`vless://` 链接导入」兜底**。
2. **原子替换与失败保护**：
   - 新订阅先解析进 PSRAM 临时数组并写入 `/lfs/nodes.tmp`，**仅当 `valid_count > 0` 且校验完整时**，再 `rename("/lfs/nodes.tmp", "/lfs/nodes.bin")` 原子替换；并尽量按 `name + server + port` 保持原选中节点索引不漂移。
   - 若遇到网络超时、HTTP 非 200、TLS 证书失败或有效节点数为 0：**保留旧节点库与当前活跃节点不变**，将错误原因与时间戳写入状态供 Web UI 展示。
3. **容量上限保护**：固定节点池上限 **128–256 条**（单条紧凑 C 结构体约 320 字节，256 条仅约 80 KB），超出部分截断并告警提示。
4. **更新时机**：以 Web 手动点击更新为主，可选「空闲时段自动周期更新（如每 24h 且当前活跃代理连接 ≤ 2 时触发）」，避免高流量吞吐期同时发起 HTTPS 拉取导致内部堆尖峰。

### 4.4 持久化存储划分（NVS vs LittleFS）

| 存储分区 | 建议分区大小 | 存储内容 | 选择理由 |
| :--- | :--- | :--- | :--- |
| **NVS**（Non-Volatile Storage） | 24–32 KB（默认结构） | 上游 STA SSID/密码、SoftAP SSID/密码/`max_connection`、订阅 URL、当前选中节点 ID/哈希、Kill Switch 开关、Web 管理密码哈希 | 键值对结构、掉电原子写入、原生磨损均衡、跨固件升级天然保留。 |
| **LittleFS**（独立的 Flash 分区） | 512 KB – 1 MB | 已解析的精简节点二进制表 `nodes.bin`（或紧凑 JSON）、临时下载槽 `nodes.tmp`、订阅统计缓存 | 支持 POSIX 文件接口与 `rename()` 原子替换，不占用 NVS 宝贵页空间，大列表读写稳定。 |

---

## 5. 配置 UX（AP 侧 Web 管理页 + Captive Portal）

### 5.1 技术架构选型
- **Web 服务端**：使用 ESP-IDF 原生 **`esp_http_server`**（单任务轻量运行，支持 REST API JSON 交互 + 可选单条 WebSocket 推送实时状态，占内部栈仅 ~6–8 KB）。
- **前端形态**：**零构建重依赖的单页应用（原生 HTML + CSS + JS）**，打包时经 `gzip` 压缩为约 **10–25 KB** 直接嵌入固件 `.rodata`（通过 `EMBED_FILES`），浏览器访问即发 `Content-Encoding: gzip`。优点：不依赖额外 SPIFFS 前端零碎文件、响应极快、无版本同步问题。

### 5.2 Captive Portal（强制门户）双态状态机——防断网避坑核心

很多嵌入式路由项目常见的致命体验问题是：**正常上网后仍然全局劫持 DNS，导致 iOS / Android 系统探测认为「当前 Wi-Fi 无互联网连接」而自动弹出提示或直接切回 5G 蜂窝数据**。因此必须严格划分为两态：

1. **配网态（Setup Mode）**：触发条件为「尚未配置 STA」或「STA 连续断线且无可用节点」。
   - 本地 DNS 将所有域名解析指向 `192.168.4.1`。
   - `esp_http_server` 对 iOS (`/hotspot-detect.html`)、Android (`/generate_204`)、Windows (`/connecttest.txt`, `/ncsi.txt`) 的连通性探针返回 `302 Found -> http://192.168.4.1/`，手机连入 SoftAP 后自动弹出配网页面。
2. **正常网关态（Gateway Mode）**：STA 已连接且代理可用。
   - **立即关闭全局 DNS 劫持**，所有外部域名（含系统 Captive 检测域名）正常分配 Fake-IP 并经代理放行，让手机操作系统正确识别「已连接互联网」。
   - 仅将固定本地域名（如 `vpn.local` / `gw.local`）及直连 IP `http://192.168.4.1` 留给 Web 管理页入口。

### 5.3 页面四大核心功能模块

| 模块 | 核心功能要素 |
| :--- | :--- |
| **1. 状态仪表盘** | STA 连接状态与信号强度（RSSI）、当前节点名/协议/TCPing 延迟、SoftAP 在线客户端数、活跃连接数、实时上下行速率、内部 SRAM 与 PSRAM 实时余量水位、**Kill Switch 开关**。 |
| **2. 订阅与节点页** | 订阅 URL 编辑、拉取模式（直连 / 经当前代理）、立即更新按钮与失败报错提示；**本地粘贴 YAML/单条 URI 兜底导入**；节点列表（支持筛选、不支持协议如 REALITY 置灰标注）、一键切换节点、批量 TCPing 延迟测试。 |
| **3. Wi-Fi 设置页** | 一键扫描周边 Wi-Fi 选择上游 STA 并输入密码；配置 SoftAP SSID、WPA2 密码、最大连接数滑块（默认 4，上限 10）。 |
| **4. 系统与安全页** | Web OTA 固件上传升级、实时环形内存日志查看、重启 / 恢复出厂设置、修改管理密码。 |

### 5.4 安全边界
- HTTP 管理接口**严格只监听或校验来自 SoftAP 网段（`192.168.4.0/24`）的请求**，禁止上游 STA 同局域网的其他设备访问配置接口与读取订阅 URL/密码。
- 首次配网引导设置管理后台密码（或生成随机初始管理密码贴在串口日志/首屏），防止同连 SoftAP 的访客修改订阅。

---

## 6. 内存预算（512 KB 内部 SRAM + 8 MB Octal PSRAM 双池拆解）

### 6.1 核心认知：真正紧的是「内部 SRAM」，不是「8 MB PSRAM」
ESP32-S3 虽外挂 8 MB Octal PSRAM（实际可用约 7.8 MB），但 CPU 内部只有 **512 KB SRAM**（加载 Wi-Fi、FreeRTOS 与静态段后，启动可用内部堆仅约 **300–350 KB**）。Wi-Fi 硬件 DMA 描述符、中断处理栈、关键射频缓冲**必须驻留在内部 SRAM**；一旦内部 SRAM 被业务缓冲或 TLS 上下文占满，立刻引发 `LmacRxRingBuf` 耗尽或随机 Panic 重启。

### 6.2 内部 SRAM（~320 KB 可用堆视角）预算表

| 子系统 / 用途 | 预估内部 SRAM 占用 | 关键说明与控制手段 |
| :--- | :--- | :--- |
| **FreeRTOS + ESP-IDF 基础任务** | **~60 – 80 KB** | 含 `wifi`、`tiT` (lwIP)、`sys_evt`、`esp_timer`、IDLE 任务栈及内核数据结构。 |
| **Wi-Fi AP+STA 双接口缓冲**（`max_connection = 4~10`） | **~60 – 90 KB** | 含静态/动态 RX/TX 缓冲（`CONFIG_ESP_WIFI_STATIC_RX_BUFFER_NUM` 等）及最多 10 个 STA 管理控制块。 |
| **lwIP 栈 + DMA pbuf + PCB + NAPT 表** | **~40 – 65 KB** | 调大 `CONFIG_LWIP_MAX_SOCKETS=32` 后 PCB/邮箱开销；可适度开启 lwIP 部分缓存到 SPIRAM。 |
| **硬件 AES-GCM 暂存工作区** | **~8 – 16 KB** | 单个加解密块的分片工作缓冲建议保留在内部 SRAM，避免与 PSRAM Cache 频繁同步导致性能掉速。 |
| **代理事件循环 + DNS + HTTP Server 栈** | **~24 – 36 KB** | **单/少线程事件驱动**（1 个代理转发主任务 ~8 KB + HTTP Server ~8 KB + DNS/控制 ~8 KB）。 |
| **内部 SRAM 峰值合计** | **~192 – 287 KB** | **剩余安全余量：~50 – 120 KB（工程核心红区，必须保留 ≥ 40 KB 防突发）**。 |

### 6.3 8 MB Octal PSRAM（可用 ~7.8 MB）预算表

| 子系统 / 用途 | 预估 PSRAM 占用 | 关键说明与配置开关 |
| :--- | :--- | :--- |
| **并发代理转发数据缓冲** | **~512 KB** | 设最大活跃转发流 **32 条**，每条配 16 KB 双向环形缓冲（8 KB 上行 + 8 KB 下行），使用固定内存池（Slab）防碎片。 |
| **mbedTLS 会话上下文缓冲**<br>（必须开启 `CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC=y`） | • **SS 模式**：**~48 KB**<br>• **VLESS+TLS 模式**：**~960 KB** | SS 模式仅更新订阅时短暂开 1 条 HTTPS；VLESS+TLS 下 20 条并发 TLS 连接 × ~48 KB ≈ 960 KB（内部 SRAM 完全吃不下，**必须放 PSRAM**）。 |
| **节点库缓存 + Fake-IP 表 + 流式解析槽** | **~256 KB** | 256 节点 × 320 B ≈ 80 KB；1024 条 Fake-IP 映射表 × 96 B ≈ 96 KB；订阅流式读取暂存区 ~32 KB。 |
| **HTTP 响应 / 环形日志 / OTA 缓冲** | **~128 KB** | 管理页状态序列化、系统调试日志缓冲。 |
| **PSRAM 峰值合计** | • **SS 模式：~1.0 MB**<br>• **VLESS+TLS：~1.9 MB** | 8 MB Octal PSRAM **余量超过 5.8 MB**，非常充裕。 |

### 6.4 内存架构铁律（防 OOM 与防碎片）
1. **严禁「每连接一线程」模型**：若给 30 条并发连接各自开一个 FreeRTOS 任务（每栈 4–8 KB），瞬间就会吃掉 120–240 KB 内部 SRAM！必须采用 **lwIP Raw `tcp_pcb` 回调 + 非阻塞 Socket `select()` 事件循环**的单/双任务模型。
2. **强制路由大分配到 PSRAM**：在 `sdkconfig.defaults` 开启：
   - `CONFIG_SPIRAM=y`、`CONFIG_SPIRAM_MODE_OCT=y`
   - `CONFIG_SPIRAM_USE_MALLOC=y`、`CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=4096`（仅 ≤4 KB 小对象走内部 SRAM，大缓冲自动溢流到 PSRAM）
   - `CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC=y`
   - 核心缓冲直接用 `heap_caps_malloc(..., MALLOC_CAP_SPIRAM)` 预分配定长池，避免长跑堆碎片。
3. **调高 Socket 上限**：将 `CONFIG_LWIP_MAX_SOCKETS` 从默认 10 调高至 **32–48**（避免多设备同时开网页/App 时因 socket 耗尽触发断流）。

---

## 7. 吞吐估算（2.4 GHz 802.11n 层层折扣与瓶颈定位）

### 7.1 层级折扣估算模型

| 计算层级 | 实际吞吐区间 | 折扣原因与工程依据 |
| :--- | :--- | :--- |
| **基线：ESP32-S3 单模 2.4G 802.11n**（1T1R） | • 理想屏蔽室 TCP：~85–93 Mbps<br>• **真实室内日常环境：~20–30 Mbps** | 2.4 GHz 频段周围 Wi-Fi/蓝牙干扰密集，多以 HT20 运行，真实空口净荷约 20–30 Mbps。 |
| **第一刀：AP+STA 单射频同信道并发**（×0.4 – 0.5） | **~8 – 15 Mbps**（裸 NAPT 直通）<br>*(强干扰环境实测可跌至 3–8 Mbps)* | ESP32-S3 只有一套 2.4G 射频，AP 与 STA **被迫锁定同一信道分时复用**；每个数据包需经过空口两次（终端→AP、STA→路由器）。且 ESP-IDF 默认射频调度中 **STA 优先级高于 AP**，高上行流量会挤压 AP 吞吐。 |
| **第二刀 A：Shadowsocks AEAD (`aes-128/256-gcm`)** | **~3 – 8 Mbps**（单流约 3–6 Mbps） | 透明截获带来「AP 侧 TCP 终结 + lwIP→用户态拷贝 + 硬件 AES-GCM 封装 + STA 侧 TCP 重发」四段开销；参照同芯片硬件加密转发（`esp32_nat_router` WireGuard 5–15 Mbps）打折估算。 |
| **第二刀 B：Shadowsocks (`chacha20-poly1305`)** | **~2 – 4 Mbps** | 无硬件加速，240 MHz Xtensa 软算 ChaCha20+Poly1305 占用可观 CPU 周期。 |
| **第二刀 C：VLESS + TLS / WS+TLS** | **~1 – 3 Mbps** | 每条流均需独立 TLS 加解密与完整握手（单次握手 150–400 ms 阻塞并发体验）；与实测先例 `yanxke`（~1 Mbps）量级一致。 |

> **跨芯片参照**：ESP32-P4 跑有线 WireGuard 可达 **80 Mbps**（dnim.dev），正因为它省去了 2.4G Wi-Fi 单射频同信道折半并独占双核 RISC-V + 有线 MAC；不可将 P4 有线数字套用到 S3 无线中继场景。

### 7.2 瓶颈优先级排序
1. **第一瓶颈：单射频 AP+STA 同信道空口分时（物理硬天花板）**——哪怕加密开销为零，空气介质本身就先砍掉一半以上带宽并拉高抖动。
2. **第二瓶颈：双侧 TCP 终结与内部 SRAM/PSRAM 缓冲拷贝**——ESP32-S3 并非 Linux 零拷贝内核，数据包跨 lwIP 与代理核之间来回拷贝会触及内部内存总线与 CPU 中断开销。
3. **第三瓶颈：非硬件加速加密与频繁 TLS 握手**——大量并发短连接触发 `chacha20` 或 `TLS 1.3` 握手时，240 MHz CPU 容易瞬时打满，导致网页首屏卡顿。

### 7.3 适用场景与未来提速杠杆
- **适合场景**：手机/平板日常网页浏览、即时通讯（微信/TG）、终端 SSH/API 调用、智能家居/IoT 设备（无独立代理客户端）全局出海、单路 480p–720p 流媒体。
- **不适合场景**：多设备并发 4K 视频、大体积系统更新/网盘下载。
- **未来可选硬件提速杠杆**：若将上行从 STA Wi-Fi 改为 **SPI 接口以太网模块（如 W5500，实际 SPI 速率可达 ~15–25 Mbps）**、让 ESP32-S3 专职负责 SoftAP，可消除 2.4G 同信道空口折半，实测吞吐有望提升至 **8–15+ Mbps** 且稳定性显著提高。

---

## 8. 风险矩阵与待主人拍板清单

### 8.1 关键技术风险与缓解措施

| 风险项 | 概率 | 影响 | 缓解措施 |
| :--- | :--- | :--- | :--- |
| **内部 SRAM 耗尽导致 Wi-Fi 断流或 Panic** | 高 | 致命 | 事件驱动单/少线程架构；`CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC=y`；固定缓冲池分配到 PSRAM；监控 `heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)`。 |
| **机场节点全为 VLESS+REALITY / Hysteria2** | 中-高 | 高（无节点可用） | 开工前先核实主人机场的 SS / VLESS-WS-TLS 节点供给情况；必要时做自建轻量 SS 中转或调整方案预期。 |
| **AP+STA 同信道并发断流 / 网页并发打开卡顿** | 中 | 中-高 | 一期阻断 UDP 443（防 QUIC 抢占连接池）；限制单次最大并发流上限（如 32 条）；优选带外置 IPEX 天线开发板改善上行 RSSI。 |
| **Clash YAML 体积过大或格式非标导致解析崩溃** | 中 | 中 | 绝不整份进内存；流式状态机仅解析 `proxies:` 并在 `rules:` 处即停；加单行长度与总节点数硬上限；提供 Base64 URI 与本地粘贴兜底。 |
| **Captive Portal 误触发导致手机自动切回蜂窝网络** | 中 | 中-高 | 严格区分配网态与正常网关态，连网成功后立即撤销全局 DNS 劫持。 |
| **买到假冒/降级非 Octal PSRAM 模组导致启动崩** | 低-中 | 高 | 采购正规厂商模组（如乐鑫原厂 DevKitC-1 或 Seeed 官方板）；M0 启动首测检查 `esp_psram_get_size() == 8MB` 与读写压测。 |

### 8.2 待主人拍板的开放问题清单（7 项）

1. **开发板现状与具体型号选购**：主人手上目前**是否已有 ESP32-S3 开发板**？若需新购，请从以下推荐中拍板：

   | 候选型号 | Flash / PSRAM | 天线与接口特点 | 参考价 | 推荐定位 |
   | :--- | :--- | :--- | :--- | :--- |
   | **ESP32-S3-DevKitC-1-N16R8**（乐鑫原厂 / 官方模组款） | 16 MB Flash<br>8 MB Octal PSRAM | **双 Type-C**（原生 USB-JTAG + 独立 UART 串口），排针全引出，板载 PCB 天线 | ¥25–45 | **开发调试首选**：JTAG/串口免外接调试器，16 MB Flash 足够双 OTA + 大 LittleFS。 |
   | **Seeed Studio XIAO ESP32S3** | 8 MB Flash<br>8 MB Octal PSRAM | 拇指级体积，**标配外置 IPEX Wi-Fi 天线接口** | ¥45–60 | **便携旅行/信号首选**：AP+STA 并发极其吃射频信噪比，外置棒状天线可显著降低丢包与掉速。 |
   | *避坑型号*：Waveshare ESP32-S3-Zero / N8R2 / N16R2 | 仅 2 MB Quad PSRAM (`R2`) | 体积虽小但 PSRAM 缩水 75% | — | **勿买**：不满足「8 MB PSRAM (`R8`)」已拍板要求，后续跑多流 TLS 会受限。 |

2. **现有机场订阅的协议构成**：主人的机场 Clash 订阅中，是否包含可用的 **Shadowsocks AEAD（`aes-128/256-gcm` / `chacha20-poly1305` / `2022`）** 或 **VLESS + WS + TLS** 节点？如果全量是 VLESS+REALITY / Hysteria2，需提前决定是换用兼容机场、还是接受自建轻节点中转。
3. **吞吐心理预期确认**：SS AEAD 约 **3–8 Mbps**、VLESS+TLS 约 **1–3 Mbps** 的现实天花板是否满足核心用途？若需要 20+ Mbps，则本硬件路线不达标，需转向 SPI 以太网上行或换用百兆/千兆 OpenWrt 小路由。
4. **工具链拍板**：是否同意采用 **ESP-IDF 5.x 原生**（放弃纯 Arduino IDE），并在本机通过 `python@3.11` 安装 ESP-IDF v5.3/v5.4 与 `ninja`？
5. **一期分流与防泄漏策略**：一期是否接受 **「全局代理（仅 192.168.4.x 局域网直连）+ Fail-Closed Kill Switch」**，将国内域名/IP 分流规则（轻量白名单）放到二期迭代？
6. **订阅直连拉取环境**：主人的订阅 URL 在家中宽带直连是否能正常下载？是否需要把「Web 页本地上传 YAML / 粘贴单条节点」作为首启标准兜底？
7. **UDP / QUIC 处理策略**：一期是否接受默认阻断 UDP 443（迫使客户端自动降级回 HTTPS/TCP）、仅保 TCP 与 DNS 代理，把通用 UDP / XUDP 放二期？

---

## 9. 里程碑与第一刀（可执行落地路线）

建议采用「先通链路、再切透明、最后接订阅与 UI」的四段式渐进验证，每一步均可在真机用客观指标验收：

### M0：工具链落地与裸板基线（0.5 – 1 天）
- **任务**：本机用 `python3.11` 安装 ESP-IDF 5.3/5.4 + `ninja`；刷入官方 PSRAM + Wi-Fi AP/STA 示例。
- **真机验证**：串口打印确认识别 **8 MB Octal PSRAM**（`esp_psram_get_size()`）、测量空载内部 SRAM 可用堆；开启 AP+STA + lwIP NAPT 直通，用 `iperf3` 测得该板子与当前路由器的裸转发带宽基线（预期 8–15 Mbps）。

### M1（第一刀）：AP + STA + 单硬编码 Shadowsocks 节点透传（2 – 4 天）
拆为两小步降低定位复杂度：
- **M1a（协议核验证）**：在 AP 侧监听显式 SOCKS5 (`192.168.4.1:1080`)，硬编码 1 个机场 SS (`aes-128-gcm`) 节点。电脑连 AP 后用 `curl --socks5 192.168.4.1:1080 https://api.ipify.org` 与大文件下载验证加解密、硬件 AES 加速与内存稳定度。
- **M1b（透明网关闭环）**：接入 `lwIP IP4 Hook` 透明 TCP 截获 + 本地 DNS Fake-IP (`198.18.0.0/15`) + Kill Switch + 阻断 UDP 443。
- **真机验收标准**：
  1. 手机/电脑连入 SoftAP **不做任何代理配置**，访问 `https://api.ipify.org` 返回远端节点出口 IP；
  2. 下载 10 MB 测试文件或跑 `iperf3` 过代理实测 ≥ 3 Mbps（AES-GCM 节点）；
  3. 连续压测 30 分钟，`heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) > 40 KB`，无内存持续下降；
  4. 故意填错节点密码，验证 Fail-Closed 确实阻断外网且不泄漏本机直连 IP。

### M2：订阅流式解析 + 持久化 + Web 管理页（3 – 5 天）
- **任务**：实现流式 Clash YAML（仅读 `proxies:`）+ Base64 URI 解析；接入 NVS（基础配置）+ LittleFS（`nodes.bin` 原子替换）；上线 `esp_http_server` 管理页与双态 Captive Portal；支持节点列表切换、TCPing 测速与直连/代理双路径订阅更新。
- **真机验收标准**：
  1. 导入含数百条规则的真实机场 YAML（300 KB+）不触发 OOM，正确提取节点并忽略不支持项（如 REALITY）；
  2. 断电重启后 Wi-Fi 配置、订阅 URL、当前选中节点均完整恢复；
  3. Web 页面一键切换节点，3 秒内生效且客户端出口 IP 切换成功；
  4. 正常网关态下 iOS/Android 均不误弹「无互联网连接」警告。

### M3：协议扩展与长稳加固（按需排期）
- **任务**：按主人机场需求扩展 **VLESS + TLS / WS+TLS**（开启 mbedTLS PSRAM 分配）、SS-2022、可选 Trojan；接入 Web OTA 升级与基础域名直连白名单分流；执行 4 台并发客户端 24 小时长期拷机验证。
