# 15 节点骨干台子（midr-backbone）运行手册

> **当前唯一的回归基线**（2026-08-21 用户拍板；12 节点 `midr-join` 已作废，`containerlab/部署手册.md`
> 是给那套写的、只剩历史价值）。cl-test netns 仍可用作快速回归，但它是星形两跳 + 静态会话载 LS 的
> 旧形态，跨"多跳/真分离"的结论不能只靠它。
>
> 这份手册的重点是**怎么把实验跑对**——尤其是启动顺序和对照实验的做法，这两件在本轮踩了整整一天。

## 1. 台子长什么样

15 个容器，`clab-midr-backbone-<名字>`：

| 组 | 节点 | 角色 | 关键配置 |
|---|---|---|---|
| 过境 | t1 t2 t3 | **不跑 MIDR**，只提供 underlay 转发 | `frr.conf` 里零 `midr` 关键字 |
| 引导 | b1–b5 | 专职引导，群号恒 0 | `midr role bootstrap`，**不配** `midr group-id` |
| 代表 | r1 r2 | 群 1 / 群 2 的代表，带挂靠 | `midr role group-rep` + `midr group-id` |
| 成员 | m1a m1b m2a | 普通成员 | `midr group-id` + 5 条 `midr bootstrap` |
| 新节点 | z1 z2 | **无配置群号**，靠引导 join | 只有 `midr bootstrap` |

地址规范：transport(loopback) `10.99.0.<X>`、router-id `10.0.0.<X>`、ASN `65<X>`
（X：b1–b5=101..105、r1/r2=111/121、m1a/m1b=112/113、m2a=122、z1/z2=191/192、t1–t3=201..203）。

**为什么这套台子能当基线**（12 lab 做不到的三件）：
- **真多跳**：成员之间没有直连，全靠 t1–t3 过境转发；
- **真分离**：静态邻居走链路地址（`10.10.x.x`）且**不 activate LS**，MIDR 的 overlay 走 transport（`10.99.0.x`）载 LS，两层各行其道；
- **骨干边天然 MANUAL**：b1–b5 两两手工互指，是运维手配边的真实样本。

## 2. 编译

```bash
cd /home/scripts/TsingHua/frr
make -j$(nproc) bgpd/bgpd          # 只改了内部实现时
```

真二进制在 `bgpd/.libs/bgpd`（`bgpd/bgpd` 只是 libtool 包装脚本，拷错了不生效）。

**动了 CLI（`DEFUN`/`DEFPY`/`ALIAS`/`install_element`）就得全量 `make -j$(nproc)`**，否则 vtysh 的命令表
不会重新生成。判断：`git diff -- bgpd/ | grep -E "DEFUN|DEFPY|ALIAS|install_element"`。

⚠ 部署时**永远拷 bgpd + vtysh 两个**，别按"这次改没改 CLI"去判断——理由见 §3.1。

## 3. 部署 + 冷启动（对照实验必须用这个）

