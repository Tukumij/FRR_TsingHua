# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## 仓库概述

本仓库是 **FRR（Free Range Routing）的 fork**（`frr/` 内为 `frr version 10.7.0-dev`），是一个**独立的 git 仓库**（remote: `Tukumij/FRR_TsingHua`），与父目录 `/home/scripts` 的脚本集合相互隔离。

自研重点是在 BGP 守护进程 `bgpd` 中、基于 BGP-LS（RFC 9552）实现一个名为 **MIDR** 的特性（清华项目）。

顶层结构：

- `frr/` —— FRR 源码及本项目改动（核心在 `frr/bgpd/`）
- `containerlab/` —— 测试拓扑（**15 节点 midr-backbone = 当前回归基线**；3 路由器基础拓扑；12 节点 midr-join 已作废）
- `MIDR说明与对接v1.md` —— MIDR 主文档（架构/流程/§8 待办清单，持续维护）
- `docs/` —— 决策记录（`decisions/`）、运行手册、对接文档
- `Other/` —— 队友维护的权威接口文档（以 `接口设计文档v1_fixed.md` 为准）

## 构建

走 FRR 标准 autotools，在 `frr/` 目录下：

```bash
./bootstrap.sh && ./configure … && make        # 首次
make -j$(nproc) bgpd/bgpd                        # 仅重建 bgpd（真二进制在 bgpd/.libs/bgpd）
```

- **新增或改动 `bgpd/*.c`、`bgpd/*.h` 必须同步登记进 `bgpd/subdir.am`**（SOURCES 与 HEADERS 两处），改完直接 `make`。
- 动了 `DEFUN`/`DEFPY`/`ALIAS`/`install_element` 时**必须全量 make**（否则 vtysh 命令表不重生成）。判断：`git diff -- bgpd/ | grep -E "DEFUN|DEFPY|ALIAS|install_element"`。
- 部署到 clab 时**永远拷 bgpd + vtysh 两个**，别按"改没改 CLI"判断——漏拷时 bgpd 与 BGP 会话都正常，**只有 MIDR 配置静默没灌上**，极难查（07-21 实踩）。

## 架构

### 基础层：BGP-LS（RFC 9552）

非本项目原创，是 MIDR 依赖的承载层（作者 Carmine Scarpitta）。

- 文件：`frr/bgpd/bgp_ls.{c,h}`、`bgp_ls_nlri.{c,h}`、`bgp_ls_ted.{c,h}`
- 新增地址族 `AFI_BGP_LS=4` / `SAFI_BGP_LS=8`（定义于 `frr/lib/zebra.h`），CLI 形式 `address-family link-state link-state`
- 每实例状态挂 `bgp->ls_info`（`struct bgp_ls`）：NLRI/属性哈希、TED。**MIDR 状态不在此处**。

### 核心层：MIDR（本项目主体）

MIDR 状态挂在 **`bgp->midr_nds_info`**（`struct bgp_midr_nds`，定义于 `bgp_midr_nds.h`），与 `ls_info` 平级。设计遵循 **NDS / PM / CL 三模块**的接口划分；拓扑情报的对外出口是第二组接口（件② 起我方不再自建 BGP-LS 通告线）。

| 模块 | 文件 | 职责 |
|---|---|---|
| **NDS 核心** | `bgp_midr_nds.{c,h}` | 邻居发现与选择。持有 `global_view`（节点表 hash + 链路 + 群组映射）、本地身份、会话台账、periodic_sync 定时器（keepalive/expire 已随件④ 删除，条目生死归第二组回调） |
| **PM 性能测量** | `bgp_midr_pm.{c,h}` | 真实 UDP 探测、EWMA RTT / 滑窗丢包 / 带宽分数，经 I-5 回灌 |
| **CL 节点分群** | `bgp_midr_cl.{c,h}` | 聚类决策（选代表 / 入群 / 留群），经 I-3 收视图、I-7 下决策 |
| **控制层** | `bgp_midr_ctrl.{c,h}` + `bgp_midr_ctrl_tcp.c` | 端口 5859 双传输：UDP 承载 PEER_REQUEST，TCP 短连接承载列表交换；按事件建/拆 overlay 会话 |
| **上报线** | `bgp_midr_nds_facts.{c,h}` | 对接第二组的 node/link 事实表（带 version 与墓碑），轮 4 前经 `bgp_midr_group2_shim.c` 打桩 |
| **VTY** | `bgp_midr_nds_vty.{c,h}` | 全部 `midr` / `show midr` 命令 |
| **持久化** | `bgp_midr_store.{c,h}` | SQLite bootstrap 种子表（重启自举），复用 libfrr 打开的 bgpd.db，无 sqlite 时空宏降级 |

