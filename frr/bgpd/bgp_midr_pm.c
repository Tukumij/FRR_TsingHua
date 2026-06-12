// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * MIDR Performance Measurement (PM) module.
 *
 * Skeleton stage: I-1 / I-2 entry points are stubs.  The real UDP probing,
 * EWMA RTT / sliding-window loss / bandwidth-score statistics (ported from
 * link-perf) and the I-5 feedback to NDS land in a later phase.
 */

#include <zebra.h>

#include "log.h"
#include "prefix.h"

#include "bgpd/bgpd.h"
#include "bgpd/bgp_midr.h"
#include "bgpd/bgp_midr_pm.h"

/* I-1: start probing a (newly discovered or group-member) node. */
int midr_pm_add_target(struct bgp *bgp, const struct prefix *node_id,
		       enum midr_node_source source, uint32_t capabilities)
{
	if (!bgp || !bgp->midr_info || !node_id)
		return -1;

	/*
	 * TODO(next phase): create a midr_probe_ctx, register it in
	 * bgp->midr_info->probe_contexts, start the UDP probe timer, and
	 * feed results back via midr_nds_on_link_update() (I-5).
	 */
	zlog_debug("MIDR PM I-1: add probe target %pFX src=%d caps=0x%x (stub)",
		   node_id, source, capabilities);
	return 0;
}

/* I-2: stop probing a node and reclaim its resources. */
int midr_pm_remove_target(struct bgp *bgp, const struct prefix *node_id,
			  enum midr_stop_reason reason)
{
	if (!bgp || !bgp->midr_info || !node_id)
		return -1;

	zlog_debug("MIDR PM I-2: remove probe target %pFX reason=%d (stub)",
		   node_id, reason);
	return 0;
}
