# Boot Egress 自动判档与手动 `wifi→host` 确认弹框

基线 `main@709bc71`，分支 `feat/boot-egress-probe`。主机设置与使用说明见 [HOST-SETUP](HOST-SETUP.md)，运行时兜底背景见 [PLAN-ZEROCONFIG-EGRESS-FAILOVER](PLAN-ZEROCONFIG-EGRESS-FAILOVER.md) 与 [RESEARCH-CLASH-ZEROCONFIG](RESEARCH-CLASH-ZEROCONFIG.md)。

## 目标与架构

1. **上电检查（每次上电无条件执行，不依赖持久档与 STA 状态）**
   - `components/ss_core/egress.h`（仅加性追加）：`egress_probe_primary_ms()` / `egress_probe_remaining_ms()` 在总预算（3000 ms）内分配主备探测超时。
   - `components/ss_core/include/stream_io.h` + `stream_io.c`：新增字面 IP 探测入口 `stream_probe_host_ip()` 与 `stream_probe_host_uplink()`（仅 `inet_pton` + `SO_BINDTODEVICE` 绑 `USB_NCM`，**零 DNS**，主 `223.5.5.5:53` 备 `1.1.1.1:53`，建连后立即 `close`，不发应用数据、不改动 PR #4 的 `egress` 内存状态与 `stream_probe_host(host, port)` 签名）。
   - `components/usb_gadget/{include/usb_gadget.h,usb_gadget.c}`：新增 `usb_gadget_host_leased()`（在 `usb_dhcps_cb()` 置位），让上电探测等待主机枚举及 DHCP `.2` 租约稳定，不触碰任何 USB / MS OS 2.0 描述符。
   - `components/config_web/boot_egress.h`：纯 C11 状态机 `boot_egress_decide(probes, count, now_ms)` —— 首通→`host`；首败→`retrying`（`now_ms + 30000`）；二探通→`host`；双败→`wifi`；`usb_link == false` 即使 `host_ok == true` 也不得判定通过。
   - `components/config_web/config_web.c`：
     - `boot_egress_task()` 在内部 RAM 栈（5120 B，核 0）启动，满足 NVS 写栈要求；预等待 USB link（最多 5 s）与 DHCP 租约（最多 4 s + 500 ms 稳定）。
     - `apply_boot_egress()` 按 `changes`→`lock` 锁序写 NVS `egress` 并重置 PR #4 运行态；通过 `egress_manual_gen` 代次号保证手动切档可取消尚在休眠/探测的上电任务。
     - `GET /api/status` 作为 `GET /api/nodes` 同构别名暴露，新增 `boot_egress: {state, attempts, host_ok, ms}` 字段；新增 `GET /api/egress/probe` 实时运行一次 `stream_probe_host_uplink(3000, &ms)` 并返回 `{ok, usb, ms}`。
2. **手动 `wifi→host` 确认弹框**
   - `components/config_web/www/{index.html,app.js}`：复用 PR #9 的模态容器（`.modal.modal-wide` + `openOverlay`）、复制助手（`copyText`）与 `toast` 先例；内置 `zh` / `en` 双语字典（默认 `zh`，随 `<html lang="en">` 或 `?lang=en` 切英文）。
   - 打开时异步拉 `GET /api/egress/probe`，显示「host 路：通 / 不通」与重新探测按钮；不通时显示 Windows NAT 配方 `New-NetNat -Name EspNat -InternalIPInterfaceAddressPrefix 192.168.88.0/24`、前置可选功能说明（`Containers / VirtualMachinePlatform / Microsoft-Hyper-V-All`）及复制按钮；通时配方隐藏。
   - 确认 → `POST /api/egress {"name":"host"}` → 立即跑两次探测验证；仍不通时档位**保持 `host`**（上游交由 PR #4 failover 走 STA），toast「host 路不通，上游暂走 Wi-Fi」；取消 → 不发 POST，档位留 `wifi`；`host→wifi` 方向不弹框立即生效。
   - 网络页「出口与 USB 链路」卡片新增「host 路探测」状态行。

## 与 PR #4 的边界

