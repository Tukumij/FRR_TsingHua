# 发现链改造：探测 A 半删、回配接棒、补边兜底

> ✅ 已实施（2026-08-21，分支 `baseline-backbone`）。15 节点骨干台子实测全绿。
> 过程档：`docs/对接第二组/轮3/plan-发现链专题执行.md`（主 plan）、`plan-同群补边.md`（回归修法）、
> `plan-补边验证复盘与死锁议题.md`（实验复盘）、`发现链专题-执行档.md`（实验证据）。

## 1. 结论

**"删探测 A"的最终形态 = 只删掉"无差别起探"那一半，"同群就建连"那一半保留。**

`midr_nds_on_node_discovered()` 沿用原名，函数体换成三行：已邻接或不过 `midr_discovery_should_peer()` 就返回，否则 `midr_ctrl_connect(SAME_GROUP, true)`。探测改由 connect 的 SAME_GROUP 分支只对同群节点起，跨群不再白探一遍再停。

配套六件：

| # | 内容 |
|---|---|
| 1 | **回配接棒**：`midr_ctrl_connect` 加 `reason == SAME_GROUP` 分支，做"查建节点表条目 + 置 `is_adjacent` + I-1 起探 + mark_topology"；回配与 `connect_group` 两路共用（后者原先手写这三件） |
| 2 | **刹车参数**：`midr_ctrl_connect` 加第 4 参 `send_nudge`，nudge 由函数尾提到两道去重之前。回配传 false（我是被请求方，再发就是回声），发起类三处传 true |
| 3 | **notify 上提**：不进 connect，由调用方按"一批边建完"的粒度发（rx 回配一次、`reconverge` 循环收尾 `connected > 0` 一次） |
| 4 | **台账覆盖新规则**：MANUAL 覆盖一切且不被覆盖，其余一律不改写既有账 |
| 5 | **拆边完整清理**：`midr_nds_cleanup_by_transport()`（按 transport 反查 → `detach_node`：停探 + 撤链路上报 + 清 link_entry + 清 `is_adjacent`，不拆会话），死心与 `detach_transport` 两处共用 |
| 6 | **补边兜底扫描**：`periodic_sync` 加 `midr_nds_reconnect_missing_peers()`，判据 = 同群 ∧ 非 self ∧ 未排除 ∧ **transport 上没有带 `PEER_FLAG_MIDR_OVERLAY` 标记的 Established 会话** |

另有一处 plan 外加固：`midr_ctrl_connect` 入口加**自连闸**（rid 撞本机 router-id 或目标撞本机 transport 即拒）。

## 2. 判据

**为什么"同群建连"必须保留**（删干净会出的事，两条都是实测）：

1. **join 窗口重叠 → 永久缺边**。`connect_group` 只连落定那一刻表里已有的成员；两台成员的 join 窗口（约 2 分钟）一重叠就互相错过，落定后再没有任何机制补。骨干台子全停冷启动实测：m1a 与 m1b 双向零会话，而旧码同条件有边——两边 join 结果一模一样（都只 `建连 1 个成员`），差别全在落定之后。
2. **CL 会因此散群**。老成员对新成员没有 link_entry，`periodic_sync` 的留群判定数不到好链路 → LEAVE。

**为什么"无差别起探"该删**：跨群节点探完就停、纯属白探；且它会把刚退网的节点当新朋友捞回来（退网批实录：残存 NLRI 一到，探测+建连+nudge 全套上马）。

**为什么兜底扫描的判据用"transport 上的 OVERLAY 会话"而不是别的**：

- 不用 `is_adjacent`——死锁时它在两侧停在不同的旧值（一侧 false、一侧 true），谁都不动。
- 不用 `midr_node_established_peer()`——它按 **router-id** 遍历，分不清运维静态会话与 overlay。直连场景运维配了静态邻居时会误判成"已有会话"而不建 overlay，**LS 通道永远起不来**（这正是本批删掉的 S5 第二道去重踩过的坑）。
- 用 transport 做键（overlay 会话的键就是它，静态会话的键是链路地址，天然不撞）+ `midr_nds_peer_is_overlay()` 认人（兜住"运维误把静态邻居配到 transport 上"）。

## 3. 被否的方案

