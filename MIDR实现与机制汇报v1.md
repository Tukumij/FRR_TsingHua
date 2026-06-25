# MIDR 实现与机制汇报 v1

> 面向**协作队友 / 其他模块负责人**：讲清「我这边已经落地的实现与机制」——做了什么、命令背后怎么跑、数据结构长什么样。
> 与 `模块对接文档v1.md`（外部模块「怎么读我的数据」）、`NDS接口对接文档v1.md`（内部 I-1/I-3/I-5/I-7 接口）互补，不重复。
> **范围**：只讲**已落地**部分；PM 探测 / CL 聚类 / E-1 Link NLRI origination 为 stub，仅在末尾一句带过。

---

## §0 总体概述

MIDR 是 bgpd 内、**基于 BGP-LS（RFC 9552）** 实现的邻居发现与分群特性。所有状态挂在 `bgp->midr_info`（`struct bgp_midr`），与 BGP-LS 的 `bgp->ls_info` **平级、互不嵌套**。

数据怎么流动：本节点把「自己是谁、属哪个群、有什么能力、可达地址」编码进 **BGP-LS Node NLRI（自定义 TLV 1185/1187/1188）** 周期性自通告出去；收包侧把别人的 Node NLRI 填进本地**节点表**；新节点加入则走一条独立的 **UDP 控制通道（端口 5859）** 做**分层发现**，只与本群成员建 BGP-LS 会话。

```mermaid
graph LR
    subgraph SN["本节点 bgp→midr_info"]
        GV["节点表\nglobal_view→nodes\nmidr_node_hash"]
        TMR["定时器\nkeepalive 5s / expire 15s"]
        JOIN["分层发现状态机\nUDP 控制通道 5859"]
    end
    PEER["远端 MIDR 节点"] -->|"BGP-LS Node NLRI\nTLV 1185/1187/1188"| RX["收包\nmidr_nds_on_node_nlri()"]
    RX --> GV
    TMR -->|"midr_propagate_self()"| TX["发包\nbgp_ls_originate_bgp_node()"]
    TX --> PEER
    JOIN -->|"REP_LIST / MEMBER_LIST\nPEER_REQUEST"| PEER
```

### 全篇地图：`struct bgp_midr`（挂在 `bgp->midr_info`）

```c
struct bgp_midr {
    struct bgp *bgp;                       /* 反向指针 */

    /* === NDS：节点表（全局视图） === */
    struct midr_global_view *global_view;

    /* === PM（stub，待填充） === */
    struct hash *probe_contexts;

    /* === CL：本地身份 + 群代表目录 === */
    uint32_t local_group_id;               /* 本节点群号 (TLV 1185) */
    uint32_t local_capabilities;           /* 本节点能力位图 (TLV 1187) */
    struct list *rep_dir;                  /* 群代表目录 midr_rep_entry */
    midr_global_view_cb cl_callback;       /* I-3 回调（CL 注册，stub） */

    /* === 本地可达地址 (TLV 1188) + 优雅下线 === */
    struct in_addr local_transport_addr;
    bool transport_addr_set;
    bool shutdown;                         /* 优雅下线：停止自通告 */

    /* === TLV 序列号（防回退） === */
    uint32_t perf_seqno;                   /* TLV 1186 */
    uint32_t cap_seqno;                    /* TLV 1187 */

    /* === 定时器 === */
    struct event *t_keepalive;             /* 5s 重发本地 Node NLRI */
    struct event *t_expire_check;          /* 扫描过期节点 */
    struct event *t_periodic_sync;         /* CL 周期重评（stub） */
    struct event *t_probe_timeout;         /* PM（stub） */
    struct event *t_pm_probe;              /* PM（stub） */

    /* === 新节点加入（bootstrap，UDP 分层发现） === */
    union sockunion bootstrap_su;
    as_t bootstrap_asn;
    bool bootstrap_set;
    bool join_in_progress;
    uint32_t join_group_id;
    uint32_t join_members;

    /* === 控制通道（UDP 5859，独立于 PM） === */
    int ctrl_sock;
    struct event *t_ctrl_read;
    struct list *ctrl_pending;             /* 待重传请求 */
    struct event *t_ctrl_retx;
};
```

### 落地边界

