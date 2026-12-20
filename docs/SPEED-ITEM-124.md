# item 124 · 基线真实测速与瓶颈分析(2026-12-20)

基线 = main `0ab9af6`(PR #11 合并后),板子烧 `esp32_vpn.bin` 1,696,272 B + storage.bin,Windows 台架,`egress=wifi active=wifi`(STA 10.0.0.167 → VLESS HK 节点),无 EspNat,`ProxyOverride=<local>`,Windows 上行 = **有线 GbE**(Realtek PCIe,链路 100 Mbps,默认路由 gw 10.0.0.2),`UsbNcm Host Device` 链路速率报 **12 Mbps**。探针脚本 `/tmp/probe52.ps1`–`/tmp/probe59.ps1`(ssh Administrator@10.0.0.141),curl = `C:\Windows\System32\curl.exe`,下载源 `speed.cloudflare.com/__down?bytes=25000000`(25 MB),吞吐 = `speed_download × 8 / 10^6`。

## 测量矩阵

| 腿 | 路径 | 三轮 B/s | 中位 Mbps | 首字节 s |
| --- | --- | --- | --- | --- |
| vx1-3 | 代理 → 板 STA → VLESS HK → 公网(25 MB 下载) | 613483 / 380383 / 610469 | **4.9** | 0.73 / 0.91 / 0.71 |
| hx1-3 | 主机有线直拉同 URL(对照上限) | 2165820 / 2760127 / 1640982 | **17.3** | 0.76 / 0.69 / 0.68 |
| par1-4 | 代理 4 路并发(各 25 MB,60 s 截断) | 196303 / 170175 / 186831 / 181434 | 单路 1.4-1.6,**聚合 0.735 MB/s = 5.9** | — |
| ax1-2 | 换节点 A01 IEPL 后单路 | 409314 / 230342 | **3.3 / 1.8** | 1.37 / 1.60 |
| ux1 / aux1 | 代理上传 10 MB / 5 MB | 90 s 未传完 / 2 s rc56 快败 | **<0.9**(坏腿) | 0.73 / 0.00 |
| ttfpx / ttfhx | 0 字节下载首字节:代理 vs 主机 | — | — | **0.91 / 0.87** |
| lx1-2 | 代理 → 主机 `http.server:8010` 16 MiB(USB+relay 隔离腿) | 0 B,http=404 快败 | **未决** | — |

节点列表 `/api/nodes` 161 项;`/api/select` 切 A01 后 ax 腿复测;`/api/status` 的 `sta=true`、`wifi={state:idle, ssid:""}` 仍为误导字段(真值看 LVGL 遥测),板子 STA 链路速率无 API 暴露。

## 瓶颈判读

1. **共享路径帽,不是单连接帽**:4 路并发聚合 5.9 Mbps 仅为单路中位 4.9 的 ~1.2 倍;若是 TCP 窗口/worker 单连接帽,并发应近线性放大。帽在代理下游共享段。
2. **不是节点延迟**:首字节代理 0.91 s vs 主机 0.87 s,差 ~40 ms;换节点 HK→A01 IEPL 不抬升(3.3/1.8 vs 4.9/3.0/4.9)→ 节点 RTT 与节点个体都不是主帽。
3. **不是 WAN/路由器**:主机有线直拉 13-22 Mbps(链路 100 Mbps),代理路径只到其 1/3-1/4 → 板侧链路吃掉 3-4 倍。
4. **板侧共享段候选**(按证据排序):USB NCM 链路报 12 Mbps(FS 级 hub,板路径硬帽候选)+ lwIP relay 开销(PR#9 后 5760 B 发送缓冲/128 邮箱)+ 板 STA 2.4G Wi-Fi 到路由器(无 API 速率,未隔离)。三者串联 ≈ 观测的 5-6 Mbps 共享帽;并发不放大与「共享帽」一致。
5. **上传方向最弱**:10 MB 90 s 未传完、5 MB 快败;与 PR#10 按连接扩容的 A01 上传 0.864 Mbps 同向 → 发送方向(5760 B snd buf + relay 上行)是第二瓶颈。
6. **对照历史基线**:item 111 单流目标 3 Mbps、item 120 时代中位 2.5-3.9 Mbps;本轮单路中位 4.9 / 聚合 5.9 Mbps **高于旧基线**(PR#8/#9/#10 与缓冲调参的可见收益),但仍为有线直拉的 1/3-1/4。

## 诚实缺口

- lx 隔离腿(USB+relay 纯隔离)未决:代理目标 `192.168.88.2:8010` 得 335 B / http 404 快败,而同服务器 `127.0.0.1:8010/big16.bin` = 200;归因未定(代理 LAN 路径改写或服务器目录绑定),未追。
- 板 STA 链路速率与 RSSI 无 API 暴露;Windows 侧为有线而非 Wi-Fi → 「板 Wi-Fi vs 主机 Wi-Fi」对照缺失,Wi-Fi 帽与节点帽未彻底分离。
- par/ax/ux 各腿带 60-90 s `-m` 截断与 rc28/rc56 坏腿,聚合数字取墙钟;上传腿样本仅 2 次。
- 未做钉核/单 worker 对照(沿用 item 120 的钉核结论未复跑)。

## 结论

当前基线的真实速度帽 = **板侧共享路径(~5-6 Mbps 单/聚合)与上传方向(<1 Mbps)**,瓶颈在 USB NCM 链路 + lwIP relay + 板 STA Wi-Fi 的串联共享段与发送缓冲,不在单连接窗口、worker 数、节点延迟或 WAN。要抬速度:隔离 lx 腿定 USB/relay 份额 → 板 STA 天线/信道或 5G 频段候选 → 上传方向 snd buf 按连接扩容复评(PR#10 已做一半)。