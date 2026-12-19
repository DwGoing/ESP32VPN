# Proxy 口本地直服门户（`fix/proxy-local-portal`）

基线 `65d55dc`（已 rebase 到 `main @ 7afe720`，兼容 PR #6 双路 RTT/打断中继改动），分支 `fix/proxy-local-portal`。相关背景见 [RESEARCH-CLASH-ZEROCONFIG](RESEARCH-CLASH-ZEROCONFIG.md)、[PLAN-WINDOWS-BENCH-EGRESS-HTTP-PROXY](PLAN-WINDOWS-BENCH-EGRESS-HTTP-PROXY.md) 与 [PLAN-DUALPATH-RTT-INTERRUPT](PLAN-DUALPATH-RTT-INTERRUPT.md)。

## 症状与根因

在基线 `65d55dc` 上，经代理口 `:1080` 访问板子自家门户 `192.168.88.1` 会失败：
- 原先记录：绝对 URI `curl -x http://192.168.88.1:1080 http://192.168.88.1/` 报 `000`（12 s 超时），串口仅见 `proxy: HTTP DIRECT port=80 via=USB_NCM`。
- 本次复现（Windows 台架 `DESKTOP-F6HSJS9`）：
  - `curl.exe -x http://192.168.88.1:1080 --max-time 6 http://192.168.88.1/` → `code=000 time=0.015586 rc=52`（`Empty reply from server`）
  - `curl.exe -x http://192.168.88.1:1080 -k --max-time 6 https://192.168.88.1/` → `code=000 time=0.013651 rc=56`
  - `curl.exe -x socks5h://192.168.88.1:1080 --max-time 6 http://192.168.88.1/` → `code=000 time=0.019505 rc=52`
  - 对照直连 `--noproxy '*' http://192.168.88.1/` → `code=200 time=0.093135 rc=0`

代码与实测共同定位出三层根因（加一项平台硬约束）：
1. **自拨被 `gateway_accepts` 拒绝**：`proxy_srv` 将 `192.168.88.1:80` 判为 `ROUTE_DIRECT` 经 `USB_NCM` 自拨 `192.168.88.1:80`，lwIP 环回后 `local = peer = 192.168.88.1`；`config_web` 的 `local_only()` → `gateway_accepts()` 在 `USB_IP` 上严格要求 `peer == 192.168.88.2`，立即关 socket。
2. **`esp_http_server` 不匹配绝对 URI**：即使放行自连，`proxy_srv` 重放的首行 `"GET http://192.168.88.1/ HTTP/1.1\r\n"` 会被原样写入 `r->uri`，无法命中 `/`、`/app.js`、`/api/*` 等路由。
3. **固件无 443 HTTPS 门户**：`config_web.c` 仅启动 `:80` `httpd_start()`，不存在 TLS/443 服务。
4. **PSRAM 栈写 flash 禁忌**：`proxy_srv` 的 `"relay"` worker 栈在 PSRAM（`MALLOC_CAP_SPIRAM`），直接调 LittleFS（`fopen`/`fread`）或 NVS 会触发 `esp_task_stack_is_sane_cache_disabled()` 断言崩溃。

## 方案选型

| 候选 | 评估 | 结论 |
| --- | --- | --- |
| **1. `proxy_srv` 短路回调 + `config_web` `httpd_queue_work`** | 不碰 `gateway_accepts`、USB 描述符与 `egress` 状态机；`gproxy=true` 下仍不锁死门户；复用 `httpd` 既有 14,336 B 内部 RAM 栈执行 LittleFS/NVS，零额外栈内存与崩溃风险；加性最小耦合 | **采用** |
| 2. 修 lwIP loopback 自拨 | 违反「不动 `gateway_accepts`」约束；仍卡在 `esp_http_server` 不认绝对 URI；白耗 socket 与环回 pbuf（`LWIP_LOOPBACK_MAX_PBUFS=8` vs 60 KB 静态资源） | 放弃 |
| 3. 门户 `httpd` 兼听 `:1080` | `:1080` 需同时支持 SOCKS5（`0x05`）、HTTP CONNECT（含 pipelined ClientHello）与普通 HTTP 绝对 URI，`esp_http_server` 无法替代现有 listener | 放弃 |

## 架构与改动文件

