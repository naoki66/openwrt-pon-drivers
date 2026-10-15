# WIP Airoha PON kernel drivers

PON MAC and optical frontend drivers for Airoha AN7581/AN7583.

Airoha AN7581/AN7583 的 PON MAC 与光前端驱动。

Work in progress. APIs may change substantially.

开发中，API 可能发生大幅变更。

## Optical frontends / 光前端

| Device / 器件 | Driver / 驱动 |
| --- | --- |
| EN7572 | `airoha-en7572` |
| GN28L95 | `airoha-paged-bosa` |
| UX3363 | `airoha-paged-bosa` |

## Protocols / 协议

| Mode / 模式 | Status / 状态 |
| --- | --- |
| GPON 2.5G/1.25G | 🚫 masked |
| XG-PON | ✅️ |
| XGS-PON | ✅️ |
| EPON 1G/1G | 🚫 masked |
| 10G-EPON 10G/1G | ✅️ |
| 10G-EPON 10G/10G | ❓ |
| IGMP/MLD snooping | ⬜ |

- ✅ tested / 已测试
- ❓ untested / 未测试
- ❌ not yet implemented due to the lack of compatible devices / 我没有找到兼容设备，暂未实现
- ⬜ not implemented / 未实现（无参考设备限制，属功能缺口）
- 🚫 masked = kept in the source but not selectable (netlink `SET_LINE`, the
  DTS `airoha,default-line-mode` and the `xpon.mode` bootarg all refuse it) /
  源码保留但不可选用

IGMP/MLD snooping 已完成初步移植（`airoha-xpon-igmp.c`）：IGMPv1/v2/v3 +
MLDv1/v2 报文解析、RCU 转发表、leave/aging 定时器、白名单 ACL 框架、
netfilter PRE_ROUTING 钩子、genl 配置面。硬件卸载通过 AN7581 PPE 的
`airoha_ppe_mc_update` API（`airoha_ppe_compat.h`），替代 SDK 的 MTK HNAT foe
+ RTL8372n DAL。未编译、未真机验证；preview/rate-limit/MVLAN VLAN 翻译等
SDK 高级功能尚未移植。

Notes / 备注:

- Masked line modes / 已屏蔽的线路模式: this branch ships without the two
  1G-class modes. `gpon` stops at O1 because the GEPON receive engine is never
  started in GPON mode, and `epon-1g` bring-up is the path that used to reset
  the whole board, so neither is offered to `uci`/netlink any more. The code
  stays in the tree; the full line-mode set is archived on the `keep-gpon-epon`
  branch.
  本分支不提供这两种 1G 档模式：`gpon`（GPON 2.5G/1.25G）因 GEPON 接收引擎未启动而停在 O1，
  `epon-1g`（EPON 1G/1G）的上电路径曾导致整机复位，因此不再对 `uci`/netlink 开放。
  代码保留在仓库中，屏蔽前的完整模式集存档于 `keep-gpon-epon` 分支。
- EPON 1G/1G (masked here): the code path is complete (mode table, PCS
  `WAN_SEL=8`, frontend, and the `airoha-xpon-epon.c` 1G branches); only a
  1G-EPON OLT is missing for on-hardware verification.
  EPON 1G/1G 代码路径已完整（模式表、PCS、前端、epon.c 1G 分支均在位），
  缺 1G-EPON OLT 真机验证。
- GPON (masked here): the G.984 activation path is implemented in
  `airoha-xpon-gpon.c` (MAC bring-up, O1-O7 PLOAM state machine, T-CONT/GEM
  tables, AES-128 key exchange, hardware Dying Gasp) against the vendor
  reference `airoha_sdk xpon_1g` (EN7581). Not yet verified on hardware; the
  PLoam password still reports zeros because the kernel identity has no
  password attribute yet.
  GPON 已实现 G.984 激活路径（MAC 启动、O1-O7 PLOAM 状态机、T-CONT/GEM 表、
  AES-128 密钥交换、硬件 Dying Gasp），参考厂商 `xpon_1g`（EN7581）；
  尚未真机验证；PLoam 口令因内核 identity 暂无口令属性而先报零。
- XGS-PON: verified on hardware — the ONU reaches O5, completes
  Request_Registration, and maps data paths against an XGS-PON OLT.
  Activation previously stalled in O3 because several G.987.3-layer timing
  constants that the vendor selects by `sysPonMode` were still at their
  XG-PON values: the XGTC response time (`0x551` vs `0x1600`), the
  equalization delay (XGS-PON needs `EqD << 2` because EqD counts upstream
  bit periods), and a driver-invented cap that rejected profile overhead
  fields above eight even though both wire fields are four bits wide.
  The mode is selected by `airoha,default-line-mode` / netlink
  (`active_mode`); the U-Boot `onu_type` bootarg is not used.
  XGS-PON 已真机验证：对接 XGS-PON OLT 可达 O5、完成 Request_Registration
  并建立数据通道。此前卡在 O3，原因是厂商按 `sysPonMode` 分叉的若干
  G.987.3 层时序常量仍停留在 XG-PON 取值——XGTC 响应时间（`0x551` 对
  `0x1600`）、均衡时延（EqD 以上行比特周期计数，XGS-PON 需 `<< 2`），
  以及一处拒绝长度大于 8 的 profile 开销字段的自造上限（该字段本身是
  4 bits、值域 0–15）。模式由 `airoha,default-line-mode` / netlink 的
  `active_mode` 决定，不使用 U-Boot `onu_type` bootarg。
