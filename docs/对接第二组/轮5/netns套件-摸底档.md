> ⚠ 过程档，只增不改，内容可能过时，一切以台账和决策记录为准。

# 轮 5 · netns 套件（cl-test / pm-test）摸底档

> 2026-08-25。对应台账「对接轮 5」甲-1、交接书 `轮4/交接给轮5.md` §一-c 甲-1。
> 只回答第一步：**现在能不能用、哪几条判据不可信、怎么修**。被测代码 `d8b0cd8`。

## 0. 结论

**根因有两个，性质完全不同，修法不能混：**

| 套件 | 根因 | 性质 | 修法 |
|---|---|---|---|
| **主 cl-test**、pm-test | conf 拿 **transport-address 兼作静态链路地址**，MIDR 要在同一地址上建 overlay 时撞⑦归属守卫、被拒 → 引导永远收不到身份 → 代表目录恒空 | 结构性，**改编排没用** | 改拓扑：静态邻居与 transport 分家 |
| **growth-test**、isolation-test | conf 无此冲突，但编排**等固定秒数**（15s）而回调注册要 30s → 首批身份事件丢失 | 用法问题 | 按部署手册规矩改成轮询收敛判据，**已实测跑通** |

两个根因都**不在** conf 里那些 `address-family link-state` 块，也都**不在** zhc 的 CL / PM 算法。

---

## 1. 问题现象

**新节点入不了网，全都自己建了个新群。**

主 cl-test：newnode 向引导 g1a 要"群代表名单"，问 5 次（15 秒）一次没答，判定"网里没有群"，自建群 1。
g1a 对**每一个**来问的节点都这么回：

```
MIDR ctrl: REP_LIST_REQ from 10.10.99.2 — replying with rep directory
MIDR ctrl: rep directory empty (view not converged?) — not answering 10.10.99.2
```

连带后果——conf 里配好群号的三台代表也各自改了群号，之后反复震荡：

| 节点 | conf 配的群 | 实际建的群 | 卸任次数 |
|---|---|---|---|
| g1b | 1 | 2 | 2 |
| g2a | 2 | 3 | 6 |
| g3a | 3 | 4 | 10 |

pm-test：A/B 双侧 `MIDR PM I-5` 各 **0 条**，没有任何指标产出。

## 2. 预期现象

- **主 cl-test**：newnode t≈63s 拿到名单选中群 1，t≈123s `JOIN 群 1`；三台代表群号始终不变。
- **growth-test**：j1/j2/j3 依次加入**代表 r 的**群 1，好链路数 1/1 → 2/2 → 3/3。
- **isolation-test**：f 先 JOIN d 的群，kill d/e 后触发 ISOLATED → RECONNECT → 重走 join。
- **pm-test**：`st_rtt_us≈41000`、`st_loss≈0.06`、双侧对称。

## 3. 实验操作

| # | 做了什么 | 结果 |
|---|---|---|
| 1 | 主 cl-test 完整一轮 | newnode 15s 死心 → CREATE 群 1 |
| 2 | **热拓扑下单独重启 newnode**（拓扑不动） | 同样 15s 死心，**必现** → 问题跟着 bgpd 启动走，不是网络抖动 |
| 3 | **三点抓包（newnode/hub/g1a）+ 双端日志逐秒对齐** | 请求包**全都完整到达**并被处理，是 g1a 主动不回 |
| 4 | growth-test 原样一轮 | j1 FAIL（超时自建群）、j2/j3 PASS（但加入的是 j1 的野群） |
| 5 | isolation-test 原样一轮 | 8 条判据 7 FAIL 1 PASS，**那条 PASS 是假的**（§6-坑4） |
| 6 | pm-test 基线一轮（`-d 90`） | I-5 双侧各 0 条 |
| 7 | **按部署手册规矩重跑主 cl-test**：先起引导 → `until` 等它回调注册就绪 → 才起代表 | 顺序全对、引导提前就绪，**三代表仍全部失败**，目录到最后仍空 → 排除"启动顺序" |
| 8 | **按部署手册规矩重跑 growth-test**（同样轮询等判据） | **跑通**，详见 §5.1 |

前置每轮照做：`systemctl stop frr`、清 `logs/*.log`、清 `bgpd.db` 种子表、`export LD_LIBRARY_PATH`。

