# MIDR CL 双段决策骨架 —— 设计文档

> 日期：2026-06-25
> 目标：上传代码前划清 NDS / PM / CL 职责边界，按 `Other/接口设计文档v1_fixed.md` §1.1「新节点上线流程」
> 把被旁路/架空的 CL 控制流接通，让队友拿到"通路已连、只差各自模块内部算法"的骨架。

## 0. Context

上传代码后，PM / CL 两个模块交给队友填充。当前 CL（`bgp_midr_cl.c`）处于
**"通路接通、逻辑架空、产出悬空"** 状态——`midr_cl_on_global_view` 被频繁调用，但活跃分支
全是 `MIDR_LOG(... stub)`；唯一有实质逻辑的 `MEMBER_PROBE_DONE` 分支是死代码（全仓库无生产者）；
`midr_nds_on_cluster_decision`（I-7，实现完整）从未被调；选群被 NDS `midr_join_on_rep_list`
硬取 `rep_dir` 首条旁路。结果：队友拿到的代码断线，得自己排查。

## 1. 已核实的事实（读现有代码得出）

1. **全网可见性是 BGP-LS 原生泛洪，不是 midr_info 造的**。`bgp_ls_originate_bgp_node`
   只注入本节点自己一条 Node NLRI、**完全不读 global_view**；BGP 逐跳转发实现全图扩散。
   缩小/改写 global_view 不影响发包与跨群可见（跨群全量在 BGP-LS 库 `bgp->ls_info`）。
   `midr_propagate_self` 无需改。
2. **PM stub 已能驱动流程**：`midr_pm_add_target`（I-1）合成假指标并**同步经 I-5**
   调 `midr_nds_on_link_update` → `notify_cl(...)`。
3. **稳态周期探测已实现且只探邻居**：`midr_pm_probe_timer` 只对 `midr_node_established_peer`
   的节点探测，但其 I-5 回来被误报为 REP_PROBE_DONE（应报 NODE_CHANGE）。
4. **链路表会混入非邻居（缺陷）**：`add_target` 在 decide-peer **之前**对每个通过
   `midr_discovery_filter` 的节点都探测一次。
5. **`on_node_nlri` 是 find-or-create + 逐字段增量更新**（asn/group/cap/transport/last_seen/is_self），
   不碰其他字段。新增 `is_adjacent` 与之正交，泛洪不会覆盖邻居标记。**该函数本次不改。**
6. **两处旁路**：`midr_join_on_rep_list` 探 rep 后硬取首条直发 MEMBER_LIST_REQ（跳过
   REP_PROBE_DONE→RECOMMEND）；`recv_member_list` 直接建连、不入 global_view、不探成员、
   不发 MEMBER_PROBE_DONE（跳过 →JOIN）。

## 2. CL ↔ NDS 解耦契约

**NDS 与 CL 只经两个方向通信，互不调用对方内部函数：**

| 方向 | 接口函数 | 谁调谁 | 载荷 |
|---|---|---|---|
| 下行 I-3 | `midr_nds_notify_cl(bgp, trigger)` → `cl_callback` | **NDS 调 CL** | `global_view` + `trigger` |
| 上行 I-7 | `midr_nds_on_cluster_decision(bgp, &decision)` | **CL 调 NDS** | `struct midr_cluster_decision` |

- **NDS**：状态变化点发 `notify_cl(trigger)`，收到 CL 的 `decision` 后按 `decision_type`
  执行副作用（发请求/改 group/originate/停探）；不调 CL 任何算法函数。
- **CL**：只读 `global_view`（只看 `is_adjacent` 子集），按 trigger 出 `decision` 回灌；
  不碰 BGP-LS/会话/定时器。
- **PM**：只让真实探测经 I-5 回灌，**不感知 rep/member**（trigger 归属由 NDS 的 `join_phase` 决定）。

### 2.1 trigger × decision 职责表（§1.1 对齐）

