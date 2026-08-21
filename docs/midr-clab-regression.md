# ⛔ 已作废（2026-08-21）——MIDR clab 回归手册（12 节点，真 CL 判据）

> **本手册已作废，勿按它跑回归。** 12 节点 `midr-join.clab.yaml` 拓扑随之退役：它是
> "静态会话直接载 BGP-LS"的旧形态（静态邻居用 transport 地址且 activate link-state），
> 与现行基线的 **overlay / underlay 真分离**相反，据它验出的结论对现在的代码不成立。
>
> **现行回归基线 = 15 节点骨干台子** `containerlab/midr-backbone.clab.yaml`
> （真多跳过境 t1–t3 + 真分离：静态邻居配链路地址、不 activate LS，LS 只走 overlay
> 多跳会话）。判据脚本在 `frr/midr-test/backbone-*/`，部署一条龙见 `containerlab/部署手册.md`。
>
> 保留本文件只为回看当年的**判据设计思路**（真 CL 两段 60s 热身、JOIN/CREATE 分界线
> 双向钉死的构造法），那套方法仍可借鉴；其中的拓扑、地址、命令、期望输出一概过时。

---

> 〔以下为 2026-07-21 原文，未再维护〕本手册按真 CL 的节奏（两段各 60s 热身）与
> 阈值（长期 RTT<20ms、loss<5%、好链路 ≥5 条）设计，两轮判据把 JOIN / CREATE 分界线双向钉死。

## 1. 拓扑与设计依据（12 节点）

```
                 newnode(AS65099, 10.99.0.99)
                    |
g2a --(25ms)-- [ g1a ] --(45ms)-- g3a          g1a=枢纽+引导节点+群1代表
 |              |                   |           群1: g1a—g1b—g1c—g1d—g1e (5 台,链式)
g2b            g1b                 g3b          群2: g2a—g2b—g2c (3 台)
 |              |                   |           群3: g3a—g3b—g3c (3 台)
g2c            g1c—g1d—g1e         g3c
```

三个刻意的设计点（缺一判据立不住）：

1. **群 1 扩到 5 台（g1d/g1e 为此新增）**：真 CL 入群要目标群 ≥5 条好链路，3 台的群
   数学上永远进不去（这正是老 10 节点拓扑下 newnode 必然 CREATE 群 4 的原因）。
   5 台=JOIN 可达成；轮 B 再把两台停掉回到 3 台=CREATE，分界线双向验证。
2. **netem 时延（yaml exec 挂载）**：g2a:eth1 +25ms、g3a:eth1 +45ms。不加则三个代表
   全是亚毫秒 veth，RECOMMEND 按实测 RTT 选谁全看噪声、run 间随机翻转，判据没法写死。
3. **rep 目录纯推导，无手配条目**（2026-08-11 起）：g1a 按全网 GROUP_REP 能力位从节点表
   推导出三个群代表，目录里的每条都自带 router-id（推导条目以真名为键，rid 现成）。
   〔历史：原先 g1a conf 里有三行 `midr rep group` 手配条目，故意按"群3→群2→群1"排序，
   拿"选中的不是排最前的"当"CL 没退化回取首条"的判据；该命令已随保底轮 2 批 1.5 删除
   （它是影子条目的源头，见 `decisions/midr-rep-list-rid.md` §7）。推导序不可控，**这条
   判据随之作废**——RECOMMEND 的确定性改由上面第 2 条 netem 延迟差**独立保证**，"取首条"
   退化风险由 cl-test 单测层覆盖。⚠ 不要为了留住这条判据去给目录条目补 rid，那是被否掉的
   治标路。定案出处 = `docs/群间保底连接/轮2/轮2执行计划.md` 答疑 92。〕

地址速查：transport=loopback `10.99.0.<X>`、router-id `10.0.0.<X>`、ASN `650<X>`
（X：g1a-e=11..15、g2a-c=21..23、g3a-c=31..33、newnode=99）。

## 2. 部署一条龙

