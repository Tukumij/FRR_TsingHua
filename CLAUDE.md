# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## 仓库概述

本仓库是 **FRR（Free Range Routing）的 fork**（`frr/` 内为 `frr version 10.7.0-dev`），是一个**独立的 git 仓库**（remote: `Tukumij/FRR_TsingHua`），与父目录 `/home/scripts` 的脚本集合相互隔离。

自研重点是在 BGP 守护进程 `bgpd` 中、基于 BGP-LS（RFC 9552）实现一个名为 **MIDR** 的特性（清华项目）。

顶层结构：

- `frr/` —— FRR 源码及本项目改动（核心在 `frr/bgpd/`）
- `containerlab/` —— BGP 测试拓扑（3 路由器基础拓扑 + 10 节点 midr-join 拓扑），用于运行验证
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

2. **PM 性能测量** `bgp_midr_pm.{c,h}` —— UDP 探测、EWMA/丢包/带宽统计（移植自 link-perf）。**当前为 stub**：`midr_pm_add_target`(I-1)、`midr_pm_remove_target`(I-2) 仅打日志，探测逻辑待落地。

3. **CL 节点分群** `bgp_midr_cl.{c,h}` —— 聚类决策。**双段决策编排已接通**（I-3 回调 `midr_cl_on_global_view` 按 trigger 分支：REP_PROBE_DONE→I-7 RECOMMEND 选群、MEMBER_PROBE_DONE→I-7 JOIN 入群，配合 join_phase 状态机）；**判定算法仍为占位**（选代表=取目录首条、入群=默认满足，真实算法待队友填充；选代表/分裂/CREATE 条件同待）。**I-7 JOIN 与手动 `midr group-id` 改组共用编排 `midr_group_reconverge`**（07-17，见决策 `midr-group-change-reconverge.md`）：改群号+重通告→建新群→拆旧群一体化，JOIN 由此获得拆旧群能力；LEAVE 分支仍 stub。

4. **TLV setter** `bgp_midr_tlv.{c,h}` —— `midr_tlv_set_group_id/node_cap/link_perf`，只负责"填 `bgp_ls_attr` 字段 + 置 present_tlvs 位"，**不含 wire 编解码**（那层在 `bgp_ls_nlri.c`）。

5. **控制层** `bgp_midr_ctrl.{c,h}`（语义层）+ `bgp_midr_ctrl_tcp.c`（TCP 传输层，无独立 .h）—— 端口 5859 双传输控制通道：**UDP 承载 PEER_REQUEST**（反向建连 nudge，3s×5 重传、反向会话 Established 为隐式 ack），**TCP 短连接承载 REP_LIST/MEMBER_LIST 列表交换**（2026-07-10 迁入：4B 长度前缀分帧、客户端绑源 transport、5s 连接超时、复用 ctrl_pending 重试；决策见 `docs/decisions/midr-preexchange-transport-udp-vs-tcp.md`）。ctrl.c 管消息构造/资格闸门/列表组装，tcp.c 管连接机制（conn 对象文件私有）。另含按节点表事件自动建/拆 eBGP 会话（multihop + 激活 BGP-LS）——**不在 NDS/PM/CL 设计内、默认关闭**：自动 peering 入口在 `bgp_midr.c` 的 `midr_nds_on_node_nlri` 中被注释掉。`midr_try_disconnect` 只拆自己动态建的会话（靠 `PEER_FLAG_CONFIG_NODE` 区分静态邻居）。⚠ FRR wart：raw `stream_put()` 对 expandable stream 不会真正扩容（CHECK_SIZE 先截断），整块写入须精确预分配或显式 `stream_resize_inplace`（踩坑记录见决策文档实施节）。

6. **VTY** `bgp_midr_vty.{c,h}` —— `midr group-id <N>`、`midr neighbor <IP> remote-as <ASN>`、`no midr neighbor <IP>`、`show midr nodes`、`show midr reps` / `show midr bootstraps`（按 GROUP_REP/BOOTSTRAP 能力位过滤节点表的对称视图，07-10 任务甲，三命令共用表格渲染 helper；reps 附本地 rep_dir 段）。

7. **持久化** `bgp_neighbor_store.{c,h}` —— SQLite 缓存邻居能力/链路性能，跨重启加速重连（与上述模块正交）。

### 内部/外部接口（来自接口设计文档）

- I-1/I-2：NDS→PM，启动/停止探测（`midr_pm_add_target/remove_target`）
- I-3：NDS→CL，全局视图递交（`midr_nds_notify_cl` → `cl_callback`）
- I-5：PM→NDS，短期+长期链路状态（`midr_nds_on_link_update`）
- I-7：CL→NDS，分群推荐与决策（`midr_nds_on_cluster_decision`）
- E-1：NDS→BGP-LS 数据库，把短期指标 TLV 编码写入（`midr_e1_write_to_bgpls`）。1186 链路性能的 Link NLRI origination **已接通并实测端到端传播**（各节点 RIB 互见带 1186 的 Link NLRI）。**TODO**：① 编码口径对齐组内 spec（delay→1114 / loss→1117 / bw→1186），② 1186 当前携带 PM 合成指标，待 PM 真实化

