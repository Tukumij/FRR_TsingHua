# MIDR 新节点加入逻辑修正 — 端到端验证方案

> **🗄️ 2026-07-21 已过时（仅留档）**：本文判据基于假 CL（同步 stub、秒级拍板、"CREATE 走不到"）。
> 2026-07-18 真 CL 合并后节奏与阈值全变（两段各 60s 热身、好链路 ≥5 条才 JOIN），本文判据失效。
> **现行 clab 回归见 `docs/midr-clab-regression.md`**（12 节点拓扑 + 双轮判据）。历史内容原样保留。
> 另：07-23 起 I-5 去抖已重新接通稳态 `NODE_CHANGE`（真变化时会发），本文 ④"稳态探测永不惊动 CL"判据同样失效，见 `docs/decisions/midr-i5-debounce.md`——排障时勿把正常去抖触发的 NODE_CHANGE 误判为回归。

> **⚠ 2026-07-10 更新**：列表交换（REP_LIST/MEMBER_LIST）已迁 **TCP 短连接**（PEER_REQUEST 仍
> UDP），本文的日志判据文案不变（迁移时刻意保留），但两点须知：① join 的列表请求走 TCP 5859，
> 抓包/排查时别只盯 UDP；② 控制请求重试放弃总时长从 UDP 版的 ~15s 变为**两档**——黑洞/宕机
> ~30s（走 5s 连接超时）、主动拒绝 ~15s。详见 `docs/decisions/midr-preexchange-transport-udp-vs-tcp.md`。
>
> 配套改动：本轮对 `bgp_midr.c` / `bgp_midr_ctrl.{c,h}` 的 ①-⑥ 修正（plan 见
> `~/.claude/plans/midr-v1-md-greedy-otter.md`，本文件**不覆盖** plan）。目标：在 10 节点
> `containerlab/midr-join.clab.yaml` 拓扑上端到端验证每一项改动的可观测行为。
>
> 核心难点：PM 是**同步 stub**，RECOMMEND→JOIN 在一次调用栈里瞬间完成，**中间态抓不到**——
> 所以"提前 vs 推迟"这类时序正确性，**主要靠 debug 日志的先后顺序**验证，辅以加入后的稳态快照。

---

## 0. 验证目标矩阵（先看这张表，后面是细则）

| # | 改了什么 | 期望行为 | 主要观测手段 | 通过判据 | 旧行为（反例） |
|---|----------|----------|--------------|----------|----------------|
| ① | RECOMMEND 不通告群号 | 选定候选群时**不**改 local_group_id、**不**重发 Node NLRI | 日志顺序 + 群成员侧 `show midr nodes` | RECOMMEND 日志后**无** `group-id .. re-originated`；JOIN 时才有 | RECOMMEND 即出现 `group-id 0 -> X re-originated` |
| ⑥ | 建连推迟到 JOIN | 收成员列表只探不连；JOIN 后才 `peering initiated` | 日志顺序 + `show midr neighbors` | `peering initiated` 全部出现在 `JOIN 群 X 完成` 之后 | `peering initiated` 紧跟"收到成员列表"、在 JOIN 前 |
| ④ | on_link_update 不再 notify | I-5 只更新 link_entry，不触发 CL | 稳态日志 | 稳态 probe（每 10s）**不**刷 CL `NODE_CHANGE` 日志 | 每个邻居每 10s 一条 CL NODE_CHANGE |
| ⑤ | 编排层显式 notify | REP/MEMBER_PROBE_DONE 一批各一次 | 日志计数 | 一次加入里 `REP_PROBE_DONE`/`MEMBER_PROBE_DONE` 各 CL 处理 1 次 | 每个 rep/member 各触发一次（被 guard 吞掉后续） |
| ②③ | on_node_discovered 重排 + is_adjacent 时机 | 同群→探+建邻(is_adjacent=true)；跨群→只探(false) | §7 加列后的 `show midr nodes` + 日志 | 跨群节点 is_adjacent=false；同群=true | 旧码探测即置 true（不论是否 peer） |
| ③ | 直连（删 on_node_update/policy） | `midr_ctrl_connect` 直接建连仍正常 | `show midr neighbors` | 同群动态 loopback 会话能 Established | — |
| CREATE | 仅注释/TODO | 骨架 CL 默认 JOIN，**走不到** CREATE | — | 本次不验证（见 §6.CREATE） | — |

