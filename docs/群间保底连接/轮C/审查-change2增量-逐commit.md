# 审查：zhc change-2 增量（6 提交）逐 commit 结论

> 2026-08-18。范围 `607282d015..8ef4225d7f`（org `feat/nd-pm-cl`，zhc 08-13 推），
> 对应他的书面答复 `change-2-reply.md`（回我方 08-08 发出的《合并结论与知会》一～八节版）。
> 合并性质 = 移植适配改名，循《合并协作规范》；执行计划 = `/root/.claude/plans/合并change2增量-plan.md`。
> 落我方分支 `baseline-backbone`，按功能切三笔（跳过一笔），逐笔旧败新过。

## 一、逐 commit 结论

| # | commit | 内容 | 结论 | 落在哪笔 |
|---|---|---|---|---|
| 1 | `ab73fc6e` | 删接收侧 PEER_REQUEST 同群过滤 | **代码跳过**（我方批 2 已重写整个接收流程，他这笔是其子集），核对无残差 | — |
| 2 | `b9cc37d0` | JOIN 阈值封顶到群规模 | **收**，本轮最有价值一笔 | 笔 2 |
| 3 | `751e9072` | 新增 `test_anchor_established.sh` + `test_session_exclude.sh` 改用仓库 vtysh | **收** | 笔 1 |
| 4 | `f464d2fa` | growth-test（群生长，4 节点独立拓扑） | **收**，需拓扑适配（见 §三） | 笔 2 |
| 5 | `55c5848f` | RECONNECT 孤岛自救（NDS 检测 + CL 决策 + 执行） | **收**，helper 换我方零件（见 §二-3） | 笔 3 |
| 6 | `8ef4225d` | isolation-test（孤岛验证，4 节点独立拓扑） | **收**，需配置适配（见 §三） | 笔 3 |

## 二、动到我方代码的三处，怎么落的

**1）`ab73fc6e` 接收侧过滤 —— 跳过，已核无残差**

我方批 2 的接收流程（包长/版本 → 鉴权留位 → 排除名单 → 引导负面守卫 → 回配 + 台账登记）已包含他删除的那段。核对：全树无 `ignoring PEER_REQUEST` / `target group ... ours ...` 残留。他明说负面守卫那半"留给你方按你熟悉的引导识别逻辑来加"——我方已有，闸门以我方版为准。

**2）`b9cc37d0` JOIN 封顶 —— 干净落**

我方树的 pre-image 与他完全一致（`cl_count_good_member_links()` 的 `out_total` 出参上一批已收），原样应用 + 补他的函数头注释。日志文案随之变化（`5 条好链路` → `1/1 条好链路，认识 1 个成员`），连带三处见 §四。

**3）`55c5848f` RECONNECT —— 三个部件分别落位**

- 头文件：`MIDR_ISOLATION_DEBOUNCE_TICKS`、`MIDR_TRIGGER_ISOLATED = 7`、`MIDR_DECISION_RECONNECT = 9`、`isolated_ticks` 字段——**枚举值与我方无冲突**（我方 TRIGGER 到 6、DECISION 到 8），干净追加。
- 检测：`midr_established_session_count()` + `midr_isolation_check()` 原样移植，挂进我方版 `midr_periodic_sync_timer()` 末尾（B1 老化扫描之后，两者无逻辑交互）。
- 执行：**他的 helper `midr_restart_join_from_bootstrap()` 不引入**。我方 LEAVE 分支已把等价逻辑展开写了（三道守卫 + `midr_group_reconverge(0)` + `midr_join_round_start()`），RECONNECT 照同一模式拼，语义等价，避免同一段逻辑两份。
  - ⚠ 唯一有意的差异：**RECONNECT 不查 `config_group_id`**（LEAVE 查）。这是他的原设计意图，且他在 commit message 里明说是为了不让我方那道"配置群号优先"守卫误伤自救——手配群号的节点也该能从彻底失联里爬出来（重走 join 后仍会落回配置群号）。
- 日志级别按我方四档判据调整（`MIDR_FLOW_LOG` → `zlog_warn`/`zlog_info`），**文案一字未动**——isolation-test 直接 grep 这些串。

## 三、两套新测试的适配（他树全绿，我方树必挂）

根因都是他不知道我方保底轮 2 的三项变化：

