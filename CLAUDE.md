# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## 仓库概述

本仓库是 **FRR（Free Range Routing）的 fork**（`frr/` 内为 `frr version 10.7.0-dev`），是一个**独立的 git 仓库**（remote: `Tukumij/FRR_TsingHua`），与父目录 `/home/scripts` 的脚本集合相互隔离。

自研重点是在 BGP 守护进程 `bgpd` 中、基于 BGP-LS（RFC 9552）实现一个名为 **MIDR** 的特性（清华项目）。

顶层结构：

- `frr/` —— FRR 源码及本项目改动（核心在 `frr/bgpd/`）
- `containerlab/` —— BGP 测试拓扑（3 路由器基础拓扑 + 12 节点 midr-join 拓扑），用于运行验证
- `MIDR说明与对接v1.md` —— MIDR 主文档（架构/流程/§8 待办清单，持续维护）
- `docs/` —— 设计决策记录（`decisions/`）、验证文档，与操作手册：`合并协作规范.md`（多人协作合并的工作流/解冲突规矩/核对方法学）、`上传组仓库操作手册.md`（交付组仓库命令清单）
- `Other/` —— 队友维护的权威接口文档（以 `接口设计文档v1_fixed.md` 为准）

## 构建

走 FRR 标准 autotools，在 `frr/` 目录下：

```bash
./bootstrap.sh && ./configure … && make        # 首次
make -j$(nproc) bgpd/bgpd                        # 仅重建 bgpd
```

新增或改动 `bgpd/*.c`、`bgpd/*.h` 时**必须同步登记进 `bgpd/subdir.am`**（SOURCES 与 HEADERS 两处）。改了 `subdir.am` 后直接 `make` 即可，构建系统会自动重生成 Makefile。

## 架构

### 基础层：BGP-LS（RFC 9552）

非本项目原创，是 MIDR 依赖的承载层（作者 Carmine Scarpitta）。

- 文件：`frr/bgpd/bgp_ls.{c,h}`、`bgp_ls_nlri.{c,h}`、`bgp_ls_ted.{c,h}`
- 新增地址族 `AFI_BGP_LS=4` / `SAFI_BGP_LS=8`（定义于 `frr/lib/zebra.h`），CLI 形式 `address-family link-state link-state`
- 每实例的 BGP-LS 状态挂在 `bgp->ls_info`（`struct bgp_ls`，`bgp_ls.h`）：NLRI/属性哈希、TED。**MIDR 状态已不在此处**（见下）。

### 核心层：MIDR 特性（本项目主体）

MIDR 状态挂在 **`bgp->midr_info`**（`struct bgp_midr`，定义于 `bgp_midr.h`），与 `ls_info` 平级、互不嵌套。设计遵循 **NDS / PM / CL 三模块 + E-1 出口** 的接口划分。

模块（均已登记进 `bgp_midr.h` 与 `subdir.am`）：

1. **NDS 核心** `bgp_midr.{c,h}` —— 邻居发现与选择。持有 `global_view`（节点表 hash + 链路链表 + 群组映射）、本地身份（`local_group_id` / `local_capabilities`）、keepalive/expire 两个定时器。
   - 节点表 `struct midr_node_entry` 以 `struct prefix node_id`（节点 IP）为键，由收到的 BGP-LS Node NLRI 填充（TLV 1185 group-id、TLV 1187 capabilities，带 cap_seqno 防回退）。keepalive 每 5s 重发本地 Node NLRI，expire-check 每 15s 阈值判失效并移除（触发 `NODE_CHANGE`）。
   - 关键函数：`midr_nds_on_node_nlri`（收包入口）、`midr_nds_local_node_update`、`midr_nds_set_group_id/capability`、`midr_nds_on_link_update`(I-5)、`midr_nds_notify_cl`(I-3)、`midr_nds_on_cluster_decision`(I-7)、`midr_originate_group_update`、`bgp_midr_init/finish`。

2. **PM 性能测量** `bgp_midr_pm.{c,h}` —— UDP 探测、EWMA/丢包/带宽统计（移植自 link-perf）。**真实探测已落地（2026-07-18 合并队友交付）**：真实 UDP 探测 + EWMA RTT / 滑窗丢包 / 带宽分数经 I-5 回灌，join 期配 60s 热身定时器（`t_rep_probe_done`/`t_member_probe_done`，到点必触发 DONE），合成指标 `midr_pm_fake_metrics` 已删；pm-test 三轮实测 PASS（基线 rtt≈41.5ms / 超饱和劣化感知与理论吻合）。

