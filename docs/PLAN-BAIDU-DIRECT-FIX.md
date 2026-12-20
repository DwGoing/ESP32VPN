# 百度 DIRECT 超时与 LAN 直连

2026-12-20，基线 `main@3dd0a04`，Windows 10 + USB NCM，板载应用为 PR #7 的 1,692,064 B 版本。代理 `192.168.88.1:1080`，STA `10.0.0.167`，香港 VLESS 节点，`egress=wifi`，无 EspNat。

## 从超时定位到队列

- 原始 probe40 同一 PowerShell 进程依次执行 Google 与百度 HTTPS。复现时 Google 204，百度约 15 秒超时，串口仅见 Google 的 `CONNECT PROXY`。另一次 IWR 百度 169 ms 成功，但随后 curl 连本地门户也在代理端口超时或被关闭，直接访问 80 仍成功。同一进程复用百度连接又能在 49 ms 完成。Windows 侧同时有两条长期 ESTABLISHED 的后台代理连接。
- 旧成功日志在握手、选路、拨号和应答之后才打印。临时诊断版只加 accept、取队列、解析、拨号、结束日志。IWR Google 204（426 ms）后，百度窗口出现 `accept fd=45 peer=49918 queued=0`，其后 `fd=46 queued=1`，15,020 ms 超时前无对应 start。随后门户 `fd=47 queued=2` 同样超时。这里 queued 是入队前的长度。背景流量会交错，另做下列源端口可核对的实验。
- 4 个 TCP 预连接不发首字节，占住 4 个 worker。第 5 条连接发百度 CONNECT，客户端源端口 49881 对应以下同一 fd。等待 2 秒仍无应答，关闭预连接 49880 后，原连接未重试就成功。

```text
I (3843) proxy: accept fd=41 peer=49880 queued=0
I (3843) proxy: start fd=41
I (3843) proxy: accept fd=42 peer=49881 queued=0
I (6053) proxy: end fd=41
I (6053) proxy: start fd=42
I (6063) proxy: parsed fd=42 port=443
I (6063) proxy: dial DIRECT fd=42
I (6113) proxy: CONNECT DIRECT port=443 via=WIFI_STA
```

该复现阻塞在 accept 之后、握手之前。旧池每个 worker 从首字节到中继结束一直独占，首字节可等 10 秒，空闲隧道可等 60 秒，另有 4 个排队位置。系统代理的后台流量和 keep-alive 都会占用容量。没有证据表明 PR #6 的换路打断、PR #7 的 getsockname 或百度 STA DNS/拨号导致这次等待。未保留逐连接诊断日志。

## 改动与取舍

