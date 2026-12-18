# 订阅节点 · 全局 PROXY 开关 · 手填规则 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 订阅只解析 `proxies:`（节点列表）；路由 = 全局 PROXY 开关 + 手填 Clash 子集规则；LCD 剥 emoji + 旗标、Web 去策略组行。

**Architecture:** subparse 瘦身（node_list 只留 proxies、`name[96]`、wire 迁移含旧 blob 兼容）→ routing 扩成 Clash 子集（IP-CIDR/v6、DST-PORT、宽容输入、默认 DIRECT）→ 全局 PROXY 开关（NVS `gproxy` + `proxy_cfg_t` 指针 + `routing_eval` 旁路）→ UI（Web 开关 / LCD 剥 emoji + PROXY 指示）。单 PR、一名 worker、逐任务 TDD。

**Tech Stack:** ESP-IDF（ESP32-S3R8）/ C11 / cJSON / NVS / httpd / LVGL 8.3.11 / mbedtls（subparse 测试）。

**Spec:** `docs/DESIGN-SUB-RULES.md`

## Global Constraints

- 板子：微雪 ESP32-S3-LCD-1.47（S3R8，16MB flash + 8MB PSRAM）；`partitions.csv`：nodecache `0x100000`、storage littlefs `0x3E0000`。
- `node_list` 落 PSRAM（`heap_caps(..., MALLOC_CAP_SPIRAM)`）；新 blob 与 `rule_list_t`/`rules_text` 若内 RAM 紧同样落 PSRAM。
- 新订阅源：`https://sub.example.com/api/file/clash`（Sub-Store，60826 B utf-8，161 proxies / 19 组 / 8 rule-providers(.mrs) / 17 条 rules）→ fixture `test/fixtures/sub_substore.yaml`。
- **默认 DIRECT**：空规则列表 / 无 MATCH → 全直连（`routing_eval` 空守卫 → `ROUTE_DIRECT`；`final_action` 默认 `"DIRECT"`）。
- **全局开关默认 = 关**（贴合 item 1「默认走 Direct」）；NVS key `gproxy`（bool），boot 加载。
- 手填容量：`rule_list_t.rules[256]` + `rules_text[16385]`（floor 128 条 / 8KB；内 RAM 紧则移 PSRAM 堆，builder 裁量）。
- 测试：`test/run.sh <component>`；subparse 需 `MBEDTLS_PREFIX=$(brew --prefix mbedtls@3)`。
- 单 PR（一名 worker）；每任务一 commit；文档中文。

## Review Focus

- **旧 blob 升级兼容**：盘上 `nodes_v2`（`name[64]`+groups，PREFIX 4104）升级后 `node_list_unpack` 必须转成 `name[96]`+无组，免重下订阅。→ Task 1 Step 6。
- **粘贴 Clash 块宽容**：`- ` 前缀 / 引号字段 / `\U`+emoji / 动作大小写混杂 / 第四字段 `no-resolve` → `routing_parse` 全收。→ Task 2 Step 2。
- **IP 字面量目标**：SOCKS5 ATYP=IPv4/v6 → IP-CIDR/IP-CIDR6 命中；域名目标 + IP-CIDR 规则 → 不误命中不崩（国家解析留后续 PR）。→ Task 2 Step 2。
- **空规则 + 开关关** → 全 DIRECT（不是 PROXY）。→ Task 2 Step 2 / Task 3 Step 2。
- **运行期切开关** → `proxy_srv` 路由旁路即时生效（指针，镜像 `rules`），LCD/Web 同步反映。→ Task 3 Step 2。

---

### Task 1: subparse 节点列表 — proxies-only + name[96] + wire 迁移

**Files:**
- Modify: `components/subparse/include/subparse.h`
- Modify: `components/subparse/node_list.c`
- Modify: `components/subparse/subparse_clash.c`
- Modify: `components/config_web/config_web.c`（groups JSON @579-583）
- Modify: `components/config_web/www/app.js`（策略组行 @41-64）
- Modify: `components/proxy_srv/include/proxy_srv.h`（`proxy_state_t.node_name[64]→[96]`）
- Create: `test/fixtures/sub_substore.yaml`
- Test: `test/subparse/test.c`

