# PLAN-AP-KEY-ROTATION

> For agentic workers: REQUIRED SUB-SKILL superpowers:test-driven-development

**Goal:** 热点 key 每次上电重新生成(覆盖写 NVS),并在网页 AP 卡显示当前 SSID 与 KEY(含一键复制)。

**Architecture:** 纯 config_web + www 改动。boot 路径在 `esp_wifi_start()` 后无条件 `esp_random()` 生成 8 位数字 key 并覆盖 NVS `ap_key`;删掉「NVS 有有效旧值就复用」的读分支。网页侧 `status_data` 已有 `ap_ssid`/`ap_key` 字段(@437-438),只加渲染与复制按钮。LCD `KEY xx` 行经 telemetry 自动反映,不改 ui.c。

**Tech Stack:** ESP-IDF v5.5.6 / C / Vanilla ES6+ / `test/run.sh <component>`。

**Spec:** 主人 2026-12-18 拍板「热点的 key 每次重新上电时都应该重新生成」+「轮换 + 网页显示」。

## File Structure

| 文件 | 改动 |
|---|---|
| `components/config_web/config_web.c` | boot 无条件生成 key + 覆盖 NVS;清理 @289-298 旧值读分支 |
| `components/config_web/www/index.html` | AP 卡加 SSID/KEY 行 + 复制按钮 DOM |
| `components/config_web/www/app.js` | `renderNetwork()` AP 卡渲染 + 复制绑定 |
| `test/config_web/test.c` | 轮换断言(见 Task 1) |

## Global Constraints

- 后端契约只新增不删改:`status_data` 字段已够用,本计划**零新增字段**。
- 纯原生前端;零新库;LCD/ui 组件不动。
- host 基线 122/122(13 套件)只增不减;`node --check www/app.js`。
- Wi-Fi 仅 2.4GHz;`idf.py flash` 无 OTA;烧录需 BOOT+RESET 进下载模式。

## Review Focus

1. `ap_key_set` 语义不回归:NVS 覆盖写失败 → false → 审计行 `ap_key` 显红「未存或不一致」。
2. 审计行 `ap_key`(@1053)在覆盖写后应恒为「一致」;若实现改成不写 NVS 则审计语义变化,需在 PR body 说明。
3. 复制按钮走既有剪贴板助手(http 非 secure context 的 `execCommand('copy')` 回退)。
4. 生成器沿用 `"%08u" + esp_random() % 100000000`;长度/字符集不变(`ap_key[16]`、LCD 15px 156px 宽)。

### Task 1: boot 无条件轮换 key

**Files:** `components/config_web/config_web.c`、`test/config_web/test.c`

- [ ] T1 红:host 断言 boot 初始化后 NVS `ap_key` == 内存 `ap_key`(审计一致),且 key 为 8 位数字;若 test 框架能模拟二次 init 则断言两次 key 不同,不能则写代码走查注记。
- [ ] T1 绿:@1614-1622 去掉 `if (!ap_key_set)` 包裹,改为无条件 `snprintf` + `nvs_set_str` + `nvs_commit` + `ap_key_set = (rc == ESP_OK)`;删 @291-298 的 NVS 读复用分支(保留 `ap_key_valid` 若他处仍用,否则一并删)。
- [ ] 回归:`test/run.sh config_web` + 全套计数不降。

**Proves:** 每次上电新 key;旧 key 作废;审计不回归。

### Task 2: 网页显示 SSID·KEY + 复制

**Files:** `components/config_web/www/index.html`、`components/config_web/www/app.js`

- [ ] index.html AP 卡(`#apCard`)加两行:`热点 SSID`(`#apSsid`)、`热点 KEY`(`#apKey`)+ 各一个复制按钮(`#apCopySsid`/`#apCopyKey`,复用现有 sprite `#i-copy`)。
- [ ] app.js `renderNetwork()`(@922 附近)填 `d.ap_ssid`/`d.ap_key`;AP 关闭时显示 `—`;复制绑定复用既有剪贴板助手 + toast。
- [ ] 回归:`node --check` + 浏览器 `elementFromPoint`/真实点击复制冒烟。

**Proves:** 换 key 后网页即见新密码;master 的「每次上电重新生成」有可视落点。

### Task 3: 真机复验

- [ ] `idf.py build` + 烧录(下载模式 `cu.usbmodem14301` → 烧完再按 RESET)。
- [ ] 连续两次上电(CDC/日志或 `/api/nodes` 的 `ap_key`)对比 key 变化;网页 AP 卡显示与 LCD `KEY xx` 一致。

### Backlog

- APSTA 智能共存;AP 参数调优;GEOIP 扩展;旧订阅①–⑤ + REJECT 独立出口;`docs/PLAN-USB-GATEWAY-V1.md` Task 8。
- ~~网页显示热点 SSID·KEY~~(本计划销账)。