# DESIGN-GEOIP-CN —— CN-only GEOIP 路由（后续 PR）

> 配套 `docs/DESIGN-SUB-RULES.md`（订阅只出 proxies、手填 Clash 子集规则、全局 PROXY 开关，已落地 `fc31ff7`）。
> 本 PR 加 **`GEOIP,CN,DIRECT`**：解析出的 IP 落 CN 网段 → DIRECT，否则继续规则 / final。
> 只用 CN-only 库；全国家库（geoip.dat 16.7MB / mmdb 要 key）仍积压。

## 决策（主人拍板 2026-12-18）

| # | 决策 | 落点 |
|---|------|------|
| ① | DB 上板 = **预编译 CIDR 数组嵌 flash** | build 期 generator 从源生成**有序二进制 blob**，commit 进仓；运行时纯二分查表、零 parser、最小 flash/RAM |
| ② | 更新 = **板子下载**（USB-NCM only） | 跟订阅一个路子：网页填 GEOIP URL +「更新」→ 板子经 **USB-NCM** 拉取（克隆 `download_once`，跟订阅同路）→ 解析 → 存 littlefs；嵌的那份 = 出厂默认/兜底。WiFi STA uplink 留积压 |
| ③ | 覆盖优先级 | boot：littlefs 有 blob 且校验 OK → 用；否则用 embedded blob。两者**同格式**（排序 CIDR blob） |
| ④ | GEOIP = 手填规则新类型 | `GEOIP,CN,DIRECT`；`routing_eval` 内匹配 |
| ⑤ | DNS 懒解析 + 缓存 | 仅当规则含 GEOIP 才解析 hostname→IP（IP 字面量直接用）；缓存避免每连接付 DNS；复用 `stream_io` 的 DNS 路径 |
| ⑥ | 文本源 = **生成器产 canonical 文本** | `tools/gen_geoip.py` 从 .dat/.mrs 源产 `tools/geoip-cn.txt`（每行 `addr/prefix`，v4+v6）= **真源**（embedded blob 的数据源，commit 进仓）；**默认 geoip_url = Loyalsoldier 公开 `text/cn.txt`**（`https://raw.githubusercontent.com/Loyalsoldier/geoip/release/text/cn.txt`，200 无 302，匹配 `disable_auto_redirect`）——仓内 raw URL 在板子 404（DwGoing/esp32-vpn 是 private、板子无 token）故不用，公开源与 canonical 文本同数据（4134 v4 + 1293 v6）；板子下它 → 解析 → blob |

## 数据流

```
网页「GEOIP URL」+「更新 GEOIP」按钮
   │  POST /api/geoip  (geoip_url 字段，像 sub_url)
   ▼
板子经 USB 网关 uplink (NCM only) 拉 text CIDR 列表
   │  download_once（克隆订阅的 HTTP 客户端 / sub_reader 路子；严格 usb_gadget_uplink，无 WiFi STA）
   ▼
解析: split 行 → inet_pton(v4/v6) → prefix → 去重 → 排序
   ▼
排序 CIDR blob ──写──► littlefs (/www/geoip.blob 或新分区)

boot:
  littlefs blob 存在且 magic/校验 OK ──► 载入 active CN blob
  否则 ──► embedded blob (rodata，generator 预生成)

routing_eval(rules, host, port):
  遇 GEOIP 规则 ──► host 是 IP 字面量? 直接用 : DNS 懒解析(缓存 hostname→IP)
                 ──► 二分 active CN blob: IP∈CN → 该规则 action; 否则 → 下一条 / final
```

## DB 格式

**内部（active）**：排序 CIDR 二进制 blob。
- v4 段 + v6 段各一；每段 = 按地址排序的 `{addr(4/16B), prefix(u8)}` 数组。
- **v4/v6 分工（主人拍板 2026-12-18）**：v6 段只匹配 **literal IPv6 目标**（SOCKS5 ATYP=0x04）；hostname 连接的 DNS 是 v4-only（`stream_io`）→ 一律走 v4 段。v4 + v6 都上，避免 literal-v6 静默不匹配。
- 二分查：给定 IP，定位候选段，判 `∈ [net, net+mask]`。
- magic + count + 校验（littlefs 覆盖层用；embedded 可省校验）。

