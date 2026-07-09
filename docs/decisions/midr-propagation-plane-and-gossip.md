# 决策：传播面抽象层 + gossip 降为 C 计划 backend

日期：2026-07-09
取代：`midr-periodic-discovery.md`（已改名 `SUPERSEDED-midr-periodic-discovery.md`）——p-1/p-2 使其两条前提（"群外可见性收窄可接受"、"origination 在我们手里"）全部失效；其"不上 Gossip"结论松动为本决策的"C 计划 backend"。

## 背景

组会 + 与第二组对接后确立两条原则：

- **p-1**：任意节点应知道全网其他节点（全网互知）。
- **p-2**：Node/Link NLRI 由第二组管理，第一组不能直接调 origination。

用户设计规则与思考：

- **d-1**：任意节点可被设为引导节点或群代表。
- **d-2**：多处要用"gossip"式全网泛洪——①入群通告 ②节点定时邻居发现 ③代表选出通告 ④代表更新 ⑤群相关操作。
- **t-1**：既然 origination 被拿走、又多处需要泛洪，要不要干脆自建 gossip？

评估依据：第二组最新接口文档（`原文档.md`，2026-07 版）§4 topology event、§6 远端只读视图、§8 传播范围、§9 失联老化、§13 去抖、附录 A cap_flags。

## 关键事实

### 1. §8 已把 p-1 的交付定死（"群内细节 + 全局骨架"）