```bash
cd /home/scripts/TsingHua/frr

# ① 全停（逆序：先停业务节点，再停 underlay）
for n in z2 z1 m2a m1b m1a r2 r1 b5 b4 b3 b2 b1 t3 t2 t1; do
  docker exec -u root clab-midr-backbone-$n /usr/lib/frr/frrinit.sh stop
done
sleep 8

# ② 确认零存活（不查这步，残留进程会污染整轮实验）
for n in t1 t2 t3 b1 b2 b3 b4 b5 r1 r2 m1a m1b m2a z1 z2; do
  docker exec clab-midr-backbone-$n pgrep -x bgpd >/dev/null 2>&1 && echo "⚠ $n 还活着"
done

# ③ 换二进制 + 清日志（日志是 append 的，不清会造成假阳性）
#    ⚠ bgpd 和 vtysh 两个都拷，别省那一行——见 §3.1
#    ⚠⚠ 合栈（对接轮 4）之后这两个不够了，必须换 FRR 全套 + 三个库，且②要查五个
#        daemon——**照本段旧口径跑会得到"只有 bgpd 全网缺席"的迷惑现象**，见 §3.4
for n in t1 t2 t3 b1 b2 b3 b4 b5 r1 r2 m1a m1b m2a z1 z2; do
  docker cp bgpd/.libs/bgpd   clab-midr-backbone-$n:/usr/lib/frr/bgpd
  docker cp vtysh/.libs/vtysh clab-midr-backbone-$n:/usr/bin/vtysh
  docker exec clab-midr-backbone-$n sh -c "> /etc/frr/logs/frr.log"
done

# ④ 分两阶段冷启动 —— 阶段一：13 台底座（t/b/r/m），z1/z2 先不起
for n in t1 t2 t3 b1 b2 b3 b4 b5 r1 r2 m1a m1b m2a; do
  docker exec -u root clab-midr-backbone-$n /usr/lib/frr/frrinit.sh start
  sleep 2
done

# ⑤ 等底座收敛（判据 = 群 2 代表 r2 已认识成员 m2a），再起两个新节点
until docker exec clab-midr-backbone-r2 vtysh -c "show midr nodes" \
        2>/dev/null | grep -q "10.0.0.122.*  2  "; do sleep 10; done
for n in z1 z2; do
  docker exec -u root clab-midr-backbone-$n /usr/lib/frr/frrinit.sh start
  sleep 2
done
```

收敛要等 **2.5 分钟左右**（一次 join = RECOMMEND 60s 热身 + MEMBER 60s 热身）；两阶段合计约 4～5 分钟。

### 3.0 ⚠ 为什么要分两阶段（2026-08-23 加，判据 4-c 的稳定性根因）

**z1/z2 必须等 13 台底座收敛后再起**，否则锚点判据时好时坏。机理：

z1 的锚点评估要先问群 2 的代表 r2 要成员名单。15 台一起冷启动时，m2a（群 2 成员）自己也在 join、还要熬 60s 热身，**z1 问的那一刻 r2 还不知道 m2a**——实测 `sent MEMBER_LIST_RESP (1 members)`，名单里只有 r2 自己，于是 z1 只探到 1 个锚点候选、只建 1 条锚点边，而判据 4-c 要 2 条。

分两阶段后实测 `sent MEMBER_LIST_RESP (2 members)`、`共选出 2 个锚点候选`，判据的期望值就稳了。这也更贴近真实场景：新节点加入的是一个**已收敛**的网络，而不是跟所有人一起抢跑。

⚠ 顺带一提，分阶段后会暴露另一个**既有缺口**（记档第 48 条）：5 条会话同秒建立时双向撞车全掉一次，同群边有兜底能重建、**锚点边没有兜底，掉了就永久没了**。所以"锚点边 2 条"这个判据即使名单对了也可能落空——看到 0 条锚点边时先查是不是撞在这上面，别误当成名单问题。

### 3.1 为什么 vtysh 也要一起拷（哪怕这次没改 CLI）

**拷是一行 `docker cp` 的事，漏拷的代价是"配置静默灌不上、且报错极具迷惑性"**——所以别做"这次改没改 DEFUN"的判断，无脑拷两个。

机理：容器启动时 vtysh 负责把 `frr.conf` 灌进各 daemon，它**只认自己编译期生成的命令表**。旧 vtysh 遇到不认识的新 MIDR 命令会当语法错误丢弃，结果是 bgpd 跑得好好的、BGP 会话也正常，**只有 MIDR 那部分静默没配上**（2026-07-21 实踩：`midr rep`/`midr role` 全灌失败、目录空、GROUP_REP 位全无，查了很久）。

判断只影响 **make 的范围**，不影响拷不拷：

| 改动 | make | 拷 |
|---|---|---|
| 动了 `DEFUN`/`DEFPY`/`ALIAS`/`install_element` | **必须全量** `make -j$(nproc)`（才会重新生成 vtysh 命令表） | 两个 |
| 只改内部实现 | `make -j$(nproc) bgpd/bgpd` 即可 | 两个（vtysh 没重编，拷的是同一个文件，无害） |