3. **CL 节点分群** `bgp_midr_cl.{c,h}` —— 聚类决策。**双段决策编排已接通**（I-3 回调 `midr_cl_on_global_view` 按 trigger 分支：REP_PROBE_DONE→I-7 RECOMMEND 选群、MEMBER_PROBE_DONE→I-7 JOIN 入群，配合 join_phase 状态机）；**判定算法已真实化（2026-07-18 合并队友交付）**：选 rep=按 RTT/loss/bw 链路指标综合评分，入群=长期 RTT<20ms、loss<5%、好链路够格则 JOIN 否则 CREATE（60s 热身窗，rtt=0 视为未探到），cl-test 实测 JOIN PASS；**入群阈值 2026-08-18 起封顶到群规模** `min(5, 已知同群成员数)`（合并 zhc `b9cc37d0`，另加 `total_known>0` 防零数据平凡入群）——原绝对阈值 5 会让新群永远长不出第一个成员（"群长不出来"，知会第七节），封顶后可逐个长大，`midr-test/cl-test/growth-test/` 实测 1/1→2/2→3/3；**失联自救（08-18 合并 `55c5848f`）**：periodic_sync 每拍数带 BGP-LS 族的 Established 会话，连续 2 拍（60s）为零 → `MIDR_TRIGGER_ISOLATED` → CL 回 `MIDR_DECISION_RECONNECT` → 清群重走 bootstrap join（刻意不复用 LEAVE，故不受"配置群号优先"守卫拦截；引导群号恒 0，第一道守卫即跳过），`isolation-test/` 实测四 Phase 全 PASS；**仍缺** SPLIT/换届判定，稳态三分支中 **PERIODIC_SYNC 已接真退群判定**（`cl_handle_periodic_sync`：三道跳过守卫 + 数好链路比阈值），CAPABILITY_UPDATE / NODE_CHANGE 仍为显式 stub（只打日志）。**I-7 JOIN 与手动 `midr group-id` 改组共用编排 `midr_group_reconverge`**（07-17，见决策 `midr-group-change-reconverge.md`）：改群号+重通告→建新群→拆旧群一体化，JOIN 由此获得拆旧群能力；LEAVE 分支已实现（退群清群号 + 自动重走加入流程，带 `join_phase==IDLE` 稳态守卫）。

4. **TLV setter** `bgp_midr_tlv.{c,h}` —— `midr_tlv_set_group_id/node_cap/link_perf`，只负责"填 `bgp_ls_attr` 字段 + 置 present_tlvs 位"，**不含 wire 编解码**（那层在 `bgp_ls_nlri.c`）。

5. **控制层** `bgp_midr_ctrl.{c,h}`（语义层）+ `bgp_midr_ctrl_tcp.c`（TCP 传输层，无独立 .h）—— 端口 5859 双传输控制通道：**UDP 承载 PEER_REQUEST**（反向建连 nudge，3s×5 重传、反向会话 Established 为隐式 ack），**TCP 短连接承载 REP_LIST/MEMBER_LIST 列表交换**（2026-07-10 迁入：4B 长度前缀分帧、客户端绑源 transport、5s 连接超时、复用 ctrl_pending 重试；决策见 `docs/decisions/midr-preexchange-transport-udp-vs-tcp.md`）。**协议 v2（07-21）**：REP_LIST_RESP 条目带 rep_rid 真名栏（dual-ctx 根治，见 `midr-rep-list-rid.md`），版本字节 1→2、新旧不混跑。ctrl.c 管消息构造/资格闸门/列表组装，tcp.c 管连接机制（conn 对象文件私有）。另含按节点表事件自动建/拆 eBGP 会话（multihop + 激活 BGP-LS）：**同群自动建连已启用**——收包链 `midr_nds_on_node_nlri` → `midr_nds_on_node_discovered`（三行：已邻接或不过 `midr_discovery_should_peer` 就返回，否则 `midr_ctrl_connect(SAME_GROUP, true)`）；**08-21 发现链专题起该函数只建连、不再无差别起探**（探测由 connect 的 SAME_GROUP 分支只对同群起），另有 `periodic_sync` 兜底扫描补"建连失败后无重试"的漏，全案见决策 `midr-discovery-chain-removal.md`。`midr_try_disconnect` 只拆自己动态建的会话——**⑦（07-22）起靠会话归属守卫 `midr_nds_peer_is_overlay`**（判据=带标记 `PEER_FLAG_MIDR_OVERLAY`，**08-15 批 5c 起单条件**——原双条件里的"只载 BGP-LS 签名"已删，前提是"会复用运维会话"、迁族后前提消失且反会失效；旧只靠键空间隔离，运维配 loopback 键静态邻居会被 locator 误命中、守卫兜底拒拆。旧 `PEER_FLAG_CONFIG_NODE` 判据不可用：`peer_remote_as` 对谁都置它）。**⑦ 会话归属守卫一揽子（07-22）**：四处守卫共用 `midr_nds_peer_is_overlay` 认人（no midr neighbor / midr neighbor 撞车 / try_disconnect / connect 两道去重），总原则"运维优先、自动侧只拒绝+告警"；见决策 `midr-overlay-underlay-layering.md` §6。**MIDR 会话只承载 BGP-LS（07-21）**：建会话统一经整形 helper `midr_nds_ctrl_setup_overlay_peer`（multihop + update-source + 激活 BGP-LS + **撤销 FRR 自动附送的 IPv4 单播**——overlay 向 underlay 注入路由会造成递归下一跳环路，见决策 `midr-overlay-underlay-layering.md`）。⚠ FRR wart：raw `stream_put()` 对 expandable stream 不会真正扩容（CHECK_SIZE 先截断），整块写入须精确预分配或显式 `stream_resize_inplace`（踩坑记录见决策文档实施节）。

