# MIDR 分层发现：引导节点 UDP 目录 + 群代表成员表

日期：2026-06-22

## 背景与目标

旧版新节点加入：对引导节点 `peer_activate(AFI_BGP_LS)` 建 BGP-LS 会话，BGP 标准行为把引导节点 BGP-LS 表里**所有** Node NLRI 一次性倒给新节点（`bgp_ls.c` 收包入口同步入 `global_view->nodes`），再从全表筛选。问题：不随网络规模收敛，也不符合"按需获取"。

新方案——**分层发现**：引导节点退化为只持"群代表目录"的纯 UDP 目录服务。新节点先要群代表名单 → 选群 → 向目标群代表要该群成员名单（表A）→ 只与本群成员建 BGP-LS 会话。**全程不对引导节点建 BGP-LS，无全表倒入。**

## 大流程（六步，含实测）

以 `newnode`（AS 65099，loopback 10.99.0.99）经引导 `g1a`（10.0.9.1 接口 / 10.99.0.11 loopback）加入 group 1 为例：

```
① newnode → 引导接口 10.0.9.1   : REP_LIST_REQ      (UDP 5859, 20B)
② 引导 → newnode 10.99.0.99     : REP_LIST_RESP     (40B = 4B头 + 3×12B, 3个群代表)
③ newnode 本地                  : selected group 1 via rep 10.99.0.11
④ newnode → 代表 10.99.0.11     : MEMBER_LIST_REQ   (20B, group 1)
⑤ 代表 → newnode 10.99.0.99     : MEMBER_LIST_RESP  (68B = 4B头 + 4×16B, 含代表自身)
⑥ newnode → 各成员             : 逐个 midr_try_connect + PEER_REQUEST（双向回连建 BGP-LS）
```

`debug bgp midr discovery` + `terminal monitor` 实测频道输出：

```
midr_ctrl: sent REP_LIST_REQ to 10.0.9.1
MIDR JOIN: sent REP_LIST_REQ to bootstrap 10.0.9.1 (UDP discovery)
midr_ctrl: REP_LIST_RESP with 3 reps — starting join
MIDR JOIN: selected group 1 via rep 10.99.0.11 (of 3 reps)
midr_ctrl: sent MEMBER_LIST_REQ to 10.99.0.11 (group 1)
midr_ctrl: peering initiated with 10.0.0.11/.12/.13 ; sent PEER_REQUEST ...
midr_ctrl: MEMBER_LIST_RESP — connecting 3 members of group 1
midr_ctrl: PEER_REQUEST from rid ... — peering back
... rcvd End-of-RIB from 10.99.0.11/.12/.13 (IPv4 + Link-State)
```

tcpdump（UDP 5859）包长与协议精确对应，可作硬证据：请求帧 20B（`struct midr_ctrl_msg`）、REP_LIST_RESP 40B（4B 头 + 3×12B rep 项）、MEMBER_LIST_RESP 68B（4B 头 + 4×16B 成员项）。

## 架构要点

- **引导节点 = 纯 UDP 目录服务**：静态登记 `midr rep group <GID> transport <IP> remote-as <ASN>`（存 `bgp->midr_info->rep_dir`，结构 `midr_rep_entry`）；收到 `REP_LIST_REQ` 即回目录。**不参与 BGP-LS 泛洪、不与新节点建 BGP-LS。**
- **群代表"表A" = `midr_group_members()`**：遍历 `global_view->nodes` 按 `group_id` 过滤现算（含代表自身）。这是表A 的**唯一来源/单点抽象**——将来 BGP-LS 传播范围改造，只改这一个函数；上层（响应、群内建连）不动。被动下线靠现有 BGP-LS withdraw（`midr_nds_on_node_withdraw`）+ 15s 老化兜底，不另造 UDP 存活检测。
- **UDP 5859 控制通道**（`bgp_midr_ctrl.{c,h}`）：5 类消息——`PEER_REQUEST`、`REP_LIST_REQ/RESP`、`MEMBER_LIST_REQ/RESP`。请求帧定长 20B；响应帧变长（4B 头 `{version,type,count}` + N 个表项），单 datagram 上限约 80 项；丢包靠 `midr_ctrl_retx_timer` 重传（PEER_REQUEST 会话 Established 终止，列表请求收到响应即销项）。
- **选群**：当前骨架取目录首条群（`midr_join_on_rep_list`）；真正的 CL "select best rep" 待落地（PM/CL 仍为 stub）。

