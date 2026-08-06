# 轮 A 交接：合并已完成，待跑测试

> 2026-08-06。轮 A（合并 zhc 的 nd-pm-cl 增量）**代码部分已完成并提交**，剩测试与推送。
> 上游依据：本目录《核对-zhc改动逐处.md》；开工前答疑全档（46 条批注/十一轮）= `/root/.claude/plans/mellow-rolling-hartmanis.md`，其 §8 是四类决定清单、§8.3 是发 zhc 的交付料清单。

## 1. 已完成：六笔合并

分支 `baseline-backbone`，`3a60793..84cdcd0`，18 文件 +1314/−120，**每笔单独编译过、零新增告警**，工作区干净。

| 笔 | commit | 内容 | 我方动手 |
|---|---|---|---|
| 1 | `3a60793` | REP_ELECT / REP_RESIGN 入 I-7（c-1） | 群号 0 守卫、卸任删名录自己那条 |
| 2 | `25e8794` | CL 稳态退群 + NDS 自动重加入（c-2 + c-9 代码部分） | 改调 `midr_join_round_start()`、配置群号忽略 LEAVE |
| 3 | `112e661` | `no midr session` 持久排除（c-3） | VTY 次序（解除排除挪到守卫之后）+ 成功路径补一次 |
| 4 | `502007a` | 群间锚点全套（c-4/5/10/11） | 备选池统一规则、停探代做、日志文案 |
| 5 | `1d32991` | 注释清理 + 测试脚手架（c-6 + c-7 + c-9 测试部分） | 无 |
| 6 | `84cdcd0` | 留群阈值封顶（c-8） | 无 |

**分组两处修订已被实测坐实**（核对档 §F 原顺序会挂）：
- 笔 5/笔 6 对调 —— c-8 的 cl.c hunk 建立在 c-6 缩排后的注释文本上，原序两个 hunk 全 reject；对调后零手工全绿。
- c-9 的测试脚本部分移入含 c-7 那笔 —— 它改的是 c-7 才写的注释块与 delay 参数，留在笔 2 会四个 hunk 全挂。

**三处真冲突**（与预研判断一致，其余 7 处 reject 是级联，修好第一处后自动消失）：I-7 switch 尾部插两个 case（我方 `c603a97` 改写过 CREATE）／`midr_originate_group_update` 时间戳两行（`midr_propagate_self` 已被轮 1 换成 `midr_nds_report_node`）／RECOMMEND 分支尾部（我方手配群号分支重写过）。

## 2. 我方动 zhc 代码 7 处（发文档要逐处附 diff 与原因）

编号沿用核对档 §D（第 6 处 = 保底轮 2 的建连原因入参，**本轮未做，属轮 B**）。

| # | 在哪 | 做了什么 | 出处 |
|---|---|---|---|
| 1 | LEAVE 分支 | 手写的四步改调 `midr_join_round_start()`（我方已有公共 helper，三入口共用） | 核对档 §D-1 |
| 2 | LEAVE 分支 | **语义变更**：配置群号不为 0 就忽略 LEAVE。归属听配置，真退了也会被重开的 join 按配置群号拉回同一个群 | §D-2 |
| 3 | REP_ELECT | 置位前加群号 0 守卫。引导节点群号即 0，"群 0 的代表"会替不存在的群应答成员表、污染名录 | §D-3 |
| 4 | REP_RESIGN | 清位后删代表名录里自己那条。组装 REP_LIST_RESP 的来源一不看能力位，不删则卸任后仍宣称是代表 | §D-4 |
| 5 | VTY `midr session` | 解除排除挪到 S3 撞车守卫之后（原次序下守卫拒绝＝命令失败，排除却已解除）；**附带**：守卫内"已是 overlay 会话→CMD_SUCCESS"是成功路径，在该分支补一次解除 | §D-5 / 问题② |
| 7 | RECOMMEND 分支 | **锚点候选选取规则改写**：原固定取 CL 第 2/3 名 → 改为「候选池 = CL 前三名，剔除 `gid == target_gid`，取剩下前 2」。原写法的前提是"第 1 名必定是我要进的群"，而配了群号的节点不采纳 CL 群号，第 1 名对它只是外群、永远拿不到；配置群号恰等于第 2/3 名时那个槽位还会哑火。没配群号时行为与原实现完全一致 | plan §4.4 |
| 8 | ANCHOR 分支尾部 | **代做 zhc 漏的收口**：停次优群**成员**的探测（ta 只停了代表）。成员既不在 rep_dir、又不带 `is_adjacent`，探测回包还刷 `last_seen` 让 expire 永远轮不到 → 每评估一次跨群就永久多养一批探测，且陈旧群号的僵尸条目会污染 `midr_group_members()`（只匹配群号、不看活性与邻接），令"落定的群里是不是只有我"判错 → 死群 | plan §4.1b-5 |

