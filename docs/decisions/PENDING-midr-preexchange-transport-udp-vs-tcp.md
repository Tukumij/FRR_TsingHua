# 决策（挂起·未决）：预置信息交换的传输选型 —— UDP+BGP-LS vs TCP（L3ND 式）

日期：2026-07-06
状态：**⏸ 挂起 / 未决**（等文末「待定输入」两点落定后再拍板）

> 文件名前缀 `PENDING-` 标识本决策尚未定向；定了之后重命名去掉前缀（或改 `RESOLVED-`）。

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

## 待定输入（拍板前必须落定）

1. **目标群真实规模上限**：100 封顶，还是会继续涨？
2. **能力 / 更多字段是否一定要进这条 UDP 消息**（即是否要把加入决策做到完全 BGP-LS 独立）？

判据：仅「群到 ~100、消息低频、能容忍分片」→ **方案 A**（最省）；「能力上 UDP + 追求健壮 + 本就想解耦 / 上 TLS」→ **方案 C**（顺理成章）；B 基本排除。「设 LIST_MAX 多大」与「要不要 TCP」是同一决策的两个刻度。

## 落点

本决策**暂无代码改动**（挂起）。关联记录：
- `MIDR说明与对接v1.md` §9 疑惑点：已挂指针 + `MIDR_CTRL_LIST_MAX=80` 规模触发点；「上调 LIST_MAX + 补截断告警」本轮**不修**，等本决策定向后一并处理。
- 相关决策：`midr-hierarchical-discovery.md`（UDP 分层发现）、`midr-group2-topology-interface-review.md`（第二组接口移交 / 解耦动机）。
- **2026-07-09 影响面扩大**：UDP :5859 将升格为 MIDR **定向消息总线**（属性通告走第二组泛洪、定向指令/请求全走本通道，见 `midr-propagation-plane-and-gossip.md`）——本决策的传输选型不再只影响加入引导，而是整条定向控制通道的载体选型。