判断命令：`git diff -- bgpd/ | grep -E "DEFUN|DEFPY|ALIAS|install_element"`，有命中就走全量 make。

### 3.2 启动顺序为什么是 `t → b → r → m → z`

按依赖链：**underlay 先通 → 引导能被找到 → 代表先在位 → 成员才问得到群友 → 新节点最后加入**。阶段一内部照此顺序，`z` 单独成阶段二（理由见 §3.0）。

⚠ **千万别用 `sort` 排容器名**。字母序是 `b* → m1a,m1b,m2a → r1,r2 → t* → z*`，把 **m**ember 排在
**r**ep 前面 = 成员先于代表启动。后果是成员问引导要代表目录时群里还没有代表，走
`目录中无群 N 的代表，跳过探成员直接按配置群号落定` → **CREATE + 自任代表**，整个视图畸形（群 1 会
冒出三个 GroupRep）。

⚠ 这个现象**与代码无关**——旧码在同样顺序下同样中招（2026-08-21 对照实测确认）。别把它当成 bug 去查。

### 3.3 为什么必须"全停冷启动"而不是滚动 restart

滚动 restart（挨个 `frrinit.sh restart`）会被**上一轮的残留状态污染**：先重启的节点会从**还没重启的
老状态节点**那里学到过期身份。

实测的翻车现场：b1–b5 重启时 z2 还没重启、仍带着上一轮"群 1 + GroupRep"的身份，引导就把这个过期身份
学进目录，再喂给后面重启的 m1a/m1b —— 它们于是去向一个根本不是代表的节点要成员表，卡在
`MEMBER_LIST_REQ 尝试 5 次无响应`，整轮实验作废。

**换代码做 A/B 对照时尤其致命**：两轮的启动条件不一样，结论就不可比。本轮曾据此误判"双代表是新码引入的"，
换成同顺序冷启动后才发现旧码同样中招。

### 3.4 ⚠ 合栈之后（对接轮 4 起）：换全套，不是换两个二进制

**§3 那段四步流程从对接轮 4 起不够用了**，照旧跑的现象是"zebra/staticd 都在、唯独 bgpd 15/15 全缺席"。两条口径变更：

**① 拷贝范围：bgpd + vtysh → FRR 全套 + 三个库。**
第二组的代码改了 `lib/libfrr.c`（新增 `frr_daemon_state_load_status` 等），新 bgpd 引用这些新符号，而**容器镜像自带的 libfrr 是旧的** → `undefined symbol: frr_daemon_state_load_status`，bgpd 直接起不来。
但只换 libfrr 也不行：宿主编译时没启用 Lua scripting，而**镜像自带的 zebra 需要 22 个 `frrscript_*` / `lua_*` 符号**（实测符号差集），换了 libfrr 就轮到 zebra 起不来（`undefined symbol: frrscript_names_config_write`）。
根子是台子长期处于**混合态**——镜像的 zebra/libfrr + 宿主编的 bgpd，以前能跑只是因为宿主 bgpd 恰好没用到镜像 libfrr 之外的符号，第二组动 lib 层打破了这个平衡。**解法 = 整套换成宿主编译产物**，不再混用：

```bash
cd /home/scripts/TsingHua/frr
for n in t1 t2 t3 b1 b2 b3 b4 b5 r1 r2 m1a m1b m2a z1 z2; do
  # 宿主 libfrr 依赖、但镜像没有/版本不同的两个库（镜像是 libyang3，宿主编的要 libyang2）
  docker cp /usr/lib/x86_64-linux-gnu/libunwind.so.8.0.1 clab-midr-backbone-$n:/lib/x86_64-linux-gnu/
  docker cp /usr/lib/x86_64-linux-gnu/libyang.so.2.41.0  clab-midr-backbone-$n:/lib/x86_64-linux-gnu/
  docker cp lib/.libs/libfrr.so.0.0.0 clab-midr-backbone-$n:/lib/libfrr.so.0.0.0
  docker exec -u root clab-midr-backbone-$n sh -c \
    'ln -sf libunwind.so.8.0.1 /lib/x86_64-linux-gnu/libunwind.so.8; \
     ln -sf libyang.so.2.41.0  /lib/x86_64-linux-gnu/libyang.so.2; ldconfig'
  # daemon 全套（zebra 必须跟着换，理由见上）
  for d in zebra bgpd staticd mgmtd watchfrr; do
    docker cp $d/.libs/$d clab-midr-backbone-$n:/usr/lib/frr/$d
  done
  docker cp vtysh/.libs/vtysh clab-midr-backbone-$n:/usr/bin/vtysh
done
```