```bash
cd /home/scripts/TsingHua
sudo clab deploy -t containerlab/midr-join.clab.yaml     # 已部署过想重来: 先 destroy

# 换上自己编译的 bgpd + vtysh（镜像自带的都是旧版！两个都要,原因见 §5 坑 3）
cd frr && make -j$(nproc) bgpd/bgpd
for n in g1a g1b g1c g1d g1e g2a g2b g2c g3a g3b g3c newnode; do
  sudo docker cp bgpd/.libs/bgpd  "clab-midr-join-$n:/usr/lib/frr/bgpd"
  sudo docker cp vtysh/.libs/vtysh "clab-midr-join-$n:/usr/bin/vtysh"
  sudo docker exec -u root "clab-midr-join-$n" /usr/lib/frr/frrinit.sh restart
done
sudo docker exec clab-midr-join-newnode md5sum /usr/lib/frr/bgpd   # 应与本地 .libs/bgpd 一致
```

**⚠ md5 一致 ≠ 换成功，必须再核一次进程**（2026-08-18 实撞）：漏掉上面那个 `-u root` 时，
`frrinit.sh restart` 会静默失败（`Only users having EUID=0 can start/stop daemons`，exit 1），
于是**文件是新的、跑的还是旧进程**，md5 自检照样通过——差点拿旧二进制跑完一整轮回归。

```bash
# 核对进程真换了：etimes = 已运行秒数，刚重启应是两位数；超过 300s 的就是没换成功
for c in $(sudo docker ps --format '{{.Names}}' | grep -E '^clab-midr-(join|backbone)-'); do
  e=$(sudo docker exec "$c" ps -o etimes= -C bgpd 2>/dev/null | head -1 | tr -d ' ')
  [ "${e:-99999}" -gt 300 ] && echo "⚠ ${c#clab-} 未重启成功（bgpd 已运行 ${e}s）"
done
echo "核对完毕（无 ⚠ 输出 = 全部在跑新二进制）"
```

部署后自检（顺序做）：

```bash
# ① netem 挂上了（yaml exec 自动做；若镜像缺 tc 需宿主侧对 clab veth 补挂）
sudo docker exec clab-midr-join-g2a tc qdisc show dev eth1   # netem delay 25ms
sudo docker exec clab-midr-join-g3a tc qdisc show dev eth1   # netem delay 45ms
# ② netem 真验证 —— 必须 ping transport(10.99.x)！ping 链路地址会走管理网旁路假通(见 §5 坑)
sudo docker exec clab-midr-join-newnode ping -c3 10.99.0.21   # ≈25ms
sudo docker exec clab-midr-join-newnode ping -c3 10.99.0.31   # ≈45ms
# ③ 骨干收敛（约 30-60s）：11 台互见
sudo docker exec clab-midr-join-g1a vtysh -c "show midr nodes"   # 11 行（含 self）
# ④ 代表推导：show midr reps 应列出 3 个带 GroupRep 位的代表（g1a/g2a/g3a），每条带 Router-ID
#    （08-11 起纯推导，无手配条目、无下半段 Local rep directory；次序不可控也不再是判据）
sudo docker exec clab-midr-join-g1a vtysh -c "show midr reps"
```

## 3. 轮 A（判据 2026-08-15 起已改口径）

> **⚠ 批 5b 的角色硬互斥落地后，`g1a` 收敛成纯引导**（`role group-rep` 与 `group-id 1` 被忽略并清除），
> **群 1 从此没有代表**，`newnode` 无法 JOIN 群 1。记档第 22 条已拍板**遗弃本台子的 join 类实验**，
> 本轮判据据此改三项（实测见 `群间保底连接/轮2/批次记录/批6-回归结果.md`）：
> ① **ANCHOR 段（核心）**：判据加固为**查会话 `State==Established`**，不看日志里的"尝试建连 N"；
> ② 同群互联 + 四条不变量照旧；
> ③ **JOIN/CREATE 不写死**——群 1 无代表时 newnode 会改选次优群，并因该群 rtt 超 20ms 阈值而 CREATE
>    新群，**属预期不是失败**。下表里"JOIN 群 1（5 条好链路）"那一行按此作废。

触发前先开 debug（不开则 FLOW 过程日志全无、只能靠 show 终态判定；运行时命令，restart 会丢）：