| I-3 trigger | NDS 何时发 | CL 该做 | 回灌 decision |
|---|---|---|---|
| `REP_PROBE_DONE` | `join_phase==PROBING_REPS`，PM 反馈 rep 指标 | 选最优 rep | `RECOMMEND` |
| `MEMBER_PROBE_DONE` | `join_phase==PROBING_MEMBERS`，PM 反馈成员指标 | 评估入群 | `JOIN`/`CREATE` |
| `NODE_CHANGE` | 稳态：节点增删改、周期探测 | 评估换群/分裂 | 视情况 `SPLIT` 等 |
| `CAPABILITY_UPDATE`/`PERIODIC_SYNC` | 能力变更 / 定时同步 | 重评估 | — |

### 2.2 NDS 对 decision_type 的执行（`midr_nds_on_cluster_decision`）

| decision | NDS 执行 |
|---|---|
| `RECOMMEND` | 幂等 guard→`join_phase=PROBING_MEMBERS`；发 MEMBER_LIST_REQ |
| `JOIN` | 幂等 guard→改 group + originate TLV1185；`join_phase=IDLE` |
| `CREATE` | 同上，自建群 |
| `SPLIT` | originate 分裂后 group |
| `LEAVE` | **待办**（stub） |

## 3. 目标数据流（§1.1 双段）

```
midr_join_via_bootstrap → REP_LIST_REQ → recv_rep_list → midr_join_on_rep_list
  └ join_phase=PROBING_REPS；对每个 rep I-1 add_target（删除硬取首条）
       │ PM 合成指标 → I-5 on_link_update（phase=PROBING_REPS ⇒ REP_PROBE_DONE）
  CL: 选 rep（取首条默认/随机注释并列）→ I-7 RECOMMEND
  NDS on RECOMMEND: 幂等 guard → join_phase=PROBING_MEMBERS；发 MEMBER_LIST_REQ
  → recv_member_list: find-or-create 入 global_view(is_adjacent=1) + I-1 + connect_group
       │ PM 合成指标 → on_link_update（phase=PROBING_MEMBERS ⇒ MEMBER_PROBE_DONE）
  CL: 评估入群（骨架默认满足）→ I-7 JOIN
  NDS on JOIN: 幂等 guard → group 更新 + originate；join_phase=IDLE（回稳态）
```

去重：两段 add_target 同步循环都会多次触发对应 DONE；靠 NDS 在 `on_cluster_decision`
RECOMMEND/JOIN 用 `join_phase` 幂等 guard 去重。

## 4. 改动清单

> 全部改动仅涉及既有 .c/.h 文件，无新文件，不动 subdir.am。编译通过（`make -C frr -j bgpd/bgpd` 无警告）。

### 4.1 改动 1 — 引入 `join_phase`，让 on_link_update 正确分发 trigger

**为什么**：PM 探测一个地址时**自己不知道**这是"探群代表"还是"探群成员"。要让 I-5 回来时发对
trigger，就得在 NDS 侧维护一个阶段状态，PM 因此完全不必感知 rep/member 语义（解耦关键）。

**文件**：`bgp_midr.h`、`bgp_midr.c`

**头文件**：新增枚举和字段
```c
// bgp_midr.h: 在 midr_join_phase 枚举中定义三个状态
enum midr_join_phase {
    MIDR_JOIN_IDLE = 0,        // 未在加入流程中（稳态）
    MIDR_JOIN_PROBING_REPS,    // 正在探测群代表
    MIDR_JOIN_PROBING_MEMBERS, // 正在探测目标群成员
};

// struct bgp_midr 中新增字段
enum midr_join_phase join_phase; // 决定 I-5 回灌发哪个 trigger
```

`join_in_progress` 保留给 `show midr join`，由 `join_phase != IDLE` 同步维护（中文注释说明两者关系）。