**Interfaces:**
- Consumes: `copy_field`（`internal.h`，`sizeof(dst)` 驱动 → `name[96]` 自动生效，无需改）。
- Produces: `node_t.name[96]`；`node_list_t { int count; node_t *items; size_t capacity; }`（删 `group_count`/`groups`/`MAX_GROUPS`）；`node_list_pack`/`node_list_unpack`（magic 新格式 + 旧 blob 转换）。

- [x] **Step 1: 入库 fixture**

`cp /tmp/newsub.yaml test/fixtures/sub_substore.yaml`（没了就 `curl -o` 源 URL）。核：文件 60826 B、`grep -c '^  - name:\|^  - {name:'` 含 161 个 proxy。

- [x] **Step 2: 失败测试 — name[96] 找回 + 组不收集**

```c
/* test/subparse/test.c：用 sub_reader 流式喂 sub_substore.yaml，finish 后 */
TEST_NODE(emoji_names_all_kept) {
    assert(nodes.count == 161);            /* 旧 name[64] 丢 2 个 → 现在全找回 */
    assert(find_node("🇭🇰 港 D04/D10 Tomorin Network©️ 高松灯中国优化®") != NULL);
}
TEST_NODE(no_groups_collected) {           /* node_list_t 已无 groups：编译即证 */
    /* grep group_count|MAX_GROUPS test/subparse/test.c == 0 */
}
```
Run: `MBEDTLS_PREFIX=$(brew --prefix mbedtls@3) test/run.sh subparse` → FAIL（`count==159`，2 个 64B 名仍被丢）。

- [x] **Step 3: `subparse.h` — name[64]→96、删 groups**

`node_t` 的 `char name[64]` → `char name[96]`；删 `enum { MAX_GROUPS = 64 };`；`node_list_t` 只留 `count`/`items`/`capacity`（删 `int group_count;` 与 `char groups[MAX_GROUPS][64];`）。

- [x] **Step 4: `subparse_clash.c` — 不再收组**

删组收集（@53-55）与 `select` 判定（@120）；`proxy-groups:` 段整段跳过（与 `dns:`/`rule-providers:` 同等待遇——容忍不报错）。`commit_node` 不再写组。

- [x] **Step 5: `node_list.c` — magic wire + 旧 blob 转换**

`#define NODES_MAGIC 0x4E4F4445u /* "NODE"，任何 count 都不会等于它 */`
- `node_list_pack`：写 `[uint32 NODES_MAGIC][int count][node_t items…]`（不再 memcpy 结构前缀）。
- `node_list_unpack`：读首 `uint32`——
  - `== NODES_MAGIC` → 新格式：`count`@4、items@8，验 `(size-8)%sizeof(node_t)==0 && count==(size-8)/sizeof(node_t)`。
  - 否则 → 旧格式：首=int `count`、`group_count`@4、旧 items@**4104**、`sizeof_old = sizeof(node_t)-32`（name 曾为 64），验 `(size-4104)%sizeof_old==0 && count==(size-4104)/sizeof_old`；逐节点转换 `memset(n,0,sizeof *n); memcpy(n->name,o,64); memcpy((char*)n+96, o+64, sizeof(node_t)-96);`（name 后所有字段同尺寸同序，仅平移 32）。
- 删 `_Static_assert(PREFIX == 4104, ...)` 及 `PREFIX` 用法。

- [x] **Step 6: 转换失败测试**

test-local `OLD_NODE`（`name[64]` 版）helper 手工拼旧布局 blob（`count`/`group_count`/`groups[64][64]`/旧节点），`node_list_unpack` 后断言：`count` 保留、`name[96]` 可读、组丢弃。Run → PASS。

- [x] **Step 7: 去下游消费**

`config_web.c` @579-583 删 `cJSON_AddArrayToObject(obj,"groups")` + `group_count`；`www/app.js` @41-64 删 `row.type==='select'` 策略组行 + 「策略组仅供查看」文案；`proxy_srv.h` `proxy_state_t.node_name[64]→[96]`；全仓 `grep -rn "name\[64\]\|group_count\|MAX_GROUPS\|->groups"` 清零（`node_list.c` 旧格式转换里的 4104/64 除外）。

- [x] **Step 8: 全绿 + commit**

`test/run.sh subparse` + `test/run.sh config_web` + `test/run.sh proxy_srv` PASS。
```bash
git add -A && git commit -m "feat(subparse): node list proxies-only + name[96] + nodes wire 迁移(旧 blob 兼容)"
```

---

### Task 2: routing — 手填规则 Clash 子集

