# 路径对比与设计调整方案（PATH-COMPARISON）

> **决策背景（2026-12-14，item 47）**：
> 1. **板子/硬件**：先给对比再拍板（覆盖 ESP32-S3 板子层与路径/OpenWrt 路由层）；
> 2. **机场订阅节点协议**：不确定，需「拿到订阅再看」；
> 3. **吞吐底线**：**必须稳定达到 20+ Mbps**，若 ESP32-S3 不达标则转 OpenWrt 小路由；
> 4. **工程节奏**：先调整方案再开工（本轮仍只交付评估与调整设计文档，不写固件代码、不开 PR）。
>
> **前序文档**：ESP32-S3 方案细节保留在 [DESIGN-EVALUATION.md](./DESIGN-EVALUATION.md)（本文不动该文档，仅作路径 A 技术基线引用）。

---

## 0. 一句话结论速览

**路径 B（OpenWrt Wi-Fi 6 小路由 + `mihomo`）是唯一同时满足「20+ Mbps 吞吐 + 订阅全协议兼容 + 原生 Wi-Fi 接入」的可行路线。**  
无论纯无线的**路径 A（ESP32-S3 AP+STA，SS ~3–8 Mbps）**，还是加挂有线网口的**中间档 A+（ESP32-S3 + SPI W5500，代理吞吐仅 ~6–12 Mbps）**，均**无法达到 20+ Mbps**；而且转向路径 B 后，「拿到订阅再看」彻底不再构成任何技术风险——市面上几乎所有主流机场协议都能直接运行。

---

## 1. 核心路径横向对比（路径 A vs 中间档 A+ vs 路径 B）

### 1.1 总览对比表

| 评估维度 | 路径 A：ESP32-S3 AP+STA<br>（原生 C/C++ 轻量代理核） | 中间档 A+：ESP32-S3 + SPI W5500<br>（有线上行 + 纯 SoftAP） | **路径 B：OpenWrt 小路由 + `mihomo`**<br>（完整 Clash Meta 生态） |
| :--- | :--- | :--- | :--- |
| **实际出海吞吐**<br>*(门槛：≥ 20 Mbps)* | • SS AEAD：**~3–8 Mbps**<br>• VLESS+TLS：**~1–3 Mbps**<br>❌ **不达标** | • 裸 W5500 SPI TCP 仅 ~10–15 Mbps<br>• 过代理实效：**~6–12 Mbps** (SS) / **~2–5 Mbps** (VLESS+TLS)<br>❌ **仍不达标** | • **MT7981B** (双核 1.3G)：SS/VLESS 多流 **300–500+ Mbps**（单流 80–150 Mbps），Hysteria 2 **150–300 Mbps**<br>• **MT7986A** (四核 2.0G)：SS/VLESS **800–940+ Mbps**，Hysteria 2 **500–900 Mbps**<br>✅ **超额 10×–40× 达标** |
| **Wi-Fi 接入能力** | 单射频 2.4G 802.11n（1T1R），默认 4 台 / 上限 10 台，AP+STA 同信道抢占带宽 | 单射频 2.4G 802.11n（1T1R），不再与 STA 抢信道，仍限于 4–10 台轻量设备 | **双频 Wi-Fi 6 (AX3000/AX6000)**（2.4G 574M + 5G 2402M+），轻松带 30–64+ 设备，支持双 SSID |
| **订阅协议覆盖**<br>*(「拿到订阅再看」风险)* | 一期仅 SS AEAD，二期 VLESS+WS+TLS；**REALITY / Hysteria2 / TUIC 极高难度或不可行**（⚠️ 踩雷风险高） | 同路径 A，仍受限于 ESP-IDF 与 mbedTLS（⚠️ 踩雷风险高） | **`mihomo` 全生态原生通吃**：SS / SS-2022 / VLESS / **XTLS-Reality** / Vision / **Hysteria 2** / TUIC / Trojan / VMess / WireGuard（✅ **零协议风险**） |
| **功耗 / 体积 / 噪音** | USB 5V，**~0.5–1.5 W**；拇指/卡片大小；无风扇零噪音 | USB 5V，**~1.5–2.5 W**；开发板+外挂模块+跳线；无风扇零噪音 | • **便携路由**：USB-C 5V/3A，尺寸约 120×83×30 mm；Cudy TR3000 ~4.2–11.5 W **无风扇**；GL-MT3000 ~2.6–8 W **内置温控微风扇**（低载停转）<br>• **桌面路由**：12V DC，~6–14 W，**无风扇零噪音** |
| **国内参考硬件价** | **¥25 – ¥60**（裸板）<br>*(加外壳/天线 ¥40–90)* | **¥50 – ¥90**（S3 板 + W5500 模块 + 线材外壳） | • 性价比段：**¥130 – ¥260**（Cudy TR3000 活动价 / 二手红米 AX6000）<br>• 便携省心：**¥499 – ¥559**（GL-MT3000）<br>• 桌面旗舰：**¥750 – ¥950**（GL-MT6000） |
| **配置 / 维护 / OTA** | 全部自研（lwIP Hook、协议核、防 SRAM 碎片、Web UI、OTA），开发排错周期数周 | 同路径 A，外加 SPI 时序与接线稳定性维护 | **OpenWrt 成熟生态**：`LuCI` + `Nikki`/`ShellCrash`、`zashboard` 面板、cron 定时更新、配置一键备份、`sysupgrade` 升级 |
| **扩展性** | 极受限（无 AdGuardHome、无复杂国内外分流、不能开双 SSID） | 仍受限于 512 KB 内部 SRAM | **天然强**：国内外智能分流、多 SSID（出国/直连分离）、AdGuardHome 去广告、SmartDNS、Tailscale/WG 回连、USB 挂载 |