**on_link_update 修改**（bgp_midr.c:600-602）：把原来**无条件**把 UP 探测全当 REP_PROBE_DONE 的
逻辑，改为按 `join_phase` 选 trigger：
```c
// 原来（错误）：非 DOWN 就报 REP_PROBE_DONE，稳态周期探测也被当成"探代表"
// 现在：按 join_phase 分发
enum midr_trigger_type trigger;
if (status == MIDR_LINK_DOWN)
    trigger = MIDR_TRIGGER_NODE_CHANGE;
else if (mi->join_phase == MIDR_JOIN_PROBING_REPS)
    trigger = MIDR_TRIGGER_REP_PROBE_DONE;
else if (mi->join_phase == MIDR_JOIN_PROBING_MEMBERS)
    trigger = MIDR_TRIGGER_MEMBER_PROBE_DONE;
else
    trigger = MIDR_TRIGGER_NODE_CHANGE;  // 稳态周期探测归位到这里
midr_nds_notify_cl(bgp, trigger);
```

**效果**：稳态周期探测不再误报 REP_PROBE_DONE，join 期间的正确分发由 phase 保证；PM 照样只调
`add_target` → I-5 → `on_link_update`，完全不知道自己在探 rep 还是 member。

---

### 4.2 改动 2 — `is_adjacent` + 重构 `on_node_discovered`

**为什么**（三个问题一次修）：
1. `global_view->nodes` 现在是"全量 NLRI 镜像"而非"邻居质量全图"，CL/PM 需要区分两者。
2. `on_node_discovered` 的 `add_target` 在 decide-peer **之前**执行，导致每个泛洪节点（无论哪群）
   都被探测一次并建 link entry——链路表混入非邻居。
3. 末尾的 `midr_nds_notify_cl(NODE_CHANGE)` 在 NLRI 逐条解析循环（bgp_ls.c:777）里每条调一次，
   呆；且 peer=false 的非邻居也被通知，CL 只看 is_adjacent 子集、不该关心。

**文件**：`bgp_midr.h`、`bgp_midr.c`

**is_adjacent 字段**（bgp_midr.h）：
```c
// struct midr_node_entry 新增：
bool is_adjacent; // 仅泛洪收到=false；建立探测/会话=true。
                  // CL/PM 邻居质量全图只看 true 子集。
                  // 与 on_node_nlri 逐字段更新正交，泛洪不会清掉它。
```
> 关键纪律：`on_node_nlri` 只逐字段更新 asn/group/cap/transport/last_seen/is_self，不碰
> `is_adjacent`。所以无论 join 先还是泛洪先，邻居标记都不会被覆盖。**该函数本次不改。**

**抽 `midr_discovery_should_peer`**（bgp_midr.c）：
```c
// 决定是否与一个【发现阶段】学到的节点建立邻居关系（探测+建会话）。
// 保守 stub：暂用"本群匹配"——只对与本节点同群的节点建邻居，作为天然节流。
// 去掉对同步 link metrics 的依赖（PM 真实化后 metrics 本就异步，不能同步读）。
static bool midr_discovery_should_peer(struct bgp *bgp,
                                       const struct midr_node_entry *entry)
{
    struct bgp_midr *mi = bgp->midr_info;
    return entry->group_id != 0 && entry->group_id == mi->local_group_id;
}
```
> 名字带 `discovery`，标明用在发现阶段。真实决策机制（跨群建连何时该做）是 CL 的活，留待后续。

