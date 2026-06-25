# MIDR 新节点加入实验说明

> 本文说明 MIDR「新节点加入（new-node join）」骨架的原理与验证实验。
> 实验已在 10 节点 containerlab 拓扑上端到端跑通：新节点开机后**经引导节点（UDP）拿到
> 群代表名单 → 选群 → 向目标群代表要群成员名单 → 与本群成员（含代表）建连**，全程不对
> 引导节点建 BGP-LS、无全表 dump。

---

## 1. 实验目标

让一个**全新节点**上线后**自动入网**，无需逐条手工配置邻居。完整链路为：

> 经引导节点（UDP）拿群代表名单 → 选群 → 向目标群代表要群成员名单（表A）→ 与本群成员建连
>
> ```mermaid
> flowchart LR
>     A["要群代表名单<br/>经引导节点 (UDP)"] --> B["选群<br/>性能测量 + 分群"]
>     B --> C["要群成员名单<br/>向目标群代表 (UDP)"]
>     C --> D["建连<br/>向本群成员(含代表)"]
> ```
>
> 

本实验目标是验证这条主线的**框架**在 FRR `bgpd` 上能端到端跑通；其中性能测量、分群（选群）、
标记拓扑暂以最简实现占位，真实算法留待后续替换。

---

## 2. 实验拓扑

10 个节点：**3 个群、每群 3 个节点**（group-id 分别为 1/2/3）+ **1 个新节点**。
角色分配（不另设专用节点）：

- **g1a = 引导节点（UDP 目录）+ 群1 代表**：带 `MIDR_CAP_BOOTSTRAP`，并 `midr role group-rep`；
- **g2a / g3a = 群2 / 群3 代表**：`midr role group-rep`；
- 其余 g1b/g1c/g2b/g2c/g3b/g3c = 普通群成员。

整图**连通**，保证 BGP-LS 能在 fabric 内全网泛洪。

- 9 个群节点的 `frr.conf` 里静态配置了直连邻居 + 激活 BGP-LS 地址族 → 开机即自动组成
  fabric、彼此泛洪链路状态（这是各群代表"群成员表"的来源，见 §3）；
- 引导节点 g1a 另配**群代表目录**（每群一条）：
  `midr rep group 1/2/3 transport 10.99.0.11/10.99.0.21/10.99.0.31 remote-as 65011/65021/65031`；
- 新节点 `newnode` 配一行 `midr bootstrap 10.0.9.1 remote-as 65011` + 一条静态路由（见下），
  **零 BGP 邻居**，开机后经 UDP 向 g1a 发起分层发现。

```mermaid
graph TD
    subgraph G1["群1 group-id=1"]
        g1a["g1a (引导节点)<br/>AS65011 / RID 10.0.0.11"]
        g1b["g1b<br/>AS65012 / RID 10.0.0.12"]
        g1c["g1c<br/>AS65013 / RID 10.0.0.13"]
    end
    subgraph G2["群2 group-id=2"]
        g2a["g2a<br/>AS65021 / RID 10.0.0.21"]
        g2b["g2b<br/>AS65022 / RID 10.0.0.22"]
        g2c["g2c<br/>AS65023 / RID 10.0.0.23"]
    end
    subgraph G3["群3 group-id=3"]
        g3a["g3a<br/>AS65031 / RID 10.0.0.31"]
        g3b["g3b<br/>AS65032 / RID 10.0.0.32"]
        g3c["g3c<br/>AS65033 / RID 10.0.0.33"]
    end
    NEW["newnode (新节点)<br/>AS65099 / RID 10.0.0.99"]
    g1a ---|"10.0.12.0/30"| g2a
    g1a ---|"10.0.13.0/30"| g3a
    g1a ---|"10.1.1.0/30"| g1b
    g1b ---|"10.1.2.0/30"| g1c
    g2a ---|"10.2.1.0/30"| g2b
    g2b ---|"10.2.2.0/30"| g2c
    g3a ---|"10.3.1.0/30"| g3b
    g3b ---|"10.3.2.0/30"| g3c
    NEW -. "10.0.9.0/30 只配引导节点" .- g1a
    classDef boot fill:#ffe0b2,stroke:#e65100;
    classDef new fill:#c8e6c9,stroke:#2e7d32;
    class g1a boot;
    class NEW new;
```

