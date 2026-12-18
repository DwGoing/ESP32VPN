<h1 align="center">ESP32 USB VPN 网关</h1>

<p align="center">
  <img src="https://img.shields.io/badge/license-MIT-08C?style=flat" alt="License: MIT" />
  <img src="https://img.shields.io/badge/ESP--IDF-5.5.6-4493F8?style=flat" alt="ESP-IDF 5.5.6" />
  <img src="https://img.shields.io/badge/target-esp32s3-4493F8?style=flat" alt="Target: esp32s3" />
  <img src="https://img.shields.io/badge/%E7%BD%91%E9%A1%B5%E6%8E%A7%E5%88%B6%E5%8F%B0-%E5%8E%9F%E7%94%9F%20JS%E3%80%81%E6%97%A0%E6%9E%84%E5%BB%BA-08C?style=flat" alt="网页控制台:原生 JS、无构建" />
</p>

<p align="center">
  <sub><a href="../../README.md">English</a></sub>
</p>

<h2 align="center">插在笔记本 USB 口上的代理网关。</h2>

<p align="center">
  微雪 ESP32-S3-LCD-1.47 经 USB 接上任意主机,即成为 SOCKS5 / HTTP CONNECT 代理:
  Clash 子集规则分流、订阅节点列表、延迟测速、零依赖网页控制台。
  无框架、前端无构建、无云端。
</p>

<p align="center">
  <img src="../../docs/assets/readme-hero.png" alt="网页控制台总览页:链路拓扑、KPI 卡、出口切换与快捷操作" width="960" />
</p>

## 特性

- **USB 网关优先,不是 Wi-Fi 客户端** —— 板子经 USB NCM 与主机通信
  (`192.168.88.1/24`,主机 `192.168.88.2/24`,无 DHCP),供电同线;2.4 GHz Wi-Fi STA
  仅作可选出口。
- **代理常开** —— `192.168.88.1:1080` 的 SOCKS5 与 HTTP CONNECT,固定核 1;
  UI 任务在核 0,每中继任务 32 KiB PSRAM 栈。
- **Clash 子集规则分流** —— `DOMAIN`、`DOMAIN-SUFFIX`、`DOMAIN-KEYWORD`、
  `IP-CIDR`、`IP-CIDR6`、`DST-PORT`、`GEOIP` 与 `MATCH`,最多 256 条存 NVS,
  宽容接受粘贴的 Clash 列表;全局 PROXY 开关可旁路规则。
- **CN-only GEOIP 库** —— 内置 `GEO1` 有序二分 blob(4134 条 IPv4 + 1293 条 IPv6),
  懒解析 + 64 槽 LRU 缓存;可经 USB 下载纯文本 CIDR 覆盖。
- **订阅只解析 `proxies:`** —— Clash YAML(SS AEAD / VLESS TCP / AnyTLS)与
  Base64 SS URI;节点表落 PSRAM,NVS `NODE` blob 缓存跨固件升级存活。
- **节点测速** —— 单节点或批量探测 `generate_204`,2850 ms 截止;
  延迟按节点配置 CRC32 缓存。
- **原生网页控制台** —— 两个文件(index.html / app.js)烧进 littlefs;
  四模块(总览 / 节点 / 分流 / 网络与系统)、暗亮双主题、抽屉与模态叠层、
  乐观更新回滚与 toast。
- **LCD 状态页** —— 172×320 单页:链路状态、1 Hz 上下行 Mbps、带国旗与剥 emoji 的
  节点名、延迟、出口、PROXY 指示、热点 SSID 与 8 位轮换密码;BOOT/RESET 纯硬件按键。
- **可审计的持久化** —— 每个 NVS 键与运行时值在网页对照(`?audit=1`)。

## 硬件

| 项 | 值 |
| --- | --- |
| 板子 | 微雪 ESP32-S3-LCD-1.47(ESP32-S3R8,16 MB flash,8 MB PSRAM) |
| 主机链路 | USB NCM + CDC 控制台;板子静态 `192.168.88.1/24` |
| 按键 | BOOT = ROM 下载模式 / 复位,RESET = 硬件复位 |
| Wi-Fi | 仅 2.4 GHz,可选 STA |

主机侧静态地址、NAT 与出口切换见 [docs/HOST-SETUP.md](../../docs/HOST-SETUP.md)。

## 快速开始

需 ESP-IDF v5.5.6 且子模块已初始化。以下假设 IDF 与虚拟环境装在 `~/esp`。

```sh
export IDF_PYTHON_ENV_PATH="$HOME/esp/idf-venv" && . "$IDF_PYTHON_ENV_PATH/bin/activate" && . ~/esp/esp-idf/export.sh
idf.py set-target esp32s3 && idf.py build && test/run.sh
idf.py -p /dev/cu.usbmodem14301 flash
```

