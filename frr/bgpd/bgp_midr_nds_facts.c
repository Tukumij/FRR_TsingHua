// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * MIDR 本地事实表 + 单位换算 —— 对接第二组 7-24 topology 接口（轮 0 备料）
 *
 * 设计说明见 bgp_midr_nds_facts.h。轮 0 只建表与 helper，**无任何调用方**，
 * 故行为零变化；写入方在轮 1（node 上报线）/ 轮 2（link 上报线）接上。
 */

#include <zebra.h>

#include "log.h"
#include "memory.h"
#include "linklist.h"

#include "bgpd/bgpd.h"
#include "bgpd/bgp_midr.h"
#include "bgpd/bgp_midr_nds.h"
#include "bgpd/bgp_midr_nds_facts.h"

DEFINE_MTYPE_STATIC(BGPD, MIDR_NDS_FACTS, "MIDR NDS fact table");
DEFINE_MTYPE_STATIC(BGPD, MIDR_NDS_FACT_LINK, "MIDR NDS link fact");

/* ===========================================================================
 * 生命周期
 * =========================================================================*/

void midr_nds_facts_init(struct bgp *bgp)
{
	struct bgp_midr_nds *mi;
	struct midr_nds_facts *f;

	if (!bgp || !bgp->midr_nds_info || bgp->midr_nds_info->facts)
		return;

	mi = bgp->midr_nds_info;
	f = XCALLOC(MTYPE_MIDR_NDS_FACTS, sizeof(*f));
	f->links = list_new();
	/* node 事实留空：router-id 就绪后由 midr_nds_facts_node_refresh() 填
	 * （轮 1）。node_valid 为假期间不得上报。 */
	mi->facts = f;

	MIDR_LOG("MIDR facts: 本地事实表就绪 (instance %s)", bgp->name_pretty);
}

void midr_nds_facts_finish(struct bgp *bgp)
{
	struct bgp_midr_nds *mi;
	struct midr_nds_facts *f;
	struct listnode *node, *nnode;
	struct midr_nds_fact_link *fl;

	if (!bgp || !bgp->midr_nds_info || !bgp->midr_nds_info->facts)
		return;

	mi = bgp->midr_nds_info;
	f = mi->facts;

	for (ALL_LIST_ELEMENTS(f->links, node, nnode, fl))
		XFREE(MTYPE_MIDR_NDS_FACT_LINK, fl);
	list_delete(&f->links);

	XFREE(MTYPE_MIDR_NDS_FACTS, f);
	mi->facts = NULL;
}

static struct midr_nds_facts *facts_of(struct bgp *bgp)
{
	if (!bgp || !bgp->midr_nds_info)
		return NULL;

	return bgp->midr_nds_info->facts;
}

/* ===========================================================================
 * node 事实
 * =========================================================================*/

bool midr_nds_facts_node_refresh(struct bgp *bgp)
{
	struct bgp_midr_nds *mi;
	struct midr_nds_facts *f;
	struct midr_node_update next = {};
	uint32_t rid;

	f = facts_of(bgp);
	if (!f)
		return false;

	mi = bgp->midr_nds_info;

	/* node_id = 本机 router-id 的 s_addr 原值。第二组的校验拿
	 * ctx->bgp->router_id.s_addr 逐位比（他们 bgp_midr_input.c:227），
	 * 转主机序会对不上。router-id 为 0 时他们返回 -ENOENT。 */
	rid = bgp->router_id.s_addr;
	if (!rid) {
		if (f->node_valid) {
			/* router-id 撤了：事实作废，但保留 version 单调性 —— 轮 1
			 * 的调用方据 node_valid 决定发 withdraw。 */
			f->node_valid = false;
			MIDR_LOG("MIDR facts: router-id 撤销, node 事实作废");
			return true;
		}
		return false;
	}

	next.node_id = rid;
	next.group_id = mi->local_group_id;
	next.cap_flags = mi->local_capabilities; /* 附录 A：低 32 位放现有能力位 */

	if (mi->transport_addr_set) {
		next.has_transport_address = true;
		next.transport_address.ipa_type = IPADDR_V4;
		next.transport_address.ipaddr_v4 = mi->local_transport_addr;
	} else {
		/* 他们要求 has_transport_address 为假时 ipa_type 必须是
		 * IPADDR_NONE（不能留脏值），XCALLOC 的 0 正好是它。 */
		next.has_transport_address = false;
	}

	/* policy_state：MIDR_POLICY_ALLOWED == 0，即默认值。
	 * policy_tags：文档 §12「无已定义值时填 0」—— 第二组自己还没定义任何
	 * 取值，恒填 0，直到他们在附录里登记含义（计划 Q14）。 */
	next.policy_state = MIDR_POLICY_ALLOWED;
	next.policy_tags = 0;

	/* 逐字段比，只有实质变化才 version++（幂等，Q8 的频率控制天然满足）。
	 * version 不参与比较，故先拿旧值填上再比。 */
	next.version = f->node.version;
	if (f->node_valid && !memcmp(&f->node, &next, sizeof(next)))
		return false;

	next.version = f->node.version + 1;
	f->node = next;
	f->node_valid = true;

	MIDR_LOG("MIDR facts: node 事实更新 rid=%pI4 group=%u caps=0x%" PRIx64
		 " version=%" PRIu64,
		 &bgp->router_id, next.group_id, next.cap_flags, next.version);
	return true;
}