> 节点框里的 **RID（router-id，10.0.0.X）** 是该节点的 BGP 标识，也是 MIDR 节点表的键；
> 链路上标的是每条直连 **/30 网段**，与 RID 是两套地址。

**接口编址表**（每条链路两端的接口 IP，约定 a 端为 `.1`、对端为 `.2`）：

| 链路 | 网段 | 两端接口 IP |
|---|---|---|
| g1a – g2a | 10.0.12.0/30 | g1a 10.0.12.1 / g2a 10.0.12.2 |
| g1a – g3a | 10.0.13.0/30 | g1a 10.0.13.1 / g3a 10.0.13.2 |
| g1a – g1b | 10.1.1.0/30 | g1a 10.1.1.1 / g1b 10.1.1.2 |
| g1b – g1c | 10.1.2.0/30 | g1b 10.1.2.1 / g1c 10.1.2.2 |
| g2a – g2b | 10.2.1.0/30 | g2a 10.2.1.1 / g2b 10.2.1.2 |
| g2b – g2c | 10.2.2.0/30 | g2b 10.2.2.1 / g2c 10.2.2.2 |
| g3a – g3b | 10.3.1.0/30 | g3a 10.3.1.1 / g3b 10.3.1.2 |
| g3b – g3c | 10.3.2.0/30 | g3b 10.3.2.1 / g3c 10.3.2.2 |
| g1a – newnode | 10.0.9.0/30 | g1a 10.0.9.1 / newnode 10.0.9.2 |

> 链路与编址对应 `containerlab/midr-join.clab.yaml` 及 `configs-midr/<节点>/frr.conf`：
> 群内成线（gXa–gXb–gXc），群首 g2a、g3a 挂到 g1a，g1a 再挂 newnode。
> newnode 正是用 g1a 这侧的 `10.0.9.1` 作为引导节点地址（`midr bootstrap 10.0.9.1 remote-as 65011`）。

**transport 地址（loopback）**：每节点配 `lo 10.99.0.X/32` + `midr transport-address 10.99.0.X`
（X = RID 末段，如 g1a=11、g2a=21、newnode=99）。这是 MIDR 建连/探测/UDP 收发用的**可达定位**，
与作 NLRI 身份键的 RID（10.0.0.X）解耦。

**可达性（纯静态路由，newnode 零 BGP 邻居）**：分层发现走 UDP，要求 newnode 能 IP 直达各
transport（`10.99.0.0/24`），且各节点能回包到 `10.99.0.99`。无 IGP，靠静态路由 + 一处重分发：

- newnode：`ip route 10.99.0.0/24 10.0.9.1`（去程全甩给 g1a 转发）；
- g1a：`ip route 10.99.0.99/32 10.0.9.2` + ipv4 地址族内 `redistribute static`
  （把 newnode 的 loopback 注入 BGP，全网学到回程）。

一条 `/24` 即覆盖全部 transport（g1a 有到全网 loopback 的 BGP 路由、替 newnode 转发）；生产环境
中此可达性应由 IGP 提供，与 MIDR 正交。

---

## 3. 承载层原理：fabric BGP-LS 泛洪 + 新节点 UDP 分层发现

新节点入网分两层：**fabric 内仍用 BGP-LS 泛洪**（让各群代表掌握本群成员），**新节点这一跳改走
UDP 目录查询**（不再连引导节点吃全表 dump）。

> 旧版（已废弃）：新节点连 g1a 建 BGP-LS，g1a 把整张表（全网 9 个 Node NLRI）定向 dump
> 给新节点，再从全表粗筛/随机选群。问题是**不随规模收敛、按需性差**。现已改为下述分层发现。

### 3.1 fabric 内 BGP-LS 泛洪（不变）——群代表"群成员表"的来源

