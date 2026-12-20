<h1 align="center">ESP32 VPN 网关</h1>

<p align="center">
  <img src="https://img.shields.io/badge/license-MIT-08C?style=flat" alt="License: MIT" />
  <img src="https://img.shields.io/badge/ESP--IDF-5.5.6-4493F8?style=flat" alt="ESP-IDF 5.5.6" />
  <img src="https://img.shields.io/badge/target-esp32s3-4493F8?style=flat" alt="Target: esp32s3" />
  <img src="https://img.shields.io/badge/%E7%BD%91%E9%A1%B5%E6%8E%A7%E5%88%B6%E5%8F%B0-%E5%8E%9F%E7%94%9F%20JS%E3%80%81%E6%97%A0%E6%9E%84%E5%BB%BA-08C?style=flat" alt="网页控制台:原生 JS、无构建" />
</p>

<p align="center">
  <sub><a href="../../README.md">English</a></sub>
</p>

<h2 align="center">口袋里的代理网关:插 USB,或连 Wi-Fi 独立运行。</h2>

<p align="center">
  微雪 ESP32-S3-LCD-1.47:SOCKS5 / HTTP CONNECT 代理 + Clash 子集规则分流 +
  订阅节点与延迟测速;插主机 USB 当网关,或连 Wi-Fi 独立运行。
  零依赖网页控制台,无框架、无构建、无云端。
</p>

<p align="center">
  <img src="../../docs/assets/readme-hero.png" alt="网页控制台总览页:链路拓扑、KPI 卡、出口切换与快捷操作" width="960" />
</p>

## 特性

- **两种形态** —— USB 网关(同线供电与配置,无需 Wi-Fi),或 2.4 GHz Wi-Fi STA
  独立运行(板载热点供配置);局域网设备两种皆可访问。
- **代理常开** —— `:1080` 的 SOCKS5、HTTP CONNECT 与普通 HTTP 绝对路径代理(USB 侧 `192.168.88.1`),
  固定核 1;UI 任务在核 0,中继栈落 PSRAM。
- **规则分流** —— Clash 子集(`DOMAIN*`、`IP-CIDR*`、`DST-PORT`、`GEOIP`、`MATCH`,
  256 条存 NVS)、旁路规则的全局 PROXY 开关、CN-only 内置 GEOIP blob + 懒解析 LRU。
  启动时自动自愈 littlefs overlay(优先从 `nodecache` `geoip_blob_v1` 恢复手动更新备份,
  无备份则物化内置 blob),确保 `storage` 重置后仍留在 `littlefs`。
- **订阅与测速** —— Clash YAML(SS / VLESS / AnyTLS)与 Base64 SS,只解析
  `proxies:`;节点表落 PSRAM 并 NVS 缓存跨升级存活;单节点与批量测速带缓存。
- **零构建网页控制台** —— 两个文件烧进 littlefs:总览 / 节点 / 分流 / 网络与系统,
  暗亮双主题、抽屉与模态、乐观更新回滚。
- **LCD 与可审计** —— 172×320 状态页(链路、实时 Mbps、节点+国旗、延迟、出口、
  PROXY、热点密码);每个 NVS 键可与运行时值对照审计。

## 硬件

| 项 | 值 |
| --- | --- |
| 板子 | 微雪 ESP32-S3-LCD-1.47(ESP32-S3R8,16 MB flash,8 MB PSRAM) |
| USB 形态 | 免驱 CDC-NCM(Win 10/11 经 MS OS 2.0 `WINNCM` 自动加载内置 `UsbNcm.sys`,macOS/Linux 原生支持)+ CDC 控制台;板子 `192.168.88.1/24`,经 DHCP 发主机 `192.168.88.2/24`(offer 无 router/DNS;手动静态仍可用) |
| Wi-Fi 形态 | 2.4 GHz STA(可选)+ 板载配置热点,控制台可随时开关 |
| 按键 | BOOT = ROM 下载模式 / 复位,RESET = 硬件复位 |

主机侧 USB DHCP、静态回退、NAT 与出口切换见 [docs/HOST-SETUP.md](../../docs/HOST-SETUP.md)。

## 快速开始

需 ESP-IDF v5.5.6 且子模块已初始化;以下假设装在 `~/esp`。

```sh
export IDF_PYTHON_ENV_PATH="$HOME/esp/idf-venv" && . "$IDF_PYTHON_ENV_PATH/bin/activate" && . ~/esp/esp-idf/export.sh
idf.py set-target esp32s3 && idf.py build && test/run.sh
idf.py -p /dev/cu.usbmodem14301 flash
```