**Embedded（①，出厂默认）**：
- host generator（`tools/gen_geoip.py`）从源生成 **⑥ 的 canonical 文本**（`tools/geoip-cn.txt`，commit，真源）+ **embedded blob**（从该文本派生，rodata 数组 OR embedded partition）；两者同源同数据。
- 源：Loyalsoldier `geoip-only-cn-private.dat`（protobuf 281KB）/ MetaCubeX `cn.mrs`（24KB）/ 一份 text CIDR 列表——generator 在 **host** 跑（不占 ESP32、不占 flash parser）。
- 运行时零 parser（①）。

**下载覆盖层**：
- 板子下载 **text CIDR 列表**（每行一条 CIDR，clash IP-CIDR 风格 `0.0.0.0/1` 等）。
- ESP32 解析（libc：split + `inet_pton` + prefix + sort）→ blob → littlefs。
- **文本源（⑥）= 生成器产 canonical 文本**：`tools/geoip-cn.txt`（commit 进仓）= **真源**（embedded blob 的数据源）。geoip_url 可配（像 sub_url），**默认指向 Loyalsoldier 公开 `text/cn.txt`**（`https://raw.githubusercontent.com/Loyalsoldier/geoip/release/text/cn.txt`，与 canonical 文本同数据 4134 v4 + 1293 v6）——仓内 raw URL 在板子 404（private repo 无 token），故默认不用它。
- 语法：每行一条 `addr/prefix`（v4 `a.b.c.d/n` + v6 `xxxx:.../n`）；`#` 注释、空行跳过；parser 宽容（trim、跳过坏行）。
- **零新库**（text 解析 = libc：split + `inet_pton` + prefix + sort）；littlefs 已有（`storage` 分区挂 `/www`，config_web 在用）。

> **选型定稿（主人拍板 2026-12-18）**：板子下 **text CIDR**（⑥ 的 canonical 文本）+ ESP32 解析。备选「板子直接下预编译 blob」需额外托管、且与订阅 parse-on-download 不一致 → 否。

## 解析流（eval 集成）

- `routing.h`：`rule_t.type` 加 `"GEOIP"`；`routing_eval` 加 GEOIP 分支。
- host→IP：
  - IP 字面量（SOCKS5 ATYP 已是 IP）→ 直接用。
  - hostname → DNS 解析（懒）：复用 `ss_core/stream_io` 的 `dns_gethostbyname_addrtype` / `sta_dns_query`；**hostname→IP 缓存**（小表 + TTL），避免每连接付 DNS。
- 匹配：二分 active CN blob → IN → 该规则 action（DIRECT）；OUT → 继续下一条规则 / final。
- **仅当规则含 GEOIP 才触发 DNS**（无 GEOIP 规则 → 零 DNS 开销，纯文本规则匹配）。

> 已定稿落点 **(a)**：`proxy_srv` 维护 64 槽 LRU + TTL（成功 300 s / 失败 30 s）懒解析缓存并通过 `routing_has_geoip()` 门控；`routing_eval(rules, host, port, db, ip)` 保持纯函数查表，不拥有 DNS。

## 边界 / 预算

- **flash**：embedded blob 实测 **64116 字节**（4134 条 v4 × 8B + 1293 条 v6 × 24B + 12B 头）；`app_fat` 11MB（总 bin 约 1.67 MB，余 86%）。
- **RAM/PSRAM**：active CN blob（二分用，可留 PSRAM / flash-mmap）+ DNS 缓存（小）。
- **littlefs**：覆盖 blob。`storage` 3.9MB（已挂 /www）够；reflash 重烘 storage 镜像 → 覆盖层丢 → 重下载（embedded 兜底）。[或新 geoip 分区保覆盖层；partitions.csv 要挪 app_fat]
- **DNS**：懒解析 + 缓存（TTL）；PROXY-bound 域名也多一次网关侧查询（已知，主要工作量）。

## Backlog（积压）

- 全国家 GEOIP 库（`geoip.dat` 16.7MB / MaxMind mmdb 要 key）——地区路由订阅分组已覆盖，不需全量。
- 更多 GEOIP 码（非 CN，如 `GEOIP,US,PROXY`）。
- `.mrs`/RULE-SET、PROCESS-NAME、完整 Clash 解释器。
- GEOIP 覆盖层的免 reflash 持久化（独立分区）。
- WiFi STA uplink（GEOIP / 订阅下载的第二条路；现只 USB-NCM）。