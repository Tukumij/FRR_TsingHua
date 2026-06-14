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
#include "network.h" /* frr_weak_random */

#include "bgpd/bgpd.h"
#include "bgpd/bgp_midr.h"
#include "bgpd/bgp_midr_pm.h"

/* I-1: start probing a (newly discovered or group-member) node. */
int midr_pm_add_target(struct bgp *bgp, const struct prefix *node_id,
		       enum midr_node_source source, uint32_t capabilities)
{
	struct midr_link_metrics m = {};

	if (!bgp || !bgp->midr_info || !node_id)
		return -1;

	/*
	 * Skeleton: real UDP probing (EWMA RTT / sliding-window loss /
	 * bandwidth score, ported from link-perf) lands in a later phase.
	 * For now synthesize a plausible measurement — random RTT, no loss,
	 * constant bandwidth score — and feed it straight back to NDS via
	 * I-5 so the join pipeline can proceed end to end.
	 */
	m.rtt_us = 1000 + (uint32_t)(frr_weak_random() % 9000); /* 1-10 ms */
	m.rtt_min_us = m.rtt_us > 500 ? m.rtt_us - 500 : m.rtt_us;
	m.rtt_max_us = m.rtt_us + 500;
	m.loss_rate = 0.0;
	m.bw_score = 1000;

	zlog_debug("MIDR PM I-1: probe %pFX src=%d caps=0x%x -> rtt=%uus (stub metrics)",
		   node_id, source, capabilities, m.rtt_us);

	/* I-5: push the (synthetic) short-term + long-term link state to NDS. */
	midr_nds_on_link_update(bgp, node_id, MIDR_LINK_UP, 0, &m, &m);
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
