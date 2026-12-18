# esp32-vpn

微雪 ESP32-S3-LCD-1.47 USB 网关。使用 ESP-IDF v5.5.6、Python 3.11、CMake 和 Ninja，初始化 IDF 的 Git 子模块后运行 `install.sh esp32s3`。以下假设 IDF 与虚拟环境安装在 `~/esp`。

```sh
export IDF_PYTHON_ENV_PATH="$HOME/esp/idf-venv" && . "$IDF_PYTHON_ENV_PATH/bin/activate" && . ~/esp/esp-idf/export.sh
idf.py set-target esp32s3 && idf.py build && test/run.sh
idf.py -p /dev/cu.usbmodem14301 flash
```

启动后下载口会切换为 NCM 网卡和 CDC 控制台。用 `ls /dev/cu.usbmodem*` 找到新端口，运行 `idf.py -p /dev/cu.usbmodem1234561 monitor --no-reset`。按 Ctrl+] 退出。再次烧录前用 `python -c 'import serial; serial.Serial("/dev/cu.usbmodem1234561",1200).close()'` 返回下载模式，或按住 BOOT 按一下 RESET 后松开 BOOT。每次都以实测端口为准。

## 接入与网络共享

先按 [主机设置](docs/HOST-SETUP.md) 配好 USB 静态地址和 NAT。主机为 `192.168.88.2/24`，USB 网关栏留空。板子为 `192.168.88.1/24`，默认网关为主机。USB 链路无 DHCP。运行 `ping -c 3 192.168.88.1` 并打开 [配置页](http://192.168.88.1/)。旧的 sdkconfig 需在 menuconfig 中开启 `CONFIG_ESP_NETIF_SET_DNS_PER_DEFAULT_NETIF=y` 后重新构建。

网页「网络 → 代理出口」可选主机网络（默认）或自身 Wi-Fi。选择保存到 NVS，只影响新建的节点隧道，断线不会自动切换。订阅、测速、DIRECT 和校时固定经主机。终端切换见[出口 API](docs/HOST-SETUP.md#代理出口)。升级时需同时更新应用和网页分区。

网页和 HTTP CONNECT / SOCKS5 代理常开，主机通过终端环境变量或系统代理选择是否使用 `192.168.88.1:1080`。同网段设备可以访问 STA 地址的网页和 1080 端口，请只连接可信 Wi-Fi。网页「网络 → 配置热点」支持随时手动开关板载配置热点（`POST /api/ap`）：NVS `ap_manual` 采用三态语义，未设置时按“无已存 Wi-Fi 则开启”自动规则运行，设置后手动状态压过自动规则并跨重启保持；热点密码在首启生成 8 位十进制数字后持久化至 NVS `ap_key`。网页「局域网 Wi-Fi」已存列表（最多 4 个）每行支持 `✕` 直接删除（`POST /api/wifi_del`）：删除当前活跃网络不强断既有连接，删空且 STA 断开（且非手动关闭热点）时自动拉起配置热点。板子由 USB 供电，拔下即断电。可用 `test/run.sh board` 单独运行主机测试。

## SS 回环测试

安装 `brew install shadowsocks-libev mbedtls@3` 后运行 `test/run.sh ss_core`。非 Homebrew 环境可设置 `MBEDTLS_PREFIX` 指向 mbedTLS 3 的安装前缀。

在隔离 USB 链路上用 `idf.py -DSS_LOOP_TEST=ON build` 编译并烧录测试固件。确认 Mac 地址为 192.168.88.2 后，在两个终端分别运行

```sh
ss-server -s 192.168.88.2 -p 18388 -k usb-bench-only -m aes-256-gcm --no-delay
python3 test/ss_core/loop.py
```

比对 1 MiB 随机数据的原文、回传内容和 MD5。测试结束后停止 ss-server，用 `idf.py -DSS_LOOP_TEST=OFF build` 切回正常固件。测试口令只用于此本地测试。

## 订阅缓存

Clash YAML 支持 SS AEAD、VLESS TCP 和 AnyTLS，Base64 URI 支持 SS。订阅仅解析 `proxies:` 节点列表（跳过 `proxy-groups:`、`dns:`、`rule-providers:`、`rules:`，不再收集策略组）。下载上限 1 MiB，无法分配内存或无法写入独立 NVS 时报告失败。名称最多 95 字节（`name[96]`），主机、SNI 和密码各最多 255 字节。节点表从 16 条开始按倍数扩容，161 个节点占 256 个槽位，每条约 1 KiB，缓冲与列表均落 PSRAM。

缓存使用 `NODES_MAGIC`（`0x4E4F4445`，`"NODE"`）+ `count` + 连续 `node_t` 记录格式，容量和指针均不落盘；首次读取自动兼容转换旧版 4104 字节前缀的 `nodes_v2`（`name[64]` + 策略组）与 `nodes_v1` 格式，升级固件无需重新下载订阅。升级时请用完整的 `idf.py flash` 更新分区与网页资源；应用分区尾部划出 1 MiB 给独立的 `nodecache` NVS，原 64 KiB NVS、应用和网页起始地址不变。缓存和原配置均未加密。临时订阅导入可在 `/save` JSON 中附带 `"keep_url":true` 保留原刷新地址。

## 分流规则与全局 PROXY 开关

网页「规则」页提供**全局 PROXY 开关**与**手填分流规则**：

- **全局 PROXY 开关**（NVS key `gproxy`，默认关闭）：开启时所有入站代理连接强制走当前选中节点隧道（旁路手填规则）；关闭时按手填规则顺序评估。支持网页乐观开关或 `POST /api/gproxy`（`{"gproxy": true|false}`）实时切换，立即对新连接生效。
- **手填规则（Clash 子集 + CN GEOIP）**：支持 `DOMAIN`、`DOMAIN-SUFFIX`、`DOMAIN-KEYWORD`、`IP-CIDR`、`IP-CIDR6`、`DST-PORT`（支持逗号分隔多端口/范围）、`GEOIP`（`GEOIP,CN,DIRECT`）和 `MATCH`，最多 256 条，规则文本最多 16384 字节（存 PSRAM 堆与 NVS `rules_v2`）。宽容接受 Clash 列表粘贴格式（行首 `- `、引号字段、`\u`/`\U` 转义、行尾 `#` 注释、类型/动作大小写及 `-`/`_` 混写、第四字段 `no-resolve` 忽略）。规则列表为空或未命中且无 `MATCH` 时默认走 `DIRECT`；`.mrs`/外抓规则集与非 CN 国家码留待后续。
- **CN-only GEOIP 数据库与懒解析**：由 `tools/gen_geoip.py` 从 Loyalsoldier `geoip-only-cn-private.dat` 生成 `tools/geoip-cn.txt`（4134 条 IPv4 + 1293 条 IPv6）及同源内置二进制 blob（`components/geoip/geoip_blob.c`，64116 字节，`GEO1` 有序二分查表，PSRAM 存储）。启动优先校验并载入 littlefs `/www/geoip.blob`，失败或不存在时自动回退内置兜底；网页「网络 → CN GEOIP 库」支持填写纯文本 CIDR 地址（`geoip_url` 存 NVS，默认公开源 `https://raw.githubusercontent.com/Loyalsoldier/geoip/release/text/cn.txt`）并经 USB-NCM（`POST /api/geoip`）拉取解析覆盖，更新失败保留原版本。仅当规则包含 `GEOIP` 且全局开关关闭时，代理入口才对域名执行懒解析并写入 64 槽 LRU 缓存（成功 300 s / 失败 30 s TTL，字面量 IPv4/IPv6 直接走对应段）。

## VLESS TCP

主机测试另需 `brew install libsodium`。普通 TLS 由 mbedTLS 处理，默认校验 CA 和主机名。REALITY 使用 mbedTLS 的 HKDF、SHA、AES-GCM 和 libsodium 的 X25519、Ed25519，限定 TLS 1.3、AES-128-GCM/SHA256 和经典 X25519。校验 REALITY 叶证书 MAC、CertificateVerify 和 Finished，拒绝回退站点。此路径不支持会话恢复、KeyUpdate 或混合密钥交换。支持 xtls-rprx-vision，上行保留外层 TLS，下行按服务器指令结束填充或切换直传。

client-fingerprint 为 chrome 时启用 h2、http/1.1 的 ALPN 顺序，不能逐字节复刻浏览器 ClientHello。其他非空指纹会拒绝连接。参考 [Xray VLESS](https://github.com/XTLS/Xray-core/tree/main/proxy/vless/encoding)、[REALITY](https://github.com/XTLS/Xray-core/blob/main/transport/internet/reality/reality.go) 和 [TLS 1.3](https://www.rfc-editor.org/rfc/rfc8446)。

## AnyTLS TCP

按 [AnyTLS v2](https://github.com/anytls/anytls-go/blob/main/docs/protocol.md) 认证、发送设置和目标地址，处理控制帧与分片。每个入站 TCP 连接独占一个 TLS 会话，使用默认填充方案。没有跨连接复用或共享服务端下发的填充更新。TLS 默认校验证书，只有订阅显式配置 insecure 或 skip-cert-verify 才跳过。

## 中继资源

代理仍固定在核 1，UI 在核 0。每条中继任务使用 32 KiB PSRAM 栈。TCP 接收窗口 192 KiB，按 MSS 1440 配 144 个接收队列槽位，Wi-Fi 动态接收缓冲上限 192 个。Wi-Fi、lwIP 和 USB 收包副本优先使用 PSRAM，关闭 STA 省电以降低局域网访问延迟。已有 sdkconfig 的开发环境需同步 sdkconfig.defaults 中的窗口缩放、接收队列和 PSRAM 配置。主机流测试使用 Python 3 与 openssl 临时创建本地 TLS 证书。

## 状态屏幕与按钮

网页和屏幕共用 SS、VLESS、AnyTLS 标签。切换只影响新连接。LCD 固定为单状态页（`PAGE_STATUS`，172×320 紧凑排版，见 [LCD 状态页说明](docs/LCD-ITEM-126.md)），显示 ONLINE/READY/OFFLINE、运行时长、1 Hz 实时上下行 Mbps（空闲显 `0.0`）、国旗标（`ui_node_flag()` 解析原始名称）与经 `ui_format_node_name()` 剥离 emoji 后的节点名、延迟、代理出口、`PROXY ON/OFF` 指示（来源 `proxy_state().gproxy`）、动态读取的 USB VPN 网关地址（`192.168.88.1:1080`）、Wi-Fi 状态（`AP ON`/`STA UP`/`OFF`）、底部常显的板载热点 SSID 与 8 位数字密码（`KEY <8位数字>`，不论热点开启或关闭均显示）与错误提示。

板载按钮仅保留硬件功能：**BOOT**（GPIO0）用于复位或上电进入 ROM 下载模式，**RESET** 用于硬件复位；固件不读取 GPIO0，无板端翻页或确认菜单。节点列表、搜索与切换配置全部由网页与 `GET /api/nodes`（支持 `type` 和 `q` 参数，返回 `nodes`、`types`、`gproxy`、`ap_manual`、`rules` 以及 `up_mbps`、`down_mbps`、`usb_ip`，`?audit=1` 另返回 `ap_manual`、`ap_key` 等 NVS 核对结果，不再返回策略组）完成。

## 节点测速

向 `/api/test` POST JSON `{"name":"节点名"}` 或 `{"all":true}`，返回 202 后由独立任务顺序执行。GET `/api/nodes` 的 test 对象提供运行状态、计数、总时长与最大单次等待。latency_ms 与 nodes 按索引对应，正数为收到 HTTP 204 的毫秒数，0 未测，-1 超时，-2 失败。active_ms 是当前节点缓存。测速直接使用目标节点，跳过分流规则。

从解析节点主机名开始计时，经 TCP 和订阅指定的协议到 `http://www.gstatic.com/generate_204`。网络 I/O 共用 2850 ms 截止时间，批处理最多等待约 2950 ms，超时后迟到的清理任务不能修改结果。每 16 条和结束时写入 nodecache 的 latency_v1，记录按节点完整配置的 CRC32 对应。断电可能丢失尚未提交的一批进度。单测完成即提交。

在 USB 主机运行 `python3 test/probe/board.py --all --count 161` 启动并核对本地 CNIX 全量测试。只运行 `python3 test/probe/board.py` 读取当前进度和缓存摘要。重启前后可比较映射摘要，任务计数本身不持久化。

## 文档索引

- [配置热点手动开关 · LCD 热点状态 · Wi-Fi 删除设计](docs/DESIGN-AP-SWITCH.md)与[实施计划](docs/PLAN-AP-SWITCH.md)：NVS `ap_manual` 三态与 `ap_key` 八位密码持久化、`POST /api/ap` · `/api/wifi_del`、`network_remove` 与 LCD 底部热点身份卡。
- [CN-only GEOIP 路由设计](docs/DESIGN-GEOIP-CN.md)与[实施计划](docs/PLAN-GEOIP-CN.md)：`tools/gen_geoip.py` 生成 canonical 文本 + 内置 `GEO1` blob、`/www/geoip.blob` USB-NCM 下载覆盖、`GEOIP,CN,DIRECT` 与懒 DNS 缓存。
- [订阅节点 · 全局 PROXY 开关 · 手填规则设计](docs/DESIGN-SUB-RULES.md)与[实施计划](docs/PLAN-SUB-RULES.md)：proxies-only 订阅、`name[96]` + wire 迁移、Clash 子集规则、全局开关与 LCD 剥 emoji。
- [主机设置与代理开关](docs/HOST-SETUP.md)：USB NCM 静态地址、macOS/Linux/Windows NAT 共享与出口切换。
- [LCD 状态页与按钮硬件化说明（item 126–128）](docs/LCD-ITEM-126.md)：实时上下行速率口径、`/api/nodes` 新字段、172×320 排版、国旗与 CJK 字体、按钮硬件化与单页状态屏。
- [Wi-Fi 出口断流排查（item 123）](docs/SPEED-ITEM-123.md)：TLS 会话复用、TinyUSB 核 0 与 lwIP 乱序缓冲修复。
- [节点隧道出口验收（item 121）](docs/ACCEPTANCE-ITEM-121.md)：host/wifi 双出口持久化与 NVS 核对。
- [持久化审计](docs/PERSIST-AUDIT.md)：NVS 八项配置与节点缓存写入校验。
- [USB 网关 V1 设计](docs/DESIGN-USB-GATEWAY-V1.md)：总体硬件与软件架构基线。
