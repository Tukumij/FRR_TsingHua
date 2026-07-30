// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * MIDR 本地事实表 —— 对接第二组 7-24 topology 接口（轮 0 备料）
 *
 * 第二组 7-24 版接口把第一组定为「事实提供方」：本机的 Node / Link 事实经
 * midr_topology_node_upsert() / midr_topology_link_upsert() 上报，NLRI 的
 * originate / 解析 / 传播 / 版本管理全归第二组。本文件就是那份「事实」在我方
 * 的权威副本：
 *
 *   - node 恒 1 个 —— 我们只拥有自己（计划 Q18；第二组 snapshot 消费侧硬编码
 *     node_count > 1 即 -EINVAL，见他们 bgp_midr_input.c:459）；
 *   - link 表只装 local_node_id == 自己 的**出向**链路（ownership 规则 Q2：
 *     有向链路 R1→R2 归 R1 所有，只有 R1 上报 / 撤销它）；
 *   - 每对象一个进程内单调递增 uint64 version（Q13），存在对象自己的
 *     .version 字段里，各自独立递增。
 *
 * 它同时是 (a) 之后一切 upsert 的源头，(b) 轮 3 midr_topology_snapshot_get()
 * 的底料。轮 0 只建表 + 换算 helper；写入方在轮 1（node）/ 轮 2（link）接上。
 *
 * 表项直接用第二组的 struct midr_node_update / midr_link_update 存，省掉一层
 * 转换：upsert 时整体递交，snapshot 时整体拷出。
 *
 * ⚠ 与 bgp_midr_group2_shim.c 的分工：那个文件是第二组接口的**假实现**、轮 4
 * 整份删除；本文件是我方长期件，删 shim 不会带走它。
 */

#ifndef _FRR_BGP_MIDR_NDS_FACTS_H
#define _FRR_BGP_MIDR_NDS_FACTS_H

#include <zebra.h>

#include "bgpd/bgpd.h"
#include "bgpd/bgp_midr.h" /* 第二组接口原型（原名拷入，以他们为准） */
#include "bgpd/bgp_midr_nds.h"

/*
 * 出向链路事实表的一个表项。data.key.local_node_id 恒为本机 router-id
 * （s_addr 原值，网络字节序 —— 第二组校验拿 ctx->bgp->router_id.s_addr 逐位比，
 * 不可转主机序）。
 */
struct midr_nds_fact_link {
	struct midr_link_update data;

	/* 已经成功 upsert 过一次。轮 2 用它区分「首次上报」与「更新」，并在链路
	 * 死掉时决定要不要发 withdraw（没报过就没什么可撤）。 */
	bool reported;
};

/* 本地事实表，挂 bgp->midr_nds_info->facts。 */
struct midr_nds_facts {
	/* 恒 1 个：我们自己。node_valid 为假时（router-id 尚未就绪）不得上报 ——
	 * 第二组对 local_node_id == 0 返回 -ENOENT。 */
	struct midr_node_update node;
	bool node_valid;

	/* struct midr_nds_fact_link *，出向链路 */
	struct list *links;

	/* 轮 3：每次 snapshot_get 递增，填 struct midr_topology_snapshot
	 * 的 snapshot_version。与各对象自己的 version 是两个东西。 */
	uint64_t snapshot_version;
};

/* ===========================================================================
 * 生命周期（由 bgp_midr_nds_init / _finish 调用）
 * =========================================================================*/

extern void midr_nds_facts_init(struct bgp *bgp);
extern void midr_nds_facts_finish(struct bgp *bgp);

/* ===========================================================================
 * node 事实（轮 1 接上报）
 * =========================================================================*/

/*
 * 按当前本地身份（router-id / group-id / capabilities / transport 地址）重建
 * node 事实。有实质变化则 node.version++ 并返回 true；无变化返回 false
 * （幂等，可随便多调）。
 */
extern bool midr_nds_facts_node_refresh(struct bgp *bgp);

/* ===========================================================================
 * link 事实（轮 2 接上报）
 * =========================================================================*/

extern struct midr_nds_fact_link *
midr_nds_facts_link_find(struct bgp *bgp, uint32_t remote_node_id,
			 uint64_t link_id);

/* 找不到就建一条（version 从 1 起）。返回 NULL 仅在事实表未就绪时。 */
extern struct midr_nds_fact_link *
midr_nds_facts_link_get(struct bgp *bgp, uint32_t remote_node_id,
			uint64_t link_id);