### 1.2 关键维度深度拆解与实据核实

#### ① 吞吐实据：为什么路径 B 达标而「中间档 A+」仍不达标？
- **中间档 A+（ESP32-S3 + SPI W5500 以太网上行）上限实测证伪**：
  - ESP32-S3 芯片本身**没有原生以太网 MAC**（不像原版 ESP32 可走 RMII 直连 PHY 跑到 30–60+ Mbps）。外接 W5500 必须走 SPI 总线（工程稳定极限通常在 40 MHz）。
  - 根据 ESP-IDF 官方论坛与社区针对 ESP32-S3 + W5500 的标准 `lwIP MACRAW` 模式 iPerf 基准测试：**裸 TCP 吞吐仅约 Rx 10–14 Mbps / Tx 12–15 Mbps，UDP 约 16–18 Mbps**。
  - *(注：网络偶见「W5500 跑 ~35 Mbps」的数据，前提是完全绕过 `lwIP` 改用 W5500 芯片内置的 8 个硬件 TCP Offload Socket，这无法与 ESP32 SoftAP + 透明代理/NAT 转发栈兼容。)*
  - 在 `10–15 Mbps` 裸有线上行天花板之上，数据包还要经过 **2.4G SoftAP 无线收发 + lwIP→用户态拷贝 + 代理加密封装**，最终有效出海吞吐只能落在 **~6–12 Mbps（SS AEAD）** 或 **~2–5 Mbps（VLESS+TLS）**——**依然达不到 20+ Mbps 的硬指标**。
- **路径 B（OpenWrt + mihomo）实测性能依据**：
  - 在 OpenWrt 上运行 `mihomo`（TUN 或 `nftables TProxy` 模式）会绕过联发科芯片自带的硬件 NAT（PPE / Flow Offload），代理吞吐**取决于 CPU 纯算力**：
  - **MT7981B（双核 Cortex-A53 @ 1.3 GHz，代表机型 GL-MT3000 / Cudy TR3000）**：OpenWrt/GitHub 社区实测 `mihomo` 下常规节点（SS / SS-2022 / VLESS）**多线程总吞吐约 300–500+ Mbps，单连接瓶颈约 80–150 Mbps**；高 CPU 开销的 UDP 协议（**Hysteria 2 / TUIC**）**实测上限约 150–300 Mbps**（单核打满前）。
  - **MT7986A（四核 Cortex-A53 @ 2.0 GHz，代表机型红米 AX6000 / GL-MT6000）**：实测 `mihomo` 下 SS / VLESS 等常规节点可轻松跑出 **800–940+ Mbps（跑满千兆宽带）**，即使重负载 **Hysteria 2 也可达 500–900 Mbps**。
  - 若是接入上行 Wi-Fi 中继（WWAN）+ 本机 AP 转发，Wi-Fi 6 双频并发（例如 5G 接上游、2.4G 或双频 AP 带下游，或 160 MHz/80 MHz 高带宽信道）在实际家庭环境中仍能稳定提供 **100–300+ Mbps** 出海速度，远超 20+ Mbps 门槛。

