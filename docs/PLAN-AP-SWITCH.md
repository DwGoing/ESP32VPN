# AP 模式优化实施计划(热点手动开关 + LCD 热点状态 + Wi-Fi 删除)

> **For agentic workers:** REQUIRED SUB-SKILL: superpowers:executing-plans 或 subagent-driven-development。你是 Orca 建造 worker,在当前工作区(`--worktree current`)实施。**每任务 TDD、一任务一 commit、单 PR**。方法:`test/run.sh <component>` 逐组件跑;偏离本计划时在 worker_done 报告里列明。

**Goal:** 配置热点手动开关(NVS 持久化、手动压过自动)+ LCD 底部永远显示热点 SSID + 八位随机密码(其他设备看屏即连)+ 配过的 Wi-Fi 网页可删除。

**Architecture:** config_web(NVS `ap_manual`/`ap_key` + `persist.h` 纯函数 + httpd `/api/ap`·`/api/wifi_del`)+ ui(LCD render y245/y266)+ main(plumbing 透传)+ www(apCard 开关 + `#saved` ✕)。零新库,只用 libc + IDF。触三个组件,回归面之外零改动。

**Tech Stack:** ESP-IDF(ESP32-S3R8)/ C11 / NVS / httpd / LVGL 8.3.11 / libc;host 测试 C(`test/run.sh`)。

**Spec:** `docs/DESIGN-AP-SWITCH.md`(commit `a22fe42`)。

## File Structure

| 文件 | 改动 | 任务 |
|---|---|---|
| `components/config_web/persist.h` | + `network_remove` 纯函数(镜像 `network_update`) | T1 |
| `test/config_web/test.c` | + `network_remove` 用例(镜像 network_update 测试风格 @55-70) | T1 |
| `components/config_web/config_web.c` | `ap_manual`/`ap_key` NVS+RAM 镜像、`stop_ap()`、`/api/ap`、`forget_wifi`+`/api/wifi_del`、boot 三态、`setup_notice` portal 规则、`config_status()` 填充、`status_data` += `ap_manual`、audit 条目 | T2,T3,T4 |
| `components/config_web/include/config_web.h` | `config_status_t` += `ap_ssid[32]`/`ap_key[16]` | T4 |
| `components/ui/include/ui.h` | `ui_status_t` += `ap_ssid[32]`/`ap_key[16]` | T4 |
| `components/ui/ui.c` | `render()` y245 ← ap_ssid(PAPER)、y266 ← `KEY <ap_key>`(MUTED) | T4 |
| `main/main.c` | `screen_status()` 透传 ap_ssid/ap_key | T4 |
| `components/config_web/www/index.html` | `#apCard`(镜像 `#gproxyCard`)+ `.del` ghost CSS | T5 |
| `components/config_web/www/app.js` | apCard 渲染/toggle、`#saved` 每行 ✕、audit keys 标签 | T5 |
| `README.md` | 功能同步(热点开关 / LCD 热点状态 / Wi-Fi 删除) | T6 |

## Global Constraints

