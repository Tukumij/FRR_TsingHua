# MIDR 说明与对接文档 v1

> 本文档随 MIDR 源码一并进入项目组仓库，**自包含**——读这一份即可：把它跑起来、知道改了原始 FRR 的哪里、知道哪些函数留待填充。
>
> **首要目标是让整条 workflow 流畅跑起来**。2026-07-18 起 PM（性能测量）与 CL（节点分群）已**真实化**（真实 UDP 探测 + 真实选群/入群判定，cl-test/pm-test 实测全 PASS）——NDS 主链路、收发包、TLV、分层发现、实验拓扑与 PM/CL 主算法**都已能跑**；剩余占位仅 CL 稳态三分支、SPLIT/换届与 I-7 LEAVE 分支（见 §8）。

---

## §0 总览与落地边界

### 0.1 模块地图

MIDR 状态整体挂在 `bgp->midr_info`（`struct bgp_midr`），与 BGP-LS 的 `bgp->ls_info` 平级。模块按 **NDS / PM / CL / E-1** 划分：

```mermaid
flowchart TB
    subgraph MIDR["MIDR（bgp 实例的 midr_info）"]
        NDS["NDS 邻居发现与选择<br/>bgp_midr.c — 节点表 / 全局视图 / 编排 / 定时器"]
        PM["PM 性能测量<br/>bgp_midr_pm.c — 真实 UDP 探测"]
        CL["CL 节点分群<br/>bgp_midr_cl.c — 聚类决策（真算法，稳态分支待补）"]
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

### 0.2 新增文件清单（凡 `bgp_midr*` 都是本项目新增）

| 文件 | 职责 | 现状 |
|------|------|------|
| `bgpd/bgp_midr.{c,h}` | **NDS 核心**：节点表、全局视图、本地身份、keepalive/expire 定时器、新节点加入编排 | 可运行 |
| `bgpd/bgp_midr_pm.{c,h}` | **PM 性能测量**：UDP 探测 / EWMA 等 | **真实探测已落地**（2026-07-18，合成指标已删） |
| `bgpd/bgp_midr_cl.{c,h}` | **CL 节点分群**：聚类决策 | **真算法已落地**（2026-07-18，选群/入群阈值判定；稳态三分支仍 stub） |
| `bgpd/bgp_midr_tlv.{c,h}` | **TLV setter**：只负责“填 `bgp_ls_attr` 字段 + 置 present 位”，**不含 wire 编解码** | 可运行 |
| `bgpd/bgp_midr_ctrl.{c,h}` | **控制层（语义层）**：控制通道消息构造/资格闸门/列表组装/pending 重试 + 按节点表自动建/拆 eBGP 会话（后者不在 NDS/PM/CL 设计内） | 通道可运行；**同群自动建连已启用**（`should_peer` 本群匹配判据门控，`bgp_midr.c:286`；早期无差别入口已删除） |
| `bgpd/bgp_midr_ctrl_tcp.c` | **控制层（TCP 传输层，2026-07-10 增）**：列表交换（REP/MEMBER_LIST）的 TCP 短连接机制——连接生命周期/监听/非阻塞 connect/4B 长度前缀分帧/超时；无独立 .h，接口在 `bgp_midr_ctrl.h` | 可运行 |
| `bgpd/bgp_midr_vty.{c,h}` | **VTY / CLI**：`midr ...` / `show midr ...` 命令 | 可运行 |
| `bgpd/bgp_midr_store.{c,h}` | **MIDR 持久化（SQLite）**：bootstrap 种子表 `midr_bootstrap_seed`，供重启后自举重入（§8.31）。复用 libfrr 统一打开的 bgpd.db，无 sqlite 时空宏静默降级 | 可运行（2026-07-20 由已搁置的 `bgp_neighbor_store.{c,h}` 删死代码 + 改名而来） |

> §7 讲的是**对原始 FRR 文件的改动**，与本清单的“新增文件”互补，合起来是完整改动全貌。

### 0.3 落地边界（已接通 vs 占位）

| 状态 | 内容 |
|------|------|
| ✅ **已接通并运行** | NDS 节点表 + 自通告/老化；BGP-LS 收发包 + MIDR 自定义 TLV；分层发现（引导目录 + 群代表成员表）；**I-3 / I-5 整条流水线**（PM 真实探测 + CL 真实决策，端到端 cl-test/pm-test PASS）；**PM 真实探测**（真实 UDP + EWMA/滑窗丢包/带宽）；**CL 选群/入群真算法**（评分选 rep + 20ms/5%/≥5 阈值 + 60s 热身）；E-1 的 1186 Link NLRI **已端到端发出/传播**（现携带真实探测指标，编码口径待对齐 spec 见 §7.5(2)） |
| ⚠️ **仅占位逻辑** | CL 稳态三分支（CAPABILITY_UPDATE/PERIODIC_SYNC/NODE_CHANGE）；SPLIT/换届判定；**I-7 LEAVE 分支**（整条链四段全断，散账已于 07-23 归拢成 §8 独立条目「LEAVE 全链」） |
| 🔶 **能跑但不完整** | **CREATE 自建群**：判定（CL）与执行侧的清理/置代表位（07-23 补齐）都已实测可用，但建出来的节点此刻**与全网零 BGP-LS 会话**（新群无成员可建连），自我通告泛洪不出去 → 引导节点看不见它 → 新群实际无人能加入。方案已定（CREATE 后与引导节点建一条会话），待实现，见 §8 |
| ❌ **未接通 / 待办** | 详见 §8。（注：三个只读 getter 已实现——`bgp_midr.c:1412/1419/1426`；控制层同群自动建连已启用，均不再是待办） |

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
clab deploy -t containerlab/midr-join.clab.yaml    # 12 节点：分层发现/新节点加入主场景
# 或
clab deploy -t containerlab/topo.clab.yaml         # 3 节点：BGP-LS 基础验证

docker exec -it clab-midr-join-newnode vtysh       # 进某节点
```

进 `vtysh` 后的常用命令：

| 命令 | 作用 |
|------|------|
| `show midr nodes` | 看本节点学到的所有 MIDR 节点（router-id / group-id / 能力 / transport / last-seen） |
| `show midr reps` / `show midr bootstraps` | 按能力位过滤：看群代表 / 引导节点（reps 附本地 rep_dir 段） |
| `show midr neighbors` | 列所有激活了 BGP-LS 的 peer |
| `show midr join` | 看新节点加入流程的进度/状态 |
| `midr session <IP> remote-as <ASN>` / `no midr session <IP>` | 手动造/拆一条 MIDR 会话（旧名 `midr neighbor` 保留为隐藏 ALIAS_DEPRECATED） |
| `midr help [plain]` | MIDR 命令一览（默认彩色，`plain` 走纯文本） |
| `debug bgp midr [discovery]` | 打开 MIDR 大流程 / 分层发现调试频道 |
| `debug bgp linkstate` | 看 BGP-LS 以及 PM/CL 日志（2026-07-18 起为真实探测/决策日志） |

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
    bool is_self;                    /* 接口文档 §2.3 原有的 is_group_rep 已于 07-23 裁撤：
                                        与 capabilities 的 GROUP_REP 位是同一事实的两个真值源、
                                        且全树只写不读（恒 false）。判角色统一用
                                        midr_node_is_group_rep(entry)（bgp_midr.h 内联） */
    bool is_adjacent;                  /* 仅泛洪/仅探测未纳入=false；已决定纳入为邻居=true。
                                           （稳态发现里 should_peer 通过才置 true，探测本身不自动置；
                                           join 第二段一进来即已决定评估整群，learn 时即 true。）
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
    struct in_addr rep_transport;    /* 群代表可达地址（列表交换 + 建连） */
    as_t rep_asn;
};
```

```c
enum midr_join_phase {                   /* 【本次新增】加入流程当前阶段。
                                           仅用于 on_cluster_decision 幂等 guard + show midr join；
                                           REP/MEMBER_PROBE_DONE 由编排层收到列表后挂 60s 热身定时器、
                                           到点必触发（MIDR_JOIN_PROBE_WAIT_SECS，2026-07-18 真 PM 后改），不在此推导。 */
    MIDR_JOIN_IDLE = 0,                 /* 未在加入流程（稳态） */
    MIDR_JOIN_PROBING_REPS,             /* 正在探测群代表 */
    MIDR_JOIN_PROBING_MEMBERS,          /* 正在探测目标群成员 */
};
```

实例结构 `struct bgp_midr`（挂 `bgp->midr_info`）持有：`global_view`、本地身份（`local_group_id` / `local_capabilities` / `local_transport_addr`）、`cl_callback`（CL 注册的 I-3 回调）、`rep_dir`（群代表目录）、各定时器、双传输控制通道（UDP=PEER_REQUEST + TCP 短连接=列表交换，`ctrl_tcp_lsock`/`ctrl_tcp_conns`）、`join_phase`（加入阶段）、`join_in_progress`、`shutdown` 等。`midr_node_entry` 新增 `is_adjacent` 字段（**本次新增**），标记"仅泛洪收到"还是"建立了探测/会话关系"，CL/PM 筛选邻居时用。详见代码

**节点能力位**（`capabilities`，TLV 1187）：`MIDR_CAP_SRV6` / `MIDR_CAP_ROUTING` / `MIDR_CAP_BOOTSTRAP`（引导节点）/ `MIDR_CAP_GROUP_REP`（群代表）。

### 2.3 自定义 TLV 全表

字段与 present 位定义在 `bgp_ls_nlri.h`；**wire 编解码实现在 `bgp_ls_nlri.c`**（编码 / 解码 / parse 分发三处，1186/1187 带 seqno 回退保护）。setter（填字段 + 置位）在 `bgp_midr_tlv.c`。

| TLV | 名称 | 挂哪个 NLRI | 大小 | 内容 | 接通状态 |
|-----|------|-------------|------|------|----------|
| **1185** | group-id | **Node** | 4B | 分群标识 `uint32` | ✅ 收发已通 |
| **1186** | link-performance | **Link** | 20B | delay(4) + loss(4) + bw_score(4) + seqno(8) | ✅ wire codec 就绪，**origination 已接通并实测端到端传播**（各节点 RIB 互见：json 看 `midrLinkPerf`，纯文本属性视图看 `MIDR Perf:`）；2026-07-18 起携带真实探测指标，仅编码口径待对齐 spec（见 §7.5(2)） |
| **1187** | node-capability | **Node** | 12B | caps(4) + seqno(8) | ✅ 收发已通，seqno 防回退 |
| **1188** | transport-address | **Node** | 4B | 节点可达地址（IPv4，实际填 loopback） | ✅ 收发已通；**show 已渲染**（json `midrTransportAddr` / 纯文本 `MIDR Transport:`） |

> **关于 1188**：它的值**就是该节点的 loopback 地址**（语义是“可达传输地址”，配置里用 loopback IP 填）。旧称的 “LoopBack” 指的就是这个 TLV。

---

## §3 核心流程：新节点加入

### 3.1 角色与分层发现

| 角色 | 持有什么 | 做什么 | 怎么配置（角色命令） |
|------|----------|--------|----------------------|
| **引导节点**（bootstrap） | 一份**群代表目录**（07-10 起自动从全网 GROUP_REP 能力位推导；`midr rep group` 手配降为人工覆盖/应急兜底，应答中排前） | 经 **TCP 短连接（列表交换）**回应新节点，告诉它“哪些群、各群代表在哪”；应答有 **BOOTSTRAP 位资格闸门** | `midr role bootstrap`（手配目录项 `midr rep group <N> transport <IP> remote-as <ASN>` 变为可选） |
| **群代表**（group-rep） | 本群**成员表** | 回应新节点索要的成员列表 | `midr role group-rep` |
| **新节点**（newnode） | —（待加入的节点） | 先问引导拿群代表目录、再问群代表拿成员，探测后决定入哪个群（**而非**把整张 BGP-LS 表全量倒过来） | —（无需角色配置） |

### 3.2 加入两段时序

加入分两段——**第一段**：探各个群代表→CL 选出最优群→向该代表要成员列表；**第二段**：成员入表+逐个探测（**只探不连**）→CL 评估是否入群→**入群确认后才通告群号并与成员建连**：

```mermaid
sequenceDiagram
    participant NEW as newnode (NDS)
    participant BOOT as 引导节点 g1a (目录)
    participant PM as 性能测量 PM
    participant CL as 节点分群 CL
    participant REP as 目标群代表
    participant MEM as 本群成员

    Note over NEW: midr bootstrap 10.0.9.1 remote-as 65011
    NEW->>BOOT: REP_LIST_REQ (TCP 5859 短连接)
    BOOT-->>NEW: REP_LIST_RESP（各群代表 transport/ASN + rep_rid 真名栏，协议 v2）

    Note over NEW: === 第一段：探测群代表 → CL 选群 ===
    loop 每个群代表
        NEW->>PM: I-1 启动探测
        PM-->>NEW: I-5 链路指标（真实 UDP 探测）
    end
    NEW->>CL: I-3 全局视图（trigger=REP_PROBE_DONE，60s 热身后）
    Note over CL: 真算法：按 RTT/loss/bw 评分选最优代表
    CL-->>NEW: I-7 RECOMMEND（推荐群 X 的代表）

    NEW->>NEW: join_phase = PROBING_MEMBERS
    NEW->>REP: MEMBER_LIST_REQ（group X）
    REP-->>NEW: MEMBER_LIST_RESP（本群成员，含代表）

    Note over NEW: === 第二段：成员入表/探测 → CL 评估入群（只探不连）===
    loop 每个成员
        NEW->>NEW: 灌入 global_view（is_adjacent=1）+ I-1 启动探测
    end
    NEW->>CL: I-3 全局视图（trigger=MEMBER_PROBE_DONE，60s 热身后）
    Note over CL: 真算法：好链路≥5（RTT<20ms/loss<5%）则 JOIN 否则 CREATE
    CL-->>NEW: I-7 JOIN group=X
    NEW->>NEW: 入群后才通告群号（TLV1185 = group X，group-id 0→X re-originated）
    loop 每个成员（含代表）
        NEW->>MEM: connect_group：midr_ctrl_connect + PEER_REQUEST
        MEM-->>NEW: 反向回连 → 多跳 eBGP/BGP-LS Established
    end
    NEW->>NEW: join_phase = IDLE（回稳态）
```

高层视角（四步主线）不变：

```mermaid
flowchart LR
    A["要群代表名单<br/>经引导节点 (TCP 短连接)"] --> B["选群<br/>两段探测 + CL 决策"]
    B --> C["要群成员名单<br/>向目标群代表 (TCP 短连接)"]
    C --> D["建连<br/>向本群成员(含代表)"]
```

---

## §4 模块调用与对接接缝（给 PM / CL / 大模块 owner）

### 4.1 模块调用图

```mermaid
graph LR
    subgraph S1["Stage1 邻居关系构建"]
        NDS["NDS 邻居发现与选择<br/>（节点表/全局视图/编排）"]
        PM["PM 性能测量<br/>（真实 UDP 探测）"]
        CL["CL 节点分群<br/>（真算法：选代表+入群判定）"]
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
- **现状（2026-07-18 已真实化）**：`midr_pm_fake_metrics()` 合成指标已删，`midr_pm_probe_timer()` 现走真实 UDP 探测 + EWMA RTT / 滑窗丢包 / 带宽分数并经 I-5 回灌；pm-test 三轮实测 PASS。下文「关于异步」等填充指南保留作接缝参考。

**`add_target` 的调用来源**：有三处——发现阶段决定探测时、join 第一段（探群代表）、join 第二段（探群成员）。PM 只管”给我一个地址，告诉我指标”，不关心这个地址是代表还是成员。**REP_PROBE_DONE / MEMBER_PROBE_DONE 不在 I-5 回灌时由 NDS 推导，而是由编排层收到列表后挂一个 60s 热身定时器、到点由定时器回调显式 `notify_cl` 发出**（`MIDR_JOIN_PROBE_WAIT_SECS`，rep 侧 `t_rep_probe_done` / member 侧 `t_member_probe_done`；2026-07-18 真 PM 后改为固定热身窗，不再是"探完一整批"）；`on_link_update`(I-5) 只更新 link_entry + E-1、不掺 trigger 判断。`join_phase` 仅用于 `on_cluster_decision` 幂等 guard + `show midr join`。

**稳态周期探测**：由每个 I-1 目标各自的 `midr_pm_probe_timer_fn`（probe_ctx 内 `t_probe`，1s 一轮）驱动并经 I-5 回灌；另有 `midr_pm_probe_timer`（`midr_pm_init` 挂起，10s 一轮）作兜底扫描——只对"已建连但未经 I-1 注册"的邻居推最小 UP 更新保活 link entry（跳过已有 probe_ctx 的节点，本身不发探测包）。

> **关于异步（2026-07-18 已真实化，本段存档）**：曾经发现反应链是同步的——`midr_pm_add_target()`（stub）同步把 I-5 结果回灌。真实 UDP 探测落地后已改为异步：指标要等探测往返才回来，“读指标→决定建连→通知 CL”已移到 I-5 回调的延续里（60s 热身定时器到点触发 PROBE_DONE）。合成指标 `midr_pm_fake_metrics` 已删。

