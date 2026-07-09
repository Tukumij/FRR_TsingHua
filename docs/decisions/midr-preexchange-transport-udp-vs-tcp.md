# 决策：预置信息交换的传输选型 —— UDP+BGP-LS vs TCP（L3ND 式）

日期：2026-07-06（挂起）→ 2026-07-09（定向）→ 2026-07-10（实施）
状态：**✅ 已实施（2026-07-10）：方案 C** —— 列表类请求-响应（REP_LIST / MEMBER_LIST）迁 **TCP 短连接**；PEER_REQUEST 与 PM 探测**留 UDP**。定向依据见文末「2026-07-09 定向」节，实施落地要点见文末「2026-07-10 实施」节。

> 本文件原名 `PENDING-midr-preexchange-transport-udp-vs-tcp.md`，按约定定向后去掉前缀改现名。2026-07-06 挂起时的分析原文保留如下，作为决策依据留档。

## 背景

「BGP 建连前的前置信息交换」现由两条通道承担：

- **UDP 控制通道（:5859）**：REP_LIST / MEMBER_LIST / PEER_REQUEST，点对点单播，加入引导的信令（分层发现，见 `midr-hierarchical-discovery.md`）；
- **BGP-LS Node/Link NLRI 传播**：group-id(1185) / capability(1187) / transport(1188) / perf(1186)，泛洪式全局传播。

考虑把「预置交换」整体迁到一条 **TCP（L3ND 式）** 通道的动机：

1. **与第二组的耦合**：origination/TLV 传播即将移交第二组（见 `midr-group2-topology-interface-review.md`）。若邻居建立的关键路径压在 BGP-LS 传播上，第二组一改传播机制，我方建连即受牵连（用户原话「费一半」）。
2. **端到端 vs 全局**：拿泛洪机制做一次成对握手是「杀鸡用牛刀」；专属点对点通道对端到端交换更干净。
3. **对标 L3ND**：LSVR L3ND draft 用一条独立 TLS/TCP 会话做发现 / 能力 / 地址交换，再 bootstrap BGP。

## 关键事实（含 2026-07-06 逐函数审计结论）

- **审计结论：加入时序的「决策 + 建连」路径已 BGP-LS 独立**——
  - REP/MEMBER 列表、探测、CL 选群 / 判入群全走 UDP + PM；
  - `midr_nds_learn_member` 自建 node entry，transport/group/asn 取自 UDP 报文（`bgp_midr.c:389-400`），不依赖 Node NLRI；
  - UDP 路径显式置 `is_adjacent=true`（`bgp_midr.c:400`），而 BGP-LS 收包路径 `midr_nds_on_node_nlri` **从不置 is_adjacent**（`bgp_midr.c:269-337`）；CL 只评估 is_adjacent 子集 → BGP-LS 灌进表的节点**进不了加入决策**；
  - BGP-LS 在加入时序只出现在**输出侧**：入群后 re-originate group-id（`midr_originate_group_update`）+ 建成的会话本身是多跳 eBGP/BGP-LS；二者都在 JOIN 决策**之后**，不 gate 建连。
  - **推论**：第二组改传播机制**打不断**加入决策；唯一耦合点是「入群后 re-originate group-id」这个对外通告——而那本就是要移交第二组的接口。故「解耦」的紧迫性**低于**最初担忧。
- **解耦 ≠ 换 TCP**：解耦来自「用专属点对点通道」，而 UDP 控制通道已具备；UDP/TCP 是正交的传输选择。
- **报文尺寸事实**（member-list = 4B 头 + N×16B/成员，当前 item 无能力字段）：
  - 单帧 MTU（以太网 UDP 载荷 1472B）：**≤91 成员不分片**；
  - 硬上限（UDP 载荷 65507B）：**~4094 成员**；
  - 现 `MIDR_CTRL_LIST_MAX=80`（1284B，为 MTU-fit 而选），超 80 **静默截断**（`bgp_midr_ctrl.c:327`，收端 `:405-406` 再 clamp）；
  - 群规模若到 ~100（听闻上限约 100）→ ~1604B → **越过 MTU、IP 分片成 2 片**（内核重组、应用无感、有重传兜底，但网络层变脆：丢任一片→整条丢→重传整包）；
  - 若把 capability 塞进 member-list（为彻底 BGP-LS 独立），item 20B，不分片极限降到 ~73 成员，更早触发分片。**注意：加能力只会更早「触发 IP 分片」，远够不着「超 UDP 硬上限」——两条红线不是一回事。**

## 候选方案

