# 致 zhc：nd-pm-cl 增量的合并结论

> 2026-08-06。对应 zhc 07-24 的 11 个提交（`1537614c55..607282d015`）。我方已逐 commit 读完并合并进自己的分支。

## 一、先立个规矩

这批改动动了不少我方文件（`bgp_midr.c`、`bgp_midr_ctrl.c`/`.h`/`_tcp.c`、`bgp_midr_vty.c`），交付时没有附说明，下面两张清单是我方逐个 commit 读码补出来的。

**以后动我方文件，请随交付附一份说明：改了哪些文件、哪些函数、是提案还是定稿。** 不打招呼的话我方只能自己翻 commit 找，很费时间。同理，我方改了 zhc 的代码也会知会（就是本文第三节）。

## 二、zhc 的改动，我方全部收下

一共 13 处落在我方文件里，逐处核过，**全收**。

**新增的机制**（照收，不多说）：稳态退群判定、退群后自动重新加入、`no midr session` 持久排除、top-3 代表保留、跨群搭桥（锚点）的候选灌表 / 探测编排 / ANCHOR 决策与执行、REP_ELECT / REP_RESIGN 两个执行分支、两个新测试脚本与 10 节点拓扑。

**动到我方既有代码的部分，核对结果**：

| 位置 | zhc 改了什么 | 我方结论 |
|---|---|---|
| `midr_originate_group_update` | 记群号落定时间戳 | 收 |
| `midr_nds_on_cluster_decision`：LEAVE | 空壳变实现 | 收骨架，改两处（见第三节 1、2） |
| 同函数：REP_ELECT / REP_RESIGN | 新增两个分支 | 收，各补一道守卫（见第三节 3、4） |
| 同函数：ANCHOR | 新增分支，逐条建会话 | 收 |
| 同函数：RECOMMEND 尾部 | 向次优代表也要成员表 | 收 |
| `midr_discovery_should_peer` | 插排除名单检查 | 收 |
| `midr_group_reconverge` 第 4 步 | 抽函数 + 锚点群例外 | 收 |
| `bgp_midr_init` / `finish` | 名单与定时器的分配释放 | 收 |
| `midr_ctrl_drop_pending` | 按 (目标, 类型) 精确清 | 收，**这是我方代码原有的缺陷，修得对** |
| `on_tcp_response` / `recv_rep_list` | 加来源地址参数 | 收 |
| `midr_ctrl_recv_member_list` | 三路分流重写 | 收 |
| `midr_ctrl_connect` | 插排除名单检查 | 收 |
| VTY `midr session` / `no midr session` | 挂排除名单的加减 | 收，改一处次序（见第三节 5） |

顺带说明两点核对结论，免得误会：

- **判据没问题**：`recv_member_list` 按名单第一条的群号分路，看起来像"猜"，但我方组名单时每条填的都是请求时那个群号，所以等价于按请求判，可靠。
- **`reconverge` 那个锚点例外没问题**：延后停代表探测，而且 ANCHOR 执行完真的补了收口，有始有终。

## 三、我方改了 zhc 代码的五处

合并时动了五处，逐处说明。下面的 diff 是意思，实际落地按我方树的符号名（我方文件已改名，见文末）。

**1）LEAVE 分支：改调我方已有的函数**

我方 08-06 把"开新一轮加入"抽成了独立函数 `midr_join_round_start()`，zhc 手写的五行做的是同一件事，改成调它，避免两份。

```diff
-	mi->join_intent = true;
-	for (ALL_LIST_ELEMENTS_RO(mi->bootstrap_list, bn, b))
-		b->failed = false;
-	mi->bootstrap_cur = listhead(mi->bootstrap_list);
-	midr_bootstrap_start_attempt(bgp);
+	midr_join_round_start(bgp);
```

**2）LEAVE 分支：手工配了群号的节点不听 CL 的退群（这条是语义变更，请留意）**

我方 08-06 把群号分成了"配置值"和"运行值"：手工敲过 `midr group-id N` 的节点，不管 CL 推荐哪个群，最后都按配置值落定。这样一来 CL 让它退群、它清了运行值、重走一遍加入，**转一圈又回到同一个群**，退了等于没退。

所以加一道：配置值不为 0 就忽略 LEAVE，只记一条日志。理由与"不采纳 CL 的群号推荐"是同一条逻辑——手工配置代表运维的明确意图，优先级在算法之上。

```diff
+	if (mi->config_group_id != 0) {
+		MIDR_LOG("MIDR I-7：LEAVE 但群号是手工配置的（%u），忽略",
+			 mi->config_group_id);
+		break;
+	}
```

**3）REP_ELECT：群号无效时拒绝当代表**

原来置位前不检查群号。我方的引导节点群号就是 0，这类节点一旦被选成代表，会开始替"群 0"应答成员表请求，还会被推导进代表名录、污染所有新节点拿到的名录。

```diff
+	if (mi->local_group_id == 0) {
+		zlog_warn("MIDR I-7：REP_ELECT 但本节点无有效群号，拒绝");
+		break;
+	}
 	midr_nds_set_capability(bgp, caps | MIDR_CAP_GROUP_REP);
```

**4）REP_RESIGN：卸任时把代表名录里自己那条删掉**

对外发代表名录有两个来源：一是本地存的那张名录表，二是按能力位现推。**来源一不看能力位**，所以只清位的话，名录表里如果还留着自己那条，卸任后仍会对外宣称自己是代表。

