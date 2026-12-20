# 节点 D07 google TLS 挂死与上传 ACK 时钟帽：根因分析与方案结论

日期：2026-12-20 · 基线：`main@b42d138` · 最终固件：`1,697,936 B`（`0x19e890`），SHA-256 `1887f72db6179de2cfcf964fd069f72de41236f140c75b39947b2c9c96712612` · 测试：`test/run.sh` 13 套件 **166 Tests / 0 Failures / 0 Ignored**。

台架：Windows 宿主机（`ssh Administrator@10.0.0.141`，USB NCM `192.168.88.1:1080`，`egress=wifi / egress_active=wifi`，STA `10.0.0.167`，节点 `idx=138` D07 VLESS `345 ms`），COM6@115200 控制台串口，COM3 app-only 烧录（`0x20000`）。

---

## 一、问题 A：`socks5://` 字面量路径 google/chatgpt TLS 挂死

### 1. 根因（完全定位，非节点故障）

**原判读反转了 `routing_action_t` 枚举值，D07 节点本身没有 Google/ChatGPT TLS 故障。**

1. **枚举定义**：[routing.h](../components/routing/include/routing.h) 中 `typedef enum { ROUTE_PROXY, ROUTE_DIRECT } routing_action_t;` —— **`ROUTE_PROXY == 0`**，**`ROUTE_DIRECT == 1`**。旧版 `route: decide` 日志打印 `action=%d`，导致之前将 `action=0` 与 `action=1` 读反。
2. **板上实际规则**：203 条域名规则（`DOMAIN` / `DOMAIN-SUFFIX` / `DOMAIN-KEYWORD` → `PROXY`），**0 条 `GEOIP`、0 条 `MATCH`**，因此 `final_action = "DIRECT"`。
3. **三条入口的真实去向**：
   - `socks5h://` 与 `http://`（含 CONNECT）发送主机名 → 命中 Google/OpenAI 域名规则 → `action=0 (PROXY)` → **经 D07 代理成功**。
   - `socks5://`（curl 本机解析）在 Windows 收到 GFW 污染 IP（实测 `31.13.92.37`、`108.160.172.232`、`104.244.42.197`）或直接送入 IPv4 字面量 → 无法命中域名规则 → 落回 `final_action` → `action=1 (DIRECT)` → **绕开 D07 直连国内 Wi-Fi**，撞墙挂死/断握手（`rc=35`/`rc=97`/`rc=28`）。
   - 若原测试把 `142.251.151.119`（真实 Google IP）送给 `socks5://` 且 `gproxy=false`，同样因无 `GEOIP`/`MATCH` 而落入 `action=1 (DIRECT)` 直连超时。
4. **D07 对真实 IPv4 字面量 TLS 正常**：在 `gproxy=true`（强制 `action=PROXY`）下，经 DoH 解析得到的真实 Google IP `142.251.152.119`（与原例 `142.251.151.119` 同 `/22`）经 D07 VLESS ATYP=1 正常返回 `HTTP 302`（`0.34 s`）和 `HTTPS 302`（`1.76 s`）；`1.1.1.1`、Cloudflare `172.66.0.218`、`8.8.8.8` 亦全部成功。
   - 注：实验初选的硬编码测试 IP `142.250.199.100` 在 D07 VLESS（`A8` `rc=35@12.27s`、`A24` HTTP `rc=52@13.17s`）、备选 VLESS `idx=135`（`A11` `rc=35@12.25s`）和 AnyTLS `idx=2`（`A18` `rc=35@10.90s`）**全部不可达**，属该单一 IP 在代理出口不可达，非 D07 或 VLESS ATYP=1 缺陷。

### 2. 台架证据（原版 `b42d138`，零刷机）