1. 零新库:libc + IDF(NVS/httpd/LVGL/littlefs 均已有)。
2. `ap_manual` 三态:NVS 未设置 = 自动规则(`!networks.count` → `start_ap()`);有值 = 手动压过自动。
3. `ap_key` = **8 位十进制随机**(0-9),**首启生成一次后 NVS 持久化**,跨重启稳定;NVS 已有值时**不重生成**;`setup AP=%s key=%s` 日志输出持久化值。
4. LCD 底部 **α:永远显示**(不论 AP 开/关):y245 = 热点 SSID(PAPER,位置/样式不变)、y266 = `KEY <ap_key>`(MUTED);y227 状态行与 y286 错误行不动;标签 ASCII(`KEY`),零字体成本。
5. `network_remove` 纯函数(persist.h `static inline`,镜像 `network_update`);active 修正:删非 active → `active--`,删 active → `active=0`(第一个剩余);找不到 → 原样返回;`count==0` 靠 `networks_valid` 既有兜底。
6. `wifi_del` **永不强关 portal**;删 active **不强断/不重连**(连接留到 drop,active 修正指向第一个剩余)。
7. `!networks.count && !STA_UP && !portal` → `start_ap()`(boot 规则镜像;与既有 join 失败兜底 @1174 共存)。
8. ✕ 即删无确认;`t.running` 期间与现有按钮同禁用。
9. audit:`ap_manual:'配置热点(手动)'` + `ap_key:'热点密码'`,RAM 镜像 vs NVS `stored()` 比较(照 gproxy)。
10. UI 开关显示源 = 实时 `data.ap`(不是 `ap_manual`);apCard 镜像 gproxyCard(含乐观回滚 @227-253)。
11. 既有 host 107/107 保持绿;新用例进 `test/config_web`(基线 107 → 预计 ≥112)。
12. 单 PR、一任务一 commit。
13. `download_once`/subparse/routing/geoip/proxy_srv/ss_core/tunnel 不动(回归面 = config_web/ui/main/www/test)。
14. `ap_ssid[32]`/`ap_key[16]` 为建议尺寸;builder 可调但**两头文件同步**。
15. `ap_manual` 进 `/api/nodes`(bool,未设置=false);`/api/ap` 坏输入 → 422(镜像 gproxy handler)。

## Review Focus

1. `network_remove` 移位 + active 修正正确性(`saved[4]` 小数组;`networks_valid` 不变量 `active < count`,count==0 除外);删后 `network_update` 重占槽正确。
2. `stop_ap()` 顺序:`esp_netif_dhcps_stop(ap)` 先于 `esp_wifi_set_mode(WIFI_MODE_STA)`;`portal` atomic 与 `changes` 信号量竞态(镜像 select_item portal-off 分支 @967-969)。
3. `/api/ap` 坏输入 422(镜像 gproxy handler @920-938);`ap_key` 只在首启未设置时生成一次,toggle 不重生成。
4. `config_status()` ap_ssid/ap_key 填充源(`hotspot.ap.ssid` / ap_key RAM 镜像)+ 线程安全(builder 定;status 读与 NVS 写竞态)。
5. `wifi_del` 锁:changes 信号量(select_item)+ lock(forget_wifi NVS)——镜像 `reconnect_saved` @940;找不到 → "网络不存在" 422。
6. UI:✕ 用 `button(text, action, disabled, style)` 的 style 参数('del')+ ghost CSS;apCard 乐观回滚镜像 gproxy;app.js audit keys 标签与 config_web audit 条目同步。
7. LCD:`st_ssid`/`st_sta_ip` slot 改名复用 vs 新设(builder 裁量);`KEY %s` 宽 156px @ montserrat_12 放得下(≈84px)。

### Task 1:`network_remove` 纯函数 + host 测试

**Files:** `components/config_web/persist.h`、`test/config_web/test.c`

**Interfaces:**

```c
// persist.h(network_update 之后)
static inline networks_t network_remove(networks_t current, const char *ssid);
```

**Steps:**

- [ ] persist.h 加 `network_remove`:按 ssid 扫描(`while (i < current.count && strcmp(...))`)→ `i == count` 原样返回;否则 `saved[i+1..count-1]` 逐项前移、`count--`;active 修正:`i == active` → `active = 0`(count>0 时)/ `i < active` → `active--`;`count == 0` → `active = 0`(blob 读时 `networks_valid` 判无效 → 空列表,既有语义)。
- [ ] test/config_web/test.c 加用例(镜像 @55-70 风格):① 删非 active(active=2,删 idx0 → active=1、count-1、剩余顺序正确)② 删 active(→ active=0 第一个剩余)③ 删到空(count==0 → `networks_valid` false → load 语义空列表)④ 找不到(原样返回)⑤ 删后重占槽(`network_update` 复用释放槽、count 恢复、valid)。
- [ ] `./test/run.sh config_web` 全绿(既有 11 + 新 ≥5)。
- [ ] `git add -- components/config_web/persist.h test/config_web/test.c && git commit -m "feat(config_web) network_remove 纯函数 + host 测试"`