6. **VTY** `bgp_midr_vty.{c,h}` —— `midr group-id <N>`、`midr session <IP> remote-as <ASN>` / `no midr session <IP>`（**Q5 07-22 改名**，原 `midr neighbor`/`no midr neighbor` 保留为 `ALIAS_DEPRECATED` 隐藏别名过渡——"neighbor"一词让人误当配邻接/加群，实际只造/拆会话不碰账，决策 §6 Q5）、`show midr nodes`、`show midr reps` / `show midr bootstraps`（按 GROUP_REP/BOOTSTRAP 能力位过滤节点表的对称视图，07-10 任务甲，三命令共用表格渲染 helper；reps 附本地 rep_dir 段）。**bootstrap 候选类（07-20，§8.32）**：`midr bootstrap <IP> remote-as <ASN>` 语义改为**追加候选**（可多次配、失败自动 failover），新增 `no midr bootstrap <IP>`（删一条）与 `no midr bootstrap`（清空 + 中止在途加入）；`show midr join` 的 bootstrap 段改为候选清单（标 `[manual/seed]` / `<- trying` / `failed`）。
   **⊕ 保底轮 2（2026-08）新增/变更四件**：① `show midr self`（直接读运行态、不经节点表——引导不发 NLRI，自身条目本就不在表里）；② **引导专职化 + 引导/群代表角色硬互斥**（`midr role bootstrap` 永不拒绝、引导优先，`midr role group-rep` 与 `midr group-id` 在引导上一律拒绝，`bgp_config_end` 兜底清理，**结果与 conf 行序无关**）；③ **命令顺序约定**——**midr 命令只置状态，动作交事件 / 收敛机器 / `config_end`**（3 处配置期抑制 + 2 个 `config_end` 回调，新写命令照那张表放）；④ **挂靠机制**（群代表按 `hash(rid)%N` 选 K 台引导挂靠，钩子判据 = **GROUP_REP 位为真 ∧ ATTACH 账 < K**；`midr rep group` 手配目录随批 1.5 删除，改纯推导）。全案见 `docs/群间保底连接/轮2/`，对接线影响见同目录 `轮2-对对接线的影响备忘.md`。

7. **持久化** `bgp_midr_store.{c,h}` —— SQLite 持久化层（2026-07-20 由已搁置的 `bgp_neighbor_store.{c,h}` 删死代码 + 改名而来；旧 self/peer/capability 三件套从未接线、用途已被 BGP-LS 泛洪取代，整体删除）。现只承载 **bootstrap 种子表** `midr_bootstrap_seed(transport PK, asn, last_seen)`，配合 §8.31 重启自举：`midr_store_seed_save/load/prune` 三 API，复用 libfrr 统一打开的 bgpd.db（开/关库不归本模块），无 sqlite 时空宏静默降级。见决策 `midr-bootstrap-resilience.md`。

**8W. ASN 测量工具箱（队友 wlk 交付，2026-07-24 并入、07-27 合并第二次交付，非 NDS/PM/CL 主链）** —— 命名空间 `midr_*`（**非**上面的 `bgp_midr_*`），不挂 `bgp->midr_info`、不进任何 I-x 接口、除 CLI 外无人调用，与主链完全平行（改主链代码不必顾及它）。组成：`midr_ip2asn.{c,h}`（IP→ASN 快照库，全局单例，最长前缀匹配；**07-27 起带 generation 代际 + `midr ip2asn update file` 事务化增量更新**）、`midr_tier1.{c,h}`（Tier-1 路径判定，内置 8 种子 ASN + observer 回调抽象）、`midr_trace_exec.{c,h}` + `midr_trace_scheduler.{c,h}` + `midr_trace_observer.{c,h}`（**07-27 起异步 traceroute**：posix_spawn + 事件循环调度器，旧 `popen` 同步阻塞红线已解，换成"首问 miss + job id 轮询"语义）+ `midr_tier1_vty.{c,h}`（20 条命令，配置类在全局 CONFIG_NODE）+ 三套单测。**⚠ 环境门槛**：异步 traceroute 需 glibc ≥ 2.34，宿主 WSL 与 clab 镜像（Ubuntu 20.04/glibc 2.31）上调度器 init ENOTSUP、整体优雅降级为 unsupported（ip2asn 增量更新不受影响）；勿把 `midr traceroute` 调参命令写进 20.04 环境的 frr.conf（灌配置会失败）。挂接点已伸进 daemon 级：`bgp_main.c` SIGCHLD 信号表、`bgpd.c` init/terminate（关机时若有子进程同步收割 ≤2s）。可复用 API/使用约定/合并审查记录详见主文档 `MIDR说明与对接v1.md` §8W 与 `SYN/wlk-midr-asn-merge/REVIEW-d9a4fd3ddf审查结论.md`。

