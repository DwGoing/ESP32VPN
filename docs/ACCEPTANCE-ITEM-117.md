# Item 117 · USB 主机共享网络实板验收

[Item 121](ACCEPTANCE-ITEM-121.md) 增加了节点隧道出口选择。本页的固定出口与七项 NVS 记录对应升级前的固件。

后续见 [item 120 吞吐复测](SPEED-ITEM-120.md)，包含同节点复测、USB 与 STA 入口对照、pf 验证范围及 TinyUSB 钉核实验。

2026-12-17 上海时间，微雪 ESP32-S3-LCD-1.47，ESP-IDF 5.5.6，分支 `feat/item-117-host-uplink`。从 `main` 的 `4535d39` 开始。操作步骤见[主机设置](HOST-SETUP.md)。

**出口假设**　订阅、节点测速、代理隧道和规则 DIRECT 均从 USB NCM 发出。STA 只提供同网段网页和代理。板子没有代理开关，主机通过应用设置决定是否使用代理。若需单独让代理走 Wi-Fi，留待下一批确认。

## 烧录与主机配置

- `idf.py build` 成功，`SS_LOOP_TEST` 和 `UI_MENU_TEST` 均为 OFF。经 CDC 1200 波特切换下载模式，在 `/dev/cu.usbmodem14301` 用 `idf.py flash` 完整烧录并校验，恢复 CDC `/dev/cu.usbmodem1234561`。应用 SHA-256 为 `eb1f7dd1e37c9be5cda991b842628743e25050a10c3a72de889b9a8ceddc5ed8`，LittleFS 为 `e208cadbd1156e0a1cfafff1e72c3728e8d7b011cbdef0996865b8feea477dd4`。
- Mac 的 Espressif Device（en17）重枚举后仍为 Manual Configuration，`192.168.88.2/24`，Router 为空。默认出口 en12。启用 IPv4 转发并读回 1。PF 已启用，`com.apple/esp32-vpn` 读回 `nat on en12 inet from 192.168.88.1 to any -> (en12) round-robin`。保留原有 8010 服务。重启后需复查转发与 PF。
- NCM 初始化仅设 `ESP_NETIF_FLAG_AUTOUP`，未设置 DHCP 客户端或服务端标志。CDC 周期读回 `static ip=192.168.88.1 gw=192.168.88.2 default=1`，STA 重连后保持不变。Mac ping 两包全部收到，平均 1.331 ms。
- `test/run.sh` 的 12 个套件共 60 项通过，0 失败、0 忽略。新增覆盖 USB 主机、STA 同网段、跨网段拒绝和 AP 仅开放网页。Orca 浏览器打开实板网页，节点、网络、规则、状态四个页签均能显示对应面板，页脚和状态页地址正确。主机设置文档中的命令块通过 bash 和 zsh 语法检查。未实测 Linux、Windows 或 macOS 系统代理开关。

## 订阅、局域网与回退

| 时间 | 实测 | 结果 |
| --- | --- | --- |
| 16:10:02 | `http://192.168.88.2:8010/sub_cnix_full.yaml`，保留刷新地址 | HTTP 200，142584 字节，解析 161 个节点 |
| 16:10:03 至 16:10:20 | 以空 JSON 刷新板上原存 HTTP 地址 | 两次连接超时，/save 返回 422，旧节点与缓存摘要不变。原地址可用性未确认 |
| 16:10:27 | 公网 HTTPS，经 httpbingo.org 的 /base64/ 路径返回仅含示例数据的 Clash YAML | HTTP 200，118 字节，解析 1 个 SS 节点。随后从本地重新导入原表、恢复 A01 |
| 16:11:35 至 16:11:50 | 提交不存在的 SSID，15 秒超时 | CDC 报 setup portal active，API 报 sta=false、ap=true、usb=true。未另用客户端关联 AP |
| 16:11:50 至 16:11:59 | STA 断开时再导入本地订阅，走 USB 代理，单测台湾 D01 | 161 个节点，gstatic 204，单测 202 后完成 1/1，779 ms，缓存写入成功 |
| 16:12:04 | 重新选择保存的 Wi-Fi | STA 恢复，AP 关闭，en0 访问板子代理再次返回 204 |

两种成功下载均用 `keep_url:true`，保留原存地址。以下为 CDC 摘录，en1 是板端接口名。

```text
16:10:02 subscription via=USB_NCM if=en1 src=192.168.88.1 gw=192.168.88.2 scheme=http
16:10:02 subscription HTTP 200 length=142584
16:10:02 subscription bytes=142584 parse=ESP_OK nodes=161
16:10:27 subscription via=USB_NCM if=en1 src=192.168.88.1 gw=192.168.88.2 scheme=https
16:10:30 subscription HTTP 200 length=118
16:10:30 subscription bytes=118 parse=ESP_OK nodes=1
```

以 `curl --interface en0` 模拟同网段客户端，源地址 `10.0.0.121`，目标为板子 STA `10.0.0.167`。网页返回 200，经该地址的 1080 端口 CONNECT 到 gstatic 返回 204。测试来自同一台 Mac 的 Wi-Fi 接口。

## 代理、出口与下载

Mac 通过 `192.168.88.1:1080` 访问 `https://www.gstatic.com/generate_204` 和 ipify。空规则下分别选节点，新连接出口互异。文档中的 `novpn → vpn → novpn` 实测依次为原出口、A01、原出口。临时给 api.ipify.org 配置 DIRECT 后，CDC 记录 `CONNECT DIRECT port=443 via=USB_NCM`，出口与主机一致，已恢复空规则。下表对公网 IP 做了部分遮盖。

| 节点 | CONNECT / SOCKS5h | ipify | 三轮 speed_download（B/s） | 中位 Mbps | [原 Wi-Fi 单次 Mbps](ACCEPTANCE-ITEM-113.md) |
| --- | --- | --- | --- | ---: | ---: |
| 新加坡 A01 电信优化，AnyTLS | 204 / 204 | 23.249.27.x | 337897、339521、333242 | 2.703 | 3.992 |
| 台湾 D01 高带宽优化，VLESS | 204 / 204 | 210.61.187.x | 398098、399448、399332 | 3.195 | 3.919 |

通过 SOCKS5h 依次下载 `https://speed.cloudflare.com/__down?bytes=4194304`，以 `speed_download × 8 / 1000000` 计算，含建连时间。6 次均为 HTTP 200、4194304 字节，cmp 与主机基准相同，SHA-256 为 `7563843dc61195c0c2991aa93be05ca667d1c819ce6745746668795895be8f1c`。中位数比历史单次分别低 32.3% 和 18.5%。两次台架测试时间不同，未隔离链路和节点波动。恢复空规则后 A01 曾有一次 CONNECT 502，随后连续 3 次 CONNECT 及 1 次 SOCKS5h 均为 204。

NVS 键未变。烧录前、烧录后及恢复本地节点表后，161 条测速映射摘要均为 `0452f2430bf9b8c790df37e4d0faaa82d97128e2b4814faa013288db3ba941e4`。单测 D01 后更新到 `5a0800713a0806d16a47f1c5e2adc8dd42fae9863f2302c137677ae7e2804c62`。收尾读取 `/api/nodes?audit=1`，七项 NVS 一致，已选 A01，STA 在线，AP 关闭，错误为空。原有 8010 进程仍监听全部 IPv4 地址，含私有订阅的台架应限制在可信网络。
