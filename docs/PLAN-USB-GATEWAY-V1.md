# ESP32 VPN 中继 · 电脑 USB 网关场景 V1 实施计划

> item 117 更新了 V1 网络方案。USB NCM 两端静态配置，板子 `192.168.88.1/24` 经主机 `192.168.88.2` 出网。STA 只为局域网提供网页与代理，AP 保留设置门户。主机按需开启应用代理。以[主机设置](HOST-SETUP.md)为准。
> item 128 更新了按钮与屏幕方案：板载按钮仅保留硬件功能（BOOT = 复位/上电进 ROM 下载模式，RESET = 硬件复位），LCD 固定单状态页（`PAGE_STATUS`），节点列表与切换继续走网页与 `/api/nodes`。

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 微雪 ESP32-S3-LCD-1.47 插电脑即成 VPN 网关:USB gadget 网卡 + 系统代理 :1080 走硬件 Shadowsocks,订阅经 USB 下载并在网页选节点;LCD 固定单状态页(`PAGE_STATUS`)只读展示状态、实时速率、节点与 Wi-Fi,BOOT(GPIO0)/RESET 仅保留硬件功能(BOOT = 复位/上电进 ROM 下载模式,RESET = 硬件复位),节点列表与选择继续走网页与 `/api/nodes`。

**Architecture:** 固件五层:usb_gadget(tusb NCM → esp_netif)、ss_core + proxy_srv(SS AEAD 核与 :1080 代理桥)、routing(域名规则引擎,逐连接判 SS/直连)、config(subparse 订阅解析 + LittleFS 配置页 + AP/STA 双态机 + NVS 持久化)、ui_screen(LVGL 固定单状态页 `PAGE_STATUS`,只读刷新;格式化、国旗匹配与字体覆盖 host 可测)。纯逻辑(subparse、ss 帧编解码、routing、ui 格式化/国旗/字体覆盖)host 侧 unity 测试;行为验证在 Mac 侧命令。

**Tech Stack:** ESP-IDF v5.5.6、esp32s3 target、tusb(NCM+CDC composite device)、mbedTLS AES-GCM/ChaCha20、esp_http_server、LittleFS、NVS、LVGL(component manager,版本跟官方示例仓库)、Unity(host cc)。

**Spec:** `docs/DESIGN-USB-GATEWAY-V1.md`

## Global Constraints

- ESP-IDF **v5.5.6**(官方示例仓库验证过 v5.5.6;wiki 示例 v5.5.2;满足 ≥5.3 LTS 底线);venv 用 python3.11(Mac 默认 python3=3.15 过新,IDF 5.5 不支持);`idf.py set-target esp32s3`;flash 16 MB、PSRAM 8 MB(微雪 ESP32-S3-LCD-1.47;USB-A 公头 stick,C-only Mac 需 A 公转 C 转接)。板子资料:https://docs.waveshare.net/ESP32-S3-LCD-1.47/ 。
- SS cipher 一期:`aes-128-gcm`、`aes-256-gcm`(mbedTLS 硬件加速)、`chacha20-poly1305` 兼容;SS-2022 只留枚举位。
- 代理口固定 :1080(HTTP CONNECT + SOCKS5 双开)。
- 订阅格式:Clash yaml 或 base64 包裹的订阅文本;解析器只认 SS 节点(AEAD cipher 白名单同上)。
- STA 失败 15 s → 回退 AP;AP SSID 前缀 `esp32-vpn-`。
- 规则子集 v1:`DOMAIN-SUFFIX` / `DOMAIN-KEYWORD` / `DOMAIN` / `MATCH`;hostname 大小写不敏感;**空规则 = 全 PROXY**(保持 Task 4 行为);规则存 NVS `vpn.rules`,配置页文本框编辑。
- 屏幕:LVGL(ST7789 SPI,MOSI=45/SCLK=40/CS=42/DC=41/RST=39/BL=48,见 wiki);UI task 钉核 0、代理钉核 1;固定单状态页(`PAGE_STATUS`)≤1 Hz 文本刷新、无连续动画;按钮仅保留硬件功能——BOOT(GPIO0)= 复位/上电进 ROM 下载模式,RESET = 硬件复位(固件不读 GPIO0,无翻页/确认菜单);QR/流量图/规则视图 → M3。
- 每个 Task 一个 commit,message 用 `feat/fix/test/docs: <what>`;host 测试命令 = 各组件 `test/run.sh`。
- 文档主文件名全大写、扩展名小写;目录名沿用。

