# PLAN-WINDOWS-BENCH-EGRESS-HTTP-PROXY

> 双修复实施记录（问题① 上游出口盲区 + 问题② 普通 HTTP 绝对路径代理），基线 `main @ c8a6cef`，分支 `feat/win-bench-egress-http-proxy`。

**Goal:** 在不依赖 Windows NAT / 路由器静态路由的前提下，让 Windows 台架板子上电自恢复公网代理出口（含冷启动校时与 `DIRECT` / GEOIP DNS），并在 `:1080` 上原生支持普通 HTTP 绝对路径代理请求（`GET`/`POST`/`HEAD` 等 `http://host[:port]/path`，首行原样重放至上游）。

**Architecture:**
1. **出口自恢复（`egress=wifi` + 固件三项修复）**：
   - `components/config_web/persist.h` + `config_web.c`：新增 `wifi_should_auto_join()`，解耦 `setup_notice()` 的热点日志与 STA 自动重连，在 `ap_manual=true` 且已保存 Wi-Fi 时以 APSTA 共存方式上电自动加入 STA；失败一次后置 `sta_auto_failed` 锁存以免持续重试打扰，手动连接成功即清除。
   - `components/ss_core/sta_dns.{h,c}` + `stream_io.{h,c}`：新增纯 C `sta_ntp_parse()` 与绑定 `WIFI_STA_DEF` 的 `stream_sta_sync_time()`（依次查询 `pool.ntp.org`、`ntp.aliyun.com`、`time.cloudflare.com`），供 `setup_notice()` 在 `STA_UP && time(NULL) < 1700000000` 时完成冷启动校时（满足 VLESS+REALITY `time >= 1700000000` 与 TLS 校验）；`stream_resolve_v4()` 在 `via_wifi=true` 时走 `sta_lookup()`。
   - `components/proxy_srv/route_decide.h` + `proxy_srv.c`：新增 `proxy_direct_via_wifi()`，在 `egress=wifi` 下将非 `192.168.88.0/24` 的 `ROUTE_DIRECT` 与 GEOIP DNS 走 `WIFI_STA`，保留 USB 子网（`192.168.88.0/24`）本地直连。
2. **普通 HTTP 绝对路径代理**：
   - `components/proxy_srv/handshake.{h,c}`：将 `http_connect()` 替换为共享 authority/port 解析（`parse_port()`、`parse_authority()`）+ 统一 `http_request()`；识别 `CONNECT`（行为保持不变，要求显式端口、吞至 `\r\n\r\n` 保护 pipelined ClientHello）与大写方法 + `http://` 绝对路径请求（默认端口 80，保留原始请求行至 `replay[PROXY_REPLAY_MAX]`，其余头与 body 留在 socket 中由 `bridge()` 原样透传）；复用 `proxy_handshake()` 既有 host 字符合法性校验与 SOCKS 地址编码。
   - `components/proxy_srv/proxy_srv.c`：新增 `proto_label()` 日志标签（`SOCKS5` / `HTTP` / `CONNECT`）；普通 HTTP 不发送 `200 Connection Established`，改为将 `target.replay` 原样写入上游直连或隧道，失败时回 `502 Bad Gateway`。

**Tech Stack:** ESP-IDF v5.5.6 / ESP32-S3 / lwIP / mbedTLS / `test/run.sh`（13 套件 / 133 测试）。

## 问题① 上游出口方案对比与选型

台架环境：`DESKTOP-F6HSJS9`（Microsoft Windows 10 专业版 `10.0.19045` / 19045，DHCP `10.0.0.141/24`，网关 `10.0.0.2`），板子 USB `192.168.88.1/24` ↔ Windows `UsbNcm Host Device` `192.168.88.2/24`，板子 NVS 已保存 `XX_Home_2.4G` 且 `ap_manual=true`。

