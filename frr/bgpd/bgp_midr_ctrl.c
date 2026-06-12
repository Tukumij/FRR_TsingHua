// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * MIDR Control Layer
 *
 * Evaluates peering policy from MIDR node table events and drives the BGP
 * peer FSM (peer_remote_as / peer_delete) accordingly.
 */

#include "zebra.h"

#include "bgpd/bgpd.h"
#include "bgpd/bgp_midr_node.h"
#include "bgpd/bgp_midr_ctrl.h"
#include "sockunion.h"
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
	if (!entry->is_active)
		return false;

	if (entry->is_self)
		return false;

	/* TODO: add domain-specific rules here, e.g.:
	 *   if (entry->group_id != bgp->ls_info->midr_local_group_id) return false;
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
	char ip_str[INET_ADDRSTRLEN];
	union sockunion su;
	as_t asn = entry->asn;
	int ret;

	if (asn == 0) {
		zlog_warn("midr_ctrl: skipping %pI4 — ASN not yet known",
			  &entry->router_id);
		return;
	}

	inet_ntop(AF_INET, &entry->router_id, ip_str, sizeof(ip_str));

	if (str2sockunion(ip_str, &su) < 0) {
		zlog_warn("midr_ctrl: invalid router-id %s", ip_str);
		return;
	}

	ret = peer_remote_as(bgp, &su, NULL, &asn, AS_EXTERNAL, NULL);
	if (ret != 0) {
		zlog_warn("midr_ctrl: peer_remote_as(%s AS %u) failed: %d",
			  ip_str, asn, ret);
		return;
	}

	zlog_info("midr_ctrl: peering initiated with %s AS %u", ip_str, asn);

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
	char ip_str[INET_ADDRSTRLEN];
	union sockunion su;

	inet_ntop(AF_INET, &entry->router_id, ip_str, sizeof(ip_str));

	if (str2sockunion(ip_str, &su) < 0)
		return;

	struct peer *peer = peer_lookup(bgp, &su);
	if (!peer)
		return;

	/* Only tear down sessions we created dynamically.
	 * Statically configured neighbors are left alone. */
	if (CHECK_FLAG(peer->flags, PEER_FLAG_CONFIG_NODE))
		return;

	zlog_info("midr_ctrl: removing dynamic peer %s (node gone)", ip_str);
	peer_delete(peer);
}

/* ------------------------------------------------------------------ */
/* Public interface (called from bgp_midr_node.c)                      */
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
