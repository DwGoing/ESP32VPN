# Item 126 · LCD 状态页优化：实时上下行速率、USB VPN 网关 IP 与 172×320 排版

2026-12-17 上海时间，微雪 ESP32-S3-LCD-1.47（172×320 ST7789 SPI），ESP-IDF 5.5.6，LVGL 8.3.11。基线 `main` 为 `f33611e`，开发分支为 `feat/item-126-lcd-speed`。最终验证应用镜像 `build/esp32_vpn.bin`（`0x19f100` B）SHA-256 为 `1e77b759602068b68fc7544a6850acd700814a9647d62de58868547aac0a1ce2`，LittleFS 镜像 `build/storage.bin` SHA-256 为 `8612797ad2f1ae1885ed7cf46291cafcc6c4bdc89448331ff3b76f1eba2b6d15`。

---

## 1. 实时上下行速率：计数口径与平滑策略

### 1.1 字节计数口径

在 [components/proxy_srv/proxy_srv.c](../components/proxy_srv/proxy_srv.c) 的 `bridge()` 中，仅对经过 VPN 隧道（`s != NULL`）的实际载荷字节累加双向计数：

| 方向 | 含义 | 计数位置 | 是否计入 |
| --- | --- | --- | --- |
| 上行（`up`） | 主机 → 板子 → 节点 | `tunnel_write(s, buf, k) == k` 成功后累加 `(size_t)k` | 计入 |
| 下行（`down`） | 节点 → 板子 → 主机 | `tunnel_read(s, buf, BUFFER)` 返回 `k > 0` 且 `proxy_send(client, buf, k)` 成功后累加 `(size_t)k` | 计入 |
| 排除流量 | `ROUTE_DIRECT` 直连、测速探针 `probe.c`、Web 管理台 HTTP、订阅下载、SOCKS5/CONNECT 握手头、`TUNNEL_CONTROL` 控制帧 | 不走 `s != NULL` 的 `bridge()` 数据分支 | 不计入 |

核 1 的 `relay` worker 写字节计数、核 0 的 `esp_timer` 采样与 UI/HTTP 读取共用独立自旋锁 `stats_lock`（`portMUX_TYPE`），避免 64 位计数器在 32 位 Xtensa 架构下撕裂，也不与 `state_lock` 互相阻塞。

### 1.2 1 Hz 采样差分、平滑与归零策略

纯 C 采样器实现在 [components/proxy_srv/rate.h](../components/proxy_srv/rate.h) 与 [components/proxy_srv/rate.c](../components/proxy_srv/rate.c)，由 `proxy_srv_start()` 创建周期为 `1000000 us`（1 Hz）的 `esp_timer`（固定核 0）驱动 `sample_rates()`：

1. **SI 换算**：使用精确微秒差 `dt_us = now_us - last_us` 按十进制 SI Mbps 计算瞬时速率：
   $$\text{inst\_mbps} = \frac{\Delta\text{bytes} \times 8}{\Delta t_{\mu\text{s}}}$$
   即 `125000 B/s = 1.0 Mbps`（与本仓库其余吞吐文档及网络常用单位一致）。
2. **冷启动即时响应（`delta > 0` 且原速率 `<= 0`）**：从空闲进入传输的首个采样周期直接取 `ema = inst_mbps`，消除从 `0` 爬升的滞后。
3. **稳态指数滑动平均（`delta > 0` 且原速率 `> 0`）**：取 $\alpha = 0.5$：
   $$\text{ema} = 0.5 \times \text{inst\_mbps} + 0.5 \times \text{ema}_{\text{prev}}$$
   兼顾 1 秒级实时性与单秒突刺/乱序抖动抑制。
4. **空闲衰减与 2 秒归零（`delta == 0`）**：
   - 第 1 个零字节周期（短暂停顿或尾包间隙）：`idle_ticks` 加 `1`，`ema *= 0.5`（若低于 `0.005 Mbps` 地板则直接清零），避免 TCP 瞬时停顿导致屏幕闪烁回 `0.0`。
   - 连续第 2 个零字节周期（或单次采样跨度 `dt_us >= 2000000 us` 且零字节）：直接置 `ema = 0.0`。
5. **保护与舍入**：对 `dt_us <= 0` 的非单调时间戳直接忽略；对计数器回退保护不发生无符号下溢；对外 JSON 经 `proxy_rate_round2()` 保留两位小数，LCD 经 `ui_format_mbps()` 保留一位小数（`< 0.05 Mbps` 与空闲均显示 `0.0`，上限钳位 `999.9`）。

---

## 2. `/api/nodes` 新增字段与动态 USB VPN 网关 IP

### 2.1 动态读取 USB NCM IP

在 [components/usb_gadget/include/usb_gadget.h](../components/usb_gadget/include/usb_gadget.h) 与 [components/usb_gadget/usb_gadget.c](../components/usb_gadget/usb_gadget.c) 新增 `usb_gadget_ip(char *out, size_t size)`，通过 `esp_netif_get_ip_info(usb, &ip)` 读取 NCM 网口实际生效的 IPv4（当前静态配置为 `192.168.88.1`）。[main/main.c](../main/main.c) 的 `screen_status()` 与 [components/config_web/config_web.c](../components/config_web/config_web.c) 均调用该接口读取，UI 层不再硬编码 `"192.168.88.1:1080"`。

### 2.2 `/api/nodes` 新增字段

| 字段 | 类型 | 含义 | 来源 |
| --- | --- | --- | --- |
| `up_mbps` | number | 隧道上行速率（Mbps，两位小数，空闲 `0`） | `proxy_rate_round2(proxy_rates().up_mbps)` |
| `down_mbps` | number | 隧道下行速率（Mbps，两位小数，空闲 `0`） | `proxy_rate_round2(proxy_rates().down_mbps)` |
| `usb_ip` | string | 板子 USB NCM 接口实际 IPv4（如 `"192.168.88.1"`） | `usb_gadget_ip()` |

原有字段（`nodes`、`types`、`groups`、`latency_ms`、`active_ms`、`active_type`、`selected`、`egress`、`proxy`、`usb`、`sta`、`ap`、`ssid`、`ip`、`uptime_s`、`error`、`rules`、`test`、`nvs` 等）全部保留。

