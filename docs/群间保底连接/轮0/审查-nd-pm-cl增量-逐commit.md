# 保底轮 0 审查：nd-pm-cl 增量（1537614c55..607282d015）逐 commit 精读

> 2026-08-05。**状态：移植整体暂缓（批注 13 定）**——先向 zhc 发《交流材料-2026-08-05-nd-pm-cl增量审查反馈》说明问题、要求修复与说明，他改完我方再合并。§1.6 三桶裁定与 §5 移植方案保留，作为届时合并的执行依据。树未动（分支 baseline-backbone 已建、零代码改动）。
> 输入：org `feat/nd-pm-cl` tip `607282d015`（本地 frr-nss 已同步）；张皓晨 `change-reply.md`（答我方 07-23 字条）。
> 每个 commit 附完整红绿 diff：**上下文/红行 = 改动前的代码（≈我方 master 形态，旧符号名），绿行 = 张皓晨新加的代码**。落地时机械改名（`midr_info→midr_nds_info` 等，见《改名知会》sed 表），不改逻辑。

## 0. 背景速读

- **底座对齐近乎完美**：他们的第一个提交 `1537614c55` 是我方 07-24 交付的"07-18 后增量"回灌（作者 tukumi），7 个 bgpd 文件 + 7 个 midr-test 文件与我方 master **逐字节相同**（md5 核对），唯一例外 `bgp_midr_vty.c`——我方 master 多了 wlk 工具箱的 `midr help` 帮助文本（07-27 合并，纯插入，不构成移植障碍）。
- **真实增量** = 其上 zhc（张皓晨）07-24 一天内的 **11 个提交**，19 文件 +1191/−121，内容与 change-reply.md 描述一一对应。两对同名提交（cap PERIODIC_SYNC / don't strand）不是重复，是同题追加修。
- **移植方式**：组合补丁（`1537614c55..607282d015`）→ 轮 0 改名 sed 适配 → `git apply --directory=frr --reject` → 逐处手解 .rej（预计落在轮 1 身份变化点、结构体新增字段附近），每笔手解按合并规范给 before→after 预览。
- **判定框架**（合并规范 §6）：对方的算法/新逻辑尽取，我方后来的架构决策保留。本轮对方基于我方最新交付开发，**预计没有真正的"二选一"冲突**，只有接缝。
- **逐文件总改动量**（区间 1537614c55..607282d015 合计；括号内 = 落到我方树的对应文件名）：

| 文件 | +/− | 文件 | +/− |
|---|---|---|---|
| `bgpd/bgp_midr.c`（→`bgp_midr_nds.c`） | +331/−26 | `midr-test/cl-test/run_test.sh` | +62/−13 |
| `bgpd/bgp_midr_cl.c` | +280/−31 | `midr-test/cl-test/test_session_exclude.sh` | 新 +96 |
| `bgpd/bgp_midr_ctrl.c` | +125/−33 | `midr-test/cl-test/test_leave_rejoin.sh` | 新 +88 |
| `bgpd/bgp_midr.h`（→`bgp_midr_nds.h`） | +71/−0 | `midr-test/cl-test/configs/bgpd-g3a.conf` | 新 +28 |
| `bgpd/bgp_midr_vty.c`（→`bgp_midr_nds_vty.c`） | +20/−2 | `midr-test/cl-test/configs/bgpd-g3b.conf` | 新 +24 |
| `bgpd/bgp_midr_ctrl.h` | +7/−3 | `midr-test/cl-test/setup.sh` | +24/−7 |
| `bgpd/bgp_midr_ctrl_tcp.c` | +2/−1 | `midr-test/cl-test/check_result.sh` | +16/−0 |
| | | 其余（.gitignore/plot_cl.py/g1a.conf/teardown.sh/pm toml） | 合计 +39/−5 |

## 1. 发现清单（先看这个，再往下读逐 commit）

审查结论（2026-08-05 按批注 8–12 定稿）：**分三桶**——CL 领地照收 / LEAVE 执行与会话排除由我方自写（不移植他的 diff）/ anchor 的 NDS/ctrl 半边暂不合并待其说明。裁定详情见 §1.6，移植细案见 §5。

| # | 严重度 | 位置（文件 · 函数 · 相关提交与量） | 一句话 | 处置建议 |
|---|---|---|---|---|
| **F1** | **高** | 引爆点=c-5（`bgp_midr.c` +105/−9 里的 ANCHOR 执行段 ≈30 行）；两处涉事代码均为**底座既有、本轮零改动**：发侧 `bgp_midr_ctrl.c` `midr_ctrl_connect` 尾部→`midr_ctrl_send_peer_request`（带 `mi->local_group_id`），收侧同文件 `midr_ctrl_udp_recv` 的 PEER_REQUEST 分支（≈:835-870，"目标群≠我群丢弃"过滤） | **ANCHOR 跨群建连是半程死路**：PEER_REQUEST 携带的是**请求方自己的群号**，接收侧按"目标群 ≠ 我群"丢弃——跨群锚点请求必被对端丢弃，反向会话永不建立，锚点链路永远 Establish 不了；本端还留下反复重试 TCP 的僵尸 peer，且占住 transport 地址（S5 第一道去重会把后续 connect 静默当"复用"）。 | 锚点机制归对方负责（批注 3/10 裁定：群间建连是他们的活，我方不管内部细节）。其 NDS/ctrl 半边本轮暂不合并（§1.6 桶三），F1 作纯书面通报——"现状建不成会话，修不修归你；需要我方接收侧开口子的话提需求来谈"。我方轮 2 自有闸门改造计划，内容不外传 |
| **F2** | 中 | `midr-test/cl-test/check_result.sh`（c-7，+16 里的锚点段 12 行） | 新增 ANCHOR 测试的 PASS 判据只 grep 本端日志"尝试建连 4"，**没验证会话 Established**（文案却写 "connections established"）——所以 F1 在他们的测试里不暴露。 | anchor 半边未合并（§1.6 桶三），实测观测取消；F2 仅作为书面通报的一部分（"你们的 PASS 判据没验 Established"），修判据归对方 |
| **F1b** | 中 | 缺口在 c-11 的收口段（`bgp_midr.c` +59/−23，只扫 rep_dir 的 `midr_stop_rep_probe_entry`）与 c-5 的 `midr_nds_learn_anchor_candidate`（+44 行，起探无对应停探）；保活链=底座既有 `bgp_midr_pm.c` 收包刷 `last_seen`（本轮零改动） | **锚点群"成员"的探测无人收口**：ANCHOR 执行完只停了两个次优群**代表**的探测，灌入并起探的**成员**（如 g3b/g2b）无停探路径；PM 探测回包又刷 `last_seen` → 条目永不 expire → **自维持、永久跨群探测**。change-reply 的承诺是"探测限时、长期只留 ≤4 条锚点链路"——**代表半边兑现了**（c-11 收口），**成员半边落空**：未被选中的成员既不属于那"≤4 条链路"、探测也没有停的路径（被选中者的探测延续与长期链路意图重合，不算违背）。 | 记档 + 字条通报；收口归 CL/NDS 界面后续修 |
| **F3** | 中 | c-3 新增 `session_blacklist`（`bgp_midr.c` +82/−1 三存取函数 + `bgp_midr.h` +21）——纯内存链表，未接 `bgp_midr_store`（bgpd.db）、未接 config 写回 | "持久排除"**不跨 bgpd 重启**：重启即清空、自动重连恢复。"持久"实际指"跨自动重收敛"。 | 语义是否要跨重启，字条向 owner 确认（§6）；代码照单收 |
| **F4** | 低 | `bgp_midr_vty.c` `midr_session` DEFUN（c-3，+21/−2 里的 8 行插入，位于 S3 撞车守卫**之前**） | `midr session` 正向命令**先解排除、后过 S3 撞车守卫**——命令因守卫失败时排除已被解除（副作用先于校验）。 | 记档，顺带修放轮 2 或后备 |
| **F5** | 低 | 同 c-3：名单元素类型 `struct in_addr`=locator（transport 地址），对比键在 `midr_nds_is_session_excluded` | 排除按 **locator** 键，而节点身份是 router-id——节点换 transport 后排除静默失效（身份/排除口径错位）。 | 记档（与 1188 transport 设计的既知张力一致） |
| **F6** | 低 | c-5 新增 `t_anchor_probe_done`/`anchor_group_id[]`（`bgp_midr.h` +7）；cancel 仅在 `bgp_midr_finish`（c-5 +1 行），join 中止/手动改组路径（`midr_group_reconverge`、join_intent 作废点）均未清 | 手动改组 / join 中止**不清 anchor 状态**——迟到的定时器会按旧上下文选锚点并建连。 | 记档，轮 2 闸门重铸时一并处理 |
| **F7** | 注意 | `midr-test/pm-test/midr-pm-test.toml`（c-7，+2/−2：up/dn 两处 loss pattern） | pm-test 基线被改：上下行丢包 0 → **5%**。我方运行手册期望值（基线 rtt≈41.5ms 等）需按新基线重推。 | 验证阶段核对；若判据冲突再议是否保留 |
| **F8** | 文档侧 | 无代码改动；对象=change-reply A3 文字。参照物：我方 `bgp_midr.c` CREATE 分支（我方 commit `8fb20f2` 实现自动置代表位） | change-reply **A3 后半句不成立**："新群经引导节点自然被纳入"——CREATE 后节点可能零会话，NLRI 谁也到不了 = **CREATE 孤岛**（08-01 实测坐实，保底方案立项动因）。你的初判"CREATE 自建群说错"正确；前半句"创群自动置代表位 = 队友先前的改动"**属实**（他说的"队友"是我们）。 | 无代码影响；核对结论记 §3 |

**正面确认**（值得点名的好东西）：
- `midr_ctrl_drop_pending` 改按 (dst,type) 精确清除——**真 bug 修复**（并发多路 MEMBER_LIST_REQ 时先响应者会误清别人的重传追踪）。缺陷源头在**我方**代码（07-10 TCP 迁移的 ctrl_pending 重传队列，设计时同类型同时只有一路在途、没对并发设防），在我方原有用法下从未触发过；他的三路并发新用法暴露了它、并顺手修对——我方无需再动。
- LEAVE"无引导候选就放弃退群"（7e4385f3）——"留在原群好过无群"，比第一版"退了保持无群"明显更稳。
- 留群阈值封顶 min(入群阈值, 群内实际邻接数)（a99f159a）——不封顶则小群（2~4 人）热身期一过全员集体判"好链路不够"而散伙。
- top-3 代表复用 REP_PROBE_DONE 已有探测，零额外探测代价；锚点候选**不置 is_adjacent**避免污染留群统计，取舍正确。
- run_test.sh 开头收割陈尸 bgpd（`ip netns del` 不杀进程、pid 文件锁死新实例）——与我方已知 cl-test 坑吻合。

## 1.5 快速审阅路径：他动了你哪些代码、怎么用的、有没有你的代码连带出的问题（答批注 7）

> 高效走法：精读 §0 / §1 / 本节 / §3 / §6 即可；§2 的逐 commit diff 当**抽查**用——对某条结论存疑时再跳过去核对应 diff。本节按你关心的三问直接作答。

### A. 对你既有代码的真正"删改"只有 4 处（其余全是纯插入，不碰原有行）

| # | 函数（都在你的地盘） | 改了什么 | 风险评 |
|---|---|---|---|
| A1 | `midr_discovery_should_peer` | 单行 return 展开 + 插一条排除名单否决（c-3） | 原判据原样保留，低 |
| A2 | `midr_ctrl_recv_member_list` | **结构性重写**（c-5）：原"单路入群"改"三路分流"，原入群逻辑整体挪进 `is_join_candidate` 分支，drop_pending 从尾部提前到入口 | **本轮对你代码动得最重的一处，唯一值得逐行抽查的对象**（§2 c-5 diff）。我已核对：原路径语义保留，新增守卫（count==0 / 过期响应丢弃）只多不少 |
| A3 | `midr_ctrl_drop_pending`（+ `on_tcp_response` + tcp.c 调用点） | 签名 (type)→(dst,type)、+src 透传（c-5） | 见答疑 3：缺陷本在你代码里，他暴露并修对 |
| A4 | `midr_group_reconverge` 第 4 步 | 停探逻辑抽成 `midr_stop_rep_probe_entry`（等价重构）+ 锚点群例外分支（c-11） | 对原路径等价；例外分支是新行为 |

纯插入点（不改原行，扫一眼即可）：`midr_originate_group_update`（+1 行戳记）、`bgp_midr_init/finish`（名单/timer 配对）、`midr_ctrl_connect`（排除检查段）、`midr_nds_on_cluster_decision`（RECOMMEND 尾部追加 + 3 个新 case + LEAVE stub 变真）、VTY 两条命令（排除 add/del）。`bgp_midr_cl.c` 内部的重写（top-1→top-3 等）是他自己的领地，不算动你的代码。

### B. 他怎么用你的代码——全走正门，没有绕守卫的地方

- 退群执行复用你的 `midr_group_reconverge`（07-17 编排）；自动重加入照抄你 `midr_bootstrap_self_boot_cb` 的"开新一轮"手法（§8.32 韧性件）；
- 锚点请求复用 `midr_ctrl_send_member_request`（零新 wire 消息）；ANCHOR 建连用 `midr_ctrl_connect` 同一原语（吃到你的 S3/S5 去重 + 归属守卫 + 排除检查）；
- REP_ELECT/RESIGN 走 `midr_nds_set_capability`（能力位唯一入口——轮 2 挂靠钩因此两路通吃）；
- `learn_anchor_candidate` 是照你 `midr_nds_learn_member` 模板拷的（刻意不复用同一函数，理由成立）。

### C. "你的代码连带出的问题"清单——共 3 条

| # | 你的哪件 | 什么问题 | 状态 |
|---|---|---|---|
| C1 | ctrl_pending 重传队列（07-10 TCP 迁移） | 只按 type 清、单飞前提没对并发设防 | 他暴露 + 已修对（c-5），你无需动 |
| C2 | PEER_REQUEST 接收过滤（为 join 场景设计） | 挡死他的跨群锚点建连（= F1） | 未修，既定排保底轮 2 闸门重铸 |
| C3 | 探测目标生命周期没有"非邻接目标批量停探"原语 | 他收口锚点探测只能逐 rep 停，成员停不了（F1b 半因接口缺件） | 未修，随 F1b 归后续/轮 2 议 |

## 1.6 合并裁定（2026-08-05 批注 8–12 定稿）：三桶

| 桶 | 内容 | 处置 |
|---|---|---|
| **一：照收（他的领地/我方设计的逐字实现）** | `bgp_midr_cl.c` 全部改动（退群判定、top-3、锚点选择器、阈值封顶、调试日志）；头文件接口定义（REP_ELECT/RESIGN/ANCHOR 决策类型、ANCHOR_PROBE_DONE 触发、`anchor_reps`/`anchor_group_id`/`group_settled_at`/`session_blacklist` 字段声明）；REP_ELECT/RESIGN 执行分支（= 我方 07-23 A1 提案表格的逐字实现）；测试与拓扑（10 节点、两个新脚本、脚手架修复）；c-6 文案清理随各桶落地 | 直接移植（改名适配） |
| **二：我方自写（不移植他的 diff，参考其版本）** | ① LEAVE 执行分支 + `group_settled_at` 戳记（参考 c-2/c-9：IDLE 守卫/无群忽略/**无候选放弃退群**/reconverge(0)/候选清单开新一轮）；② 会话排除全套（参考 c-3：三存取函数 + connect/should_peer 双落点拦截 + VTY 两钩 + init/finish + MTYPE），**自写时顺手修 F4**（解除排除挪到 S3 撞车守卫之后） | 日志串与他的版本保持一致 → test_leave_rejoin / test_session_exclude 不用改就能跑；审查档与提交说明标注"NDS 执行 = 我方实现" |
| **三：暂不合并（待 zhc 说明后再议）** | anchor 的 NDS/ctrl 半边（c-5 + c-11 全部）：`learn_anchor_candidate`、RECOMMEND 分支三路请求、**`recv_member_list` 三路分流重写**、`t_anchor_probe_done`、ANCHOR 真执行、reconverge 第 4 步锚点例外 + `midr_stop_rep_probe_entry` 抽函数、drop_pending (dst,type) 签名改 + src 透传 | 为保编译：NDS 的 ANCHOR case 取 c-4 的 **stub 版**（只打日志）。后果：ANCHOR 决策永不产生，run_test"等 ANCHOR"段显示未见（非致命）、check_result 锚点段 PENDING——预期如此，记档 |

**桶三的连带**：c-11 悄悄给我方"落选代表停探"（B2 三停探点之三）开了例外——字条里连同"三停探点是否符合你们算法要求"一起要 zhc 正面回答；drop_pending 并发缺陷（C1）在单飞用法下不触发，随桶三搁置，将来要么随说明合并、要么我方自行修。

## 2. 逐 commit 精读

### c-1 `ad7b044862` — I-7 增加 REP_ELECT / REP_RESIGN 决策类型（答 A1）　〔bgp_midr.c +31 · bgp_midr.h +7〕

纯插入：枚举 +2、`midr_nds_on_cluster_decision` 两个执行分支。幂等短路（已是/已不是代表则忽略）→ `midr_nds_set_capability` 置/清 GROUP_REP 位并通告全网。CL 判定算法（谁来判、何时判）仍未做，只接好执行出口。

**点评**：形状干净，"能力位只改自己"原则遵守。**对保底轮 2 是好消息**：两个分支都经 `midr_nds_set_capability` 走，我方计划的"GROUP_REP 位翻转钩子（setter 内，建/拆挂靠）"天然两路通吃（手动 role 命令 + I-7 选举），与方案定稿"挂靠钩对齐 CL 已实现的 REP_ELECT"的预判吻合。

```diff
commit ad7b044862340e8a8361de5d1f6f6a696751e368
Author: zhc <zhang-hc22@mails.tsinghua.edu.cn>
Date:   Fri Jul 24 02:25:22 2026 +0000

    bgpd: add REP_ELECT/REP_RESIGN decision types to I-7

diff --git a/bgpd/bgp_midr.c b/bgpd/bgp_midr.c
index 23281b8082..06f2b4210a 100644
--- a/bgpd/bgp_midr.c
+++ b/bgpd/bgp_midr.c
@@ -1250,6 +1250,37 @@ void midr_nds_on_cluster_decision(struct bgp *bgp,
 		MIDR_FLOW_LOG("MIDR I-7：CREATE 自建群 %u（已置 GROUP_REP 位自任首任代表），加入流程结束（回稳态）",
 			      decision->new_group_id);
 		break;
+	case MIDR_DECISION_REP_ELECT:
+		/*
+		 * doc/change.md A1：本节点当选群代表。CL 判定算法尚未实现（稳
+		 * 态优化待办），这里先接好 NDS 侧执行：幂等检查（已是代表则短
+		 * 路，避免重复置位/重复通告）→ 置 GROUP_REP 位 → 通告全网
+		 * （set_capability 内部发 Node NLRI）。能力位只改自己的，
+		 * ownership 无碍。
+		 */
+		if (mi->local_capabilities & MIDR_CAP_GROUP_REP) {
+			MIDR_LOG("MIDR I-7：REP_ELECT 但本节点已是群代表，忽略");
+			break;
+		}
+		midr_nds_set_capability(bgp, mi->local_capabilities |
+					      MIDR_CAP_GROUP_REP);
+		MIDR_FLOW_LOG("MIDR I-7：REP_ELECT 群 %u，本节点当选代表",
+			      mi->local_group_id);
+		break;
+	case MIDR_DECISION_REP_RESIGN:
+		/*
+		 * doc/change.md A1：本节点卸任群代表。幂等检查（已不是代表则
+		 * 短路）→ 清 GROUP_REP 位 → 通告全网。
+		 */
+		if (!(mi->local_capabilities & MIDR_CAP_GROUP_REP)) {
+			MIDR_LOG("MIDR I-7：REP_RESIGN 但本节点当前不是群代表，忽略");
+			break;
+		}
+		midr_nds_set_capability(bgp, mi->local_capabilities &
+					      ~MIDR_CAP_GROUP_REP);
+		MIDR_FLOW_LOG("MIDR I-7：REP_RESIGN 群 %u，本节点卸任代表",
+			      mi->local_group_id);
+		break;
 	}
 }
 
diff --git a/bgpd/bgp_midr.h b/bgpd/bgp_midr.h
index 91c4806272..47e39eab8d 100644
--- a/bgpd/bgp_midr.h
+++ b/bgpd/bgp_midr.h
@@ -246,6 +246,13 @@ enum midr_decision_type {
 	MIDR_DECISION_LEAVE = 3,
 	MIDR_DECISION_SPLIT = 4,
 	MIDR_DECISION_CREATE = 5,
+	/*
+	 * doc/change.md A1：本节点当选/卸任群代表。判定算法（谁来判、何时判）
+	 * 是 CL 稳态优化待办，这两个类型先落地供其接入；old_group_id/
+	 * new_group_id 均取 local_group_id（角色变更不改群归属）。
+	 */
+	MIDR_DECISION_REP_ELECT = 6,
+	MIDR_DECISION_REP_RESIGN = 7,
 };
 
 struct midr_node_evidence {
```

### c-2 `9a9b1afacf` — CL 稳态退群判定 + NDS 自动重加入（答 B1-Q1）　〔bgp_midr.c +54/−2 · bgp_midr.h +8 · bgp_midr_cl.c +71/−6〕

三件事：① `struct bgp_midr` 新增 `group_settled_at`（monotime，唯一写手 `midr_originate_group_update`）；② CL 新增 `cl_handle_periodic_sync`——接入原 stub 的 PERIODIC_SYNC 分支，复用 `cl_count_good_member_links` 对**当前所在群**计好链路，跌破阈值输出 LEAVE；三道守卫（无群跳过 / 本节点是代表跳过[代表退群需先卸任，A1 算法未做] / 群号变化不足 60s 跳过[EWMA 热身]）；③ NDS 的 LEAVE 分支从 stub 变真：守卫（join_phase==IDLE、有群号）→ `midr_group_reconverge(bgp, 0)` → 复用 §8.32 候选清单自动重开一轮加入。

