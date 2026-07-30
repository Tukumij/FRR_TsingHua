# 致第二组：我们（第一组）现有 MIDR 建连实现说明（2026-07-30）

你们接口文档定义的 `midr_peer_session_request()` 我们这边已有一套等价实现在跑。本文说明这套代码长什么样、在哪里，方便你们对照自己的 request()/release() 实现。代码位置均指我们 `group2-integration` 分支（07-30 时点），核心都在 `bgpd/bgp_midr_ctrl.c`。

对应关系一句话：

> `midr_peer_session_request()` ≈ 我们的 `midr_ctrl_connect()`（建连入口，含去重与对端通知）中「真正配 peer」的那一段 + `midr_nds_ctrl_setup_overlay_peer()`（会话整形 helper）。

职责边界与你们文档 §3 一致：本文只讲「怎么建 / 怎么拆」这一段（≈ request()/release() 的职责范围）；「要不要建、建给谁、怎么通知对端」是我们第一组的编排，不在本文展开，迁移到你们封装后也仍留在我们侧。

## 1. 建连流程图：`midr_ctrl_connect` 内部

```mermaid
flowchart TB
    S["midr_ctrl_connect 入口<br/>对端地址 = 节点表 transport 地址（TLV 1188 学来）<br/>对端 ASN = 节点表 entry->asn"] --> E{"去重①：该 transport<br/>地址上已有会话？"}
    E -- "有，MIDR 自建" --> Z2["静默复用，return"]
    E -- "有，运维会话·已激活 LS" --> Z3["借用为 LS 通道，return"]
    E -- "有，运维会话·未激活 LS" --> Z4["告警邻接不可用，return<br/>（绝不整形运维会话）"]
    E -- "无" --> F{"去重②：按对端 router-id 反查<br/>现成已激活 LS 的会话？"}
    F -- "有（典型 = 直连静态链路会话）" --> Z5["复用，不另建多跳会话，return"]
    F -- "无" --> G["peer_remote_as() 建 peer<br/>（失败则告警 return）"]
    G --> H["midr_nds_ctrl_setup_overlay_peer 整形：<br/>① 归属标记 ② multihop ③ update-source<br/>④ 激活 BGP-LS ⑤ 撤 IPv4 单播"]
    H --> I["midr_ctrl_send_peer_request<br/>（UDP 通知对端也配 peer，细节从略）"]
```

## 2. 会话整形 helper：`midr_nds_ctrl_setup_overlay_peer`

位置 `bgp_midr_ctrl.c:914`。这是与你们 request() 主体最贴近的一段——peer 已由 `peer_remote_as()` 建出，此函数把它整形成 MIDR overlay 会话。自动建连和手动 CLI（`midr session`）两条路径共用它，保证「MIDR 会话长什么样」只有一个定义。

```c
void midr_nds_ctrl_setup_overlay_peer(struct bgp *bgp, struct peer *peer)
{
	struct bgp_midr_nds *mi = bgp->midr_nds_info;

	/* ① 归属标记：先盖章。后续拆连/防撞守卫靠它区分
	 *    "MIDR 自建的会话" 和 "运维手配的会话"（见 §4）。 */
	SET_FLAG(peer->flags, PEER_FLAG_MIDR_OVERLAY);

	/* ② multihop：MIDR 对等体多为非直连（transport 对 transport），
	 *    不设则 TTL=1 出不了直连网段。 */
	peer_ebgp_multihop_set(peer, MAXTTL);

	/* ③ update-source：TCP 源地址绑本端 transport（loopback）。
	 *    不绑则内核用出口网卡地址做源，对端按源地址查邻居表
	 *    对不上号，多跳会话永远卡 Active。 */
	if (mi && mi->transport_addr_set) {
		union sockunion local_su;

		midr_su_from_in_addr(&local_su, mi->local_transport_addr);
		peer_update_source_addr_set(peer, &local_su);
	}

	/* ④ 激活 BGP-LS 地址族——拓扑信息在这条会话上流动。
	 *    （对接你们 (4,9) 后，这里换成/加上 SAFI_MIDR_LS。） */
	peer_activate(peer, AFI_BGP_LS, SAFI_BGP_LS);

	/* ⑤ 撤销 IPv4 单播：FRR 的 peer_remote_as() 内部按 default_af
	 *    自动附送 IPv4 单播，无从阻止、只能建完再撤。不撤会造成
	 *    "控制面无环、转发面成环"的递归下一跳环路（成因见下方
	 *    补充说明，我们 lab 实测踩过）。原则：MIDR 会话只承载
	 *    BGP-LS，谁提供转发可达性谁才开 IPv4 单播。 */
	peer_deactivate(peer, AFI_IP, SAFI_UNICAST);
}
```