## Review Focus

- 订阅里没有 SS 节点(全 VLESS/Hysteria2):解析返回空列表 + 错误信息,配置页明示,不静默——Task 5 测试钉住。
- base64 包裹 vs 裸 yaml 歧义:先探测再解,两种 fixture 都过——Task 5 测试钉住。
- USB 重插(SS 活跃中):netif down/up 后代理口与 ss 连接恢复,不 panic——Task 4 验证步骤钉住。
- 电脑不设代理:直连流量不受影响,代理口空转无副作用——Task 4 验证步骤钉住。
- 坏订阅 URL(404/超时):配置页报错、保留旧节点,不进 AP 死循环——Task 7 测试钉住。
- 空规则或全 miss:空规则 = 全 PROXY(与 Task 4 行为一致);有规则时 miss 走 MATCH 行;hostname 大小写不敏感——Task 8 测试钉住。
- UI 抢代理周期:状态屏活跃时 SS 吞吐复测 ≥3 Mbps(Task 4 用例回归)——Task 9 验证钉住。格式化/国旗/字体覆盖——`test/run.sh ui` host 测试钉住。
- gadget 抢走 USB 后控制台失踪:板子单 USB 口,NCM 起后 PHY 归 gadget,USB-Serial-JTAG 控制台消失——日志必须仍从 composite 的 CDC 口出,否则台架调试抓瞎——Task 2 Step 3 钉住。

---

## 板子核对(2026-12-17 · 实板已接)

- **实板状态**:微雪 ESP32-S3-LCD-1.47 经绿联 TB4 坞 USB2 hub 接入,枚举为 "USB JTAG/serial debug unit"(S3 原生 USB-Serial-JTAG,无桥接芯片),串口 `/dev/cu.usbmodem14301`;全速 12 Mbps;烧录与 gadget 共用此口。
- **引脚核对**(wiki Interfaces 表,与本计划一致):LCD MOSI=45 / SCLK=40 / CS=42 / DC=41 / RST=39 / BL=48(ST7789,172×320,SPI);RGB LED 数据=38(M3);TF 卡 CMD=15 / SCK=14 / D0=16 / D1=18 / D2=17(M3);BOOT=GPIO0、RESET 板载;LDO ME6217C33(800 mA);板载陶瓷天线。
- **官方示例仓库**:github.com/waveshareteam/ESP32-S3-LCD-1.47(ESP-IDF + Arduino 示例:ST7789/LVGL/TF/RGB/WiFi/BT;ESP-IDF v5.5.6 与 v6.1.1 验证过,USB 直连烧录)。wiki 的 ESP-IDF 页面向 Windows/EIM 且教程引脚基于 ESP32-S3-Zero——引脚以本节核对表为准。
- **Mac 工具链现状(2026-12-17)**:python3.11 ✓(3.11.18)、cmake ✓(4.5.1)、git/brew ✓;缺 ESP-IDF、xtensa 工具链、esptool、ninja、shadowsocks-libev → Task 1 / Task 3 补装。

---

实测补记（M2）

