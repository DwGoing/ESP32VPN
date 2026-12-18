# ESP32 VPN · 订阅节点 · 全局 PROXY 开关 · 手填规则(设计)

> 2026-12-17 Orca 会话两问 + builder check 13 问拍板:订阅规则作基底、手填规则作覆盖层;映射 = 代理分组→PROXY、其他→DIRECT。
> 2026-12-18 主人三条修订(默认 DIRECT / 节点列表只留 proxies / 乱码修复)。
> 2026-12-18 主人**范围转向**:订阅只出 proxies、不解析规则;路由 = 全局 PROXY 开关 + 手填规则(Clash 子集)。旧 ①–⑤(订阅规则解析/映射/归类/合并/存储)→ 积压。编号保留史实,①–⑤ 降积压、⑥⑦⑧⑨ 为当前范围。
> 样本证据:`test/fixtures/sub_cnix_full.yaml`(旧,1030 规则)+ `https://sub.example.com/api/file/clash`(新,161 节点,待入库 `test/fixtures/sub_substore.yaml`)。

## Intent and why

- 订阅 = 节点来源(机场节点);路由大脑 = **手填规则 + 全局 PROXY 开关**。
- 为什么转向:新订阅规则全是 RULE-SET(.mrs,要外抓展开)→ 解析收益 ≈ 0;cnix 941 条显式规则虽富,但养一套规则解析器 + 归类 fixpoint 复杂。简化:**订阅只出节点**,路由收敛到手填规则 + 一个开关。
- 现状:已落地(`feat/sub-rules`,2026-12-18)。CN-only GEOIP 留后续 PR。

## Goals

- subparse 只出 **proxies**(node_list 无 groups、无归类);`name[64]→96`。
- LCD 节点名**剥 emoji**(旗标 = 位图),Web 保留 emoji。
- **全局 PROXY 开关**:关 = 手填规则;开 = 所有流量走 PROXY(规则旁路);NVS 持久化 + 网页开关 + LCD 指示。
- **手填规则 ≈ Clash 子集**:更多类型(IP-CIDR/v6、DST-PORT)+ 更宽容输入(引号/转义/大小写不敏感/no-resolve/`- ` 前缀)。
- 默认 DIRECT:开关关 + 无规则/无 MATCH → 全直连。

## Non-goals / 积压

- **订阅规则解析**(rules 段 + 分组成员归类 fixpoint + PROXY/DIRECT 映射 + 合并/截断/热替换)= 旧 ①–⑤ → 积压。
- **CN-only GEOIP → 后续 PR**(主人拍板 2026-12-18):`GEOIP,CN,DIRECT`;CN 子集(Loyalsoldier `geoip-only-cn-private.dat` 281KB / MetaCubeX `cn.mrs` 24KB,github 免 key、周期更新)+ 路由时 DNS 解析(hostname→IP,PROXY-bound host 也多一次网关侧查询)+ eval 扩展。
- 仍积压:全国家库(geoip.dat 16.7MB / MaxMind mmdb 要 key)、.mrs / RULE-SET 外抓展开、PROCESS-NAME、REJECT 独立出口。
- 完整 Clash 解释器。

## Constraints

- 内存:node_list 已 `heap_caps(..., MALLOC_CAP_SPIRAM)`;`name[64]→96` ≈ +5KB PSRAM。
- 手填规则容量:现状 32 条 / 4096B → **需扩**(builder 裁量,如 128–256 条 / 动态 PSRAM)——粘贴 Clash 块要余量。
- `routing_eval` 收 hostname(`proxy_srv.c:146` `target.host`);`target.port` 现成(`:149`,DST-PORT 可接);`target.host` 可为 IP 字面量(SOCKS5 ATYP=IPv4/v6)→ IP-CIDR 有意义;PROCESS-NAME 无进程;GEOIP 要国家库。
- 流式:`sub_reader` 2048B 行缓冲、订阅上限 1MB、timeout 8s、UA `clash.meta`、HTTPS 需 SNTP。
- 新订阅:161 节点(emoji 名)、19 组(14 组 include-all)——组不再收集。
- 两个 NVS 句柄:`rules_v2`(store/nvs)、`nodes_v2`(nodecache);开关持久化也落 store/nvs(builder 裁量)。

