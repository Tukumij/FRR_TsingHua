# MIDR 说明与对接文档 v1

> 本文档随 MIDR 源码一并进入项目组仓库，**自包含**——读这一份即可：把它跑起来、知道改了原始 FRR 的哪里、知道哪些函数留待填充。
>
> **首要目标是让整条 workflow 流畅跑起来**。当前 PM（性能测量）与 CL（节点分群）是**占位骨架**（喂合成数据 / 只打日志），但 NDS 主链路、收发包、TLV、分层发现、实验拓扑都**已经能跑**——先跑通，再逐步把占位逻辑替换成真实算法。

---

## §0 总览与落地边界

### 0.1 模块地图

MIDR 状态整体挂在 `bgp->midr_info`（`struct bgp_midr`），与 BGP-LS 的 `bgp->ls_info` 平级。模块按 **NDS / PM / CL / E-1** 划分：

```mermaid
flowchart TB
    subgraph MIDR["MIDR（bgp 实例的 midr_info）"]
        NDS["NDS 邻居发现与选择<br/>bgp_midr.c — 节点表 / 全局视图 / 编排 / 定时器"]
        PM["PM 性能测量<br/>bgp_midr_pm.c — 探测（现：合成指标）"]
        CL["CL 节点分群<br/>bgp_midr_cl.c — 聚类决策（现：stub）"]
        TLV["TLV setter<br/>bgp_midr_tlv.c"]
        CTRL["控制层（默认关）<br/>bgp_midr_ctrl.c"]
        VTY["VTY / CLI<br/>bgp_midr_vty.c"]
    end
    LS["BGP-LS 承载层<br/>bgp_ls*.c（RFC 9552）"]
    PEERS["远端 MIDR 节点"]
    NDS <-->|"I-1 / I-2 / I-5"| PM
    NDS <-->|"I-3 / I-7"| CL
    NDS -->|"E-1"| LS
    NDS --> TLV --> LS
    LS -->|"BGP Update（NLRI + 自定义 TLV）"| PEERS
```

- **NDS**（邻居发现与选择）= 整个特性的中枢：维护节点表/链路/分群的“全局视图”，编排新节点加入，驱动各定时器，是唯一对接 BGP-LS 的出口。
- **PM**（性能测量）= 测链路质量（RTT / 丢包 / 带宽），经 I-5 把指标回灌给 NDS。
- **CL**（节点分群）= 拿 NDS 的全局视图做聚类决策（选代表 / 入群 / 建群），经 I-7 回给 NDS。
- **E-1** = NDS 把短期指标按自定义 TLV 写进 BGP-LS 数据库，借 BGP Update 跨节点传播。

### 0.2 新增文件清单（凡 `bgp_midr*` / `bgp_neighbor_store*` 都是本项目新增）

| 文件 | 职责 | 现状 |
|------|------|------|
| `bgpd/bgp_midr.{c,h}` | **NDS 核心**：节点表、全局视图、本地身份、keepalive/expire 定时器、新节点加入编排 | 可运行 |
| `bgpd/bgp_midr_pm.{c,h}` | **PM 性能测量**：UDP 探测 / EWMA 等 | **占位**：合成指标 |
| `bgpd/bgp_midr_cl.{c,h}` | **CL 节点分群**：聚类决策 | **占位**：日志 + join 时随机选群 |
| `bgpd/bgp_midr_tlv.{c,h}` | **TLV setter**：只负责“填 `bgp_ls_attr` 字段 + 置 present 位”，**不含 wire 编解码** | 可运行 |
| `bgpd/bgp_midr_ctrl.{c,h}` | **控制层**：按节点表自动建/拆 eBGP 会话（不在 NDS/PM/CL 设计内） | **默认关**：自动 peering 的调用入口在代码里被注释、未启用 |
| `bgpd/bgp_midr_vty.{c,h}` | **VTY / CLI**：`midr ...` / `show midr ...` 命令 | 可运行 |
| `bgpd/bgp_neighbor_store.{c,h}` | SQLite 持久化邻居能力/链路缓存 | **已搁置：暂未使用、不再维护**（接手不必投入） |

> §7 讲的是**对原始 FRR 文件的改动**，与本清单的“新增文件”互补，合起来是完整改动全貌。

### 0.3 落地边界（已接通 vs 占位）

| 状态 | 内容 |
|------|------|
| ✅ **已接通并运行** | NDS 节点表 + 自通告/老化；BGP-LS 收发包 + MIDR 自定义 TLV；分层发现（引导目录 + 群代表成员表）；**I-3 / I-5 整条流水线**（PM 推合成指标、CL 回调被触发，端到端能跑） |
| ⚠️ **仅占位逻辑** | PM 真实探测（现为合成指标）；CL 真实聚类（多为日志，仅 join 时随机选群）；E-1 的 1186 Link NLRI **已端到端发出/传播**，但携带的是 PM 合成指标（编码口径待对齐 spec，见 §7.5(2)） |
| ❌ **未接通 / 待办** | 只读 getter；控制层自动 peering（默认关）。详见 §8 |

### 0.4 阅读路线

- **只想跑起来** → §1（构建/部署） + §6（拓扑/实验）。
- **接手填 PM / CL** → §4（接缝、填哪里） + §5（机制）。
- **负责其他大模块（如 ④ 洪泛控制）** → §3（数据流） + §4（E-1 / 全局视图对接点）。
- **要把代码合进原始 FRR** → §7 + §7.5。