**点评**：
- 热身闸门用 `monotime` ✓；守卫方向都对。
- "无候选保持无群"的分支在 c-9（7e4385f3）被改成**无候选直接放弃退群**——读本 commit 时注意最终语义以 c-9 为准。
- LEAVE 落地后节点群号=0。与保底方案"⑧A 引导节点群号 0"存在**群号 0 语义重载**（无群 vs 引导专用），轮 2 闸门判 BOOTSTRAP 能力位、不判群 0，无实际冲突，记档。
- 落地接缝预告：`midr_originate_group_update` 是我方轮 1 的身份变化点之一（node_upsert 收编），此处必出 .rej，手解时把 `group_settled_at` 戳记加在我方现行函数体里。

```diff
commit 9a9b1afacf6c831592010eefb9ddaac39f5724bf
Author: zhc <zhang-hc22@mails.tsinghua.edu.cn>
Date:   Fri Jul 24 03:34:50 2026 +0000

    bgpd: implement CL periodic LEAVE judgement and NDS auto-rejoin

diff --git a/bgpd/bgp_midr.c b/bgpd/bgp_midr.c
index 06f2b4210a..7c048c67c9 100644
--- a/bgpd/bgp_midr.c
+++ b/bgpd/bgp_midr.c
@@ -1114,6 +1114,8 @@ void midr_originate_group_update(struct bgp *bgp, uint32_t new_group_id,
 		return;
 
 	bgp->midr_info->local_group_id = new_group_id;
+	/* B1：唯一写手，见 struct bgp_midr.group_settled_at 处注释。 */
+	bgp->midr_info->group_settled_at = monotime(NULL);
 
 	/* Re-originate the local Node NLRI carrying the new TLV 1185 */
 	midr_propagate_self(bgp, MIDR_ORIGIN_GROUP_UPDATE);
@@ -1123,6 +1125,9 @@ void midr_originate_group_update(struct bgp *bgp, uint32_t new_group_id,
 			   new_group_id);
 }
 
+/* B1：LEAVE 分支重开加入轮，定义在本文件后段的 §8.32 bootstrap 韧性一节。 */
+static void midr_bootstrap_start_attempt(struct bgp *bgp); /* forward */
+
 void midr_nds_on_cluster_decision(struct bgp *bgp,
 				  const struct midr_cluster_decision *decision)
 {
@@ -1188,8 +1193,55 @@ void midr_nds_on_cluster_decision(struct bgp *bgp,
 			      decision->new_group_id, mi->join_members);
 		break;
 	case MIDR_DECISION_LEAVE:
-		/* 待办 2：撤销 group-id 通告 + 经 I-2 停止相关探测（未实现）。 */
-		MIDR_LOG("MIDR I-7：LEAVE 群 %u（stub）", decision->old_group_id);
+		/*
+		 * doc/change.md B1-Q1，选项(a)：退群后清群号、自动重新走一遍
+		 * 加入流程——而不是停在"群号=0"等外部决策（(b)），也不是整体
+		 * 下线（那是 midr shutdown 的语义，(c)）。守卫：只在真正稳态
+		 * （join_phase==IDLE）时处理，避免跟其它在途加入/建群冲突；
+		 * 本节点已无群号时视为过期通知，忽略。
+		 */
+		if (mi->join_phase != MIDR_JOIN_IDLE) {
+			MIDR_LOG("MIDR I-7：LEAVE 但不在稳态（join_phase=%d），忽略",
+				 mi->join_phase);
+			break;
+		}
+		if (mi->local_group_id == 0) {
+			MIDR_LOG("MIDR I-7：LEAVE 但本节点当前无群，忽略");
+			break;
+		}
+		{
+			uint32_t left_gid = mi->local_group_id;
+
+			/* 清群号、拆本群邻接、停非本群代表探测、重通告（群号 0）。 */
+			midr_group_reconverge(bgp, 0);
+
+			/*
+			 * 自动重开一轮加入，复用 §8.32 候选引导清单——与
+			 * midr_bootstrap_self_boot_cb 相同的"开新一轮"手法：置
+			 * 意图、清 failed 标记、游标指表头、发第一跳。无候选
+			 * 可用时保持无群状态，等运维补 `midr bootstrap` 候选，
+			 * 或以后有别的触发路径。
+			 */
+			if (mi->bootstrap_list &&
+			    !list_isempty(mi->bootstrap_list)) {
+				struct listnode *bn;
+				struct midr_bootstrap_entry *b;
+
+				mi->join_intent = true;
+				for (ALL_LIST_ELEMENTS_RO(mi->bootstrap_list,
+							  bn, b))
+					b->failed = false;
+				mi->bootstrap_cur =
+					listhead(mi->bootstrap_list);
+				MIDR_FLOW_LOG("MIDR I-7：LEAVE 群 %u，自动重新加入（%u 个引导候选）",
+					      left_gid,
+					      listcount(mi->bootstrap_list));
+				midr_bootstrap_start_attempt(bgp);
+			} else {
+				MIDR_FLOW_LOG("MIDR I-7：LEAVE 群 %u，无引导候选可用，节点保持无群状态",
+					      left_gid);
+			}
+		}
 		break;
 	case MIDR_DECISION_SPLIT:
 		midr_originate_group_update(bgp, decision->new_group_id,
diff --git a/bgpd/bgp_midr.h b/bgpd/bgp_midr.h
index 47e39eab8d..0e171d2487 100644
--- a/bgpd/bgp_midr.h
+++ b/bgpd/bgp_midr.h
@@ -302,6 +302,14 @@ struct bgp_midr {
 	uint32_t local_capabilities; /* local capability bitmap (TLV 1187) */
 	struct list *rep_dir;	     /* list of struct midr_rep_entry (rep directory) */
 	midr_global_view_cb cl_callback;
+	/*
+	 * B1（doc/change.md）：local_group_id 最近一次实际变化（含首次落定）
+	 * 的本地时钟时间戳，唯一写手是 midr_originate_group_update()。CL 的
+	 * PERIODIC_SYNC 退群判定拿它做热身闸门——群号刚变化不足
+	 * MIDR_JOIN_PROBE_WAIT_SECS 秒时跳过评估，否则会在长期 EWMA 还没收
+	 * 敛的链路上误判"好链路不够"，导致刚入群就抖动着又退群。
+	 */
+	time_t group_settled_at;
 
 	/* === Local transport address (TLV 1188) + graceful shutdown === */
 	struct in_addr local_transport_addr; /* our reachable locator */
diff --git a/bgpd/bgp_midr_cl.c b/bgpd/bgp_midr_cl.c
index 1df400adde..b0b2b68ff5 100644
--- a/bgpd/bgp_midr_cl.c
+++ b/bgpd/bgp_midr_cl.c
@@ -26,6 +26,7 @@
 #include "log.h"
 #include "prefix.h"
 #include "linklist.h"
+#include "monotime.h"
 
 #include "bgpd/bgpd.h"
 #include "bgpd/bgp_midr.h"
@@ -228,8 +229,13 @@ static void cl_handle_rep_probe_done(struct bgp *bgp,
  * =========================================================================*/
 
 /*
- * 统计目标群（mi->join_group_id）内满足入群条件的 is_adjacent 邻居数量，
- * 并收集用于日志的最差 RTT 和最差 loss_rate（便于排查未达标原因）。
+ * 统计 target_group_id 群内满足入群阈值条件的 is_adjacent 邻居数量，并收集
+ * 用于日志的最差 RTT 和最差 loss_rate（便于排查未达标原因）。
+ *
+ * 两处复用同一把尺子：MEMBER_PROBE_DONE 拿它评估候选群（target=join_group_id）
+ * 决定要不要 JOIN；PERIODIC_SYNC（B1，doc/change.md）拿它评估本节点当前所在
+ * 群（target=local_group_id）决定要不要 LEAVE——入群/留群用同一阈值，保持
+ * 对称。
  */
 static size_t cl_count_good_member_links(const struct bgp *bgp,
 					 const struct midr_global_view *gv,
@@ -324,6 +330,64 @@ static void cl_handle_member_probe_done(struct bgp *bgp,
 	midr_nds_on_cluster_decision(bgp, &d);
 }
 
+/* ===========================================================================
+ * PERIODIC_SYNC 处理（B1，doc/change.md：稳态退群判定）
+ * =========================================================================*/
+
+/*
+ * 稳态退群判定：复用 cl_count_good_member_links() 对本节点当前所在群
+ * （而非候选群）计好链路数，跌破 MIDR_CL_MIN_GOOD_LINKS 时输出 LEAVE——与
+ * "入群"用同一把尺子，够格才留、不够格就走。
+ *
+ * 两个前置守卫：
+ *   - 本节点是群代表时不评估：代表退群目前没有"先卸任再走"的编排（A1 的
+ *     REP_ELECT/REP_RESIGN 判定算法还没做），贸然退群会让整群瞬间失去代表、
+ *     答不了 MEMBER_LIST，留给后续把 A1 接上后再一并处理。
+ *   - 群号刚变化不足 MIDR_JOIN_PROBE_WAIT_SECS 秒不评估：给 PM 长期 EWMA 留
+ *     够收敛时间，否则刚 JOIN/CREATE 完成时群内链路数据还不够，会被误判成
+ *     "好链路不够"立即又 LEAVE，形成抖动。
+ */
+static void cl_handle_periodic_sync(struct bgp *bgp,
+				    const struct midr_global_view *gv)
+{
+	struct bgp_midr *mi = bgp->midr_info;
+	uint32_t worst_rtt = 0;
+	double worst_loss = 0.0;
+	size_t good_links;
+	struct midr_cluster_decision d = {};
+
+	if (mi->local_group_id == 0) {
+		MIDR_LOG("MIDR CL: PERIODIC_SYNC — 本节点当前无群，跳过退群判定");
+		return;
+	}
+	if (mi->local_capabilities & MIDR_CAP_GROUP_REP) {
+		MIDR_LOG("MIDR CL: PERIODIC_SYNC — 本节点是群代表，跳过退群判定（待 A1 接上）");
+		return;
+	}
+	if (monotime(NULL) - mi->group_settled_at < MIDR_JOIN_PROBE_WAIT_SECS) {
+		MIDR_LOG("MIDR CL: PERIODIC_SYNC — 群号刚变化不足 %d 秒，跳过退群判定（等 EWMA 热身）",
+			 MIDR_JOIN_PROBE_WAIT_SECS);
+		return;
+	}
+
+	good_links = cl_count_good_member_links(bgp, gv, mi->local_group_id,
+						&worst_rtt, &worst_loss);
+	if (good_links >= MIDR_CL_MIN_GOOD_LINKS) {
+		MIDR_LOG("MIDR CL: PERIODIC_SYNC — 群 %u 仍有 %zu/%u 条好链路，留群",
+			 mi->local_group_id, good_links, MIDR_CL_MIN_GOOD_LINKS);
+		return;
+	}
+
+	d.decision_type = MIDR_DECISION_LEAVE;
+	d.old_group_id = mi->local_group_id;
+	d.new_group_id = 0;
+	MIDR_FLOW_LOG("MIDR CL: PERIODIC_SYNC → 群 %u 仅 %zu/%u 条好链路"
+		      "（最差 rtt=%u us, loss=%.4f），LEAVE",
+		      mi->local_group_id, good_links, MIDR_CL_MIN_GOOD_LINKS,
+		      worst_rtt, worst_loss);
+	midr_nds_on_cluster_decision(bgp, &d);
+}
+
 /* ===========================================================================
  * I-3 主回调
  * =========================================================================*/
@@ -383,11 +447,12 @@ static void midr_cl_on_global_view(struct bgp *bgp,
 
 	case MIDR_TRIGGER_PERIODIC_SYNC:
 		/*
-		 * 周期同步（每 MIDR_PERIODIC_SYNC_INTERVAL 秒）：
-		 * 稳态实现：检查留群条件（长期 RTT < 40ms，≥3 节点），
-		 * 不满足时触发换群或退群（stub）。
+		 * 周期同步（每 MIDR_PERIODIC_SYNC_INTERVAL 秒）：B1（doc/
+		 * change.md）稳态退群判定，见 cl_handle_periodic_sync()。
+		 * 换群（选到更优群后主动切换）仍是待办，退群判好之后 NDS 会
+		 * 自动重新走一遍加入流程，效果上覆盖了"退群+另择新群"的场景。
 		 */
-		MIDR_LOG("MIDR CL: PERIODIC_SYNC — 稳态分群重评估（stub）");
+		cl_handle_periodic_sync(bgp, gv);
 		break;
 
 	case MIDR_TRIGGER_NODE_CHANGE:
```

### c-3 `c7b77315b5` — `no midr session` 改为持久排除（答 B1-Q2）　〔bgp_midr.c +82/−1 · bgp_midr.h +21 · bgp_midr_ctrl.c +16 · bgp_midr_vty.c +21/−2〕

新增 `session_blacklist`（`struct in_addr *` 列表，init/finish 配对）+ 三个存取函数；排除检查加在**两处**：`midr_ctrl_connect`（所有自动建连路径唯一共用落点——connect_group 不经 should_peer 闸门，只在闸门挡是挡不住重收敛悄悄连回来的）与 `midr_discovery_should_peer`（防"仅探测"路径错标 is_adjacent）；VTY：`no midr session` 拆完加名单，`midr session` 正向命令先移出名单（运维显式重连必须能覆盖排除）。

**点评**：
- 两处落点的选择论证正确（connect_group 绕过闸门是真的）。
- **F3**：名单纯内存。"持久"= 跨重收敛，不跨 bgpd 重启、不写配置。是否该跨重启（进 bgpd.db 像 bootstrap 种子那样）归 owner 拍板，字条确认。
- **F4**：正向命令 `midr session` 里 `midr_nds_session_exclude_del` 执行在 S3 撞车守卫**之前**——命令被守卫拒绝时排除已解除。低危（重敲 no midr session 可恢复），记档。
- **F5**：键是 locator；节点换 transport 后排除失效。
- **保底轮 2 注意**：轮 2 要把 `midr_discovery_should_peer` 重铸为接收侧三判据——**重铸时必须保留这里新加的排除检查**（列入轮 2 防重走表）。

```diff
commit c7b77315b567c326ce78a5446c2261687dc66753
Author: zhc <zhang-hc22@mails.tsinghua.edu.cn>
Date:   Fri Jul 24 03:41:49 2026 +0000

    bgpd: make `no midr session` a persistent exclusion

diff --git a/bgpd/bgp_midr.c b/bgpd/bgp_midr.c
index 7c048c67c9..997af60487 100644
--- a/bgpd/bgp_midr.c
+++ b/bgpd/bgp_midr.c
@@ -43,6 +43,7 @@ DEFINE_MTYPE_STATIC(BGPD, MIDR_NODE_ENTRY, "MIDR node entry");
 DEFINE_MTYPE_STATIC(BGPD, MIDR_LINK_ENTRY, "MIDR link entry");
 DEFINE_MTYPE_STATIC(BGPD, MIDR_REP_ENTRY, "MIDR rep directory entry");
 DEFINE_MTYPE_STATIC(BGPD, MIDR_BOOTSTRAP_ENTRY, "MIDR bootstrap candidate");
+DEFINE_MTYPE_STATIC(BGPD, MIDR_SESSION_EXCLUDE, "MIDR excluded session");
 
 /* ===========================================================================
  * Hash helpers (node table is keyed by node_id prefix)
@@ -184,6 +185,65 @@ static bool midr_global_view_del_link(struct midr_global_view *gv,
 	return false;
 }
 
+/* ===========================================================================
+ * B1-Q2（doc/change.md）：`no midr session` 持久排除名单
+ * =========================================================================*/
+
+bool midr_nds_is_session_excluded(struct bgp *bgp, struct in_addr locator)
+{
+	struct bgp_midr *mi;
+	struct listnode *node;
+	struct in_addr *a;
+
+	if (!bgp || !bgp->midr_info || !bgp->midr_info->session_blacklist)
+		return false;
+	mi = bgp->midr_info;
+
+	for (ALL_LIST_ELEMENTS_RO(mi->session_blacklist, node, a))
+		if (a->s_addr == locator.s_addr)
+			return true;
+	return false;
+}
+
+void midr_nds_session_exclude_add(struct bgp *bgp, struct in_addr locator)
+{
+	struct bgp_midr *mi;
+	struct in_addr *a;
+
+	if (!bgp || !bgp->midr_info || !bgp->midr_info->session_blacklist)
+		return;
+	mi = bgp->midr_info;
+
+	if (midr_nds_is_session_excluded(bgp, locator))
+		return; /* 已在名单，幂等 */
+
+	a = XMALLOC(MTYPE_MIDR_SESSION_EXCLUDE, sizeof(*a));
+	*a = locator;
+	listnode_add(mi->session_blacklist, a);
+	MIDR_FLOW_LOG("MIDR B1-Q2：%pI4 加入会话排除名单（持久排除，不再自动重连）",
+		      &locator);
+}
+
+void midr_nds_session_exclude_del(struct bgp *bgp, struct in_addr locator)
+{
+	struct bgp_midr *mi;
+	struct listnode *node;
+	struct in_addr *a;
+
+	if (!bgp || !bgp->midr_info || !bgp->midr_info->session_blacklist)
+		return;
+	mi = bgp->midr_info;
+
+	for (ALL_LIST_ELEMENTS_RO(mi->session_blacklist, node, a))
+		if (a->s_addr == locator.s_addr) {
+			listnode_delete(mi->session_blacklist, a);
+			XFREE(MTYPE_MIDR_SESSION_EXCLUDE, a);
+			MIDR_FLOW_LOG("MIDR B1-Q2：%pI4 移出会话排除名单（运维手工 midr session 显式覆盖）",
+				      &locator);
+			return;
+		}
+}
+
 /* ===========================================================================
  * NDS node table
  * =========================================================================*/
@@ -213,8 +273,20 @@ static bool midr_discovery_should_peer(struct bgp *bgp,
 				       const struct midr_node_entry *entry)
 {
 	struct bgp_midr *mi = bgp->midr_info;
+	struct prefix locator;
+
+	if (entry->group_id == 0 || entry->group_id != mi->local_group_id)
+		return false;
 
-	return entry->group_id != 0 && entry->group_id == mi->local_group_id;
+	/* B1-Q2（doc/change.md）：运维 `no midr session` 持久排除的节点，哪怕
+	 * 仍同群，也不再自动纳入邻居——否则下一次发现/重收敛会把它悄悄连
+	 * 回来，运维命令形同虚设。 */
+	midr_node_get_locator(entry, &locator);
+	if (locator.family == AF_INET &&
+	    midr_nds_is_session_excluded(bgp, locator.u.prefix4))
+		return false;
+
+	return true;
 }
 
 /*
@@ -1993,6 +2065,7 @@ void bgp_midr_init(struct bgp *bgp)
 	mi->local_capabilities = 0;
 	mi->rep_dir = list_new();
 	mi->bootstrap_list = list_new(); /* §8.32 候选引导节点清单 */
+	mi->session_blacklist = list_new(); /* B1-Q2 会话排除名单 */
 	mi->perf_seqno = 0;
 	mi->cap_seqno = 0;
 
@@ -2065,6 +2138,14 @@ void bgp_midr_finish(struct bgp *bgp)
 		list_delete(&mi->bootstrap_list);
 		mi->bootstrap_cur = NULL;
 	}
+	if (mi->session_blacklist) { /* B1-Q2 排除名单 */
+		struct listnode *node, *nnode;
+		struct in_addr *a;
+
+		for (ALL_LIST_ELEMENTS(mi->session_blacklist, node, nnode, a))
+			XFREE(MTYPE_MIDR_SESSION_EXCLUDE, a);
+		list_delete(&mi->session_blacklist);
+	}
 
 	XFREE(MTYPE_BGP_MIDR, mi);
 	bgp->midr_info = NULL;
diff --git a/bgpd/bgp_midr.h b/bgpd/bgp_midr.h
index 0e171d2487..693211d122 100644
--- a/bgpd/bgp_midr.h
+++ b/bgpd/bgp_midr.h
@@ -311,6 +311,14 @@ struct bgp_midr {
 	 */
 	time_t group_settled_at;
 
+	/*
+	 * B1-Q2（doc/change.md）：`no midr session` 持久排除名单——list of
+	 * `struct in_addr *`（locator，与 midr session 命令按同一地址操作）。
+	 * 只影响"自动重连"（midr_ctrl_connect / midr_discovery_should_peer），
+	 * 不影响运维用 `midr session` 手工显式重连（那条路径先移出名单）。
+	 */
+	struct list *session_blacklist;
+
 	/* === Local transport address (TLV 1188) + graceful shutdown === */
 	struct in_addr local_transport_addr; /* our reachable locator */
 	bool transport_addr_set;	     /* operator configured one */
@@ -522,6 +530,19 @@ extern struct in_addr midr_nds_rid_by_transport(struct bgp *bgp,
 /* ⑦ `no midr neighbor` 清账：按地址反查节点表条目并 detach 全套（停探+删 link+
  * 清 is_adjacent+拆会话）。查到返回 true，查不到 false（调用方退化为只拆会话）。 */
 extern bool midr_nds_detach_by_locator(struct bgp *bgp, struct in_addr addr);
+
+/*
+ * B1-Q2（doc/change.md）：`no midr session` 持久排除名单存取。add/del 由 VTY
+ * 的 `no midr session` / `midr session` 调用；is_excluded 由
+ * midr_discovery_should_peer（本文件）与 midr_ctrl_connect（bgp_midr_ctrl.c）
+ * 调用，拦截自动重连（发现阶段建邻居、换组/退群重收敛的 connect_group）。
+ */
+extern bool midr_nds_is_session_excluded(struct bgp *bgp,
+					 struct in_addr locator);
+extern void midr_nds_session_exclude_add(struct bgp *bgp,
+					 struct in_addr locator);
+extern void midr_nds_session_exclude_del(struct bgp *bgp,
+					 struct in_addr locator);
 extern bool midr_rep_dir_del(struct bgp *bgp, uint32_t group_id,
 			     struct in_addr rep_transport);
 extern void midr_rep_dir_clear(struct bgp *bgp);
diff --git a/bgpd/bgp_midr_ctrl.c b/bgpd/bgp_midr_ctrl.c
index 6786f17bc9..872196bd63 100644
--- a/bgpd/bgp_midr_ctrl.c
+++ b/bgpd/bgp_midr_ctrl.c
@@ -987,6 +987,22 @@ void midr_ctrl_connect(struct bgp *bgp, const struct midr_node_entry *entry)
 	/* Peer with the node's real reachable address (TLV 1188), not its
 	 * router-id; router-id is only an identity and may be unroutable. */
 	midr_node_get_locator(entry, &locator);
+
+	/*
+	 * B1-Q2（doc/change.md）：运维 `no midr session` 持久排除的地址，任何
+	 * 自动路径（发现建邻居、connect_group 换组/退群重收敛）都不得在这里
+	 * 悄悄把会话建回来——这正是 change.md 里"两头不靠"问题的根：
+	 * connect_group 直接按群号遍历成员调用本函数，完全不经
+	 * midr_discovery_should_peer 那道闸门。此处补上是唯一能覆盖所有调用
+	 * 路径的地方。`midr session`（手工escape hatch）不走本函数，不受影响。
+	 */
+	if (locator.family == AF_INET &&
+	    midr_nds_is_session_excluded(bgp, locator.u.prefix4)) {
+		MIDR_LOG("midr_ctrl: %pFX 在会话排除名单中，跳过自动建连",
+			 &entry->node_id);
+		return;
+	}
+
 	prefix2sockunion(&locator, &su);
 
 	/*
diff --git a/bgpd/bgp_midr_vty.c b/bgpd/bgp_midr_vty.c
index 8549803536..3495d9b628 100644
--- a/bgpd/bgp_midr_vty.c
+++ b/bgpd/bgp_midr_vty.c
@@ -120,6 +120,14 @@ DEFUN(midr_session,
 		return CMD_WARNING_CONFIG_FAILED;
 	}
 
+	/*
+	 * B1-Q2（doc/change.md）：手工敲这条命令是运维显式意图，必须能覆盖此
+	 * 前的 `no midr session` 排除——否则下一次自动重收敛（connect_group）
+	 * 又会被排除名单挡住，运维刚建好的会话反而在下一次换组/退群时消失，
+	 * 从"手工建连"退化成"手工建一次性连接"。
+	 */
+	midr_nds_session_exclude_del(bgp, su.sin.sin_addr);
+
 	/*
 	 * S3 撞车守卫：必须拦在 peer_remote_as 之前——它对已存在 peer 会直接复用，
 	 * ASN 不同还静默改 AS（bgpd.c peer_as_change），随后整形把活的 underlay
@@ -219,7 +227,17 @@ DEFUN(no_midr_session,
 	if (!midr_nds_detach_by_locator(bgp, su.sin.sin_addr))
 		peer_delete(peer);
 
-	vty_out(vty, "MIDR session %s removed\n", argv[3]->arg);
+	/*
+	 * B1-Q2（doc/change.md），选项(b)：持久排除而非临时拔线——运维显式敲
+	 * 这条命令表达"不想再跟这个节点做邻居"，不该被下一次自动重收敛
+	 * （换组/退群时的 connect_group）悄悄连回来。写名单在 detach 之后，
+	 * 不影响本次清账本身。
+	 */
+	midr_nds_session_exclude_add(bgp, su.sin.sin_addr);
+
+	vty_out(vty,
+		"MIDR session %s removed and persistently excluded (use `midr session %s remote-as <ASN>` to reconnect)\n",
+		argv[3]->arg, argv[3]->arg);
 	return CMD_SUCCESS;
 }
 
@@ -1004,7 +1022,8 @@ static void bgp_midr_print_help(struct vty *vty, bool color)
 		"        旧名 midr neighbor 过渡期仍可用(不再出现在补全里)\n");
 	vty_out(vty, "    %sno midr session <IP>%s\n", C_CMD, C_RST);
 	vty_out(vty,
-		"        拆一条 MIDR 会话并清账(带守卫:运维会话拒删;旧名 no midr neighbor 同上)\n");
+		"        拆一条 MIDR 会话并清账，且持久排除该地址(不会被下次自动重收敛连回来；"
+		"带守卫:运维会话拒删；重敲 midr session <IP> remote-as <ASN> 可解除排除；旧名 no midr neighbor 同上)\n");
 	vty_out(vty, "    %smidr role bootstrap%s\n", C_CMD, C_RST);
 	vty_out(vty, "        将本节点设为 bootstrap(引导)节点\n");
 	vty_out(vty, "    %sno midr role bootstrap%s\n", C_CMD, C_RST);
```

