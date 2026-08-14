# 5b 卡壳定位档：引导没真的停发 NLRI，被 expire 连坐拆光挂靠边

> 2026-08-13。**✅ 已全部收口并推送**（5b 主体 + 本案修法一笔 `2d2ca3f`，收尾登记 `e383fdb`）。
> 本档 = **观察事实 + 查实结论 + 方案 + 执行结果 + 推导脉络**，讨论过程已压掉。
> 〔编号说明：`§3.x` 是 §三（方案）底下的小节；章节序号 §〇→§七 独立编排。旧版曾用 `§三·五` 之类的编号与 `§3.5` 撞脸，08-13 已重排。〕
> ⚠ §一/§二 记的是**故障当时**的现场（那会儿全网 MIDR 会话建不起来），**不是现状**；现状见 §四。

## 〇、推导脉络（你的四步，确认 + 两处补正）

> ① **问题** = expire 和"BGP 建连时自己发 LS"冲突了。
>    → 对。**补精确**：不是"建连时发"，而是引导读 conf 到 `bgp router-id` 那一刻就 originate 了一条自己的 Node NLRI 进本地 RIB，建连时 BGP 只是照常把 RIB 同步过去。冲突点在于**这条 NLRI 只发这一次、之后没有任何续命机制**，而 expire 要求 15s 内必须被刷新。
> ② **两个方案** = a: E-0+E-4（依赖配置）／b: E-1+E-4（写进代码）。
>    → 对，**你随后提的第三条路更好**（方案丙，§三）。
> ③ **为什么之前的方案不成** = zhc 改了 `bgp_ls.c` 一个 if 判断，为了让他自己的实验跑通（他没配 distribute）。
>    → 对。**补出处**：那行随 `846c62c`（2026-07-18 回灌 nd-pm-cl 合并成果）进来。
> ④ **你的新想法** = 把"关 distribute"放进 `midr role bootstrap` 的 setter（像挂靠放在 `set_capability` 里那样），并自己点出了**执行顺序**隐患。
>    → 想法成立、顺序隐患也真实存在，解法 = D1 刚用过的两件套（配置期只置状态、`bgp_config_end` 统一收尾）。**这就是方案丙，已采纳。**

## 一、观察到的事实

| # | 事实 | 出处 |
|---|---|---|
| 1 | 冷启动后 r1/r2 台账 `% No MIDR sessions`，各节点 `show midr nodes` **只剩自己**，m1a join 停 idle | 现场查询 |
| 2 | 引导侧**正常回配**：`ATTACH_REQUEST from rid 10.0.0.111 … — peering back` | b4 日志 18:57:28 |
| 3 | **20 秒后被 r1 自己拆掉**：`node 10.0.0.103/32 (group 0) expired` → `销账（原因=ATTACH）` → `removing peer (node gone)` | r1 日志 18:57:48 |
| 4 | r1 只挂了 **2** 台，节点表里却冒出 **5** 台引导（同一秒全部 expire） | r1 日志 |
| 5 | **b1 的 BGP-LS RIB 里有全部 5 台引导的 Node NLRI，共 595 条 LS 路由** | `show bgp link-state link-state` |
| 6 | 引导之间的骨干边没被拆，是**批 4 的 α（MANUAL 豁免）挡住的**（4 条跳过拆除的 warn） | b1 日志 |
| 7 | 第四守卫本身**是生效的**：`本机是引导节点，不发起加入` ×4；b1 群号 0、join idle、候选照常入列；运行期手敲 `midr bootstrap` 也只入列 | b1 日志 + `show midr join` |
| 8 | 引导上 `show midr bootstraps` **是空表**（守卫副作用，见 §二-4） | 现场查询 |
| 9 | **连不跑 MIDR 的过境路由器 t1 都在发自己的 Node NLRI**（conf 里 0 条 midr 命令、没配 distribute，RIB 里照样躺着一条 `[V]…[q10.0.0.201]`） | t1 `show bgp link-state link-state` |

## 二、已查实的结论

1. **根因：`bgp_ls_originate_bgp_node()` 有两个调用者，5b 只堵了一个。**
   ✅ 已堵 `midr_propagate_self()`（MIDR 自通告）；❌ 漏堵 `bgp_ls_export_bgp_topology()`（`bgp_ls.c:1310`，BGP-LS 原生 distribute，由 `bgpd.c:368` 在 **router-id 设置时**跑一次）。
   引导 export 出一条自己的 Node NLRI → 挂靠会话一建，BGP 全量同步给代表 → `on_node_nlri` 建条目 → **此后无任何刷新源** → 15s 老化 → 连坐拆挂靠边。
   〔发现链 `on_node_discovered` 全树只有两个调用点、都在 `on_node_nlri` 里，所以"收到 NLRI"是唯一可能。〕