**Proves:** `test/config_web` 新用例(红→绿)。

### Task 2:`ap_manual`/`ap_key` NVS + boot 三态 + `/api/ap` + `stop_ap()`

**Files:** `components/config_web/config_web.c`

**Interfaces:**

```c
static esp_err_t stop_ap(void);          // dhcps_stop(ap) + WIFI_MODE_STA + portal=false
static const char *ap_set(bool on);      // /api/ap handler 体(镜像 gproxy toggle @920-938)
// NVS:ap_manual(bool)、ap_key(8 位十进制串)
// RAM 镜像:bool ap_manual, ap_manual_set;char ap_key[16], ap_key_set;
// 路由:{.uri="/api/ap", .method=HTTP_POST, .handler=post}(镜像 /api/gproxy @954)
```

**Steps:**

- [ ] `load_config()` 读 `ap_manual` + `ap_key` 进 RAM 镜像(各带 set 标志;镜像 gproxy/gproxy_persist 惯例)。
- [ ] 首启 `ap_key` 生成:`!ap_key_set` → 8 位十进制随机(`esp_random() % 100000000` → `%08u`)→ NVS 写 + commit + 镜像。NVS 已有值不重生成。
- [ ] boot 三态:`ap_manual_set ? (ap_manual ? start_ap() : 无 AP) : (!networks.count ? start_ap() : 现状)`(替换 @1233 单规则)。
- [ ] `stop_ap()`:`esp_netif_dhcps_stop(ap)` + `esp_wifi_set_mode(WIFI_MODE_STA)` + `atomic_store(&portal, false)`。
- [ ] `ap_set(bool on)`:on → `start_ap()`,off → `stop_ap()`;NVS `ap_manual` 写 + commit + 镜像 + 日志(镜像 gproxy);坏输入 422;`status_data` 响应。路由注册 `/api/ap`。
- [ ] `status_data`(@736 一带)+= `ap_manual`(bool,未设置=false);audit 条目 += `ap_manual`/`ap_key`(stored() 比较,@790-804 惯例)。
- [ ] `setup_notice`:加 `!networks.count && !(wifi_bits & STA_UP) && !portal` → `start_ap()`(与既有 join 失败兜底 @1174 共存;`changes` 信号量驱动)。
- [ ] 实板 CDC:toggle 开/关 → 重启 → 状态保持;`ap_key` 重启不变;手动关 + 无 Wi-Fi → 无 AP;手动开 + 有 Wi-Fi → AP 开;audit 两新行。
- [ ] `./test/run.sh config_web` 既有 11 绿。
- [ ] `git add -- components/config_web/config_web.c && git commit -m "feat(config_web) ap_manual/ap_key NVS + boot 三态 + /api/ap + stop_ap"`

**Proves:** 实板 CDC(glue 重;host 无新纯逻辑)+ 既有 test/config_web 绿。

### Task 3:`forget_wifi` + `/api/wifi_del` + count==0 portal

**Files:** `components/config_web/config_web.c`

**Interfaces:**

```c
static esp_err_t forget_wifi(const char *ssid);          // network_remove → NVS blob "wifi" → commit → 镜像(镜像 remember_wifi @345)
static const char *forget_wifi_named(const char *name);  // select_item apply:找不到 → "网络不存在"
// 路由:/api/wifi_del POST → select_item(name, forget_wifi_named, r)(镜像 /api/sta @1043)
```

**Steps:**

- [ ] `forget_wifi`:lock + `network_remove(networks, ssid)` + `nvs_set_blob(store, "wifi", &next, sizeof next)` + commit + `networks = next`(镜像 remember_wifi @345-348)。
- [ ] `forget_wifi_named`:扫 `networks.saved` 按 name → 找不到 `"网络不存在"`;找到 → `forget_wifi` → NULL。
- [ ] 路由 `/api/wifi_del` POST → `select_item`(找不到 422 + `status_data`;镜像 reconnect_saved 路径)。
- [ ] 连接效应验证:删非 active → 无影响;删 active → 连接仍在、active 指第一个剩余;删到空 + STA 断 → Task 2 的 setup_notice 规则开 portal;`wifi_del` 不强关 portal。
- [ ] 实板 CDC:✕ 删非 active / 删 active / 删到空 → portal;删到空后重启 → boot 自动 AP(count==0)。
- [ ] `./test/run.sh config_web` 绿。
- [ ] `git add -- components/config_web/config_web.c && git commit -m "feat(config_web) forget_wifi + /api/wifi_del + count==0 portal"`

