# GPON 1G 接收引擎寄存器与位定义调研（为后续实验做准备）

范围：AN7581 GEPON 数字 PHY（`0x1faf0000`）里 GPON/EPON 1G 的接收与 PSync 子块，
重点是 `0x294 PHYRX_RESET`、`0x2dc PSYNC_DET_ALIGN_PHASE`、`0x4b0 CID_LENGTH_SEL`。
所有结论标注 SDK 出处（`文件:行号`），无出处的一律标「待证实」。

## 1. 结论速览

1. **这三个寄存器在 SDK 里没有任何位/MASK/OFFSET 定义，只有地址宏。**
   在 `D:\GitData\airoha_sdk` 全库检索 `PHYRX_RESET` / `PSYNC_DET_ALIGN_PHASE` / `CID_LENGTH_SEL`
   只命中地址宏与「名字+地址」dump 表，没有任何 `_MASK` / `_OFFSET` / `(1<<n)`。
   同一头文件里**别的**寄存器有位定义（见第 3 节），可见这是厂商没写全，不是检索方法问题。
2. 因此**不能盲写**这三个寄存器：位语义未定义，写错的代价是 APB 事务不完成 → CPU 卡死 → WDT 整机复位
   （历史现象：EPON 1G 一设置就整片重启）。
3. 现在能拿到的、有出处的位定义都在**同块邻近寄存器**上（第 3 节），足以支撑一轮「读取 + 少量低位试探」的实验。
4. 真机两模式实测（第 4 节）：这几个寄存器在 GPON 与 XG-PON 下**读数完全相同**，
   且 `0x294/0x29c/0x2dc/0x308/0x310/0x318` 全为 0、`0x4b0 = 3`。
   ⇒ 它们是「GPON 档从未被单独配置」的**佐证**，但**不等于**「引擎没启动」——
   XG-PON 不经过这块，0 值在那里是正常的；要判定必须拿 GPON 模式的原厂参照 dump（第 6.1 节）。

## 2. 地址宏定义位置（无位定义）

| 寄存器 | EN7581 宏（`private/xpon_phy_10g/inc/en7581_reg.h`） | XEPON_1G 镜像 | 老表（`en7580_reg.h`） |
| --- | --- | --- | --- |
| `0x294 PHYRX_RESET` | `:116` `EN7581_GEPON_CSR_PHYRX_RESET` | `:837` | `:105` / `:815` |
| `0x29C PHYRX_EPON_SYNC_STATUS` | `:118` | `:839` | `:107` / `:817` |
| `0x2DC PSYNC_DET_ALIGN_PHASE` | `:128` | `:849` | `:117` / `:827` |
| `0x308 PSYNC_DET_TINMEOUT`（原文拼写） | `:139` | `:860` | `:128` / `:838` |
| `0x310 FOUND_PSYNC_TIMER` | `:141` | `:862` | `:130` / `:840` |
| `0x318 PSYNC_DET_CNT` | `:143` | `:864` | `:132` / `:842` |
| `0x4B0 CID_LENGTH_SEL` | `:168` | `:889` | `:157` / `:867` |

基址 `REG_BASE_GEPON_CSR = 0x1FAF0000`（`en7581_reg.h:76`），与 `REG_BASE_XGPON_PHY = 0x1FAF0000`（`:376`）
是**同一物理块的两种视图**；`en7583_reg.h:98/110/121/123/125/150` 直接引用 `EN7581_*` 宏 ⇒ AN7583 同块同布局。
`src/en7580.c:224-276`、`inc/en7581_reg.h:2323-2375` 是「序号 + 名字 + 地址 + 0 + 0」的 dump 表，
**末两列（可能就是位域位）全表恒为 0** ⇒ 不能当位定义用。