### 4.3 CL —— 实现文件 `bgp_midr_cl.c` + I-3 接缝（含 `midr_nds_notify_cl` 归属）

I-3 是**一对**，归属要分清，别写重：

- **NDS 侧（由 NDS 提供）**：`midr_nds_notify_cl(bgp, trigger)` 是 **NDS 的“发送端”**，决定“何时推、推什么”。它在节点表事件（增删/能力变更/过期）、周期同步定时器、以及 join 编排“探完一批 rep/member”等处被调用，内部触发 `mi->cl_callback(bgp, trigger, gv)`。
- **CL 侧（需要填充）**：注册进 `cl_callback` 的回调 `midr_cl_on_global_view(bgp, trigger, gv)` 是**“接收端”**，是 CL 真正的入口。

> 一句话边界：**`midr_nds_notify_cl` 是 NDS 端的“发”，回调 `midr_cl_on_global_view` 是 CL 端的“收”。** `notify_cl` 由 NDS 提供，不需要在 CL 侧实现。

回调拿到全局视图，再按 `trigger`（“为什么叫我”）`switch` 分支处理——这就是所谓“按 trigger 分支”：

| trigger | 含义 | 当前行为（2026-07-18 更新） |
|---------|------|----------|
| `REP_PROBE_DONE` | 群代表探测完成 | ✅ 真算法：按 RTT/loss/bw 链路指标评分选最优代表 → 回 I-7 RECOMMEND（无任何代表探到数据时直接 CREATE 新群，`bgp_midr_cl.c:199-205`） |
| `MEMBER_PROBE_DONE` | 目标群成员探测完成 | ✅ 真算法：好链路（RTT<20ms/loss<5%）≥5 则 JOIN、否则 CREATE → 回 I-7 |
| `CAPABILITY_UPDATE` | 收到 TLV 1187 能力更新 | 仅日志（stub，待 CL owner） |
| `PERIODIC_SYNC` | 周期同步定时器 | 仅日志（stub，稳态留群体检待 CL owner，注释已写明意图） |
| `NODE_CHANGE` | 节点加入/离开/失效 | 仅日志（stub，待 CL owner） |

**已填充（2026-07-18 队友交付）**：入口 `midr_cl_on_global_view`（`bgp_midr_cl.c`）两个主判定点已真实化，下述为其算法描述：

1. **REP_PROBE_DONE → 选最优 rep**：基于 `is_adjacent` 邻居到各代表的链路指标（delay/loss/bw）综合评分，选性能最好的代表，填 `MIDR_DECISION_RECOMMEND`。
2. **MEMBER_PROBE_DONE → 入群/建群判定**：好链路（长期 RTT<20ms、loss<5%）≥5 条则 JOIN，否则 CREATE 自建（60s 热身窗，rtt=0 视为未探到不计好链路），填 `JOIN` 或 `CREATE`。

判定结果填 `struct midr_cluster_decision`，调 `midr_nds_on_cluster_decision` 回灌。**仍待 CL owner**：稳态三分支、SPLIT/换届、次优代表回退。

### 4.4 BGP-LS 调用关系

- **发包出口**：`bgp_ls_originate_bgp_node()`（`bgp_ls.c`）—— keepalive 与能力/组变更时重发本地 Node NLRI，经 `midr_tlv_set_*` 读 `bgp->midr_info` 填 TLV **1185 / 1187 / 1188**。
- **收包入口**：`midr_nds_on_node_nlri()`（远端 Node NLRI 进节点表）/ `midr_nds_on_node_withdraw()`（撤销即删表）。
- on_update / on_withdraw 总体关系：BGP-LS NLRI 解析路径 → 上述收包入口 → 改全局视图 → 触发 `midr_nds_notify_cl`（I-3）。

### 4.5 给 ④ 洪泛控制等其他模块的对接点

其他组（如 Stage-2 / ④ 洪泛控制）关心的是 **NDS 的输出**，不是内部 I-x：

- **全局视图只读访问**：三个 getter 已可用（声明于 `bgp_midr.h:521-528`）—— `midr_get_global_view(bgp)` 返回全局视图指针；`midr_local_group_id(bgp)` 查本节点群号；`midr_node_group_id(bgp, node_id, &out)` 按 node_id 查某节点的群号。

---

## §5 实现机制（连接 / 通知 / 获取）

### 5.1 自通告与老化

- **自通告（keepalive）**：每 **5s**（`MIDR_KEEPALIVE_INTERVAL`）重发本地 Node NLRI，刷新各节点对本节点的可达视图。封装在 `midr_propagate_self()`，是所有“本地自通告”的统一出口——收编自通告、新节点发现反应链、能力/组变更都经它重发（`shutdown` 时抑制）。
- **老化（expire）**：每 **5s**（`MIDR_EXPIRE_CHECK_INTERVAL`）扫描，超过 **15s**（`MIDR_NODE_EXPIRE_TIME`）没收到 keepalive 的节点判失效并移除（触发 `NODE_CHANGE`）。

### 5.2 事件如何通知

I-3 / I-5 整条通知链路是通的，数据/决策自 2026-07-18 起为真实探测/判定（仅 CL 稳态分支仍占位，见 §0.3）。

| 事件来源 | 触发什么 | 通路 |
|----------|----------|------|
| 节点表变更（新增/撤销/过期/能力变更） | `midr_nds_notify_cl(NODE_CHANGE)` | I-3 |
| join 收到 rep / member 列表后 60s 热身到点 | 编排层定时器回调显式 `notify_cl(REP_/MEMBER_PROBE_DONE)`（每段一次） | I-3 |
| 周期同步定时器（30s） | `midr_nds_notify_cl(PERIODIC_SYNC)` | I-3 |

> **`on_link_update`(I-5) 的 notify 策略（2026-07-23 去抖落地后更新）**：I-5 每秒都被 PM 回灌，但**只在"指标真变化 ∧ 处于稳态"时**发一条 `NODE_CHANGE`——RTT 高频微小抖动不值得惊动 CL 重新分群，故经 §8「PM 指标变化门控」的判断（比较基准=上次发出的快照，阈值见 `bgp_midr.h` 的 `MIDR_DEBOUNCE_*`）过滤；**周期兜底重发那一档不发通知**（那是保传播、不是链路变了，通知了等于喂假事件）；**join 期一律不发**（指标正从 0 爬坡，每步都"显著"，且编排层本就有 PROBE_DONE）。join 期的 PROBE_DONE 仍由编排层"探完一批"后显式发。**给 CL owner 的对接要点**：稳态下你们除了原有的节点增删 NODE_CHANGE 与 30s PERIODIC_SYNC，现在还会收到"某条链路质量显著变化"这一路 NODE_CHANGE（改前完全没有这路事件，链路突变只能等 30s 例行检查自己翻表发现）。详见决策 `docs/decisions/midr-i5-debounce.md`。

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
- **TCP 5859 列表交换通道**（2026-07-10 迁入，与 UDP 同号并存——两协议端口空间独立无冲突）：REP_LIST / MEMBER_LIST 请求-响应走 TCP 短连接（连上→请求→响应→立即关），客户端 socket 绑源 transport 保证多跳回程。传输层 `bgp_midr_ctrl_tcp.c`。

> **⚠️ 部署契约：transport /32 双向路由必须互通。** MIDR 的建连（多跳 eBGP）、PM 探测（UDP）、反向 PEER_REQUEST（UDP）、列表交换（TCP 短连接）全部以对端 **transport 地址**（loopback）寻址，因此**每个节点到其余各节点 transport /32 的双向可达是硬前提**——最小充分集仅 transport 网段（`10.99.0.0/24`），群内/群间链路 /30 无需全网扩散。实验拓扑里这份可达性由 `redistribute connected` 兼职 IGP 提供（见 §6.4 的静态路由破环）。**违约是静默失败**：UDP 变黑洞、TCP（多跳 eBGP 与列表交换皆）连不上不报因，而 BGP-LS 泛洪不依赖 ipv4 单播路由、节点表照样学全——“看得见、够不着”。排查手段（本轮 D 补齐）：`show midr neighbors` 卡 Active 的会话标 `(no route)`、`show midr join` 列未应答请求带 `[no BGP route]`、控制请求重试放弃出常开 `zlog_warn`（迁 TCP 后放弃总时长分两档：黑洞/宕机 ~30s、主动拒绝 ~15s）。生产部署须由真实 IGP/underlay 保证这份 transport 互通。

### 5.4 如何从对方获取信息

三条途径互补：① BGP-LS 把 Node NLRI（含 1185/1187/1188）随 BGP Update 传播；② 新节点经 TCP 短连接向引导节点要**群代表目录**（目录 = 手配排前 + 全网 GROUP_REP 位推导合并，07-10 任务甲，见 §8）；③ 同样经 TCP 短连接向群代表要**成员表**（列表交换 2026-07-10 已迁 TCP，见 §8）。新节点据此构建全局视图，而非全量倒入 BGP-LS。

---

## §6 实验拓扑与跑实验

### 6.1 命名与参数规范（拓扑相关）

`midr-join.clab.yaml`（12 节点）里所有节点名、地址、ASN 都不是随手取的，而是按统一规律派生——读懂这套规律即可推算/复现任意节点，也便于改拓扑时保持一致。

**枢纽：节点编号 NN**

> 每个节点有个两位编号 **NN = 群号 × 10 + 角色序**（角色 a=1 / b=2 / c=3 / d=4 / e=5）；特殊的 `newnode` 取 **99**。群 1 现有五台 g1a–g1e（真 CL "好链路 ≥5 条才 JOIN"判据要求群内成员足够多）。
> 下面所有身份、地址、ASN 都由 NN 派生。

**命名 / 参数派生规律**

| 项目 | 规律 | 例（g2b，NN=22） |
|------|------|------------------|
| 节点名 / hostname | `g<群><角色字母>`（角色字母 a/b/c）；特殊节点 `newnode` | g2b |
| clab 容器名 | `clab-<拓扑名>-<节点名>` = `clab-midr-join-<节点名>` | clab-midr-join-g2b |
| ASN | `650NN` | 65022 |
| router-id（身份） | `10.0.0.NN` | 10.0.0.22 |
| transport-address / loopback（定位） | `10.99.0.NN/32`，**lo 接口地址 == transport-address** | 10.99.0.22 |
| group-id | = 群号 G；`newnode` 加入前不配（动态选群） | 2 |
| 角色 | 每群 **a 节点 = 群代表（group-rep）**；**g1a 额外兼引导（bootstrap）**；其余普通成员 | member |

> **群 1 扩到五台**（g1a–g1e）：07-21 判据适配真 CL 后，"好链路 ≥5 条才 JOIN"要求目标群成员足够多，故群 1 加了 g1d/g1e；群 2/3 仍各 3 台（作对照，newnode 探它们达不到阈值）。

> 身份（router-id）与定位（transport-address）为何分开，见 §2.1。

**全节点对照表**

| 节点 | ASN | router-id | transport / lo | group | 角色 |
|------|-----|-----------|----------------|-------|------|
| g1a | 65011 | 10.0.0.11 | 10.99.0.11 | 1 | bootstrap + group-rep |
| g1b | 65012 | 10.0.0.12 | 10.99.0.12 | 1 | member |
| g1c | 65013 | 10.0.0.13 | 10.99.0.13 | 1 | member |
| g1d | 65014 | 10.0.0.14 | 10.99.0.14 | 1 | member |
| g1e | 65015 | 10.0.0.15 | 10.99.0.15 | 1 | member |
| g2a | 65021 | 10.0.0.21 | 10.99.0.21 | 2 | group-rep（netem +25ms） |
| g2b | 65022 | 10.0.0.22 | 10.99.0.22 | 2 | member |
| g2c | 65023 | 10.0.0.23 | 10.99.0.23 | 2 | member |
| g3a | 65031 | 10.0.0.31 | 10.99.0.31 | 3 | group-rep（netem +45ms） |
| g3b | 65032 | 10.0.0.32 | 10.99.0.32 | 3 | member |
| g3c | 65033 | 10.0.0.33 | 10.99.0.33 | 3 | member |
| newnode | 65099 | 10.0.0.99 | 10.99.0.99 | （加入后定） | 新节点 |

**接口 / 链路地址规范（点对点 /30，三类网段）**

| 链路类型 | 网段规律 | 端点分配 | 实例 |
|----------|----------|----------|------|
| 群内骨干链路 | `10.<G>.<k>.0/30`（G=群号；k=链路序：a–b=1，b–c=2，群 1 续 c–d=3、d–e=4） | 上游节点 .1 / 下游节点 .2 | g1b–g1c = 10.1.2.0/30（g1b .1，g1c .2）；g1d–g1e = 10.1.4.0/30 |
| 群间互联（g1a 中枢 ↔ 各群代表） | `10.0.1<G>.0/30` | g1a 端 .1 / 对端代表 .2 | g1a–g3a = 10.0.13.0/30（g1a .1，g3a .2） |
| 引导链路（g1a ↔ newnode） | `10.0.9.0/30` | g1a .1 / newnode .2 | 10.0.9.0/30（g1a 10.0.9.1，newnode 10.0.9.2） |

**地址块总览**

| 网段 | 用途 |
|------|------|
| `10.0.0.0/24` | router-id（身份）空间，`10.0.0.NN` |
| `10.99.0.0/24` | transport-address / loopback（定位）空间，`10.99.0.NN/32` |
| `10.<G>.<k>.0/30` | 群内骨干 P2P 链路 |
| `10.0.1<G>.0/30` | 群间互联（代表 ↔ g1a）P2P 链路 |
| `10.0.9.0/30` | 引导链路（g1a ↔ newnode） |
| ASN `650NN` | 均落在私有 ASN 段 64512–65534 |

**预置静态路由**

- `newnode`：`ip route 10.99.0.0/24 10.0.9.1` —— 建任何会话前即可经 g1a 触达整个 loopback 网段。
- `g1a`：`ip route 10.99.0.99/32 10.0.9.2` —— 反向回到 newnode 的 loopback。
- 为什么需要，见 §6.4（先有鸡还是先有蛋：loopback 可达性 vs BGP 会话）。

> `ansible-inventory.yml` / `nornir-simple-inventory.yml` / `topology-data.json` 沿用同一套节点名与地址；改拓扑时按本节规律同步。

### 6.2 两套拓扑

**3 节点** `topo.clab.yaml`（BGP-LS 基础验证）：

```mermaid
graph TD
    R1["router1<br/>address-family link-state<br/>+ distribute bgp-fabric-link-state"]
    R2["router2"]
    R3["router3"]
    R1 ---|"eth1 — eth1"| R2
    R1 ---|"eth2 — eth1"| R3
```

**12 节点** `midr-join.clab.yaml`（分层发现 / 新节点加入主场景）：群 1 五台（g1a–g1e，满足真 CL "好链路 ≥5 条才 JOIN"）、群 2 / 群 3 各 3 节点 + `newnode`，`g1a` 既是引导又是群1代表；g2a / g3a 分别挂 netem +25ms / +45ms 使 RECOMMEND 确定选群 1：

```mermaid
graph TD
    subgraph G1["群1 group-id=1（五台，满足 ≥5 好链路）"]
        g1a["g1a（引导节点+群1代表）<br/>AS65011 / RID 10.0.0.11 / lo 10.99.0.11"]
        g1b["g1b<br/>AS65012 / RID 10.0.0.12"]
        g1c["g1c<br/>AS65013 / RID 10.0.0.13"]
        g1d["g1d<br/>AS65014 / RID 10.0.0.14"]
        g1e["g1e<br/>AS65015 / RID 10.0.0.15"]
    end
    subgraph G2["群2 group-id=2"]
        g2a["g2a（群2代表, netem +25ms）<br/>AS65021 / lo 10.99.0.21"]
        g2b["g2b"]
        g2c["g2c"]
    end
    subgraph G3["群3 group-id=3"]
        g3a["g3a（群3代表, netem +45ms）<br/>AS65031 / lo 10.99.0.31"]
        g3b["g3b"]
        g3c["g3c"]
    end
    NEW["newnode（新节点）<br/>AS65099 / RID 10.0.0.99 / lo 10.99.0.99"]
    g1a ---|"10.0.12.0/30"| g2a
    g1a ---|"10.0.13.0/30"| g3a
    g1a ---|"10.1.1.0/30"| g1b
    g1b ---|"10.1.2.0/30"| g1c
    g1c ---|"10.1.3.0/30"| g1d
    g1d ---|"10.1.4.0/30"| g1e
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

**目录结构（配置在哪、改哪）**

```text
containerlab/
├─ topo.clab.yaml          # 拓扑定义①：3 节点（谁连谁 / 节点清单）
├─ midr-join.clab.yaml     # 拓扑定义②：12 节点（分层发现 / 新节点加入）
├─ 部署手册.md             # 拓扑②的零基础部署一条龙（编译/cp/触发/判读/坑）
├─ configs/                # 拓扑① 的节点配置（router1~3，结构同下）
├─ configs-midr/           # 拓扑② 的节点配置（g1a~g1e + g2a~g3c + newnode）
│   └─ newnode/            #   每个节点一个目录，内含两个文件（以 newnode 为例）：
│        ├─ frr.conf       #     ← 节点路由配置：接口IP / BGP / MIDR 命令（改/看就改这个）
│        └─ daemons        #     ← 开哪些 FRR 守护进程（newnode：bgpd/zebra/staticd=yes，其余 no）
├─ logs-midr/              # 拓扑② 各节点日志目录（yaml bind 进容器，节点内 log file 写到这）
├─ clab-bgp-test/          # deploy 自动生成（拓扑① 运行产物，别手改）
└─ clab-midr-join/         # deploy 自动生成（拓扑② 运行产物，别手改）
```

- **改节点**（IP / BGP / MIDR 命令）→ 改 `configs[-midr]/<节点>/frr.conf`，再 `clab deploy` 生效。
- **改拓扑**（加减节点 / 改连线）→ 改对应的 `*.clab.yaml`。

### 6.3 命令含义（以 `newnode` 与 `g1a` 为例）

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

> ⚠ **回归流程中 `midr bootstrap` 这行实际在 `frr.conf` 里是注释掉的**（`configs-midr/newnode/frr.conf:25`），改为部署完成后手动 vtysh 下发——否则容器一起就自举加入，会抢在拓扑就绪/其它节点收敛之前（也会与 §8.31 种子自举抢跑）。触发时机与命令见 `docs/midr-clab-regression.md`。此处样例保留启用形态便于理解语义。

**`g1a`（`configs-midr/g1a/frr.conf`，完整配置 + 逐行注释）**——引导节点 + 群1代表。每条命令的含义见块内注释：

```ini
frr version 10.7.0-dev           # 生成此配置的 FRR 版本，纯元信息，不影响行为
frr defaults traditional         # 选 "traditional" 默认值档位（决定一批未显式项的隐含默认）
hostname g1a                     # 设备主机名，影响 vtysh 提示符；这里即节点名
!                                # '!' 开头整行是注释/分隔，全文用它隔段
! ===== 接口与地址（身份/定位/链路三类地址都在这）=====
interface eth1
 ip address 10.0.12.1/30         # 群间互联 g1a↔g2a，g1a 占 .1（对端 g2a = 10.0.12.2）
