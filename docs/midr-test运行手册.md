# midr-test 运行手册（队友 PM/CL 测试套件）

> 队友随 `feat/nd-pm-cl` 分支交付的两套功能测试。**直接跑仓库里刚编译出的 `bgpd/.libs/bgpd`**——
> 没有容器、没有 docker cp、没有 frrinit restart，**改完代码重编，下次运行自动就是新代码**
> （与 TsingHua 的 containerlab 流程完全不同，别混）。
>
> ⚠ **测的是哪份 bgpd**：脚本在 `/home/tukumi/SYN/frr-nss/midr-test/` 与本仓库 `frr/midr-test/`
> 各有一份（逐字节相同，只日志目录不同）。改的是 TsingHua `frr/` 就把下文路径全换成
> `/home/scripts/TsingHua/frr/...`，否则测的是 frr-nss 那份旧二进制。
>
> 坑都实际踩过；**2026-08-25 大改一次**（地址规划 + 启动编排 + 三处判据），全案见
> `docs/对接第二组/轮5/netns套件-摸底档.md`。

## 0. 环境前置（每次跑前按顺序过一遍）

| # | 检查项 | 命令 | 说明 |
|---|--------|------|------|
| 1 | 编译最新 | `cd /home/tukumi/SYN/frr-nss && make bgpd/bgpd -j$(nproc)` | 测试用 `bgpd/.libs/bgpd`，重编=部署 |
| 1b | ⚠ **指向自编库** | `export LD_LIBRARY_PATH=<repo>/frr/lib/.libs` | 不设时 `bgpd/.libs/bgpd` 会链到**宿主**的 `/usr/lib/frr/libfrr.so.0`（`ldd` 可验），测的就不是自己编的那套；合栈后 libfrr 有新符号，症状可能是 undefined symbol 全灭（2026-08-25 补） |
| 2 | ⚠ **停宿主 FRR** | `systemctl stop frr` 后 `systemctl is-active frr` 应为 inactive、`pgrep zebra` 为空 | **不停必全灭**，原因见 §4 坑 1；宿主 FRR 是 enabled，**宿主重启会自启**，故每轮跑前都查一遍；测完 `systemctl start frr` 恢复 |
| 3 | ⚠ **清上一轮残留** | 见下方"清理三件套" | 不清会：残留 bgpd 锁 pid 起不来 / 旧日志致假 PASS（坑 7）/ bgpd.db 种子污染（坑 9） |
| 4 | root | whoami | netns / tc / rattan 都要 |
| 5 | pm-test 依赖 | `rattan --version`（0.1.1）、`which iperf3` | 安装方法见 §3 |

**清理三件套**（cl-test 跑前，在 `midr-test/cl-test/` 下执行）：

```bash
pkill -9 -f "[l]ibs/bgpd"          # 杀残留 bgpd。⚠ 方括号写法防脚本自杀（坑 8）
rm -f /tmp/bgpd-cl-*.pid           # 清残留锁 pid，否则新实例起不来
rm -f logs/*.log                   # 清旧日志，否则上轮 JOIN 行让本轮 t=0 即假 PASS（坑 7）
# 清自己的 netns（若 teardown 没清干净）：只删 ns-*，
#   ⛔ 绝不用 `ip -all netns delete`——会连 clab-* 一起删、毁掉 containerlab 拓扑
for ns in $(ip netns list | awk '/^ns-/{print $1}'); do ip netns del "$ns"; done
```

## 1. 两套测试是什么（30 秒总览）

四套各自独立拓扑与 netns 前缀，互不干扰、可单独跑：