| 腿 | 路径 / 条件 | rc | 耗时 / 响应 | COM6 判定与出口 |
| --- | --- | ---: | --- | --- |
| `A1_socks5h_google` | `socks5h://`, `gp=0`, D07 | 0 | 302 / 372 B / 1.51 s | `host=www.google.com socks=1 action=0` / `SOCKS5 PROXY` |
| `A2_socks5h_chatgpt` | `socks5h://`, `gp=0`, D07 | 0 | 200 / 913149 B / 4.80 s | `host=chatgpt.com socks=1 action=0` / `SOCKS5 PROXY` |
| `A3_http_google` | `http://`, `gp=0`, D07 | 0 | 302 / 372 B / 0.61 s | `host=www.google.com socks=0 action=0` / `CONNECT PROXY` |
| `A4_socks5_google_gp0` | `socks5://`, `gp=0`, D07 | 35 | TLS 失败 | `host=31.13.92.37 socks=1 action=1` / `SOCKS5 DIRECT` |
| `A5_socks5_chatgpt_gp0` | `socks5://`, `gp=0`, D07 | 97 | SOCKS5 (1) | `host=108.160.172.232 socks=1 action=1` |
| `A6_socks5_realip_gp0` | `socks5://` + `142.250.199.100`, `gp=0` | 97 | SOCKS5 (1) | `host=142.250.199.100 socks=1 action=1` |
| `A7_cf_socks5_gp0` | `socks5://` CF 64 KiB, `gp=0` | 0 | 200 / 65536 B / 1.76 s | `host=172.66.0.218 socks=1 action=1` / `SOCKS5 DIRECT` |
| `A8_socks5_realip_gp1` | `socks5://` + `142.250.199.100`, `gp=1`, D07 | 35 | 12.27 s | `action=0` / `SOCKS5 PROXY`（该 IP 不可达） |
| `A9_socks5_poison_gp1` | `socks5://` 污染 `104.244.42.197`, `gp=1`, D07 | 35 | 12.29 s | `action=0` / `SOCKS5 PROXY`（误送污染 IP） |
| `A10_alt_socks5h_google` | `socks5h://`, `gp=0`, 备选 VLESS `idx=135` (330 ms) | 0 | 302 / 0.77 s | `action=0` / `SOCKS5 PROXY` |
| `A11_alt_socks5_realip_gp1` | `socks5://` + `142.250.199.100`, `gp=1`, `idx=135` | 35 | 12.25 s | `action=0` / `SOCKS5 PROXY`（同上） |
| `A12_alt_socks5_gp0` | `socks5://` 污染 `104.244.42.197`, `gp=0`, `idx=135` | 35 | 0.08 s | `action=1` / `SOCKS5 DIRECT` |
| `A13_d07_1111_gp1` | `socks5://` `https://1.1.1.1/cdn-cgi/trace`, `gp=1`, D07 | 0 | 200 / 203 B / 0.72 s | `action=0` / `SOCKS5 PROXY` |
| `A14_d07_1111_http_gp1` | `socks5://` `http://1.1.1.1/`, `gp=1`, D07 | 0 | 301 / 167 B / 0.27 s | `action=0` / `SOCKS5 PROXY` |
| `A15_d07_domain_gp1` | `socks5h://` google, `gp=1`, D07 | 0 | 302 / 372 B / 0.89 s | `action=0` / `SOCKS5 PROXY` |
| `A16_d07_cfip_gp1` | `socks5://` CF `172.66.0.218`, `gp=1`, D07 | 0 | 200 / 4096 B / 0.47 s | `action=0` / `SOCKS5 PROXY` |
| `A17_any_1111_gp1` | `socks5://` `1.1.1.1`, `gp=1`, AnyTLS `idx=2` (2332 ms) | 0 | 200 / 202 B / 3.62 s | `action=0` / `SOCKS5 PROXY` |
| `A18_any_realip_gp1` | `socks5://` `142.250.199.100`, `gp=1`, AnyTLS `idx=2` | 35 | 10.90 s | `action=0` / `SOCKS5 PROXY`（该 IP 不可达） |
| `A19_any_domain_gp1` | `socks5h://` google, `gp=1`, AnyTLS `idx=2` | 0 | 200 / 90118 B / 4.50 s | `action=0` / `SOCKS5 PROXY` |
| `A20_d07_1111_gp0` | `socks5://` `1.1.1.1`, `gp=0`, D07 | 28 | 15.03 s | `action=1` / `DIRECT`（直连超时） |
| `A21_DOH_GOOGLE` | `1.1.1.1` DoH 经代理查 `www.google.com` | — | `142.251.152.119` | — |
| `A22_d07_gip_http_gp1` | `socks5://` `http://142.251.152.119/` (`Host: www.google.com`), `gp=1` | 0 | 302 / 370 B / 0.34 s | 经 D07 VLESS ATYP=1 |
| `A23_d07_gip_https_gp1` | `socks5://` `--resolve www.google.com:443:142.251.152.119`, `gp=1` | 0 | 302 / 372 B / 1.76 s | 经 D07 VLESS ATYP=1 |
| `A24_d07_142_http_gp1` | `socks5://` `http://142.250.199.100/`, `gp=1` | 52 | 13.17 s | Empty reply |
| `A25_d07_8888_gp1` | `socks5://` `https://8.8.8.8/`, `gp=1` | 0 | 302 / 216 B / 0.39 s | 经 D07 VLESS ATYP=1 |