---

## 3. 172×320 状态页与节点页排版方案

### 3.1 设计约束与字体核对

- **屏幕圆角留白**：微雪 1.47" ST7789（`172×320`）四角带圆弧，顶部从 `y=10` 起、底部至 `y=311` 止，左右至少留 `8–10 px` 内边距（内容区宽 `152–156 px`）。
- **字形核对**：`lvgl 8.3.11` 内置 Montserrat 字体与 `lv_font_simsun_16_cjk` 均**不含** Unicode `↑`/`↓`（`U+2191`/`U+2193`）与 `·`（`U+00B7`）。本方案全部标签使用纯 ASCII（`DN Mbps`、`UP Mbps`、`/`、`>`）并挂载 `lv_font_simsun_16_cjk` 作为 14 px（`body`）与 12 px（`small`）的中文字体回退，彻底杜绝缺字方块。
- **启用字体**：[sdkconfig.defaults](../sdkconfig.defaults) 启用 `CONFIG_LV_FONT_MONTSERRAT_12=y`（连同既有 `MONTSERRAT_14` 默认、`MONTSERRAT_20`、`SIMSUN_16_CJK`）。
- **单行防换行防溢出**：状态页每一行均设置明确宽度与单行高度，长文本统一使用 `LV_LABEL_LONG_DOT` 单行省略号截断，短固定标签使用 `LV_LABEL_LONG_CLIP`，并依据 `lv_font_montserrat_{12,14,20}.c` 实际字形宽度完成像素预算核对。
- **低开销脏更新**：在 [components/ui/ui.c](../components/ui/ui.c) 中通过 `slot_t` 缓存原文本与颜色（绕开 `LV_LABEL_LONG_DOT` 原地改写标签缓冲区导致的误判），并通过 `set_visible()` 先判 `LV_OBJ_FLAG_HIDDEN` 再切换页面容器，避免每秒刷新触发整屏重绘（空闲时每 5 秒 SPI flush 由 100 次降至约 11–15 次）。

### 3.2 布局图（172×320 竖屏）

```text
+----------------------------------+  y=0
| ONLINE                    12h34m |  y=10..34   (m20 + m12)
| +--------------+---------------+ |  y=38..86   Speed Card (#16293f / #294057)
| |   DN Mbps    |    UP Mbps    | |    y=43..58 (m12 MINT / CYAN)
| |     3.7      |      0.0      | |    y=59..83 (m20 PAPER)
| +--------------+---------------+ |
| NODE AnyTLS              2532 ms |  y=94..109  (m12 MUTED / RTT)
| 新加坡 A01 电信优化               |  y=112..132 (m14+CJK PAPER, 1行DOT)
| EGRESS                      HOST |  y=136..151 (m12 MUTED / MINT|CYAN)
| -------------------------------- |  y=156      Divider (#294057)
| USB VPN GW                    UP |  y=162..177 (m12 MUTED / MINT|AMBER)
| 192.168.88.1:1080                |  y=180..198 (m14 PAPER)
| -------------------------------- |  y=203      Divider
| WI-FI                     STA UP |  y=209..224 (m12 MUTED / MINT|AMBER)
| XX_Home_2.4G                     |  y=227..246 (m12+CJK PAPER, 1行DOT)
| 10.0.0.167                       |  y=248..263 (m12 MUTED, 1行DOT)
| (最近错误，无错为空)              |  y=268..287 (m12+CJK AMBER, 1行DOT)
| -------------------------------- |  y=291      Divider
|          BOOT  /  Node >         |  y=296..311 (m12 MUTED)
+----------------------------------+  y=320
```

### 3.3 坐标与字体规格表（`PAGE_STATUS`）

| 区域 | 元素 | 坐标与尺寸 `(x, y, w, h)` | 字体 / 对齐 / 长文本模式 | 颜色 |
| --- | --- | --- | --- | --- |
| 顶栏 | 连接状态 `ONLINE`/`READY`/`OFFLINE` | `(10, 10, 96, 24)` | `m20` / LEFT / CLIP | `MINT` / `AMBER` |
| 顶栏 | 运行时间 `uptime` | `(106, 16, 56, 15)` | `m12` / RIGHT / CLIP | `MUTED` |
| 速率卡 | 卡片容器 | `(8, 38, 156, 48)` | 圆角 6px，1px 边框 | `PANEL` / `EDGE` |
| 速率卡 | 中线分隔 / `DN Mbps` / 数值 | `(77,6,1,36)`；`(2,5,73,15)`；`(2,21,73,24)` | `m12` / `m20` / CENTER | `MINT` / `PAPER` |
| 速率卡 | `UP Mbps` / 数值 | `(80,5,73,15)`；`(80,21,73,24)` | `m12` / `m20` / CENTER | `CYAN` / `PAPER` |
| 节点区 | `NODE <type>` / RTT | `(8, 94, 96, 15)` / `(104, 94, 60, 15)` | `m12` / LEFT & RIGHT / CLIP | `MUTED` / `MINT`\|`AMBER` |
| 节点区 | 节点名 | `(8, 112, 156, 20)` | `m14+CJK` / LEFT / DOT | `PAPER` |
| 节点区 | `EGRESS` / `HOST`\|`WI-FI` | `(8, 136, 76, 15)` / `(84, 136, 80, 15)` | `m12` / LEFT & RIGHT / CLIP | `MUTED` / `MINT`\|`CYAN` |
| USB 区 | `USB VPN GW` / `UP`\|`DOWN` | `(8, 162, 100, 15)` / `(108, 162, 56, 15)` | `m12` / LEFT & RIGHT / CLIP | `MUTED` / `MINT`\|`AMBER` |
| USB 区 | 网关 IP 与端口 | `(8, 180, 156, 18)` | `m14` / LEFT / DOT | `PAPER` |
| Wi-Fi | `WI-FI` / `STA UP`\|`AP ON`\|`OFF` | `(8, 209, 84, 15)` / `(92, 209, 72, 15)` | `m12` / LEFT & RIGHT / CLIP | `MUTED` / `MINT`\|`AMBER` |
| Wi-Fi | SSID / STA IP | `(8, 227, 156, 19)` / `(8, 248, 156, 15)` | `m12+CJK` & `m12` / LEFT / DOT | `PAPER` / `MUTED` |
| 错误 | `last_error` | `(8, 268, 156, 19)` | `m12+CJK` / LEFT / DOT | `AMBER` |
| 底栏 | `BOOT  /  Node >` | `(10, 296, 152, 15)` | `m12` / CENTER / CLIP | `MUTED` |

