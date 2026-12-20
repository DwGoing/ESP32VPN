# USB 主机网络共享与代理开关

## 换电脑只需设置代理

板上已选好可用节点、保存的 2.4 GHz Wi-Fi 在当前地点能上网时，Windows、macOS 和 Linux 主机只需插入 USB 数据线，等待 DHCP 分配地址和板子 STA 联网，再将 HTTP / HTTPS 或 SOCKS5 代理设为 **`192.168.88.1:1080`**。两档都无需安装额外驱动、开启共享、运行脚本或配置路由器。首次配置节点、换到陌生 Wi-Fi 时仍需在板子上完成相应设置。若主机没有共享上网且板子也没有可用 STA，USB 网页仍可访问，公网代理缺少上游。

主机上网接口和板子 STA 所在网络均应避开 `192.168.88.0/24` 与配置热点网段 `192.168.4.0/24`。

| 接口 | IPv4 | 用途 |
| --- | --- | --- |
| 板子 NCM | 固定 `192.168.88.1/24`，网关 `192.168.88.2` | 网页、代理、订阅、节点测试、DIRECT 和默认隧道出口 |
| 主机 USB | 默认由板子 DHCP 自动分配 `192.168.88.2/24`（offer 不带网关和 DNS），可手动静态回退 | 访问板子网页和代理，可选开启转发和 NAT |
| 板子 STA | 局域网 DHCP 分配 | 同网段设备访问网页和代理，可选隧道出口 |
| 板子 AP | `192.168.4.1` | STA 不可用时的设置门户 |

板子 NCM 接口固定 `192.168.88.1/24`，并运行 DHCP 服务器仅向主机分配 `192.168.88.2/24`（offer 不含网关和 DNS，不修改主机默认路由与 DNS）；手动静态地址仍受支持。板子经 NCM 使用 `1.1.1.1` 和 `8.8.8.8` 解析域名，使用 `pool.ntp.org` 校时。若要使用主机出口，主机应允许转发 DNS、NTP 和业务 TCP 流量。仅开启主机的应用代理不能为板子提供 NAT。网页和代理无登录认证，局域网内其他人也能改配置和使用节点，请只加入可信网络，勿将 80 或 1080 映射到公网。

## 代理出口

在网页「网络」选择「主机网络」或「自身 Wi-Fi」。也可像选节点一样向板子 POST JSON。下例先切到 Wi-Fi 并读取当前选择与 NVS 核对值，最后恢复主机出口。

```sh
gateway=http://192.168.88.1
curl --noproxy '*' -fsS -H 'Content-Type: application/json' -d '{"name":"wifi"}' "$gateway/api/egress" -o /dev/null
curl --noproxy '*' -fsS "$gateway/api/nodes?audit=1" | python3 -c 'import json,sys; s=json.load(sys.stdin); print(s["egress"],s["nvs"]["egress"],s["sta"])'
curl --noproxy '*' -fsS -H 'Content-Type: application/json' -d '{"name":"host"}' "$gateway/api/egress" -o /dev/null
```

首次升级默认 `host`。只有 `host` 和 `wifi` 两个值。无效名称返回 422，保留原选择。每条新建的 PROXY 连接同时读取节点和出口。确认更换实际出口后，已有 PROXY 和非 USB 子网 DIRECT 连接关闭，由客户端重连。STA 断开时仍可保存 `wifi`，此时隧道连接失败，重新连上 STA 或手动选择 `host` 后再试。两种模式下 USB、局域网服务和 AP 配网方式相同。

**主机网络（`host`）** 初始优先走 USB。双路可用时，约每 60 秒比较两路到 `223.5.5.5:53` 的 TCP 连接耗时，差距达到 50 ms 才按速度换路。详情见[双路 RTT 选型与打断](PLAN-DUALPATH-RTT-INTERRUPT.md)。当前优先 USB 且 STA 已联网时，先给 USB 上游域名解析和 TCP 建连合计 2.5 秒；失败后在同一次请求中通过 STA 重试。STA 建连成功后，后续 PROXY、非 USB 子网 DIRECT 与 GEOIP 查询优先走 STA。约 60 秒后，板子经 USB 探测当前节点的 TCP 端口，满足回切条件约 2 秒后复核，连续两次满足才切回。失败后约 60 秒再试。若没有可探测节点，以同一字面 IP 的 TCP 探针检查主机可达性。STA 掉线时新连接直接尝试 USB。隧道握手失败和传输中断不会自动重放。切换仅在内存中生效，网页和 NVS 的 `egress` 继续显示 `host`。串口可见 `fallback via=WIFI_STA` 或 `host recovered via=USB_NCM`。