### 3. 是否该加「失败自动换次优节点重试」？

**结论：否（不做盲目逐请求重试）。** 理由如下：
- 无法解决本案根因：`socks5://` 走 `DIRECT` 或传入被污染 IP，换节点同样无效；
- 破坏出口 IP 一致性，且 `CONNECT`/SOCKS5 建立后无法在不缓存载荷的前提下重放客户端 TLS `ClientHello`；
- 最坏情况下单 worker 阻塞翻倍（`12 s → 24 s`），直接侵蚀 PR #9 刚收敛好的 Edge 冷启动容量预算。
- 若未来需要自动选节点，正确形态是 Clash 风格的显式可选 `fallback` / `url-test` 代理组（后台探测 + 迟滞切换，不篡改在途请求）。

### 4. 已落地的最小修复与使用约定

- **代码修复**：在 [routing.h](../components/routing/include/routing.h) 新增 `routing_action_name(routing_action_t)`（返回 `"PROXY"` / `"DIRECT"`）；在 [proxy_srv.c](../components/proxy_srv/proxy_srv.c) 将 `route: decide` 从 `action=%d` 改为 `action=%s`；在 [test/routing/test.c](../test/routing/test.c) 新增 `action_names` 断言枚举值与字符串。
- **使用建议**：客户端必须使用 `socks5h://` 或 HTTP/CONNECT 代理（向板子发送主机名）以命中域名规则并避免本机 DNS 污染；仅在规则表含 `GEOIP,CN,DIRECT` + `MATCH,PROXY` 或开启全局代理（`gproxy=true`）且本机 DNS 未被污染时，`socks5://` 才等价。

---

## 二、问题 B：上传恒速 ~0.8 Mbps 与尾败（单旋钮采样实验）

### 1. 两个独立机制与关键新发现

1. **低 RTT 代理上传其实已经很快（3.2–4.2 Mbps）**：[SPEED-ITEM-124](SPEED-ITEM-124.md) 此前测试时 `gproxy=false`，Cloudflare `__up` 实际走了 **DIRECT**（国内 Wi-Fi 直连 CF，RTT ~170–220 ms）。在 `gproxy=true` 下走 D07（HK，RTT ~35 ms），1 MiB 上传基线即达 **3.160–4.189 Mbps（中位 3.694 Mbps）**，3/3 `rc=0`、`cr=0`，已达 USB FS 有效带宽（~5 Mbps）的 ~75%。
2. **稳态 ~0.5–0.8 Mbps 瓶颈 = `TCP_SND_QUEUELEN=16` 编译期耦合**：
   - `CONFIG_LWIP_TCP_SND_BUF_DEFAULT=5760`（4×MSS）将 lwIP 编译期 `TCP_SND_QUEUELEN` 锁在 `(4*5760+1439)/1440 = 16` 个 pbuf。
   - `expand_upload` 只把 `pcb->snd_buf` 扩至 `12×MSS`（`mss=1400 → 16,800 B`；`mss=1424 → 17,088 B`），且守卫 `TCP_SND_QUEUELEN < 16` 不变。
   - 高 RTT 下 `us=416–832 B`、`sq=12–16` 顶格，而对端接收窗 `usw=1.3–2.2 MB`、`ucw=43–55 KB`、`rtx=0` —— 即每 RTT 最多 ~17 KB 在途（~200 ms RTT ≈ 0.67 Mbps；~85 ms A01 ≈ 0.86–1.6 Mbps）。
