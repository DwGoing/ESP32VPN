# Windows 全量覆盖测试(2026-12-20,probe77–88)

固件 = `adb0b51` + route 判定日志构建(`feat(proxy): route decide log`);台架 = Windows 宿主机 + COM6 控制台串口;方法见 HOST-SETUP.md「Windows 台架探针约定」。

## 覆盖矩阵(绿)

| 面 | 结果 |
|---|---|
| status 面 | `egress_active=wifi / reason=wifi_only`、`geoip` v4=4134 v6=1293 `source=littlefs recovery=existing`、`usb_ip=192.168.88.1`、`node_count=161`、`proxy=online`、wifi `state=up ssid=XX_Home_2.4G rssi=-61 channel=1 phy_11n=true` |
| 门户(portal) | socks5 与 http 代理口经 1080 取 `http://192.168.88.1/` 均 200 / 61810 B(PR #7 绿) |
| 204 探针 | socks5 0.11 s / http 0.26 s |
| 站点 | baidu 200 / 2381 B / 0.08 s(DIRECT);google 302@1.5–1.7 s、chatgpt 200@5.2 s(http 代理口与 socks5h 均绿) |
| 4 路并发 5 MiB 下载 | 1 条整包 + 3 条部分包(合计 ≈ 链路帽,与 SPEED-ITEM-124 一致) |
| 上传 1 MiB | 200@15 s + 尾败 rc55(item-124 已知,ACK 时钟节流) |
| 串口面 | `queue_full=0`;proxy_up tick 与 route 判定日志在位 |

## 唯一红:socks5(本地解析)→ IP 字面量 → 节点 D07 → google TLS 挂

- curl `socks5://`(curl 本机解析,送 IP 字面量)vs `socks5h://`(板侧解析,送主机名)路由不同:字面量走 geoip→PROXY 节点;主机名经板侧 DNS→geoip→本例 DIRECT。
- 字面量路径下 google/chatgpt 的 TLS 经节点 D07(rtts 345 ms)18.2–18.5 s 挂死 rc97;同节点 CF 大包下载正常(par 200 / 5 MiB)⇒ **节点对 google TLS 质量差,非固件回归**(http 代理口与 socks5h 全绿、baidu/门户/204/并发/上传全绿)。
- `/api/test` 为单节点语义(`{}` → `节点不存`);候选动作:换节点(`/api/select {"name":…}`)或接受为节点质量项。

## 结论

固件面全绿;红项定位到节点质量 + curl 解析语义,记 backlog(换节点复测一行)。

## 复核修订(2026-12-20)

后续定位推翻上述「D07 对 google TLS 质量差」判断:

- `routing.h` 中 `ROUTE_PROXY == 0`、`ROUTE_DIRECT == 1`,原 `route: decide` 日志 `action=%d` 被读反。
- 板上实际为 203 条域名规则(0 `GEOIP`、0 `MATCH`,`final_action=DIRECT`),`socks5h://` / `http://` 命中域名规则走 `action=PROXY`(经 D07 成功),而 `socks5://` 本机解析送入污染 IP/IPv4 字面量落回 `action=DIRECT`(绕开 D07 撞墙)。
- `gproxy=true` 下 D07 对真实 Google IP(`142.251.152.119`)、Cloudflare(`172.66.0.218`)、`1.1.1.1` 与 `8.8.8.8` 均正常通过(详见 [ANALYSIS-NODE-TLS-UPLOAD.md](ANALYSIS-NODE-TLS-UPLOAD.md))。
- 固件已将 `route: decide` 改为 `action=PROXY|DIRECT`(`routing_action_name`),并在 `proxy_up` 2 s tick 增加 `cr`/`mss` 观测字段;最终镜像已复验 `F1`–`F7` 全绿。