# 决策：MIDR 会话只承载 BGP-LS（overlay/underlay 分层模型 + 撤 IPv4 单播）

日期：2026-07-21。⑥ 已实施；⑦（删除守卫三件套）方案已定、推下一轮（见 §6）。

## 1. 事故：换组实验暴露转发面环路

07-21 十节点换组实验（g1c 群 1→2）中发现 g2c 探测 100% 丢包（`loss=1.0000`），
排查出一个**递归下一跳环路**：

```
g1b 到 10.99.0.23 的下一跳 → 10.1.2.2（g1c）
g1c 到 10.99.0.23 的下一跳 → 10.1.2.1（g1b）      ← 互指成环
```

**BGP 层证据**（g1c 的 `show ip bgp 10.99.0.23/32`，换组后三条路径）：

| AS path | 来源 | 状态 |
|---|---|---|
| `65022 65023` | 多跳会话从 g2b 直接学的"捷径" | **best（环的元凶）** |
| `65023` | 从 g2c 直接学 | inaccessible/invalid |
| `65021 65022 65023` | 从 g2a 学 | 备选 |

g1b 侧：g1c 通告来的 `65013 65022 65023`（3 跳）压过原来经 g1a 的
`65011 65021 65022 65023`（4 跳），g1b 改指 g1c——而 g1c 的物理出口只有 g1b。

**根因链**：

1. FRR 建 peer 时按 `bgp->default_af` **自动附送 IPv4 单播**（`bgpd.c` 的
   `peer_create`，注释原文 "IPv4 Unicast is the only address family enabled by
   default without explicit configuration"）。这发生在 `peer_remote_as()` 内部，
   我们的建连代码从没要过它、也无从阻止；
2. MIDR 多跳会话把实际 5 跳的路径伪装成 1 跳邻接，AS path 记账失真；
3. 通告"更短"路径给物理上必经的邻居 = 承诺一条"必须借道对方才能兑现"的路；
4. BGP 防环只查 AS path 重复，三个 AS 各出现一次、协议层完全合法 →
   **控制面无环、转发面成环**。

实测该多跳会话上 IPv4 单播收 17 条、发 20 条前缀——**全是 underlay 已有路由的
重复副本**，内容零增量，唯一的"新"就是那个假的更短 AS path。

## 2. 分层模型（裁决原则）

| 层 | 是什么 | 谁创造 |
|---|---|---|
| 物理连接 | 网线/veth + 接口 IP | 布线 + `ip address` |
| 原生 `neighbor` 会话 | underlay 路由关系：拉 **IPv4 单播**喂转发面 | conf 手写 |
| MIDR 会话 | overlay 拓扑关系：只拉 **BGP-LS** | 自动建连 / `midr neighbor` |

**裁决原则：谁提供转发可达性，谁开 IPv4 单播。**

- BGP 邻接必须显式配置（策略/商业关系，永不自动发现——线插上了不等于关系缔结）；
- 直连同群**不叠会话**：逻辑关系记在 `is_adjacent`/link 表，通道复用静态会话
  （MP-BGP 一车多货：同一条会话上 IPv4 单播是 underlay 的货、link-state 是我们的
  货）。历史上叠过、踩坑后由 router-id 二道去重根治，见
  `midr-connect-dedup-router-id.md`；
- 断开的对称性：**动态会话 = 关系亡则会话亡**（`peer_delete` 全删）；**静态会话 =
  MIDR 只借用、永不拆**——拆了等于叶子节点自杀（g1c 唯一 underlay 出口是 g1b，
  拆掉则全网断联、新群也够不着）。07-21 实验实证：换组后 g1b 静态会话 uptime
  未断；
- **overlay 不反哺 underlay 的因果论证**：MIDR 多跳会话的 TCP 本身就依赖 underlay
  路由才能建立——underlay 不通则会话建不起来，所以它永远不可能是可达性的
  提供者，只能是消费者。