!
interface eth2
 ip address 10.0.13.1/30         # 群间互联 g1a↔g3a，g1a 占 .1（对端 g3a = 10.0.13.2）
!
interface eth3
 ip address 10.1.1.1/30          # 群内骨干 g1a↔g1b，g1a 占 .1（对端 g1b = 10.1.1.2）
!
interface eth4
 ip address 10.0.9.1/30          # 引导链路 g1a↔newnode，新节点经此向 g1a 发起加入
!
interface lo
 ip address 10.99.0.11/32        # 环回口 = g1a 的 transport-address（定位/可达地址），跨节点建连/探测都用它
!
! ===== BGP 进程主体 =====
router bgp 65011                 # 启动 BGP，本地 AS=65011（每个 MIDR 节点一个独立 AS，跑 eBGP）
 bgp router-id 10.0.0.11         # 路由器 ID = g1a 的“身份”，也是 MIDR 节点表哈希键（与 transport 解耦，见 §2.1）
 no bgp ebgp-requires-policy     # 关掉“eBGP 必须配进出策略才放行路由”（RFC 8212）；实验省去 route-map
 midr transport-address 10.99.0.11   # 【MIDR】声明本节点传输地址=lo，会编进 Node NLRI 的 TLV 1188
 neighbor 10.0.12.2 remote-as 65021  # BGP 邻居 g2a（经 eth1 直连建 eBGP）
 neighbor 10.0.13.2 remote-as 65031  # BGP 邻居 g3a（经 eth2）
 neighbor 10.1.1.2 remote-as 65012   # BGP 邻居 g1b（经 eth3）；这三个都用“接口地址”配的静态邻居
 !
 ! ===== 地址族 1：IPv4 单播（打通底层可达性）=====
 address-family ipv4 unicast
  redistribute connected         # 把直连路由（含 lo 的 10.99.0.11/32）注入 BGP，别人才学得到到本节点 loopback 的路由
  redistribute static            # 把静态路由（下方 ip route）也注入 BGP
 exit-address-family
 !
 ! ===== 地址族 2：link-state（BGP-LS 承载层，MIDR 靠它传 NLRI）=====
 address-family link-state link-state  # 进入 BGP-LS 地址族（本项目新增 AFI/SAFI=4/8）；Node/Link NLRI 走这里
  distribute bgp-fabric-link-state     # 启用 BGP-LS 分发（产生/转发 link-state NLRI），MIDR 收发包总开关
  neighbor 10.0.12.2 activate          # 在 g2a 上激活 BGP-LS（只有 activate 了才交换 link-state NLRI）
  neighbor 10.0.13.2 activate          # 在 g3a 上激活
  neighbor 10.1.1.2 activate           # 在 g1b 上激活；activate 与否也是 `show midr neighbors` 判定“是不是 MIDR 会话”的依据
 exit-address-family
 !
 ! ===== MIDR 角色与引导目录（g1a 的特殊身份）=====
 midr group-id 1                 # 【MIDR】本节点属群 1，编进 Node NLRI 的 TLV 1185
 midr role bootstrap             # 【MIDR】引导节点：答 REP_LIST_REQ 的资格闸门（能力位 BOOTSTRAP→TLV 1187）；目录既可自动从全网 GROUP_REP 位推导，也可手配覆盖
 midr role group-rep             # 【MIDR】群代表：持本群成员表，回应 MEMBER_LIST_REQ（能力位 GROUP_REP→TLV 1187）
! 12 节点回归里三条 rep 目录是【启用】的，且刻意按 群3→群2→群1 排序（应答中排前生效）：
! 首条=最慢的群 3（netem +45ms），用来暴露"取首条"退化——若 CL 真按指标评分，就不会选中排在最前的群 3。
 midr rep group 3 transport 10.99.0.31 remote-as 65031
 midr rep group 2 transport 10.99.0.21 remote-as 65021
 midr rep group 1 transport 10.99.0.11 remote-as 65011
!
! ===== 静态路由 =====
ip route 10.99.0.99/32 10.0.9.2  # 到 newnode loopback 的静态路由，下一跳=newnode eth1；破解“先有鸡先有蛋”（见 §6.4）
!
```

### 6.4 引导节点为什么要配静态路由

**因为存在“先有鸡还是先有蛋”**：新节点要加入，得先能**到达各节点的 loopback（transport-address）**去建 eBGP / UDP 探测；但 loopback 的可达性正常是靠 BGP 学来的，而 BGP 会话又还没建。所以在引导链路上**预置静态路由**把这个环打开：

- `newnode`：`ip route 10.99.0.0/24 10.0.9.1` —— 让它在建任何会话前就能经 g1a 触达整个 loopback 网段。
- `g1a`：`ip route 10.99.0.99/32 10.0.9.2` —— 反向，让引导节点能回到 newnode 的 loopback。

> **部署顺序坑**：群内骨干（g1a–g3c）应先起、BGP-LS/MIDR 收敛后，再起 `newnode`；否则 newnode 问引导要目录时，引导自己的群代表/成员视图还没建好，会拿到空表。

### 6.5 完整跑一遍

```bash
clab deploy -t containerlab/midr-join.clab.yaml
docker exec -it clab-midr-join-newnode vtysh -c "show midr nodes"     # 看是否学到 11 个群节点（群1 五 + 群2/3 各三）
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
| `bgpd/bgpd.h` | ① `struct bgp` 内加 `struct bgp_midr *midr_info`；② 新增会话级 flag `PEER_FLAG_MIDR_OVERLAY`（**`peer->flags` 块 bit 51**，07-22 ⑦ 增） | ① 挂载 MIDR 状态；② 标记"这条 peer 是 MIDR 自建的 overlay 会话"，供四处归属守卫认人（只由整形 helper `midr_nds_ctrl_setup_overlay_peer` 置）。⚠ **必须放 `peer->flags` 块**：bgpd.h 里 `PEER_FLAG_` 有两套独立位空间（`peer->flags` ≈1790 起 / `peer->af_flags` ≈1897 起），初版误定义进 af_flags 块 bit 37 却在 `peer->flags` 上读写，撞上该块的 `PEER_FLAG_CAPABILITY_FQDN`（默认置 1）导致判据恒真、守卫失效 |
| `bgpd/bgp_ls.c` | 收包路径调 `midr_nds_on_node_nlri()` / `on_node_withdraw()`（≈772–786）；`bgp_ls_originate_bgp_node()` 内填 TLV 1185/1187/1188 + `midr_nds_local_node_update()`（≈1001–1026）；`bgp_ls_originate_bgp_link()` 加 `ls_attr` 形参 | 收发包接进 MIDR 节点表 |
| `bgpd/bgp_ls.h` | 新增 `bgp_ls_withdraw_bgp_node()` 声明（≈108）；`bgp_ls_originate_bgp_link()` 签名加 `struct bgp_ls_attr *ls_attr`（≈119） | 优雅下线 withdraw + E-1 originate 传 attr |
| `bgpd/bgp_ls_nlri.{c,h}` | 新增 `bgp_ls_attr` 的 `midr_*` 字段 + present 位；TLV 1185/1186/1187/1188 的 wire 编解码 | 自定义 TLV 落到线缆 |
| `bgpd/bgp_debug.{c,h}` | 新增 `debug bgp midr [discovery]` 调试频道 | MIDR 日志归口 |
| `bgpd/bgp_fsm.c` | `bgp_ls_originate_bgp_link()` 调用同步加 `NULL`（≈2980） | 上面签名变更的连带 |
| `bgpd/bgp_vty.c` | ① BGP-LS 拓扑导出**延迟到 keepalive 定时器**（避免 frr.conf 加载 / VTY 同步导出深调用链爆栈，≈20500）；② 4 处 `bgp_ls_originate_bgp_link()` 调用加 `NULL`（≈20579–20679） | 防爆栈 + 签名连带 |
| `bgpd/subdir.am` | 登记全部 `bgp_midr*.{c,h}` 进 `*_SOURCES` / `noinst_HEADERS`——含 `bgp_midr_ctrl_tcp.c`（2026-07-10 增，列表交换 TCP 传输层，无独立 .h）与 `bgp_midr_store.{c,h}`（2026-07-20，原 `bgp_neighbor_store.*` 改名，旧登记行已删）；`LDADD` 追加 `$(SQLITE3_LIBS)` | 新文件参与编译 + 持久化层链接 sqlite3 |
| `lib/zebra.h` | 新增 `AFI_BGP_LS = 4`（≈170）、`SAFI_BGP_LS = 8`（≈186） | BGP-LS 地址族（承载层所需）。**属 BGP-LS 基础层（非 MIDR 原创）**，组仓库 `midr`/`bgp_ls` 分支已含；NDS 上传的 delta 只是叠加其上的 MIDR 钩子 |

> **`bgp_ls_originate_bgp_link()` 加 `ls_attr` 参数是个跨文件主题**：定义在 `bgp_ls.c`/声明在 `bgp_ls.h`，调用点遍布 `bgp_fsm.c`、`bgp_vty.c`，故这几处都被连带修改。

### 7.2 (b) 附带修复（与 MIDR 功能无关，列在这里方便合并时了解）

- **`bgpd/bgp_zebra.c`（共 4 处：≈528 / 1608 / 1815 / 4797）**：把 `struct zapi_route api` 由栈上改为 **`static`**。原因：`MULTIPATH_NUM=64` 时 `zapi_route` 可超过 50KB，在这些很浅的 `zclient_read` / 事件回调里**会爆栈**（仿照 `bgp_zebra_announce_actual`）；事件循环单线程，无重入风险。**与 MIDR 无关的稳定性修复。**
- **transport 串号修复**（`bgpd/bgp_ls_nlri.c`：attr 比较 ≈556–561、哈希 ≈1560–1561）：把 `midr_transport_addr` 纳入 `bgp_ls_attr` 的比较与哈希。
  - **为什么补**：`bgp_ls_attr` 会被哈希 + intern 去重。两条**仅 transport-address 不同**的 Node NLRI，若 cmp/hash 都不含 transport，会被判为相等 → **intern 成同一个 `struct attr`** → 只保留一个 transport → 多个节点打包进同一条 → **跨节点 transport 串号**。把 transport 纳入比较 + 哈希后，二者才保持区分。

### 7.3 内联设计取舍（决策记录不随本文档上传，故在此摘要）

- **router-id 作键、transport-address 作建连/探测/展示**：身份与定位解耦，地址可变而身份不变；且 WITHDRAW 只有 NLRI，键必须用 router-id（见 §2.1）。
- **5859 双传输控制通道**：独立于 BGP 的控制面——UDP 承载 PEER_REQUEST（解决双方“谁先连”的碰撞），TCP 短连接承载列表交换（2026-07-10 迁入，见 `docs/decisions/midr-preexchange-transport-udp-vs-tcp.md`）。
- **分层发现替代 BGP-LS 全量倒入**：引导节点目录 + 群代表成员表（TCP 短连接列表交换），按需取数，避免群外全量泛洪。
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

> **本轮（2026-07-04）清仓分拣**：趁与第二组接口移交待其回复的间隙，清掉不依赖对方回复、也不依赖 PM/CL 真实化的项。四类标注：**✅ 本轮完成**（links 清理 / 1188 渲染 / underlay 可达性明示）；**⏸ 冻结·等第二组**（凡随 Link NLRI origination 移交而失去意义的编码类项，谈崩才恢复；依据 `docs/decisions/midr-group2-topology-interface-review.md` 与《第二组接口文档反馈v1》）；**⏳ 等 PM/CL 真实化**；**⏭ 下一轮**（~~改组重收敛 B~~【07-17 完成】/ ~~碰撞消除 C~~【07-13 撤销】/ 配置写回 F，设计已成稿）。🤔 **疑惑**（感觉可以做又感觉得等真实化）。**❓没看懂**。→ **07-13 批注答疑轮**：🤔/❓ 各条已逐条裁决/解释（各条尾部「判定（07-13）」行），标记随之移除；本轮另做 725+728 合并、735 拆 genesis、737 未来项拆条、721 复开等重组，只重组不删事实。