> **第 8 处的实现坑（发文档时要写）**：判据**不能只写** `!is_adjacent`——`midr_ctrl_connect` 不置该标记（ta 有意为之，免得污染 CL 本群统计），只靠它会把**刚被选中、刚建好会话**的搭桥对象一起停掉。实际实现里排除了 `decision->evidence` 里那几个（≤4 条线性比对）。核对档 §C 给的参考补法正是缺这一道。

另有一处**我方自己的**文案改动（不属"动 ta 代码"）：`RECOMMEND` 兜底路径日志 "按新建群处理" → "跳过探成员直接按配置群号落定"（原措辞易读成"断定这个群不存在"，实为"目录里没人可问成员名单"）。

## 3. 静态检查：三处改动 × 三个测试，均无冲突（已核，不必重查）

| 改动 | 交互 | 结论 |
|---|---|---|
| 配置群号忽略 LEAVE | `configs/bgpd-newnode.conf` 配的是 `midr group-id 0`，而 `config_group_id` 语义为"0 = 未配置"，守卫判 `!= 0` | `test_leave_rejoin.sh` 不受影响 |
| 备选池统一规则 | newnode 无配置群号 → `target_gid` = CL 第 1 名 → 剔除后剩第 2/3 名 | 与 zhc 原行为逐字一致 |
| VTY 次序 | `test_session_exclude.sh` Step 3 执行时 peer 已被 Step 1 删除，`peer_lookup` 返回 NULL、不进守卫，直落解除排除 | "移出排除名单"日志照出 |

## 4. 待办：跑测试

```bash
systemctl stop frr          # ⚠ 必做：宿主常驻 FRR 的 zebra/socket 会穿透 netns 毁掉测试
cd frr/midr-test/cl-test
./run_test.sh               # 主流程，约 125s+（REP_PROBE_DONE 60s + MEMBER_PROBE_DONE 60s）
./test_leave_rejoin.sh      # 需 run_test.sh 跑完且实例仍在
./test_session_exclude.sh   # 同上
```

**再加验 12 节点 clab 双轮回归**（执行总纲"实验与验证规矩"第 1 条要求，**别漏**）：判据与坑见 `docs/midr-clab-regression.md`（轮 A=JOIN 群 1 / 轮 B=停 g1d/g1e 后 CREATE 群 4）。比 netns cl-test 更接近真实，而本轮合入的 c-8（留群阈值封顶）恰恰改的是 PERIODIC_SYNC 判定，正该在 12 节点环境验。

```bash
# 宿主重启过则先重建 veth+netem：clab deploy -t containerlab/midr-join.clab.yaml --reconfigure
# 日常换二进制别 destroy+deploy，用总纲第 4 条那段循环（bgpd 和 vtysh 两个都要拷）
```

- **pm-test 免跑**：不触 PM 路径，且 c-7 改 toml 基线（丢包 0→5%）那笔已剔除，pm-test 基线未动。
- **五个脚手架坑跑前必看**：决策 `docs/decisions/midr-bootstrap-resilience.md` §5（teardown 不杀 bgpd／日志 append 致假阳性／`pkill -f` 自杀→用 `[l]ibs` 方括号写法／bgpd.db 全局共享／宿主 FRR 重启自启每轮必查）。
- **ANCHOR 段过不了是预期，不算失败**：跨群会话建不成——PEER_REQUEST 接收侧"目标群号 ≠ 我群就丢"未放宽（我方原有规则，只为同群加入设计），属**轮 B 闸门**。`check_result.sh` 的锚点判据只 grep 本端"尝试建连 N"、没验 Established，所以它可能反而"过"——**别把它当成搭桥真的通了**。

### 执行结果（2026-08-07，两套全绿）

环境：宿主 FRR 测前停、测后恢复；clab 因宿主重启过 veth 已丢，先 `--reconfigure` 重建再灌新二进制（bgpd + vtysh 两个，md5 校验一致）。

#### netns cl-test：三件套 + 两个补测

判据一律查事实（`show midr join` / `show midr neighbors`），不采信脚本的日志断言。

