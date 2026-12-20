# GEOIP Overlay 启动自愈与持久化（`fix/geoip-overlay`）

基线 `main @ f790b05`，分支 `fix/geoip-overlay`。配套设计见 [DESIGN-GEOIP-CN](DESIGN-GEOIP-CN.md) 与 [PLAN-GEOIP-CN](PLAN-GEOIP-CN.md)。

> **状态**：代码、主机单测（13 套件 / 162 项）、ESP32-S3 固件构建与 Windows 台架实板复验（T1–T6）**全部通过**；终态 `egress=wifi`、`egress_active=wifi`、`proxy=online`、`EspNat=0`、`ProxyOverride=<local>`、`geoip.source=littlefs`（4134/1293），13 项 `nvs.*` 审计键全 `true`。

## 背景与根因

在基线 `main @ f790b05` 上，只读查询 `http://10.0.0.167/api/status?audit=1` 实测返回：
- `geoip.source = "embedded"`（`v4 = 4134`、`v6 = 1293`、`total = 5427`、`url = "https://raw.githubusercontent.com/Loyalsoldier/geoip/release/text/cn.txt"`、`error = ""`）
- `nvs.geoip_url = true`、`nvs.geoip_blob = false`

根因：
1. `components/config_web/CMakeLists.txt` 仅将 `www/`（`index.html` 与 `app.js`）打包进 `storage`（LittleFS，挂载于 `/www`）。每次重刷或重置 `storage.bin`（`0xC20000`）都会清空 `/www/geoip.blob`。
2. `config_web_start()` 原先仅调用只读的 `geoip_load(&geoip_db)`；一旦 `/www/geoip.blob` 缺失或校验失败，直接退回 `geoip_embedded_blob` 且没有任何自动恢复路径，用户必须手动 `POST /api/geoip`。
3. 零配置 / `egress=wifi` 台架无 Windows `EspNat`（`USB_NCM` 无公网），且 `stream_io` 处于并行修改保护范围（硬约束禁止改动）；在启动阶段强制联网拉取 `raw.githubusercontent.com` 既不可靠（国内 Wi-Fi 直连常不可达），也会引入启动阻塞与外部依赖。

## 方案对比与取舍

| 方案 | 优点 | 缺点 / 风险 | 结论 |
| --- | --- | --- | --- |
| **三层本地自愈 + `nodecache` 备份镜像** | 零联网依赖；`storage.bin` 重置后首启即可回到 `littlefs`；手动更新的自定义库亦跨 `storage` 重置存活；不改 `partitions.csv` 与 `stream_io`；`embedded` 不写进备份，固件升级自然刷新内置库 | 需在 `nodecache` 新增一个加性键 `geoip_blob_v1`（上限 256 KiB） | **采用** |
| 上电自动联网 `POST /api/geoip` | 可顺带拉到上游最新列表 | 无 `EspNat` 下 `USB_NCM` 必败；改 `WIFI_STA` 需动 `stream_io` 且国内直连 GitHub 不稳定；首启耗时/错误噪声大 | 放弃 |
| 构建期把 `geoip.blob` 烘焙进 `storage.bin` | 刷 `storage.bin` 后即带文件 | 无法保留运行期手动更新的 overlay（重刷 `storage.bin` 会覆盖用户版本）；仍无法自愈运行期文件损坏 | 放弃 |
| 调整 `partitions.csv` 新增独立 `geoip` 分区 | 物理隔离 `storage` | 需挪动 `app_fat` / `nodecache` 分区偏移，破坏既有升级兼容性，违背加性最小改动约束 | 放弃 |

## 恢复语义、触发点与栈/并发安全

### 触发点与四级状态机

启动时在 `config_web_start()` 挂载 `/www`（LittleFS）之后、启动 `httpd` 与 `proxy_srv` 之前，同步调用 `boot_recover_geoip()` 执行 `geoip_overlay_recover()`：