2. **expire 看的是节点，拆边是连坐**：`detach_node(teardown_session=true)` 把该节点名下的会话一并拆掉。`teardown_session=true` 的上游共 5 处，其中 4 处（对端换组 ×2 / 优雅下线 / `no midr session`）**都必须能拆**，所以修法不能落在公共出口 `try_disconnect` 上——只能落在更上游（不让引导发）。〔曾考虑的 A′「expire 那一路不拆有账的会话」已拍板不做，见 §四。〕

3. **三个 originate 函数的入口闸不一样**（这是全部修法组合的依据）：

   | 生产函数 | 入口闸 | 关掉 `distribute` 后 |
   |---|---|---|
   | `originate_bgp_node`（`bgp_ls.c:979`） | `!enable_distribution && !midr_nds_info` ← **有 MIDR 旁路** | ❌ 仍会发 |
   | `originate_bgp_link`（`:1090`） | 纯 `!enable_distribution` | ✅ 三条生产线全挡（export 循环 / `bgp_fsm.c:2980` 会话建立时 / MIDR E-1） |
   | `originate_bgp_prefix`（`:1210`） | 纯 `!enable_distribution` | ✅ 全挡 |

   **"旁路"是什么**：`originate_bgp_node` 门口本来只有一道闸——"没开 distribute 就不发"。`846c62c` 在闸旁开了个小门：**"只要是 MIDR 节点，不看闸、直接放行"**。动机很实在：MIDR 靠 Node NLRI 传身份（TLV 1185/1187），运维漏配 distribute 会让整个 MIDR 哑掉。
   **⚠ 但小门开得比想象中大**：判据写的是 `!bgp->midr_nds_info`，而 `bgp_midr_nds_init()` 在 `bgp_create()` 里**对每个 default 实例无条件调用**——`midr_nds_info` 恒非 NULL，**任何 bgpd 实例都算"MIDR 节点"**。于是这道闸对 Node NLRI 等于完全失效（事实 9：连过境路由器 t1 都在发）。
   旁路的动机没错，错在两点：**判据太宽**，以及**没预料到会出现"一类恰恰不该发的 MIDR 节点"**（引导是 5b 才有的角色）。

4. **两个副作用**（不是 bug，但验收判据要避开）：
   - **引导上 `show midr bootstraps` 空表**——节点表自身条目由 `midr_nds_local_node_update()` 刷新，它挂在"originate 成功之后"，引导不 originate 就不再更新，caps 停在 0。〔**修好之后这条仍然成立**（引导的 `enable_distribution` 恒 false，originate 照样在入口 return）——已拍板不修，改用新命令 `show midr self` 看自身数据，见 §六-1。另：`show midr bootstraps` 全网都空，因为谁的节点表里都不再有引导条目，这本就是总纲 Q1 预见的"它最终没数据"。〕
   - 代表学到的引导条目 `caps=0x0 group=0`（幽灵条目签名）——export 跑在 conf 读到 `midr role bootstrap` **之前**，那时 `local_capabilities` 还是 0。〔**修好之后这条已消失**：引导彻底不发 Node NLRI，代表根本学不到它，谈不上 caps 是几。〕

5. **"交换"这一层堵不住**：MIDR overlay peer 是运行时 `peer_create` 出来的，挂不上任何 route-map/前缀列表（8212 的教训，决策 `midr-8212-overlay-policy.md`）。只能堵源头——不让引导生成，仓库里没货，BGP 自然发不出。

6. **`distribute` 管生成、不管转发**：转发靠 `address-family link-state link-state` + `neighbor activate` + BGP 标准传播。代码层面核过：`enable_distribution` 全树只出现在 `bgp_ls.c` 的 originate/withdraw 族、`bgp_fsm.c` 的 link originate/withdraw、`bgpd.c` 的 export 触发点——**通告路径（`bgp_process`/update-group）上一处都没有**。所以引导关掉它之后**仍是合格的邮差**，D12（群成员 NLRI 经引导中转到 r2）不受影响。

7. **α（MANUAL 豁免）的定位升级**：5b 之后它是**骨干网存活的必要条件**，不再只是"防幽灵条目误删"（事实 6）。将来任何人想动 α 都要先读这条。

## 三、方案（✅ 已定 = 方案丙 E-0 + E-5 + E-4 + E-6）

### 3.1 候选一览（留档备查）

| 代号 | 做法 | 覆盖 |
|---|---|---|
| **E-0** | 删掉 MIDR 旁路，`originate_bgp_node` 恢复 BGP 原生判据 | 让 distribute 开关对 Node 也生效（自身不挡任何东西） |
| **E-1** | `originate_bgp_node()` 入口加 BOOTSTRAP 硬守卫 | Node 两条生产线 |
| ~~E-2~~ | `export_bgp_topology()` 里跳过 originate_node 那一步 | 只 Node·export 一条，最弱 |
| ~~E-3~~ | `export_bgp_topology()` 入口守卫 | export 的三类，但**漏 `bgp_fsm.c:2980` 那条 Link** |
| **E-4** | 引导 conf 删 `distribute`（改 `gen-backbone-configs.py` 重跑） | Link 三条 + Prefix（靠入口闸） |
| **E-5** | **引导角色自动关掉 distribute**（代码保证，不依赖 conf） | 同 E-4，但由代码兜住 |
| **E-6** | `distribute` 命令在引导上加一句警告（不改行为） | —— |