此时会话尚未 Established，`peer_deactivate` 只清配置位、不触发 reset。

### 注释 ⑤ 补充：不撤 IPv4 时环路怎么形成

示例拓扑：4 台路由器链状相连，相邻节点间逐跳 eBGP（IPv4 单播）构成 underlay 转发；R1 与 R4 之间按 MIDR 逻辑建 overlay 多跳会话（loopback 互连）：

```
R1(AS65001) ── R2(AS65002) ── R3(AS65003) ── R4(AS65004)
 └──────────── MIDR overlay 多跳会话（loopback）────────────┘
```

若 overlay 会话不撤 IPv4 单播：

1. R4 的前缀 X 经 overlay 直达 R1，AS path 只有 `65004`——overlay 一跳把中间 AS 全"压缩"掉了；
2. R1 把它转告 underlay 邻居 R2，AS path 变为 `65001 65004`（2 段），与 R2 自己经 R3 学到的 `65003 65004` 等长，tiebreak 可能选中 R1 这条；
3. R2 一旦选中：R2 发往 X 的包交给 R1；而 R1 这条路由的下一跳是 R4 的 loopback（多跳、不可直达），递归解析回 underlay——R1 去 R4 的 underlay 路正要经过 R2。包在 R1↔R2 之间往返直到 TTL 耗尽。

控制面完全看不出问题（各 AS path 无重复 AS，BGP 环路检测不触发），环只在转发面。根因：overlay 捷径人为缩短 AS path，使「实际必须借道邻居才走得通」的路径在邻居看来反而更优。完整分析我们有决策记录 `docs/decisions/midr-overlay-underlay-layering.md`，需要可发。

## 3. 建连入口：`midr_ctrl_connect`

位置 `bgp_midr_ctrl.c:973`。骨架如下（去重分支的完整注释见源码）：

```c
void midr_ctrl_connect(struct bgp *bgp, const struct midr_node_entry *entry)
{
	/* 这两行 = 算出"跟该节点建会话该拨哪个地址"，并转成 FRR
	 * peer API 要的类型。get_locator：优先取节点表里的 transport
	 * 地址（TLV 1188 学来的真实可达地址，通常是 loopback），没
	 * 学到才退回 router-id——router-id 只当身份键，不保证可路由。
	 * prefix2sockunion：FRR 的 peer_remote_as/peer_lookup 都以
	 * sockunion 类型作"邻居地址"键，prefix 须先转一道。
	 * 对端 ASN 同样来自节点表。 */
	midr_node_get_locator(entry, &locator);
	prefix2sockunion(&locator, &su);

	/* 去重①：transport 地址上已有会话（BGP 一地址一会话）。
	 * 按归属分类处理：自建的静默复用；运维的已激活 LS 就借用；
	 * 运维的未激活 LS 只告警、绝不动它。这条 return 同时终止
	 * 双向 PEER_REQUEST 握手回响。 */
	...

	/* 去重②：按对端 router-id 反查现成已激活 LS 的 Established
	 * 会话——典型是直连节点的静态链路会话（键=链路地址，去重①
	 * 按 transport 查不到它）。有则复用直连会话，不另建多跳。 */
	...

	/* 真正建 peer + 整形（≈ 你们 request() 干的事）。 */
	ret = peer_remote_as(bgp, &su, NULL, &asn, AS_EXTERNAL, NULL);
	...
	peer = peer_lookup(bgp, &su);
	if (peer)
		midr_nds_ctrl_setup_overlay_peer(bgp, peer);

	/* 通知对端也在它那侧配 peer（UDP PEER_REQUEST，机制从略）——
	 * BGP 建连两边都得配 peer，单边配是建不起来的。 */
	midr_ctrl_send_peer_request(bgp, entry);
}
```

关于 `if (peer)` 判空：`peer_remote_as()` 成功返回时 peer 已按该地址建好并注册进查找表，随后同键 `peer_lookup()` 必命中，这里判空只是防御式写法——不存在「建了连却漏整形」的真实分支（建失败的情况在上一步已告警 return）。

