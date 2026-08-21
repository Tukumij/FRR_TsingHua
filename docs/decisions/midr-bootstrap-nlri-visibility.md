# 引导节点照发 Node NLRI + CL 读表收口 getter

> 2026-08-21/22 定稿并实施。分支 `baseline-backbone`。
> 过程档：`docs/对接第二组/轮3/plan-引导节点发NLRI议题.md`（主）、`plan-引导NLRI-遗留现象调查.md`（遗留现象）。
> 对 zhc 的知会：`docs/群间保底连接/轮0/致zhc-合并结论与知会.md` **第十节**（08-22 补录，追加在文末）。
> 实验过程与原始数据：`docs/experiments/2026-08-22-引导NLRI震荡与overlay抗抖.md`（§5-2 震荡机制、§6 holdtime 的完整取证在那）。

## 1. 结论

**引导节点照发自己的 Node NLRI，群号仍是 0**；把"引导不该被别人当成聚类候选"这件事从**产出侧**（源头闭嘴）挪到**消费侧**（CL 读表时过滤）。两条改动：

1. **拆掉"成为引导就自动关 BGP-LS 导出"那套机制**（保底轮 2 批 5b 的 `midr_nds_bootstrap_stop_distribute` 及其两个调用点全删），引导的 conf 与普通节点一样写 `distribute bgp-fabric-link-state`。
2. **CL 读节点表统一走 getter** `midr_nds_cl_nodes_getter()`（`bgp_midr_nds.c`）：返回滤掉**群号 0**（引导 + 尚未入群的节点）后的节点清单，CL 三处遍历（`cl_max_group_id` / `cl_count_good_member_links` / `cl_select_anchor_candidates`）换用它。

**上报给第二组的那道闸不动**：引导仍不调 `node_upsert`，连引导的链路也仍不上报（`facts.c` 两道上报闸门 + `snapshot_node_eligible` 那道复核，三处 `midr_nds_is_bootstrap()` 全部保留）。即"我方 BGP-LS 泛洪里有引导，第二组的 MIDR-LS 里没有引导"，两者不矛盾——群号 0 本就不进他们的 Membership/TED。

## 2. 判据与理由

- **过滤判据取"群号 0"而非 BOOTSTRAP 能力位**：能力位在 TLV 1187 里带 seqno，条目可能先进表、后补位，中间有空窗；群号随 NLRI 同时到达，没有这个时间差。附带好处是"尚未入群的普通节点"也一并不参与 CL 决策，这正是想要的语义。
- **收口的价值不在今天而在将来**：CL 那三处**本来就各自有一道群号过滤**，引导条目进表后当天不改任何决策行为（实测 CL 基线一字未变）。收口是为了防"以后谁新写第四处遍历忘了滤"——规矩从"每处自觉"变成"读表只有一个口子，滤群 0 是口子自带的"。
- **getter 形态 = 返回过滤后的链表，不是迭代器**：`frr_each` 的 hash 挂链嵌在条目结构体里，一个条目同时只能挂一个 hash，getter 不可能凭借用指针再造一个"过滤后的 hash"；改成链表后，CL 里节点遍历与既有的链路遍历（`ALL_LIST_ELEMENTS_RO`）写法一致。元素是借用指针，用完 `list_delete()` 只释放链表本身（成例：`cl.c` 的 anchor_reps）。
- **为什么不再需要"引导对普通节点隐身"**：连接保护不依赖它——建连侧 `midr_discovery_should_peer()` 早有群 0 闸门，引导进表也不会被自动建连（实测：成员只有 4 条同群会话，无一条连引导）；PM 只对同群起探（实测探测目标里零引导）。

## 3. 被否方案

- **给引导配"特殊群号"随便发**（08-20 前的候选终态）：特殊群号是真群号，第二组会为它生成全局 ACTIVE Membership、prefix 聚合可能产出"引导群"的 Group Prefix 对象，第三组的路径计算会把引导群当可路由目标。要么去求他们加抑制，要么自证孤立节点在 SPF 天然不可达——跨组、成本高。群号留 0 则这条全部消失。
- **只给 Node NLRI 单独开洞**（enable_distribution 保持关，在 `propagate_self` 里绕过闸门）：改动更小，但给传播面单点添一个引导特例、5b 机制半死不活留着；而它保住的差别（引导不发 link/prefix NLRI）没有任何消费者在乎——我方只解析 Node NLRI，第二组走接口不走我们的泛洪。
- **连上报闸门一起拆**（引导也报 `node_upsert`）：与轮 3 刚定稿的 snapshot 口径"本机是引导 → 空快照 + 返回 0"直接冲突，resync 会把引导抹掉、下次变更又装回来，跨 resync 横跳。要自洽就得改刚定稿的对接线语义，超出"纯组内改动"的边界。

## 4. 实测（15 节点骨干台子 midr-backbone）

七条判据，六条 PASS + 一条改判：

