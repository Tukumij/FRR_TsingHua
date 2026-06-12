# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## 仓库概述

本仓库是 **FRR（Free Range Routing）的 fork**（`frr/` 内为 `frr version 10.7.0-dev`），是一个**独立的 git 仓库**（remote: `Tukumij/FRR_TsingHua`），与父目录 `/home/scripts` 的脚本集合相互隔离。

自研重点是在 BGP 守护进程 `bgpd` 中、基于 BGP-LS（RFC 9552）实现一个名为 **MIDR** 的特性（清华项目）。

顶层结构：

- `frr/` —— FRR 源码及本项目改动（核心在 `frr/bgpd/`）
- `containerlab/` —— 3 路由器 BGP 测试拓扑，用于运行验证
- `NDS接口对接文档v1.md` —— NDS 子模块的接口设计草案

## 架构

### 基础层：BGP-LS（RFC 9552）

非本项目原创，是 MIDR 依赖的承载层。

- 文件：`frr/bgpd/bgp_ls.{c,h}`、`bgp_ls_nlri.{c,h}`、`bgp_ls_ted.{c,h}`（作者 Carmine Scarpitta）
- 新增地址族：`AFI_BGP_LS=4` / `SAFI_BGP_LS=8`（定义于 `frr/lib/zebra.h`），CLI 形式为 `address-family link-state link-state`
- 每个 BGP 实例的 BGP-LS 状态挂在 `bgp->ls_info`（`struct bgp_ls`，定义于 `bgp_ls.h`）：NLRI/属性哈希、TED，以及下文 MIDR 的节点表与定时器

### 核心层：MIDR 特性（本项目主体）

三个子模块，均已登记进 `frr/bgpd/subdir.am`：

1. **节点表** `bgp_midr_node.{c,h}`
   每个 BGP 实例一张以 `router_id` 为键的哈希表 `bgp->ls_info->midr_nodes`，由收到的 BGP-LS Node NLRI 填充（TLV 1185 = group-id，TLV 1187 = capabilities，带 seqno 防止能力回退）。两个定时器：keepalive（每 5s 重发本地 Node NLRI）、expire-check（>15s 未刷新则标记 inactive）。
   关键函数：`midr_node_list_update/remove`、`midr_local_node_update`、`midr_update_capability/group_id`、`midr_keepalive_start/stop`。

2. **控制层** `bgp_midr_ctrl.{c,h}`
   策略引擎 `midr_policy_should_peer()`，按节点表事件驱动 `peer_remote_as()` / `peer_delete()` 自动建立/拆除 eBGP 会话（multihop + 激活 BGP-LS 地址族）。
   注意：自动 peering 入口 `midr_ctrl_on_node_update()` 当前在 `bgp_midr_node.c:91` 被**注释掉**，自动建会话尚未启用。`midr_try_disconnect` 只拆除自己动态建立的会话（靠 `PEER_FLAG_CONFIG_NODE` 区分静态配置的邻居）。

3. **VTY** `bgp_midr_vty.{c,h}`
   命令：`midr group-id <N>`、`midr neighbor <IP> remote-as <ASN>`、`no midr neighbor <IP>`、`show midr neighbors`；由 `bgpd.c` 中的 `bgp_midr_vty_init()` 注册。

### 关键挂接点（理解数据流必读，跨多个文件）

- `bgp_ls.c:776` —— NLRI 解析路径调用 `midr_node_list_update()`（**收包入口**，远端 Node NLRI 进入节点表）
- `bgp_ls.c:906` —— `bgp_ls_init()` 内调用 `midr_keepalive_start()`（启动两个定时器）
- `bgp_ls.c:970` —— `bgp_ls_originate_bgp_node()`，keepalive 及能力/组变更时重新发起本地 Node NLRI（**发包出口**）
- `bgpd.c:9378` —— `bgp_midr_vty_init()` 注册 CLI
- `bgp_neighbor_store.{c,h}` —— 邻居信息存储辅助

### NDS 子模块（设计中，多为 stub）

`NDS接口对接文档v1.md` 描述 NDS 与 PM/CL 模块的接口（I-3/I-5、E-1、能力/链路状态更新、全局拓扑视图）。文档中的「当前代码缺口」「待讨论事项」表列出了尚未实现的函数（如 `midr_nds_on_link_update()`）。

**改动 MIDR 相关代码前应先读此文档**，避免与尚未落地的接口约定冲突。

## 构建

走 FRR 标准 autotools，在 `frr/` 目录下：

```bash
./bootstrap.sh && ./configure … && make
```

新增或改动 `bgpd/*.c` 时，**必须同步在 `bgpd/subdir.am` 中登记**（MIDR 三组文件已登记）。

## 测试 / 运行验证

用 containerlab 部署 `containerlab/topo.clab.yaml`（3 路由器 router1–router3，镜像 `frr-ubuntu20:latest`，各节点配置在 `configs/router*/frr.conf`）：

```bash
clab deploy -t containerlab/topo.clab.yaml
```

> 镜像 Dockerfile 不在本仓库内，需用户预先构建好 `frr-ubuntu20:latest`。

`configs/router1/frr.conf` 已包含 `address-family link-state link-state` + `distribute bgp-fabric-link-state`，其中 `midr group-id` 一行被注释，可作为启用 MIDR 的样板。

验证 MIDR：进入容器执行 `vtysh`，运行 `show midr neighbors`，观察各节点是否互相学习到对端的 router-id / group-id / 能力。

## ⛔ 提交红线

TsingHua 是独立子仓库，**只能**用父仓库的专用命令提交：

```bash
SYNLS -thu "提交说明"
```

绝不可并入主同步（`SYNLS` 不带 `-thu`）或父仓库的 git 操作。