**Files:**
- Modify: `components/routing/include/routing.h`
- Modify: `components/routing/routing.c`
- Modify: `components/config_web/config_web.c`（`rules_text[4097]→[16385]` @52、`save_rules` 上限文案 @627）
- Modify: `components/proxy_srv/proxy_srv.c`（调用点 @146 加 port）
- Test: `test/routing/test.c`

**Interfaces:**
- Consumes: 无（独立于 Task 1；`\U`/引号 unescape 可在 routing.c 内建 static helper，或暴露 subparse `scalar()`，builder 裁量）。
- Produces: `routing_eval(const rule_list_t *rules, const char *hostname, uint16_t port)`（**加 port**）；`routing_parse` 收 IP-CIDR/IP-CIDR6/DST-PORT + 宽容输入；`rule_list_t.rules[256]`。`rule_t` 尺寸不变（`type[16]`/`value[64]`/`action[8]` 容得下 `DOMAIN_SUFFIX`/`IP-CIDR6`/`DIRECT`）。

- [x] **Step 1: `routing.h` — 容量 + eval 签名**

`rule_list_t` 的 `rule_t rules[32]` → `rules[256]`；`routing_eval` 加 `uint16_t port` 形参。

- [x] **Step 2: 失败测试 — 新类型 + 宽容 + eval**

```c
/* test/routing/test.c */
TEST_PARSE(ip_cidr)      { routing_parse("IP-CIDR,192.168.0.0/16,DIRECT\nMATCH,PROXY", &r);
                           assert(r.count==2 && !strcmp(r.rules[0].type,"IP-CIDR")); }
TEST_PARSE(ipv6_dstport) { routing_parse("IP-CIDR6,2001:db8::/32,PROXY\nDST-PORT,53,DIRECT", &r);
                           assert(r.count==2); }
TEST_PARSE(lenient)      { routing_parse("- \"Domain-Keyword\", bilibili, proxy  # 注释\nMATCH,PROXY", &r);
                           assert(r.count==1 && !strcmp(r.rules[0].action,"PROXY"));
                           /* 类型大小写/连字符归一、引号剥离、动作小写→PROXY、no-resolve 第四字段忽略 */ }
TEST_PARSE(capacity)     { /* 256 条不截断;第 257 条拒 */ }
TEST_EVAL(empty_direct)  { routing_parse("", &r);  assert(routing_eval(&r,"x.com",443)==ROUTE_DIRECT); }
TEST_EVAL(ip_hit)        { routing_parse("IP-CIDR,192.168.0.0/16,DIRECT\nMATCH,PROXY",&r);
                           assert(routing_eval(&r,"192.168.1.5",80)==ROUTE_DIRECT);
                           assert(routing_eval(&r,"8.8.8.8",80)==ROUTE_PROXY);   /* 域名/外网 IP→MATCH */ }
TEST_EVAL(port_hit)      { routing_parse("DST-PORT,443,DIRECT\nMATCH,PROXY",&r);
                           assert(routing_eval(&r,"a.com",443)==ROUTE_DIRECT); }
TEST_EVAL(first_match)   { /* 首条命中即停,后续不再看 */ }
```
Run: `test/run.sh routing` → FAIL（无 IP-CIDR/DST-PORT、eval 无 port、空→PROXY）。

- [x] **Step 3: `routing.c` — routing_parse 扩类型 + 宽容**

类型表加 `IP-CIDR`/`IP-CIDR6`/`DST-PORT`（与现有 `DOMAIN`/`DOMAIN_SUFFIX`/`DOMAIN_KEYWORD`/`MATCH` 并列）。宽容：行首 `- ` 剥离、字段引号剥离、`\U`+emoji unescape（static helper）、动作大小写不敏感（`action_for` 改 `strcasecmp`）、类型大小写 + 连字符/下划线归一（现有保留）、第四字段（`no-resolve` 等）忽略、`#` 注释（现有）。`final_action` 缺省 `"DIRECT"`（现 `"PROXY"`）。

- [x] **Step 4: `routing.c` — routing_eval 加 IP-CIDR/DST-PORT + 默认 DIRECT**