| 变化 | 撞到哪 | 怎么适配 |
|---|---|---|
| **引导 / 群代表角色硬互斥**（批 5b，引导优先） | growth-test 的 r 兼任"群代表 + 引导"，在我方树上会被收敛成纯引导 → 群 1 根本不存在，测试必挂 | 拓扑 4→5 节点，**拆出专职引导 b**；r 只当群 1 代表，靠挂靠钩子自动连上 b，b 从 r 的 NLRI 推导目录应答 joiner |
| **`midr rep group` 已删**（批 1.5，目录改纯推导） | growth-test 的 r、isolation-test 的 a/d/e 都手配了目录 | 全部删除；改由群代表配引导候选、挂靠上去，让引导自行推导 |
| **`midr bootstrap` 的 `router-id` 必选**（批 5a，协议 v3） | 两套测试的 joiner 配置都是旧语法 | 逐条补 `router-id` |
| **引导不发本地 NLRI**（批 5b） | 引导那份 conf 写不写 `distribute` 都一样 | 非引导节点补 `distribute bgp-fabric-link-state`；引导不写（代码会关，不写是让配置与实际一致） |

**另外修了一个他新写脚本里的老坑**：`growth-test/teardown.sh` 与 `isolation-test/teardown.sh` 都写了
`ip netns exec ns-xx-$node pkill -f bgpd` —— 正是我方 §9.3-5 给他主 `teardown.sh` 修过的跨容器误杀
（`ip netns exec` 只切网络命名空间、不切 PID 命名空间，pkill 看到宿主整张进程表，会杀光所有容器里的
bgpd）。两份都已改成 `ip netns pids` 逐个 kill。**这条要进 §9 补录告诉他**：修过的坑在新文件里复发了。

## 四、判据与文档连带（JOIN 封顶引起）

1. `plot_cl.py:93` 正则 `(\d+) 条好链路` 失配 → 改 `(\d+)(?:/\d+)?`，新旧文案都能解析。
2. cl-test 主判据只 grep 前缀（`MEMBER_PROBE_DONE → JOIN 群`），**不受影响**。
3. `configs/bgpd-g1b.conf:28` 注释"群 1 只剩 4 台 < 5 阈值，终局是 CREATE"**已过时**：封顶后 4/4 即可入群，终局回到 JOIN。已改。
4. `docs/midr-clab-regression.md` 轮 B（该轮 08-15 起已标记不跑）的判据"减到 3 台 → 仅 3/5 → CREATE 群 4"**已随封顶失效**（3 台时阈值也降到 3，判 JOIN）。未改写判据（不跑了），加了失效注记 + 指向 growth-test。
5. **待验证的连带**：记档第 22/27 条说 `test_leave_rejoin` / `test_session_exclude` 因"群 1 只剩 4 台、newnode 必 CREATE"而暂时跑不了——封顶后 newnode 应能 JOIN（4/4），**这两个测试的前提可能已自动恢复**。

## 五、验证记录

**笔 1：测试判据修真** —— `test_anchor_established.sh` 在我方树上**直接通过**，9 项全 ✓：newnode 侧 4 条锚点会话 Established、4 个锚点节点反向也看到 newnode Established、无旧拒绝签名。反过来坐实我方批 2 闸门重写正确。

**笔 2：JOIN 封顶 + growth-test** —— 严格旧败新过（同一拓扑、同一条好链路）：

| joiner | 旧代码（封顶前） | 新代码（封顶后） |
|---|---|---|
| j1 | `群 1 仅 1/5 条好链路 … CREATE 新群 2` | `JOIN 群 1（1/1 条好链路，认识 1 个成员）` |
| j2 | 同理 CREATE | `JOIN 群 1（2/2 条好链路，认识 2 个成员）` |
| j3 | 同理 CREATE | `JOIN 群 1（3/3 条好链路，认识 3 个成员）` |

`check_result.sh` 判 PASS：群 1 从 1 人长到 4 人。阈值随群规模逐级抬升，与他文档预期完全一致。

**笔 3：RECONNECT + isolation-test** —— 四个 Phase 全 PASS，**判据一处未改**（原担心要按我方树行为重定，实测不必——他的判据没断言重试次数）：

```
11:05:53  JOIN 群 12（1/1）+ ANCHOR 建连 e        ← 稳态：2 条会话
11:06:14  0 个已建立会话（第 1/2 次探测）          ← d/e 被杀，去抖第 1 拍
11:06:44  连续 2 次探测 0 个已建立会话，判定孤岛，通知 CL   ← 满 60s 去抖窗，间隔精确 30s
11:06:44  MIDR CL: ISOLATED — 群 12 …… RECONNECT
11:06:44  MIDR I-7：RECONNECT 群 12 因失联触发，自动重新加入（1 个引导候选）
11:06:59  无可用群代表 → CREATE 新群 1 → 自任首任代表 → 挂靠钩子建 ATTACH 会话
```

