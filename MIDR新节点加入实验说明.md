# MIDR 新节点加入实验说明

> 本文说明 MIDR「新节点加入（new-node join）」骨架的原理与验证实验。
> 实验已在 10 节点 containerlab 拓扑上端到端跑通：新节点开机后自动经引导节点拿到
> 全网节点列表、随机选择一个群入群、并向群内成员发起建连。

---

## 1. 实验目标

让一个**全新节点**上线后**自动入网**，无需逐条手工配置邻居。完整链路为：

> 经引导节点获取全网节点列表 → 按策略粗筛 → 性能测量 → 分群 → 向群内成员建连
>
> ```mermaid
> flowchart LR
>     A["获取节点列表<br/>经引导节点"] --> B["粗筛<br/>按策略"]
>     B --> C["性能测量<br/>RTT / 带宽"]
>     C --> D["选定 group<br/>分群"]
>     D --> E["建连<br/>向群内成员"]
> ```
>
> 

本实验目标是验证这条主线的**框架**在 FRR `bgpd` / BGP-LS 上能端到端跑通；其中粗筛、
性能测量、分群、标记拓扑、Gossip 暂以最简实现占位，真实算法留待后续替换。

---

## 2. 实验拓扑

10 个节点：**3 个群、每群 3 个节点**（group-id 分别为 1/2/3）+ **1 个新节点**。
从群节点里挑 **g1a 兼作引导节点**（带 `MIDR_CAP_BOOTSTRAP` 能力位），不另设专用节点。
整图是一棵**连通树**，保证 BGP-LS 能在全网泛洪。

- 9 个群节点的 `frr.conf` 里静态配置了直连邻居 + 激活 BGP-LS 地址族 → 开机即自动组成
  fabric、彼此泛洪链路状态；
- 新节点 `newnode` 只配一行 `midr bootstrap 10.0.9.1 remote-as 65011`，开机自动连上 g1a。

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

---

## 3. 承载层原理：BGP-LS 泛洪 + 定向 dump

新节点「获取节点列表」**完全复用 BGP-LS，不新增任何消息类型**。三点：

1. **BGP 没有自动发现**：一个节点只会和**显式配置过**的 peer（或配了 listen-range 主动
   接受）建立会话。没有配置时它是孤岛，既不广播自己，也收不到别人。

2. **群节点互相泛洪**：BGP-LS 收到一条 Node NLRI 会**再转发给其它 BGP-LS 邻居**。
   例如 g3c 的节点信息经 `g3c → g3b → g3a → g1a` 一跳跳传到 g1a。所以只要 fabric 连通，
   每个节点（包括引导节点 g1a）最终都学到**全网 9 个节点**——这正是 link-state 的意义，
   只需连通、不需全互联。

3. **新节点定向 dump**：newnode 一连上 g1a，BGP 的标准行为就是把 g1a 的整张 BGP-LS 表
   （9 条 Node NLRI）**定向发给这个新 peer**（不是无谓地往全网泛洪），之后才是增量更新。
   这恰好就是「把节点列表直接发给新节点」。每条 Node NLRI 携带的自定义信息通过
   **TLV 1185（group-id）/ TLV 1187（节点能力）** 承载。

> 由于引导节点早已学全 9 个节点、且与新节点直连低时延，会话建立 + dump 几乎是瞬时的，
> 新节点的邻居表往往 1~2 秒内就从「只有自己」变成「自己 + 9 个」。

---

## 4. 新节点加入流程

触发命令 O = `midr bootstrap <IP> remote-as <ASN>`（写在新节点 `frr.conf` 里，开机自动执行）。
之后整条流程自动跑完，每一步打印 `MIDR JOIN` 日志。

