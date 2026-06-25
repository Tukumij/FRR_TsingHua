# BGP-LS Link/Node NLRI 与 TLV 1186 origination 排查记录

> 临时排查材料（讨论用，可删，不进 git）。供另开会话继续追根因时作输入——**自包含**，所有结论附文件:行号，可逐条复核。
>
> **【2026-06-25 已复测定论 / 本文档结论已被推翻】** 干净环境复测（`clab redeploy` 重建数据面后）确认：**1186 Link NLRI origination 端到端完全跑通**——g1a 发出、对端 g2a 收到 6 条 g1a 发起的 Link NLRI，json 里都带 `midrLinkPerf{delayUs,lossRate,bwScore}`。下面 §3/§4 的"RIB 无 Link NLRI""BGP-LS 不交换 NLRI""show midr nodes 走 UDP 填的"全是**误诊**：根因是当时笔记本重启后 containerlab 的 eth1~eth4 veth 数据链路没重建（只 `frrinit restart` 不够），所有 BGP-LS 会话卡 `Active`，RIB 里连对端 Node NLRI 都没有。**下文仅留档备查，结论以本注为准。**
>
> 一句话现状（原文，已过时）：~~TLV 1186 的 E-1 origination 代码路径是接通的、会执行；但下午实测各节点 BGP-LS RIB 里没有任何 Link NLRI，1186 端到端是否真发出尚未在干净收敛态确认。~~

---

## 1. 背景 / 要核实什么

主文档 `MIDR说明与对接v1.md` 的 §8 待办与 §2.3/§7.5 写：

> “E-1 的 TLV 1186 Link NLRI origination 未接通（死代码）。”

这句源自 `CLAUDE.md`。本次要核实：**这句准不准？1186 到底有没有端到端发出？**

---

## 2. 代码侧已验证事实（静态分析，与运行时无关）

### 2.1 E-1 调用链（发送方）

```
PM 探测定时器 midr_pm_probe_timer (bgp_midr_pm.c:76,97)
  └─(或 midr_pm_add_target, bgp_midr_pm.c:51)
      → midr_nds_on_link_update          bgp_midr.c:567   （内部无条件调 E-1）
          → midr_e1_write_to_bgpls       bgp_midr.c:597 / 定义 :535
              → midr_tlv_set_link_perf    bgp_midr.c:551   （填 delay/loss/bw/seqno + 置 1186 present 位）
              → bgp_ls_originate_bgp_link bgp_midr.c:556   （★返回值未接收）
```

- `midr_e1_write_to_bgpls` **确实被调用**（`bgp_midr.c:597`，在 `midr_nds_on_link_update` 里，无条件）。所以它**不是孤立死代码**。
- 但 `bgp_ls_originate_bgp_link` 的返回值在 `:556` **没有被检查**——故紧随其后的 `MIDR E-1: exported TLV 1186 ...` 日志（`bgp_midr.c:559`）**即使 origination 失败返回 -1 也会打**。⇒ **这条日志不能当作成功证据。**

### 2.2 `bgp_ls_originate_bgp_link`（真实实现，非 stub）

`bgp_ls.c:1076`。构造 Link NLRI（local/remote node descriptor + link descriptor），末尾 `bgp_ls_update(bgp, nlri, ls_attr)`（`bgp_ls.c:1170`）把**带 1186 的 ls_attr 原样传下去**。前置条件（任一不满足则不产生/不发 NLRI）：

- `bgp->ls_info->enable_distribution`（`:1086`，需配 `distribute bgp-fabric-link-state`）；
- 有 local link-id 或可解析接口 `ifp`（`:1102`，否则报 `BGP-LS: Cannot originate BGP link NLRI ... missing local link-id and interface` 返回 -1）——**多跳 loopback 对等最可能撞这条**；
- E-1 侧还要求有 Established 且 `remote_id` 匹配该节点的 BGP peer（`midr_node_established_peer`, `bgp_midr.c:540`，否则打 `no established peer ... skipping` 跳过）。

### 2.3 1186 的 wire 编解码（齐全）

- 编码 `bgp_ls_nlri.c:2895-2902`：present 位置位时写 TLV type `0x04A2`(=1186) + delay(4) + loss(4) + bw_score(4) + seqno(8)。
- 解析 `parse_midr_link_perf` `bgp_ls_nlri.c:4495`：解码进 attr 字段并置 present 位；**成功时不打任何日志**（只有长度错/重复才 `flog_warn`）。
- **接收侧没有 MIDR 钩子**（不像 Node NLRI 在 `bgp_ls.c:777` 有 `midr_nds_on_node_nlri`）。⇒ 收到 1186 时不会有任何 MIDR 日志。

### 2.4 show 显示

- `show bgp link-state link-state **json**`：含 `midrLinkPerf {delayUs, lossRate, bwScore}`（`bgp_ls_nlri.c:6037-6040`）、`midrGroupId`(:6031)、`midrNodeCap`(:6047)。
- **纯文本**：只打 `MIDR Group-ID`(:6366) / `MIDR Caps`(:6380) 这些**节点**属性，**不打链路 perf**。⇒ 核 1186 必须用 `json`。

---

## 3. 运行时实测（10 节点 midr-join 拓扑）

> ⚠️ **证据时序不统一（重要）**：`Originated BGP Link NLRI` 这条日志来自**上午**一次运行；下面的 RIB dump 是**下午**的——笔记本上午后关机，约 14:00 重新开机并重跑了 `cp` 新二进制 + `frrinit.sh restart`，但 **`debug bgp linkstate` / `debug bgp midr` 未手动重开**（debug 标志不跨重启持久化），且 newnode 的 join 是否已重新触发/收敛**未确认**。故下午的 RIB 快照**可能未收敛 / 不完整**（旧日志若被清也看不到）。结论需在干净收敛态复测。

