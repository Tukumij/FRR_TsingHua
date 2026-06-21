// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * MIDR core (NDS - Neighbor Discovery & Selection).
 *
 * Owns bgp->midr_info: the global view (node/link/group tables), the
 * node-table keepalive/expire timers (migrated from the old
 * bgp_midr_node.c), and the internal interfaces I-3 / I-5 / I-7 plus the
 * BGP-LS export E-1.
 *
 * Skeleton stage: node-table + timers are fully wired; PM/CL/E-1 bodies
 * are stubs that maintain just enough state to keep the call chain alive.
 */

#include <zebra.h>

#include "memory.h"
#include "frrevent.h"
#include "monotime.h"
#include "prefix.h"
#include "linklist.h"
#include "log.h"

#include "bgpd/bgpd.h"
#include "bgpd/bgp_ls.h"
#include "bgpd/bgp_ls_nlri.h"
#include "bgpd/bgp_midr.h"
#include "bgpd/bgp_midr_ctrl.h"
#include "bgpd/bgp_midr_cl.h"
#include "bgpd/bgp_midr_pm.h"
#include "bgpd/bgp_midr_tlv.h"
#include "bgpd/bgp_debug.h"

DEFINE_MTYPE_STATIC(BGPD, BGP_MIDR, "MIDR instance");
DEFINE_MTYPE_STATIC(BGPD, MIDR_GLOBAL_VIEW, "MIDR global view");
DEFINE_MTYPE_STATIC(BGPD, MIDR_NODE_ENTRY, "MIDR node entry");
DEFINE_MTYPE_STATIC(BGPD, MIDR_LINK_ENTRY, "MIDR link entry");

/* ===========================================================================
 * Hash helpers (node table is keyed by node_id prefix)
 * =========================================================================*/

unsigned int midr_node_hash_key(const struct midr_node_entry *e)
{
	return prefix_hash_key(&e->node_id);
}

int midr_node_hash_cmp(const struct midr_node_entry *a,
		       const struct midr_node_entry *b)
{
	return prefix_cmp(&a->node_id, &b->node_id);
}

/* ===========================================================================
 * Small helpers
 * =========================================================================*/

/* Build a host prefix (AF_INET/32) from a bare IPv4 address. */
static void midr_prefix_from_in_addr(struct prefix *p, struct in_addr addr)
{
	memset(p, 0, sizeof(*p));
	p->family = AF_INET;
	p->prefixlen = IPV4_MAX_BITLEN;
	p->u.prefix4 = addr;
}

static bool midr_prefix_is_self(struct bgp *bgp, const struct prefix *p)
{
	return p->family == AF_INET &&
	       IPV4_ADDR_SAME(&p->u.prefix4, &bgp->router_id);
}

/*
 * Effective locator for an entry: the real reachable address used to peer
 * with / probe / display the node.  Uses the advertised transport address
 * (TLV 1188) when present, otherwise falls back to node_id (router-id).
 */
void midr_node_get_locator(const struct midr_node_entry *e, struct prefix *out)
{
	if (e->has_transport_addr)
		midr_prefix_from_in_addr(out, e->transport_addr);
	else
		prefix_copy(out, &e->node_id);
}

/* ===========================================================================
 * Global view lifecycle
 * =========================================================================*/

static struct midr_global_view *midr_global_view_new(void)
{
	struct midr_global_view *gv;

	gv = XCALLOC(MTYPE_MIDR_GLOBAL_VIEW, sizeof(*gv));
	midr_node_hash_init(&gv->nodes);
	gv->links = list_new();
	gv->groups = NULL; /* skeleton: CL not wired yet */

	return gv;
}

static void midr_global_view_free(struct midr_global_view *gv)
{
	struct midr_node_entry *entry;
	struct listnode *node, *nnode;
	struct midr_link_entry *link;

	if (!gv)
		return;

	frr_each_safe (midr_node_hash, &gv->nodes, entry) {
		midr_node_hash_del(&gv->nodes, entry);
		XFREE(MTYPE_MIDR_NODE_ENTRY, entry);
	}
	midr_node_hash_fini(&gv->nodes);

	for (ALL_LIST_ELEMENTS(gv->links, node, nnode, link))
		XFREE(MTYPE_MIDR_LINK_ENTRY, link);
	list_delete(&gv->links);

	XFREE(MTYPE_MIDR_GLOBAL_VIEW, gv);
}

