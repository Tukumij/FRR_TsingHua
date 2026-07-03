# 决策:新增 `show midr neighbors` 命令

日期:2026-06-14

## 背景

`show midr nodes` 展示的是 `bgp->midr_info->global_view->nodes` 节点表,而这张表由收到的
BGP-LS Node NLRI 填充——Node NLRI 可经中继节点**间接**学到,所以表里的节点未必和本节点有
直连会话。需要一条新命令,展示"本节点实际跟哪些节点建立了 MIDR(BGP-LS)直连会话"。

关键事实:MIDR **没有**独立的连接表。所谓"连接"就是 BGP peer。三条建会话途径
(`midr neighbor` 手动 / `midr bootstrap` 入网编排连成员 / ctrl 层 `midr_try_connect`)走的
都是同一套:`peer_remote_as` + `peer_ebgp_multihop_set(MAXTTL)` + `peer_activate(AFI_BGP_LS,
SAFI_BGP_LS)`。因此"建立了 MIDR 连接的节点" = 激活了 BGP-LS 地址族的 BGP peer。

命令名沿用最初设想、后来让给节点表的名字:`show midr neighbors`。

## 两个候选方案

### 方案 A —— 列所有激活了 BGP-LS 的 peer 【✅ 已选定】

判定一行:`peer->afc[AFI_BGP_LS][SAFI_BGP_LS]`。

- 优点:零额外状态;准确反映实际直连 BGP-LS 会话;只动一个文件;立即可用。
- 缺点:静态配置的 BGP-LS 邻居也会被算进来。在当前 3 路由器测试拓扑里 BGP-LS 基本就是
  MIDR 在用,误差几乎为零。

### 方案 B —— 打标志,精确只列 MIDR 建的会话(未采用)

给三条建会话路径建出的 peer 打标志(如 peer 结构加 `bool midr_managed`),只列带标志的。

- 优点:精确排除静态邻居,语义最干净。
- 缺点:要动 `bgpd.h` 核心结构 + 三处建会话点(`midr_neighbor` / `midr_join_via_bootstrap`
  / `midr_try_connect`);标志重启会丢(除非写进持久化);改动面明显更大,对当前测试场景
  收益有限。

## 选择理由

先上方案 A:当前需求是"能看到跟谁建了 MIDR 连接",A 在测试拓扑里就是准确的,代价是单文件
几十行、立即可用。将来真出现"静态 BGP-LS 邻居与 MIDR 邻居混网需区分"的场景,再升级到 B。

## 实现落点

仅改动 `frr/bgpd/bgp_midr_vty.c`:新增 DEFUN `show_midr_neighbors`,遍历 `bgp->peer`、过滤
`afc[AFI_BGP_LS][SAFI_BGP_LS]`,打印 Neighbor / ASN / State / Group-ID / Capabilities
(后两者用 peer 地址去节点表 `midr_node_hash_find` 交叉查得,查不到显示 `n/a`),并在
`bgp_midr_vty_init()` 注册到 `VIEW_NODE`。新增 show 命令后需重建 vtysh 才能在 vtysh 中识别。

> **2026-07-03 更新**:交叉查询已改为按 `peer->remote_id`(对端 router-id)反查节点表,
> 静态链路会话不再显示 n/a,Neighbor 列统一显示 transport。见
> `midr-connect-dedup-router-id.md`。
