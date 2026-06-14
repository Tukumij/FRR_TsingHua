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

struct bgp;
struct midr_node_entry;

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