**② 零存活检查必须查五个 daemon，不能只查 bgpd。**
`frrinit.sh stop` 之后 **watchfrr 可能残留**，它持着 `/var/run/frr/watchfrr.pid` 的锁 → 新 watchfrr 启动即
`Could not lock pid_file ... exiting` → 而那个老 watchfrr 恰好在"二进制正被替换"的窗口里试过拉 bgpd、失败后进入退避，
就不再重试了。**现象极具迷惑性**：zebra/staticd/mgmtd 全都在（老 watchfrr 拉起来的），单单 bgpd 一个不在，
看起来像"新 bgpd 代码有问题"，实际上手动 `bgpd -d` 跑得好好的。所以停机那步要强杀 + 清 pid，检查要覆盖五个：

```bash
# 全停（逆序）后追加强杀
docker exec -u root clab-midr-backbone-$n sh -c \
  'pkill -9 -x watchfrr; pkill -9 -x bgpd; pkill -9 -x zebra; pkill -9 -x staticd; pkill -9 -x mgmtd;
   rm -f /var/run/frr/*.pid /var/run/frr/*.vty'

# 零存活检查覆盖五个 daemon
for d in watchfrr bgpd zebra staticd mgmtd; do
  docker exec clab-midr-backbone-$n pgrep -x $d >/dev/null 2>&1 && echo "⚠ $n/$d 还活着"
done
```

〔两条都是 2026-08-22 对接轮 4 步 0 实撞并定位的；完整可复用脚本见 `docs/对接第二组/轮4/` 的执行记录。〕

## 4. 开 debug 频道（restart 会清掉，每轮都要重开）

debug 配置不进 `frr.conf`，进程一重启就没了。判据里凡是 grep `MIDR_LOG` / `MIDR_FLOW_LOG` 级别日志的，
跑之前必须先开：

```bash
docker exec clab-midr-backbone-m1a vtysh -c "configure terminal" \
  -c "log file /etc/frr/logs/frr.log debugging" \
  -c "debug bgp midr" -c "debug bgp midr discovery"
```

`zlog_info` / `warn` / `err` 是裸调，不受频道影响、始终输出——判据尽量往这一档靠，省得漏开频道就白跑。

## 5. 观察命令速查

```bash
v() { docker exec clab-midr-backbone-$1 vtysh -c "$2"; }

v r1 "show midr self"           # 本机群号/能力位/transport（引导查状态只能用它）
v r1 "show midr nodes"          # 节点表（学到了谁）
v r1 "show midr neighbors"      # 会话台账，看 Origin 列判断边的来历
v r1 "show midr join"           # join 进度、bootstrap 候选、正在评估哪些备选群
v r1 "show bgp summary"         # 静态(10.10.x.x) 与 overlay(10.99.0.x) 两层并存
v b1 "show midr reps"           # 引导侧：代表目录（推导出来的）
```

⚠ `show midr neighbors` **混列 Established 与 Active**，判据别数行数、要按 State 判。

## 6. 对照实验方法学（血泪，七条）

1. **换二进制做对照必须固定启动顺序 + 全停冷启动**（见 §3.2、§3.3）。两轮条件不同 = 结论不可比。
2. **验证某条清理路径时，得先把其它路径全堵死**。例：`is_adjacent` 有三条清理路径（withdraw 的
   detach、对端改组的 detach、死心清位），本轮验"死心清位"连续三次构造失败，全是被另外两条抢先清了。
