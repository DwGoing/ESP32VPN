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
## 候选方案详述(2026-12-20 追加)

### 方案 A · 隔离腿 lx 补测(切分 USB/relay 份额)
机制:Windows `python -m http.server 8010` serve 16 MiB,`curl -x 192.168.88.1:1080 http://192.168.88.2:8010/big16.bin` → 数据走 Windows 磁盘→USB→板 lwIP→USB→curl,两跳 USB + relay memcpy,**零 Wi-Fi、零节点、零 WAN**。测得 `A = relay+USB 份额帽`。先修 404 谜:同服务器 `127.0.0.1:8010/big16.bin`=200 而代理目标 404 快败 → 用目录列表 `http://192.168.88.2:8010/` 与 COM6 日志 dial 行(`port=8010 via=?`)归因(代理 LAN 路径改写或服务器绑定)。判定带:A≈8-10 Mbps → relay+USB 近帽、Wi-Fi/节点份额小;A≈5-6 → 与 vx 同帽、relay/USB 即主帽;A≈12 → USB 硅帽精确、relay 可忽略。成本:一条探针+日志;风险:无;工时:小。

### 方案 B · 板侧链路层(USB 硅帽 + Wi-Fi 可见性/天线/信道)
B1 USB:ESP32-S3 USB OTG 为 full-speed 硅(12 Mbps),Windows 报 `UsbNcm Host Device rx/tx=12000000` 与硅帽一致 → 换 hub 不抬帽;mac 格复核(若 dock 报 480 再议)→ 否则 **记录为硬帽**,board 路径 ≤~10 Mbps 有效。
B2 Wi-Fi:S3 = 2.4 GHz 1x1 802.11n(PHY 72.2-150 Mbps 档、实跑 20-40 Mbps 档)→ 5 Mbps 观测低于 Wi-Fi 实跑档 → Wi-Fi 非独帽,但**无 RSSI/信道/phy 速率暴露**无法诊断。固件小加:`status.wifi`/`sta` 补 rssi、channel、phy_rate 字段(或 LVGL 遥测行);bench 读值。判定:RSSI<-70 dBm → 天线/摆位候选;否则 Wi-Fi 份额小、回到 A 的切分。路由器不可控 → 信道只能记录不能选。成本:固件小改+台架;工时:小-中。