**8W. ASN 测量工具箱**（队友 wlk 交付，非主链）—— 命名空间 `midr_*`（**非** `bgp_midr_*`），文件 `midr_ip2asn` / `midr_tier1` / `midr_trace_*` / `midr_tier1_vty` + `bgp_midr.h`。不挂 `midr_nds_info`、不进任何 I-x 接口、除 CLI 外无人调用，**改主链不必顾及它**。⚠ 异步 traceroute 需 glibc ≥ 2.34，本项目环境（Ubuntu 20.04）全部降级为 unsupported，**别把 `midr traceroute` 调参命令写进 clab 的 frr.conf**（灌配置会失败）。详见主文档 §8W。

### 内部/外部接口

- I-1/I-2：NDS→PM，启停探测（`midr_pm_add_target/remove_target`）
- I-3：NDS→CL，全局视图递交（`midr_nds_notify_cl`）
- I-5：PM→NDS，链路状态回灌（`midr_nds_on_link_update`，带去抖门控）
- I-7：CL→NDS，分群决策（`midr_nds_on_cluster_decision`）
- ~~E-1：NDS→BGP-LS，指标 TLV 编码写入~~ → **件②（轮 4）退役**：链路指标改经 `midr_nds_report_link()` 交第二组 `midr_topology_link_upsert()` 编码

### 关键挂接点（理解数据流必读；行号会漂，以函数名为准）

- `bgp_midr_nds.c` 文件末尾 `midr_nds_remote_*` 四回调 —— **收包入口**（第二组远端视图进节点表；件② 起是唯一数据源）
- `bgp_midr_nds_facts.c` 的 `midr_nds_report_node()` / `report_link()` —— **上报出口**（交第二组 upsert/withdraw）
- `bgpd.c:3938` / `:4760` —— `bgp_midr_nds_init()` / `bgp_midr_nds_finish()`
- `bgpd.c:9386` —— `bgp_midr_nds_vty_init()` 注册 CLI

### ~~MIDR 自定义 TLV（1185/1186/1187/1188）~~ → 件②（轮 4）整体退役

我方自有的 BGP-LS 通告线已删净：四个 TLV 的字段/宏/present 位、wire 编解码、两处渲染、`bgp_midr_tlv.{c,h}` 全部移除，overlay 会话改只载 **(4,9) MIDR-LS**（激活在 `bgp_midr_ctrl.c` 的整形 helper 里，**无 conf 命令**）。拓扑情报的编码与传播归第二组。

`bgp_ls_nlri.h` 里只留 `MIDR_CAP_*` 能力位（与 TLV 无关，`midr_nds_is_bootstrap` 等在用）。查身份报没报出去 → `show midr group2`；查第二组视图 → `show midr group2-remote`。

### 现状与红线

主链路已真实化运行（NDS 节点表、收发包、PM 真实探测、CL 双段决策）。**仍为 stub**：CL 的 CAPABILITY_UPDATE / NODE_CHANGE 分支、SPLIT/换届。

⚠ **活性语义（件④ 起）**：节点条目的生死由第二组的 `remote_node_withdraw` 回调决定，我方**没有任何 `now - last_update` 老化判死**（`last_update` 是纯观测量，别拿它写过滤）。MIDR 会话掉出 Established 即当场拆边清账；同群边由 `periodic_sync` 的补边兜底扫描重建，**锚点边没有兜底**（归 CL，记档 48）。

写代码前必读的三条规矩：