**Proves:** 实板 CDC + Task 1 `network_remove` 用例。

### Task 4:LCD 底部热点状态(SSID + KEY)+ plumbing

**Files:** `components/config_web/include/config_web.h`、`components/config_web/config_web.c`、`components/ui/include/ui.h`、`components/ui/ui.c`、`main/main.c`

**Interfaces:**

```c
// config_web.h config_status_t += char ap_ssid[32]; char ap_key[16];
// ui.h ui_status_t           += char ap_ssid[32]; char ap_key[16];
// config_status():ap_ssid ← hotspot.ap.ssid;ap_key ← RAM 镜像(源 builder 定,线程安全自定)
// main.c screen_status():透传两字段
// ui.c render()(@255-257):y245 st_ssid ← s->ap_ssid(PAPER);y266 st_sta_ip ← snprintf "KEY %s"(MUTED)
```

**Steps:**

- [ ] 两头文件加 `ap_ssid[32]`/`ap_key[16]`(尺寸可调则同步)。
- [ ] `config_status()` 填充(hotspot 是 config_web.c static;ap_key 源 = RAM 镜像)。
- [ ] `main.c` `screen_status()`(@18)透传。
- [ ] `ui.c` `render()`:st_ssid 内容 ← `s->ap_ssid`(PAPER/位置/样式不变);st_sta_ip ← `KEY <ap_key>`(MUTED 不变);**永远显示**(α,不判 `s->ap`);y227 `st_wifi_v` / y286 `st_err` 不动。slot 改名复用 vs 新设 = builder 裁量。
- [ ] `./test/run.sh ui` 既有 10 绿(render 无纯逻辑改动则不需新用例;builder 若抽 `ui_format_*` helper 则加用例)。
- [ ] 实板目视:LCD 底部两行 = 热点 SSID + `KEY <8位>`;重启稳定(ap_key 持久化)。
- [ ] `git add -- components/config_web/include/config_web.h components/config_web/config_web.c components/ui/include/ui.h components/ui/ui.c main/main.c && git commit -m "feat(ui) LCD 底部热点状态(SSID + KEY)+ plumbing"`

**Proves:** `test/ui` 10 绿 + 实板目视。

### Task 5:Web UI(apCard 开关 + Wi-Fi ✕ + audit 标签)

**Files:** `components/config_web/www/index.html`、`components/config_web/www/app.js`

**Interfaces:**

```html
<!-- index.html:镜像 #gproxyCard(@77-79 CSS + .switch @69-76) -->
<article id="apCard"><h2>配置热点</h2>
  <label class="switch"><input type="checkbox" id="ap"><span></span></label>
  <p id="apState" role="status"></p>
  <p>关掉后同网段设备无法通过热点配置网关。</p></article>
<!-- .del:ghost ✕ CSS(极小,镜像 .switch 风格) -->
```

```js
// app.js:
$('ap').checked = !!data.ap;  $('ap').disabled = busy;        // 镜像 gproxy @133-135
$('ap').onchange = ...乐观回滚 → send('/api/ap', {on: next})  // 镜像 @227-253
// #saved 循环(@115-118):每 ssid 行 = 连接按钮 + button('✕', () => send('/api/wifi_del', {name: ssid}, '已删除保存的网络。'), disabled, 'del')
// audit keys(@119)+= ap_manual:'配置热点(手动)', ap_key:'热点密码'
```

**Steps:**