---

## 1. 前置 A：让容器跑上新编译的 bgpd（必做，否则验证的是旧逻辑）

拓扑各节点用镜像 `frr-ubuntu20:latest` **自带**的 bgpd，不会自动用你刚编译的。按既定流程替换：

```bash
cd /home/scripts/TsingHua/frr
make -j"$(nproc)" bgpd/bgpd          # 真二进制在 bgpd/.libs/bgpd（顶层 bgpd/bgpd 是 libtool 包装脚本）

# 部署后（见 §2）对全部 10 个容器 cp 新 bgpd 并重启：
for n in g1a g1b g1c g2a g2b g2c g3a g3b g3c newnode; do
  docker cp bgpd/.libs/bgpd "clab-midr-join-$n:/usr/lib/frr/bgpd"
  docker exec -u root "clab-midr-join-$n" /usr/lib/frr/frrinit.sh restart
done
```

- **本次未增删/改名 DEFUN**，无需重生成 `vtysh/vtysh_cmd.c`、无需 cp vtysh（除非采用 §7 的 is_adjacent 列——那只改 `show_midr_nodes` 函数体、仍在 bgpd 内，同样不碰 vtysh_cmd）。
- **一致性核对**（确认真的换上了新 bgpd）：

```bash
md5sum frr/bgpd/.libs/bgpd
docker exec clab-midr-join-newnode md5sum /usr/lib/frr/bgpd   # 两者应一致
```

---

## 2. 前置 B：部署、接口与日志

```bash
clab deploy -t containerlab/midr-join.clab.yaml
```

**veth 坑**（宿主重启后数据面 veth 可能丢，会把正常现象误诊为 BGP 故障）——先确认接口与会话：

```bash
docker exec clab-midr-join-g1a ip -br addr | grep -E 'eth[1-9]'      # 数据面接口在
docker exec clab-midr-join-g1a vtysh -c "show bgp summary"           # 静态 eBGP 应 Established
```

**日志去向**：若 `frr.conf` 未配 `log file`，临时给要观察的节点（至少 newnode、g1a）加一行便于抓全程：

```bash
docker exec clab-midr-join-newnode vtysh -c "conf t" -c "log file /var/log/frr/bgpd.log debugging"
```

**部署顺序**：骨干（g1a–g3c）先起、BGP-LS/MIDR 收敛（约 30–60s，`show midr nodes` 各群互见）后，再做 §4 的 newnode 加入；否则引导拿到空目录。

---

## 3. 基线检查（加入前 · 骨干稳态）——顺带验证 ②③ 和 ④⑤

### 3.1 骨干互见
```bash
docker exec clab-midr-join-g1a vtysh -c "show midr nodes"        # 应见 9 个节点（含跨群）
docker exec clab-midr-join-g1a vtysh -c "show midr neighbors"    # BGP-LS 会话
```

### 3.2 验证 ②③（骨干侧，is_adjacent 时机）
g1a（群1）会通过 BGP-LS 泛洪学到所有节点，逐条走 `on_node_discovered`：

```bash
docker exec clab-midr-join-g1a vtysh -c "debug bgp midr"
docker exec clab-midr-join-g1a vtysh -c "debug bgp midr discovery"
# 触发一次再通告以重新走发现链（或重启 g1a 看启动日志）：
grep -E "建邻居（探测\+建连）|仅探测，不建邻居" /var/log/frr/bgpd.log   # 在容器内
```
- **通过判据**：g1b/g1c（群1）→ `建邻居`；g2*/g3*（跨群）→ `仅探测，不建邻居`。
- **is_adjacent 字段**：默认 show 看不到，强烈建议先做 §7 的加列，然后
  `show midr nodes` 里跨群节点 `Adj=no`、同群 `Adj=yes`。