`PAGE_NODE`（短按 BOOT 切换）同步保留 `Active node`、节点类型、出口、多行换行完整节点名（`156×114`）、RTT、单行实时速率 `DN x.x  UP y.y Mbps` 与 `USB GW` IP。

---

## 4. 主机与实板验证结果

### 4.1 主机单元测试（`./test/run.sh`）

12 个套件共 **70 项测试全部通过**（0 失败、0 忽略）：
- `test/proxy_srv/test.c`（9 项，新增 3 项）：`rate_idle_and_si_conversion`、`rate_ema_and_idle_decay`、`rate_independent_directions_and_guards` 覆盖 SI Mbps 换算、冷启动瞬时值、EMA $\alpha=0.5$、1 秒单拍减半、2 秒连续空闲归零、2 秒单步跨越归零、非单调时间/计数器回退保护及 `proxy_rate_round2()`。
- `test/ui/test.c`（6 项，新增 3 项）：`format_mbps_values`、`format_uptime_ranges`、`format_rtt_and_usb_addr` 覆盖保留一位小数、空闲 `0.0`、NaN/负值/上限钳位、uptime 分段格式与动态 USB 地址拼接。

### 4.2 实板台架验证（`新加坡 A01 电信优化` + `egress=host`）

1. **代理连通性**：`curl -s -x socks5h://192.168.88.1:1080 https://api.ipify.org` 返回 `23.249.27.79`。
2. **空闲 `/api/nodes?audit=1`**：
   - `selected = "新加坡 A01 电信优化"`（`active_type = "AnyTLS"`、`active_ms = 2532`）
   - `egress = "host"`、`proxy = "online"`、`usb = true`、`usb_ip = "192.168.88.1"`
   - `up_mbps = 0`、`down_mbps = 0`、`sta = true`、`ap = false`、`ssid = "XX_Home_2.4G"`、`ip = "10.0.0.167"`、`error = ""`
   - `nvs` 八项（`egress`、`wifi`、`sub_url`、`node`、`rules`、`error`、`nodes_v2`、`latency_v1`）全为 `true`。
3. **4 MiB 下行测试**（`https://speed.cloudflare.com/__down?bytes=4194304`，curl HTTP 200，`4194304 B`，`382627 B/s`，`10.96 s`）：
   - `/api/nodes` 1 Hz 采样：`down_mbps` 依次为 `0 → 0 → 0.02 → 2.11 → 2.58 → 3.07 → 3.46 → 3.72`（`up_mbps = 0`），结束后 3 秒归零（`up_mbps = 0, down_mbps = 0`）。
4. **1 MiB 上行测试**（`https://speed.cloudflare.com/__up`，curl HTTP 200，`1048576 B`，`254653 B/s`，`4.12 s`）：
   - `/api/nodes` 1 Hz 采样：`up_mbps` 依次为 `0 → 0 → 1.11 → 2.25`（`down_mbps = 0.02 → 0.01`），结束后 3 秒归零（`up_mbps = 0, down_mbps = 0`）。
5. **CDC 串口日志摘录（`/dev/cu.usbmodem1234561`，115200 bps）**：
   ```text
   I (21540) ui: LVGL 8.3.11 core=0 page=0 rtt=2532 sta=1 ip=10.0.0.167 usb=1 usb_ip=192.168.88.1 egress=host up=0.0 down=0.0 uptime=20s vpn=1 ready=0 flush=46 type=AnyTLS
   I (26540) ui: LVGL 8.3.11 core=0 page=0 rtt=2532 sta=1 ip=10.0.0.167 usb=1 usb_ip=192.168.88.1 egress=host up=0.0 down=2.9 uptime=25s vpn=1 ready=0 flush=57 type=AnyTLS
   I (31560) ui: LVGL 8.3.11 core=0 page=0 rtt=2532 sta=1 ip=10.0.0.167 usb=1 usb_ip=192.168.88.1 egress=host up=0.0 down=3.8 uptime=30s vpn=1 ready=0 flush=72 type=AnyTLS
   I (36560) ui: LVGL 8.3.11 core=0 page=0 rtt=2532 sta=1 ip=10.0.0.167 usb=1 usb_ip=192.168.88.1 egress=host up=0.0 down=0.0 uptime=35s vpn=1 ready=0 flush=83 type=AnyTLS
   I (41560) ui: LVGL 8.3.11 core=0 page=0 rtt=2532 sta=1 ip=10.0.0.167 usb=1 usb_ip=192.168.88.1 egress=host up=0.6 down=0.0 uptime=40s vpn=1 ready=0 flush=96 type=AnyTLS
   ```
   核 `core=0`、页面 `page=0`、`usb_ip=192.168.88.1`、`egress=host`、运行时间正常递进、`flush` 平稳增长且全程零异常重启。屏上最终观感待主人现场目视确认。


---

## 5. Item 127 · 节点国旗标记（按国 RGB565 位图）

### 5.1 旗子覆盖清单与节点名解析规则

基于 [test/fixtures/sub_cnix_full.yaml](../test/fixtures/sub_cnix_full.yaml) 全部 `161` 条代理节点统计，实际覆盖 `12` 个国家/地区（匹配 `150` 条，未匹配 `11` 条保持无图标、不猜旗）：