static struct midr_link_entry *
midr_global_view_find_link(struct midr_global_view *gv,
			   const struct prefix *node_id)
{
	struct listnode *node;
	struct midr_link_entry *link;

	for (ALL_LIST_ELEMENTS_RO(gv->links, node, link))
		if (prefix_same(&link->remote_node_id, node_id))
			return link;

	return NULL;
}

/* ===========================================================================
 * NDS node table
 * =========================================================================*/

/*
 * Coarse pre-filter for a freshly discovered remote node: decide whether it is
 * even worth probing.  Skeleton accepts every non-self node; real policy (path
 * crosses a tier-1 node, capability match, cross-group dedup, ...) lands later.
 * Note: this only gates whether we PROBE — the connect decision is separate.
 */
static bool midr_discovery_filter(struct bgp *bgp, struct midr_node_entry *entry)
{
	(void)bgp;
	if (entry->is_self)
		return false;
	/* TODO: real coarse-filter rules. */
	return true;
}

/*
 * Receive-side reaction for a node we just learned about via the BGP-LS flood
 * (the mirror image of the bootstrap join orchestration, but for a single
 * incoming node):
 *
 *   1. coarse filter  -> is it worth probing at all?
 *   2. I-1 PM probe   -> measure the link to its locator (TLV 1188)
 *   3. read back the metrics
 *   4. decide to peer -> metrics + its group-id vs ours
 *   5. connect        -> midr_ctrl_on_node_update()
 *   6. I-3 notify CL  -> let clustering re-evaluate (incl. our own group-id)
 *
 * Runs synchronously: the PM stub feeds its (synthetic) result straight back
 * through I-5 into the global view, so the link metrics are already present
 * right after midr_pm_add_target() returns.  When real (asynchronous) PM
 * lands, steps 3-6 move into an I-5 continuation.
 */
static void midr_nds_on_node_discovered(struct bgp *bgp,
					struct midr_node_entry *entry)
{
	struct bgp_midr *mi = bgp->midr_info;
	struct midr_link_entry *link;
	struct prefix locator;
	bool peer = false;

	/* 1. coarse filter */
	if (!midr_discovery_filter(bgp, entry))
		return;

	/* 2. I-1: probe the real reachable address, not the (unroutable) RID. */
	midr_node_get_locator(entry, &locator);
	midr_pm_add_target(bgp, &locator, MIDR_SRC_GOSSIP, entry->capabilities);

	/* 3. read back the measurement the PM stub just pushed via I-5. */
	link = midr_global_view_find_link(mi->global_view, &locator);

	/*
	 * 4. decide whether to peer.  Skeleton policy: only auto-peer nodes in
	 * our own group (a natural throttle so a newcomer is not dialled by every
	 * cross-group node).  Real metric thresholds + cross-group rules land
	 * with PM/CL; cross-group peering stays a clustering decision.
	 */
	if (link && link->status == MIDR_LINK_UP && entry->group_id != 0 &&
	    entry->group_id == mi->local_group_id)
		peer = true;

	if (BGP_DEBUG(linkstate, LINKSTATE))
		zlog_debug("MIDR discovery: node %pFX group %u (local %u) -> %s",
			   &entry->node_id, entry->group_id, mi->local_group_id,
			   peer ? "peer" : "view-only");

	/* 5. connect if decided (midr_ctrl_on_node_update applies its own policy). */
	if (peer)
		midr_ctrl_on_node_update(bgp, entry);

	/* 6. I-3: let CL re-evaluate, including whether OUR group should change. */
	midr_nds_notify_cl(bgp, MIDR_TRIGGER_NODE_CHANGE);
}

/*
 * Update or insert a node entry from a received Node NLRI.
 * Called from bgp_nlri_parse_ls() for UPDATE messages (receive entry point).
 这是AI自己写的函数
 */
void midr_nds_on_node_nlri(struct bgp *bgp, struct bgp_ls_nlri *nlri,
			   struct bgp_ls_attr *ls_attr)
{
	struct midr_global_view *gv;
	struct midr_node_entry key = {};
	struct midr_node_entry *entry;
	bool is_new = false;
	bool changed = false;

	if (!bgp || !bgp->midr_info || !nlri || !ls_attr)
		return;

	gv = bgp->midr_info->global_view;
	midr_prefix_from_in_addr(&key.node_id,
				 nlri->nlri_data.node.local_node.bgp_router_id);

	entry = midr_node_hash_find(&gv->nodes, &key);
	if (!entry) {
		entry = XCALLOC(MTYPE_MIDR_NODE_ENTRY, sizeof(*entry));
		entry->node_id = key.node_id;
		midr_node_hash_add(&gv->nodes, entry);
		is_new = true;
	}

