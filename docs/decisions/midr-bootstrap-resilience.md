# bootstrap 韧性专题：多候选 failover + 种子持久化（§8.32 + §8.31）

> 2026-07-20 实施完成。对应 `MIDR说明与对接v1.md` §8 的两条待办（「bootstrap 列表 + failover」「角色目录持久化」），07-13 从任务甲段尾拆条、批注 34 复议后打包为一个专题一次做。

## 1. 问题

两个独立但共用同一份数据形态的缺陷：

- **单点故障（.32）**：`midr bootstrap` 只吃一个地址。该引导节点恰好宕机，新节点的入网第一跳（REP_LIST_REQ）重试 5 次（15~30s）就放弃，join 死亡。而网内其实早已支持多引导节点（多节点设 BOOTSTRAP 位，任务甲 07-10 落地），缺的只是**新节点侧"逐个尝试"的逻辑**。
- **重启不能自举（.31）**：`midr bootstrap` 是一次性命令、不进配置文件（`write memory` 也不保存，见配置写回 F）。节点断电重启后**没有任何人会再敲它**——地址没了、扳机也没了，节点永远闲着。

二者共用"候选引导节点清单"这一数据形态，故打包一次做（批注 34）。

## 2. 选择

### 2.1 数据形态：候选清单 + 游标

替换原单值三字段 `bootstrap_su/bootstrap_asn/bootstrap_set`（全网仅 2 处消费，且**全在我方模块内**——写入在 NDS 编排、展示在我方 VTY，队友 PM/CL 一行不碰，故删改零协调成本）：

```c
enum midr_bootstrap_source { MIDR_BOOTSTRAP_MANUAL = 0, MIDR_BOOTSTRAP_SEED };
struct midr_bootstrap_entry {
    struct in_addr transport;          /* 引导节点可达地址 */
    as_t asn;
    enum midr_bootstrap_source source; /* 手配 / 种子 */
    bool failed;                       /* 本轮已尝试失败（show 展示用） */
};
/* struct bgp_midr: */
struct list *bootstrap_list;     /* 候选清单：手配在前、种子在后 */
struct listnode *bootstrap_cur;  /* 游标：正在尝试第一跳的候选；NULL=未在尝试 */
```

- **次序即优先级**：手配（按敲入顺序）永远排在种子之前——人的明确意图优先。新增手配条目插在首个种子之前，种子追加到尾。
- **去重键 = transport**：同地址重复添加只刷新 ASN/来源（手配可覆盖种子），**位置不动**——移动会使游标悬空，不值得。

### 2.2 failover 挂钩点：ctrl 层"死心"分支回调 NDS

现有重试机制（`ctrl_pending` 队列，3s×5，07-10 迁 TCP 时定）**一个参数都不改**。改的是"死心那一刻"：

- 旧：`midr_ctrl_retx_timer` 重试耗尽 → 打一条 warn → 从队列划掉 → **然后就没有然后了**，join 卡死无人管。
- 新：划掉前看一眼类型，若 `p->type == MIDR_CTRL_REP_LIST_REQ`（入网第一跳），额外回调 NDS 的 `midr_join_bootstrap_failed(bgp, 失败地址)`。其余消息类型行为不变。

`midr_join_bootstrap_failed()`（编排在 NDS 侧，与"收包由 ctrl 调 NDS 函数"同一模式）：

1. **守卫**：`join_intent` 仍在 + 失败地址 == 游标当前候选。被删候选/上一轮的残留 pending 死掉时地址对不上，静默忽略（防迟到/串话）。
2. 标 `failed`，游标后移一格。
3. 有下一条 → 向它重发第一跳请求（warn 日志「failover：X 无响应，改试 Y（第 n/m 个候选）」）。
4. 没有下一条 → warn「全部 m 个候选耗尽，放弃本轮加入」，**但不清 `join_intent`**——某慢候选的迟到 REP_LIST_RESP 仍可自愈进 join（与单候选旧行为一致）；手动换组照旧作废一切。

**关键实现细节**：回调放在 `for` 遍历循环**之外**（回调会向 `ctrl_pending` 追加新条目，循环内调用 = 边遍历边改表），且放在"重挂定时器"判断之前（新请求的重试定时器才能被武装）。

**单候选时行为与旧版零差异**：失败 → 回调 → 游标后无人 → 放弃。与旧码"失败 → 放弃"殊途同归。

### 2.3 种子持久化：只存引导节点，不存群代表

