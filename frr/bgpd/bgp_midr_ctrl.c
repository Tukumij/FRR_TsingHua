// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * MIDR Control Layer
 *
 * Evaluates peering policy from MIDR node table events and drives the BGP
 * peer FSM (peer_remote_as / peer_delete) accordingly.
 */

#include "zebra.h"

#include "bgpd/bgpd.h"
#include "bgpd/bgp_midr.h"
#include "bgpd/bgp_midr_ctrl.h"
#include "sockunion.h"
#include "prefix.h"
#include "log.h"

/* ------------------------------------------------------------------ */
/* Policy                                                               */
/* ------------------------------------------------------------------ */

/*
 * Returns true if a BGP session should be established with the given node.
 * All rejection conditions are listed explicitly so new rules can be added
 * without touching the caller.
 */
static bool midr_policy_should_peer(struct bgp *bgp,
				    const struct midr_node_entry *entry)
{
	if (entry->is_self)
		return false;

	/* TODO: add domain-specific rules here, e.g.:
	 *   if (entry->group_id != bgp->midr_info->local_group_id) return false;
	 *   if (!(entry->capabilities & MIDR_CAP_ROUTING)) return false;
	 *   if (bgp->established_peers >= max) return false;
	 */

	return true;
}

/* ------------------------------------------------------------------ */
/* Peer lifecycle                                                       */
/* ------------------------------------------------------------------ */

static void midr_try_connect(struct bgp *bgp,
			     const struct midr_node_entry *entry)
{
	union sockunion su;
	struct prefix locator;
	as_t asn = entry->asn;
	int ret;

	if (asn == 0) {
		zlog_warn("midr_ctrl: skipping %pFX — ASN not yet known",
			  &entry->node_id);
		return;
	}

	/* Peer with the node's real reachable address (TLV 1188), not its
	 * router-id; router-id is only an identity and may be unroutable. */
	midr_node_get_locator(entry, &locator);
	prefix2sockunion(&locator, &su);

	ret = peer_remote_as(bgp, &su, NULL, &asn, AS_EXTERNAL, NULL);
	if (ret != 0) {
		zlog_warn("midr_ctrl: peer_remote_as(%pFX AS %u) failed: %d",
			  &entry->node_id, asn, ret);
		return;
	}

	zlog_info("midr_ctrl: peering initiated with %pFX AS %u",
		  &entry->node_id, asn);

	/* MIDR peers may not be directly connected — allow multi-hop eBGP. */
	struct peer *peer = peer_lookup(bgp, &su);
	if (peer) {
		peer_ebgp_multihop_set(peer, MAXTTL);
		/* Activate BGP-LS so topology info flows directly between
		 * MIDR peers, not only via relay nodes. */
		peer_activate(peer, AFI_BGP_LS, SAFI_BGP_LS);
	}
}

static void midr_try_disconnect(struct bgp *bgp,
				const struct midr_node_entry *entry)
{
	union sockunion su;
	struct prefix locator;

	midr_node_get_locator(entry, &locator);
	prefix2sockunion(&locator, &su);

	struct peer *peer = peer_lookup(bgp, &su);
	if (!peer)
		return;

	/*
	 * Tear down the session unconditionally.  The old PEER_FLAG_CONFIG_NODE
	 * guard could not distinguish MIDR-created peers from operator-config
	 * ones (peer_remote_as sets that flag on both), so it never deleted
	 * anything.  Statically configured neighbors generally key by a link
	 * address, not the node locator, so peer_lookup() above won't match
	 * them; if you need static neighbors back, redeploy the config.
	 */
	zlog_info("midr_ctrl: removing peer %pFX (node gone)", &entry->node_id);
	peer_delete(peer);
}

/* ------------------------------------------------------------------ */
/* Public interface (called from bgp_midr.c / NDS)                     */
/* ------------------------------------------------------------------ */

void midr_ctrl_on_node_update(struct bgp *bgp, struct midr_node_entry *entry)
{
	if (midr_policy_should_peer(bgp, entry))
		midr_try_connect(bgp, entry);
}

void midr_ctrl_on_node_remove(struct bgp *bgp, struct midr_node_entry *entry)
{
	midr_try_disconnect(bgp, entry);
}

void midr_mark_topology(struct bgp *bgp, const struct midr_node_entry *entry)
{
	(void)bgp;
	/* Stub: record a qualifying connection into the topology graph.
	 * Real topology-graph bookkeeping lands in a later phase. */
	zlog_debug("midr_ctrl: mark topology connection to %pFX (group %u) (stub)",
		   &entry->node_id, entry->group_id);
}

int midr_ctrl_connect_group(struct bgp *bgp, uint32_t group_id)
{
	struct midr_node_entry *entry;
	int count = 0;

	if (!bgp || !bgp->midr_info)
		return 0;

	frr_each (midr_node_hash, &bgp->midr_info->global_view->nodes, entry) {
		if (entry->is_self)
			continue;
		if (entry->group_id != group_id)
			continue;
		midr_try_connect(bgp, entry);
		midr_mark_topology(bgp, entry);
		count++;
	}

	return count;
}
