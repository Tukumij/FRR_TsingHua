# MIDR 三条邻居命令实验说明

> 本文用一个实验讲清 MIDR 三条手动 peering 命令的**原理与配合关系**：
> `show midr nodes`（读全局节点视图）、`midr neighbor <IP> remote-as <ASN>`
> （运行时动态建多跳 BGP-LS 邻接）、`no midr neighbor <IP>`（拆除）。
> 三条命令的实现均在 `frr/bgpd/bgp_midr_vty.c`。

---

## 1. 实验目标

验证并演示这三条命令各自的职责与底层机制：

| 命令 | 角色 | 一句话原理 |
|------|------|-----------|
| `show midr nodes` | **读** | 被动遍历本地 MIDR 节点表，打印全网节点视图 |
| `midr neighbor <IP> remote-as <ASN>` | **建** | 运行时动态拉起一条**多跳** eBGP + BGP-LS 会话，免改配置文件 |
| `no midr neighbor <IP>` | **拆** | 删除该 peer，连同其地址族激活状态一起拆除 |

实验要凸显的核心事实：**`midr neighbor` 可以连一个「frr.conf 里根本没配、且不直连」的远端节点**，
靠多跳 + 路由可达即时建会话；而 `show midr nodes` 看到的全局视图来自 BGP-LS 泛洪，
与是否对某节点直接建会话无关。

---

## 2. 实验拓扑

复用现成 3 路由器拓扑 `containerlab/topo.clab.yaml`（lab 名 `bgp-test`，
容器前缀 `clab-bgp-test-`）。router1 是 hub，**router2 与 router3 不直连**：

```mermaid
graph TD
    r1["router1 (hub)<br/>AS65001 / RID 10.0.1.1"]
    r2["router2<br/>AS65002 / 10.0.1.2"]
    r3["router3<br/>AS65003 / 10.0.2.2"]

    r1 ---|"10.0.1.0/30 (eth1)"| r2
    r1 ---|"10.0.2.0/30 (eth2)"| r3
    r2 -.->|"无直连链路"| r3
```

各节点 `frr.conf`（见 `containerlab/configs/router*/frr.conf`）：

- r1↔r2、r1↔r3 静态配置了 BGP 邻居并 `address-family link-state link-state` 激活 →
  开机即组成 fabric、互相泛洪 BGP-LS 链路状态；
- r1 在 `ipv4 unicast` 里 `network 10.0.1.0/30` **和** `network 10.0.2.0/30`，
  把两段都通告给 r2 和 r3。

**可达性（多跳前提）**：r2 从 r1 学到 `10.0.2.0/30` 路由 → 能到 `10.0.2.2`（r3）；
r3 从 r1 学到 `10.0.1.0/30` 路由 → 能到 `10.0.1.2`（r2）。所以 r2 与 r3 虽不直连，
但**两跳可达**，具备建多跳会话的条件。

---

## 3. 三条命令的原理（绑定代码）

### 3.1 `show midr nodes` —— 被动读表

实现：`bgp_midr_vty.c:220-262`。它**不发任何包**，只是遍历哈希表
`bgp->midr_info->global_view->nodes`，逐条打印 `Router-ID / ASN / Group-ID / Status / Capabilities`。

这张表怎么填的？——靠 **BGP-LS 泛洪**，与本命令无关：

- **远端节点**：别的节点把自己的 **Node NLRI**（携带自定义 TLV 1185 group-id、
  TLV 1187 capabilities）经 BGP-LS 泛洪过来，收包入口 `midr_nds_on_node_nlri()`
  （`bgp_ls.c:777`）把它写进节点表；
- **本地节点**：keepalive 定时器每 **5s** 重发一次本机 Node NLRI；
- **Status 列**：`is_self` 或 `last_seen` 在 `MIDR_NODE_EXPIRE_TIME = 15s` 内 → `active`，
  否则 `expired`（expire-check 定时器随后会删除条目）。

> 结论：`show midr nodes` 看到的是「**通过 BGP-LS 学到的全网节点视图**」，
> 不是「我直接建了会话的邻居列表」。在本拓扑里，即便 r2/r3 互不建会话，
> 它俩也都能在表里看到对方（经 r1 中转泛洪）。

