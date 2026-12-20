# RESEARCH:Clash 系对照与收敛结论(零配置 USB VPN)

日期:2026-12-19 · 基线:main = `e2735b1`(PR #4)· 状态:收敛,无新改动

## 问题陈述
裸 Windows/mac/linux 新机器插板即用,且 egress 两档(host / wifi)都不要求主机侧配置(豁免:设系统代理)。
历史痛点:host 档上游包 src 192.168.88.x,路由器无回程路由 → 裸机上游死;NAT(WinNAT/ICS)或路由器路由或板子自兜底,三选一。

## Clash / mihomo / sing-box 对照
### 回程与拓扑
- TUN 模式在主机内终结 L3:guest 网段(含 fake-ip 198.18/16)**从不上物理线**;mihomo 用主机物理 IP 重新发起上游 → 回程天然成立。allow-lan 共享同构。
- Linux 用策略路由导流(`ip rule`:DNS `suppress_prefixlength`、per-uid 表)与 auto-route 写路由表,而非依赖 NAT。
- 规范结论:**重新发起点必须落在与物理线同一 L3 边界**。映射到本板三个拓扑:
  1. WinNAT(`EspNat 192.168.88.0/24`)= 把重新发起点搬到主机边;
  2. 路由器静态路由 `192.168.88.0/24 → <主机 LAN IP>` + `IPEnableRouter=1` = 教路由器认 guest 网段(每台机器一条,不零配置);
  3. STA 兜底(PR #4)= 板子用自己线内原生网段重新发起(= 「无线网卡 dongle」语义)。
- ICS 亦 NAT 且劫持 137.x;桥接不改路由器掩码(/24 下 88.1 仍 off-link)→ 均否。

### 新机器零配置
- 系统代理 = 注册表/`networksetup` 写一行,「礼貌建议」,不读代理的 app 漏;TUN = 全覆盖(含 UDP)但要权限:Windows wintun 驱动 + 管理员或服务模式,Verge Rev 首跑 self-install;macOS 内核 utun 无驱动;Linux tun + cap/route。
- 本板:Windows **MS OS 2.0 WINNCM 真免驱**(优于 clash 系 wintun+service)、macOS/Linux 内核自带;唯一手动步 = 系统代理 `192.168.88.1:1080`,落在豁免内。

### 出口选型与兜底
- `fallback`:按优先级,主路死才切;`url-test`:最低延迟(halving 移动平均 + tolerance 迟滞)懒重选,**pin 到成员死、不回切**;`load-balance`:分流。sing-box:url=generate_204、interval 3m、tolerance 50ms、idle_timeout 30m、`interrupt_exist_connections`。
- 本板(PR #4):HOST_FIRST → 连接级 2.5s 快速失败 → STA 兜底 latch → 60s 探针 + 2 次确认**回切**。= fallback + 带回切;分歧有意(bench 语义:NAT 删了要跑、加回要回);防抖靠 2-confirm 迟滞;健康判定二值(连接成功)而非延迟 → 比 url-test 更不抖。
- 存量连接留在旧路 ≈ 不开 `interrupt_exist_connections` ✓。

## 收敛结论:板子 = 一只 USB 无线网卡 dongle
新 Windows 机器插上直接用 ≡ 把板子当无线网卡:
1. **免驱枚举**:WINNCM/cdc-ncm/无驱动三系统一致,Windows 出 `UsbNcm` NIC;
2. **板子发地址**:dhcps 给主机 `.2`(= 路由器发地址的角色);
3. **上游 = 板子自己的 radio**:已存 2.4G SSID 存于板子 NVS,与主机无关 → 任何机器零配置;
4. **host 档只是优化**:有 NAT 时上游钉在主机网;裸机自动退化回 dongle 语义(STA 兜底)。
与真无线网卡的差别(诚实列出):
- 板子**不是默认网关**:链路终结在代理(port 1080 SOCKS5/HTTP/CONNECT + 网页门户),不承载全 IP 流量;不读代理的 app(游戏/部分 CLI)仍走机器自己的网 —— 即 Clash「系统代理模式」语义,而非 TUN 全覆盖;
- 机器通常有自己的 Wi-Fi/以太网,默认路由留在本机 NIC;板的价值 = VPN 中继链路,不是唯一出口。

## Backlog（2026-12-20）
- [x] 探针记 host/STA 双路 RTT,双活时选快者(url-test 味道)→ PR #6 `7afe720`(50 ms 容差);
- [x] 换路时打断存量连接(interrupt_exist_connections 语义)→ PR #6 `7afe720`(双端 shutdown + `relay close on switch` 日志);
- [x] 代理口服务自家门户 → PR #7 `96af7f7`(`local_portal.c` 经 httpd_queue_work 直服;浏览器 bypass 仍可留作 LAN 加速);
- [x] macOS / Linux 硬件格复跑 → **主人自测**(mac 预期:boot 字面 IP 探测败于 mac 默认不转发 → 判 wifi,记录实际行为即可,不算回归);
- [x] 路由器静态路由变体 → **不计入必要测试**(2026-12-20 主人:路由器不可控、无管理员入口;拓扑②挂起,三拓扑对照表与代价记账仍在上方,日后拿到路由器权限再补实测)。
- [x] 浏览器退出后 proxy 短时 failed 已复现，见[空预连接收尾归因](PLAN-RESIDUAL-RETEST.md)。
- [x] [高时延上传与乱序注入复测](PLAN-RESIDUAL-RETEST.md)已对照 65536 B 与 5760 B，并保留全局 5760 B。未复现公网 95% 长缺口。
- [ ] [Edge 退出后的一次非预期重启](PLAN-RESIDUAL-RETEST.md)未取得 reset reason（过滤后的串口捕获止于复位行之前，panic/watchdog/brownout 不可辨）；4 次 Edge 重复 310/310 online、无再重启。
- [x] USB 链路帽(12 Mbps 标称 FS、有效 ~5-6 Mbps)→ **测量关案**(2026-12-20 item 124 三腿互证:lx 两跳算术 2.71×2=5.42、vx 4.9≈90%、par 5.9 顶墙;relay/Wi-Fi/节点非绑定;hx 17.3 = 有线绕开 USB 对照)
- [ ] socks5 字面量路径 google/chatgpt TLS 经节点 D07(rtts 345ms)挂死 rc97 = 节点质量项;换节点(`/api/select`)复测或接受 → 见 ACCEPTANCE-WINDOWS-COVERAGE.md
- [ ] 上传方向恒速 ~0.8 Mbps+尾败:tick 日志定位 = 上游 ACK 时钟节流(在途 ~20 KB/RTT;桥/.client 窗/信用/隧道均排除);修复候选 LWIP_TCP_WND/MSS clamp 或接受为产品帽 → 见 SPEED-ITEM-124.md

## 来源
ProxyHive《System proxy vs TUN mode vs per-app rules》;Clash Verge 指南《System Proxy vs TUN Mode》;clashpark《Clash 的 TUN 模式》(协议栈 system/gvisor/mixed/mips、auto-route/strict-route);metacubex wiki TUN 页(per-platform 实现与权限表);sing-box internals《Outbound Groups: Selector and URLTest》《TUN listener L3》;Clash 组语义文章群(url-test/fallback/load-balance、halving MA、tolerance、no-failback)。