- **BGP 没有自动发现**：节点只与**显式配置过**的 peer 建会话；9 个群节点的 frr.conf 里静态配
  直连邻居 + 激活 BGP-LS，开机即组成 fabric。
- **泛洪传递**：BGP-LS 收到一条 Node NLRI 会再转发给其它 BGP-LS 邻居（如 `g3c→g3b→g3a→g1a`）。
  只要连通，每个节点（含各群代表）最终学到**全网 9 个节点**，进各自的 `global_view`。
- 因此**群代表无需额外维护成员表**：「群成员表（表A）」= `midr_group_members()` 现场遍历
  `global_view` 按 `group_id` 过滤即得（含代表自身）。被动下线由 BGP-LS withdraw + 节点老化兜底。
  每条 Node NLRI 的自定义信息经 **TLV 1185（group-id）/ TLV 1187（节点能力）** 承载。

### 3.2 新节点 UDP 分层发现（新增）——独立 5859 控制通道

新节点**不对引导节点建 BGP-LS**，改用控制层 UDP 通道（`bgp_midr_ctrl.c`，端口 5859，与 PM 解耦）
做两轮"请求/响应"，引导节点退化为**纯目录服务**（只持静态配的群代表名单）：

| 消息 | 方向 | 载荷 |
|---|---|---|
| `REP_LIST_REQ` | 新节点 → 引导 | 请求群代表名单（请求帧定长 20B） |
| `REP_LIST_RESP` | 引导 → 新节点 | 群代表目录（变长：4B 头 + N×12B，每项 {group-id, 代表 transport, ASN}） |
| `MEMBER_LIST_REQ` | 新节点 → 目标群代表 | 请求该群成员名单（携带目标群号） |
| `MEMBER_LIST_RESP` | 群代表 → 新节点 | 本群成员（变长：4B 头 + N×16B，每项 {RID, transport, ASN, group-id}，含代表自身） |

（外加沿用的 `PEER_REQUEST` 做反向建连，见 §6。）响应帧变长、单 datagram，丢包由
`midr_ctrl_retx_timer` 有限重传：列表请求收到响应即销项，`PEER_REQUEST` 会话 Established 即销项。

> 与旧版的本质差别：抓 5859 端口只看到 4 个 UDP 小包（REP/MEMBER 请求各 20B、响应各 40B/68B），
> **没有任何到引导节点的 BGP(179) 连接**——按需、分层、定向，新节点最终只主动与本群成员建会话。

---

## 4. 新节点加入流程

触发命令 O = `midr bootstrap <IP> remote-as <ASN>`（写在新节点 `frr.conf` 里，开机自动执行）。
整条流程由两轮 UDP 响应驱动（响应式状态机），每一步打印 `MIDR JOIN` / `midr_ctrl` 日志。

```mermaid
sequenceDiagram
    participant NEW as newnode (NDS)
    participant BOOT as 引导节点 g1a (UDP 目录)
    participant PM as 性能测量 PM
    participant CL as 节点分群 CL
    participant REP as 目标群代表
    participant MEM as 本群成员

    Note over NEW: 命令O: midr bootstrap 10.0.9.1 remote-as 65011
    NEW->>BOOT: REP_LIST_REQ (UDP 5859)
    BOOT-->>NEW: REP_LIST_RESP (3 个群代表: {group-id, transport, ASN})
    loop 每个群代表
        NEW->>PM: I-1 启动探测
        PM-->>NEW: I-5 链路指标(stub: 随机/常数)
    end
    NEW->>CL: I-3 选群(stub: 取首条/随机)
    CL-->>NEW: I-7 JOIN group=X
    NEW->>NEW: 重发本地 Node NLRI(TLV1185 新group-id)
    NEW->>REP: MEMBER_LIST_REQ (group X)
    REP-->>NEW: MEMBER_LIST_RESP (本群成员, 含代表自身)
    loop 每个成员(含代表)
        NEW->>MEM: midr_try_connect + PEER_REQUEST
        MEM-->>NEW: 反向回连 → 多跳 eBGP/BGP-LS Established
    end
```

