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

- ✅ tested / 已测试
- ❓ untested / 未测试
- ❌ not yet implemented due to the lack of compatible devices / 我没有找到兼容设备，暂未实现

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