- [ ] ⏸ **E-1 的 TLV 1186 Link NLRI 打磨**（origination 本身已接通）：实测已端到端构造/发出 Link NLRI 并跨节点传播（各节点 RIB 互见：json 看 `midrLinkPerf`，纯文本属性视图看 `MIDR Perf:`）。**本轮冻结**：Link NLRI 的 origination 与 TLV 编码将随接口移交第二组（反馈条 4：接口直接带 rtt/loss/bw+seqno 三元指标、由对方编码），我方再拆 1114/1117/1186 属白做——谈崩（移交不成、收包钩子留我侧）才恢复。剩余口径对齐（delay→1114 / loss→1117 / bw→1186，见 §7.5(2)）与 ① 1186 合成指标（loss=0、bw=1000、rtt 假数据）→ PM 真实化 一并随移交结论/PM 落地处理。**07-18 注**：PM 真实化已落地，1186 携带的已是真实探测指标——「① 合成指标」半条自然了结；本条剩余仅编码口径对齐，维持 ⏸ 等移交结论。
- [x] **BGP-LS 传播范围契约**：与 ④ 洪泛控制敲定”连通拓扑内是否保证每节点最终收到任意节点的 Node NLRI”。**08-05 补记（不重开，只记结论）**：契约已定"群内细节 + 全局骨架"（Membership 全局 / 群间 Link 全局 / 群内 Link 仅群内 / Group Prefix 摘要全局）；查证其实现 = 传播层**不按邻居群号过滤**、"仅群内"靠收方 lsdb 判 usable ⇒ 全局 NLRI 对 group-0 邻居（引导）照发高置信成立（骨干中转的前提，对接口头终确认）；契约管"传多远"不管"连没连"，连通性归我方（见「群间保底连接」条）。
- [x] ~~**跨群联络的规模上限 K（我方 → CL 的结构约束输入）**~~ **已撤销（2026-08-18 用户定）**：群间建连及其数量整个归 CL（zhc）——ANCHOR 就是群间联络机制，我方不设上限、不再跟进；原"泛洪负载是结构约束、由我方给 K"的思路随之作废（致zhc 知会文档中问 K 的那节已删）。
- [ ] **CL 约束知会：别的群的群内链路指标收不到**（契约"群内 Link 仅群内"，实现为收方判不可用）——跨群评估可用数据只有 Membership + 群间链路；B2"长期探测非本群节点"因此更偏"要数据就得自己探"。已写进字条 §五，等 CL 消化确认。
- [x] ✅ **PM 真实探测（2026-07-18 队友交付合并）**：真实 UDP 探测 + EWMA RTT / 滑窗丢包 / 带宽分数已落地，合成指标 `midr_pm_fake_metrics` 已随之删除；join 期「读指标→通知 CL」改由 60s 热身定时器承接（`t_rep_probe_done`/`t_member_probe_done`，1 探/秒积累 EWMA 样本、到点必触发），不再依赖同步回灌。**实证**：pm-test 三轮 PASS（基线 rtt≈41.5ms / 8M 亚饱和无扰动 / 12M 超饱和 rtt→89.8ms 与理论吻合）、cl-test 全链 PASS（跑法见 `docs/midr-test运行手册.md`）。
- [ ] **CL 真实算法（2026-07-18 部分交付）**：✅ 已交付——选最优 rep（按 RTT/loss/bw 链路指标综合评分）与入群判定（长期 RTT<20ms、loss<5%、好链路 ≥5 条则 JOIN 否则 CREATE；配 60s 热身窗，rtt=0 视为未探到不计好链路），cl-test 实测 JOIN 群 1 PASS、CREATE 判定亦实测触发过。⏳ 剩余——SPLIT/换届判定仍无（挂任务丙对话问排期）；稳态三分支（CAPABILITY_UPDATE/PERIODIC_SYNC/NODE_CHANGE）为队友显式 stub（注释已写明稳态意图：留群条件 RTT<40ms/≥3 节点等），归 CL owner 后续。
- [x] ✅ **join 两段”等探齐”异常（2026-07-18 随队友 60s 定时器设计化解；正式关闭待队友确认）**：原担心——join 两段各自依赖 PM 反馈触发 DONE（REP_PROBE_DONE / MEMBER_PROBE_DONE），若某目标节点中途下线，DONE 可能永不触发。**化解**：热身定时器把 DONE 改为「收到列表起 60s、到点无条件通知 CL」——DONE 由定时器保证必触发，不再依赖”每个目标都探到”；目标下线只表现为该链路 rtt=0，CL 视为未探到不计好链路，数据残缺则走 CREATE 兜底（”带残缺数据推进还是放弃”的 CL 语义已随之给出答案）。07-13 判定”等 PM 异步化”的前提已随真 PM 落地消失。**07-23 正式关闭**：这是他们随合并带进来的设计、我方采用即生效（代码落点在我方 NDS 编排层 `bgp_midr.c` join 段与 `bgp_midr_ctrl.c` 收成员表段，维护归我方），无须请示——下次交流时**通报一句**"沿用你们 60s 到点必触发的设计，本条已按解决关账"即可，有异议对方自会提。
- [ ] **discovery 阶段 notify 聚合（debounce）**：join 期已改为编排层“探完一批一次 notify”（不再每目标一次）；稳态发现仍是每个新同群邻居各 notify(NODE_CHANGE) 一次，低频可接受（CL 现为 stub，多叫零代价），需要时再加 debounce。**判定（07-13）**：等 CL 真实化后按实际回调开销定，现在做纯属猜阈值。注意此 notify 是 I-3 进程内回调（`midr_nds_notify_cl`→CL），不发任何 NLRI，也**不会被第二组 upsert 替代**（upsert 换的是对外传播面，I-3 是 NDS→CL 对内接口，迁移后原样保留）。
- [ ] **群间保底连接（跨群孤岛，2026-07-31 立项，2026-08-05 方案定稿）**：MIDR 自动建的会话全在群内、群间零自动连接，真实部署两群互相看不见（CREATE 孤岛已实测坐实：`docs/验证-CREATE孤岛实测-2026-08-01.md`，双向孤岛）。责任划分见决策 `docs/decisions/midr-connect-responsibility.md`（含 08-05 §8 定稿补记）。**方案已定稿 = 四层结构**（骨干引导两两互连 3–5 台 + 每群代表挂 ≥2 台活引导 + 代表网[密度归 CL、我方给上限 K] + 群内全互联），全案 19 条结论见 `docs/群间保底连接/方案定稿.md`（要点：⑧=A 引导专职群号 0 + 第四守卫；判活=BGP 会话状态；挂靠钩 GROUP_REP 位翻转、REP_ELECT/REP_RESIGN 对齐 CL 分支已有实现；闸门=接收侧 should_peer 三判据；纯事件驱动无定时器；部署形态悬案关闭为资格条件 R-1~R-4；骨干控制面专用、数据不走骨干；黑盒=引导与保底链路不进第二组 Membership/TED，已知边界与预期自洽；复用/分家三句话）；引导名单机制子专题定稿 `docs/群间保底连接/引导节点更新-对接稿.md`（三层：运维命令 / 按需拉取 BOOTSTRAP_LIST / 种子表小改）。**实现 = 独立多轮任务**（不并入对接第二组六轮），分轮与携带项见 `docs/群间保底连接/执行总纲.md`（保底轮 0 合并 nd-pm-cl 更新 → 轮 1 阶段 0 + 新实验拓扑四用 → 8212 专题 → 轮 2 挂靠/闸门/守卫；分支 = 从 group2-integration 拉 `baseline-backbone`）。字条已重写**待发**（`docs/交流材料-2026-08-05-群间连接.md`：通报四层 + 一确认视图完整性 + 一认领对齐接口——CL 已在做 anchor-group，认领事实上已发生）。
- [ ] **主动/被动下线处理不完善**：节点主动下线（graceful）处理不全；被动下线（失联）尚未处理。`on_link_update` 瘦身后，链路 DOWN 的“询问其他邻居确认失效”也无处触发。**注**：下线路径的 **link_entry 表清理已随本轮 A 补齐**（withdraw / expire 删 node 时同步删 link_entry），本条剩余的是"被动失联判定 + 询问确认"这层语义。**判定（07-13）拆两半**：①~~**主动下线闭环可自行做**~~ → **✅ 已完成（2026-08-21 退网本体批）**：`midr shutdown` 收敛为退网语义并落地（撤通告 + 凭台账拆自建会话 + 全量停探 + 清节点表留 self + 群号回落配置值 + 三道退网守卫），`no midr shutdown` 走新节点 join 重入；对端反应链实测即时（收 withdraw 即删条目 + 拆自动半边，不等 15s expire）。⚠ **一条要知道的事实**：终态下那一发 LEAVE 撤销其实发不出去（收件人都是刚被拆掉的 MIDR 会话），收敛靠对端感知会话断开 + 逐跳接力——见决策 `midr-shutdown-semantics.md` §8-4 与记档清单第 39 条；②**被动下线落码等真实 PM**（stub 永远探测成功，失败信号无从产生），参考草案先留档：PM 连续 N 次探测失败→标 SUSPECT→经 5859 通道问其他邻居"你还探得到它吗"（新消息类型如 CONFIRM_REQ）→多数探不到→判 DEAD→`midr_nds_detach_node` + withdraw/upsert 对外通告——与第二组"多数确认判下线"想法同源，对接时合并聊（信号分工见下"双源仲裁"条）。**07-23 归口更正**：本条**不进 CL/PM 那次对话**——节点失效转告归另一位同学负责的模块，不是 CL/PM 的范围；要谈找对应 owner 单独谈（原打算随 B 包一起递，已撤）。
- [x] ✅ **links 表条目清理（本轮 A 完成）**：① 下线（`on_node_withdraw` / expire）删 node 时同步删对应 link_entry；② `on_node_discovered` 中 should_peer=false 的节点探测后也清残留 link_entry。实现：新增 `midr_global_view_del_link` + `midr_nds_detach_node`（I-2 停探 + 双键清 link + 清 is_adjacent + 可选拆会话），三处调用点统一走它。**双键**：发现探测按 locator 键、PM 周期 loop 按 node_id 键各建一条，detach 两键都删。10 节点实测：稳态 link 占用 12→6，下线时 node 与 link 同步回收（改前 node 降 link 恒定=泄漏）。根治（统一键）待 PM 真实化。**07-18 尾注（dual-ctx 实测观察）**：PM 真实化后根治条件已成熟（真 PM 探测 ctx 已统一按 node_id 键），且真 PM 下双键局面冒出新症状——cl-test 实测：join 占位条目（rep 目录无 router-id，以 transport 地址冒充 node_id 建条目起探测）与后到 Node NLRI 的真名条目指向同一物理节点，两个探测 ctx 朝同一地址发包，PM 回复按源地址反查只命中其一，另一 ctx 永远超时报 st_loss=1.0 假失败（不影响判定，脏日志）。根治方案已定：REP_LIST 应答加 router-id 字段（拿不到 rid 的条目填 0、客户端回落旧占位路径，向后兼容），列 A 类开工清单；因牵动队友 PM/CL 配套（响应归属/按地址查链路），落地当天知会队友。**07-21 已实施 ✅（rep 侧统一键落地）**：REP_LIST 条目加 rep_rid 栏（wire 12→16B，协议版本 1→2），join 探代表改按真名建条目（rid=0 走旧占位路兜底）；手配条目由引导节点应答时刻按 transport 反查回填；CL 查链路配套改兼容双查（队友文件唯一一刀，标过渡）。cl-test 旧败新过：假失败行 st_loss=1.000 **0 次**、探测全部真名键、RECOMMEND/JOIN 照旧 PASS。详见 `docs/decisions/midr-rep-list-rid.md`。
- [x] ✅ **`midr group-id` 改组重收敛（2026-07-17 完成）**：改组后动态会话现随群号重收敛（建新群 + 拆旧群 + 对端对称反应）。**07-17 重评落地**：四条待重评顾虑逐条化解——① 职责边界定为「手动 `midr group-id` = 运维强制切换（绕过 CL 直切），CL 决策改组走 I-7，两通道共用同一套底层编排」；② 重通告走 `midr_propagate_self` 传播面单点（backend 替换边界），迁第二组 upsert 不受牵连；③ 对端改组由 NDS 在 `on_node_nlri` 就地对称反应（不等 CL）；④ rep 目录自然跟随（应答现算 `midr_rep_candidates` + self entry 群号由 `local_node_update` 刷新），手配 rep_dir 滞留属运维责任。**实现**：新增编排核心 `midr_group_reconverge`（改群号+重通告 → `connect_group` 建新群 → 遍历 global_view 对「邻接却已不同群」的节点 detach 拆旧群，次序讲究=建连须在改群号后因 PEER_REQUEST 按 local_group_id 过滤）；`midr_nds_set_group_id` 重写为「old==new 短路 → 中止在途 join（作废 `join_intent`）→ reconverge」；I-7 JOIN 分支改调同一 reconverge（顺手补上旧版「只建不拆」缺口）；`on_node_nlri` 加对端改组对称反应（原同群→离群拆连、进本群建连）；vty 空群提示「本节点将成为该群首个成员」。**顺手修真 bug**：`midr_ctrl_connect_group` 原不置 `is_adjacent`，导致其建的会话在后续换组时按 is_adjacent 判据的拆连找不到 → 会话泄漏（JOIN 路径亦潜在受影响），已补 `entry->is_adjacent = true`。**新增字段**：`join_intent`（尚未落定的加入意图，配 bootstrap 置起、join 落定或手动换组作废），`midr_join_on_rep_list` 据此丢弃「意图作废后才迟到的 REP_LIST_RESP」，防运维强制切换被 join 静默覆盖。**10 节点实测（旧败自证：旧 set_group_id 仅两行只重通告不碰会话）新过**：手动改组本地拆旧建新 + 对端对称收敛；往返幂等；同值短路；空群提示 0 建连；泄漏修复（往返后无残留 g2* 会话）；中止在途 join 确定性 race（迟到 RESP 被丢弃、群号不被覆盖）；I-7 JOIN 走重收敛（FLOW「经重收敛编排」）；回归 shutdown 守卫抑制重通告 / `show midr join` / `no router bgp` 不崩。决策见 `docs/decisions/midr-group-change-reconverge.md`。
- [x] **控制层自动建连现状**（`bgp_midr_ctrl.*`）：**同群自动建连已启用**——收包链 `midr_nds_on_node_discovered` 经 `midr_discovery_should_peer` 门控，通过才 `midr_ctrl_connect(SAME_GROUP, true)`。早期"无差别自动 peering 入口"已删除（全树无 `#if 0`/被注释入口）。
  **⊕ 08-21 发现链专题更正**：原写"跨群节点只探不连、探完 detach"已不成立——那半（无差别起探 + 探完 detach）随探测 A 删除，**跨群节点现在压根不探**；探测改由 connect 的 SAME_GROUP 分支只对同群起。另新增 `periodic_sync` 兜底扫描（治"建连失败后无重试"导致的永久缺边）与 `midr_nds_cleanup_by_transport()` 拆边完整清理。全案见 `docs/decisions/midr-discovery-chain-removal.md`。
