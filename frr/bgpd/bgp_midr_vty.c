// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * MIDR VTY commands
 *
 * Provides CLI for MIDR configuration and diagnostics:
 *   midr group-id <N>
 *   midr neighbor <IP> remote-as <ASN>
 *   no midr neighbor <IP>
 *   show midr neighbors
 */

#include "zebra.h"

#include "command.h"
#include "vty.h"
#include "log.h"
#include "sockunion.h"

#include "bgpd/bgpd.h"
#include "bgpd/bgp_ls.h"
#include "bgpd/bgp_midr.h"
#include "bgpd/bgp_midr_vty.h"
#include "monotime.h"

/* ------------------------------------------------------------------ */
/* midr group-id <N>                                                   */
/* ------------------------------------------------------------------ */

DEFUN(midr_group_id,
      midr_group_id_cmd,
      "midr group-id (0-4294967295)",
      "MIDR configuration\n"
      "Set local MIDR group ID\n"
      "Group ID value\n")
{
	VTY_DECLVAR_CONTEXT(bgp, bgp);

	if (!bgp->midr_info) {
		vty_out(vty, "%% MIDR not initialized\n");
		return CMD_WARNING;
	}

	uint32_t gid = (uint32_t)atol(argv[2]->arg);
	midr_nds_set_group_id(bgp, gid);

	vty_out(vty, "MIDR group-id set to %u\n", gid);
	return CMD_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* midr neighbor <IP> remote-as <ASN>                                  */
/* ------------------------------------------------------------------ */

DEFUN(midr_neighbor,
      midr_neighbor_cmd,
      "midr neighbor A.B.C.D remote-as (1-4294967295)",
      "MIDR configuration\n"
      "Add a MIDR neighbor\n"
      "Neighbor IP address\n"
      "Remote AS\n"
      "AS number\n")
{
	VTY_DECLVAR_CONTEXT(bgp, bgp);
	union sockunion su;
	as_t asn = (as_t)atol(argv[4]->arg);
	int ret;

	if (str2sockunion(argv[2]->arg, &su) < 0) {
		vty_out(vty, "%% Invalid IP address: %s\n", argv[2]->arg);
		return CMD_WARNING_CONFIG_FAILED;
	}

	ret = peer_remote_as(bgp, &su, NULL, &asn, AS_EXTERNAL, NULL);
	if (ret != 0) {
		vty_out(vty, "%% Failed to add neighbor %s (err %d)\n",
			argv[2]->arg, ret);
		return CMD_WARNING_CONFIG_FAILED;
	}

	struct peer *peer = peer_lookup(bgp, &su);
	if (peer) {
		peer_ebgp_multihop_set(peer, MAXTTL);
		peer_activate(peer, AFI_BGP_LS, SAFI_BGP_LS);
	}

	vty_out(vty, "MIDR neighbor %s AS %u added\n", argv[2]->arg, asn);
	return CMD_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* no midr neighbor <IP>                                               */
/* ------------------------------------------------------------------ */

DEFUN(no_midr_neighbor,
      no_midr_neighbor_cmd,
      "no midr neighbor A.B.C.D",
      NO_STR
      "MIDR configuration\n"
      "Remove a MIDR neighbor\n"
      "Neighbor IP address\n")
{
	VTY_DECLVAR_CONTEXT(bgp, bgp);
	union sockunion su;
	struct peer *peer;

	if (str2sockunion(argv[3]->arg, &su) < 0) {
		vty_out(vty, "%% Invalid IP address: %s\n", argv[3]->arg);
		return CMD_WARNING_CONFIG_FAILED;
	}

	peer = peer_lookup(bgp, &su);
	if (!peer) {
		vty_out(vty, "%% Neighbor %s not found\n", argv[3]->arg);
		return CMD_WARNING;
	}

	peer_delete(peer);
	vty_out(vty, "MIDR neighbor %s removed\n", argv[3]->arg);
	return CMD_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* show midr neighbors                                                 */
/* ------------------------------------------------------------------ */

static const char *midr_caps_str(uint32_t caps, char *buf, size_t len)
{
	buf[0] = '\0';
	if (!caps) {
		strlcpy(buf, "none", len);
		return buf;
	}
	if (caps & MIDR_CAP_SRV6)
		strlcat(buf, "SRv6 ", len);
	if (caps & MIDR_CAP_ROUTING)
		strlcat(buf, "Routing ", len);
	if (caps & MIDR_CAP_BOOTSTRAP)
		strlcat(buf, "Bootstrap", len);
	return buf;
}

DEFUN(show_midr_neighbors,
      show_midr_neighbors_cmd,
      "show midr neighbors",
      SHOW_STR
      "MIDR information\n"
      "Show MIDR node table\n")
{
	struct bgp *bgp = bgp_get_default();
	struct midr_node_entry *entry;
	char caps_buf[64];
	time_t now = monotime(NULL);

	if (!bgp) {
		vty_out(vty, "%% No BGP instance found\n");
		return CMD_WARNING;
	}

	if (!bgp->midr_info) {
		vty_out(vty, "%% MIDR not initialized\n");
		return CMD_WARNING;
	}

	vty_out(vty, "%-18s %-8s %-10s %-8s %s\n",
		"Router-ID", "ASN", "Group-ID", "Status", "Capabilities");
	vty_out(vty, "%-18s %-8s %-10s %-8s %s\n",
		"------------------", "--------", "----------",
		"--------", "------------");

	frr_each (midr_node_hash, &bgp->midr_info->global_view->nodes, entry) {
		bool active = entry->is_self ||
			      (now - entry->last_seen) <= MIDR_NODE_EXPIRE_TIME;

		vty_out(vty, "%-18pI4 %-8u %-10u %-8s %s\n",
			&entry->node_id.u.prefix4,
			entry->asn,
			entry->group_id,
			active ? "active" : "expired",
			midr_caps_str(entry->capabilities, caps_buf,
				      sizeof(caps_buf)));
	}

	return CMD_SUCCESS;
}

/* ------------------------------------------------------------------ */
/* Registration                                                        */
/* ------------------------------------------------------------------ */

void bgp_midr_vty_init(void)
{
	install_element(BGP_NODE, &midr_group_id_cmd);
	install_element(BGP_NODE, &midr_neighbor_cmd);
	install_element(BGP_NODE, &no_midr_neighbor_cmd);
	install_element(VIEW_NODE, &show_midr_neighbors_cmd);
}