Wi-Fi 模式下，新建 PROXY 隧道、非 `192.168.88.0/24` 的 DIRECT 流量、GEOIP 域名解析及冷启动 SNTP 校时回退均走 STA（节点与业务域名由 STA 的 DHCP DNS 解析，IPv4 A 记录，UDP；冷启动若 `default_netif` 无公网，则经 STA 依次查询 `pool.ntp.org`、`ntp.aliyun.com`、`time.cloudflare.com`）。手动开启配置热点（`ap_manual=true`）且已保存 Wi-Fi 时，上电会以 APSTA 共存方式自动重连 STA（自动重试失败后锁存以免持续打扰，手动连接成功即清除）；订阅更新、独立节点测试与 `192.168.88.0/24` 网段直连仍走主机网络。通过 CDC 的 `PROXY ... via=... src=...` 与 `DIRECT ... via=...` 核对板端出口与源地址。同一节点的公网 IP 可能保持一致，ipify 可用于核对最终节点。

### 裸机 boot 自动判档

每次上电时（不论 NVS 当前持久档是 `host` 还是 `wifi`，也不等待 STA 连上），板子都会经 USB NCM 接口做一次**无 DNS 字面 IP TCP 探测**（主 `223.5.5.5:53`、备 `1.1.1.1:53`，总限时 3 秒，建连即关）：

- **首探通**：写 NVS `egress=host`（从 `wifi` 档上电也能双向自愈回到 `host`）。
- **首探不通**：延迟 30 秒重试一次；仍不通则写 NVS `egress=wifi`（STA 活则走板子自身 Wi-Fi；STA 未连则上游暂不可用）。
- **探测窗口内业务不停**：首条连接照走 `host→STA` 2.5 秒快速兜底与 60 秒恢复探针。
- **不自动从 `wifi` 慢速升级到 `host`**：`wifi` 档下如需切回 `host`，可在网页点击「主机网络」打开确认弹框 —— 弹框会实时探测一次 host 路，不通时给出 Windows NAT 配方（`New-NetNat -Name EspNat -InternalIPInterfaceAddressPrefix 192.168.88.0/24`，前置可选功能 `Containers / VirtualMachinePlatform / Microsoft-Hyper-V-All`）与复制按钮；确认后立即验证（仍不通则档位保持 `host`，上游暂由兜底走 Wi-Fi）；取消则留在 `wifi`。从 `host` 切到 `wifi` 不弹框直接生效。

实测日志与弹框截图见 [Boot Egress 探测记录](PLAN-BOOT-EGRESS-PROBE.md)。

## USB 链路 DHCP（默认）

板子在 USB NCM 接口上运行 DHCP 服务器，地址池钉死为 `192.168.88.2`–`192.168.88.2`，offer 不带 router（网关）和 DNS，不会抢占主机默认路由或覆盖主机 DNS。NCM MAC 由板子稳定派生，同一主机拔插后会稳定重得 `192.168.88.2`。

- **Windows**：插入后设备管理器显示 `UsbNcm Host Device`（固件经 CDC-NCM + Microsoft OS 2.0 `WINNCM` 自动绑定 Windows 10 1903+/11 内置 `UsbNcm.sys`，免装第三方驱动），自动获取 `192.168.88.2/24`（`ipconfig` 确认无默认网关和 DNS），可直接打开 `http://192.168.88.1/`。
- **macOS**：原生 `AppleUSBNCM` 驱动绑定的 `en*`（如 `Espressif Device`）自动获取 `192.168.88.2/24`（`ifconfig en*`、`ping -c 3 192.168.88.1`）。
- **Linux**：原生 `cdc_ncm` 驱动绑定的 `usb0` / `enx*` 自动获取 `192.168.88.2/24`（`ip -br addr`、`ping -c 3 192.168.88.1`）。