**判据精化（批注 3-2 洞见）**：underlay/overlay 之分**不在会话形态、在货**。
loopback 键、多跳、update-source 都只是传输细节——静态 iBGP-over-loopback 会话
形态上与 MIDR 动态会话一模一样（运营商标准实践：loopback 永不随物理口 down，
多链路下会话骑在任何一条活路上），却因为载 IPv4 单播而是正经 underlay 关系。
所以一切"是不是 MIDR 会话"的判断应看地址族签名，不看地址长相。

## 3. 实施（⑥）

**方案**：新增整形 helper `midr_nds_ctrl_setup_overlay_peer(bgp, peer)`
（bgp_midr_ctrl.c，声明于 ctrl.h），四件事一次做齐：

```c
peer_ebgp_multihop_set(peer, MAXTTL);
/* update-source: TCP 源地址绑本端 transport（否则内核用出口网卡地址，
 * 对端按源地址查邻居表对不上号，多跳 loopback 会话卡 Active） */
peer_activate(peer, AFI_BGP_LS, SAFI_BGP_LS);
peer_deactivate(peer, AFI_IP, SAFI_UNICAST);   /* 撤 FRR 自动附送的 IPv4 */
```

两处建会话路径收编调用：自动路径 `midr_ctrl_connect`、手动命令 `midr neighbor`
DEFUN——从此"MIDR overlay 会话长什么样"只有一个定义，杜绝第三次复制走样。
`peer_deactivate` 在会话尚未 Established 时只清配置位、不触发 reset。

**为什么建完又撤而不是"不建"**：default_af 在 `peer_remote_as()` 内部就附送完了，
调用方拿到 peer 指针时木已成舟；全局关 `default_af` 会连累 conf 手写的 underlay
邻居（整个 underlay 塌掉）；改 FRR 建 peer 公共路径侵入面太大。建完即撤是唯一
精准的位置。

**行为变化（手动命令）**：`midr neighbor` 统一整形后**新增 update-source**（原来
缺失，对 loopback 目标本来就建不起来）。若有人用它指链路地址且对端按我方链路
地址配邻居会失败——判断为不存在的用法（该场景走原生 `neighbor`）。

**候选方案与否决**：

| 方案 | 否决理由 |
|---|---|
| 全局 `default_af[AFI_IP][SAFI_UNICAST]=false` | 连累 conf 静态邻居，underlay 塌 |
| 改 FRR `peer_create` 加参数 | 动公共路径，影响所有场景，不划算 |
| lab 配置层加路由策略过滤 | 治标：真实部署一样会踩，这是代码问题 |

## 4. 验证（旧败新过，07-21）

| 实验 | 旧败（同日已实证） | 新过 |
|---|---|---|
| E1 换组 g1c→群2 | 会话 IPv4 段 17/20 prefixes；g1b 改指 g1c；ping .23 全丢；PM 对 .23 loss=1.0 | 见提交说明/实验记录 |
| E2 `midr neighbor` 手动建 peer | （新路径） | 配置段只有 Link-State、无 IPv4 |
| E4 往返换组回归 | — | 无残留会话、探测目标正确切换 |

## 5. 顺带固化的命名约定（07-21 与用户议定）

今后新函数前缀 = `midr_nds_` + 层名：NDS 核心（bgp_midr.c）用 `midr_nds_`，
控制层新函数 `midr_nds_ctrl_`，TLV/持久化类推（`midr_nds_tlv_`/`midr_nds_store_`）。
owner 与层两个信息都在名字里，与队友的 `midr_pm_`/`midr_cl_` 归属对称。
DEFUN 命令函数除外（跟 FRR `xxx_cmd` 惯例）；旧函数不批量改名，大改到时顺手迁。
本决策的 helper `midr_nds_ctrl_setup_overlay_peer` 是首个照此命名的函数。

## 6. ⑦ 会话归属守卫一揽子（✅ 已实施 07-22，原"删除守卫三件套"升级）

> 07-22 重评发现原"删除守卫三件套"诊断不全：把问题定性为"删除缺守卫"，只守两处
> 删除路径。实为**全链路缺"这条会话是谁的"判断**，共 **4 个洞**，更危险的两个在
> **建连侧**。方案升级为"会话归属守卫一揽子"。完整评审（15 版、63 条批注答疑）见
> `/home/tukumi/SYN/nd-pm-cl-merge-handoff/PLAN-⑦会话归属守卫一揽子.md`。