| 层级 | 条件 | 动作 | `geoip.source` | `geoip.recovery` | Flash 写入 |
| --- | --- | --- | --- | --- | --- |
| Tier 1 | `/www/geoip.blob` 存在且校验通过 | 直接加载 | `"littlefs"` | `"existing"` | 0 次 |
| Tier 2 | overlay 缺失或损坏，`nodecache/vpn/geoip_blob_v1` 备份有效 | 原子写 `.tmp` + `rename` 恢复至 `/www/geoip.blob` 并回读校验 | `"littlefs"` | `"backup"` | 1 次（64 KiB 级） |
| Tier 3 | overlay 缺失或损坏，且无有效备份 | 原子物化 `geoip_embedded_blob`（64,116 B；4134 v4 + 1293 v6）至 `/www/geoip.blob` 并回读校验（**不写入** `nodecache`） | `"littlefs"` | `"embedded"` | 1 次（64,116 B） |
| Tier 4 | LittleFS 写入或回读失败（满/只读等） | 优雅降级：优先用内存备份副本，否则用 rodata 内置库；绝不阻塞启动 | `"embedded"` | `"backup_mem"` / `"embedded_fallback"` | 尝试后清理 `.tmp` |

手动 `POST /api/geoip` 更新成功后，`geoip.recovery` 置为 `"manual"`，`geoip.source` 为 `"littlefs"`，并尽力将新校验通过的 blob 镜像写入 `nodecache / vpn / geoip_blob_v1`（超过 `GEOIP_NVS_BACKUP_MAX = 256 KiB` 或写入失败时主动擦除旧键，防止旧备份覆盖新版本）。

### 栈与并发安全

- **临时内部 RAM 任务 `geoip-init`**：`app_main` 默认栈仅 `3,584 B`，而 LittleFS/NVS 写 flash 必须使用足够大的内部 RAM 栈。`boot_recover_geoip()` 在核 0 起临时任务 `"geoip-init"`（`8,192 B` 内部栈），通过二值信号量等待完成后即销毁释放全部 8 KiB。若创建任务失败，仅回退只读 `geoip_load()`。
- **锁外持久化**：`geoip_swap_cb()` 先在 `lock` 外执行 `geoip_overlay_backup_persist()`（写 `nodecache` flash），再短暂持 `lock` 交换 `geoip_db` 指针并更新 `geoip_recovery` / `geoip_url` / `geoip_error`，避免阻塞共享 `rules_lock` 的 `proxy_srv` 工作线程。
- **读回校验与原子性**：`geoip_blob_write_raw_path()` 先完整执行 `geoip_blob_validate()`，拒绝任何损坏数据落盘；写入 `<path>.tmp`、`fflush`、`fclose` 后 `rename(tmp, path)`，失败时删除 `.tmp`；恢复后再次经 `geoip_load_path()` 回读确认 `from_file == true`。
- **手动更新兼容与 `keep_url`**：保留既有 `geoip_update_run()` 与 `async_ops_start_geoip()` 签名不变；加性新增 `geoip_update_run_ex()` / `async_ops_start_geoip_ex()`，支持可选 `keep_url: true`（语义对齐 `/save` 订阅导入），便于本地 HTTP 服务复验而不污染 NVS `geoip_url`。
- **门户显示**：`GET /api/status` 与 `/api/nodes` 的 `geoip` 对象保留原有 `source`（严格 `"littlefs"` 或 `"embedded"`）与 13 个 `nvs` 审计键不变，仅加性新增 `geoip.recovery`。`components/config_web/www/app.js` 在总览卡显示 `GEOIP littlefs` / `GEOIP embedded`，在分流页显示 `littlefs 覆盖` / `embedded 兜底` 并追加恢复来源说明（`已从缓存自动恢复` / `已从内置库自动恢复` / `手动下载`）。

## 改动文件与硬约束核对

| 文件 | 改动摘要 |
| --- | --- |
| `components/geoip/include/geoip.h` | 加性新增 `geoip_blob_validate`、`geoip_blob_size`、`geoip_blob_serialize`、`geoip_blob_write_raw_path`、`geoip_load_from_blob` |
| `components/geoip/geoip.c` | 实现上述 5 个辅助函数；保持 `geoip_load_path()` 严格只读 |
| `components/config_web/geoip_ctl.{h,c}` | 新增 `geoip_recover_result_t`、`geoip_recover_result_str`、`geoip_overlay_recover`、`geoip_overlay_backup_persist`、`geoip_update_run_ex`；`geoip_update_run` 委托 `_ex(..., false, ...)` |
| `components/config_web/async_ops.{h,c}` | 新增可选 `run_geoip_ex` 回调与 `async_ops_start_geoip_ex`；`async_ops_start_geoip` 委托 `_ex(..., false)` |
| `components/config_web/config_web.c` | 接入 `geoip_backup_{load,save,clear}_cb`、`geoip-init` 临时启动恢复任务、`keep_url` 解析、`geoip.recovery` 状态字段及 `esp_littlefs_info` 启动日志 |
| `components/config_web/www/app.js` | 总览与分流页直接展示 `littlefs`/`embedded` 与恢复来源 |
| `test/geoip/test.c` | 新增 2 项单测（6 → 8） |
| `test/config_web/test.c` | 新增 4 项单测（37 → 41） |
| `README.md`, `docs/readme/README.zh-CN.md` | 同步主机单测计数至 `162`、补充 overlay 自愈说明并链入本文档 |