	/* ASN from Node Descriptor (TLV 512) if present */
	if (CHECK_FLAG(nlri->nlri_data.node.local_node.present_tlvs,
		       BGP_LS_NODE_DESC_AS_BIT))
		entry->asn = nlri->nlri_data.node.local_node.asn;

	/* Group ID (TLV 1185) */
	if (CHECK_FLAG(ls_attr->present_tlvs, BGP_LS_ATTR_MIDR_GROUP_ID_BIT)) {
		if (entry->group_id != ls_attr->midr_group_id)
			changed = true;
		entry->group_id = ls_attr->midr_group_id;
	}

	/* Node Capability (TLV 1187) — only accept newer seqno */
	if (CHECK_FLAG(ls_attr->present_tlvs,
		       BGP_LS_ATTR_MIDR_NODE_CAPABILITY_BIT)) {
		if (ls_attr->midr_cap_seqno > entry->cap_seqno) {
			if (entry->capabilities != ls_attr->midr_node_caps)
				changed = true;
			entry->capabilities = ls_attr->midr_node_caps;
			entry->cap_seqno = ls_attr->midr_cap_seqno;
		}
	}

	/* Transport Address (TLV 1188) — locator for peering/probe/display */
	if (CHECK_FLAG(ls_attr->present_tlvs,
		       BGP_LS_ATTR_MIDR_TRANSPORT_ADDR_BIT)) {
		entry->transport_addr = ls_attr->midr_transport_addr;
		entry->has_transport_addr = true;
	}

	entry->last_seen = monotime(NULL);
	entry->is_self = midr_prefix_is_self(bgp, &entry->node_id);

	/*
	 * Receive-side reaction.  A keepalive refresh of an already-known node
	 * (neither new nor changed) only bumps last_seen above and is ignored
	 * here, so the reaction chain is not re-run every 5s.  Our own NLRI
	 * (looped back) is skipped too.
	 */
	if (!entry->is_self) {
		if (is_new)
			midr_nds_on_node_discovered(bgp, entry);
		else if (changed)
			midr_nds_notify_cl(bgp, MIDR_TRIGGER_NODE_CHANGE);
	}
}

/* Remove a node entry on a Node NLRI WITHDRAW. */
void midr_nds_on_node_withdraw(struct bgp *bgp, struct bgp_ls_nlri *nlri)
{
	struct midr_global_view *gv;
	struct midr_node_entry key = {};
	struct midr_node_entry *entry;

	if (!bgp || !bgp->midr_info || !nlri)
		return;

	gv = bgp->midr_info->global_view;
	midr_prefix_from_in_addr(&key.node_id,
				 nlri->nlri_data.node.local_node.bgp_router_id);

	entry = midr_node_hash_find(&gv->nodes, &key);
	if (!entry)
		return;

	/* I-2: tell PM to stop probing this node (uses its locator). */
	struct prefix locator;

	midr_node_get_locator(entry, &locator);
	midr_pm_remove_target(bgp, &locator, MIDR_STOP_GRACEFUL_SHUTDOWN);

	midr_ctrl_on_node_remove(bgp, entry);
	midr_node_hash_del(&gv->nodes, entry);
	XFREE(MTYPE_MIDR_NODE_ENTRY, entry);

	/* I-3: node membership changed */
	midr_nds_notify_cl(bgp, MIDR_TRIGGER_NODE_CHANGE);
}

/*
 * Refresh the local self-entry from local configuration.
 * Called after bgp_ls_originate_bgp_node() succeeds.
 */
void midr_nds_local_node_update(struct bgp *bgp)
{
	struct midr_global_view *gv;
	struct midr_node_entry key = {};
	struct midr_node_entry *entry;

	if (!bgp || !bgp->midr_info)
		return;

	gv = bgp->midr_info->global_view;
	midr_prefix_from_in_addr(&key.node_id, bgp->router_id);

	entry = midr_node_hash_find(&gv->nodes, &key);
	if (!entry) {
		entry = XCALLOC(MTYPE_MIDR_NODE_ENTRY, sizeof(*entry));
		entry->node_id = key.node_id;
		entry->is_self = true;
		midr_node_hash_add(&gv->nodes, entry);
	}

	entry->asn = bgp->as;
	entry->group_id = bgp->midr_info->local_group_id;
	entry->capabilities = bgp->midr_info->local_capabilities;
	if (bgp->midr_info->transport_addr_set) {
		entry->transport_addr = bgp->midr_info->local_transport_addr;
		entry->has_transport_addr = true;
	}
	entry->last_seen = monotime(NULL);
	entry->is_self = true;
}