### 3.2 `midr neighbor <IP> remote-as <ASN>` —— 主动动态建连

实现：`bgp_midr_vty.c:54-88`。一条命令在运行时依次做三件事：

```mermaid
flowchart LR
    cmd["midr neighbor &lt;IP&gt; remote-as &lt;ASN&gt;"] --> s1
    s1["① peer_remote_as<br/>创建 eBGP peer"] --> s2
    s2["② peer_ebgp_multihop_set MAXTTL<br/>允许多跳 (255)"] --> s3
    s3["③ peer_activate AFI/SAFI_BGP_LS<br/>激活 link-state 地址族"] --> done
    done(["会话 Established<br/>开始交换 BGP-LS NLRI"])
```

- **① 创建 peer**：等价于配置 `neighbor <IP> remote-as <ASN>`；
- **② 多跳**：`MAXTTL` 放宽 TTL 检查，使**非直连**的远端也能建 eBGP 会话
  （这正是 r2 能连 r3 的关键——它们隔着 r1）；
- **③ 激活 BGP-LS**：会话建立后才会在该 peer 上交换 BGP-LS NLRI（否则只是普通 BGP 会话）。

> 等价于在 frr.conf 里手写 `neighbor + ebgp-multihop 255 + address-family
> link-state activate` 三件套，但**无需编辑配置文件、运行时即时生效**。
> 这是 MIDR 后续「按节点表事件自动建连」能力的手动版原语。

#### 代码层面：直接复用标准 `neighbor` 命令的底层函数

FRR 里那几条 `neighbor …` CLI 其实都是**薄封装**——解析参数、`peer_and_group_lookup_vty`
查到 peer、调一个核心 API、再 `bgp_vty_return` 包装返回码。`midr_neighbor_cmd` 没有另起炉灶，
而是把这三条命令各自调用的**同一个核心函数**串起来一次跑完：

| `midr neighbor` 调用 | 等价的标准 CLI | 标准命令的 DEFUN（bgp_vty.c） | 落到同一个核心函数 |
|----------------------|----------------|-------------------------------|--------------------|
| `peer_remote_as(bgp, &su, NULL, &asn, AS_EXTERNAL, NULL)` | `neighbor <IP> remote-as <ASN>` | `neighbor_remote_as`（5467，调用在 5398） | `peer_remote_as()` |
| `peer_ebgp_multihop_set(peer, MAXTTL)` | `neighbor <IP> ebgp-multihop` | `neighbor_ebgp_multihop`（7695） | `peer_ebgp_multihop_set()`（不带 ttl 时默认 `MAXTTL`，见 7676） |
| `peer_activate(peer, AFI_BGP_LS, SAFI_BGP_LS)` | `address-family link-state link-state` 下 `neighbor <IP> activate` | `neighbor_activate`（6134，调用在 6149） | `peer_activate()` |

```mermaid
flowchart TB
    subgraph cli["标准 CLI：三条命令、三次封装"]
        c1["neighbor remote-as<br/>(neighbor_remote_as)"]
        c2["neighbor ebgp-multihop<br/>(neighbor_ebgp_multihop)"]
        c3["af link-state 下<br/>neighbor activate<br/>(neighbor_activate)"]
    end
    subgraph core["bgpd 核心 API（同一批函数）"]
        f1["peer_remote_as()"]
        f2["peer_ebgp_multihop_set()"]
        f3["peer_activate()"]
    end
    midr["midr_neighbor_cmd<br/>(一条命令)"]

    c1 --> f1
    c2 --> f2
    c3 --> f3
    midr -.一次性串调.-> f1
    midr -.-> f2
    midr -.-> f3
```

