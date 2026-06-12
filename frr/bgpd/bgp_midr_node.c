// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * MIDR Node List implementation.
 *
 * Maintains a per-BGP-instance hash table of known MIDR nodes.
 * Entries are populated from BGP-LS Node NLRIs carrying TLV 1185/1187.
 * Two timers keep the table fresh:
 *   - keepalive : periodically re-originates the local Node NLRI
 *   - expire    : marks entries that have not been refreshed as inactive
 */

#include <zebra.h>

#include "memory.h"
#include "frrevent.h"
#include "jhash.h"
#include "monotime.h"

#include "bgpd/bgpd.h"
#include "bgpd/bgp_ls.h"
#include "bgpd/bgp_ls_nlri.h"
#include "bgpd/bgp_midr_node.h"
#include "bgpd/bgp_midr_ctrl.h"
#include "bgpd/bgp_debug.h"

DEFINE_MTYPE_STATIC(BGPD, BGP_MIDR_NODE, "MIDR node entry");

/* ===========================================================================
 * Hash helpers
 * =========================================================================*/

unsigned int midr_node_hash_key(const struct midr_node_entry *e)
{
	return jhash_1word(e->router_id.s_addr, 0x5a5a5a5aU);
}

int midr_node_hash_cmp(const struct midr_node_entry *a,
		       const struct midr_node_entry *b)
{
	return IPV4_ADDR_SAME(&a->router_id, &b->router_id) ? 0 : 1;
}

/* ===========================================================================
 * Node table operations
 * =========================================================================*/

/*
 * Update or insert a node entry from a received Node NLRI.
 * Called from bgp_nlri_parse_ls() for UPDATE messages.
 */
void midr_node_list_update(struct bgp *bgp, struct bgp_ls_nlri *nlri,
			   struct bgp_ls_attr *ls_attr)
{
	struct midr_node_entry key = {};
	struct midr_node_entry *entry;

	if (!bgp || !bgp->ls_info || !nlri || !ls_attr)
		return;

	key.router_id = nlri->nlri_data.node.local_node.bgp_router_id;

	entry = midr_node_hash_find(&bgp->ls_info->midr_nodes, &key);
	if (!entry) {
		entry = XCALLOC(MTYPE_BGP_MIDR_NODE, sizeof(*entry));
		entry->router_id = key.router_id;
		midr_node_hash_add(&bgp->ls_info->midr_nodes, entry);
	}

	/* Update ASN from Node Descriptor if present */
	if (CHECK_FLAG(nlri->nlri_data.node.local_node.present_tlvs,
		       BGP_LS_NODE_DESC_AS_BIT))
		entry->asn = nlri->nlri_data.node.local_node.asn;

	/* Update Group ID (TLV 1185) */
	if (CHECK_FLAG(ls_attr->present_tlvs, BGP_LS_ATTR_MIDR_GROUP_ID_BIT))
		entry->group_id = ls_attr->midr_group_id;

	/* Update Node Capability (TLV 1187) — only if seqno is newer */
	if (CHECK_FLAG(ls_attr->present_tlvs,
		       BGP_LS_ATTR_MIDR_NODE_CAPABILITY_BIT)) {
		if (ls_attr->midr_cap_seqno > entry->cap_seqno) {
			entry->capabilities = ls_attr->midr_node_caps;
			entry->cap_seqno = ls_attr->midr_cap_seqno;
		}
	}

	entry->last_seen = monotime(NULL);
	entry->is_active = true;
	entry->is_self = IPV4_ADDR_SAME(&entry->router_id, &bgp->router_id);

	// midr_ctrl_on_node_update(bgp, entry);
}

/*
 * Remove a node entry on receiving a WITHDRAW for the Node NLRI.
 */
void midr_node_list_remove(struct bgp *bgp, struct bgp_ls_nlri *nlri)
{
	struct midr_node_entry key = {};
	struct midr_node_entry *entry;

	if (!bgp || !bgp->ls_info || !nlri)
		return;

	key.router_id = nlri->nlri_data.node.local_node.bgp_router_id;

	entry = midr_node_hash_find(&bgp->ls_info->midr_nodes, &key);
	if (!entry)
		return;

	midr_node_hash_del(&bgp->ls_info->midr_nodes, entry);
	XFREE(MTYPE_BGP_MIDR_NODE, entry);
}

/*
 * Free every entry in the node table.
 * Called from bgp_ls_cleanup() before midr_node_hash_fini().
 */
void midr_node_list_clear(struct bgp *bgp)
{
	struct midr_node_entry *entry;

	if (!bgp || !bgp->ls_info)
		return;

	frr_each_safe (midr_node_hash, &bgp->ls_info->midr_nodes, entry) {
		midr_node_hash_del(&bgp->ls_info->midr_nodes, entry);
		XFREE(MTYPE_BGP_MIDR_NODE, entry);
	}
}