extern void midr_nds_facts_link_del(struct bgp *bgp,
				    struct midr_nds_fact_link *fl);

/*
 * Q15 的单一出口：link_id 分配。
 *
 * 目前**恒返回 0** —— overlay 链路按对端 router-id 建（PM 目标表一对一），每对
 * 节点恒一条逻辑链路，第二组文档明确允许固定填 0，且 0 是常量、自动满足「重启
 * 前后不变」的稳定性要求（他们按 (local, remote, link_id) 三元组识别链路，ID
 * 漂了会被当成两条：旧的成僵尸、新的从零攒历史）。
 *
 * 已核实他们的 midr_validate_link_update() 对 link_id 无任何约束
 * （bgp_midr_input.c:251），0 合法。
 *
 * 将来真出现平行链路（同一对节点两条链路）才需要真正的分配器 —— 那时只改这一处。
 */
extern uint64_t midr_nds_facts_link_id(struct bgp *bgp,
				       uint32_t remote_node_id);

/* ===========================================================================
 * 单位换算（计划 Q16+Q17：「本段唯一的真工作量」）
 * =========================================================================*/

/*
 * bw 占位值（kbps）。
 *
 * ⚠ 这不是测量值。我方 PM 只有 bw_score —— 由 rtt/loss 派生的无量纲合成分数
 * （bgp_midr_pm.h：loss 开方做分母），**没有任何 kbps 来源**。而第二组的
 * midr_validate_link_update() 要求 has_available_bandwidth_kbps 为真
 * **且** available_bandwidth_kbps != 0，否则 -EINVAL（bgp_midr_input.c:262-267）
 * —— 也就是说 bw 不是「可以先不填」，不填 link_upsert 直接失败。
 *
 * 所以过渡期填这个占位常量让上报链路能跑通，并在首次使用时 zlog_warn 一次，
 * 防止它静默混进联调。口径落定后删掉本常量、改 midr_nds_metric_bw_kbps()。
 *
 * TODO（问题清单 #7）：等第二组答复 —— ① cost 公式对带宽精度要求多高，
 * 「标称带宽 × (1−loss)」这类粗估行不行；② 过渡期允不允许先填配置的标称值。
 * 若答案是「必须真实测量」，则改 PM 补真带宽估计（归 PM owner 队友）。
 */
#define MIDR_NDS_BW_KBPS_PLACEHOLDER 1000000U /* 1 Gbps，纯占位 */

/* rtt：我方内部就是微秒（st_rtt_us / lt_rtt_us），直接平移。 */
extern uint32_t midr_nds_metric_rtt_us(const struct midr_nds_link_metrics *m);

/*
 * loss：我方是 0.0~1.0 的比例，×1e6 即 ppm。
 * 注意上限 —— 第二组是 loss_ppm >= 1000000 即 -EINVAL（**严格小于**，不是文档
 * 里写的「≤1e6」），所以 100% 丢包不能 upsert、必须走 withdraw。本函数把结果
 * 夹到 [0, 999999]，是否该 withdraw 由 midr_nds_metrics_to_group2() 判。
 */
extern uint32_t midr_nds_metric_loss_ppm(const struct midr_nds_link_metrics *m);

/* bw：见 MIDR_NDS_BW_KBPS_PLACEHOLDER。首次调用会 warn 一次。 */
extern uint32_t midr_nds_metric_bw_kbps(const struct midr_nds_link_metrics *m);

/*
 * 把我方一组链路指标换成第二组的 struct midr_link_metrics。
 *
 * 返回 false = **这条链路不该 upsert**，调用方应改发 withdraw 或干脆不报：
 *   - rtt_us == 0：还没探到（60s 热身期 / 目标不可达）。对上「接口不定义
 *     link_state，探测中/热身中不提交」的约定；
 *   - loss_rate >= 1.0：链路全丢，第二组要求转 withdraw。
 * 返回 true 时 *out 已填满，可直接塞进 struct midr_link_update.metrics。
 */
extern bool midr_nds_metrics_to_group2(const struct midr_nds_link_metrics *m,
				       uint64_t seqno,
				       struct midr_link_metrics *out);

#endif /* _FRR_BGP_MIDR_NDS_FACTS_H */