| # | 实验 | 结果 | 事实判据 |
|---|---|---|---|
| 1 | run_test.sh 主流程 | ✅ PASS | t=125s JOIN 群 1；group-id=1；群 1 五条 Established |
| 2 | ANCHOR 段 | ❌ **预期失败** | 4 条跨群会话全 `Active (no route)`，0 条 Established |
| 3 | test_leave_rejoin.sh | ✅ PASS | t≈25s LEAVE；群号清 0、join_phase 回 probing-reps、群 1 会话全拆；**40s 后自动重新 JOIN、5 条 Established**（脚本本身只验到"发起了请求"，此为补验的闭环） |
| 4 | test_session_exclude.sh | ✅ PASS | 三步全过，Step 3"移出排除名单"照出（我方改动 #5 的落点） |
| 5 | **补测：改动 #2 正向**（三个测试都没覆盖） | ✅ PASS | `config_group_id=1` 时劣化链路 → CL 照常判 LEAVE → NDS `忽略 LEAVE——本节点手配群号 1`；群号保持 1、5 条会话不动。与 #3（`=0` 走完整 LEAVE）构成旧败新过对照 |
| 6 | 补测：改动 #5 幂等分支 | ✅ PASS | 会话已是 overlay 时再敲 `midr session` → `已存在…已确保形态一致`，会话不受损 |

**ANCHOR 失败的因果链已坐实**（比原推测更硬）：newnode 发的 PEER_REQUEST 带自己的群号 1 → 对端 `ignoring PEER_REQUEST from 10.0.99.1 (target group 1, ours 2/3)` → 重传 5 次放弃。**环境因素已排除**：newnode 有默认路由、PM 对 50ms 侧探测实测通。

**check_result.sh 假 PASS 实证**：它见"尝试建连 4"即报 `PASS: anchor connections established to all 4 candidates ✓`，而事实 0 条 Established。§4 的警告成立。

#### clab 12 节点双轮

| 轮 | 结果 | 判据 |
|---|---|---|
| 轮 A（JOIN） | ✅ PASS | RECOMMEND 群 1（rtt=181us）**≠ 目录首条群 3**；t0+120s JOIN 群 1；group-id=1、5 条 Established；反证 `st_loss=1.000` 0 次、冒充键探测 0 次 |
| 轮 B（CREATE） | ✅ PASS | RECOMMEND 仍选群 1；`群 1 仅 3/5 条好链路，CREATE 新群 4`；group-id=4 |
| ANCHOR（两轮） | ❌ 预期失败 | 同 netns |

**c-8（留群阈值封顶）拿到两级实证**。交接文档只说"正该在 12 节点环境验"没说验法——验法是盯**非代表的群 1 成员**：

- 群 1 五台：g1b `仍有 4/4 条好链路（认识 4 个邻接节点），留群`；无 c-8 则 `4 < 5` 当场判退
- 群 1 减到三台：g1b 连续 `2/2 条好链路，留群`；无 c-8 则小群每 30s 判一次退群、集体散伙（正是其注释所述"群越小越先散伙"）
- 边界正确：**入群**仍用绝对阈值（轮 B 的 `3/5`），只有**留群**封顶（`2/2`），两者未互相污染

**改动 #2 在轮 B 挡住了一次竞态判退**（真实回归中自然浮现，非构造）：停 g1d/g1e 后出现窗口——PM 探测失败感知快于节点表 15s expire，分子已掉、分母仍是旧值，g1b 于 20:00:08 判 `3/5 → LEAVE`、20:00:38 判 `2/3 → LEAVE`，两次均被 `忽略 LEAVE——本节点手配群号 1` 挡住（g1b 的 frr.conf 静态配了群号），群 1 三台得以保持完整、轮 B 判据成立。

> **口径澄清（08-07 讨论后修正，别把这条当普适正确性收益）**：改动 #2 有两个独立价值，适用范围相反。① **省一次无谓拆会话+重建**（原始设计目的，决策 §5.2）——群越大拆得越多，**大群收益大**；② **挡住上述竞态**——**只对小群成立**：大群（如 20 台死 2 台）窗口期内 good_links 仍 ≥5，压根不会判 LEAVE，碰不到这个竞态。原稿"救了场"的说法夸大了②的普适性。

#### 顺带记档（本轮不改，留后续轮次）

