# Edge 冷启动容量与中继回收

2026-12-20，基线 `main@2fe61ce`。Windows 10 台架，Edge 159.0.4402.55，USB NCM，系统代理 `192.168.88.1:1080`，`ProxyOverride=<local>`，出口 Wi-Fi，无 EspNat。

**最终结果**　新配置立即导航 2/2、空白页等 12 秒后导航 2/2 完整加载。四轮均无队满或 NetLog -101 事件。设置及代价见下文。

## 复现与判断

[PR #8 台架记录](PLAN-BAIDU-DIRECT-FIX.md)中，暖态请求成功，Edge 全新配置访问 Google 首页却遇到 `ERR_CONNECTION_RESET`，空白页等 12 秒后再导航也未确认加载。禁用 QUIC 时仍然队满。原先 8 个 worker 从握手一直占用到中继结束，另有 4 个排队位置。入队失败就关闭已接受的连接，有未读数据时可能向客户端发 RST。一个 NetLog 错误可以从 socket 逐层传播到 URL 请求，事件数不能直接当成重置的连接数。

- worker 上限 8 → 12，等待队列 4 → 16。每个新增 worker 使用 32 KiB 栈与 16 KiB 缓冲，合计增用 192 KiB PSRAM，队列多 12 个 int（48 B），另计任务控制块、网络及握手开销。
- 空闲到期 60 → 15 秒。队列有等待者、最近一次数据来自上游且已空闲至少 3 秒（原 8 秒）时，一个 worker 先取走一位客户端再释放旧中继。保持约 1 秒检查周期、首字节 2 秒及后续握手 10 秒限制。等待响应的中继不参与提前让位，仍受 15 秒普通上限约束。数据方向无法确认加密响应是否完整，长暂停流可能需要重连。
- ESP-IDF 5.5.6 的 `components/lwip/port/include/lwipopts.h` 将 `MEMP_NUM_TCP_PCB` 定义为 `CONFIG_LWIP_MAX_ACTIVE_TCP`。Kconfig 默认 16，PR #8 已设为 32。`CONFIG_LWIP_MEMP_NUM_TCP_PCB` 不是该版本的配置项。新工作区从 defaults 生成 sdkconfig，并同步核对本地文件及 `build/config/sdkconfig.h`。
- 首轮仍有重置，检查监听端。原 `listen(server, WORKERS)` 的 backlog 已随 worker 增至 12，lwIP 的 `TCP_LISTEN_BACKLOG` 已开启，但 `CONFIG_LWIP_TCP_ACCEPTMBOX_SIZE` 默认 6，满时可发 RST。因此将 accept 邮箱对齐到 12。`CONFIG_LWIP_MAX_LISTENING_TCP=16` 管的是监听端点数量，增加客户端不需要新开监听端点，保持不变。
- 同轮串口出现 `esp-aes: Failed to allocate memory`，内部 8 位堆低水位仅 16 B。lwIP 每条 TCP 接收邮箱的 400 个指针仅载荷就占 1,600 B，`sys_mbox_new` 使用 FreeRTOS 内部堆。为优先保留原大窗口与接收邮箱，普通 malloc 优先内部的尺寸上限从 4096 降到 64 B，更大分配优先使用 PSRAM。此设置影响全局分配，可能改变吞吐与延迟。邮箱和内存调整一起验证，无法单独归因。

- 32 个活动 PCB 实测仍有重置。12 对中继加 16 个排队客户端已需要 40 个 TCP 端点，还有门户、监听 socket、探测及临时连接开销。将 `CONFIG_LWIP_MAX_ACTIVE_TCP` 与 `CONFIG_LWIP_MAX_SOCKETS` 同步从 32 增到 48。8 个余量并不保证同时容纳整个 backlog 和所有后台连接。
- 48 上限的连续第二轮仍有一次队满。板端 31654 ms 队满，31794 ms 已有 worker 让位。为吸收短峰值，队满时 listener 最多等 3 秒入队，期间由 TCP backlog 接收新连接，持续饱和仍会关闭或拒绝连接。第二轮开始时内部低水位再次降至 16 B，将 `CONFIG_LWIP_TCP_RECVMBOX_SIZE` 从 400 减至 128，每个 TCP 邮箱少用 1088 B，40 个约省 42.5 KiB，保留 512 KiB TCP 窗口。邮箱小于 IDF 按整窗估算的建议值，突发接收时可能更早填满，未复测 [item 123](SPEED-ITEM-123.md) 的极端乱序吞吐。

## 测量方法

COM6@1200 进下载模式，COM3 仅写应用分区 0x20000，保留 NVS、nodecache、storage。串口 COM6@115200 从 Edge 进程创建前读到退出。基线只加与候选版相同的状态读数。通过 USB 直连 `/api/status`，`heap_min_free` 为全部 8 位堆，`internal_min_free` 为内部 8 位堆，单位 B。两者均为自启动以来各匹配区域最低可用量的和，各区域最低点可出现在不同时间。压测后读取即可包含压测期间低点，多轮同启动累计。

每轮启动新的 Edge 进程，用新的空目录，保留系统代理和默认 QUIC。命令参数为 `--headless=new --no-first-run --no-default-browser-check --user-data-dir=<临时目录> --remote-debugging-port=0 --log-net-log=<临时文件>`，直接打开 `https://www.google.com/`，对照组打开 `about:blank` 后在进程启动满 12 秒通过 CDP Page.navigate 打开同一 URL。先按历史条件观察导航后 16 秒，表中“延长观测”起最多观察 35 秒，保留超出 16 秒的耗时和失败样本。检查最终文档状态码 200、readyState=complete、搜索框存在并记录标题及地址。再等 1 秒，Browser.close 后解析完整 NetLog，统计全部 `params.net_error == -101`，包括后台请求。CDP 命令阻塞时以返回时刻能确认的状态为准，部分进程退出另耗时约 10 秒，退出耗时不计入加载。表内延迟组耗时均从导航开始计算。

## 冷启动与 RAM 记录

每格低水位按「全部 / 内部」排列。启动列在刷后约 11–12 秒读取。队满统计串口 `client queue full` 行，-101 为 NetLog 事件数，均按单次全新配置记录。

| 版本与导航 | 启动 B | 启动 Edge 前 B | 退出后 B | 队满 | -101 | 页面结果 |
|---|---:|---:|---:|---:|---:|---|
| PR #8 加采样，立即 | 7451192 / 11564 | 7440788 / 5832 | 6932500 / 16 | 26 | 138 | Google 200，6.72 s，仍有 18 个 SOCKET_READ_ERROR -101 |
| 12+16、15/3 s、32 PCB，立即 | 7254628 / 13068 | 7254628 / 13068 | 6455692 / 16 | 0 | 14 | 16 s 仍 interactive，Edge 后台与 www.google.com 各有重置 |
| 再调内存和 accept 邮箱、32 PCB，立即 | 7293980 / 39932 | 7256960 / 32672 | 6523160 / 24368 | 0 | 8 | Google 200，9.95 s，www.gstatic.com 一次重置 |
| 同上，延迟 12 s | 同次启动 | 6523160 / 24368 | 6523160 / 24368 | 0 | 未知 | ERR_CONNECTION_ABORTED，CDP 读取超时，NetLog 不完整 |
| 再增至 48 PCB/socket，立即 | 7284024 / 39828 | 7259404 / 33444 | 6422144 / 13848 | 0 | 0 | Google 200，11.72 s |
| 同上，紧接延迟 12 s | 同次启动 | 6408312 / 16 | 6330688 / 16 | 1 | 11 | 导航 16 s 超时，2 个 SOCKET_READ_ERROR -101 |
| 48 PCB/socket，接收邮箱 128，入队等 3 s，立即 | 7282948 / 40100 | 7265080 / 39252 | 6499260 / 39024 | 0 | 0 | Google 200，9.72 s |
| 同上，紧接延迟 12 s | 同次启动 | 6483052 / 22816 | 6300340 / 22816 | 0 | 0 | 先 ERR_TIMED_OUT，随后 200，16 s 仍 interactive |
| 同上，延迟 12 s | 同次启动 | 6300340 / 22816 | 6300340 / 22816 | 0 | 0 | 16 s 未完成，3 条 Google CONNECT 应答后 SSL_CONNECT 未完成 |
| 同上，延迟 12 s | 同次启动 | 6300340 / 22816 | 6289744 / 22816 | 0 | 0 | 200，16 s 仍 interactive |
| 同上，延迟 12 s 延长观测 | 同次启动 | 6289744 / 22816 | 6289744 / 22816 | 0 | 0 | 200，35 s 仍 interactive |
| 同上，延迟 12 s 延长观测，持续读串口 | 同次启动 | 6289744 / 22816 | 6289744 / 22816 | 0 | 9 | Google 200，18.77 s，3 个 SOCKET_READ_ERROR -101 |
| 试增 64 PCB / 56 socket，延迟 12 s | 7286600 / 39828 | 7264780 / 38556 | 6439456 / 38556 | 0 | 4 | 先超时，随后 200，35 s 仍 interactive |
| 同上，立即 | 同次启动 | 6439456 / 38556 | 6439456 / 38556 | 0 | 0 | Google 200，20.52 s，回退本组 |
| 48 PCB/socket，试验并发时 HTTP 大流让速，延迟 12 s | 7283776 / 40196 | 7265084 / 39252 | 6087540 / 39008 | 0 | 6 | Google 200，15.83 s，仍有握手重置 |
| 同上，立即 | 同次启动 | 6087540 / 39008 | 6087540 / 39008 | 0 | 6 | Google 200，24.28 s，回退本组 |
| 48 PCB/socket，发送缓冲 8640 B，延迟 12 s | 7290652 / 39828 | 7262932 / 37824 | 6670948 / 37824 | 0 | 0 | 主文档 2.34 s，16 s 仍 interactive，Google 200，33.53 s |
| 同上，立即 | 同次启动 | 6670948 / 37824 | 6629752 / 37824 | 0 | 0 | Google 200，10.97 s |
| 同上，立即复跑 | 同次启动 | 6616684 / 24756 | 6301036 / 24756 | 0 | 0 | Google 200，8.17 s |
| 同上，延迟 12 s 复跑 | 同次启动 | 6301036 / 24756 | 6301036 / 24756 | 0 | 9 | Google 200，16.91 s，3 个 SOCKET_READ_ERROR -101 |
| 再加 USB 发送忙重试，延迟 12 s | 7287612 / 40256 | 7193792 / 39024 | 5992008 / 37824 | 0 | 0 | Google 200，5.98 s，13017 个事件 |
| 同上，立即 | 同次启动 | 5992008 / 37824 | 5992008 / 37824 | 0 | 0 | Google 200，8.69 s，9390 个事件 |
| 同上，立即复跑 | 同次启动 | 5978876 / 24692 | 5978876 / 24692 | 0 | 0 | Google 200，8.95 s，11153 个事件 |
| 同上，延迟 12 s 复跑 | 同次启动 | 5978876 / 24692 | 5978876 / 24692 | 0 | 20 | Google 200，27.92 s，4 个握手重置，涉及 www.gstatic.com |
| USB 忙重试，恢复 65536 B，延迟 12 s | 7284036 / 40240 | 7264988 / 39024 | 6433376 / 39024 | 0 | 16 | 主导航 ERR_CONNECTION_RESET，35 s 未完成 |
| 同上，立即 | 同次启动 | 6433376 / 39024 | 6433376 / 39024 | 0 | 0 | Google 200，15.50 s |
| 同上，立即复跑 | 同次启动 | 6425196 / 30844 | 6425196 / 30844 | 0 | 0 | Google 200，14.97 s |
| 同上，延迟 12 s 复跑 | 同次启动 | 6423940 / 29588 | 6322164 / 29588 | 0 | 13 | 主导航 ERR_CONNECTION_RESET，35 s 未完成 |
| **最终，USB 忙重试，5760 B，延迟 12 s** | 7291608 / 39828 | 7262724 / 37780 | 6413260 / 37780 | 0 | 0 | Google 200，7.55 s，14656 个事件 |
| **最终，立即** | 同次启动 | 6413260 / 37780 | 6277892 / 37780 | 0 | 0 | Google 200，10.95 s，9796 个事件 |
| **最终，立即复跑** | 同次启动 | 6263012 / 22900 | 6263012 / 22900 | 0 | 0 | Google 200，8.69 s，8636 个事件 |
| **最终，延迟 12 s 复跑** | 同次启动 | 6263012 / 22900 | 6263012 / 22900 | 0 | 0 | Google 200，6.78 s，14370 个事件 |

## 从排队到链路拥塞

减少队满后，12 秒对照仍可能失败。48 PCB / 48 socket 组中，新建到本机代理的几条连接耗时同时达到 5 秒左右，随后部分 TLS 握手超过约 12 秒并被重置。试将 12 位 backlog 也计入峰值预算，增至 64 PCB / 56 socket，仍有超时，故恢复 48 / 48。

64 / 56 延迟组的 NetLog 中，两条微软后台 HTTP 下载 socket 分别收到 2,773,136 B 和 4,706,353 B，Google 香港首页所在连接收到 781,588 B。按 1 秒汇总全部 SOCKET_BYTES_RECEIVED，在启动后第 9 至 18 秒连续约 242–248 kB/s。48 / 48 延迟 35 秒仍未完成的样本也有同一现象。曾试验至少 4 个 worker 忙时，明文 HTTP 单连接下行超过 128 KiB 后按约 96 KiB/s 让速。延迟组主文档 1.22 秒出现，但两组仍有握手重置，已删除这段代码。

将 TCP 默认发送缓冲从 65536 B 缩至 8640 B（6 × 1440 MSS），降低单连接积压。此项也影响 STA 上传，可能降低高带宽高时延单流吞吐。两轮立即导航和两轮延迟导航均完成，延迟复跑仍录得 3 个握手重置。同期暖态 IWR Google/百度/ChatGPT 200（94468 / 731350 / 915451 B），门户及路由器 200，curl 204/204/200/204。

继续检查 USB 发送路径。锁定的 esp_tinyusb 2.4.0 在 `do_send_sync` 中仅当 `tud_network_can_xmit` 返回 false 才设置 `ESP_FAIL`，此时未调用 `tud_network_xmit`。NCM 当前 NTB 放不下且无空闲 NTB 时会走这条路径。只对此返回值在 `transmit` 中等待 1 tick（100 Hz），再同步尝试一次。超时或其他错误不重发，第二次的结果直接返回。忙时会增加等待，未单独记录重试次数，台架对比无法证明每个历史重置的原因。USB 描述符、`gateway_accepts`、出口切换及中继登记逻辑均未改动。

保留该重试后，分别用 8640、65536、5760 B 发送缓冲各跑 4 次。加载完成且全进程无 -101 分别为 3/4、2/4、4/4。最终选择 5760 B，即 4 × MSS，四个满段加头部能放进一个 6400 B 的 NCM NTB。这里只按载荷估算，未测实际打包方式，亦未独立验证 5760 B 无重试的组合。全局发送缓冲缩小对高时延上行的吞吐风险仍在。

## 最终构建与暖态回归

`test/run.sh` 13 套件，156 Tests，0 Failures，0 Ignored。ESP-IDF 5.5.6 `idf.py build` 通过，应用 1,693,584 B（0x19d790），SHA256 `b4dba5c780b1787191cfa052f18d3210572bb6270641241d0fb5347137e1ac57`，esptool 校验通过。已有本地 sdkconfig 时需同步 defaults 中以下六项，再构建并检查 `build/config/sdkconfig.h`。

```ini
CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=64
CONFIG_LWIP_MAX_SOCKETS=48
CONFIG_LWIP_MAX_ACTIVE_TCP=48
CONFIG_LWIP_TCP_SND_BUF_DEFAULT=5760
CONFIG_LWIP_TCP_ACCEPTMBOX_SIZE=12
CONFIG_LWIP_TCP_RECVMBOX_SIZE=128
```

最终四轮同次启动，依次为延迟、立即、立即、延迟。均从 www.google.com 到 www.google.com.hk，标题 Google，搜索框存在，文档 200 且 complete。NetLog 的代理链 `[192.168.88.1:1080]` 各出现 63、53、45、64 次。四份 events 内无 -101，常量表均保留 ERR_CONNECTION_RESET 的 -101 定义。串口分别有 11、8、7、6 次让位，无队满、内存分配报错或重启。第一轮出现预期的 USB 出口复探失败并保持 wifi。部分进程退出后短暂读到 `proxy=failed`，单次状态反映最近一次中继结果，不能据此确定是哪条连接。暖态后读回 online。仅覆盖台架独立配置，未操作用户已有图形会话。

Windows PowerShell IWR 使用 `-UseBasicParsing -TimeoutSec 20`，不传 -Proxy，逐项核对 DefaultWebProxy 指向系统代理。百度默认 UA 在较早一组只有 227 B，故复验百度使用桌面 Chrome 134 UA。未跳过证书校验。

| IWR URL | 状态 | 字节 | ms |
|---|---:|---:|---:|
| https://www.google.com/ | 200 | 94521 | 1625 |
| https://www.baidu.com/ | 200 | 729283 | 3293 |
| https://chatgpt.com/ | 200 | 915106 | 4758 |
| http://192.168.88.1/ | 200 | 61810 | 312 |
| http://192.168.88.1/api/status | 200 | 15753 | 96 |
| http://10.0.0.2/ | 200 | 1280 | 40 |

curl.exe 通过 HTTP 代理先后请求 gstatic HTTPS 和 HTTP 的 /generate_204，再请求 http://example.com/，最后通过 SOCKS5h 请求 gstatic HTTPS /generate_204。四次 rc=0，依次 204 / 204 / 200 / 204，用时 0.441 / 0.246 / 0.446 / 0.429 s。门户串口 LOCAL_PORTAL，路由器 DIRECT WIFI_STA。终态 USB 与 STA 在线，egress 和 egress_active 均为 wifi，EspNat 数量 0，ProxyEnable=1，ProxyOverride 仅 `<local>`。

## 协调者复验(2026-12-20,main = c5a47fe)

删 sdkconfig 重新 reconfigure 后构建(1,693,584 B),esptool 烧板 Hash verified。COM6 串口监听下八向并发 IWR(google/baidu/chatgpt 各两路 + gstatic 204 + 门户):`client queue full` **0 行**;三站整页 200(baidu 桌面 UA 整页 / 默认 UA 仍为 227 B 的 https→http JS 跳板,浏览器执行即落整页);`egress=wifi`、`egress_active=wifi`。主人体感确认:**冷启动问题已解决**。残留缺口(浏览器退出后 proxy 偶短时 failed、高时延上传/极端乱序吞吐)保持上表记录,另列 backlog。