- 未修改 `components/proxy_srv/proxy_srv.c`、USB 描述符（`usb_msos20.h` / `tusb_conf.h` / `usb_address.h` / `usb_desc_*`）或 PR #4 既有 `egress.h` 函数签名与逻辑。
- 运行时 `host→STA` 2.5 s 兜底 latch 与 60 s 双确认回切保持原样。
- `wifi` 档下 `host_monitor` 仍保持 `reset`，**未**新增 `wifi→host` 慢速自动升级探针（升级仅走上电重判或手动弹框）。

## 构建与主机测试

2026-12-19，ESP-IDF v5.5.6，使用仓库 `sdkconfig.defaults`。

```text
test/run.sh      13 suites / 142 Tests / 0 Failures / 0 Ignored
node --check     components/config_web/www/app.js -> OK
idf.py build     esp32_vpn.bin binary size 0x19af70 bytes (1,683,312 B). Smallest app partition is 0xb00000 bytes. 0x965090 bytes (85%) free.
SHA256 app       66b59e5a448bad8a5a2fff4fa01abfa66a8a74fbef2c35ccc4bd1748718f0698
SHA256 storage   c165824c72dab94357ed85166ba79cd9d915039c08e9cacf1d539075960fb6b8 (4,063,232 B)
```

新增 5 个主机单测：
- `test/ss_core/test.c`（10 → 11）：`egress_literal_probe_budget_split`
- `test/config_web/test.c`（28 → 32）：`boot_egress_first_probe_ok_selects_host`、`boot_egress_first_fail_then_retry_ok_selects_host`、`boot_egress_double_fail_selects_wifi`、`boot_egress_dead_usb_link_cannot_pass_and_falls_to_wifi`

## Windows 台架复验

环境：`DESKTOP-F6HSJS9`（`10.0.0.141`），`COM6@1200` 进下载模式、`COM3` 烧录 `0x20000`（`esp32_vpn.bin`）与 `0xC20000`（`storage.bin`），保留 `nvs`（`0x9000`）和 `nodecache`（`0xB20000`），两分区均 hash 校验通过。

| 场景 | 条件 | 期望 | 实测结果（HTTP / 秒数 / 出口） |
| --- | --- | --- | --- |
| 1. 裸机 boot 降档 | `Remove-NetNat EspNat` 后硬复位 | 双探败 → `egress=wifi`（NVS），代理走 `WIFI_STA` | 首探 `3010ms` 败（早于 STA 取 IP）、30 s 后二探 `3010ms` 败 → `egress=wifi`（`nvs.egress=true`）；HTTPS `204 / 0.837`、HTTP 绝对路径 `204 / 0.519`、HTTP DIRECT `200 / 2.112`、SOCKS5h `204 / 0.841`，全 `via=WIFI_STA` |
| 1b. 手动 `host` + 无 NAT 兜底 | `POST /api/egress {"name":"host"}` | PR #4 运行时兜底 `via=WIFI_STA` | `host dial failed, fallback via=WIFI_STA`；HTTPS `204 / 3.333`、HTTP 绝对路径 `204 / 0.517`、HTTP DIRECT `200 / 0.443`、SOCKS5h `204 / 0.823`，全 `via=WIFI_STA` |
| 2. 加回 NAT 后 boot 双向自愈 | `egress=wifi` 存于 NVS，`New-NetNat` 后硬复位 | 首探通 → `egress=host`（NVS），代理走 `USB_NCM` | `boot egress: attempt 1 OK (16ms) -> host`（`nvs.egress=true`，早于 Wi-Fi 关联）；HTTPS `204 / 0.878`、HTTP 绝对路径 `204 / 2.091`、HTTP DIRECT `200 / 0.539`、SOCKS5h `204 / 0.800`，全 `via=USB_NCM` |
| 3a. 网页弹框（无 NAT，`wifi→host`） | `egress=wifi` 点 `host` | 模态打开、显示「不通」+ NAT 配方 + 复制按钮；取消留 `wifi`；确认留 `host` + toast 警告 | 模态打开、`status="不通"`、配方可见且复制 toast 含完整命令；取消后 `modal=false`、`egress=wifi`；确认后显示「已切至 host，正在验证 host 路（第 1/2 次）…」，结束后 `egress=host`、toast「host 路不通，上游暂走 Wi-Fi」 |
| 3b. 网页弹框（有 NAT，`wifi→host`） | `egress=wifi` 点 `host` | 模态打开、显示「通」、配方隐藏；确认后 200 + 成功 toast | 模态打开、`status="通（13 ms）"`、`recipeHidden=true`；确认后 `egress=host`、toast「已切换为主机网络，host 路连通。」 |
| 3c. 网页直切（`host→wifi`） | `egress=host` 点 `wifi`（含 `?lang=en` 复测） | 无弹框立即生效 | `modal=false`、`egress=wifi`；中文 toast「代理出口已切换为自身 Wi-Fi。」、英文 toast「Switched egress to onboard Wi-Fi.」 |
| 4. 终态 | 复验完毕 | `egress=host`，`EspNat Active=True` | `egress=host`、`nvs.egress=True`、`usb=True`、`sta=True`、`EspNat Active=True` |