| 候选方案 | 台架证据与可行性 | 结论 |
| --- | --- | --- |
| **A. STA 连家里 Wi-Fi（`egress=wifi`）+ 固件自恢复** | 零主机配置、零路由器改动；修复 APSTA 启动互锁、冷启动 STA SNTP 回退与 `DIRECT`/GEOIP-DNS 出口绑定后，冷启动自动恢复 `AP ON \| STA UP` 并通过全部 4 项代理验证 | **采用** |
| B. 路由器静态路由 `192.168.88.0/24 via 10.0.0.141` | 需路由器管理权限、`10.0.0.141` 现为 DHCP 租约、仍需开启 Windows IP 转发与防火墙规则，换网络/换电脑即失效 | 放弃 |
| C. Windows WinNAT（`New-NetNat`） | 实测 `Get-NetNat` 报 `HRESULT 0x80041010 (Invalid class)`（`MSFT_NetNat` 类不存在）；Hyper-V / Containers / VirtualMachinePlatform 全为 `Disabled`（`HypervisorPresent=False`）；启用需重启且 Home 版无此功能；`netsh routing ip nat` 不存在；ICS 会强占 `192.168.137.1/24` | 放弃 |
| D. 板子侧改动替代方案 | 固件已具备 `WIFI_STA_DEF` 上行与 `stream_use_wifi()` 线程本地接口绑定，最小增量修复即并入方案 A | 并入 A |

### 固件侧三个根因

1. `components/config_web/config_web.c` 的 `setup_notice()` 原为互斥 `if (portal) ... else if (!(STA_UP) ...)`；当 NVS `ap_manual=true` 时上电即进入 `portal=true`（`WIFI_MODE_APSTA`），导致 STA 永不自动重连。
2. `components/tunnel/reality.c` 校验 `time(NULL) >= 1700000000`，而 `esp_netif_sntp` 绑定默认接口 `USB_NCM`；在无主机 NAT 的 Windows 台架上冷启动时间停留在 1970，VLESS+REALITY 握手必败。
3. `components/proxy_srv/proxy_srv.c` 的 `ROUTE_DIRECT` 与 `resolve_target_ip()` 始终经 `USB_NCM` 出网，即便 `egress=wifi` 时访问直连站点（如 `http://example.com/`）也会失败。

## File Structure

| 文件 | 改动 |
| --- | --- |
| `components/config_web/persist.h` | 新增 `wifi_should_auto_join()` 纯函数 |
| `components/config_web/CMakeLists.txt` | `PRIV_REQUIRES` 增加 `ss_core` |
| `components/config_web/config_web.c` | 解耦 `setup_notice()` AP 日志与 STA 自动重连、增加 `sta_auto_failed` 锁存与冷启动 STA SNTP 调用 |
| `components/ss_core/sta_dns.{h,c}` | 新增 `sta_ntp_parse()` |
| `components/ss_core/include/stream_io.h`, `stream_io.c` | `stream_resolve_v4()` 支持 `via_wifi`；新增 `stream_sta_sync_time()` |
| `components/proxy_srv/route_decide.h` | 新增 `proxy_direct_via_wifi()` 纯函数 |
| `components/proxy_srv/handshake.{h,c}` | 新增 `PROXY_REPLAY_MAX`、`http_plain`、`replay`；统一 `CONNECT` 与普通 HTTP 绝对路径解析 |
| `components/proxy_srv/proxy_srv.c` | `ROUTE_DIRECT` / GEOIP DNS 跟随 `wifi_egress`；`HTTP` 绝对路径首行原样重放；日志输出 `HTTP`/`CONNECT`/`SOCKS5` |
| `test/config_web/test.c` | +1 `apsta_auto_join_respects_ap_manual_and_failure_latch`（27 → 28） |
| `test/ss_core/test.c` | +1 `sta_ntp_reply_parser`（5 → 6） |
| `test/proxy_srv/test.c` | +5 HTTP 绝对路径与 `proxy_direct_via_wifi` 用例（18 → 23） |
| `docs/HOST-SETUP.md`, `README.md`, `docs/readme/README.zh-CN.md` | 更新 Windows 推荐出口说明、去除旧 GET caveat、同步测试计数 `126` → `133` |

## Global Constraints

- 不修改 `managed_components/`，不提交 `sdkconfig` / `build/`，不执行 `idf.py fullclean`。
- 保持 `USB_NCM` 为 `default_netif` 与 `192.168.88.1/24`（dhcps 发 `.2`）不变；订阅更新、节点探测、`192.168.88.0/24` 本地直连仍走 `USB_NCM`。
- 保持 SOCKS5 与 HTTP CONNECT 握手/响应/pipelined ClientHello 行为不变；host 字符合法性校验沿用 `proxy_handshake()` 既有逻辑。
- host 测试基线 13 套件只增不减：`126` → **`133`**（0 失败，0 忽略）。