## 4. 原因分析

### 4.1 根因一：transport 地址被静态邻居占住（主 cl-test / pm-test）

实验 7 里，三个代表挂靠上来时 g1a 逐条打出：

```
MIDR ctrl: ATTACH_REQUEST from rid 10.0.12.1 transport 10.10.12.2 AS 65012 group 1 — peering back
MIDR ctrl: 10.0.12.1/32 的 transport 地址上有一条运维会话，MIDR 不整形运维配置、这条边建不起来；
           请检查该静态邻居是否误用了 transport（loopback）地址——静态会话只应配链路地址
```

g1a 的 conf 里 `neighbor 10.10.12.2`，而 10.10.12.2 正是 g1b 的 `midr transport-address`——
**同一个地址**。netns 星形拓扑每个节点只有一个 IP，脚本作者当初就让它同时充当链路地址和 transport。

- **件② 之前自洽**：身份本来就走静态会话上的 (4,8)，不需要另建 overlay。
- **件② 之后**：身份只走第二组 (4,9)，而 (4,9) 只在 MIDR 自建 overlay 会话上激活；MIDR 去 transport
  地址建会话时发现已有运维会话，⑦ 归属守卫按"MIDR 不整形运维配置"拒建。

结果：`show midr neighbors` = `% No MIDR (BGP-LS) sessions`，`show midr group2` 的 node 事件 = **0**。
对侧 g1b 是 `reported=1 version=3`——**上报没问题，是引导这边根本没有会话来收**。

⚠ **守卫没有错**，是台子的地址规划与 `CLAUDE.md` 配置约定 §7.2「静态会话只用链路地址、
overlay 走 transport」冲突。骨干台子有独立 loopback 所以满足，cl-test 结构上满足不了。

### 4.2 根因二：编排等固定秒数，短于回调注册所需的 30 秒（growth / isolation）

这两套 conf **没有任何静态 neighbor**（`No static neighbors — joiners connect dynamically`），
不受 4.1 影响。它们卡在另一处：

引导的代表名单是从自己的节点表里筛 GroupRep 得来（`midr_rep_candidates()`，`bgp_midr_nds.c:2708`）。
件② 删掉自有 NLRI 收包线后，节点表**只剩一个数据源**：第二组的远端视图回调。而那个回调挂在
`bgp_config_end` 上，**裸 `bgpd -f conf` 从不触发这个钩子**（它由 CLI 命令 `XFRR_end_configuration`
触发，只有 vtysh 下发配置时才发，见 `vtysh/vtysh_config.c:620`），只能靠轮 5 清理批新加的
`periodic_sync` 兜底重试补上——**周期 30 秒**。

日志把代价拍得很清楚（growth 原样那轮）：

```
05:56:09  代表 r 挂靠上引导 b，b 回连
05:56:11  两者 (4,9) 会话 Established —— r 的身份此刻送达
05:56:20  b 才注册回调              —— 晚 9 秒，这条身份被丢弃，之后不会重放
```

而 joiner 只等 15 秒（5 次 × 3s）就死心，"名单空就自己建群"是设计好的兜底路径（记档 2）。

**同一天同一份代码的对照**：clab 骨干 b1 走 frrinit → vtysh 下发，`config_end` 正常触发，
回调注册只用 **4 秒**；netns 是 **30 秒**。

⚠ 顺带一提：挂在 `bgp_config_end` 的 MIDR 动作共**四个**（`bgp_midr_nds.c:4813-4816`：挂靠补拉、
引导专职化收尾、远端视图注册、事实首报），在 netns 上一个都不跑。

## 5. 解决办法（08-25 已全部落地，见 §5.3 改动清单）

### 5.1 growth / isolation：改编排，已验证跑通

按 `docs/midr-backbone运行手册.md` §3.0/§3.2 的规矩——**顺序对 + `until` 轮询等收敛判据，
不是死等固定秒数**。手工重跑 growth-test：

| 步骤 | 等什么 | 实测 |
|---|---|---|
| ① 起引导 b | `until` 日志出现「已向第二组注册 node/link 回调」 | 06:31:32 起 → **06:32:03 就绪**（31s） |
| ② 起代表 r | `until` `show midr reps` 出现条目 | 06:32:17 起 → **06:32:35 目录填上** `10.0.101.1 群1 GroupRep` |
| ③ 起 joiner j1 | 看 CL 决策 | 06:33:07 起 → 0.3s 内 `REP_LIST_RESP with 1 reps` → 06:34:07 `RECOMMEND 群 1 代表 10.20.1.2`（**= r，真代表**）→ 06:35:07 **`JOIN 群 1（1/1 条好链路，认识 1 个成员）`** |