/* ===========================================================================
 * link 事实
 * =========================================================================*/

struct midr_nds_fact_link *midr_nds_facts_link_find(struct bgp *bgp,
						    uint32_t remote_node_id,
						    uint64_t link_id)
{
	struct midr_nds_facts *f = facts_of(bgp);
	struct listnode *node;
	struct midr_nds_fact_link *fl;

	if (!f)
		return NULL;

	for (ALL_LIST_ELEMENTS_RO(f->links, node, fl))
		if (fl->data.key.remote_node_id == remote_node_id &&
		    fl->data.key.link_id == link_id)
			return fl;

	return NULL;
}

struct midr_nds_fact_link *midr_nds_facts_link_get(struct bgp *bgp,
						   uint32_t remote_node_id,
						   uint64_t link_id)
{
	struct midr_nds_facts *f = facts_of(bgp);
	struct midr_nds_fact_link *fl;

	if (!f)
		return NULL;

	fl = midr_nds_facts_link_find(bgp, remote_node_id, link_id);
	if (fl)
		return fl;

	fl = XCALLOC(MTYPE_MIDR_NDS_FACT_LINK, sizeof(*fl));
	fl->data.key.local_node_id = bgp->router_id.s_addr;
	fl->data.key.remote_node_id = remote_node_id;
	fl->data.key.link_id = link_id;
	/* local_ifindex = 0：overlay 多跳链路出口由路由表现算、没有固定出接口，
	 * 文档约定填 0 = 不适用（Q16）。XCALLOC 已置 0。 */
	fl->data.policy_state = MIDR_POLICY_ALLOWED;
	fl->data.version = 1;
	listnode_add(f->links, fl);

	return fl;
}

void midr_nds_facts_link_del(struct bgp *bgp, struct midr_nds_fact_link *fl)
{
	struct midr_nds_facts *f = facts_of(bgp);

	if (!f || !fl)
		return;

	listnode_delete(f->links, fl);
	XFREE(MTYPE_MIDR_NDS_FACT_LINK, fl);
}

uint64_t midr_nds_facts_link_id(struct bgp *bgp, uint32_t remote_node_id)
{
	(void)bgp;
	(void)remote_node_id;

	/* 恒 0 —— 理由与将来换分配器的说明见头文件。 */
	return 0;
}

/* ===========================================================================
 * 单位换算
 * =========================================================================*/

uint32_t midr_nds_metric_rtt_us(const struct midr_nds_link_metrics *m)
{
	if (!m)
		return 0;

	return m->rtt_us; /* 内部已是微秒，平移 */
}

uint32_t midr_nds_metric_loss_ppm(const struct midr_nds_link_metrics *m)
{
	double ppm;

	if (!m || m->loss_rate <= 0.0)
		return 0;

	ppm = m->loss_rate * 1000000.0;
	if (ppm >= 999999.0)
		return 999999U; /* 他们是 >= 1e6 即 -EINVAL，夹在门槛内 */

	return (uint32_t)(ppm + 0.5);
}

uint32_t midr_nds_metric_bw_kbps(const struct midr_nds_link_metrics *m)
{
	static bool warned;

	(void)m; /* bw_score 无量纲，无法换成 kbps —— 见头文件 TODO（问题 #7） */

	if (!warned) {
		warned = true;
		zlog_warn("MIDR facts: available_bandwidth_kbps 用占位值 %u kbps 上报（PM 无真实带宽测量，等问题清单 #7 口径落定）",
			  MIDR_NDS_BW_KBPS_PLACEHOLDER);
	}

	return MIDR_NDS_BW_KBPS_PLACEHOLDER;
}

bool midr_nds_metrics_to_group2(const struct midr_nds_link_metrics *m,
				uint64_t seqno,
				struct midr_link_metrics *out)
{
	uint32_t rtt_us;

	if (!m || !out)
		return false;

	/* rtt == 0 = 还没探到（热身期 / 不可达）。「接口不定义 link_state，
	 * 探测中/热身中不提交」—— 正好对上我方「60s 热身、rtt=0 视为未探到」
	 * 的既有判据（Q16）。 */
	rtt_us = midr_nds_metric_rtt_us(m);
	if (!rtt_us)
		return false;

	/* 全丢：第二组要求转 withdraw，不许 upsert。 */
	if (m->loss_rate >= 1.0)
		return false;

	memset(out, 0, sizeof(*out));
	out->has_rtt_us = true;
	out->rtt_us = rtt_us;
	out->has_loss_ppm = true;
	out->loss_ppm = midr_nds_metric_loss_ppm(m);
	out->has_available_bandwidth_kbps = true;
	out->available_bandwidth_kbps = midr_nds_metric_bw_kbps(m);
	out->measurement_seqno = seqno;
	/* measurement_timestamp_ms 留 0：轮 2 接上报时由调用方按需填，避免在
	 * 换算层引进时间源。 */

	return true;
}
