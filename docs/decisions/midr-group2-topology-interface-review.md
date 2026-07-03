# 评审第二组《邻居关系构建‐链路状态传播接口》提案

- 日期：2026-07-03
- 输入：`Other/邻居关系构建‐链路状态传播接口.md`（第二组，7/3 收到）
- 对照依据：`Other/接口设计文档v1_fixed.md`（组内权威）、`Other/接口实现文档v1_6-9-1720.md`、代码现状（`bgp_midr*` / `bgp_ls*`）、本目录既有决策
- 产物：`第二组接口文档反馈意见v1.md`（仓库根目录，发给第二组的 11 条意见，平级商量口吻；第 1 条为 NLRI 生成移交的现状同步与交接安排）

## 背景与提案实质

第一组（我们，Stage-1 邻居关系构建 = NDS/PM/CL）↔ 第二组（Stage-2 = ④洪泛控制 = 链路状态传播/TED/路径计算，**同一拨人两种叫法**）。提案实质是**对接范式更换 + 职责重划界**：

- 现状（权威文档 E-1 定义）：NDS 自己把指标编成 TLV 写进 BGP-LS 库（`midr_e1_write_to_bgpls` → `bgp_ls_originate_bgp_link`），下游经 `bgp_ls_register()` 回调被动获知。origination 与 TLV 1185/1186/1187/1188 编解码在我们手里，**已实现并实测端到端**。
- 提案：我们改调他们的 `midr_topology_*_upsert/withdraw()`（异步事件 + per-object uint64 version + snapshot 重同步），Link-State 的生成/传播全归他们，§7 明文禁止第一组直接生成 Link NLRI。

## 结论

**事件范式本身接受**（成熟做法，且顺带修我们 1186 接收侧无回退保护、perf_seqno 重启归零的现存缺口）；**origination/TLV 移交同意，但立四条件**；数据结构与单向流的缺口按 11 条对外反馈提出（见反馈意见稿）。

### 移交四条件（底线，谈不拢则收包钩子留我们侧维持现状）

1. **三元指标编得出去**：他们的 link 事件只有 `metric uint32`，编不出 spec 口径的 1114/1117/1186——接口必须带 rtt/loss/bw_score+seqno 原样过去，否则移交完成之日=线上性能数据消失之日。
2. **transport 传播保留且不串号**：1188 是"没会话也能定位节点"的唯一全网通道（bgpd 原生只知已建会话 peer 的地址），node 事件必须带 transport_address；"不串号"是历史教训——`bgp_ls_attr` 比较/哈希曾漏 transport 字段（修复处 `bgp_ls_nlri.c:548-583`）致属性 intern 合并、跨节点串号，同类机制移交后在他们代码里，验收须覆盖多节点 transport 互不混淆。
3. **收方向回调到位**：global_view 里远端 capabilities 的唯一写入点是收包钩子（`midr_nds_on_node_nlri`），UDP 成员表不带能力位且只覆盖群内；钩子没人调→节点表断粮→I-3 缺能力→CL 选代表失效。必须有"他们解析完按节点/链路粒度回调我们"的接口。
4. **回归基线**：以已实测水位验收——(i) 各节点 RIB 互见带 1186 的 Link NLRI（json 看 `midrLinkPerf` 或纯文本属性视图看 `MIDR Perf:`）；(ii) `show midr nodes` 互见 router-id/group/capabilities。同一 containerlab 拓扑复现才算交接完成。

总纲：移交的是"编码上线"的动作，不能丢掉线上承载的信息（1/2）、信息回流的通路（3）、验证信息还在的手段（4）。

### 去抖归属（已决，成文即可）

线上会议口头共识：第二组不希望高频小变化通知，**发前去抖归第一组**。对应我们的实现待办：E-1/upsert 由"每 10s×每邻居无条件重发"改为**边沿触发+低频兜底**（参数待 PM 真实化后定）；第二组保留 version 过滤（乱序丢弃）与 BLOCKED→withdraw 的正确性处理——两侧不重复、不缺位。主文档 §9.1 的降频疑惑随之落定。

### 上报范围主张（待第二组确认）

主张**模型 a**：每节点只 upsert 自己的 node 对象 + 自己的出向 directed link，远端节点由其本机第一组上报、经泛洪互见（OSPF 式"每人只产生自己的 LSA"）。模型 b（替学到的远端节点代报）会撞"远端 cap_flags 从哪来"的鸡生蛋（今天靠收 1187，而收包解析按新分工归第二组）。

### 头号未决：midrd 进程形态