| 枚举 | 代码 | 国家 / 地区 | 匹配节点数 | 匹配规则与示例 |
| --- | --- | --- | ---: | --- |
| `UI_FLAG_SG` | `SG` | 新加坡 | 13 | `新加坡 A01 电信优化`、`狮城`、`Singapore`、`新`前缀、`SG`、`🇸🇬` |
| `UI_FLAG_JP` | `JP` | 日本 | 21 | `日本 D01 电信优化路由`、`IPv6 日本 D01 移动宽带优化`、`东京`/`大阪`、`Japan`、`日`前缀、`JP`、`🇯🇵` |
| `UI_FLAG_IN` | `IN` | 印度 | 5 | `印度 A01 IEPL专线`、`孟买`、`India`、`印`前缀、`IN`、`🇮🇳` |
| `UI_FLAG_CA` | `CA` | 加拿大 | 11 | `加拿大`、`加拿大 D01`、`多伦多`/`温哥华`、`Canada`、`加`前缀、`CA`、`🇨🇦` |
| `UI_FLAG_HK` | `HK` | 香港 | 10 | `香港 D01 联通优化`、`香港 D04 Tomorin Network©️ 高松灯中国优化®`、`Hong Kong`、`港`前缀、`HK`、`🇭🇰` |
| `UI_FLAG_TW` | `TW` | 台湾 | 21 | `台湾 D01 高带宽优化`、`台灣`/`臺灣`/`台北`、`Taiwan`、`台`前缀、`TW`、`🇹🇼` |
| `UI_FLAG_US` | `US` | 美国 | 27 | `美国`、`美国东部`、`VIP6专属 美国01`、`洛杉矶`/`硅谷`/`西雅图`/`圣何塞`、`United States`、`美`前缀、`US`、`🇺🇸` |
| `UI_FLAG_KR` | `KR` | 韩国 | 6 | `韩国 A01 移动+联通 BGP低延迟优化`、`首尔`、`Korea`、`韩`前缀、`KR`、`🇰🇷` |
| `UI_FLAG_DE` | `DE` | 德国 | 10 | `德国 D01`、`法兰克福`、`Germany`、`德`前缀、`DE`、`🇩🇪` |
| `UI_FLAG_FR` | `FR` | 法国 | 10 | `法国 D01`、`巴黎`、`France`、`法`前缀、`FR`、`🇫🇷` |
| `UI_FLAG_AU` | `AU` | 澳大利亚 | 6 | `澳大利亚 A01 IEPL专线`、`澳洲`/`悉尼`、`Australia`、`澳`前缀、`AU`、`🇦🇺` |
| `UI_FLAG_GB` | `GB` | 英国 | 10 | `英国 D01`、`伦敦`、`United Kingdom`、`英`前缀、`GB`/`UK`、`🇬🇧` |
| `UI_FLAG_NONE` | `""` | 无国度标记（隐藏图标） | 11 | `1 官网 tcp.bet`、`国泰航空机上Wifi免认证`、`VIP6专属 无端口限制 A01..A09`、空串及非国度测试名 |

纯 C 解析器实现在 [components/ui/ui_flag.c](../components/ui/ui_flag.c)（零 LVGL/ESP-IDF 依赖），按四级优先级匹配：
1. **Unicode 区域指示符旗帜 Emoji**：识别成对 `U+1F1E6..U+1F1FF` UTF-8 序列（`🇸🇬`、`🇯🇵` 等）。
2. **多字中/英文国家与城市名**：`strstr` 中文与词边界大小写不敏感英文全词扫描，取最早命中偏移（长度相同时取更长词），保证 `香港 D04 ... 高松灯中国优化` 优先判 `HK`、`IPv6 日本 ...` 与 `VIP6专属 美国01` 仍命中 `JP` / `US`。
3. **带分隔符边界的首字中文简称**：跳过前导空白及 `[`/`(`/ `{`/`【`，仅当单字 `港/台/美/韩/日/新/印/加/德/法/英/澳` 后紧接结尾、ASCII 字母数字或分隔符（空格、`-`、`_`、`|`、`/`、`.`、`]`、`)`、`}`、`:`、`】`）时生效，避免误匹配 `新节点`、`平台`、`国泰航空`。
4. **独立大写两位 ISO 代码**：要求左侧非字母数字、右侧非字母（如 `SG01`、`HK-01`、`[US]`、`UK 02`），屏蔽 `USB, A`、`500GB`、`IPV6`、`VIP6`。

### 5.2 字形方式选择与实测代价

对比三种实现路径：

| 方案 | 视觉效果与兼容性 | 选型结论 |
| --- | --- | --- |
| **按国 `24×16` RGB565 位图（`lv_img`）** | 16× 超采样（`384×256` LANCZOS 缩至 `24×16`），预烘 1 px 暗边（25% 混合 `#6e8aa8`）与 1 px 圆角（混合至背景 `INK #101f30`），命中 `lv_draw_sw_img.c` 无遮罩直拷分支；全彩可辨且零字体版权风险 | **采用** |
| **LVGL emoji / regional-indicator 字体** | LVGL 8.3.11 标准 `lv_font_t` 仅支持单色灰度字模、不支持彩色 emoji，且 `lv_txt_get_next_char()` 不合成双码点区域指示符；`LV_USE_IMGFONT` 默认未启用且仍需 PUA 映射 | 未采用 |
| **ASCII 前缀码（`[SG]`）** | Flash/RAM 增量近 0，但仍为纯文字缩写、观感不直观 | 未采用 |

由 [tools/gen_flags.py](../tools/gen_flags.py) 生成 [components/ui/ui_flags_img.h](../components/ui/ui_flags_img.h) 与 [components/ui/ui_flags_img.c](../components/ui/ui_flags_img.c)（小端 RGB565，编译期校验 `LV_COLOR_DEPTH == 16 && LV_COLOR_16_SWAP == 0`），实测资源代价如下：