3. **尾败 `rc=55` / RTO 回退诱因 = `TCP_WND` 与 `RECVMBOX_SIZE` 失配（`refused_data`）**：
   - `CONFIG_LWIP_TCP_WND_DEFAULT=524288`（364 MSS）大于 `CONFIG_LWIP_TCP_RECVMBOX_SIZE=128`（128×1440 = 184 KB）。
   - 当 Windows 经快 USB NCM 向慢速高 RTT 上游灌入 >184 KB 时，client `recvmbox` 满而 `rcv_wnd` 仍通告 `317–342 KB`，lwIP 置位 `pcb->refused_data != NULL`（`cr=1`）进入静默丢包模式（`tcp_in.c:435`），触发 Windows RTO 退避并放大尾败风险。
4. **MSS clamp 排除**：实测协商 `mss=1400`（DIRECT）/ `mss=1424`（D07）且 `rtx=0`；调小 MSS 只会等比例缩减 `12×MSS` 在途额度，进一步压低上传。

### 2. 单旋钮烧板采样对照（1 MiB 上传 ×3，4 MiB D07 下载 ×2）

`B0-diag` 在 `bridge_loop` 中临时增加 `cr`/`ucw`/`usw`/`mss`/`rto`/`rtx` 与 `end` 日志（最终镜像已移除临时 `log_up_end` 与多余字段，仅保留 `cr` 与 `mss`）。每组均 `rm -f sdkconfig && idf.py build` 并核对 `build/config/sdkconfig.h`。

| 指标 | `B0-diag`（基线 `524288 / 5760 / s4`） | `B1`（`131072 / 5760 / s2`） | `B2`（`524288 / 23040 / s4`） |
| --- | --- | --- | --- |
| **DUP1–3（DIRECT CF, 高 RTT）** | 0.497 / 0.728 / 0.566（中位 **0.566**） | 0.451 / 0.640 / 0.627（中位 **0.627**） | 0.607 / 0.756 / 0.974（中位 **0.756**） |
| DUP rc / 耗时 | 3/3 rc=0（16.87 / 11.52 / 14.81 s） | 3/3 rc=0（18.62 / 13.10 / 13.37 s） | 3/3 rc=0（13.83 / 11.10 / 8.61 s） |
| DUP `cr`（`refused_data`） | **1**（DUP1 2/3 tick, DUP3 1/3） | **0**（全部 9/9 tick；`cw=280–896 B`） | **1**（DUP1 1/3 tick，`ucw` 31K→15K） |
| DUP `us` / `sq` / `mss` | 416–832 B / **12–16** / 1400 | 416–1248 B / **13–16** / 1400 | 512–2152 B / **14–21** / 1400 |
| **PUP1–3（PROXY D07, 低 RTT）** | **4.189 / 3.694 / 3.160**（中位 **3.694**） | **3.835 / 4.041 / 3.718**（中位 **3.835**） | **2.639 / 2.438 / 2.381**（中位 **2.438**） |
| PUP rc / 耗时 / `sel` | 3/3 rc=0（2.00–2.65 s）, `sel=67–73` | 3/3 rc=0（2.08–2.26 s）, `sel=74` | 3/3 rc=0（3.18–3.52 s）, **`sel=82–219`** |
| **PDN1–2（PROXY D07 4 MiB）** | 1.810 / 1.623 Mbps（18.54 / 20.68 s） | `rc=35@12.26s` / **1.832 Mbps** | 1.821 / 1.864 Mbps（18.43 / 18.00 s） |
| `heap_min_free / internal` | dir 6932116/37324 · prx 6418356/37324 | dir 7052716/37356 · prx 6792768/37356 | dir 6881956/38556 · prx 6333740/38556 |

### 3. 决策：保留 `sdkconfig.defaults` 基线，接受高 RTT 上传为产品帽