### c-4 `fa788094f5` — CL 保留 top-3 代表 + 新增 ANCHOR 决策类型（答 B2/疑2 上半）　〔bgp_midr_cl.c +180/−23 · bgp_midr.h +28 · bgp_midr.c +12〕

`cl_handle_rep_probe_done` 从"单一最优"改插入排序维护前 3 名（比较器抽成 `cl_rep_is_better`，含 group_id 稳定并列裁决）；RECOMMEND 决策新增 `anchor_reps`（第 2/3 名，借用指针、仅同步调用期间有效）；新增 `MIDR_TRIGGER_ANCHOR_PROBE_DONE` / `MIDR_DECISION_ANCHOR` / `mi->anchor_group_id[2]`；CL 侧新增 `cl_select_anchor_candidates`（目标群内按**相对排名**选至多 2 个——刻意不用入群绝对阈值，跨群链路天然差、绝对线会把候选筛没）与 `cl_handle_anchor_probe_done`（两槽位各选 2、合并 evidence、输出 ANCHOR）。本 commit 中 NDS 的 ANCHOR 执行分支还是占位日志（c-5 接线）。

**点评**：
- 插入排序、借用指针的生命周期管理（调用后 `list_delete`）、CREATE 路径不分配 anchor_reps 的判空——都对。
- "相对排名而非绝对及格线"的论证成立，这与保底方案"跨群指标死循环"的观察一致。
- **轮 2 对接点**：所谓"CL 联络集合"目前**没有持久载体**——evidence 用完即弃、`anchor_group_id[]` 执行完清零。轮 2 第三判据"对方在我 CL 联络集合"需要先定这个集合存哪、活多久；且接收侧视角是"**对方**的 CL 选了我"，本端 CL 并没有选它——三判据的对齐要按这个不对称形状来。

```diff
commit fa788094f5a0aceaa66ccf6f4c346ef98f2c3437
Author: zhc <zhang-hc22@mails.tsinghua.edu.cn>
Date:   Fri Jul 24 03:49:12 2026 +0000

    bgpd: retain top-3 reps in CL and add ANCHOR decision type

diff --git a/bgpd/bgp_midr.c b/bgpd/bgp_midr.c
index 997af60487..53d86b1661 100644
--- a/bgpd/bgp_midr.c
+++ b/bgpd/bgp_midr.c
@@ -1405,6 +1405,18 @@ void midr_nds_on_cluster_decision(struct bgp *bgp,
 		MIDR_FLOW_LOG("MIDR I-7：REP_RESIGN 群 %u，本节点卸任代表",
 			      mi->local_group_id);
 		break;
+	case MIDR_DECISION_ANCHOR:
+		/*
+		 * B2/疑2（doc/change.md）：CL 选出的锚点候选（decision->evidence，
+		 * 至多 4 条 node_id+metrics）。NDS 侧的请求成员列表/限时探测/
+		 * 触发本决策那半套编排是 B2/疑2（下）的活；这里先接执行分支占位
+		 * （待办：对 evidence 里每条按 node_id 查 global_view 拿到完整
+		 * entry，逐条 midr_ctrl_connect()，与 connect_group 同一原语）。
+		 */
+		MIDR_LOG("MIDR I-7：ANCHOR 收到 %u 个锚点候选（stub，执行编排见 B2/疑2 下）",
+			 decision->evidence ? listcount(decision->evidence)
+					     : 0);
+		break;
 	}
 }
 
diff --git a/bgpd/bgp_midr.h b/bgpd/bgp_midr.h
index 693211d122..d5d86cb941 100644
--- a/bgpd/bgp_midr.h
+++ b/bgpd/bgp_midr.h
@@ -237,6 +237,12 @@ enum midr_trigger_type {
 	MIDR_TRIGGER_CAPABILITY_UPDATE = 3, /* TLV 1187 capability update */
 	MIDR_TRIGGER_PERIODIC_SYNC = 4,	    /* periodic sync timer */
 	MIDR_TRIGGER_NODE_CHANGE = 5,	    /* node join/leave/expire */
+	/*
+	 * B2/疑2（doc/change.md）：两个次优群的候选成员限时探测完成。NDS 在
+	 * RECOMMEND 阶段向两个次优代表要来成员列表、探测 MIDR_JOIN_PROBE_WAIT_SECS
+	 * 秒后发出，交 CL 选锚点（cl_handle_anchor_probe_done → I-7 ANCHOR）。
+	 */
+	MIDR_TRIGGER_ANCHOR_PROBE_DONE = 6,
 };
 
 /* §2.6 I-7 clustering decision */
@@ -253,6 +259,13 @@ enum midr_decision_type {
 	 */
 	MIDR_DECISION_REP_ELECT = 6,
 	MIDR_DECISION_REP_RESIGN = 7,
+	/*
+	 * B2/疑2（doc/change.md，采纳方案）：群间锚点连接。不改变本节点的
+	 * group_id（old/new_group_id 均取 local_group_id，纯记录用）——真正
+	 * 的内容在 evidence：至多 4 个跨群锚点候选（node_id + 探测指标），NDS
+	 * 收到后对每条直接 midr_ctrl_connect()。
+	 */
+	MIDR_DECISION_ANCHOR = 8,
 };
 
 struct midr_node_evidence {
@@ -266,6 +279,13 @@ struct midr_cluster_decision {
 	uint32_t old_group_id;
 	struct prefix recommended_rep; /* only for RECOMMEND */
 	struct list *evidence;	       /* list of struct midr_node_evidence */
+	/*
+	 * B2/疑2：仅 RECOMMEND 有效，最多 2 个次优代表（探测中顺带得到，未被
+	 * 选中的第 2/3 名）。元素是借用指针，指向 mi->rep_dir 里的
+	 * struct midr_rep_entry，只在本次 I-7 同步调用期间有效——NDS 拿它去发
+	 * MEMBER_LIST_REQ，不得跨调用保存。候选不足 2 个时可能只有 0/1 个。
+	 */
+	struct list *anchor_reps;
 };
 
 /* §2.4 I-3 callback registered by the clustering (CL) module */
@@ -353,6 +373,14 @@ struct bgp_midr {
 	uint32_t join_group_id;	      /* group joined (for show midr join) */
 	uint32_t join_members;	      /* members we initiated sessions to */
 
+	/*
+	 * B2/疑2（doc/change.md）：正在评估的两个次优群号（RECOMMEND 时从
+	 * CL 回灌的 anchor_reps 记下），0 = 该槽位无候选。NDS 向这两个群的
+	 * 代表发 MEMBER_LIST_REQ、限时探测后发 ANCHOR_PROBE_DONE，CL 据此
+	 * 重新从 gv->nodes 里按群号筛候选（见 cl_handle_anchor_probe_done）。
+	 */
+	uint32_t anchor_group_id[2];
+
 	/* === Control channel — independent of PM ===
 	 * 端口 5859 上并存两条传输 (内核 TCP/UDP 端口空间独立):
 	 *  - UDP: PEER_REQUEST (反向建连 nudge) + ctrl_pending 重传队列;
diff --git a/bgpd/bgp_midr_cl.c b/bgpd/bgp_midr_cl.c
index b0b2b68ff5..d6eba775e5 100644
--- a/bgpd/bgp_midr_cl.c
+++ b/bgpd/bgp_midr_cl.c
@@ -24,6 +24,7 @@
 #include <zebra.h>
 
 #include "log.h"
+#include "memory.h"
 #include "prefix.h"
 #include "linklist.h"
 #include "monotime.h"
@@ -32,6 +33,8 @@
 #include "bgpd/bgp_midr.h"
 #include "bgpd/bgp_midr_cl.h"
 
+DEFINE_MTYPE_STATIC(BGPD, MIDR_NODE_EVIDENCE, "MIDR node evidence");
+
 /* ===========================================================================
  * CL 策略阈值
  * =========================================================================*/
@@ -149,12 +152,37 @@ static uint32_t cl_max_group_id(const struct midr_global_view *gv)
  * REP_PROBE_DONE 处理
  * =========================================================================*/
 
+/*
+ * 判断 cand（配其链路 cand_link）排名是否严格优于 best（配 best_link）：
+ *   长期 RTT 更低 → 丢包率更低 → 带宽分数更高 → group_id 更小（稳定排序）。
+ * best 为 NULL（尚无候选）时 cand 总是更优。抽成独立函数是因为 B2/疑2 的
+ * 前 3 名排序需要反复用它（不只是找单一最优）。
+ */
+static bool cl_rep_is_better(const struct midr_rep_entry *cand_r,
+			     const struct midr_link_entry *cand_link,
+			     const struct midr_rep_entry *best_r,
+			     const struct midr_link_entry *best_link)
+{
+	if (!best_r)
+		return true;
+	if (cl_metrics_is_better(&cand_link->long_term, &best_link->long_term))
+		return true;
+	return cand_link->long_term.rtt_us == best_link->long_term.rtt_us &&
+	       cand_link->long_term.loss_rate ==
+		       best_link->long_term.loss_rate &&
+	       cand_link->long_term.bw_score == best_link->long_term.bw_score &&
+	       cand_r->group_id < best_r->group_id;
+}
+
 /*
  * 从 mi->rep_dir（群代表目录）中，结合 gv->links 的长期探测指标，选出性能最优的
- * 群代表，经 I-7 RECOMMEND 回灌。
+ * 群代表，经 I-7 RECOMMEND 回灌；同时保留第 2、3 名（B2/疑2，doc/change.md：
+ * 群间锚点连接方案），随 RECOMMEND 一并回灌给 NDS 供其请求这两个次优群的成员
+ * 列表。REP_PROBE_DONE 本来就已对目录里每个代表探测过一轮，第 2/3 名不需要
+ * 任何额外探测代价，只是原先探完即弃。
  *
  * 候选筛选条件：链路状态 UP 且已有探测数据（rtt_us > 0）。
- * 排序规则：长期 RTT 更低 → 丢包率更低 → 带宽分数更高 → group_id 更小（稳定）。
+ * 排序规则见 cl_rep_is_better()。
  *
  * 无可用候选时输出 CREATE（new_group_id = 当前最大 group_id + 1）。
  */
@@ -164,9 +192,11 @@ static void cl_handle_rep_probe_done(struct bgp *bgp,
 	struct bgp_midr *mi = bgp->midr_info;
 	struct listnode *n;
 	struct midr_rep_entry *r;
-	struct midr_rep_entry *best_rep = NULL;
-	struct midr_link_entry *best_link = NULL;
+	/* 前 3 名，插入排序维护；[0]=最优（RECOMMEND），[1]/[2]=次优（锚点候选）。 */
+	struct midr_rep_entry *top_rep[3] = { NULL, NULL, NULL };
+	struct midr_link_entry *top_link[3] = { NULL, NULL, NULL };
 	struct midr_cluster_decision d = {};
+	int i, j;
 
 	for (ALL_LIST_ELEMENTS_RO(mi->rep_dir, n, r)) {
 		struct midr_link_entry *link;
@@ -182,21 +212,20 @@ static void cl_handle_rep_probe_done(struct bgp *bgp,
 		if (!cl_link_has_data(link))
 			continue;
 
-		if (!best_rep ||
-		    cl_metrics_is_better(&link->long_term,
-					 &best_link->long_term) ||
-		    (link->long_term.rtt_us == best_link->long_term.rtt_us &&
-		     link->long_term.loss_rate ==
-			     best_link->long_term.loss_rate &&
-		     link->long_term.bw_score ==
-			     best_link->long_term.bw_score &&
-		     r->group_id < best_rep->group_id)) {
-			best_rep = r;
-			best_link = link;
+		for (i = 0; i < 3; i++) {
+			if (!cl_rep_is_better(r, link, top_rep[i], top_link[i]))
+				continue;
+			for (j = 2; j > i; j--) {
+				top_rep[j] = top_rep[j - 1];
+				top_link[j] = top_link[j - 1];
+			}
+			top_rep[i] = r;
+			top_link[i] = link;
+			break;
 		}
 	}
 
-	if (!best_rep) {
+	if (!top_rep[0]) {
 		uint32_t new_gid = cl_max_group_id(gv) + 1;
 
 		d.decision_type = MIDR_DECISION_CREATE;
@@ -207,21 +236,33 @@ static void cl_handle_rep_probe_done(struct bgp *bgp,
 			new_gid);
 	} else {
 		d.decision_type = MIDR_DECISION_RECOMMEND;
-		d.new_group_id = best_rep->group_id;
+		d.new_group_id = top_rep[0]->group_id;
 		d.old_group_id = mi->local_group_id;
 		d.recommended_rep.family = AF_INET;
 		d.recommended_rep.prefixlen = IPV4_MAX_BITLEN;
-		d.recommended_rep.u.prefix4 = best_rep->rep_transport;
+		d.recommended_rep.u.prefix4 = top_rep[0]->rep_transport;
+
+		/* B2/疑2：第 2/3 名回灌给 NDS 做锚点候选，候选不足时有几个算几个。 */
+		d.anchor_reps = list_new();
+		if (top_rep[1])
+			listnode_add(d.anchor_reps, top_rep[1]);
+		if (top_rep[2])
+			listnode_add(d.anchor_reps, top_rep[2]);
+
 		MIDR_FLOW_LOG(
 			"MIDR CL: REP_PROBE_DONE → RECOMMEND 群 %u 代表 %pI4"
-			"（rtt=%u us, loss=%.4f, bw=%u）",
-			best_rep->group_id, &best_rep->rep_transport,
-			best_link->long_term.rtt_us,
-			best_link->long_term.loss_rate,
-			best_link->long_term.bw_score);
+			"（rtt=%u us, loss=%.4f, bw=%u），另有 %d 个次优群锚点候选",
+			top_rep[0]->group_id, &top_rep[0]->rep_transport,
+			top_link[0]->long_term.rtt_us,
+			top_link[0]->long_term.loss_rate,
+			top_link[0]->long_term.bw_score,
+			listcount(d.anchor_reps));
 	}
 
 	midr_nds_on_cluster_decision(bgp, &d);
+
+	if (d.anchor_reps)
+		list_delete(&d.anchor_reps); /* 元素是借用指针，只清链表节点 */
 }
 
 /* ===========================================================================
@@ -330,6 +371,108 @@ static void cl_handle_member_probe_done(struct bgp *bgp,
 	midr_nds_on_cluster_decision(bgp, &d);
 }
 
+/* ===========================================================================
+ * ANCHOR_PROBE_DONE 处理（B2/疑2，doc/change.md：群间锚点连接）
+ * =========================================================================*/
+
+/*
+ * 在 target_group_id 群内按相对排名（cl_rep_is_better 同款比较、复用
+ * cl_metrics_is_better）选出连接质量最好的至多 2 个节点，各生成一条
+ * struct midr_node_evidence 追加进 out。
+ *
+ * 不设绝对及格线（不用 cl_link_is_good_for_join 的入群阈值）：跨群链路天然
+ * 比群内差，用入群阈值筛几乎总会把候选筛没、选不出锚点——这里要的是"这个群
+ * 里连得最好的两个"，不是"够不够格入群"。
+ *
+ * 不看 is_adjacent：锚点候选是 NDS 为评估而临时探测的非本群节点（只探不
+ * 连），不是本群邻居，语义上正相反于 cl_count_good_member_links 的过滤条件。
+ */
+static void cl_select_anchor_candidates(const struct midr_global_view *gv,
+					uint32_t target_group_id,
+					struct list *out)
+{
+	struct midr_node_entry *entry;
+	struct midr_node_entry *top1 = NULL, *top2 = NULL;
+	struct midr_link_metrics top1_m = {}, top2_m = {};
+
+	if (target_group_id == 0)
+		return;
+
+	frr_each (midr_node_hash, (struct midr_node_hash_head *)&gv->nodes,
+		  entry) {
+		struct midr_link_entry *link;
+
+		if (entry->is_self || entry->group_id != target_group_id)
+			continue;
+		link = cl_find_link_by_prefix(gv, &entry->node_id);
+		if (!cl_link_has_data(link))
+			continue;
+
+		if (!top1 || cl_metrics_is_better(&link->long_term, &top1_m)) {
+			top2 = top1;
+			top2_m = top1_m;
+			top1 = entry;
+			top1_m = link->long_term;
+		} else if (!top2 ||
+			   cl_metrics_is_better(&link->long_term, &top2_m)) {
+			top2 = entry;
+			top2_m = link->long_term;
+		}
+	}
+
+	if (top1) {
+		struct midr_node_evidence *ev =
+			XCALLOC(MTYPE_MIDR_NODE_EVIDENCE, sizeof(*ev));
+
+		ev->node_id = top1->node_id;
+		ev->metrics = top1_m;
+		listnode_add(out, ev);
+	}
+	if (top2) {
+		struct midr_node_evidence *ev =
+			XCALLOC(MTYPE_MIDR_NODE_EVIDENCE, sizeof(*ev));
+
+		ev->node_id = top2->node_id;
+		ev->metrics = top2_m;
+		listnode_add(out, ev);
+	}
+}
+
+/*
+ * 评估 mi->anchor_group_id[0]/[1]（NDS 在 RECOMMEND 阶段从次优代表拿到、限时
+ * 探测后回调的两个次优群号，0 = 该槽位无候选）：分别选出连接最好的至多 2 个
+ * 节点，合并进 evidence，输出 ANCHOR 决策。NDS 收到后对 evidence 里每条直接
+ * midr_ctrl_connect()，形成群间锚点连接（doc/change.md 疑2 采纳方案）。
+ * 不改变本节点的 group_id，new/old_group_id 均取 local_group_id 仅作记录。
+ */
+static void cl_handle_anchor_probe_done(struct bgp *bgp,
+					const struct midr_global_view *gv)
+{
+	struct bgp_midr *mi = bgp->midr_info;
+	struct midr_cluster_decision d = {};
+	struct listnode *node, *nnode;
+	struct midr_node_evidence *ev;
+
+	d.decision_type = MIDR_DECISION_ANCHOR;
+	d.old_group_id = mi->local_group_id;
+	d.new_group_id = mi->local_group_id;
+	d.evidence = list_new();
+
+	cl_select_anchor_candidates(gv, mi->anchor_group_id[0], d.evidence);
+	cl_select_anchor_candidates(gv, mi->anchor_group_id[1], d.evidence);
+
+	MIDR_FLOW_LOG(
+		"MIDR CL: ANCHOR_PROBE_DONE → 群 %u/%u 共选出 %d 个锚点候选，ANCHOR",
+		mi->anchor_group_id[0], mi->anchor_group_id[1],
+		listcount(d.evidence));
+
+	midr_nds_on_cluster_decision(bgp, &d);
+
+	for (ALL_LIST_ELEMENTS(d.evidence, node, nnode, ev))
+		XFREE(MTYPE_MIDR_NODE_EVIDENCE, ev);
+	list_delete(&d.evidence);
+}
+
 /* ===========================================================================
  * PERIODIC_SYNC 处理（B1，doc/change.md：稳态退群判定）
  * =========================================================================*/
@@ -437,6 +580,20 @@ static void midr_cl_on_global_view(struct bgp *bgp,
 		cl_handle_member_probe_done(bgp, gv);
 		break;
 
+	case MIDR_TRIGGER_ANCHOR_PROBE_DONE:
+		/*
+		 * B2/疑2：评估的是次优群，跟正在加入的候选群是两码事，不受
+		 * join_phase 状态机约束（不像 REP/MEMBER_PROBE_DONE 那样要求
+		 * 处在对应加入阶段）。仅当 NDS 确实起了一轮锚点探测（至少一个
+		 * 槽位非 0）时才处理。
+		 */
+		if (mi->anchor_group_id[0] == 0 && mi->anchor_group_id[1] == 0) {
+			MIDR_LOG("MIDR CL: ANCHOR_PROBE_DONE 但无锚点候选群，忽略");
+			break;
+		}
+		cl_handle_anchor_probe_done(bgp, gv);
+		break;
+
 	case MIDR_TRIGGER_CAPABILITY_UPDATE:
 		/*
 		 * 能力更新：节点通过 TLV 1187 变更能力时触发。
```

