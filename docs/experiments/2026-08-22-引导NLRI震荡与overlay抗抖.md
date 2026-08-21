# 实验记录：引导条目"删了又回来"的来源定案 + overlay 会话抗底层抖动

> 2026-08-22，15 节点骨干台子 `midr-backbone`。分支 `baseline-backbone`。
> 结论已进决策档 `decisions/midr-bootstrap-nlri-visibility.md` §5-2/§6；本文记的是**怎么做出来的**——操作、原始观测、以及排除假设的推理链。

## 0. 这份目录收什么

`docs/experiments/` = **实验记录**，冻结类（写完即冻结，允许过时、永不校准），一实验一文，文件名 `日期-主题.md`。

收：**机制被查清的**（本文）、**方法可复用的**（报文级双侧取证）、**结论反直觉的**。
不收：例行回归（进运行手册与判据脚本）、结论进了决策档而过程无复用价值的。

与其它文档的分工：决策档只放**结论 + 判据 + 被否方案**；实验记录放**过程与原始数据**；运行手册放**下次怎么跑**（方法学教训从这里提炼过去）。

## 1. 要回答的问题

引导节点 b1 开了 `midr keepalive-suppress`（停发自身 Node NLRI）之后，r1 的节点表里 b1 条目**被 expire 删掉，20 秒后又被 expire 删了一次**——能被删第二次，说明中间条目被重建过。可 b1 明明已经不发了，那条 NLRI 从哪来的？

三个假设，各自指向不同结论：

| 假设 | 若成立意味着 |
|---|---|
| **A** b1 自己重发了 | 抑制开关有漏，批 6 保活实验的结论要重估 |
| **B** 中转邻居送来的 | BGP 泛洪的正常行为，无害 |
| **C** 会话被拆后又重建、全量同步带来的 | 拆边后会自动重连，挂靠"拆了不补"的严重性要重估 |

## 2. 环境与前置

```
15 节点：t1-t3(过境) b1-b5(引导) r1/r2(代表) m1a/m1b/m2a(成员) z1/z2(零配置)
收敛后：群1 = r1(Rep)+m1a+m1b+z1+z2，群2 = r2(Rep)+m2a，5 台引导群号 0
```

跑前按运行手册 §3 全停冷启动（上一轮实验把台子改花了，带状态跑对照不可信）。

**关键前置：实验对象必须满足"r1 与它有直连挂靠会话，且它的 NLRI 还有第二条路径"**。少了备份路径就复现不出重建——第一次选对象时踩过：r1 只剩 1 条挂靠边时，对象的 NLRI 只有直连一条路，expire 删掉就真没了。

确认方式：

```bash
docker exec clab-midr-backbone-r1 vtysh -c "show bgp link-state link-state" \
  | grep -A 4 '\[V\]\[B\].*q10\.0\.0\.105\]\]$'
```

```
 *>  [V][B][I0x0][N[c65105][q10.0.0.105]]
                    10.99.0.105        0 65105 ?          ← 直连 b5
 *                  10.99.0.103        0 65103 65105 ?    ← 经 b3 中转（备份）
```

## 3. 操作

```bash
# ① 双侧开 debug —— ⚠ 命令名见 §6 坑 1
docker exec clab-midr-backbone-b5 vtysh -c "configure terminal" \
  -c "log file /etc/frr/logs/frr.log debugging" \
  -c "debug bgp link-state" -c "debug bgp midr"          # 发送侧：抓 Originated
docker exec clab-midr-backbone-r1 vtysh -c "configure terminal" \
  -c "log file /etc/frr/logs/frr.log debugging" \
  -c "debug bgp link-state" -c "debug bgp midr" \
  -c "debug bgp midr discovery" -c "debug bgp neighbor-events"

# ② 开完必查（未知命令会静默吞掉后续命令）
docker exec clab-midr-backbone-r1 vtysh -c "show running-config" | grep ^debug

# ③ 记日志基线行号（注意 wc 要在容器内执行）
docker exec clab-midr-backbone-r1 sh -c "wc -l < /etc/frr/logs/frr.log"

# ④ 抑制对象的 keepalive，逐 10s 观察 90 秒
docker exec clab-midr-backbone-b5 vtysh -c "configure terminal" \
  -c "router bgp 65105" -c "midr keepalive-suppress"
```