| 已落地（本文展开） | 待填充（stub） |
|---|---|
| NDS 节点表 + 自通告 + 老化定时器 | PM 探测（probe_contexts / t_pm_probe） |
| BGP-LS 收发包挂接 + MIDR TLV 1185/1187/1188 | CL 聚类决策（cl_callback / I-7） |
| 分层发现（UDP 目录 + 群代表表A + 反向建连） | E-1 Link NLRI origination（TLV 1186 已有 wire codec，未接通） |

### 命令总览（导航）

| 命令 | 作用 | 见 |
|---|---|---|
| `midr group-id <N>` | 设本节点群号，触发自通告 | §1 / §2 |
| `midr transport-address <IP>` | 设本节点可达地址(TLV 1188) | §1 |
| `midr role group-rep` | 置「群代表」能力位(TLV 1187) | §2 / §3 |
| `midr role bootstrap` | 置「引导节点」能力位 | §3 |
| `midr shutdown` | 优雅下线（withdraw 自身） | §1 |
| `midr rep group <GID> transport <IP> remote-as <ASN>` | 引导节点登记群代表目录 | §3 |
| `midr bootstrap <IP> remote-as <ASN>` | 新节点经引导加入（分层发现） | §3 |
| `show midr nodes` | 看节点表（全网学到的节点） | §1 |
| `show midr neighbors` | 看实际 BGP-LS 会话邻居 | §1 |
| `show midr join` | 看加入进度 | §3 |

---

## §1 NDS 节点表与自通告

### 数据结构

节点表的元素——一条「别人/自己」的节点记录：

```c
struct midr_node_entry {
    struct prefix node_id;        /* 哈希键 = 节点 router-id（身份） */
    as_t asn;                     /* AS 号（建连用） */
    uint32_t group_id;            /* 所属群 (TLV 1185)，0=未分群 */
    uint32_t capabilities;        /* 能力位图 (TLV 1187) */
    uint64_t cap_seqno;           /* 能力序列号（防回退） */
    struct in_addr transport_addr;/* 真实可达地址 locator (TLV 1188) */
    bool has_transport_addr;      /* 无则回退到 node_id */
    time_t last_seen;             /* 最后保活时间（本地时钟） */
    bool is_group_rep;            /* 是否群代表 */
    bool is_self;                 /* 是否本节点条目 */
    struct midr_node_hash_item hash_item;
};
```

全局视图，把节点 / 链路 / 群映射打包：

```c
struct midr_global_view {
    struct midr_node_hash_head nodes;  /* 节点表：按 node_id 索引的哈希 */
    struct list *links;                /* 链路质量列表（PM 落地后填） */
    struct hash *groups;               /* group_id -> 节点 IP 列表 */
};
```

> **键 / locator 解耦**：`node_id`（router-id）是**身份键**——撤销（BGP-LS WITHDRAW）时只带 NLRI、不带属性，所以键必须用 NLRI 身份，而非属性里的 transport。`transport_addr`（TLV 1188）是**真实可达地址**，建连 / 探测 / 展示都用它，缺省回退到 `node_id`。取 locator 统一走 `midr_node_get_locator(e, out)`。

### 机制重点：两种「节点」如何存储

这是 `show midr nodes` 和 `show midr neighbors` 的本质区别——它们读的是**两套不同的存储**：

| | `show midr nodes` | `show midr neighbors` |
|---|---|---|
| 数据来源 | `global_view->nodes`（MIDR 自维护哈希） | FRR 原生 `bgp->peer` 链表 |
| 含义 | BGP-LS **学到的全网节点**（可能是中继转发来的，**未必直连**） | **实际建立了 BGP-LS 会话**的邻居 |
| 筛选 | 遍历哈希全部条目 | 只取 `peer->afc[AFI_BGP_LS][SAFI_BGP_LS]` 激活的 peer |
| group/cap | 条目自带 | 节点表里没有 peer 这条直接键，需**按 locator 回查**节点表补上 |

> 注意回查方式：节点表按 **router-id** 索引，但 peer 是按 **locator** 建连的——所以不能拿 peer 地址直接哈希查，而是遍历节点表、用 `midr_node_get_locator()` 比对 locator 命中。

### 机制重点：自通告与老化