`routing_eval(rules, hostname, port)`：空列表守卫 → `ROUTE_DIRECT`；逐条——`DOMAIN*` 匹配 hostname（现有）、`IP-CIDR`/`IP-CIDR6` 仅当 hostname 是 IP 字面量时 `inet_pton` + CIDR 比较（域名目标跳过，不崩）、`DST-PORT` 匹配 port（逗号分隔多值）、`MATCH` → `action_for(final_action)`；首条命中即停；无命中 → `final_action`（默认 DIRECT）。

- [x] **Step 5: 下游 — rules_text 扩容 + 调用点**

`config_web.c` `static char rules_text[4097]` → `[16385]`；`save_rules` 文案「规则最多 4096 字节」→「16384 字节」；`rule_list_t rules`（及 rules_text）若 `.bss` 压力则移 PSRAM 堆。`proxy_srv.c` @146 → `routing_eval(config.rules, target.host, target.port)`。

- [x] **Step 6: 全绿 + commit**

`test/run.sh routing` + `test/run.sh config_web` + `test/run.sh proxy_srv` PASS。
```bash
git add -A && git commit -m "feat(routing): 手填规则 Clash 子集(IP-CIDR/v6+DST-PORT+宽容输入,默认 DIRECT)"
```

---

### Task 3: 全局 PROXY 开关

**Files:**
- Modify: `components/proxy_srv/include/proxy_srv.h`（`proxy_cfg_t` + `const bool *gproxy`；`proxy_state_t` + `bool gproxy`）
- Modify: `components/proxy_srv/proxy_srv.c`（@146 旁路；`proxy_state()` 填 gproxy）
- Modify: `components/config_web/config_web.c`（NVS `gproxy` + boot 加载 + `status_data` JSON + POST 端点）
- Test: `test/proxy_srv/test.c`（+ `test/config_web/test.c`）

**Interfaces:**
- Consumes: `routing_eval`（Task 2）、`rule_list_t`。
- Produces: `proxy_cfg_t.gproxy`（`const bool *`，指向 config_web 活 bool，镜像 `rules` 指针模式）；`proxy_state_t.gproxy`；NVS key `gproxy`（bool，store handle「vpn」）；`POST /api/gproxy`；`status_data` JSON 增 `gproxy`。

- [x] **Step 1: 失败测试 — 旁路 + 持久化 + 默认关**

```c
/* test/proxy_srv/test.c */
TEST_SWITCH(on_bypasses_rules) {   /* gproxy=true + 规则全 DIRECT */
    bool g=true; rule_list_t r={0}; routing_parse("", &r);
    /* 经 proxy 路径断言 action==ROUTE_PROXY(规则被旁路) */ }
TEST_SWITCH(off_uses_rules)   { bool g=false; /* 空规则 */ assert(...==ROUTE_DIRECT); }
TEST_SWITCH(default_off)      { /* NVS 无 gproxy → boot 后 *gproxy==false */ }
```
Run: `test/run.sh proxy_srv` → FAIL（无旁路）。

- [x] **Step 2: `proxy_srv.h` / `proxy_srv.c` — 旁路 + state**

`proxy_cfg_t` 加 `const bool *gproxy;`。`proxy_srv.c` @146：
```c
routing_action_t action = (config.gproxy && *config.gproxy)
    ? ROUTE_PROXY : routing_eval(config.rules, target.host, target.port);
```
`proxy_state()` 增 `.gproxy = config.gproxy ? *config.gproxy : false`。

- [x] **Step 3: `config_web.c` — NVS + API + boot**

`nvs_open("vpn",…,&store)`（@950）下加 key `gproxy`：boot `nvs_get_blob/bool` 读入 `static bool gproxy`（缺省 `false`）→ 组 `proxy_cfg_t` 时 `.gproxy = &gproxy`（指针，活引用）。`status_data`（@590 区）`cJSON_AddBoolToObject(obj,"gproxy",gproxy)`。`routes[]`（@899）加 `{.uri="/api/gproxy",.method=HTTP_POST,.handler=post}`；`post` 分支读写 `gproxy` + `nvs_set_blob` + `nvs_commit` + 通知 UI 重绘（若有）。

- [x] **Step 4: 全绿 + commit**

`test/run.sh proxy_srv` + `test/run.sh config_web` PASS。
```bash
git add -A && git commit -m "feat(proxy): 全局 PROXY 开关(NVS gproxy + 路由旁路 + /api/gproxy,默认关)"
```

---

### Task 4: UI — Web 开关 + LCD 剥 emoji + PROXY 指示

