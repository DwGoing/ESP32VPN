# DESIGN: 配置热点手动开关(AP Switch)

> 短设计 · 2026-12-18 · 主人拍板:**B 持久化** + **α LCD 永远显示热点信息** + **配过的 Wi-Fi 可删除** · 小改动(触 config_web/ui/main 三组件),免 builder check

## Intent 与 Why

配过 Wi-Fi 后配置热点自动消失:关热点的唯一路径是 `/api/sta` 重连成功(`config_web.c:967-969`),状态页「配置热点」行只读(`app.js:126`)。想重新配网只能靠 USB 或等 Wi-Fi 失败。本设计给网页加一个手动开关:随时开/关热点,状态进 NVS 跨重启稳定,**手动压过自动规则**。

**LCD 底部(主人追加)**:现在最下面只显示板子已连的 STA Wi-Fi(「已连接热点」行);换成**板子自己的热点状态——热点 SSID + 八位随机密码**,其他设备看屏即连,首配不再依赖串口日志。

**配过的 Wi-Fi 可删除(主人追加)**:「局域网 Wi-Fi」卡现在只有增/改(连接并保存 → `network_update`)和切换(`/api/sta`),**没有删除入口**——旧网络/错网络占槽(最多 4 个);每行加 ✕ 删除。

## Goals / Non-goals

- **Goals**:网页开关卡;`POST /api/ap`;`stop_ap()`;NVS `ap_manual`;boot 优先规则;audit 与状态 API 可见;**LCD 底部热点状态 = SSID + 八位随机密码(α:永远显示)**;密码 NVS `ap_key` 持久化;**配过的 Wi-Fi 可删除(✕ → `POST /api/wifi_del` + `network_remove` 纯函数)**。
- **Non-goals(积压)**:AP 参数调优(max_connection / WPA2 / 信道);APSTA 智能共存 + 定期 STA 重试(痛点③);portal DNS 行为;网页显示热点 SSID/KEY。

## Constraints

- ESP-IDF ESP32-S3R8,只用 libc + IDF,零新库。
- 镜像既有模式:gproxy 开关卡(`index.html:143` `.switch` + `app.js:227-253` 乐观回滚)、`/api/gproxy` handler、portal-off 路径(`config_web.c:967-969`)、audit `stored()` 模式(`config_web.c:790-804`)。
- `changes` 信号量 → 手动关后 `setup_notice` 自动接管 STA 重试(`config_web.c:1170-1180`)。
- LCD 数据流:`config_status()`(config_web.c,`hotspot` 在此)→ `screen_status()`(`main.c:18`)→ `ui_status_t` → `render()`(`ui.c:255-257`);加热点信息 = 两个结构体加字段 + 两处填充。
- LCD 标签现在全 ASCII(`WI-FI`/`USB VPN GW`/`DN Mbps`);CJK 子集(227 字形)**无** 热/点/密/码;热点 SSID 与密码纯 ASCII,标签走 ASCII → 零字体成本。
- Wi-Fi 已存列表 = `persist.h` `networks_t { saved[4]; count; active }`,NVS blob `"wifi"` 单 blob;纯函数惯例 `network_update(current, ssid, password)`(persist.h:31,host 可测);**最多 4 个**。
- 已存 UI = `#saved`(index.html)+ app.js:115-118 循环生成 `✓/连接 <ssid>` 按钮 → `POST /api/sta {name}` → `reconnect_saved`(config_web.c:940,找不到 → "网络不存在")→ `select_item`(changes 信号量 + 422 + status_data)。
- host 测试 `test/config_web/test.c` + `test/ui/test.c` 按既有惯例;单 PR、一任务一 commit。

## Approaches(主人已选)

| 方案 | 说明 | 取舍 |
|---|---|---|
| A 纯运行时 | 开关只影响本次运行,重启回到 `!networks.count` 自动规则 | diff 最小;手动状态不跨重启 |
| **B NVS 持久化(已选)** | `ap_manual` 进 NVS,重启稳定,手动压过自动 | +1 NVS key +1 audit 行;与项目「一切进 NVS + audit」哲学一致 |

## 行为规格