| 套件 | 验什么 | 拓扑 | 判 PASS | 耗时 |
|---|---|---|---|---|
| **cl-test**（主） | **CL 入群决策端到端**：问引导要目录 → 探代表 → 选群 → 探成员 → JOIN | `ns-*` / 10.10.x.x，10 节点星型（`setup.sh` 用 netns+veth+tc 搭） | `newnode JOIN group 1` **且** `4/4 anchor sessions Established` | ≈6 min |
| **growth-test** | **群能不能从零长大**：JOIN 阈值封顶 `min(5, 已知成员数)` | `ns-gr-*` / 10.20.x.x，5 节点：引导 b + 代表 r + 顺序加入的 j1/j2/j3 | j1/j2/j3 依次 `JOIN 群 1（1/1 → 2/2 → 3/3）`，群从 1 人长到 4 人 | ≈8 min |
| **isolation-test** | **会话全断能不能自救**：零会话去抖 → ISOLATED → RECONNECT → 重走 join | `ns-iso-*` / 10.30.x.x，4 节点：引导 a + 单节点群代表 d/e + 加入者 f | 四个 Phase 全过：join+anchor → 判孤岛 → 重联引导 → 兜底 CREATE | ≈8 min |
| **pm-test** | **PM 测量精度**：探出的 rtt/loss/bw 与链路设定值是否吻合 | `rattan` 搭 2 节点链路 | I-5 双侧对称、`st_rtt_us≈41000` | `-d 140` 起 |

cl-test 顺带覆盖 TCP 列表交换、learn_requester/ANNOUNCE、真实 PM 探测链；pm-test 顺带覆盖
I-1 键约定（node_id 建 ctx → transport 探测）与 EWMA。
前置四套通用（§0）；isolation 另**依赖 JOIN 阈值封顶**——d/e 都是单节点群，没有封顶 f 根本 JOIN 不了。

> **conf 与 zhc 原版不同，别照他仓库的版本覆盖**：我方拆了"引导 / 群代表"兼任（角色硬互斥）、
> 删了已废的 `midr rep group`、给 `midr bootstrap` 补了必选 `router-id`，并于 08-25 做了地址分家
> （见 §2.1）。适配全案见 `docs/群间保底连接/轮C/审查-change2增量-逐commit.md` §三。

## 2. cl-test 详解

### 2.1 拓扑与角色

```
                          ns-hub（L3 转发）
  3ms↓  3ms↓  3ms↓  3ms↓  3ms↓  50ms↓ 50ms↓  6ms↓  6ms↓   0ms↓
  g1a   g1b   g1c   g1d   g1e   g2a   g2b    g3a   g3b   newnode
 链路   .11.2 .12.2 .13.2 .14.2 .15.2 .21.2 .22.2 .31.2 .32.2 .99.2  （10.10.X.2/30）
 transport 10.0.11.1 / .12.1 / .13.1 / .14.1 / .15.1 / .21.1 / .22.1 / .31.1 / .32.1 / .99.1（lo，/32）
```

- 时延加在 hub→节点出口；CL 好链路阈值 20ms 卡在群 1/3（3/6ms）与群 2（50ms）之间。
- **g1a**：专职引导（`midr role bootstrap`，与群代表硬互斥）；群 1 代表是 g1b。
- **newnode**：无静态邻居，配置里 `midr bootstrap 10.0.11.1 remote-as 65011 router-id 10.0.11.1`
  开机即触发加入流程（`router-id` 自 2026-08-13 保底轮 2 批 5 起为必选参数）。
- 配置文件在 `configs/bgpd-*.conf`（10 份，就是普通 bgpd 配置，不是 clab 拓扑）。

⚠ **两条 2026-08-25 改的，别改回去**（全案见 `docs/对接第二组/轮5/netns套件-摸底档.md`）：

1. **两套地址**：静态 BGP 邻居走**链路地址**，MIDR overlay 走 **transport（lo 上的 /32，
   = router-id）**，hub 有 `10.0.X.1/32 via 10.10.X.2` 回程路由。原先两者同址，件② 之后 MIDR
   建 overlay 撞⑦归属守卫（`transport 地址上有一条运维会话，MIDR 不整形运维配置`）→ 引导学不到
   代表、目录恒空、人人 CREATE 自建群。
2. **`run_test.sh` 分四阶段起**（引导 → 代表 → 成员 → newnode），每级等**收敛判据**而非固定秒数
   （照骨干运行手册 §3.2 的依赖链）。原先 9 台齐起 + 死等 15s，而引导的远端视图回调要 30s 才注册
   （裸 bgpd 不触发 `bgp_config_end`，靠 `periodic_sync` 兜底），必然撞空目录。**别改回 sleep。**

### 2.2 预期时序（判读时对照）

