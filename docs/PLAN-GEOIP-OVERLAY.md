# GEOIP Overlay 启动自愈与持久化（`fix/geoip-overlay`）

基线 `main @ f790b05`，分支 `fix/geoip-overlay`。配套设计见 [DESIGN-GEOIP-CN](DESIGN-GEOIP-CN.md) 与 [PLAN-GEOIP-CN](PLAN-GEOIP-CN.md)。

> **状态**：代码、主机单测（13 套件 / 162 项）与 ESP32-S3 固件构建已通过；**台架复验待执行（Pending）**（等待 `residual-retest` 释放 Windows 台架与单板后补测并回填实测记录）。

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
| `storage`（LittleFS `/www`） | `0x3E0000`（`4,063,232 B` / `3,968 KiB`） | `index.html` `61,810 B` + `app.js` `58,323 B` + `geoip.blob` `64,116 B` = `184,249 B`；原子写 `.tmp` 峰值 `248,365 B`（`~242.5 KiB`，**6.1%**） | `>3.6 MiB`（**>93%**；实板 `esp_littlefs_info` 精确读数待台架补填） |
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

## 台架复验（Pending）

> 当前 Windows 台架（`10.0.0.141`，单板 `COM6`/`COM3`）由 `residual-retest` worker 占用进行自重启复测；待协调者通知释放后按以下矩阵执行并回填实测输出：

- **T1（Tier 3 `storage` 重置自愈）**：`COM6@1200` → `COM3` 烧录 `0x20000`（`esp32_vpn.bin`）与 `0xC20000`（`storage.bin`），保留 `nvs`/`nodecache`；核对串口 `geoip loaded source=littlefs recovery=embedded v4=4134 v6=1293 storage=<used>/<total>` 与 `/api/status?audit=1` 13 项 `nvs.*` 全 `true`。
- **T2（Tier 1 正常重启零写盘）**：不刷 `storage.bin`，经 `esptool read_mac --after hard_reset` 复位；核对 `recovery=existing`、`source=littlefs`、`4134/1293`。
- **T3（门户展示）**：访问 `http://192.168.88.1/` 与 `/app.js` 核对显示 `GEOIP littlefs` 与 `littlefs 覆盖：4134 IPv4 + 1293 IPv6（共 5427）`。
- **T4（CN/非 CN 规则路由不回归）**：既有规则下百度 `DIRECT`、gstatic `PROXY`；临时写入 `GEOIP,CN,DIRECT\nMATCH,PROXY` 验证 CN 直连 / 非 CN 走代理，随后立即还原原规则并核对 `nvs.rules=true`。
- **T5（手动 `POST /api/geoip` 与 Tier 2 备份存活）**：`ftp://` 拒绝 422；本地 HTTP 服务 `192.168.88.2:18090` 推送 3-CIDR 测试文件（`keep_url: true`）→ `manual` / `2+1` / `backup=1`；仅重刷 `0xC20000`（`storage.bin`）重启 → `recovery=backup` / `2+1`；再以 `keep_url: true` 推送 `tools/geoip-cn.txt` 恢复 `4134/1293` 且 `geoip.url` 保持默认 URL。
- **T6（终态核对）**：`egress=wifi`、`egress_active=wifi`、`EspNat=0`、`ProxyOverride=<local>`、`proxy=online`、`geoip.source=littlefs`（`4134/1293`）、全部 13 项 `nvs.*` 为 `true`。