- [微雪 01_lcd_demo](https://github.com/waveshareteam/ESP32-S3-LCD-1.47/tree/219b25cf59f7538c82a8131c3e2446d3dec98b7a/examples/esp-idf/01_lcd_demo) 的 `main/LCD_Driver/ST7789.h` 注释写 SPI2，宏 `LCD_HOST` 实为 SPI3。网关按 Task 9 使用 SPI2_HOST，沿用示例的 12 MHz、172×320、X/Y 偏移 34/0、BGR、X 镜像、反色、RGB565 小端和 LVGL 8.3.11。背光 GPIO48 采用 5 kHz LEDC，占空比 50%。
- STA 关联失败在 15 秒预算内允许驱动重试两次，耗尽后开启配置热点。状态页 READY 表示已配置，ONLINE 表示上次收到所选节点的有效 SS 响应。空闲时不做主动探测。
- item 128 按钮硬件化后已移除 `ui_key.c`、GPIO0 轮询、`PAGE_NODE` 及台架 `-DUI_MENU_TEST=ON` 模拟按键，LCD 固定为单状态页 `PAGE_STATUS`（核 0，`page=0`）；BOOT = 复位/上电进 ROM 下载模式，RESET = 硬件复位，节点与 Wi-Fi 切换继续走网页与 `/api/nodes`。本板由 USB 单独供电，拔下即断电，无法观察拔下后的屏幕。
- 订阅测试使用 `tests/fixtures/sub_clash.yaml` 和本地 SS 服务。首次报告的 HTTP 200 后空列表未能复现，新增实收长度和解析计数日志。验证过截断响应 24/686 字节后重试成功，HTTP 404 后重启保留上次成功的订阅、节点和错误提示。NVS 保存网络与订阅凭据，当前分区未加密。

实测补记（M0）

- Task 1 的浅克隆后在 IDF 目录运行 `git submodule update --init --recursive --depth 1`，否则 Unity、lwIP 等源码缺失。先激活 Python 3.11 venv，安装与导出环境均保留 `IDF_PYTHON_ENV_PATH`。首烧实测 `esp_psram_get_size()=8388608 bytes`。
- Task 2 的 IDF 示例桥接 Wi-Fi。此处使用 esp_tinyusb 的默认 NCM+CDC 描述符，直接接入板端 esp_netif。板子与 Mac 均使用静态地址。板子固定 192.168.88.1/24，Mac 固定 192.168.88.2/24 并提供 NAT。该网段需无冲突。Task 6 配网 AP 需单独启用 DHCP DNS 选项。
- 实测下载口 `/dev/cu.usbmodem14301`，启动后变为 `en17`（192.168.88.2）与 CDC `/dev/cu.usbmodem1234561`，用 `monitor --no-reset` 看实时日志。以 1200 波特打开 CDC 可返回下载模式。

### Task 1: 仓库骨架与构建环境(M0 前置)

**Files:**
- Create: `main/CMakeLists.txt`, `main/main.c`(空 app:打印版本与 netif 占位), `CMakeLists.txt`, `sdkconfig.defaults`, `partitions.csv`(app_fat + storage), `test/run.sh`(host unity 骨架)
- Modify: `README.md`(构建/烧机/代理设置三行命令)

**Interfaces:**
- Consumes: 无。
- Produces: 可构建仓库;`idf.py build` 通过;host unity 骨架可供 Task 3/5 复用(`test/run.sh <component>`)。

- [ ] **Step 1:** 工具链:`brew install ninja`(cmake/git 已有);`python3.11 -m venv ~/esp/idf-venv`(默认 python3=3.15 过新);`git clone -b v5.5.6 --depth 1 https://github.com/espressif/esp-idf ~/esp/esp-idf`;`IDF_PYTHON_ENV_PATH=~/esp/idf-venv ./install.sh esp32s3`;`. ./export.sh`;`idf.py --version` → v5.5.6。
- [ ] **Step 2:** 写空 app 与 `sdkconfig.defaults`(target esp32s3、PSRAM octal、partition=custom、LittleFS+NVS 使能);`idf.py build` 通过。
- [ ] **Step 3:** 实板首烧(板已在 `/dev/cu.usbmodem14301`):`idf.py flash monitor` 经原生 USB 烧空 app,monitor 出日志且 `esp_psram_get_size()` 报 8 MB——M0 第一检查点。
- [ ] **Step 4:** 写 `test/run.sh`:cc 编译 `test/<comp>/test.c` + unity + 组件源,全 PASS 退出 0。
- [ ] **Step 5:** Commit:`feat: repo skeleton with idf build and host unity harness`。

### Task 2: NCM gadget 起网口(M0)

**Files:**
- Create: `components/usb_gadget/include/usb_gadget.h`, `components/usb_gadget/usb_gadget.c`, `components/usb_gadget/CMakeLists.txt`, `components/usb_gadget/tusb_conf.h`
- Modify: `main/main.c`(启动 gadget netif 并打印 IP)

**Interfaces:**
- Consumes: IDF tusb device 例程(`examples/peripherals/usb/device/tusb_ncm`)。
- Produces: `esp_err_t usb_gadget_start(esp_netif_t **out_netif)`;netif 描述名 `usbncm`;USB 双端静态 IPv4（见实测补记）;控制台走 gadget 的 CDC-ACM 串口(gadget 运行期间 `idf.py monitor` 仍可用)。

- [ ] **Step 1:** 从 tusb_ncm 例程裁出 **composite** gadget:NCM(netif `usbncm`)+ CDC-ACM(控制台),`CFG_TUD_NCM=1` + `CFG_TUD_CDC=1`;接 esp_netif,IDF console 指到 CDC 口。理由:板子单 USB 口,gadget 拿走 PHY 后 USB-Serial-JTAG 控制台消失,composite 保住网关态下的日志与 `idf.py monitor`(macOS 对 NCM 与 CDC-ACM 均零驱动)。
- [ ] **Step 2:** `idf.py flash`;Mac `ifconfig` 出现新 NCM USB 以太网接口并拿到 link,同时出现新 CDC 串口(`/dev/cu.usbACM*` 或 `usbmodem*`)。
- [ ] **Step 3:** Mac 给该接口配 IP;`ping <板子IP>` 通;`idf.py monitor` 走 CDC 口在 gadget 运行中出实时日志。
- [ ] **Step 4:** Commit:`feat: tusb NCM+CDC composite gadget netif on esp32s3`。

### Task 3: SS AEAD 核(M1)

**Files:**
- Create: `components/ss_core/include/ss_core.h`, `components/ss_core/ss_aead.c`, `components/ss_core/ss_stream.c`, `components/ss_core/CMakeLists.txt`, `test/ss_core/test.c`, `test/ss_core/vectors.h`
- Test: `test/run.sh ss_core`

**Interfaces:**
- Consumes: mbedTLS AES-GCM / ChaCha20-Poly1305。
- Produces: `typedef enum { SS_AES_128_GCM, SS_AES_256_GCM, SS_CHACHA20_POLY1305 } ss_cipher_t;`、`ss_cfg_t{const char *host; uint16_t port; const char *password; ss_cipher_t cipher;}`、`ss_stream_t`、`esp_err_t ss_stream_open(const ss_cfg_t*, ss_stream_t**)`、`ss_stream_read/ss_stream_write/ss_stream_close`。

- [ ] **Step 1:** 写失败测试:帧编解码(host,纯 C)+ cipher 枚举白名单;`test/run.sh ss_core` FAIL。
- [ ] **Step 2:** 跑测试确认 FAIL(帧头偏移与 cipher 白名单两处先红)。
- [ ] **Step 3:** 实现 ss_aead(ss 帧头 + AEAD 加解密,mbedTLS AES-GCM/ChaCha20-Poly1305);`test/run.sh ss_core` PASS。
- [ ] **Step 4:** Commit:`feat: ss aead frame codec`。
- [ ] **Step 5:** 实现 ss_stream(TCP 客户端 + ss_stream_read/write/close 桥)。
- [ ] **Step 6:** 目标侧验证:Mac `brew install shadowsocks-libev`,起 `aes-256-gcm` 服务端;板子 ss_stream 连它回环一个 1 MB 文件,md5 一致。
- [ ] **Step 7:** Commit:`feat: ss stream tcp bridge`。

### Task 4: 代理口 :1080(M1)

**Files:**
- Create: `components/proxy_srv/include/proxy_srv.h`, `components/proxy_srv/proxy_srv.c`, `components/proxy_srv/CMakeLists.txt`
- Modify: `main/main.c`(usb_gadget_start + ss 连接配置来源临时硬编码 + proxy_srv_start)

**Interfaces:**
- Consumes: `usb_gadget_start`(Task 2)、`ss_stream_open`(Task 3)。
- Produces: `typedef struct { uint16_t listen_port; } proxy_cfg_t;`、`esp_err_t proxy_srv_start(const proxy_cfg_t*)`;每个入站连接 = HTTP CONNECT 或 SOCKS5 握手 → 一条 ss_stream。

- [ ] **Step 1:** 实现 :1080 监听与双协议握手(单 accept 循环,每连接一线程或轻量队列,栈 ≥6 KB 走 PSRAM)。
- [ ] **Step 2:** 用 `curl --noproxy '' -x http://192.168.88.1:1080 -sS https://www.gstatic.com/generate_204 -o /dev/null -w '%{http_code}'` 和 `socks5h://192.168.88.1:1080` 分别验证 204。204 无响应体，单流吞吐另用 4 MiB 文件，Mac 在 USB 地址 192.168.88.2 起 ss-server 和 HTTP 文件服务，`curl --noproxy '' --proxytunnel -x http://192.168.88.1:1080 http://192.168.88.2:18080/transfer.bin -o received.bin -w '%{speed_download}'` ≥375000 B/s，且 cmp 一致。
- [ ] **Step 3:** 重插 USB:拔线 5 s 插回,代理口恢复可 curl;电脑不设代理时直连 curl 不受影响。
- [ ] **Step 4:** Commit:`feat: http connect and socks5 proxy on usb gadget netif`。

实测补记（M1）

- 1200 波特触发下载时，仅重启或单纯断开 TinyUSB 曾导致 Mac 枚举失败。卸载 TinyUSB，切回 Serial/JTAG PHY 后再重启，下载口恢复。手动 BOOT 进入 ROM 后若烧录仍停在 `waiting for download`，实测 `esptool.py --chip esp32s3 --port /dev/cu.usbmodem14301 --before default_reset --after watchdog_reset read_mac` 可启动应用。端口号按实际替换。
- 初测 4 MiB 单流 2.90–2.95 Mbps。编译改为 -O2，NCM 双向 NTB 调至 6400 字节后，三轮 3.72、3.79、3.74 Mbps。Mac 本地 AES-256-GCM 服务器接入 USB 子网，尚未测 Wi-Fi 上行。
- 活跃时拔板，原连接重置，CDC 消失至再枚举间隔 21.28 秒。重插后新建 CONNECT、SOCKS5 均 204，4 MiB 复测 3.78 Mbps。已建立 TCP 会话不跨断电保留，续传需应用重新发起。

### Task 5: 订阅解析器(M2)

**Files:**
- Create: `components/subparse/include/subparse.h`, `components/subparse/subparse_clash.c`, `components/subparse/subparse_b64.c`, `components/subparse/CMakeLists.txt`, `test/subparse/test.c`, `tests/fixtures/sub_clash.yaml`, `tests/fixtures/sub_base64.txt`, `tests/fixtures/sub_no_ss.yaml`
- Test: `test/run.sh subparse`

**Interfaces:**
- Consumes: `components/ss_core/include/ss_core.h` 的 `ss_cipher_t`(node_t.cipher 复用)。
- Produces: `typedef struct { char name[64]; char host[64]; uint16_t port; ss_cipher_t cipher; char password[64]; } node_t;`、`typedef struct { node_t items[32]; int count; } node_list_t;`、`esp_err_t subparse(const char *text, node_list_t *out)`(自动探测 base64 vs 裸 yaml;只收 SS 白名单 cipher;无 SS 节点返回 `ESP_OK` 且 `count==0`)。

- [ ] **Step 1:** 三个 fixture 写失败测试(裸 yaml 有 SS / base64 包裹 / 全 VLESS);`test/run.sh subparse` FAIL。
- [ ] **Step 2:** 实现解析;测试 PASS;Commit:`feat: clash subscription parser with ss whitelist`。

### Task 6: 配置页与 AP/STA 双态机(M2)

**Files:**
- Create: `components/config_web/include/config_web.h`, `components/config_web/config_web.c`, `components/config_web/CMakeLists.txt`, `components/config_web/www/index.html`, `components/config_web/www/app.js`(LittleFS 分区镜像规则写进该 CMakeLists)
- Modify: `main/main.c`(双态机:有 NVS 配置→STA;无/失败→AP+captive portal)

**Interfaces:**
- Consumes: `subparse`(Task 5)、esp_http_server、esp_wifi AP/STA。
- Produces: `esp_err_t config_web_start(node_list_t *out_nodes)`;端点 `GET /`(配置页)、`POST /save`(sub_url,硬件经 USB 主机共享网络拉取并解析)、`GET /api/nodes`、`POST /api/select`(节点 name);AP SSID `esp32-vpn-<mac后缀>`。

- [ ] **Step 1:** LittleFS 镜像进 `www/`;esp_http_server 挂四端点;AP+captive portal(DNS+HTTP hook)。
- [ ] **Step 2:** 验证:擦除 NVS 烧机 → Mac 连 AP → 浏览器开配置页 → Mac 在 `tests/fixtures` 起 `python3 -m http.server 8010 --bind 192.168.88.2`，订阅 URL 用 `http://192.168.88.2:8010/sub_clash.yaml` → 页内列节点 → select → STA 起 → Task 4 的 curl 代理通。
- [ ] **Step 3:** Commit:`feat: subscription config web ui with captive portal`。

### Task 7: 持久化与启动流(M2 收口)

**Files:**
- Modify: `components/config_web/config_web.c`(NVS 写 `vpn.sub_url` / `vpn.node`)、`main/main.c`(boot:读 NVS→STA→ss_stream→proxy;坏订阅保留旧节点+错误页;STA 15 s 超时回退 AP)
- Test: host 侧只给 subparse 补错误码用例;NVS/STA 行为在目标侧 Step 2 验证。

**Interfaces:**
- Consumes: Task 5/6 全部。
- Produces: `esp_err_t app_boot(void)`;NVS keys `vpn.sub_url`、`vpn.node`。

- [ ] **Step 1:** 写 NVS 读写与 boot 状态机(含 15 s STA 超时回退 AP)。
- [ ] **Step 2:** 验证:select 节点后重启 → 免配置直接代理通;sub_url 指 404 → 重启后保留旧节点 + 配置页错误条;STA 连接失败→ 15 s 后 AP 亮。
- [ ] **Step 3:** Commit:`feat: nvs persistence and ap sta boot state machine`。

### Task 8: 规则路由(M2 收口扩展)

**Files:**
- Create: `components/routing/include/routing.h`, `components/routing/routing.c`, `components/routing/CMakeLists.txt`, `test/routing/test.c`
- Modify: `components/proxy_srv/proxy_srv.c`(握手拿 hostname → routing_eval → ss_stream 或普通 TCP)、`components/config_web/config_web.c` + `www/index.html`(规则文本框;`POST /save` 带 rules;NVS `vpn.rules`)、`main/main.c`(boot 读规则入 proxy_srv cfg)
- Test: `test/run.sh routing`

**Interfaces:**
- Consumes: `proxy_srv_start`(Task 4,`proxy_cfg_t` 加 `const rule_list_t *rules`)、NVS/config_web(Task 6–7)。
- Produces: `typedef enum { ROUTE_PROXY, ROUTE_DIRECT } routing_action_t;`、`typedef struct { char type[16]; char value[64]; char action[8]; } rule_t;`、`typedef struct { rule_t rules[32]; int count; char final_action[8]; } rule_list_t;`、`esp_err_t routing_parse(const char *text, rule_list_t *out);`、`routing_action_t routing_eval(const rule_list_t *rules, const char *hostname);`(type ∈ DOMAIN_SUFFIX / DOMAIN_KEYWORD / DOMAIN;hostname 比较转小写;`count == 0` → 全 ROUTE_PROXY)。

- [ ] **Step 1:** 写失败测试:规则文本 fixture(suffix / keyword / domain / MATCH)、大小写不敏感、`count == 0` 全 PROXY、miss 走 final;`test/run.sh routing` FAIL。
- [ ] **Step 2:** 跑测试确认 FAIL。
- [ ] **Step 3:** 实现 routing.c(行解析 + 逐条匹配);`test/run.sh routing` PASS。
- [ ] **Step 4:** Commit:`feat: domain rule routing engine`。
- [ ] **Step 5:** 接线:`proxy_cfg_t` 加 `rules`;proxy_srv 握手后逐连接选 ss_stream 或普通 TCP(USB NCM 网口);配置页规则文本框 + `POST /save` + NVS `vpn.rules`;main boot 加载。
- [ ] **Step 6:** 验证:规则 = `DOMAIN-SUFFIX,local,DIRECT` + `DOMAIN-SUFFIX,com,PROXY` + `MATCH,DIRECT`;`curl -x` 一个 `.local` 主机(Mac 起本地 server)= 直连(板子 ss 侧无连接日志),`curl -x https://www.gstatic.com/generate_204` = 走 SS 回 204;清空规则 → 全 PROXY(Task 4 用例回归)。
- [ ] **Step 7:** Commit:`feat: wire rule routing into proxy and config page`。

### Task 9: 固定单页状态屏(M2 收口扩展 · item 128 已移除板端键菜单)

**Files:**
- Create: `components/ui/include/ui.h`、`components/ui/ui.c`(LVGL 固定单状态页 `PAGE_STATUS`)、`components/ui/lcd.c`、`components/ui/ui_fmt.c`、`components/ui/ui_flag.c`、`components/ui/ui_flags_img.c`、`components/ui/ui_font_cjk_*.c`、`components/ui/ui_font_cov.c`、`components/ui/idf_component.yml`(lvgl 依赖)、`components/ui/CMakeLists.txt`、`test/ui/test.c`
- Modify: `components/config_web/config_web.c`(暴露状态 getter)、`components/proxy_srv/proxy_srv.c`(`proxy_state()` / `proxy_rates()`)、`main/main.c`(boot `ui_screen_start()` + `ui_set_provider(screen_status)` + 核钉扎)
- Test: `test/run.sh ui`

**Interfaces:**
- Consumes: config_web 状态(Task 6–7)、proxy_srv 状态与速率(Task 4 / item 126)、usb_gadget_ip(item 126)。
- Produces: `typedef enum { PAGE_STATUS = 0 } ui_page_t;`、`ui_status_t`、格式化/国旗/字体覆盖纯函数、`esp_err_t ui_set_provider(ui_status_t (*status_fn)(void));`、`void ui_screen_start(void);`。板载按钮仅保留硬件功能(BOOT = 复位/上电进 ROM 下载模式,RESET = 硬件复位),固件不采样 GPIO0;节点列表与选择继续通过网页与 `/api/nodes` 完成。

- [x] **Step 1:** 实现纯 C 格式化、12 国旗匹配与 CJK 字体覆盖测试;`test/run.sh ui` PASS。
- [x] **Step 2:** 接线:`idf_component.yml` 加 lvgl(8.3.11);ST7789 初始化照官方示例仓库——SPI2_HOST 12 MHz、172×320 面板 offset/反色/色序照示例,引脚 MOSI=45/SCLK=40/CS=42/DC=41/RST=39,BL=GPIO48(PWM 调光,50%);固定渲染 `PAGE_STATUS`;main 钉 UI task 核 0、代理核 1;boot `ui_screen_start()`。
- [x] **Step 3:** 验证(含 item 128 按钮硬件化):boot 后状态页 SSID/IP/节点/国旗/vpn 态与 `/api/nodes?audit=1`、`curl` 实测一致;CDC 日志固定输出 `core=0 page=0`;节点列表与切换走网页与 `/api/nodes` 不变。

### Backlog(M3,可选,不进本轮计划)

双上行(USB host RNDIS/ECM)failover + 默认路由切换;Web OTA;手填单服务器兜底;chacha20-poly1305 全矩阵回归;SS-2022;订阅 rules 段解析;geoip 直连(chnrules-lite 进 flash);QR 配置入口(屏绘二维码);流量 sparkline/包计数;规则路由视图;完整 LVGL HMI;第二用户键(bench 确认侧面按键后再加);RGB 指示灯(GPIO38,链路/VPN 状态)。