- **位图尺寸**：`24×16 px`（3:2，与 16 px CJK 字高齐平；在 1.47" `172×320` 屏幕上物理尺寸约 `2.47×1.65 mm`）。
- **Flash 占用（`esp_idf_size` 与镜像统计）**：
  - `ui_flags_img.c.obj`：`.rodata = 9,412 B`（`12 × 24 × 16 × 2 = 9,216 B` 像素 + `144 B` `lv_img_dsc_t` + `52 B` 映射表）、`.text = 28 B`，合计 **`9,440 B`**。
  - `ui_flag.c.obj`：`.text = 1,028 B`、`.rodata = 748 B`，合计 **`1,776 B`**。
  - `libui.a`：`flash_total` 由 `5,461 B` 增至 `17,063 B`（**`+11,602 B`**）。
  - 最终应用镜像 `build/esp32_vpn.bin`：`1,712,304 B`（`0x1a20b0`，较 PR #2 基线 `1,700,096 B` 增 **`+12,208 B` / `+11.92 KiB`**，应用分区仍余 `85%`），SHA-256 为 `1cbc947732cea5b6c19cbb182a24d11a5ef4e7c451c2e87837a44c7d6513c8b9`；`build/storage.bin` 未改动（SHA-256 仍为 `8612797ad2f1ae1885ed7cf46291cafcc6c4bdc89448331ff3b76f1eba2b6d15`）。
- **PSRAM 占用**：**`0 B`**（位图与描述符全部常驻 Flash `.rodata` XIP）。
- **DRAM / LVGL 堆**：`libui.a` `.bss` 由 `3,308 B` 增至 `3,324 B`（**`+16 B`**，仅两个 `flag_slot_t`）；LVGL 32 KiB 堆新增 2 个 `lv_img` 对象（约 ~112 B）。
- **渲染耗时（实板核 0 `esp_timer_get_time()` 包裹 `lv_timer_handler()`）**：
  - **空闲稳态**：5 秒周期峰值 **`draw_us = 29–59 µs`**（命中 `flag_slot_t` + `slot_t` 脏缓存，`flush` 保持 `128`/`129` 零增长）。
  - **切节点重绘**（含国旗、节点名、协议、RTT 重绘及 12 MHz SPI DMA 刷屏）：峰值 **`21.6–35.2 ms`**（`JP` `34,077 µs`、`none` `21,590 µs`、`SG` `35,161 µs`）。

### 5.3 节点行坐标增量与中文字库备注

[components/ui/ui.c](../components/ui/ui.c) 仅调整两页节点行，其余布局、速率卡、USB GW、Wi-Fi、错误行、底栏、`/api/nodes` 字段及双核分配全部保持 PR #2 现状：

| 页面 | 国旗对象 `(x, y, w, h)` | 有旗时节点文本坐标 | 无旗回退节点文本坐标 |
| --- | --- | --- | --- |
| `PAGE_STATUS` | `st_node_flag` `(8, 113, 24, 16)` | `st_node_name` `(36, 112, 128, 20)`（单行 `DOT`） | `(8, 112, 156, 20)` |
| `PAGE_NODE` | `nd_flag` `(8, 67, 24, 16)` | `nd_name` `(36, 66, 128, 114)`（换行 `WRAP`） | `(8, 66, 156, 114)` |

> [!NOTE]
> LVGL 内置 `lv_font_simsun_16_cjk` 仅覆盖约千字常用子集，实测仍缺少订阅名中的部分汉字（如 `坡`、`优`、`印`、`湾`、`韩`、`德`、`澳`、`联`、`线` 等 `30` 个非 ASCII 字符）。本轮按约束不改动字体与布局，先通过彩色国旗标记让国家归属一目了然；后续若需补全中文字形，可单开 item 生成开源 CJK 子集字库替换。

### 5.4 主机与实板验证（Item 127）

1. **主机单元测试（`./test/run.sh`）**：12 个套件共 **73 项全部通过**（0 失败、0 忽略）；[test/ui/test.c](../test/ui/test.c) 新增 `flag_matches_all_twelve_countries`、`flag_rejects_unmatched_and_false_positives` 与 `flag_covers_cnix_full_fixture`（实测断言 `sub_cnix_full.yaml` 全部 `161` 节点：`150` 匹配、`11` 未匹配，12 国计数全吻合）。
2. **实板烧录与代理验证**：经 `idf.py -p /dev/cu.usbmodem14301 app-flash` 仅刷写应用分区保留 NVS 与节点缓存；`curl -s -x socks5h://192.168.88.1:1080 https://api.ipify.org` 返回 `23.249.27.79`；`/api/nodes?audit=1` 确认 `selected="新加坡 A01 电信优化"`、`egress="host"`、`usb=true`、`usb_ip="192.168.88.1"`、`up_mbps=0`、`down_mbps=0`、`nvs` 八项全 `true`。
3. **CDC 串口日志摘录（`/dev/cu.usbmodem1234561`，115200 bps）**：
   ```text
   I (151482) ui: LVGL 8.3.11 core=0 page=0 rtt=2532 sta=1 ip=10.0.0.167 usb=1 usb_ip=192.168.88.1 egress=host up=0.0 down=0.0 uptime=2m vpn=1 ready=0 flush=129 type=AnyTLS flag=SG draw_us=33
   I (156482) ui: LVGL 8.3.11 core=0 page=0 rtt=2532 sta=1 ip=10.0.0.167 usb=1 usb_ip=192.168.88.1 egress=host up=0.0 down=0.0 uptime=2m vpn=1 ready=0 flush=129 type=AnyTLS flag=SG draw_us=31
   I (161482) ui: LVGL 8.3.11 core=0 page=0 rtt=-1 sta=1 ip=10.0.0.167 usb=1 usb_ip=192.168.88.1 egress=host up=0.0 down=0.0 uptime=2m vpn=0 ready=1 flush=135 type=VLESS flag=JP draw_us=34077
   I (166482) ui: LVGL 8.3.11 core=0 page=0 rtt=1094 sta=1 ip=10.0.0.167 usb=1 usb_ip=192.168.88.1 egress=host up=0.0 down=0.0 uptime=2m vpn=0 ready=1 flush=139 type=VLESS flag=none draw_us=21590
   I (171482) ui: LVGL 8.3.11 core=0 page=0 rtt=2532 sta=1 ip=10.0.0.167 usb=1 usb_ip=192.168.88.1 egress=host up=0.0 down=0.0 uptime=2m vpn=1 ready=0 flush=145 type=AnyTLS flag=SG draw_us=35161
   ```
   空闲 `flag=SG` 稳态 `draw_us = 29–59 µs`、`flush` 零递增，切换 `SG → JP → none → SG` 全程无重启或报错。屏上最终观感留主人现场目视确认。