```mermaid
sequenceDiagram
    participant NEW as newnode (NDS)
    participant BOOT as 引导节点 g1a (BGP-LS)
    participant PM as 性能测量 PM
    participant CL as 节点分群 CL
    participant MEM as 群内成员

    Note over NEW: 命令O: midr bootstrap 10.0.9.1 remote-as 65011
    NEW->>BOOT: 建 BGP-LS 会话
    BOOT-->>NEW: 定向 dump 全部 Node NLRI(9个, 含group-id/能力)
    Note over NEW: 节点表填满 → 就绪轮询定时器触发 join
    NEW->>NEW: 粗筛(stub: 全收) → 9 候选
    loop 每个候选
        NEW->>PM: I-1 启动探测
        PM-->>NEW: I-5 链路指标(stub: 随机/常数)
    end
    NEW->>CL: I-3 全局视图(MEMBER_PROBE_DONE)
    Note over CL: stub: 在已知 {1,2,3} 中随机选一个群
    CL-->>NEW: I-7 JOIN group=X
    NEW->>BOOT: 重发本地 Node NLRI(TLV1185 新group-id)
    NEW->>MEM: 向 group X 的 3 个成员发起 BGP 会话
    Note over NEW: 完成(notify bootstrap / gossip 为 stub)
```

**步骤说明**：

| 步骤 | 动作 | 实现 |
|---|---|---|
| ① 建会话 + 取列表 | 连引导节点，收 dump 填满本地节点表 | 复用 BGP-LS |
| ② 触发编排 | 就绪轮询定时器确认会话 Established + BGP-LS 协商后，启动 `midr_join_start` | 真实现 |
| ③ 粗筛 | 从节点表选候选 | stub：不过滤、全收 |
| ④ 性能测量 | 对每个候选 I-1 启动探测，I-5 回链路指标 | stub：随机/常数指标 |
| ⑤ 分群 | CL 收全局视图，产出入群决策 | stub：已知群里随机选一个 |
| ⑥ 入群 | I-7 JOIN 改本地 group-id 并经 TLV 1185 重新通告 | 真实现 |
| ⑦ 建连 | 遍历该群成员逐个发起 BGP 会话；合格连接标记到拓扑 | 建连真实现 / 标记 stub |
| ⑧ 通知 | 告知引导节点并 Gossip 扩散 | stub：暂不实现 |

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

---

## 6. 实验结果与现状

**结果（10 节点拓扑）**：

- 引导节点 g1a 经 BGP-LS 泛洪学到**全部 9 个节点**（group 1/2/3 各 3 个，自身带 Bootstrap 能力）；
- 新节点 newnode **开机自动入网**：连引导节点 → 拿到 9 个节点列表 → 随机落到某个群
  （多次运行分别落到 group 1/2/3，验证随机选群）→ 向该群 3 个成员发起 BGP 会话，
  并经 UDP 控制通道通知成员**反向建连**，双向会话最终 **Established**（见下）；
- 全程 bgpd **无崩溃**。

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

**仍为 stub / 待办（预期，非缺陷）**：

- 性能测量、分群、粗筛、标记拓扑、Gossip(notify bootstrap) 均为最简 stub 占位；
- UDP 控制消息**暂无鉴权**，研究骨架可接受，后续加校验 / 认证（TODO）；
- `midr` 系列命令执行即生效，但暂未实现 config-write 回调，故不回显在 `show running-config`。

---

## 附：复现实验

```bash
# 1. 部署 10 节点拓扑
cd containerlab && clab deploy -t midr-join.clab.yaml

# 2. 先把 bgpd + vtysh 都装进 10 个容器，再统一 restart（顺序关键，否则 frr.conf
#    里的新命令会被旧 vtysh 在加载时丢弃）
cd ../frr
for n in g1a g1b g1c g2a g2b g2c g3a g3b g3c newnode; do
  docker cp bgpd/.libs/bgpd   clab-midr-join-$n:/usr/lib/frr/bgpd
  docker cp vtysh/.libs/vtysh clab-midr-join-$n:/usr/bin/vtysh
done
for n in g1a g1b g1c g2a g2b g2c g3a g3b g3c newnode; do
  docker exec -u root clab-midr-join-$n /usr/lib/frr/frrinit.sh restart
done
sleep 15

# 3. 观察
docker exec clab-midr-join-g1a     vtysh -c "show midr nodes"      # 引导节点学到全部 9 个
docker exec clab-midr-join-newnode vtysh -c "show midr join"       # 新节点随机落到的群
```