void midr_nds_set_capability(struct bgp *bgp, uint32_t new_caps)
{
	if (!bgp || !bgp->midr_info)
		return;

	bgp->midr_info->local_capabilities = new_caps;
	midr_propagate_self(bgp, MIDR_ORIGIN_CAP_UPDATE);
}

void midr_nds_set_group_id(struct bgp *bgp, uint32_t new_gid)
{
	if (!bgp || !bgp->midr_info)
		return;

	bgp->midr_info->local_group_id = new_gid;
	midr_propagate_self(bgp, MIDR_ORIGIN_GROUP_UPDATE);
}

static const char *midr_origin_reason_str(enum midr_origin_reason reason)
{
	switch (reason) {
	case MIDR_ORIGIN_INIT:
		return "init";
	case MIDR_ORIGIN_KEEPALIVE:
		return "keepalive";
	case MIDR_ORIGIN_GROUP_UPDATE:
		return "group-update";
	case MIDR_ORIGIN_CAP_UPDATE:
		return "cap-update";
	case MIDR_ORIGIN_TRANSPORT_UPDATE:
		return "transport-update";
	case MIDR_ORIGIN_REJOIN:
		return "rejoin";
	case MIDR_ORIGIN_LEAVE:
		return "leave";
	}
	return "unknown";
}

/*
 * Advertise (or, for LEAVE, withdraw) our own Node NLRI.  The single MIDR
 * egress point: every self-origination flows through here so the shutdown
 * guard and logging live in one place.  A withdraw is always honoured; a
 * re-origination is suppressed while gracefully shut down (otherwise a later
 * cap/group/transport change would silently undo a `midr shutdown`).
 */
void midr_propagate_self(struct bgp *bgp, enum midr_origin_reason reason)
{
	struct bgp_midr *mi;

	if (!bgp || !bgp->midr_info)
		return;
	mi = bgp->midr_info;

	if (reason == MIDR_ORIGIN_LEAVE) {
		bgp_ls_withdraw_bgp_node(bgp);
	} else {
		if (mi->shutdown) {
			if (BGP_DEBUG(linkstate, LINKSTATE))
				zlog_debug("MIDR: propagate-self (%s) suppressed while shut down",
					   midr_origin_reason_str(reason));
			return;
		}
		bgp_ls_originate_bgp_node(bgp);
	}

	if (BGP_DEBUG(linkstate, LINKSTATE))
		zlog_debug("MIDR: propagate-self reason=%s",
			   midr_origin_reason_str(reason));
}

/* ===========================================================================
 * Timers
 * =========================================================================*/

/*
 * Expire-check timer: drop remote nodes not refreshed within the expiry
 * window.  Staleness is measured purely on the local clock (last_seen is
 * stamped at receive time), so cross-node clock skew is irrelevant.
 */
static void midr_expire_check_timer(struct event *t)
{
	struct bgp *bgp = EVENT_ARG(t);
	struct bgp_midr *mi = bgp->midr_info;
	struct midr_node_entry *entry;
	time_t now = monotime(NULL);

	frr_each_safe (midr_node_hash, &mi->global_view->nodes, entry) {
		if (entry->is_self)
			continue;
		if (now - entry->last_seen > MIDR_NODE_EXPIRE_TIME) {
			struct prefix locator;

			if (BGP_DEBUG(linkstate, LINKSTATE))
				zlog_debug("MIDR: node %pFX (group %u) expired",
					   &entry->node_id, entry->group_id);
			/* I-2: stop probing the expired node (by its locator). */
			midr_node_get_locator(entry, &locator);
			midr_pm_remove_target(bgp, &locator,
					      MIDR_STOP_KEEPALIVE_TIMEOUT);
			midr_ctrl_on_node_remove(bgp, entry);
			midr_node_hash_del(&mi->global_view->nodes, entry);
			XFREE(MTYPE_MIDR_NODE_ENTRY, entry);
			/* I-3: node membership changed */
			midr_nds_notify_cl(bgp, MIDR_TRIGGER_NODE_CHANGE);
		}
	}

	event_add_timer(bm->master, midr_expire_check_timer, bgp,
			MIDR_EXPIRE_CHECK_INTERVAL, &mi->t_expire_check);
}

/*
 * Keepalive timer: re-originate the local Node NLRI (TLV 1185/1187) so
 * remote nodes keep our entry fresh.
 */