**总原则：运维优先。** 自动系统（MIDR）对运维会话只能"拒绝 + 告警"，绝不改删；
运维可用原生命令覆盖/删除 MIDR 的任何东西。四处守卫皆"自动侧让路"。

**4 个洞**（后两个原方案未提）：
1. `no midr neighbor` 对任何地址无条件 `peer_delete` → 敲到 underlay 会话照删。
2. `midr_try_disconnect` 按 locator 反查删会话 → 运维配 loopback 键静态邻居被误删。
3. `midr neighbor` 撞已有 underlay peer → `peer_remote_as` 复用+静默改 AS，随后整形把
   活的 underlay 会话就地改造成 overlay（撤 IPv4、multihop），路由没了会话还在（最危险）。
4. `midr_ctrl_connect` **两道**去重都不查 LS：第一道按 transport 查、第二道按 router-id
   查（`midr_node_established_peer` 只验 Established+rid，注释"已激活 BGP-LS"是假设）——
   运维会话没开 LS 时邻接静默坏。

**统一判据 `midr_nds_peer_is_overlay()`（bgp_midr_ctrl.c，四处共用）**：〔07-22 定为
双条件 = 标记 ∧ 签名；**08-15 保底轮 2 批 5c 删掉签名那半，现只剩标记一条**，见本节末
「⊕ 08-15 单条件化」〕
- 标记：`PEER_FLAG_MIDR_OVERLAY`（bgpd.h bit 51，见下方 ⚠ 撞位踩坑），只由整形 helper
  `midr_nds_ctrl_setup_overlay_peer` 设置（自动/手动建连唯一必经点）；
- ~~签名：除 BGP-LS 外无激活地址族（`FOREACH_AFI_SAFI` 遍历 `afc`）~~ **已删（08-15）**。
- **弃登记表**（评审第 2 轮曾选，后弃）：须时刻同步、易漏销。**弃 `is_adjacent` 当标记**：
  它是节点级"关系"、守卫要会话级"出身"，借用运维会话时二者分叉；且拆连先清它再拆
  会话、轮到守卫时恒 false；它还是 PM/CL 输入。**标记随 peer 生灭、`peer_delete` 自动消、
  无需清理**，`peer_xfer_config`（bgpd.c:1861）整体拷 flags 不丢标记。

**六步落地**（改动 6 文件：bgpd.h + bgp_midr.{c,h} + bgp_midr_ctrl.{c,h} + bgp_midr_vty.c）：
- S1 判据 helper + 标记位；
- S2 `no_midr_neighbor` 守卫（运维的拒删、提示走原生 `no neighbor`）；
- S3 `midr_neighbor` 撞车守卫（**拦在 `peer_remote_as` 前**：已存在运维的拒绝、已存在
  MIDR 的幂等重整形、不存在走原流程；补 `!midr_info` 检查；帮助文案标明逃生舱定位）；
- S4 `midr_try_disconnect` 守卫（运维的不删 + MIDR_LOG）；
- S5 两道去重（第一道按归属分类：MIDR 复用/运维开 LS 借用/运维没 LS 告警，都不动运维
  会话；第二道收紧为"Established ∧ 已激活 LS"才算已可达，否则另建——**改调用点、不动
  `midr_node_established_peer`**，PM 探测闸门与 E-1 origination 还在用它）；
- S6 `no_midr_neighbor` 升级清账（wrapper `midr_nds_detach_by_locator` 反查节点表走
  `midr_nds_detach_node` 全套，查不到退化只拆会话；detach 保持 static）。

**开放问题（本轮不做，留下轮/与队友对）**：Q1 洞#4 坏邻接是否连 `is_adjacent` 一起处置
（牵动 CL 输入，本轮只告警）；Q4 同群拆会话语义 + "LS 通道可用性纳入 CL 输入"（与 LEAVE
分支 stub 同域，PM 探测走 UDP 故 CL 光看指标发现不了 LS 坏）。Q3 locator 漂移泄漏记档不修。