### 方案 C · 上传方向复评(按连接 snd buf 扩容)
机制:上传 = curl→USB→lwIP(snd buf 默认 5760,PR#10 已按连接扩容)→Wi-Fi→节点;本台架上传腿坏(10 MB 90 s 未传完、5 MB 2 s rc56)。步骤:5 样本(bytes=5-10 MB)记 rc 与中位;对照 PR#10 扩容量 knob(handshake.h/proxy_srv.c 按连接路径)调一档复测;可选 SOCKS5 vs CONNECT 上传对照。判定:中位 ≥1 Mbps 且 rc0 ≥4/5 → 关;否则扩按连接上限或加 MSS clamp 候选。预期:上传 <1 → 2-4 Mbps。成本:knob 实验+台架;工时:中。

### 排序与不修什么
先 A(便宜、切份额)→ C(独立弱项)→ B2 遥测顺手做;B1 = 文档级接受。**三案都抬不过 USB 12 Mbps 硅帽**;节点延迟与 worker 数已排除在帽外。

## 隔离腿补测结果(方案 A,2026-12-20)

probe61:Windows `http.server:8010` serve 16 MiB,`curl -x socks5://192.168.88.1:1080` 三轮 **337197 / 341086 / 338857 B/s,全 200、16777216 B 完整** → 中位 **2.71 Mbps**;同服务器 HTTP 代理形态复现 404(335 B 快败)→ **absolute-form 请求行伪影归因成立**(proxy_srv 原样中继,`SimpleHTTPRequestHandler`` 不认绝对 URI;SOCKS5 上行 origin-form 故 200),固件零改成立。

**判读(修订帽归属)**:lx 腿数据走 USB **两跳**(Win→板 16 MiB + 板→Win 16 MiB)= 每载荷字节 2× USB;2.71 Mbps × 2 = **5.42 Mbps 链路有效吞吐**。对照 vx 单路 4.9 Mbps ≈ 链路有效的 90%,par 聚合 5.9 Mbps ≈ 链路顶 → **USB NCM 链路(12 Mbps 标称 FS、有效 ~5-6 Mbps)是绑定帽**;relay/lwIP 开销已含在链路预算内,Wi-Fi 与节点份额不绑定(vx 已近链路顶)。hx 17.3 Mbps = 有线绕开 USB 的对照,与判读自洽。上传弱项(C 案)同在此链路内 + snd buf 5760,待 C 案样本复核。

**结论**:方案 A 关案——帽 = USB 链路;抬速度需动链路本身(NCM 聚合/USB 拓扑/或接受),relay 与 Wi-Fi/节点非主帽。B2 遥测与 C 上传复评仍开放。

## C 案上传复评结果(2026-12-20)

样本 socks5 代理 5 MiB POST ×5:up1-3 rc28 60 s 零进度、up4-5 rc55 ~50 s 败;http 代理形态同病(ux1 90 s 未传完、aux1 2 s rc56)→ 与协议无关。**knob A/B**:PR#10 按连接扩容 `proxy_upload_credit` 目标 12→48 mss(handshake.h),build rc0、烧板、6 样本全 stall → **上游信用 knob 负效,回退 12 mss**(tests 165/0、bin 1,696,272、复烧 main)。对照:主机有线直传同节点同端点 5 MiB = 4.9-8.7 s(≈5-9 Mbps)、256 KiB = 5.3 s rc0 → 节点上行与 WAN 不弱;256 KiB 经板 rc55 @5.9 s → 板侧发送路径独立弱项坐实。串口 drain 无 upload/relay/credit 日志行 → 卡顿点不在日志可见处。

**结论**:上传弱项 = 板侧 client→upstream 写路径(隧道上行 framing / client pcb 接收邮箱 / bridge_loop 写序候选),非上游信用、非节点、非 WAN;根因未定位,留 backlog 一行。下载 4.9 Mbps 已近 USB 链路顶,与上传不对称 → 不对称点在板内写序而非链路。

## 上传写路径追因加录(2026-12-20,遥测落地后)

B2 遥测顺手落地:`status.wifi` 增 `rssi/channel/phy_11n`,`state/ssid` 改真值(STA_UP→"up"+ap_info.ssid),tests 165/0、bin 1,696,992、烧板。实测 **rssi=-57 dBm / ch1 / phy_11n=true** → 信号不弱,Wi-Fi 信号帽排除。

egress 对照(host vs wifi,socks5 上传四档):hup 262144=rc55@5.6s、1048576=rc55@17.3s、5242880=rc28@60s;wup 3.8/6.3/16.2/60s 同形态 → **与 egress 无关**(host 档经 `proxy_upload_crossed` 返回 false 不扩容,wifi 档扩容亦无抬升,与 48 mss 负效互证)。爬速恒 ~0.35-0.8 Mbps 且随尺寸线性、尾端 rc55/rc28 → 板内上传路径恒速限制,非 Wi-Fi、非节点、非信用帽。剩余嫌疑:client pcb 接收窗/邮箱(PR#9 RECVMBOX 128)或 `proxy_send` 写序;instrumented build(桥内 2 s 周期计数日志)为下一步候选,本轮不开。

## instrumented build 定位结果(2026-12-20,proxy_up tick 日志)

bridge_loop 加 2 s 周期 tick(up/rd/wr/sel + client rcv_wnd `cw` + upstream snd_buf `us` + snd_queuelen `sq`)。1 MiB 上传样本(rc55 @14.6 s)六 tick:rd==wr 恒等(桥不吞字节)、cw=251-346 KB(client 窗充裕)、us=416-1248(偶 9232)、sq=5-15 pbuf(≈8-21 KB 在途未 ACK)→ **上行被上游 ACK 时钟节流**:在途 ~20 KB / RTT ≈ 0.8 Mbps,与四档尺寸爬速吻合;host/wifi 两 egress 同形态 → 非隧道、非 Wi-Fi 信号、非信用帽、非桥写序。剩余嫌疑:board↔node TCP 的 window-scale/延迟 ACK 交互(lwIP 默认 vs Windows 直传协商差异)。修复候选(下一轮):LWIP_TCP_WND/MSS clamp、或上行独立窗口旋钮;或接受 0.8 Mbps 为产品帽(与下载 4.9 Mbps 不对称记录在案)。tick 日志留 INFO(仅上传 relay 期间出日志)。