| 阶段 | 事件 |
|------|------|
| Stage 1 | 起引导 g1a，等它日志出现「已向第二组注册 node/link 回调」（≈33s） |
| Stage 2 | 起三个群代表 g1b/g2a/g3a，等 g1a 的 `show midr reps` 列出 3 条（≈20s） |
| Stage 3 | 起 5 台成员，等 g1b 认齐 4 个群 1 成员（每台成员自己那趟 join 要 60+60s 热身） |
| Stage 4 | 起 newnode → 60s REP 热身 → `RECOMMEND 群 1 代表 10.0.12.1`（=g1b）→ 又 60s → **`JOIN 群 1（4/4 条好链路）`** + 4 条锚点会话 |

### 2.3 怎么跑

```bash
cd /home/tukumi/SYN/frr-nss/midr-test/cl-test
bash run_test.sh            # 内部自动先跑 setup.sh 搭拓扑
```

- ⚠ **别接管道**（`| tee` / `| tail`）：脚本结束后后台 bgpd 还持着 stdout，管道永不 EOF，看起来像卡死（坑 2）。要么直接前台跑看进度，要么后台跑轮询日志：`grep 'JOIN 群' logs/bgpd-newnode.log`。

### 2.4 判读

```bash
bash check_result.sh
```
两条判据都要过：`newnode JOIN group 1 ✓` 与 `4/4 anchor sessions Established ✓`。

- **INFO/FAIL: CREATE new group N**：不算过。**先看引导的目录是不是空的**
  （`grep '目录\|rep directory empty' logs/bgpd-g1a.log`，或拓扑还活着时敲
  `show midr reps`）——空目录是最常见的原因，与 JOIN 阈值无关；排除后再查 §4 坑 1（宿主 FRR）。
- **FAIL: ANCHOR attempted N but 0 sessions Established**：先用 `show midr neighbors` 核一眼
  真实状态再信它——这条判据 2026-08-25 之前有列错位 bug，锚点全 Established 也报 0（坑 14）。

### 2.5 收尾（顺序别反）

```bash
cp logs/*.log <存档目录>/   # ⚠ 先存档：teardown 最后一行会 rm logs/*.log（坑 3）
bash teardown.sh            # 杀 bgpd + 删 netns
```

> ⚠ teardown 后仍需确认无 bgpd 残留：`pgrep -f "[l]ibs/bgpd"` 应为空（实测 teardown 有时杀不净、bgpd 残留并锁 `/tmp/bgpd-cl-*.pid`，下轮全起不来，坑 6）。有残留手动 `pkill -9 -f "[l]ibs/bgpd"`。

### 2.6 可选加测：你方架构点测（07-18 全绿的流程）

拓扑活着时（teardown 前）用 vtysh 直连任一节点（unix socket 穿 netns，无需 `ip netns exec`）：

```bash
V="/home/tukumi/SYN/frr-nss/vtysh/.libs/vtysh --vty_socket /tmp/midr-cl-vty/newnode"
$V -c 'show midr nodes'; $V -c 'show midr neighbors'          # 视图健全性
$V -c 'conf t' -c 'router bgp 65099' -c 'midr group-id 2'     # 改组：拆群1×5、建群2×2
$V -c 'conf t' -c 'router bgp 65099' -c 'midr group-id 1'     # 往返幂等
$V -c 'conf t' -c 'router bgp 65099' -c 'midr shutdown'       # 优雅下线：对端 removing peer、本端会话清零
```
判读点：改组日志 `MIDR 换组重收敛：群 X -> Y（建连 N 个…拆除 M 个…）`；改组后 newnode 日志**不应再出现**对旧群成员（10.0.1x.1）的 `MIDR PM I-5`（=停探键 node_id 修复的直接证据）；shutdown 后 `show midr neighbors` 应空、各对端日志出现 `removing peer 10.0.99.1 (node gone)`。

## 3. pm-test 详解

### 3.1 拓扑与依赖

- rattan 按 `midr-pm-test.toml` 搭 2 节点链路：**每向 20ms 时延（RTT≈40ms）+ 10Mbps 带宽 + 可调丢包**，HTTP API 占 8086 端口。
- 依赖安装（一次性）：
  - `apt install iperf3`
  - rattan：GitHub release `rattan-v0.1.1` 下载 **musl 静态版**（`rattan-x86_64-unknown-linux-musl.tar.xz`，sha256 校验后解压，二进制放 `/usr/local/bin/`）。⚠ **gnu 版在 Ubuntu 20.04 跑不了**（要 glibc≥2.32，本机 2.31，报 `GLIBC_2.32 not found` 就是拿错版本了，坑 4）。

