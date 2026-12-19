# PLAN-USB-DHCP

> For agentic workers: REQUIRED SUB-SKILL superpowers:test-driven-development
> (host harness 不 mock esp_netif——`test/usb_gadget/test.c` 只测 `usb_address_pair`;TDD 门 = build + 真机观测,见 Task 3。house 先例:AP-KEY T1 走查注记。)

**Goal:** USB NCM 网口跑 lwIP DHCP server,把 `192.168.88.2` 自动发给主机(offer 不带 router/DNS),Windows/macOS/Linux 插上即用;板子自身 `192.168.88.1` 与网关 `.2` 不变。

**Architecture:** 纯 `usb_gadget.c` 改动。`usb_gadget_start()` 内 `esp_netif_start_api(s_usb)` 之后(`esp_netif_dhcps_start_api` 检查 `netif_is_up`,否则静默不启动)追加三条 `esp_netif_dhcps_option` + `esp_netif_dhcps_start(s_usb)`:① `ESP_NETIF_ROUTER_SOLICITATION_ADDRESS`=0、② `ESP_NETIF_DOMAIN_NAME_SERVER`=0(清 `OFFER_ROUTER`/`OFFER_DNS` 位,默认 `0xFF`;防主机默认路由指到 USB 抢出口,DNS 留主机自己 WAN);③ `ESP_NETIF_REQUESTED_IP_ADDRESS` = `dhcps_lease_t{enable, start=.2, end=.2}` 把池钉死(IDF 校验:同网段、不含服务器 IP `.1`、≤`DHCPS_MAX_LEASE`)。与 `config_web.c` `start_ap()`(@470-486,AP 段 192.168.4.x)同一 API 族,两个 dhcps 实例各绑各的 netif,互不干扰。文档侧 HOST-SETUP.md 手动 IP 节降为 fallback + README 改口。

**Tech Stack:** ESP-IDF v5.5.6 / lwIP dhcps(`components/lwip/apps/dhcpserver/`)/ esp_netif option API。

**Spec:** 主人 2026-12-19 拍板「板子 = DHCP server」(方案 1)+ 会话内确认的四步设计。

## File Structure

| 文件 | 改动 |
|---|---|
| `components/usb_gadget/usb_gadget.c` | `usb_gadget_start()` 在 `esp_netif_start_api` 后加 dhcps option×3 + start |
| `docs/HOST-SETUP.md` | 顶部新增「USB 链路 DHCP(默认)」节;三系统手动 IP 节降为 fallback;补 ICS 共存说明 |
| `README.md` | USB 节 "no DHCP" 改为「板子经 DHCP 发主机 .2(offer 无 router/DNS),手动静态仍可用」 |

## Global Constraints

- 板子地址不变:`USB_IP` 192.168.88.1、`USB_GATEWAY` 192.168.88.2(`usb_gadget.h`)。
- offer 不带 router、不带 DNS;池钉死 `.2–.2`(板子网关写死 `.2`,发别的主机出公网就断)。
- 向后兼容:主机手动静态地址优先(offer 被忽略);文档手动节不删只降级。
- host 基线 13 套件 / 124 断言只增不减;`idf.py build` 通过。
- LCD/telemetry/审计不动(USB IP 行已有,`usb_gadget_ip()`)。

## Review Focus

1. option/start 必须在 `esp_netif_start_api(s_usb)` **之后**——`esp_netif_dhcps_start_api` 在 `!netif_is_up` 时静默跳过(返回 ESP_OK 但没启动)。
2. 字节序:`dhcps_lease_t` 用 `IP4_ADDR`(网络序,与 IDF 校验的 `htonl` 比较一致);真机 offer 应落在 `.2`。
3. 失败非致命:rc != ESP_OK → `ESP_LOGW`,板子照旧静态工作(降级不崩)。
4. ICS 双 DHCP:Windows ICS 把主机适配器强设 `137.1` → `.1` 又不可达;文档须写「关 ICS + 手动 NAT,或接受 137.x」。
5. 拔插:NCM MAC 板子派生(`usb_address_pair`,跨主机稳定),租约表按 MAC 键控 → 同一主机重插应回 `.2`;Task 3 拔插验证。

### Task 1: 固件 — NCM netif 起 dhcps

**Files:** Modify `components/usb_gadget/usb_gadget.c`

**Interfaces:**
- Consumes:`usb_gadget_start()` 内已创建的 `s_usb` netif。
- Produces:NCM netif 带 dhcps 运行(行为改动,无新对外 API;`usb_gadget_ip()`/`usb_gadget_up()` 签名不变)。

- [ ] T1 走查:host harness 不 mock esp_netif → 代码走查注记(先例 AP-KEY T1);门 = build + Task 3 真机。
- [ ] T1 实施:`esp_netif_start_api(s_usb)` 之后追加:

```c
uint8_t offer_off = 0;
esp_netif_dhcps_option(s_usb, ESP_NETIF_OP_SET, ESP_NETIF_ROUTER_SOLICITATION_ADDRESS, &offer_off, sizeof(offer_off));
esp_netif_dhcps_option(s_usb, ESP_NETIF_OP_SET, ESP_NETIF_DOMAIN_NAME_SERVER, &offer_off, sizeof(offer_off));
dhcps_lease_t lease = { .enable = true };
IP4_ADDR(&lease.start_ip, 192, 168, 88, 2);
IP4_ADDR(&lease.end_ip, 192, 168, 88, 2);
esp_err_t rc = esp_netif_dhcps_option(s_usb, ESP_NETIF_OP_SET, ESP_NETIF_REQUESTED_IP_ADDRESS, &lease, sizeof(lease));
if (rc == ESP_OK) {
    rc = esp_netif_dhcps_start(s_usb);
}
if (rc != ESP_OK) {
    ESP_LOGW(TAG, "usb dhcps start failed: %s", esp_err_to_name(rc));
}
```

- [ ] T1 回归:`test/run.sh` 全套计数不降 + `idf.py build` 通过。
- [ ] T1 commit:`feat(usb): serve DHCP .2 to host on NCM link`(path-scoped)。

**Proves:** 插上任意主机自动得 `.2`;板子拓扑不变。

### Task 2: 文档 — HOST-SETUP.md + README

**Files:** Modify `docs/HOST-SETUP.md`, `README.md`

- [ ] T2 HOST-SETUP:Windows/macOS/Linux 三节顶部加「USB 链路 DHCP(默认)」:插上即用(Windows:Remote NDIS 适配器自动得 `.2`;macOS:`en*` 得 `.2`;Linux 同理),手动静态降为 fallback;补 ICS 共存说明(Review Focus 4)。
- [ ] T2 README:USB 节 "no DHCP" 改为「板子经 DHCP 发主机 `192.168.88.2`(offer 无 router/DNS);手动静态仍可用」。
- [ ] T2 commit:`docs: USB NCM DHCP`(path-scoped)。

**Proves:** 三系统文档与新行为一致;fallback 路径不丢。

### Task 3: 真机复验(主人 bench;worker 备 checklist)

- [ ] T3 Windows:烧录 → 插上 → `ipconfig` 见 Remote NDIS = `192.168.88.2`(自动);开 `http://192.168.88.1/`;拔插重得 `.2`;板子出公网(主机 NAT 配好时)可用。
- [ ] T3 Mac:`ifconfig en*` = `.2`;`ping -c 3 192.168.88.1`。
- [ ] T3 回归:host 套件计数 + LCD USB IP 行如常。
- [ ] T3 记录:PR body + daily log。

**Proves:** 真机与文档一致;拔插稳定;无回归。