- [ ] **补鉴权**：控制通道（UDP PEER_REQUEST + TCP 列表交换）目前**无任何鉴权**——伪造 PEER_REQUEST 可诱导节点向任意地址建连、伪造列表应答可污染目录（TLS 既定不做，随安全需求再议方案）。**07-13 注**：列表交换已迁 TCP（07-10），但迁移只换传输、不带鉴权，本条继续开着（原被误勾为"改为 TCP 了"，已复开）。
- [x] ✅ ~~`bgp_neighbor_store.*` 已搁置、不再维护~~ → **2026-07-20 复活并改名 `bgp_midr_store.{c,h}`**：旧三件套表（self/peer/capability，从未接线、用途已被 BGP-LS 泛洪取代）整体删除，只留 SQLite 底子承载新的 bootstrap 种子表（见 §8「角色目录持久化」条）。老机器 bgpd.db 里已存在的旧表不动（无害）。
- [x] ✅ **CREATE 自建群（判定 + 执行均已落地）**：判定条件已随 2026-07-18 真 CL 落地（`MEMBER_PROBE_DONE`：好链路 ≥5 则 JOIN 否则 CREATE，及"无代表探到数据"直接 CREATE，见上「CL 真实算法」条与 §4.3）；执行侧三件（清评估期残留 / 停落选代表探测 / 创群者自任首任代表）已于 07-23 补齐——**详见下方独立条目「CREATE 自建群执行侧补全」**（本条原为占位 TODO，已被真 CL + 执行补全取代，勾除并指向下条，避免重复记账）。剩余未尽仅"新群与全网零 BGP-LS 会话、需 CREATE 后与引导节点建一条会话"的孤岛问题（见 §0.3 🔶 与下条 09-line 尾注）。
- [ ] **探测生命周期 / 统一停探时机**：不 peer（发现 should_peer=false）、回退换群（没选中的 rep / 旧候选群成员）、节点失效时何时 `remove_target` 停探，待 PM 异步化 + CL 回退语义（设计文档 §1.1 次优代表回退，I-7 表达待与 CL owner 敲定）一起设计。**判定（07-13）**：等——stub 下 remove_target 是空操作，做了无法验证；回退语义还要和 CL owner 敲定。
- [ ] ⏭ **命令回归维护**（下一轮）：改动量大，怕部分命令回归出问题。已定位一个具体实例——**midr 配置全部不写回 running-config / write memory**（`bgp_config_write` 无 midr 段），`write` 会把手写 frr.conf 里的 `midr *` 行整段冲掉，重启即丢（group-id / transport-address / role / rep 目录 / shutdown 都受影响；`midr session`（原 `midr neighbor`）因底层 peer 有标准 neighbor 写回而幸免）。**方案已成稿（下一轮 F）**：新增 `bgp_config_write_midr()` 挂进 `bgp_config_write`，rep 目录加 `from_config` 标记区分"配置的"与"学来的"，`midr bootstrap` 作为一次性动作不持久化。其余命令逐一回归待后续。（07-10：F 优先级降至最低——不影响运行时行为，仅影响重启后配置留存。）
- [x] ✅ **underlay 可达性明示（本轮 D 完成）** + ⏭ **transport 互通契约文档化**：MIDR 隐式依赖“各节点 transport /32 双向路由可达”（实验拓扑里由 `redistribute connected` 兼职 IGP 提供；最小充分集仅 transport 网段，链路 /30 无需全网扩散）。underlay 降级掐掉部分 transport 路由时失败原**静默**（UDP 黑洞、TCP 卡 Active 不报因，而 BGP-LS 泛洪照学全——“看得见、够不着”）。**本轮已做**：① UDP 重传放弃日志从 debug 频道升为**常开 zlog_warn**（带请求类型名 + "检查到 X 的 underlay 路由"提示）；② `show midr neighbors` 对卡 Active 的 peer 查 BGP nexthop tracking / RIB、State 列标 `(no route)`；③ `show midr join` 增 Join phase 行 + 列出未应答 UDP 请求（`[no BGP route]` 标注）。**已写正文** §5.3（transport 互通升格为显式部署契约）。
- [x] ✅ **PM 指标变化门控——一处判断、两处消费（2026-07-23 完成，解冻落地）**：判断落在 I-5（`midr_nds_on_link_update`），比较基准 = **上次发出的快照**（`link->sent_metrics`，只存一份、无滑窗；逐次比会漏慢漂移）。判断函数 `midr_nds_e1_should_send` 返回**原因枚举**（FIRST/STATUS/THRESHOLD/PERIODIC/NONE）而非布尔，两个下游各取所需：**下游②对外**（E-1 重发 Link NLRI）认"非 NONE"；**下游①对内**（`notify_cl(NODE_CHANGE)`，本轮**新接通**——改前 I-5 从不 notify，"某条链路质量突变"没有任何通知路）认"真变化"且限稳态（`join_phase==IDLE`）。阈值粗定、集中在 `bgp_midr.h` 的 `MIDR_DEBOUNCE_*`（rtt 相对 20% **且**绝对 1ms／loss 绝对 0.01／兜底 30s）。**实测旧败新过**：稳态 90 秒 E-1 重发 450→**15 条**（抑制 96.7%，15=5 邻居×3 次兜底）、稳态假通知 **0 条**；注入 50ms netem 秒级触发（30 条=EWMA 爬坡逐级通告，`ln(200)/ln(1.2)≈29` 与理论吻合）、劣化稳定后回落兜底节奏；远端 RIB 见 `delayUs:50528` 传播不破；轮 A/轮 B 双轮回归照旧。**⚠ 实施期实测挖出两个设计缺陷，均已修并记档**（详见决策 `docs/decisions/midr-i5-debounce.md` §4，都是"看着合理、跑起来才现形"的类型）：① **兜底重发也在通知 CL**（假事件——兜底语义是"太久没发了保传播"不是"链路变了"；实测 notify 数完全跟随兜底节拍 15 条全假）→ 改返回原因枚举，兜底不通知；顺带修一处次序 bug（兜底判断原在超阈值之前，"同秒既超阈值又到兜底期"会把真通知吞掉）；② **bw_score 作独立判据 = 给 rtt 的绝对门槛开旁路**（`bw=sqrt(1.5)/(rtt×sqrt(loss))` 是 rtt/loss 的派生量不含独立信息；rtt 225→289us 绝对才 64us 本该被 1ms 门槛挡住，经 1/x 放大成 bw −22% 却穿透 25% 阈值；bw 量纲跨 200 倍任何绝对门槛都套不住、调参解决不了）→ bw 不作独立判据，**若将来改为独立测量必须恢复**（常量与注释均已标记）。剩余：阈值待真实网络校准；移交第二组后判断层原样保留、只换出口函数。**以下为原待办描述（存档）**：（07-13 合并原「稳态性能变化门控 notify」与「E-1/upsert 发前去抖」两条：同源不重复，判断逻辑同一处、下游不同，故并为一条）（对接承诺，等 PM 真实化）：共同上游是 `midr_nds_on_link_update`（I-5，PM 每轮探测回灌处），在此比较新旧指标，**变化不显著则两个下游都不触发**——**下游①（对内）**：I-3 `notify_cl(NODE_CHANGE)`，避免 RTT 微小抖动惊动 CL 重新分群；**下游②（对外）**：E-1 `midr_e1_write_to_bgpls` → Link NLRI 重发（迁移后=第二组 upsert；对方不希望高频小变化通知，**发前去抖归第一组**=线上共识，且判断留我侧不受移交影响——移交只换出口函数）。改造形态：边沿触发（状态跳变/超阈值变化才发）+ 低频周期兜底。**等 PM 真实化才做**：阈值待真实指标定，stub 假数据随机抖动此刻做只会乱触发；落点（E-1 还是移交后的 upsert）待移交结论。§9.1 疑惑随之落定。
- [x] **建连碰撞消除——07-13 重评撤销**（原"下一轮 C"，重评结论详见 `docs/decisions/midr-hierarchical-discovery.md`「2026-07-13 重评」节）：原方案=按 router-id 大小只让一端发起 TCP、另一端置 PASSIVE 等回连，消除双向 PEER_REQUEST 同时建 TCP 的一过性 reset 噪声。**撤销理由四条**：①对方接口 §3 责任声明"第一组确保**两端都触发**建连请求"与单端方案正面抵触；②"两端对称调用"是对方 v1 推荐模型，TCP 同时建连由 BGP 内置碰撞消解（RFC 4271，同样按 rid 收敛）处理——原方案要消除的行为在对方模型里是预期机制，我们现有"本端建 + PEER_REQUEST nudge 对端回建"正是该模型实例；③`midr_peer_session_request_info` 无 passive 字段，迁移后无落点；④收益纯美观（两行一过性 ERR 日志，会话最终正常，10 节点 EOR 为证）。**处置**：接受对称调用+内置消解为长期形态，reset 噪声降级为已知良性现象（排查勿误诊）；迁移前同样不实施（做了迁移即拆）；残留出口=噪声真成规模问题时再提"请第二组加 passive 字段"，默认不提。
- [ ] **version/seqno 跨重启单调性**（等类型跟进，07-13 更新：大概率随之自然消解）：`perf_seqno`（uint32 自增）重启归零——远端留着重启前的大序号，按"序号小=旧数据"会把重启后的新数据当旧的丢弃；且 TLV 1186 接收侧本就无 seqno 回退保护（`parse_midr_link_perf` 直接覆盖，1187 有保护而 1186 没有）。**消解路径（07-13 核对对方接口文档）**：`struct midr_link_metrics` 已带 `uint64_t measurement_seqno` + `uint64_t measurement_timestamp_ms`，对象级另有 per-object `uint64_t version`（owner 维护、不许回退）——类型对齐后我们上报直接填 u64 毫秒时间戳即天然跨重启单调；乱序过滤（seqno）与对象版本（version）人家已拆成两套机制，现在 1186 seqno 兼职两事的含糊一并解决；收侧回退保护随 1186 编解码移交归对方。**移交前若被重启回退坑到**，临时修法 = uint32 Unix 秒 + `max(now, last+1)` 单调化（毫秒装不下 uint32：自定义纪元也 ~49.7 天回绕）。
- [ ] **session down vs LINK_DOWN 双源仲裁**（等第二组，下次对接成文）：同一条链路的"死活"有**两个信号源**——第二组自己经 `peer_status_changed` 钩子感知 BGP 会话断开，同时又消费我们上报的链路状态事件——两者可能矛盾（会话还活着但我们测得丢包 100% 报 DOWN；或会话断了我们探测还没反应过来）。谁权威需与第二组成文约定；我方立场：**生死以他们的 hook 为准，我们的事件只管质量维度**（延迟/丢包/带宽劣化），不抢生死判定权。
- [x] ✅ **TLV 1188 show 渲染（本轮 E 完成）**：json（`bgp_ls_attr_to_json`）加 `midrTransportAddr`、纯文本（`bgp_ls_attr_display`）加 `MIDR Transport:`，与 1185/1186/1187 一致。10 节点实测两条路径均可见 transport；`show bgp link-state` 级别不再需要靠 `show midr nodes/neighbors` 间接看。
- [x] ✅ **活性语义重构**（2026-08-23 件④ 完成）：keepalive/expire 两个定时器已删除，节点条目的生死改由第二组的 `remote_node_withdraw` 回调决定，`last_seen` 更名 `last_update` 降级为纯观测量（三处判活消费者一并清理）。会话掉出 Established 时当场拆边清账，同群边由 periodic_sync 的补边兜底扫描重建。全案见决策 `midr-liveness-semantics.md`。〔原文如下〕**活性语义重构**（随接口迁移，2026-07-09 增，依据 `docs/decisions/midr-propagation-plane-and-gossip.md`）：keepalive"心跳证活"模式在第二组新接口下不可靠（心跳要过两道"有变化才通过"的闸：对方第二道闸判断是否生成 update + §6.2 回调按变化触发），且 §9 已有正牌活性模型（session down → stale → aging → withdraw 回调）。**expire 须改喂 withdraw 回调**（触发源从自己的 15s 定时器换过去），否则迁移后 15 秒全表互相误杀。参数与语义待第二组确认（见决策文档"待确认清单"②③）。**07-09 补**：BGP 会话自带 keepalive/hold timer 即活性链条第一环（邻接段活性，与 NLRI 心跳在该段重复）；非邻接远端靠"死者邻居检测 + withdraw 泛洪转告"（六环链条见决策文档规模化补充节）；组内"多数确认判下线"想法与上面"被动下线-询问其他邻居确认失效"待办同源，对接时合并聊。
- [x] ✅ **传播面边界 declare + 旁路盘点（2026-07-10 完成）**：确认 `midr_propagate_self` / `midr_nds_on_node_nlri` / `midr_e1_write_to_bgpls` 三个单点之外无直调 `bgp_ls_originate_*/withdraw_*` 的旁路；在代码注释/文档标注三点为 **backend 替换边界**（自有 BGP-LS ↔ 第二组 upsert+remote view ↔ gossip C 计划）。目的：第二组接口不可用时整体换 backend 代价最小。**盘点结论**：全树 grep 交叉验证，MIDR 层触碰 origination/withdraw 仅 3 处——`bgp_midr.c:498`（`bgp_ls_withdraw_bgp_node`）/`:506`（`bgp_ls_originate_bgp_node`）均在 `midr_propagate_self` 体内、`:636`（`bgp_ls_originate_bgp_link`）在 `midr_e1_write_to_bgpls` 体内；`midr_nds_on_node_nlri` 是收侧入口不产生 origination；MIDR 层无直写 `bgp->ls_info`、无直调 `bgp_ls_nlri_*`。豁免（bgpd.c 核心层 `bgp_create`、`bgp_ls.c` 的 `export_bgp_topology`、`bgp_fsm.c`/`bgp_route.c`/`bgp_vty.c` 的 BGP-LS 层自调）已确认非旁路。**无需改道**；三个单点函数头已加 `传播面单点 (n/3)` 注释。
- [ ] **genesis（创世/冷启动）**（07-13 从"角色功能梳理"拆出独立成条——原条目四件事其余三件已各归其位：①选举→任务丙、③BOOTSTRAP 位→任务甲已完成、④cap 表→独立条目，拆完即撤原条）：全网**第一批**节点起来时无群、无代表、无任何泛洪数据，"从能力位自动推导目录"无米下锅——第一个群/第一个代表如何产生？本质是 CL 的 CREATE 条件问题（节点何时决定自立门户），**已定并入 CREATE TODO 与 CL 议题一起设计，等 CL**。**现行应对 = 人工替代**：lab 里第一批节点手配 `midr group-id`（定群）+ `midr role bootstrap` / `midr role group-rep`（定角色）+ 可选 `midr rep group`（应急目录兜底），即"第一个群/第一个代表由部署者指定"。**引导节点设置形态注记（07-13）**：BOOTSTRAP 身份预计**长期就是 conf 手配**——引导节点是部署属性（类似种子节点），不宜自动选举（genesis 本身就说明第一批引导必然人为指定；CL 选举只管 GROUP_REP、不管 BOOTSTRAP）；好用性靠两条配套待办：配置写回 F（现 `write memory` 会丢 midr 行）+ 角色目录持久化（见下）。
- [ ] ⏭ **cap 位分配表：核对 + 提交**（07-10 从角色梳理④拆出，**表草案已落档**——见 `docs/decisions/midr-propagation-plane-and-gossip.md`「07-10 补充 2」）：分配权在我组（附录 A 授权 bit 0-63 由第一组定义维护），余两件：①GROUP_REP 位语义找 **CL owner** 核对（AI 自创位，确认"选举结果用能力位表达"的设计一致性——与下方 I-7 提案是**同一次对话**）；②下次对接把表提交第二组登记进接口文档附录 A。**与"角色目录自动化"并行、不阻塞它**：位由 `midr role group-rep` 手动设置即可支撑目录推导，核对结果只影响位的长期形态——万一被拒（要求代表身份不用能力位表达），目录自动化要改的只有推导循环里那一行 `if (caps & GROUP_REP)` 判断条件（换成新身份来源即可），循环/show 命令/目录视图全不动，最坏返工约一行。
- [x] ✅ **角色目录自动化（任务甲，2026-07-10 完成）**（2026-07-09 增，07-10 扩展合并原角色梳理③）：**rep 目录 + 引导节点目录一次做俩**（同构任务）——rep_dir 从 GROUP_REP 位推导、引导节点目录从 BOOTSTRAP 位推导；接收侧是**视图不是新表**（global_view 已有 capabilities 字段，按位过滤即得）；新增对称查看命令 **`show midr reps`**（列全网群代表 + 本地 rep_dir 段恒显示）与 **`show midr bootstraps`**（列全网引导节点）。`midr rep group` 手配（引导节点上的**目录**）降为人工覆盖/应急兜底；`midr role group-rep`（代表自己设**角色位**）保留——它就是自动化的数据源，CL 选举落地前由人设、落地后由 I-7 设，目录推导两不误。**捎带闸门**已加：REP_LIST_REQ 应答校验 `caps & MIDR_CAP_BOOTSTRAP`（照 MEMBER_LIST 的 GROUP_REP 闸门模式，`midr_ctrl_on_tcp_request`）——BOOTSTRAP 位由此升"闸门+通告+目录数据源"三职完整角色机制。现阶段基于自有收包路径（`midr_nds_on_node_nlri`）做，迁移后换 §6 remote view 数据源。d-1（任意节点可当引导节点）随之成立。**实施摘要（07-10）**：新增 `midr_rep_candidates()`（bgp_midr.c，镜像 midr_group_members；过滤 = GROUP_REP 位 + 活性 + 群号/ASN/transport 齐备，**无 transport 不回落 router-id**——rep 目录是入网第一跳，宁缺毋黑洞）；`build_rep_list` 改两来源拼接：**rep_dir 全量排前** = 人工覆盖的实际生效机制（CL 占位策略取首条；真 CL 按质量选优后自动退化为并列候选），(group_id,transport) 精确去重与 rep_dir_add 同键，**合并 0 条时沉默不回包**（回空表会让客户端清目录+销重试项后一次性放弃 join，沉默保 3s×5 重试等 BGP-LS 收敛自愈。白话：目录暂空多半是引导节点刚重启、泛洪还没让它重新学回各群代表——此时回空表=客户端立刻死心「目录为空，放弃加入」，装聋=客户端当丢包继续重试，几秒后引导收敛、下次重传即拿到完整目录自愈。代码在 `midr_ctrl_build_rep_list` 尾部 count==0 → return NULL）；三个 show 共用表格渲染 helper（show = 位过滤视图含 expired，协议组装另用严过滤）；`is_group_rep` 字段保留 + 防误用注释（接口设计文档规格字段、实现未接线，裁撤挂 CL owner cap 位核对对话）→ **07-23 已裁撤**（改用内联 `midr_node_is_group_rep()`，`midr_rep_candidates` 的位判断同步改走它；双真值源隐患消除，对账时通报即可）。**行为变化**：漏配 `midr role bootstrap` 但配了 `midr rep group` 的节点，旧可答、新沉默（白话：旧码谁的 rep_dir 有条目谁就答 REP_LIST_REQ，`midr role bootstrap` 形同虚设；新码答前先过 BOOTSTRAP 闸门，没设该位直接拒答。将来遇"明明配了目录为何不答"，先查这一行配置——非 bug，补 `midr role bootstrap` 即修）。**已知限制（登记防误排查，均属既有行为类别非 bug）**：① 部分收敛窗口内引导节点会回不完整目录，新节点据此选群（占位 CL 本也不挑）；② 纯推导下应答条目序 = hash 遍历序，占位 CL 取首条 → 入群结果批次间不定（各群均合法；手配在场时排前、结果确定）——真 CL 落地后两条自然消解。**10 节点实测**：旧败基线 = 删光手配后旧码回 `0 reps`、newnode「群代表目录为空，放弃加入」一次性死亡；新码同场景 `3 reps (0 rep_dir + 3 derived, 0 deduped)` 完整入群（**旧败新过**）；手配在场 `3 reps (3 rep_dir + 0 derived, 3 deduped)`（去重生效，否则 6 条）且 join 全流程日志与既有序列逐行一致；闸门 deny 档拒答日志 ×5 + newnode ~15s 常开放弃 warn + 远端 `show midr bootstraps` 泛洪后空表，allow 档恢复即答；`no router bgp` 服务端/客户端两侧均不崩；**lab 默认形态已改纯推导**（g1a frr.conf 三行手配注释保留作应急兜底示例）。**未来项注记**：原登记于此的两条未实现项已拆为下方独立待办（「角色目录持久化」「bootstrap 列表 + failover」，07-13 拆条防止埋在已完成长段里被扫漏）。
- [x] ✅ **角色目录持久化 → 落地为「bootstrap 种子持久化」（2026-07-20 完成，与下条同一专题）**（07-13 从任务甲段尾拆出）：原诉求=目录只在内存、节点重启归零、又得人工 `midr bootstrap` 喂种子，断电重启的节点应能自举重入。**范围收窄（实施时决策）**：只持久化**引导节点**、**不存群代表**——群代表由 CL 选举产生、换届/改组说变就变，重启读回过时概率高，而我们又定了"种子不当真相、不消费"，存了纯属囤积；引导节点相反是部署属性、长期 conf 手配（见上条 genesis 注记）、变化率低，才配得上落盘。**实现**：`bgp_neighbor_store.{c,h}` 删死代码（self/peer/capability 三件套从未接线、用途已被 BGP-LS 泛洪取代）并改名 **`bgp_midr_store.{c,h}`**，新建单表 `midr_bootstrap_seed(transport PK, asn, last_seen)` + 三 API（`midr_store_seed_save/load/prune`，复用 libfrr 统一打开的 bgpd.db，无 sqlite 时空宏静默降级）；写入=`on_node_nlri` 变化分支（学到/变更才写，非每 5s keepalive）+ `periodic_sync` 每 30s 顺路刷 last_seen 并 prune 到 32 条；读回=`bgp_midr_init` 灌进候选清单标 SEED（排手配之后）；**自举**=启动后 10s 一次性定时器，三守卫全过才发起（①有种子 ②`local_group_id==0` ③无人工 `midr bootstrap`）。**种子只作第一跳尝试清单、不当真相**：不灌 rep_dir/global_view，失败即按下条 failover 换下一条。**实测（netns cl-test）**：V3 种子自举 PASS——库中 g1a 种子 → 重启后无任何人工命令 → 10s 触发「种子自举——重启后无群号且无人工命令」→ `REP_LIST_REQ ... [seed]` → t=135s 完整 JOIN 群 1；写库路径实测（种子表出现 `10.10.11.2|65011`）；群节点（group-id≠0）被守卫②正确拦住不自举。
- [x] ✅ **bootstrap 列表 + failover（2026-07-20 完成）**（07-13 从任务甲段尾拆出；failover=故障转移：首选目标失败时自动改用备用目标而非放弃）：原状=`midr bootstrap` 只吃单个地址，该引导节点恰好宕机则新节点无法入网（单点故障），失败只重试同一地址、5 次放弃。**实现**：单值三字段 `bootstrap_su/asn/set` 换为候选清单 `bootstrap_list`（`struct midr_bootstrap_entry{transport,asn,source,failed}`）+ 游标 `bootstrap_cur`；次序即优先级（手配 MANUAL 排前、种子 SEED 排后），去重键=transport。命令语义 `midr bootstrap` 由"覆盖单值"改为"**追加候选**"（已有在途 join 则只入列不打断）；新增 `no midr bootstrap <IP>`（删一条，正在尝试的被删则顺移）与 `no midr bootstrap`（清空 + 连带作废在途加入意图）。**failover 挂钩点**=ctrl 层 `midr_ctrl_retx_timer` 的"死心"分支：REP_LIST_REQ 重试耗尽时回调 NDS 的 `midr_join_bootstrap_failed()`（守卫：意图仍在 + 失败地址==游标候选，防迟到/串话），游标后移向下一候选重发第一跳；全部耗尽才放弃，**且不清 `join_intent`**（迟到响应仍可自愈，与单候选旧行为一致）。回调放在遍历循环外（回调会往 ctrl_pending 追加条目，循环内调用=边遍历边改表）。**实测（netns cl-test，旧败新过）**：V1 failover PASS——首选 192.0.2.1 黑洞 → 15s 后「failover：192.0.2.1 无响应，改试 10.10.11.2（第 2/2 个候选）」→ 经第二候选 t=140s 完整 JOIN（旧码单地址语法下等价场景=配错即死）；V2 真耗尽 PASS——双黑洞候选 + 独立空库 → 30s 后「全部 2 个候选耗尽，放弃本轮加入（意图保留…）」，进程存活无 crash；V5 回归 PASS——单候选 join 与旧版逐行一致（t=125s JOIN，日志见 `[manual]（第 1/1 个候选）`）；另实测手配/种子混合时次序正确（`第 1/2` → `第 2/3` → `第 3/3`，手配在前、种子兜底）。
   - [ ] 🔽 **【小尾巴，低优先级】同一台引导节点可能在候选表里占两条（去重键漏网）**（07-23 观察，12 节点 clab 实测）：候选去重键是 **transport**，但手配那条填什么地址取决于运维怎么敲——lab 里 `midr bootstrap 10.0.9.1`（g1a 的**链路**地址）与周期同步写库的种子 `10.99.0.11`（g1a 的 **transport**）是同一台机器的两个地址，键不撞，于是 `show midr join` 里并列两条 `[manual]` + `[seed]`。**平时无害**（failover 依次试都能连上同一台机器），**代价仅在该节点真宕机时**：failover 会连着白试两次（各 ~15s）才轮到下一台，拖慢入网。**根因**：候选身份用地址判，而同一节点可有多个地址（身份/定位解耦的老问题，见 §2.1）。**可能的处置**（都不急）：① 入列时按节点表反查 router-id 做二次去重（复用 `midr_nds_rid_by_transport`）；② 或干脆不处置——真实部署里手配一般直接写 transport，这是 lab 配置形态的产物。**先记档不改**。