### 3.2 怎么跑（三轮定式）

```bash
cd /home/tukumi/SYN/frr-nss/midr-test/pm-test
bash run_test.sh -d 140                                                       # ①基线：无负载
bash run_test.sh -d 150 --iperf --iperf-start-time 90 --iperf-duration 30 \
                 --iperf-bandwidth 8M                                         # ②亚饱和：8M<10M
bash run_test.sh -d 150 --iperf --iperf-start-time 90 --iperf-duration 30 \
                 --iperf-bandwidth 12M                                        # ③超饱和：12M>10M
```
`-d` 限时自动收尾（SIGINT 交给 rattan 清理，末尾的 `ERROR … SIGINT` 是正常现象）。

⚠ **三条 2026-08-25 改的，别改回去**（同 cl-test，全案见 `轮5/netns套件-摸底档.md`）：

1. **两套地址**：静态会话走 rattan 链路地址（A `10.1.1.1` / B `10.2.1.1`），MIDR transport 用
   **loopback**（A `10.0.0.1` / B `10.0.0.2`，= router-id），由 `start-node-*.sh` 配在 `lo` 上并加
   对端 `/32` 路由。同址则 overlay 撞⑦守卫建不起来。
2. **overlay 手工建，且 `midr session` 不能写进 conf**：本拓扑只有两台、没有引导可问，走不了 join，
   故照骨干互连的做法用 `midr session`（台账记 MANUAL）；但写在 conf 里会赶在回调注册前建会话，
   对端身份到达时无人接收且不重放，**I-5 恒 0**。现由脚本等日志出现「已向第二组注册」后用 vtysh 敲。
3. **限时与 iperf 起始时刻都比原先大**：因为上一条要多等 30s 注册。原先的 `-d 90` /
   `--iperf-start-time 40` 会在探测还没开始时就收尾或加流。

⚠ A/B 的 vty socket 目录必须分开（`/tmp/midr-pm-vty-{a,b}`）且**启动前 mkdir**：netns 不隔离文件
路径，共用 `/tmp` 会让 vtysh 连到另一台的 bgpd（报 `BGP instance is already running`）。

### 3.3 判读

```bash
grep 'MIDR PM I-5' bgpd-a.log | tail        # B 侧 bgpd-b.log 同理
```
- ①基线：`st_rtt_us≈41000`（40ms 设定+转发开销，偏差 ~4% 正常）、`st_loss≈0.06`、`bw≈120`，双侧对称；
  > ⚠ **loss 不是 0** —— `midr-pm-test.toml` 双向各注入 5% 丢包（2026-08-19 合入 zhc 版本，此前我方一直跑的是零丢包旧版）。往返叠加后 I-5 实测 ≈6%，bw score 随之从零丢包时的 ~300 掉到 ~120（loss 在 bw_score 的分母里）。**若看到 `loss=0.000000`，说明用的是旧 toml**。
  > 另一个连带变化：**E-1 发送次数从 3 次升到 ~22 次**（90s 一轮，A/B 各计）——丢包率天然抖动，频繁碰到去抖的 loss 绝对差阈值（0.01）。零丢包时全靠 30s 兜底，故只有 3 次。做"行为等价"类对照时**别跨轮比绝对值**（丢包是随机的），要比同一轮内的自洽关系（如 upsert 次数 == E-1 次数）。
- ②亚饱和：**应无明显扰动**（不误报劣化才是对的）；
- ③超饱和：iperf 摘要应见丢包，I-5 的 loss/bw 应在基线之上**再现劣化**、撤流后回落（PM 感知劣化的正证据）。
- ⚠ `bgpd-a.log` **跨轮追加**（坑 5）：按时间戳分轮读，或每轮前手动删。
- 出图（可选，需 matplotlib）：`python3 plot_pm.py bgpd-a.log --output pm_results.png`

## 4. 坑速查表（全部实测踩过）