1. **`POST /api/ap` `{on:bool}`**:on → `start_ap()`;off → `stop_ap()`;写 NVS `ap_manual`;响应同 `/api/gproxy`(status_data,坏输入 422)。
2. **`stop_ap()`**(新):`esp_netif_dhcps_stop(ap)` + `esp_wifi_set_mode(WIFI_MODE_STA)` + `portal=false`(镜像 `:967-969`)。
3. **boot 规则(三态)**:NVS 有 `ap_manual` → 从它(true=开热点 / false=关热点);**没有 → 现有规则 `!networks.count`**。未设置=自动。
4. **`/api/sta` 成功自动收热点**:只收**自动**热点——`ap_manual==true` 时 portal 不收(APSTA 共存,手动优先)。
5. **自动兜底不受手动影响**:`join_wifi` 超时 / `setup_notice` 重连失败 → 照旧 `start_ap()`(热点是 USB 之外最后入口)。`ap_manual=false` 且无已存 Wi-Fi → 不重试不重开,纯 USB 网关。
6. **网页**:`#apCard` 镜像 `#gproxyCard`;开关显示源 = 实时 `data.ap`;toggle → `/api/ap` + 乐观回滚;busy 时 disabled。文案:「关掉后同网段设备无法通过热点配置网关」。
7. **API / audit**:`/api/nodes` 加 `ap_manual`(bool,未设置=false);audit keys 加 `ap_manual:'配置热点(手动)'` 与 `ap_key:'热点密码'`,值 = RAM 镜像 vs NVS `stored()` 比较(照 gproxy)。
8. **RAM 镜像**:`load_config()` 读 `ap_manual`/`ap_key` 进 RAM(各带 set 标志);toggle 时写 NVS + 更新镜像。
9. **LCD 底部(α:永远显示,主人拍板)**:y245 = 热点 SSID(PAPER,原 STA SSID 行位置/样式不变,内容换成 `hotspot.ap.ssid`);y266 = `KEY <八位密码>`(MUTED,原 STA IP 行)。**不论 AP 开/关都显示热点身份卡**;y227 状态行(`AP ON/STA UP/OFF`)与 y286 错误行不动。
10. **密码**:八位十进制随机(0-9,手机数字键盘最好输;原 16 位 hex);**首启生成一次后存 NVS `ap_key` 持久化**,跨重启稳定——已连设备不因重启断连,LCD 显示的永远是有效密码。
11. **Plumbing**:`config_status_t`(config_web.h)+ `ui_status_t`(ui.h)各加 `char ap_ssid[32]`、`char ap_key[16]`;`config_status()` 从 `hotspot` 填;`screen_status()`(main.c)透传。
12. **`network_remove` 纯函数**(persist.h,镜像 `network_update`):按 ssid 找 → 删除 + 后项前移 → `count--`;**active 修正**:删非 active → `active--`,删 active → `active=0`(第一个剩余);找不到 → 原样返回;`count==0` → 既有 `networks_valid` 语义兜底(读时 blob 无效 → 空列表)。
13. **`forget_wifi(ssid)`**(镜像 `remember_wifi` @345):`network_remove` → NVS blob `"wifi"` → commit → RAM 镜像(同 `lock`)。
14. **`POST /api/wifi_del {name}`** → `select_item(name, …)`:找不到 → `"网络不存在"` 422(镜像 `reconnect_saved`);找到 → 删除 + `status_data` 响应。
15. **连接效应**:删非 active → 无影响;删 active → **不强断/不重连**(连接仍在,active 修正指向第一个剩余,日后自动重连用它);**`count==0 && STA 断` → 开 portal**(boot 规则 `!networks.count` 同款,`config_web.c:1233`)。`wifi_del` 永不强关 portal(手动 AP 不受影响)。
16. **UI**:`#saved` 每行加 ✕ 删除按钮(app.js:115-118 循环)→ `send('/api/wifi_del',{name:ssid})`(同 `/api/sta` send 模式,无回滚);`t.running` 期间 ✕ 同样禁用(镜像);CSS 极小(ghost ✕)。删除释放槽位(最多 4)。

## 细化(2026-12-18 主人反馈 · PR #6 上追加 commit)

主人目视 PR #6 后追加三项(全部加 commit 到 `feat/ap-switch` 更新 PR #6,不另起 PR):