- [ ] ⏭ **代表当选/卸任的 I-7 执行通道（任务丙 = 原 k-2"置/清位函数"，提案就绪、待与 CL owner 一句话对齐后即可做）**（07-10 从角色梳理①拆出）：**目的**——CL 算法（队友）将来判定"本节点当选/卸任群代表"，判定结果需要落地成动作（置/清 GROUP_REP 位 + 全网通告），而现在 I-7 决策枚举只有 RECOMMEND/JOIN/LEAVE/SPLIT/CREATE，**没有"当选/卸任"这一类，CL 判了也无处生效**；本任务=把插座装好，CL 算法到货即插即用。**动机补充（07-13）**：CL owner 侧盼有现成的置/清位 API——即本任务本体；对齐前如急用，可先以 `midr_nds_set_capability(bgp, caps | / & ~MIDR_CAP_GROUP_REP)` 读改写位过渡（VTY `midr role group-rep` 底层就是它）。**接口归属**：I-7 枚举是权威接口文档 §I-7 字段表定死的共享契约，扩枚举**必须先对齐再动**（与 cap 核对同一次对话）；执行分支代码在我们侧（`midr_nds_on_cluster_decision`），CL owner 只管"何时判定"；对齐通过后权威文档 I-7 表格同步更新（谁更新与 CL owner 商定）。**提案表**（按 I-7 文档格式，拿去直接聊）：`REP_ELECT`｜CL 判定本节点当选群代表｜幂等 guard（已是代表短路）→置 GROUP_REP 位→set_capability 通告全网（TLV 1187/迁移后 upsert）；`REP_RESIGN`｜CL 判定本节点卸任（换届/降级）｜幂等 guard→清位→同上通告。ownership：能力位只能自己改——X 节点上的 CL 判"我当选"→I-7→自己置位，旧代表自判 RESIGN 清位（各节点各自判自己角色，即现有 CL 双段模式，不替他人代报）。**实现内容（对齐后做）**：枚举两值 + 两个执行分支（即 k-2 的"置/清位函数"，形态做成 I-7 分支而非裸函数）+ FLOW_LOG。~~顺手补 CREATE 分支既有 TODO~~ → **已于 07-23 拆出提前完成**（与扩枚举无依赖，见下方独立条目「CREATE 自建群执行侧补全」），本条只剩枚举扩展本体。
- [ ] 🔶 **CREATE 自建群执行侧补全（2026-07-23，两件已做、一件新发现待做）**（原挂在任务丙尾部，因与"扩枚举须先对齐"无依赖而拆出提前做）：
   - [x] ✅ **清评估期残留**（commit `b9075b1`）：CREATE 分支改走与 JOIN 共用的 `midr_group_reconverge`，第 3 步按"标着 is_adjacent 却已不同群"把评估候选群时灌入并起探的那批节点统一 detach（I-2 停探 + 双键删 link_entry + 复位 is_adjacent）。**detach 不删 node 条目**——p-1 全网互知下条目删了也会经泛洪重学（白删），且跨群视图本就该在；要断的只是"邻居化"关系。原代码 TODO"清空 nodes"措辞过度，已随实现修正。**12 节点 clab 轮 B 旧败新过**：旧码 CREATE 后仍探 5 个目标（含群 1 的 .11/.12/.13）、停探日志 0 条；新码日志"拆除 3 个旧群邻接"+ 三条 `stop probing reason=3`，余下仅落选代表两条（当时有意保留）。轮 A JOIN 回归不破。
   - [x] ✅ **停落选群代表的探测**（commit `5601c09`，07-23 追加）：join 第一段对 rep_dir 里**每个**群代表都起探测（`midr_join_on_rep_list`），落定后除本群代表外都不再需要；它们**不带 `is_adjacent`**（只探不纳入邻居），上一条那个循环按标记扫、正好扫不到 → 每 join 一次就永久多养一批跨群探测，群一多只涨不落。**改法**：`midr_group_reconverge` 加第 4 步，遍历 `rep_dir` 停掉群号 ≠ 新群号的条目。**键必须与起探时同法**（有 rep_rid 用真名、否则用 transport 占位条目），否则找不到条目停不掉。两道守卫：跳过 `is_self`（本节点自兼代表时别停自己）、跳过 `is_adjacent`（该代表若已是本群邻居则归第 3 步管，避免误伤）。`teardown_session=false`（只探不连的代表本无会话）。放编排层而非 I-7 分支 → JOIN / CREATE / 手动换组三条路径自动都有。**实测**：轮 A"建连 5 个新群成员，拆除 0 个旧群邻接，停探 2 个非本群代表"，之后只探本群五台；轮 B"停探 3 个非本群代表"，CREATE 后残留探测 **0 条**。三轮演进：旧码 5 条 → 清评估期成员后 2 条 → 本次 0 条。⚠ **策略含义**：这等于我方单方面把"稳态不长期探非本群节点"定成了默认，原假设（留着为将来换群备数据）暂时作废——已写进交流材料问 CL/PM 要不要，需要则按其策略重新起探（探谁/频率/上限/谁消费四项待定）。
   - [x] ✅ **创群者自任首任代表**（commit `8fb20f2`）：CREATE 落定后 `midr_nds_set_capability(caps | MIDR_CAP_GROUP_REP)`（内部重发 Node NLRI）。不置位则新群是**死群**——答 MEMBER_LIST 的闸门要这个位（`bgp_midr_ctrl.c`）、进引导节点 rep 目录的推导也按这个位过滤（`midr_rep_candidates`）。次序在 reconverge 之后（先落定新群号再宣称代表身份，避免通告出"旧群号+我是代表"的中间态）。ownership 无碍：能力位只能改自己的。⚠ **07-10 决策原记"先与 CL owner 对齐再做"，本次判为功能缺口而非语义偏好故先做后通报**——对方有异议 revert 该单提交即可。实测：旧码 caps=none、新码 caps=GroupRep。
   - [ ] ⏳ **【新发现 07-23】CREATE 出来的节点是"孤岛"，全网看不见它**：轮 B 实测判据"新群进引导节点目录"**未达成**，但根因不是上面的 cap 位——是 **CREATE 节点此刻与全网零 BGP-LS 会话**（新群空无一人，`connect_group` 建连 0 条；候选群成员刚被判不够好并 detach），自我通告泛洪不出去，引导节点根本不知道它存在，目录推导自然收不到它。**对照实测闭环**：轮 B（0 会话）g1a 节点表无 `10.0.0.99`；轮 A（JOIN 后 5 条会话）g1a 立刻可见。**这不是新引入的缺陷**——CREATE 分支原 TODO 第 1 条"自建群时没有任何现成节点可建连，后续需额外处理"说的就是它，本次只是把它从注释变成了实测现象。**方案（用户 07-23 定向，待实现）：CREATE 落定后与引导节点建一条 BGP-LS 会话**——理由：① 引导节点是此刻唯一"确定认识、确定可达"的对象（地址/ASN 现成在 `bootstrap_list`）；② 它恰是目录数据源，我的 NLRI 到它 → 它见 GROUP_REP 位 → 群号立刻进目录 → 后来者可发现，链路最短；③ 机制全现成（`midr_ctrl_connect` + 整形 helper `midr_nds_ctrl_setup_overlay_peer`，⑦ 归属守卫天然认它）。**实现要点**：**不标 `is_adjacent`**（引导节点在别的群，这条是"传播通道"非"邻居关系"；标了会被下一次 reconverge 的"邻接却已不同群"判据自己拆掉，且 CL 本就按 group_id 过滤不会误算）；用**本轮实际成功的那个候选**（游标所指，非列表首个——首个可能是 failover 跳过的死候选）。**边界**：本节点自己就是引导节点（genesis 首台、`bootstrap_list` 空）时无人可建也不需要，须安静跳过；引导节点日后宕机则通道断、退回孤岛，但那时新节点本来也进不来，影响面一致，不过度设计。**否决的替代**：用 UDP 5859 告知引导节点——要新增消息类型且要让引导节点把该信息塞进节点表，等于绕开 BGP-LS 另造数据通路。**边界之外仍属 CL**：本条只解决"让自己被看见"（传播面机制，我方）；"别人要不要来加入我"（分群决策）仍归 CL，挂对话。
- [ ] ⏳ **LEAVE 全链（触发/执行/状态语义）——散账归拢，2026-07-23 立条**（原散在 §0.3 占位表与下方 Q4① 里，无人统账）：**现状=四段全断**：① **触发**：CL 任何路径都不产出 `MIDR_DECISION_LEAVE`（全树零发出点），唯一可能的未来触发源写在队友 stub 注释里（`bgp_midr_cl.c` PERIODIC_SYNC 分支："留群条件 RTT<40ms、≥3 节点，不满足时换群或退群"）——**触发器本身是尚未实现的稳态算法的一部分**；② **执行**：I-7 的 LEAVE 分支是 stub（只打日志），但机制其实全现成（离群编排 `midr_group_reconverge(bgp, 0)` 手动 `midr group-id 0` 已在走；退网通告 `MIDR_ORIGIN_LEAVE` withdraw 路径现成；停探原因枚举现成）；③ **状态语义**：退完算什么？三选一待定——(a) 群号清 0 + 继续通告"无群节点" + 自动重启 join；(b) 群号清 0 但不自动 join（等人工/CL 再指令，**我方倾向**：最小语义、不替 CL 预设下一步）；(c) withdraw 整个 Node NLRI 退网（≈`midr shutdown`，语义是下线不是换阵营）；④ **同群拆会话语义**（原 Q4①，与本条同域）：`no midr session` 拆掉同群某节点后算"临时拔线"还是"持久排除"。**处置：整条挂 CL owner 对话，先问排期再谈语义**——他们不做这一支或还早，则我方一行不写（触发器都没有，先把执行分支写满＝给空气写代码）。
- [ ] 🤔 **群间连通性无保底——p-1"全网互知"实际系于 underlay 会话图（2026-07-23 立条，疑惑级）**：MIDR 自动建的会话**全是群内的**（发现链 `midr_discovery_should_peer` 只认同群、`midr_ctrl_connect_group` 只连指定群成员），跨群唯一手段是手动 `midr session` 逐条配，**没有自动兜底**。当前 lab 跨群互见靠部署时手工配的底层静态会话恰好把各群串起来——即传播面决策的 p-1 前提（全网互知）**隐式依赖 underlay 会话图连通**，MIDR 自身不保证。若真实部署中两群之间无任何 underlay 会话，则两群互相看不见（全局视图各缺半边），选群/换群/跨群评估全部失明；**最具体的坏事=群号撞号**：CREATE 取号走 `cl_max_group_id(视图)+1`，两个互相看不见的分区各自建群会算出同一个号，撞出两个同号群（分区愈合后互相污染）。CREATE 孤岛问题（见上）即此问题的单节点特例。**候选方向（均未定）**：群代表间互连 / 各群代表与引导节点保连 / 交给第二组传播面。已作为"疑2"写进 07-23 交流材料与 CL/PM 一起想；也牵动第二组（洪泛控制），对接时可再提。
- [ ] ⏳ **面交队友：环境反馈清单 + 两张知会字条（2026-07-23 立条，防遗忘）**：攒齐一次性发（用户 07-23 决定）。内容=① **dual-ctx 修复知会**（REP_LIST 加 router-id 真名栏、协议 v1→2、队友 `bgp_midr_cl.c` 兼容双查那 6 行、回退 revert `ec554dd`，四句话草稿见交接文档）；② **Q5 改名知会**（`midr neighbor`→`midr session`，旧名留隐藏别名过渡）；③ **环境反馈清单**（跑他们代码踩的坑：宿主 FRR 会穿透 netns 毁掉测试、建议 `-z` 隔离；rattan 版本对齐 v0.1.1）；④ **已做项通报**（§8.9 按解决关账、CREATE 两项执行侧补全）。交完划掉本条。
- [x] ✅ **控制通道列表交换迁 TCP（2026-07-10 完成）**（2026-07-09 增，决策定向见 `docs/decisions/midr-preexchange-transport-udp-vs-tcp.md`「2026-07-09 定向」节）：REP_LIST / MEMBER_LIST 请求-响应改走 **TCP 短连接**（用完即断——一次性语义 / 引导节点 fd 压力 / 重连仅 1-RTT）；**PEER_REQUEST 留 UDP**（一次性 nudge，以反向会话 Established 为隐式 ack）、**PM 必须 UDP**。动因：网络规模成百上千节点（导师口径）→ REP_LIST ~122 群撞单帧极限、MEMBER_LIST >91 成员分片，UDP 5 次重传即放弃 + 超 80 静默截断在真实部署不可接受。**实施摘要**：新增传输层文件 `bgp_midr_ctrl_tcp.c`（连接生命周期/监听/非阻塞 connect/4B 长度前缀分帧/5s 连接超时/错误汇聚，conn 对象文件私有），`bgp_midr_ctrl.c` 保留全部协议语义（闸门/列表组装/pending 重试队列/UDP 通道），两层经 `bgp_midr_ctrl.h` 的 6 函数接口解耦；客户端 socket 绑源 transport（多跳回程路由）；重试复用 ctrl_pending+3s retx（在途连接跳过不烧次数，放弃总时长黑洞档 ~30s / 主动拒绝档 ~15s）；`MIDR_CTRL_LIST_MAX` 已删（发收两侧截断/clamp 均除，u16 count 上限 65535 告警截断）；UDP recv 收窄至仅 PEER_REQUEST；TLS 未做（既定）。10 节点实测：join 全流程与 UDP 版逐行一致、203 条 rep 目录（2440B，超 UDP 单帧极限）完整传输（UDP 版静默截 80）、黑洞重试放弃无 crash 无 fd 泄漏、`no router bgp` 清理不崩。**实施中发现并修复 FRR wart**：`stream_put()` 先 CHECK_SIZE 截断再判扩容，对 expandable stream 也不真正增长——列表组装改为 `stream_new()` 精确预分配、服务端封帧前显式 `stream_resize_inplace`。
- [ ] ⏸ **低频对账兜底（反熵）**（2026-07-10 增，等迁移后；设计见 `docs/decisions/midr-propagation-plane-and-gossip.md`"07-10 补充"节）：纯事件驱动下静默错误（回调漏调/误老化）无"下一轮传播"来修，需保证性兜底——**收侧**：低频定时调 `midr_remote_view_snapshot_get()` 与 global_view diff（进程内零网络成本，完全自主）；**发侧**：低频 re-upsert 自己（OSPF 30min-refresh 模式，可行性系于待确认清单②）。频率分钟~几十分钟级，与已废弃的秒级心跳本质不同（修损坏 vs 探活性）。过渡期 BGP 会话重建全量同步天然兜底，故不急。
- [ ] ⏭ **接口类型统一跟进**（07-13 增，占位）：对照第二组《邻居关系构建‐链路状态传播接口文档》做字段类型/结构对齐（如 `perf_seqno` uint32 → 对方 `uint64_t measurement_seqno` + `measurement_timestamp_ms`、metrics 结构对表等）。**节奏**：机制/策略/流程问题解决后统一一批做——类型宽度是机械对齐（改声明+赋值一次过、返工小），机制定错才伤筋动骨。**例外**：**语义类**分歧（字段背后的职责归属，如 seqno/version 双机制分工、reason 枚举归属）发现一个登记一个、不攒——本节"等第二组"各条即此类登记处。
- [x] ✅ **MIDR 会话只承载 BGP-LS——撤销 IPv4 单播（2026-07-21 完成）**：换组实验揪出真 bug——FRR 建 peer 时按 `bgp->default_af` **自动附送 IPv4 单播**（发生在 `peer_remote_as()` 内部、无从阻止），MIDR 多跳会话由此把远端路由以更短 AS path 注入 underlay（把 5 跳伪装 1 跳），邻居改指后形成**递归下一跳环路**（控制面无环、转发面成环；实测 g1c 换群后 g1b↔g1c 互指、g2c 探测 loss=1.0）。**修复**：新增整形 helper `midr_nds_ctrl_setup_overlay_peer`（multihop + update-source 绑本端 transport + 激活 BGP-LS + `peer_deactivate(AFI_IP, SAFI_UNICAST)`），自动建连 `midr_ctrl_connect` 与手动命令 `midr neighbor` 两路径收编共用——顺带补齐手动路径原缺的 update-source。裁决原则=**谁提供转发可达性谁开 IPv4 单播**（分层模型/判据"看货不看形"/选路备忘见决策 `midr-overlay-underlay-layering.md`）。10 节点实测旧败新过：动态会话 IPv4 段消失（旧 17/20 条前缀）、Link-State 照常（各收 160-182 条）、g1b 到 .23 始终走 g1a 不再改指、ping 全通、.23 探测 loss 1.0→0.0、往返换组无残留。**顺带定命名约定**：今后新函数前缀 `midr_nds_<层>_`（如 `midr_nds_ctrl_`），owner+层双信息，DEFUN 除外、旧函数不批量改。