static void midr_keepalive_timer(struct event *t)
{
	struct bgp *bgp = EVENT_ARG(t);
	struct bgp_midr *mi = bgp->midr_info;

	/* The shutdown guard lives in midr_propagate_self() now, so a graceful
	 * `midr shutdown` is not undone by this 5s refresh. */
	midr_propagate_self(bgp, MIDR_ORIGIN_KEEPALIVE);

	event_add_timer(bm->master, midr_keepalive_timer, bgp,
			MIDR_KEEPALIVE_INTERVAL, &mi->t_keepalive);
}

/*
 * Periodic-sync timer: hand the global view to CL for a full re-evaluation
 * on a fixed cadence (independent of probe/membership events).
 */
static void midr_periodic_sync_timer(struct event *t)
{
	struct bgp *bgp = EVENT_ARG(t);
	struct bgp_midr *mi = bgp->midr_info;

	midr_nds_notify_cl(bgp, MIDR_TRIGGER_PERIODIC_SYNC);

	event_add_timer(bm->master, midr_periodic_sync_timer, bgp,
			MIDR_PERIODIC_SYNC_INTERVAL, &mi->t_periodic_sync);
}

/* ===========================================================================
 * I-5: PM -> NDS, link state update
 * =========================================================================*/

/*
 * E-1: export short-term link metrics as TLV 1186 on the corresponding
 * Link NLRI.  Finds the BGP peer whose remote_id matches link->remote_node_id,
 * builds a bgp_ls_attr carrying TLV 1186, and calls
 * bgp_ls_originate_bgp_link() to upsert the Link NLRI in the BGP-LS RIB.
 *
 * loss_rate (double 0.0-1.0) is scaled to micro-units (×10^6) for the
 * uint32_t wire field, matching RFC 7471 millionths-of-loss convention.
 */
struct peer *midr_node_established_peer(struct bgp *bgp,
				       const struct prefix *node_id)
{
	struct peer *peer;
	struct listnode *node;

	/* Locate the BGP peer by its advertised router-id (TLV 516). */
	for (ALL_LIST_ELEMENTS_RO(bgp->peer, node, peer)) {
		if (CHECK_FLAG(peer->sflags, PEER_STATUS_GROUP))
			continue;
		if (peer->connection->status != Established)
			continue;
		if (peer->remote_id.s_addr == node_id->u.prefix4.s_addr)
			return peer;
	}

	return NULL;
}

static void midr_e1_write_to_bgpls(struct bgp *bgp, struct midr_link_entry *link)
{
	struct peer *peer;
	struct bgp_ls_attr *ls_attr;

	peer = midr_node_established_peer(bgp, &link->remote_node_id);
	if (!peer) {
		if (BGP_DEBUG(linkstate, LINKSTATE))
			zlog_debug(
				"MIDR E-1: no established peer for node %pFX, skipping",
				&link->remote_node_id);
		return;
	}

	ls_attr = bgp_ls_attr_alloc();
	bgp->midr_info->perf_seqno++;
	midr_tlv_set_link_perf(ls_attr, link->short_term.rtt_us,
			       (uint32_t)(link->short_term.loss_rate * 1e6),
			       link->short_term.bw_score,
			       (uint64_t)bgp->midr_info->perf_seqno);

	bgp_ls_originate_bgp_link(bgp, peer, ls_attr);
	bgp_ls_attr_free(ls_attr);

	if (BGP_DEBUG(linkstate, LINKSTATE))
		zlog_debug(
			"MIDR E-1: exported TLV 1186 for link to %pFX (rtt=%uus loss=%.4f bw=%u seqno=%u)",
			&link->remote_node_id, link->short_term.rtt_us,
			link->short_term.loss_rate, link->short_term.bw_score,
			bgp->midr_info->perf_seqno);
}

void midr_nds_on_link_update(struct bgp *bgp, const struct prefix *node_id,
			     enum midr_link_status status,
			     uint32_t consecutive_failures,
			     const struct midr_link_metrics *short_term,
			     const struct midr_link_metrics *long_term)
{
	struct bgp_midr *mi;
	struct midr_link_entry *link;

	if (!bgp || !bgp->midr_info || !node_id)
		return;

	mi = bgp->midr_info;

	link = midr_global_view_find_link(mi->global_view, node_id);
	if (!link) {
		link = XCALLOC(MTYPE_MIDR_LINK_ENTRY, sizeof(*link));
		prefix_copy(&link->remote_node_id, node_id);
		listnode_add(mi->global_view->links, link);
	}

	link->status = status;
	link->consecutive_failures = consecutive_failures;
	link->last_probe_time = monotime(NULL);
	if (short_term)
		link->short_term = *short_term;
	if (long_term)
		link->long_term = *long_term;

	/* E-1: write short-term metrics into BGP-LS */
	midr_e1_write_to_bgpls(bgp, link);

	/* I-3: hand the updated global view to the clustering module */
	midr_nds_notify_cl(bgp, status == MIDR_LINK_DOWN
					? MIDR_TRIGGER_NODE_CHANGE
					: MIDR_TRIGGER_REP_PROBE_DONE);
}

