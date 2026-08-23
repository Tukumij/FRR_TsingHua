# 排查专题：退网期撞第二组 RIB 断言，bgpd abort

> 2026-08-23 立（对接轮 4 件④ 台子验收时发现）。**未查完**——触发条件与对方代码缺陷已定位，我方哪一处改动提高了命中率**仍是推测**。
> 相关：记档 **63** 条、问题清单 **#17**（含 08-23 补充段）、决策 `midr-liveness-semantics.md` §6、执行档 `对接第二组/轮4/件④-执行档.md` §5。
> ⚠ 与记档 **56** 是同一个断言，但**机理判断已被本次读码修正**（详见 §3.2），56 的说法以本档为准。

## 1. 问题与现象

群代表 r1 执行 `midr shutdown` 时 bgpd **abort**，被 watchfrr 反复拉起。

```
2026/08/23 10:57:39 BGP: bgpd/bgp_midr_rib.c:512: bgp_midr_rib_process_main():
                         assertion (store->active_identity_count) failed
BGP: Received signal 6 at 1787482659 (si_addr 0x3f200000509, PC 0x74544fd4900b); aborting...
BGP: zlog_signal+0xf9        ... /lib/libfrr.so.0
BGP:     ---- signal ----
BGP: gsignal+0xcb            ... /lib/x86_64-linux-gnu/libc.so.6
BGP: abort+0x12b             ... /lib/x86_64-linux-gnu/libc.so.6
BGP: _zlog_assert_failed+0xed ... /lib/libfrr.so.0
```

⚠ **一个会误导的连带现象**：`backbone-shutdown` 判据里"r1 清 GROUP_REP 位"会**失败**，`show midr self` 显示 `Capabilities: GroupRep`、`Shutdown: no`。这**不是独立 bug，是崩溃的后果**——日志里 `MIDR facts: node 事实更新 rid=10.0.0.111 group=1 caps=0x0` 证明代码确实清了位，是崩溃重启后 conf 重载又把 `midr role group-rep` 设了回来。**别去查角色清位那条路。**

## 2. 怎么复现

### 2.1 稳定复现（2/2）

台子 = 15 节点 midr-backbone，**件④ 二进制**（`a87c25a`），两阶段冷启动（手册 §3 + §3.4 换全套）。

```bash
cd /home/scripts/TsingHua/frr/midr-test/backbone-shutdown
bash run_backbone_shutdown.sh          # 跑到最后一段 [判据 5 另一半] r1 时崩
```

**关键在于脚本前半段的铺垫**，不是那条 `midr shutdown` 本身。脚本在 r1 退网之前依次做了：z1 退网 → 重入 → 再退网 → 配静态多跳会话 → 配双向 MANUAL 边 → 一堆 20/40 秒的等待。执行到 r1 那段时，网里正有大量路由变动在处理。

### 2.2 不复现的对照（0/3）

```bash
# 台子稳态（无其他抖动），单独让 r1 退网再恢复，连做 3 次
for i in 1 2 3; do
  docker exec clab-midr-backbone-r1 vtysh -c "configure terminal" \
      -c "router bgp 65111" -c "midr shutdown"
  sleep 8
  docker exec clab-midr-backbone-r1 grep -c assertion /etc/frr/logs/frr.log
  docker exec clab-midr-backbone-r1 vtysh -c "configure terminal" \
      -c "router bgp 65111" -c "no midr shutdown"
  sleep 20
done
```

3 次全部零崩溃。**所以触发条件 = 退网命令 + 此刻网里有大量路由变动在处理**，缺一不可。

### 2.3 A/B 对照（判断是不是件④ 引入）

| 二进制 | 场景 | 结果 |
|---|---|---|
| 件④（`a87c25a`） | 完整跑 `run_backbone_shutdown.sh` | **2 轮 2 崩**（25/1/1） |
| 件④ | 稳态单独退网 ×3 | 0 崩 |
| **件②（`378652d`）** | 完整跑同一脚本 | **2 轮 0 崩**（26/0/1 全绿） |

对照做法（复现时照抄）：

```bash
cd /home/scripts/TsingHua
git diff HEAD > /tmp/jian4.patch     # 先备份
git stash push -u -m "件④ WIP"
cd frr && make -j$(nproc) bgpd/bgpd   # 编件② 版本
# → 全停强杀 + 换 bgpd + 清日志 + 两阶段冷启动（手册 §3）
# → 等 z1 入群（判据：show midr self 里 ^Group-ID +: [1-9]）
bash midr-test/backbone-shutdown/run_backbone_shutdown.sh
cd /home/scripts/TsingHua && git stash pop
```