### 串口摘录

```text
# Case 1 (EspNat removed)
W (4972) config: boot egress: attempt 1 failed (3010ms, usb=1), retrying in 30s
I (5292) config: STA LAN ip=10.0.0.167
W (37982) config: boot egress: attempt 2 failed (3010ms, usb=1) -> wifi
I (53402) proxy: CONNECT PROXY port=443 via=WIFI_STA src=10.0.0.167
I (54262) proxy: HTTP PROXY port=80 via=WIFI_STA src=10.0.0.167
I (56052) proxy: HTTP DIRECT port=80 via=WIFI_STA
I (56952) proxy: SOCKS5 PROXY port=443 via=WIFI_STA src=10.0.0.167

# Case 2 (EspNat restored, rebooted from NVS egress=wifi)
I (1982) config: boot egress: attempt 1 OK (16ms) -> host
I (5312) config: STA LAN ip=10.0.0.167
I (23792) proxy: CONNECT PROXY port=443 via=USB_NCM src=192.168.88.1
I (24632) proxy: HTTP PROXY port=80 via=USB_NCM src=192.168.88.1
I (26672) proxy: HTTP DIRECT port=80 via=USB_NCM
I (27292) proxy: SOCKS5 PROXY port=443 via=USB_NCM src=192.168.88.1
```

## 弹框截图

- **NAT 关闭（探测不通，配方与复制按钮可见）**：![host 路不通模态](assets/egress-modal-fail.png)
- **NAT 开启（探测连通，配方隐藏）**：![host 路连通模态](assets/egress-modal-ok.png)

## macOS（`en17`）格说明

本次板子物理连接在远端 Windows 台架（`10.0.0.141`），macOS 本机未见 `/dev/cu.usb*`，故未实测 macOS `en17` 插拔；预期在默认未开启 PF NAT 与 `net.inet.ip.forwarding=0` 的 macOS 上双探败后自动降档为 `wifi`（待板子回插 macOS 时补跑）。

## 偏差与取舍清单

1. **手动确认重试间隔为 1 s（上电为 30 s）**：上电后台任务严格按 30 s 重试；手动弹框点击「确认切换」后为避免 UI 模态卡死约 36 s，二次探测间隔缩短为 1 s。
2. **双语范围**：现有控制台全文为 `zh-CN` 且无全局 i18n 框架，本任务仅在新增 `wifi→host` 弹框、相关 toast 与探测状态行内建 `zh` / `en` 字典（默认 `zh`，支持 `<html lang="en">` 与 `?lang=en`），未重写其余既有中文界面。
3. **LittleFS `geoip` 覆盖缓存**：为部署更新后的 `www/{index.html,app.js}`，本次烧录了 `0xC20000`（`storage.bin`），板上原 LittleFS `geoip` 覆盖文件被清回内置 CN blob（`4134 v4 + 1293 v6`，`nvs.geoip_blob=False`）；NVS 中其余 12 项审计键全部保留一致。
4. **配方命令换行**：`egress-modal-fail.png` 中长参数 `-InternalIPInterfaceAddressPrefix` 因 `word-break:break-all` 发生词内换行，不影响复制按钮写入剪贴板的完整命令，留作后续轻微样式优化。
5. **macOS 格未接板**：仅完成 Windows 全套硬件与双态浏览器实测，macOS `en17` 待后续有板接入补测。