- **`B1`（`WND=131072, RCV_SCALE=2`）**：完美消除 `cr=1`（全部采样 tick `0/13`）且省 ~374 KiB PSRAM、低 RTT 代理上传无损（3.835 Mbps），但 [SPEED-ITEM-123](SPEED-ITEM-123.md) 已证实新加坡 A01 存在 95% 乱序，缩窗会压低该类高乱序长距下载（320 KiB 时已由 5.0 掉至 3.2 Mbps）。
- **`B2`（`SND_BUF=23040`）**：抬高高 RTT DIRECT 上传（中位 `0.566 → 0.756 Mbps`，峰值 `0.974`，`sq=18–21`），但低 RTT PROXY 上传反由 `3.694` 跌至 `2.438 Mbps`（2 s tick 时 `rd=1050923`，尾段多耗 ~1.2–1.5 s 且 `sel=82–219`）、仍出现 `cr=1`，且与 [PR #9](PLAN-COLDSTART-CAPACITY.md) 缩减 `SND_BUF` 至 `5760` 消除 Edge 冷启动重置（2/4 → 4/4）的目标冲突。
- **因此保留 `WND=524288 / SND_BUF=5760 / RCV_SCALE=4 / RECVMBOX=128` 不变**：低 RTT 代理上传实测 3–4 Mbps，高 RTT 上传 ~0.5–0.8 Mbps 记为已测量的产品帽（零回归 item 123 与 PR #9）。
- **未来若需继续优化**（须重新评估冷启动与 A01 乱序）：可选方向为 (a) 仅对本地 USB client PCB 设更小接收窗（与 `RECVMBOX=128` 对齐）而保持上游 Wi-Fi PCB 为 `524288`（消除 `cr=1` 且不伤 A01）；或 (b) 独立复测 `WND=131072` 在 A01 95% 乱序下的退化幅度。

---

## 三、最终洁净构建烧板验收（`final_analysis.bin`）

最终代码保留：`routing_action_name()` + `route: decide ... action=%s` + `proxy_up` 2 s tick 的 `cr`/`mss` 观测字段（移除临时 `log_up_end` 与多余 PCB 打印）；`sdkconfig.defaults` 零改动。`test/run.sh` 13 套件 166/0，`idf.py build` 通过，`1,697,936 B`，`Hash of data verified.`，启动 `sta=True egress=wifi/wifi idx=138 heap=7220568/39828`。

| 腿 | 结果 | 关键日志 |
| --- | --- | --- |
| `F1_socks5h_google` | `rc=0`, 302 / 372 B / 1.70 s | `action=PROXY` / `SOCKS5 PROXY` |
| `F2_socks5h_chatgpt` | `rc=0`, 200 / 913926 B / 5.19 s | `action=PROXY` / `SOCKS5 PROXY` |
| `F3_http_google` | `rc=0`, 302 / 372 B / 1.87 s | `action=PROXY` / `CONNECT PROXY` |
| `F4_socks5_google_gp0` | `rc=35`, 0.08 s | `host=31.13.92.37 action=DIRECT` / `SOCKS5 DIRECT` |
| `F5_d07_gip_https_gp1` | `rc=0`, 302 / 372 B / 1.28 s | `host=142.251.152.119 action=PROXY` / `SOCKS5 PROXY` |
| `F6_up_proxy_1m` | `rc=0`, **2.817 Mbps** / 2.98 s | `action=PROXY` / `SOCKS5 PROXY` |
| `F7_up_direct_1m` | `rc=0`, **0.552 Mbps** / 15.21 s | `action=DIRECT` / `proxy_up:tick ... cr=1 us=1248 ...` |

---

## 四、改动清单与未改动项

- [components/routing/include/routing.h](../components/routing/include/routing.h)：新增 `routing_action_name(routing_action_t)`。
- [components/proxy_srv/proxy_srv.c](../components/proxy_srv/proxy_srv.c)：`route: decide` 改用 `action=%s`；`proxy_up` 2 s tick 新增 `cr`/`mss` 字段。
- [test/routing/test.c](../test/routing/test.c)：新增 `action_names` 单测。
- 文档：本报告、[docs/RESEARCH-CLASH-ZEROCONFIG.md](RESEARCH-CLASH-ZEROCONFIG.md)、[docs/ACCEPTANCE-WINDOWS-COVERAGE.md](ACCEPTANCE-WINDOWS-COVERAGE.md)。
- 未改动：`sdkconfig.defaults`、Windows 侧配置语义、geoip overlay 三层自愈、portal 视觉。