#### ② 订阅协议覆盖：消除「拿到订阅再看」的不确定性
- 如果留在路径 A/A+，当前已知绝大多数新开/中高端机场订阅已全面转向 **VLESS + XTLS-Reality** 与 **Hysteria 2**（甚至仅保留少量老 SS 中转）。一旦主人拿到订阅后发现没有标准 SS AEAD 或 VLESS-WS-TLS，ESP32-S3 方案需要数周重做 uTLS/QUIC 适配甚至彻底无解。
- 转向路径 B 后，直接运行上游 `mihomo`（Meta 内核），无论是传统 `SS / Trojan / VMess`，还是新一代 `VLESS + Reality / Vision`、`Hysteria 2`、`TUIC`、`WireGuard`、`Snell` 乃至机场复杂的分流规则集与 `url-test` 自动测速故障转移，**全部开箱即用，彻底解耦「选型」与「机场内容」的依赖**。

#### ③ 维护、功耗与扩展性的客观取舍
- **ESP32-S3 唯一的不可替代优势**在于「极致功耗（~1 W）与极小裸板尺寸/成本（¥25–60）」——只适合装进设备外壳做专用单任务 IoT 节点。
- 作为给人用的日常 Wi-Fi VPN 网关，**OpenWrt 路由在所有维度上碾压 ESP32**：双频 Wi-Fi 6 穿墙与抗干扰、无内存红区、稳定数月不宕机、`cron` 自动定时拉取订阅、同时开「出国 SSID」和「国内直连 SSID」、挂 `AdGuardHome` / `SmartDNS` 去广告与防 DNS 泄漏，成本最低仅需 **¥130–260**。

---

## 2. 两层硬件候选对比

### 2.1 第一层：ESP32-S3 板子对比（路径 A 留存参考）

*(整合自 [DESIGN-EVALUATION.md §8.2](./DESIGN-EVALUATION.md)，仅当未来有低功耗、≤ 8 Mbps 专用场景时才考虑)*

| 候选板型 | Flash / PSRAM | 天线与接口特点 | 参考价 | 评价 |
| :--- | :--- | :--- | :--- | :--- |
| **ESP32-S3-DevKitC-1-N16R8** | 16 MB Flash<br>8 MB Octal PSRAM | **双 Type-C**（原生 USB-JTAG + 独立 UART），板载 PCB 天线 | ¥25–45 | 开发调试最方便，16 MB Flash 够双 OTA + LittleFS，但板载天线 AP+STA 信号一般。 |
| **Seeed Studio XIAO ESP32S3** | 8 MB Flash<br>8 MB Octal PSRAM | 拇指级体积，**标配外置 IPEX Wi-Fi 天线口** | ¥45–60 | AP+STA 并发极其吃射频信噪比，外接棒状天线可显著改善丢包。 |
| *避坑型号*：Waveshare ESP32-S3-Zero / N8R2 / N16R2 | 仅 2 MB Quad PSRAM (`R2`) | 体积小但 PSRAM 缩水 75% | — | **勿买**：不满足 8 MB PSRAM (`R8`)，多流 TLS 极易爆内存。 |

---

### 2.2 第二层：OpenWrt 小路由候选对比（路径 B 落地选型）

筛选 4 款**自带 Wi-Fi 6**、国内可方便购买、且社区 `mihomo` 生态最成熟的代表型号：