### 方案 A —— 留在 UDP，接受 IP 分片
`MIDR_CTRL_LIST_MAX` 上调到 110~128，容忍 ~100 成员群的 member-list 分成 2 个 IP 片。
- 优点：改常量一行（缓冲为编译期数组自动扩容）；内核重组、应用零改动；有重传兜底；低频 bootstrap 消息可容忍分片。
- 缺点：分片 UDP 脆（丢任一片→整条丢；中间盒 / 防火墙可能丢分片；PMTU 黑洞）；隐性截断需补告警；不解决与第二组的耦合（但审计表明该耦合本就轻）。

### 方案 B —— 留在 UDP，应用层分页
list 头加「第 X/Y 页」，多个 sub-MTU 报文自行重组。
- 缺点：等于手搓 TCP 分段，代码 + 状态更多；性价比低，基本被排除。

### 方案 C —— 迁 TCP（L3ND 式），可选 TLS
控制通道从 UDP 换成 TCP：listen/accept + 长度前缀分帧（建议用 `lib/stream.h`）+ 连接表 + 非阻塞 connect（可抄 `bgp_network.c`）。**局限在 `bgp_midr_ctrl.c` 一个文件，不动 `midr_ctrl_connect` / `peer_remote_as` 那套 BGP 建连**（图里 L3ND 的 TCP 与 BGP/179 是两条独立连接）。
- 优点：流式无 MTU/datagram 限，天然分段，~100 成员 + 搭能力都干净；可叠 TLS 补 UDP 无鉴权短板；对标 L3ND，与第二组划清「建立不读传播」。
- 缺点：中等工作量（连接管理 + 分帧是 UDP→TCP 的经典跳变）；TLS 另算一层（bgpd 无现成 helper，不做则安全短板仍在，**强烈建议先只做 TCP、不做 TLS**）。

## 待定输入（拍板前必须落定）—— 已于 2026-07-09 落定，见文末

1. **目标群真实规模上限**：100 封顶，还是会继续涨？→ **已落定：网络规模成百上千节点（导师口径），列表消息必撞尺寸墙**
2. **能力 / 更多字段是否一定要进这条 UDP 消息**（即是否要把加入决策做到完全 BGP-LS 独立）？→ **尺寸角度随 TCP 消解**（详见文末）

判据：仅「群到 ~100、消息低频、能容忍分片」→ **方案 A**（最省）；「能力上 UDP + 追求健壮 + 本就想解耦 / 上 TLS」→ **方案 C**（顺理成章）；B 基本排除。「设 LIST_MAX 多大」与「要不要 TCP」是同一决策的两个刻度。

## 落点

本决策**暂无代码改动**（挂起）。关联记录：
- `MIDR说明与对接v1.md` §9 疑惑点：已挂指针 + `MIDR_CTRL_LIST_MAX=80` 规模触发点；「上调 LIST_MAX + 补截断告警」本轮**不修**，等本决策定向后一并处理。
- 相关决策：`midr-hierarchical-discovery.md`（UDP 分层发现）、`midr-group2-topology-interface-review.md`（第二组接口移交 / 解耦动机）。
- **2026-07-09 影响面扩大**：UDP :5859 将升格为 MIDR **定向消息总线**（属性通告走第二组泛洪、定向指令/请求全走本通道，见 `midr-propagation-plane-and-gossip.md`）——本决策的传输选型不再只影响加入引导，而是整条定向控制通道的载体选型。

---

## 2026-07-09 定向：选方案 C（列表交换迁 TCP 短连接）

### 输入① 落定：网络规模成百上千节点（导师口径，部署到真实系统）

规模落定后，两类列表消息**都**撞尺寸墙，不再是"群到不到 100"的单一问题：

| 消息 | 条目 | 撞墙点 |
|---|---|---|
| MEMBER_LIST（16B/成员） | 群规模 | **>91 成员分片**；~100 成员 1604B → 2 片 |
| REP_LIST（12B/群） | **全网群数**（随网络规模涨） | **~122 群撞 1472B 单帧极限**；200 群 2.4KB → 分片。1000 节点 / 平均 50 人一群 = 20 群尚安全，但小群化或规模再涨即越线 |

叠加 UDP 现状的可靠性弱点——**5 次重传（3s 间隔）即放弃**、超 `MIDR_CTRL_LIST_MAX=80` **静默截断**、分片后丢任一片整条丢——在"真实系统部署"前提下不可接受。TCP 流式无 datagram 尺寸概念，且语义为"**送达，或明确告知失败**"（应用层仍需保留"连接失败 → 稍后重试 join"的处理，TCP 不等于必然送达）。

### 输入② 消解：能力字段是否进列表不再受尺寸约束

原顾虑是"能力进 member-list 会把不分片极限从 91 压到 73"。迁 TCP 后条目加多少字段都无尺寸压力，问题降维成纯功能问题——"CL 入群决策是否需要成员能力"——归 CL 真实化时定，不再阻塞本决策。

### 通道范围划分（定案）