### c-5 `971cac8c37` — 锚点群探测编排 + ANCHOR 执行接线（答 B2/疑2 下半）　〔bgp_midr.c +105/−9 · bgp_midr_ctrl.c +110/−33 · bgp_midr_ctrl.h +7/−3 · bgp_midr.h +7 · ctrl_tcp.c +2/−1〕

四件事：① 新增 `midr_nds_learn_anchor_candidate`——与 learn_member 几乎相同但**不置 is_adjacent**（避免污染 B1 留群统计），刻意不复用同一函数（调用点意图不同）；② RECOMMEND 分支重置并填 `anchor_group_id[]`、向至多 2 个次优代表发 MEMBER_LIST_REQ（复用现成协议，无新 wire 消息）；③ `midr_ctrl_recv_member_list` 重写——最多 3 路并发响应靠 `items[0].group_id`（代表自己那条，组装时确实放最前，已核对 build_member_list）路由：命中 join_group_id 走原入群路径 / 命中 anchor_group_id[] 走锚点路径（共用一个 `t_anchor_probe_done`，每到一路重启 60s 倒计时）/ 都不命中当过期响应丢弃；**顺带修 drop_pending 只按 type 清的真 bug**（改 (dst,type) 精确清除，`midr_ctrl_on_tcp_response` 加 src 参数透传；缺陷源头在我方 ctrl_pending 队列、他的并发用法暴露后修对，见答疑 3）；④ ANCHOR 执行分支从占位变真：evidence 逐条反查 global_view → `midr_ctrl_connect`（与 connect_group 同一原语，带全部去重/归属守卫）。

**点评**：
- **F1（本轮最重要发现）在此坐实**：`midr_ctrl_connect` 末尾 `midr_ctrl_send_peer_request` 带的是 `mi->local_group_id`（请求方自己的群），而对端 PEER_REQUEST 分支的接收过滤是 `target_group != mi->local_group_id → 丢弃`（"unrelated nodes ignore it"的设计本意是 join 场景：新节点已改群号、连的是同群成员）。跨群锚点：本端建了 peer 配置、对端永远不 peering back，eBGP 单边配置 → 会话卡 Connect/Active，**锚点链路事实上建不成**。请求方群号=1（JOIN 先落地）或 0（ANCHOR 先落地）都被丢。
- **F1b**：ANCHOR 执行完只收口两个次优群**代表**的探测（c-11 的 midr_stop_rep_probe_entry 只扫 rep_dir）；**成员**（g3b/g2b 这类）的 I-1 探测无人停，PM 回包又刷 last_seen 保活条目 → 永久跨群探测。
- **F6**：`t_anchor_probe_done` 只在 finish 被 cancel；手动改组/join 中止不清 anchor 槽位与定时器。
- 响应路由的"过期响应丢弃"与 drop_pending 修复本身都是加分项。
- 落地接缝预告：`midr_ctrl_on_tcp_response` 签名变更（+src）跨 ctrl.h/ctrl_tcp.c 三文件，我方轮 0 对这几个文件只有机械改名，预计干净落。

```diff
commit 971cac8c371cce812fb7ad07fbd4963d4cd3cf11
Author: zhc <zhang-hc22@mails.tsinghua.edu.cn>
Date:   Fri Jul 24 03:58:46 2026 +0000

    bgpd: wire up anchor-group probing and ANCHOR execution

diff --git a/bgpd/bgp_midr.c b/bgpd/bgp_midr.c
index 53d86b1661..30f3d4bbe4 100644
--- a/bgpd/bgp_midr.c
+++ b/bgpd/bgp_midr.c
@@ -557,6 +557,50 @@ void midr_nds_learn_member(struct bgp *bgp, struct in_addr rid, as_t asn,
 			   entry->capabilities);
 }
 
+/*
+ * B2/疑2（doc/change.md）：把一个锚点候选群成员（来自 MEMBER_LIST_RESP，群号
+ * 命中 mi->anchor_group_id[]，而非 mi->join_group_id）灌入 global_view 并
+ * I-1 启动探测。与 midr_nds_learn_member() 几乎相同，唯一差别是【不】置
+ * is_adjacent——锚点候选是跨群评估节点，不是本群邻居，一旦被算进
+ * cl_count_good_member_links() 的统计口径就会污染 B1 的留群/退群判定。
+ * 不复用同一函数：调用点意图（"这是要入的群"还是"这是拿来探探看的次优
+ * 群"）完全不同，硬把 bool 参数塞进 learn_member() 会让这个关键区别散落在
+ * 各调用点，不如各自独立、名字各自说明白自己在干什么。
+ */
+void midr_nds_learn_anchor_candidate(struct bgp *bgp, struct in_addr rid,
+				     as_t asn, struct in_addr transport,
+				     uint32_t group_id)
+{
+	struct midr_global_view *gv;
+	struct midr_node_entry key = {};
+	struct midr_node_entry *entry;
+
+	if (!bgp || !bgp->midr_info)
+		return;
+
+	gv = bgp->midr_info->global_view;
+	midr_prefix_from_in_addr(&key.node_id, rid);
+
+	entry = midr_node_hash_find(&gv->nodes, &key);
+	if (!entry) {
+		entry = XCALLOC(MTYPE_MIDR_NODE_ENTRY, sizeof(*entry));
+		entry->node_id = key.node_id;
+		midr_node_hash_add(&gv->nodes, entry);
+	}
+	entry->asn = asn;
+	entry->group_id = group_id;
+	entry->transport_addr = transport;
+	entry->has_transport_addr = true;
+	entry->last_seen = monotime(NULL);
+	entry->is_self = midr_prefix_is_self(bgp, &entry->node_id);
+	/* 有意不碰 is_adjacent：若条目已存在且已是邻居（理论上不该发生——本群
+	 * 与次优群不同），保守起见也不去清它，只负责"不主动置真"。 */
+
+	/* I-1: probe by node_id; PM resolves transport_addr from global_view. */
+	midr_pm_add_target(bgp, &entry->node_id, MIDR_SRC_BOOTSTRAP,
+			   entry->capabilities);
+}
+
 /*
  * 收到 REP_LIST_REQ / MEMBER_LIST_REQ 时调用：请求方在其自身的 join 流程里会
  * 反过来对我们发 PM 探测包，而 midr_pm_recv() 的 pm_is_known_transport() 只
@@ -1236,6 +1280,33 @@ void midr_nds_on_cluster_decision(struct bgp *bgp,
 					      decision->new_group_id);
 		MIDR_FLOW_LOG("MIDR I-7：RECOMMEND 群代表 %pFX → 进入探成员阶段，请求群 %u 成员",
 			      &decision->recommended_rep, decision->new_group_id);
+
+		/*
+		 * B2/疑2（doc/change.md）：顺带向 CL 选出的至多 2 个次优代表也发
+		 * MEMBER_LIST_REQ，为群间锚点连接收集候选。先重置两个槽位——
+		 * 上一轮 join（若有）留下的群号不能带进这一轮，否则新到达的
+		 * MEMBER_LIST_RESP 可能被误判成命中旧槽位。候选不足 2 个时，
+		 * 未用到的槽位保持 0（cl_handle_anchor_probe_done 按 0 跳过）。
+		 */
+		mi->anchor_group_id[0] = 0;
+		mi->anchor_group_id[1] = 0;
+		if (decision->anchor_reps) {
+			struct listnode *an;
+			struct midr_rep_entry *ar;
+			int slot = 0;
+
+			for (ALL_LIST_ELEMENTS_RO(decision->anchor_reps, an,
+						  ar)) {
+				if (slot >= 2)
+					break;
+				mi->anchor_group_id[slot] = ar->group_id;
+				midr_ctrl_send_member_request(
+					bgp, ar->rep_transport, ar->group_id);
+				MIDR_FLOW_LOG("MIDR I-7：RECOMMEND 附带请求次优群 %u 成员（锚点候选）",
+					      ar->group_id);
+				slot++;
+			}
+		}
 		break;
 	case MIDR_DECISION_JOIN:
 		/*
@@ -1405,19 +1476,43 @@ void midr_nds_on_cluster_decision(struct bgp *bgp,
 		MIDR_FLOW_LOG("MIDR I-7：REP_RESIGN 群 %u，本节点卸任代表",
 			      mi->local_group_id);
 		break;
-	case MIDR_DECISION_ANCHOR:
+	case MIDR_DECISION_ANCHOR: {
 		/*
-		 * B2/疑2（doc/change.md）：CL 选出的锚点候选（decision->evidence，
-		 * 至多 4 条 node_id+metrics）。NDS 侧的请求成员列表/限时探测/
-		 * 触发本决策那半套编排是 B2/疑2（下）的活；这里先接执行分支占位
-		 * （待办：对 evidence 里每条按 node_id 查 global_view 拿到完整
-		 * entry，逐条 midr_ctrl_connect()，与 connect_group 同一原语）。
+		 * B2/疑2（doc/change.md）：CL 选出的至多 4 个锚点候选
+		 * （decision->evidence，仅 node_id+metrics）。逐条按 node_id 反查
+		 * global_view 拿完整 entry（锚点候选此前已经
+		 * midr_nds_learn_anchor_candidate 灌过表，一定能查到），直接
+		 * midr_ctrl_connect()——与 connect_group 建群内会话同一原语，
+		 * 天然带 S3/S5 那几道去重/归属守卫，不需要另外处理。
 		 */
-		MIDR_LOG("MIDR I-7：ANCHOR 收到 %u 个锚点候选（stub，执行编排见 B2/疑2 下）",
-			 decision->evidence ? listcount(decision->evidence)
-					     : 0);
+		struct listnode *en;
+		struct midr_node_evidence *ev;
+		uint32_t connected = 0;
+
+		if (decision->evidence)
+			for (ALL_LIST_ELEMENTS_RO(decision->evidence, en, ev)) {
+				struct midr_node_entry key = {};
+				struct midr_node_entry *entry;
+
+				key.node_id = ev->node_id;
+				entry = midr_node_hash_find(
+					&mi->global_view->nodes, &key);
+				if (!entry) {
+					MIDR_LOG("MIDR I-7：ANCHOR 候选 %pFX 不在 global_view，跳过",
+						 &ev->node_id);
+					continue;
+				}
+				midr_ctrl_connect(bgp, entry);
+				connected++;
+			}
+		MIDR_FLOW_LOG("MIDR I-7：ANCHOR 处理 %u 个锚点候选，尝试建连 %u 个",
+			      decision->evidence ? (uint32_t)listcount(
+						      decision->evidence)
+						  : 0,
+			      connected);
 		break;
 	}
+	}
 }
 
 /* ===========================================================================
@@ -2128,6 +2223,7 @@ void bgp_midr_finish(struct bgp *bgp)
 	event_cancel(&mi->t_probe_timeout);
 	event_cancel(&mi->t_rep_probe_done);
 	event_cancel(&mi->t_member_probe_done);
+	event_cancel(&mi->t_anchor_probe_done);
 	event_cancel(&mi->t_bootstrap_boot);
 
 	/* Stop PM periodic probe timer */
diff --git a/bgpd/bgp_midr.h b/bgpd/bgp_midr.h
index d5d86cb941..74659e0a32 100644
--- a/bgpd/bgp_midr.h
+++ b/bgpd/bgp_midr.h
@@ -356,6 +356,7 @@ struct bgp_midr {
 	struct event *t_pm_probe;	  /* periodic PM probe of connected nodes */
 	struct event *t_rep_probe_done;	  /* deferred REP_PROBE_DONE after EWMA warm-up */
 	struct event *t_member_probe_done; /* deferred MEMBER_PROBE_DONE after EWMA warm-up */
+	struct event *t_anchor_probe_done; /* B2/疑2：deferred ANCHOR_PROBE_DONE，见 anchor_group_id */
 	struct event *t_bootstrap_boot;	  /* §8.31 一次性种子自举定时器 */
 
 	/* === New-node join (bootstrap, UDP hierarchical discovery) === */
@@ -423,6 +424,12 @@ extern void midr_nds_on_node_withdraw(struct bgp *bgp,
 extern void midr_nds_learn_member(struct bgp *bgp, struct in_addr rid, as_t asn,
 				  struct in_addr transport, uint32_t group_id);
 
+/* B2/疑2：同上，但不标邻居——锚点候选是跨群评估节点，不是本群成员。 */
+extern void midr_nds_learn_anchor_candidate(struct bgp *bgp,
+					    struct in_addr rid, as_t asn,
+					    struct in_addr transport,
+					    uint32_t group_id);
+
 /*
  * 收到 REP_LIST_REQ / MEMBER_LIST_REQ 时，为请求方灌入一条最小 global_view
  * 条目（仅 transport_addr，用于 PM 的 pm_is_known_transport 来源校验），不置
diff --git a/bgpd/bgp_midr_ctrl.c b/bgpd/bgp_midr_ctrl.c
index 872196bd63..eb803da0c9 100644
--- a/bgpd/bgp_midr_ctrl.c
+++ b/bgpd/bgp_midr_ctrl.c
@@ -46,7 +46,8 @@ static void midr_ctrl_enqueue_request(struct bgp *bgp, struct in_addr dst,
 				      uint8_t type, uint32_t target_group);
 static void midr_ctrl_send_peer_request(struct bgp *bgp,
 					const struct midr_node_entry *entry);
-static void midr_ctrl_drop_pending(struct bgp_midr *mi, uint8_t type);
+static void midr_ctrl_drop_pending(struct bgp_midr *mi, struct in_addr dst,
+				   uint8_t type);
 
 static void midr_ctrl_member_probe_done_cb(struct event *t)
 {
@@ -54,6 +55,14 @@ static void midr_ctrl_member_probe_done_cb(struct event *t)
 	MIDR_FLOW_LOG("MIDR 加入：MEMBER_PROBE_DONE 定时器触发，通知 CL");
 	midr_nds_notify_cl(bgp, MIDR_TRIGGER_MEMBER_PROBE_DONE);
 }
+
+/* B2/疑2（doc/change.md）：两个次优群限时探测完成，交 CL 选锚点。 */
+static void midr_ctrl_anchor_probe_done_cb(struct event *t)
+{
+	struct bgp *bgp = EVENT_ARG(t);
+	MIDR_FLOW_LOG("MIDR B2/疑2：ANCHOR_PROBE_DONE 定时器触发，通知 CL");
+	midr_nds_notify_cl(bgp, MIDR_TRIGGER_ANCHOR_PROBE_DONE);
+}
 static void midr_ctrl_retx_timer(struct event *t);
 static void midr_ctrl_udp_recv(struct event *t);
 
@@ -222,14 +231,22 @@ void midr_ctrl_send_announce(struct bgp *bgp, struct in_addr dst)
 	MIDR_FLOW_LOG("midr_ctrl: sent ANNOUNCE to %pI4", &dst);
 }
 
-/* Drop all pending retransmits of a given request type (response arrived). */
-static void midr_ctrl_drop_pending(struct bgp_midr *mi, uint8_t type)
+/*
+ * Drop the pending retransmit for (dst,type) — response arrived from that
+ * specific destination.  Scoped by dst (not just type) since B2/疑2 can have
+ * several MEMBER_LIST_REQ in flight to different reps at once; filtering by
+ * type alone would drop other still-outstanding destinations' retransmit
+ * tracking the moment any one of them responds.
+ */
+static void midr_ctrl_drop_pending(struct bgp_midr *mi, struct in_addr dst,
+				   uint8_t type)
 {
 	struct listnode *node, *nnode;
 	struct midr_ctrl_pending *p;
 
 	for (ALL_LIST_ELEMENTS(mi->ctrl_pending, node, nnode, p))
-		if (p->type == type) {
+		if (p->type == type &&
+		    p->target_transport.s_addr == dst.s_addr) {
 			list_delete_node(mi->ctrl_pending, node);
 			XFREE(MTYPE_MIDR_CTRL_PENDING, p);
 		}
@@ -522,7 +539,7 @@ static struct stream *midr_ctrl_build_member_list(struct bgp *bgp,
 
 /* New node: store the bootstrap's rep directory, then run join stage 1. */
 static void midr_ctrl_recv_rep_list(struct bgp *bgp, const uint8_t *buf,
-				    ssize_t n)
+				    ssize_t n, struct in_addr src)
 {
 	struct bgp_midr *mi = bgp->midr_info;
 	const struct midr_ctrl_list_hdr *hdr =
@@ -549,7 +566,7 @@ static void midr_ctrl_recv_rep_list(struct bgp *bgp, const uint8_t *buf,
 				 (as_t)ntohl(items[i].rep_asn),
 				 items[i].rep_rid);
 
-	midr_ctrl_drop_pending(mi, MIDR_CTRL_REP_LIST_REQ);
+	midr_ctrl_drop_pending(mi, src, MIDR_CTRL_REP_LIST_REQ);
 	MIDR_FLOW_LOG("midr_ctrl: REP_LIST_RESP with %u reps — starting join", count);
 	midr_join_on_rep_list(bgp);
 }
@@ -558,15 +575,25 @@ static void midr_ctrl_recv_rep_list(struct bgp *bgp, const uint8_t *buf,
  * New node: learn the rep's member list (table A) into the global view and
  * probe each (I-1).  Connecting is deferred to the JOIN decision (see ⑥):
  * only after CL judges the group worth joining does NDS connect_group.
+ *
+ * B2/疑2（doc/change.md）：RECOMMEND 阶段现在最多并发发出 3 个 MEMBER_LIST_REQ
+ * ——主候选群（mi->join_group_id）+ 至多 2 个次优群（mi->anchor_group_id[]）。
+ * 三路响应都会落到这同一个函数，靠响应里自带的 group_id（items[0]，代表本身
+ * 那条）区分是哪一路：命中 join_group_id 走原有入群评估路径；命中
+ * anchor_group_id[] 走新的锚点候选路径（不置 is_adjacent，避免污染本群邻接
+ * 统计；见 midr_nds_learn_anchor_candidate 头注释）；两者都不命中视为过期/
+ * 串台响应（例如上一轮 join 的迟到响应），只清 pending、不灌表。
  */
 static void midr_ctrl_recv_member_list(struct bgp *bgp, const uint8_t *buf,
-				       ssize_t n)
+				       ssize_t n, struct in_addr src)
 {
 	struct bgp_midr *mi = bgp->midr_info;
 	const struct midr_ctrl_list_hdr *hdr =
 		(const struct midr_ctrl_list_hdr *)buf;
 	const struct midr_ctrl_member_item *items;
 	uint16_t count, i;
+	uint32_t resp_group;
+	bool is_join_candidate, is_anchor;
 
 	if (n < (ssize_t)sizeof(*hdr))
 		return;
@@ -579,43 +606,90 @@ static void midr_ctrl_recv_member_list(struct bgp *bgp, const uint8_t *buf,
 	}
 	items = (const struct midr_ctrl_member_item *)(buf + sizeof(*hdr));
 
+	/* 收到响应 → 停止对这个目的地重传（不管下面判到哪一路）。 */
+	midr_ctrl_drop_pending(mi, src, MIDR_CTRL_MEMBER_LIST_REQ);
+
+	if (count == 0) {
+		MIDR_LOG("midr_ctrl: MEMBER_LIST_RESP from %pI4 为空，无法判断所属群，忽略",
+			 &src);
+		return;
+	}
+	/* 代表自己那条（组装时放最前）自带真实群号，用它判定这是哪一路响应。 */
+	resp_group = ntohl(items[0].group_id);
+	is_join_candidate =
+		mi->join_group_id != 0 && resp_group == mi->join_group_id;
+	is_anchor = !is_join_candidate && resp_group != 0 &&
+		    (resp_group == mi->anchor_group_id[0] ||
+		     resp_group == mi->anchor_group_id[1]);
+
+	if (!is_join_candidate && !is_anchor) {
+		MIDR_LOG("midr_ctrl: MEMBER_LIST_RESP 群 %u 与当前候选群/锚点群都不符（过期响应？），忽略",
+			 resp_group);
+		return;
+	}
+
 	/*
-	 * ⑥ 先探后判：把成员表灌入 global_view、标记邻居（is_adjacent）并 I-1 探测，
-	 * 但【不在此建连】。建连推迟到 CL 判定入群（JOIN）之后，由
-	 * midr_nds_on_cluster_decision 的 JOIN 分支调 connect_group。
+	 * ⑥ 先探后判：把成员表灌入 global_view、按所属路径决定是否标邻居
+	 * （is_adjacent，仅 join 候选群路径）并 I-1 探测，但【不在此建连】。
+	 * 建连推迟到 I-7 决策之后（JOIN 走 connect_group；ANCHOR 走
+	 * midr_ctrl_connect，见 midr_nds_on_cluster_decision）。
 	 */
 	for (i = 0; i < count; i++) {
+		uint32_t item_gid = ntohl(items[i].group_id);
+
 		if (IPV4_ADDR_SAME(&items[i].rid, &bgp->router_id))
 			continue; /* 跳过描述自己的条目 */
 
-		midr_nds_learn_member(bgp, items[i].rid, ntohl(items[i].asn),
-				      items[i].transport,
-				      ntohl(items[i].group_id));
-		MIDR_FLOW_LOG("MIDR 加入：I-1 探测成员 %pI4（群 %u）",
-			      &items[i].rid, ntohl(items[i].group_id));
+		if (is_join_candidate) {
+			midr_nds_learn_member(bgp, items[i].rid,
+					      ntohl(items[i].asn),
+					      items[i].transport, item_gid);
+			MIDR_FLOW_LOG("MIDR 加入：I-1 探测成员 %pI4（群 %u）",
+				      &items[i].rid, item_gid);
+		} else {
+			midr_nds_learn_anchor_candidate(
+				bgp, items[i].rid, ntohl(items[i].asn),
+				items[i].transport, item_gid);
+			MIDR_FLOW_LOG("MIDR B2/疑2：I-1 探测锚点候选 %pI4（次优群 %u）",
+				      &items[i].rid, item_gid);
+		}
 
 		/*
 		 * 该成员从未跟我们交换过任何报文（我们是从群代表的
 		 * MEMBER_LIST_RESP 里间接得知它的），它的 pm_is_known_transport
 		 * 校验会把我们刚发起的探测包当未知来源丢弃。发一个单向 ANNOUNCE
-		 * 自报身份，让它记住我们——不等回复、不触发建连。
+		 * 自报身份，让它记住我们——不等回复、不触发建连。两条路径的候选
+		 * 都需要，语义相同。
 		 */
 		midr_ctrl_send_req(mi, items[i].transport, MIDR_CTRL_ANNOUNCE, 0);
 	}
 
-	/* 收到成员列表响应 → 停止重传 MEMBER_LIST_REQ（UDP 重传队列机制）。 */
-	midr_ctrl_drop_pending(mi, MIDR_CTRL_MEMBER_LIST_REQ);
-
-	/*
-	 * 探完整批成员后，编排层显式发 MEMBER_PROBE_DONE，交 CL 评估是否入群
-	 * （I-7 JOIN/CREATE）。一整批只发一次。不在此清 join_phase：收尾在
-	 * midr_nds_on_cluster_decision 的 JOIN/CREATE 分支。
-	 */
-	MIDR_FLOW_LOG("MIDR 加入：收到群 %u 成员列表，MEMBER_PROBE_DONE 将在 %d 秒后触发（等待 EWMA 热身）",
-		      mi->join_group_id, MIDR_JOIN_PROBE_WAIT_SECS);
-	event_cancel(&mi->t_member_probe_done);
-	event_add_timer(bm->master, midr_ctrl_member_probe_done_cb, bgp,
-			MIDR_JOIN_PROBE_WAIT_SECS, &mi->t_member_probe_done);
+	if (is_join_candidate) {
+		/*
+		 * 探完整批成员后，编排层显式发 MEMBER_PROBE_DONE，交 CL 评估是否
+		 * 入群（I-7 JOIN/CREATE）。一整批只发一次。不在此清 join_phase：
+		 * 收尾在 midr_nds_on_cluster_decision 的 JOIN/CREATE 分支。
+		 */
+		MIDR_FLOW_LOG("MIDR 加入：收到群 %u 成员列表，MEMBER_PROBE_DONE 将在 %d 秒后触发（等待 EWMA 热身）",
+			      mi->join_group_id, MIDR_JOIN_PROBE_WAIT_SECS);
+		event_cancel(&mi->t_member_probe_done);
+		event_add_timer(bm->master, midr_ctrl_member_probe_done_cb,
+				bgp, MIDR_JOIN_PROBE_WAIT_SECS,
+				&mi->t_member_probe_done);
+	} else {
+		/*
+		 * B2/疑2：两个次优群各自异步到达，共用一个定时器——每到一路就
+		 * 重新起 MIDR_JOIN_PROBE_WAIT_SECS 秒倒计时（与 REP/MEMBER 热身
+		 * 同款手法），保证较晚到的那一路也能拿到足够的探测热身时间；只
+		 * 有一路候选时同样适用（第一路到达即开始倒计时）。
+		 */
+		MIDR_FLOW_LOG("MIDR B2/疑2：收到次优群 %u 成员列表，ANCHOR_PROBE_DONE 将在 %d 秒后触发（等待 EWMA 热身）",
+			      resp_group, MIDR_JOIN_PROBE_WAIT_SECS);
+		event_cancel(&mi->t_anchor_probe_done);
+		event_add_timer(bm->master, midr_ctrl_anchor_probe_done_cb,
+				bgp, MIDR_JOIN_PROBE_WAIT_SECS,
+				&mi->t_anchor_probe_done);
+	}
 }
 
 /* ------------------------------------------------------------------ */
@@ -692,10 +766,13 @@ struct stream *midr_ctrl_on_tcp_request(struct bgp *bgp, const uint8_t *payload,
 
 /*
  * 传输层收到一个完整响应帧后回调。req_type = 本端当初发出的请求类型 (响应类型
- * 配对校验, 防串台); 转现有 recv_rep_list / recv_member_list 灌视图 + 推进 join。
+ * 配对校验, 防串台); src = 响应来源 (B2/疑2 并发多路 MEMBER_LIST_REQ 时, 供
+ * drop_pending 精确清对应 (dst,type) 条目, 见 bgp_midr_ctrl.h 声明处注释);
+ * 转现有 recv_rep_list / recv_member_list 灌视图 + 推进 join。
  */
 void midr_ctrl_on_tcp_response(struct bgp *bgp, uint8_t req_type,
-			       const uint8_t *payload, size_t len)
+			       const uint8_t *payload, size_t len,
+			       struct in_addr src)
 {
 	const struct midr_ctrl_list_hdr *hdr;
 
@@ -714,7 +791,7 @@ void midr_ctrl_on_tcp_response(struct bgp *bgp, uint8_t req_type,
 				 req_type);
 			return;
 		}
-		midr_ctrl_recv_rep_list(bgp, payload, (ssize_t)len);
+		midr_ctrl_recv_rep_list(bgp, payload, (ssize_t)len, src);
 		break;
 	case MIDR_CTRL_MEMBER_LIST_RESP:
 		if (req_type != MIDR_CTRL_MEMBER_LIST_REQ) {
@@ -722,7 +799,7 @@ void midr_ctrl_on_tcp_response(struct bgp *bgp, uint8_t req_type,
 				 req_type);
 			return;
 		}
-		midr_ctrl_recv_member_list(bgp, payload, (ssize_t)len);
+		midr_ctrl_recv_member_list(bgp, payload, (ssize_t)len, src);
 		break;
 	default:
 		MIDR_LOG("midr_ctrl: TCP unexpected response type %u", hdr->type);
diff --git a/bgpd/bgp_midr_ctrl.h b/bgpd/bgp_midr_ctrl.h
index 19c1474c9d..81b85a2993 100644
--- a/bgpd/bgp_midr_ctrl.h
+++ b/bgpd/bgp_midr_ctrl.h
@@ -218,11 +218,15 @@ extern struct stream *midr_ctrl_on_tcp_request(struct bgp *bgp,
 
 /*
  * 传输层收到一个完整响应帧后回调。req_type = 本端当初发出的请求类型，供响应
- * 类型配对校验；内部转现有 recv_rep_list / recv_member_list 灌全局视图并推进
- * join 状态机。
+ * 类型配对校验；src = 响应来源（即当初请求的目的地），供 B2/疑2 并发多个
+ * MEMBER_LIST_REQ（主候选群 + 至多 2 个次优群）时精确清对应的重传 pending
+ * 条目（按 (dst,type) 而非只按 type，否则某个目标的响应会误清掉另一个尚未
+ * 响应的目标的重传追踪）；内部转现有 recv_rep_list / recv_member_list 灌全
+ * 局视图并推进 join 状态机。
  */
 extern void midr_ctrl_on_tcp_response(struct bgp *bgp, uint8_t req_type,
-				      const uint8_t *payload, size_t len);
+				      const uint8_t *payload, size_t len,
+				      struct in_addr src);
 
 /* --- 传输层 (tcp.c) 提供给语义层调用 --- */
 
diff --git a/bgpd/bgp_midr_ctrl_tcp.c b/bgpd/bgp_midr_ctrl_tcp.c
index f523a991b8..60f9383b67 100644
--- a/bgpd/bgp_midr_ctrl_tcp.c
+++ b/bgpd/bgp_midr_ctrl_tcp.c
@@ -333,7 +333,8 @@ static void midr_ctrl_tcp_read(struct event *t)
 		stream_free(resp);
 		midr_ctrl_tcp_start_send(conn);
 	} else {
-		midr_ctrl_on_tcp_response(bgp, conn->type, payload, plen);
+		midr_ctrl_on_tcp_response(bgp, conn->type, payload, plen,
+					  conn->remote);
 		midr_ctrl_tcp_conn_close(conn);
 	}
 }
```