### 内部/外部接口（来自接口设计文档）

- I-1/I-2：NDS→PM，启动/停止探测（`midr_pm_add_target/remove_target`）
- I-3：NDS→CL，全局视图递交（`midr_nds_notify_cl` → `cl_callback`）
- I-5：PM→NDS，短期+长期链路状态（`midr_nds_on_link_update`）
- I-7：CL→NDS，分群推荐与决策（`midr_nds_on_cluster_decision`）
- E-1：NDS→BGP-LS 数据库，把短期指标 TLV 编码写入（`midr_e1_write_to_bgpls`）。1186 链路性能的 Link NLRI origination **已接通并实测端到端传播**（各节点 RIB 互见带 1186 的 Link NLRI）。**TODO**：编码口径对齐组内 spec（delay→1114 / loss→1117 / bw→1186）；原「② 合成指标待 PM 真实化」已随 2026-07-18 真 PM 合并了结，1186 现携带真实探测指标

### 关键挂接点（理解数据流必读，跨多个文件）

- `bgp_ls.c:777` —— NLRI 解析路径调用 `midr_nds_on_node_nlri()`（**收包入口**，远端 Node NLRI 进节点表）
- `bgp_ls.c:962` —— `bgp_ls_originate_bgp_node()`，keepalive 及能力/组变更时重发本地 Node NLRI（**发包出口**，经 `midr_tlv_set_*` 读 `bgp->midr_info`，含 TLV 1185/1187）
- `bgpd.c:3937` —— `bgp_create()` 内 `bgp_ls_init(bgp)` 之后调 `bgp_midr_init(bgp)`
- `bgpd.c:4759` —— 清理路径 `bgp_ls_cleanup(bgp)` 之前调 `bgp_midr_finish(bgp)`
- `bgpd.c:9381` —— `bgp_midr_vty_init()` 注册 CLI

### MIDR 自定义 TLV（1185/1186/1187）

字段定义于 `bgp_ls_nlri.h`（`struct bgp_ls_attr` 的 `midr_*` 成员 + `BGP_LS_ATTR_MIDR_*_BIT` present 位）；**wire 编解码已完整实现于 `bgp_ls_nlri.c`**（编码约 2875、解码约 4474、parse 分发约 5649，TLV 1186/1187 带 seqno 回退保护）。

- 1185 group-id、1187 node-capability：挂在 **Node NLRI**，发包侧已接通。
- 1186 link-performance（delay/loss/bw_score/seqno）：挂在 **Link NLRI**，wire codec 已就绪，origination（E-1 构造 Link NLRI）**已接通并实测各节点 RIB 互见带 1186 的 Link NLRI**（json 看 `midrLinkPerf`，纯文本属性视图看 `MIDR Perf:`——两条渲染路径均已实现；**1188 transport 两条路径也均已渲染**：json `midrTransportAddr`（`bgp_ls_nlri.c:6058`）、纯文本 `MIDR Transport:`（:6398），排查 transport 属性视图即可，`show midr` 命令仍是另一条途径）。待办：编码口径对齐 spec（1114/1117/1186）；「合成指标换真实探测值」已随 2026-07-18 真 PM 合并完成。

### 现状说明

MIDR 主链路已**真实化运行**（2026-07-18 合并队友 nd-pm-cl 分支，cl-test/pm-test 全 PASS）：NDS 节点表与定时器、收发包链路、CLI 可运行；PM 真实 UDP 探测已落地（EWMA/滑窗丢包/带宽分数）；CL 双段决策接真算法（选 rep 评分 + 入群 20ms/5%/≥5 阈值 + 60s 热身）。**仍为 stub**：CL 的 CAPABILITY_UPDATE / NODE_CHANGE 两分支、SPLIT/换届。**改动 MIDR 相关代码前应先读 `Other/接口设计文档v1_fixed.md`（组内权威）与 `MIDR说明与对接v1.md`**，避免与尚未落地的接口约定冲突。

## 测试 / 运行验证

用 containerlab 部署 `containerlab/topo.clab.yaml`（3 路由器 router1–router3，镜像 `frr-ubuntu20:latest`，各节点配置在 `configs/router*/frr.conf`）：

```bash
clab deploy -t containerlab/topo.clab.yaml
```

> 镜像 Dockerfile 不在本仓库内，需用户预先构建好 `frr-ubuntu20:latest`。

`configs/router1/frr.conf` 已含 `address-family link-state link-state` + `distribute bgp-fabric-link-state`，`midr group-id` 一行被注释，可作为启用 MIDR 的样板。

验证 MIDR：进容器执行 `vtysh`，运行 `show midr nodes`，观察各节点是否互相学习到对端 router-id / group-id / 能力；开 `debug bgp linkstate` 可看到 PM/CL 日志（2026-07-18 起为真实探测/决策日志，不再是 stub）。

