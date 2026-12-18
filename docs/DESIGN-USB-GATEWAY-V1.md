# ESP32 VPN 中继 · 电脑 USB 网关场景 V1 设计

> item 117 更新了 V1 网络方案。USB NCM 两端静态配置，板子 `192.168.88.1/24` 经主机 `192.168.88.2` 出网。STA 只为局域网提供网页与代理，AP 保留设置门户。主机按需开启应用代理。以[主机设置](HOST-SETUP.md)为准。
> item 128 更新了按钮与屏幕方案：板载按钮仅保留硬件功能（BOOT = 复位/上电进 ROM 下载模式，RESET = 硬件复位），LCD 固定单状态页（`PAGE_STATUS`），节点列表与切换继续走网页与 `/api/nodes`。
> 后续已按 [CN-only GEOIP 设计](DESIGN-GEOIP-CN.md) 落地 `GEOIP,CN,DIRECT`（内置 CN 二分表兜底 + USB-NCM `/www/geoip.blob` 下载覆盖 + 懒 DNS 缓存）。

> 短设计。方案于 2026-12-15 在 Orca chat 经主人四问一答澄清 + 批准。
> 上游文档:`DESIGN-EVALUATION.md`(§3 协议锁定、§4 订阅解析、§5 开口)、`PATH-COMPARISON.md`(路径对比存档)。
> 实施计划:`PLAN-USB-GATEWAY-V1.md`。

## Intent and why

主人的场景:硬件插电脑(USB)→ 先配置主机共享网络并打开板子网页 → 之后电脑经硬件的 VPN 出网。
VPN 客户端与订阅状态都活在硬件里;电脑不装 VPN 客户端,插上就有网。
为什么:电脑侧零配置、订阅与节点选择集中在硬件,换电脑不用重配。

## Goals / non-goals

**Goals**
- USB gadget 网卡 + 供电一根线(macOS 零驱动);
- 电脑系统代理指向硬件 :1080,认代理的 App 走硬件的 Shadowsocks VPN;
- 配置页收机场订阅链接,硬件解析 SS AEAD 节点,可选节点;
- 规则路由:DOMAIN-SUFFIX / DOMAIN-KEYWORD / DOMAIN / MATCH 逐连接判 SS 或直连,直连域名不包 SS;
- 屏幕:LVGL 固定单状态页/诊断屏(`PAGE_STATUS`,只读展示);节点与 Wi-Fi 选择统一走网页与 `/api/nodes`;
- AP 配置态 + STA 局域网服务态双态机,STA 失败回退 AP;
- 板子 = 微雪 ESP32-S3-LCD-1.47(已拍板购买;ESP32-S3R8,16 MB flash + 8 MB PSRAM;USB-A 公头 stick 形态,C-only Mac 需 A 公转 C 线/转接头)。

**Non-goals**
- 透明网关 / NAT / 默认路由争夺(代理模式不需要);
- 只认 UDP 的 App 不走 VPN(接受);
- >8 Mbps 吞吐(接受天花板,轻用为主);
- OpenWrt 路径(PATH-COMPARISON 已存档,不重开)。

## Constraints

- 硬件:微雪 ESP32-S3-LCD-1.47,USB-A 公头(stick),16 MB flash + 8 MB PSRAM,板载陶瓷天线;USB 口为 S3 原生全速 USB(D+/D- 直连 GPIO19/20,无串口桥接),gadget 与烧录同口;BOOT/RESET 板载(仅保留硬件功能:BOOT = 复位/上电进 ROM 下载模式,RESET = 硬件复位)。LCD 进 V1(Task 9 固定单状态页 `PAGE_STATUS`);TF/RGB V1 不用(M3 日志盘候选)。板子资料:wiki https://docs.waveshare.net/ESP32-S3-LCD-1.47/ ;官方示例仓库 github.com/waveshareteam/ESP32-S3-LCD-1.47(ESP-IDF v5.5.6 / v6.1.1 验证过,USB 直连烧录)。
- ESP-IDF ≥ 5.3 LTS,target `esp32s3`。
- 协议一期锁定 Shadowsocks AEAD:`aes-128-gcm` / `aes-256-gcm`(硬件 AES 加速)+ `chacha20-poly1305` 兼容;SS-2022 预留(DESIGN-EVALUATION §3)。
- 吞吐天花板 3–8 Mbps(代理 CPU),主人已拍板接受。
- macOS 宿主:NCM/ECM 原生驱动 → USB class 选 NCM。
- 屏幕/UI:LVGL(component manager,主版本跟官方示例仓库);UI task 钉一核、代理钉另一核;固定单状态页(`PAGE_STATUS`)≤1 Hz 文本刷新,无连续动画;按钮仅保留硬件功能——BOOT(GPIO0)= 复位/上电进 ROM 下载模式,RESET = 硬件复位(固件不读 GPIO0,无翻页/确认菜单);QR 配置入口、流量图、规则视图 → M3。