### c-6 `fba7554d67` — 摘除注释里的 issue-tracker 标签（纯文案，+115/−121）

把前面各 commit 注释/日志里的 `doc/change.md B1-Q2：` 之类编号标签改写为自述文案（如日志 `MIDR B1-Q2：%pI4 加入会话排除名单` → `MIDR 会话排除：%pI4 加入排除名单`）。**无逻辑改动**；已核对最终日志串与两个新测试脚本的 grep 串一致。diff 从略（如需全文：`git -C ~/SYN/frr-nss show fba7554d67`）。

### c-7 `9af636dfcd` — 测试：ANCHOR 与退群逻辑（拓扑 8→10 节点 + 两个新脚本）　〔12 文件全在 midr-test/ · 合计 +321/−23（新脚本 88+96，新配置 28+24）〕

cl-test 拓扑加群 3（g3a/g3b，10ms，居中档），g1a 静态目录加群 3、并与 g3a 建跨群 BGP-LS 会话；run_test 预期改为"JOIN 群 1 + 顺带 ANCHOR 群 3/群 2 各 2 个候选"；check_result 加锚点段（PASS 判据 = 日志"尝试建连 4"）；新增 `test_leave_rejoin.sh`（劣化 newnode 链路 200ms → 等 PERIODIC_SYNC LEAVE → 验证自动重加入发出 REP_LIST_REQ）与 `test_session_exclude.sh`（no midr session → 群号 0→1 强制重收敛验证不回连 → 正向命令解除排除验证重连）；pm-test toml 丢包 0→5%（**F7**）。

**点评**：
- **F2**：check_result 的锚点 PASS 文案写 "connections established"，实际只 grep 了本端"尝试建连 4"——F1 因此不暴露。**测试拓扑还有一层掩护**：g1a 与 g2a/g3a 有静态跨群 BGP-LS 会话，全网 NLRI 本来就互通，锚点候选条目靠泛洪保活；真实隔离部署（正是 B2 要解决的场景）里没有这层。
- test_leave_rejoin 只验"LEAVE 发生 + 重加入发起"，不等第二次 JOIN 完成（链路仍劣化、无处可加）——判据设计合理。
- test_session_exclude 用 `midr group-id 0→1` 往返触发 connect_group 重收敛来验证排除——用的正是 c-3 论证的"绕过闸门"路径，判据设计好。
- 两个新测试都要求先跑完 run_test.sh 且环境仍在——验证阶段按此顺序执行。
- **与你负责部分的关系（答批注 6）**：判定是 CL 的，**执行链全是你的**——test_leave_rejoin 穿的是你的 `midr_group_reconverge` + §8.32 bootstrap 候选"开新一轮" + REP_LIST_REQ 链；test_session_exclude 验的是他塞进你 `midr_ctrl_connect`/`should_peer` 的排除检查 + 你的 connect_group 重收敛路径，用的还是你的 `midr session` 命令族。这两个脚本以后就是你这边的回归用例（尤其保底轮 2 闸门重铸后必须重跑不破）。