唯一的差别：标准 `activate` 用 `bgp_node_afi(vty)/bgp_node_safi(vty)` 从当前 `address-family`
上下文取地址族，而 `midr_neighbor_cmd` 把它**硬编码成 `AFI_BGP_LS / SAFI_BGP_LS`**——这正是
让这条会话专做 BGP-LS、且无需先 `address-family link-state link-state` 进上下文的原因。
所以 `midr neighbor` 本质是「`remote-as` + `ebgp-multihop` + `link-state activate` 三条标准命令
的一次性脚本化」，复用的是同一套久经验证的 peer 管理代码，没有重复实现。

**注意（被动侧也要配）**：BGP 建会话需要两端互相认可。在 r2 上 `midr neighbor 10.0.2.2`
只是让 r2 **主动发起**；若 r3 没有把 10.0.1.2 当作合法邻居，入站连接会被拒绝、会话停在
`Active/Connect`。因此本实验**两端都要执行**对应命令。

### 3.3 `no midr neighbor <IP>` —— 拆除

实现：`bgp_midr_vty.c:94-120`。`peer_lookup` 找到该 peer 后 `peer_delete`，
彻底拆除会话及其所有地址族激活状态。下次 `show bgp summary` 里该邻居即消失。

---

## 4. 操作步骤

三阶段总览（注意「泛洪填表」与「动态建会话」是两条独立的线）：

```mermaid
sequenceDiagram
    participant r2 as router2
    participant r1 as router1 (hub)
    participant r3 as router3

    Note over r2,r3: 阶段A 基线 —— BGP-LS 泛洪填节点表
    r3->>r1: Node NLRI (TLV1185 group-id / 1187 cap)
    r1->>r2: 转发 r3 的 Node NLRI
    r2->>r1: Node NLRI
    r1->>r3: 转发 r2 的 Node NLRI
    Note over r2: show midr nodes 已含 r1/r2/r3<br/>此时 r2↔r3 并无会话

    Note over r2,r3: 阶段B midr neighbor —— 动态建多跳邻接
    r2->>r3: 多跳 BGP OPEN（经 r1 转发, TTL=255）
    r3->>r2: 多跳 BGP OPEN
    Note over r2,r3: r2↔r3 BGP-LS 会话 Established

    Note over r2,r3: 阶段C no midr neighbor —— 拆除
    r2-xr3: peer_delete → 会话拆除
```

部署（需预先有 `frr-ubuntu20:latest` 镜像；若改过 `bgp_midr_*` 源码，按文末附录先编译并
`docker cp` 新 `bgpd`/`vtysh` 再重启）：

```bash
clab deploy -t containerlab/topo.clab.yaml
sleep 10
```

### 阶段 A：基线（建连前）

```bash
# r2 当前只有一条静态邻居 r1
docker exec clab-bgp-test-router2 vtysh -c "show bgp summary"
# 但节点表已能看到全网 3 个节点（BGP-LS 泛洪）
docker exec clab-bgp-test-router2 vtysh -c "show midr nodes"
```

### 阶段 B：动态建连（两端都配）

```bash
# r2 主动连 r3（r3 不直连，靠多跳）
docker exec clab-bgp-test-router2 vtysh -c "conf t" \
  -c "router bgp 65002" -c "midr neighbor 10.0.2.2 remote-as 65003"
# r3 也得接受 r2 的入站
docker exec clab-bgp-test-router3 vtysh -c "conf t" \
  -c "router bgp 65003" -c "midr neighbor 10.0.1.2 remote-as 65002"

sleep 15
# 现在 r2 多了一条到 10.0.2.2 的 Established 会话——frr.conf 里没有这条
docker exec clab-bgp-test-router2 vtysh -c "show bgp summary"
docker exec clab-bgp-test-router2 vtysh -c "show midr nodes"
```

### 阶段 C：拆除

```bash
docker exec clab-bgp-test-router2 vtysh -c "conf t" \
  -c "router bgp 65002" -c "no midr neighbor 10.0.2.2"
docker exec clab-bgp-test-router3 vtysh -c "conf t" \
  -c "router bgp 65003" -c "no midr neighbor 10.0.1.2"

sleep 5
# r2 回到只有 r1 一条邻居
docker exec clab-bgp-test-router2 vtysh -c "show bgp summary"
```

---

## 5. 预期输出

### 阶段 A（建连前）—— r2