**重写 `on_node_discovered`**：三步变——不再先探测再决定，而是先判再做：
```c
static void midr_nds_on_node_discovered(struct bgp *bgp, struct midr_node_entry *entry)
{
    struct prefix locator;
    // 1. 探测前粗筛（用户 stub，现仅排除 self）
    if (!midr_discovery_filter(bgp, entry))
        return;
    // 2. 决定是否建邻居
    if (!midr_discovery_should_peer(bgp, entry)) {
        MIDR_LOG("MIDR 发现：节点 %pFX 群 %u -> 仅观测（非邻居）", ...);
        return;
    }
    // 3. 成为邻居：标记 is_adjacent + I-1 探测 + 建会话
    entry->is_adjacent = true;
    midr_node_get_locator(entry, &locator);
    midr_pm_add_target(bgp, &locator, MIDR_SRC_GOSSIP, entry->capabilities);
    midr_ctrl_on_node_update(bgp, entry);
    // 【删除了原来的 midr_nds_notify_cl(NODE_CHANGE)】—— 理由：
    // ① 在 NLRI 逐条解析循环里被反复调，每个节点通知一次，呆；
    // ② peer=false 的非邻居，CL 不关心，不该通知；
    // ③ 成为邻居后 add_target→I-5→on_link_update 已带正确 trigger 通知 CL。
}
```
> 说明：删除 notify_cl 后，宏观仍是"每个邻居经 on_link_update 各 notify 一次"——PM stub
> 在 discovery 同步路径触发 I-5 造成瞬时爆发；真实 PM 异步只是把这些 notify 摊到各自探测周期，
> 根治靠 debounce 聚合（待办 6）。NODE_CHANGE 对 CL 幂等，多调不影响正确性。

**is_adjacent 置位不在 `midr_try_connect`**：它拿的是 `recv_member_list` 栈上的临时副本
（`struct midr_node_entry m = {}`），在那改 is_adjacent 改的是副本、丢了。必须在 global_view
里的真实 entry 上置位——discovery 路径的 entry 本就是 hash 里的真实条目，直接改即可；
member 路径在改动 6 的 `midr_nds_learn_member` 里置位。

---

### 4.3 改动 2b — 稳态周期探测对象改为 is_adjacent + established

**文件**：`bgp_midr_pm.c`

`midr_pm_probe_timer` 原来只用 `midr_node_established_peer`（有没有 Established 会话）过滤；
现在加 `is_adjacent`（是不是邻居）作为第一个语义判据，两者都要：
```c
if (!entry->is_adjacent)               // 邻居语义判据
    continue;
if (!midr_node_established_peer(...))   // 可达性判据（会话已建立才探得通）
    continue;
```
注释说明 `established ⊆ is_adjacent`，两个判据分别承担"是不是邻居"与"现在能不能探到"。

---

### 4.4 改动 3 — join 第一段：删硬取首条，交 CL

**为什么**：`midr_join_on_rep_list`（bgp_midr.c:885）原本探完 rep 后**直接取 rep_dir 首条**、
**直接调 originate + send_member_request**，把 CL 的 REP_PROBE_DONE→RECOMMEND 整条链旁路了。
选群职责应归 CL，NDS 只负责"探 rep + 等 CL 决策"。

**文件**：`bgp_midr.c`

**修改前**（旁路版）：
```c
// 对每个 rep I-1 探测 → 硬取首条 → 直接 originate + send_member_request
chosen = listgetdata(listhead(mi->rep_dir));
midr_originate_group_update(bgp, chosen->group_id, mi->local_group_id);
mi->join_group_id = chosen->group_id;
midr_ctrl_send_member_request(bgp, chosen->rep_transport, chosen->group_id);
```

**修改后**：
```c
mi->join_phase = MIDR_JOIN_PROBING_REPS;  // 此后 on_link_update 发 REP_PROBE_DONE
for (每个 rep) {
    midr_pm_add_target(bgp, &locator, MIDR_SRC_BOOTSTRAP, 0);
    MIDR_FLOW_LOG("MIDR 加入：I-1 探测群代表 %pI4（群 %u）", ...);
}
// 不选群、不发 member 请求——等 CL 的 REP_PROBE_DONE→RECOMMEND 来驱动下一步
```

`join_phase=PROBING_REPS` 一设，后续 PM 合成指标 → I-5 → on_link_update 就自动发
REP_PROBE_DONE → CL 选 rep → RECOMMEND → NDS 发 MEMBER_LIST_REQ。整条链就通了。

---

### 4.5 改动 4 — CL 双段决策

**文件**：`bgp_midr_cl.c`