| 型号 | 定位 | SoC | RAM / Flash | 无线与网口 | 尺寸 / 供电 / 功耗 / 噪音 | 国内现价与渠道 | `mihomo` 兼容与部署方式 |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **GL.iNet GL-MT3000**<br>*(Beryl AX)* | **便携旅行省心首选** | MediaTek **MT7981B**<br>双核 A53 @ 1.3 GHz | **512 MB** DDR4<br>**256 MB** NAND | Wi-Fi 6 AX3000<br>(2.4G 574M + 5G 2402M)<br>1×2.5G WAN + 1×1G LAN + USB 3.0 | 120×83×34 mm (196 g)<br>USB-C 5V/3A<br>待机 ~2.6W / 日常 ~3.3–5W / 峰值 <8W<br>**内置温控微风扇**（低载停转静音，>76°C 起转） | **¥499 – ¥559**<br>（京东/淘宝官方全新现货） | **最灵活省心**：<br>① **免刷机**：原厂固件本身基于 OpenWrt 且中继/酒店认证 UI 极好，开 SSH 一键装 **ShellCrash** 即跑 `mihomo`；<br>② **刷纯净 OpenWrt 23.05/24.10 或 ImmortalWrt**：`opkg`/传 `.ipk` 装 **`Nikki`** 或 `OpenClash`。 |
| **Cudy TR3000** | **便携性价比首选** | MediaTek **MT7981B**<br>双核 A53 @ 1.3 GHz | **512 MB** DDR3 *(注意核实)*<br>128 MB NAND | Wi-Fi 6 AX3000<br>1×2.5G WAN + 1×1G LAN + USB 3.0 | 118×80×27.5 mm<br>USB-C 5V/3A<br>待机 ~4.2W / 峰值 ~11.5W<br>**无风扇完全静音** | 常态标价 ¥260–370<br>**促销好价 ¥130 – ¥180**<br>（淘宝/拼多多/京东） | 需刷入 **OpenWrt / ImmortalWrt** 后安装 **`Nikki`** / `OpenClash` / `ShellCrash`。<br>**避坑提醒**：Cudy 后期部分批次更换过 Flash 芯片，且早/外版偶有低内存版本——下单前务必向卖家确认 **512 MB RAM** 并核对 OpenWrt Wiki 对应批次防砖说明。 |
| **红米 Redmi AX6000** | **桌面千兆性价比神机** | MediaTek **MT7986AV**<br>四核 A53 @ 2.0 GHz | **512 MB** RAM<br>128 MB NAND | Wi-Fi 6 AX6000 (4×4)<br>4×1G 自适应网口 | 标准家用 4 天线路由<br>12V DC<br>待机 ~6–9W / 满载 ~10–12W<br>**无风扇完全静音** | **¥180 – ¥260**<br>（已停产，闲鱼二手/库存充足） | 免拆机降级开启 SSH → 刷 U-Boot → 刷入 **OpenWrt 官方主线 / ImmortalWrt**（可用 Firmware Selector 在线定制内置包，或装 `Nikki` / `OpenClash` `.ipk`）。性能可**跑满千兆**且无恶性换芯背刺。 |
| **GL.iNet GL-MT6000**<br>*(Flint 2)* | **桌面一步到位旗舰** | MediaTek **MT7986A**<br>四核 A53 @ 2.0 GHz | **1 GB** RAM<br>**8 GB** eMMC | Wi-Fi 6 AX6000<br>**2×2.5G** + 4×1G + USB 3.0 | 标准桌面多天线路由<br>12V DC<br>待机 ~6–9W / 满载 ~10–14W<br>**无风扇完全静音** | 京东促销 **¥750 – ¥850**<br>（日常 ¥900–988；闲鱼 ¥600–760） | 原厂定制 OpenWrt 直接装 `ShellCrash`，或刷官方 OpenWrt / ImmortalWrt + **`Nikki` / `OpenClash`**。1 GB RAM + 8 GB eMMC 可随心挂大规则、Docker 与 AdGuardHome。 |

### 2.3 其他常见候选排查与排雷（为什么不主推它们）

1. **小米 AX3000T（⚠️ 硬件换芯重灾区，慎买）**：早期 V1/V2 是联发科 MT7981B + 256 MB RAM（二手 ¥110–150，256 MB 跑 OpenClash 容易 OOM 只能用 Nikki/ShellCrash），但**后期 V3 悄悄换成高通 IPQ5018/IPQ5000 方案，无法刷 OpenWrt**，极易踩雷。
2. **运营商定制捡漏机（CMCC RAX3000M 等）**：二手 ¥100–150 可拿 MT7981B + 512 MB RAM（RAX3000M 算力版带 64 GB eMMC），但存在算力版/普通版/NAND/eMMC 混发与无保修问题，折腾门槛高于 Cudy TR3000 和红米 AX6000。
3. **无内置 Wi-Fi 软路由对照（NanoPi R2S / R4S、x86 J4125）**：
   - **NanoPi R2S**（RK3328 四核 A53，1 GB RAM，¥120–200，2–3 W）：第二个千兆口是 USB 3.0 转出，吞吐上限 ~300 Mbps；**无 Wi-Fi**。
   - **NanoPi R4S**（RK3399 六核，1/4 GB RAM，¥250–350，3–5 W）：原生双千兆稳跑千兆代理，发热较高需散热片/小风扇；**无 Wi-Fi**。
   - **Intel J4125 迷你主机**（x86 四核，2–4×2.5G 网口，¥350–600，8–12 W，可装 PVE/OpenWrt）：生态最强、可跑 All-in-One；**无 Wi-Fi**。
   - **共同排除原因**：以上三者均**没有内置 Wi-Fi AP**，无法满足主人「路由器自带 Wi-Fi 口给设备接入」的独立网关形态；若再外挂一台 AP，体积、电源线和总预算都会翻倍。仅当家里已有现成 AP 且只需一台纯有线主/旁路由时才考虑它们。