## 4. 拆连：`midr_try_disconnect`（≈ 你们的 release()）

位置 `bgp_midr_ctrl.c:1066`。节点失效或离群时被调用：

```c
static void midr_try_disconnect(struct bgp *bgp,
				const struct midr_node_entry *entry)
{
	/* 与 connect 同一套定位方式：按节点表 transport 地址找会话
	 *（见 §3 开头两行的说明）。 */
	midr_node_get_locator(entry, &locator);
	prefix2sockunion(&locator, &su);

	struct peer *peer = peer_lookup(bgp, &su);
	if (!peer)
		return;

	/* 归属守卫：只拆 MIDR 自己建的会话。命中的若是运维手配的
	 * 会话，拒拆并记日志（原因见下）。 */
	if (!midr_nds_peer_is_overlay(peer)) {
		...
		return;
	}

	/* 真删 peer（配置与会话一并清掉），不是只 deactivate。 */
	peer_delete(peer);
}
```

守卫 `midr_nds_peer_is_overlay()`（`bgp_midr_ctrl.c:950`）用双条件认定「这是 MIDR 自建的会话」，两条都过才算：

```c
bool midr_nds_peer_is_overlay(struct peer *peer)
{
	/* 条件一（出身）：带 PEER_FLAG_MIDR_OVERLAY 标记。只有 §2 的
	 * 整形 helper 会设它，运维手配的会话不会有。 */
	if (!CHECK_FLAG(peer->flags, PEER_FLAG_MIDR_OVERLAY))
		return false;

	/* 条件二（长相）：除 BGP-LS 外未激活任何地址族。MIDR 会话
	 * 只载 BGP-LS 是不变量；若运维事后手动给它开了 IPv4 等转发
	 * 面地址族，说明它已在喂转发面，保守当外人、不再碰。 */
	FOREACH_AFI_SAFI (afi, safi) {
		if (afi == AFI_BGP_LS && safi == SAFI_BGP_LS)
			continue;
		if (peer->afc[afi][safi])
			return false;
	}

	return true;
}
```

为什么要有守卫：我们的设计假设是**运维命令优先级最高**——自动侧绝不改动、绝不删除运维手配的会话，冲突时只拒绝 + 告警。具体到拆连场景：运维手配的静态邻居可能恰好占用同一地址（例如用 loopback 互联的邻居），上面的 `peer_lookup` 会命中它——没有守卫就会误删运维会话、砸掉转发面。判错方向也按此假设刻意保守：把自己建的误判成运维的，后果至多是拒删（有原生 `no neighbor` 兜底）；反向误删不可接受。这条优先级假设是我们侧定的，如果你们的封装需要不同的优先级模型，可以提出来一起改。

另一处差异供对照：我们这里是 `peer_delete()` 真删；你们当前的 release() 是 `peer_deactivate` 不删 peer。若你们后续改为真删，建议加同类守卫。

## 5. 与 `midr_peer_session_request_info` 的字段映射

| 你们的字段 | 我们对应的做法 |
|---|---|
| `remote_address` | 节点表 transport 地址（TLV 1188），非 router-id |
| `remote_as` | 节点表 `entry->asn`（`peer_remote_as`，AS_EXTERNAL） |
| `afi` / `safi` | 现为 (4,8) `AFI_BGP_LS/SAFI_BGP_LS`；对接后按约定换 (4,9) |
| `has_update_source` / `update_source` | **必用**：绑本端 transport（loopback），不绑多跳会话卡 Active |
| `ebgp_multihop` | **必用**：`MAXTTL` |
| `password` | 未用（控制通道暂无鉴权，已知 TODO） |
| `policy_tags` | 未用 |
| （无对应字段） | **撤销 FRR 自动附送的 IPv4 单播**——我们额外必做的一步，见 §2 注释 ⑤ |

## 6. 两点提醒

1. **multihop + update-source 是硬需求**：我们的 overlay 会话是 loopback 多跳 eBGP。我们核对你们分支代码时注意到 request() 当前对这两个可选字段返回 `-ENOTSUP`，补齐前我们只能继续用自己的建连。
2. **建 peer 后记得撤 IPv4 单播**：`peer_remote_as()` 自动附送的 IPv4 单播在 overlay 多跳会话上会造成递归下一跳环路（§2 注释 ⑤），你们实现目前没有这一步。表里映射不到字段，建议在 request() 内部作为固定行为处理（或加字段让调用方控制）。
