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

## 6. 已定未做（⑦ 删除守卫三件套，推下一轮）

1. **`no midr neighbor` 守卫**：`peer_delete` 前查 `peer->afc[AFI_IP][SAFI_UNICAST]`，
   带 IPv4（=喂转发面）拒删并提示走原生 `no neighbor`。判据用**地址族签名**：
   ⑥ 落地后「MIDR 会话=无 IPv4」成不变量。`PEER_FLAG_CONFIG_NODE` 不可用——
   `peer_remote_as` 对谁都置它（bgp_midr_ctrl.c `midr_try_disconnect` 注释记载了
   这段历史）。未选"MIDR 自建地址登记表"：多一份须时刻同步的状态，签名法零状态。
2. **`midr_try_disconnect` 同款守卫**：现靠键空间隔离（静态邻居=链路地址键、
   查表用 locator 键）——lab 配置下成立，但运维静态配 loopback 键邻居（合法且
   常见）时会被 locator 命中误删。
3. **`no midr neighbor` 升级清账级**：按地址反查节点表条目，查到走
   `midr_nds_detach_node` 全套（停探+删 link+清 is_adjacent+拆会话），查不到退化为
   只拆会话。局限如实记：同群邻接下自动机制会重建关系——升级价值是"拆得干净"
   不是"永久解除"，永久解除的正道是换组/下线。

## 7. 已知语义边界（记录在案，无行动项）

- ⑦ 守卫的放行边缘：运维手配"只激活 link-state 的静态邻居"会被放行删除——
  不喂转发面、删了无环路风险，但严格说仍是运维配置；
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