1. **改 MIDR 前先读 `Other/接口设计文档v1_fixed.md`（组内权威）与 `MIDR说明与对接v1.md`**，避免与未落地的接口约定冲突。
2. **日志文案一字不动**——测试脚本直接 grep 日志串，改一个字判据静默失效。**新写日志先看 `bgp_midr_nds.h` 顶部宏注释判档**（err/warn/info/debug 四档判据 + 两个 debug 频道的分工）。
3. **`midr` 命令只置状态，动作交事件 / 收敛机器 / `bgp_config_end`**（配置期抑制 + `config_end` 回调那张表）。新写命令照此放。
4. 新函数命名用 `midr_nds_<层>_` 前缀（DEFUN 除外，旧函数不批量改）。
5. ⚠ FRR wart：raw `stream_put()` 对 expandable stream **不会真正扩容**（CHECK_SIZE 先截断），整块写入须精确预分配或显式 `stream_resize_inplace`。

## 测试 / 运行验证

**15 节点骨干台子 = 当前唯一回归基线**（2026-08-21 拍板）：`containerlab/midr-backbone.clab.yaml` + `configs-backbone/`——真多跳（t1–t3 过境不跑 MIDR）+ 真分离（静态邻居走链路地址不载 LS、overlay 走 transport 载 LS）+ 骨干边天然 MANUAL。**跑法、启动顺序、对照实验方法学见 `docs/midr-backbone运行手册.md`**。两条最容易翻车的：

- ⚠ **启动顺序必须 `t → b → r → m → z`**，用 `sort` 会把 member 排在 rep 前面 → 成员先起 → CREATE + 自任代表、视图畸形（**与代码无关，旧码同样中招，别当 bug 查**）。
- ⚠ **换代码做对照必须"全停 → 确认零存活 → 清日志 → 冷启动"**，滚动 restart 时先重启的节点会从没重启的老状态节点学到过期身份，整轮作废。

判据脚本：`frr/midr-test/backbone-discovery/`（发现链 18 条）、`backbone-shutdown/`（退网）、`backbone-group2/`（第二组接口双源对账）。

**netns 快速回归**（不依赖 containerlab）：`frr/midr-test/` 的 cl-test（join/CL 全链）与 pm-test（弱网 PM 指标），跑法见 `docs/midr-test运行手册.md`。⚠ **跑前必须 `systemctl stop frr`**：宿主常驻 FRR 的 zebra/socket 会穿透 netns 毁掉测试（症状 = TCP 通但 BGP 会话全灭）。⚠ cl-test 是星形两跳 + 静态会话载 LS 的**旧形态**，跨"多跳/真分离"的结论不能只靠它。

**配置约定**（配节点时照着来，见 `containerlab/部署手册.md` §7）：① 凡参与 MIDR 的节点都必须配 `midr bootstrap`，哪怕已静态配了 `midr group-id`；② 静态会话只用链路地址、不激活 LS，overlay 走 transport（件② 起 conf 里**不再有** `address-family link-state` 块，(4,9) 由代码激活）。

〔已作废：12 节点 midr-join 拓扑与 `docs/midr-clab-regression.md`，判据设计留作历史。〕

## 设计决策记录

`docs/decisions/` 一决策一文件（含候选方案、选择与理由）。下面是索引，判断"这次任务要不要打开它"用；细节一律去看原文。

> 实验的**过程与原始数据**不进决策档，另放 `docs/experiments/`（一实验一文，`日期-主题.md`，写完即冻结）。只收机制被查清的 / 方法可复用的 / 结论反直觉的；例行回归归运行手册与判据脚本。
>
> **没查完的**放 `docs/排查/`（一专题一文）：现象 / 复现步骤 / 机理分析 / 已排除什么 / 下次从哪接着查。与 experiments 的区别是它**还活着**——将来要接手，所以写成能直接上手的样子。现有三份：`成员非优雅死亡引发碎群.md`（CL 判据三条挂账归 zhc）、`退网期撞第二组RIB断言.md`（等对方修）、`cl-test启动刷Invalid-value.md`。