**E-3 vs E-4**（你要的对比）：E-4 挡得更全——`originate_bgp_link` 入口就有闸，连 `bgp_fsm.c:2980`"会话一建就发 Link"那条独立生产线也挡住；E-3 只守 export 入口，拦不住它。E-3 唯一优势是"代码保证"，而这一点 E-5 用更干净的方式给了。两者对 Node 都无能为力（旁路绕开）。

### 3.2 采纳方案丙的做法（六步）

1. **E-0 — `bgp_ls.c:975-979` 恢复原生判据**（按你的要求合并回一个 if）：
```diff
-	/* MIDR always distributes its Node NLRI regardless of enable_distribution.
-	 * Standard BGP-LS distribution also requires enable_distribution=true. */
-	if (!bgp || !bgp->ls_info)
-		return 0;
-	if (!bgp->ls_info->enable_distribution && !bgp->midr_nds_info)
+	if (!bgp || !bgp->ls_info || !bgp->ls_info->enable_distribution)
 		return 0;
```
   性质是**撤销我方 07-18 的改动、还原成 BGP-LS 作者的样子**，不是新增 MIDR 侵入——交付组仓库时好交代。

2. **E-5 — `bgp_midr_nds.c` 里加"引导关 distribute"**，三行照抄 `no distribute` 的现成实现（`bgp_vty.c:20520` DEFPY）：
```c
bgp->ls_info->enable_distribution = false;
bgp->ls_info->instance_id = 0;
bgp_ls_withdraw_all(bgp);      /* 撤回配置期已经 originate 出去的那条 */
```
   **挂两处，照 D1 的两件套**（这就是顺序隐患的解法）：
   - `midr_nds_set_capability()` 置 BOOTSTRAP 位分支：`bgp_config_inprocess()` 为真 → 只置位不动手；为假（运行期敲命令）→ 当场关；
   - `bgp_config_end` 回调：配置读完后若带 BOOTSTRAP 位 → 关一次（幂等）。**不管 conf 里 `distribute` 与 `midr role bootstrap` 谁先谁后，读完那一刻一定是关着的。**〔实做是**新写了一个** hook 回调 `midr_nds_bootstrap_after_cfg` 与 D1 的 `midr_nds_attach_after_cfg` 并列注册（FRR 的 hook 支持挂多个），不是复用同一个——两件事职责不同，分开更清楚。〕

3. **E-4 — 引导 conf 删掉 `distribute`**（改 `gen-backbone-configs.py`，只删 b1–b5 那 5 份，重跑生成）。不删也能工作（E-5 会关），但留着会让 `show running-config` 与实际状态不一致。

4. **E-6 — `bgp_vty.c:20467` 那个 DEFPY 加引导警告**（只对引导，不改行为）：
```c
if (bgp->midr_nds_info &&
    (bgp->midr_nds_info->local_capabilities & MIDR_CAP_BOOTSTRAP)) {
        vty_out(vty, "%% 警告：本机是 MIDR 引导节点。开启 distribute 后，引导会把自己通告给挂靠它的群代表；\n"
                     "%%       代表把它当普通节点学入节点表，15s 无刷新即老化，并连带拆掉挂靠会话。\n"
                     "%%       如非排障需要，请 no distribute bgp-fabric-link-state。\n");
        zlog_warn("MIDR：引导节点上启用了 distribute bgp-fabric-link-state——引导将通告自身 NLRI，可能导致挂靠会话被 expire 连带拆除");
}
```
   **只对引导提示**：非引导节点敲这条命令是完全正常的操作（全网 MIDR 节点本来都配着），无差别提示 = 对正常操作报警，会造成告警疲劳、把真正该看的那次盖掉。
   ⚠ 边界：提示在**命令执行那一刻**判断，而 frr.conf 逐行执行——若 conf 里 `distribute` 排在 `midr role bootstrap` **之前**，那一刻本机还不是引导，不提示（与 D1 的顺序病同源）。可接受：E-5 照样会关掉它，且引导 conf 本就该删这行。运行期手敲（这条提示真正要防的场景）一定会提示。

5. **连带撤销**：5b 加在 `midr_propagate_self()` 的 BOOTSTRAP 守卫**撤掉**（引导的 `enable_distribution` 恒 false，原生判据自己就拦住了，留着是重复）。

