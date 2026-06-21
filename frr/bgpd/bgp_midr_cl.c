// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * MIDR Clustering (CL) module.
 *
 * Skeleton stage: the global-view callback dispatches on the trigger type
 * but only logs.  Real rep selection, membership evaluation and split/merge
 * decisions (producing midr_cluster_decision via I-7) land in a later phase.
 */

#include <zebra.h>

#include "log.h"
#include "network.h" /* frr_weak_random */

#include "bgpd/bgpd.h"
#include "bgpd/bgp_midr.h"
#include "bgpd/bgp_midr_cl.h"

#define MIDR_CL_MAX_GROUPS 64

/*
 * Collect up to `max` distinct non-zero group-ids seen across remote nodes
 * in the global view.  Skeleton helper for the random group pick below.
 */
static unsigned int midr_cl_collect_groups(const struct midr_global_view *gv,
					   uint32_t *groups, unsigned int max)
{
	/* typesafe iterators take a non-const head; the body is read-only. */
	struct midr_global_view *mgv = (struct midr_global_view *)gv;
	struct midr_node_entry *entry;
	unsigned int n = 0;

	frr_each (midr_node_hash, &mgv->nodes, entry) {
		if (entry->is_self || entry->group_id == 0)
			continue;
		bool seen = false;

		for (unsigned int i = 0; i < n; i++)
			if (groups[i] == entry->group_id) {
				seen = true;
				break;
			}
		if (!seen && n < max)
			groups[n++] = entry->group_id;
	}
	return n;
}

/*
 * I-3 handler: NDS hands us the global view together with the trigger that
 * caused the push.  Skeleton clustering: on MEMBER_PROBE_DONE during a join,
 * randomly pick one of the known groups (or CREATE a fresh one) and hand the
 * decision back to NDS via I-7.  Other branches remain logging stubs.
 */
static void midr_cl_on_global_view(struct bgp *bgp,
				   enum midr_trigger_type trigger,
				   const struct midr_global_view *gv)
{
	struct bgp_midr *mi = bgp->midr_info;

	switch (trigger) {
	case MIDR_TRIGGER_REP_PROBE_DONE:
		zlog_debug("MIDR CL: REP_PROBE_DONE — select best rep (stub)");
		break;
	case MIDR_TRIGGER_MEMBER_PROBE_DONE: {
		uint32_t groups[MIDR_CL_MAX_GROUPS];
		struct midr_cluster_decision d = {};
		unsigned int ng;

		/* Only act as part of an in-progress new-node join. */
		if (!mi || !mi->join_in_progress) {
			zlog_debug("MIDR CL: MEMBER_PROBE_DONE — no join in progress (stub)");
			break;
		}

		ng = midr_cl_collect_groups(gv, groups, MIDR_CL_MAX_GROUPS);
		d.old_group_id = mi->local_group_id;

		if (ng > 0) {
			/* Skeleton: pick a random known group to join. */
			d.decision_type = MIDR_DECISION_JOIN;
			d.new_group_id = groups[frr_weak_random() % ng];
			zlog_info("MIDR CL: MEMBER_PROBE_DONE — randomly joining group %u (of %u known)",
				  d.new_group_id, ng);
		} else {
			/* No known group: create a fresh one. */
			d.decision_type = MIDR_DECISION_CREATE;
			d.new_group_id = bgp->as;
			zlog_info("MIDR CL: MEMBER_PROBE_DONE — no known group, creating group %u",
				  d.new_group_id);
		}

		midr_nds_on_cluster_decision(bgp, &d);
		break;
	}
	case MIDR_TRIGGER_CAPABILITY_UPDATE:
		zlog_debug("MIDR CL: CAPABILITY_UPDATE — re-evaluate (stub)");
		break;
	case MIDR_TRIGGER_PERIODIC_SYNC:
		zlog_debug("MIDR CL: PERIODIC_SYNC — periodic evaluate (stub)");
		break;
	case MIDR_TRIGGER_NODE_CHANGE:
		/*
		 * Fired when the global view's membership changes: a node was
		 * discovered (midr_nds_on_node_discovered), withdrawn, expired,
		 * or had its group/capability change.  Real clustering decides
		 * here whether OUR own group should change and, if so, hands an
		 * I-7 decision back via midr_nds_on_cluster_decision() (which
		 * re-originates us through midr_propagate_self).  Stub for now.
		 */
		zlog_debug("MIDR CL: NODE_CHANGE — update evaluation (stub)");
		break;
	}
}

void midr_cl_register_callback(struct bgp *bgp, midr_global_view_cb cb)
{
	if (bgp && bgp->midr_info)
		bgp->midr_info->cl_callback = cb;
}

void midr_cl_init(struct bgp *bgp)
{
	midr_cl_register_callback(bgp, midr_cl_on_global_view);
}