**会话与建连**
- `midr-discovery-chain-removal.md` —— 删探测 A 只删"无差别起探"那半、同群建连保留；配套回配接棒、刹车参数 `send_nudge`、台账覆盖规则、补边兜底扫描、拆边完整清理。⚠ 文末 §5 是骨干台子实验方法学五条。
- `midr-connect-responsibility.md` —— 建连判定权三层划分（结构保底归我方、保底之上归 CL）；保底形态四层结构定稿。全案见 `docs/群间保底连接/`。
- `midr-overlay-underlay-layering.md` —— MIDR 会话只载 BGP-LS（撤 FRR 自动附送的 IPv4 单播，否则递归下一跳环路）；⑦ 会话归属守卫一揽子（判据 = `PEER_FLAG_MIDR_OVERLAY`）；命名约定。
- `midr-connect-dedup-router-id.md` —— 建连去重补 router-id 匹配，根治直连双会话。
- `midr-group-change-reconverge.md` —— `midr group-id` 改组重收敛；手动改组与 I-7 JOIN 共用 `midr_group_reconverge`。
- `midr-shutdown-semantics.md` —— `midr shutdown` 收敛为**退网**语义（撤通告 + 拆会话 + 停探 + 清 JOIN 群号）。
- `midr-8212-overlay-policy.md` —— RFC 8212 拦死 overlay 的 BGP-LS，解法 = `bgp_route.c` 两处认 OVERLAY 标记视同已有策略。⚠ 动了清单外文件。

**发现与传播**
- `midr-hierarchical-discovery.md` —— 引导节点目录 + 群代表成员表替代 BGP-LS 全量倒入；`debug bgp midr [discovery]` 频道。
- `midr-preexchange-transport-udp-vs-tcp.md` —— 列表交换迁 TCP 短连接（UDP 撞尺寸墙），PEER_REQUEST/PM 留 UDP。
- `midr-propagation-plane-and-gossip.md` —— 传播面抽象层 + gossip 降为 C 计划；三个 backend 替换边界；角色目录自动化。
- `midr-rep-list-rid.md` —— REP_LIST 条目加 rid 真名栏，根治 dual-ctx 假失败（协议 v1→v2）。
- `midr-bootstrap-resilience.md` —— bootstrap 多候选 failover + 种子持久化。⚠ 文内 §5 有 4 个 cl-test 脚手架坑，跑 cl-test 前必看。
- `midr-bootstrap-nlri-visibility.md` —— 引导**照发** Node NLRI（群号仍 0），过滤从产出侧挪到消费侧：CL 读节点表统一走 `midr_nds_cl_nodes_getter()`（滤群 0）。含伪下线形态的定性（不修）与震荡机制。
- `SUPERSEDED-midr-periodic-discovery.md` —— 已废止，仅留档。

**指标与对接**
- `midr-liveness-semantics.md` —— **活性语义改造（件②④）**：删 keepalive/expire，条目生死归第二组 withdraw 回调；`last_update` 纯观测量不许判死；会话掉沿当场拆边清账。⚠ 含一条已知问题：退网期间会撞第二组 RIB 断言（记档 63）。
- `midr-i5-debounce.md` —— I-5 指标变化门控（去抖）；⚠ bw_score 不作独立判据（是 rtt/loss 派生量，会给绝对门槛开旁路）。**30s 兜底重发已随件④ 删除**（无变化不上报）。
- `midr-group2-snapshot-provider.md` —— snapshot provider 三取舍（自检失败整份 `-EAGAIN`、router-id 为 0 返回 `-EAGAIN`、满格丢包 withdraw）+ version 墓碑修复。
- `midr-group2-topology-interface-review.md` —— 评审第二组接口提案，四条件与函数归属表。

**工程规矩**
- `midr-log-levels-and-channels.md` —— 日志分级四档判据（运维视角）与两个 debug 频道的分工。**新写日志前看 `bgp_midr_nds.h` 宏注释即可，此档是全案**。
- `show-midr-neighbors.md` / `midr-help-command.md` —— 两条命令的形态选择。

## ⛔ 提交红线

TsingHua 是独立子仓库，**只能**用父仓库的专用命令提交：

```bash
SYNLS -thu "提交说明"
```

绝不可并入主同步（`SYNLS` 不带 `-thu`）或父仓库的 git 操作。