1. **量具不准**：LEAVE 后 `show midr join` 的 `Members linked` 未清零（显示 5，而会话表已空）→ 进保底轮 1 命令体检清单。
2. **CL 视图与会话计数口径差**：补测时 CL 报"认识 4 个邻接节点"而 `show midr neighbors` 有 5 条 Established（g1b 刚重建会话、`is_adjacent` 未同步）→ 轮 B 台账判据若用这两个数需注意口径。
3. **CL 侧一条三级链条**（轮 A 实测 + 08-07 讨论厘清；本轮不改，是否反馈 zhc 待轮 C 定）——小群一旦被判退就再也回不来：
   - ① **判退带随机性**：留群判定的分子（PM 指标）与分母（节点表 `total_adjacent`）来自两个更新速度不同的数据源。expire 窗口 15s、PERIODIC_SYNC 周期 30s，撞上就判退、没撞上就 `2/2 留群`——同一物理事件（两台机器下线）的输出随定时器相位摇摆。
   - ② **退了回不去**：入群阈值 5 **不封顶**（c-8 只封顶留群），小群成员数本就 <5，重走 join 必转 CREATE；且 RECOMMEND 只按代表链路质量选群、不看群规模，探完成员不够也**不回退次优群**（`bgp_midr_cl.c:342` zhc 自注"当前不支持次优代表重试流程"）。
   - ③ **永久孤立**：CREATE 后自任代表，被 PERIODIC_SYNC 第一道守卫「本节点是群代表，跳过退群判定」短路而不再评估；成员数 1 又吸不到新节点（新节点探它只得 1 条好链路，必然另起 CREATE）。合群逻辑无人实现。

   本次靠改动 #2 兜住①（限配了静态群号的节点，**没配的没有这道保险**）。①② zhc 代码里有注释自认待办，③ 未见任何记录。

   **⊕ 补充两条（08-07 讨论追加，比上面三级更要紧）**：

   - **④ 入群是个死锁——群永远长不出来**：要 JOIN 群 X 得先有 ≥5 条好链路，而 X 的成员只能靠别人 JOIN 增加，**先有鸡还是先有蛋**。查证：`MIDR_DECISION_JOIN` 全代码只有一个产生点（`bgp_midr_cl.c:360`），条件 `good_links >= 5` 无封顶无例外（封顶只在留群那条路）。于是新节点接连到来时会**每人建一个单节点群**：X1 探现有群都不够 5 → CREATE 群 N；X2 探（含只有一台的群 N）仍不够 → CREATE 群 N+1……**唯一的种子来源是静态配置 `midr group-id`**——clab 群 1 那 5 台是 frr.conf 写死的，newnode 能 JOIN 成功正因为群开局就有 5 台，不是长出来的。**当前 CL 只支持"群事先规划好"的部署，不支持自组织成群。** 这条是主路径上的设计缺口，比①②③三条边界情况都值得反馈。
   - **① 的窗口在换 BGP 保活后会变大**：MIDR 自己的 keepalive+expire 将随第二组合并删除、改用 BGP 原生保活，届时"多久发现对方死"由 holdtime 决定（默认 180s）。留群判定每 30s 一次，180s 窗口内会判 6 次——**比现在 15s 撞一半概率更糟**。此条不会随合并自动消失，反要盯 holdtime 定多少（轮 1 实验 ④ 顺带测）。

   > 附带澄清（讨论中厘清）：②说的"回不来"不是"回不到原群"——退群本就是为了离开原群，那不是问题；真正的问题是**退群后去不了任何有意义的群，只能自建单节点群**，而这一条完全由 ④ 决定。
4. **PEER_REQUEST 放弃时的 warn 文案误导**：写"请检查本端到 X 的 underlay 路由"，实际原因是对端闸门拒绝。轮 B 放宽闸门后该场景消失，但文案本身值得改。
5. **teardown.sh 的 pkill 会杀掉调用它的命令链**（本次实测 exit 144）—— `midr-bootstrap-resilience.md` §5 坑 3 的直接复现，`cd` 与 `teardown` 务必分两条命令。
6. clab 下 vtysh 报 `frr.conf processing failure: 11` 是通用噪声（frr.conf 内无 wlk traceroute 命令；MIDR 配置全部生效，**不是**手册坑 3 的"目录空空"症状）。
7. 两套环境下 ANCHOR "尝试建连 4"最终都只余 2 条 Active 残留（rep 那两条被 CREATE/LEAVE 的 detach 清掉），非新问题，记以备轮 B 对照。

#### 执行中遇到的两个环境前提（下次照做）