1. 8 个 worker，排队上限仍为 4。多用约 192 KiB PSRAM（4 × 32 KiB 栈和 4 × 16 KiB 缓冲，另有任务和网络开销）。8 对 TCP 已用满原 16 个活动 PCB 的预算，故 `CONFIG_LWIP_MAX_ACTIVE_TCP=32`，socket 上限仍为 32。旧构建目录需同步现有 sdkconfig 的此项，新的 sdkconfig 从 defaults 生成。
2. 新连接首字节限 2 秒，后续握手收发超时仍为 10 秒。中继每秒检查一次，正常空闲上限仍为 60 秒。仅在最近一次数据传输来自上游、空闲至少 8 秒且能从队列取到下一位客户端时，当前 worker 提前结束旧中继并接手新连接。每次取走一个请求，避免一条请求打断所有空闲连接。流量方向只能近似判断空闲，不能解析加密流的响应边界。受压时长时间暂停的流可能需要重连，全部连接都活跃或等待首个响应时仍可能排队。补充队满和 DIRECT 拨号失败日志。
3. 先执行 [PR #7 门户判断](PLAN-PROXY-LOCAL-PORTAL.md)，其余 USB `192.168.88.0/24` 及当前 STA 地址与掩码匹配的 IPv4 字面地址在全局 PROXY 和用户规则前直连，分别固定到 USB 和 STA。其他私网、域名和 IPv6 仍走原分流，不按 DNS 结果扩大 LAN 例外。未改 USB 描述符、`gateway_accepts`、出口切换及 relay 登记代码。
4. Windows 仅将当前用户 ProxyOverride 从 `192.168.88.1;192.168.88.2;<local>` 改为 `<local>` 并刷新 WinINet。保留 ProxyEnable=1 和原 ProxyServer。IWR 未传 `-Proxy`，逐项检查 `[Net.WebRequest]::DefaultWebProxy.GetProxy($uri)` 均为 `http://192.168.88.1:1080/`。

## 构建与台架

`test/run.sh` 13 套件，155 Tests、0 Failures、0 Ignored。ESP-IDF 5.5.6 `idf.py build` 通过。应用 1,693,264 B（0x19d650），SHA256 `3b708c76008a8dbd65ae2b2eba8f004f03f114a198f2717fc6b4ff55ad960dee`。COM6@1200 进入下载，COM3 仅写 0x20000，esptool 校验通过。保留 NVS、节点缓存与 storage。

下表为浏览器实验后完整一轮。COM6@115200 逐项读取，时间戳为板端毫秒，省略背景流量。curl 均 rc=0，HTTPS CONNECT 均 200，未跳过证书验证。首轮同样全绿，启动时另有两条无法归属的 HTTP DIRECT 80 拨号失败日志。未发现重启、断言或换路打断。

| 请求 | 状态 / 耗时 | 串口时间与路径 |
| --- | --- | --- |
| IWR Google HTTPS /generate_204 | 204 / 410 ms | 170593 CONNECT PROXY WIFI_STA |
| IWR 百度 HTTPS / | 200 / 153 ms | 171223 CONNECT DIRECT WIFI_STA |
| curl Google HTTPS /generate_204 | 204 / 0.375 s | 171893 CONNECT PROXY WIFI_STA |
| curl YouTube HTTPS /generate_204 | 204 / 0.402 s | 172663 CONNECT PROXY WIFI_STA |
| curl 百度 HTTP / | 200 / 0.065 s | 173293 HTTP DIRECT WIFI_STA |
| curl 百度 HTTPS / | 200 / 0.169 s | 173743 CONNECT DIRECT WIFI_STA |
| curl gstatic HTTPS /generate_204 | 204 / 0.447 s | 174513 CONNECT PROXY WIFI_STA |
| curl gstatic HTTP /generate_204 | 204 / 0.247 s | 175293 HTTP PROXY WIFI_STA |
| curl example.com HTTP / | 200 / 0.496 s | 175983 HTTP DIRECT WIFI_STA |
| curl SOCKS5h gstatic HTTPS /generate_204 | 204 / 0.430 s | 176813 SOCKS5 PROXY WIFI_STA |
| curl / IWR 门户 HTTP / | 200 / 289、297 ms | 177433、178083 HTTP LOCAL LOCAL_PORTAL |
| curl / IWR 门户 /api/status | 200 / 95、103 ms | 178763、179223 HTTP LOCAL LOCAL_PORTAL |
| curl / IWR 路由器 http://10.0.0.2/ | 200 / 51、52 ms | 179733、180133 HTTP DIRECT WIFI_STA |

路由器 HTTP 直接返回 1,280 B，无重定向。HTTPS 管理页证书未验证。临时打开全局 PROXY 另测门户 200（199033 LOCAL_PORTAL）、路由器 200（199743 DIRECT WIFI_STA），随后读回 gproxy=false。

- 4 条预连接保持时，修复版第 5 条百度 CONNECT 耗时 47 ms，串口 `I (185393) proxy: CONNECT DIRECT port=443 via=WIFI_STA`。USB 主机运行 `python test/proxy_srv/bench_pressure.py` 可独立复测，另一次 672 ms 通过。
- 保持 3 条 Google CONNECT，IWR Google 204 / 721 ms，百度 200 / 145 ms。连续创建 8 条百度 HTTPS keep-alive，各次 GET 均 200，期间观察到 `idle relay yielded to queued client`，随后门户 640 ms 返回 200。中途有回收，不能推断 8 条隧道始终同时存活。
- 压力测试关闭未传输业务数据的 CONNECT 后曾读到 `proxy=failed`。原样重跑 probe40，Google 204（300033 CONNECT PROXY）和百度 200（300293 CONNECT DIRECT），均经 WIFI_STA。终态读回 `proxy=online`，STA 与 USB 在线，egress 和 egress_active 均为 wifi，EspNat 数量 0，ProxyOverride 仅 `<local>`。

### 复验命令

```powershell
$p = '192.168.88.1:1080'
foreach ($uri in 'https://www.google.com/generate_204','https://www.baidu.com/','http://192.168.88.1/','http://192.168.88.1/api/status','http://10.0.0.2/') {
    [Net.WebRequest]::DefaultWebProxy.GetProxy($uri).AbsoluteUri
    (Invoke-WebRequest -UseBasicParsing -Uri $uri -TimeoutSec 15).StatusCode
}
$fmt = 'code=%{http_code} connect=%{http_connect} total=%{time_total}'
foreach ($uri in 'https://www.google.com/generate_204','https://www.youtube.com/generate_204','http://www.baidu.com/','https://www.baidu.com/','https://www.gstatic.com/generate_204','http://www.gstatic.com/generate_204','http://example.com/','http://192.168.88.1/','http://192.168.88.1/api/status','http://10.0.0.2/') {
    curl.exe -sS -m 15 -x "http://$p" -o NUL -w $fmt $uri
}
curl.exe -sS -m 15 -x "socks5h://$p" -o NUL -w $fmt https://www.gstatic.com/generate_204
```

## Edge 仍有并发限制

Windows Edge 159.0.4402.55 无头模式使用独立临时配置和系统代理，未改用户浏览器。冷启动访问 Google 首页时，NetLog 显示代理链 `[192.168.88.1:1080]`、多次 `CONNECT www.google.com:443` 和主请求错误 -101，串口有 `client queue full`。另一次先开空白页等 12 秒再访问，同进程两次导航各等 16 秒仍未确认页面加载，仍见 -101。新配置禁用 QUIC 对照时，启动期也有队满，导航期间有两条 CONNECT PROXY，16 秒内仍未确认加载成功。

全新配置亦可复现，旧缓存和 HTTP/3 均不足以单独解释。队满可导致重置，不能据此断言每次首页失败都是队满。没有修改浏览器常驻选项，也未为首页继续增加固件资源上限。IWR 和 curl 的 204 只验证指定端点，用户原有图形会话未操作。