- **keepalive 定时器（5s）**：周期性重发本节点 Node NLRI，让别人的节点表保持新鲜。
- **唯一发包出口** `midr_propagate_self(bgp, reason)`：所有自通告都收口到这里，集中 shutdown 守卫与 reason 日志。`reason` 取自 `enum midr_origin_reason`（INIT / KEEPALIVE / GROUP_UPDATE / CAP_UPDATE / TRANSPORT_UPDATE / REJOIN / LEAVE）。语义上除 `LEAVE → withdraw`、其余 `→ originate`。
- **`midr shutdown`** 即走 `MIDR_ORIGIN_LEAVE`，withdraw 掉自身 Node NLRI，对端随之删表。
- **expire-check 定时器（15s 阈值）**：扫描 `last_seen` 超时的远端条目并移除。

### 关键函数

```c
void midr_nds_on_node_nlri(struct bgp *bgp, struct bgp_ls_nlri *nlri,
                           struct bgp_ls_attr *ls_attr);   /* 收包入口：填/更新节点表 */
void midr_nds_on_node_withdraw(struct bgp *bgp, struct bgp_ls_nlri *nlri); /* 撤销：删表 */
void midr_propagate_self(struct bgp *bgp, enum midr_origin_reason reason);  /* 唯一发包出口 */
void midr_nds_set_group_id(struct bgp *bgp, uint32_t new_gid);   /* 改群号并立即重发 */
void midr_nds_set_capability(struct bgp *bgp, uint32_t new_caps);/* 改能力并立即重发 */
void midr_node_get_locator(const struct midr_node_entry *e, struct prefix *out); /* 取 locator */
```

**对应命令**：`midr group-id <N>`、`midr transport-address <IP>`、`midr shutdown`、`show midr nodes`、`show midr neighbors`。

---

## §2 BGP-LS 收发包与 MIDR TLV

### 数据结构：自定义 TLV 的承载字段

MIDR 三个自定义 TLV 编解码后落在 `struct bgp_ls_attr` 的成员上，并用 present 位标记存在：

```c
/* struct bgp_ls_attr 中的 MIDR 字段 */
uint32_t midr_group_id;              /* TLV 1185 */
uint32_t midr_node_caps;             /* TLV 1187 能力位图 */
uint64_t midr_cap_seqno;             /*          能力序列号（防回退） */
struct in_addr midr_transport_addr;  /* TLV 1188 可达地址 */
/* （TLV 1186 link-perf 字段 midr_delay_us/loss_rate/bw_score/perf_seqno 已就绪，E-1 未接通） */

/* present 位 */
#define BGP_LS_ATTR_MIDR_GROUP_ID_BIT        (1ULL << 45)
#define BGP_LS_ATTR_MIDR_NODE_CAPABILITY_BIT (1ULL << 47)
#define BGP_LS_ATTR_MIDR_TRANSPORT_ADDR_BIT  (1ULL << 48)

/* 能力位 */
#define MIDR_CAP_SRV6      (1U << 0)
#define MIDR_CAP_ROUTING   (1U << 1)
#define MIDR_CAP_BOOTSTRAP (1U << 2)  /* 引导节点 */
#define MIDR_CAP_GROUP_REP (1U << 3)  /* 群代表 */
```

### 机制

- **三个 TLV 均挂在 Node NLRI**：1185 group-id、1187 capability（带 seqno 防回退）、1188 transport-addr。
- **发包**：`midr_propagate_self` → `bgp_ls_originate_bgp_node()`，经 TLV setter 把 `bgp->midr_info` 的本地身份填进 `bgp_ls_attr` 并置 present 位：

  ```c
  void midr_tlv_set_group_id(struct bgp_ls_attr *ls_attr, ...);
  void midr_tlv_set_node_cap(struct bgp_ls_attr *ls_attr, uint32_t caps, ...);
  void midr_tlv_set_transport_addr(struct bgp_ls_attr *ls_attr, ...);
  ```
  setter 只负责「填字段 + 置位」，wire 编解码在 BGP-LS NLRI 层。

- **收包**：不另设报文路径，**零侵入挂在 FRR 标准 BGP-LS NLRI 解析循环**——每解析出一条 NLRI，若是带 TLV 1185 的 Node NLRI 就回调 `midr_nds_on_node_nlri()` 填表，WITHDRAW 则回调 `midr_nds_on_node_withdraw()`。