**范围收窄（实施时决策，批注 50）**：原方案含"rep 目录也落盘"，砍掉。理由：群代表由 CL 选举产生、换届/改组说变就变，重启读回过时概率高，而我们又定了"种子不当真相、不消费"——存了纯属囤积。引导节点相反：部署属性、长期 conf 手配（§8 genesis 条注记）、变化率低，才配得上落盘。

存储层由已搁置的 `bgp_neighbor_store.{c,h}` **删死代码 + 改名**而来（旧 self/peer/capability 三件套从未接线、用途已被 BGP-LS 泛洪自然取代）：

- 新文件 `bgp_midr_store.{c,h}`，单表 `midr_bootstrap_seed(transport TEXT PK, asn INTEGER, last_seen INTEGER)`；
- 三 API：`midr_store_seed_save/load/prune`；复用 libfrr 启动时统一 `db_init()` 打开的 bgpd.db（开库/关库不归本模块管），无 sqlite 时空宏静默降级；
- `midr_store_init()` 失败只 warn 不致命——种子功能降级，主链路照跑。

**写入时机**：① `on_node_nlri` 的"学到/变更"分支（**不是**每 5s keepalive 都写）；② `periodic_sync` 每 30s 顺路把视图里的引导节点刷一遍 `last_seen`（"我最近还见过它"）并 `prune` 到 32 条防膨胀。节点下线/过期**不删库**——种子的意义就是跨活性留底。

**读回与自举**：`bgp_midr_init` 时 load 种子进候选清单（标 SEED、排手配后），并挂一个 **10 秒一次性定时器**（等路由/网卡/5859 通道就绪，立刻发必然石沉大海白烧重试次数）。定时器到点做**三个守卫**，全过才自动发起一轮加入：

1. 候选清单非空（全新机器无种子 → 不动，与现状一致）；
2. `local_group_id == 0`——已手配 `midr group-id` 的节点是既有群成员，绝不该自动跑去加入别的群；
3. `join_intent` 未起——没人已手动敲过 `midr bootstrap`，人工优先、不跟人抢。

**种子只作"第一跳尝试清单"、不当真相**：不灌 `rep_dir`、不灌 `global_view`、不影响任何 show 的运行目录段；失败即按 §2.2 换下一条。

### 2.4 CLI 变化

| 命令 | 行为 |
|------|------|
| `midr bootstrap A.B.C.D remote-as N` | 语义从"设置并发起"→"**追加候选**并发起"：加入清单（去重）；当前无在途加入则立即开工，已在跑则只入列不打断 |
| `no midr bootstrap A.B.C.D`（新增） | 删指定候选；删的正好是正在尝试的那条则顺移到下一条 |
| `no midr bootstrap`（新增，无参） | 清空候选清单 **+ 连带作废在途加入意图**（与手动换组同款中止语义——清空候选=运维明确表态"别入网了"） |
| `show midr join` | 原单行 bootstrap 信息改为候选清单：每条标 `[manual/seed]`、当前尝试标 `<- trying`、已失败标 `failed` |

三条新/改命令均已登记进 `midr help` 一览。

## 3. 候选方案与取舍

| 议题 | 选择 | 未选方案与理由 |
|------|------|----------------|
| failover 挂钩点 | ctrl 死心分支回调 NDS | 在 NDS 侧另起超时定时器——会与既有 `ctrl_pending` 重试形成两套计时，语义重叠且易错位 |
| 重试参数 | 一个不改（3s×5） | 为 failover 缩短单候选重试——会连带改变 PEER_REQUEST/MEMBER_LIST 的既有行为，超出本专题范围 |
| 耗尽后 `join_intent` | 保留（不清） | 清掉=迟到响应再也救不回来，且与单候选旧行为不一致 |
| 种子范围 | 只存引导节点 | 连群代表一起存——变化率高、过时概率大，且我们不消费它，纯囤积（批注 50） |
| 自举扳机 | 10s 定时器（等网络就绪）+ 守卫〔⚠ 07-20 定稿时是**三**道；**08-06 删掉"本地无群号即不自举"那道**，现为**两**道 = 有候选／无人工命令抢先。理由：走 join ≠ 接受 CL 的群号安排，配了群号又无静态邻居的节点若不自举会直接孤岛〕 | 不自动（种子仅作人工失败后的备胎）——那样断电重启仍要人来敲，".31 自举重入"立项目标落空（批注 B 拍板自动） |
| 种子地位 | 只作第一跳尝试清单 | 灌进运行目录当真相——重启读回的目录可能已过时，会污染 rep_dir/global_view |