17. **LCD y227 双状态行(替换 item 9 的「y227 不动」)**:y227 改「`AP <ON/OFF> | STA <ON/OFF>`」**同行**显示热点状态与连接状态(主人例:`AP ON | STA OFF`)。去掉 `st_wifi_k`("WI-FI" 标签,84px)、`st_wifi_v` 从 x=92 扩到 x=8 占满 8..164(156px;`AP ON | STA OFF` ≈90-105px 放得下)。颜色拆两段:AP 段 ON=AMBER/OFF=MUTED,STA 段 UP=MINT/OFF=AMBER(沿用现有 ap/sta_up 语义)。**身份卡(y245 AP SSID PAPER / y266 KEY MUTED,item 9 α)保留不动**;y286 错误行不动。
18. **web「断开 Wi-Fi」按钮(保持断开,主人拍板)**:网关网页加断开按钮 → 新端点 `POST /api/sta_disc`(镜像 `reconnect_saved`/`select_item` 模式):`esp_wifi_disconnect()` + `xEventGroupClearBits(wifi_bits, STA_UP)` + 置 `sta_manual_off=true`(session 标志,**不进 NVS**)。**`setup_notice`(config_web.c:1307)加守卫**:`sta_manual_off` 时跳过 STA 自动重连(count>0 分支;否则 500ms 内被 `join_wifi(saved[active])` 撤销)。**手动连接**(`join_wifi` 成功 / `reconnect_saved`)清 `sta_manual_off=false`。`count==0` 的 AP 启动分支不受 `sta_manual_off` 影响。徽章/「局域网 Wi-Fi」/LCD STA 段随之刷新(STA OFF / 未连接)。重启 → `sta_manual_off` 复位(auto 重连)。
19. **删除刷新(修原 bug)**:删当前已连 Wi-Fi 后「局域网 Wi-Fi」/✓/徽章不刷新——根因 `connected_ssid`(config_web.c:52)只在 join 成功写、`forget_wifi` 从不清,`config_status()`(:425)优先它 → `status.ssid` 钉死已删 SSID。修:`forget_wifi` 删 `==connected_ssid` 的项时**清空 `connected_ssid`** → `config_status()` 回落 `saved[active].ssid`(下一个已存)/`""`(未连接)。删非已连项不动 `connected_ssid`。列表/✓/徽章经既有 send→read→render 刷新;STA 物理连接不强断(item 15)。

## 已拍板(主人)

- 方案 B:持久化(NVS `ap_manual`,手动压过自动)。
- LCD 底部 = **α:永远显示热点身份信息**(SSID + KEY,不论 AP 开/关)。
- 底部内容 = **热点 SSID + 八位随机密码**,其他设备通过这个信息连接。
- **配过的 Wi-Fi 要可以删除**:网页「局域网 Wi-Fi」卡已存列表每行加 ✕ → `POST /api/wifi_del`。
- **(细化)LCD y227 双状态行 `AP <ON/OFF> | STA <ON/OFF>`**(替换单值 + WI-FI 标签;身份卡 SSID/KEY 保留)。
- **(细化)web「断开 Wi-Fi」按钮 = 保持断开**(STA OFF、不自动重连,直到手动点「连接」;`sta_manual_off` session 标志)。

## 我的裁量(可纠正)

1. 三态 NVS 语义:未设置=自动规则,有值=手动优先。
2. 自动兜底(join 失败 → 重开热点)不受手动状态影响。
3. UI 镜像 gproxy 卡;开关显示源 = 实时 `data.ap`,不是 `ap_manual`。
4. audit 与状态 API 都加 `ap_manual`。
5. 八位随机密码 = **8 位十进制数字(0-9)**,原 16 位 hex;WPA2 最短 8 字符正好满足。
6. 密码 **NVS `ap_key` 持久化**(首启生成一次)——「其他设备通过这个信息连接」要求跨重启稳定。
7. KEY 标签走 **ASCII**(LCD 标签全 ASCII 惯例;SSID/密码纯 ASCII;热/点/密/码不在 CJK 子集,加 4 字形可行但没必要)。
8. y245 SSID 行保持 PAPER 色/位置/样式(内容替换);y266 = `KEY <密码>` MUTED。
9. `ap_key` 同入 audit(`stored()` 比较,照 ap_manual)。
10. 删 active → **`active=0`(第一个剩余)**,不是移位后的邻项——自动重连目标 = 第一个,最简最合理。
11. 删 active → **不强断**——删除是列表管理,物理连接留到 drop 或手动切换;动作少、无意外重连。
12. `count==0 && STA 断 → 开 portal`——boot 规则镜像;portal 是无已存 Wi-Fi 时的命脉。
13. ✕ **即删无确认**——与现有按钮行为一致(无确认对话框)。

## 留给 builder

- 测试拆分(host 纯逻辑可测什么 vs 实板 CDC 验证项,含 LCD 目视);`stop_ap` 与 handler 的代码组织;`select_item` portal-off 分支(`:967-969`)是复用还是独立;RAM 镜像的初始化细节;`st_ssid`/`st_sta_ip` slot 是改名复用还是新设;`ap_ssid`/`ap_key` 字段尺寸(`[32]`/`[16]` 为建议值);`network_remove` 移位/active 修正的确切实现;✕ 按钮 markup 与 CSS;`count==0` portal 规则落点(setup_notice vs wifi_del handler);`network_remove` host 测试用例(删非 active / 删 active / 删到空 / 找不到 / 删后重占槽)。

## Backlog

- APSTA 智能共存 + 定期 STA 重试(痛点③)
- AP 参数:max_connection / 信道(痛点④)
- 网页显示热点 SSID/KEY(痛点①——LCD 已覆盖,网页为补充)