| 文件 | 改动 |
| --- | --- |
| `components/proxy_srv/route_decide.h` | 加性新增 `proxy_local_action_t`、`proxy_usb_self()`、`proxy_local_portal_action()`（保留既有 `proxy_usb_local()` / `proxy_direct_via_wifi()` 不变） |
| `components/proxy_srv/include/proxy_srv.h` | 加性新增 `proxy_local_portal_fn` 与可选回调 `proxy_cfg_t.serve_local_portal` |
| `components/proxy_srv/proxy_srv.c` | 在 `proxy_handshake()` 之后、`gproxy`/规则分流之前判定 `(target.host, target.port, self_ip)`；`80` 走回调并打 `via=LOCAL_PORTAL`，非 `80` 直接 `proxy_reply(..., false)`（502/SOCKS5 失败）并打 `rejected via=LOCAL_PORTAL` |
| `components/config_web/local_portal.{h,c}` | 新增纯 C11 模块：请求行规范化（绝对 URI / origin-form，剥 `#fragment`，`?q` 归一为 `/?q`）、头解析（拒绝 `Transfer-Encoding`、NUL、冲突 `Content-Length`、超 36864 B 报 `413`、支持 `Expect: 100-continue`）、路由表匹配（未知路径 `404`、错误方法 `405`）、socket 读写与 `Connection: close` 响应格式化 |
| `components/config_web/config_web.c` | 抽取 `build_status_resp()`、`build_egress_probe_resp()`、`handle_post_resp()` 供 `:80` 与 `:1080` 共用（`/save` 显式匹配路径）；新增引用计数 `local_portal_job_t` 与 `config_serve_local_portal()` 经 `httpd_queue_work()` 投递至 `httpd` 内部 RAM 栈执行（15 s 超时保护），`:80` 与 `gateway_accepts` 行为不变 |
| `components/config_web/include/config_web.h` | 声明 `config_serve_local_portal()` |
| `components/config_web/CMakeLists.txt` | 注册 `local_portal.c` |
| `main/main.c` | 设置 `.serve_local_portal = config_serve_local_portal` |
| `test/run.sh`, `test/proxy_srv/test.c`, `test/config_web/test.c` | 接入 `local_portal.c`，新增 7 项主机单测（`proxy_srv` 23→25，`config_web` 32→37） |
| `README.md`, `docs/readme/README.zh-CN.md` | 同步主机测试计数（rebase 到 `7afe720` 后 `146` → `153`） |

硬约束核对：`components/usb_gadget/`、`components/ss_core/`、`components/config_web/ingress.h`、`local_client()`、`config_proxy_client()`、`local_only()` 均零改动。

## 关键取舍

1. **仅拦截 `192.168.88.1` 与连接本地地址（`getsockname()`）**：`192.168.88.2`（USB 主机 PC）、路由器 `10.0.0.2` 与域名全部保持原路由（`PROXY_LOCAL_NONE`）。若经 `192.168.88.1:1080` 请求 STA IP `10.0.0.167:80`，`getsockname()` 为 `192.168.88.1` 而非 `10.0.0.167`，会按原路经 `WIFI_STA` 访问；若经 `10.0.0.167:1080` 访问 `10.0.0.167:80` 则直接命中 `LOCAL_PORTAL`。
2. **仅直服 80 端口，其余自身端口快速拒绝**：固件无 443 HTTPS 服务；对 `192.168.88.1:443/8080/1080` 等直接回 `502 Bad Gateway` / SOCKS5 失败，避免自拨挂死或自代理回环。
3. **未知路径返回 `404 Not Found`**：不复用 AP 配网时的 `302 → http://192.168.4.1/` 劫持跳转（USB 侧不可达 `192.168.4.1`）。
4. **强制 `Connection: close`**：保护 `proxy_srv` 的 4 worker 中继池不被 keep-alive 长占。
5. **在 `proxy_srv` worker 读请求、在 `httpd` 上下文跑业务**：慢客户端不会阻塞 `:80` 网页服务；LittleFS 与 NVS 全程留在 `httpd` 的内部 RAM 栈中，不触碰 PSRAM 栈。
6. **位于 `gproxy`/规则判定之前**：开启全局 `PROXY` 时仍可通过代理访问本地门户切回或排障。

## 构建与主机测试

2026-12-20，ESP-IDF v5.5.6，`sdkconfig.defaults`（rebase 到 `main @ 7afe720` 后复跑）：

```text
test/run.sh      13 suites, 153 tests, 0 failures, 0 ignored
idf.py build     esp32_vpn.bin binary size 0x19d1a0 bytes (1,692,064 B). Smallest app partition is 0xb00000 bytes. 0x962e60 bytes (85%) free.
SHA256 app       a7882cd4c421802b23ca8ef377e230696ccd25fbe846a0601f2e276d99f2b9a3
```

