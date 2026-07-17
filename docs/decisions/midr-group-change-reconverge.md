# 决策:midr group-id 改组重收敛(手动/CL 共用编排 + 对端对称反应)

日期:2026-07-17

## 背景(问题)

已知 bug(2026-06-22 记录):用 `midr group-id <N>` 改本地群号后,**动态会话既不与新群成员建连、
也不断开旧群连接**——会话不随群号重收敛。根因:旧 `midr_nds_set_group_id` 只做两件事(写
`local_group_id` + `midr_propagate_self` 重通告),完全不碰会话、不重扫节点表、不通知 CL。

方案早在 07 上旬成稿,但 07-10 标「⚠ 待重评、对齐后再动」,因为期间机制大改(CL 双段接通、
传播面单点 declare、角色目录自动化)。本次(07-17)完成重评并落地。

## 重评:四条顾虑逐条化解

1. **手动改组 vs CL 决策改组的职责边界**(原最大阻塞点,涉 CL owner)。
   **定论**:手动 `midr group-id` = **运维强制切换**(绕过 CL 直接切,运维意图优先);CL 决策
   改组走 I-7(JOIN 等);**两通道共用同一套底层编排**(`midr_group_reconverge`),职责清晰。
2. **重通告将改走第二组 upsert 管道**。**顾虑解除**:重通告经 `midr_propagate_self` 传播面
   单点(07-09 declare 的 backend 替换边界),编排只调这个单点,迁移时不受牵连。
3. **对端改组没人处理**。**定论**:NDS 在 `on_node_nlri` 检测到远端 entry 群号变化时**就地
   对称反应**(不等 CL);NODE_CHANGE 照发 CL 不误。
4. **rep 目录改组后身份错乱**。**基本自然消解**:REP_LIST 应答的推导部分是应答时从
   global_view 现算(`midr_rep_candidates`,含 self),self entry 群号由 `midr_nds_local_node_update`
   在每次重通告后从配置刷新——只要改组走了重通告,目录自然跟随。**唯手配 `rep_dir` 条目会
   滞留旧群号**,但「排前=人工覆盖」本就是运维兜底,滞留属运维责任,不做代码特判。

## 落地方案

### 共用编排核心 `midr_group_reconverge(bgp, new_gid)`(bgp_midr.c)

三步,次序有讲究:

1. `midr_originate_group_update`(薄封装 → `midr_propagate_self` 单点)改群号 + 重通告。
   **必须早于建连**:PEER_REQUEST 资格闸门按 `local_group_id` 过滤,先建连(群号还是旧的)
   对端回来的反向建连会被自己的闸门挡掉。
2. `midr_ctrl_connect_group(new_gid)` 与新群成员建连(`new_gid==0` 手动离群时跳过)。
3. 遍历 `global_view->nodes`,对「`is_adjacent` 却已 `!should_peer`(不属本群)」的节点
   `midr_nds_detach_node(teardown=true)` 拆旧群(判据用「邻接但已不同群」而非 `==old_gid`,
   顺带清历史残留错群邻接);detach 复用 links 泄漏修复轮的统一清理,不删 node 条目。

两条入口通道:

- **手动通道** `midr_nds_set_group_id`:`old==new` 短路 → 中止在途 join(作废 `join_intent`)
  → `midr_group_reconverge`。vty 层检测目标群 0 成员时提示「本节点将成为该群首个成员」
  (不阻断:群号是标签非注册制实体,强制切换语义允许开新群)。
- **I-7 JOIN 分支** `midr_nds_on_cluster_decision`:改调同一 `midr_group_reconverge`,顺手补上
  旧版「只 `connect_group` 建新群、不拆旧群」的缺口(首次分群 old==0 没暴露)。

### 对端改组对称反应(`on_node_nlri`)

远端 entry 群号实际变化时(`!is_self && !is_new && group_changed`):原同群→离本群且邻接则
detach 拆连;进本群且未邻接则走 `on_node_discovered` 全链建连(其内部自 notify CL,避免双发);
其余变更照 notify(NODE_CHANGE)。