- [x] ✅ **⑦ 会话归属守卫一揽子（2026-07-22 完成，原"删除守卫三件套"升级）**：⑥ 收尾时定的"删除守卫三件套"经重评发现诊断不全——问题不是"删除缺守卫"，而是**全链路缺"这条会话是谁的"判断**，共 **4 个洞**，更危险的两个在**建连侧**：③ `midr neighbor` 撞已有 underlay peer → `peer_remote_as` 复用+静默改 AS + 整形把活 underlay 会话就地改造成 overlay（路由没了会话还在，最隐蔽）；④ `midr_ctrl_connect` 两道去重都不查 LS（第二道 `midr_node_established_peer` 注释"已激活 BGP-LS"是没查证的假设）→ 运维会话没开 LS 时邻接静默坏。**统一判据 `midr_nds_peer_is_overlay`（四处守卫共用）**：双条件=标记 `PEER_FLAG_MIDR_OVERLAY`（bgpd.h `peer->flags` 块 bit 51，只由整形 helper 设）∧ 除 BGP-LS 外无激活地址族（签名）。弃"登记表"（易漏销）、弃 `is_adjacent` 当标记（节点级"关系"≠会话级"出身"、借用运维会话时分叉）。**总原则运维优先**：自动侧对运维会话只拒绝+告警、绝不改删。**六步**：S1 判据 helper+标记位／S2 `no midr session` 守卫／S3 `midr session` 撞车守卫（拦在 `peer_remote_as` 前）／S4 `midr_try_disconnect` 守卫／S5 两道去重（第一道分类告警、第二道收紧"Established∧已激活 LS"否则另建、改调用点不动 `midr_node_established_peer`）／S6 `no midr session` 升级清账（wrapper `midr_nds_detach_by_locator` 走 `midr_nds_detach_node` 全套）。（命令名为 Q5 改名后的现名，实现当时尚称 `midr neighbor`。）**开放问题留下轮/与队友对**：Q1 洞④坏邻接是否连 `is_adjacent` 处置（牵动 CL 输入，本轮只告警）、Q4 同群拆会话语义+LS 可达性纳入 CL 输入。（**Q5 `midr neighbor`→`midr session` 改名已于 07-22 单独实施**：旧名保留 `ALIAS_DEPRECATED` 隐藏别名过渡，`show midr neighbors` 不改，见决策 §6 Q5。）改动 6 文件（bgpd.h + bgp_midr.{c,h} + bgp_midr_ctrl.{c,h} + bgp_midr_vty.c）。**12 节点 clab 旧败新过实测全 PASS（07-22）**：E3/E5/E6 旧败复现 + E3/E3b/E5/E6/E7/E9 新过 + 轮 A JOIN 群 1 / 轮 B CREATE 群 4 回归不回退。**踩坑**：标记位初版误定义在 bgpd.h 的 af_flags 块 bit 37，与 `peer->flags` 块的 `PEER_FLAG_CAPABILITY_FQDN`（默认置 1）撞位、判据恒真——E3b 实抓，挪到 `peer->flags` 块 bit 51 修复。方案细节+验证表见决策文档 §6。

- [ ] ⏳ **分家候选决策：underlay 撤 LS + MIDR 邻接一律自建 transport 会话（2026-07-23 立条，想法阶段、等用户拍板后启动）**：现状"有现成 LS 通道就借，没有才自建"（两道去重）依赖 underlay 会话兼职承载 LS 全局泛洪（lab 手工 activate，过渡态）。终态方向 = 会话激活策略分家（underlay 只载 IPv4 / MIDR 会话只载 LS——07-21 撤 IPv4 已做一半），业界 EVPN/VXLAN 同形态。**红线：禁止单切"不复用"而不做分家**——那等于退回 07-03 修掉的直连双会话 bug（两条会话都载 LS、NLRI 双份）。**前置** = 跨群传播通道（rep 互联？经引导节点中继？）+ 分范围泛洪，与第二组 §8 传播范围改造绑定排期；**第一步** = rep 间手动双会话预演实验（零代码：撤 underlay activate + `midr session` 手建 rep mesh，改法/观察点/边界见 `docs/两问分析-引导节点意义与建连复用.md` §3.2）。完整论证（对照表 / EVPN / RON 对照）见同文档 §2；对第二组的问法见 `docs/对接第二组-承载会话契约与分家议题.md` 议题 ③。
- [ ] **RFC 8212 默认策略会拦死 MIDR（2026-07-23 发现，真实部署/交付前必须解决）**：FRR 对 eBGP 默认"无显式进出策略则双向全拦"（RFC 8212，检查在 `bgp_route.c:2590` 出向 / `:5886` 入向），且经查代码核实 **link-state NLRI 走同一条常规收发路径**（`bgp_ls.c:767` 进 `bgp_update`）——目标网络若开着 8212（真实运营网安全实践），MIDR 自建 overlay 会话没配任何策略，LS 直接被拦死、MIDR 跑不起来；**"借用运维会话当 LS 通道"同样中招**（策略按地址族挂，运维配的 IPv4 策略不覆盖 LS 地址族）。lab 每台都配了 `no bgp ebgp-requires-policy` 故从未暴露。**三方案初评**：① 部署约定关 8212——最省事但等于要运维放弃防泄漏保护，只配当短期垫片；② 整形 helper `midr_nds_ctrl_setup_overlay_peer` 给自建会话的 LS 地址族程序化挂 permit 过滤器——先要查证 filter 结构对 link-state 地址族是否可用（CLI 层 LS 块能不能配 route-map 都存疑）；③（倾向）8212 检查处对 MIDR overlay 会话豁免（判据现成：⑦ 的 标记 ∧ 只载 LS）——立场可辩护：8212 防的是**转发面路由**泄漏，BGP-LS 是拓扑数据库同步、不进转发表，语义上本不在保护对象内；**代价 = 动共享路径代码**（`bgp_route.c` 那两处是所有地址族、所有邻居每条路由收发都经过的公共函数，IPv4 underlay 也走——改错砸整个 bgpd 而非只 MIDR，且核心文件上游改动频繁、fork 合并上游易冲突），对比方案 ② 只动自家整形 helper 影响面小。已在对接材料附带周知第二组（LS 地址族是否应受 8212 约束，征其立场）。lab 不受影响、不阻塞当前工作。
- [ ] ⏳ **合并 `feat/wlk-keepalive` 时必做：SUSPECT 闸门 × bootstrap failover 的死心回调适配（A7，2026-07-27 立条防忘）**：wlk liveness 分支（`e6581c607b`）评审发现的**交互 bug**，单看两边代码都合理、合并才发作——我方 07-20 failover 的"换下一个候选"由 ctrl 重传耗尽的「死心」回调（`midr_join_bootstrap_failed`）驱动，join 状态机自己只等"响应到了"或"重传 5 次耗尽"两种信号；他的 SUSPECT 闸门把发往嫌疑候选的请求**拒发/从挂起队列抽走**——队列里没有条目，"重传耗尽"永不发生、死心回调永不触发，没人挪游标，join 静默卡死（一句话：负责跳过候选的人被一起跳过了）。**修法（我方侧，合并时做）**：两处闸门命中 REP_LIST_REQ 时直接调既有死心回调（"取消视同死心"），failover 照常换候选；配验证用例 L5（join 期把当前 bootstrap 候选打成 SUSPECT，确认仍切到下一候选而非静默卡死）。漏掉的后果=引导节点恰好被怀疑时新节点入网无声挂住，极难排查。机理详解/合并预案见 `/home/tukumi/SYN/wlk-keepalive-merge/`（旧 plan §3 A7、答疑 65/71/84，预案步骤 2）；给 wlk 的工程对接文档见 `docs/keepalive分支合并前的工程对接.md`（07-27，usable 撒点收敛请求+疑惑清单），合并等其回应后启动。
- [ ] ⏳ **"overlay 是否含转发面 / 分群消费方"定位待确认（2026-07-23 立条，双落点）**：MIDR 目前的"overlay"只有**控制面**（LS 会话图 + 探测 + 分群决策），无转发面（数据包按群/rep 路径封装绕行）。工程上现阶段自洽（NDS/PM/CL 交付物均为控制面功能）；定位上需趁早对齐——① "建 overlay 网络"的说法按业界口径隐含转发面预期，验收口径要一致；② 分群结果的**消费方**（选路/调度/编排？）决定 CL 阈值（20ms/5%/≥5 链路）的最终依据；③ 终态若要转发面会引入封装/数据面性能/与 underlay 路由互作等约束（07-21 递归下一跳环路即两面互作的预演），越晚定越贵。**落点**：本条（主文档）+ 对接第二组议题 ④（转发面/传播归第二组负责，见 `docs/对接第二组-承载会话契约与分家议题.md`）；导师/组会层面另行同步验收口径。
- [ ] ⏳ **第二组 `midr_peer_session_request()` 实现缺口跟踪（2026-07-30 立条，防对方遗忘）**：核对其 `feat/pc-ls-propagation` 分支代码（他们的 bgp_midr.c）发现实现落后于其接口文档 §3.2——`update_source` / `ebgp_multihop` / `password` / `policy_tags` 四个可选字段一律 `-ENOTSUP`；不撤 FRR 自动附送的 IPv4 单播（我方 07-21 递归下一跳环路那个坑在他们实现里原样敞着）；`release()` 只 `peer_deactivate` 不删 peer（其文档说「必要时删除 peer」）。我方 overlay 会话是 loopback 多跳 eBGP，multihop + update-source 是硬需求——**补齐前换用其封装不可行**，我方继续用自己的整形 helper（对接轮 4 时自行 `peer_activate(AFI_BGP_LS, SAFI_MIDR_LS)` 激活 (4,9)，其分支 `SAFI_MIDR_LS=9` 为新编号、纯代码激活无 CLI）。已以问题 #10 列入待发第二组的问题清单（见 `docs/对接第二组-7-24接口答疑与分轮计划.md` §5），等答复（排期未到 or 有意裁剪）。背景：对方口头说过「代码基本完成」，此缺口是实测反例，记档防双方遗忘。
- [ ] ⏳ **wlk ASN 工具箱尚无人调用（2026-07-30 立条）**：§8W 三件套（ip2asn / tier1 / 异步 traceroute）除 20 条 CLI 外零调用方——「ASN 还没用上」。集成点待定（给 CL 选群/选 rep 提供 AS 路径参考？给 PM 探测路径做 Tier-1 判定？），排期在第二组对接主线之后；定集成点前它保持平行自治（改主链不必顾及）。

---

## §8W wlk 模块记录区（ASN 测量三件套 · 队友交付，非 NDS/PM/CL 主链）

> 独立记录队友 wlk 交付、2026-07-24 并入本地 TsingHua 的 **ASN 测量工具箱**。之所以单列一区：它命名空间是 `midr_*`（**非**我方的 `bgp_midr_*`），不挂 `bgp->midr_info`、不进 NDS/PM/CL 任何 I-x 接口、除 CLI 外无人调用——与主链完全平行。改我方 MIDR 代码时**不必**顾及它；反之它自成一体。格式仿 §8 待办。