## Approaches(当前范围)

### ⑥ 节点列表只留 proxies —— 主人拍板(2026-12-18)

- `node_list_t` 删 `groups`/`group_count`/`MAX_GROUPS`;`commit_node` 不再收组(现状只收 select、url-test 全漏——现已无意义)。
- `/api/nodes` 去 `groups`+`group_count`;`www/app.js` 去 `row.type==='select'` 分支 +「策略组仅供查看」,计数行改「N 个节点。点击节点切换。」
- `nodes_v2` wire 格式变(`PREFIX` 4104 → 变小):builder 倾向**旧 blob 兼容**(升级免重下订阅),否则作废重下。
- 排雷:`select` 组 >64 → `ESP_ERR_INVALID_SIZE` 整份订阅作废,随 groups 删除消失。

### ⑦ 乱码修复 —— 主人拍板(新订阅实测)

- 根因:172 行节点名带 emoji 前缀(区域旗 🇭🇰 等 + ZWJ 序列 🏴‍☠️),LCD 322 字形 CJK 子集字库无 emoji → 方块。
- 修 = **LCD 显示剥 emoji**:区域指示符 / ZWJ 序列 / 绘文字 / VS16(U+FE0F);剥离函数落 `ui_fmt`(纯函数,可单测)。
- 旗标 = `ui_node_flag` 位图承担(`match_emoji_flag` 已解析 🇨🇦 等;12 面位图覆盖新订阅 11 国国旗,🏴‍☠️ → 无位图,隐藏)。
- Web 保留 emoji(浏览器渲染正常)。
- 丢 2 节点:64B 名 ≥ `name[64]` → `copy_field` 整节点拒(161→159)→ **`name[64]→96`** 找回(159→161,+5KB PSRAM)。
- 实测:现有解析器 `finish=0`/159 节点/6 select 组;最长已存名 57B。

### ⑧ 全局 PROXY 开关 —— 主人拍板(2026-12-18)

- **开 = 所有流量走 PROXY**(`routing_eval` 旁路);**关 = 手填规则**评估(首条命中即停,未命中 → MATCH/final,默认 DIRECT)。
- 持久化:NVS(store/nvs,key 如 `gproxy`);boot 加载。
- Web:规则页(或全局)开关 + `/api` 端点(toggle + status 字段)。
- LCD:状态页 PROXY 指示(ON/OFF)。
- 默认:**关**(手填规则驱动,贴合 item 1「默认走 Direct」)——主人可改默认开(开箱即走隧道)。
- proxy_srv 落点:`gproxy ? ROUTE_PROXY : routing_eval(...)`(builder 裁量放哪层)。

### ⑨ 手填规则 ≈ Clash 子集 —— 主人拍板(两者都要)

- **更多类型**:保留 DOMAIN / DOMAIN-SUFFIX / DOMAIN_KEYWORD / MATCH,加 **IP-CIDR / IP-CIDR6**(target.host 可为 IP 字面量)+ **DST-PORT**(target.port 现成)。GEOIP → 后续 PR(CN-only,见 Non-goals);PROCESS-NAME / RULE-SET → 积压。
- **更宽容输入**:引号字段、`\U`/emoji 转义(复用 subparse `scalar()`)、动作大小写不敏感(proxy/Proxy/PROXY)、类型大小写 + 连字符/下划线归一、可选第四字段 no-resolve 忽略、`- ` 列表前缀剥离(直接粘贴 Clash `rules:` 块)、`#` 注释(现有)。
- 容量:扩(builder 裁量,如 128–256 条 / 动态 PSRAM)。
- MATCH 须收尾(现有);手填 MATCH 取代 final(默认 DIRECT)。

## 积压:订阅规则解析(旧 ①–⑤,2026-12-17 设计,未建)