`show bgp summary`（只有静态邻居 r1，注意 r2↔r3 不存在）：

```
Neighbor        V         AS   MsgRcvd   MsgSent   ...  Up/Down State/PfxRcd
10.0.1.1        4      65001        42        43   ...  00:03:11            3
```

`show midr nodes`（**泛洪视图已含全网 3 节点**，含本机 is_self）：

```
Router-ID          ASN      Group-ID   Status   Capabilities
------------------ -------- ---------- -------- ------------
10.0.1.1           65001    0          active   none
10.0.1.2           65002    0          active   none      <- 本机 (is_self)
10.0.2.2           65003    0          active   none
```

> 关键观察：**还没对 r3 建任何会话，r2 已经在节点表里看到 r3（10.0.2.2）了** ——
> 因为节点表来自 BGP-LS 经 r1 的泛洪，而非直接邻接。

### 阶段 B（动态建连后）—— r2

`show bgp summary`（**新增一条到 10.0.2.2 的多跳会话，已 Established**）：

```
Neighbor        V         AS   MsgRcvd   MsgSent   ...  Up/Down State/PfxRcd
10.0.1.1        4      65001        58        60   ...  00:04:25            3
10.0.2.2        4      65003         4         5   ...  00:00:11            1   <- 动态新建、多跳
```

`show midr nodes`：表内容与阶段 A 一致（仍是 3 节点 active）——印证「建直连会话
**不改变**全局视图，视图早已由泛洪给齐」。`midr neighbor` 改变的是**邻接拓扑**，不是节点表。

### 阶段 C（拆除后）—— r2

`show bgp summary`（10.0.2.2 一行消失，回到只剩 r1）：

```
Neighbor        V         AS   MsgRcvd   MsgSent   ...  Up/Down State/PfxRcd
10.0.1.1        4      65001        70        73   ...  00:05:40            3
```

---

## 6. 结论

三条命令构成 MIDR 的**手动 peering 原语**，职责正交：

- **`show midr nodes`**：读 —— 看 BGP-LS 泛洪汇聚出的**全局节点视图**（谁在网里、
  group-id/能力如何、是否存活），不依赖于本机是否与对方建会话。
- **`midr neighbor <IP> remote-as <ASN>`**：建 —— 运行时**动态、多跳、免配置**地拉起
  一条 BGP-LS 邻接，把「全局视图里看得到、但没直接相邻」的节点变成真实邻接。
- **`no midr neighbor <IP>`**：拆 —— 即时拆除该邻接。

实验最有说服力的一点：阶段 A 里 r2 **尚未对 r3 建任何会话**就已在 `show midr nodes`
看到 r3，而阶段 B 用 `midr neighbor` 才真正建立 r2↔r3 的多跳邻接——清楚区分了
「**节点发现（泛洪/读视图）**」与「**邻接建立（动态建连）**」两件事。这也正是 MIDR 后续
让节点「自动按视图建连」的人工对照基线。

---

## 附录：改过 MIDR 源码后的部署

若修改了 `frr/bgpd/bgp_midr_*`，需重编并把二进制塞进容器（真二进制在 `.libs/` 下）：

```bash
cd frr
# 若新增/改名/删除了 DEFUN 命令，必须先删缓存让 vtysh 命令表重生成，否则旧 vtysh 认不出新命令
rm -f frr.xref vtysh/vtysh_cmd.c vtysh/vtysh_cmd.*.c
make -j$(nproc) bgpd/bgpd vtysh/vtysh

for n in router1 router2 router3; do
  docker cp bgpd/.libs/bgpd   clab-bgp-test-$n:/usr/lib/frr/bgpd
  docker cp vtysh/.libs/vtysh clab-bgp-test-$n:/usr/bin/vtysh
done
# 顺序要点：bgpd 和 vtysh 都 cp 完，再 restart（旧 vtysh 加载 frr.conf 时会丢弃不认识的新命令行）
for n in router1 router2 router3; do
  docker exec -u root clab-bgp-test-$n /usr/lib/frr/frrinit.sh restart
done
```