```bash
sudo docker exec clab-midr-join-newnode vtysh -c "debug bgp midr"
```

触发：`sudo docker exec clab-midr-join-newnode vtysh -c "conf t" -c "router bgp 65099" -c "midr bootstrap 10.0.9.1 remote-as 65011 router-id 10.0.0.11"`

| 时刻 | 事件 | 判据 |
|---|---|---|
| t0+秒级 | 目录到手 | newnode 日志 `REP_LIST_RESP with 3 reps`；探测键=真名（`start probing 10.0.0.11/32 -> 10.99.0.11` 等三条）；**无** `st_loss=1.000` 假失败行；**无** `rid=0，跳过该条` 告警（08-11 起 rid=0 是异常值） |
| t0+60s | RECOMMEND | `RECOMMEND 群 1 代表 10.99.0.11`——按指标选择的直接证据 = 日志里 g1a rtt 亚毫秒级 vs g2a≈25ms/g3a≈45ms，选了最快的那个（08-11 起不再有"≠目录首条"这条判据，目录纯推导、序不可控） |
| t0+120s | JOIN | `JOIN 群 1（5 条好链路，达到 5 条阈值）`；`建连 5 个成员` |
| 稳态 | 收尾 | newnode `show midr join`：`Local group-id : 1`；`show midr neighbors` **4 条 Established + 1 条已知误拒**（见下）；跨群节点只探不连 |

> **轮 A 会话计数为什么是 4 不是 5（2026-08-11 起，保底轮 2 批 2 记档）**：newnode→g1a 那条被
> **引导负面守卫**拒掉（`拒绝 PEER_REQUEST —— 本机是引导节点，而发起方…是普通成员`），批 2 的
> B2 `PEER_REJECT` 落地后被拒方会立即拆掉自己那半边，于是 `10.99.0.11` 整行从表里消失。
> 这是 **12 节点 lab 特有的失真**：g1a 一台兼任引导 + 群 1 成员 + 群 1 代表，而守卫的前提是
> 引导专职化（⑧=A，不配群号、不参群），"普通成员→引导"在专职形态下不存在合法边。
> **定性：记档接受，不修不救**（评审 08-11 定案：不为过渡态失真改终态守卫）。
> **JOIN 判定不受影响**——好链路数来自 UDP 探测、不依赖 BGP 会话数，受影响的只有这个计数判据。
> 新台子（批 4 起）引导专职化后此场景不存在。详见 `群间保底连接/轮2/引导守卫误拒同群边-问题提出.md`。

全程 ≈125s，判据放宽到 **3 分钟**。日志看 `containerlab/logs-midr/newnode/frr.log`
（bind 挂载，宿主直接 tail，别进容器）。

## 4. 轮 B（CREATE 分支）——**⚠ 2026-08-15 起不跑**

> 轮 B 验的是"5 台 JOIN / 3 台 CREATE 的分界线"，**依赖已遗弃的 join 实验**（见 §3 抬头）。
> 要恢复它，得给拓扑**加一台低延迟的群 1 成员**（补上 g1a 退出后空出的那一席）——同 cl-test 的处境，
> 记档第 27 条。下面内容留档备查。
>
> ⚠ **2026-08-18 追加：下面这套判据里的数字已随 JOIN 阈值封顶变化，恢复轮 B 时必须重写。**
> 入群阈值不再是固定 5，而是 `min(5, 已知同群成员数)`（合并 zhc `b9cc37d0`，修"群长不出来"），
> 所以日志里"仅 N/**5** 条好链路"这个写法不会再出现，变成"仅 N/**min(5,成员数)** 条好链路（认识 M 个成员）"。
> **但轮 B 这个场景本身早就走不到了**——它依赖 newnode 能选中群 1，而 g1a 收敛成纯引导后群 1 无代表、
> 压根不在目录里，选不到；判据失效的**首因是这个，不是封顶**（别只按封顶去重写）。
> **同日 12 lab 实测顺带确认：轮 A 的终局仍是 `CREATE 新群 4`，封顶没有改变它**——卡点是次优群
> rtt 25ms 超 20ms 门槛、好链路数为 **0**（日志：`群 2 仅 0/3 条好链路（认识 3 个成员，最差 rtt=25354 us）`），
> 阈值从 5 降到 3 也救不了 0。**群生长与 CREATE 两条路现由 netns 侧 `midr-test/cl-test/growth-test/`
> 覆盖**（1/1→2/2→3/3 逐个入群），恢复本轮前先想清楚它还要验什么。