## 可达性（测试拓扑，纯静态路由）

纯 UDP 后新节点不再对引导建 BGP 会话，但仍需：去程能 IP 直达各 transport loopback（10.99.0.0/24），回程各节点能路由回 10.99.0.99。无 IGP 时用静态路由 + 一处重分发：

- **newnode**：`ip route 10.99.0.0/24 10.0.9.1`（所有 transport 甩给引导转发）。**零 BGP 邻居。**
- **引导 g1a**：`ip route 10.99.0.99/32 10.0.9.2` + ipv4 AF 内 `redistribute static`（把 newnode loopback 注入 BGP，全网学到回程）。并删除旧测试遗留的 `neighbor <newnode>`（含其 link-state activate，否则又触发全表倒入）。

一条 `/24` 即覆盖全部 transport；g1a 作转发器，新节点选到任意群都双向可达。生产环境中此可达性应由 IGP 提供，与 MIDR 正交。

## 调试频道

新增 `debug bgp midr [discovery]`（`bgp_debug.{c,h}`，共享变量 `*_bgp_debug_midr` 两位 + `BGP_DEBUG_MIDR_FLOW` 宏）：

| 命令 | 效果 |
|---|---|
| `debug bgp midr` | 开全部 MIDR 日志（一般 + 大流程） |
| `debug bgp midr discovery` | 只开大流程频道（干净聚焦） |
| `no debug bgp midr` | 关全部（两位都清） |
| `no debug bgp midr discovery` | 只关大流程频道 |

落地为两个宏（`bgp_midr.h`）：`MIDR_FLOW_LOG()`（大流程：REP_LIST/MEMBER_LIST 收发 + 选群 + peering/PEER_REQUEST/回连）、`MIDR_LOG()`（一般：拆连、被过滤请求、CL/PM stub、节点表/propagate/E-1）。原先永远开的 `zlog_info` 与借用的 `BGP_DEBUG(linkstate)` 守卫全部归口到 `debug bgp midr`，默认静默；`zlog_warn/err` 恒打。配合 `terminal monitor` 即可实时看大流程。

## 已知问题与后续改进

- **连接碰撞（红色 ERR，可忽略）**：双向 PEER_REQUEST 使同一对 peer 几乎同时发起 TCP，产生两条连接；BGP 内置碰撞消解保留一条、reset 另一条，日志刷 `bgp_read_packet error: Connection reset by peer` / `BGP OPEN receipt failed for peer ...(Incoming)`。会话最终正常建立（EOR 为证），属一过性、自愈。**改进方向**：按 router-id 大小只让一端发起 TCP、另一端只等回连，从根消除碰撞。
- **数据面未收敛**：本特性实现的是**控制面**按需发现。当前 BGP-LS 仍全局泛洪，新节点与本群成员建会话后，`show midr nodes` 仍会显示全网节点。控制面已定向（主动只建本群会话），数据面收敛留待 BGP-LS 传播范围改造——届时 `midr_group_members` 抽象不变。

## 部署顺序坑

newnode 的 join 是**开机一次性触发**：frr.conf 里的 `midr bootstrap 10.0.9.1 remote-as 65011` 只在 newnode 重启那一刻发一次 `REP_LIST_REQ`。

- 若此时引导节点还是**旧 bgpd**（不认识 REP_LIST_REQ），不回应；newnode 重传 5 次（每 3s）耗尽即放弃。之后再重启引导**不会**重新触发 newnode 的 join。
- **正确顺序**：先 cp+restart 所有引导/群代表节点（尤其 g1a 先就绪），**newnode 最后**部署；或不重启 newnode，直接 vtysh 重跑一次 `midr bootstrap 10.0.9.1 remote-as 65011` 手动重触发（幂等）。

## 相关文件

- 协议/通道：`bgpd/bgp_midr_ctrl.{c,h}`
- 目录/成员表/join 状态机：`bgpd/bgp_midr.{c,h}`（`midr_rep_dir_*`、`midr_group_members`、`midr_join_via_bootstrap`、`midr_join_on_rep_list`）
- VTY：`bgpd/bgp_midr_vty.c`（`midr rep group …`、`midr role group-rep`）
- 调试开关：`bgpd/bgp_debug.{c,h}` + `bgpd/bgp_midr.h`（`MIDR_FLOW_LOG`/`MIDR_LOG`）
- 测试拓扑：`containerlab/configs-midr/{g1a,newnode,...}/frr.conf`