**一处我方树独有的行为差异（比他树更好，值得写进 §9 补录）**：他文档第七节末观察到"f 大约每 90 秒
自动重试一轮，直到连上活节点"——那是因为他树上 CREATE 出的单人空群仍是零会话，同一套检测反复触发。
我方树上 f CREATE 后**自任代表 → 挂靠钩子立刻把它挂上引导 a**，会话数回到 1，孤岛判定不再成立
（实测：CREATE 之后日志里再无"已建立会话"计数行）。即**保底结构把那个空转循环自然消掉了**，而他的
判据照样全过。

**顺带端到端验了我方四层结构**（isolation-test 的适配拓扑正好是一套最小四层）：d/e 两个群代表各自
`ATTACH_REQUEST` 挂上引导 a → a 从它们的 Node NLRI 推导出目录 → 应答 f 的 REP_LIST_REQ 时打
`2 reps: 0 rep_dir + 2 derived`（0 条手配、2 条纯推导）→ f 据此完成 join。挂靠钩子、ATTACH 专用
消息、纯推导目录三件在同一条链上跑通。

## 六、意外收获：记档第 22/27 条的"跑不了"随封顶自动解除

记档第 27 条（连带第 22 条）写的是：`test_leave_rejoin.sh` / `test_session_exclude.sh` 前提是"newnode 已
JOIN 群 1"，而 g1a 收敛成专职引导后群 1 只剩 4 台、**永远凑不满 5 条好链路**，故两测试暂时跑不了，
"真要修得给拓扑加一台低延迟的群 1 成员"。**JOIN 封顶合入后这个前提自动成立了**——4 台时阈值也是 4，
不必改拓扑。实测：

- cl-test 主流程：`MEMBER_PROBE_DONE → JOIN 群 1（4/4 条好链路，认识 4 个成员）`（原为 CREATE 新群 4）；
- `test_leave_rejoin.sh`：**全过**（降级链路 → 25s 内 CL 判 LEAVE → NDS 重开 join → 重新 JOIN 群 1 4/4，闭环）；
- `test_session_exclude.sh`：**全过**（5 个检查点），但**修了 3 处判据**才过，见下。

**`test_session_exclude.sh` 修的三处判据（都是判据问题，代码行为全部正确）**：

| # | 原判据 | 为什么不成立 | 改成 |
|---|---|---|---|
| 1 | grep `MIDR 会话排除：<transport> 加入/移出排除名单` | 两层失配：代码文案有 `router-id ` 几个字，且批 2 换 rid 键后打的是 rid、脚本传的是 transport（**即记档第 29 条**，其触发条件"等第 27 条前提修好"现已满足） | grep `……：router-id <rid> ……` |
| 2 | grep 发起侧 `<rid>/32 在会话排除名单中，跳过自动建连` | 排除生效有两条路径，实测走的是**接收侧**（被排除的对端先来敲门 → `拒绝 PEER_REQUEST —— 发起方 rid ... 在会话排除名单中` + 回 PEER_REJECT）；本机 peer 对象仍在 Active 重试，发起侧走去重分支、够不到那行 | 两条路径任一命中即算数（判据要验的是"排除挺过重收敛"，不是"走了哪条分支"） |
| 3 | `show midr neighbors` 里**出现** transport 即判失败 | 该命令混列 Established 与 Active——被排除的对端会持续重试、留下一个 `Active (no route)` 行，那恰恰是"没连上"的证据（我方体检溢出第 2 条早记过"别数行数"） | 查 **Established**：有 Established 才算被重连 |

三处的共性 = **判据查"动作/现象"而非"事实结果"**，正是我方一贯要求的反面教材；第 2、3 处属本轮新发现
（第 71、85 行），第 1 处是记档第 29 条的既有账。**这三条要进 §9 补录知会他**。

**⊕ 第 2 处牵出一个我方真实的可观测性缺口，已补代码（本轮唯一一处我方自主改动，非移植）**：

排除名单在我方有两处判据，分属两条建连路径——群内走 `midr_discovery_should_peer()`，群间/骨干/挂靠直接走
`midr_ctrl_connect()`（定稿结论 15）。后者命中时打"跳过自动建连"，**前者却是静默 `return false`**。于是运维
拉黑一个同群节点后，最主要的那条路（重收敛）一点痕迹都不留，运维和排查都只能靠"会话没建成"反推。