6. **连带必做**：**`cl-test` 10 份 conf 各补一行 `distribute bgp-fabric-link-state`**（`frr/midr-test/cl-test/configs/bgpd-*.conf`）〔⚠ 落地时复扫又发现 **pm-test 还有 2 份**（`frr/midr-test/pm-test/bgpd-{a,b}.conf`，不在 `configs/` 子目录下、第一次 grep 漏了），一并补齐，实做共 **12 份**〕。这是 E-0 的必然连带——它们一行 distribute 都没配，全靠旁路才跑得起来（**这正是 07-18 加旁路的真实动机**），删旁路后不补就是 netns 回归全灭。改配置行非代码、**非计数项**（同 5a R10 成例），知会 zhc 累积区 +1。
   〔另查：backbone 12 个 MIDR 节点、12 lab 全部节点**都已配**；backbone 缺的 3 份是过境路由器 t1/t2/t3，不跑 MIDR，正常——它们现在因旁路也在发 Node NLRI（事实 9），E-0 之后一并停掉，属顺带治好。〕

### 3.3 落地后的行为

| | 引导 | 普通节点 / 代表 |
|---|---|---|
| 发自己的 Node / Link / Prefix NLRI | ❌ 全部在原生判据处 return | ✅ 不受影响（conf 配了 distribute） |
| MIDR keepalive / `propagate_self` | ❌ 走到底也被拦 | ✅ |
| **转发别人的 NLRI** | ✅ **照常**（§二-6） | ✅ |

### 3.4 为什么选丙不选甲/乙

- 对比**甲（E-0+E-4）**：甲的引导隐身**系于 conf**（运维给引导配上 distribute 就破功），丙用 E-5 把它变成代码保证。
- 对比**乙（E-1+E-4）**：乙要往 BGP-LS 原生函数里**塞 MIDR 判据**；丙的 `bgp_ls.c` 改动是**纯回退**，MIDR 判据一行不留在人家文件里。
- 丙**与 D1 同模式**（配置期只置状态 + config_end 收尾），风格统一，顺序问题有现成解法。
- 三者覆盖同为满格；丙的代价与甲相同（cl-test 10 份 conf 要补）。

### 3.5 记档不做的四项

| 项 | 结论 | 触发条件 | 记在哪 |
|---|---|---|---|
| **A′**：expire 那一路不拆"台账里有账"的会话 | ✅ 拍板不做——这套机制后面本来就要删，现在打补丁没意义 | 不再触发（随 expire 一起消失） | `轮2/记档不做清单.md` |
| **D**：现在就删 expire + keepalive 换 BGP 保活 | 本批不做 | 轮 4/5 那批（既定"删 + 换第二组 `remote_*` 回调"）；本案作为支持它的**新论据**一并带过去 | `轮2/记档不做清单.md` + 轮 4/5 携带项 |
| 运行期手敲 `distribute` 能重新打开 | 不拦（运维显式操作优先，同 MANUAL 豁免总原则），只加 E-6 提示 | 若实测出现误操作事故，再评估在 DEFPY 里硬拦 | 本档 + 批次记录 |
| 新 conf 忘配 distribute → MIDR 静默不工作 | 记档；缓解方案（配了 `midr transport-address` 却没开 distribute 时打 warn）不做 | 若实际踩到一次，再做 | `轮2/记档不做清单.md` |

**D 不做的三个理由**（前两个是硬的）：① `learn_member`/`learn_anchor_candidate` 灌进来的外部条目**没有 withdraw 来源，expire 是唯一回收路径**，删了会永久残留、脏掉 CL 读的那张表；② 失联检测从 15s 退到 holdtime（默认 180s），CL 每 30s 一轮留群判定会连吃 6 轮陈旧数据——这个错配的量正是批 6 保活实验要测的；③ 轮 4/5 既定是"删 + 换回调"，现在删是只拆不换。

---

## 四、执行结果（08-13，方案丙已落地并实测）

**代码四处 + 配置两处：**

| # | 改动 | 文件 |
|---|---|---|
| E-0 | `bgp_ls_originate_bgp_node()` 恢复 BGP 原生判据（删掉 07-18 的 MIDR 旁路） | `bgp_ls.c`（清单外，**性质=回退**） |
| E-5 | 新增 `midr_nds_bootstrap_stop_distribute()`（关开关 + 清 instance-id + `bgp_ls_withdraw_all`）；挂 setter（配置期抑制）+ 新 hook `midr_nds_bootstrap_after_cfg`（`bgp_config_end`） | `bgp_midr_nds.c` |
| E-6 | `distribute bgp-fabric-link-state` 命令在引导上打 `vty_out` 警告 + `zlog_warn`（只对引导，不改行为）；配套导出 `midr_nds_is_bootstrap()` 让 vty 层不摸 MIDR 结构体 | `bgp_vty.c`（清单外）+ `bgp_midr_nds.{c,h}` |
| — | 撤掉 5b 加在 `midr_propagate_self()` 的 BOOTSTRAP 守卫（已被 E-0+E-5 覆盖） | `bgp_midr_nds.c` |
| E-4 | 引导 conf 不再生成 `distribute`（`gen-backbone-configs.py` 加 `role != bootstrap` 判据，15 份重跑） | `containerlab/` |
| 连带 | **cl-test 10 份 + pm-test 2 份** conf 各补一行 `distribute bgp-fabric-link-state` | `frr/midr-test/`（zhc 脚手架，配置行、非计数项） |