硬约束核对：
- `components/proxy_srv/`、`components/ss_core/`、`components/usb_gadget/`、`partitions.csv`、`sdkconfig.defaults`、`tools/geoip-cn.txt`、`components/geoip/geoip_blob.c` **零改动**。
- NVS 键只加不改：仅新增 `nodecache / vpn / geoip_blob_v1`，既有 13 个审计键（含 `geoip_url` 与 `geoip_blob`）语义不变。

## Flash / LittleFS / NVS / PSRAM 预算核对

| 资源 | 预算 / 容量 | 当前占用 / 峰值估算 | 余量 |
| --- | --- | --- | --- |
| `app_fat` 分区 | `0xB00000`（`11,534,336 B`） | `esp32_vpn.bin` `1,695,936 B`（`0x19e0c0`） | `9,838,400 B`（`0x961f40`，**85%**） |
| `storage`（LittleFS `/www`） | `0x3E0000`（`4,063,232 B` / `3,968 KiB`） | `index.html` `61,810 B` + `app.js` `58,323 B` + `geoip.blob` `64,116 B` = `184,249 B`；原子写 `.tmp` 峰值 `248,365 B`（`~242.5 KiB`，**6.1%**）；**实板 `esp_littlefs_info` 实测 `200,704 B`（`196 KiB`，4.94%）** | 实板余 `3,862,528 B`（`3,772 KiB`，**95.06%**） |
| `nodecache`（NVS） | `0x100000`（`1,048,576 B` / `1 MiB`） | 仅手动更新时镜像 `geoip_blob_v1`，上限 `256 KiB`（典型 64,116 B 占 **6.1%**）；含既有 `nodes_v2`/`latency_v1`（161 节点）合计估算 `~115 KiB`（~11%） | `~900 KiB` |
| PSRAM（8 MiB） | `8,388,608 B` | `geoip_db` 活跃拷贝 `64,116 B`（Tier 1–3；Tier 4 `embedded_fallback` 直接指 rodata 为 0 B） | 相比既有占用仅 `~0.8%` |
| 内部 RAM | — | 启动期 `geoip-init` 临时栈 `8,192 B`（完成即释放）；常驻仅 `geoip_recovery` 指针（4 B） | 零常驻增长 |

注：`geoip.blob` 字节数校验：`12 + 4134 × 8 + 1293 × 24 = 12 + 33,072 + 31,032 = 64,116 B`。

## 构建与主机单测证据

2026-12-20，ESP-IDF v5.5.6，`sdkconfig.defaults`（`fix/geoip-overlay`）：

```text
python3 tools/gen_geoip.py --check   OK: v4=4134 v6=1293 blob=64116 bytes
test/run.sh                          13 suites, 162 tests, 0 failures, 0 ignored
idf.py build                         esp32_vpn.bin 0x19e0c0 (1,695,936 B), 0x961f40 (85%) free
SHA256 esp32_vpn.bin                 f97a77efb029ad49525e0602aa7ed0b8e498bf3d1a21f9e35819d5e8990d5afd
storage.bin                          0x3e0000 (4,063,232 B)
SHA256 storage.bin                   2f46aa2f2bda5f569d5948164ce817c1d26472c986d2fd775061a8f7e8ff592d
```

`build/config/sdkconfig.h` 已核对与 `sdkconfig.defaults` 全部 6 项一致：`CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=64`、`CONFIG_LWIP_MAX_SOCKETS=48`、`CONFIG_LWIP_MAX_ACTIVE_TCP=48`、`CONFIG_LWIP_TCP_SND_BUF_DEFAULT=5760`、`CONFIG_LWIP_TCP_ACCEPTMBOX_SIZE=12`、`CONFIG_LWIP_TCP_RECVMBOX_SIZE=128`。改动文件编译零警告。

新增主机单测（`156` → `162`）：
- `test/geoip/test.c`（6 → 8）：
  - `blob_validate_serialize_and_load_from_blob`（校验 embedded `4134/1293/64116 B`、拒绝损坏头/空/截断、序列化回环与 CN/非 CN 查询）
  - `blob_write_raw_path_validates_before_writing`（拒绝损坏 raw buffer 不落盘、原子写入 embedded 并回读 `from_file=true`）
