# PLAN-USB-DRIVERLESS

> For agentic workers: REQUIRED SUB-SKILL superpowers:test-driven-development
> (host harness 覆盖 `usb_address_pair` 与 BOS / MS OS 2.0 描述符字节布局;真机枚举门 = `idf.py build` + 符号检查 + 三端 bench,见 Master Bench Checklist。)

**Goal:** 让板子在同一份固件下于 Windows 10 (1903+)/11、macOS、Linux ≥ 5.x 均免装第三方驱动枚举出 USB 以太网与 CDC-ACM 控制台,保持板端 `192.168.88.1/24` 与 lwIP dhcps 固定分配主机 `192.168.88.2/24`(无 router/DNS)不变。

**Architecture:** 回到单配置复合设备 `CDC-ACM (ITF 0..1) + CDC-NCM (ITF 2..3)`(`bNumConfigurations = 1`, `bDeviceClass/SubClass/Protocol = 0xEF/0x02/0x01`),不修改 `managed_components/`,在 `components/usb_gadget/` 内提供自定义 device descriptor(`bcdUSB = 0x0201`,独立 `idProduct = 0x4021`)、BOS descriptor(33 B,含 MS OS 2.0 Platform Capability)以及 `tud_descriptor_bos_cb` / `tud_vendor_control_xfer_cb` 返回 46 B MS OS 2.0 descriptor set,将 Compatible ID `WINNCM` 绑定到 Function Subset `bFirstInterface = 2`。保留 `7defe98` 引入的幂等 `start_usb_dhcps()` 与 `link_task()` 2 s 重试逻辑。

**Tech Stack:** ESP-IDF v5.5.6 / ESP32-S3 / `espressif/esp_tinyusb 2.4.0` / `espressif/tinyusb 0.21.0~6` / lwIP dhcps / `test/run.sh usb_gadget`。

## 三端驱动绑定矩阵

| OS | USB 类 / 辅助描述符 | 系统内置驱动 | 适配器名称 |
| --- | --- | --- | --- |
| Windows 10 (1903+) / 11 | CDC-NCM (`Class 02 / SubClass 0D`) + MS OS 2.0 `WINNCM` (`USB\MS_COMP_WINNCM`, `bcdUSB 0x0201`, `PID 0x4021`) | `usbncm.inf` / `UsbNcm.sys` | `UsbNcm Host Device` |
| macOS (10.10+, Intel / Apple Silicon) | CDC-NCM (`Class 02 / SubClass 0D`, 忽略 BOS 内 MS 平台 UUID) | `AppleUSBNCM` (`AppleUSBCDCACM` 管串口) | `en*` |
| Linux (≥ 5.x) | CDC-NCM (`Class 02 / SubClass 0D`, 忽略 BOS 内 MS 平台 UUID) | `cdc_ncm` (`cdc_acm` 管串口) | `usb0` / `enx*` |

> `espressif/tinyusb 0.21.0~6` 的 `ncm_device.c:170-189` 已包含 Windows KB5124008(2026-09)所需的 `wNdbInDivisor = 4`、`wNdbOutDivisor = 4` 修复,避免 `UsbNcm.sys` 报 Code 10。

## 方案取舍记录(为何放弃备选方案)

1. **方案 (a) 单配置 CDC-ACM + RNDIS(`7defe98`)——放弃:** Windows 与 Linux(6.x 已标记弃用)可绑定 RNDIS,但 **macOS 从未内置 RNDIS 驱动**(第三方 HoRNDIS kext 已停更且在现代 macOS / Apple Silicon 受阻),macOS 零网卡。
2. **方案 (b) 单配置 CDC-ACM + RNDIS + ECM——不可行:**
   - **ESP32-S3 硬件限制**: `dwc2_esp32.h:60` 标注 `.ep_count = 7, .ep_in_count = 5`(含 EP0 IN,非 EP0 IN 最多 4 个)。CDC-ACM(2 IN) + RNDIS(2 IN) + ECM(2 IN) + EP0(1 IN) = **7 IN > 5**。
   - **TinyUSB 软件限制**: `ecm_rndis_device.c:80,142` 使用单例 `static netd_interface_t _netd_itf`,第二个网络接口打开时直接 `TU_ASSERT(0 == _netd_itf.ep_notif, 0)`。
3. **方案 (c) 双配置(Config 1 = CDC + RNDIS, Config 2 = CDC + ECM)——放弃:**
   - **Windows `usbccgp.sys`**: 微软文档要求 `bNumConfigurations == 1` 才会赋 `USB\COMPOSITE` 并加载 `usbccgp.sys`;双配置会破坏复合枚举(TinyUSB `net_lwip_webserver` 仅因无 CDC-ACM 才能用双配置)。
   - **macOS `AppleUSBHostCompositeDevice`**: 会拒绝或误处理多配置复合设备(`0xe00002ed`),或因 Config 1 命中 CDC-ACM 而锁定。
   - **`esp_tinyusb` 封装限制**: `descriptors_control.c:79` 的强符号 `tud_descriptor_configuration_cb(index)` 忽略 `index`,仅支持单配置。