### 关键挂接点（理解数据流必读，跨多个文件）

- `bgp_ls.c:777` —— NLRI 解析路径调用 `midr_nds_on_node_nlri()`（**收包入口**，远端 Node NLRI 进节点表）
- `bgp_ls.c:962` —— `bgp_ls_originate_bgp_node()`，keepalive 及能力/组变更时重发本地 Node NLRI（**发包出口**，经 `midr_tlv_set_*` 读 `bgp->midr_info`，含 TLV 1185/1187）
- `bgpd.c:3937` —— `bgp_create()` 内 `bgp_ls_init(bgp)` 之后调 `bgp_midr_init(bgp)`
- `bgpd.c:4759` —— 清理路径 `bgp_ls_cleanup(bgp)` 之前调 `bgp_midr_finish(bgp)`
- `bgpd.c:9381` —— `bgp_midr_vty_init()` 注册 CLI

### MIDR 自定义 TLV（1185/1186/1187）

字段定义于 `bgp_ls_nlri.h`（`struct bgp_ls_attr` 的 `midr_*` 成员 + `BGP_LS_ATTR_MIDR_*_BIT` present 位）；**wire 编解码已完整实现于 `bgp_ls_nlri.c`**（编码约 2875、解码约 4474、parse 分发约 5649，TLV 1186/1187 带 seqno 回退保护）。

- 1185 group-id、1187 node-capability：挂在 **Node NLRI**，发包侧已接通。
- 1186 link-performance（delay/loss/bw_score/seqno）：挂在 **Link NLRI**，wire codec 已就绪，origination（E-1 构造 Link NLRI）**已接通并实测各节点 RIB 互见带 1186 的 Link NLRI**（json 看 `midrLinkPerf`，纯文本属性视图看 `MIDR Perf:`——两条渲染路径均已实现；**1188 transport 两条路径均不渲染**，排查 transport 只能靠 `show midr` 命令）。待办：编码口径对齐 spec（1114/1117/1186）+ 把 PM 合成指标换成真实探测值。

### 现状说明

MIDR 当前处于**骨架阶段**：NDS 节点表与定时器、收发包链路、CLI 已可运行；PM 探测为 stub（仅日志）；CL 的**双段决策编排已接通**（RECOMMEND/JOIN + join_phase，选群/入群判定的真实算法待队友填充）。**改动 MIDR 相关代码前应先读 `Other/接口设计文档v1_fixed.md`（组内权威）与 `MIDR说明与对接v1.md`**，避免与尚未落地的接口约定冲突。

## 测试 / 运行验证

用 containerlab 部署 `containerlab/topo.clab.yaml`（3 路由器 router1–router3，镜像 `frr-ubuntu20:latest`，各节点配置在 `configs/router*/frr.conf`）：

```bash
clab deploy -t containerlab/topo.clab.yaml
```

> 镜像 Dockerfile 不在本仓库内，需用户预先构建好 `frr-ubuntu20:latest`。

`configs/router1/frr.conf` 已含 `address-family link-state link-state` + `distribute bgp-fabric-link-state`，`midr group-id` 一行被注释，可作为启用 MIDR 的样板。

验证 MIDR：进容器执行 `vtysh`，运行 `show midr nodes`，观察各节点是否互相学习到对端 router-id / group-id / 能力；开 `debug bgp linkstate` 可看到 PM/CL 的 stub 日志。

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
- `midr-group-change-reconverge.md` —— **✅ 已实施（07-17）**：`midr group-id` 改组重收敛。手动改组=运维强制切换、CL 决策走 I-7，两通道共用编排核心 `midr_group_reconverge`（改群号+重通告→connect_group 建新群→按「邻接却已不同群」detach 拆旧群）；`on_node_nlri` 加对端改组对称反应；新增 `join_intent` 堵「手动换组后迟到 REP_LIST_RESP 重启 join」；顺手修 `midr_ctrl_connect_group` 漏置 `is_adjacent` 致会话泄漏的真 bug。10 节点旧败新过（含确定性 join-abort race）。LEAVE 分支仍 stub（离群后状态语义待 CL owner）。

## ⛔ 提交红线

TsingHua 是独立子仓库，**只能**用父仓库的专用命令提交：

```bash
SYNLS -thu "提交说明"
```

绝不可并入主同步（`SYNLS` 不带 `-thu`）或父仓库的 git 操作。