## 4. 观测

### 4.1 三轮全部复现，形态一致

对象分别是 b1、b5、b4，观测量 = r1 表里该条目数 + r1 的挂靠边数：

| 时刻 | 条目 | ATTACH | 发生了什么 |
|---|---|---|---|
| T+10s | 1 | 2 | 还没到 15s 阈值 |
| T+20s | 1 | **1** | 已 expire 过一次（拆了挂靠边），**条目却还在** ← 重建了 |
| T+30~40s | 1 | 1 | 重建后的条目在计时 |
| T+50s | **0** | 1 | 第二次 expire，彻底消失 |

第三轮改用**秒级**轮询，只捕捉到 T+23s 的 `1→0`——第一次的"删+建"快到落在两次轮询之间，靠日志里的两条 `expired` 才能确认发生过。

### 4.2 日志时间线（第二轮 b5，抑制于 20:25:12）

```
20:25:24  MIDR: node 10.0.0.105/32 (group 0) expired      ← 第一次判死（T+12s）
20:25:24  MIDR 台账：销账 10.99.0.105（原因=ATTACH）
20:25:24  MIDR ctrl: removing peer 10.0.0.105/32 (node gone)
20:25:24  10.99.0.105 fd -1 went from Established to Deleted for Unknown
20:25:24  MIDR CL: NODE_CHANGE ×2
20:25:34  MIDR CL: NODE_CHANGE                             ← 条目在这一带被重建
20:25:41  MIDR CL: NODE_CHANGE
20:25:59  MIDR: node 10.0.0.105/32 (group 0) expired      ← 第二次判死，之后不再重建
```

### 4.3 排除假设 A：对象一次都没重发

b5 侧日志（`debug bgp link-state` 才有这条）：

```
20:25:03  BGP-LS: Originated BGP Node NLRI for AS 65105, Router-ID 10.0.0.105
20:25:03  MIDR: propagate-self reason=keepalive
20:25:08  BGP-LS: Originated BGP Node NLRI ...            ← 抑制前每 5s 一条 = 判据有效
20:25:12  MIDR 保活抑制：keepalive 与 expire-check 定时器已停
（之后 Originated 计数 = 0）
```

**抑制前有正样本、抑制后零命中** → A 排除，且证明**抑制开关没有漏**。

### 4.4 排除假设 C：会话没有重建

r1 日志里 `10.99.0.105` 的状态变化只有一条 `Established → Deleted`（20:25:24），此后到实验结束无任何重连/Established 记录；`show midr neighbors` 里该条也一直不在。→ C 排除。

### 4.5 确认假设 B：来自中转邻居

两条硬证据。

**其一**，拆掉直连会话后，r1 仍在持续收 Node NLRI，来源是其余 6 个邻居（第三轮 35 秒窗口内各 286 条）：

```bash
docker exec clab-midr-backbone-r1 sh -c "tail -n +$BASE /etc/frr/logs/frr.log" \
  | awk '$2>"20:33:55"' | grep "processed BGP-LS UPDATE NLRI type=1" \
  | awk '{print $5}' | sort | uniq -c
```
```
    286 10.99.0.103   ← b3，唯一与实验对象有骨干边的邻居
    286 10.99.0.112 / .113 / .122 / .191 / .192
```
（实验对象自己已不在列表——会话已拆。）

**其二**（决定性），拆会话后该 NLRI **仍在 RIB 里，最优路径已切换成经 b3**：

```
 *>  [V][B][I0x0][N[c65104][q10.0.0.104]]
                    10.99.0.103        0 65103 65104 ?    ← 直连那条没了，备份顶上
```

## 5. 结论

**假设 B 成立**，机制串起来是：

```
抑制 → 对象停发自身 NLRI
  ↓ 15s
expire 判死 → 删 MIDR 节点表条目 + 拆直连会话
  ↓ 拆会话使 BGP 撤销"从它直连学到的路径"
     该 NLRI 的最优路径切换到经中转邻居的备份路径
     这次切换重新触发 MIDR 收包挂接点 → 条目重建
  ↓ 15s
第二次 expire（备份路径同样不再刷新）
  ↓ 这次已无会话可拆、无新触发
条目彻底消失
```