4. **方案 (d) 裸 CDC-NCM 无 MS OS 2.0(PR #1 `100ab77`)——放弃:** `esp_tinyusb` 默认 `descriptor_dev_default` 为 `bcdUSB = 0x0200`、无 BOS / MS OS 2.0 `WINNCM` 且复用 `idProduct = 0x4001`(与仅 CDC 冲突),Windows 10/受影响 Windows 11 无法自动绑定 `usbncm.inf` → **Code 28**(台架已复现)。
5. **选定方案:单配置 CDC-ACM + CDC-NCM + BOS + MS OS 2.0 `WINNCM`:** 同时满足三端免驱、ESP32-S3 端点预算、单配置复合规范、`managed_components/` 零补丁,并恢复 NTB 聚合(保留 6400 B NTB)。

## File Structure

| 文件 | 改动 |
| --- | --- |
| `sdkconfig.defaults` | `CONFIG_TINYUSB_NET_MODE_ECM_RNDIS=y` → `CONFIG_TINYUSB_NET_MODE_NCM=y`(保留 6400 B NTB) |
| `components/usb_gadget/CMakeLists.txt` | 移除 ECM/RNDIS 专用 `tinyusb_net.c` 编译注入 |
| `components/usb_gadget/tusb_conf.h` | 收紧编译期守卫:`CFG_TUD_NCM == 1 && CFG_TUD_CDC == 1 && CFG_TUD_MSC == 0 && CFG_TUD_MTP == 0`,保证 ITF 0..1=CDC、2..3=NCM |
| `components/usb_gadget/usb_msos20.h` | 纯 C 定义 `0x0201`、`PID 0x4021`、33 B BOS 与 46 B MS OS 2.0 (`WINNCM`, `bFirstInterface = 2`) |
| `components/usb_gadget/usb_gadget.c` | 移除 RNDIS 全局与描述符;提供 `usb_desc_device`、`tud_descriptor_bos_cb`、`tud_vendor_control_xfer_cb`;保留幂等 `start_usb_dhcps()` 与 2 s 重试 |
| `test/usb_gadget/test.c` | 新增 BOS 与 MS OS 2.0 字节布局单元测试(共 3 例,全套 13/126) |
| `docs/HOST-SETUP.md` | 更新三端免驱与 Windows `UsbNcm Host Device` / 旧版 Win10 手动绑定说明 |
| `README.md`, `docs/readme/README.zh-CN.md` | 更新 USB 形态描述与测试总数 `124` → `126` |

## Global Constraints

- 板端固定 `192.168.88.1/24`、网关 `192.168.88.2`;dhcps 池钉死 `.2-.2` 且 offer 不含 router/DNS。
- 保留 `TAG = "usbncm"` 与 `eth.if_key = "USB_NCM"`,不破坏审计与日志检索。
- 不修改 `managed_components/`,不提交 `sdkconfig`,不执行 `idf.py fullclean`。
- host 基线 13 套件只增不减(124 → 126);`idf.py build` 通过。

## Review Focus

1. **Windows 缓存规避:** 默认 `PID 0x4001` 可能已在台架 Windows 上缓存 Code 28 DevNode;改为 `0x4021`(对应 TinyUSB `CDC | NET` 位图)促使重新拉取 BOS 与 MS OS 2.0。
2. **MS OS 2.0 `bConfigurationValue` 语义:** Windows 按 0-based 配置索引解析,单配置必须填 `0x00`(即便标准 USB `bConfigurationValue` 为 `1`)。
3. **接口号耦合:** `bFirstInterface = 2` 依赖 `esp_tinyusb` 默认布局(CDC 0..1、NCM 2..3),已通过 `tusb_conf.h` 禁掉 MSC/MTP 强约束。
4. **旧版 Windows 10 兜底:** 若个别精简/旧版 Win10 未自动绑定,设备管理器手动选 `网络适配器 → Microsoft → UsbNcm Host Device` 即可(仍为系统内置驱动,零下载)。
5. **KB5124008 回归:** 确认依赖锁版本为 `espressif/tinyusb 0.21.0~6`(含 `wNdbInDivisor/wNdbOutDivisor = 4`)。

## Tasks

- [x] T1 切回 `CONFIG_TINYUSB_NET_MODE_NCM=y`,清理 `CMakeLists.txt` 并收紧 `tusb_conf.h`。
- [x] T2 新增纯 C `usb_msos20.h`,在 `usb_gadget.c` 挂载 `usb_desc_device`、`tud_descriptor_bos_cb` 与 `tud_vendor_control_xfer_cb`。
- [x] T3 扩展 `test/usb_gadget/test.c`,覆盖 BOS 与 MS OS 2.0 线格式断言。
- [x] T4 验证 `bash test/run.sh` (13/126)、`idf.py build` 与 ELF 强符号检查。
- [x] T5 更新 `docs/HOST-SETUP.md`、`README.md`、`docs/readme/README.zh-CN.md`,提交并开 PR。
- [ ] T6 主人真机复验(Windows/macOS/Linux 三端)。

## Master Bench Checklist

烧录(macOS 参考端口,实际按 `ls /dev/cu.usbmodem*` 替换):
```sh
stty -f /dev/cu.usbmodem1234561 1200   # 触发切回 ROM 下载模式,端口重命名为下载口(如 /dev/cu.usbmodem14301)
/tmp/espflash/bin/esptool --chip esp32s3 -p /dev/cu.usbmodem14301 write_flash 0x20000 build/esp32_vpn.bin
# 复位后端口切回 CDC 控制台(如 /dev/cu.usbmodem1234561)
```

- **Windows 10/11**:设备管理器「网络适配器」下出现 `UsbNcm Host Device`(无黄色感叹号、无 Code 28/Code 10),运行 `ipconfig` 确认获得 `192.168.88.2`(无默认网关/DNS),运行 `curl.exe http://192.168.88.1/` 返回 HTTP 200;拔插后仍重得 `.2`。
- **macOS**:确认新 `en*`,运行 `ipconfig getifaddr <en*>` 输出 `192.168.88.2`,`ping -c 3 192.168.88.1` 通,`curl -i http://192.168.88.1/` 返回 HTTP 200。
- **Linux**:运行 `ip -br a` 见 `usb0` 或 `enx*` 为 `192.168.88.2/24`,`ping -c 3 192.168.88.1` 通,`curl -i http://192.168.88.1/` 返回 HTTP 200。