| # | 坑 | 症状 | 解法 |
|---|----|------|------|
| 1 | **宿主机 FRR 服务在跑** | cl-test 全部 BGP 会话建不起来（`nexthop_set failed … resetting connection`），g1a 只回 1 成员 → CREATE | `systemctl stop frr` 再跑。**完整机理（08-18 补，原先只有结论）**：① **netns 只隔离网络、不隔离文件系统**；② 而 bgpd↔zebra 靠 unix socket **`/var/run/frr/zserv.api`——那是个文件路径，不是网络端口**；③ 于是 9 个 netns 里的 bgpd 全去连**宿主那一个** socket，netns 拦不住（`-Z` 也拦不住：`BGP_OPT_NO_ZEBRA` 全树仅一处检查、连接初始化不看它，**名不副实**）；④ 宿主 FRR 在跑时那头就是宿主 zebra，bgpd 拿到**宿主的**接口表（里面没有 ns-* 的 veth）→ 邻居地址查不到接口 → `bgp_zebra.c:849` 判死。**⑤ 停掉之后为什么就好了**：同一行判据 `zclient_num_connects ? false : true` 走另一分支——**"从没连过 zebra，查不到接口是正常的" → 放行**（源码注释原意）。**注意不是"bgpd 改用自己的接口表"**，它压根没有接口表：TCP 连接由内核完成、本端 IP 由 `getsockname()` 给，只有"哪块网卡"非 zebra 不可，而那个为 NULL 恰恰就是免检条件。队友机器无常驻 FRR 所以他们不撞这条（**但 `% Invalid value` 噪声他们照样有**，见下方坑 12） |
| 2 | run_test.sh 接管道 | 命令看似永不结束 | 后台 bgpd 持 stdout；别接管道，改轮询日志 |
| 3 | teardown 删日志 | 复盘时日志没了 | `teardown.sh` 末行 `rm logs/*.log`——先存档再 teardown |
| 4 | rattan gnu 版 glibc 不兼容 | `GLIBC_2.32 not found` | 用 musl 静态版 |
| 5 | pm-test 日志跨轮追加 | 数据串轮 | 按时间戳分轮或轮前删 |
| 6 | teardown 杀不净 bgpd | 残留进程锁 `/tmp/bgpd-cl-*.pid`，下轮全起不来 | teardown 后 `pgrep -f "[l]ibs/bgpd"` 应空，有残留手动 pkill（见 §2.5） |
| 7 | **cl-test 旧日志致假 PASS** | 新一轮 t=0 就报 `✓ JOIN detected` | `run_test.sh` 只 `mkdir -p logs` 不清旧日志（脚本内确认），check 靠 grep JOIN 行——上轮的 JOIN 行会被当本轮命中。跑前 `rm -f logs/*.log`（清理三件套） |
| 8 | pkill 自杀 | 清理命令把自己/父脚本一起杀 | 用方括号写法 `pkill -9 -f "[l]ibs/bgpd"`（`[l]` 使模式不匹配 pkill 命令行本身）；不带方括号的 `libs/bgpd` 会自匹配 |
| 9 | **bgpd.db 全局共享** | 种子表跨实例/跨轮污染，自举误触发 | 9 实例 + 宿主 FRR 共用 `/var/lib/frr/bgpd.db` 的 `midr_bootstrap_seed`；测完清：`sqlite3 /var/lib/frr/bgpd.db 'DELETE FROM midr_bootstrap_seed;'` |
| 10 | **`test_session_exclude.sh` 调裸 `vtysh`** | 命令全报错，测试必失败 | 裸 `vtysh` 命中系统 `/usr/bin/vtysh`——那是 apt 装的官方 FRR（10.5.0），**不含 MIDR 任何命令**。跑前把仓库 vtysh 前置进 PATH：`PATH=<repo>/frr/vtysh/.libs:$PATH`（同"换二进制要连 vtysh 一起换"的机制：vtysh 自带编译期命令表，解析不过就不转发给 bgpd） |
| 11 | **三个测试顺序不能反** | `test_leave_rejoin.sh` 必失败 | `test_session_exclude.sh` 的 Step 2 会把 `config_group_id` 设成 1，而"配置群号非 0 就忽略 LEAVE"是既有语义，反着跑 leave_rejoin 永远等不到退群。顺序固定：`run_test.sh` → `test_leave_rejoin.sh` → `test_session_exclude.sh` |
| 12 | **启动时刷十几条 `% Invalid value`** —— **良性噪声，不必理会**（08-18 查清，定为不修） | 看着像 link-state 那段配置整段灌失败，实际**测试照过** | 是假报错：`activate` 该干的全干成了，只是末尾要向 zebra 注册 LS 数据库（`bgpd.c:2762`），无 zebra 必然失败且 `-1 == BGP_ERR_INVALID_VALUE`；那步用途是"从 IGP 收拓扑"，MIDR 用不上。条数 = 该节点 `activate` 条数。⚠ **别当配置问题查**（08-17 白查过一轮），也别把**真实**的 activate 失败混进来（症状一样）。全案 `docs/排查/cl-test启动刷Invalid-value.md` |