---

## §1 快速上手

### 1.1 构建（autotools，在 `frr/` 目录下）

```bash
cd frr
./bootstrap.sh && ./configure <你的选项> && make        # 首次完整构建
make -j$(nproc) bgpd/bgpd                                # 之后仅重建 bgpd
```

> 待补充（作者）：完整的 `./configure` 选项与编译细节后续补全。

**两个容易忽略的点：**

1. **新增/改动 `bgpd/*.c`、`bgpd/*.h` 必须同步登记进 `bgpd/subdir.am`**（`*_SOURCES` 与 `noinst_HEADERS` 两处）。改了 `subdir.am` 后直接 `make` 即可，构建系统会自动重生成 Makefile。漏登记 → 新文件不参与编译/链接。
2. **改了 CLI（新增/改 `DEFUN`）要重新生成 vtysh 命令表**，否则 `vtysh` 里看不到新命令（`make` 会触发 clippy/vtysh_cmd 重生成；若异常先 `make -C frr clean` 再来）。

### 1.2 搭实验环境（containerlab）

拓扑由 **[containerlab](https://containerlab.dev)** 管理——接手人多半没装，需要先装：

```bash
# 安装 containerlab（官方一键脚本）
bash -c "$(curl -sL https://get.containerlab.dev)"
clab version          # 验证
```

还需要一个名为 `frr-ubuntu20:latest` 的容器镜像（内含编译好的 bgpd）。建议**各自本地构建**，不把镜像本身放进仓库（镜像体积大、不适合 git）。两步：

```bash
# Ⅰ 基础镜像（Dockerfile 在 frr/docker/ 下，随仓库一并提供）
cd frr
sudo docker build -t frr-ubuntu20:latest \
    --build-arg=UBUNTU_VERSION=20.04 \
    -f docker/ubuntu-ci/Dockerfile .

# Ⅱ（可选）在其上追加工具，仍打同一 tag
docker build -f Dockerfile.dev -t frr-ubuntu20:latest .
```

第Ⅱ步的 `Dockerfile.dev` 很简单（追加 sqlite/vim 等；其中 sqlite 本是给已搁置的 `neighbor_store` 用的，可省）：

```dockerfile
FROM frr-ubuntu20:latest
USER root
RUN apt-get update && apt-get install -y libsqlite3-dev sqlite3 vim python3-dev \
    && rm -rf /var/lib/apt/lists/*
```

各节点的 `frr.conf` / `daemons` 在 `containerlab/configs*/` 下，由拓扑文件 bind 进容器。

### 1.3 部署与验证

```bash
clab deploy -t containerlab/midr-join.clab.yaml    # 10 节点：分层发现/新节点加入主场景
# 或
clab deploy -t containerlab/topo.clab.yaml         # 3 节点：BGP-LS 基础验证

docker exec -it clab-midr-join-newnode vtysh       # 进某节点
```

进 `vtysh` 后的常用命令：

| 命令 | 作用 |
|------|------|
| `show midr nodes` | 看本节点学到的所有 MIDR 节点（router-id / group-id / 能力 / transport / last-seen） |
| `show midr neighbors` | 列所有激活了 BGP-LS 的 peer |
| `show midr join` | 看新节点加入流程的进度/状态 |
| `midr help [plain]` | MIDR 命令一览（默认彩色，`plain` 走纯文本） |
| `debug bgp midr [discovery]` | 打开 MIDR 大流程 / 分层发现调试频道 |
| `debug bgp linkstate` | 看 BGP-LS 以及 PM/CL stub 日志 |

**命令在哪个模式用**：`midr help [plain]` 可查看 MIDR 命令一览（含各自所在模式），默认彩色、`plain` 走纯文本。其余待补充（作者）。

**预期**：各节点 `show midr nodes` 能互相学到对端的 router-id、group-id、能力位。

---

## §2 数据结构与 TLV

### 2.1 身份 / 定位解耦（重要前提）

MIDR 把“**节点身份**”和“**可达地址**”分开：

- **身份 = router-id**（节点 IP），作节点表的哈希键。原因：BGP-LS 的 WITHDRAW（MP_UNREACH）**只带 NLRI、不带属性**，撤销时拿不到 transport 地址，所以键必须是 NLRI 自带的 router-id。
- **可达地址 = transport-address（TLV 1188）**：真正用于**建连 / 探测 / 展示**的地址（实际填节点的 **loopback**）。它是属性、可变，与身份解耦——地址变了身份不变。节点未通告时回落到 router-id。

### 2.2 核心结构（均在 `bgp_midr.h`）

```c
struct midr_link_metrics {           /* §2.1 单条链路指标（短期或长期） */
    uint32_t rtt_us, rtt_min_us, rtt_max_us;   /* RTT（微秒），EMA 平滑 */
    double   loss_rate;              /* 丢包率 0.0~1.0（TLV 里编为定点整数） */
    uint32_t bw_score;              /* 带宽分数 */
};

struct midr_link_entry {             /* §2.2 全局视图里的一条已探测链路 */
    struct prefix remote_node_id;
    enum midr_link_status status;    /* UP / DEGRADED / DOWN */
    uint32_t consecutive_failures;
    time_t last_probe_time;
    struct midr_link_metrics short_term;  /* 秒级，供路由决策 */
    struct midr_link_metrics long_term;   /* 天/周级，供分群决策 */
};

struct midr_node_entry {             /* §2.3 全局视图里的一个节点（哈希键 = node_id） */
    struct prefix node_id;           /* = router-id（NLRI 身份，见 §2.1） */
    as_t     asn;
    uint32_t group_id;               /* TLV 1185 */
    uint32_t capabilities;           /* TLV 1187 */
    uint64_t cap_seqno;              /* 能力序列号，防回退 */
    struct in_addr transport_addr;   /* TLV 1188：建连/探测/展示地址 */
    bool has_transport_addr;
    time_t last_seen;                /* 最近一次 keepalive（本地时钟） */
    bool is_group_rep, is_self;
    bool is_adjacent;                  /* 仅泛洪收到=false；建了探测/会话关系=true。
                                           CL/PM 的"邻居质量全图"只看 true 子集。
                                           与 on_node_nlri 逐字段更新正交，泛洪不会清掉它。 */
    struct midr_node_hash_item hash_item;
};

struct midr_global_view {            /* §2.4 NDS 维护的完整质量全图 */
    struct midr_node_hash_head nodes;  /* 节点表（按 node_id 哈希） */
    struct list *links;                /* struct midr_link_entry 链表 */
    struct hash *groups;               /* group_id -> list of prefix* */
};

struct midr_rep_entry {              /* 群代表目录项（引导节点静态配 / 新节点学到） */
    uint32_t group_id;
    struct in_addr rep_transport;    /* 群代表可达地址（UDP + 建连） */
    as_t rep_asn;
};
```

```c
enum midr_join_phase {                   /* 【本次新增】加入流程当前阶段。
                                           PM 探测完经 I-5 回灌时，NDS 据此决定发哪个 trigger，
                                           PM 因此无需感知 rep/member 语义。 */
    MIDR_JOIN_IDLE = 0,                 /* 未在加入流程（稳态） */
    MIDR_JOIN_PROBING_REPS,             /* 正在探测群代表 */
    MIDR_JOIN_PROBING_MEMBERS,          /* 正在探测目标群成员 */
};
```

实例结构 `struct bgp_midr`（挂 `bgp->midr_info`）持有：`global_view`、本地身份（`local_group_id` / `local_capabilities` / `local_transport_addr`）、`cl_callback`（CL 注册的 I-3 回调）、`rep_dir`（群代表目录）、各定时器、UDP 控制通道、`join_phase`（加入阶段，**本次新增**）、`join_in_progress`、`shutdown` 等。`midr_node_entry` 新增 `is_adjacent` 字段（**本次新增**），标记"仅泛洪收到"还是"建立了探测/会话关系"，CL/PM 筛选邻居时用。详见代码

**节点能力位**（`capabilities`，TLV 1187）：`MIDR_CAP_SRV6` / `MIDR_CAP_ROUTING` / `MIDR_CAP_BOOTSTRAP`（引导节点）/ `MIDR_CAP_GROUP_REP`（群代表）。

### 2.3 自定义 TLV 全表

字段与 present 位定义在 `bgp_ls_nlri.h`；**wire 编解码实现在 `bgp_ls_nlri.c`**（编码 / 解码 / parse 分发三处，1186/1187 带 seqno 回退保护）。setter（填字段 + 置位）在 `bgp_midr_tlv.c`。

| TLV | 名称 | 挂哪个 NLRI | 大小 | 内容 | 接通状态 |
|-----|------|-------------|------|------|----------|
| **1185** | group-id | **Node** | 4B | 分群标识 `uint32` | ✅ 收发已通 |
| **1186** | link-performance | **Link** | 20B | delay(4) + loss(4) + bw_score(4) + seqno(8) | ✅ wire codec 就绪，**origination 已接通并实测端到端传播**（各节点 RIB 互见，须用 `... json` 看 `midrLinkPerf`）；携带 PM 合成指标，编码口径待对齐 spec（见 §7.5(2)） |
| **1187** | node-capability | **Node** | 12B | caps(4) + seqno(8) | ✅ 收发已通，seqno 防回退 |
| **1188** | transport-address | **Node** | 4B | 节点可达地址（IPv4，实际填 loopback） | ✅ 收发已通 |

> **关于 1188**：它的值**就是该节点的 loopback 地址**（语义是“可达传输地址”，配置里用 loopback IP 填）。旧称的 “LoopBack” 指的就是这个 TLV。

---

## §3 核心流程：新节点加入

### 3.1 角色与分层发现

- **引导节点（bootstrap）**：持有一份**群代表目录**（`midr rep group <N> transport <IP> remote-as <ASN>`），通过 **UDP 控制通道**回应新节点的 `REP_LIST_REQ`，告诉它“哪些群、各群代表在哪”。
- **群代表（group-rep）**：持有本群**成员表**，回应 `MEMBER_LIST_REQ`。
- **新节点**：先 UDP 问引导拿群代表目录（REP_LIST），再问群代表拿成员（MEMBER_LIST），探测后决定入哪个群，**而不是**把整张 BGP-LS 表全量倒过来。

### 3.2 加入时序（端到端，两段决策）

加入分两段——**第一段**：探各个群代表→CL 选出最优群→向该代表要成员列表；**第二段**：成员入表+逐个探测→CL 评估是否入群：

```mermaid
sequenceDiagram
    participant NEW as newnode (NDS)
    participant BOOT as 引导节点 g1a (UDP 目录)
    participant PM as 性能测量 PM
    participant CL as 节点分群 CL
    participant REP as 目标群代表
    participant MEM as 本群成员

    Note over NEW: midr bootstrap 10.0.9.1 remote-as 65011
    NEW->>BOOT: REP_LIST_REQ (UDP 5859)
    BOOT-->>NEW: REP_LIST_RESP（各群代表 transport/ASN）

    Note over NEW: === 第一段：探测群代表 → CL 选群 ===
    loop 每个群代表
        NEW->>PM: I-1 启动探测
        PM-->>NEW: I-5 链路指标（stub：合成）
    end
    NEW->>CL: I-3 全局视图（trigger=REP_PROBE_DONE）
    Note over CL: 骨架：取目录首条代表<br/>真实：基于指标选最优（待填充）
    CL-->>NEW: I-7 RECOMMEND（推荐群 X 的代表）

    NEW->>NEW: join_phase = PROBING_MEMBERS<br/>重发本地 Node NLRI（TLV1185 = 选定 group）
    NEW->>REP: MEMBER_LIST_REQ（group X）
    REP-->>NEW: MEMBER_LIST_RESP（本群成员，含代表）

    Note over NEW: === 第二段：成员入表/探测 → CL 评估入群 ===
    loop 每个成员
        NEW->>NEW: 灌入 global_view（is_adjacent=1）+ I-1 启动探测
        NEW->>MEM: midr_try_connect + PEER_REQUEST
        MEM-->>NEW: 反向回连 → 多跳 eBGP/BGP-LS Established
    end
    NEW->>CL: I-3 全局视图（trigger=MEMBER_PROBE_DONE）
    Note over CL: 骨架：默认满足入群<br/>真实：≥5节点阈值（待队友填）
    CL-->>NEW: I-7 JOIN group=X
    NEW->>NEW: join_phase = IDLE（回稳态）
```

高层视角（四步主线）不变：

```mermaid
flowchart LR
    A["要群代表名单<br/>经引导节点 (UDP)"] --> B["选群<br/>两段探测 + CL 决策"]
    B --> C["要群成员名单<br/>向目标群代表 (UDP)"]
    C --> D["建连<br/>向本群成员(含代表)"]
```

---

## §4 模块调用与对接接缝（给 PM / CL / 大模块 owner）

### 4.1 模块调用图

```mermaid
graph LR
    subgraph S1["Stage1 邻居关系构建"]
        NDS["NDS 邻居发现与选择<br/>（节点表/全局视图/编排）"]
        PM["PM 性能测量<br/>（stub：合成指标）"]
        CL["CL 节点分群<br/>（骨架：选代表+入群判定）"]
    end
    NDS -->|"I-1 启动探测 / I-2 停止"| PM
    PM -->|"I-5 短期+长期链路状态"| NDS
    NDS -->|"I-3 全局视图递交（带 trigger）"| CL
    CL -->|"I-7 分群推荐与决策"| NDS
    NDS -->|"E-1 写短期指标 TLV"| LS["BGP-LS 承载层<br/>（Node/Link NLRI）"]
    LS -->|"BGP Update 泛洪/dump"| PEERS["远端 MIDR 节点"]
```

> **I-x（I-1…I-7）是组内 Stage-1 的内部接口约定，本文不展开其契约语义**（那是组内设计文档的事）；这里只把它们作为调用图的边标签，用于看清“谁调谁”。下面落到**需要填充的文件**和**其他组关心的对接点**。

### 4.2 PM —— 实现文件 `bgp_midr_pm.c`

PM 的实现集中在这个文件，它与 NDS 的接缝是双向的：

- **NDS → PM（入口）**：`midr_pm_add_target(bgp, node_id, source, caps)`（I-1，开始探一个目标）、`midr_pm_remove_target(bgp, node_id, reason)`（I-2，停止）。真实探测逻辑在这里填充。
- **PM → NDS（出口）**：在 `bgp_midr_pm.c` 里调 `midr_nds_on_link_update(bgp, node_id, status, ..., short_term, long_term)`（I-5），把指标回灌给 NDS。
- **现状**：`midr_pm_fake_metrics()` 造合成指标（随机 RTT / 0 丢包 / 定值带宽），`midr_pm_probe_timer()` 周期性遍历已建会话的节点推 I-5，让 I-5 管道先端到端跑通。这两处后续替换为真实 UDP 探测 + EWMA RTT / 滑窗丢包 / 带宽分数。

**`add_target` 的调用来源**：有三处——发现阶段决定建邻居时、join 第一段（探群代表）、join 第二段（探群成员）。PM 只管”给我一个地址，告诉我指标”，不关心这个地址是代表还是成员。NDS 侧有个 `join_phase` 记录当前加入阶段，PM 探测完经 I-5 回灌时，NDS 自己按阶段决定发 REP_PROBE_DONE 还是 MEMBER_PROBE_DONE——PM 不需要感知 rep/member 语义。

**`probe_timer`（稳态周期探测）**：`midr_pm_init` 时挂起，每轮对已建连邻居做周期探测并经 I-5 回灌。

> **关于异步**：现在发现反应链是**同步**的——`midr_pm_add_target()`（stub）同步把 I-5 结果回灌。真实 UDP 探测是异步的：指标要等探测往返才回来。届时”读指标→决定建连→通知 CL”这几步需要从 `add_target` 之后移到 I-5 回调的延续（continuation）里。

### 4.3 CL —— 实现文件 `bgp_midr_cl.c` + I-3 接缝（含 `midr_nds_notify_cl` 归属）

I-3 是**一对**，归属要分清，别写重：

- **NDS 侧（由 NDS 提供）**：`midr_nds_notify_cl(bgp, trigger)` 是 **NDS 的“发送端”**，决定“何时推、推什么”。它在 6 处节点事件被调用（节点发现/变更/过期/周期同步等），内部触发 `mi->cl_callback(bgp, trigger, gv)`。
- **CL 侧（需要填充）**：注册进 `cl_callback` 的回调 `midr_cl_on_global_view(bgp, trigger, gv)` 是**“接收端”**，是 CL 真正的入口。

> 一句话边界：**`midr_nds_notify_cl` 是 NDS 端的“发”，回调 `midr_cl_on_global_view` 是 CL 端的“收”。** `notify_cl` 由 NDS 提供，不需要在 CL 侧实现。

回调拿到全局视图，再按 `trigger`（“为什么叫我”）`switch` 分支处理——这就是所谓“按 trigger 分支”：

| trigger | 含义 | 当前行为 |
|---------|------|----------|
| `REP_PROBE_DONE` | 群代表探测完成 | 从群代表目录选一个代表 → 回 I-7 RECOMMEND（骨架：取首条；真实算法基于指标选最优待队友填） |
| `MEMBER_PROBE_DONE` | 目标群成员探测完成 | 评估是否入群 → 回 I-7 JOIN（骨架：默认满足入群；真实 ≥5 节点阈值待队友填） |
| `CAPABILITY_UPDATE` | 收到 TLV 1187 能力更新 | 仅日志（stub） |
| `PERIODIC_SYNC` | 周期同步定时器 | 仅日志（stub） |
| `NODE_CHANGE` | 节点加入/离开/失效 | 仅日志（stub） |

**需要填什么**：CL 只改这一个文件 `bgp_midr_cl.c`，入口 `midr_cl_on_global_view`。拿到的 `global_view` 里，`is_adjacent=true` 的节点携带能力位/群号等信息，`links` 链表有每条探测过链路的 short_term/long_term 指标和对面节点能力。两个主填充点：

1. **REP_PROBE_DONE → 选最优 rep**：基于 `is_adjacent` 邻居到各代表的链路指标（delay/loss/bw），选出性能最好的代表，填 `MIDR_DECISION_RECOMMEND`。
2. **MEMBER_PROBE_DONE → 入群/建群判定**：基于成员链路指标判断是否满足入群条件（如群内 ≥5 节点满足长期 RTT<20ms 则 JOIN，否则尝试次优代表或 CREATE 自建），填 `JOIN` 或 `CREATE`。

填好 `struct midr_cluster_decision`，调 `midr_nds_on_cluster_decision` 回灌即可。

### 4.4 BGP-LS 调用关系

- **发包出口**：`bgp_ls_originate_bgp_node()`（`bgp_ls.c`）—— keepalive 与能力/组变更时重发本地 Node NLRI，经 `midr_tlv_set_*` 读 `bgp->midr_info` 填 TLV **1185 / 1187 / 1188**。
- **收包入口**：`midr_nds_on_node_nlri()`（远端 Node NLRI 进节点表）/ `midr_nds_on_node_withdraw()`（撤销即删表）。
- on_update / on_withdraw 总体关系：BGP-LS NLRI 解析路径 → 上述收包入口 → 改全局视图 → 触发 `midr_nds_notify_cl`（I-3）。

### 4.5 给 ④ 洪泛控制等其他模块的对接点

其他组（如 Stage-2 / ④ 洪泛控制）关心的是 **NDS 的输出**，不是内部 I-x：

- **全局视图只读访问**：三个 getter 已可用（声明于 `bgp_midr.h:380-387`）—— `midr_get_global_view(bgp)` 返回全局视图指针；`midr_local_group_id(bgp)` 查本节点群号；`midr_node_group_id(bgp, node_id, &out)` 按 node_id 查某节点的群号。

---

## §5 实现机制（连接 / 通知 / 获取）

### 5.1 自通告与老化

- **自通告（keepalive）**：每 **5s**（`MIDR_KEEPALIVE_INTERVAL`）重发本地 Node NLRI，刷新各节点对本节点的可达视图。封装在 `midr_propagate_self()`，是所有“本地自通告”的统一出口——收编自通告、新节点发现反应链、能力/组变更都经它重发（`shutdown` 时抑制）。
- **老化（expire）**：每 **5s**（`MIDR_EXPIRE_CHECK_INTERVAL`）扫描，超过 **15s**（`MIDR_NODE_EXPIRE_TIME`）没收到 keepalive 的节点判失效并移除（触发 `NODE_CHANGE`）。

### 5.2 事件如何通知

I-3 / I-5 整条通知链路是通的，只是数据/决策当前是占位（见 §0.3）。

| 事件来源 | 触发什么 | 通路 |
|----------|----------|------|
| 节点表变更（新增/撤销/过期/能力变更） | `midr_nds_notify_cl(NODE_CHANGE)` | I-3 |
| 链路探测反馈（PM 每次探测完成） | `midr_nds_on_link_update` → 按 join_phase 选 trigger → `notify_cl` | I-5 → I-3 |
| 周期同步定时器 | `midr_nds_notify_cl(PERIODIC_SYNC)` | I-3 |

### 5.3 两个节点如何连接

```mermaid
sequenceDiagram
    participant A as 节点A (NDS)
    participant U as UDP:5859 控制通道
    participant B as 节点B
    Note over A: 节点表新增 B（经 BGP-LS / 引导目录）
    A->>U: PEER_REQUEST（我的 transport / ASN）
    U->>B: 投递 PEER_REQUEST
    Note over B: 据请求建立指向 A 的多跳 eBGP<br/>（update-source = loopback）
    B->>A: BGP OPEN（eBGP multihop，激活 BGP-LS）
    A->>B: BGP OPEN
    Note over A,B: Established → 互发 Node NLRI（TLV 1185/1187/1188）
```

- **多跳 eBGP + loopback 互联**：节点间用各自 loopback（= transport-address）建 eBGP，**需设置 `update-source <loopback>`**，否则源地址不匹配会卡在 Active。
- **UDP 5859 反向建连通道**：一条独立于 BGP 的 UDP 通道，用 `PEER_REQUEST` 让对端反向发起建连（解决“谁先连谁”的碰撞）。**当前无鉴权**（TODO，见 §8）。

### 5.4 如何从对方获取信息

三条途径互补：① BGP-LS 把 Node NLRI（含 1185/1187/1188）随 BGP Update 传播；② 新节点经 UDP 向引导节点要**群代表目录**；③ 向群代表要**成员表**。新节点据此构建全局视图，而非全量倒入 BGP-LS。

---

## §6 实验拓扑与跑实验

### 6.1 两套拓扑

**3 节点** `topo.clab.yaml`（BGP-LS 基础验证）：

```mermaid
graph TD
    R1["router1<br/>address-family link-state<br/>+ distribute bgp-fabric-link-state"]
    R2["router2"]
    R3["router3"]
    R1 ---|"eth1 — eth1"| R2
    R1 ---|"eth2 — eth1"| R3
```

**10 节点** `midr-join.clab.yaml`（分层发现 / 新节点加入主场景）：3 个群各 3 节点 + `newnode`，`g1a` 既是引导又是群1代表：

```mermaid
graph TD
    subgraph G1["群1 group-id=1"]
        g1a["g1a（引导节点+群1代表）<br/>AS65011 / RID 10.0.0.11 / lo 10.99.0.11"]
        g1b["g1b<br/>AS65012 / RID 10.0.0.12"]
        g1c["g1c<br/>AS65013 / RID 10.0.0.13"]
    end
    subgraph G2["群2 group-id=2"]
        g2a["g2a（群2代表）<br/>AS65021 / lo 10.99.0.21"]
        g2b["g2b"]
        g2c["g2c"]
    end
    subgraph G3["群3 group-id=3"]
        g3a["g3a（群3代表）<br/>AS65031 / lo 10.99.0.31"]
        g3b["g3b"]
        g3c["g3c"]
    end
    NEW["newnode（新节点）<br/>AS65099 / RID 10.0.0.99 / lo 10.99.0.99"]
    g1a ---|"10.0.12.0/30"| g2a
    g1a ---|"10.0.13.0/30"| g3a
    g1a ---|"10.1.1.0/30"| g1b
    g1b ---|"10.1.2.0/30"| g1c
    g2a ---|"10.2.1.0/30"| g2b
    g2b ---|"10.2.2.0/30"| g2c
    g3a ---|"10.3.1.0/30"| g3b
    g3b ---|"10.3.2.0/30"| g3c
    NEW -. "10.0.9.0/30（仅引导链路 + 静态路由）" .- g1a
    classDef boot fill:#ffe0b2,stroke:#e65100;
    classDef new fill:#c8e6c9,stroke:#2e7d32;
    class g1a boot;
    class NEW new;
```

### 6.2 命令含义（以 `newnode` 与 `g1a` 为例）

**`newnode`（`configs-midr/newnode/frr.conf`）**——一个待加入的新节点：

```ini
router bgp 65099
 bgp router-id 10.0.0.99            # 身份 = router-id（节点表键）
 midr transport-address 10.99.0.99  # TLV 1188：本节点可达地址 = loopback
 address-family link-state link-state
  distribute bgp-fabric-link-state  # 启用 BGP-LS 分发
 midr bootstrap 10.0.9.1 remote-as 65011   # 向引导节点(g1a 的接口 10.0.9.1) 发起分层发现
!
ip route 10.99.0.0/24 10.0.9.1      # 静态路由：经 g1a 到达所有节点 loopback 网段
```

**`g1a`（`configs-midr/g1a/frr.conf`）**——引导节点 + 群1代表：

```ini
router bgp 65011
 bgp router-id 10.0.0.11
 midr transport-address 10.99.0.11
 neighbor 10.0.12.2 remote-as 65021    # 与 g2a 的 eBGP（群间互联）
 neighbor 10.0.13.2 remote-as 65031    # 与 g3a
 neighbor 10.1.1.2  remote-as 65012    # 与 g1b
 address-family link-state link-state
  distribute bgp-fabric-link-state
  neighbor 10.0.12.2 activate          # 在这些 peer 上激活 BGP-LS
  neighbor 10.0.13.2 activate
  neighbor 10.1.1.2  activate
 midr group-id 1                        # 本节点群号
 midr role bootstrap                    # 角色：引导节点
 midr role group-rep                    # 角色：群代表
 midr rep group 1 transport 10.99.0.11 remote-as 65011   # 引导目录：群->代表
 midr rep group 2 transport 10.99.0.21 remote-as 65021
 midr rep group 3 transport 10.99.0.31 remote-as 65031
!
ip route 10.99.0.99/32 10.0.9.2        # 静态路由：到达 newnode 的 loopback
```

### 6.3 引导节点为什么要配静态路由

**因为存在“先有鸡还是先有蛋”**：新节点要加入，得先能**到达各节点的 loopback（transport-address）**去建 eBGP / UDP 探测；但 loopback 的可达性正常是靠 BGP 学来的，而 BGP 会话又还没建。所以在引导链路上**预置静态路由**把这个环打开：

- `newnode`：`ip route 10.99.0.0/24 10.0.9.1` —— 让它在建任何会话前就能经 g1a 触达整个 loopback 网段。
- `g1a`：`ip route 10.99.0.99/32 10.0.9.2` —— 反向，让引导节点能回到 newnode 的 loopback。

> **部署顺序坑**：群内骨干（g1a–g3c）应先起、BGP-LS/MIDR 收敛后，再起 `newnode`；否则 newnode 问引导要目录时，引导自己的群代表/成员视图还没建好，会拿到空表。

### 6.4 完整跑一遍

```bash
clab deploy -t containerlab/midr-join.clab.yaml
docker exec -it clab-midr-join-newnode vtysh -c "show midr nodes"     # 看是否学到 9 个群节点
docker exec -it clab-midr-join-newnode vtysh -c "show midr join"      # 看加入流程进度
docker exec -it clab-midr-join-g1a    vtysh -c "show midr neighbors"
# 打开调试看大流程：
docker exec -it clab-midr-join-newnode vtysh -c "debug bgp midr discovery"
```

---

## §7 对**原始 FRR** 文件的改动

> 以下都是对上游「原始 FRR 10.7.0-dev」代码的改动，区别于 §0.2 清单里的 MIDR 新增文件；合并 / rebase 时留意这些点。

### 7.1 (a) MIDR 功能挂接

| 原始文件 | 改了什么 | 为什么 |
|----------|----------|--------|
| `bgpd/bgpd.c` | `bgp_create()` 内 `bgp_ls_init()` 后调 `bgp_midr_init()`（≈3937）；清理路径调 `bgp_midr_finish()`（≈4759）；注册 CLI `bgp_midr_vty_init()`（≈9381） | MIDR 实例随 BGP 实例创建/销毁、CLI 注册 |
| `bgpd/bgp_ls.c` | 收包路径调 `midr_nds_on_node_nlri()` / `on_node_withdraw()`（≈772–786）；`bgp_ls_originate_bgp_node()` 内填 TLV 1185/1187/1188 + `midr_nds_local_node_update()`（≈1001–1026） | 收发包接进 MIDR 节点表 |
| `bgpd/bgp_ls_nlri.{c,h}` | 新增 `bgp_ls_attr` 的 `midr_*` 字段 + present 位；TLV 1185/1186/1187/1188 的 wire 编解码 | 自定义 TLV 落到线缆 |
| `lib/zebra.h` | 新增 `AFI_BGP_LS = 4`（≈170）、`SAFI_BGP_LS = 8`（≈186） | BGP-LS 地址族（承载层所需） |
| `bgpd/bgp_debug.{c,h}` 等 | 新增 `debug bgp midr [discovery]` 调试频道 | MIDR 日志归口 |
| `bgpd/bgpd.h` | `struct bgp` 内加 `struct bgp_midr *midr_info` | 挂载 MIDR 状态 |
| `bgpd/bgp_vty.c` | BGP-LS 地址族相关 CLI | 支撑 `address-family link-state link-state` |

### 7.2 (b) 附带修复（与 MIDR 功能无关，列在这里方便合并时了解）

- **`bgpd/bgp_zebra.c:532`**：`zebra_read_route()` 里把 `struct zapi_route api` 由栈上改为 **`static`**。原因：`MULTIPATH_NUM=64` 时 `zapi_route` 可超过 50KB，在这个很浅的 `zclient_read` 回调里**会爆栈**（仿照 `bgp_zebra_announce_actual`）；事件循环单线程，无重入风险。**与 MIDR 无关的稳定性修复。**
- **transport 串号修复**（`bgpd/bgp_ls_nlri.c`：attr 比较 ≈556–561、哈希 ≈1560–1561）：把 `midr_transport_addr` 纳入 `bgp_ls_attr` 的比较与哈希。
  - **为什么补**：`bgp_ls_attr` 会被哈希 + intern 去重。两条**仅 transport-address 不同**的 Node NLRI，若 cmp/hash 都不含 transport，会被判为相等 → **intern 成同一个 `struct attr`** → 只保留一个 transport → 多个节点打包进同一条 → **跨节点 transport 串号**。把 transport 纳入比较 + 哈希后，二者才保持区分。

### 7.3 内联设计取舍（决策记录不随本文档上传，故在此摘要）

- **router-id 作键、transport-address 作建连/探测/展示**：身份与定位解耦，地址可变而身份不变；且 WITHDRAW 只有 NLRI，键必须用 router-id（见 §2.1）。
- **UDP 5859 反向建连通道**：独立于 BGP 的控制面，解决双方“谁先连”的碰撞。
- **分层发现替代 BGP-LS 全量倒入**：引导节点 UDP 目录 + 群代表成员表，按需取数，避免群外全量泛洪。
- **现阶段不做周期性节点发现**：keepalive 自通告 + BGP-LS 传递已刷新可达视图；群外可见性是“传播范围契约 / 代表层”问题，不是定时器问题。

---

## §7.5 实现与组内接口 spec 的差异

> 与组内接口设计文档对照本实现。枚举/结构一致的部分可直接对应；下面 3 处是本实现相对 spec 的扩展/差异，对照代码时供参考。

- **一致（逐字相同，放心引用）**：`enum midr_trigger_type`（5 个 trigger）、`enum midr_decision_type`（RECOMMEND/JOIN/LEAVE/SPLIT/CREATE）、`struct midr_cluster_decision`、`struct midr_node_evidence`。

- **(1) TLV 1188 transport-address 是本实现的扩展**：spec 的 Node NLRI 只挂 1185/1187，**无 1188**。本实现新增 1188 承载 transport/loopback 地址，配合 §2.1 的身份-定位解耦（router-id 作键、transport 作建连/探测/展示）。

- **(2) Link 性能 TLV 编码不一致（已核对代码）**：
  - **spec**：delay → 标准 **TLV 1114**、loss → 标准 **TLV 1117**、bw_score → **TLV 1186**。
  - **本实现**（`bgp_ls_nlri.c` ≈2894–2902）：delay + loss + bw_score + seqno **全部打进自定义 TLV 1186**（20B：`midr_delay_us` / `midr_loss_rate` / `midr_bw_score` / seqno）。代码里虽有标准 1114/1117，但那是**标准 BGP-LS**（用 `attr->delay` / `attr->pkt_loss`），**未接 MIDR 指标**。
  - 现状：1186 origination **已接通并实测端到端传播**（PM 探测定时器每轮经 E-1 发出 Link NLRI，对端 RIB 可见 `midrLinkPerf`）；但编码口径与 spec 不符（delay/loss/bw 应拆 1114/1117/1186），对接前需先统一这套编码口径。

- **(3) `struct bgp_midr` 已扩展**：相对 spec 的精简版，本实现多了 `local_capabilities` / `rep_dir`（替 `group_reps`）/ `cl_callback` / `local_transport_addr` + `transport_addr_set` + `shutdown` / `join_in_progress` + `join_phase`（加入阶段，**本次新增**）/ `midr_node_entry.is_adjacent`（邻居标记，**本次新增**）等。

---

## §8 已知限制 / 待办

1. **E-1 的 TLV 1186 Link NLRI 打磨**（origination 本身已接通）：实测已端到端构造/发出 Link NLRI 并跨节点传播（各节点 RIB 互见 `midrLinkPerf`，须用 `... json` 看）。剩余待办：① 编码口径对齐组内 spec（delay→1114 / loss→1117 / bw→1186，见 §7.5(2)）；② 1186 当前携带 PM 合成指标（loss=0、bw=1000 定值、rtt 假数据），待 PM 真实化。
2. **BGP-LS 传播范围契约**：与 ④ 洪泛控制敲定”连通拓扑内是否保证每节点最终收到任意节点的 Node NLRI”。
3. **PM 真实探测**：现为合成指标（`midr_pm_fake_metrics`），替换为真实 UDP 探测 + EWMA RTT / 滑窗丢包 / 带宽分数。PM 异步化后”读指标→建连→通知 CL”须改为 I-5 continuation（§4.2）。
4. **CL 真实算法**：选最优 rep（基于 is_adjacent 邻居链路指标）、入群 ≥5 节点阈值、CREATE/SPLIT 条件。
5. **join 两段”等探齐”异常**：join 两段各自依赖 PM 反馈触发 DONE——一段是 REP_PROBE_DONE（等群代表探测完成），二段是 MEMBER_PROBE_DONE（等成员探测完成）——若某目标节点中途下线，对应的 DONE 可能永不触发。当前靠”探到即推进”跑正常流程，后续做超时/计数兜底。
6. **discovery 阶段 notify 聚合（debounce）**：PM stub 同步触发致每个新邻居各 notify 一次，异步不根治。可选优化：加 debounce timer 批量聚合。
7. **主动/被动下线处理不完善**：节点主动下线（graceful）处理不全；被动下线（失联）似乎尚未处理。
8. **下线后 links 表对应条目未清理**：`on_node_withdraw` / expire 删了 node 但漏了对应 link_entry。
9. **`midr group-id` 改组不重收敛**（已知 bug）：改组后动态会话不与新群建连、也不断旧群。
10. **控制层自动 peering 默认关**（`bgp_midr_ctrl.*`：自动 peering 入口被注释、未启用；本就不在 NDS/PM/CL 设计内）。
11. **UDP 5859 控制通道暂无鉴权**。
12. `bgp_neighbor_store.*` 已搁置、不再维护。

---

## 附：提交说明

本仓库 `TsingHua` 是作者的独立子仓库，专用同步命令 `SYNLS -thu "<说明>"` 推送到**作者自己的** `Tukumij/FRR_TsingHua`——**不是项目组仓库**。把本文档与代码并入**项目组仓库**是另一步手工操作（按项目组的协作流程）。