| 判据 | 结果 |
|---|---|
| 引导可见性 | ✅ m1a/r1/z1 表里 b1–b5 全在，`group 0` + `Bootstrap` 位 |
| 稳态不被 expire 踢 | ✅ 条目持续 10+ 分钟（阈值 15s）；正样本见 §5 |
| 不对引导建连 | ✅ 成员只有 4 条 `SAME_GROUP` 会话；补边兜底日志对引导零命中（有同群正样本） |
| 不对引导起探 | ✅ PM 目标只有 4 个同群邻居 |
| CL 基线不变 | ✅ 群 1 = r1(Rep)+m1a+m1b+z1+z2、群 2 = r2(Rep)+m2a，每群恰一代表，全网 `CREATE` 零次 |
| 种子学习复活 | ✅ 成员 `bgpd.db` 里落着 5 台引导的 transport+rid（全新容器，只能是本轮学的） |
| 挂靠不受扰 | ⚠ 稳态正常；伪下线场景另有结论，见 §5 |

**副作用（预期内）**：引导的骨干边会以原生 Link NLRI 进各节点 LS RIB——我方不读 Link NLRI，第二组走接口取数，属纯 wire 噪声。

## 5. 伪下线形态：机制自洽，不修（08-22 定性）

实验中用 `midr keepalive-suppress` 让引导"会话还在但停发 NLRI"，观察到两件事，**都不是本次改动的 bug**：

1. **expire 判死引导 → 连带拆掉挂靠边，且不重挑**。拆边有两条路，只有一条接了重挑：对端**真断开**走 `peer_status_hook` → `attach_note_down` → 重挑（实测停 b5 进程，r1/r2 都完整重挑）；**expire 判死**走 `detach_node` → `detach_transport`，没有重挑。后者接不上钩子有两道硬坎：钩子只认"掉出 Established 的沿"（这道守卫是 08-13 故意加的，少了它新建 peer 会自己跟自己打架），而 expire 是我方主动 `peer_delete`；且**销账先于拆 peer**，钩子回调查台账必然扑空。
   **定性**：在 expire+keepalive 的语义里"停发 keepalive"就等于宣告下线，判死拆边是自洽的；伪下线（宣告死了、人还活着）只会由"进程卡死但 TCP 未断"这类边角产生，且 keepalive/expire 本身排期在轮 4/5 删除。**不修**，留档见记档清单第 42 条（含将来真要修时的落点：`detach_transport` 销账前记 ATTACH 账、拆完丢 `attach_down_pending` 延迟队列，**不动会话钩子**）。

2. **条目"删掉又自己回来"的震荡**，三轮实验（b1/b5/b4）全部复现且恰好两次。机制查清：

   ```
   T+0    抑制 → 对象停发自身 NLRI
   T+15   expire 判死 → 删 MIDR 条目 + 拆直连会话
          ↓ 拆会话使 BGP 撤销"从它直连学到的路径"，该 NLRI 的最优路径切换到经中转邻居的备份路径
          ↓ 这次切换重新触发 MIDR 收包挂接点 → 条目重建
   T+30   再次 expire（备份路径同样不再刷新）
          ↓ 这次已无会话可拆，无新触发
   之后    条目彻底消失
   ```

   **三个假设的定案**（`debug bgp link-state` + `debug bgp midr` 双侧取证）：
   - ❌ **对象自己重发**：排除。抑制后 `Originated BGP Node NLRI` **零次**；抑制前每 5s 一条（正样本证明判据抓得到）。**抑制开关没有漏**。
   - ❌ **会话重建后全量同步**：排除。日志 `Established → Deleted` 之后无任何重建记录。
   - ✅ **中转邻居送来**：成立。拆会话后 RIB 里该 NLRI 仍在、**最优路径切换为经 b3**（`10.99.0.103 … 65103 65104`），且 r1 持续从 b3 等 6 个邻居收 Node NLRI。

   → 记档清单第 43 条（轮 4/5 删 expire 后自然消失）。

## 6. 附带查证：overlay 会话不受 underlay 切换影响

`setup_overlay_peer` 与 conf 都没改 timers，overlay 会话用 FRR 默认 **holdtime 180s**。实测断开过境链路 t1↔t2 共 80 秒：r1↔b3 会话 Up 时长连续（00:14:48 → 00:15:48）、日志零状态变化，只有前缀数随 underlay 重算波动（183→176→181）。

**结论**：底层是秒级收敛 + TCP 重传，180s 的判死门槛完全覆盖，**路径切换不会把 overlay 会话打成断开**。这条支撑了另一个设计判断——将来删掉 expire 后，"掉出 Established"是个足够强的信号（意味着底层持续 3 分钟不通或对端进程死），可以用来兜"孤边"死角（详见 `轮3/交接给轮4.md`）。

## 7. 连带更正

- **种子学习旧路不删了**：`midr_maybe_save_bootstrap_seed()`（收到带 BOOTSTRAP 位的 Node NLRI → 落种子库 + 补进候选池）原判"引导不发 NLRI 后自然断料、由对接轮清理批删除"（`批3-名单机制.md:19`、`批5开工计划.md:237`）——引导照发后这条路重新有料且有用（全网自动学引导候选），**销掉那个清理项**。
- **`midr_nds_link_is_backbone()` 第 ③ 道判据**（查节点表 BOOTSTRAP 位）从恒假变为可命中；但记档清单第 34 条（保底边守卫无正样本）维持原判——PM 依然不对引导起探，上报路仍造不出"对端是引导"的 link_entry。
- 全仓 8 处"引导不发 NLRI / 不进节点表"的注释已跟改；`show midr self` 的 distribute 显示去掉了"引导专职化"那条分支；`bgp_vty.c` 里 distribute 命令对引导的警告块删除（⚠ 清单外文件，进轮 C 交付说明）。