- [ ] index.html:`#apCard`(镜像 gproxyCard 结构)+ `.del` CSS。
- [ ] app.js:ap 渲染/disabled/onchange 乐观回滚 → `send('/api/ap',{on})`;`#apState` 文案(开/关描述镜像 gproxyState)。
- [ ] app.js `#saved` 循环:每行加 ✕(`button(..., 'del')`)→ `send('/api/wifi_del',{name:ssid})`;`t.running` 同禁用。
- [ ] app.js audit keys(@119)+ 两标签。
- [ ] 实板浏览器目视:开关 → LCD `AP ON/OFF` 跟随;✕ 删 → 列表即时更新;audit 两新行 ✓;乐观回滚(gproxy 同款)。
- [ ] `./test/run.sh config_web` 绿(www 改动不进 host 测试;storage.bin 重烘)。
- [ ] `git add -- components/config_web/www/index.html components/config_web/www/app.js && git commit -m "feat(config_web) Web 热点开关卡 + Wi-Fi ✕ 删除 + audit"`

**Proves:** 实板浏览器目视 + 既有测试绿。

### Task 6:集成验收 + 文档同步

**Files:** `README.md`、(可选)`docs/DESIGN-AP-SWITCH.md` 验收注记

**Steps:**

- [ ] host 全套 `./test/run.sh` 全绿(基线 107 + T1 新 ≥5 → **≥112**),逐套件 grep `Tests [0-9]+ Failures` 计数。
- [ ] `idf.py build` → bin 尺寸记录(vs 1,670,224 B 基线)。
- [ ] 实板 CDC 全验收:① 首启(无 Wi-Fi)→ AP + LCD SSID/KEY;② 配 Wi-Fi → portal 收;③ 手动开/关 + 重启保持;④ `ap_key` 重启稳定;⑤ ✕ 删(非 active / active / 删到空 → portal);⑥ 删到空重启 → boot 自动 AP;⑦ audit `ap_manual`/`ap_key` 行;⑧ 零 panic / 核 0。
- [ ] README 同步:配置热点手动开关 / LCD 热点状态 / Wi-Fi 删除。
- [ ] `board.py` audit rc 0。
- [ ] `git add -- README.md && git commit -m "docs(ap-switch) 集成验收 + README 同步"`
- [ ] PR body:每任务红→绿 + 测试计数 + 实板 CDC 结果 + 偏离之处。

**Proves:** 全套 host + 实板 CDC + 单 PR。

## 细化任务(PR #6 追加 · 2026-12-18 主人反馈)

> 主人目视 PR #6 后追加三项(= DESIGN-AP-SWITCH 细化 items 17-19)。**加 commit 到 `feat/ap-switch` 更新 PR #6**;同 TDD / 一任务一 commit / 单 PR 纪律。host 基线 **112 → 预计 ≥116**。测试拆分(host 纯逻辑可测什么 vs 实板 CDC 验证项)由 builder 裁量——`connected_ssid`/`sta_disc`/`setup_notice` 守卫含 IDF 依赖,host 测不了的部分走实板 CDC。

### Task 7:LCD y227 双状态行(AP | STA)

**Files:** `components/ui/ui.c`、`test/ui/test.c`

**Interfaces:** 去 `st_wifi_k`("WI-FI" 标签);`st_wifi_v` 扩到 `make_label(page_status, 8, 227, 156, 15, &lv_font_montserrat_12, …)`;render y227 = `AP <ON/OFF> | STA <UP/OFF>`。

**Steps:**