---

## 6. Item 127 第二轮 · LCD 中文乱码根因与 CJK 统一子集字库

### 6.1 中文乱码根因定位（LVGL 8.3.11 实查）

核对 [managed_components/lvgl__lvgl/src/font/lv_font_simsun_16_cjk.c](../managed_components/lvgl__lvgl/src/font/lv_font_simsun_16_cjk.c)、[lv_font.c](../managed_components/lvgl__lvgl/src/font/lv_font.c) 与 [lv_draw_sw_letter.c](../managed_components/lvgl__lvgl/src/draw/sw/lv_draw_sw_letter.c)，屏上观感异常由三项叠加导致：

1. **大量缺字空框（`□`）**：`lv_font_simsun_16_cjk`（`165,544 B` Flash）仅内建约千字示例子集，缺少 [test/fixtures/sub_cnix_full.yaml](../test/fixtures/sub_cnix_full.yaml) 161 条代理名 `67` 个非 ASCII 字符中的 **`30` 个**（如 `坡`、`优` → `新加□ A01 电信□化`，以及 `印`/`湾`/`韩`/`德`/`澳`/`联`/`线`/`带`/`宽`/`动`/`延`/`迟`/`双`/`栈`/`©`/`®` 等），并缺少 [components/config_web/config_web.c](../components/config_web/config_web.c) 中文错误串 `110` 个非 ASCII 字符中的 **`41` 个**。在 `CONFIG_LV_USE_FONT_PLACEHOLDER=y` 下，LVGL 在 `lv_draw_sw_letter.c:108-123` 为缺字绘出 `1 px` 空心矩形框。
2. **变体选择符 `U+FE0F` 幽灵方框**：`香港 D04/D10 Tomorin Network©️ 高松灯中国优化®` 的 `©️` 含 `U+FE0F`；`lv_font.c:103-108` 仅静默跳过 `< 0x20`、`0xF8FF`、`0x200C`，未覆盖 `U+FE0F`，导致 `©` 后多出占位方框。
3. **上沿裁切半字形与中西文分裂**：`lv_draw_sw_letter.c:133` 用**主字体**计算基线偏移 `dsc->font->line_height - dsc->font->base_line`（`montserrat_14` 为 `16 - 3 = 13`，`montserrat_12` 为 `15 - 3 = 12`），而回退 `simsun_16_cjk` 字模普遍为 `box_h=16, ofs_y=-2`（需上沿 `14 px`），使 `gpos.y = pos_p->y - 1`（14 px 行）或 `pos_p->y - 2`（12 px 行），汉字顶部被削去 `1–2 px`（半字形），且无衬线 Montserrat 英文数字与细宋体汉字视觉分裂。

### 6.2 字体方案选择与预算对比

| 方案 | 字符覆盖与观感 | Flash / PSRAM 预算与权衡 | 结论 |
| --- | --- | --- | --- |
| **开源无衬线 `Noto Sans CJK SC` 统一子集（`ui_font_cjk_14` + `ui_font_cjk_12`，4-bpp）** | 单字体同时含 ASCII + 全部展示用汉字/标点 + 零宽 `U+FE0F`；无回退基线错位与双字体分裂；`17 px`/`16 px` 行高不触顶 | Flash **`47,236 B`**（两字号 `.rodata` 合计），关闭 `simsun_16_cjk`（`165,544 B`）反**净省 `118,308 B` Flash**；PSRAM **`0 B`**；XIP 直读、单次渲染 `29–63 µs` | **采用** |
| **GB2312 一级字库子集（3,755 字）** | 覆盖常用简中，但仍缺 `©`/`®`/`臺灣`/`Ⓜ`/`U+FE0F` 等特殊字符，需额外补表 | 4-bpp 双字号约需 `450–550 KiB` Flash，且约 93% 字形不被节点与错误串用到 | 未采用 |
| **全量 CJK 字体直载（`.otf` / 全字库）** | 覆盖 65,535 / 全中日韩字符 | 实测 `NotoSansCJKsc-Regular.otf` 单文件 **`16,437,364 B`（15.68 MiB）**，直接超出本板 **8 MiB PSRAM** 与 `11 MiB` app 分区上限；即使转为 4-bpp 全量双字号位图也需数 MiB 并需自定义运行时解码/PSRAM 加载 | 未采用 |

### 6.3 子集生成、Glyph 规模与实测数字

由 [tools/gen_cjk_font.py](../tools/gen_cjk_font.py) 从 `NotoSansCJKsc-Regular.otf`（Homebrew `font-noto-sans-cjk-sc` 2.004，SIL OFL 1.1）确定性采集并生成共享码位表 [components/ui/ui_font_cjk_table.h](../components/ui/ui_font_cjk_table.h) 与两套 4-bpp 位图字体 [components/ui/ui_font_cjk_14.c](../components/ui/ui_font_cjk_14.c)、[components/ui/ui_font_cjk_12.c](../components/ui/ui_font_cjk_12.c)：

- **Glyph 规模**：**`322` 字形** = Printable ASCII `0x20..0x7E`（`95` 字）+ 非 ASCII BMP 并集（`227` 字，范围 `0x00A9..0xFF0C`）：
  - 覆盖 [test/fixtures/sub_cnix_full.yaml](../test/fixtures/sub_cnix_full.yaml) 全部 `161` 条代理节点名 + `11` 条策略组名（含 `Ⓜ` `U+24C2`）；
  - 覆盖 [components/config_web/config_web.c](../components/config_web/config_web.c)、[components/ui/ui_flag.c](../components/ui/ui_flag.c)、[components/ui/ui.c](../components/ui/ui.c)、[main/main.c](../main/main.c) 全量 C 字符串与 `12` 国旗子别名；
  - 覆盖常用中文标点/符号 `（），。、：；！？【】…—·©®` 与零宽 `U+FE0F`（`box_w=0, box_h=0, adv_w=0`）。