**原来**：MEMBER_PROBE_DONE 分支是死代码（无生产者）、REP_PROBE_DONE 是 stub。
`midr_cl_collect_groups` 是从 global_view 收群的辅助函数，在分层发现下无意义（选群走 rep_dir）。

**现在**：CL 只保留一个入口 `midr_cl_on_global_view`，在 REP_PROBE_DONE 和 MEMBER_PROBE_DONE
两个分支填骨架决策：

**REP_PROBE_DONE → RECOMMEND**：
```c
case MIDR_TRIGGER_REP_PROBE_DONE: {
    // 从候选群代表里选一个（= 选群），经 I-7 RECOMMEND 回灌
    // 候选代表在 mi->rep_dir 中
    struct midr_rep_entry *chosen;

    // === 策略一：取首条（默认启用）===
    chosen = listgetdata(listhead(mi->rep_dir));

    // === 策略二：随机选（并列备选，默认注释；联调可解开）===
    // { ... frr_weak_random() % count ... }

    struct midr_cluster_decision d = {};
    d.decision_type = MIDR_DECISION_RECOMMEND;
    d.new_group_id = chosen->group_id;
    d.recommended_rep = ...;           // chosen->rep_transport 填进 prefix
    MIDR_FLOW_LOG("MIDR CL：REP_PROBE_DONE → 推荐群代表 %pI4（群 %u）", ...);
    midr_nds_on_cluster_decision(bgp, &d);
    break;
}
```
> 这是**队友 CL 的第一个主填充点**：应基于 is_adjacent 邻居的链路指标选最优代表，当前"取首条"是
> 确定性占位，随机版作为并列备选注释保留。

**MEMBER_PROBE_DONE → JOIN**：
```c
case MIDR_TRIGGER_MEMBER_PROBE_DONE: {
    // 守卫：只在 join 的"探成员"阶段处理
    if (!mi || mi->join_phase != MIDR_JOIN_PROBING_MEMBERS) { ... break; }

    // 骨架默认"满足入群"→ JOIN 当前 join_group_id
    struct midr_cluster_decision d = {};
    d.decision_type = MIDR_DECISION_JOIN;
    d.new_group_id = mi->join_group_id;
    d.old_group_id = mi->local_group_id;
    MIDR_FLOW_LOG("MIDR CL：MEMBER_PROBE_DONE → 加入群 %u", mi->join_group_id);
    midr_nds_on_cluster_decision(bgp, &d);
    break;
}
```
> 这是**队友 CL 的第二个主填充点**：应基于 is_adjacent 成员的链路指标评估入群条件
> （如群内 ≥5 节点满足长期 RTT<20ms 则 JOIN，否则尝试次优代表 / CREATE 自建）。

删除了 `midr_cl_collect_groups`（无用的辅助函数）。

其余 trigger（NODE_CHANGE/CAPABILITY_UPDATE/PERIODIC_SYNC）保持 stub + 中文注释。

---

### 4.6 改动 5 — NDS 执行 RECOMMEND 和 JOIN（填 I-7 收口）

**文件**：`bgp_midr.c`，函数 `midr_nds_on_cluster_decision`

**原来**：RECOMMEND 分支只打 stub 日志，JOIN/CREATE 没有幂等 guard、不收尾 phase。

**现在**：

**RECOMMEND 分支**（I-7 第一段收口）：
```c
case MIDR_DECISION_RECOMMEND:
    // 幂等 guard：只在 PROBING_REPS 阶段处理第一个 RECOMMEND
    // （探测同步循环会触发多次，第一次把 phase 推进到 PROBING_MEMBERS，
    //   后续因 phase 不符被忽略）
    if (mi->join_phase != MIDR_JOIN_PROBING_REPS) { ... break; }
    mi->join_phase = MIDR_JOIN_PROBING_MEMBERS;   // 进入探成员阶段
    mi->join_group_id = decision->new_group_id;    // 锁群
    midr_originate_group_update(...);              // 通告本节点选定群
    midr_ctrl_send_member_request(...);            // 向推荐代表请求成员列表
    MIDR_FLOW_LOG("MIDR I-7：RECOMMEND 群代表 %pFX → 进入探成员阶段，请求群 %u 成员", ...);
    break;
```
> 待办 1：若代表中途离线，REP_PROBE_DONE 可能因"探不齐"而发不出，现阶段靠"探到即推进"跑通正常
> 流程，超时兜底后续再做。