**Files:**
- Modify: `components/ui/ui_fmt.c`（+ 声明落 `ui_format_*` 所在头）
- Modify: `components/ui/ui.c`（节点名渲染 @224/237/279 区；状态页 PROXY 指示）
- Modify: `components/config_web/www/index.html` + `www/app.js`（开关 + 计数文案）
- Test: `test/ui/test.c`

**Interfaces:**
- Consumes: `proxy_state_t.gproxy`（Task 3）、node list（Task 1）、`ui_node_flag`（`ui_flag.c`，旗标位图，收原始名）。
- Produces: `void ui_format_node_name(const char *in, char *out, size_t size)`（剥 emoji，循 `ui_format_mbps` 等惯例）；Web 全局开关；LCD PROXY 指示。

- [x] **Step 1: 失败测试 — 剥 emoji**

```c
/* test/ui/test.c */
TEST_FMT(strip_emoji) {
    char out[96];
    ui_format_node_name("🇭🇰 港 D04/D10 Tomorin Network©️ 高松灯中国优化®", out, sizeof out);
    assert(strstr(out,"🇭🇰")==NULL);            /* 区域指示符剥 */
    assert(strstr(out,"港 D04")!=NULL);          /* CJK 留 */
    ui_format_node_name("🏴‍☠️ Pirate", out, sizeof out);  /* ZWJ+VS16 剥 */
    assert(strstr(out,"Pirate")!=NULL);
}
```
Run: `test/run.sh ui` → FAIL（函数未定义）。

- [x] **Step 2: `ui_fmt.c` — ui_format_node_name**

剥：区域指示符 U+1F1E6–1F1FF、ZWJ U+200D、VS16 U+FE0F、绘文字区；折空白可选；`snprintf`/拷入 `out`（≤ size）。循现有 `ui_format_*` 签名 + 在声明 `ui_format_mbps` 的同一头文件里加原型。

- [x] **Step 3: `ui.c` — 用剥函数 + PROXY 指示**

节点名渲染（@224/237/279）：`ui_format_node_name(s->node_name, buf, sizeof buf)` 后再 `node_row_set`；旗标仍 `ui_node_flag(s->node_name)`（收原始名，位图不受剥影响）。状态页加 PROXY 开/关指示，源 `proxy_state().gproxy`。

- [x] **Step 4: Web — 开关 + 计数文案**

`index.html`/`app.js`：加全局 PROXY 开关（绑定 `status_data.gproxy` + `POST /api/gproxy`，乐观更新）；计数行改「N 个节点。点击节点切换。」（去「策略组仅供查看」）。

- [x] **Step 5: 全绿 + commit**

`test/run.sh ui` + `test/run.sh config_web` PASS。
```bash
git add -A && git commit -m "feat(ui): Web 全局开关 + LCD 剥 emoji(ui_format_node_name) + PROXY 指示"
```

---

### Task 5: 集成验证 + 文档同步

**Files:**
- Modify: `README.md` / `docs/DESIGN-SUB-RULES.md`（落地态同步）
- Modify: `docs/PLAN-SUB-RULES.md`（勾 checkbox）
- Test: 全套 host + 实板 CDC

- [x] **Step 1: host 全套**

`for c in subparse routing config_web proxy_srv ui board; do test/run.sh $c; done`（subparse 带 `MBEDTLS_PREFIX`）——双 fixture（`sub_cnix*` + `sub_substore`）全绿。

- [x] **Step 2: 实板 CDC 核 0**

刷板 → CDC 日志核 0：开关**开**（全走隧道）/ **关**（走手填规则）各验一次路由；LCD 节点名剥 emoji + 旗标 + PROXY 指示正常；网页开关可用 + 节点列表无策略组行。

- [x] **Step 3: 文档同步 + commit**

`README.md`/`DESIGN-SUB-RULES.md` 同步落地态（开关、手填语法、GEOIP=后续 PR）；本计划勾满。
```bash
git add -A && git commit -m "docs(sub-rules): 落地同步 + PLAN 收口"
```

---

## Backlog（不进本计划）

旧 ①–⑤ 订阅规则解析（rules 段 / 归类 fixpoint / 映射 / 合并 / 热替换）· **CN-only GEOIP（后续 PR：`GEOIP,CN,DIRECT` + 路由时 DNS）** · 全国家库 · `.mrs`/RULE-SET 外抓 · PROCESS-NAME · REJECT 独立出口 · 完整 Clash 解释器。