修法 = `should_peer()` 的排除分支补一条 **info**（`bgp_midr_nds.c`，只给排除这一条补；`is_self` 与"不同群"
是常规筛选，补了是噪声）。**级别定 info 的评估**：本函数最高频调用点是收包路径 `midr_nds_on_node_nlri`，
而其频率是 MIDR keepalive 撑出来的（每 5s 重发一轮 Node NLRI）——那是**过渡态**，keepalive + expire 已排期
删除（轮 4/5），删后 NLRI 只在真变化时发，再往后换第二组 upsert 回调、语义本就事件驱动，届时自然降频，
**不必回头改级别**。实测更乐观：整轮测试该日志只出现 1 次（排除后会话即拆，收包路径没有反复触发）。

判据随之收回直观设计（原先那版"两条路径认其一"有隐患：双侧对称执行 `no midr session` 时对端不会来敲门，
接收侧那条日志也不会有）。正样本已拿到：`MIDR 会话排除：router-id 10.0.12.1 在排除名单中，群内自动建连
跳过它（运维 no midr session 生效中）`，`test_session_exclude.sh` 5 个检查点全过。

## 七、clab 收尾回归（08-18，两套台子全绿）

宿主重启后 **veth 并未丢失**（27 个容器与数据面接口都在），所以只换二进制 + 重启 FRR，没重新部署。
⚠ **执行期自己绊了一跤（不是新坑，手册早有正解）**：我没照 `docs/midr-clab-regression.md` §2 的写法，
漏了 `-u root`，于是 27 台的 `frrinit.sh restart` 全部静默失败（`Only users having EUID=0 can start/stop
daemons`，exit 1）——**二进制拷进去了、跑的还是旧进程**，差点拿旧二进制跑完整轮回归。
**教训落在核对方式上**：手册原来的自检是 `md5sum` 比对文件，而这个失败模式下**文件是新的、进程是旧的**，
md5 照样通过。已给手册补一条按进程运行时长判断的核对（见该文件 §2）。

**12 lab（midr-join）轮 A** —— 逐项与批 6 基线一致：

| 判据 | 批 6 基线 | 本轮 |
|---|---|---|
| 终局 | `CREATE 新群 4` | ✅ 同（`Local group-id : 4`） |
| ANCHOR（核心） | 群 3/0 选 2 个候选、2 条 `CL_ANCHOR` 全 Established | ✅ 同 |
| 稳态会话 | 3 条（1 ATTACH + 2 CL_ANCHOR） | ✅ 同 |
| 同群互联 | 群 1 四台各 3 条、群 2/3 各 2 条 | ✅ 同 |
| 不变量①②③④ | 非引导无 group 0 / 挂靠 min(2,1) / 目录含群 2·3·4 / 节点表 11 条 | ✅ 全过 |

**封顶在这条路径上的表现**（旧 → 新，结论不变）：
`群 2 仅 0/5 条好链路` → `群 2 仅 0/3 条好链路（认识 3 个成员，最差 rtt=25354 us）`。
阈值确实按 `min(5,3)` 降了，但卡点是 **rtt 25ms 超 20ms 门槛导致好链路为 0**，阈值再低也不够——
所以 12 lab 终局不受封顶影响。**据此修正了 `docs/midr-clab-regression.md` 轮 B 段我当天早些时候写错的
注记**（原写"3 台时阈值降到 3 → 判 JOIN"，漏了"群 1 已无代表、根本选不到"这一层，首因搞错了）。

**backbone（13+2 节点）** —— 本轮真正要验的"新检测块没碰坏 `periodic_sync` 既有职责"：

- r1（群 1 代表）8 条 Established：**2 条 ATTACH（K=2 满员）** + 4 条 SAME_GROUP（群内全互联）+
  1 条 CL_ANCHOR（到群 2 代表）+ 1 条 PEER_REQ_REPLY；r2 同样 2 条 ATTACH 满员。
  台账六类原因里出现了四类，挂靠钩子 / 群内互联 / 群间锚点 / 回配全在工作。
- **全网 27 台扫描：`判定孤岛` / `断连超时`(B1 拆边) / `RECONNECT` 命中 0 条**——新插进周期任务的
  孤岛检测在健康网络里完全静默，既没误判也没影响 B1 老化与种子刷新。