- **① 映射**:代理分组→PROXY、其他→DIRECT(cnix 实测 941 = 650 DIRECT / 291 PROXY;`MATCH,漏网之鱼`→PROXY)。
- **② 覆盖层**:手填(非 MATCH)排前 ⊕ 订阅规则;final = 手填 MATCH ?: 订阅 MATCH ?: DIRECT。
- **③ 归类 fixpoint**:成员 ⊆{DIRECT,REJECT}∪DIRECT类→DIRECT,含真实节点/PROXY类引用→PROXY;include-all=全节点→PROXY;初始全 PROXY、被证明才翻;循环引用保持 PROXY;未知成员计 PROXY 信号。
- **④ 解析器扩展**:`rules:` 段任何位置都认、其他顶层键忽略、流末终止;原始三元组 `sub_rule_t{type[16],value[96],action[24]}`。
- **⑤ 合并·存储·热替换**:cap 1200 截断保序 MATCH 恒最后;`rules_v3` blob(nodecache);退化(无 rules 段→清空 / 失败→保留 / 损坏→仅手填);热替换(外层静态 + 内层堆,`rules = *next`);触发(save_rules / 订阅保存共享 rebuild)。
- 捞回时机:.mrs 展开或 cnix 富规则需要时。

## 数据流

```
/api/save(sub_url) → download_once → sub_reader(流式) → proxies → node_list_t(只 proxies, name[96])
   (proxy-groups / rules: 不再收集)
网页规则页 → rules_text → routing_parse(Clash 子集) → rule_list_t → NVS rules_v2
全局 PROXY 开关 → NVS gproxy
proxy_srv: *gproxy ? ROUTE_PROXY : routing_eval(rules, target.host, target.port) → ss_stream / 普通 TCP
LCD:节点名剥 emoji + 旗标位图 + PROXY 指示;网页:开关 + 节点列表(无策略组行)
```

## 落地实现记录（2026-12-18）

- `node_t.name[64]→96`;`node_list` 瘦身为 `{ count, items, capacity }`,wire 格式切为 `NODES_MAGIC`(`0x4E4F4445`),`node_list_unpack` 自动转换旧 4104 字节前缀 `nodes_v2` blob;`test/fixtures/sub_substore.yaml`(60826 B,161 proxies)已入库。
- `routing`:`ROUTING_MAX_RULES=256`、`rules_text[16385]`(均为 PSRAM 堆分配,`POST` 上限 `36864` B);`routing_eval(rules, hostname, port)` 接 `target.port`,空列表与无 `MATCH` 默认 `ROUTE_DIRECT`;支持 `IP-CIDR`/`IP-CIDR6`/`DST-PORT` 及 Clash 宽容输入。
- 全局开关:NVS key `gproxy`(bool blob,默认 `false`)、`proxy_cfg_t.gproxy`(`const bool *`)、`proxy_state_t.gproxy`、`POST /api/gproxy`、`status_data` 与 `nvs` 审计。
- UI:`ui_format_node_name()` 落 `components/ui/ui_fmt.c` 剥 emoji(保留 `ui_node_flag` 收原始名),LCD 状态页增 `PROXY ON/OFF` 行(核 0 日志 `gproxy=%d`),Web 增乐观切换开关、去策略组行、更新规则容量提示。
- 验证(2026-12-18):主机 12 套单测全绿(86/86,`subparse` 15、`routing` 11、`config_web` 9、`proxy_srv` 11、`ui` 10、`board` 1 等);实板保 NVS 升级后旧 blob 兼容读回 159 节点,刷新订阅后存满 161 节点(含两条 64 B 名),CDC 核 0 验证 `gproxy=0`(规则分流 DIRECT/PROXY)与 `gproxy=1`(全走 PROXY)及 `flag=HK`。

## Milestones

单 PR(一名 worker):subparse 瘦身(删 groups + name96)→ 手填规则 Clash 子集(类型+容量+宽容)→ 全局开关(NVS+API+路由旁路)→ UI(开关 / 剥 emoji / 去组行 / LCD PROXY 指示)→ 测试 + 文档。

验收:host 测试全绿(双 fixture);实板 CDC 核 0(开关开/关各验一次路由);LCD 节点名剥 emoji + 旗标 + PROXY 指示正常;网页节点列表无策略组行 + 开关可用。

## 测试矩阵(留给 builder)