- **Font 度量**：
  - `ui_font_cjk_14`：`line_height = 17, base_line = 4`（用于状态页 `st_node_name` `h=20` 与节点页 `nd_name` `h=114`），纯字模 `23,563 B`，`ui_font_cjk_14.c.obj` `.rodata = 26,693 B`、`.bss = 8 B`。
  - `ui_font_cjk_12`：`line_height = 16, base_line = 4`（用于 `st_ssid` `h=19` 与 `st_err` `h=19`），纯字模 `17,413 B`，`ui_font_cjk_12.c.obj` `.rodata = 20,543 B`、`.bss = 8 B`。
- **Flash / PSRAM / DRAM 实测对比**：
  - [sdkconfig.defaults](../sdkconfig.defaults) 设置 `CONFIG_LV_FONT_SIMSUN_16_CJK=n` 后，`lv_font_simsun_16_cjk.c.obj`（`165,544 B`）已从链接产物完全移除；
  - `build/esp32_vpn.bin`：`1,593,952 B`（`0x185260`，较 Round 1 `1,712,304 B` **缩小 `-118,352 B`**，较 PR #2 基线 `1,700,096 B` **净降 `-106,144 B`**，应用分区余 `86%`），SHA-256 为 `fdb10e2dcd7fae41406a4419f1f2c7c645f9662dd334d80937fda3694055e433`；
  - PSRAM：**`0 B`**（字体数据全驻 Flash `.rodata` XIP）；
  - `libui.a` `.bss`：`3,284 B`（较 Round 1 `3,324 B` **减少 `-40 B`**，移除 `ui.c` 内静态可变 `lv_font_t` 副本）。
- **实板渲染耗时（核 0 `lv_timer_handler()`）**：
  - 空闲稳态 `flag=SG`（`uptime=1m`）：`draw_us = 29–63 µs`（`flush=108` 零增长）；
  - 切节点整行含 SPI DMA 刷屏峰值：`27.8–41.5 ms`（`TW` `41,520 µs`、`KR` `27,902 µs`、`HK` `28,109 µs`、`SG` `27,781 µs`）。
- **重生成命令**：`python3 tools/gen_cjk_font.py`（依赖 Homebrew `font-noto-sans-cjk-sc` 与 Pillow）。

### 6.4 覆盖保证与实板验证（第二轮）

1. **主机单测（`./test/run.sh`）**：12 个套件共 **75 项全部通过**（0 失败、0 忽略）；[components/ui/ui_font_cov.c](../components/ui/ui_font_cov.c) 与 [test/ui/test.c](../test/ui/test.c) 新增 `font_covers_all_displayed_strings` 与 `font_glyph_count_and_boundaries`，直接共享固件编译期码位表 [ui_font_cjk_table.h](../components/ui/ui_font_cjk_table.h)，逐一断言 `sub_cnix_full.yaml` 全部 `161` 代理名 + `11` 策略组名、`config_web.c` / `ui_flag.c` / `ui.c` / `main.c` 全非 ASCII 字符串及全部页面英文标签均无缺字，并验证未纳入字符（如 `U+9FA5`）返回 `false`。
2. **实板烧录与代理验证**：经 `idf.py -p /dev/cu.usbmodem14301 app-flash` 保留 NVS 烧录新固件；`curl -s -x socks5h://192.168.88.1:1080 https://api.ipify.org` 返回 `23.249.27.79`；`/api/nodes?audit=1` 确认 `selected="新加坡 A01 电信优化"`、`egress="host"`、`usb=true`、`usb_ip="192.168.88.1"`、`up_mbps=0`、`down_mbps=0`、`nvs` 八项全 `true`。
3. **CDC 串口日志摘录（`/dev/cu.usbmodem1234561`，115200 bps）**：
   ```text
   I (36431) ui: LVGL 8.3.11 core=0 page=0 rtt=-2 sta=1 ip=10.0.0.167 usb=1 usb_ip=192.168.88.1 egress=host up=0.0 down=0.0 uptime=35s vpn=0 ready=1 flush=68 type=VLESS flag=TW draw_us=41520
   I (41431) ui: LVGL 8.3.11 core=0 page=0 rtt=-1 sta=1 ip=10.0.0.167 usb=1 usb_ip=192.168.88.1 egress=host up=0.0 down=0.0 uptime=40s vpn=0 ready=1 flush=77 type=AnyTLS flag=KR draw_us=27902
   I (46431) ui: LVGL 8.3.11 core=0 page=0 rtt=200 sta=1 ip=10.0.0.167 usb=1 usb_ip=192.168.88.1 egress=host up=0.0 down=0.0 uptime=45s vpn=0 ready=1 flush=86 type=VLESS flag=HK draw_us=28109
   I (51431) ui: LVGL 8.3.11 core=0 page=0 rtt=2532 sta=1 ip=10.0.0.167 usb=1 usb_ip=192.168.88.1 egress=host up=0.0 down=0.0 uptime=50s vpn=0 ready=1 flush=95 type=AnyTLS flag=SG draw_us=27781
   I (76431) ui: LVGL 8.3.11 core=0 page=0 rtt=2532 sta=1 ip=10.0.0.167 usb=1 usb_ip=192.168.88.1 egress=host up=0.0 down=0.0 uptime=1m vpn=1 ready=0 flush=108 type=AnyTLS flag=SG draw_us=29
   I (81431) ui: LVGL 8.3.11 core=0 page=0 rtt=2532 sta=1 ip=10.0.0.167 usb=1 usb_ip=192.168.88.1 egress=host up=0.0 down=0.0 uptime=1m vpn=1 ready=0 flush=108 type=AnyTLS flag=SG draw_us=63
   ```
   全程零 LVGL 缺字警告、零错误与零异常重启。屏上中文完整度与旗标共存观感留主人现场目视确认。


---

## 7. Item 128 · 按钮硬件化与固定单状态页

### 7.1 决策与职责边界

按照确认结论，板载按钮仅保留硬件功能，不再在固件中做键采样、翻页或确认交互：