**JOIN/CREATE 分支**（I-7 第二段收口）：
```c
case MIDR_DECISION_JOIN:
    // 幂等 guard：只在 PROBING_MEMBERS 阶段处理第一个 JOIN
    if (mi->join_phase != MIDR_JOIN_PROBING_MEMBERS) { ... break; }
    mi->local_group_id = decision->new_group_id;
    midr_originate_group_update(...);
    mi->join_phase = MIDR_JOIN_IDLE;      // join 完成，回稳态
    mi->join_in_progress = false;         // 同步 show midr join
    // 注释：此后探测的 I-5 回灌按 NODE_CHANGE 处理，不再是 rep/member 段
    break;

case MIDR_DECISION_CREATE:                // 自建新群，同期收尾
    if (mi->join_phase != MIDR_JOIN_PROBING_MEMBERS) { ... break; }
    mi->local_group_id = decision->new_group_id;
    midr_originate_group_update(..., 0);
    mi->join_phase = MIDR_JOIN_IDLE;
    mi->join_in_progress = false;
    break;
```

**SPLIT**：不改（已实现 originate），加入幂等 guard。

**LEAVE**：保持 stub + 待办标记。

---

### 4.7 改动 6 — `recv_member_list` 灌表 + 复用 `connect_group`

**为什么**：
1. 原来直接对 wire 解出的临时 `struct midr_node_entry` 调 `try_connect`，成员不入 global_view——
   后续泛洪到达时 is_adjacent 仍为 0，邻居语义丢失。
2. 原来裸 for 逐个建连，而 `midr_ctrl_connect_group(group_id)`（已实现但闲置）遍历 global_view
   同群节点建连，语义更全（泛洪学到的同群节点也一并连上）。
3. 不能在 `try_connect` 里改 is_adjacent（持栈上临时副本）——必须先灌入 global_view 再置位。

**文件**：`bgp_midr_ctrl.c`、`bgp_midr.h`、`bgp_midr.c`

**新增 `midr_nds_learn_member`**（bgp_midr.c，由 NDS 统一负责灌表，ctrl 侧只把 wire 字段交进来）：
```c
void midr_nds_learn_member(struct bgp *bgp, struct in_addr rid, as_t asn,
                           struct in_addr transport, uint32_t group_id)
{
    // find-or-create 进 global_view->nodes
    entry = midr_node_hash_find(...);
    if (!entry) { entry = XCALLOC(...); midr_node_hash_add(...); }
    // 刷新字段
    entry->asn = asn;
    entry->group_id = group_id;
    entry->transport_addr = transport;
    entry->has_transport_addr = true;
    entry->last_seen = monotime(NULL);
    entry->is_self = midr_prefix_is_self(bgp, &entry->node_id);
    entry->is_adjacent = true;  // 成员表里的就是要建邻居的对象
    // I-1 探测
    midr_pm_add_target(bgp, &locator, MIDR_SRC_BOOTSTRAP, entry->capabilities);
}
```

**重写 `recv_member_list`**（bgp_midr_ctrl.c）：
```c
// 第一步：把成员表灌入 global_view + 标记邻居 + I-1 探测
// 【必须先灌入，第二步 connect_group 才能从 global_view 找到它们】 
for (i = 0; i < count; i++) {
    if (skip_self) continue;
    midr_nds_learn_member(bgp, items[i].rid, ntohl(items[i].asn),
                          items[i].transport, ntohl(items[i].group_id));
}
// 第二步：连接该群全部已知成员（复用 connect_group，替换原裸 for）
connected = midr_ctrl_connect_group(bgp, mi->join_group_id);
// 不在此清 join_phase——收尾交 NDS on_cluster_decision(JOIN)
```