**Q5（✅ 07-22 已实施）——`midr neighbor`→`midr session` 改名**：`neighbor` 一词让人误当"配邻接/加群"命令（评审 #50/#53/#54 三轮困惑实证），实际它只造/拆会话、不碰节点表账。改为 `midr session <IP> remote-as <ASN>` / `no midr session <IP>`；旧名 `midr neighbor`/`no midr neighbor` 保留为 `ALIAS_DEPRECATED`（不出现在 `?` 补全、仍可执行、过渡期后删）；`midr help`、回显文案（created/removed/已存在）、CLAUDE.md 同步。`show midr neighbors`（查看命令）**不改**——误导性低、被回归手册/主文档大量引用，动它伤面太大。12 节点 lab 实测：新名建会话/幂等/守卫、旧名别名仍可用、help 显新名，全 PASS。

**验证（12 节点 clab，旧败新过，07-22 实测全 PASS）**：

| 实验 | 旧败（旧 bgpd 实测） | 新过（新 bgpd 实测） |
|---|---|---|
| E3 删除守卫 | `no midr neighbor 10.1.1.1` 删掉运维会话（summary 计数 2→0） | 拒删（"运维配置的会话…"），计数仍 2 |
| E3b 纯 LS 无标记 | （修复前）纯 LS 静态邻居被误删——**根因暴露** | 拒删（无 MIDR 标记） |
| E5 try_disconnect | 停 g2a → g1c loopback 键静态邻居 10.99.0.21 被误删 | 保住 + 日志"locator 命中运维会话，拒拆" |
| E6 撞车整形 | `midr neighbor 10.1.1.1` 接管 → IPv4 撤、会话 Idle | 拒接管，会话 Established 不动、IPv4 在（错误 ASN 亦拒，验拦截点在 peer_remote_as 前） |
| E7 幂等 | — | 重复敲"已存在"、uptime 连续不 reset |
| E9 第二道去重 | （旧不查 LS）g1d↔g1e 无 LS 通道静默坏 | g1c 有 LS→复用、g1e 无 LS→另建 transport（双路径日志） |
| 回归轮 A | — | JOIN 群 1（RECOMMEND≠目录首条、5 好链路），group-id=1、5 会话 |
| 回归轮 B | — | 群 1 仅 3/5 → CREATE 群 4，group-id=4 |

**⊕ 08-15 单条件化（保底轮 2 批 5c，用户当轮授权破例改 ⑦ 判据）**：判据删掉签名那半，
只留 `PEER_FLAG_MIDR_OVERLAY` 标记。三条理由：
1. **签名的前提是"会复用"**——今天 MIDR 见到对端已有载 LS 的会话就复用、不另建，"这条
   到底是谁的"才含糊，才需要看长相。合并第二组、LS 迁族后一律自建不复用，前提消失；
   那时签名不但没用，**还会失效**（地址族换了就认不出自己人）。
2. **两类运维产物各有各的守卫，都轮不到签名**：运维**原生会话**没有标记，标记这一条就
   挡住了；运维用 `midr session` 手配的 MIDR 会话有标记、台账记 MANUAL，归 α 豁免管。
3. **留着反而制造真问题**：运维给一条 MIDR 会话开了 IPv4，这条边就再也拆不掉
   （`no midr session` 拒删、`try_disconnect` 拒拆），洞只是被挪了位置。
**全树核查**：三处"归属"判据里，`bgp_route.c:8012/:8030`（8212 豁免）与
`bgp_midr_nds.c` 的 peer 状态钩子**本来就只认标记**，⑦ 是唯一的双条件——2:1 分裂，
删签名之后三处才统一。第四处 `show midr neighbors` 的 `afc[AFI_BGP_LS]` 过滤问的是
**承载**（哪些会话在跑 MIDR 拓扑，含复用的运维会话），不是归属，本轮不动、只改注释
写清；另三处 `afc[AFI_BGP_LS]`（`ctrl.c:1620/:1644`、`nds_vty.c:213`）判的是可用性，保留。
**复验（J 组，backbone 实测）**：见 `docs/群间保底连接/轮2/批次记录/5c执行清单.md` §三 J 组。
全案与讨论留痕见 `docs/群间保底连接/轮2/批次记录/5c-三处定案讨论.md` 第二处。