同一批偏移在 PMA 侧另有一套名字（`linux/arch/arm64/mach-econet/sgmii/sgmii_reg_pon.h`，
`bbu_sgmii/` 与 `arch/arm/` 各一份内容相同）：
`:118 PHYRX_RESET_ADDR`、`:119 PHYRX_EPON_CNT_CTL_ADDR`、`:120 PHYRX_EPON_SYNC_STATUS_ADDR`、
`:130 PSYNC_DET_ALIGN_PHASE_ADDR`、`:160 CID_LENGTH_SEL_ADDR`（基址 `PON_CSR_PMA_BASE`）。
该头只被 `sgmii_cmd.c:12`、`ecnt_pon_hsgmii.c:48` include，**这三个宏在代码里从未被引用** ⇒ 无行为可反推。

## 3. 同块内**有**定义的位（可直接依赖）

出处全部是 `private/xpon_phy_10g/inc/en7581_reg.h`（GEPON 行号 / XEPON_1G 镜像行号）：

| 寄存器 | 位 | 含义 |
| --- | --- | --- |
| `0x108 PHYSET3` | `:279` bit31 `PLL_RST`、`:281` bit29 `LOS_RST`、`:283` bit28 `PHY_RST`、`:285` bit27 `SOFTWARE_RST`、`:287` bit27 `PHY_COUNT_RST` | 复位控制（**注意 bit27 两名同值**） |
| `0x104 PHYSET2` | `:355` bit0 `FW_RDY_EN`、`:356` 掩码 `0xfffffffe` | PHY 固件 ready |
| `0x110 PHYSET5` | `:360` `DIG_BIT_DELAY` offset19 掩码 `0xff87ffff`、`:364` `BIT_DELAY_LEN` 掩码 `0xf8`、`:365` `ANA_BIT_DELAY` offset24 掩码 `0xf8ffffff`、`:366` bit23 `TX_BIT_DEL_SEL` | 位延时 |
| `0x124 PHYSET10` | `:372` bit31 `GPON_MODE` | **模式位：GPON=1 / EPON=0** |
| `0x130 PHYSTA1` | `:289` `PHYRDY` offset18、`:291` 期望状态 `0x06`、`:293` 掩码 `0x07` | 1G 接收 ready |
| `0x138 XPON_SETTING` | `:205` bit8 `TX_DLY_EN`、`:207` bit6 `TRANS_RX_SD_INV`、`:208` bit5 `TRANS_TX_FAULT_INV`、`:209` bit4 `TRANS_TX_SD_INV`、`:217` `BURST_EN_INV`=0x80 | 光模块信号极性 / 突发 |
| `0x21C PHYRX_STATUS` | `:213` `SYNC_STATUS`=`0xf`、`:214` `SYNC_OK`=`0xa` | **下行同步状态（低 4 位；0xa=已同步）** |
| `0x230 XP_ERRCNT_EN` | `:258-264` bit0 ERRNT、bit1 BIP、bit2 FM + 掩码 `0xfffffff8` | 计数使能 |
| `0x234 XP_ERRCNT_CTL` | `:267-272` bit0/1 ERRNT latch/clr、bit2/3 BIP、bit4/5 FM | 计数 latch/清零 |
| `0x268 FECDEC_CTL` | 只作 0/1 使用（`src/en7581.c:1198,1903,1928`） | 下行 FEC 解码开关 |
| `0x400 GPON_PREAMBLE` | `:336` `GUARD_BIT_NUM` 掩码 `0xffffff00`、`:338` `PRE_T1` offset8、`:340` `PRE_T2` offset16、`:342` `PRE_T3_PAT` offset24、`:343` `T3_O4_PRE`、`:345` `T3_O5_PRE` offset8、`:347` `EXT_BUR_MODE` offset16、`:350` `OPER_RANG` offset17 掩码 `0xfff9ffff`、`:352` `DIS_SCRAM` offset24 | **上行**突发前导/参数 |
| `0x404 GPON_DELIMITER_GUARD` | `:322` `DELIM_PAT_LEN_MASK`=`0xff000000`、`:323` `GUARD_PAT_OFFSET`=24 ⇒ `[23:0]`=delimiter 图案、`[31:24]`=guard time | **上行**突发分隔/保护 |
| `0x408 GPON_EXTENDED_PREAMBLE` | `:332` 长度选择掩码 `0xfe`、`:334` offset19 掩码 `0xfff7ffff` | 扩展前导 |
| `0x5E0 XPON_STA` | `:276` bit0 `LOS` | 光模块 LOS 状态 |
| `0x5F0/0x5F4/0x5F8 XPON_INT_EN/CLR/STA` | `:222-255` bit0 LOS、bit1 LOF、bit2 TRANS_FAULT、bit3 TRANS、bit4 TRANS_SD_FAIL、bit5 PHYRDY、bit6 ILLEGAL、bit7 I2CM_IRQ、bit8 NO_LOS、bit9 RX_SD | 中断 |
| PMA | `:979` `EN7581_XPON_PMA_PHYRDY_INT`=`(1<<16)`、`:980` `FBCK_LOCK`=`1` | PMA 层 ready |
| `0x1fa8b450` | `:1273` `EN7581_XPON_PMA_PON_CK_SET` | PHY-D 时钟门控（厂商复位时写 0） |