```diff
commit 9af636dfcde6fc9ff9d11996b4943bc43fad2930
Author: zhc <zhang-hc22@mails.tsinghua.edu.cn>
Date:   Fri Jul 24 08:51:15 2026 +0000

    midr-test: add more test for ANCHOR and leaving group logic

diff --git a/midr-test/.gitignore b/midr-test/.gitignore
new file mode 100644
index 0000000000..4ea2488b87
--- /dev/null
+++ b/midr-test/.gitignore
@@ -0,0 +1,2 @@
+*.log
+*.png
\ No newline at end of file
diff --git a/midr-test/cl-test/check_result.sh b/midr-test/cl-test/check_result.sh
index d26f2c9f8f..1f9b034fc3 100755
--- a/midr-test/cl-test/check_result.sh
+++ b/midr-test/cl-test/check_result.sh
@@ -26,6 +26,10 @@ echo ""
 echo "--- CL decisions ---"
 grep -E "MIDR CL:|JOIN|CREATE|RECOMMEND" "$newnode_log" 2>/dev/null | tail -15 || true
 
+echo ""
+echo "--- Anchor-connection phase (group-3 and group-2 runner-up groups) ---"
+grep -E "锚点|ANCHOR" "$newnode_log" 2>/dev/null | tail -20 || true
+
 echo ""
 echo "--- PM I-5 metric samples (last 5 per node) ---"
 for node in g1a g2a g1b g1c g1d g1e; do
@@ -48,5 +52,17 @@ else
     echo "  PENDING: no CL decision yet (increase --timeout or check logs)"
 fi
 
+anchor_line=$(grep "MIDR I-7：ANCHOR " "$newnode_log" 2>/dev/null | tail -1 || true)
+if [[ -n "$anchor_line" ]]; then
+    connected=$(echo "$anchor_line" | grep -oP "尝试建连 \K[0-9]+" || echo "?")
+    if [[ "$connected" == "4" ]]; then
+        echo "  PASS: anchor connections established to all 4 candidates (2 in group 3, 2 in group 2)  ✓"
+    else
+        echo "  INFO: anchor decision processed but only connected $connected/4 candidates — check logs"
+    fi
+else
+    echo "  PENDING: no ANCHOR decision yet (increase --timeout or check logs)"
+fi
+
 echo ""
 echo "Logs are in: $LOGDIR/"
diff --git a/midr-test/cl-test/configs/bgpd-g1a.conf b/midr-test/cl-test/configs/bgpd-g1a.conf
index 64602db090..d6127e90eb 100644
--- a/midr-test/cl-test/configs/bgpd-g1a.conf
+++ b/midr-test/cl-test/configs/bgpd-g1a.conf
@@ -25,6 +25,11 @@ router bgp 65011
   ! Group 2 representative — cross-group BGP-LS, g1a learns g2a transport addr
   neighbor 10.10.21.2 remote-as 65021
   neighbor 10.10.21.2 ebgp-multihop 3
+  ! Group 3 representative — cross-group BGP-LS, g1a learns g3a transport addr
+  ! (also gives dynamic rep-candidate derivation, midr_rep_candidates(), a real
+  ! GROUP_REP-bit node to find, on top of the static "midr rep group 3" below)
+  neighbor 10.10.31.2 remote-as 65031
+  neighbor 10.10.31.2 ebgp-multihop 3
 
   address-family link-state link-state
     neighbor 10.10.12.2 activate
@@ -32,13 +37,15 @@ router bgp 65011
     neighbor 10.10.14.2 activate
     neighbor 10.10.15.2 activate
     neighbor 10.10.21.2 activate
+    neighbor 10.10.31.2 activate
   exit-address-family
 
   midr transport-address 10.10.11.2
   midr group-id 1
   midr role group-rep
   midr role bootstrap
-  ! Static rep directory served to joining nodes (both groups)
+  ! Static rep directory served to joining nodes (all three groups)
   midr rep group 1 transport 10.10.11.2 remote-as 65011
   midr rep group 2 transport 10.10.21.2 remote-as 65021
+  midr rep group 3 transport 10.10.31.2 remote-as 65031
 !
diff --git a/midr-test/cl-test/configs/bgpd-g3a.conf b/midr-test/cl-test/configs/bgpd-g3a.conf
new file mode 100644
index 0000000000..fa2b8a4024
--- /dev/null
+++ b/midr-test/cl-test/configs/bgpd-g3a.conf
@@ -0,0 +1,28 @@
+! Node g3a: Group 3 representative
+! Transport 10.10.31.2 | ASN 65031 | Router-ID 10.0.31.1
+frr version 10.0
+hostname node-g3a
+log file logs/bgpd-g3a.log debugging
+log timestamp precision 3
+
+debug bgp midr
+
+router bgp 65031
+  bgp router-id 10.0.31.1
+  no bgp ebgp-requires-policy
+  no bgp network import-check
+
+  neighbor 10.10.11.2 remote-as 65011
+  neighbor 10.10.11.2 ebgp-multihop 3
+  neighbor 10.10.32.2 remote-as 65032
+  neighbor 10.10.32.2 ebgp-multihop 3
+
+  address-family link-state link-state
+    neighbor 10.10.11.2 activate
+    neighbor 10.10.32.2 activate
+  exit-address-family
+
+  midr transport-address 10.10.31.2
+  midr group-id 3
+  midr role group-rep
+!
diff --git a/midr-test/cl-test/configs/bgpd-g3b.conf b/midr-test/cl-test/configs/bgpd-g3b.conf
new file mode 100644
index 0000000000..dae952507c
--- /dev/null
+++ b/midr-test/cl-test/configs/bgpd-g3b.conf
@@ -0,0 +1,24 @@
+! Node g3b: Group 3 member
+! Transport 10.10.32.2 | ASN 65032 | Router-ID 10.0.32.1
+frr version 10.0
+hostname node-g3b
+log file logs/bgpd-g3b.log debugging
+log timestamp precision 3
+
+debug bgp midr
+
+router bgp 65032
+  bgp router-id 10.0.32.1
+  no bgp ebgp-requires-policy
+  no bgp network import-check
+
+  neighbor 10.10.31.2 remote-as 65031
+  neighbor 10.10.31.2 ebgp-multihop 3
+
+  address-family link-state link-state
+    neighbor 10.10.31.2 activate
+  exit-address-family
+
+  midr transport-address 10.10.32.2
+  midr group-id 3
+!
diff --git a/midr-test/cl-test/plot_cl.py b/midr-test/cl-test/plot_cl.py
index 23237377c2..2724cb89f0 100644
--- a/midr-test/cl-test/plot_cl.py
+++ b/midr-test/cl-test/plot_cl.py
@@ -18,7 +18,7 @@ and g2a probed simultaneously, with g2a's RTT sitting well above the
 threshold; phase 2 (MEMBER probing) shows g1a-g1e probed simultaneously, all
 converging below the threshold, ending in JOIN.
 
-Node IDs differ between phases (this test's fixed 8-node topology,
+Node IDs differ between phases (this test's fixed 10-node topology,
 midr-test/cl-test/configs/*.conf): phase 1 probes a rep by its transport
 address (e.g. g1a=10.10.11.2, g2a=10.10.21.2); phase 2 probes members by
 their router-id (e.g. g1a=10.0.11.1, g1b=10.0.12.1, ...). Both IDs for the
@@ -66,6 +66,7 @@ RTT_THRESHOLD_MS = 20.0
 IP_TO_NAME = {
     "10.10.11.2": "g1a",  # group-1 rep, probed by transport addr (phase 1)
     "10.10.21.2": "g2a",  # group-2 rep, probed by transport addr (phase 1)
+    "10.10.31.2": "g3a",  # group-3 rep, probed by transport addr (phase 1)
     "10.0.11.1":  "g1a",  # group-1 member, probed by router-id (phase 2)
     "10.0.12.1":  "g1b",
     "10.0.13.1":  "g1c",
@@ -73,6 +74,8 @@ IP_TO_NAME = {
     "10.0.15.1":  "g1e",
     "10.0.21.1":  "g2a",
     "10.0.22.1":  "g2b",
+    "10.0.31.1":  "g3a",  # group-3 anchor candidate, probed by router-id (anchor phase)
+    "10.0.32.1":  "g3b",
 }
 
 TS_PAT = r'(\d{4}/\d{2}/\d{2} \d{2}:\d{2}:\d{2}\.\d+)'
diff --git a/midr-test/cl-test/run_test.sh b/midr-test/cl-test/run_test.sh
index 450f343d84..63a472beb4 100755
--- a/midr-test/cl-test/run_test.sh
+++ b/midr-test/cl-test/run_test.sh
@@ -1,21 +1,28 @@
 #!/bin/bash
 # run_test.sh — Main CL integration test.
 #
-# Topology: 8 nodes in separate Linux network namespaces, all connected via an
-# ns-hub L3 router.  tc-netem adds one-way delay on hub→node interfaces:
-#   Group 1 (g1a-g1e): 3 ms  → PM long-term RTT ≈  3 ms  (< 20 ms threshold)
-#   Group 2 (g2a-g2b): 50 ms → PM long-term RTT ≈ 50 ms  (> 20 ms threshold)
+# Topology: 10 nodes in separate Linux network namespaces, all connected via
+# an ns-hub L3 router.  tc-netem adds one-way delay on hub→node interfaces:
+#   Group 1 (g1a-g1e): 3 ms  → PM long-term RTT ≈  3 ms  (< 20 ms threshold) — best, chosen
+#   Group 3 (g3a-g3b): 10 ms → PM long-term RTT ≈ 10 ms  (< 20 ms threshold) — 2nd, 1st anchor group
+#   Group 2 (g2a-g2b): 50 ms → PM long-term RTT ≈ 50 ms  (> 20 ms threshold) — 3rd, 2nd anchor group
 #
-# Expected result: newnode JOINs group 1 after ≈125 seconds.
+# Expected result: newnode JOINs group 1 after ≈125 seconds, and — as a side
+# effect of the same RECOMMEND event (doc/change-reply.md B2/疑2) — anchor-
+# connects to the best 2 nodes in each of the two runner-up groups (3 and 2),
+# completing a few seconds after JOIN.
 # Timing breakdown (MIDR_JOIN_PROBE_WAIT_SECS = 60):
 #   t=0    All nodes start; newnode sends REP_LIST_REQ immediately.
-#   t≈5    BGP-LS sessions establish; g1a builds full group-1 member list.
+#   t≈5    BGP-LS sessions establish; g1a builds full group-1 member list and
+#          learns g2a/g3a (cross-group BGP-LS neighbors) for its rep directory.
 #   t≈3    g1a replies to REP_LIST_REQ (or retry at t≈3 if g1a not ready yet).
-#   t≈63   REP_PROBE_DONE fires (60 s EWMA warm-up):
-#             g1a long-term RTT ≈ 2.9 ms  < g2a ≈ 48 ms → CL RECOMMEND group 1
-#   t≈63   NDS sends MEMBER_LIST_REQ; g1a replies with 5 members (g1a-g1e).
-#   t≈123  MEMBER_PROBE_DONE fires (60 s EWMA warm-up):
-#             5 members × RTT < 20 ms → CL JOIN group 1
+#   t≈63   REP_PROBE_DONE fires (60 s EWMA warm-up): ranks g1a(≈2.9ms) <
+#          g3a(≈9.7ms) < g2a(≈48ms) → CL RECOMMEND group 1, anchor_reps=[g3a,g2a].
+#   t≈63   NDS sends MEMBER_LIST_REQ to g1a (main) and to g3a/g2a (anchors).
+#   t≈123  MEMBER_PROBE_DONE fires: 5 group-1 members × RTT < 20 ms → CL JOIN group 1.
+#   t≈123  ANCHOR_PROBE_DONE fires (~same time, own independent timer): CL
+#          picks the best 2 nodes in group 3 and the best 2 in group 2 → I-7
+#          ANCHOR → NDS connects to all 4.
 #
 # Usage: sudo ./run_test.sh [--no-setup] [--timeout SECS]
 
@@ -51,8 +58,8 @@ fi
 mkdir -p "$TESTDIR/logs"
 rm -rf /tmp/midr-cl-vty && mkdir -p /tmp/midr-cl-vty
 
-# ---- 3. Start group nodes first (g1a, g1b, g1c, g1d, g1e, g2a, g2b) --------
-NODES=(g1a g1b g1c g1d g1e g2a g2b)
+# ---- 3. Start group nodes first (groups 1, 2, 3) ----------------------------
+NODES=(g1a g1b g1c g1d g1e g2a g2b g3a g3b)
 echo "[run_test] Starting group nodes..."
 for node in "${NODES[@]}"; do
     mkdir -p "/tmp/midr-cl-vty/$node"
@@ -99,6 +106,26 @@ if [[ $elapsed -ge $TIMEOUT ]]; then
     echo "[run_test] ✗ Timed out — no JOIN decision in ${TIMEOUT}s."
 fi
 
+# ---- 5b. Wait a bit more for the anchor-connection side effect --------------
+# ANCHOR_PROBE_DONE runs on its own independent timer (restarted whenever
+# either runner-up group's member list arrives), so it can land a few seconds
+# after JOIN. Give it up to 30 s before declaring it missing.
+if [[ $elapsed -lt $TIMEOUT ]]; then
+    echo "[run_test] Waiting up to 30s for the ANCHOR decision (group-3/group-2 anchor connections)..."
+    anchor_elapsed=0
+    while [[ $anchor_elapsed -lt 30 ]]; do
+        if grep -q "MIDR I-7：ANCHOR " "$LOG" 2>/dev/null; then
+            echo "[run_test] ✓ ANCHOR decision detected at t≈$((elapsed + anchor_elapsed))s!"
+            break
+        fi
+        sleep 3
+        anchor_elapsed=$((anchor_elapsed + 3))
+    done
+    if [[ $anchor_elapsed -ge 30 ]]; then
+        echo "[run_test] ✗ No ANCHOR decision seen within 30s of JOIN — check logs."
+    fi
+fi
+
 # ---- 6. Show result summary -------------------------------------------------
 echo ""
 bash "$TESTDIR/check_result.sh"
diff --git a/midr-test/cl-test/setup.sh b/midr-test/cl-test/setup.sh
index 1ecc678342..27c95e9f7d 100755
--- a/midr-test/cl-test/setup.sh
+++ b/midr-test/cl-test/setup.sh
@@ -1,10 +1,10 @@
 #!/bin/bash
 # setup.sh — Create network namespaces and tc-netem link emulation for CL test.
-# Topology: star via ns-hub (L3 router), 8 nodes in separate namespaces.
+# Topology: star via ns-hub (L3 router), 10 nodes in separate namespaces.
 # Link delay is added on hub's EGRESS toward each node (hub→node direction).
 set -e
 
-NODES=(g1a g1b g1c g1d g1e g2a g2b newnode)
+NODES=(g1a g1b g1c g1d g1e g2a g2b g3a g3b newnode)
 
 echo "[setup] Removing any previous namespaces..."
 for node in "${NODES[@]}"; do
@@ -23,9 +23,14 @@ ip netns exec ns-hub sysctl -qw net.ipv4.ip_forward=1
 
 # /30 subnets: each node gets hub.x.1 (hub side) / hub.x.2 (node side)
 # Delay = one-way delay on hub→node egress interface (controls RTT from newnode)
-#   Group 1 (g1a-g1e): 3 ms  → RTT from newnode ≈  3 ms  (well below 20 ms threshold)
-#   Group 2 (g2a-g2b): 50 ms → RTT from newnode ≈ 50 ms  (well above 20 ms threshold)
+#   Group 1 (g1a-g1e): 3 ms  → RTT from newnode ≈  3 ms  (well below 20 ms threshold) — best, chosen by RECOMMEND
+#   Group 3 (g3a-g3b): 10 ms → RTT from newnode ≈ 10 ms  (below 20 ms threshold)      — 2nd best, 1st anchor group
+#   Group 2 (g2a-g2b): 50 ms → RTT from newnode ≈ 50 ms  (well above 20 ms threshold) — 3rd best, 2nd anchor group
 #   newnode:            0 ms  → no added delay
+# Groups 2 and 3 exist so REP_PROBE_DONE's top-3 ranking has two real runner-up
+# candidates to exercise the anchor-connection feature (doc/change-reply.md B2/疑2):
+# after RECOMMEND picks group 1, NDS also requests member lists from groups 3 and
+# 2 (in that rank order) and CL picks the best 2 nodes in each to anchor-connect.
 
 declare -A HUBIP
 declare -A NODEIP
@@ -33,13 +38,17 @@ declare -A DELAY
 HUBIP=( [g1a]=10.10.11.1  [g1b]=10.10.12.1  [g1c]=10.10.13.1
         [g1d]=10.10.14.1  [g1e]=10.10.15.1
         [g2a]=10.10.21.1  [g2b]=10.10.22.1
+        [g3a]=10.10.31.1  [g3b]=10.10.32.1
         [newnode]=10.10.99.1 )
 NODEIP=( [g1a]=10.10.11.2  [g1b]=10.10.12.2  [g1c]=10.10.13.2
          [g1d]=10.10.14.2  [g1e]=10.10.15.2
          [g2a]=10.10.21.2  [g2b]=10.10.22.2
+         [g3a]=10.10.31.2  [g3b]=10.10.32.2
          [newnode]=10.10.99.2 )
 DELAY=( [g1a]=3ms [g1b]=3ms [g1c]=3ms [g1d]=3ms [g1e]=3ms
-        [g2a]=50ms [g2b]=50ms [newnode]=0ms )
+        [g2a]=50ms [g2b]=50ms
+        [g3a]=10ms [g3b]=10ms
+        [newnode]=0ms )
 
 for node in "${NODES[@]}"; do
     hv="v-${node}-h"   # hub-side veth
diff --git a/midr-test/cl-test/teardown.sh b/midr-test/cl-test/teardown.sh
index 37d5cea19c..4691645ab6 100755
--- a/midr-test/cl-test/teardown.sh
+++ b/midr-test/cl-test/teardown.sh
@@ -2,7 +2,7 @@
 # teardown.sh — Kill bgpd processes and remove all test namespaces.
 set -e
 
-NODES=(g1a g1b g1c g1d g1e g2a g2b newnode)
+NODES=(g1a g1b g1c g1d g1e g2a g2b g3a g3b newnode)
 
 echo "[teardown] Killing bgpd instances..."
 for node in "${NODES[@]}"; do
diff --git a/midr-test/cl-test/test_leave_rejoin.sh b/midr-test/cl-test/test_leave_rejoin.sh
new file mode 100755
index 0000000000..047d556bf5
--- /dev/null
+++ b/midr-test/cl-test/test_leave_rejoin.sh
@@ -0,0 +1,88 @@
+#!/bin/bash
+# test_leave_rejoin.sh — Exercise the B1-Q1 steady-state LEAVE + auto-rejoin path.
+#
+# Prerequisite: run_test.sh has already been run against this same topology and
+# newnode has JOINed group 1 (bgpd instances for all nodes are still running in
+# their namespaces — this script does not start or stop bgpd).
+#
+# What it does:
+#   1. Degrades newnode's own hub link (tc netem delay on v-newnode-h) enough
+#      to push every group's RTT — including group 1's — well past the 20 ms
+#      join/stay threshold.
+#   2. Waits for PERIODIC_SYNC's steady-state LEAVE judgement
+#      (cl_handle_periodic_sync in bgp_midr_cl.c) to fire once the
+#      group_settled_at grace window has elapsed and the degraded links have
+#      had time to drag the long-term EWMA above threshold.
+#   3. Confirms NDS executed LEAVE (group cleared) and automatically restarted
+#      the join flow via the bootstrap candidate list.
+#
+# This does not wait for a second full JOIN/CREATE outcome (the link is still
+# degraded, so there's nothing good to join) — it only validates that LEAVE
+# fires and the rejoin attempt is actually initiated.
+#
+# Usage: sudo ./test_leave_rejoin.sh
+
+set -e
+
+SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
+LOG="$SCRIPT_DIR/logs/bgpd-newnode.log"
+VETH="v-newnode-h"          # hub-side veth toward newnode, see setup.sh
+DEGRADED_DELAY="200ms"      # one-way; RTT to every group jumps well above 20ms
+# Grace period (MIDR_JOIN_PROBE_WAIT_SECS) + up to one PERIODIC_SYNC tick
+# (MIDR_PERIODIC_SYNC_INTERVAL) + margin for EWMA to actually cross the
+# threshold and for scheduling jitter.
+WAIT_TIMEOUT=150
+
+fail() { echo "[test_leave_rejoin] ✗ $1"; exit 1; }
+pass() { echo "[test_leave_rejoin] ✓ $1"; }
+
+[[ -f "$LOG" ]] || fail "$LOG not found — run run_test.sh first"
+grep -q "MIDR CL: MEMBER_PROBE_DONE → JOIN 群" "$LOG" || \
+    fail "newnode hasn't JOINed a group yet — run run_test.sh to completion first"
+ip netns exec ns-hub ip link show "$VETH" >/dev/null 2>&1 || \
+    fail "$VETH not found in ns-hub — is the topology from setup.sh still up?"
+
+restore_link() {
+    ip netns exec ns-hub tc qdisc del dev "$VETH" root 2>/dev/null || true
+}
+trap restore_link EXIT
+
+echo "[test_leave_rejoin] Degrading $VETH to ${DEGRADED_DELAY} one-way delay..."
+ip netns exec ns-hub tc qdisc replace dev "$VETH" root netem delay "$DEGRADED_DELAY"
+pass "link degraded — every group's RTT from newnode is now well above the 20ms threshold"
+
+lines_before=$(wc -l < "$LOG")
+
+echo "[test_leave_rejoin] Waiting up to ${WAIT_TIMEOUT}s for the steady-state LEAVE judgement..."
+elapsed=0
+leave_seen=0
+while [[ $elapsed -lt $WAIT_TIMEOUT ]]; do
+    if tail -n +"$lines_before" "$LOG" | grep -q "MIDR CL: PERIODIC_SYNC.*LEAVE"; then
+        leave_seen=1
+        break
+    fi
+    printf "\r  elapsed: %3ds / %ds" "$elapsed" "$WAIT_TIMEOUT"
+    sleep 5
+    elapsed=$((elapsed + 5))
+done
+echo ""
+
+[[ $leave_seen -eq 1 ]] || fail "no 'PERIODIC_SYNC ... LEAVE' decision within ${WAIT_TIMEOUT}s — check logs / thresholds"
+pass "CL emitted LEAVE at t≈${elapsed}s after degrading the link"
+
+if tail -n +"$lines_before" "$LOG" | grep -q "MIDR I-7：LEAVE 群 .*，自动重新加入"; then
+    pass "NDS executed LEAVE and restarted the join flow via the bootstrap candidate list"
+elif tail -n +"$lines_before" "$LOG" | grep -q "MIDR I-7：LEAVE 群 .*，无引导候选可用"; then
+    fail "NDS executed LEAVE but had no bootstrap candidate to rejoin through (check 'midr bootstrap' config / §8.32 candidate list)"
+else
+    fail "no 'MIDR I-7：LEAVE' NDS execution line found after the CL decision — check midr_nds_on_cluster_decision"
+fi
+
+if tail -n +"$lines_before" "$LOG" | grep -q "MIDR JOIN: sent REP_LIST_REQ to bootstrap"; then
+    pass "rejoin attempt confirmed — a fresh REP_LIST_REQ was sent to the bootstrap"
+else
+    fail "expected a fresh REP_LIST_REQ after rejoin was triggered, found none"
+fi
+
+echo ""
+echo "[test_leave_rejoin] All checks passed. Restoring $VETH to its original (no delay) state..."
diff --git a/midr-test/cl-test/test_session_exclude.sh b/midr-test/cl-test/test_session_exclude.sh
new file mode 100755
index 0000000000..ba2a458218
--- /dev/null
+++ b/midr-test/cl-test/test_session_exclude.sh
@@ -0,0 +1,96 @@
+#!/bin/bash
+# test_session_exclude.sh — Exercise `no midr session` / `midr session` persistent
+# exclusion semantics (B1-Q2: excluded nodes must not be silently reconnected by
+# the next automatic reconvergence; an explicit `midr session ... remote-as`
+# must always be able to override the exclusion).
+#
+# Prerequisite: run_test.sh has already been run against this same topology and
+# newnode has JOINed group 1 (bgpd instances for all nodes are still running in
+# their namespaces — this script does not start or stop bgpd).
+#
+# What it does, against newnode (group 1, members g1a-g1e):
+#   1. `no midr session <g1b>`      → session torn down + added to exclude list.
+#   2. Force a reconvergence (`midr group-id 0` then `midr group-id 1` — a
+#      no-op group membership round trip that still calls the same
+#      connect_group() reconvergence path a real LEAVE/rejoin or manual
+#      `midr group-id` change would) → g1b must stay disconnected.
+#   3. `midr session <g1b> remote-as <ASN>` → exclusion lifted, session rebuilt.
+#
+# Usage: sudo ./test_session_exclude.sh
+
+set -e
+
+SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
+LOG="$SCRIPT_DIR/logs/bgpd-newnode.log"
+VTY="/tmp/midr-cl-vty/newnode"
+
+# Target: g1b, an ordinary group-1 member (not the rep, to keep this test
+# independent of REP_LIST/MEMBER_LIST re-serving behavior).
+TARGET_TRANSPORT="10.10.12.2"
+TARGET_ASN="65012"
+TARGET_RID="10.0.12.1"
+
+fail() { echo "[test_session_exclude] ✗ $1"; exit 1; }
+pass() { echo "[test_session_exclude] ✓ $1"; }
+
+[[ -S "$VTY/bgpd.vty" ]] || fail "no vty socket at $VTY — run run_test.sh first and leave it running"
+[[ -f "$LOG" ]] || fail "$LOG not found — run run_test.sh first"
+grep -q "MIDR CL: MEMBER_PROBE_DONE → JOIN 群" "$LOG" || \
+    fail "newnode hasn't JOINed a group yet — run run_test.sh to completion first"
+
+vty() { vtysh --vty_socket "$VTY" "$@"; }
+
+# Baseline: confirm g1b is currently connected before we start excluding it.
+vty -c "show midr neighbors" | grep -q "$TARGET_TRANSPORT" || \
+    echo "[test_session_exclude] warning: $TARGET_TRANSPORT not seen in 'show midr neighbors' yet — proceeding anyway"
+
+lines_before=$(wc -l < "$LOG")
+
+echo "[test_session_exclude] Step 1: no midr session $TARGET_TRANSPORT"
+vty -c "configure terminal" -c "router bgp 65099" -c "no midr session $TARGET_TRANSPORT"
+sleep 1
+tail -n +"$lines_before" "$LOG" | grep -q "MIDR 会话排除：${TARGET_TRANSPORT} 加入排除名单" \
+    && pass "exclusion recorded for $TARGET_TRANSPORT" \
+    || fail "no '加入排除名单' log line found for $TARGET_TRANSPORT"
+
+lines_before=$(wc -l < "$LOG")
+
+echo "[test_session_exclude] Step 2: forcing a reconvergence (group-id 0 -> 1)..."
+vty -c "configure terminal" -c "router bgp 65099" -c "midr group-id 0"
+sleep 2
+vty -c "configure terminal" -c "router bgp 65099" -c "midr group-id 1"
+sleep 3
+
+if tail -n +"$lines_before" "$LOG" | grep -q "midr_ctrl: ${TARGET_RID}/32 在会话排除名单中，跳过自动建连"; then
+    pass "reconvergence skipped $TARGET_RID as expected (still excluded)"
+else
+    fail "expected 'skipped $TARGET_RID' log line not found — exclusion did not survive reconvergence"
+fi
+
+if vty -c "show midr neighbors" | grep -q "$TARGET_TRANSPORT"; then
+    fail "$TARGET_TRANSPORT shows up in 'show midr neighbors' — it got reconnected despite exclusion"
+else
+    pass "$TARGET_TRANSPORT absent from 'show midr neighbors' — stays disconnected"
+fi
+
+lines_before=$(wc -l < "$LOG")
+
+echo "[test_session_exclude] Step 3: midr session $TARGET_TRANSPORT remote-as $TARGET_ASN (explicit override)"
+vty -c "configure terminal" -c "router bgp 65099" -c "midr session $TARGET_TRANSPORT remote-as $TARGET_ASN"
+sleep 1
+tail -n +"$lines_before" "$LOG" | grep -q "MIDR 会话排除：${TARGET_TRANSPORT} 移出排除名单" \
+    && pass "exclusion lifted for $TARGET_TRANSPORT" \
+    || fail "no '移出排除名单' log line found for $TARGET_TRANSPORT"
+
+echo "[test_session_exclude] Waiting up to 15s for the session to re-establish..."
+for _ in $(seq 1 5); do
+    if vty -c "show midr neighbors" | grep -q "$TARGET_TRANSPORT"; then
+        pass "$TARGET_TRANSPORT reconnected after explicit override"
+        echo ""
+        echo "[test_session_exclude] All checks passed."
+        exit 0
+    fi
+    sleep 3
+done
+
+fail "$TARGET_TRANSPORT never reappeared in 'show midr neighbors' after explicit override"
diff --git a/midr-test/pm-test/midr-pm-test.toml b/midr-test/pm-test/midr-pm-test.toml
index 6ce68b4eea..01a90f73d4 100644
--- a/midr-test/pm-test/midr-pm-test.toml
+++ b/midr-test/pm-test/midr-pm-test.toml
@@ -27,7 +27,7 @@ delay = "20ms"
 
 [cells.up_loss]
 type = "Loss"
-pattern = [0.0]
+pattern = [0.05]
 
 # ── Downlink cells (ns-right → ns-left) ───────────────────────────────────────
 [cells.dn_bw]
@@ -45,7 +45,7 @@ delay = "20ms"
 
 [cells.dn_loss]
 type = "Loss"
-pattern = [0.0]
+pattern = [0.05]
 
 # ── Wiring: uplink left→right, downlink right→left ─────────────────────────────
 [links]
```

### c-8 `a99f159abb` — 留群阈值封顶到群大小（第一版）　〔bgp_midr_cl.c +36/−14 · run_test.sh +21〕

`cl_count_good_member_links` 加 `out_total` 出参（群内 is_adjacent 邻接总数，已核对 total++ 在 is_adjacent 过滤之后）；PERIODIC_SYNC 留群阈值改 `min(MIDR_CL_MIN_GOOD_LINKS, total_adjacent)`。理由：入群是"值不值得加入新群"（绝对阈值合理），留群是"要不要留下"——群本身 2~4 人时绝对阈值永远够不着，热身期一过全员集体 LEAVE、群越小越先散伙。另给 run_test.sh 加陈尸 bgpd 收割（`ip netns del` 不杀进程，孤儿 bgpd 锁住 pid 文件让新实例静默起不来）。