**netns 快速回归（2026-07-18 增，不依赖 containerlab）**：`frr/midr-test/` 含两套脚本——cl-test（8 节点 join/CL 全链验证）与 pm-test（rattan 弱网下 PM 指标验证），跑法/依赖/全部坑见 `docs/midr-test运行手册.md`。⚠ 跑前必须 `systemctl stop frr`：宿主常驻 FRR 的 zebra/socket 会穿透 netns 毁掉测试（症状=TCP 通但 BGP 会话全灭）。

**15 节点骨干台子 = 当前唯一回归基线（2026-08-21 拍板）**：`containerlab/midr-backbone.clab.yaml` + `configs-backbone/`——真多跳（t1–t3 过境不跑 MIDR）+ 真分离（静态邻居走链路地址不载 LS、overlay 走 transport 载 LS）+ 骨干边天然 MANUAL。**跑法、启动顺序、对照实验方法学见 `docs/midr-backbone运行手册.md`**。⚠ 两条最容易翻车的：① **启动顺序必须 t→b→r→m→z**，用 `sort` 会把 member 排在 rep 前面 → 成员先起 → CREATE + 自任代表、视图畸形（与代码无关，旧码同样中招）；② **换代码做对照必须"全停 → 确认零存活 → 清日志 → 冷启动"**，滚动 restart 时先重启的节点会从没重启的老状态节点学到过期身份，整轮作废。判据脚本 = `frr/midr-test/backbone-discovery/`（发现链 10 条）与 `backbone-shutdown/`（退网）。

**~~12 节点 clab 回归~~（2026-08-21 作废，判据设计留作历史）**：`containerlab/midr-join.clab.yaml`——群 1 五台（真 CL ≥5 好链路才 JOIN）、g2a/g3a netem 25/45ms（RECOMMEND 确定性）、g1a 手配目录按群 3→2→1 排序（防"取首条"退化假阳性）。双轮判据（轮 A=JOIN 群 1 / 轮 B=停 g1d/g1e 后 CREATE 群 4）、部署一条龙与坑见 `docs/midr-clab-regression.md`。⚠ 镜像自带的 bgpd **和 vtysh 都是旧版，两个都要 cp**——只换 bgpd 的话，旧 vtysh 启动灌配置会把 frr.conf 里的新 MIDR 命令全灌失败（`processing failure`，MIDR 静默没配上）。

## 设计决策记录

重要设计取舍记录在 `docs/decisions/`，每个决策一份 markdown（含候选方案、选择与理由），便于后续回顾。

- `show-midr-neighbors.md` —— 新增 `show midr neighbors` 命令，选用方案 A（列所有激活了 BGP-LS 的 peer）。
- `midr-help-command.md` —— 新增 `midr help [plain]` 命令（命令一览），用单词 token 而非 `-h`，默认彩色、`plain` 走纯文本。
- `SUPERSEDED-midr-periodic-discovery.md` —— **已废止**（被 `midr-propagation-plane-and-gossip.md` 取代）：原"不引入周期性节点发现"，p-1(全网互知)/p-2(NLRI 归第二组)使其前提失效，仅留档。
- `midr-hierarchical-discovery.md` —— 引导节点 UDP 目录 + 群代表成员表替代 BGP-LS 全量倒入；含大流程(REP_LIST/MEMBER_LIST)+实测日志、`debug bgp midr [discovery]` 调试频道、部署顺序坑；**连接碰撞单端消除方案 07-13 重评撤销**（与第二组 §3"两端对称调用"模型冲突+`request_info` 无 passive 迁移后无落点+收益纯美观，reset 噪声=已知良性现象，见文内「2026-07-13 重评」节）。
- `midr-connect-dedup-router-id.md` —— 建连去重补第二道 router-id 匹配根治直连双会话（直连复用静态链路会话，非直连才建 transport 多跳）；含"两道过滤各守一段时间窗"论证、`show midr neighbors` 改 remote_id 反查、10 节点实测。
- `midr-group2-topology-interface-review.md` —— 评审第二组《邻居关系构建‐链路状态传播接口》提案：同意 origination/TLV 移交但立四条件（三元指标可编码/transport 传播不串号/收方向回调/回归基线）；去抖归第一组（线上共识成文）；midrd 进程形态 A/B/C 待项目层确认；含对外反馈 11 条与函数归属表。
   - `midr-preexchange-transport-udp-vs-tcp.md` —— **✅ 已实施（07-10）方案 C**：REP_LIST/MEMBER_LIST 列表交换迁 **TCP 短连接**（用完即断），PEER_REQUEST/PM 留 UDP。定向依据=网络规模成百上千节点落定输入①（REP_LIST ~122 群撞单帧极限、MEMBER_LIST >91 分片、UDP 5 次重传即弃+超 80 静默截断）；输入②随 TCP 流式消解。实施落地：新增 `bgp_midr_ctrl_tcp.c` 传输层、`LIST_MAX` 已删、10 节点实测 203 条目录完整传输；踩坑与要点见文内「2026-07-10 实施」节（含 stream_put wart）。TLS 未做（既定）。