```bash
# 群 1 减员到 3 台 —— 容器内停 FRR（"软件死机"）。
# ⚠ 别用 docker stop：容器 netns 销毁会连带删 veth，start 回来没有数据面口，只能重 deploy。
sudo docker exec -u root clab-midr-join-g1d /usr/lib/frr/frrinit.sh stop
sudo docker exec -u root clab-midr-join-g1e /usr/lib/frr/frrinit.sh stop
sleep 30    # 等骨干 15s expire 把 g1d/g1e 老化出节点表

# newnode 重新入网（重启后群号回 0——群号不写回配置）。
# ⚠ 紧接轮 A 时**必须先清轮 A 残留再触发**，否则 t0+60s 出「无可用群代表，CREATE 新群 1」
#   而不是 RECOMMEND 群 1（机理与症状见 §5 坑 5）。
sudo docker exec -u root clab-midr-join-newnode /usr/lib/frr/frrinit.sh stop
sudo docker exec -u root clab-midr-join-newnode rm -f /var/lib/frr/bgpd.db  # 禁自举抢跑，触发时刻可控
sleep 45
sudo docker exec clab-midr-join-g1a vtysh -c "show midr nodes" | grep -c 10.0.0.99   # 必须为 0
sudo docker exec -u root clab-midr-join-newnode /usr/lib/frr/frrinit.sh start
sleep 8
sudo docker exec clab-midr-join-newnode vtysh -c "debug bgp midr"
sudo docker exec clab-midr-join-newnode vtysh -c "conf t" -c "router bgp 65099" -c "midr bootstrap 10.0.9.1 remote-as 65011 router-id 10.0.0.11"
```

> 清了 bgpd.db 就没有种子自举，下面那段「自举抢跑」说明只在**不清库**时适用；清库后
> 触发时刻完全由手敲命令决定，debug 早开晚开都不会错过日志。

> **种子自举会抢跑（§8.31，实测确认）**：newnode 之前入过网、把 g1a（BOOTSTRAP 位）写进了
> 种子库，restart 后 **10s**（等网络就绪）两道守卫全过（有候选／无人工命令抢先）会**自动**
> 发起 join——手敲的 bootstrap 命令此时只是"已有在途加入，仅入列"。对判据无影响（目标同为 g1a），
> 但 ① debug 开晚于 10s 会错过 rep 段日志（此时可用 `PM I-5: node=10.0.0.x` 回灌行作
> 真名键探测的等价证据）；② 别被"没敲命令 join 就 in-progress"吓到，这是韧性特性在工作。

| 时刻 | 判据 |
|---|---|
| t0+60s | RECOMMEND 仍选群 1（g1a 还是最快） |
| t0+120s | `群 1 仅 3/5 条好链路 … CREATE 新群 4`（全网最大群号 3+1） |
| 收尾 | newnode `Local group-id : 4`；恢复：`frrinit.sh start` 拉回 g1d/g1e |

轮 A=5 台 JOIN、轮 B=3 台 CREATE：真 CL 的成员数分界线双向钉死。

## 4.5 看 MIDR 日志：级别与分流（2026-08-17 小整理批后）

**先记两句话**：**级别**决定这条日志够不够格写出去，**频道**（`debug bgp midr [discovery]`）
只管 `debug` 那一档——`warn/info/err` 是裸调的，**开不开频道都照出**。

**默认级别（不开 debug）就能看到**这些关键状态迁移，排查先看它们，多数问题不必开 debug：
入群/建群/换组、当选/卸任代表、挂靠建立与切换、死心与被拒、bootstrap failover 换台、
脱离骨干网、活引导不足降级。看不到的是"收到一份名单""登记一笔台账""第几次重传"
这类过程细节——那些要 `debug bgp midr`（通用）或 `debug bgp midr discovery`（分层发现流程）。