（rebase 前在 `65d55dc` 上亦完整通过 `13 suites, 149 tests` 与 `0x19c7b0` / `1,689,520` B 构建。）

修改与新增源文件编译零警告。新增单测：
- `test/proxy_srv/test.c`（23 → 25）：`usb_self_matches_board_ip_only`、`local_portal_action_ports_and_self_ip`
- `test/config_web/test.c`（32 → 37）：`local_portal_request_line_normalizes_absolute_and_origin`、`local_portal_headers_parse_and_reject`、`local_portal_route_matching`、`local_portal_socket_read_plain_empty_headers_and_post_pipelined`、`local_portal_response_write_get_and_head`

## Windows 台架复验

环境：`DESKTOP-F6HSJS9`（`10.0.0.141`），`COM6@1200` → `COM3`，`esptool v5.7.0` 仅烧录 `0x00020000`（`1689520` bytes，`Hash of data verified.`），保留 `nvs`、`nodecache`、`storage`。终态 `sta=True ip=10.0.0.167 ap=True usb=True usb_ip=192.168.88.1 egress=wifi gproxy=False proxy=online`，12 项既有 NVS 审计键全部保留 `True`（`geoip_blob=False` 同烧录前）。

| 用例 | 实测结果 | 串口日志 |
| --- | --- | --- |
| `GET http://192.168.88.1/`（HTTP 代理） | `code=200 size=61810 time=0.288220 rc=0` | `HTTP LOCAL port=80 via=LOCAL_PORTAL` |
| `GET http://192.168.88.1/?lang=en` | `code=200 size=61810 time=0.287839 rc=0` | `HTTP LOCAL port=80 via=LOCAL_PORTAL` |
| `GET http://192.168.88.1/app.js` | `code=200 size=58012 time=0.270061 rc=0` | `HTTP LOCAL port=80 via=LOCAL_PORTAL` |
| `HEAD http://192.168.88.1/` | `code=200 size=0 time=0.014397 rc=0` | `HTTP LOCAL port=80 via=LOCAL_PORTAL` |
| `GET /api/status?audit=1` | `code=200 size=15786 time=0.401166 rc=0`（`nodes=161 gproxy=False nvs_gp=True`） | `HTTP LOCAL port=80 via=LOCAL_PORTAL` |
| `GET /api/nodes?type=vless` | `code=200 size=11284 time=0.067760 rc=0`（`nodes=75`） | `HTTP LOCAL port=80 via=LOCAL_PORTAL` |
| `POST /api/gproxy {"gproxy":true}`（经代理） | `code=200 size=15585 time=0.102008`（`gproxy=True`） | `post: /api/gproxy len=15` / `NVS gproxy=1` |
| `GET /`（`gproxy=true` 下经代理） | `code=200 size=61810 time=0.286842` | `HTTP LOCAL port=80 via=LOCAL_PORTAL` |
| `POST /api/gproxy {"gproxy":false}`（恢复） | `code=200 size=15586 time=0.114108`（`gproxy=False`） | `post: /api/gproxy len=16` / `NVS gproxy=0` |
| `GET /does-not-exist` | `code=404 size=9 time=0.010525 rc=0` | `HTTP LOCAL port=80 via=LOCAL_PORTAL` |
| `DELETE /` | `code=405 size=18 time=0.009680 rc=0` | `HTTP LOCAL port=80 via=LOCAL_PORTAL` |
| `https://192.168.88.1/`（`CONNECT :443`） | `code=000 size=0 time=0.011745 rc=56`（快速拒绝） | `CONNECT LOCAL port=443 rejected via=LOCAL_PORTAL` |
| `GET http://192.168.88.1:8080/` | `code=502 size=0 time=0.009064 rc=56` | `HTTP LOCAL port=8080 rejected via=LOCAL_PORTAL` |
| `GET http://192.168.88.1:1080/` | `code=502 size=0 time=0.009672 rc=56` | `HTTP LOCAL port=1080 rejected via=LOCAL_PORTAL` |
| `SOCKS5h GET http://192.168.88.1/` | `code=200 size=61810 time=0.290210 rc=0` | `SOCKS5 LOCAL port=80 via=LOCAL_PORTAL` |
| `CONNECT -p GET http://192.168.88.1/` | `code=200 size=61810 time=0.301783 rc=0` | `CONNECT LOCAL port=80 via=LOCAL_PORTAL` |
| 直连 `--noproxy '*' http://192.168.88.1/` | `code=200 size=61810 time=0.269094 rc=0` | — |
| 路由器 `http://10.0.0.2/`（经代理） | `code=200 size=1280 time=0.038982 rc=0` | `HTTP DIRECT port=80 via=WIFI_STA` |
| `GET http://10.0.0.167/`（经 `88.1:1080`） | `code=200 size=61810 time=0.381833 rc=0` | `HTTP DIRECT port=80 via=WIFI_STA` |
| 回归 `https`（gstatic 204） | `code=204 time=5.310747 rc=0` | `CONNECT PROXY port=443 via=WIFI_STA src=10.0.0.167` |
| 回归 `socks`（gstatic 204） | `code=204 time=7.201933 rc=0` | `SOCKS5 PROXY port=443 via=WIFI_STA src=10.0.0.167` |
| 回归 `httpabs`（gstatic 204） | `code=204 time=1.398217 rc=0` | `HTTP PROXY port=80 via=WIFI_STA src=10.0.0.167` |
| 回归 `httpdirect`（example.com） | `code=200 size=577 time=5.300927 rc=0` | `HTTP DIRECT port=80 via=WIFI_STA` |