**⚠ 根因踩坑（07-22，E3b 实抓）——peer->flags 与 af_flags 双 flag 块撞位**：
`PEER_FLAG_MIDR_OVERLAY` 初版误定义在 bgpd.h 的 **af_flags 块** bit 37（`af_flags[][]` 声明后
那批 SEND_COMMUNITY/BGP_LS_* 是 per-地址族 flag），却在 **`peer->flags`**（会话级字段）上
set/check——而 `peer->flags` 块的 bit 37 = `PEER_FLAG_CAPABILITY_FQDN`（FQDN 能力，
peer_create 时**默认置 1**）。于是标记条件恒真、判据退化成只看签名，任何纯 LS 会话（含
运维的）都被误判为 MIDR 自己的。**修复**：把定义挪进 `peer->flags` 块的真空闲位（bit 51，
LS_REMOTE_LINK_ID 之后）。**教训**：bgpd.h 里 PEER_FLAG_ 有两套独立位空间（`peer->flags`
1790 起 / `peer->af_flags` 1897 起），新增会话级 flag 必须放 `peer->flags` 块并核对该块空位，
别看 af_flags 块的空位。PM/CL 不用 `peer->flags`/任何 PEER_FLAG_（已核），此改零外部影响。

## 7. 已知语义边界（记录在案，无行动项）

- ⑦ 守卫的放行边缘（07-22 已由标记位消除）：运维手配"只激活 link-state 的静态
  邻居"长相虽像自己人，但无 `PEER_FLAG_MIDR_OVERLAY` 标记 → 判为运维的、拒删。
  纯签名方案会误删它，标记位补上了这道——**08-15 判据单条件化后，挡住它的正是标记
  这一条**（签名已删，见 §6 末「⊕ 08-15 单条件化」）；
- `midr neighbor` / `no midr neighbor` 这对命令都**只操作会话（车），不碰节点表
  逻辑账**（is_adjacent/探测/link）。逻辑账从来由自动机制记；正面命令只能造车
  还有硬原因——节点表里不存在的节点，账没地方挂，先建会话让 BGP-LS 流通、节点
  被认识后账才有落点。对同群邻接节点手动拆会话 ≈ "临时拔线"，自动机制大概率
  重建；
- `midr neighbor` 是**单方面**配置（对端也要有匹配配置会话才通）——刻意的角色
  分工：自动路径（带 PEER_REQUEST nudge 让对端自动反向配好）才是正门，手动命令
  是逃生舱口/调试工具。开放问题：要不要给手动命令带 nudge（跨群会撞资格闸门，
  需"手动豁免"语义）。

## 8. 附：选路机制备忘（怕忘系列）

- **同网段是编址约定，不承诺任何连通性**：属于网段的是接口不是节点；一台路由器
  横跨多个网段正是"路由"的定义。
- **connected 路由**：接口配上 `a.b.c.d/N` 后内核即认为"该段所有地址都在此接口
  门口（ARP 可达）"。配错宽网段（实际不在门口）时：包涌向该接口 ARP、无人应答、
  死在第一跳；且 connected（管理距离 0）在**同前缀长度**下压过任何路由协议学来
  的路（eBGP=20），绕行路径永不被尝试——"同网段却不直连"的配置不但不创造连通、
  还会杀死本来存在的连通。
- **选路两步**：先最长前缀匹配，平手才比管理距离。`/32` 是最长前缀谁也压不住——
  这就是 lab 里 loopback 全用 `/32` 通告、跨多跳互达从不出问题的原因。
- **只有 IPv4 单播的产物进内核 FIB、影响真实转发**；BGP-LS 的货只进 bgpd 拓扑库，
  永不影响包往哪走——所以环只能由 IPv4 单播造成，这也是本决策撤它的底层逻辑。