## Review Focus

1. **`ap_manual=true` 失败锁存**：自动重连失败一次即置 `sta_auto_failed=true`，避免每 500 ms 反复打断 AP；手动连接成功即清除。
2. **HTTP 绝对路径安全边界**：拒绝相对路径、`https://`、小写方法、非 `HTTP/1.0`·`1.1`、空 host、端口 `0`/`>65535`/非数字、userinfo `@`、非法 host 字符、非法方括号非 IPv6、URI 空格、NUL 字节及超过 `PROXY_REPLAY_MAX`（2048 B）的请求行。
3. **重放边界**：仅消费并缓存首行（含 `\r\n`），请求头与 body 留在客户端 socket 中交由 `bridge()` 原样转发；普通 HTTP 不向客户端发 `200 Connection Established`。
4. **冷启动 SNTP**：仅在 `STA_UP && time(NULL) < 1700000000` 时执行，失败按 30 × 500 ms（15 s）间隔重试；成功设置系统时间并打 `sntp: STA synced ...`。

## Tasks

- [x] T1 方案①评估与固件修复（`d0bbfa7`）：APSTA 自动重连 + STA SNTP 回退 + `wifi` 模式 DIRECT/GEOIP-DNS。
- [x] T2 方案②普通 HTTP 绝对路径握手与原样重放（`fcf1fe5`）。
- [x] T3 主机测试扩展：`bash test/run.sh` → **13 Suites / 133 Tests / 0 Failures / 0 Ignored**。
- [x] T4 `idf.py build` 通过：`esp32_vpn.bin` = `0x199f60`（1,679,200 B，85% free）。
- [x] T5 Windows 台架实测复验（先持久化 `egress=wifi`，`COM3` 烧录 `0x20000` 校验通过，冷启动不碰 `/api/sta` 自动恢复）。
- [x] T6 更新 `docs/HOST-SETUP.md`、`README.md`、`docs/readme/README.zh-CN.md` 与本文档，提 PR。

## Bench Verification Evidence (2026-12-19)

烧录校验：`esptool v5.7.0` 经 `COM3`（`COM6@1200` 触发）写入 `0x20000`，`1679200` bytes，hash 校验通过并硬复位。

冷启动后状态（未调用 `/api/sta`）：
```text
sta=True ap=True ap_manual=True ssid=XX_Home_2.4G ip=10.0.0.167 usb=True usb_ip=192.168.88.1 egress=wifi nvs.egress=True uptime_s=25 proxy=ready error=
```

Windows `curl.exe` 复验结果：

| 用例 | 命令 | 返回 |
| --- | --- | --- |
| HTTPS CONNECT（主验收） | `curl.exe -s -o NUL -w "%{http_code}" -x http://192.168.88.1:1080 --max-time 15 https://www.gstatic.com/generate_204` | `204`（rc=0） |
| 普通 HTTP 绝对路径（PROXY） | `curl.exe -s -o NUL -w "%{http_code}" -x http://192.168.88.1:1080 --max-time 15 http://www.gstatic.com/generate_204` | `204`（rc=0） |
| 普通 HTTP 绝对路径（DIRECT） | `curl.exe -s -o NUL -w "%{http_code}" -x http://192.168.88.1:1080 --max-time 15 http://example.com/` | `200`（rc=0） |
| SOCKS5h 回归 | `curl.exe -s -o NUL -w "%{http_code}" -x socks5h://192.168.88.1:1080 --max-time 15 https://www.gstatic.com/generate_204` | `204`（rc=0） |

`COM6`（115200）同步抓取的 `proxy:` 日志：
```text
I (28471) proxy: CONNECT PROXY port=443 via=WIFI_STA src=10.0.0.167
I (29701) proxy: HTTP PROXY port=80 via=WIFI_STA src=10.0.0.167
I (31431) proxy: HTTP DIRECT port=80 via=WIFI_STA
I (32331) proxy: SOCKS5 PROXY port=443 via=WIFI_STA src=10.0.0.167
```

VLESS+REALITY 节点（`JP`）冷启动即连通返回 `204`，证实 STA SNTP 回退校时成功生效；LCD 状态日志同步显示 `wifi="AP ON | STA UP" vpn=1`。
