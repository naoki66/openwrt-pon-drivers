# MVLAN（组播 VLAN 隔离）使用说明

## 概念

`mvlan` 开关打开后，PON MAC 层的 IGMP snooping **只允许 MVLAN 表里列出的 VLAN** 建立组播转发项。
不在表里的 VLAN 上收到的 IGMP join 会被直接丢弃，PPE 不会下发 multicast flow。

**关键语义：空表 = 不过滤。** 打开 `--mvlan 1` 但一条条目都不配，行为和关闭一样。
必须先配 VLAN 条目，隔离才生效。

## 命令行

```sh
# 查看开关状态与当前条目
airoha-ponctl igmp show          # mvlan=0/1
airoha-ponctl igmp mvlan         # 列出条目，等价于 igmp mvlan list

# 开启隔离
airoha-ponctl igmp set --mvlan 1

# 管理条目（VID 范围 1-4094）
airoha-ponctl igmp mvlan add 40
airoha-ponctl igmp mvlan add 43
airoha-ponctl igmp mvlan del 43
```

`igmp mvlan` / `igmp mvlan add|del <vid>` 写完后都会回读并打印新表：

```
vid=40 port_mask=0x00
vid=43 port_mask=0x00
```

空表时打印 `(no mvlan entries; table empty = no filter)`。

指定设备：所有命令都接受 `--device ponX`（多 PON 口时需要）。
`airoha-ponctl igmp set` 与 `igmp mvlan add/del` 需要 root（genl 命令带 `GENL_ADMIN_PERM`）。

## LuCI 路径

IPTV 页面 → IPv4 标签页：

1. **Enable PON hardware IGMP snooping** — 总开关（`xpon_snooping`）
2. **Multicast VLAN isolation** — 隔离开关（`xpon_mvlan`，依赖上面一项）
3. **Isolated multicast VLANs** — 条目列表（`xpon_mvlan_list`），仅在隔离开关打开时出现
4. **PON multicast VLAN table** — 只读显示内核中的实时表

保存后 `iptv-apply` 自动下发。下发逻辑在 `apply_mvlan_entries()`：

- 隔离关闭 → 删掉所有现存条目（清空 = 不过滤）
- 隔离打开 → **先删后加**：对内核里有、配置里没有的 VID 发 `del`，再对配置里的每个 VID 发 `add`

只加不删会让已经从 UI 移除的 VLAN 继续放行组播，所以必须双向同步。

## 典型配置

单 VLAN 承载组播（最常见）：

```sh
airoha-ponctl igmp set --enable 1 --snooping 1 --mvlan 1
airoha-ponctl igmp mvlan add 40     # 组播 VLAN
```

多 VLAN：

```sh
airoha-ponctl igmp mvlan add 40
airoha-ponctl igmp mvlan add 43
```

## 限制

- 表容量 16 条（`AIROHA_XPON_IGMP_MAX_MVLAN`），超了返回 `ENOSPC`
- 删除不存在的 VID 返回 `ENOENT`；添加已存在的 VID 是幂等成功
- `port_mask` 字段目前恒为 0（尚未按 UNI 口绑定），过滤是全局按 VID 判断
- 转发项建立时检查 MVLAN（`igmp_fwd_add_locked`），**已建立的条目不会因后来加 MVLAN 条目而自动放行**；
  加了新 MVLAN 条目会触发 `igmp_hw_schedule_flush()` 重扫

## 实现位置

| 层 | 文件 |
|---|---|
| 过滤判断 | `airoha-xpon-igmp.c: igmp_mvlan_find()`，在 `igmp_fwd_add_locked()` 开头调用 |
| 表管理 | `airoha-xpon-igmp.c: igmp_mvlan_add/del/clear()` |
| netlink 收发 | `airoha-xpon-netlink.c: genl_set/get_igmp_mvlan()`；`airoha-xpon-igmp.c: airoha_xpon_igmp_set/get_mvlan()` |
| ABI 定义 | `airoha-xpon-netlink.h: AIROHA_XPON_CMD_{SET,GET}_IGMP_MVLAN`(7/8)、`XPON_IGMP_MVLAN_*` |
| 用户态 | `airoha-ponctl/src/netlink.rs: set/get_igmp_mvlan()`；`src/main.rs: igmp mvlan` 分支 |
| LuCI | `luci-app-onu/htdocs/.../onu/iptv.js`、`root/usr/libexec/iptv-apply` |