| 13 | **`ip netns exec <ns> pkill -f bgpd` 会杀光所有容器里的 bgpd**（08-15 主 teardown 实撞，08-18 在 zhc 新写的两套子测试 teardown 里**复发**） | 跑完一次 netns 测试，宿主上所有 clab 容器的 bgpd 集体消失，且**毫无提示** | `ip netns exec` **只切网络命名空间、不切 PID 命名空间**，pkill 看到的是宿主整张进程表。正解 = `for pid in $(ip netns pids "$ns"); do kill -9 "$pid"; done`。三处 teardown（主 cl-test、growth-test、isolation-test）现已全部改成这个写法——**新写 teardown 时照抄，别再写 pkill** |
| 14 | **判据说谎的三处**（08-25 已全修，留档防复发） | ① isolation Phase 2/3/4 裸 grep 全文件 → kill 前的旧行被当成实验结果，**假 PASS**；② cl-test 锚点判据按 `$5` 取列，而列序是 `Neighbor ASN State LS Group-ID Origin …`、Origin 是**第 6 列** → 锚点全 Established 也报 0；③ growth 失败时打 `threshold cap not working`，实际是目录空、与阈值无关 | ①按 `logs/.kill_marker` 卡行号；②认字段不数列号；③按 `无可用群代表` 分流提示。**共同教训**：判据要查"事实结果"且**限定在被验证的时间窗内** |
| 15 | **等固定秒数而非收敛判据** | 启动顺序明明对了却照样失败，且失败得像"代码有 bug" | 引导的远端视图回调要 30s 才注册（裸 bgpd 不触发 `bgp_config_end`），任何小于它的 `sleep` 都必然撞空目录。一律 `until` 轮询看得见的状态；`wait_*` 的 timeout 还要盖住被等对象自己的耗时（成员 join 要 60+60s，给 120s 必差十几秒） |
| 16 | **pm-test 两节点共用 `--vty_socket /tmp`** | B 侧 vtysh 连到 **A 的** bgpd，报 `BGP instance is already running; AS is 65001`，命令静默落到错误实例 | 同坑 1 的机制：netns 不隔离文件路径。各自独立目录，且**启动前 `mkdir -p`**（目录不存在时 bgpd 起得来但 vtysh 报 `failed to connect to any daemons`，看着像 bgpd 没起） |

## 5. 与 clab 台子的关系

12 节点 midr-join 拓扑**已作废**（08-21 拍板），clab 侧的回归基线是 **15 节点 midr-backbone**，
跑法见 `docs/midr-backbone运行手册.md`。netns 这套的定位是**快速回归**：几个命名空间、秒级起，
但它是星形两跳，跨"真多跳 / 真分离"的结论不能只靠它。

## 6. 本机实测基线

**当前基线（2026-08-25，代码 `d8b0cd8` + netns 改造）** —— 四套全绿：

| 套件 | 结果 |
|---|---|
| 主 cl-test | `newnode JOIN group 1 ✓` + `4/4 anchor sessions Established ✓` |
| growth-test | j1/j2/j3 依次 `1/1 → 2/2 → 3/3`，`Final verdict: PASS` |
| isolation-test | 8 条判据全 PASS，且都有真样本（Phase 2 的孤岛链改前一行都执行不到） |
| pm-test | 基线一轮双侧各 104 条 I-5、对称，`st_rtt_us≈40784`（设定 40ms） |

⚠ **别拿件② 之前的记录当基线**。旧基线（07-18，commit `1cdfcde765`）是"静态会话载 (4,8) 传身份"
的旧形态，与现在的地址规划、启动编排都不同，数字不可比。旧记录里仍有效的只有一条：
join 占位条目与 rid 条目同 transport 时两个探测 ctx 并存、其一 `st_loss=1.0` 假失败
（队友侧既有小毛病，不阻塞）。