⚠ **两个坑**（都实撞过）：
- 脚本跑完**不会恢复 z1**（最后一步让 z1 退网了）。下一轮直接跑会在前置检查 `z1 还没入群` 处退出，**看起来像"跑了且没崩"，实际是空跑**。每轮之间要 `no midr shutdown` + 等 join。
- 等 join 的判据要按实际输出写：`show midr self` 输出是 `Group-ID          : 1`（**冒号前有大量空格**），我第一次写成 `grep -qE "Group-ID *[1-9]"` 匹配不上、空等了 400 秒。

## 3. 原因分析

### 3.1 断言本身在说什么

`frr/bgpd/bgp_midr_rib.c:495-515`（第二组代码）：

```c
for (path = bgp_dest_get_bgp_path_info(dest); path; path = next) {
        next = path->next;
        if (!CHECK_FLAG(path->flags, BGP_PATH_REMOVED))
                continue;
        assert(identity->path_count && store->path_count);
        identity->path_count--;
        store->path_count--;
        assert(bgp_path_info_reap(dest, path));
}
if (!identity->path_count) {                    /* ← 判"现在没有 path" */
        assert(!identity->selected);
        assert(identity->state == MIDR_RIB_IDENTITY_NO_PATH);
        assert(store->active_identity_count);   /* ← 512 行，崩在这 */
        store->active_identity_count--;
}
```

`active_identity_count` = "有活跃 path 的 identity 数"（583 行 `++`，512 行 `--`）。

**关键**：`if (!identity->path_count)` 判的是**"现在没有 path"**，不是**"这次减到 0"**。所以同一个 dest 只要被处理两次、而第二次进来时它本来就已经没有 path（上面的循环一条都没 reap），这个分支**还会再执行一次** `active_identity_count--`。减多了，减穿 0 就断言失败。

**所以根因是重复扣减，不是"某个中间态非法"。**

### 3.2 ⚠ 这修正了记档 56 的原判断

记档 56（件①③ 时立的）把机理写成"**身份已撤、会话未断**这个中间态打破了他们的假设"。按上面的代码读，那句不准确——中间态本身合法，它只是让"同一 dest 被再处理一次"更容易发生。**真正的缺陷是他们没判"这个 identity 是不是本来就已经没 path 了"。**

建议的改法很小（已写进问题清单 #17）：进函数时先记 `had_paths = identity->path_count > 0`，或在循环里记 `reaped > 0`，据此决定要不要扣减。

### 3.3 崩溃现场的时间线（实录）

r1 日志，崩溃前 40 行（已滤掉 PM 噪声）：

```
10:57:39  MIDR 台账：销账 10.99.0.101（原因=ATTACH）        ← 拆挂靠边
10:57:39  MIDR ctrl: removing peer 10.0.0.101/32 (node gone)
10:57:39  MIDR 台账：销账 10.99.0.105（原因=ATTACH）
10:57:39  MIDR ctrl: removing peer 10.0.0.105/32 (node gone)
10:57:39  MIDR 台账：销账 10.99.0.112（原因=SAME_GROUP）
10:57:39  MIDR 边注销：10.0.0.112/32 的本群邻居身份已撤（…停探并不再计入 CL 统计）
10:57:39  MIDR PM I-2: stop probing 10.0.0.112/32 reason=1
10:57:39  MIDR facts: link 撤销上报 (10.0.0.112/32) version=6
10:57:39  MIDR 退网：抑制 I-3 递交（trigger=5，本机已退网）
          …（113 / 122 / 192 三条同形态）…
10:57:39  MIDR facts: node 事实更新 rid=10.0.0.111 group=1 caps=0x0   ← GROUP_REP 位已清
10:57:39  MIDR facts: 已优雅下线，node 上报抑制 (cap-update)
10:57:39  MIDR 挂靠：本机卸任群代表，拆除挂靠会话
10:57:39  MIDR 退网：清空群代表目录 1 条
10:57:39  MIDR 退网：已撤销自身通告，拆除会话 6 条（其中运维手配 0 条）、
                     停探 0 个目标、清空节点表 6 个条目，群号回落 1   ← 编排全部跑完
10:57:39  MIDR 退网：丢弃收到的远端 Link 事实（本机已退网）  ×10       ← 入向路由仍在到达
10:57:39  bgpd/bgp_midr_rib.c:512: assertion failed → abort
```

**读法**：退网编排（撤身份 → 拆 6 条会话 → 清表 → 卸任）在同一秒内全部跑完，随后**入向的 link 事实仍在源源不断到达**（那 10 条"丢弃"日志），说明他们的 RIB 正在处理路由 —— 就在这时撞上断言。

⚠ 注意日志里**没有** `MIDR 会话掉线：… 拆边清账` —— 这证明件④ 新加的掉沿清账**在退网期被守卫挡住了**（`midr_nds_session_note_down()` 开头的 `if (mi->shutdown) return;`），它不是触发源。

## 4. 已排除的三条（别重复查）