/* ===========================================================================
 * I-3: NDS -> CL
 * =========================================================================*/

void midr_nds_notify_cl(struct bgp *bgp, enum midr_trigger_type trigger)
{
	struct bgp_midr *mi = bgp->midr_info;

	if (mi && mi->cl_callback)
		mi->cl_callback(bgp, trigger, mi->global_view);
}

/* ===========================================================================
 * I-7: CL -> NDS, apply a clustering decision
 * =========================================================================*/

void midr_originate_group_update(struct bgp *bgp, uint32_t new_group_id,
				 uint32_t old_group_id)
{
	if (!bgp || !bgp->midr_info)
		return;

	bgp->midr_info->local_group_id = new_group_id;

	/* Re-originate the local Node NLRI carrying the new TLV 1185 */
	midr_propagate_self(bgp, MIDR_ORIGIN_GROUP_UPDATE);

	if (BGP_DEBUG(linkstate, LINKSTATE))
		zlog_debug("MIDR: group-id %u -> %u re-originated", old_group_id,
			   new_group_id);
}

void midr_nds_on_cluster_decision(struct bgp *bgp,
				  const struct midr_cluster_decision *decision)
{
	struct bgp_midr *mi;

	if (!bgp || !bgp->midr_info || !decision)
		return;

	mi = bgp->midr_info;

	switch (decision->decision_type) {
	case MIDR_DECISION_RECOMMEND:
		/* TODO: request member list + probe via PM (I-1) */
		zlog_debug("MIDR I-7: RECOMMEND rep %pFX (stub)",
			   &decision->recommended_rep);
		break;
	case MIDR_DECISION_JOIN:
		mi->local_group_id = decision->new_group_id;
		midr_originate_group_update(bgp, decision->new_group_id,
					    decision->old_group_id);
		break;
	case MIDR_DECISION_LEAVE:
		/* TODO: withdraw group-id, stop related probes (I-2) */
		zlog_debug("MIDR I-7: LEAVE group %u (stub)",
			   decision->old_group_id);
		break;
	case MIDR_DECISION_SPLIT:
		midr_originate_group_update(bgp, decision->new_group_id,
					    decision->old_group_id);
		break;
	case MIDR_DECISION_CREATE:
		mi->local_group_id = decision->new_group_id;
		midr_originate_group_update(bgp, decision->new_group_id, 0);
		break;
	}
}

/* ===========================================================================
 * New-node join (bootstrap)
 *
 * Orchestration main line that ties the otherwise-isolated interfaces
 * together so a freshly-booted node joins the network automatically:
 *   coarse filter -> PM probe (I-1) -> CL (I-3) -> JOIN (I-7) -> connect
 * members.  Triggered by `midr bootstrap <IP> remote-as <ASN>` (command O).
 * =========================================================================*/

/* Poll interval / cap while waiting for the bootstrap BGP-LS session. */
#define MIDR_JOIN_POLL_INTERVAL 3 /* seconds */
#define MIDR_JOIN_MAX_RETRIES	10

/*
 * Step 1: read the node list.  In the BGP-LS reuse model the list has
 * already arrived — the bootstrap dumped its Node NLRIs into our node table
 * when the BGP-LS session came up.  This just reports what is there; it is
 * the seam where a custom "request node list" message would later plug in.
 */
static unsigned int midr_join_request_node_list(struct bgp *bgp)
{
	struct midr_node_entry *entry;
	unsigned int n = 0;

	frr_each (midr_node_hash, &bgp->midr_info->global_view->nodes, entry) {
		if (entry->is_self)
			continue;
		n++;
	}

	zlog_info("MIDR JOIN: node list ready via BGP-LS dump (%u nodes)", n);
	return n;
}

/*
 * Step 2: coarse policy filter (粗筛).  Skeleton: accept every non-self
 * node.  Returns a newly allocated list of borrowed midr_node_entry *
 * (caller list_delete()s the list; the entries stay owned by the hash).
 */