**点评**：封顶方向正确。边界：total_adjacent=0（光杆）→ 阈值 0 → 永远留群，但光杆必是 CREATE 创群者 = 代表，先被"代表不评估"守卫短路，不构成实际路径。陈尸收割与我方 cl-test 已知坑清单吻合，欢迎。

```diff
commit a99f159abbc45e062c70d45011eb5b22eb35e386
Author: zhc <zhang-hc22@mails.tsinghua.edu.cn>
Date:   Fri Jul 24 11:02:17 2026 +0000

    bgpd: cap PERIODIC_SYNC's stay threshold to group size

diff --git a/bgpd/bgp_midr_cl.c b/bgpd/bgp_midr_cl.c
index d1534e6347..bfadb25635 100644
--- a/bgpd/bgp_midr_cl.c
+++ b/bgpd/bgp_midr_cl.c
@@ -275,16 +275,23 @@ static void cl_handle_rep_probe_done(struct bgp *bgp,
  *
  * 两处复用同一把尺子：MEMBER_PROBE_DONE 拿它评估候选群（target=join_group_id）
  * 决定要不要 JOIN；PERIODIC_SYNC 拿它评估本节点当前所在群
- * （target=local_group_id）决定要不要 LEAVE——入群/留群用同一阈值，保持对称。
+ * （target=local_group_id）决定要不要 LEAVE——入群/留群用同一份"好链路"统计，
+ * 但两处拿这份统计去比的阈值并不对称，见 cl_handle_periodic_sync() 头注释。
+ *
+ * out_total（可选）：target_group_id 群内 is_adjacent 邻居总数（不论好坏）。
+ * PERIODIC_SYNC 拿它把留群阈值封顶到"群里实际认识的节点数"——群本身天然小
+ * （成员数 < MIDR_CL_MIN_GOOD_LINKS）时，入群用的绝对阈值永远够不着。
  */
 static size_t cl_count_good_member_links(const struct bgp *bgp,
 					 const struct midr_global_view *gv,
 					 uint32_t target_group_id,
 					 uint32_t *out_worst_rtt_us,
-					 double *out_worst_loss)
+					 double *out_worst_loss,
+					 size_t *out_total)
 {
 	struct midr_node_entry *entry;
 	size_t good = 0;
+	size_t total = 0;
 	uint32_t worst_rtt = 0;
 	double worst_loss = 0.0;
 
@@ -297,6 +304,7 @@ static size_t cl_count_good_member_links(const struct bgp *bgp,
 		if (entry->group_id != target_group_id)
 			continue;
 
+		total++;
 		link = cl_find_link_by_prefix(gv, &entry->node_id);
 		if (cl_link_is_good_for_join(link)) {
 			good++;
@@ -319,6 +327,8 @@ static size_t cl_count_good_member_links(const struct bgp *bgp,
 		*out_worst_rtt_us = worst_rtt;
 	if (out_worst_loss)
 		*out_worst_loss = worst_loss;
+	if (out_total)
+		*out_total = total;
 
 	return good;
 }
@@ -344,7 +354,7 @@ static void cl_handle_member_probe_done(struct bgp *bgp,
 	struct midr_cluster_decision d = {};
 
 	good_links = cl_count_good_member_links(bgp, gv, target_gid,
-						&worst_rtt, &worst_loss);
+						&worst_rtt, &worst_loss, NULL);
 
 	if (good_links >= MIDR_CL_MIN_GOOD_LINKS) {
 		d.decision_type = MIDR_DECISION_JOIN;
@@ -478,8 +488,15 @@ static void cl_handle_anchor_probe_done(struct bgp *bgp,
 
 /*
  * 稳态退群判定：复用 cl_count_good_member_links() 对本节点当前所在群
- * （而非候选群）计好链路数，跌破 MIDR_CL_MIN_GOOD_LINKS 时输出 LEAVE——与
- * "入群"用同一把尺子，够格才留、不够格就走。
+ * （而非候选群）计好链路数，跌破留群阈值时输出 LEAVE。
+ *
+ * 留群阈值【不能】直接照抄 MIDR_CL_MIN_GOOD_LINKS（入群用的绝对阈值）：
+ * 入群评估的是"值不值得加入一个新群"，绝对阈值合理；但留群评估的是"已经
+ * 在群里的节点还要不要留下"，若群本身成员数就小于 MIDR_CL_MIN_GOOD_LINKS
+ * （现实里群大小 2、3、4 都合法），绝对阈值永远够不着——任何这么小的群会
+ * 在热身期一过就让全体成员集体判定"好链路不够"而 LEAVE，群越小越先散伙，
+ * 无法长期存在。留群阈值改为 min(MIDR_CL_MIN_GOOD_LINKS, 群内实际认识的
+ * 邻接节点总数)：小群只要"认识的都好"就留，大群仍然要求够格的绝对数量。
  *
  * 两个前置守卫：
  *   - 本节点是群代表时不评估：代表退群目前没有"先卸任再走"的编排
@@ -495,7 +512,7 @@ static void cl_handle_periodic_sync(struct bgp *bgp,
 	struct bgp_midr *mi = bgp->midr_info;
 	uint32_t worst_rtt = 0;
 	double worst_loss = 0.0;
-	size_t good_links;
+	size_t good_links, total_adjacent, stay_threshold;
 	struct midr_cluster_decision d = {};
 
 	if (mi->local_group_id == 0) {
@@ -513,20 +530,25 @@ static void cl_handle_periodic_sync(struct bgp *bgp,
 	}
 
 	good_links = cl_count_good_member_links(bgp, gv, mi->local_group_id,
-						&worst_rtt, &worst_loss);
-	if (good_links >= MIDR_CL_MIN_GOOD_LINKS) {
-		MIDR_LOG("MIDR CL: PERIODIC_SYNC — 群 %u 仍有 %zu/%u 条好链路，留群",
-			 mi->local_group_id, good_links, MIDR_CL_MIN_GOOD_LINKS);
+						&worst_rtt, &worst_loss,
+						&total_adjacent);
+	stay_threshold = total_adjacent < MIDR_CL_MIN_GOOD_LINKS
+				  ? total_adjacent
+				  : MIDR_CL_MIN_GOOD_LINKS;
+	if (good_links >= stay_threshold) {
+		MIDR_LOG("MIDR CL: PERIODIC_SYNC — 群 %u 仍有 %zu/%zu 条好链路（认识 %zu 个邻接节点），留群",
+			 mi->local_group_id, good_links, stay_threshold,
+			 total_adjacent);
 		return;
 	}
 
 	d.decision_type = MIDR_DECISION_LEAVE;
 	d.old_group_id = mi->local_group_id;
 	d.new_group_id = 0;
-	MIDR_FLOW_LOG("MIDR CL: PERIODIC_SYNC → 群 %u 仅 %zu/%u 条好链路"
-		      "（最差 rtt=%u us, loss=%.4f），LEAVE",
-		      mi->local_group_id, good_links, MIDR_CL_MIN_GOOD_LINKS,
-		      worst_rtt, worst_loss);
+	MIDR_FLOW_LOG("MIDR CL: PERIODIC_SYNC → 群 %u 仅 %zu/%zu 条好链路"
+		      "（认识 %zu 个邻接节点，最差 rtt=%u us, loss=%.4f），LEAVE",
+		      mi->local_group_id, good_links, stay_threshold,
+		      total_adjacent, worst_rtt, worst_loss);
 	midr_nds_on_cluster_decision(bgp, &d);
 }
 
diff --git a/midr-test/cl-test/run_test.sh b/midr-test/cl-test/run_test.sh
index 63a472beb4..aaf84461d9 100755
--- a/midr-test/cl-test/run_test.sh
+++ b/midr-test/cl-test/run_test.sh
@@ -48,6 +48,27 @@ done
 
 trap 'echo "[run_test] Interrupted."; exit 1' INT TERM
 
+# ---- 0. Reap any stale bgpd instances left running by a previous, ----------
+#         incomplete run (timed out, Ctrl-C'd, or teardown.sh skipped).
+# `ip netns del` does NOT kill processes still running inside a namespace —
+# the namespace just stays alive, invisible to `ip netns list`, for as long
+# as that orphan process holds it open. The orphan keeps its old
+# /tmp/bgpd-cl-<node>.pid locked, so this run's freshly started bgpd for that
+# same node silently fails at "Could not lock pid_file ... exiting" and the
+# node never comes up — with no obvious error at the run_test.sh level.
+echo "[run_test] Checking for stale bgpd instances from a previous run..."
+shopt -s nullglob
+for pidfile in /tmp/bgpd-cl-*.pid; do
+    pid=$(cat "$pidfile" 2>/dev/null || true)
+    if [[ -n "$pid" ]] && kill -0 "$pid" 2>/dev/null; then
+        echo "  killing stale $(basename "$pidfile") (pid $pid)"
+        kill -9 "$pid" 2>/dev/null || true
+    fi
+    rm -f "$pidfile"
+done
+shopt -u nullglob
+sleep 1
+
 # ---- 1. Network setup -------------------------------------------------------
 if [[ "$DO_SETUP" -eq 1 ]]; then
     echo "[run_test] Setting up network namespaces..."
```

### c-9 `7e4385f374` — LEAVE 无处可去就不退（第一版）+ 测试时序修正　〔bgp_midr.c +22/−22 · run_test.sh +6/−5 · setup.sh +14/−6〕

LEAVE 分支把"无候选→退群后保持无群"改为**前置判断：无引导候选直接放弃退群**（不拆会话、不清群号——"留在原群好过无群"）；顺带修测试拓扑：g3a/g3b 延迟 10ms→6ms（10ms 时群 3 **群内** RTT=20ms 正好压在阈值上，g3a/g3b 自己的留群判定会抖），并把"群内 RTT = 两端时延之和"的坑写进注释。

**点评**：语义改善明显——第一版会先拆光可用会话再发现无路可走。测试参数修正说明他们真跑过并踩过群内抖动，细节可信。

```diff
commit 7e4385f37469f393dca7507520c36629f12ff61d
Author: zhc <zhang-hc22@mails.tsinghua.edu.cn>
Date:   Fri Jul 24 11:21:19 2026 +0000

    bgpd: don't strand nodes with LEAVE when there's nowhere to rejoin

diff --git a/bgpd/bgp_midr.c b/bgpd/bgp_midr.c
index a95da3ba77..3c90f20942 100644
--- a/bgpd/bgp_midr.c
+++ b/bgpd/bgp_midr.c
@@ -1350,8 +1350,22 @@ void midr_nds_on_cluster_decision(struct bgp *bgp,
 			MIDR_LOG("MIDR I-7：LEAVE 但本节点当前无群，忽略");
 			break;
 		}
+		/*
+		 * 退群只有在"退完还能重新找群"时才划算——没有引导候选就没有回
+		 * 头路，reconverge(0) 会先拆掉当前（哪怕不完美但至少连通）的群
+		 * 内会话，然后卡在无群状态出不来，比留在原群更差。这里提前判
+		 * 断，没候选就直接放弃整个 LEAVE（不拆会话、不清群号），等运
+		 * 维补 `midr bootstrap` 候选或以后有别的触发路径再说。
+		 */
+		if (!mi->bootstrap_list || list_isempty(mi->bootstrap_list)) {
+			MIDR_LOG("MIDR I-7：LEAVE 群 %u 但无引导候选可回退，放弃退群（留在原群好过无群）",
+				 mi->local_group_id);
+			break;
+		}
 		{
 			uint32_t left_gid = mi->local_group_id;
+			struct listnode *bn;
+			struct midr_bootstrap_entry *b;
 
 			/* 清群号、拆本群邻接、停非本群代表探测、重通告（群号 0）。 */
 			midr_group_reconverge(bgp, 0);
@@ -1359,29 +1373,15 @@ void midr_nds_on_cluster_decision(struct bgp *bgp,
 			/*
 			 * 自动重开一轮加入，复用 §8.32 候选引导清单——与
 			 * midr_bootstrap_self_boot_cb 相同的"开新一轮"手法：置
-			 * 意图、清 failed 标记、游标指表头、发第一跳。无候选
-			 * 可用时保持无群状态，等运维补 `midr bootstrap` 候选，
-			 * 或以后有别的触发路径。
+			 * 意图、清 failed 标记、游标指表头、发第一跳。
 			 */
-			if (mi->bootstrap_list &&
-			    !list_isempty(mi->bootstrap_list)) {
-				struct listnode *bn;
-				struct midr_bootstrap_entry *b;
-
-				mi->join_intent = true;
-				for (ALL_LIST_ELEMENTS_RO(mi->bootstrap_list,
-							  bn, b))
-					b->failed = false;
-				mi->bootstrap_cur =
-					listhead(mi->bootstrap_list);
-				MIDR_FLOW_LOG("MIDR I-7：LEAVE 群 %u，自动重新加入（%u 个引导候选）",
-					      left_gid,
-					      listcount(mi->bootstrap_list));
-				midr_bootstrap_start_attempt(bgp);
-			} else {
-				MIDR_FLOW_LOG("MIDR I-7：LEAVE 群 %u，无引导候选可用，节点保持无群状态",
-					      left_gid);
-			}
+			mi->join_intent = true;
+			for (ALL_LIST_ELEMENTS_RO(mi->bootstrap_list, bn, b))
+				b->failed = false;
+			mi->bootstrap_cur = listhead(mi->bootstrap_list);
+			MIDR_FLOW_LOG("MIDR I-7：LEAVE 群 %u，自动重新加入（%u 个引导候选）",
+				      left_gid, listcount(mi->bootstrap_list));
+			midr_bootstrap_start_attempt(bgp);
 		}
 		break;
 	case MIDR_DECISION_SPLIT:
diff --git a/midr-test/cl-test/run_test.sh b/midr-test/cl-test/run_test.sh
index aaf84461d9..4e6a4e88d9 100755
--- a/midr-test/cl-test/run_test.sh
+++ b/midr-test/cl-test/run_test.sh
@@ -2,10 +2,11 @@
 # run_test.sh — Main CL integration test.
 #
 # Topology: 10 nodes in separate Linux network namespaces, all connected via
-# an ns-hub L3 router.  tc-netem adds one-way delay on hub→node interfaces:
-#   Group 1 (g1a-g1e): 3 ms  → PM long-term RTT ≈  3 ms  (< 20 ms threshold) — best, chosen
-#   Group 3 (g3a-g3b): 10 ms → PM long-term RTT ≈ 10 ms  (< 20 ms threshold) — 2nd, 1st anchor group
-#   Group 2 (g2a-g2b): 50 ms → PM long-term RTT ≈ 50 ms  (> 20 ms threshold) — 3rd, 2nd anchor group
+# an ns-hub L3 router.  tc-netem adds one-way delay on hub→node interfaces
+# (see setup.sh for why intra-group RTT is double a node's own delay):
+#   Group 1 (g1a-g1e): 3 ms → RTT from newnode ≈  3 ms, intra-group ≈  6 ms — best, chosen
+#   Group 3 (g3a-g3b): 6 ms → RTT from newnode ≈  6 ms, intra-group ≈ 12 ms — 2nd, 1st anchor group
+#   Group 2 (g2a-g2b): 50 ms → RTT from newnode ≈ 50 ms, intra-group ≈ 100 ms — 3rd, 2nd anchor group
 #
 # Expected result: newnode JOINs group 1 after ≈125 seconds, and — as a side
 # effect of the same RECOMMEND event (doc/change-reply.md B2/疑2) — anchor-
@@ -17,7 +18,7 @@
 #          learns g2a/g3a (cross-group BGP-LS neighbors) for its rep directory.
 #   t≈3    g1a replies to REP_LIST_REQ (or retry at t≈3 if g1a not ready yet).
 #   t≈63   REP_PROBE_DONE fires (60 s EWMA warm-up): ranks g1a(≈2.9ms) <
-#          g3a(≈9.7ms) < g2a(≈48ms) → CL RECOMMEND group 1, anchor_reps=[g3a,g2a].
+#          g3a(≈5.8ms) < g2a(≈48ms) → CL RECOMMEND group 1, anchor_reps=[g3a,g2a].
 #   t≈63   NDS sends MEMBER_LIST_REQ to g1a (main) and to g3a/g2a (anchors).
 #   t≈123  MEMBER_PROBE_DONE fires: 5 group-1 members × RTT < 20 ms → CL JOIN group 1.
 #   t≈123  ANCHOR_PROBE_DONE fires (~same time, own independent timer): CL
diff --git a/midr-test/cl-test/setup.sh b/midr-test/cl-test/setup.sh
index 27c95e9f7d..63041bf866 100755
--- a/midr-test/cl-test/setup.sh
+++ b/midr-test/cl-test/setup.sh
@@ -22,11 +22,19 @@ ip -n ns-hub link set lo up
 ip netns exec ns-hub sysctl -qw net.ipv4.ip_forward=1
 
 # /30 subnets: each node gets hub.x.1 (hub side) / hub.x.2 (node side)
-# Delay = one-way delay on hub→node egress interface (controls RTT from newnode)
-#   Group 1 (g1a-g1e): 3 ms  → RTT from newnode ≈  3 ms  (well below 20 ms threshold) — best, chosen by RECOMMEND
-#   Group 3 (g3a-g3b): 10 ms → RTT from newnode ≈ 10 ms  (below 20 ms threshold)      — 2nd best, 1st anchor group
-#   Group 2 (g2a-g2b): 50 ms → RTT from newnode ≈ 50 ms  (well above 20 ms threshold) — 3rd best, 2nd anchor group
-#   newnode:            0 ms  → no added delay
+# Delay = one-way delay on hub→node egress interface, applied on EVERY node's
+# own hub leg (including between two nodes of the same group — their mutual
+# RTT is the SUM of both their own delays, not just one newnode-facing leg).
+#   Group 1 (g1a-g1e): 3 ms → RTT from newnode ≈ 3 ms; intra-group (g1x<->g1y)
+#                             RTT ≈ 6 ms — both well below 20 ms.        — best, chosen by RECOMMEND
+#   Group 3 (g3a-g3b): 6 ms → RTT from newnode ≈ 6 ms; intra-group RTT ≈ 12 ms
+#                             — both below 20 ms with margin (NOT 10 ms: that
+#                             gives a 20 ms intra-group RTT, right on the
+#                             threshold boundary — g3a/g3b would flap their
+#                             own PERIODIC_SYNC stay judgement).          — 2nd best, 1st anchor group
+#   Group 2 (g2a-g2b): 50 ms → RTT from newnode ≈ 50 ms; intra-group RTT ≈
+#                             100 ms — deliberately bad both ways.        — 3rd best, 2nd anchor group
+#   newnode:            0 ms → no added delay
 # Groups 2 and 3 exist so REP_PROBE_DONE's top-3 ranking has two real runner-up
 # candidates to exercise the anchor-connection feature (doc/change-reply.md B2/疑2):
 # after RECOMMEND picks group 1, NDS also requests member lists from groups 3 and
@@ -47,7 +55,7 @@ NODEIP=( [g1a]=10.10.11.2  [g1b]=10.10.12.2  [g1c]=10.10.13.2
          [newnode]=10.10.99.2 )
 DELAY=( [g1a]=3ms [g1b]=3ms [g1c]=3ms [g1d]=3ms [g1e]=3ms
         [g2a]=50ms [g2b]=50ms
-        [g3a]=10ms [g3b]=10ms
+        [g3a]=6ms [g3b]=6ms
         [newnode]=0ms )
 
 for node in "${NODES[@]}"; do
```

### c-10 `d30a31808d` — 封顶追加：锚点候选逐条调试日志　〔bgp_midr_cl.c +6〕

`cl_select_anchor_candidates` 循环里加一行候选评估日志（link 有无/status/rtt/loss）。纯日志。

```diff
commit d30a31808d0dc43d72212947393ccf63f5d16947
Author: zhc <zhang-hc22@mails.tsinghua.edu.cn>
Date:   Fri Jul 24 12:09:28 2026 +0000

    bgpd: cap PERIODIC_SYNC's stay threshold to group size

diff --git a/bgpd/bgp_midr_cl.c b/bgpd/bgp_midr_cl.c
index bfadb25635..b92a41b263 100644
--- a/bgpd/bgp_midr_cl.c
+++ b/bgpd/bgp_midr_cl.c
@@ -414,6 +414,12 @@ static void cl_select_anchor_candidates(const struct midr_global_view *gv,
 		if (entry->is_self || entry->group_id != target_group_id)
 			continue;
 		link = cl_find_link_by_prefix(gv, &entry->node_id);
+		MIDR_LOG("MIDR CL: 锚点候选 %pFX group=%u link=%s status=%d rtt=%u loss=%.4f",
+			 &entry->node_id, entry->group_id,
+			 link ? "found" : "missing",
+			 link ? (int)link->status : -1,
+			 link ? link->long_term.rtt_us : 0,
+			 link ? link->long_term.loss_rate : 0.0);
 		if (!cl_link_has_data(link))
 			continue;
 
```

### c-11 `607282d015` — don't strand 追加：reconverge 给锚点评估留探测 + ANCHOR 收口　〔bgp_midr.c +59/−23〕

`midr_group_reconverge` 第 4 步（停非本群代表的评估期探测）加**例外**：`anchor_group_id[]` 两个次优群的代表暂不收口——ANCHOR_PROBE_DONE 与触发 JOIN 的定时器各自独立调度、谁先谁后不定，提前删 link 会让锚点评估白算；停探逻辑抽成 `midr_stop_rep_probe_entry`（键取法与起探一致：有真名用真名，is_self/is_adjacent 双守卫）；ANCHOR 执行分支尾部补收口：消费完 evidence 后对两个锚点群的 rep_dir 条目停探、槽位清零（与 RECOMMEND 开头的清零互为双保险）。

**点评**：JOIN 与 ANCHOR 的时序竞态处理得细（这是两个独立定时器，落点只是相近）。但收口只覆盖**代表**（rep_dir 条目），锚点群**成员**仍是 F1b 的漏网之鱼。