与脚本注释里的期望值 `j1: 1/1, 认识 1 个成员` **逐字一致**。
**不改 conf、不改代码**，只把 `sleep N` 换成轮询判据。

> ⚠ **一条被证伪的备选**：本档初稿提过"起完 bgpd 后补敲
> `vtysh --vty_socket <sock> -c 'XFRR_end_configuration'` 让四个钩子正常跑"。
> **08-25 实测不成立** —— 报 `% Unknown command: XFRR_end_configuration`。它虽然在
> `vtysh.c:4227` 有 `DEFUN_HIDDEN`，但只在 vtysh 的 `-b` 配置下发流程内部使用，
> 不能这样从命令行直接调。想让 netns 与 clab 启动语义对齐得另找路子（或改模块侧
> 兜底间隔），**别照初稿那句去试**。

### 5.2 主 cl-test / pm-test：地址分家

选了「加 loopback 当 transport」这条（另一条是删静态邻居全走 join，但那样 pm-test 还得补
`midr bootstrap`，且会丢掉"静态 underlay + MIDR overlay 并存"这个本就该被覆盖的形态）。

loopback 直接取各节点 **router-id**（`10.0.X.1`），与链路地址天然分开：

| | 地址 | 用途 |
|---|---|---|
| 链路地址 | `10.10.X.2/30` | 静态 BGP 邻居（**conf 里一行未改**） |
| loopback | `10.0.X.1/32` | `midr transport-address`，MIDR overlay 走它 |

`setup.sh` 给每个 ns 的 `lo` 加地址，hub 上加 `10.0.X.1/32 via 10.10.X.2` 回程路由；节点之间
靠默认路由经 hub 互访 transport。netem 仍在同一条 veth 上，**延迟照样生效**。

pm-test 另需一步：只有两台、没有引导可问，走不了 join，故照骨干互连的做法用 `midr session`
手工建 overlay（双端对称写进 conf）。

### 5.3 改动清单（08-25 落地）

| 文件 | 改了什么 |
|---|---|
| `cl-test/setup.sh` | 每个 ns 加 loopback + hub 加回程路由 |
| `cl-test/configs/*.conf`（10 份） | `transport-address` 与 `midr bootstrap` 目标改 loopback（19 行）；**静态 neighbor 一行未动** |
| `cl-test/run_test.sh` | 9 台齐起 → **四阶段**（引导→代表→成员→newnode），每级等收敛判据 |
| `growth-test/run_test.sh` | 三处 `sleep` → `wait_bootstrap_ready` / `wait_rep_directory` / `wait_group_members` |
| `isolation-test/run_test.sh` | 同上两个等待函数；另落盘 `logs/.kill_marker` |
| `isolation-test/check_result.sh` | Phase 2/3/4 全文件 grep → 按 kill 行号卡（治坑 4 假 PASS）；Phase 3 判据由"全文件计数 ≥2"改为"kill 后 ≥1" |
| `growth-test/check_result.sh` | 失败诊断词不再武断归咎阈值，按 `无可用群代表` 分流提示（治坑 5） |
| `pm-test/bgpd-{a,b}.conf` | transport 改 loopback + 双端 `midr session` |
| `pm-test/start-node-{a,b}.sh` | 配 loopback + 到对端 transport 的路由 |

### 5.4 验证结果

| 套件 | 改前 | 改后 |
|---|---|---|
| growth-test | FAIL（j1 撞空目录自建野群，j2/j3 加入野群） | **PASS** —— j1/j2/j3 依次 `1/1 → 2/2 → 3/3`，与脚本期望逐字一致 |
| isolation-test | FAIL（7 FAIL + 1 假 PASS） | **PASS，8 条全过且都有真样本** —— 见下 |
| 主 cl-test | FAIL（newnode CREATE，三代表群号乱套） | **PASS** —— `newnode JOIN group 1` + `4/4 anchor sessions Established` |
| pm-test | I-5 双侧 0 条 | **通** —— 双侧各 17 条 I-5，`st_rtt_us≈40784`（rattan 设定 RTT 40ms，偏差 ~2%），丢包与 bw 正常波动 |