## 4. 验证（netns cl-test，旧败新过）

跑法与前提见 `docs/midr-test运行手册.md`（⚠ 跑前必须 `systemctl stop frr`）。

| # | 实验 | 结果 |
|---|------|------|
| V5 | **回归**：单候选正常 join（配置零改动） | ✅ PASS，t=125s JOIN 群 1，日志见 `[manual]（第 1/1 个候选）`——新代码路径已跑到且行为与旧版一致 |
| V1 | **failover 主场景**：首选 192.0.2.1（黑洞）+ 次选 g1a | ✅ PASS，t=0 试黑洞 → **t=15s「failover：192.0.2.1 无响应，改试 10.10.11.2（第 2/2 个候选）」** → 经第二候选 t=140s 完整 JOIN。旧码单地址语法下等价场景 = 配错即死（旧败） |
| V2 | **真·全耗尽**：双黑洞候选 + 独立空库单节点 | ✅ PASS，15s 换第 2 候选 → **t=30s「全部 2 个候选耗尽，放弃本轮加入（意图保留…）」**，进程存活、无 crash/assert |
| V3 | **种子自举**：库中 g1a 种子 + newnode 配置**无任何** `midr bootstrap`、group-id 0 | ✅ PASS，**t≈10s「种子自举——重启后无群号且无人工命令，用 1 个种子候选发起加入」→ `REP_LIST_REQ ... [seed]`** → t=135s 完整 JOIN，全程零人工命令 |
| — | **.31 写库路径** | ✅ 实测种子表出现 `10.10.11.2\|65011`（g1a 被正确写入） |
| — | **混合次序**（手配 + 种子共存） | ✅ 实测 `第 1/2` → `第 2/3` → `第 3/3`，手配在前、种子兜底，多跳 failover 链正确 |
| — | **守卫②** | ✅ 群节点（group-id≠0）全部未自举，只有 newnode（group 0）自举 |

## 5. 实施踩坑（测试脚手架，非代码问题；下次跑 cl-test 必看）

1. **teardown.sh 不杀 bgpd**：它只删 netns，bgpd 进程留着并锁住 `/tmp/bgpd-cl-*.pid`。下一轮 run_test 的节点全部起不来（`Could not lock pid_file ... Resource temporarily unavailable`）→ 无日志 → 超时 ERROR。**跑前务必** `pkill -9 -f "libs/bgpd -f"` + `rm -f /tmp/bgpd-cl-*.pid` + `ip -all netns delete`。
2. **日志 append 导致假阳性**：`run_test.sh` 靠 grep newnode.log 里的 "JOIN" 判定，而日志是追加的。上一轮的 JOIN 行会让新一轮**开跑瞬间就报 `✓ JOIN decision detected at t=0s!`**（假 PASS）随即 teardown。**跑前务必** `rm -f logs/*.log`。
3. **`pkill -f` 会误杀自己**：`pkill -9 -f "midr-test/cl-test/configs"` 的模式串会匹配到"正在执行这条命令的 shell 自身"（其 cmdline 含该路径），SIGKILL 直接终止整条命令链。**用 `pkill -9 -f "libs/bgpd -f"`**（只匹配 bgpd 二进制调用），且清理与运行**分两条命令**、不要串在一起。
4. **bgpd.db 是全局共享的**：netns 只隔离网络、不隔离文件系统，9 个测试实例（以及宿主 FRR）共用 `/var/lib/frr/bgpd.db`。后果：群节点会把 g1a 种子写进同一张表，newnode 读到的种子含"别人写的"。测"真·全耗尽"时必须用 `--db_file /tmp/xxx.db` 起单节点隔离，否则活着的种子会救场、耗尽分支根本走不到。**测完记得清** `DELETE FROM midr_bootstrap_seed;`，免得污染宿主 FRR。

## 6. 遗留

- **V4（种子不当真相）未单跑**：其核心断言"种子失败不污染 rep_dir/global_view"由 V2 的干净放弃 + 代码结构（种子只进 `bootstrap_list`，从不进 `rep_dir`）共同覆盖；如需独立实验，用 §5.4 的独立库法即可。
- **`no midr bootstrap` 不写回配置**：与全部 midr 命令一致（配置写回 F 仍冷冻），重启后候选清单靠种子库重建。
- **种子表无跨节点隔离概念**：真实部署每节点一台机器、各自 bgpd.db，无此问题；仅 netns 测试需注意（见 §5.4）。
