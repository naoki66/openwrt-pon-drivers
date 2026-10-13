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
| GPON | ❓ |
| XG-PON | ✅️ |
| XGS-PON | ❓ |
| EPON 1G/1G | ❓ |
| 10G-EPON 10G/1G | ✅️ |
| 10G-EPON 10G/10G | ❓ |
| IGMP/MLD snooping | ⬜ |

- ✅ tested / 已测试
- ❓ untested / 未测试
- ❌ not yet implemented due to the lack of compatible devices / 我没有找到兼容设备，暂未实现
- ⬜ not implemented / 未实现（无参考设备限制，属功能缺口）

IGMP/MLD snooping 已完成初步移植（`airoha-xpon-igmp.c`）：IGMPv1/v2/v3 +
MLDv1/v2 报文解析、RCU 转发表、leave/aging 定时器、白名单 ACL 框架、
netfilter PRE_ROUTING 钩子、genl 配置面。硬件卸载通过 AN7581 PPE 的
`airoha_ppe_mc_update` API（`airoha_ppe_compat.h`），替代 SDK 的 MTK HNAT foe
+ RTL8372n DAL。未编译、未真机验证；preview/rate-limit/MVLAN VLAN 翻译等
SDK 高级功能尚未移植。

Notes / 备注:

- EPON 1G/1G: the code path is complete (mode table, PCS `WAN_SEL=8`, frontend,
  and the `airoha-xpon-epon.c` 1G branches); only a 1G-EPON OLT is missing for
  on-hardware verification.
  EPON 1G/1G 代码路径已完整（模式表、PCS、前端、epon.c 1G 分支均在位），
  缺 1G-EPON OLT 真机验证。
- GPON: the G.984 activation path is implemented in `airoha-xpon-gpon.c` (MAC
  bring-up, O1-O7 PLOAM state machine, T-CONT/GEM tables, AES-128 key
  exchange, hardware Dying Gasp) against the vendor reference
  `airoha_sdk xpon_1g` (EN7581). Not yet verified on hardware; the PLoam
  password still reports zeros because the kernel identity has no password
  attribute yet.
  GPON 已实现 G.984 激活路径（MAC 启动、O1-O7 PLOAM 状态机、T-CONT/GEM 表、
  AES-128 密钥交换、硬件 Dying Gasp），参考厂商 `xpon_1g`（EN7581）；
  尚未真机验证；PLoam 口令因内核 identity 暂无口令属性而先报零。