static struct list *midr_join_filter_candidates(struct bgp *bgp)
{
	struct list *candidates = list_new();
	struct midr_node_entry *entry;

	frr_each (midr_node_hash, &bgp->midr_info->global_view->nodes, entry) {
		if (entry->is_self)
			continue;
		/* TODO: real filtering (path crosses a tier-1 node, capability
		 * match, dedup across groups, ...).  Skeleton accepts all. */
		listnode_add(candidates, entry);
	}

	zlog_info("MIDR JOIN: coarse filter -> %d candidates",
		  candidates->count);
	return candidates;
}

/* Step 7: tell the bootstrap we joined so it can gossip (stub). */
static void midr_join_notify_bootstrap(struct bgp *bgp)
{
	(void)bgp;
	zlog_info("MIDR JOIN: notify bootstrap + gossip (stub, not implemented)");
}

/*
 * The join orchestration main line.  Runs to completion inside one event
 * callback (never yields), so the borrowed node pointers in the candidate
 * list stay valid throughout.
 */
static void midr_join_start(struct bgp *bgp)
{
	struct bgp_midr *mi = bgp->midr_info;
	struct list *candidates;
	struct listnode *node;
	struct midr_node_entry *cand;

	zlog_info("MIDR JOIN: starting join via bootstrap %pSU",
		  &mi->bootstrap_su);

	/* 1. node list (already delivered by the BGP-LS dump) */
	if (midr_join_request_node_list(bgp) == 0) {
		zlog_info("MIDR JOIN: no nodes learned yet, aborting");
		return;
	}

	/* 2. coarse filter */
	candidates = midr_join_filter_candidates(bgp);
	if (list_isempty(candidates)) {
		list_delete(&candidates);
		return;
	}

	/* 3. performance measurement (I-1); the PM stub synthesizes metrics
	 * and feeds them back via I-5, populating the global view's links.
	 * Probe the node's real reachable address (TLV 1188), not router-id. */
	mi->join_in_progress = true;
	for (ALL_LIST_ELEMENTS_RO(candidates, node, cand)) {
		struct prefix locator;

		midr_node_get_locator(cand, &locator);
		midr_pm_add_target(bgp, &locator, MIDR_SRC_BOOTSTRAP,
				   cand->capabilities);
	}
	zlog_info("MIDR JOIN: I-1 probe started for %d candidates",
		  candidates->count);

	/* 4. hand the populated view to CL (I-3).  CL picks a group and
	 * produces a JOIN/CREATE decision through I-7 synchronously, which
	 * sets mi->local_group_id. */
	midr_nds_notify_cl(bgp, MIDR_TRIGGER_MEMBER_PROBE_DONE);
	mi->join_group_id = mi->local_group_id;

	/* 6. connect to every member of the joined group */
	mi->join_members = midr_ctrl_connect_group(bgp, mi->join_group_id);
	zlog_info("MIDR JOIN: connecting to %u members of group %u",
		  mi->join_members, mi->join_group_id);

	/* 7. notify bootstrap / gossip (stub) */
	midr_join_notify_bootstrap(bgp);

	mi->join_in_progress = false;
	list_delete(&candidates);

	zlog_info("MIDR JOIN: done (group %u, %u members)", mi->join_group_id,
		  mi->join_members);
}

/*
 * Readiness poll.  Building the BGP session to the bootstrap and receiving
 * its node-table dump is asynchronous (takes a few seconds), so we cannot
 * run the join the instant the command returns — the node table is still
 * empty.  This timer polls until the BGP-LS session is up before starting.
 */
static void midr_bootstrap_timer(struct event *t)
{
	struct bgp *bgp = EVENT_ARG(t);
	struct bgp_midr *mi = bgp->midr_info;
	struct peer *peer;

	peer = peer_lookup(bgp, &mi->bootstrap_su);
	if (peer && peer->connection->status == Established &&
	    peer->afc_nego[AFI_BGP_LS][SAFI_BGP_LS]) {
		zlog_info("MIDR JOIN: bootstrap %pSU ready (BGP-LS up), starting join",
			  &mi->bootstrap_su);
		midr_join_start(bgp);
		return; /* one-shot: do not re-arm */
	}

	if (++mi->join_retries > MIDR_JOIN_MAX_RETRIES) {
		zlog_warn("MIDR JOIN: bootstrap %pSU not ready after %d tries, giving up",
			  &mi->bootstrap_su, mi->join_retries);
		return;
	}

	zlog_info("MIDR JOIN: waiting for bootstrap %pSU BGP-LS session (try %d)",
		  &mi->bootstrap_su, mi->join_retries);
	event_add_timer(bm->master, midr_bootstrap_timer, bgp,
			MIDR_JOIN_POLL_INTERVAL, &mi->t_bootstrap);
}