### 新增字段 `join_intent`(bgp_midr.h)

「存在一个尚未落定的加入意图」:配 bootstrap 置起、join 落定(JOIN/CREATE 回稳态)或被手动
换组作废时清。`midr_join_on_rep_list` 入口据此**丢弃「意图作废后才迟到的 REP_LIST_RESP」**——
时间线:配 bootstrap→REP_LIST_REQ 发出(3s×5 重传,响应未到、`join_in_progress` 还是 false)
→运维手动改组(作废意图)→迟到 RESP 到达→若不守卫会把 join 重新拉起、CL 再把运维刚设的群
改掉(静默覆盖)。守卫堵住这条。

### 顺手修一个真 bug:`midr_ctrl_connect_group` 未置 `is_adjacent`

`connect_group` 原来只 `midr_ctrl_connect` + `midr_mark_topology`(stub),**不置
`entry->is_adjacent`**(唯发现路径 `on_node_discovered` 置)。后果:reconverge/JOIN 经
connect_group 建的会话不带 `is_adjacent`,下一次换组时按 `is_adjacent` 判据的拆连找不到它们
→ **会话泄漏**(往返改组后旧目标群会话残留)。已补 `entry->is_adjacent = true`,同时修好
JOIN 路径的潜在同类泄漏。

## 10 节点实测(旧败新过)

**旧败自证**:旧 `midr_nds_set_group_id` 仅两行、只重通告不碰会话,diff 即证不重收敛(未再单独
跑旧二进制活体复现)。

**新过**(g1c 群1↔群2、newnode join):

- 手动改组:g1c 群 1→2,FLOW「建连 3 个新群成员,拆除 2 个旧群邻接」;g1c 与 g1a 动态会话拆、
  与 g2a/b/c Established;**对端对称**:g1a 视图中 g1c 消失、g2a 视图中 g1c 出现(群 2)。直连
  g1b 走 underlay 静态会话正确保留(uptime 未被 reset,MIDR 不拆物理链路 BGP)。
- 往返幂等:2→1 后**无残留 g2* 会话**(泄漏修复验证);同值短路日志「群号未变,无动作」。
- 空群:→群 99(无人通告过),vty 提示 + 拆旧建 0,只剩 underlay。
- 中止在途 join(**确定性 race**):配 bootstrap 后立刻改组,日志序列「sent REP_LIST_REQ →
  作废在途加入意图 → 换组重收敛 0→5 → REP_LIST_RESP with 3 reps → **丢弃迟到的 REP_LIST_RESP**」,
  最终群号=5 未被 CL 覆盖。
- I-7 JOIN 走重收敛:newnode 干净 join,FLOW「换组重收敛:群 5→2(建连 3)」+「JOIN 群 2 完成
  (经重收敛编排建连 3 个成员)」(old=5 也顺带验证 JOIN 拆旧群路径)。
- 回归:`midr shutdown` 后改组→「propagate-self suppressed while shut down」(守卫生效)不崩;
  `show midr join` 正常;`no router bgp` bgpd 存活、无 crashlog。

## 涉及文件

- `bgpd/bgp_midr.c` —— `midr_group_reconverge`(新)/`midr_nds_set_group_id`(重写)/I-7 JOIN
  分支/`on_node_nlri` 对称反应/`midr_join_on_rep_list` 守卫/`midr_join_set_bootstrap` 置 intent
- `bgpd/bgp_midr.h` —— `join_intent` 字段
- `bgpd/bgp_midr_vty.c` —— `midr group-id` 空群提示
- `bgpd/bgp_midr_ctrl.c` —— `midr_ctrl_connect_group` 补 `is_adjacent`(泄漏修复)

## 未落地(留给后续)

- **I-7 LEAVE 分支**仍 stub:离群后节点处于什么状态(group 置 0?自动重进 join?)接口文档未写透,
  留给 CL owner 对齐(接口层「换组」= LEAVE + JOIN 两步组合,无原子换组决策类型)。
- CREATE 分支的 detach 待办仍归 §8(本次只补了 `join_intent` 清理以维护不变量)。