- [ ] test/ui:加断言——`AP %s | STA %s` 文本随 `s->ap`/`s->sta_up` 四组合正确(红→绿;若 render 不可 host 测,抽纯格式化 helper 或实板 CDC)。
- [ ] ui.c:删 `st_wifi_k`(创建 @205 + `slot_set(&st_wifi_k, MUTED, "WI-FI")` @213);`st_wifi_v` 改 x=8 w=156(@207)。
- [ ] ui.c render @255-256:`snprintf` 组合文本 `AP <ON/OFF> | STA <UP/OFF>`(AP=ON/OFF、STA=UP/OFF,沿用现有 ap/sta_up 语义);颜色尽量保留语义(AP ON amber / STA UP mint / OFF 区分)——单标签优先色 or 双标签各着色,**builder 裁量**,须放得下一行 8..164(≈90-105px)。
- [ ] 身份卡(`st_ap_ssid` y245 PAPER / `st_ap_key` y266 MUTED)+ `st_err` y286 **不动**。
- [ ] `./test/run.sh ui` 绿;实板目视 `AP ON | STA OFF` 等组合 + 不溢出 + 身份卡仍在。
- [ ] `git add -- components/ui/ui.c test/ui/test.c && git commit -m "feat(ui) LCD y227 dual status line AP|STA"`

**Proves:** test/ui 绿 + 实板目视双状态行。

### Task 8:断开按钮(保持断开)

**Files:** `components/config_web/config_web.c`、`www/index.html`、`www/app.js`、`test/config_web/test.c`

**Interfaces:** `static bool sta_manual_off`(session,不进 NVS);`sta_disc()` = `esp_wifi_disconnect()` + `xEventGroupClearBits(wifi_bits, STA_UP)` + `sta_manual_off=true`;`POST /api/sta_disc`;`setup_notice` 守卫;`join_wifi` 成功清标志。

**Steps:**

- [ ] config_web.c:`sta_disc()`(锁/changes 镜像 `select_item`)+ 路由 `/api/sta_disc` POST → `status_data`(坏输入 422 镜像 gproxy/sta)。
- [ ] config_web.c `join_wifi()` 成功路径:`sta_manual_off=false`(手动连接清标志)。
- [ ] config_web.c `setup_notice()` @1307 **count>0 分支**:`join_wifi` 前加 `if (!sta_manual_off)` 守卫(断开后不自动重连);**count==0 的 AP 启动分支不受影响**。
- [ ] test/config_web:断言语义(能 host 测的部分;`sta_disc` 清 STA_UP/置标志、守卫跳过重连——IDF 依赖部分走实板 CDC)。
- [ ] www:index.html 断开按钮(Wi-Fi 卡/徽章附近,镜像 ghost `.del` 或 `.switch` 风格)+ app.js `send('/api/sta_disc')`(busy 同禁用;文案「断开 Wi-Fi」;`data.sta` 已断时禁用与否 builder 裁量)。
- [ ] `./test/run.sh config_web` 绿;实板浏览器目视:断开 → 徽章/LCD STA OFF、**500ms+ 不重连**、手动点「连接」恢复 auto。
- [ ] `git add -- components/config_web/config_web.c components/config_web/www/index.html components/config_web/www/app.js test/config_web/test.c && git commit -m "feat(config_web) Wi-Fi disconnect button (stay off)"`

**Proves:** test/config_web 绿 + 实板目视断开保持。

### Task 9:删除刷新(connected_ssid)

**Files:** `components/config_web/config_web.c`、`test/config_web/test.c`

**Steps:**

- [ ] test/config_web:加用例——删已连 Wi-Fi 后 `config_status().ssid` 回落 `saved[active]` 或空(红;`connected_ssid` 不可 host 测则抽纯 helper 或实板 CDC)。
- [ ] config_web.c `forget_wifi()` @390:删项 `==connected_ssid` 时清空 `connected_ssid`(`connected_ssid[0]='\0'`);删非已连项不动。
- [ ] `./test/run.sh config_web` 绿;实板目视:删当前 Wi-Fi → 「局域网 Wi-Fi」回落下一个已存/未连接、✓/徽章刷新、STA 不强断。
- [ ] `git add -- components/config_web/config_web.c test/config_web/test.c && git commit -m "fix(config_web) refresh connected_ssid on Wi-Fi removal"`

**Proves:** test/config_web 绿 + 实板目视删除刷新。

## Backlog

- APSTA 智能共存 + 定期 STA 重试(痛点③)
- AP 参数:max_connection / 信道(痛点④)
- 网页显示热点 SSID/KEY(痛点①——LCD 已覆盖,网页为补充)