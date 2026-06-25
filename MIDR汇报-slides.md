---
marp: true
paginate: true
size: 16:9
title: MIDR 实现与机制汇报
style: |
  section {
    font-size: 24px;
    padding: 40px 50px;
  }
  h1 { font-size: 40px; }
  h2 { font-size: 32px; color: #1565c0; }
  h3 { font-size: 26px; }
  pre, code {
    font-size: 15px;
    line-height: 1.35;
  }
  table { font-size: 19px; }
  section.lead { text-align: center; }
  section.lead h1 { font-size: 52px; }
  .small { font-size: 18px; color: #555; }
  img { background: #fff; }
---

<!-- _class: lead -->

# MIDR 实现与机制汇报

## 基于 BGP-LS 的邻居发现与分群特性 —— 已落地实现与机制

<br/>

面向**协作队友 / 其他模块负责人**
讲清「我这边已经落地的实现与机制」：做了什么、命令背后怎么跑、数据结构长什么样

<span class="small">范围：只讲<strong>已落地</strong>部分；PM 探测 / CL 聚类 / E-1 Link NLRI origination 为 stub，仅末尾一句带过</span>

---

## §0 总览 · 定位与数据流

MIDR 是 bgpd 内、**基于 BGP-LS（RFC 9552）** 的邻居发现与分群特性。状态挂在 `bgp->midr_info`（`struct bgp_midr`），与 BGP-LS 的 `bgp->ls_info` **平级、互不嵌套**。

- 本节点把「自己是谁、属哪个群、有什么能力、可达地址」编码进 **BGP-LS Node NLRI（自定义 TLV 1185/1187/1188）** 周期自通告
- 收包侧把别人的 Node NLRI 填进本地**节点表**
- 新节点加入走独立的 **UDP 控制通道（端口 5859）** 做**分层发现**，只与本群成员建 BGP-LS 会话

![w:880](slides-assets/arch.svg)

---

## §0 总览 · `struct bgp_midr` 地图

挂在 `bgp->midr_info`，按职责分区（精简）：

```c
struct bgp_midr {
    struct bgp *bgp;                       /* 反向指针 */
    /* NDS：节点表（全局视图） */
    struct midr_global_view *global_view;
    /* CL：本地身份 + 群代表目录 */
    uint32_t local_group_id;               /* 本节点群号 (TLV 1185) */
    uint32_t local_capabilities;           /* 能力位图 (TLV 1187) */
    struct list *rep_dir;                  /* 群代表目录 midr_rep_entry */
    midr_global_view_cb cl_callback;       /* I-3 回调（CL，stub） */
    /* 本地可达地址 (TLV 1188) + 优雅下线 */
    struct in_addr local_transport_addr;
    bool transport_addr_set, shutdown;
    /* 定时器 */
    struct event *t_keepalive;             /* 5s 重发本地 Node NLRI */
    struct event *t_expire_check;          /* 扫描过期节点 (15s) */
    /* 新节点加入 (bootstrap) + UDP 5859 控制通道 */
    union sockunion bootstrap_su;  bool join_in_progress;  uint32_t join_group_id;
    int ctrl_sock;  struct event *t_ctrl_read;  struct list *ctrl_pending;
    /* PM（stub）：probe_contexts / t_pm_probe ... */
};
```

---

## §0 总览 · 落地边界 + 命令导航

<div class="small">

| 已落地（本文展开） | 待填充（stub） |
|---|---|
| NDS 节点表 + 自通告 + 老化定时器 | PM 探测（probe_contexts / t_pm_probe） |
| BGP-LS 收发包挂接 + MIDR TLV 1185/1187/1188 | CL 聚类决策（cl_callback / I-7） |
| 分层发现（UDP 目录 + 群代表表A + 反向建连） | E-1 Link NLRI origination（TLV 1186 wire codec 已就绪、未接通） |

| 命令 | 作用 | 见 |
|---|---|---|
| `midr group-id <N>` | 设本节点群号，触发自通告 | §1 / §2 |
| `midr transport-address <IP>` | 设本节点可达地址 (TLV 1188) | §1 |
| `midr role group-rep` / `role bootstrap` | 置能力位（群代表 / 引导节点） | §2 / §3 |
| `midr neighbor <IP> remote-as <ASN>` | 静态建 eBGP + 激活 BGP-LS | §1 |
| `midr shutdown` | 优雅下线（withdraw 自身） | §1 |
| `midr rep group … / bootstrap <IP> …` | 分层发现：登记目录 / 经引导加入 | §3 |
| `show midr nodes / neighbors / join` | 看节点表 / 会话邻居 / 加入进度 | §1 / §3 |

</div>

---

## §1 NDS · 邻居建连机制（一切收发包的前提）

三条建连路径，最终都收口到 `midr_try_connect()` / `midr_try_disconnect()`：

1. **静态**：`midr neighbor <IP> remote-as <ASN>` —— 配置 eBGP 邻居并激活 BGP-LS 地址族
2. **UDP 反向建连**（分层发现实际走的路）：独立 **UDP 5859** 控制通道
   - `midr_ctrl_init()` 开 socket，`midr_ctrl_udp_recv()` 按消息 type 分发
   - 新节点向各成员发 `midr_ctrl_send_peer_request()`（`PEER_REQUEST`「请回连我」）
   - 对端收到后**按 `target_group` 接收侧过滤**，用自描述报文建临时 `midr_node_entry` → `midr_try_connect()` 回连，双向打通
   - 丢包靠 `t_ctrl_retx` 重传；会话 Established 即销项
3. **动态（节点表驱动）**：`midr_ctrl_on_node_update()` 按节点表事件自动建/拆，靠 `PEER_FLAG_CONFIG_NODE` 区分静态/动态、拆时只拆自己动态建的（**默认关闭**，不在分层发现主路径）

> ⚠️ **关键坑**：多跳 eBGP 用 loopback 互联**必须设 `update-source`**，否则卡 Active（实测）。

---

## §1 NDS · 数据结构

一条「别人/自己」的节点记录（哈希表元素）：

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
    bool is_group_rep, is_self;
};

struct midr_global_view {
    struct midr_node_hash_head nodes;  /* 节点表：按 node_id 索引的哈希 */
    struct list *links;                /* 链路质量列表（PM 落地后填） */
    struct hash *groups;               /* group_id -> 节点 IP 列表 */
};
```

> **键 / locator 解耦**：`node_id`（router-id）是**身份键**——WITHDRAW 只带 NLRI 不带属性，键必须用 NLRI 身份而非属性里的 transport。`transport_addr`（TLV 1188）是**真实可达地址**，建连/探测/展示都用它，缺省回退 `node_id`，统一走 `midr_node_get_locator()`。

---

## §1 NDS · 两种「节点」如何存储

同一个词「节点/邻居」，在代码里是**两份独立结构**，别混：

| 维度 | `global_view->nodes`（哈希） | `bgp->peer`（FRR 链表） |
|---|---|---|
| 是什么 | MIDR **身份视图**：全网学到的节点 | **实际 BGP 会话**：真正建上的 peer |
| 键 | `node_id`（router-id） | peer 地址 |
| 来源 | 收到的 BGP-LS Node NLRI | 静态配置 / 动态建连 |
| 含未直连节点？ | **含**（经 BGP-LS 传播学到） | 仅直连会话 |
| 看它的命令 | `show midr nodes` | `show midr neighbors` |
| 老化 | `last_seen` + expire 15s | BGP keepalive/holdtime |

要点：**学到 ≠ 建会话**。节点表里有某节点，不代表与它有 BGP-LS 会话——分层发现正是「学到成员名单后，按需只与本群成员建会话」。

---

## §2 TLV · 注册与承载字段

MIDR 三个自定义 TLV，编解码后落在 `struct bgp_ls_attr` 成员上，present 位标记存在：

```c
/* struct bgp_ls_attr 中的 MIDR 字段 */
uint32_t midr_group_id;              /* TLV 1185 */
uint32_t midr_node_caps;             /* TLV 1187 能力位图 */
uint64_t midr_cap_seqno;             /*          能力序列号（防回退） */
struct in_addr midr_transport_addr;  /* TLV 1188 可达地址 */
/* TLV 1186 link-perf（delay/loss/bw_score/seqno）wire codec 已就绪，E-1 未接通 */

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

> 分工：`midr_tlv_set_*()` 只「填字段 + 置 present 位」；**wire 编解码在 BGP-LS NLRI 层**（`bgp_ls_nlri.c`）。

---

## §2 TLV · 节点 NLRI 的收发与传播

三个 TLV 均挂在 **Node NLRI**。节点如何通告自己、学习他人：

- **发包出口**：`midr_propagate_self()` → `bgp_ls_originate_bgp_node()` → `midr_tlv_set_*()`
  把 `bgp->midr_info` 本地身份填进 Node NLRI 并置 present 位

  ```c
  void midr_tlv_set_group_id(struct bgp_ls_attr *ls_attr, ...);
  void midr_tlv_set_node_cap(struct bgp_ls_attr *ls_attr, uint32_t caps, ...);
  void midr_tlv_set_transport_addr(struct bgp_ls_attr *ls_attr, ...);
  ```

- **收包入口**：**零侵入**挂在 FRR 标准 BGP-LS NLRI 解析循环——每解析出一条带 TLV 1185 的 Node NLRI 就回调 `midr_nds_on_node_nlri()` 填表，WITHDRAW 回调 `midr_nds_on_node_withdraw()` 删表。不另设报文路径。

- **传播**：BGP-LS 路由传递天然把他人 Node NLRI 转发开来。`redistribute connected` 把 transport(loopback) 作为普通 IPv4 前缀注入 BGP，使 transport 地址全网可路由——与 BGP-LS 正交（BGP-LS 只管「谁是谁、怎么连」，可达性由它解决）。

---

## §1/§2 · 自通告与老化 + 关键函数

- **keepalive 定时器（5s）**：周期重发本节点 Node NLRI，让别人的节点表保持新鲜
- **唯一发包出口** `midr_propagate_self(bgp, reason)`：所有自通告收口于此，集中 shutdown 守卫与 reason 日志
  `enum midr_origin_reason` = INIT / KEEPALIVE / GROUP_UPDATE / CAP_UPDATE / TRANSPORT_UPDATE / REJOIN / LEAVE（除 `LEAVE→withdraw`，余 `→originate`）
- **`midr shutdown`** 走 `MIDR_ORIGIN_LEAVE`，withdraw 自身 Node NLRI，对端随之删表
- **expire-check 定时器（15s 阈值）**：扫 `last_seen` 超时的远端条目并移除

```c
void midr_nds_on_node_nlri(struct bgp *, struct bgp_ls_nlri *, struct bgp_ls_attr *); /* 收包入口 */
void midr_nds_on_node_withdraw(struct bgp *, struct bgp_ls_nlri *);                    /* 撤销删表 */
void midr_propagate_self(struct bgp *, enum midr_origin_reason);                       /* 唯一发包出口 */
void midr_nds_set_group_id(struct bgp *, uint32_t);    /* 改群号并立即重发 */
void midr_nds_set_capability(struct bgp *, uint32_t);  /* 改能力并立即重发 */
void midr_node_get_locator(const struct midr_node_entry *, struct prefix *);
```

---

## §3 分层发现 · 目标与数据结构

**目标**：替代旧版「新节点对引导建 BGP-LS、把全表一次性倒过来」。新方案让引导节点退化为**纯 UDP 目录服务**，新节点按需只与**本群成员**建 BGP-LS，全程不对引导建 BGP-LS、无全表倒入。

```c
struct midr_rep_entry {            /* 群代表目录项（引导静态登记 / 新节点学到，共用） */
    uint32_t group_id;
    struct in_addr rep_transport;  /* 代表可达地址（UDP + 建连） */
    as_t rep_asn;
};

enum midr_ctrl_msg_type {          /* UDP 5859 控制通道：5 类消息 */
    MIDR_CTRL_PEER_REQUEST = 1,    /* "请回连我" */
    MIDR_CTRL_REP_LIST_REQ = 2,    /* 新节点 -> 引导：要群代表名单 */
    MIDR_CTRL_REP_LIST_RESP = 3,   /* 引导 -> 新节点：群代表目录 */
    MIDR_CTRL_MEMBER_LIST_REQ = 4, /* 新节点 -> 代表：要群成员名单 */
    MIDR_CTRL_MEMBER_LIST_RESP = 5,/* 代表 -> 新节点：成员名单(表A) */
};
/* 请求帧定长 20B（PEER_REQUEST/REP_LIST_REQ/MEMBER_LIST_REQ 共用）；
 * 响应帧变长：4B 头 + count 个表项，单 datagram 上限 80 项 */
```

---

## §3 分层发现 · 六步流程（含实测）

![w:560](slides-assets/join-flow.svg)

<div class="small">

`debug bgp midr discovery` 实测（节选）：`REP_LIST_RESP with 3 reps — starting join` → `selected group 1 via rep 10.99.0.11` → `MEMBER_LIST_RESP — connecting 3 members` → `PEER_REQUEST … peering back` → `rcvd End-of-RIB (IPv4 + Link-State)`。
tcpdump（UDP 5859）包长精确对应：请求帧 20B、REP_LIST_RESP 40B、MEMBER_LIST_RESP 68B —— 可作硬证据。

</div>

---

## §3 分层发现 · 三角色机制 + 关键函数

- **引导节点 = 纯 UDP 目录**：静态登记 `midr rep group <GID> transport <IP> remote-as <ASN>`（存 `rep_dir`），收到 `REP_LIST_REQ` 即回目录。**不参与 BGP-LS 泛洪、不与新节点建 BGP-LS。**
- **群代表「表A」= `midr_group_members()`**：遍历 `global_view->nodes` 按 `group_id` 过滤现算（含代表自身）。**表A 的唯一来源/单点抽象**——将来改 BGP-LS 传播范围只改这一个函数。
- **反向建连**：新节点向各成员发 `PEER_REQUEST`，对端回连建 BGP-LS，双向打通；丢包靠 `t_ctrl_retx` 重传。

```c
void midr_join_via_bootstrap(struct bgp *, const union sockunion *, as_t); /* 启动加入 */
void midr_join_on_rep_list(struct bgp *);   /* 收代表名单后：选群 + 要成员名单 */
void midr_group_members(struct bgp *, uint32_t group_id, struct list *out); /* 表A */
void midr_rep_dir_add(struct bgp *, uint32_t, struct in_addr, as_t);
struct midr_rep_entry *midr_rep_dir_find_group(struct bgp *, uint32_t);
```

---

## §4 落地边界与待填充

当前为 **stub / 待填充**：

- **PM 探测**（`probe_contexts` / `t_pm_probe`）：UDP 探测、EWMA/丢包/带宽统计
- **CL 聚类**（`cl_callback` / I-7 决策）：选代表 / 入群 / 分裂；当前选群取目录首条，「select best rep」依赖 CL 落地
- **E-1 Link NLRI origination**（TLV 1186 wire codec 已就绪、未接通）

**传播范围契约**：群外可见性是「传播范围契约 / 代表层」问题，由 `midr_group_members()` 这一单点抽象统一收口，CL 落地后在此演进。

---

<!-- _class: lead -->

## 附录 · 命令-机制速查表

<div class="small">

| 命令 | 落到的机制 / 函数 |
|---|---|
| `midr group-id <N>` | 写 TLV 1185 → `midr_nds_set_group_id` → `midr_propagate_self(GROUP_UPDATE)` |
| `midr transport-address <IP>` | 写 TLV 1188 → 自通告 TRANSPORT_UPDATE |
| `midr role group-rep` / `bootstrap` | 置 TLV 1187 能力位 `MIDR_CAP_GROUP_REP` / `_BOOTSTRAP` |
| `midr neighbor <IP> remote-as <ASN>` | 静态 eBGP + 激活 BGP-LS（`PEER_FLAG_CONFIG_NODE`） |
| `midr shutdown` | `MIDR_ORIGIN_LEAVE` → withdraw 自身 Node NLRI |
| `midr rep group … transport … remote-as …` | `midr_rep_dir_add`，引导登记群代表目录 |
| `midr bootstrap <IP> remote-as <ASN>` | `midr_join_via_bootstrap`，经引导分层加入 |
| `show midr nodes` | 打印 `global_view->nodes`（全网学到的身份视图） |
| `show midr neighbors` | 打印激活 BGP-LS 的实际会话 peer |
| `show midr join` | 加入状态机进度 |

</div>