| 方案 | 为什么否 |
|---|---|
| **稳定期过滤**（给节点表条目加 `first_seen`，只补"条目已存在 ≥20s"的） | 用户否。它的两个前提（keepalive 周期刷新、expire 周期删幽灵）在轮 4/5 对删后都消失，属伴生物；而且它自己制造了一个洞——首份报文即带终态群号时条目太新、判据不过，事件驱动下再无重跑机会。**幽灵问题实测危害为零**（见下），不值得为它加机制 |
| **只做 periodic_sync 对账、不做收包侧建连** | 触发时机不比收包侧可靠：落定 → `reconverge` → `originate_group_update` → `report_node` → upsert → NLRI → 对端回调，真事件照发，删 keepalive 也不影响。两者数据源本就同一个 |
| **死心不清位**（保住 `is_adjacent`） | 会退回"CL 把死边当好边数"。实测 `PERIODIC_SYNC → 群 1 仅 3/4 条好链路 … LEAVE` 就是这类后果 |
| **"最近撤销过谁"的抑制表** | 记档不做（`docs/记档不做清单.md` 第 41 条），触发条件 = 实测假状态持续超 1 分钟 |

**幽灵（判据 9）为什么可以不管**：退网节点的残存 NLRI 确实会触发一次建边，但真边建不成——三环核码 + 实测：z1 侧退网守卫丢弃全部 PEER_REQUEST（实测 36 次、零回配）、z1 无对应 neighbor 配置故会话永停 Active、PM 来源校验丢探测包。实害只有发起侧 ≤15s 的单侧假状态，由死心清位 + expire 自愈，终态双侧干净。轮 4/5 后上报线改成"每节点只报自己"+ version/墓碑，连这点噪声也结构性消失。

## 4. 实测（15 节点骨干台子，全停冷启动 + 合理顺序 t→b→r→m→z）

| 判据 | 结果 |
|---|---|
| 群内完全互联 | ✅ 群 1 五台每台都连着其余四台（修复前 m1a↔m1b 永久缺失） |
| 死锁自愈 | ✅ 两边对挡 179+5859 造出死锁 → 网络恢复后 **6 秒**双向 Established，日志坐实是兜底干的（修复前 60s 不自愈、只能手动改群号救） |
| 补边认机制 | ✅ `同群未邻接，建边` → `台账：登记…SAME_GROUP` → `PM I-1: start probing` → `peering initiated` |
| 完整清理链 | ✅ `放弃` → `拆除半边会话` → `边注销…停探并不再计入 CL 统计` |
| 兜底不误触发 | ✅ 稳态 r1/z1/z2 各 0 次；m1a 3 次、m1b 2 次全在实验期 |
| 退网零实害 | ✅ z1 侧 36 次守卫丢弃、零回配；r1 侧 `无 Established 会话，link 上报跳过`；终态双侧干净 |
| 引导不被波及 | ✅ b1 的边 = 4 条 MANUAL + 2 条 PEER_REQ_REPLY，零 SAME_GROUP（`should_peer` 要求群号非 0 且等于本机群号，引导恒 0） |
| 真分离 | ✅ 静态会话走链路地址、不在 LS 段；overlay 走 transport、载 LS |

**兜底的意外收获**：冷启动时 m1a 落定只 `建连 1 个成员`，24s 后兜底自动补上 z2 —— join 窗口错过的边也被它兜住了。

## 5. 实验方法学（踩过才知道，下次直接用）

- **换代码做对照必须"全停 → 确认零存活 → 清日志 → 按顺序冷启动"**。滚动 restart 会被上一轮残留污染：先重启的节点从还没重启的老状态节点学到过期身份（实测 b1–b5 重启时从未重启的 z2 学到"群 1 代表"，再喂给后面的 m1a/m1b，整轮作废）。
- **启动顺序 = underlay(t) → 引导(b) → 代表(r) → 成员(m) → 新节点(z)**。按字母序 `sort` 会把 **m**ember 排在 **r**ep 前面，成员问引导要目录时群里还没有代表 → 走 CREATE + 自任代表，整个视图畸形。⚠ 该现象**与本批改动无关**（旧码同条件同样自任，对照实测确认）。
- **要验证某条清理路径，得先把其它路径全堵死**。`is_adjacent` 有多条清理路径（withdraw 的 detach、对端改组的 detach、死心清位），判据 6 前三次构造失败全是被别的路径抢先清了。
- **造"建连失败"必须两个方向都挡，且要挡 179 不只挡 5859**：只挡 5859 时 BGP 会话照样建成，pending 被"反向会话 Established"信号摘队、走不到死心；只挡入站时对端会主动连过来（双向补边）。
- **日志是 append 的**，实验前必清，否则历史记录会造成假阳性。