烧录后端口变为 NCM 控制台(`ls /dev/cu.usbmodem*` 找新端口);再进下载模式按住 BOOT
短按 RESET。链路通后打开 <http://192.168.88.1/>。

## 使用代理

```sh
export http_proxy=http://192.168.88.1:1080    # HTTP 绝对路径代理 / CONNECT
export https_proxy=http://192.168.88.1:1080
export all_proxy=socks5h://192.168.88.1:1080  # SOCKS5
```

板子已配置可用节点且能连上保存的 2.4 GHz Wi-Fi 时，换电脑只需设置代理。每次上电经 USB 执行无 DNS 字面 IP 探测（`223.5.5.5:53` / `1.1.1.1:53`，限时 3 s，失败 30 s 后重试一次）并写入 NVS `host` 或 `wifi`，探测期间照走运行时 `host→STA` 快速兜底与恢复探针。网页手动 `wifi→host` 会弹确认框（实时探测 + 失败时显示可复制的 Windows NAT 配方），`host→wifi` 立即生效；已建立连接保持原路径。

Windows 保留 `ProxyOverride=<local>` 即可。板子在代理端口直接提供 HTTP 门户。USB 或已连接 STA 子网的 IPv4 字面地址经对应网卡直连，全局 PROXY 开启时也生效。详见[台架实测与并发限制](../PLAN-BAIDU-DIRECT-FIX.md)。

CONNECT 或 SOCKS 空预连接关闭时，代理状态保持不变。Wi-Fi 中继累计上传达到 32 KiB 后，可将该上游连接的 TCP 发送缓冲增至 12 MSS。详见[状态与吞吐复测](../PLAN-RESIDUAL-RETEST.md)。

## 网页控制台

<p align="center">
  <img src="../../docs/assets/readme-nodes.png" alt="节点模块按延迟升序:搜索、协议 pill、节点网格与延迟色语义、分页" width="960" />
</p>

- **总览** —— 链路拓扑、KPI 卡、出口与全局代理开关、快捷操作。
- **节点** —— 订阅抽屉、搜索 / 协议筛选 / 排序、网格与表格双视图、延迟色语义、
  分页、带进度测速。
- **分流** —— 全局 PROXY 卡、CN GEOIP 卡、带 `N/256` 实时计数的规则编辑器。
- **网络与系统** —— USB 出口、STA Wi-Fi、热点 SSID/KEY 一键复制、NVS 审计。

前端 = `index.html` + `app.js` 烧进 littlefs 镜像:inline SVG 图标、无 CDN、
无远程字体、无打包器。

## LCD 状态页

<p align="center">
  <img src="../../docs/assets/readme-lcd.png" alt="LCD 状态页渲染图:READY 头、吞吐卡、带国旗节点行、出口、PROXY 指示、USB 网关地址、Wi-Fi 状态与热点密码" width="280" />
</p>

固定 172×320 单页:链路状态、运行时长、1 Hz 上下行 Mbps、带国旗与剥 emoji 的节点名、
延迟、出口、`PROXY ON/OFF`、网关地址、Wi-Fi 状态、热点 SSID 与轮换密码、最近错误。
详见 [docs/LCD-ITEM-126.md](../../docs/LCD-ITEM-126.md)。

## 开发

```sh
test/run.sh          # 13 个主机套件,165 测试(缺 fixture 的套件优雅跳过)
test/run.sh board    # 主机侧板端测试
```

SS 回环测试(需 `shadowsocks-libev` + mbedTLS 3)与 VLESS/REALITY 主机测试
(另需 libsodium)见 [English README](../../README.md) 与
[docs/LCD-ITEM-126.md](../../docs/LCD-ITEM-126.md) 同级的设计文档。

## 文档索引

设计与计划文档为中文优先:[AP 开关](../../docs/DESIGN-AP-SWITCH.md) ·
[CN GEOIP](../../docs/DESIGN-GEOIP-CN.md) · [GEOIP overlay 恢复](../../docs/PLAN-GEOIP-OVERLAY.md) · [订阅与规则](../../docs/DESIGN-SUB-RULES.md) ·
[主机设置](../../docs/HOST-SETUP.md) · [LCD 状态页](../../docs/LCD-ITEM-126.md) ·
[持久化审计](../../docs/PERSIST-AUDIT.md) · [V1 基线](../../docs/DESIGN-USB-GATEWAY-V1.md)。

## 许可

[MIT](../../LICENSE) © 2026 DwGoing