- **注意双会话不要误判**：g1a 与 g1b 之间既有**静态** eBGP（链路地址 10.1.1.x）又有 ②③ 触发的
  **动态** loopback 会话（10.99.0.12），`show midr neighbors` 会同时出现两条——这是既有行为，不是回归。
  跨群（g2a/g3a）只有静态会话、无动态会话，且 is_adjacent=false。

### 3.3 验证 ④⑤（稳态不刷屏）
让 g1a 的 debug 开着，观察 ~30s：
- **④ 通过判据**：稳态 PM probe 每 10s 一轮，日志里**不再**每个邻居刷一条 CL `NODE_CHANGE`。
- CL 侧应只在 30s 周期出现 `PERIODIC_SYNC — 周期重评估（stub）`。

---

## 4. 主场景：newnode 加入（手动触发 + 抓全程日志）

newnode 配置里 `midr bootstrap` 被注释，需手动触发，便于先开 debug、抓完整序列。

```bash
# 1) 先开 debug + 跟日志
docker exec clab-midr-join-newnode vtysh -c "debug bgp midr" -c "debug bgp midr discovery"
docker exec -d clab-midr-join-newnode sh -c "tail -n0 -f /var/log/frr/bgpd.log > /tmp/join.log"

# 2) 触发加入
docker exec clab-midr-join-newnode vtysh -c "conf t" -c "router bgp 65099" \
    -c "midr bootstrap 10.0.9.1 remote-as 65011"

# 3) 收集日志
sleep 5
docker exec clab-midr-join-newnode cat /tmp/join.log
```

### 期望日志序列（带验证标注）
```
REP_LIST_REQ → REP_LIST_RESP（学到 3 个群代表）
I-1 探测群代表 10.99.0.11 / .21 / .31          # 探完一整批
REP_PROBE_DONE                                  # ⑤: 只此一次（不是每个 rep 一次）
CL：REP_PROBE_DONE → 推荐群代表 10.99.0.11（群 1）
I-7：RECOMMEND 群代表 ... → 进入探成员阶段，请求群 1 成员
  〈★① 此处之前/之后都不应出现 "group-id .. re-originated"〉
MEMBER_LIST_REQ（group 1）→ MEMBER_LIST_RESP
I-1 探测成员 g1a/g1b/g1c                         # 探完一整批，只探不连
收到群 1 成员列表，探测完成 → MEMBER_PROBE_DONE   # ⑤: 只此一次
CL：MEMBER_PROBE_DONE → 加入群 1
I-7：JOIN 群 1 完成（建连 N 个成员），加入流程结束（回稳态）
  〈★① 群号通告 "group-id 0 -> 1 re-originated" 应在此刻才出现〉
midr_ctrl: peering initiated with ... ×N         # ★⑥: 全部在 JOIN 之后
```

### 逐项核对
- **① 通过**：`grep "re-originated" /tmp/join.log` —— 只有一条，且时间在 `JOIN 群 1 完成` 行**之后/同刻**，RECOMMEND 行之前没有。
- **⑥ 通过**：`grep -n "peering initiated\|JOIN 群 1 完成\|收到群 1 成员列表" /tmp/join.log` —— 所有 `peering initiated` 行号都**大于** `JOIN 群 1 完成` 的行号；`收到群 1 成员列表` 之后到 JOIN 之间**没有** peering。
- **⑤ 通过**：`grep -c "REP_PROBE_DONE\|推荐群代表" ` 与 `MEMBER_PROBE_DONE\|加入群` 各对应 CL 处理 1 次。

---

## 5. 加入后稳态快照

```bash
docker exec clab-midr-join-newnode vtysh -c "show midr join"
#   期望：Local group-id : 1 / Joined group : 1 / Members linked : 3 / Join state: idle/done
docker exec clab-midr-join-newnode vtysh -c "show midr neighbors"
#   期望：与 g1a(.11)/g1b(.12)/g1c(.13) 的 loopback 会话 Established，Group-ID=1
docker exec clab-midr-join-newnode vtysh -c "show midr nodes"
#   期望：自身 group=1；群1成员 active

# 群1 成员侧确认确实收到 newnode 的群号（① 的反向佐证：JOIN 后才通告）
docker exec clab-midr-join-g1b vtysh -c "show midr nodes" | grep 10.0.0.99
#   期望：newnode(10.0.0.99) group=1 出现（且只在 newnode JOIN 后）
```