| 对象 | 传播范围 |
|---|---|
| **Group Membership TLV**（group/cap/**transport** 摘要） | **全局通告** |
| Link NLRI | 群内链路仅群内；群间链路全局 |
| Prefix NLRI | 群内 |
| Group Prefix NLRI | 全局 |

"每个节点最终应能收到全网 Group Membership 摘要"——**p-1 在摘要粒度由第二组泛洪交付**，而摘要粒度（节点身份/群/能力/transport）恰是 NDS/CL/rep 目录所需的全部。§6 另有读回接口：`midr_remote_view_snapshot_get`（查询式）+ 可选增量 callbacks。

### 2. d-2 逐条"拆形状"——按消息本质分两类，形状决定通道

- **形状 A 属性通告**："我自己的状态变了，全网请更新对我的认知"（内容=节点对象字段、受众=全网、单向宣告）→ 恰是 `midr_topology_node_upsert()` 的输入，第二组编成 Group Membership TLV 全局泛洪承载。
- **形状 B 定向指令/请求**："你（特定节点/群）给我做某事"（受众定向、请求-响应语义、不是节点状态）→ 全网不关心，走 UDP :5859 定向通道。

| d-2 用例 | 形状 | 承载 |
|---|---|---|
| ① 入群通告 | A（group_id 变更，TLV 1185） | node_upsert |
| ② 定时刷新 | **形状消失**——"周期刷新"是模式不是消息，被 §9 事件驱动活性整个替代（见下） | — |
| ③ 代表选出 | A（cap 的 GROUP_REP 位置位，TLV 1187） | node_upsert |
| ④ 代表更新 | A（旧代表清位 + 新代表置位） | node_upsert |
| ⑤ 群操作 | 属性部分=A → upsert；指令部分（消息集未想清）=B → UDP 通道（占位） | 分流 |

**五个用例无一剩给 gossip**：gossip 的唯一卖点是"没有传播设施时做全网扩散"——形状 A 的设施已有（第二组全局泛洪，§8 契约保底），形状 B 根本不需要全网扩散。

### 3. keepalive 心跳在新接口下不可靠（d-2 ② 的真实命运）

现状"心跳证活"三步：发端每 5s 重发自己 Node NLRI（机关：TLV 1187 seqno 每次填 `monotime()`，内容"每次都变"才骗过 `bgp_ls_update` 的属性判等短路）；收端每收到一次刷 `last_seen`；每 5s 扫表、超 15s 判死删除。

迁移后心跳到远端要过**两道"有变化才通过"的闸**：
- 闸①：第二组收到 upsert 后自行"判断是否生成 Link-State update"（两道闸模型第二道，内容没变大概率不重发）；
- 闸②：远端第一组靠 §6.2 回调获知，回调按"远端摘要**变化**"触发。

即使每 5s 递增 version 硬发也不保证穿透。且 §9 本有正牌活性模型：session down → stale → aging 超时 → `remote_node_withdraw` 回调。
**澄清**：§13 去抖只约束 **measurement**（PM 的 RTT/loss/bw），并不禁 node 对象周期重发——"被去抖禁掉"的说法不准确，准确说法是"不可靠 + 有正牌替代"。
**迁移风险**：若 15s expire 原样保留而心跳消失 → 迁移后 15 秒**全表互相误杀**。正确姿势：删表触发源从自己的定时器换成第二组 withdraw 回调，expire 废弃或只留超长兜底。

### 4. 第二组接口可用性未确认（决策形状的转折点）

upsert / remote view 能否由第一组主动调用、何时可用，**对方尚未答复**。不能把宝押死在单一 backend 上。

### 5. 传播面的"整合成一个函数"大半已存在

- 发侧唯一出口：`midr_propagate_self()`（所有自通告：keepalive/改群/改能力/LEAVE）
- 收侧唯一入口：`midr_nds_on_node_nlri()`（Node NLRI 唯一解析回调）
- 链路侧唯一出口：`midr_e1_write_to_bgpls()`（E-1）

把这三点 declare 成正式"传播面边界"后，边界内 backend 整体可换：(a) 现状自有 BGP-LS origination；(b) 第二组 upsert+remote view；(c) 自建 gossip。

### 6. 角色功能现状（2026-07-09 查代码确认）

能力位是位掩码宏（`bgp_ls_nlri.h:374-377`）：`SRV6=1<<0, ROUTING=1<<1, BOOTSTRAP=1<<2, GROUP_REP=1<<3`，填进 `local_capabilities`（随 TLV 1187 泛洪、I-1 传 PM、CL 可见）；设置入口 `midr role bootstrap|group-rep`（`bgp_midr_vty.c:130-214`）。SRV6/ROUTING/BOOTSTRAP 对应权威文档 I-1"能力位图"；**GROUP_REP 是分层发现实现时后加的**，按"旧 AI 代码非权威"原则需与组内核对（恰好附录 A 要求第一组维护位分配表，借登记之机确认）。

| 角色 | 身份标识 | 功能落地 | 谁赋予 |
|---|---|---|---|
| 引导节点 | BOOTSTRAP 位 | **零**——无任何逻辑检查它；答 REP_LIST_REQ 只看 rep_dir 是否有货 | 手动 CLI |
| 群代表 | GROUP_REP 位 | **仅 1 处**：答 MEMBER_LIST_REQ 校验（`bgp_midr_ctrl.c:518`） | 手动 CLI |

代表选举归 CL（组内已定，队友算法待代码同步）；genesis（首群/首代表如何产生）并入代表议题与 CREATE TODO 一起定。

### 7. rep 目录可自动化

全局 Group Membership 摘要里 GROUP_REP 位 + group + transport 全有 → rep_dir 可从节点表自动推导；`midr rep group` 手配（`bgp_midr_vty.c:224`）降为人工覆盖/应急兜底。d-1 随之成立：人人有全网视图，人人能答 REP_LIST_REQ。拿掉手配在稳态安全（换届时目录短暂陈旧，比手配的永久陈旧强）；genesis 缺口见上条。

## 候选方案

### 方案 A —— 立即自建 epidemic gossip（未采用）

与第二组全局泛洪**平行的第二个全网传播面**：同一份节点数据两条路径的一致性对账（谁新？seqno 谁权威？）、双倍传播流量、组织上架空刚谈好的移交。且 MIDR 有结构（BGP 会话图），确定性泛洪本就优于概率扩散——真建也不该建 epidemic gossip，而建出来就是"第二条 BGP-LS"。

### 方案 B —— 传播面抽象层 + 分工 + gossip 留作 C 计划 backend【✅ 已选定】

- 属性类（d-2 ①③④⑤属性部分 + p-1 可见性）→ 第二组泛洪（§8 契约 + §6 读回）；
- 定向类（⑤指令部分、PEER_REQUEST、成员表）→ 既有 UDP :5859 通道，升格为正式定向消息总线（载体选型并入 `PENDING-midr-preexchange-transport-udp-vs-tcp.md`）；
- **传播面边界 declare**：`midr_propagate_self` / `midr_nds_on_node_nlri` / `midr_e1_write_to_bgpls` 三点为 backend 替换边界；
- **gossip = C 计划 backend**：保留设计位、不现在实现——若第二组不让主动调用，整体换 backend 的代价被抽象层压到最小。

### 方案 C —— 完全依赖第二组、不留后路（未采用）

接口可用性未获答复（关键事实 4），押死单一 backend 风险不可控。

## 选择理由

形状拆解证明泛洪需求已有承载、定向需求不需要泛洪，gossip 无剩余生态位（对 A）；但第二组接口可用性未确认，抽象层让"走谁的传播面"成为可替换的实现细节而非架构承诺（对 C）。B 同时拿到解耦（模块边界=团队边界）与最小迁移代价。

## 落点（后续工作登记，本轮均不实现）

已登记进 `MIDR说明与对接v1.md` §8 待办：传播面边界 declare + 旁路盘点；活性语义重构（expire 误杀风险，迁移前置）；rep 目录自动化；角色功能梳理（选举归 CL + genesis 并入 + BOOTSTRAP 位挂真功能或废弃 + cap 位分配表登记附录 A）。UDP 通道升格并入 PENDING-transport 决策。⑤指令类消息集想清后再定。

### 对第二组待确认清单（下次对接直接拿去问）

1. upsert / remote view 接口第一组能否主动调用？何时可用？
2. node 对象**无变化**的周期重发（version 递增）会被你们的第二道闸吸收吗？
3. 远端条目活性是否以你们的 stale/aging + withdraw 回调为准？aging 参数是多少？
4. cap_flags 位分配表登记流程（附录 A）：现值 `SRV6=bit0 / ROUTING=bit1 / BOOTSTRAP=bit2 / GROUP_REP=bit3` 请核对确认。