**`midr_try_connect` 不改**：只负责建一个 peer 会话 + PEER_REQUEST 反向建连。

> **PEER_REQUEST 机制**（`midr_ctrl_send_peer_request`）：multihop eBGP 两端必须互配 neighbor。
> A 建邻居 B 后通过 UDP 5859 把自描述报文（A 的 rid/asn/transport/group）发给 B；B 收到后若同群
> 则 `try_connect(A)` 反向建邻居；握手终结于 dedup（`peer_lookup` 发现已存在→return）。重传在
> 会话 Established 后停止。暂无鉴权（TODO）。双向几乎同时 TCP 连接会触发 BGP 碰撞消解，一过性自愈。

---

### 4.8 未修改的文件

以下经代码核实**无需改动**：

| 文件/函数 | 理由 |
|---|---|
| `on_node_nlri` | 逐字段增量更新（asn/group/cap/transport/last_seen/is_self），与 is_adjacent 正交，泛洪不会覆盖邻居标记 |
| `midr_propagate_self` | 只调 `bgp_ls_originate_bgp_node`，后者只读 `bgp->midr_info->local_*`，完全不碰 global_view |
| `bgp_ls_originate_bgp_node` | 全图泛洪是 BGP-LS 原生行为，midr 只是镜像收端数据进 global_view |
| `midr_try_connect` | 只负责建 peer 会话 + PEER_REQUEST 反向建连，持临时副本不改 global_view |
| `subdir.am` | 无新文件 |

## 5. 后续待办（非本次范围）

1. **"等探齐"异常**：若某目标节点中途下线，DONE 可能永发不出。后续做超时/计数兜底。
2. **`LEAVE` 决策**：仍 stub（withdraw group + I-2 停探未实现）。
3. **`midr_discovery_filter` 真实粗筛规则**（现仅排除 is_self）。
4. **PM 真实 UDP 探测**替换 `midr_pm_fake_metrics`。
5. **CL 真实算法**：选最优 rep（基于 is_adjacent 邻居指标）、入群 ≥5 节点阈值、CREATE/SPLIT。
6. **discovery 阶段 notify 聚合（debounce）**：PM stub 同步触发使新邻居各 notify 一次，
   异步不根治；真正根治靠 debounce timer 批量聚合。
7. **`midr group-id <N>` 改组不重收敛**（现有 bug）：改 group 后不与原组断连/新组建连。
8. **主动/被动下线处理不完善**。
9. **下线后本地表清理缺失**：`on_node_withdraw`/expire 删 node 但未删 links 对应项。

## 6. 不做（边界）

- 不实现真实选群/入群算法、真实探测（留队友）。
- 不动 `midr_propagate_self`/`bgp_ls_originate_bgp_node`/`on_node_nlri`（已证明无需）。
- 不引入双表；跨群全量信息继续依赖 BGP-LS 库 + global_view 镜像。

## 7. 交付给队友的提示

- **CL 只改 `bgp_midr_cl.c`**：在 `midr_cl_on_global_view` 各 trigger 分支填算法 + 填
  `decision`，经 `midr_nds_on_cluster_decision` 回灌；不碰 NDS/BGP-LS。两个主填充点：
  REP_PROBE_DONE→RECOMMEND（选 rep）、MEMBER_PROBE_DONE→JOIN/CREATE（入群评估）。
- **PM 只改 `bgp_midr_pm.c`**：真实探测替换假指标，经 I-5 回灌；trigger 归属由 NDS
  `join_phase` 决定，PM 无需感知 rep/member。
- CL/PM 评估只认 `is_adjacent==true` 节点 + links 表；跨群全量查 BGP-LS 库或 nodes
  全量镜像。
- 以 `Other/接口设计文档v1_fixed.md` §1.1 + 现有代码为准；`NDS接口对接文档v1.md` 已过时。