void midr_join_via_bootstrap(struct bgp *bgp, const union sockunion *su,
			     as_t asn)
{
	struct bgp_midr *mi;
	as_t remote_as = asn;
	struct peer *peer;
	int ret;

	if (!bgp || !bgp->midr_info || !su)
		return;

	mi = bgp->midr_info;
	mi->bootstrap_su = *su;
	mi->bootstrap_asn = asn;
	mi->bootstrap_set = true;
	mi->join_retries = 0;

	/* Establish a BGP-LS session directly to the bootstrap node. */
	ret = peer_remote_as(bgp, (union sockunion *)su, NULL, &remote_as,
			     AS_EXTERNAL, NULL);
	if (ret != 0) {
		zlog_warn("MIDR JOIN: peer_remote_as(bootstrap %pSU AS %u) failed: %d",
			  su, asn, ret);
		return;
	}

	peer = peer_lookup(bgp, (union sockunion *)su);
	if (peer) {
		peer_ebgp_multihop_set(peer, MAXTTL);
		peer_activate(peer, AFI_BGP_LS, SAFI_BGP_LS);
	}

	zlog_info("MIDR JOIN: bootstrap %pSU AS %u configured, waiting for BGP-LS",
		  su, asn);

	/* Poll until the BGP-LS session is up + table dumped, then join. */
	event_add_timer(bm->master, midr_bootstrap_timer, bgp,
			MIDR_JOIN_POLL_INTERVAL, &mi->t_bootstrap);
}

/* ===========================================================================
 * Module lifecycle
 * =========================================================================*/

void bgp_midr_init(struct bgp *bgp)
{
	struct bgp_midr *mi;

	if (bgp->inst_type != BGP_INSTANCE_TYPE_DEFAULT)
		return;

	mi = XCALLOC(MTYPE_BGP_MIDR, sizeof(*mi));
	mi->bgp = bgp;
	mi->global_view = midr_global_view_new();
	mi->probe_contexts = NULL; /* PM: created on demand (skeleton) */
	mi->local_group_id = 0;
	mi->local_capabilities = 0;
	mi->group_reps = list_new();
	mi->perf_seqno = 0;
	mi->cap_seqno = 0;

	bgp->midr_info = mi;

	/* CL registers its global-view callback */
	midr_cl_init(bgp);

	/* Open the peer-request UDP control channel (bidirectional build-up) */
	midr_ctrl_init(bgp);

	/* PM arms its periodic probe-of-connected-nodes timer (I-1 loop) */
	midr_pm_init(bgp);

	/* Arm node-table keepalive / expire-check + CL periodic-sync timers */
	event_add_timer(bm->master, midr_keepalive_timer, bgp,
			MIDR_KEEPALIVE_INTERVAL, &mi->t_keepalive);
	event_add_timer(bm->master, midr_expire_check_timer, bgp,
			MIDR_EXPIRE_CHECK_INTERVAL, &mi->t_expire_check);
	event_add_timer(bm->master, midr_periodic_sync_timer, bgp,
			MIDR_PERIODIC_SYNC_INTERVAL, &mi->t_periodic_sync);

	zlog_info("MIDR: module initialized for instance %s",
		  bgp->name_pretty);
}

void bgp_midr_finish(struct bgp *bgp)
{
	struct bgp_midr *mi;

	if (!bgp || !bgp->midr_info)
		return;

	mi = bgp->midr_info;

	event_cancel(&mi->t_keepalive);
	event_cancel(&mi->t_expire_check);
	event_cancel(&mi->t_periodic_sync);
	event_cancel(&mi->t_probe_timeout);
	event_cancel(&mi->t_bootstrap);

	/* Stop PM periodic probe timer */
	midr_pm_finish(bgp);

	/* Close the peer-request UDP control channel */
	midr_ctrl_finish(bgp);

	midr_global_view_free(mi->global_view);
	if (mi->group_reps)
		list_delete(&mi->group_reps);

	XFREE(MTYPE_BGP_MIDR, mi);
	bgp->midr_info = NULL;

	zlog_info("MIDR: module terminated for instance %s",
		  bgp->name_pretty);
}