### 2.4 OpenWrt 上运行 `mihomo` 的三种前端/管理模式对比

| 方案 | 形态与底层依赖 | 内存额外开销 | 上手与维护体验 | 推荐定位 |
| :--- | :--- | :--- | :--- | :--- |
| **`Nikki`**<br>*(原 `openwrt-mihomo`)* | 现代 OpenWrt LuCI 插件，原生适配 OpenWrt 23.05/24.10 **`nftables`** | **极低**（无 Ruby，外壳几乎零常驻开销；mihomo 核心起跳 30–60 MB，日常 80–150 MB） | 清爽直观，配置项与上游 mihomo 一一对应，断流少 | **主力推荐**（刷了标准 OpenWrt/ImmortalWrt 的设备首选） |
| **`ShellCrash`** | 纯 Shell 脚本守护 + 浏览器静态面板（`zashboard` / `metacubexd`） | **最低**（不跑 LuCI 后台渲染） | **支持 GL.iNet 原厂固件免刷机安装**；SSH 一键脚本向导 | **免刷机 / 低内存设备首选**（如 GL-MT3000 保留原厂中继 UI） |
| **`OpenClash`** | 老牌全功能 LuCI 插件，深度依赖 **`Ruby`** + `dnsmasq-full` | **高**（Ruby 解析规则覆写会额外吃掉 **50–100 MB** 内存与启动尖峰） | 选项极多，老用户熟悉，但低内存易爆且新 `nftables` 适配较重 | 仅推荐 ≥ 512 MB RAM 且必须复用历史 OpenClash 复杂覆写的玩家 |

---

## 3. 调整结论与路径 B 新设计简要提纲

### 3.1 最终路线结论
- **正式切换至路径 B（OpenWrt Wi-Fi 6 小路由 + `mihomo`）**，放弃 ESP32-S3（路径 A 与 A+ 均不达 20+ Mbps 且协议覆盖存在致命缺口）。
- **对应三个场景的机型拍板建议**：
  1. **便携差旅 / 酒店 Wi-Fi 中继 / 最省心**：**GL.iNet GL-MT3000**（¥499–559，保留原厂系统装 `ShellCrash` 或刷 OpenWrt 装 `Nikki`）。
  2. **便携移动 / 极致静音无风扇 / 预算 ¥150 档**：**Cudy TR3000（确认 512 MB 版）**（活动价 ¥130–180，刷 OpenWrt + `Nikki`）。
  3. **固定放家里或工位 / 极致性价比满千兆 / 强穿墙**：**红米 AX6000**（二手 ¥180–260，刷 OpenWrt/ImmortalWrt + `Nikki`）。

### 3.2 路径 B 新设计简要提纲（提纲级）

#### ① 数据与控制架构简图

```mermaid
flowchart LR
    subgraph Clients["接入终端 (手机 / 电脑 / IoT)"]
        DEV1["科学上网设备 (5G/2.4G Wi-Fi 6)"]
        DEV2["国内直连设备 (可选独立直连 SSID)"]
    end

    subgraph OpenWrtRouter["OpenWrt 路由器 (MT7981B / MT7986A + 512MB~1GB RAM)"]
        AP["Wi-Fi 6 AP (支持单 SSID 智能分流 或 双 SSID)"]
        NFT["Linux nftables (TProxy / TUN 透明接管 + Kill Switch)"]
        MIHOMO["mihomo 核心 (Fake-IP DNS + 全协议 + 国内外分流)"]
        UX["管理面: LuCI (Nikki) + zashboard 节点切换页"]
        UPLINK["上行接口: 有线 WAN 或 无线 WWAN 中继"]

        DEV1 --> AP
        DEV2 --> AP
        AP -->|"LAN / 策略路由"| NFT
        NFT <-->|"全协议加解密"| MIHOMO
        MIHOMO -->|"Proxy 出海 / Direct 直连"| UPLINK
        UX <-->|"配置 / 订阅定时更新 / 测速"| MIHOMO
    end

    UPLINK -->|"光猫 / 上游 Wi-Fi"| INET["机场节点 (SS / VLESS / REALITY / Hysteria2)"]
```