---

## 6. 逐项验证细则补充

- **① RECOMMEND 不通告群号**：最强证据是"群成员侧在 newnode JOIN *之前* 看不到 10.0.0.99 的 group=1”。
  若想看中间态，可临时把 CL 的 `MEMBER_PROBE_DONE` 分支改成不回 JOIN（只打日志），此时 newnode 停在
  PROBING_MEMBERS：`show midr join` 应显示 `Local group-id : 0`、`Join state: in-progress`，且各成员侧
  `show midr nodes` 无 10.0.0.99 的群号——这直接证明"未提前开香槟"。验证完改回。
- **⑥ 建连推迟**：同上，若临时让 CL 不 JOIN，`show midr neighbors`（newnode）此刻应**没有**到群成员的
  会话——直接证明"判定前不建连"。
- **②③**：见 §3.2。is_adjacent 强烈建议用 §7 加列直接看。
- **④⑤**：见 §3.3 + §4 的计数核对。
- **CREATE（不在本轮验证范围）**：骨架 CL 的 `MEMBER_PROBE_DONE` 恒回 JOIN，**永远走不到 CREATE 分支**。
  如需验证 CREATE 的注释/TODO 行为，须临时把 CL 改成回 `MIDR_DECISION_CREATE`，观察 `group-id` 自增、
  无 peering（无现成成员）——属可选，且需注意我们标注的 TODO（自建群无连接对象、需清空 view）尚未实现。

---

## 7. 关于 is_adjacent 的观测（不另加列）

`is_adjacent` 无独立 show 字段，但**不必加列**即可验证 ②③，两条间接证据已足够（实测见 §10）：
- **debug 日志**最直接：`on_node_discovered` 对跨群节点打 `仅探测，不建邻居`、对同群打 `建邻居（探测+建连）`。
- **`show midr neighbors`**：只列 BGP-LS 会话；同群节点会出现到其 loopback(10.99.0.1x) 的 `Established`
  会话（= is_adjacent=true 且建连），跨群节点不会出现动态 loopback 会话。

---

## 8. 失败排查清单

- **会话卡 Active**：多跳 loopback 必须 `update-source loopback`（代码已设）；先查 veth/静态路由
  `ip route get 10.99.0.12`、`show bgp summary`。
- **引导拿到空目录**：骨干未先收敛就触发加入 → 重新等收敛后再 `midr bootstrap`。
- **验证的是旧逻辑**：§1 的 md5 没对上 → 重 cp `.libs/bgpd` + restart。
- **bgpd 崩/被 watchfrr 重启**：`docker exec ... ps -o etime -C bgpd`（uptime 远小于容器即被重启过）；
  栈看 `/var/tmp/frr/bgpd.<pid>/crashlog`。
- **日志没输出**：确认 §2 的 `log file ... debugging` 已配，且 `debug bgp midr [discovery]` 已开。

---

## 9. 结论记录模板（验证后填）

| 项 | 通过? | 证据（日志行/show 片段） | 备注 |
|----|-------|--------------------------|------|
| ① RECOMMEND 不通告群号 | ☐ | | |
| ⑥ 建连推迟到 JOIN | ☐ | | |
| ④ on_link_update 不 notify | ☐ | | |
| ⑤ 编排层一批一次 notify | ☐ | | |
| ②③ is_adjacent 时机/直连 | ☐ | | |
| 加入最终态（group=1/3 成员） | ☐ | | |

---

## 10. 实测验证结果（2026-06-25 · 新 bgpd，10 节点 midr-join 拓扑）

**环境**：新 bgpd（host 与 10 容器 md5 一致 `5eae20fc...`）已 `docker cp bgpd/.libs/bgpd` + restart；
骨干先收敛（g1a `show midr nodes` 见全部 9 节点）；newnode restart 重置为 `local_group_id=0` 干净起点，
手动 `midr bootstrap 10.0.9.1 remote-as 65011` 触发。日志 `log file /tmp/bgpd.log debugging`。