〔⚠ pm-test 那 2 份是复扫时新发现的（它们不在 `configs/` 子目录下，第一次 grep 漏了）。全仓复扫后确认：**只剩 5 台引导没有 distribute，正是刻意删的**。〕

**实测证据（backbone，容器时间 08-13）：**

| 判据 | 结果 |
|---|---|
| E-5 两件套 | `22:00:33 成为引导节点，配置仍在加载中——关闭推迟到配置读完` → `22:00:37 已关闭 BGP-LS 本地拓扑导出`。该实验的 conf 里 `distribute` **排在 `midr role bootstrap` 之前**，顺序无关性一并证实 |
| E-6 | 引导上敲 `distribute` → 三行 vty 警告 + `zlog_warn` 留痕；**旧败精确重现**：开启后 b1 立刻发出自己的 Node NLRI，挂靠它的 r2 马上学到（`Bootstrap` 位）；`no distribute` 后 withdraw 生效，两侧条目同时归零 |
| 挂靠恢复 | r1=.103/.104、r2=.101/.105，各 2 条 ATTACH；引导条目**不再进节点表**（`no-nlri`） |
| **D10** | b1/b3 群号 0、join idle；守卫日志 9 次；运行期手敲 `midr bootstrap` 只入列 |
| **D11** | r1 / m1a / z1 节点表里引导条目 **0 条**（各有 6 个真实节点条目） |
| **D12** | r2（群 2 代表）表里有群 1 的 `.111/.112/.113` 三条，群号正确——**经骨干中转到达**（r2 与它们不同群、无直连会话） |
| 全链 | m1a 走完 join 落定群 1、`Members linked: 2`；z1 零配置节点 CREATE 群 3 自任代表 |
| 活性判据 | **停 b5 → 其余引导的名单应答从 5 台变 4 台**（`收到 4 台活引导…候选池现 5 条`）→ 恢复后回到 5 台。证明引导判断彼此死活靠的是 `midr session` 那条骨干 BGP 会话的状态，**与 NLRI 无关**；候选池累积不删（这正是 D2 `attach_failed` 存在的理由） |
| 12 lab | 换新二进制后身份/NLRI 传播/同群边/跨群静态边均正常（E-0 未破坏它） |