XG/XGS 侧对照（`en7581_reg.h:378-438`）：`0xA0C XG_PHY_RST_N`、`0xB1C DBG_RX_SYNC_ST`（本工程 GPON 同步判据曾用）、
`0xB4C SFP_STA`（bit0 LOS）、`0xB54 XG_PHY_STA`（bit0 PHYA_READY）。
速率/模式枚举：`inc/en7581_pma.h:22-40`（`fm_Async_GPON=0`、`fm_Sync_GPON=99`、`scu_Async_GPON=1`、`scu_Sync_GPON=7`）、
`:67-69` `FIRST_PLUG_IN/PLUG_IN/PLUG_OUT`。

## 4. 真机实测（2026-10-15，纯 GPON 口 vs XG-PON 口，同一驱动）

| 地址 | 名称 | GPON | XG-PON |
| --- | --- | --- | --- |
| `0x1faf0294` | PHYRX_RESET | `0` | `0` |
| `0x1faf029c` | PHYRX_EPON_SYNC_STATUS | `0` | `0` |
| `0x1faf02dc` | PSYNC_DET_ALIGN_PHASE | `0` | `0` |
| `0x1faf0308` | PSYNC_DET_TINMEOUT | `0` | `0` |
| `0x1faf0310` | FOUND_PSYNC_TIMER | `0` | `0` |
| `0x1faf0318` | PSYNC_DET_CNT | `0` | `0` |
| `0x1faf04b0` | CID_LENGTH_SEL | `3` | `3` |
| `0x1faf0218/0220` | PHYRX_TEST_CTL / MISC_TRIG | `0` / `0` | `0` / `0` |
| `0x1faf020c` | GPON_PSYNC_CTL | `0x29` | `0x29` |
| `0x1faf0210` | GPON_INDENT_CTL | `0x1324` | `0x1324` |
| `0x1faf021c` | PHYRX_STATUS（低 4 位 = `1`，`0xa` 才是同步） | `0x401` | `0x401` |
| `0x1faf0130` | PHYSTA1（`[20:18]`=PHYRDY 码） | `0x01000000`（码 0） | `0x01080000`（码 2） |
| `0x1faf0104` | PHYSET2 | `0x3c00` | — |
| `0x1faf0110` | PHYSET5 | `0xe004` | — |
| `0x1faf0124` | PHYSET10 | `0xff000000`（bit31=1 ⇒ GPON 模式位已置） | `0xff000000` |
| `0x1faf0b54` | XG_PHY_STA（PHYA_READY） | `0` | `1` |
| `0x1faf0b4c` | SFP_STA | `9` | `0` |
| `0x1faf0a04` | XG_PON_RX_SYNC_CTRL | `0x00030002` | `0x00030102` |
| `0x1faf0a0c` | XG_PHY_RST_N | `3` | `3` |
| `0x1faf0a84` | XPON PHY DBG_CTRL | `0x310` | `0x310` |