烧录后端口切换为 NCM 控制台:`ls /dev/cu.usbmodem*` 找新端口,
`idf.py -p /dev/cu.usbmodem1234561 monitor --no-reset`(Ctrl+] 退出)。
再进下载模式:按住 BOOT 短按 RESET,或
`python -c 'import serial; serial.Serial("/dev/cu.usbmodem1234561",1200).close()'`。

主机链路通后打开 <http://192.168.88.1/>(`ping -c 3 192.168.88.1` 先验)。

## 使用代理

主机无需配置即可指向板子:

```sh
export http_proxy=http://192.168.88.1:1080   # HTTP CONNECT
export https_proxy=http://192.168.88.1:1080
export all_proxy=socks5h://192.168.88.1:1080 # SOCKS5
```

同网段设备也可经板子 STA 地址访问网页控制台与 1080 端口,请只连可信 Wi-Fi。
出口选择器(主机网络 / 板子自身 Wi-Fi)存 NVS,只影响新建隧道。

## 网页控制台

<p align="center">
  <img src="../../docs/assets/readme-nodes.png" alt="节点模块:搜索、协议 pill、节点网格与延迟色语义、分页" width="960" />
</p>

- **总览** —— 链路拓扑(客户端 → USB 网关 → 出口 → 节点)、KPI 卡、出口切换、
  全局代理开关、快捷操作。
- **节点** —— 订阅抽屉、搜索/协议筛选/排序、网格与表格双视图、延迟色语义、
  分页、批量与单节点测速带进度。
- **分流** —— 全局 PROXY 开关卡、CN GEOIP 卡、规则编辑器带 `N/256` 实时计数、
  还原与保存。
- **网络与系统** —— USB 出口、STA Wi-Fi(连接/删除)、热点开关带 SSID/KEY 显示与
  一键复制、系统状态与 NVS 审计表。

前端仅两文件烧进 littlefs 镜像:inline SVG sprite 图标、无 CDN、无远程字体、无打包器。

## 订阅、规则与测速

- 订阅下载上限 1 MiB;节点名最多 95 字节,主机/SNI/密码各 255 字节;
  节点表从 16 槽按倍数扩容并落 PSRAM;`NODE` blob 自动兼容旧 `nodes_v2`/`nodes_v1`。
- 规则:空列表或未命中默认 `DIRECT`;`MATCH` 置尾;粘贴 Clash 列表的 `- ` 前缀、
  引号字段、转义与 `#` 注释均被接受。
- 测速:从节点主机名解析起计时,经 TCP 与节点协议到
  `http://www.gstatic.com/generate_204`;正数 = 毫秒,`-1` 超时,`-2` 失败,`0` 未测;
  每 16 条与结束时提交 `latency_v1`。

## LCD 状态页

<p align="center">
  <img src="../../docs/assets/readme-lcd.png" alt="LCD 状态页渲染图:READY 头、吞吐卡、带国旗节点行、出口、PROXY 指示、USB 网关地址、Wi-Fi 状态与热点密码" width="280" />
</p>

固定单页(`PAGE_STATUS`,172×320):ONLINE/READY/OFFLINE 头、运行时长、1 Hz 上下行
Mbps、带国旗与剥 emoji 的节点名、延迟、出口、`PROXY ON/OFF`、USB 网关地址、
Wi-Fi 状态、热点 SSID 与 8 位轮换密码(`KEY <8位数字>`)及最近错误。
详见 [docs/LCD-ITEM-126.md](../../docs/LCD-ITEM-126.md)。

## 开发

```sh
test/run.sh          # 13 个主机套件,124 测试(缺 fixture 的套件优雅跳过)
test/run.sh board    # 主机侧板端测试
```

SS 回环测试需 `brew install shadowsocks-libev mbedtls@3`(或设 `MBEDTLS_PREFIX`);
隔离 USB 链路上 `idf.py -DSS_LOOP_TEST=ON build` 烧测试固件,两端跑
`ss-server -s 192.168.88.2 -p 18388 -k usb-bench-only -m aes-256-gcm --no-delay` 与
`python3 test/ss_core/loop.py` 比对 1 MiB 数据与 MD5,完成后 `-DSS_LOOP_TEST=OFF` 切回。
VLESS/REALITY 主机测试另需 libsodium。

## 文档索引

设计与计划文档为中文优先:[AP 开关](../../docs/DESIGN-AP-SWITCH.md)、
[CN GEOIP](../../docs/DESIGN-GEOIP-CN.md)、[订阅与规则](../../docs/DESIGN-SUB-RULES.md)、
[主机设置](../../docs/HOST-SETUP.md)、[LCD 状态页](../../docs/LCD-ITEM-126.md)、
[持久化审计](../../docs/PERSIST-AUDIT.md)、[V1 基线](../../docs/DESIGN-USB-GATEWAY-V1.md)。

## 许可

[MIT](../../LICENSE) © 2026 DwGoing