- `test/config_web/test.c`（37 → 41）：
  - `geoip_overlay_recovers_from_embedded_when_missing_or_corrupt`（缺失→`embedded` 物化、二次启动→`existing` 且 0 次读备份、损坏文件→自愈为 `embedded`）
  - `geoip_overlay_recovers_custom_db_from_backup_across_storage_reset`（`geoip_update_run_ex(keep_url=true)` + `geoip_overlay_backup_persist`、删文件模拟 `storage.bin` 重置→`backup` 恢复自定义条数；损坏备份→回落 `embedded`）
  - `geoip_overlay_fallback_when_littlefs_unwritable`（不可写路径→无备份 `embedded_fallback` / 有备份 `backup_mem`，均返回 `ESP_OK`）
  - `geoip_backup_persist_cap_and_failure_clears_stale`（上限边界与保存失败清理旧键、`async_ops_start_geoip_ex(..., keep_url=true)` 透传验证）

## 台架复验（2026-12-20，Windows 台架 `10.0.0.141`）

环境：`DESKTOP-F6HSJS9`（`10.0.0.141`），`COM6@1200` → `COM3`，`esptool` 刷写 `esp32_vpn.bin`（`1,695,936 B`）与 `storage.bin`（`4,063,232 B`），保留 `nvs`（`0x9000`）与 `nodecache`（`0xB20000`）。无 `EspNat`，`ProxyEnable=1`，`ProxyOverride=<local>`。

基线快照（`12:00:48`）：`geoip={"v4": 4134, "v6": 1293, "total": 5427, "source": "embedded", "error": ""}`，`nvs.geoip_blob=false`，既有规则 `201` 条（`6,746` 字符）。

| 用例 | 操作与检查 | 实测结果 |
| --- | --- | --- |
| **T1（Tier 3 `storage` 重置自愈）** | 刷 `0x20000` + `0xC20000`（双 hash verified） | `COM6` 捕获 `I (1804) config: geoip loaded source=littlefs recovery=embedded v4=4134 v6=1293 storage=200704/4063232`；`/api/status?audit=1` 返回 `source="littlefs"`、`recovery="embedded"`、`4134/1293/5427`、`error=""`、13 项 `nvs.*` 全 `true`；`heap_min_free=7,227,748`、`internal_min_free=39,828` |
| **T2（Tier 1 正常重启）** | 仅重刷 `0x20000`（保留 T1 已物化的 `storage`） | `/api/status?audit=1` 返回 `source="littlefs"`、`recovery="existing"`、`4134/1293/5427`、13 项 `nvs.*` 全 `true`；`heap_min_free=7,225,580`、`internal_min_free=40,588` |
| **T3（门户展示 / 无头 Edge）** | `GET /` 与 `/app.js` + 无头 Edge CDP | `/` `200`（`61,810 B`）、`/app.js` `200`（`58,323 B`，含 `GEOIP littlefs` / `littlefs 覆盖` / `已从内置库自动恢复`）；总览 `#kpiNvs` 显示 `GEOIP littlefs`（+`订阅已存`），分流页 `#geoipState` 显示 `littlefs 覆盖：4134 IPv4 + 1293 IPv6（共 5427）`，`#geoipDesc` 显示 `CN 网段命中后直连，降低延迟。` |
| **T4（CN / 非 CN 规则路由）** | 既有规则与临时 `GEOIP,CN,DIRECT\nMATCH,PROXY`（无 `EspNat`） | 既有规则：百度 HTTPS `200`（`1.091s`，`CONNECT DIRECT via=WIFI_STA`）、gstatic `204`（`0.435s`，`CONNECT PROXY via=WIFI_STA src=10.0.0.167`）。临时规则：百度 HTTP `200`（`0.065s`，`HTTP DIRECT via=WIFI_STA`）、百度 HTTPS `200`（`1.365s`，`CONNECT DIRECT via=WIFI_STA`）、gstatic `204`（`0.294s`，`CONNECT PROXY via=WIFI_STA`）、`example.com` HTTP `200`（`0.287s`，`HTTP PROXY via=WIFI_STA src=10.0.0.167`）。随后原样还原 `201` 条规则：`len=6746`、`exact_match=True`、`nvs.rules=true` |
| **T5a（非法 URL 校验）** | `POST /api/geoip {"geoip_url":"ftp://invalid/cn.txt"}` | HTTP `422`，保留 `4134/1293`、`littlefs`/`existing` 与默认 URL |
| **T5b（手动更新 + 镜像）** | 本地 `http://192.168.88.2:18090/test.txt`（3 条 CIDR），`keep_url: true` | HTTP `202` → `dl.state="idle"`、`source="littlefs"`、`recovery="manual"`、`v4=2`、`v6=1`、`total=3`、默认 URL 保留、`nvs.geoip_url=true`、`nvs.geoip_blob=true`；串口 `geoip updated source=littlefs v4=2 v6=1 backup=1` |
| **T5c（Tier 2 跨 `storage` 重置恢复）** | 仅重刷 `0xC20000`（`storage.bin`，hash verified），保留 `nodecache` | 启动 12 s 查询 `/api/status?audit=1`：`source="littlefs"`、`recovery="backup"`、`v4=2`、`v6=1`、`total=3`、13 项 `nvs.*` 全 `true`（证明 `nodecache/vpn/geoip_blob_v1` 跨 `storage` 重置存活） |
| **T5d（恢复 canonical 库）** | 本地 `http://192.168.88.2:18090/geoip-cn.txt`（`87,367 B`），`keep_url: true` | HTTP `202` → `source="littlefs"`、`recovery="manual"`、`4134/1293/5427`、默认 URL 保留、`nvs.geoip_url=true`、`nvs.geoip_blob=true`；串口 `geoip updated source=littlefs v4=4134 v6=1293 backup=1` |
| **T6（终态核对）** | `gstatic 204` + `/api/status?audit=1` + 宿主清理 | `gstatic` `204`（`0.362s`）；`egress=wifi`、`egress_active=wifi`、`sta=true`、`usb=true`、`gproxy=false`、`proxy=online`、`error=""`、`rules_len=6746`（`rules_exact=True`）、`geoip.source=littlefs`（`4134/1293`）、13 项 `nvs.*` 全 `true`、`heap_min_free=6,682,788`、`internal_min_free=23,008`；宿主 `nat_count=0`、`ProxyEnable=1`、`ProxyOverride=<local>`、临时防火墙规则与服务已清理 |