## 5. 厂商代码里「GPON 起步路径」到底做了什么（源码实证）

`private/xpon_phy_10g` 就是设备上那个 strip 过的 `phy_10g.ko` 的源码，按 GPON 模式逐段查：

- `en7581_gepon_phy_dev_init()`（`src/en7581.c:1135-1229`）只做：
  IOMUX 切 XPON（`:1146-1148`）、清 `PBUS_CTRL` 禁止位（`:1166-1168`）、GPIO share 清 `LED1_MODE`（`:1170-1172`）、
  `PHYSET10` 按模式写 `GPON_MODE` bit31（`:1186-1213`）、把 GPON guard/delimiter 默认值**只写进变量**
  `gpPhyPriv->phyGuardBitDelm = 0xAAAB5983`（`:1219`，紧跟的寄存器写被注释掉 `:1220`）、`phy_fw_ready(PHY_DISABLE)`（`:1225`）。
  **不碰** `0x294/0x2dc/0x4b0`，也不碰 `0x400/0x404/0x408`。
- `en7581_gepon_pon_phy_reset()`（`:1020-1072`）= 关 PHY-D 时钟（`0x1fa8b450=0`）→ 临时 `WAN_SEL=0x11` →
  关 PHY-A 时钟 → `SCU 0x830` bit0 置 1 再清 0 → 恢复 `WAN_SEL`。
- `PON_SET_PHY_START` → `xpon_phy_start()`（`src/phy_init.c:1041-1119`）**只有 IRQ/timer 与中断配置**；
  `PON_SET_PHY_STOP` → `xpon_phy_stop()`（`:1121+`）只关中断 + `phy_fw_ready(DISABLE)`。
- `0x400/0x404/0x408` 只通过 API 下发：`src/en7581.c:2052-2067`（`PON_SET_PHY_GPON_DELIMITER_GUARD`，
  写 `(guard_time<<24)|delimiter`）、`:2148-2220`（`GPON_PREAMBLE` / `EXTENDED_PREAMBLE`）。
  这些是**上行**突发参数，且 API 的调用来自 1G 用户态；本工程驱动从不写这三个寄存器。
- 1G 应用侧只用 `PON_SET_PHY_START/STOP`、`PON_SET_PHY_MODE_CONFIG`、`PON_SET_PHY_SCU_RST`、
  `PON_SET_PHY_RESET_COUNTER`、`PON_SET_PHY_RX_FEC_SETTING`、preamble/delimiter 等
  （`private/xpon_1g` 全库统计）⇒ **从用户态也没有"启动 GPON 接收引擎"的动作**。

⇒ 结论：要么该引擎由**预引导（BL2/BL21）**按出厂模式配置、GPON 档从未配；
要么它本来就"常开"，而我们看到的 0 值只是复位/空闲值。
两者只能用 GPON 模式的原厂 dump 区分（第 6.1 节）。

## 6. 实验计划

### 6.1 先做（唯一权威来源）：原厂固件 + GPON 模式 dump

1. 刷回原厂固件（`XG2010G-fw-mod/DUMPTMP/v2902-S-V1.4.00-260722` 或 `V2902A-S_all_VSOL-V1.4.00-260527`，
   流程见 `XG2010G-ISP-BOOTSTRAP.md`），**切到 GPON 模式**（`/etc/init.d/xponconfig` 里 `pon_mode=GPON`）。
2. 在 **O5 在线**状态下 dump 第 6.2 节全表，并同时 dump `0x1faf021c`、`0x1faf0130`、`0x1faf0b54` 作状态锚点。
3. 与我们的 GPON 组逐位对比：**先看哪些寄存器原厂非 0 而我们是 0**，再从那里做单寄存器实验。

### 6.2 现在就能做：两模式完整对照 dump（读取无风险）