#### ② 与原 ESP32 设计的核心架构差异（减法远大于加法）

| 原 ESP32-S3 方案的复杂痛点 | 切换路径 B 后的状态 |
| :--- | :--- |
| 512 KB 内部 SRAM 红区、禁用每连接线程、Slab 防碎片 | **彻底消失**：512 MB–1 GB RAM 放大千倍，内核并发绰绰有余。 |
| 手写 lwIP `IP4_INPUT/ROUTE` Hook 透明截获与 `tcp_pcb` 桥接 | **彻底消失**：使用 Linux 原生 `nftables TProxy` 或 `TUN` 接管。 |
| 手写 C/C++ SS AEAD / VLESS / mbedTLS PSRAM 代理核 | **彻底消失**：直接部署官方 `mihomo` 二进制，通吃全生态。 |
| 手写流式 Clash YAML 裁剪解析器 + LittleFS 原子替换 | **彻底消失**：`mihomo` 原生加载完整 YAML、规则集与定时拉取。 |
| 手写双态 Captive Portal + 内嵌 gzip 前端 + Web OTA | **彻底消失**：OpenWrt 原生 `LuCI` + `sysupgrade` + `zashboard`。 |
| **新的仓库工程重心** | 从「写嵌入式 C 固件」转为 **「配置即代码（IaC）+ 自动化部署脚本」**：固化软件包清单、网络/`uci` 双 SSID 模板、`mihomo` 安全基线配置（DNS 防泄漏、Kill Switch、自动更新）、一键安装与导出备份脚本。 |

#### ③ 配置 UX 选型：LuCI 现成方案 vs 自写页面
- **一期直接用现成 `LuCI (Nikki)` + `zashboard` / `metacubexd`**：零前端开发工作量，手机/电脑连上 Wi-Fi 后访问 `http://192.168.1.1`（或管理端口）即可完成填订阅 URL、手动/定时更新、延迟测速、切换节点、看实时速率。
- **二期可选极简封装**：仅当确实需要给完全不懂技术的家人做「只有一个大按钮选国家」的页面时，再挂一个调用 `mihomo` REST API (`:9090`) 与 OpenWrt `ubus` 的轻量静态单页，不重造底层逻辑。

#### ④ 调整后的里程碑草案（预计 1–2 天出可用成品）
- **M0 硬件就绪与基线连通（0.5 天）**：拍板下单路由 → 刷入 OpenWrt 24.10 / ImmortalWrt（若选 GL-MT3000 也可保留原厂）→ 配通 WAN / WWAN 中继上行与 Wi-Fi 6 AP，记录裸网测速基线。
- **M1 代理闭环与 20+ Mbps 实测验收（0.5 天）**：部署 `Nikki`（或 `ShellCrash`）+ `mihomo` → 填入拿到的机场订阅 → 实测节点切换、DNS 防泄漏与 Speedtest 吞吐（验收稳定 **> 20 Mbps**）。
- **M2 仓库配置自动化沉淀（1 天）**：将 `uci` 配置、防火墙 Kill Switch、`mihomo` 覆写模板与一键初始化/备份脚本提交进 git 仓库，做到重置路由后可快速一键还原。
- **M3 可选增强（按需）**：双 SSID 物理隔离（出国口 / 国内直连口）、`AdGuardHome` 去广告、WireGuard/Tailscale 异地安全回连。

### 3.3 待主人最终拍板的 4 个问题
1. **机型拍板**：偏向**便携 USB-C**（GL-MT3000 ¥499–559 省心 vs Cudy TR3000 ¥130–180 无风扇性价比）还是**家用固定强信号满千兆**（红米 AX6000 二手 ¥180–260 无风扇 vs GL-MT6000 ¥750–850）？
2. **上行使用场景**：以**接网线（有线 WAN）**为主，还是频繁**无线中继（酒店/公共/他处 Wi-Fi 上行）**？（若经常无线中继，GL-MT3000 原厂自带 Wi-Fi 中继管理体验明显更优。）
3. **配置 UI 偏好**：一期直接用现成 **LuCI (`Nikki`) + `zashboard` 面板**，还是后续需要叠加一个极简自定义页面？
4. **仓库延续方式**：路线转向 OpenWrt 后，继续沿用 `esp32-vpn` 仓库沉淀脚本与配置文档，还是重命名/另建仓库？
