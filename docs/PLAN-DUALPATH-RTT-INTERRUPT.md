# 双路 RTT 选型与换路打断

基线 `65d55dc`，2026-12-20。保留 [boot 自动判档](PLAN-BOOT-EGRESS-PROBE.md)、手动配置、NVS 和 [host 业务快败](PLAN-ZEROCONFIG-EGRESS-FAILOVER.md)。运行中选路只改 RAM。

## 选路

- `wifi` 固定 STA，后台不探 host。独立的启动判档和手动探测 API 保留原行为。
- `host` 初始走 USB。等待 STA 首次取得地址后，复用每秒唤醒的 `host_monitor`，同一轮依次绑定 USB NCM 和 WIFI_STA_DEF 连接 `223.5.5.5:53`。用单调时钟计 TCP 建连耗时（含套接字准备，毫秒向下取整），建连即关。各用 1,500 ms（启动探针主地址的预算），无 DNS、无应用数据。只比较同一地址当轮的两个成功结果，避免备用地址和先前超时影响 RTT。该指标不能代表代理节点的完整业务延迟。
- 常规周期从一轮结束起约 60 s（`EGRESS_PERIOD_US`），沿用原恢复间隔，串行测量节省套接字。差值达到 `EGRESS_TOLERANCE_MS=50` 才按速度换路。该值用于过滤本地网络常见的毫秒级抖动并减少断流，偏向连接稳定性。USB 在用时 STA 快至少 50 ms 即换到 STA。因速度选中 STA 后，平局保持 STA，USB 快至少 50 ms 或仅 USB 探通时进入回切确认。
- 单次 USB 探针失败不会把业务锁在 STA。仍由真实拨号在 USB DNS + TCP 合计 2.5 s 失败后尝试 STA，仅 STA 建连成功才兜底。两路都失败不切。因故障兜底后，恢复检查通过且 STA 没有快到阈值即倾向恢复默认 USB。此时平局允许恢复，与按速度切到 STA 后的平局保持区分。
- 回切均需连续两轮满足条件。每轮还须经 USB 成功拨通当前节点的 TCP 端口（保留原 2.5 s 节点探针），无可探测节点时采用字面 IP 可达性。首次通过约 2 s（`EGRESS_CONFIRM_US`）后复核，中断则清零并等约 60 s。STA 网卡掉线时保留原有新拨号直接尝试 USB 的行为。
- 状态更新由 `egress_lock` 保护。监测任务在读取配置前取 generation，采样结束按 generation 验证。手动档位变更、boot 改档、成功兜底或自动换路会淘汰迟到结果。boot 的手动操作计数守卫保留。

## 中断范围

实际选路变化才增加 `switches`。关闭全部旧的 PROXY 与非 USB 子网 DIRECT relay，包括活跃连接和空闲连接。客户端看到 EOF 或连接关闭，可按自身策略重连。固件不重放数据。

每个工作线程在拨号开始记录切换次数，成功兜底的连接归入新路。进入 bridge 时将两端 fd 登记并复查切换次数，覆盖握手中发生切换的情况。切换时在独立互斥锁下对旧连接两端执行 `shutdown(SHUT_RDWR)`，解除 select 或套接字 I/O 等待。线程退出 bridge 时先注销，再由原有清理流程 close，防止误关复用的 fd。自旋锁中不做 socket I/O。不改握手协议、监听端口、60 s 空闲超时、USB 描述符、DHCP 和独立节点测试。

以下操作不会触发打断。

- 同一路重连、同档重复提交、自动 STA 变为固定 STA。
- 仅刷新 RTT、差值未达到换路条件、恢复首轮成功、复核失败、过期结果。
- DNS 查询或独立探测、单次业务失败但 STA 未接通。
- 固定 USB 子网 DIRECT、Web 管理连接、监听 socket 和切换后建立的新连接均不在旧 relay 清理范围。

## 观测

`GET /api/status` 与共享处理器的 `/api/nodes` 保留配置档位 `egress`，新增以下字段。网页和 LVGL 保持原展示。

| 字段 | 含义 |
| --- | --- |
| `host_rtt_ms`、`sta_rtt_ms` | 最近一次周期探测耗时，-1 表示未采到或失败。业务兜底不覆盖上轮测量，切档清空。 |
| `egress_active` | 当前拨号选择 `host` 或 `wifi`，不含固定 USB 本地直连。 |
| `egress_reason` | `wifi_only`、`host_first`、`host_faster`、`sta_faster`、`tolerance`、`dial_fallback`、`host_confirming`、`host_recovered`、`node_unreachable`、`sta_hold` 或 `sta_down`。 |

## 验收