**pm-test 的改法比 cl-test 多一层**：它没有引导可问、走不了 join，所以除了地址分家，还要手工建
overlay。而 `midr session` **不能写进 conf** —— 写在 conf 里会在回调注册前就把会话建起来，
对端身份到达时无人接收（根因二），照样白搭。最终形态 = conf 只留地址，`start-node-{a,b}.sh`
里等日志出现「已向第二组注册」再用 vtysh 敲 `midr session`。因此每轮多花 ~30s，
**`-d` 要给到 140s 以上**（原来 90s 不够）。

**isolation-test 逐条**（`Final verdict: PASS`）：

```
Phase 1  PASS: f JOINed d's group          （改前 FAIL：f 撞空目录自建群）
Phase 1  PASS: f ANCHOR-connected to e
Phase 2  PASS: NDS debounce counted sessions down to zero
Phase 2  PASS: CL received the ISOLATED trigger and emitted RECONNECT
Phase 2  PASS: NDS executed RECONNECT and restarted the join flow
Phase 3  PASS: bootstrap was re-contacted after isolation (1 REP_LIST_REQ post-kill)
Phase 4  PASS: f fell back to CREATE after re-probing found no live rep
```

⚠ Phase 2 这次是**真样本**：f 以普通成员身份入群，kill 后日志逐条走完
`0 个已建立会话（第 1/2 次探测）` → `连续 2 次…判定孤岛` → `ISOLATED` → `RECONNECT`，
全部发生在 kill 行号（703）之后。改前 f 自任群代表、吃代表豁免，这条链一行都执行不到。
Phase 4 的 CREATE 也按新判据卡在 kill 之后，不再是那条假 PASS。

**主 cl-test 逐段**（地址分家 = 类二方案的验证）：

| 阶段 | 实测 |
|---|---|
| 引导就绪 | `✓ g1a ready at t=33s` |
| 三代表挂靠 | `✓ g1a's directory lists 3 rep(s) at t=20s`；`show midr neighbors` 从改前的 `% No MIDR (BGP-LS) sessions` 变成 **3 条 Established**，`GroupRep` 能力位正确 |
| ⑦ 守卫拒建 | 「transport 地址上有一条运维会话」日志 **0 次**（改前每个代表挂靠都撞） |
| newnode | `RECOMMEND 群 1 代表 10.0.12.1`（**= g1b，conf 指定的真代表**）+ 两个次优群锚点候选 → `JOIN 群 1（4/4 条好链路，认识 4 个成员）` → 4 条 `CL_ANCHOR` 全 Established |

⚠ 顺带修了两处**既有缺陷**（非本次改造引入）：

1. `cl-test/check_result.sh` 的锚点判据按 `$5=="CL_ANCHOR"` 取列，但实际列序是
   `Neighbor ASN State LS Group-ID Origin Capabilities`，**Origin 是第 6 列**——`$5` 取到的是
   Group-ID，恒不匹配。实撞：4 条锚点全 Established，判据仍报 `FAIL: ANCHOR attempted 4 but 0
   sessions Established`。改为直接认字段（`/Established/ && /CL_ANCHOR/`），不按列号数。
2. `cl-test/run_test.sh` 的 `wait_group_members` timeout 原设 120s，而成员自己那趟 join 要
   REP 60s + MEMBER 60s ≈125s，**必然差十几秒**（实撞卡在 2/4）。已调到 200s。

## 6. 坑速记