**步骤说明**：

| 步骤 | 动作 | 实现 |
|---|---|---|
| ① 要群代表名单 | `midr bootstrap` 经 UDP 向引导发 `REP_LIST_REQ`，收 `REP_LIST_RESP`（3 个群代表）| 真实现（UDP 目录） |
| ② 性能测量 | 对每个群代表 I-1 启动探测，I-5 回链路指标 | stub：随机/常数指标 |
| ③ 选群 | CL 在群代表名单里选一个群，产出 JOIN 决策 | stub：取首条/随机 |
| ④ 入群 | I-7 JOIN 改本地 group-id 并经 TLV 1185 重新通告 | 真实现 |
| ⑤ 要群成员名单 | 向目标群代表发 `MEMBER_LIST_REQ`，收 `MEMBER_LIST_RESP`（本群成员，**含代表**）| 真实现（UDP 目录） |
| ⑥ 建连 | 对每个成员（含代表）`midr_try_connect` + `PEER_REQUEST` 双向建连；合格连接标记到拓扑 | 建连真实现 / 标记 stub |

> 全程**不对引导节点建 BGP-LS**；引导节点只回一份静态配置的群代表名单。新节点最终的 BGP-LS
> 会话只指向**目标群的成员**（含该群代表）。

---

## 5. 模块与接口架构

MIDR 第一阶段由 **NDS / PM / CL 三模块 + E-1 出口**构成。NDS（邻居发现与选择）是协调者，
持有节点表与全局视图、驱动整条编排；PM、CL 的产出经内部接口汇入 NDS，再由 NDS 经 E-1
统一写入 BGP-LS 承载层对外通告。

```mermaid
graph LR
    subgraph S1["Stage1 邻居关系构建"]
        NDS["NDS 邻居发现与选择<br/>(节点表/全局视图/编排)"]
        PM["PM 性能测量<br/>(stub: 随机指标)"]
        CL["CL 节点分群<br/>(stub: 随机选群)"]
    end
    NDS -->|"I-1 启动探测 / I-2 停止"| PM
    PM -->|"I-5 短期+长期链路状态"| NDS
    NDS -->|"I-3 全局视图递交"| CL
    CL -->|"I-7 分群推荐与决策"| NDS
    NDS -->|"E-1 写短期指标 TLV"| LS["BGP-LS 承载层<br/>(Node/Link NLRI, TLV 1185/1186/1187)"]
    LS -->|"BGP Update 泛洪/dump"| PEERS["远端 MIDR 节点"]

    classDef stub stroke-dasharray: 4 4;
    class PM,CL stub;
```

**接口含义**（虚线框 PM/CL 为本实验的 stub 占位）：

- **I-1 / I-2** NDS→PM：对节点启动 / 停止性能探测
- **I-5** PM→NDS：上报短期 + 长期链路状态（RTT/丢包/带宽分）
- **I-3** NDS→CL：递交全局视图（节点 + 链路 + 群映射）
- **I-7** CL→NDS：返回分群推荐与决策（RECOMMEND/JOIN/LEAVE/SPLIT/CREATE）
- **E-1** NDS→BGP-LS：把短期指标按 TLV 编码写入 BGP-LS 数据库对外通告

> 模块结构与接口不变。改为分层发现后，**选群的候选数据源**从"BGP-LS 全表 dump"换成"引导节点
> 经 UDP 回的群代表名单"（CL 在群代表里选群，而非在全网节点里选）；群代表回复成员名单时，其
> 群成员数据仍来自 §3.1 的 BGP-LS `global_view`（`midr_group_members()`）。

---

## 6. 实验结果与现状

**结果（10 节点拓扑，newnode 落到 group 1）**：