**新增命令 `show midr self`**（`bgp_midr_nds_vty.c`，已登记进 `midr help`）：直接读运行态实例，不经节点表——身份/群号（运行值+配置值）/能力位/shutdown/**BGP-LS 导出开关**。最后一项排查"别人为什么看不到我"第一眼就该看。实测引导显示 `disabled（引导专职化…）`、代表显示 `enabled`。

## 五、引导 / 群代表 硬互斥（08-13 追加，用户要求）

**要求原话**：只要出现 `midr role bootstrap`，`midr role group-rep` 与 `midr group-id` 的作用就该被清空；**与是不是运维执行无关，即使运维也不能这么改**。

**⚠ 第一版设计被实验证伪（教训，务必留档）**：我先做成了**对称互斥**（三条命令互相拒绝），结果 conf 里 `group-id 7 / role group-rep / role bootstrap` 这个顺序下，**`role bootstrap` 被自己人拒掉**，节点反而成了群 7 的代表——与"引导优先"恰恰相反。根子在于：**既拒绝 `role bootstrap`，又指望它触发兜底清理，两件事自相矛盾**。

**定稿设计 = 两头夹**：

| 方向 | 手段 | 落点 |
|---|---|---|
| `role bootstrap` 写在**前面** | `midr role group-rep` / `midr group-id` 各加一道守卫：本机是引导 → 拒绝 + 提示 | `bgp_midr_nds_vty.c` |
| `role bootstrap` 写在**后面** | 它**永不拒绝**（引导优先），冲突项交 `midr_nds_bootstrap_enforce()` 清：清 GroupRep 位 + 清群号（含 `config_group_id`）+ 关 distribute，各打一条 warn | `bgp_midr_nds.c`（新 extern API） |
| 时机 | 配置期交 `bgp_config_end` 钩子；运行期敲命令则当场 enforce | 两条路汇到同一个 API |
| 留证 | `midr_nds_set_capability()` 里：新能力位同时含两位 → `zlog_err`（**只报不拦**，防漏网路径静默存在） | `bgp_midr_nds.c` |

**实测三种场景全过**：

```
顺序 A（bootstrap 写最后）：conf = group-id 7 / role group-rep / role bootstrap
  → 最终 Group-ID 0、Configured gid -、Capabilities Bootstrap、distribute disabled
  → 日志：群代表角色已被忽略并清除 / 群号 7 已被忽略并清除

顺序 B（bootstrap 写最前）：conf = role bootstrap / group-id 7 / role group-rep
  → 最终状态与 A 完全一致（后两条被守卫拒掉）

运行期（r1 代表上敲 midr role bootstrap）：
  vty 回显两条"将被清除" → 23:01:12 zlog_err 捕获并存瞬间（caps 0xc）
  → 23:01:14 清 GroupRep / 清群号 1 / 关 distribute → 变成纯引导
```

**结果与 conf 行序无关**，这是本设计的核心判据。

〔⚠ `midr role bootstrap` 在执行计划 §3 红线里写着"不用"（原意 = 别拿它做角色热切实验）。本轮给它**加限制**属用户当轮明确授权，记档。〕

**连带后果（已与用户确认）**：12 lab 的 g1a 是"引导 + 群 1 代表 + 成员"一人三角，其 conf 三行顺序为 `group-id 1 / role bootstrap / role group-rep`——按新规矩，**它会收敛成纯引导**（`role bootstrap` 永不拒绝 + enforce 清掉群号与代表位），群 1 从此没有代表。用户已定：**12 lab 可遗弃，或改 conf 让 g1a 专职引导、另指一台当群 1 代表**——处置留批 6 收尾（届时本就要跑 12 lab 双轮回归，一并定判据）。

## 六、本轮定案的三件事（08-13，用户拍板）

1. **"自身条目丢失"不修**。`midr_nds_local_node_update()` 只在 originate 成功后才调（唯一调用点 `bgp_ls.c:1026`），引导关掉 distribute 后本机从自己的节点表里消失。**定案：丢就丢了**——要看自身数据用新加的 `show midr self`，不必让节点表承担这个职责。
2. **不适配 12 lab 的一人三角**。g1a 兼任引导+群 1 代表+成员，自身条目一丢就无法把自己算进 rep 目录，于是 newnode 拿到的目录里没有群 1 → RECOMMEND 群 2 → 成员不够 → CREATE 群 4。**定案：不为旧拓扑改终态设计**（同批 2 那条已知失真的处置）。轮 A 判据改按不变量判，不写死"必须 JOIN 群 1"。
   〔⚠ **08-13 复测厘清：上面这段机理只对 5b 初版成立**。方案丙落地后（`propagate_self` 那道守卫已撤），`midr role group-rep` 执行时 `distribute` 尚未被 `config_end` 关掉，originate 成功并把完整 caps 写进自身条目——目录里**有**群 1，newnode 又能 JOIN 群 1 了（实测）。**最终版真正让它进不去的是随后加的角色硬互斥**（`role group-rep` 直接被拒、g1a 真的不是代表）。结论不变、成因换了一个，全案见 `交接给5c.md` §三-1。〕
3. **总纲「已知边界」那句要更正**：原写"同时带 BOOTSTRAP 和 GROUP_REP 两个能力位**现在就支持**（引导自兼群代表）"——5b 之后不成立，改为"引导专职化后不再支持自兼群代表"。

**⊕ 08-13 补做一件（卸引导角色的不对称，用户选方案 a）**：`no midr role bootstrap` 只清能力位、**不恢复 `enable_distribution`**——进（成为引导）是自动关，出不是自动开，于是节点会留在"**已经不是引导了、却仍不通告自身 NLRI**"的坏状态，别人看不到它、它自己也不声张。
**不自动恢复是有意的**（"恢复成什么"没有正确答案：原 conf 里可能压根没配过 `distribute`，替运维猜更糟），所以**只提示不代劳**：卸角色时打一条 `vty_out` + 一条 `zlog_warn`，判据两条防误报——**本来是引导 ∧ 导出确实关着**。
实测：`no midr role bootstrap` → 三行提示 + `zlog_warn` 留痕；`show midr self` 的导出行同时从"引导专职化"切到"⚠ 本机不是引导却未开启"。〔另两个被否的选项：**b 自动恢复** = 得替运维假设一个原始状态；**c 不修** = 留一个会静默隐身的坑，而红线里"卸角色走下线→改 conf→重启"挡不住运维真敲这条命令。〕

**另记档一条（新发现，非本轮引入）**：`midr_tier1_vty.c:988` 那条 `show midr tier1 <IP> observed-as-path (0-4294967295)... [json]` **命令定义非法**（FRR 语法不允许 `...` 后再跟 `[json]`），编 vtysh 时报 `cmd_yyerror: FATAL parse error`，该命令进不了 vtysh 命令表。属 wlk ASN 工具箱的既有缺陷，**本轮不修**（清单外 + 队友模块），知会 wlk。

---

## 七、收尾自查（08-13）

### 7.1 四类清单

**一、本次批准后立刻要做的**（= 本会话接下来就干的活）〔✅ **六项全部完成**，见各条尾注〕：

1. **落码四步**：E-0（`bgp_ls.c` 恢复原生 1 行）→ E-5（`bgp_midr_nds.c` 加关 distribute + 挂 setter/config_end）→ E-6（`bgp_vty.c` 加引导警告）→ 撤掉 5b 在 `midr_propagate_self` 的守卫；
2. **改配置**：引导 conf 删 `distribute`（改 `gen-backbone-configs.py` 重跑）+ **cl-test 10 份 + pm-test 2 份 conf 各补一行**；〔✅ 已做，全仓复扫确认只剩 5 台引导没有 distribute〕
3. **编译 + 重新部署 backbone**（换二进制、重启引导清态）；〔✅ 已做，零新增告警〕
4. **重验 5b 的 D 组判据**（现有那份"D10/D11 过"是网络没起来造成的假象，不作数）；〔✅ 已重验，D10/D11/D12 全过，证据见 §四〕
5. **提交**（切法见第二类第 1 条）；〔✅ `2d2ca3f`〕
6. **更正 `D修与5b执行计划.md` §三·五 第 2 条**的错误定性（原写"5b 后自然消失"，实为"5b 后变必然，根因见本档"）。〔✅ 已更正〕

**二、待你拍板的**：**没有了**——

1. ~~提交切法~~ → ✅ **已拍板：合成一笔**（08-13）。5b 四处守卫 + vty 回显 + 本案修法（E-0/E-4/E-5/E-6 + 撤守卫 + cl-test conf）一笔提交；理由 = 5b 的守卫在本案修法落地前跑不通，拆开会留下一个"编译得过但网络起不来"的中间提交。
   〔其余原待拍板项均已在本轮批注中关闭：方案选丙 ✅／三个清单外文件（`bgp_ls.c`、`bgp_vty.c`）动手许可 ✅（"动手"）／改 zhc 的 cl-test conf 10 份 ✅（E-0 的必然连带，你已认可方案丙）／E-6 加不加 ✅ 加、只对引导／A′ ✅ 不做。**当轮已确认无异议。**〕

**三、后续轮次要做 / 交付给别人的**：

| 事项 | 落点 |
|---|---|
| **知会 zhc 累积第 ④ 条**：cl-test 10 份 **+ pm-test 2 份** conf 补 `distribute`（配置行非代码、**非计数项**） | ✅ 已登记 `批5开工计划.md` §七累积区 → 批 6 收尾统一补录进《致zhc-合并结论与知会》 |
| **轮 C 交付说明再补两项清单外文件**：`bgp_ls.c`（本案 E-0，性质=**回退我方 07-18 改动**）、`bgp_vty.c`（本案 E-6，纯提示）——加上批 4 的 `bgp_route.c` 与 8212 决策文档，**共四项** | ✅ 已改进 `执行总纲.md` 步 3 |
| **D（删 expire+keepalive）的新论据** | 轮 4/5 携带项 |
| **批 5 剩下的子批**：5c（场景 B + B1）+ E 组遗留两条半 | `批5开工计划.md` §五（5c 本体）/ §六（验收 E/F/G/H/I 组） |

**四、记档不做 + 触发条件**：见 §3.5 表（四项，每项都写了触发条件与落点）。

### 7.2 一致性与遗留检查报告

**查出并已改的 6 处（在哪 → 什么问题 → 怎么改）**：

1. **§3.3（旧编号）末尾与答疑 10** → 都写"取舍见 §3.5"，而取舍实际在 §3.6 → **死引用**。改：整篇重排后统一为 §3.4「为什么选丙不选甲/乙」，两处指针一并更新。
2. **旧 §3.5 标题"两个满格方案的具体做法"** → 实际写了三个方案（甲/乙/丙）+ E-6 → **过期数字**。改：重排为 §3.2「采纳方案丙的做法」+ §3.1 候选一览，不再用"两个"。
3. **旧 §3.4 与旧 §3.6 末尾** → **D 的三个坏处整段重复了两遍** → 改：只保留一处（§3.5 记档表下方）。
4. **旧 §3.3「E-0 好处 1」** → 写着"`E-0+E-4` 就是满格覆盖…引导的隐身完全由它不 distribute 表达，干净"，而结论已改为"甲依赖 conf 不够稳、选丙" → **前后矛盾（旧说法未同步）**。改：该段并入 §3.1/§3.4，"隐身靠 conf"作为**甲的缺点**出现，不再作为优点。
5. **旧 §3.2 覆盖矩阵漏了方案丙** → **遗留**。改：新版不再用大矩阵（信息已收敛进 §3.1 与 §3.3 行为表），丙的行为单列。
6. **`bgp_fsm.c:2979` → 实为 `:2980`**（`bgp_ls_originate_bgp_link` 调用行）；**`bgp_vty.c:20468/20469` 混用 → 统一为 DEFPY 起始行 `:20467`**；**`no distribute` DEFPY `:20522` → 实为 `:20520`** → **过期行号**，三处已按实查更正。

**外部事实抽查（本轮实查，全部仍成立）**：`bgp_ls.c:975-979` 旁路原文 ✓；`:1090`/`:1210` 两个纯 `enable_distribution` 入口闸 ✓；`:1301` export 入口闸 ✓；`:1310` export 里调 originate_node ✓；`bgpd.c:368` export 唯一触发点 ✓；`bgp_fsm.c:2980` link originate ✓；`bgp_vty.c:20467` / `:20520` 两个 DEFPY ✓；`bgp_ls_withdraw_all()` 存在且含"关开关三件套"的用法 ✓；cl-test 10 份 conf 缺 distribute ✓〔那是**修之前**的状态；落地时已给它们与 pm-test 2 份一并补上〕；backbone 缺的 3 份 = t1/t2/t3 且 0 条 midr 命令 ✓。

**查过没问题的（防"沉默 = 没查"）**：事实表 9 条与正文引用一致（595 条、5 台引导、20 秒、caps=0x0 等数字前后一致）；§二 七条结论无相互冲突；A′ 的"不做"在 §二-2、§3.5、四类清单三处口径一致；D 的"本批不做 + 记进轮 4/5"两处一致；三个清单外文件（`bgp_route.c` 批 4 已有 / `bgp_ls.c` / `bgp_vty.c`）在"后续交付"清单里齐全；答疑区被推翻的两条（原 learn_requester 归因、原"E-3+5b 等价于 E-4+E-1"）均已就地标注作废并指向现行结论；批注答疑区**内容一字未改**，仅补指引。

**表面矛盾（不改结论，加说明即可）**：§二-2 说"修法不能落在 `try_disconnect`"，而 §3.5 又说 A′ 不做——两句不冲突：前者排除的是**公共出口**这个落点，后者排除的是**expire 那一路**这个落点，最终方案两处都没落，落在了更上游（不让引导发）。已在 §二-2 就地加了指引。

**收尾未扩范围**：本轮只做整理与修正，未新增任何需求；E-6 是上一轮批注已批准的内容，不算新增。

---

## 批注答疑区（压缩留痕，每条一行结论；**内容不改**，被推翻处已加指引）

1. expire 看**节点**不看边，拆边是连坐（`teardown_session=true`）。
2. 引导"不发 NLRI"没做到——漏了 BGP-LS 原生 distribute 那条出口（§二-1）。
3. `learn_requester` **不是**入口（只在 MEMBER_LIST_REQ / ANNOUNCE 两处，引导都不发）——**该轮归因已作废**，现行根因见 §二-1。
4. "两点连接后自动交换 NLRI"确实会把引导发出去；但交换是中立管道、堵不了（§二-5），只能堵源头。
5. 引导的 Link/Prefix 也能不发，且对引导无害（骨干链路本就要求不上报／Prefix MIDR 不消费／引导不跑 E-1）。
6. `distribute bgp-fabric-link-state` = BGP-LS 把本机 BGP 拓扑导出成 Node/Link/Prefix 三类 NLRI 的总开关；MIDR 搭顺风车传身份（1185/1187）与链路性能（1186）。
7. conf 不配 distribute 比 E-3 挡得更多（连 `fsm:2980` 那条 Link 也挡），但独独漏 Node——**"E-3+5b 等价于 E-4+E-1"的旧结论已作废**，现行对比见 §3.1 末尾。
8. `enable_distribution` 那段判断原本是 BGP-LS 原生总开关；MIDR 旁路是 `846c62c`（07-18）加的。
9. 现在删 expire+keepalive 不划算，三个理由见 §3.5；本案记进轮 4/5 输入。
10. 恢复 BGP 原生判据（E-0）可行且最干净；唯一硬代价 = cl-test 10 份 conf 必须补 distribute（它们全靠旁路才跑得起来）。〔落地时复扫发现 pm-test 还有 2 份同样没配，实做共补 **12 份**。〕
11. E-1/E-2/E-3/E-4 已全列（§3.1），含 E-3 vs E-4 专表。
12. "守卫层" = 守卫放在被调层（`originate_bgp_node`）还是调用者层（`propagate_self`/`export`）；放调用者层则多一个调用者就多一个洞（5b 正是这么栽的）。
13. E-0+E-4 后引导三个 originate 全部入口 return，MIDR keepalive 也发不出——这正是要的；普通节点不受影响。
14. 关掉 distribute 后引导**照常转发**别人的 NLRI（§二-6），D12 骨干中转不受影响。
15. zhc 的 cl-test 靠旁路才跑得起来（`midr_nds_info` 恒非 NULL）；E-0 **不动他的代码**，只需给他交付的 10 份 conf 各补一行。〔实做 **12 份**，含 pm-test 那 2 份，见答疑 10 的补注。〕
16. 三个方案的具体做法见 §3.2（丙，已采纳）与 §3.4（甲/乙为何被否）。
17. A′ 不做 ✅。
18. "关 distribute 放进 setter"可行 = **E-5**，顺序隐患用 D1 的两件套解决；额外好处是 `bgp_ls.c` 那一刀变成纯回退。
19. `distribute` 命令加提示 = **E-6**，不算大改动，**只对引导提示**（避免告警疲劳），代价是动 `bgp_vty.c`。
