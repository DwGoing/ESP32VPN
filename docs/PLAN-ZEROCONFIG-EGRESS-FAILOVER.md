# USB VPN 换机零配置与 host 自动兜底

基线 `main@79eecb0`，分支 `feat/zeroconfig-egress`。使用条件和系统代理设置见 [HOST-SETUP](HOST-SETUP.md)。

## 范围与选型

换机前板上已有可用节点，并能在使用地点自动接入已保存的 2.4 GHz 网络。三系统主机保留默认 DHCP，只需设置 `192.168.88.1:1080` 代理。无主机转发且无可用 STA 时，板子没有公网出口。首次配网和节点准备仍是板上配置。订阅刷新和独立测速继续依赖主机上游。

选 A。仅靠 NCM 可以让主机访问板子。即使知道主机的上游地址（方案 B），也无法代替主机开启 IP 转发或建立回程路由。台架移除 EspNat 后仍有 DHCP 和 USB 网页，USB 上游拨号失败。方案 C 需要管理员权限且只适用于 Windows，未增加脚本。

## 行为与边界

- `ss_core/egress.h` 定义纯状态转换，锁内只读写状态，用代次号丢弃过期结果。手动切档时清空运行时状态。自动切换不写 NVS。
- `ss_core/stream_io.c` 仅对代理工作线程启用自动模式。当 STA 已有地址，host 拨号经 USB 共享 2.5 秒 DNS 和 TCP 预算。成功时恢复阻塞 I/O 和原有超时，失败时在写入应用数据前经 STA 重新解析并建连。只有 STA 建连成功才锁定兜底。握手失败、已发送的请求和存量连接都不重试。STA 没有地址时 host 直接用 USB，显式 wifi 仍固定 STA。
- `proxy_srv` 记录实际出口。GEOIP 查找按出口分开缓存，USB 查询失败时可用 STA DNS，查询本身不会触发全局切换。DIRECT 的 USB 子网字面地址固定走 USB。隧道、代理协议、USB 描述符、MS OS 2.0、DHCP 以及默认路由均未改动。
- 后台任务在兜底约 60 秒后通过 USB 对当前节点做一次 TCP 建连，不发送应用数据。约 2 秒后再次成功即切回，失败则清零连续成功次数并等约 60 秒。无节点可探测时，下次请求重新尝试 host。探针检测的是节点可达性，无法证明所有地址、隧道认证或业务请求都正常。单个目的地发生路径异常也可能触发暂时切换。

## 构建和主机测试

2026-12-19，ESP-IDF v5.5.6。使用仓库 `sdkconfig.defaults`，无新增配置项。仅向应用分区写入本工作区编译的镜像，保留已有 NVS 和文件系统。

```text
test/run.sh    13 suites / 137 Tests / 0 Failures / 0 Ignored
idf.py build   esp32_vpn.bin binary size 0x19a6c0 bytes. Smallest app partition is 0xb00000 bytes. 0x965940 bytes (85%) free.
SHA256         8442d3f2f827722d21548d5b13ae36bcfb4dce504afee4df9d9b8b4ba8b98111
Wrote 1681088 bytes (1092602 compressed) at 0x00020000 in 11.3 seconds (1191.2 kbit/s).
Hash of data verified.
flash_rc=0
```

新增 4 个 ss_core 测试，覆盖模式选择、USB 子网、STA 不可用、失败不锁定、并发迟到结果、定时边界、连续两次成功、失败清零和手动切换。

## Windows 台架

用 COM6@1200 进入下载模式，经 COM3 烧录，COM6@115200 记录日志。移除和重建 EspNat 仅用于模拟不同上游。Windows 已安装 WinNAT 组件，未重装系统。复验命令如下，先核对台架现有规则，仅在专用环境操作。

```powershell
Get-NetNat -Name EspNat
Remove-NetNat -Name EspNat -Confirm:$false
# 执行下方四项，随后恢复原规则并等待回切
New-NetNat -Name EspNat -InternalIPInterfaceAddressPrefix 192.168.88.0/24
```

```powershell
$proxy = 'http://192.168.88.1:1080'
$fmt = 'code=%{http_code} seconds=%{time_total}'
curl.exe -s -o NUL -w $fmt -x $proxy --max-time 15 https://www.gstatic.com/generate_204
curl.exe -s -o NUL -w $fmt -x $proxy --max-time 15 http://www.gstatic.com/generate_204
curl.exe -s -o NUL -w $fmt -x $proxy --max-time 15 http://example.com/
curl.exe -s -o NUL -w $fmt -x socks5h://192.168.88.1:1080 --max-time 15 https://www.gstatic.com/generate_204
```

下表为最终固件的 HTTP 状态码和总秒数，各项 curl 退出码均为 0。切档使用 `POST /api/egress`，以 `/api/nodes?audit=1` 核对 NVS。