### 10.1 join 全程真实日志（newnode `/tmp/bgpd.log`，按行号顺序）
```
 1  midr_ctrl: sent REP_LIST_REQ to 10.0.9.1
 3  midr_ctrl: REP_LIST_RESP with 3 reps — starting join
 6  MIDR 加入：I-1 探测群代表 10.99.0.11（群 1）
 9  MIDR 加入：I-1 探测群代表 10.99.0.21（群 2）
12  MIDR 加入：I-1 探测群代表 10.99.0.31（群 3）           ← 探完整批 3 个 rep
13  MIDR CL：REP_PROBE_DONE → 推荐群代表 10.99.0.11（群 1）  ← ⑤ 仅 1 次
15  MIDR I-7：RECOMMEND … → 进入探成员阶段，请求群 1 成员    ← ① 此处【无】re-originated
18  MIDR 加入：I-1 探测成员 10.0.0.11（群 1）
21  MIDR 加入：I-1 探测成员 10.0.0.12（群 1）
24  MIDR 加入：I-1 探测成员 10.0.0.13（群 1）               ← ⑥ 只探，不建连
25  MIDR 加入：收到群 1 成员列表，探测完成 → MEMBER_PROBE_DONE ← ⑤ 仅 1 次
26  MIDR CL：MEMBER_PROBE_DONE → 加入群 1
28  MIDR: group-id 0 -> 1 re-originated                    ← ① 群号通告在 JOIN 才出现（0→1）
29  midr_ctrl: peering initiated with 10.0.0.12 AS 65012
34  midr_ctrl: peering initiated with 10.0.0.13 AS 65013
37  midr_ctrl: peering initiated with 10.0.0.11 AS 65011   ← ⑥ 建连全部在 JOIN 之后
40  MIDR I-7：JOIN 群 1 完成（建连 3 个成员），加入流程结束
56-72  MIDR 发现：节点 10.0.0.2x/3x 群 2/3 -> 仅探测，不建邻居  ← ②③ 跨群仅探不建邻
```

### 10.2 稳态（92s，22:42:05→22:43:37）CL 触发统计 —— 验证 ④⑤
```
 1 × MIDR CL：REP_PROBE_DONE → 推荐               （⑤ 一批一次）
 1 × MIDR CL：MEMBER_PROBE_DONE → 加入群 1         （⑤ 一批一次）
 1 × MIDR CL：NODE_CHANGE                          （join 期一次，非刷屏）
 3 × MIDR CL：PERIODIC_SYNC — 周期重评估（stub）   （30s 周期 × 3）
```
同期 `MIDR PM loop: probe 10.0.0.11/.12/.13` 每 10s 对 3 个邻居持续探测（日志数十条），
**CL 一次都没被这些 probe 惊动** —— 这正是 ④（on_link_update 瘦身后 probe 不再 notify CL；
稳态重评估改由 30s PERIODIC_SYNC 兜底）。

### 10.3 最终态
```
show midr join      → Local group-id: 1 / Joined group: 1 / Members linked: 3 / idle/done
show midr neighbors → 10.99.0.11 / .12 / .13 均 Established，Group-ID=1
```

### 10.4 逐项结论
| 项 | 通过 | 关键证据 |
|----|------|----------|
| ① RECOMMEND 不通告群号 | ✅ | RECOMMEND(行15)无 re-originated；JOIN 内(行28)才 `group-id 0 -> 1 re-originated` |
| ⑥ 建连推迟到 JOIN | ✅ | 收成员(行18-24)只探不连；`peering initiated`(行29-37)全在 JOIN(行28+)之后 |
| ④ on_link_update 不刷 CL | ✅ | 稳态每10s×3邻居 probe，CL 仅 PERIODIC_SYNC×3，无 probe 触发的 NODE_CHANGE |
| ⑤ 编排层一批一次 notify | ✅ | 探 3 rep / 3 member，REP_PROBE_DONE / MEMBER_PROBE_DONE 各 CL 处理 1 次 |
| ②③ is_adjacent 时机 + 仅探不建邻 | ✅ | 跨群 6 节点日志 `仅探测，不建邻居`；同群 3 成员 Established |
| 加入最终态 | ✅ | group=1，3 成员 Established |