**要点**：expire 删的只是 **MIDR 节点表**那本账，**BGP 的 LS RIB 一条没动**——两本账，删了一本，另一本的副本随时能把条目建回来。所以"震荡恰好两次"是必然的，不是偶然。

轮 4/5 删掉 keepalive+expire 后此形态自然消失（记档清单第 43 条）。

## 6. 搭车实验：overlay 会话扛不扛得住底层抖动

**问题**：underlay 路径切换的瞬间，会不会把 overlay 的 MIDR 会话打成 Established→Active？

**做法**：r1 挂 t1、b3 挂 t2，r1↔b3 走 t1↔t2 直连（备份路径 t1→t3→t2）。断掉直连链路 80 秒：

```bash
docker exec -u root clab-midr-backbone-t1 ip link set eth1 down    # 80 秒后 up
```

**观测**：

| 项 | 断链前 | 断链中 | 恢复后 |
|---|---|---|---|
| r1↔b3 会话 Up 时长 | 00:14:48 | **连续增长，未重置** | 00:15:48 |
| 会话状态变化日志 | — | **零条** | — |
| 收到前缀数 | 183 | 176 | 181 |
| underlay 路由 | — | `Last update 00:01:54 ago`（已切备份） | — |

**结论**：**打不断**。overlay 会话用 FRR 默认 **holdtime 180s**（`setup_overlay_peer` 与 conf 都没改 timers），而底层是秒级收敛 + TCP 重传兜底，差着两个数量级。前缀数波动只反映 underlay 重算，与会话生死无关。

反过来这条支撑了另一个判断：**"掉出 Established"是个很强的信号**——能掉出来意味着底层持续 3 分钟不通或对端进程死。将来删掉 expire 后，可以用它兜"孤边"死角（详见 `对接第二组/轮3/交接给轮4.md` §5c-2）。

## 7. 踩的坑（已提炼进运行手册 §6 第 6/7 条）

**坑 1：`debug bgp linkstate` 是错的，正确写法是 `debug bgp link-state`（带连字符）。**
更麻烦的是失败方式：`vtysh -c "configure terminal" -c A -c B -c C` 里 B 若是未知命令，vtysh 报错中断，**C 不会执行、也没有明显提示**。第一轮实验因此只开上了前两个 debug，关键日志一条没抓到——差点把"日志零命中"误读成"现象不存在"。
**规矩：开完 debug 必查 `show running-config | grep ^debug`。**

**坑 2：模拟节点下线别用 `keepalive-suppress`。**
它造的是"伪下线"（宣告死了、人还活着），会引出一串只在这个自相矛盾状态下才有的现象。真下线就 `frrinit.sh stop`，走的是"会话断 → BGP 撤销 → 逐跳 withdraw"，才是现网形态。suppress 只该用在它本来的用途上（批 6 实验开关：验证没有 MIDR 自己的保活时视图靠什么清理）。
本文用它是**有意为之**——目标就是造出"NLRI 断供但会话仍在"来定位 NLRI 来源，不是模拟下线。

**坑 3：`show bgp summary` 的列别数错。**
`$9` 才是 Up/Down，`$10` 是 State/PfxRcd。我一开始取了 `$10`，看到"181→176 然后冻结"，差点当成会话异常——其实那是前缀数。该列显示**数字**就说明会话是 Established（不是的话显示 `Active`/`Connect`）。

**坑 4：取日志基线行号要在容器内执行重定向。**
`docker exec c wc -l < /etc/frr/logs/frr.log` 的重定向发生在**宿主**，必然找不到文件。正确：`docker exec c sh -c "wc -l < /etc/frr/logs/frr.log"`。

## 8. 附：让代表补回挂靠的干净办法

实验会拆掉代表的挂靠边且不自动补（记档清单第 42 条），台子要恢复时不必重启：

```bash
docker exec clab-midr-backbone-r1 vtysh -c "configure terminal" \
  -c "router bgp 65111" -c "midr role group-rep"      # 重敲同一角色即可
```

原理：`midr_nds_set_capability()` 里挂靠钩子的判据是"**是**代表"而非"**刚变成**代表"（批 6 改的），所以重敲一次现有角色就会触发 `attach_ensure` 补到 K=2。日志可见 `MIDR 挂靠：仍是群代表（群 1）——已挂 1/2 台，拉取活引导名单`。