- g1a / g2a 容器内 `bgpd` 均为**新版**（`strings /usr/lib/frr/bgpd | grep -c midrLinkPerf` = 1）。
- （下午）g1a `show bgp link-state link-state`：**仅 1 条路由** = 自身 Node NLRI（`[V][B][I0x0][N[c65011][q10.0.0.11]]`，json 里带 `midrGroupId`/`midrNodeCap`），**零 Link NLRI**。
- （下午）g2a 同样**仅自身 Node NLRI**（`q10.0.0.21`），**没有 g1a 的任何条目**。两边 RIB 的 json 里都**查不到 `midrLinkPerf`**。
- （下午）g1a `show bgp link-state link-state summary` 空。
- （上午）g1a 曾打印 `BGP-LS: Originated BGP Link NLRI: Local AS ...`（按 §2.1，**仅说明 E-1 路径执行过，不证明** Link NLRI 持久化进 RIB 或被通告）。

---

## 4. 结论（⚠️ 已被 2026-06-25 复测推翻，仅留档）

> 以下 4 条均建立在"数据面缺失的坏部署"上，复测后已纠正，正确结论见文档顶部注。

1. **“死代码”说法不准确**：✅ 这条方向对——E-1 路径会被执行，且复测确认真正发出并传播。
2. ~~下午 RIB 快照里 g1a 没有任何 Link NLRI~~ → **误诊**：因 BGP-LS 会话全 `Active`（数据面 veth 没重建），RIB 里连对端 Node NLRI 都没有。redeploy 后 g1a/g2a 互见 40 条 Link NLRI、带 `midrLinkPerf`。
3. ~~BGP-LS 节点间不交换 NLRI / show midr nodes 走 UDP 填~~ → **错**：节点表代码上只有两个写入点（`bgp_midr.c:241` 收 BGP-LS Node NLRI、`:345` 本地自条目），UDP 只填 `rep_dir`，**从不碰节点表**。show midr nodes 学到对端 = BGP-LS Node NLRI；坏部署时会话不通才学不到。MIDR 节点发现**依赖** BGP-LS Node NLRI（用的是 Node 而非 Link NLRI；1186 是 Link，二者别混）。
4. 对主文档：原"未接通 / 死代码"**措辞错误**，已据复测改为"已接通并实测传播；待办是编码口径对齐 spec(§7.5(2)) + PM 真实指标"。

---

## 5. 待查根因 / 复测（下个会话方向）

1. **先复测（前提）**：干净收敛态——先把 g1a..g3c 起好、确认 BGP-LS 邻接，再起/触发 newnode join；在 g1a 手动 `debug bgp linkstate` + `debug bgp midr`；然后查 g1a/g2a 的 `show bgp link-state link-state json`，确认 Link NLRI / `midrLinkPerf` 到底有没有。盯日志区分：
   - `Cannot originate BGP link NLRI ... missing local link-id and interface`（`bgp_ls.c:1103`）= 卡前置条件、没发出；
   - `Originated BGP Link NLRI`（`bgp_ls.c:1178`）= originate 调用返回 0。
2. **为何 BGP-LS 节点间不交换 NLRI**：link-state 地址族邻接是否真 Established / `activate`？`distribute bgp-fabric-link-state` 配了没？为什么 g1a 连对端的 Node NLRI 都没学到？
3. **Link NLRI 为何不进 g1a 自身 RIB**：是否卡 `bgp_ls.c:1102` 的 link-id（多跳 loopback 无直连接口 `ifp`、也没配 `PEER_FLAG_LS_LOCAL_LINK_ID`）？还是 `bgp_ls_update` 没把它推进可通告的 RIB？
4. **编码口径**（即便发出也要先统一）：本实现把 delay/loss/bw 全塞进自定义 1186（`bgp_ls_nlri.c:2894-2902`），而组内 spec 是 delay→1114 / loss→1117 / bw→1186（主文档 §7.5(2)）。接通 E-1 前需统一。

---

## 6. 文件:行号速查

| 主题 | 位置 |
|------|------|
| E-1 写 BGP-LS（定义 / 调用点） | `bgp_midr.c:535` / `bgp_midr.c:597` |
| E-1 内 originate 调用（返回值未接收） | `bgp_midr.c:556` |
| “exported TLV 1186” 误导日志 | `bgp_midr.c:559` |
| `midr_node_established_peer`（前置：Established 对端） | `bgp_midr.c:540` |
| `midr_nds_on_link_update`（I-5 入口） | `bgp_midr.c:567` |
| PM 假指标 + 探测定时器 | `bgp_midr_pm.c:26 / 76 / 97` |
| `bgp_ls_originate_bgp_link` 实现 | `bgp_ls.c:1076` |
| 前置：enable_distribution / link-id 检查 | `bgp_ls.c:1086 / 1102` |
| originate 成功/失败日志 | `bgp_ls.c:1178 / 1103` |
| `bgp_ls_update`（把 attr 传下去） | `bgp_ls.c:1170` |
| 1186 wire 编码 | `bgp_ls_nlri.c:2895-2902` |
| 1186 解析（成功不打日志） | `bgp_ls_nlri.c:4495` |
| show json 显示 midrLinkPerf | `bgp_ls_nlri.c:6037-6040` |
| show 纯文本只显示 Group-ID/Caps | `bgp_ls_nlri.c:6366 / 6380` |
| Node NLRI 收包钩子（对比：Link 无钩子） | `bgp_ls.c:777` |