- `sub_substore` fixture:161 节点 name[96] 找回 / emoji 名 / 组不收集 / dns+rule-providers 容忍;
- `routing_parse`:新类型(IP-CIDR/v6/DST-PORT)/ 引号 / `\U` 转义 / 大小写不敏感 / no-resolve / `- ` 前缀 / 容量;
- `routing_eval`:空→DIRECT / 无 MATCH→DIRECT / IP-CIDR 命中 / DST-PORT 命中 / 首条命中即停;
- 开关:开→全 PROXY / 关→走规则 / NVS 持久化;
- `nodes_v2` 旧 blob 兼容;API/JS 无策略组行;`ui_fmt` 剥 emoji 单测。

## 附录:builder check 问答(2026-12-17,13 问)

> 落点 ①–⑤ 现入积压;⑥⑦ 仍核心。第 4 问为主人拍板。

| # | 问题 | 结论 | 落点 |
|---|---|---|---|
| 1 | 原始三元组字段宽度 | 独立 struct `sub_rule_t`:type[16]/value[96]/action[24](action 按原始转义宽度) | 约束 |
| 2 | value[64] 够不够 | 实测最长 79,4 条 >64,无 >96 → 扩到 96,>95 跳过该条 | 约束 |
| 3 | 合并重算触发点 | 手填保存与订阅保存各自触发,共享 rebuild 函数 | ⑤ |
| 4 | 退化时 rules_v3 命运 | **主人拍板**:订阅为准——无 rules 段→清空;下载失败→保留;boot 损坏→仅手填 | ⑤ |
| 5 | 成员第四类(未知名) | 计 PROXY 信号(未证明即代理) | ③ |
| 6 | fixpoint 不收敛(循环引用) | 初始全 PROXY,被证明才翻;循环保持 PROXY;轮数上限 builder 定 | ③ |
| 7 | rules 段后其他顶层键 | rules: 任何位置都认,其他键忽略,流末终止 | ④ |
| 8 | 热替换机制 | 外层静态不变 + 内层数组堆上,`rules = *next` 整体拷再 free 旧数组 | ⑤ |
| 9 | 截断位置/可见性 | cap 1200,合并时截断保序,MATCH 恒最后,日志+UI 可见 | ⑤(裁量) |
| 10 | 手填侧限制 | routing_parse 照旧(32/4 类型/4096B);订阅规则不经它 | ⑤/留 builder |
| 11 | 两个 NVS 句柄原子性 | 跨代混搭可容忍(映射已前置,boot 不 ref 节点名) | ⑤ |
| 12 | 生效总数去重 | 不去重,计数照实显示,首条命中即停 | ⑤(裁量) |
| 13 | count>32 守卫 | 改读 cap;routing_parse 的 32 保留(手填侧) | ⑤ |

## 附录:主人三条修订(2026-12-18)

| # | 修订 | 落点 |
|---|---|---|
| 1 | **默认 DIRECT**——无任何规则(空列表/无 MATCH)→ 全直连,只有配置了规则才走 PROXY | Goals / ⑧ |
| 2 | **节点列表只留 proxies**——node_list/API/JS 去组;归类信号独立结构(全类型组);nodes_v2 格式变 | ⑥ |
| 3 | **乱码修复**——新订阅(sub-store)实测:emoji 名 172 行、LCD 字库无 emoji → 方块;修 = LCD 显示剥 emoji(旗标=位图)+ `name[64]→96`(找回 2 个 64B 名);RULE-SET 16 条跳过(.mrs → 积压) | ⑦ |

## 附录:范围转向(2026-12-18)

- 主人拍板:订阅只出 proxies / 全局 PROXY 开关(关=手填规则、开=全 PROXY)/ 手填规则 Clash 子集(更多类型 + 更宽容输入,「两者都要」)。
- 旧 ①–⑤(订阅规则解析/映射/归类/合并/存储)→ 积压;⑥⑦(节点列表 proxies-only、乱码修复)升为核心;新增 ⑧(开关)⑨(手填 Clash 子集)。
- 影响:subparse 只删不加;路由逻辑集中在手填 + 开关;比原设计简单得多。