```diff
commit 607282d015f1829fd4f2af6e8b288aa5082f8787
Author: zhc <zhang-hc22@mails.tsinghua.edu.cn>
Date:   Fri Jul 24 12:09:40 2026 +0000

    bgpd: don't strand nodes with LEAVE when there's nowhere to rejoin

diff --git a/bgpd/bgp_midr.c b/bgpd/bgp_midr.c
index 3c90f20942..9f79b1d5db 100644
--- a/bgpd/bgp_midr.c
+++ b/bgpd/bgp_midr.c
@@ -696,8 +696,41 @@ void midr_nds_set_capability(struct bgp *bgp, uint32_t new_caps)
  *   4. 停非本群群代表的评估期探测：join 第一段对 rep_dir 里【每个】群代表都起了
  *      探测（midr_join_on_rep_list），落定后除本群代表外都不再需要。它们不带
  *      is_adjacent（只探不纳入邻居），第 3 步扫不到，故按 rep_dir 单独收口——
- *      否则每 join 一次就永久多养一批跨群探测。
+ *      否则每 join 一次就永久多养一批跨群探测。**例外**：mi->anchor_group_id[]
+ *      这两个次优群的代表暂不收口——它们此刻可能还没被 ANCHOR_PROBE_DONE 读取
+ *      （该定时器与触发 JOIN 的定时器是各自独立调度的，落地时间只是相近，谁先
+ *      谁后不确定），这里提前删了 link 数据会让锚点评估白算。真正的收口挪到
+ *      ANCHOR 决策执行完之后（见 MIDR_DECISION_ANCHOR 分支尾部）。
  */
+
+/*
+ * 停止对 rep_dir 单条代表条目的评估期探测（I-2 + 删 link，不拆会话——只探不
+ * 连的代表本就没有会话）。midr_group_reconverge 第 4 步与 ANCHOR 决策执行后
+ * 的收尾共用，抽出来避免重复。键的取法必须与 midr_join_on_rep_list 起探时一
+ * 致（有真名用真名、否则用 transport 建的占位条目），否则找不到条目、停不掉。
+ */
+static void midr_stop_rep_probe_entry(struct bgp *bgp,
+				      const struct midr_rep_entry *r)
+{
+	struct bgp_midr *mi = bgp->midr_info;
+	struct midr_node_entry key = {};
+	struct midr_node_entry *rep_entry;
+
+	if (r->rep_rid.s_addr != INADDR_ANY)
+		midr_prefix_from_in_addr(&key.node_id, r->rep_rid);
+	else
+		midr_prefix_from_in_addr(&key.node_id, r->rep_transport);
+
+	rep_entry = midr_node_hash_find(&mi->global_view->nodes, &key);
+	/* is_self：本节点自兼群代表时不能把自己停了。is_adjacent：该代表若已是
+	 * 本群邻居（如它换群进了本群、而 rep_dir 里还是旧群号），归 reconverge
+	 * 第 3 步管，这里不碰——避免误伤正经邻接。 */
+	if (!rep_entry || rep_entry->is_self || rep_entry->is_adjacent)
+		return;
+
+	midr_nds_detach_node(bgp, rep_entry, MIDR_STOP_CLUSTER_CHANGE, false);
+}
+
 static uint32_t midr_group_reconverge(struct bgp *bgp, uint32_t new_gid)
 {
 	struct bgp_midr *mi = bgp->midr_info;
@@ -725,33 +758,17 @@ static uint32_t midr_group_reconverge(struct bgp *bgp, uint32_t new_gid)
 	}
 
 	/*
-	 * 4. 停非本群群代表的评估期探测。键的取法必须与 midr_join_on_rep_list
-	 *    起探时一致（有真名用真名、否则用 transport 建的占位条目），否则找不到
-	 *    条目、停不掉。两道守卫：
-	 *      - is_self：本节点自兼群代表时不能把自己停了；
-	 *      - is_adjacent：该代表若已是本群邻居（如它换群进了本群、而 rep_dir 里
-	 *        还是旧群号），它归第 3 步管，这里不碰——避免误伤正经邻接。
-	 *    不拆会话（teardown=false）：只探不连的代表本就没有会话；万一它另有会话，
-	 *    那也不是本步该管的账。
+	 * 4. 停非本群群代表的评估期探测（例外：还留给锚点评估用的两个次优群，
+	 *    见本函数头注释）。
 	 */
 	for (ALL_LIST_ELEMENTS_RO(mi->rep_dir, rn, r)) {
-		struct midr_node_entry key = {};
-		struct midr_node_entry *rep_entry;
-
 		if (r->group_id == new_gid)
 			continue; /* 本群代表，留着继续探 */
+		if (r->group_id == mi->anchor_group_id[0] ||
+		    r->group_id == mi->anchor_group_id[1])
+			continue; /* 锚点候选还没评估完，留给 ANCHOR 决策执行完后收口 */
 
-		if (r->rep_rid.s_addr != INADDR_ANY)
-			midr_prefix_from_in_addr(&key.node_id, r->rep_rid);
-		else
-			midr_prefix_from_in_addr(&key.node_id, r->rep_transport);
-
-		rep_entry = midr_node_hash_find(&mi->global_view->nodes, &key);
-		if (!rep_entry || rep_entry->is_self || rep_entry->is_adjacent)
-			continue;
-
-		midr_nds_detach_node(bgp, rep_entry, MIDR_STOP_CLUSTER_CHANGE,
-				     false);
+		midr_stop_rep_probe_entry(bgp, r);
 		reps_stopped++;
 	}
 
@@ -1507,6 +1524,25 @@ void midr_nds_on_cluster_decision(struct bgp *bgp,
 						      decision->evidence)
 						  : 0,
 			      connected);
+
+		/*
+		 * 锚点数据已经消费完，收口 reconverge 第 4 步为它俩延后的停探
+		 * （见 midr_group_reconverge 头注释"例外"那段），并把槽位清零——
+		 * 不清的话下一轮 RECOMMEND 判断"是否还留着"会被这轮的旧群号
+		 * 误伤（虽然 RECOMMEND 分支本身也会先清零，这里是双保险，两条
+		 * 路径各自独立维护自己负责的状态更清楚）。
+		 */
+		{
+			struct listnode *rn;
+			struct midr_rep_entry *r;
+
+			for (ALL_LIST_ELEMENTS_RO(mi->rep_dir, rn, r))
+				if (r->group_id == mi->anchor_group_id[0] ||
+				    r->group_id == mi->anchor_group_id[1])
+					midr_stop_rep_probe_entry(bgp, r);
+		}
+		mi->anchor_group_id[0] = 0;
+		mi->anchor_group_id[1] = 0;
 		break;
 	}
 	}
```

## 3. change-reply.md 逐条核对（对 tip 607282d015 的代码）

你的初判：A 部分除"CREATE 自建群"说错外逻辑基本无问题、代码层可能有问题；B1 方向同意代码未看；B2 与疑 1 未细看。核对结果：

| 条目 | 他的结论 | 核对结果 |
|---|---|---|
| A1 REP_ELECT/RESIGN | 加了执行分支，算法待后续 | **属实**（c-1）。且执行走 setter，我方轮 2 挂靠钩两路通吃 |
| A2 GROUP_REP 位对账 | 对齐，无代码 | 属实（CL 全程未读写该位） |
| A3 CREATE 自建群 | 创群者自动当代表（队友先前改动）；新群经引导节点自然被发现，无新增代码 | **前半属实**（正是我方 `8fb20f2`，他说的"队友"是我们）；**后半不成立 = F8**：CREATE 后可能零会话，NLRI 到不了引导节点 = CREATE 孤岛（08-01 实测），保底方案即为此立项。**你的初判正确** |
| A4 创世 | 不做自动创世 | 属实，无代码 |
| B1-Q1 退群后状态 | 清群号自动重走加入 | **属实**（c-2），且 c-9 又收紧为"无候选不退"——**最终语义比 change-reply 写的更保守**（reply 里"无候选保持无群"已过时）。代码层守卫齐：IDLE 才处理 / 代表不退 / 60s 热身闸门 |
| B1-Q2 持久排除 | 持久排除，双落点拦截 | **属实**（c-3），双落点论证成立。但"持久"不跨重启（F3）、正向命令次序 wrinkle（F4）、locator 键（F5） |
| B2/疑2 锚点连接 | 有界限时探测，长期存在的只是至多 4 条锚点链路 | **方案侧属实、两头都与代码不符**：链路建不成（**F1** 接收侧丢弃跨群 PEER_REQUEST），而成员探测收不了口（**F1b** 长期化）。"编号冲突根治待后续"的坦白属实 |
| 疑1 PERIODIC_SYNC 30s | 留着且真用上了 | 属实（c-2 挂稳态退群判定，是该 trigger 唯一消费者） |

## 4. 与保底方案的对接点（轮 2 要用，防重走）

1. **F1 = 轮 2 闸门的现身说法**：接收侧现状是 PEER_REQUEST 的"同群硬过滤"，这正是三判据（同群 ∨ 我带 BOOTSTRAP ∨ 对方在我 CL 联络集合）要重铸的那道口子。重铸时注意：闸门在 `should_peer` 之外还有 **PEER_REQUEST 接收过滤**这第二处——两处都要按三判据对齐，漏一处锚点/挂靠照样建不成。
2. **"CL 联络集合"无持久载体**：ANCHOR 的 evidence 即弃、槽位清零。轮 2 第三判据需先定集合存哪（NDS 侧记"CL 让我连的集合"？）、接收侧按什么认（对方 CL 选了我，我这边没有对称记录——考虑"对方在**其** PEER_REQUEST 里声明锚点意图 + 我方按能力位/规则校验"或方案定稿既定形状）。
3. **挂靠钩**：REP_ELECT/RESIGN 均经 `midr_nds_set_capability` → setter 内挂 GROUP_REP 位翻转钩子两路通吃 ✓（与方案定稿预判一致）。
4. **群号 0 语义重载**：LEAVE 后群号=0（无群）vs ⑧A 引导群号 0。轮 2 闸门与守卫判 BOOTSTRAP 能力位、不判群 0，无冲突，但文档里两个"群 0"要分清。
5. **should_peer 重铸防重走表追加**：保留 c-3 的排除名单检查（`midr_ctrl_connect` + `should_peer` 双落点）。
6. **僵尸 peer**：F1 修好前建过的锚点半边会话会残留 Connect/Active 并占 transport 地址（S5 第一道去重静默"复用"）——轮 2 接通接收侧后，注意存量僵尸不会自愈，实验时先清。

## 5. 移植与验证方案（放行后执行）

按 §1.6 三桶执行：

1. **桶一（照收部分）应用**：从组合补丁裁出 CL 文件全部 + 头文件接口定义 + REP_ELECT/RESIGN 执行分支 + 测试/拓扑 → sed 改名适配（《改名知会》8 条符号 + 4 个文件名；注意排除第二组原字节 `bgp_midr.h`——补丁不碰它，sed 只作用于补丁文本）→ `git apply --directory=frr --reject` → 逐 .rej 手解（预计冲突点：`bgp_midr_nds.h` 结构体新增字段撞轮 1 新成员）。NDS 的 ANCHOR case 取 c-4 stub 版。每笔手解给 before→after。
2. **桶二（我方自写）**：按语义实现 LEAVE 执行 + 会话排除（参考他的版本、日志串对齐使其测试可用；F4 次序在自写时修正），每笔照合并规矩给 before→after 预览。
3. **桶三**：不动树；相关说明进字条。
4. **构建**：`make -j bgpd/bgpd` 零告警（无新文件，subdir.am 不动）。
5. **验证**（顺序执行，宿主先 `systemctl stop frr`）：
   - cl-test `run_test.sh`（新 10 节点拓扑）：判据 = JOIN 群 1；ANCHOR 段**预期 PENDING/未见**（桶三未合并，记档为预期行为）；
   - `test_leave_rejoin.sh`、`test_session_exclude.sh`（复用同一环境，验的是我方自写的桶二实现）；
   - pm-test：先按 F7 重推期望值再跑，判据冲突则记档再议。
6. **提交**：审查档 + 交接文档落 `docs/群间保底连接/轮0/`，`SYNLS -thu` 前经你确认。

## 6. PM/CL 字条更正建议（待你拍板）

（2026-08-05 按批注 3/8-12 改口径）**单独给 zhc 一张小条，不并入 08-05 主字条，全程不提保底/骨干任何内容**。小条五段：

1. **协作规约**（以我方 07-23 字条第一节"动了你们文件 6 行"为先例）：动对方模块文件 → 附变更清单（文件/函数/量）+ diff 或 commit 指针，标明"提案（可改写）"还是"需评审"；已说好"你定我做"的接口，代做的视为**提案**，集成时对方有权改写、缺陷归实现者；交付前自测判据要真。
2. **三处"说好我做"点名**（07-23 字条原话：B1"会做的话**我把执行分支补上**"、B1-Q2"定成哪种**我都能做**"、B2"需要 → **我按你们的要求重新起探测**"）：本轮 LEAVE 执行与会话排除已由我方按选定语义**自行实现**落地，你的版本作参考；今后这类执行侧仍归我方。
3. **anchor 的 NDS/ctrl 半边未合并**（含 `recv_member_list` 三路分流重写、reconverge 停探例外、drop_pending 签名改）：待你逐项说明后再议。
4. **F1/F1b/F2 通报**（纯事实）：锚点会话现状建不成（接收过滤按"目标群≠我群"丢弃跨群 PEER_REQUEST，对端永不回连）；锚点群成员探测无收口且探测回包自刷 last_seen、永久化；测试 PASS 判据只查"尝试建连"未验 Established。修不修、怎么修归你；若需要我方接收侧配合，提需求来谈。
5. **两问**：(a) 我方"三停探点"（换群旧群成员 / CREATE 后候选群成员 / 落选代表）是否符合你们算法要求？正面回答；并说明 c-11 为何给第三点开例外。(b) `no midr session` 排除要不要跨 bgpd 重启（F3，进 bgpd.db 的话我方来做）。

**另一件要你拍板的（不进小条）**：08-05 主字条里"通报四层保底结构"一段，与你"骨干不告诉他们"的口径冲突——发前是否削掉该段，你定。

---

## 批注答疑区

（新任务独立编号，从 1 起。）

1. 【Re: 发现清单——能否标明对应哪些文件、改动了多少】已补三处：① §0 末尾新增"逐文件总改动量"表（区间合计，含落到我方树的改名对照）；② 发现清单加"位置（文件 · 函数 · 相关提交与量）"列，并区分该问题是"新增代码引入"还是"底座既有代码被新用法引爆"（F1/F1b 的涉事过滤与保活逻辑都是底座既有、本轮零改动，引爆点才是新增的 ANCHOR 路径）；③ §2 每个 commit 标题行追加〔逐文件 +/−〕。

2. 【Re: F1b 与"探测不长期化"矛盾——后半句"长期只留 ≤4 条锚点链路"你没看到吗】看到了，是我措辞不精确，已改：那句承诺 = "探测限时，长期只留链路"。**代表半边兑现了**（c-11 专门为此收口），**成员半边落空**——未被选中的成员既不属于那"≤4 条链路"，探测也没有任何停的路径（被选中者的探测延续与长期链路意图重合，不算违背）。矛盾点收窄为"锚点群成员的探测"，F1b 行与 §6 字条建议已同步改。

3. 【Re: drop_pending 是我这边还是他那边的 bug】缺陷源头在**我方**——07-10 TCP 迁移时我写的 ctrl_pending 重传队列，设计时"同类型同时只有一路在途"（join 流程确实如此），没对并发设防；在我方原有用法下**从未触发过、不构成实际故障**。他的 B2 改动让同类型三路并发，暴露后他顺手修对了（改 (dst,type) 精确清除）——修法正确，我方无需再动。§1 正面确认与 c-5 处已补出处说明。

4. 【Re: F1 除 PEER_REQUEST 外还有什么问题；这问题此前讨论过、后面几轮解决，有印象吗】(a) **有印象，你记得对**：接收侧闸门问题在保底方案批注轮已讨论、既定排**保底轮 2**"接收侧 should_peer 三判据"重铸——执行总纲轮 2 里"同群[……报文群号兜时序]"说的正是 PEER_REQUEST 携带的群号。本发现**不改排期**，价值在于确认它在 ANCHOR 场景真实咬死 + 被测试判据掩盖（zhc 可能以为这功能已经通了）。(b) 这部分除 PEER_REQUEST 外的问题就是清单里那几条：F1b（成员探测无收口）、F6（改组/中止不清锚点状态）、F2（测试判据不验 Established）、僵尸半边会话（轮 2 修好后不自愈，实验前要清，见 §4.6）；另有两条设计层：`CL 联络集合`无持久载体（§4.2，轮 2 设计输入）、他自己坦白的群号冲突未根治。没有别的了。

5. 【Re: 补的实测 = 验证群间连接的实验？预期现在失败、改闸门后成功？】对，完全正确，且本轮**只加观测不改代码**：run_test 跑完后在 newnode 用 `show bgp summary`/`show midr neighbors` 看 4 个锚点候选的会话状态 + 对端（g3a/g3b/g2a/g2b）日志 grep "peering back"。预期现在：本端卡 Connect/Active、对端无 peering back（**旧败**，记档）；保底轮 2 重铸接收侧闸门（含 PEER_REQUEST 过滤）后，同一观测应 Established（**新过**）。F2 处置格已按此细化。

6. 【Re: 两个新测试和我负责的部分有关系吗】关系很大——判定（LEAVE 阈值、排除语义的"该不该"）是 CL/他的，**执行链全是你的**：test_leave_rejoin 穿你的 `midr_group_reconverge` + §8.32 bootstrap 候选"开新一轮" + REP_LIST_REQ 链路；test_session_exclude 验的是他塞进你 `midr_ctrl_connect`/`midr_discovery_should_peer` 的排除检查 + 你的 connect_group 重收敛路径，操作用的还是你的 `midr session` 命令族。这两个脚本以后就是你这边的回归用例——尤其保底轮 2 重铸闸门后必须重跑不破。c-7 点评已补。

7. 【Re: 一个个看效率低；我关心的是他有没有改我原有代码、怎么用我的代码、我的代码有没有连带出要修的问题】新增 **§1.5** 按这三问直接作答：真正删改你既有代码的只有 **4 处**（A1–A4，其中 A2 `midr_ctrl_recv_member_list` 结构重写是唯一值得逐行抽查的，其余全是纯插入）；他对你代码的使用全走正门（B，复用清单）；"你的代码连带出的问题"共 **3 条**（C1 ctrl_pending 已被他修好、C2=F1 既定排轮 2、C3 停探原语缺件随 F1b）。建议审阅路径：精读 §0/§1/§1.5/§3/§6，§2 的 diff 只在对结论存疑时抽查对应段。

8. 【Re: ① LEAVE 后重新走 join 应由我实现】已裁定入 §1.6 桶二：c-2/c-9 的 NDS 执行半边（LEAVE 分支 + `group_settled_at` 戳记）**不移植他的 diff**，我方参考其版本自写（语义相同：IDLE 守卫 / 无群忽略 / 无候选放弃退群 / reconverge(0) / 候选清单开新一轮；日志串保持一致，他的 test_leave_rejoin 直接可用）；CL 判定半边（`cl_handle_periodic_sync` 等）是他的领地，照收。审查档与提交说明标注"NDS 执行 = 我方实现"。

9. 【Re: ② B1-Q2 根本不是他们的工作，只要他做选择】同意——07-23 字条原话就是"定成哪种我都能做"。裁定入桶二：c-3 整个不移植，会话排除由我方自写（语义取他选定的"持久排除+双落点拦截+正向命令解除"；自写时顺手修 F4——解除排除挪到 S3 撞车守卫之后）；日志串保持一致使 test_session_exclude 可用。

10. 【Re: ③ anchor 是干什么的；跨群探测不归我但他得答三停探；recv_member_list 改造不合并除非说明】anchor 机制解释已在对话中给出（一句话：join 时顺带对第 2/3 名群限时探测、选出至多 4 个跨群节点建"锚点"会话，让两群互见——但 F1 使它实际建不成）。裁定入桶三：c-5 + c-11 的 NDS/ctrl 半边**全部暂不合并**，待他说明；为保编译 ANCHOR case 取 c-4 stub 版。连带发现：**c-11 悄悄给你的"落选代表停探"（三停探点之三）开了例外**——字条两问之一就是让他正面回答三停探点是否符合要求、以及为何开这个例外。

11. 【Re: REP_ELECT/RESIGN 执行侧他也动了；A3 他有没有动我的机制；还有没有别的】REP_ELECT/RESIGN 执行分支：**收**——它是你 07-23 A1 提案表格的逐字实现（设计是你的），字条载明"动我方文件须附说明"规约即可。A3/CREATE：**他没动你的机制**——增量里 CREATE 分支零改动（diff 中仅作上下文出现），自动置代表位本来就是你的 `8fb20f2`；他也没做"CREATE 后连引导节点"（那仍是你的计划）。其余：你方文件里他动过的只剩 init/finish 配套簿记（随桶二/桶三归桶）——**没有别的了**；`bgp_midr_cl.c` 内部改动全属他的领地。

12. 【Re: "4：这两做的是啥"——F1/F1b】F1 = 他的锚点会话实际建不起来：建连末尾发的 PEER_REQUEST（"请反向连我"）带的是发起方自己的群号，对端的既有过滤把"目标群不是我群"的请求全丢——跨群必丢、对端永不回连、eBGP 单边配置永远卡 Connect/Active。F1b = 为选锚点对次优群成员起的探测没有停止机制（只停了代表的），且探测回包刷新 last_seen 让条目不过期——自维持、永久探下去。两条均以书面通报形式发他（§6 小条第 4 段），修复归他。

13. 【口头指示，2026-08-05】**移植整体暂缓**：不按 §5 动手，改为先给 zhc 发问题反馈文档（修复要求 + 说明要求 + 归属规矩），等他改完、说明齐了再合并进来。§1.6/§5 保留为届时的执行依据。反馈文档另立评审（见 `docs/交流材料-2026-08-05-nd-pm-cl增量审查反馈.md`）。