| 条件 | HTTPS CONNECT | HTTP 绝对路径 | HTTP DIRECT | SOCKS5h | 实际出口 |
| --- | --- | --- | --- | --- | --- |
| host 有 NAT | 204 / 0.888 | 204 / 0.481 | 200 / 0.488 | 204 / 0.834 | USB |
| host 移除 NAT | 204 / 3.355 | 204 / 0.513 | 200 / 0.424 | 204 / 0.799 | STA |
| host 恢复 NAT，探针切回 | 204 / 0.808 | 204 / 0.672 | 200 / 1.594 | 204 / 0.771 | USB |
| host 再移除 NAT，先发 DIRECT | 204 / 0.851 | 204 / 0.504 | 200 / 3.646 | 204 / 0.802 | STA |
| wifi 无 NAT | 204 / 0.812 | 204 / 0.501 | 200 / 0.387 | 204 / 1.900 | STA |
| 切回 host 有 NAT | 204 / 1.017 | 204 / 0.495 | 200 / 0.388 | 204 / 0.825 | USB |
| host 无 NAT 硬复位，启动约 11 秒后测试 | 204 / 3.314 | 204 / 0.486 | 200 / 0.390 | 204 / 0.832 | STA |

串口和台架输出摘录

```text
InterfaceDescription : UsbNcm Host Device
DriverFileName       : UsbNcm.sys
Status               : Up
ip=192.168.88.2/24 origin=Dhcp

EspNat count=0
sta=True usb=True egress=host nvs=True uptime=8 proxy=online
https code=204 seconds=3.354928 rc=0
httpabs code=204 seconds=0.512571 rc=0
httpdirect code=200 seconds=0.423709 rc=0
socks code=204 seconds=0.799377 rc=0
I (12221) egress: host dial failed, fallback via=WIFI_STA
I (12491) proxy: CONNECT PROXY port=443 via=WIFI_STA src=10.0.0.167
I (13341) proxy: HTTP PROXY port=80 via=WIFI_STA src=10.0.0.167
I (13731) proxy: HTTP DIRECT port=80 via=WIFI_STA
I (14331) proxy: SOCKS5 PROXY port=443 via=WIFI_STA src=10.0.0.167

restored=EspNat active=True prefix=192.168.88.0/24
I (72581) egress: host probe OK, confirming
I (74661) egress: host recovered via=USB_NCM
I (75661) proxy: CONNECT PROXY port=443 via=USB_NCM src=192.168.88.1
I (76671) proxy: HTTP PROXY port=80 via=USB_NCM src=192.168.88.1
I (78021) proxy: HTTP DIRECT port=80 via=USB_NCM
I (78771) proxy: SOCKS5 PROXY port=443 via=USB_NCM src=192.168.88.1

EspNat count=0
sta=True usb=True egress=wifi nvs=True uptime=100 proxy=online
I (101811) proxy: CONNECT PROXY port=443 via=WIFI_STA src=10.0.0.167
I (102661) proxy: HTTP PROXY port=80 via=WIFI_STA src=10.0.0.167
I (103031) proxy: HTTP DIRECT port=80 via=WIFI_STA
I (104711) proxy: SOCKS5 PROXY port=443 via=WIFI_STA src=10.0.0.167
```

初版固件首次移除 NAT 时 HTTPS 出现 `code=000 seconds=4.524903 rc=56`，另三项通过。第二轮首条 HTTPS 为 204 / 3.303 秒。初版缺少分段日志，未能确定失败原因。最终固件给 STA DNS 加入一次超时重发，维持每个 DNS 服务器两秒总接收预算，并分别记录 STA DNS 与建连失败。表内为修改后实测。

最后一轮无 NAT 硬复位后恢复 EspNat，未手动切档，终态为 `host`。

```text
restored=EspNat active=True prefix=192.168.88.0/24
I (75511) egress: host probe OK, confirming
I (77591) egress: host recovered via=USB_NCM
sta=True usb=True egress=host nvs=True uptime=77 proxy=ready
https code=204 seconds=0.808984 rc=0
httpabs code=204 seconds=0.485502 rc=0
httpdirect code=200 seconds=0.510212 rc=0
socks code=204 seconds=1.020249 rc=0
I (78691) proxy: CONNECT PROXY port=443 via=USB_NCM src=192.168.88.1
I (79521) proxy: HTTP PROXY port=80 via=USB_NCM src=192.168.88.1
I (79961) proxy: HTTP DIRECT port=80 via=USB_NCM
I (80571) proxy: SOCKS5 PROXY port=443 via=USB_NCM src=192.168.88.1
```

## macOS 与 Linux

本次板子接在 Windows，macOS 和 Linux 未接板实测。按 [USB 免驱验证计划](PLAN-USB-DRIVERLESS.md) 在 macOS 检查 AppleUSBNCM 的 `en*`，Linux 检查 `cdc_ncm` 对应的 `usb0` 或 `enx*`。Linux 运行 `ip -br a`，预期 DHCP 地址为 `192.168.88.2/24`，`ping -c 3 192.168.88.1` 可达，`curl -i http://192.168.88.1/` 返回 200。两端再按上表复跑代理矩阵，核对真实出口。
