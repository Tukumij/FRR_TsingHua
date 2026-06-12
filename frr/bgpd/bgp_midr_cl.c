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

#include "bgpd/bgpd.h"
#include "bgpd/bgp_midr.h"
#include "bgpd/bgp_midr_cl.h"

/*
 * I-3 handler: NDS hands us the global view together with the trigger that
 * caused the push.  Each branch is where a clustering decision (I-7) would
 * eventually be produced via midr_nds_on_cluster_decision().
 */
static void midr_cl_on_global_view(struct bgp *bgp,
				   enum midr_trigger_type trigger,
				   const struct midr_global_view *gv)
{
	switch (trigger) {
	case MIDR_TRIGGER_REP_PROBE_DONE:
		zlog_debug("MIDR CL: REP_PROBE_DONE — select best rep (stub)");
		break;
	case MIDR_TRIGGER_MEMBER_PROBE_DONE:
		zlog_debug("MIDR CL: MEMBER_PROBE_DONE — evaluate membership (stub)");
		break;
	case MIDR_TRIGGER_CAPABILITY_UPDATE:
		zlog_debug("MIDR CL: CAPABILITY_UPDATE — re-evaluate (stub)");
		break;
	case MIDR_TRIGGER_PERIODIC_SYNC:
		zlog_debug("MIDR CL: PERIODIC_SYNC — periodic evaluate (stub)");
		break;
	case MIDR_TRIGGER_NODE_CHANGE:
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