- **`redistribute connected`**：把各节点的 loopback（即 transport 地址）作为普通 IPv4 前缀注入 BGP，使 transport 地址全网可路由——与 BGP-LS 正交，BGP-LS 只管「谁是谁、怎么连」，可达性由它解决。

**对应命令**：`midr group-id`（触发自通告，写 1185）、`midr role group-rep`（置 1187 的 `MIDR_CAP_GROUP_REP` 位）。

---

## §3 分层发现（最近重点）

**目标**：替代旧版「新节点对引导建 BGP-LS、把引导的全表一次性倒过来」。新方案让引导节点退化为**纯 UDP 目录服务**，新节点按需只与**本群成员**建 BGP-LS 会话，全程不对引导建 BGP-LS、无全表倒入。

### 数据结构

```c
/* 群代表目录项：引导节点静态登记 / 新节点学到的，共用此结构 */
struct midr_rep_entry {
    uint32_t group_id;
    struct in_addr rep_transport;  /* 代表的可达地址（UDP + 建连） */
    as_t rep_asn;
};

/* UDP 5859 控制通道：5 类消息 */
enum midr_ctrl_msg_type {
    MIDR_CTRL_PEER_REQUEST = 1,      /* “请回连我” */
    MIDR_CTRL_REP_LIST_REQ = 2,      /* 新节点 -> 引导：要群代表名单 */
    MIDR_CTRL_REP_LIST_RESP = 3,     /* 引导 -> 新节点：群代表目录 */
    MIDR_CTRL_MEMBER_LIST_REQ = 4,   /* 新节点 -> 代表：要群成员名单 */
    MIDR_CTRL_MEMBER_LIST_RESP = 5,  /* 代表 -> 新节点：成员名单(表A) */
};

/* 请求帧定长 20B（PEER_REQUEST / REP_LIST_REQ / MEMBER_LIST_REQ 共用） */
struct midr_ctrl_msg {
    uint8_t version; uint8_t type; uint16_t reserved;
    struct in_addr requester_rid;        /* router-id（身份） */
    struct in_addr requester_transport;  /* 回复 / 回连用的 locator */
    uint32_t requester_asn;
    uint32_t target_group;
};
/* 响应帧变长：4B 头 midr_ctrl_list_hdr + count 个表项
 *   REP_LIST_RESP 项 = midr_ctrl_rep_item   (12B)
 *   MEMBER_LIST_RESP 项 = midr_ctrl_member_item (16B)
 * 单 datagram 上限 MIDR_CTRL_LIST_MAX(80) 项 */
```

join 状态机字段在 `struct bgp_midr` 内（`bootstrap_su` / `bootstrap_asn` / `join_in_progress` / `join_group_id` / `join_members`），控制通道字段（`ctrl_sock` / `ctrl_pending` / `t_ctrl_retx`）同。

### 六步大流程（含实测）

以 `newnode`（AS 65099，loopback 10.99.0.99）经引导 `g1a`（接口 10.0.9.1 / loopback 10.99.0.11）加入 group 1 为例：

```
① newnode → 引导 10.0.9.1     : REP_LIST_REQ     (20B)
② 引导 → newnode              : REP_LIST_RESP    (40B = 4B头 + 3×12B，3 个群代表)
③ newnode 本地               : 选定 group 1，代表 10.99.0.11
④ newnode → 代表 10.99.0.11   : MEMBER_LIST_REQ  (20B)
⑤ 代表 → newnode             : MEMBER_LIST_RESP (68B = 4B头 + 4×16B，含代表自身)
⑥ newnode → 各成员            : 逐个建连 + PEER_REQUEST（双向回连建 BGP-LS）
```

`debug bgp midr discovery` + `terminal monitor` 实测频道输出（节选）：

```
midr_ctrl: REP_LIST_RESP with 3 reps — starting join
MIDR JOIN: selected group 1 via rep 10.99.0.11 (of 3 reps)
midr_ctrl: MEMBER_LIST_RESP — connecting 3 members of group 1
midr_ctrl: PEER_REQUEST from rid ... — peering back
... rcvd End-of-RIB from 10.99.0.11/.12/.13 (IPv4 + Link-State)
```

tcpdump（UDP 5859）包长与协议精确对应，可作硬证据：请求帧 20B、REP_LIST_RESP 40B、MEMBER_LIST_RESP 68B。

### 三个角色机制