## Approaches(锁定的四条 + 出局理由)

| 决策 | 锁定 | 出局 | 为什么 |
|---|---|---|---|
| 流量形状 | 电脑系统代理 → 硬件 :1080 | 透明网关;混合路由 | 透明网关要 NAT+redirect,S3 上活多且 UDP/QUIC 更难;代理模式硬件最轻 |
| 配置内容 | 订阅链接,硬件解析 | 手填单服务器 | 主人选订阅;手填留作 M3 兜底 |
| 板子 | 买 微雪 ESP32-S3-LCD-1.47 | XIAO ESP32S3;手上板子;OpenWrt | 16 MB flash 余量 + M3 状态屏硬件基础;XIAO 更便宜但 8 MB flash 无余量 |
| USB class | NCM device(tusb) | RNDIS | macOS 对 NCM/ECM 原生驱动,RNDIS 要装驱动;ECM 留 sdkconfig 回退位 |
| 规则路由 | :1080 握手后逐连接 routing_eval(字符串匹配) | 透明网关全包匹配;v1 geoip | hostname 就在 CONNECT/SOCKS5 握手里;geoip 查表重一档,M3 |
| 屏幕 | LVGL 固定单状态页(`PAGE_STATUS`)+ 网页 `/api/nodes` 选节点/STA | BOOT 翻页/确认菜单;完整 HMI;全推迟 M3 | LVGL 依赖官方示例现成;16 MB flash 有余量;UI 钉核护住代理吞吐;板载 BOOT/RESET 专职硬件下载与复位,交互全归网页 |

## 我的裁量(builder's calls,可纠正)

- 代理口 = HTTP CONNECT + SOCKS5 双开,同一 :1080;
- 订阅解析 fixtures 进 `tests/fixtures/`,硬件经 USB 主机共享网络拉订阅 URL;
- STA 连接失败 15 s 超时 → 回退 AP 态 + 错误页;
- 规则子集 v1:`DOMAIN_SUFFIX` / `DOMAIN_KEYWORD` / `DOMAIN` / `MATCH`;hostname 大小写不敏感;**空规则 = 全 PROXY**(保持 Task 4 行为);规则存 NVS `vpn.rules`,配置页文本框编辑。
- SS 核自研 ~400–600 行 C(§3 已估),不依赖社区 port;
- 屏幕页面 = 固定单状态页 `PAGE_STATUS`(含状态/uptime、1 Hz 速率卡、节点名+国旗标/RTT/出口、USB 网关地址、Wi-Fi 状态/SSID/IP 与 last error,不含翻页/确认菜单);节点列表与切换入口固定在网页与 `/api/nodes`;QR 与流量图不进 V1;
- 订阅无 SS 节点 → 解析返回空列表 + 配置页明示错误(换机场或自建轻节点,§5 开口,链接到手再定)。

## Milestones(对应 PLAN 的 Task)

- **M0**:NCM gadget 在 Mac 起接口、可 ping(Task 1–2);
- **M1**:SS AEAD 核 + 代理口,电脑设代理实测吞吐 ≥3 Mbps(Task 3–4);
- **M2**:配置页 + 订阅解析 + 节点切换 + 持久化 + AP/STA 双态机 + 规则路由 + 单页状态屏(Task 5–9;item 128 按钮硬件化后移除单键菜单);
- **M3(可选 backlog)**:双上行 failover、Web OTA、手填兜底、chacha20 全矩阵、QR 配置入口、流量图/规则视图、完整 HMI。