- **`BOOT`（GPIO0）**：仅作硬件 strapping 引脚，复位或上电时按住进入 ROM 下载模式；固件运行期不初始化也不读取 GPIO0。
- **`RESET`**：仅作硬件复位按键。
- **LCD 固定单状态页（`PAGE_STATUS`）**：只保留状态页（`y < 291`），保留速率卡、节点行与 `24×16` RGB565 国旗标、出口行、USB VPN 网关地址、Wi-Fi 行、错误行、Noto Sans CJK SC `14px`/`12px` 字体，以及核 `0` UI / 核 `1` 代理分工。
- **板外节点与 Wi-Fi 入口不变**：节点列表、筛选与切换继续通过网页与 `/api/nodes` 完成。

### 7.2 删除清单（grep 级确认零残留）

- **删除文件**：[components/ui/ui_key.c](../components/ui/ui_key.c)、[test/ui/menu_sequence.c](../test/ui/menu_sequence.c)。
- **头文件清理（[components/ui/include/ui.h](../components/ui/include/ui.h)）**：移除 `PAGE_NODE`（`ui_page_t` 仅留 `PAGE_STATUS = 0`）、`ui_key_evt_t`（`KEY_NONE` / `KEY_SHORT` / `KEY_LONG`）、`ui_key_t`，以及 `ui_page_next()`、`ui_view_key()`、`ui_key_sample()` 原型。
- **渲染与任务清理（[components/ui/ui.c](../components/ui/ui.c)）**：移除 `driver/gpio.h`、`GPIO_NUM_0` 初始化与轮询、`UI_MENU_TEST` / `menu_test_pressed()`、`page_node`、`nd_*` 全部控件与渲染分支，以及状态页和节点页底栏分割线与页脚文本（`st_foot` `"BOOT  /  Node >"`、`nd_foot` `"BOOT  /  Status >"`）。
- **构建与测试清理**：移除 [components/ui/CMakeLists.txt](../components/ui/CMakeLists.txt) 中的 `ui_key.c`、`esp_driver_gpio` 依赖与 `UI_MENU_TEST` 条件分支；移除 [test/run.sh](../test/run.sh) 的 `ui_key.c`；移除 [test/ui/test.c](../test/ui/test.c) 中的 `cycle()`、`bounce_and_hold()`、`long_press_threshold_wraps()` 3 项键状态机测试及 `PAGE_NODE`/页脚字符串常量，保留 `format_*`、`flag_*` 与 `font_*` 共 8 项测试。
- **文档同步**：同步更新 [DESIGN-USB-GATEWAY-V1.md](DESIGN-USB-GATEWAY-V1.md)、[PLAN-USB-GATEWAY-V1.md](PLAN-USB-GATEWAY-V1.md) 与 [README.md](../README.md) 中原「BOOT 单键菜单 / 短按循环 / 长按确认」承诺为硬件功能说明。

### 7.3 主机测试与实板验证（Item 128）

1. **主机单元测试（`./test/run.sh`）**：12 个套件共 **72 项全部通过**（0 失败、0 忽略；`test/ui/test.c` 8 项全部通过）。
2. **固件构建与产物**：`idf.py build`（Commit `43ff5ce`）生成 `build/esp32_vpn.bin` **`1,592,448 B`**（`0x184c80`，较 item 127 第二轮 `1,593,952 B` 再减 **`-1,504 B`**，应用分区余 `86%`），SHA-256 为 `f65c622604a2d56dd6536ba7ce8ab362e273f95877e7363cc6e94c868cbda2ad`；`build/storage.bin` 未改动（SHA-256 仍为 `8612797ad2f1ae1885ed7cf46291cafcc6c4bdc89448331ff3b76f1eba2b6d15`）。
3. **保 NVS 烧录与接口/代理复测**：经 CDC 1200 波特触发进入 `/dev/cu.usbmodem14301` 执行 `app-flash`；重启后 `GET /` 返回 HTTP `200`，`curl -s -x socks5h://192.168.88.1:1080 https://api.ipify.org` 返回 `104.251.229.180`；`/api/nodes?audit=1` 确认 `proxy="online"`、`selected="日本 D18 低延迟优化"`（`active_type="VLESS"`、`active_ms=476`、`node_count=161`、`group_count=11`）、`egress="host"`、`usb=true`、`usb_ip="192.168.88.1"`、`sta=true`、`ssid="XX_Home_2.4G"`、`ip="10.0.0.167"`、`nvs` 八项全 `true`。
4. **CDC 串口日志摘录（`/dev/cu.usbmodem1234561`，115200 bps）**：
   ```text
   I (36501) ui: LVGL 8.3.11 core=0 page=0 rtt=476 sta=1 ip=10.0.0.167 usb=1 usb_ip=192.168.88.1 egress=host up=0.0 down=0.0 uptime=35s vpn=1 ready=0 flush=61 type=VLESS flag=JP draw_us=3069
   I (41501) ui: LVGL 8.3.11 core=0 page=0 rtt=476 sta=1 ip=10.0.0.167 usb=1 usb_ip=192.168.88.1 egress=host up=0.0 down=0.0 uptime=40s vpn=1 ready=0 flush=66 type=VLESS flag=JP draw_us=3026
   I (46501) ui: LVGL 8.3.11 core=0 page=0 rtt=476 sta=1 ip=10.0.0.167 usb=1 usb_ip=192.168.88.1 egress=host up=0.0 down=0.0 uptime=45s vpn=1 ready=0 flush=71 type=VLESS flag=JP draw_us=3036
   I (96501) ui: LVGL 8.3.11 core=0 page=0 rtt=476 sta=1 ip=10.0.0.167 usb=1 usb_ip=192.168.88.1 egress=host up=0.0 down=0.0 uptime=1m vpn=1 ready=0 flush=87 type=VLESS flag=JP draw_us=168
   I (101501) ui: LVGL 8.3.11 core=0 page=0 rtt=476 sta=1 ip=10.0.0.167 usb=1 usb_ip=192.168.88.1 egress=host up=0.0 down=0.0 uptime=1m vpn=1 ready=0 flush=87 type=VLESS flag=JP draw_us=171
   ```
   `core=0`、`page=0`、`flag=JP`、`usb_ip=192.168.88.1`、`egress=host`，进入 `uptime=1m` 稳态后 `flush=87` 零递增、`draw_us=168–171 µs`，全程无 GPIO/LVGL 异常或重启。