- `midr-propagation-plane-and-gossip.md` —— 传播面抽象层 + gossip 降为 C 计划 backend：p-1 摘要粒度由第二组 §8 全局泛洪交付；d-2 五用例拆形状（属性→node_upsert / 定向→UDP:5859 / 周期刷新被 §9 事件活性替代）；三个传播面单点（propagate_self / on_node_nlri / e1_write）declare 为 backend 替换边界；含 keepalive 心跳两道闸失效论证、角色机制（cap 位表草案「补充 2」；**任务甲角色目录自动化 07-10 已实施**——rep/引导目录按能力位推导、REP_LIST 加 BOOTSTRAP 闸门、排前=覆盖/空目录沉默/无 transport 不回落三条裁量落档）、对第二组待确认清单 4 条。
- `midr-group-change-reconverge.md` —— **✅ 已实施（07-17）**：`midr group-id` 改组重收敛。手动改组=运维强制切换、CL 决策走 I-7，两通道共用编排核心 `midr_group_reconverge`（改群号+重通告→connect_group 建新群→按「邻接却已不同群」detach 拆旧群）；`on_node_nlri` 加对端改组对称反应；新增 `join_intent` 堵「手动换组后迟到 REP_LIST_RESP 重启 join」；顺手修 `midr_ctrl_connect_group` 漏置 `is_adjacent` 致会话泄漏的真 bug。10 节点旧败新过（含确定性 join-abort race）。- `midr-bootstrap-resilience.md` —— **✅ 已实施（07-20）**：bootstrap 韧性专题 = §8.32 多候选 failover + §8.31 种子持久化，打包一次做。单值 bootstrap 字段换候选清单+游标（手配排前/种子排后），`midr bootstrap` 改追加语义、新增 `no midr bootstrap [IP]`；failover 挂在 ctrl 重试「死心」分支回调 NDS（守卫防串话、回调放遍历循环外、耗尽不清 join_intent）。持久化只存**引导节点**不存群代表（批注 50），`bgp_neighbor_store` 删死代码改名 `bgp_midr_store`，10s 两守卫自举（有候选／无人工命令抢先；原"无群号"那道守卫 08-06 已删）。netns 实测旧败新过：V1 failover / V2 真耗尽 / V3 种子自举 / V5 回归全 PASS。**文内 §5 记了 4 个 cl-test 脚手架坑**（teardown 不杀 bgpd、日志 append 致假阳性、`pkill -f` 自杀、bgpd.db 全局共享）——下次跑 cl-test 必看。
- `midr-overlay-underlay-layering.md` —— **✅ 已实施（07-21）**：MIDR 会话只承载 BGP-LS。换组实验揪出真 bug：FRR 建 peer 自动附送 IPv4 单播，MIDR 多跳会话把远端路由以更短 AS path 注入 underlay → 递归下一跳环路（控制面无环、转发面成环，g2c 探测全丢）。修复=整形 helper `midr_nds_ctrl_setup_overlay_peer`（multihop+update-source+激活 LS+撤 IPv4）收编自动建连与 `midr neighbor` 两路径。文内含 overlay/underlay 分层模型（判据=看货不看形：喂转发面=underlay）、**⑦ 会话归属守卫一揽子（§6，07-22 已实施）**（原"删除守卫三件套"升级：重评揪出 4 洞——含建连侧 `midr neighbor` 撞车整形/两道去重不查 LS；统一判据=`PEER_FLAG_MIDR_OVERLAY` 标记，四处守卫共用；总原则运维优先。**08-15 批 5c 单条件化**：删掉"只载 BGP-LS 签名"那半，理由与全树核查见文内 §6 末「⊕ 08-15 单条件化」）、命名约定（今后新函数 `midr_nds_<层>_` 前缀）、选路机制备忘（connected 路由/最长前缀/管理距离）。10 节点实测旧败新过：动态会话零 IPv4 前缀、g1b 不再改指、ping 全通、.23 探测 loss 1.0→0.0。
- `midr-i5-debounce.md` —— **✅ 已实施（07-23）**：I-5 指标变化门控（去抖，§8.21 解冻）。判断落 I-5、比较基准=**上次发出的快照**（只存一份、逐次比会漏慢漂移）、返回**原因枚举**供两个下游各取所需——对外 E-1 重发认"非 NONE"、对内 `notify_cl(NODE_CHANGE)`（**本轮新接通的一路事件**）只认真变化且限稳态。阈值粗定集中在 `bgp_midr.h` 的 `MIDR_DEBOUNCE_*`（rtt 相对 20% 且绝对 1ms／loss 绝对 0.01／兜底 30s）。实测稳态重发 450→15 条（抑制 96.7%）、稳态假通知 0 条、边沿秒级触发、双轮回归不破。**⚠ 两个实测挖出的设计缺陷已修并记档**：① 兜底重发也通知 CL（假事件，notify 数完全跟随兜底节拍）→ 改返回原因枚举 + 修次序 bug（兜底判断原在超阈值前会吞掉真通知）；② **bw_score 作独立判据 = 给 rtt 的绝对门槛开旁路**（bw 是 rtt/loss 的派生量、量纲跨 200 倍，调参解决不了）→ 不作独立判据，**若改为独立测量必须恢复**。
- `midr-rep-list-rid.md` —— **✅ 已实施（07-21）**：REP_LIST 加 rid（真名）栏根治 dual-ctx 假失败（§8.12 尾 rep 侧统一键）。wire 条目 12→16B、协议版本 1→2；join 探代表改按真名建条目（rid=0 走旧占位路兜底，向后兼容）；~~手配条目由引导节点应答时刻按 transport 反查节点表回填~~（**保底轮 2 批 1.5 起 `midr rep group` 命令已删除、rep 目录改纯推导，手配条目不复存在**）；CL 查链路配套改兼容双查（队友文件唯一一刀，标过渡、当天字条知会）。cl-test 旧败新过：假失败行 0 次、探测全真名键、RECOMMEND/JOIN 照旧 PASS；`show midr reps` rep_dir 段加 rid 列。
- `midr-shutdown-semantics.md` —— **📋 已拍板、代码未落地（07-31）**：`midr shutdown` 由行政性暂停收敛为**退网**（退化成"只有静态配置、尚未入网"的新节点：撤通告+拆 overlay 会话+停探+清 JOIN 来的群号，手配群号保留、bgpd 与 underlay 不动）。理由=开关（不杀 bgpd 退 MIDR）必须留但不必绑暂停语义；暂停的"秒级回归"只惠及窄场景，"保留旧态"是 stale 群/#9 承载耦合的复杂度之源；与 midrd 独立 daemon 计划同向。实现要点：`config_group_id` 配置值/运行值分离（不中途读 frr.conf）、两个 join 入口守卫补齐（种子自举看运行值、手动 bootstrap 看配置值，并存拒绝不静默覆盖）、退网 ≠ I-7 LEAVE（不同层，机械件复用 detach/reconverge）。排期=对接第二组轮 3 后、轮 4 前独立小专题；配置写回后置。已知边界（配置复活退役群号）归 CL owner、只记不解。
- `midr-connect-responsibility.md` —— **✅ 责任划分 + 保底形态均已定稿（07-31 划分 / 08-05 形态）**：MIDR 建连的**判定权**怎么划。拆三层（判定/派生/执行）：**结构保底**判定与执行均归我方（跨群指标死循环：没会话→没泛洪→没条目→PM 无处下探，按性能选造不出第一条连通）；**保底之上取舍**归 CL 经 I-7 下达集合级意图、我方翻译成会话（`should_peer` 口子不外移）。**保底形态 08-05 定稿 = 四层结构**（骨干引导两两互连 + 每代表挂 ≥2 台引导 + 代表网密度归 CL + 群内全互联），全案 19 条结论、防重走表与执行排期见 **`docs/群间保底连接/`**（方案定稿.md / 引导节点更新-对接稿.md / 执行总纲.md——独立多轮任务，分支 baseline-backbone）；决策文档 §8 有定稿补记。字条 `docs/交流材料-2026-08-05-群间连接.md`（通报 + 一确认 + 一认领对齐接口）待发。