| # | 坑 | 症状 | 解法 |
|---|---|---|---|
| 1 | **不设 `LD_LIBRARY_PATH`** | `bgpd/.libs/bgpd` 链到宿主 `/usr/lib/frr/libfrr.so.0`，测的不是自己编的库 | `export LD_LIBRARY_PATH=<repo>/frr/lib/.libs`。⚠ **`docs/midr-test运行手册.md` §0 没写这条，建议补** |
| 2 | **等固定秒数而非收敛判据** | 顺序对了照样失败，且失败得像"代码有 bug" | 一律 `until` 轮询一个**看得见的判据**（目录非空 / 对端出现在表里），照骨干运行手册 §3.0 |
| 3 | **拿 transport-address 当链路地址** | overlay 会话静默建不起来，只在 debug 日志里留一行守卫提示 | 静态邻居只配链路地址；查的时候直接 `show midr neighbors`，看是不是 `No MIDR sessions` |
| 4 | **isolation-test 有一条假 PASS** | Phase 4 报 `f fell back to CREATE … confirms it's genuinely unstuck`，实际那条 CREATE 发生在 `06:04:16`，而 kill d/e 在 `06:07:15`，**与实验无关** | 根子在 `isolation-test/check_result.sh:59` **裸 grep 全文件**（`run_test.sh` 的 `wait_for_log` 倒是正确用了 kill 行号）。修法 = 判据也按 kill 时刻卡行号 |
| 5 | **growth-test 的失败诊断词指错方向** | j1 失败时打 `threshold cap not working`，照它去查 JOIN 阈值封顶会白查 | 改成中性措辞，或先判"有没有拿到目录"再判阈值 |
| 6 | **孤岛判据可能根本没被执行** | f 撞空目录后自任群代表，此后每拍都是 `PERIODIC_SYNC — 本节点是群代表，跳过退群判定` | 写判据时先确认被测节点**处在被测角色上**；记档 15 件的 (4,8)→(4,9) 孤岛切族至今未获检验 |
| 7 | **pm-test 两个节点共用 `--vty_socket /tmp`** | B 侧敲 vtysh 命令时连到了 **A 的** bgpd，报 `BGP instance is already running; AS is 65001`，命令静默落到错误的实例 | netns **不隔离文件路径**（同坑 1 的机制）。改成 `/tmp/midr-pm-vty-{a,b}` 各自独立。原先没人用 vtysh 所以一直没暴露 |
| 8 | **`--vty_socket` 指的目录必须先存在** | bgpd 起得来、但 vtysh 报 `failed to connect to any daemons`，看着像 bgpd 没起 | 启动前 `mkdir -p`。cl-test 系列的脚本本来就建了，pm-test 原先不用 vtysh 所以没建 |
| 9 | **`wait_*` 的 timeout 要盖住被等对象自己的耗时** | Stage 3 卡在 2/4 后放行，下一级在半收敛状态下启动 | 成员 join 要 REP 60s + MEMBER 60s ≈125s，timeout 给 120s 必差十几秒。已调 200s |
| 10 | **`show midr neighbors` 的列序有 LS 列** | 判据按 `$5=="CL_ANCHOR"` 取到的是 Group-ID，恒不匹配 → 4 条锚点全 Established 也报 `0 sessions` | 列序是 `Neighbor ASN State LS Group-ID Origin Capabilities`，Origin 是 **第 6 列**。更稳的写法是直接认字段而非数列号 |
| 11 | **我自己排查时踩的两下**（记此防后人重走） | ① 先看 g1a 日志没有 newnode 的请求，判"UDP 包没到"，实为 `head -10` 截断了后面的记录；② 抓包只滤 UDP，而 `REP_LIST_REQ` 走的是 **TCP 短连接**（列表交换），白抓一轮 | 包全都到了。查 MIDR 控制面**必须 TCP+UDP 都抓**（PEER_REQUEST/ATTACH 走 UDP，三种 LIST 走 TCP） |

## 7. 更正三处旧判断

1. **交接书 §甲-1 补注**「conf 里的 `address-family link-state` 块留着对 MIDR 功能**无害**」——
   不成立。有害的不是那个 af 块，是与它配套的 `neighbor <对端 transport 地址>`：它们占住 transport
   地址堵死 overlay。**删 af 块不够**，得让静态邻居与 transport 分家。
2. **补注**「cl-test 很可能本来就跑得通」——方向对（conf 确有 bootstrap、join 流程确被走到），
   但结论不成立：主 cl-test 卡在地址冲突上，跑不通。
3. **件② 执行档 §8**「靠静态会话载 LS → 件② 后必废」——对 pm-test 说对了，对 cl-test 说得不准：
   不是"静态会话传不了身份"，是"transport 地址被占、overlay 建不出来"。两者修法不同。

⊕ 本档 08-25 中途也自我更正过一次：初稿把四套归成同一个根因（`config_end` 迟到），
实验 7/8 的对照证明那只解释 growth/isolation，主 cl-test 与 pm-test 另有其因。
