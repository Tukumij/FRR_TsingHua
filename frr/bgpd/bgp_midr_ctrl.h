// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * MIDR Control Layer
 *
 * Bridges the MIDR node table (bgp_midr.c / NDS) and the BGP peer FSM.
 * Evaluates peering policy and drives peer_remote_as() / peer_delete()
 * based on node table events.
 */

#ifndef _FRR_BGP_MIDR_CTRL_H
#define _FRR_BGP_MIDR_CTRL_H

#include <stdint.h>
#include <netinet/in.h>

struct bgp;
struct midr_node_entry;

/* ===========================================================================
 * Peer-request UDP control channel
 *
 * A new node, after picking its group, unicasts a PEER_REQUEST to each group
 * member's transport address; the member then peers back (bidirectional).
 * This channel is INDEPENDENT of the PM probe channel (own socket / port /
 * format) so PM's design can change without affecting it.
 * =========================================================================*/

#define MIDR_CTRL_UDP_PORT    5859 /* control channel only (distinct from PM) */
#define MIDR_CTRL_MSG_VERSION 1

enum midr_ctrl_msg_type {
	MIDR_CTRL_PEER_REQUEST = 1, /* "please peer back with me" */
};

/* Wire format, fixed 20 bytes, network byte order. */
struct midr_ctrl_msg {
	uint8_t version;
	uint8_t type;
	uint16_t reserved;
	struct in_addr requester_rid;	    /* router-id (identity) */
	struct in_addr requester_transport; /* reachable locator to peer back */
	uint32_t requester_asn;
	uint32_t target_group;		    /* group the requester joined */
};

/* Open / close the control-channel UDP socket (called from bgp_midr_init/finish). */
extern void midr_ctrl_init(struct bgp *bgp);
extern void midr_ctrl_finish(struct bgp *bgp);

/*
 * Called by bgp_midr.c (NDS) after a node entry is inserted or updated.
 * Evaluates policy and initiates a BGP session if appropriate.
 */
extern void midr_ctrl_on_node_update(struct bgp *bgp,
				     struct midr_node_entry *entry);

/*
 * Called by bgp_midr.c (NDS) before a node entry is removed (withdraw or
 * expiry). Tears down the dynamically-created BGP session if one exists.
 */
extern void midr_ctrl_on_node_remove(struct bgp *bgp,
				     struct midr_node_entry *entry);

/*
 * Initiate BGP sessions to every non-self node in the given group (used by
 * the new-node join orchestration after a JOIN decision).  Returns the
 * number of members a session was initiated to.
 */
extern int midr_ctrl_connect_group(struct bgp *bgp, uint32_t group_id);

/*
 * Mark a qualifying connection into the topology graph.  Skeleton stub: the
 * real topology-graph bookkeeping lands in a later phase.
 */
extern void midr_mark_topology(struct bgp *bgp,
			       const struct midr_node_entry *entry);

#endif /* _FRR_BGP_MIDR_CTRL_H */