| 消息 | 传输 | 理由 |
|---|---|---|
| REP_LIST_REQ/RESP、MEMBER_LIST_REQ/RESP | **TCP 短连接** | 请求-响应、载荷随规模增长、必须可靠 |
| PEER_REQUEST | **留 UDP**（现状重传机制不变） | 一次性 nudge、载荷 20B 固定、以反向会话 Established 为隐式 ack |
| PM 探测 | **必须 UDP** | TCP 重传/拥塞控制会掩盖丢包、扭曲时延，物理上不能换 |

### 连接生命周期：短连接，用完即断

1. **语义匹配**：join bootstrap 是一次性请求-响应，列表到手连接使命即止，非持续订阅；
2. **引导节点压力**：它是全网新节点第一站，长连接=成百上千条空闲 fd 挂在它身上（内存/fd 上限/keepalive 开销）；短连接下稳态连接数为零，只养"正在加入中"的少数；
3. **重连便宜**：断开≠忘记，再问一次仅 1 个 RTT 握手（DNS/DHCP 模式）。L3ND 的持久会话是"邻居↔邻居"（对等、持续有话说）形状，不适用"全网→中心目录"。

### 实现要点（改造时参照）

- 局限在 `bgp_midr_ctrl.c` 一个文件：listen/accept + 长度前缀分帧（建议 `lib/stream.h`）+ 非阻塞 connect（可参 `bgp_network.c`）；不动 `midr_ctrl_connect` / `peer_remote_as` 那套 BGP 建连；
- `MIDR_CTRL_LIST_MAX` 静默截断问题随迁移自然消失（TCP 无需上限；迁移前若临时调大，须补截断告警）；
- **TLS 本轮仍不做**（bgpd 无现成 helper，鉴权短板另行处理），但 TCP 为将来叠 TLS 留了路。

### 关联背景（同日讨论 A/B/C，全文见 `midr-propagation-plane-and-gossip.md` 规模化补充节）

本定向源自"成百上千节点 + 真实部署"前提下的三提案讨论：A（引导节点集中泛洪心跳）被否、B（加定时邻居发现）判不必（投递可靠性 BGP 已保证，活性走 §9 链条）、C（join 换 TCP）即本定向。

---

## 2026-07-10 实施

按定向落地，10 节点 midr-join 拓扑实测全过（join 全流程与 UDP 版逐行一致、203 条 rep 目录 2440B 完整传输、黑洞重试放弃无 crash 无 fd 泄漏、`no router bgp` 清理不崩）。落地要点：

- **文件组织**：新增 `bgpd/bgp_midr_ctrl_tcp.c`（传输层：连接生命周期/监听/非阻塞 connect/4B 长度前缀分帧/5s 连接超时/错误汇聚，conn 对象文件私有），`bgp_midr_ctrl.c` 保留全部协议语义，两层经 `bgp_midr_ctrl.h` 6 函数接口解耦。本文「实现要点」原写"局限在 bgp_midr_ctrl.c 一个文件"，其意图是"不外溢到 BGP 建连/其他模块"——拆紧邻 `_tcp.c` 属控制层内部组织，不违此意图（评审建议：过千行 + 两个关注点混杂不如拆）。
- **帧格式**：`[4B 长度前缀(网络序,只计 payload)][payload=原 UDP 报文字节原样]`——解析代码零改动复用，抓包对照直观。端口 5859 TCP/UDP 同号并存。
- **客户端绑源 transport**（端口 0）：TCP 响应沿连接原路回，对端回包目标=源地址；不绑则多跳场景无回程路由（与 BGP 会话 update-source 同理）。
- **重试**：复用 ctrl_pending + 3s retx 定时器，"重发"动作对列表类换成"发起 TCP 短连接"；在途连接跳过不烧重试数；放弃总时长分两档——黑洞/宕机 ~30s（走 5s 连接超时）、主动拒绝/闸门关闭 ~15s（立即失败等 3s 重试）。
- **`MIDR_CTRL_LIST_MAX` 已删**：发送侧截断与接收侧 clamp 均除；唯一边界 u16 count（>65535 告警截断，非静默）。UDP recv 收窄至仅 PEER_REQUEST。
- **踩坑记录（FRR wart）**：`stream_put()` 先跑 `CHECK_SIZE` 把写入截到当前缓冲余量、再判断扩容——对 expandable stream 也不会真正增长（lib/stream.c 自注 "strange semantics"）。首版实测 203 条目录被静默截成 16 条（初始缓冲量）且 count 字段与实长不符被收端拒收。修复：列表组装用 `stream_new()` 按精确条数预分配；服务端封帧前显式 `stream_resize_inplace`。后来者在 FRR 中对 expandable stream 整块写入务必绕开 raw `stream_put`。