- **`test_session_exclude.sh` 调裸 `vtysh`，命中的是系统那个**（apt 装的官方 FRR 10.5.0，不含 MIDR）→ 跑前把仓库 vtysh 前置进 PATH。同"换二进制要连 vtysh 一起换"的机制：vtysh 自带编译期命令表，解析不过就不转发给 bgpd。
- **三个测试顺序不能反**：`test_session_exclude.sh` 的 Step 2 会把 `config_group_id` 设成 1，而"配置群号非 0 就忽略 LEAVE"正是改动 #2 —— 反着跑会让 `test_leave_rejoin.sh` 必然失败。§4 给的顺序正确，原因比文档所述更强。

## 5. 跑完之后

1. 测试结论补记本文档；
2. 经用户确认后 `SYNLS -thu`（工作区已干净时它只推不提交）。⚠ 该命令内部是 `git add .`，执行期间任何临时文件都不许进 TsingHua 工作区；
3. **下一步不是轮 B，是保底轮 1**（执行总纲步 1.5，08-06 钉死"不并行"）：命令体检（`midr session`/`midr role`/`show midr *` 多处失修）+ 新实验拓扑一份四用（专职引导 / underlay-overlay 真分离 / 分家 rep 双会话预演 / BGP 保活验证）。它产出的正是轮 B 要用的验证环境。**谁来做（续同会话 / 新会话 / 用户手动）按总纲要求在轮 A 汇报时当场拍板。**
4. 轮 1 顺带触发两件事：**8212 专题**（真分离拓扑最可能暴露它，一旦观察到 LS 不通就地做；硬期限是交付前）与**后备三项重评**（保活深化 / 分家四件 / 骨干自动化，输入都来自轮 1 的 ③④）。
5. 再之后才是轮 B（骨干网 + 闸门），开工前必读：核对档 §D2 与 §G 四条防重走、`docs/群间保底连接/方案定稿.md` 结论 15/20–23、执行总纲"总执行顺序"计划单。

## 6. 新会话开场白（粘贴用，2026-08-07 更新）

```
任务：跑完轮 A 的验证测试，这是轮 A 收尾前的最后一步。

先读两份（新规矩要求，别跳）：
1. @docs/群间保底连接/轮0/交接-轮A执行结果与测试待办.md —— 本轮全部背景，
   §4 是你要执行的验证清单；
2. @docs/群间保底连接/执行总纲.md 的三处 —— 分轮表里"保底轮 0"那行、
   "总执行顺序"计划单、"实验与验证规矩"节。

现状：
- 轮 A 的六笔合并已完成（3a60793..84cdcd0），编译零新增告警、工作区干净，
  **别再动代码**；此后的几笔（a620626 / 206c1c9 / 8f4543f / f35be2d /
  5bb70f2）都是文档，不影响测试；
- 我方在 zhc 的代码上动了 7 处，每处的意图与出处都写在对应 commit 说明里；
- 全部改动只在本地提交、**尚未推送**。

要跑的（两套都要，别只跑一套）：
- netns cl-test 三件套：run_test.sh 主流程 + test_leave_rejoin.sh +
  test_session_exclude.sh；
- 12 节点 clab 双轮回归（判据见 docs/midr-clab-regression.md）；
- pm-test 免跑（不触 PM 路径，且改 toml 那笔已剔除、基线未动）。

硬前提与坑：
- 跑前必做 systemctl stop frr（宿主常驻 FRR 会穿透 netns 毁掉测试）；
- cl-test 的五个脚手架坑见 docs/decisions/midr-bootstrap-resilience.md §5；
- clab 若宿主重启过，先 clab deploy --reconfigure 重建 veth+netem；日常
  换二进制别 destroy+deploy，bgpd 和 vtysh 两个都要拷。

判读要点：
- **ANCHOR 段过不了是预期**（跨群会话要等轮 B 闸门放宽接收侧过滤），记档
  不算失败；
- 反过来更要当心：check_result.sh 的锚点判据只 grep 本端"尝试建连 N"、
  **没验 Established**，所以它可能显示"通过"——那不代表跨群会话真建起来了；
- 我方三处改动与三个测试的静态交互**已核清**（该文档 §3），无需重查。

跑完：
1. 把结论补进该文档 §4；
2. 问我要不要 SYNLS -thu 推送（工作区干净时它只推不提交；⚠ 内部是
   git add .，执行期间别让临时文件进工作区）；
3. 顺带按新规矩看一眼执行总纲要不要校准（要改先给我看清单）。

失败了怎么办：先分清是环境问题还是合并问题——六笔 commit 说明写明了每处
改动改了什么、为什么，可据此定位。

再往后（不是这次的活）：下一步是保底轮 1，规划已落盘在
docs/群间保底连接/轮1/轮1执行计划.md，不必现在看。
```
