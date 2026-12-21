# 封板记录 SEAL V1(2026-12-20)

固件 commit = **`306a0b2`**(main,origin 同步)。板子已烧同码固件;host 测试 13 套件 **166/0**;`idf.py build` rc=0。

## 固件指纹
- 板面 bin(AG worker 烧录,SHA-256):`1887f72db6179de2cfcf964fd069f72de41236f140c75b39947b2c9c96712612`,1,697,936 B。
- 协调者从 merged tree 重烧验证 bin(SHA-256):`9875070ae9369b73772ec21bb1733654c909c0dd200f5808a7dabbd2ecfc7c29`,同尺寸 1,697,936 B —— 字节差来自构建元数据(时间戳/路径),代码同码;复现以 commit 为准。
- 烧录偏移:app `0x20000`;storage `0xC20000`(4,063,232 B)未动。

## 封板时板面状态(Windows 台架,probe77–88 + worker A1–A25/F1–F7)
- egress = wifi / `wifi_only`;`geo_source=littlefs recovery=existing` v4=4134 v6=1293;`node_count=161`;`proxy=online`;wifi `state=up ssid=XX_Home_2.4G rssi≈-61 channel=1 phy_11n=true`。
- 全量覆盖矩阵绿:`docs/ACCEPTANCE-WINDOWS-COVERAGE.md`;门户/204/三站/4 路并发/上传/串口 queue_full=0 全绿。
- 分析关案:`docs/ANALYSIS-NODE-TLS-UPLOAD.md`(D07 无 bug = 路由名误读 + DNS 解析方差异;上传帽 = DIRECT 路窗口耦合)。

## 已知接受帽(记录在案,非缺口)
- 下载 ≈ 4.9 Mbps = USB NCM 链路帽(SPEED-ITEM-124,测量关案)。
- 上传高 RTT DIRECT ≈ 0.6–0.8 Mbps + 5 MiB 尾败 rc55;PROXY 低 RTT med ≈ 3.7 Mbps(ANALYSIS B 节)。

## future work(不阻塞封板)
- 上传 DIRECT 路:per-client-PCB WND 帽 或 opt-in fallback/url-test 组(ANALYSIS 候选)。
- 主人自测:linux 硬件格仍 open(mac 硬件格已于 2026-12-21 补完,见 `docs/ACCEPTANCE-MAC-COVERAGE.md`)。
- opportunistic:Edge 退出非预期重启的 reset reason(backlog 唯一未勾行)。
- 装饰:portal 断词换行、LVGL 打磨、ACCEPTANCE closure checklist。

## 封板后增量
- **V1.1** `www/index.html` 节点页排序 select 默认值 = `fast`(延迟↑升序,未测速节点垫底),并移除「默认顺序」选项(只剩 升序/降序/名称);www 走 `storage` 分区 littlefs image(`littlefs_create_partition_image(storage www …)`),**改 www 须烧 0xC20000**,只烧 0x20000 不生效——本次踩坑记录。storage 重烧后 geoip `recovery=backup` 自愈正常。

## 清理记录(2026-12-20 执行完毕)
- worker dispatch 全 release(cover 两条:ctx_52e3e3f4741e + follow-up ctx_bb55d62d280a stop+release)。
- `git worktree remove` cover worktree;已合分支删 7 条(baidu-proxy-hang-lan / coldstart-residual-retest / cover / dual-path-rtt-switch / flounder / geoip-overlay-restore / proxy-port-local-portal),仓库只剩 main。
- 台架 C:\Temp:删 11 个旧 bin(vpn/vpn48/vpnrev/vpnrssi/vpntick×3/vpnroute/b0_diag/b1_wnd128k/b2_snd23k);留 `final_analysis.bin`(板面同码)、`sto.bin`、`big10/big16`、`up1m.bin` 与探针 ps1。