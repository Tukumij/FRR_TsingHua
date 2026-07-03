# 决策:建连去重补第二道 router-id 匹配,根治直连双会话

日期:2026-07-03

## 背景(问题)

直连节点对(如 g1a↔g1b)出现**双会话**:配置里手写的静态链路会话(连接地址 = 直连接口地址,
如 `10.1.1.2`)之外,MIDR 加入流程又叠了一条多跳 loopback 会话(连接地址 = 对端 transport,
如 `10.99.0.12`)。两条都激活 BGP-LS、传同样的拓扑,纯冗余;`show midr neighbors` 里同一
对端出现两行、静态会话那行 group/caps 显示 n/a。

**根因**:`midr_ctrl_connect` 的去重只有一道 `peer_lookup(transport)`,它按**地址**查 BGP 的
connectionhash(键 = 会话连接地址)。静态会话注册的键是链路地址,MIDR 拿对端 transport 去查,
两个地址对不上 → 以为没连 → 又建一条。一句话:**同一个节点有两个地址(链路地址 / transport),
去重却只按其中一个地址查**。

## 候选方案

### 方案 A —— 建连前补一道按 router-id 的去重 【✅ 已选定】

在 `peer_lookup(transport)` 之后,再调现成的 `midr_node_established_peer(bgp, &entry->node_id)`
(遍历 peer 找 `peer->remote_id == 对端 router-id` 的 Established 会话;E-1/PM 已在用),命中
即 return。语义:「已存在任意一条能到该**节点**的会话(不管按什么地址配的),就复用它,不再叠」。

- 优点:零配置改动、几行代码;直连对复用静态链路会话(单跳、本就 activate 了 BGP-LS),
  非直连对查不到、照常建 transport 多跳会话——"直连走链路、非直连走 transport"自动成立。
- 缺点:静态会话恰好没 Established(flap 中)时可能仍叠一条,最坏退回原状,可接受。

### 方案 B —— 删静态 neighbor,全部改用 transport 建连(未采用)

- 否决理由:静态会话的 `ipv4 unicast + redistribute connected` 是**所有 loopback 互通的唯一
  来源**(underlay);删了它 loopback 立刻不可达,transport 多跳会话第一个断——锯自己坐的树枝。
  且直连节点本该单跳,强行走 loopback 是绕路。

### 方案 C —— 只改 show 显示、按 router-id 去重合并两行(未采用)

- 否决理由:冗余会话仍真实存在(双倍会话状态/报文),只是看不见;治标不治本。

## 关键论证 ①:为什么"放弃 transport 建连"不可行

transport(TLV 1188)不是显示装饰,是**非直连场景的寻址基础**:非直连节点之间没有共享接口
地址,MIDR 的 overlay 邻接(跨群/多跳,如 newnode↔g1b/g1c)只能靠 transport 建。放弃它 =
只有物理直连对能建会话 = 砍掉 overlay = MIDR 这层基本没了。UDP 分层发现(rep_dir/成员表/
PEER_REQUEST)与 PM 探测也全程按 transport 寻址。

transport 会话本质是 **overlay**,前提是 underlay(静态链路会话 + redistribute)把 loopback
路由打通。这个依赖顺序恰好保证方案 A 无竞态:**走到建 transport 会话那一刻,直连对的静态会话
必然已 Established**(否则 loopback 路由都不存在),router-id 去重必然命中。

## 关键论证 ②:两道过滤各守一段时间窗,谁也不架空谁

疑问:Established 之后两道判据都为真,`peer_lookup` 是否被 router-id 过滤架空?——不是。
`midr_node_established_peer` 有两个硬条件:会话已 **Established**、且靠 `peer->remote_id`
匹配(remote_id 来自对端 OPEN 报文,OPEN 交换前没有值)。会话从创建到 Established 之间的
窗口内它是瞎的,而 `peer_lookup` 查 connectionhash,peer 一创建即命中。

| 场景 | peer_lookup(按地址) | router-id 过滤(按身份) |
|---|---|---|
| 自己建的 transport 会话,**未** Established(握手/重传窗口) | ✅ 唯一防线 | ❌ 查不到 |
| 自己建的 transport 会话,已 Established | ✅ 先命中直接 return | (跑不到,重叠无害) |
| **别的地址**建的静态链路会话,已 Established | ❌ 地址对不上(即原 bug) | ✅ 唯一防线 |

未 Established 窗口不是理论:A connect B 后立即发 PEER_REQUEST,B 反向 connect 并回敬
PEER_REQUEST,A 收到回显时自己的会话大概率还没 Established;且 PEER_REQUEST 按 3s 重传直到
Established,对端每收一次都调 `midr_ctrl_connect`——这些重复触发全靠 `peer_lookup` 挡,
它同时终止 A↔B 的 notify 握手回环。顺序也合理:`peer_lookup` 是 O(1) 哈希,router-id 过滤
是 O(n) 遍历,便宜的在前,常见路径走不到贵的那道。

## 实现落点(同批的 show 修复见下)

1. `frr/bgpd/bgp_midr_ctrl.c` — `midr_ctrl_connect()`:`peer_lookup` 之后加
   `midr_node_established_peer(bgp, &entry->node_id)` 命中即 return(带 MIDR_LOG)。
2. `frr/bgpd/bgp_midr_vty.c` — `show_midr_neighbors`:匹配逻辑从"peer 连接地址 ↔ 节点
   locator"改为按 `peer->remote_id` 构造 key 直接 `midr_node_hash_find` 节点表(节点表本就按
   router-id 哈希,静态会话也能命中);命中则 Neighbor 列统一显示 `entry->transport_addr`,
   未命中回退 `peer->host`。这更新了 `show-midr-neighbors.md` 记录的原实现(彼时按 peer 地址
   交叉查,静态会话显 n/a);当时纠结的"同 transport 显两行 vs 去重一行"随双会话根治自动消解。

## 验证(2026-07-03,10 节点 midr-join 拓扑实测)

g1a 底层 5 条会话与 `show midr neighbors` 5 行一一对应:直连的 g2a/g3a/g1b 各只剩静态链路
会话(10.0.12.2 / 10.0.13.2 / 10.1.1.2,无 10.99.0.x 叠加),非直连的 g1c/newnode 是
transport 会话(10.99.0.13 / 10.99.0.99);show 输出统一显示 transport,group/caps 无 n/a。
newnode(无静态会话)对群1三成员照常建 transport 会话——非直连建连未被去重误伤。