| 嫌疑 | 怎么排除的 |
|---|---|
| **件④ 的掉沿清账在退网时被触发** | 加了 `if (mi->shutdown) return;` 守卫后**仍然崩**；且 `mi->shutdown = true` 在 `shutdown_enter` 第一步就置位（`bgp_midr_nds.c:3418`），拆会话在 3461，守卫必然先生效；日志里也确实再没出现过"拆边清账" |
| **`detach_transport` / `cleanup_by_transport` 新加的 reason 形参改变了行为** | 查 `bgp_midr_pm.c` 的 `midr_pm_remove_target()`：reason **只进日志**（`stop probing %pFX reason=%d`），无任何行为分支。记档 49 里"reason=1 配 teardown_session=true 会 peer_delete"那句说的是**调用方同时传了** `teardown_session`，不是 reason 驱动 |
| **删 30s 兜底重发时把 `notify_cl` 的条件放宽了** | 原代码是 `if (is_real_change(reason) && join_phase==IDLE)`，我改成 `if (join_phase==IDLE)`。查实**逻辑等价**：函数里早就有 `if (reason == MIDR_DEBOUNCE_NONE) return;` 早退，而 PERIODIC 这个 reason 已随本批删除，走到那里的只剩 FIRST/STATUS/THRESHOLD，本来就都是真变化 |

## 5. 未验证的主假设（下次从这里接着查）

**假设**：件④ 删掉节点老化（expire）之后，节点表条目不再被 15s 清理 → 稳态下表更大 → 退网时要清理的对象更多 → `detach_node` / link 撤销上报次数更多 → 第二组 RIB 要处理的 dest 更多 → 撞上"同一 dest 被重复处理"的窗口概率上升。

**这只是推测，没有取证。** 最快的证伪/证实办法（按性价比排序）：

1. **数数**（10 分钟，不用改代码）：件②/件④ 两个二进制各跑一次退网，对比日志里这两行的数字——
   - `MIDR 退网：已撤销自身通告，拆除会话 N 条…清空节点表 M 个条目`
   - `MIDR facts: link 撤销上报` 的出现次数
   如果件④ 的 M / 撤销次数明显更大，假设成立；如果一样，假设推翻、要换方向。
2. **拿完整 backtrace**（本次只看到前 4 帧）：让 core dump 落地（`ulimit -c unlimited` + 容器内 `/proc/sys/kernel/core_pattern`），或直接 `gdb -p` 挂上去等崩。**看清是谁调用的 `bgp_midr_rib_process_main`**，就能知道那个"第二次处理"是从哪条路进来的。
3. **在断言前加临时日志**（改第二组代码，只为排查、不提交）：打印 `identity` 的 key、`path_count`、`store->active_identity_count`，看崩的时候是哪个 identity、它被处理了几次。
4. **git 二分**：把件④ 的 patch（`/tmp/…/jian4-full.patch`，1529 行）按逻辑块拆开逐块应用测试。最粗的一刀 = 只应用"删两个定时器"那部分、不应用掉沿清账，看崩不崩。**这条最慢但最确定**。

**还有一个方向别忘了排**：件④ 之后 `midr_rep_candidates()` 不再过滤老条目，rep 目录变大 → REP_LIST 应答条目变多 → join 期的控制流量变大。这与退网崩溃的关联比"节点表变大"更间接，但也在同一因果族里。

## 6. 处置（当前）

**不修、不绕**（2026-08-23 用户拍板）。理由：根因在第二组的计数逻辑，我方任何"让路由处理变稀疏"的规避都是治标，而退网本身是运维正当操作、不该为它设限。

- 机理与建议改法 → 问题清单 **#17 的 08-23 补充段**，等对方修。
- 本地记档 **63** 条。
- **运维口径**：别在网络抖动期敲 `midr shutdown`。
- 对方修完后 → 重跑 `backbone-shutdown`，期望回到 **26/0/1**（件② 基线）。

## 7. 环境与产物（复现时要用）

| 项 | 值 |
|---|---|
| 台子 | 15 节点 `midr-backbone`，两阶段冷启动（手册 §3 + §3.4 换 FRR 全套） |
| 崩溃二进制 | 件④ = `a87c25a`（对照组件② = `378652d`） |
| 崩溃节点 | r1（群代表 + 挂靠边 ×2 + 手配群号 1）；⚠ **z1 退网不崩**（它不是代表、无挂靠边） |
| 日志 | 容器内 `/etc/frr/logs/frr.log`（**append，每轮实验前必清**，否则历史崩溃记录会被当成本轮的） |
| 判据脚本 | `frr/midr-test/backbone-shutdown/run_backbone_shutdown.sh`，r1 那段在文件末尾 `[判据 5 另一半]` |
| 件④ patch 备份 | 会话临时目录（已随会话结束失效）；等效物 = `git diff 378652d a87c25a` |