```diff
 	midr_nds_set_capability(bgp, caps & ~MIDR_CAP_GROUP_REP);
+	/* 名录表那一支不看能力位，卸任得自己删 */
+	midr_rep_dir_del(bgp, mi->local_group_id, mi->local_transport_addr);
```

**5）VTY `midr session`：解除排除的那一句挪到守卫之后**

现在的顺序是先把地址移出排除名单，再过撞车守卫（发现是运维配的静态邻居就拒绝这条命令）。守卫一拒，命令失败了，但排除已经解除——这台机器从此又会被自动流程连回来，而运维以为自己那条 `no midr session` 还生效。

```diff
-	midr_nds_session_exclude_del(bgp, addr);
-
 	/* S3 撞车守卫：拒绝就 return */
 	...
+	midr_nds_session_exclude_del(bgp, addr);
```

## 四、发现一个问题，请 zhc 评估要不要改

**现象**：每做一次跨群评估（锚点），就会永久多养一批对外群成员的探测。

**怎么回事**：评估备选群时，会给那个群的每个成员都起探测。评估结束后的收口只遍历了代表名录——名录里只有代表，没有普通成员，所以成员的探测没人停。

**为什么它自己也清不掉**：这些成员条目不标邻居，换群清理扫不到；不在代表名录，收口扫不到；而探测的回包又会刷新它们的 `last_seen`，过期淘汰也扫不到。三道清理路径全部失效。

**代价**：节点表条目与探测目标随评估次数单调增长，长期运行下探测流量和内存只增不减。

**一个可行的补法**（供参考，不是要求）——在 ANCHOR 执行完的收口块里，除了遍历代表名录，再按群号点名停掉成员：

```diff
 	for (ALL_LIST_ELEMENTS_RO(mi->rep_dir, rn, r))
 		if (r->group_id == mi->anchor_group_id[0] ||
 		    r->group_id == mi->anchor_group_id[1])
 			midr_stop_rep_probe_entry(bgp, r);
+
+	/* 代表只是名录里那一个；成员表灌进来的普通成员同样起了探测，
+	 * 不在 rep_dir、也不带 is_adjacent，两道清理都扫不到，探测回包
+	 * 还会刷新 last_seen 让过期淘汰失效 —— 必须在此按群号点名停掉。 */
+	{
+		struct midr_node_entry *e;
+
+		frr_each_safe (midr_node_hash, &mi->global_view->nodes, e)
+			if (!e->is_self && !e->is_adjacent &&
+			    (e->group_id == mi->anchor_group_id[0] ||
+			     e->group_id == mi->anchor_group_id[1]))
+				midr_nds_detach_node(bgp, e,
+						     MIDR_STOP_CLUSTER_CHANGE,
+						     false);
+	}
```

改不改、怎么改由 zhc 定。我方合并时按原样收下了，没动这块。

## 五、另外三件小事

**1）ANCHOR 的测试判据请修真。** `check_result.sh` 的锚点段只 grep 了本端"尝试建连 4"，没验证会话真的 Established（文案却写 connections established）。

顺带说明：**跨群会话现在实际建不成**，原因在我方文件——建连时发的那个"请你也配我"的小包带的是发起方自己的群号，接收侧按"群号不是我的就丢"处理，跨群必被丢弃，对端永远不回配。**这是我方原有代码的规则**（当初只为同群加入设计），不是 zhc 改坏的，我方正在重做这道过滤，之后就通了。但判据本身还是建议修真，否则这类问题测不出来。

**2）pm-test 的丢包配置我方不收。** `midr-pm-test.toml` 从 0 改成 5%，这是 PM 的基线，归 PM 负责人，改动需要他点头并重推期望值，所以我方这次没合。

**3）两条语义要对齐**：

- **CL 的选举结果优先于我方的自任兜底**。我方有一条规则："节点落定在某个群、而且群里只有它一个人，就自任代表"——这只是没有 CL 管的时候总得有人应答成员表请求的兜底。CL 一旦发了选举决定，以 CL 为准。
- 有一个短暂撞车的场景请知悉：群里 CL 已经选了 A 当代表，B 刚落定进来、那一刻还没看见 A，按兜底规则也会自任，于是短暂出现两个代表。等 B 看到 A、CL 下一轮判定后由 REP_RESIGN 纠正。我方认为这可以接受，不改代码，只记录在案。

## 附：我方文件已改名

我方分支上做过一次改名（撞名拆弹），zhc 下次基于我方代码开发时请注意：

| 旧 | 新 |
|---|---|
| `bgp_midr.c` / `.h` | `bgp_midr_nds.c` / `.h` |
| `bgp_midr_vty.c` / `.h` | `bgp_midr_nds_vty.c` / `.h` |
| `struct bgp_midr` | `struct bgp_midr_nds` |
| `bgp->midr_info` | `bgp->midr_nds_info` |
| `bgp_midr_init` / `bgp_midr_finish` | `bgp_midr_nds_init` / `bgp_midr_nds_finish` |
| `bgp_midr_vty_init` | `bgp_midr_nds_vty_init` |
| `struct midr_link_metrics` | `struct midr_nds_link_metrics` |

⚠️ `bgp_midr.h` 这个名字现在被第二组的接口头文件占用了，不再是我方的头文件。