3. **造"建连失败"要两个方向都挡，而且要挡 179 不能只挡 5859**。只挡 5859：BGP 会话（179）照样建成，
   pending 被"反向会话 Established"信号摘队，走不到死心。只挡入站：对端会主动连过来（双向补边），
   照样建成。正确做法：
   ```bash
   docker exec -u root clab-midr-backbone-m1a iptables -A INPUT -s 10.99.0.113 -p tcp --dport 179  -j DROP
   docker exec -u root clab-midr-backbone-m1a iptables -A INPUT -s 10.99.0.113 -p udp --dport 5859 -j DROP
   # 反方向同样来一遍，实验完 iptables -F INPUT
   ```
4. **日志是 append 的，实验前必清**，否则历史记录会匹配上判据、造成假阳性。取基线行号也行
   （`wc -l < frr.log` 存下来，之后 `tail -n +$BASE`）。
5. **判据要认机制不认结果**：条目在不在、位置上没置上这类结果，旧码也能凑出来，必须连"是谁干的"日志
   一起认。**拿不到正样本就不算过**——脚本要显式区分"验证通过"与"这轮没造出场景"，后者报 exit 3。
6. **模拟节点下线一律停进程，别用 `midr keepalive-suppress`**（08-22）。suppress 造的是"伪下线"——
   宣告死了（不发 NLRI）人却还活着（会话不断），这个自相矛盾的状态会引出一串只在它下面才有的现象
   （expire 判死后拆挂靠边不重挑、条目删了又被中转副本重建的两轮震荡），很容易被误诊成 bug。
   **真下线就 `frrinit.sh stop`**，那条路走的是"会话断 → BGP 撤销 → 逐跳 withdraw"，才是现网形态。
   suppress 只该用在它本来的用途上：验证"没有 MIDR 自己的保活时，视图靠什么清理"（批 6 实验开关）。
7. **开 debug 前先确认命令名，一条写错会静默吞掉后面所有命令**（08-22 踩）。`vtysh -c "configure
   terminal" -c A -c B -c C` 里若 B 是未知命令，vtysh 报错中断，**C 不会执行且没有明显提示**——本轮
   `debug bgp linkstate`（正确写法是 **`debug bgp link-state`**，带连字符）就这样把后面的
   `debug bgp midr` 吞了，导致第一轮实验白跑、还差点把"日志零命中"误读成"现象不存在"。
   开完必查一眼：`vtysh -c "show running-config" | grep ^debug`。

### 6.1 两个常见的假象，先排除再排查

- **withdraw 与 update 多路径赛跑**：某节点快速重启时，它的 withdraw（由各邻居分别发出）与它自己重新
  通告的 update 会在网里交替到达，导致对端节点表条目**同一秒内反复删建**（实测四轮）。这是 BGP 的固有
  现象，不是 MIDR 的 bug。收敛条件 = withdraw 全部传播完（秒级）。
- **`show running-config` 里的 `activate` 不都是配置来的**：MIDR overlay 会话是代码动态 activate 的
  （`setup_overlay_peer` 必然要激活 LS），也会出现在 running-config 里。查"静态邻居残留"要看**磁盘
  `frr.conf`**，或者只匹配链路地址：`grep "neighbor 10\.10\."`。

## 7. 判据脚本

- `frr/midr-test/backbone-discovery/run_backbone_discovery.sh` —— 发现链专题 10 条判据（补边、死心清理、
  退网零实害、引导不被波及、真分离…）
- `frr/midr-test/backbone-shutdown/*.sh` —— 退网专题判据

两套都遵循同一形态：开 debug 频道 → 取日志基线行号 → 造场景 → `tail -n +$BASE` 抓证据 →
`pass/fail/nosam` 三态计数 → 有 `nosam` 报 exit 3。写新判据照抄这个骨架。

## 8. 相关文档

- 配置约定（必配 bootstrap、会话分层）→ `containerlab/部署手册.md` §7
- 发现链改造的全部结论与实验证据 → `docs/decisions/midr-discovery-chain-removal.md`（§5 是本手册 §6 的出处）
- cl-test / pm-test 的跑法 → `docs/midr-test运行手册.md`（⚠ 跑前必须 `systemctl stop frr`）