- 各群代表经 fabric BGP-LS 泛洪掌握本群成员（`global_view` 含全网，过滤即得表A）；
- 新节点 newnode **开机自动入网（纯 UDP 分层发现）**：经 5859 UDP 向 g1a 要群代表名单 → 收到
  3 个群代表 → 选群（骨架取首条 = group 1）→ 向 group1 代表 g1a 要成员名单 → 收到本群成员
  （含代表）→ 对每个成员 `midr_try_connect` + `PEER_REQUEST` 反向建连，与 group1 三成员
  （10.99.0.11/.12/.13，含代表 g1a）BGP-LS 会话最终 **Established**；
- 关键验证：`show bgp summary` 上 newnode **没有到引导接口 10.0.9.1 的会话**，证明纯 UDP 目录
  生效、无全表 dump；
- 全程 bgpd **无崩溃**。

**实测大流程日志**（newnode 开 `debug bgp midr discovery` + `terminal monitor`）：

```
midr_ctrl: sent REP_LIST_REQ to 10.0.9.1
midr_ctrl: REP_LIST_RESP with 3 reps — starting join
MIDR JOIN: selected group 1 via rep 10.99.0.11 (of 3 reps)
midr_ctrl: sent MEMBER_LIST_REQ to 10.99.0.11 (group 1)
midr_ctrl: MEMBER_LIST_RESP — connecting 3 members of group 1
midr_ctrl: peering initiated with 10.0.0.11/.12/.13 ; PEER_REQUEST ... peering back
... rcvd End-of-RIB from 10.99.0.11/.12/.13 (IPv4 + Link-State)
```

tcpdump（UDP 5859）包长与协议精确对应：请求帧 20B、`REP_LIST_RESP` 40B（4+3×12）、
`MEMBER_LIST_RESP` 68B（4+4×16）。

**附带的工程修复**：定位并修复了 FRR fork 里 **4 处 `struct zapi_route`（约 50KB）栈分配**
导致的栈溢出崩溃（`bgp_zebra_withdraw_actual` / `zebra_read_route` / `bgp_zebra_announce_default`，
原本只有 `bgp_zebra_announce_actual` 改成了 static）。join 引发路由变更触发撤销/收包解码时
就会从浅事件栈进去 memset 大结构而 SIGSEGV；全部改成 `static`（单线程事件循环无重入）。
这是对整个项目都有益的根因修复。

**双向建连已打通（原"会话停在 Active"限制已解决）**：

之前向群成员发起的会话停在 Active，根因有二：①成员 peering 地址回退到不可达的 router-id；
②成员未配置接受新节点入连。现已解决：

- **可达的 locator**：每个节点配 loopback `10.99.0.X/32` + `midr transport-address 10.99.0.X`
  （X = router-id 末段），经 `redistribute connected` 全网可达，peering 改用此地址而非 router-id；
- **反向建连（双向 peering）**：新增**控制层独立 UDP 通道**（`bgp_midr_ctrl.c`，端口 5859，
  与 PM 解耦）。新节点选群后对每个群成员单播 `PEER_REQUEST`（携带本机 rid / transport-addr /
  ASN / 目标群号），成员按「目标群号 == 本机群」过滤后**反向 `peer_remote_as` 回连**，两端
  互配 → 多跳 eBGP 会话建立。`midr_try_connect` 内聚「locator 去重 → 配 peer →
  设 update-source=loopback → 发 PEER_REQUEST」，去重终止 A↔B 通知回环；UDP 丢包做有限重传。
- **关键坑**：多跳 loopback 对等必须把 BGP 的 update-source 设为本机 loopback，否则 SYN
  以出接口地址为源、对端邻居不匹配而拒绝，会话卡 Active。

**可达性（静态路由）**：纯 UDP 后 newnode 零 BGP 邻居，靠 §2 的静态路由 + g1a `redistribute static`
打通去程/回程，选到任意群都双向可达。

**调试频道 `debug bgp midr [discovery]`**：MIDR 日志默认静默、可手动开关（不再恒刷屏）。
`debug bgp midr` 开全部 MIDR 日志；`debug bgp midr discovery` 只开**大流程频道**
（REP_LIST/MEMBER_LIST/选群/建连，干净聚焦）；`no debug bgp midr` 总关。配 `terminal monitor`
即可实时看上面那串大流程。