```sh
for a in 0104 0108 0110 0124 0130 0138 01fc 0200 0204 020c 0210 0214 0218 021c 0220 0224 \
         0228 022c 0230 0234 0238 023c 0240 0244 0248 024c 0250 0254 0258 0260 0264 0268 0270 \
         0280 0284 0288 028c 0290 0294 0298 029c 02a0 02a4 02c0 02c4 02c8 02cc 02d0 02d4 02d8 \
         02dc 02e0 02e4 02e8 02ec 02f0 02f4 02f8 02fc 0300 0304 0308 030c 0310 0314 0318 \
         03a0 03a4 0400 0404 0408 040c 0410 0420 0424 0428 042c 0430 0434 0438 043c 0440 0448 \
         044c 0450 0460 0464 0490 04a0 04a4 04b0 04b4 0510 0514 0518 051c 0520 0524 0528 052c \
         0530 0534 0538 053c 0540 0544 0548 054c 0550 0554 0558 055c 0560 0564 0568 056c 0570 \
         05e0 05e8 05ec 05f0 05f4 05f8 05fc; do
	printf '0x1faf%s = ' "$a"; devmem 0x1faf$a
done
```

要点：`devmem` 每次都要单独 `printf` 前缀（设备上没有 `od`/`sed`，别用管道拼命令）；
GPON 与 XG-PON 各跑一次，`diff` 两组输出 —— 差异项 = 模式相关项。

### 6.3 单寄存器试探（风险递增，必须在串口控制台前做）

前提：每次只改一个寄存器、**改前 dump 该寄存器 + `0x21c` + `0x250/0x254/0x258`**，改后等 5s 再看同一组，
不对劲立刻 `devmem <addr> 32 <原值>` 回写。观察量固定为：

```
0x1faf021c 低4位 (SYNC_STATUS, 0xa=同步)   0x1faf0250/0254 (帧计数, 应在涨)
0x1faf0258 (LOF 计数, 应为 0)              0x1faf0130[20:18] (PHYRDY 码, 目标 6)
/sys/kernel/debug/airoha-xpon-pon0/pcs  的 gpon_sync / phy_ready
dmesg | grep PLOAM      （出现 PLOAMd = 下行 GTC 已解出）
```

1. **`0x1faf04b0 CID_LENGTH_SEL`（当前 `3`）** —— 名字是"选择器"，最安全。
   依次写 `0,1,2`，每次观察上面 5 项。若 `0x21c` 低 4 位从 `1` 跳到别的值，说明它参与同步判定。
2. **`0x1faf02dc PSYNC_DET_ALIGN_PHASE`（当前 `0`）** —— 写 `1,2,3` 观察同样 5 项。
3. **`0x1faf020c GPON_PSYNC_CTL`（当前 `0x29`）** —— 先用 `0x29` 的位掩码试
   `0x29 & ~1`、`0x29 | 1`（bit0 是"检测使能"还是"复位"未知），每次只看 `0x21c` 是否变化。
4. **`0x1faf0294 PHYRX_RESET`（当前 `0`）** —— 最后做。按位单点：`0x1`、`0x2`、`0x100`、`0x101`、`0x10000`……
   这一块是"复位控制"，写错会 hold 住接收通路；**记住 0x294 现在是 0，回写 0 即可复原**。
5. `0x1faf0400/0404/0408`（GPON 前导/分隔/扩展前导）属**上行**，等能到 O2/O3 再按厂商 API 顺序补，
   现在做对下行同步没有帮助。

### 6.4 判定与落地

- 若原厂 dump 显示某个寄存器原厂 GPON 有值而我们没有 ⇒ 直接在 `airoha-xpon-gpon.c prepare()` 里补写该值
  （新常量加注释指向本节出处），并把 `0x21c` 低 4 位 == `0xa` 作为新的 ready 判据候选。
- 若试探把 `0x1faf0250/0254` 弄成"在涨"、`0x1faf0258` 归零，即下行 GTC 已收到 ⇒ 下一步才是 PLOAM/O2。
- **不要在未确认的位语义上写死掩码**：这张表里只有第 3 节的位是有出处的。