说明：`192.168.88.2:18088` 临时测试服务因 Windows 端监听/防火墙未响应（`direct rc=7`、`proxy rc=28`），未在板端触发 `LOCAL_PORTAL`；`192.168.88.2` → `PROXY_LOCAL_NONE` 已由 `test/proxy_srv/test.c` 单测覆盖。`COM6` 全程无 Guru Meditation、assert、watchdog 或重启，也无新 `via=` 挂死模式。

### 串口摘录

```text
I (60033) proxy: HTTP LOCAL port=80 via=LOCAL_PORTAL
W (63553) proxy: CONNECT LOCAL port=443 rejected via=LOCAL_PORTAL
W (63703) proxy: HTTP LOCAL port=8080 rejected via=LOCAL_PORTAL
W (63863) proxy: HTTP LOCAL port=1080 rejected via=LOCAL_PORTAL
I (64023) proxy: SOCKS5 LOCAL port=80 via=LOCAL_PORTAL
I (64463) proxy: CONNECT LOCAL port=80 via=LOCAL_PORTAL
I (65353) proxy: HTTP DIRECT port=80 via=WIFI_STA
I (75883) proxy: CONNECT PROXY port=443 via=WIFI_STA src=10.0.0.167
I (83973) proxy: SOCKS5 PROXY port=443 via=WIFI_STA src=10.0.0.167
I (85693) proxy: HTTP PROXY port=80 via=WIFI_STA src=10.0.0.167
I (91003) proxy: HTTP DIRECT port=80 via=WIFI_STA
I (107773) proxy: HTTP LOCAL port=80 via=LOCAL_PORTAL
I (107783) post: /api/gproxy len=15 raw='{"gproxy":true}'
I (107793) config: NVS gproxy=1
I (108113) proxy: HTTP LOCAL port=80 via=LOCAL_PORTAL
I (108583) proxy: HTTP LOCAL port=80 via=LOCAL_PORTAL
I (108583) post: /api/gproxy len=16 raw='{"gproxy":false}'
I (108603) config: NVS gproxy=0
```

### Rebase 后（`7afe720` + 本 PR）实机冒烟复验

`COM6@1200` → `COM3` 仅烧录 `0x00020000`（`1692064` bytes，`Hash of data verified.`）：
- `GET http://192.168.88.1/`（经代理）→ `code=200 size=61810 time=0.288351 rc=0`（`HTTP LOCAL port=80 via=LOCAL_PORTAL`）
- `GET http://192.168.88.1/api/status?audit=1`（经代理）→ `code=200 size=15874 time=0.400540 rc=0`，同时返回 `usb_ip='192.168.88.1'` 与 PR #6 字段 `egress_active='wifi'`, `egress_reason='wifi_only'`, `host_rtt_ms=-1`, `sta_rtt_ms=-1`（`gproxy=False`, `sta=True`, `proxy='ready'`）
- `https://192.168.88.1/` → `code=000 size=0 time=0.011690 rc=56`（`W (29693) proxy: CONNECT LOCAL port=443 rejected via=LOCAL_PORTAL`）
- 代理矩阵：`https 204 (3.012514s)`、`socks 204 (0.524307s)`、`httpabs 204 (0.280192s)`、`httpdirect 200 (0.420638s)`，全程无异常或重启，临时文件已清理。