**连接碰撞（红色 ERR，可忽略、自愈）**：双向 `PEER_REQUEST` 使同一对 peer 几乎同时发起 TCP，
产生两条连接；BGP 内置碰撞消解保留一条、reset 另一条，日志刷
`bgp_read_packet error: Connection reset by peer` / `BGP OPEN receipt failed for peer ...(Incoming)`。
会话最终正常建立（EOR 为证）。**改进方向**：按 router-id 大小只让一端发起、另一端只等回连，从根消除。

**数据面尚未收敛（已知取舍）**：本特性实现的是**控制面**按需发现。当前 BGP-LS 仍全局泛洪，
newnode 与本群成员建会话后，`show midr nodes` 仍会显示**全网 10 个节点**；但它**主动建的会话只
本群**（`show midr neighbors` / `show bgp summary` 为证）。数据面收敛留待 BGP-LS 传播范围改造——
届时 `midr_group_members()` 抽象不变。

**仍为 stub / 待办（预期，非缺陷）**：

- 性能测量、选群（CL）、标记拓扑均为最简 stub 占位（选群目前取群代表名单首条/随机）；
- UDP 控制消息**暂无鉴权**，研究骨架可接受，后续加校验 / 认证（TODO）；
- `midr` 系列命令执行即生效，但暂未实现 config-write 回调，故不回显在 `show running-config`；
- 数据面 BGP-LS 传播范围收敛（让 `show midr nodes` 只剩本群）待后续。

---

## 附：复现实验

> 静态路由、群代表角色、引导节点 rep 目录均已写在 `configs-midr/<节点>/frr.conf`，无需手配。

```bash
# 1. 部署 10 节点拓扑
cd containerlab && clab deploy -t midr-join.clab.yaml

# 2. 把 bgpd + vtysh 装进容器并 restart。
#    ⚠ 两个顺序坑：
#    (a) 新增/改名 DEFUN 后须先重生成 vtysh 命令表：
#        在 frr/ 下 `rm -f frr.xref vtysh/vtysh_cmd.c vtysh/vtysh_cmd.*.c && make`，
#        否则旧 vtysh 加载 frr.conf 时丢弃新命令；
#    (b) newnode 的 join 是开机一次性触发——必须先把 g1a..g3c 换新就绪，newnode 最后，
#        否则 REP_LIST_REQ 发给旧引导无人应答、重试耗尽即放弃。
cd ../frr
for n in g1a g1b g1c g2a g2b g2c g3a g3b g3c; do          # 先群节点(尤其引导 g1a)
  docker cp bgpd/.libs/bgpd   clab-midr-join-$n:/usr/lib/frr/bgpd
  docker cp vtysh/.libs/vtysh clab-midr-join-$n:/usr/bin/vtysh
  docker exec -u root clab-midr-join-$n /usr/lib/frr/frrinit.sh restart
done
docker cp bgpd/.libs/bgpd   clab-midr-join-newnode:/usr/lib/frr/bgpd  # newnode 最后
docker cp vtysh/.libs/vtysh clab-midr-join-newnode:/usr/bin/vtysh
docker exec -u root clab-midr-join-newnode /usr/lib/frr/frrinit.sh restart
sleep 15

# 若 newnode 抢跑过(没建连/无日志)，重新触发一次即可(幂等)：
docker exec clab-midr-join-newnode vtysh \
  -c "conf t" -c "router bgp 65099" -c "midr bootstrap 10.0.9.1 remote-as 65011" -c "end"

# 3. 观察
docker exec clab-midr-join-newnode vtysh -c "show midr join"       # 选定群 + Members linked
docker exec clab-midr-join-newnode vtysh -c "show midr neighbors"  # 只与本群成员(含代表)建会话
docker exec clab-midr-join-newnode vtysh -c "show bgp summary"     # 确认无到 10.0.9.1 的会话
# 看大流程：进 newnode vtysh，terminal monitor + debug bgp midr discovery，再重触发 join
```