**要把 MIDR 日志单独捞出来**，别事后 grep，FRR 原生支持实时分流：

```
log filter-text MIDR                               ← 立文本过滤器（上限 100 条 / 每条 80 字符）
log filtered-file /var/log/frr/midr.log debugging  ← 命中的实时写进这个独立文件
show logging filter-text                           ← 看当前有哪些过滤器
clear log filter-text                              ← 清空
```

⚠ **这个独立文件里到底有什么**（`lib/log_filter.c:126` 只对 debug 级过滤，别误以为"只有 MIDR"）：

| 内容 | 进不进 |
|---|---|
| debug 级、命中 `MIDR` | ✅ 进 |
| debug 级、没命中（BGP 原生 updates/fsm 等） | ❌ 丢掉 —— **这正是想要的效果** |
| err / warn / info（**不论是 MIDR 的还是 BGP 原生的**） | ✅ **无条件全进** |

FRR 这么设计是对的：告警不该因为你设了个过滤器就被漏看。所以准确的收益是
**把最大的噪声源（别人的 debug）挡在门外**，得到一个"MIDR 调试专用、但保留全局告警"的文件。

另两点边界：① 过滤器**全 daemon 生效**；② 它只做分流、不产生日志——MIDR 的 debug 仍要先
`debug bgp midr` 打开才存在。全部 MIDR 日志前缀已统一为大写 `MIDR`（82 条小写的已改），
`log filter-text MIDR` 才捞得全。判档口径见 `docs/decisions/midr-log-levels-and-channels.md`。

## 5. 坑（本手册成文时踩过的）

1. **ping 链路地址会假通**：容器 default 路由走 docker 管理桥（172.20.20.1 经宿主转发），
   ping 数据面链路地址（10.0.x/10.1.x）可能经管理网绕过去、RTT 几毫秒"看似通"——
   验证连通性/netem **必须 ping transport（10.99.0.x）**，那才有数据面路由。
2. **docker stop ≠ 节点下线**：见 §4 注释——netns 销毁连带删 veth 且 start 不重新接线；
   `docker pause` 更糟（僵而不死，邻居要等 BGP hold 才发现）。模拟节点死机一律用容器内
   `frrinit.sh stop`。
3. **镜像自带 bgpd 和 vtysh 都是旧版，两个都要 cp**：只换 bgpd 的话，容器启动/restart 时
   由**旧 vtysh** 负责把 frr.conf 灌进 daemon——它不认识新 MIDR 命令，`midr rep`/`midr role`
   等整批灌失败（症状：`Configuration file[...] processing failure: N`，`show midr reps`
   目录空空、GROUP_REP 位全无，但 BGP 会话正常、极具迷惑性）。本手册成文时实踩。
   cp vtysh（`frr/vtysh/.libs/vtysh` → 容器 `/usr/bin/vtysh`）后需再 restart 一次重灌。
4. **宿主重启后 veth 丢**（既有记忆）：排查任何 BGP 现象前先
   `docker exec … ip -br addr` 确认 eth1+ 还在，否则先重 deploy。
5. **轮 B 紧接轮 A 会被轮 A 残留打死**（2026-07-31 实测，§4 配方已按此改）。症状：
   t0+60s 不是 `RECOMMEND 群 1` 而是 `无可用群代表，CREATE 新群 1`（群号 1 = 表空、
   最大群号 0 加一，本身就是"节点表是空的"的信号）。机理链：轮 A 里 newnode 已入群 1、
   g1a–g1e 与它互建了会话并互探 → 轮 B 一 restart，newnode 表清空，开始把 g1b/g1c 的
   探测包当 `unknown transport` 丢；同时对端也在 15s 后把 newnode 老化掉，于是**反过来
   丢弃 newnode 的探测** → newnode 三个 rep 全部 `entered fast-probe mode after 3
   failures`、`last_seen` 冻结（join 窗口里 rep 条目本就只靠 PM 收包续命，
   `bgp_midr_pm.c:345`，newnode 没有静态邻居、没有 BGP-LS 刷新）→ 15s 后
   `node … expired` 三条全掉 → 决策时刻无 rep 可选。
   **解法**（照做即稳）：restart 后别急着触发，先让骨干把 newnode 彻底老化掉——
   ```bash
   docker exec -u root clab-midr-join-newnode /usr/lib/frr/frrinit.sh stop
   docker exec -u root clab-midr-join-newnode rm -f /var/lib/frr/bgpd.db  # 禁自举抢跑，触发时刻可控
   sleep 45
   docker exec clab-midr-join-g1a vtysh -c "show midr nodes" | grep -c 10.0.0.99   # 必须为 0
   docker exec -u root clab-midr-join-newnode /usr/lib/frr/frrinit.sh start
   ```
   顺带确认群 1 只剩 3 台（g1d/g1e 已老化出表）——这才是轮 B 的前置条件。
   ⚠ 判据日志必须按时间戳过滤：`logs-midr/*/frr.log` **跨轮追加**，直接 grep
   `JOIN 群`/`CREATE 新群` 会命中上一轮的行（本次实跑踩到）。用
   `awk '$1=="<日期>" && $2>"<t0>"'` 先切窗口。

