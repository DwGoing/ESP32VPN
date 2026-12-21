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
- [x] macOS 硬件格复跑(2026-12-21 完成, 含多样本测速/4 路并发补遗)→ 见 [ACCEPTANCE-MAC-COVERAGE.md](ACCEPTANCE-MAC-COVERAGE.md)(`HK D07`: `4.415↓ / 3.532↑ / par4=5.688 agg`; 本机 `net.inet.ip.forwarding=1` 无免密 sudo, `forwarding=0` 冷启动回落留主人手动 `sudo sysctl -w net.inet.ip.forwarding=0` 复测);
- [ ] Linux 硬件格复跑 → 仍 open(**主人自测**);
- [x] 路由器静态路由变体 → **不计入必要测试**(2026-12-20 主人:路由器不可控、无管理员入口;拓扑②挂起,三拓扑对照表与代价记账仍在上方,日后拿到路由器权限再补实测)。
- [x] 浏览器退出后 proxy 短时 failed 已复现，见[空预连接收尾归因](PLAN-RESIDUAL-RETEST.md)。
- [x] [高时延上传与乱序注入复测](PLAN-RESIDUAL-RETEST.md)已对照 65536 B 与 5760 B，并保留全局 5760 B。未复现公网 95% 长缺口。
- [ ] [Edge 退出后的一次非预期重启](PLAN-RESIDUAL-RETEST.md)未取得 reset reason（历史事件未复现, 不可追溯）；2026-12-21 macOS 已验证可经 `1200 baud → /dev/cu.usbmodem14301` 实抓 ROM `rst:0x15 (USB_UART_CHIP_RESET)` 与 `power_on: true->false`（见 [ACCEPTANCE-MAC-COVERAGE.md](ACCEPTANCE-MAC-COVERAGE.md) 补遗）。
- [x] USB 链路帽(12 Mbps 标称 FS、有效 ~5-6 Mbps)→ **测量关案**(2026-12-20 item 124 三腿互证:lx 两跳算术 2.71×2=5.42、vx 4.9≈90%、par 5.9 顶墙;relay/Wi-Fi/节点非绑定;hx 17.3 = 有线绕开 USB 对照)
- [x] socks5 字面量路径 google/chatgpt TLS 经节点 D07(rtts 345ms)挂死 rc97 → **已定位关案**(2026-12-20):`ROUTE_PROXY=0`/`ROUTE_DIRECT=1` 原日志 `action=%d` 误读;板上 203 条域名规则无 GEOIP/MATCH,`socks5://` 本机解析送污染 IP/字面量落 `DIRECT` 撞墙,D07 经 `socks5h://`/`http://` 及 `gproxy=true` 真实 Google IP(`142.251.152.119`)均 302 正常;已改 `action=%s`(`routing_action_name`),不做盲目逐请求换节点重试 → 见 [ANALYSIS-NODE-TLS-UPLOAD.md](ANALYSIS-NODE-TLS-UPLOAD.md)
- [x] 上传方向恒速 ~0.8 Mbps+尾败 → **测量关案,保留基线**(2026-12-20):低 RTT D07 代理上传实达 3.16–4.19 Mbps(旧测 `gproxy=false` 走了高 RTT DIRECT CF);高 RTT 限速源于 `SND_BUF=5760` 锁死 `TCP_SND_QUEUELEN=16`(12×MSS≈17 KB/RTT),`refused_data`(`cr=1`)源于 `WND 524 KB > RECVMBOX 128×1440`;单旋钮 `B1`(`WND=131072`)清零 `cr=1` 但伤 A01 95% 乱序,`B2`(`SND_BUF=23040`)抬 DIRECT 却降 PROXY 且冲 PR #9 冷启动;2026-12-21 补测候选(a) `usb_pcb_wnd=131072`(仅钳 USB client PCB)亦记 **negative 并回退**(`cr=1` 3/15→0/18 且零下载/并发回归, 但 DIRECT 上传中位 `0.691→0.628` `−9.1%`, 未过 `≥+30%` 门槛) → 保留 `524288/5760/4/128`, 见 [ANALYSIS-NODE-TLS-UPLOAD.md](ANALYSIS-NODE-TLS-UPLOAD.md) 与 [ACCEPTANCE-MAC-COVERAGE.md](ACCEPTANCE-MAC-COVERAGE.md) 补遗

## 来源
ProxyHive《System proxy vs TUN mode vs per-app rules》;Clash Verge 指南《System Proxy vs TUN Mode》;clashpark《Clash 的 TUN 模式》(协议栈 system/gvisor/mixed/mips、auto-route/strict-route);metacubex wiki TUN 页(per-platform 实现与权限表);sing-box internals《Outbound Groups: Selector and URLTest》《TUN listener L3》;Clash 组语义文章群(url-test/fallback/load-balance、halving MA、tolerance、no-failback)。