### 台架并行插曲记录

`12:12:15` T1 完成并落盘 `geoip_t1_status.json` 后 1 秒（`12:12:16`），协调者执行 PR #10（`7dcb258`）合并后复验将 `C:\Temp\vpn.bin`（`1,693,920 B`）刷回 `0x20000`，导致首次 T2 触发前 `COM6` 断开且 `/api/status` 中 `geoip.recovery` 暂时消失（`/www/geoip.blob` 未被清空，`source="littlefs"` 与 `nvs.geoip_blob=true` 保持不变）。经协调者确认释放台架后重刷 `0x20000`（`geoip_vpn.bin` `1,695,936 B`）完成上述 T2–T6。

### 串口摘录

```text
I (1224) config: NVS nodes=161 selected=138 gproxy=0 ap_manual=1(1)
I (1394) usbncm: dhcp lease 192.168.88.2 -> ba:1f:3f:d0:9c:fe
I (1804) config: geoip loaded source=littlefs recovery=embedded v4=4134 v6=1293 storage=200704/4063232
I (51234) proxy: CONNECT DIRECT port=443 via=WIFI_STA
I (52524) proxy: CONNECT PROXY port=443 via=WIFI_STA src=10.0.0.167
I (53264) config: rules saved count=1
I (53444) proxy: HTTP DIRECT port=80 via=WIFI_STA
I (53524) proxy: CONNECT DIRECT port=443 via=WIFI_STA
I (54914) proxy: CONNECT PROXY port=443 via=WIFI_STA
I (55384) proxy: HTTP PROXY port=80 via=WIFI_STA src=10.0.0.167
I (55714) config: rules saved count=201
I (86594) post: /api/geoip len=69 raw='{"geoip_url": "http://192.168.88.2:18090/test.txt", "keep_url": true}'
I (90854) config: geoip HTTP 200 length=62
I (90874) config: geoip updated source=littlefs v4=2 v6=1 backup=1
I (14344) post: /api/geoip len=73 raw='{"geoip_url": "http://192.168.88.2:18090/geoip-cn.txt", "keep_url": true}'
I (14354) config: geoip HTTP 200 length=87367
I (16314) config: geoip updated source=littlefs v4=4134 v6=1293 backup=1
```
