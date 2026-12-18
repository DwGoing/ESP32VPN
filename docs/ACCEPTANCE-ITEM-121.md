# Item 121 · 节点隧道出口验收

2026-12-17 上海时间，微雪 ESP32-S3-LCD-1.47，ESP-IDF 5.5.6。分支 `feat/item-117-host-uplink`，基于 `81500bd`。速度、失败样本和 item 119 建议见[实测表](SPEED-ITEM-121.md)。使用方式见[主机设置](HOST-SETUP.md#代理出口)。

## 构建和持久化

- `idf.py build` 和 `node --check components/config_web/www/app.js` 通过。`test/run.sh` 共 12 个套件、62 项通过，0 失败，0 忽略。新增出口白名单、非法值保持原选择、STA DNS 报文和截断响应测试。
- CDC 1200 波特进入下载模式，esptool 写入并校验应用 `0x20000` 和 LittleFS `0xc20000`。无分区表、NVS 或 nodecache 擦除。应用 SHA-256 为 `2692a18b0daf445fbda34371f58737cda35fa187a1fda40ecae4cbbdc6773cdb`，网页为 `8612797ad2f1ae1885ed7cf46291cafcc6c4bdc89448331ff3b76f1eba2b6d15`。
- 17:11 首次升级，原七项 NVS 与新增 `egress` 一致，默认 `host`。161 个节点、11 个策略组，测速映射摘要仍为 `5a0800713a0806d16a47f1c5e2adc8dd42fae9863f2302c137677ae7e2804c62`。POST `/api/egress` 分别提交 `name` 为 `auto`、空串、null、数字 123，均返回 422，仍为 `host`。
- 切换到 `wifi` 后 A01 CONNECT 返回 204。再次写入并校验相同应用，17:12 启动读回 `wifi`，原选中项、规则、已保存网络、节点和延迟数组一致，八项核对全真。

## 回退与并发切换

| 操作 | 实板结果 |
| --- | --- |
| 选中 Wi-Fi，提交不存在的 SSID | 15 s 超时，保存返回 422，CDC 报 setup portal active。STA 关闭，AP、USB 开启，出口仍为 wifi，代理 off。CONNECT 收到预期的 502，没有改走主机 |
| STA 断开时导入原表 | 以 keep_url 保留刷新地址。经 USB 从 192.168.88.2:8010 导入 142584 B，161 节点。节点、选择和延迟表不变 |
| 仍选 Wi-Fi，单测台湾 D01 | 1/1 成功，819 ms，缓存写入成功，映射摘要更新到 `3a19f5c7be22b42cf944df7449744506c6bba4156ce2f3f5c568738385fc3fe2`。本次未重测全部节点 |
| 临时配置主机地址 DIRECT | USB 入口 SOCKS5h 下载本地 4 MiB，200，468438 B/s，逐字节一致，恢复空规则 |
| AP 期间手动切主机，再切回 Wi-Fi | 主机 A01 CONNECT 204。切回后 AP 仍开、代理 off。重连已保存网络后 AP 关闭，出口仍为 wifi |
| Mac 经 en0 访问 STA | 源 10.0.0.121，板子 10.0.0.167，网页 200，Wi-Fi 出口 CONNECT 204。未用第二台设备关联 AP |
| D01 已有传输期间切换 | 主机出口限速下载已落盘 167936 B 时切到 Wi-Fi，新建 CONNECT 经 STA 收到 204，原下载完成 4194304 B 且逐字节一致 |

CDC 摘录如下。

```text
17:12:37 subscription via=USB_NCM if=en1 src=192.168.88.1 gw=192.168.88.2 scheme=http
17:12:41 SOCKS5 DIRECT port=8010 via=USB_NCM
17:12:53 CONNECT PROXY port=443 via=USB_NCM src=192.168.88.1
17:13:07 SOCKS5 PROXY port=443 via=USB_NCM src=192.168.88.1
17:13:10 CONNECT PROXY port=443 via=WIFI_STA src=10.0.0.167
```

节点与出口在同一把锁下取快照。只有 relay 调用 tunnel_open 期间使用任务本地的出口设置，TCP 按接口绑定。STA 节点域名走绑定 STA 的 DHCP DNS，支持单个 UDP 响应中的 IPv4 A 和 CNAME 链，截断或解析失败时不回退到主机。数字 IPv4 跳过解析。控制面默认路由仍是 NCM，冷启动校时仍需要主机网络。未验证彻底断开主机共享后的冷启动。

## 网页与收尾

Orca 浏览器打开实板网页，逐个点击并核对「节点、网络、规则、状态」与当前可见面板。网络页实点自身 Wi-Fi、主机网络，页面当前出口与独立 API 读回分别为 wifi、host，NVS 八项一致，未见页面横向溢出。

17:26 最后一次 STA MTU 实验结束后，恢复并校验上述正式应用。保留主机出口、A01、空规则，STA 和 USB 在线、AP 关闭，错误为空。USB 入口 CONNECT、SOCKS5h 均为 204。en0 到 STA 网页 200，CONNECT 204，CDC 源地址为 192.168.88.1。161 条测速记录仍与单测 D01 后摘要相同，八项 NVS 全真。实板大文件验收有失败，详见速度报告。