- [x] ✅ **合并落地（2026-07-24）**：源 = 组仓库 `feat/wlk-midr-asn` 单提交 `1dffe6f76b`（作者 Wang_LK）。10 个新文件逐字节移植——`bgpd/midr_ip2asn.{c,h}`（IP→ASN 快照库）、`bgpd/midr_tier1.{c,h}`（Tier-1 路径判定）、`bgpd/midr_tier1_vty.{c,h}`（CLI）、`bgpd/midr_trace_observer.{c,h}`（traceroute 观测器）、`tests/bgpd/test_midr_tier1.{c,py}`（8 用例单测）——外加 3 处挂接补丁（`bgp_vty.c` 的 include/config_write/vty_init、`bgpd/subdir.am` 登记 4 源+4 头、`tests/bgpd/subdir.am` 登记测试）。**验证**：`make bgpd/bgpd` 通过、单测 8/8 PASS、CLI 冒烟全绿（ip2asn 两种行格式+最长前缀+v6+未命中、tier1 手动私有 ASN 忽略+命中检出、auto traceroute 端到端不崩、`midr ip2asn file` 持久化进 running-config、现有 MIDR 命令无回归）。
- [x] ✅ **第二次交付合并（2026-07-27）**：源 = 同分支新增单提交 `d9a4fd3ddf`（+6266/−376，17 文件）。两大块：**异步 traceroute**（新增 `midr_trace_exec.{c,h}` posix_spawn 执行器 + `midr_trace_scheduler.{c,h}` 2107 行调度器——队列/并发闸默认 4/排队 5s+执行 35s 双超时/正 5min+负 15s 结果缓存/同目标合并/历史/统计，observer 改为"查缓存、miss 即后台派活立刻返回"，**popen 同步阻塞已根治**）+ **ip2asn 增量更新**（generation 代际 + `midr ip2asn update file` 事务：magic/UPDATE-ID/BASE-GENERATION CAS 校验、ADD/REPLACE/DELETE、validate-only 干跑、失败整体回滚、dirty 标记）。挂接进 `bgp_main.c`（SIGCHLD 信号表）/`bgpd.c`（init/terminate）/`configure.ac`（`--with-midr-traceroute` + posix_spawn 探测）。**⚠ 合并时对他文件动了两刀（均已记档待反馈 wlk）**：① json-c 0.13 兼容（`json_object_new_null()` 需 json-c ≥0.14，20.04 链接失败 → 改 `json_object_array_add(array, NULL)` 语义等价）；② **真 bug**——本 fork（含组仓库）的 `argv_find` 是 `i = *index` 起始下标变体（上游是 `i = 0`），他 5 处 `int idx;` 未初始化 = 栈垃圾当下标 → ASLR 相关段错误（`midr ip2asn file` 一敲就崩，gdb 抓栈定位）或可选 token 静默失效 → 统一改 `int idx = 0;`。**验证**：三套单测全 PASS（原 tier1 8 用例 + 新 ip2asn 事务 + 新 parser）、冒烟全绿（降级面/增量更新 7 分项/dirty 守卫/持久化/旧命令无回归/SIGTERM 干净退出）、netns cl-test 回归 PASS。合并全程审查记录：`SYN/wlk-midr-asn-merge/REVIEW-d9a4fd3ddf审查结论.md`。
- **三件套功能**：① **IP→ASN 快照库**——从 CAIDA prefix2as 风格文本（`前缀/len asn` 或 `addr len asn` 两种行格式）加载进 v4/v6 radix 树、最长前缀匹配；**全局单例**（不挂 bgp 实例），加载失败整库回滚，`midr ip2asn file <path>` 写进 running-config；**07-27 起**支持 generation 代际与事务化增量更新（见上）。② **Tier-1 判定**——判某路径是否过 Tier-1 骨干，输入可为观测 ASN 序列或 BGP AS_PATH；内置 8 个种子 ASN（174/1299/2914/3257/3356/6453/6762/6939，版本号 `midr-common-tier1-seed-2026-07`，注释声明生产应换 CAIDA clique 快照）；归一化连续去重、私有 ASN/AS0/联邦段忽略并计数，结果带降级 flags + 命中列表。③ **traceroute 观测器**——**07-27 起异步**：调度器后台 `posix_spawn` 跑 `traceroute -n -m 30 -q 1 -w 1`，事件循环流式解析，逐跳查①得 ASN 序列喂②；结果进缓存供查询/轮询。
- **命令表**（07-27 起 6 条 → 20 条，show/clear 类均带 `[json]` 或按需）：
  - **ip2asn**：`midr ip2asn file WORD [discard-runtime-updates]` / `no midr ip2asn file [discard-runtime-updates]`（CONFIG；库 dirty 时须显式带 discard 才准重载/清空）、`midr ip2asn update file WORD [validate-only]`（ENABLE，事务增量更新）、`show midr ip2asn`（库状态：条数/generation/dirty/最近更新与重置审计）、`show midr ip2asn <ip>`（单地址查 ASN）。
  - **traceroute（异步）**：`show midr traceroute <ip> [refresh] [json]`——首问返回 `queued/running`+job id，稍后再问命中缓存；`refresh` 强制重测；`show midr traceroute job WORD`（按 job id 轮询）、`show midr traceroute scheduler`（调度器状态/统计）、`clear midr traceroute cache [<ip>]`（ENABLE）。
  - **tier1**：`show midr tier1 <ip> [refresh] [json]`（异步同上，附 Tier-1 判定）、`show midr tier1 job WORD`、`show midr tier1 <ip> observed-as-path ASN...`（手动喂序列，同步）。
  - **调参**（CONFIG，写 running-config）：`midr traceroute concurrency (1-32)` / `queue-limit (1-4096)` / `queue-timeout (0-60)` / `timeout (1-120)` / `cache ttl (0-86400)` / `cache negative-ttl (0-300)` / `cache max-entries (0-65536)`。
- **可复用 API**（想在自家代码里调）：`midr_ip2asn_lookup(&addr,&asn,&matched)`（`bgpd/midr_ip2asn.h`，前提先 `midr_ip2asn_load_file()`）；Tier-1 三入口 `midr_tier1_observed_path_check()`（喂 ASN 序列）/ `midr_tier1_aspath_check()`（喂 AS_PATH）/ `midr_tier1_target_check()`（给 IP 全自动，`bgpd/midr_tier1.h`），共用种子表 `midr_tier1_common_seed_202607`、结果读 `struct midr_tier1_result`。observer 回调 `midr_tier1_observer` 是留给以后接自动化测量的钩子。
- ~~⛔ 红线：traceroute 同步阻塞~~ → **✅ 07-27 第二次交付已根治**（popen 全删，posix_spawn + 事件循环异步化）。**新的使用约定取代旧红线**：
  - **调用不再卡主线程**，但语义变为"问一次、没有就先走"——`midr_trace_observe_path()` / `midr_tier1_target_check()` 首次必返 −1（miss）并后台派活，**要再调一次才拿得到结果**。将来接主链的调用方须写成"这轮问不到下轮再问"的轮询风格。CLI 同理：`show midr traceroute <ip>` 首问给 job id，稍后再问。
  - ⚠ **环境门槛（我方环境实测全灭）**：执行器编译闸要求 **glibc ≥ 2.34**（`posix_spawn_file_actions_addclosefrom_np`）；宿主 WSL 与 clab 镜像均为 Ubuntu 20.04 / glibc 2.31 → 调度器 init ENOTSUP，**异步 traceroute 在我方环境全部降级为"优雅不支持"**（`show midr traceroute scheduler` 显示 `Ready: no`、请求报 `unsupported`、不崩不漏——已实测）。ip2asn 增量更新不受影响。另注意：**7 条 `midr traceroute` 调参命令在降级环境会灌配置失败**（scheduler 未初始化报 ENODEV）——别把它们写进要部署到 20.04 的 frr.conf。
  - 关机路径：`bgp_terminate` 在"仍有 traceroute 子进程"时同步收割最多 2s（降级环境不 spawn、无感）；SIGCHLD 进了 bgpd 全局信号表（只收自己注册的 PID，不碰 FRR 其它子进程，已核）。
- [ ] ⏳ **后续（未做，非本次范围）**：① 把 Tier-1 判定真正接进 MIDR（observer 已非阻塞、技术障碍已除，剩判据/权重设计，需与 CL owner 对齐）；② ~~内存用 `MTYPE_TMP`~~ **✅ 07-27 交付自带专用 MTYPE ×8**（仅 vty 短期临时仍 MTYPE_TMP，合规）；③ 种子表换权威 CAIDA clique 快照；④ 已知小瑕：`show midr tier1 <ip> observed-as-path ASN... json` 这一「vararg + 尾部 [json]」组合被 vtysh 前端拒（FRR 已知局限、直连 daemon 可用、cosmetic）；⑤ **待反馈 wlk**（详见 `SYN/wlk-midr-asn-merge/REVIEW-d9a4fd3ddf审查结论.md`）：环境门槛两条线（glibc 2.34 / json-c 0.14，组内标准环境 20.04 都踩不过）、argv_find 未初始化 idx 真 bug（我方已修 5 处，组仓库侧同样中招）、快照全量加载超长行截断隐患。

---

## §9 疑惑点（存疑待讨论，区别于上面“确定要做”的待办）

1. ~~**E-1 每个探测周期都重发一条 Link NLRI**~~ → **✅ 2026-07-23 已解决（去抖落地）**：原疑惑=每测一次性能就通告一次、稳态频率偏高。归属早已定（与第二组线上会议共识：对方不希望高频小变化通知，**发前去抖归第一组**），本轮实施完毕——判断落 I-5、比较基准=上次发出的快照、真变化才发、30s 兜底保传播；实测稳态重发 450→15 条（抑制 96.7%）。详见 §8 对应 ✅ 条目与决策 `docs/decisions/midr-i5-debounce.md`（含实施期挖出的两个设计缺陷：兜底假通知、bw_score 旁路）。

2. **预置信息交换传输选型（UDP+BGP-LS vs TCP/L3ND）——✅ 已定向（2026-07-09）**：选**方案 C**，列表交换（REP_LIST/MEMBER_LIST）迁 **TCP 短连接**，PEER_REQUEST/PM 留 UDP——详见 `docs/decisions/midr-preexchange-transport-udp-vs-tcp.md`（原 `PENDING-` 前缀已去）。历史脉络：07-06 因两个输入未知而挂起（①群规模上限、②能力是否进 UDP）；07-09 输入①以"网络规模成百上千节点（导师口径）"落定（REP_LIST 也撞尺寸墙），输入②随 TCP 流式消解为纯功能问题（归 CL 真实化时定）。实施登记在 §8 待办「控制通道列表交换迁 TCP」。

3. **⑦ 会话归属守卫留下的三个开放问题（2026-07-22，⑦ 实施时明确不做）**——⑦ 本体（四处守卫 + 双条件判据）已完成并实测，详见 §8 对应 ✅ 条目与决策 `docs/decisions/midr-overlay-underlay-layering.md` §6。以下三条是它带出、本轮刻意不做的：

   - **Q1 坏邻接是否连 `is_adjacent` 一起处置（需 CL owner 拍板）**：场景=运维会话占了某节点的 transport 地址、又没激活 BGP-LS，此时 MIDR 对该节点的 LS 通道实际不通、邻接是坏的，但本轮只打 warn。更进一步的做法是干脆不把该节点标 `is_adjacent`（让 CL 视为无链路）——但 `is_adjacent` 是 CL/PM 的直接输入（CL 入群统计按它筛好链路，`bgp_midr_cl.c:249`；PM 探测循环也拿它当开关），动它会让该节点从 CL 统计与 PM 探测里整个消失、入群计数变少（本该 JOIN 可能判成 CREATE）。**要不要这个影响，归 CL owner 决定。**
   - **Q4① 同群拆会话的语义（需 CL owner 拍板）**：手动 `no midr session` 拆掉同群某节点的会话后，账（`is_adjacent`/探测/link）清干净、节点条目本身仍留在表里。问题是**接下来算什么语义**——现状是"三不像"：既非"临时拔线"（没有任何机制保证它尽快自愈：对端每 5s 的 keepalive NLRI 只刷新字段，收包路径仅在**群号变化**时才重跑发现/建连），也非"持久排除"（下次任一重收敛事件——任一侧改群号、CL 判 JOIN 跑 connect_group、对端重启被当新节点、对端发来 PEER_REQUEST——就会悄悄把会话建回来）。**要定成哪种**：定"临时"就得补重连机制；定"持久"就得引入排除名单级的新状态，且**与 CL 的 LEAVE 分支（至今 stub、状态语义待定）是同一问题域**。
   - **Q4② "LS 通道可用性纳入 CL 输入"——❌ 经推敲不成立，仅存档以免重复提出**：原担心是"PM 探测走 UDP、不经 BGP 会话，所以 LS 通道坏掉时链路指标依然漂亮，CL 会把一条传不了拓扑的边当好边计数"。**但这个中间态站不住**：若泛洪另有路径到达该节点，则拓扑交换实际正常、该边确实是好边，CL 计数没错；若无其他路径，则该节点的 Node NLRI 谁也收不到（**包括本节点**），其条目 15s 未刷新即老化出表并触发 NODE_CHANGE，CL 重新评估时它根本不在候选里——**系统自行剔除，无需额外喂输入**。且真正的修复在源头而非事后告知：**S5 第二道去重收紧**（现成会话未激活 LS 就不算"已可达"、照常另建 transport 会话）已把这类边的通道直接修通（E9 实测：链式拓扑末端的 g1e 原会因唯一链路不载 LS 而从泛洪掉线，新码另建会话救回）。故**不新增 CL 输入维度**。
   - **Q3 locator 漂移导致的会话泄漏（记档不修）**：MIDR 给节点 X 建的会话按"建连当时"的 transport 地址为键存放；若 X 之后换 transport（TLV 1188 重通告新地址），节点表更新成新地址，而旧会话仍挂在旧键下——将来拆连时代码拿**新**地址去查、查不到旧会话，那条旧会话**永远没人拆**（泄漏）。读码推断、未实测（实验拓扑里节点不换 transport）。**处置：本轮不修，先记档**；将来要修需先补一个"换 transport 后旧键会话是否残留"的实验（E8）证实，再决定是按 router-id 反查兜底还是在 transport 变更时主动迁键。

4. **⚠ 承载会话契约（给第二组：origination 移交前必须一起核实）**——这条是既有实现行为，此前从未写进文档，2026-07-22 补记。

   **契约**：一条 MIDR 邻接的**承载会话**定义为"到该节点 router-id 的、已激活 BGP-LS 的 Established peer"，取用方式 `midr_node_established_peer(bgp, &node_id)`。它**可能是 MIDR 自建的 transport 多跳会话，也可能是复用的运维直连会话**（键为链路地址而非 transport），二者都合法——**不保证"MIDR 邻接"与"transport 键会话"一一对应**。

   **来由**：`midr_ctrl_connect` 建连前有两道去重——第一道按 locator（transport，无则回落 router-id）查地址占用；第二道按对端 **router-id** 查"有没有任意地址上的、已激活 LS 的 Established 会话"，命中即复用、不另建。第二道正是为消灭"直连对之间双会话"而加（见 `docs/decisions/midr-connect-dedup-router-id.md`）。故直连同群节点通常复用运维的链路会话，只有非直连成员才建 transport 会话。**第三种情况**：对方 transport 地址已被未激活 LS 的运维会话占用时，MIDR 建不了（BGP 一地址一会话）也不得改运维会话，只能告警——此时该邻接无直达 LS 通道（可用性由泛洪兜底，见上条 Q4②）。

   **待与第二组核实的点**：E-1 构造 Link NLRI 时是**拿承载 peer 去构造的**（`bgp_ls_originate_bgp_link(bgp, peer, ls_attr)`）。同一条邻接，承载 peer 是"MIDR 自建 transport 会话"还是"复用的运维链路会话"，**送进去的 peer 对象不同**——这是否会导致产出的 Link NLRI local/remote descriptor 不同（接口地址 / link identifier；注意 bgpd.h 另有 `PEER_FLAG_LS_LOCAL_LINK_ID`/`LS_REMOTE_LINK_ID` per-peer 机制），**本文档作者未核实 `bgp_ls_originate_bgp_link` 内部映射，不下断言**。origination 移交给第二组时应一并确认；若确有差异，需约定"同一邻接的 Link NLRI 描述符来源"以免同一条边因承载会话不同而产出两种描述。

5. **群生命周期语义空洞：退役群号会被复活（归 CL owner，2026-07-31 轮 1 评审追问记档）**。设计意图"已退役的群号不再出现"目前有两个破口——① **CREATE 复用**：取号规则 = 视图内最大群号 +1，群 4 解散后视图 max 回落，下一次 CREATE 又造出 4（既有已知项，对接第二组轮 5 计划中列为"知会 CL owner"）；② **配置复活**：运维静态配置一个已解散群的群号，节点照常通告——全网视图凭空出现一个无人纠错的"单人群"（CL 稳态三分支是 stub，不存在"我的群里没别人/没 rep"检测，节点自己也不会发现）。相邻空洞：手动 `midr bootstrap` **不查配置群号**（种子自举有 `local_group_id != 0` 守卫，手动入口没有，`bgp_midr_nds.c` `midr_join_via_bootstrap`），配置了群号的节点敲 bootstrap 后 join 照跑、CL 决策会**静默覆盖**配置群号。**处置**：均不在对接轮次内修——②③ 已记入退网语义决策文档的边界节（`midr shutdown` 收敛为退网 07-31 已拍板，见 `docs/对接第二组/轮1/交接-轮1收尾执行.md` 任务 4；决策文档落地时成文），轮 5 知会 CL owner 时与 ① 一并提。候选方向（仅记不选）：入网时查视图验证群存在 / 交未来 CL 稳态纠错 / 运维自负。

---

## §10 低优先级备忘

> 值得留意但不急的事项，2026-07-31 轮 1 评审设立（与 §8 待办、§9 疑惑点的区别：这里的条目既不排期也不待讨论，只求别被忘掉，碰到相邻代码时顺带看一眼）。

1. **router-id 中途修改没有事实表挂钩**。对接第二组的本地事实表（`struct midr_nds_facts`）只在 5 个身份变化点刷新（轮 1 收编的那五处：能力位 / 群号 / transport 设置与清除 / shutdown 与 rejoin），运维中途敲 `bgp router-id` 不在其列，事实表不会跟着 refresh；shim 期没有影响（NLRI 生成读的是实时 `bgp->router_id`），但轮 3 的 `midr_topology_snapshot_get()` 会拿到旧值。既定"暂不改 router-id"，故仅备忘——轮 3 实现 snapshot 时顺带看一眼。

2. **transport-address 是低频配置项**。典型是部署时配一次 loopback，之后只有重编址/迁移维护才动。轮 1 给它接的上报路径（设置与清除各一处）是为**正确性完备**而设，不是高频场景——将来若为"身份变化"做频率控制/批量合并之类的优化，不必把它算进热路径。

3. **引导节点负载弱提示（备胎，不算待办，2026-08-05 群间保底定稿附带）**。挂靠选台先上纯哈希（代表按自己 router-id 定名单起点、顺次取 K，零协调自然分散）；实测负载不均再考虑"弱提示"——引导在 BOOTSTRAP_LIST 应答里捎带当前客户数、代表在哈希候选内优先挑低的。是提示不是协调，无需一致性；不做强协调（分布式一致性复杂度倒挂）。

---

## 附：提交说明

本仓库 `TsingHua` 是作者的独立子仓库，专用同步命令 `SYNLS -thu "<说明>"` 推送到**作者自己的** `Tukumij/FRR_TsingHua`——**不是项目组仓库**。把本文档与代码并入**项目组仓库**是另一步手工操作（按项目组的协作流程）。