用户确认项目组计划**独立 midrd 进程（像 bgpd 那样的新 daemon，预期新建 midr 文件夹）、bgpd 保持原版不动**。这与提案自身前提（§1 同进程 C 调用；§2 复用 `peer_remote_as()` 等；§5 直读 `bgp->rib`/`peer->remote_id`/挂 hook）只在一种读法下兼容：

| 读法 | 判定 |
|---|---|
| A. midrd=编进 bgpd 的模块 | 提案成立，但与"独立进程"矛盾 |
| B. midrd=bgpd 代码复制/改名的新 daemon | **最可能**；提案成立（进程内访问的是自己的结构）；我们全部代码需整体迁移 |
| C. 瘦进程+跨进程访问原版 bgpd | **技术不通**：FRR 无跨进程读 RIB/peer/挂 hook 的接口，且上游 bgpd 无 BGP-LS（Carmine 补丁在 fork 内） |

立场：开会只问形态；若 B，我们**只承诺配合迁移自己模块 + 提供回归基线**，统筹/构建体系/时间表归项目负责人。

### 函数归属推断（开会逐格确认）

| 函数 | 调用方 | 实现方 | 依据 |
|---|---|---|---|
| `midr_topology_node/link_upsert/withdraw` | 我们 | 他们 | 推模式；§3"事件已被第二组接收" |
| `midr_topology_snapshot_get/release` | 他们 | 我们 | 拉模式；§3.3 明写 |
| `midr_peer_session_request` | 我们 | 他们？ | §2"第一组不直接裸调 FRR"→推断，待确认 |
| 收方向回调（尚不存在） | 他们调 | 我们提供 | 要求新增 |

规律：推（有新数据方发起调用，接收方实现）/ 拉（要数据方发起调用，持有方实现）。

### 建连边界澄清

- 提案的 `midr_peer_session_request` 只是我们 `midr_ctrl_connect` 内几行 FRR 调用（`peer_remote_as`+multihop+update-source+activate）的封装——替换"怎么建"；"要不要建/建给谁"（两道去重过滤、UDP PEER_REQUEST 反向建连）留我们侧。
- **提案未提"对端怎么被配置"**：BGP 建连需两侧配置，单侧调用白搭——这正是 UDP PEER_REQUEST 存在的理由，须向第二组确认其认知与假设。
- 缺会话拆除接口、缺 Established 状态反馈（或明确允许第一组挂 `peer_status_changed`——技术上多注册无碍，纯边界礼仪）、缺 wrapper 幂等语义。
- 双向 PEER_REQUEST 同时建 TCP 的碰撞为实测过的一过性自愈噪声（见 `midr-hierarchical-discovery.md` 已知问题），若封装易手需写进契约备注。

### 抑制规则与数据新鲜度（两道闸模型）

数据到远端过两道闸：我们 upsert（第一道，去抖在此，归我们）→ 他们"判断是否生成 update/withdraw"（第二道，version 过滤/BLOCKED 压制，归他们）。第二道的规则必须成文（参数、可观测性、withdraw 触发条件），否则数据新鲜度成为两组之间的无主地带。时间安排：归属已定；参数→联调前 PM 真实化后；可观测性→联调启动时；withdraw 细则→随 policy 体系。

## 评审中顺带发现（已入主文档 §8 待办）

- CLAUDE.md/记忆中"纯文本 show 不渲染链路 perf、须用 json"记载**过时**：`bgp_ls_attr_display()` 自 2026-06-06（af72ee6）即有 `MIDR Perf:` 输出（`bgp_ls_nlri.c:6369-6375`），6/25 的记载系误判；两份文档已修正。
- **TLV 1188 在 json/纯文本两条渲染路径均无输出**（1185/1186/1187 都有），排查 transport 传播只能靠 `show midr` 命令——低优先展示缺口。
- version/seqno 跨重启单调性、session down vs LINK_DOWN 仲裁——后期冗余处理，均已登记待办。

## 其他已澄清事项（防再问）

- 术语：第一组=Stage-1，第二组=Stage-2=④洪泛控制；`midr_context_get_default()` 单实例假设对现部署（每节点一个 bgpd 默认实例）无影响。
- prefix 零工作量：他们自取 RIB/hook；§5 末段只是"两条信息通道不许混用"的边界声明。
- cap_flags 扩 64 位可接受：位分配表由第一组定义作附录、已用 uint32 位平移低 32 位、未知位透传不清零。
- link_id：区分同一对节点间平行链路的稳定 opaque 编号；v1 单链路现状固定填 0。
- `midr_link_update` 的 `local_ifindex`/链路地址为"建议提供"档位：overlay 链路填 0/transport 地址即可，物理链路未建模不构成硬障碍。