- **引导节点 = 纯 UDP 目录**：静态登记 `midr rep group <GID> transport <IP> remote-as <ASN>`（存 `rep_dir`），收到 `REP_LIST_REQ` 即回目录。**不参与 BGP-LS 泛洪、不与新节点建 BGP-LS。**
- **群代表「表A」= `midr_group_members()`**：遍历 `global_view->nodes` 按 `group_id` 过滤现算（含代表自身）。这是表A 的**唯一来源 / 单点抽象**——将来 BGP-LS 传播范围改造只改这一个函数。
- **反向建连**：新节点向各成员发 `PEER_REQUEST`，对端回连建 BGP-LS，双向打通。丢包靠 `t_ctrl_retx` 重传（PEER_REQUEST 会话 Established 终止，列表请求收到响应即销项）。

> 静态 `midr neighbor <IP> remote-as <ASN>` 与控制层自动建连（`midr_ctrl_on_node_update`）也已实现，但**默认关闭**，不在分层发现主路径内。

### 关键函数

```c
void midr_join_via_bootstrap(struct bgp *bgp, const union sockunion *su, as_t asn); /* 启动加入 */
void midr_join_on_rep_list(struct bgp *bgp);   /* 收到代表名单后：选群 + 要成员名单 */
void midr_group_members(struct bgp *bgp, uint32_t group_id, struct list *out);      /* 表A */
void midr_rep_dir_add(struct bgp *bgp, uint32_t group_id, struct in_addr rep_transport, as_t rep_asn);
bool midr_rep_dir_del(struct bgp *bgp, uint32_t group_id, struct in_addr rep_transport);
struct midr_rep_entry *midr_rep_dir_find_group(struct bgp *bgp, uint32_t group_id);
```

**对应命令**：`midr role bootstrap`、`midr rep group <GID> transport <IP> remote-as <ASN>`、`midr bootstrap <IP> remote-as <ASN>`、`midr role group-rep`、`show midr join`。

---

## §4 落地边界与待填充

- **PM 探测**（`probe_contexts` / `t_pm_probe`）、**CL 聚类**（`cl_callback` / I-7 决策）、**E-1 Link NLRI origination**（TLV 1186 wire codec 已就绪、未接通）目前为 stub，**待填充**。当前选群取目录首条，「select best rep」依赖 CL 落地。
- **BGP-LS 传播范围契约**待与④洪泛控制模块敲定：连通拓扑内是否保证每个 MIDR 节点最终都收到任意其它节点的 Node NLRI——答 YES 则视图天然完整，答 NO（按 scope 收窄泛洪）则需对 Node NLRI 放宽或在代表层做跨群对账。

---

## 附录：命令-机制速查表

| 命令 | 作用 | 触发的机制 | 关键函数 |
|---|---|---|---|
| `midr group-id <N>` | 设本节点群号 | 改本地 group_id → 立即自通告(TLV 1185) | `midr_nds_set_group_id` → `midr_propagate_self` |
| `midr transport-address <IP>` | 设可达地址 | 改本地 locator(TLV 1188) → 自通告 | `midr_propagate_self(TRANSPORT_UPDATE)` |
| `midr role group-rep` | 群代表角色 | 置 `MIDR_CAP_GROUP_REP`(TLV 1187) → 自通告 | `midr_nds_set_capability` |
| `midr role bootstrap` | 引导节点角色 | 置 `MIDR_CAP_BOOTSTRAP` | `midr_nds_set_capability` |
| `midr shutdown` | 优雅下线 | withdraw 自身 Node NLRI | `midr_propagate_self(LEAVE)` |
| `midr rep group <GID> transport <IP> remote-as <ASN>` | 登记群代表目录 | 写 `rep_dir`，供 REP_LIST_RESP | `midr_rep_dir_add` |
| `midr bootstrap <IP> remote-as <ASN>` | 新节点加入 | 发 REP_LIST_REQ，启动分层发现 | `midr_join_via_bootstrap` |
| `show midr nodes` | 看节点表 | 遍历 `global_view->nodes` | — |
| `show midr neighbors` | 看会话邻居 | 遍历 `bgp->peer` 筛 BGP-LS AF + 回查节点表 | `midr_node_get_locator` |
| `show midr join` | 看加入进度 | 读 `join_*` 状态字段 | — |
```