`test/run.sh` 13 套件，142 → 146 Tests，0 Failures，0 Ignored。新增 ss_core 用例覆盖 49/50 ms 边界、采样周期、两路失败、两种 STA 选择原因、复核清零、过期结果及打断条件。ESP-IDF 5.5.6 `idf.py build` 成功，`esp32_vpn.bin` 为 `0x19b990` 字节，应用分区余 85%。Windows 台架仅刷写 COM3 的 `0x20000`，esptool 校验通过，SHA256 为 `156fa0cbc617fae52a98ee03dc901db8a418f7e57a7429344130d3055ec3da43`。

### Windows 实测

Windows 10、UsbNcm.sys、DHCP `192.168.88.2/24`，代理 `192.168.88.1:1080`。台架原为 `wifi`、无 NAT，临时建立 `EspNat 192.168.88.0/24`。测试使用 [既有四条 curl 命令](PLAN-ZEROCONFIG-EGRESS-FAILOVER.md#windows-台架)，另建一条到 `www.gstatic.com:443` 的 HTTP CONNECT，收到 200 后先确认 800 ms 内未关闭，再观察换路期间的 recv。用 COM6@115200 并行记录串口。两次换路各持有一条独立连接，第二条在恢复 NAT 后、60 s 探针到期前建立，避免触发正常空闲回收。

| 最终固件 | HTTPS CONNECT | HTTP 绝对路径 | HTTP DIRECT | SOCKS5h |
| --- | --- | --- | --- | --- |
| EspNat 在位，USB | 204 / 0.854 s | 204 / 0.329 s | 200 / 0.584 s | 204 / 0.739 s |
| 移除 EspNat，STA | 204 / 0.723 s | 204 / 0.307 s | 200 / 0.793 s | 204 / 0.611 s |
| 重建 EspNat，确认回切 USB | 204 / 0.444 s | 204 / 0.297 s | 200 / 2.051 s | 204 / 2.998 s |

1. 双活时 `/api/status` 为 `egress=host egress_active=host host_rtt_ms=8 sta_rtt_ms=19 egress_reason=tolerance`。开测时曾有一行 `fallback STA DNS failed`，未造成换路，表中 curl 均 rc=0。
2. 移除 EspNat 后新发 HTTPS，原 CONNECT 在脚本第 11.05 s 收到 `b''`，触发兜底的请求在第 11.48 s 返回 204（耗时 2.997 s）。此时配置仍是 host，实际为 wifi，原因为 `dial_fallback`。
3. 重建 EspNat 后，首轮确认时旧连接保留，约 2.04 s 后第二轮通过。STA CONNECT 在脚本第 74.06 s 收到 `b''`。状态为 `host_recovered`，后续新连接经 USB。
4. 单独验证手动改档，同档再次提交 host 后 1.2 s 内 CONNECT 仍打开，切到 wifi 后收到 EOF。移除临时 NAT，核对 `wifi_only`、两个 RTT 为 -1、NVS 有值、USB 与 STA 在线、DHCP 地址未变，HTTPS 204。保留本次应用固件。

串口摘录（毫秒为板端启动后时间）。

```text
I (11132) proxy: CONNECT PROXY port=443 via=USB_NCM src=192.168.88.1
I (14882) egress: host dial failed, fallback via=WIFI_STA
I (14882) proxy: relay close on switch via=USB_NCM fd=39
I (15052) proxy: CONNECT PROXY port=443 via=WIFI_STA src=10.0.0.167
I (67012) proxy: CONNECT PROXY port=443 via=WIFI_STA src=10.0.0.167
I (75852) egress: host_ms=11 sta_ms=11 reason=host_confirming
I (75852) egress: host probe OK, confirming
I (77892) egress: host_ms=9 sta_ms=8 reason=host_recovered
I (77902) proxy: relay close on switch via=WIFI_STA fd=41
I (77912) egress: host recovered via=USB_NCM
I (78812) proxy: CONNECT PROXY port=443 via=USB_NCM src=192.168.88.1
```

### 失败记录与覆盖边界

- 初版在 relay 循环中轮询代次。首轮矩阵为 204/204/000/000（rc 28、97），随后 CONNECT 未完成。Windows 系统代理也指向本板，观察到其他应用并发连接，未确认超时根因。保持系统代理设置，通过测试前手动切 wifi 再切 host 释放旧连接后复测。
- 初版复测双活和 STA 矩阵通过，去程有串口关闭行但测试连接等 4 s 未收到 EOF，回切有 EOF，回切矩阵第一项 rc 35。轮询无法及时唤醒阻塞在 I/O 中的线程，改成登记连接并主动 shutdown 后得到上表结果。最终轮同样在双活矩阵和去程持有 CONNECT 前各做一次手动切档准备，自动切换期间没有手动改档。
- 实机双路差值小于 50 ms，未人为增加网络延迟。按速度越阈值选 STA 与反向防抖由纯函数测试验证。Windows 实测了容差内保持和故障触发的双向换路，没有在 macOS、Linux 接板复测。