访问本地网页或使用板子自身 Wi-Fi 出口无需配置主机 NAT；若要让板子经主机网络出公网，仍需按下方对应系统开启 NAT 转发。手动静态 `192.168.88.2/24`（网关与 DNS 留空）保留在各系统小节作为回退（Fallback），手动配置优先于 DHCP offer。

**Windows ICS 共存说明**：Windows [ICS](https://learn.microsoft.com/en-us/previous-versions/windows/desktop/ics/shared-connections) 会把共享适配器强制设为 `192.168.137.1/24` 并运行自己的 DHCP，导致 `192.168.88.1` 不可达。建议关闭 ICS 并改用针对 `192.168.88.0/24` 的手动 NAT；若继续使用 ICS，则需接受 `192.168.137.x` 网段（与板子默认 `192.168.88.1` 静态地址不兼容）。

## macOS

默认保持该网络服务为 DHCP 即可自动获得 `192.168.88.2/24`（先用 `networksetup -listnetworkserviceorder` 确认 `en*` 对应的服务名，如台架的 `Espressif Device`）：

```sh
service='Espressif Device'
networksetup -getinfo "$service"
ifconfig en17
ping -c 3 192.168.88.1
route -n get default
```

应看到地址 `192.168.88.2`、Router 为空，默认路由仍指向原有的互联网接口。

### 手动静态回退（Fallback）

若主机未自动获取地址，可手动指定静态地址（优先于 DHCP offer）：

```sh
service='Espressif Device'
sudo networksetup -setmanual "$service" 192.168.88.2 255.255.255.0 ''
networksetup -getinfo "$service"
ifconfig en17
ping -c 3 192.168.88.1
route -n get default
```

应看到 Manual Configuration、Router 为空，默认路由仍指向原有的互联网接口。

### 可选的 NAT 转发

以下命令使用 macOS 默认的 `com.apple/*` NAT 挂载点。若检查失败，先向管理自定义 PF 规则的人确认挂载点。保留现有主规则、其他 anchor 和连接状态。

```sh
share_usb() {
    wan=$(route -n get default | awk '/interface:/{print $2}')
    [ -n "$wan" ] && [ "$wan" != en17 ] || return 1
    sudo pfctl -sn | grep -F 'nat-anchor "com.apple/*"' || return 1
    sysctl net.inet.ip.forwarding
    printf 'nat on %s inet from 192.168.88.1/32 to any -> (%s)\n' "$wan" "$wan" |
        sudo pfctl -a com.apple/esp32-vpn -f - || return 1
    sudo pfctl -E || return 1
    sudo sysctl -w net.inet.ip.forwarding=1 || return 1
    sudo pfctl -a com.apple/esp32-vpn -sn
    sudo pfctl -si | head -1
}
share_usb
```

记录之前的 forwarding 值以及 `pfctl -E` 输出的 Token。转发是全局开关，NAT 只匹配板子。每次 `-E` 都会增加一次引用。参考 [pfctl 手册](https://man.freebsd.org/cgi/man.cgi?manpath=macOS+26.7&query=pfctl&sektion=8)。重启后复查并按需重新启用共享。出口变化时只需用新的 `wan` 重载该 anchor。

如要撤销共享，在原来 forwarding 为 0 且没有其他服务需要转发时将其恢复为 0。将下面的 `TOKEN` 换成本次得到的数字。最后一行仅在退回原 DHCP 配置时执行。

```sh
sudo pfctl -a com.apple/esp32-vpn -F nat
sudo pfctl -X TOKEN
sudo sysctl -w net.inet.ip.forwarding=0
sudo networksetup -setdhcp 'Espressif Device'
```

## Linux

默认插入后 USB 接口（如 `usb0` / `enx*`）会经 DHCP 自动获得 `192.168.88.2/24`（无默认网关与 DNS）。先用 `ip -br link` 与 `ip -br addr` 确认接口名和地址，再测试 `ping -c 3 192.168.88.1`。

若要让板子经主机网络出公网，按实际情况替换 `usb0` 并配置 NAT 转发；若网络管理器未自动获取地址，可在 **手动静态回退（Fallback）** 中关闭该接口的 DHCP 并执行 `ip addr replace` 行（手动地址优先于 DHCP offer）。以下命令供临时台架使用，已有防火墙时请将相同范围的放行规则纳入现有策略。

```sh
usb=usb0
wan=$(ip -4 route get 1.1.1.1 | awk '{for (i=1;i<NF;i++) if ($i=="dev") print $(i+1); exit}')
ip -4 route get 1.1.1.1
sudo ip link set "$usb" up
# 手动静态回退（Fallback）：仅在未通过 DHCP 自动获得 192.168.88.2/24 时取消注释
# sudo ip addr replace 192.168.88.2/24 dev "$usb"
sysctl net.ipv4.ip_forward
sudo sysctl -w net.ipv4.ip_forward=1
sudo iptables -t nat -A POSTROUTING -s 192.168.88.1/32 -o "$wan" -j MASQUERADE
sudo iptables -I FORWARD -i "$usb" -o "$wan" -s 192.168.88.1/32 -j ACCEPT
sudo iptables -I FORWARD -i "$wan" -o "$usb" -d 192.168.88.1/32 -m conntrack --ctstate ESTABLISHED,RELATED -j ACCEPT
ping -c 3 192.168.88.1
```

撤销时对三条相同规则分别将 `-A` 或 `-I` 换为 `-D`，如曾添加临时静态地址则一并删除，并按原值恢复转发。重复执行添加命令会产生重复规则。

## Windows

固件使用单配置 CDC-NCM 并附带 Microsoft OS 2.0 `WINNCM` 描述符（`bcdUSB 0x0201`、`PID 0x4021`），Windows 10（1903+）/ 11 会自动加载内置 `UsbNcm.sys`，设备管理器显示 **`UsbNcm Host Device`**，无需安装第三方驱动。默认插入后该适配器会通过板子 DHCP 自动获取 `192.168.88.2` 和 `255.255.255.0`（无默认网关和 DNS），用 `ipconfig /all` 核对后即可直接打开 `http://192.168.88.1/`。

**旧版 Windows 10 手动绑定回退**：若个别旧版 Windows 10 未自动识别（报 Code 28），在设备管理器中右键该未知设备 → **更新驱动程序** → **浏览我的电脑以查找驱动程序** → **让我从计算机上的可用驱动程序列表中选取** → **网络适配器** → 厂商选 **Microsoft** → 型号选 **UsbNcm Host Device**（仍使用系统内置驱动，无需下载）。

**手动静态回退（Fallback）**：若适配器未自动获取地址，在网络连接中找到 USB NCM 适配器，打开 IPv4 属性，手动填写 `192.168.88.2` 和 `255.255.255.0`，网关和 DNS 留空（手动地址优先于 DHCP offer）。

**Windows 无共享时**，可保持默认 `host` 由板子自动兜底，也可选择 `wifi` 省去首次等待。若希望优先借用 Windows 上游，已有 WinNAT 的管理员可核对 `Get-NetNat` 中是否包含 `192.168.88.0/24`。不要为使用代理开启 ICS。台架复验见 [自动兜底记录](PLAN-ZEROCONFIG-EGRESS-FAILOVER.md)。

## 使用与验证

打开 [USB 网页](http://192.168.88.1/)，在网络页导入订阅，选择节点。其他设备可在同一局域网打开屏幕显示的 STA IPv4 地址，代理端口也为 `1080`。STA 连接失败时，从 CDC 控制台查看 `esp32-vpn-` 热点的临时密码，连接后打开 [配置门户](http://192.168.4.1/)。无需先配 Wi-Fi 即可访问 USB 网页。通过 URL 刷新订阅与独立节点测试仍需主机上游。

本地测试可从仓库根目录运行 `python3 -m http.server 8010 --bind 192.168.88.2 --directory tests/fixtures`，已有服务时勿重复启动。示例为 `http://192.168.88.2:8010/sub_clash.yaml`。若服务目录为 `test/fixtures`，改用 `http://192.168.88.2:8010/sub_cnix.yaml`。测试文件只用于验证导入。临时导入可向 `/save` 提交 `{"sub_url":"http://192.168.88.2:8010/sub_cnix.yaml","keep_url":true}`，保留原刷新地址，节点表仍会被替换。含真实凭据的文件只应在隔离链路提供。

### 终端

在独立的 zsh 或 bash 会话使用。以下函数会清除同名代理变量。需要原有环境时请另开终端。板端 `:1080` 原生支持 SOCKS5、HTTP CONNECT 与普通 HTTP 绝对路径代理请求（`GET`/`POST`/`HEAD` 等 `http://host[:port]/path`，首行原样重放至上游），可直接用于 Windows / macOS / Linux 系统代理。

```sh
novpn() {
    unset http_proxy https_proxy all_proxy no_proxy HTTP_PROXY HTTPS_PROXY ALL_PROXY NO_PROXY
}
vpn() {
    novpn
    export http_proxy=http://192.168.88.1:1080
    export https_proxy=http://192.168.88.1:1080
    export all_proxy=socks5h://192.168.88.1:1080
    export no_proxy=localhost,127.0.0.1,192.168.88.1,192.168.88.2
}
novpn
curl https://api.ipify.org
vpn
curl https://api.ipify.org
curl -sS -o /dev/null -w '%{http_code}\n' https://www.gstatic.com/generate_204
curl --noproxy '' -x socks5h://192.168.88.1:1080 https://api.ipify.org
novpn
```

空规则下选择两个出口不同的节点，分别新建连接查询 ipify，确认 IP 随节点变化且 gstatic 返回 204。关闭代理后主机恢复原路径，板子在主机已开启转发且有回程路由时可刷新订阅。应用是否遵循环境变量由应用决定。

### macOS 系统代理

进入“系统设置 → 网络 → 当前上网服务 → 详细信息 → 代理”。先记录原设置。启用“安全网页代理 (HTTPS)”或“SOCKS 代理”，服务器填 `192.168.88.1`，端口填 `1080`，无需密码。在忽略列表中加入 `localhost, 127.0.0.1, 192.168.88.1, 192.168.88.2` 和板子 STA IP，保存。用遵循系统代理的浏览器访问 [ipify](https://api.ipify.org) 验证。停用时关闭相应选项并恢复原设置。参见 [Apple 代理设置](https://support.apple.com/guide/mac-help/mchlp2591/mac)。终端与系统代理相互独立，板端网页和代理监听持续运行。

## Windows 台架探针约定(2026-12-20 固化)

- 入口:`/tmp/wsh.exp "<cmd>"`(ssh Administrator@10.0.0.141);复杂 PS = `/tmp/probeN.ps1` → `iconv -f UTF-8 -t UTF-16LE | base64 | tr -d '\n'` → `powershell -NoProfile -EncodedCommand $B64`;传文件 = `/tmp/wscp.exp <local> C:/Temp/<name>`。
- 串口分工:**COM6 = board console 日志**(115200,兼 1200 触发下载模式);**COM3 = esptool 烧录口**;GetPortNames 可能只列 COM1/COM6(COM3 在烧录态出现)——drain 日志用 COM6,别再摸 COM3。
- 输出纪律:每条结论一行 `LEG=<name> rc=… raw=…`;单次 probe 输出 <2 KB 防 ssh Cut;`ConvertFrom-Json` 后取字段用 `IndexOf`+`Substring`+`[Math]::Min` 守卫;`curl -w`/`-o` 与 `--data-binary=@FILE` 必须数组 splat(`@W`、`'--data-binary' '@C:\Temp\f.bin'`)。
- 烧录:COM6@1200 触发 → `esptool --chip esp32s3 -p COM3 write_flash 0x20000 C:\Temp\<bin>`;app-only 即可;storage(www 资产 + geoip)变更时烧 `0xC20000 C:\Temp\<storage>.bin`——www 在 littlefs image 里,只烧 0x20000 不生效。