- `midr-8212-overlay-policy.md` —— **✅ 已实施（08-12，保底轮 2 批 4）**：RFC 8212 把 MIDR overlay 会话的 BGP-LS 双向拦死（overlay peer 是运行时 `peer_create` 的，不可能有 frr.conf 策略；老 lab 靠 `no bgp ebgp-requires-policy` 掩盖，而该开关**整实例生效**、写了 8212 永不触发）。**解法 = `bgp_route.c` 两个 `bgp_*bound_policy_exists()` 各加一句：peer 带 `PEER_FLAG_MIDR_OVERLAY` 即视同已有策略**（只载 LS、不喂转发面、不出管理域，本不在 8212 射程内）。**原方案②"程序化挂 permit route-map"被否**：`route_map_index_add()` 是 lib static 无对外 API，空 route-map = deny all（`lib/routemap.c:2600`），且造出的 route-map 进 running-config、运维一条 `no route-map` 就能无声断掉全网 LS。TLV 过滤挂钩点的取舍见文内 §4（不构成实际代价，C 与 route-map 不互斥）。⚠ 动了 `bgp_route.c`（清单外文件，进轮 C 交付说明）。
- `midr-log-levels-and-channels.md` —— **✅ 已实施（08-17，总纲步 2.5 小整理批）**：MIDR 日志分级与 debug 频道。**判档第一原则 = 运维视角**（运维得动手 = warn；不用动手但该知道设备处于什么状态 = info；代码内部怎么流转 = debug；某功能从此不可用 = err），频率只作**否决项**。188 条归位后不开 debug 也能看清入群/建群/换组、当选/卸任代表、挂靠建立与切换、死心与被拒、脱骨干。**两个 debug 宏保留不合并**（`MIDR_FLOW_LOG` 走分层发现流程、`MIDR_LOG` 走通用；一次 join 几十条流程日志，合并后排查必被节点表刷屏）。**日志文案一字不动**——cl-test 与回归手册直接 grep 日志串，改一个字判据静默失效；只统一了 82 条小写前缀（`midr_ctrl:`→`MIDR ctrl:`），因为那是 `log filter-text MIDR` 实时分流的前提（⚠ 该机制**只过滤 debug 级**，err/warn/info 无条件全进，用法见 `docs/midr-clab-regression.md` §4.5）。判据与边界写进 `bgp_midr_nds.h` 宏注释，**新写 MIDR 日志前先看那里**。
- `midr-group2-snapshot-provider.md` —— **✅ 已实施（08-20，对接轮 3）**：`midr_topology_snapshot_get/release`（接口里唯一由我方实现的反方向）的三个取舍 + 一个附带修复。① **字段级自检失败 = warn 指认 + 整份 `-EAGAIN`，不跳过**——能走到那层的都是报过且仍过闸门的对象，字段还坏只能是我方 bug，跳过等于藏 bug 且会按"缺席=已失效"悄悄注销好链路；`-EINVAL` 被否（对方对任何非 0 非 `-ENOSYS` 一视同仁，且语义指向调用方、误导排查）。② **router-id 为 0 → `-EAGAIN`**（"没准备好"≠ 引导/shutdown 的"有意沉默"，后者返回空快照 + 0，且 `nodes/links` 必须 NULL + count 0）。③ **满格丢包改回 withdraw**，推翻轮 2 的"夹 999999 照报"——依据是他们原文档 §5.5 明文（旧口径的前提"文档没规定"系漏读）；代价照单接受：撤销触发点重回指标层、贴 100% 抖动会横跳且不预置抑制。**④ 附带修复 version 墓碑**：他们 apply 阶段 withdraw 留墓碑记 version，同键 upsert 的 `version <= 墓碑版本` 被**静默丢弃**（计 ignored_old、API 返回 0），而我方原先撤完删条目致 version 从 1 重起 → 轮 4 后"撤过再重报"的链路首批 upsert 全被吞；改为**撤销留墓碑、只置 `reported=false`、version 就地延续**（`midr_nds_facts_link_del()` 因此零调用者）。⚠ shim 无事实表、镜像不了 apply 阶段，这坑在 shim 期测不出来。入选判据 = `reported` 位 **+ 闸门复核**（两处副本：`midr_nds_report_link()` 与 `snapshot_link_eligible()`，改闸门须同步）。cl-test 10 条判据全有正样本（含 version 86→113 的墓碑反证、kill 邻居 2s 内 `link_count 6→5` 的闸门复核反证）。
- `midr-discovery-chain-removal.md` —— **✅ 已实施（08-21，发现链专题批）**：删探测 A 的最终形态 = **只删"无差别起探"那一半，"同群就建连"保留**（`midr_nds_on_node_discovered` 沿用原名、函数体换成三行；探测改由 connect 的 SAME_GROUP 分支只对同群起）。删干净会出两件事，均实测：① join 窗口（约 2 分钟）重叠的两台成员互相错过、**边永久缺失**（m1a↔m1b 双向零会话，旧码同条件有边）；② 老成员没有 link_entry → CL 留群判定散群。配套六件：回配接棒（connect 的 SAME_GROUP 分支做"查建条目 + 置 is_adjacent + I-1 起探 + mark_topology"，与 connect_group 共用）、**刹车参数** `send_nudge`（回配传 false，nudge 由函数尾提到去重之前）、notify 上提调用方按批发、台账覆盖新规则（MANUAL 覆盖一切且不被覆盖，其余不改写既有账）、**拆边完整清理** `midr_nds_cleanup_by_transport()`（死心与 `detach_transport` 共用；后者原先只拆会话+销账，漏了停探/撤链路上报/清 link_entry/清 is_adjacent 四件）、**补边兜底扫描**（periodic_sync 加 `reconnect_missing_peers`，判据 = 同群 ∧ **transport 上没有带 OVERLAY 标记的 Established 会话**——不用 `is_adjacent`（死锁时两侧停在不同旧值）、不用 `midr_node_established_peer()`（按 router-id 遍历、分不清静态会话与 overlay））。另加自连闸。被否：稳定期过滤（`first_seen ≥ 20s`，是 keepalive/expire 的伴生物且自造窄洞）、死心不清位、抑制表（记档第 41 条）。实测：群 1 五台完全互联、死锁 6s 自愈、稳态兜底零误触发、退网零实害。**⚠ 文末 §5 记了实验方法学五条**（换代码做对照必须全停冷启动、启动顺序不能用 `sort`、验证清理路径要堵死其它路径等），跑骨干台子实验前先看。

## ⛔ 提交红线

TsingHua 是独立子仓库，**只能**用父仓库的专用命令提交：

```bash
SYNLS -thu "提交说明"
```

绝不可并入主同步（`SYNLS` 不带 `-thu`）或父仓库的 git 操作。