## 6. 实测记录（2026-07-21，bgpd @ ec554dd，本手册首跑三轮全 PASS）

> ⚠ 本节是历史留档，跑在**手配目录还在**的时代（2026-08-11 批 1.5 删除）。文中"本地目录
> 3 条、次序=群3/2/1""非目录首条"等观察对当下已不适用，判据以 §1-3 与 §3 现文为准。

**基线**：12 容器全起；netem 实测 `ping 10.99.0.21` ≈25.2ms、`10.99.0.31` ≈45.2ms（分毫不差）；
骨干 11 台互见；g1a 本地目录 3 条、次序=群 3、群 2、群 1、`rid -`。

**轮 A（JOIN）**：t0=16:53 敲 bootstrap → t0+125s 终态 `Local group-id : 1`、`Members linked : 5`、
5 条 Established。本轮忘开 debug 无过程日志（终态=群 1 已蕴含选中≠首条：选群 2/3 只会 CREATE 群 4）。

**轮 B（CREATE）**：停 g1d/g1e → 骨干 expire 剩 9 台 → newnode restart+重敲：
```
09:09:22 MIDR CL: REP_PROBE_DONE → RECOMMEND 群 1 代表 10.99.0.11（rtt=210 us, loss=0.0000, bw=58197）
09:10:22 MIDR CL: MEMBER_PROBE_DONE → 群 1 仅 3/5 条好链路（…），CREATE 新群 4
09:10:22 MIDR I-7：CREATE 自建群 4，加入流程结束（回稳态）
```
终态 `Local group-id : 4` ✓（= 老拓扑当年"意外 CREATE 群 4"现象的受控复刻）。

**轮 A′（JOIN 全程日志，恢复 g1d/g1e 后重跑）**：join 由种子自举抢跑发起（§4 说明），
三个代表探测全部真名键、netem 阶梯清晰可见：
```
09:12:23 MIDR PM I-5: node=10.0.0.11/32 … st_rtt_us=175   （g1a，亚毫秒）
09:12:23 MIDR PM I-5: node=10.0.0.21/32 … st_rtt_us=25284 （g2a，netem 25ms）
09:12:23 MIDR PM I-5: node=10.0.0.31/32 … st_rtt_us=45314 （g3a，netem 45ms）
09:13:15 MIDR CL: REP_PROBE_DONE → RECOMMEND 群 1 代表 10.99.0.11（rtt=215 us…）   ← 非目录首条(群3)
09:13:15 MIDR PM I-1: start probing 10.0.0.12/32 -> 10.99.0.12  （成员段真名键，g1b–g1e 四条）
09:14:15 MIDR CL: MEMBER_PROBE_DONE → JOIN 群 1（5 条好链路，达到 5 条阈值）
09:14:15 MIDR I-7：JOIN 群 1 完成（经重收敛编排建连 5 个成员），加入流程结束（回稳态）
```
反证判据：全日志"冒充键探测"（`start probing 10.99.*`）**0 次**、dual-ctx 假失败 **0 次**。
（日志时间戳为容器 UTC，宿主时间 +8h。）