/*
 * Refresh the self-entry from local configuration.
 * Called after bgp_ls_originate_bgp_node() succeeds and from
 * midr_keepalive_timer() to keep last_seen current.
 */
void midr_local_node_update(struct bgp *bgp)
{
	struct midr_node_entry key = {};
	struct midr_node_entry *entry;

	if (!bgp || !bgp->ls_info)
		return;

	key.router_id = bgp->router_id;

	entry = midr_node_hash_find(&bgp->ls_info->midr_nodes, &key);
	if (!entry) {
		entry = XCALLOC(MTYPE_BGP_MIDR_NODE, sizeof(*entry));
		entry->router_id = bgp->router_id;
		entry->is_self = true;
		midr_node_hash_add(&bgp->ls_info->midr_nodes, entry);
	}

	entry->asn = bgp->as;
	entry->group_id = bgp->ls_info->midr_local_group_id;
	entry->capabilities = bgp->ls_info->midr_local_capabilities;
	entry->last_seen = monotime(NULL);
	entry->is_active = true;
	entry->is_self = true;
}

/*
 * Update local capabilities and immediately re-originate the Node NLRI.
 * The new capabilities will be carried in the next TLV 1187.
 */
void midr_update_capability(struct bgp *bgp, uint32_t new_caps)
{
	if (!bgp || !bgp->ls_info)
		return;

	bgp->ls_info->midr_local_capabilities = new_caps;
	bgp_ls_originate_bgp_node(bgp);
}

/*
 * Update local group ID and immediately re-originate the Node NLRI.
 * The new group ID will be carried in the next TLV 1185.
 */
void midr_update_group_id(struct bgp *bgp, uint32_t new_gid)
{
	if (!bgp || !bgp->ls_info)
		return;

	bgp->ls_info->midr_local_group_id = new_gid;
	bgp_ls_originate_bgp_node(bgp);
}

/* ===========================================================================
 * Timers
 * =========================================================================*/

/*
 * Expire-check timer callback.
 * Scans the node table and marks entries that have not been refreshed
 * within MIDR_NODE_EXPIRE_TIME seconds as inactive.
 */
static void midr_expire_check_timer(struct event *t)
{
	struct bgp *bgp = EVENT_ARG(t);
	struct midr_node_entry *entry;
	time_t now = monotime(NULL);

	frr_each (midr_node_hash, &bgp->ls_info->midr_nodes, entry) {
		if (entry->is_self || !entry->is_active)
			continue;
		if (now - entry->last_seen > MIDR_NODE_EXPIRE_TIME) {
			entry->is_active = false;
			if (BGP_DEBUG(linkstate, LINKSTATE))
				zlog_debug("MIDR: node %pI4 (group %u) expired",
					   &entry->router_id,
					   entry->group_id);
			midr_ctrl_on_node_remove(bgp, entry);
		}
	}

	event_add_timer(bm->master, midr_expire_check_timer, bgp,
			MIDR_EXPIRE_CHECK_INTERVAL,
			&bgp->ls_info->t_midr_expire_check);
}

/*
 * Keepalive timer callback.
 * Re-originates the local Node NLRI (carrying TLV 1185/1187) so that
 * remote nodes do not expire this node's entry.
 * Also refreshes the self-entry in the local node table.
 */
static void midr_keepalive_timer(struct event *t)
{
	struct bgp *bgp = EVENT_ARG(t);

	bgp_ls_originate_bgp_node(bgp);

	event_add_timer(bm->master, midr_keepalive_timer, bgp,
			MIDR_KEEPALIVE_INTERVAL,
			&bgp->ls_info->t_midr_keepalive);
}

/*
 * Arm both timers.  Called from bgp_ls_init() after ls_info is ready.
 */
void midr_keepalive_start(struct bgp *bgp)
{
	if (!bgp || !bgp->ls_info)
		return;

	event_add_timer(bm->master, midr_keepalive_timer, bgp,
			MIDR_KEEPALIVE_INTERVAL,
			&bgp->ls_info->t_midr_keepalive);

	event_add_timer(bm->master, midr_expire_check_timer, bgp,
			MIDR_EXPIRE_CHECK_INTERVAL,
			&bgp->ls_info->t_midr_expire_check);
}

/*
 * Cancel both timers.  Called from bgp_ls_cleanup().
 */
void midr_keepalive_stop(struct bgp *bgp)
{
	if (!bgp || !bgp->ls_info)
		return;

	event_cancel(&bgp->ls_info->t_midr_keepalive);
	event_cancel(&bgp->ls_info->t_midr_expire_check);
}
