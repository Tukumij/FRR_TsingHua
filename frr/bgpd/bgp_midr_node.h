// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * MIDR Node List - per-instance table of known MIDR peers
 * Maintained via BGP-LS Node NLRI carrying TLV 1185 / TLV 1187.
 */

#ifndef _FRR_BGP_MIDR_NODE_H
#define _FRR_BGP_MIDR_NODE_H

#include <time.h>
#include <netinet/in.h>
#include "typesafe.h"
#include "bgpd/bgpd.h"
#include "bgpd/bgp_ls_nlri.h"

/* Timer intervals (seconds) */
#define MIDR_KEEPALIVE_INTERVAL     5 /* re-originate self Node NLRI */
#define MIDR_NODE_EXPIRE_TIME      15 /* mark inactive after this long */
#define MIDR_EXPIRE_CHECK_INTERVAL  5 /* scan period for expired nodes */

/* Forward declarations */
struct bgp;
struct bgp_ls_nlri;
struct bgp_ls_attr;

PREDECL_HASH(midr_node_hash);

/*
 * One entry in the MIDR node table.
 * Key: router_id (BGP Router-ID from TLV 516 of the Node NLRI).
 */
struct midr_node_entry {
	struct in_addr router_id;  /* BGP Router-ID — hash key */
	as_t asn;		   /* AS number */
	uint32_t group_id;	   /* Group ID (TLV 1185) */
	uint32_t capabilities;	   /* Node capabilities (TLV 1187) */
	uint64_t cap_seqno;	   /* Capability sequence number */
	time_t last_seen;	   /* Last keepalive timestamp */
	bool is_active;		   /* Node is considered reachable */
	bool is_self;		   /* This entry describes the local node */

	/* Hash table linkage */
	struct midr_node_hash_item hash_item;
};

/* Hash functions (defined in bgp_midr_node.c) */
extern unsigned int midr_node_hash_key(const struct midr_node_entry *e);
extern int midr_node_hash_cmp(const struct midr_node_entry *a,
			      const struct midr_node_entry *b);

DECLARE_HASH(midr_node_hash, struct midr_node_entry, hash_item,
	     midr_node_hash_cmp, midr_node_hash_key);

/*
 * Node table operations
 */

/* Update or insert an entry from a received Node NLRI + attributes */
extern void midr_node_list_update(struct bgp *bgp, struct bgp_ls_nlri *nlri,
				  struct bgp_ls_attr *ls_attr);

/* Remove an entry on receiving a WITHDRAW for the corresponding Node NLRI */
extern void midr_node_list_remove(struct bgp *bgp, struct bgp_ls_nlri *nlri);

/* Free all entries in the node table (called from bgp_ls_cleanup) */
extern void midr_node_list_clear(struct bgp *bgp);

/* Refresh the self-entry from local configuration */
extern void midr_local_node_update(struct bgp *bgp);

/* Update local capabilities and re-originate Node NLRI immediately */
extern void midr_update_capability(struct bgp *bgp, uint32_t new_caps);

/* Update local group ID and re-originate Node NLRI immediately */
extern void midr_update_group_id(struct bgp *bgp, uint32_t new_gid);

/*
 * Timer management
 * midr_keepalive_start() arms both the keepalive and expire-check timers.
 * midr_keepalive_stop()  cancels them (called from bgp_ls_cleanup).
 */
extern void midr_keepalive_start(struct bgp *bgp);
extern void midr_keepalive_stop(struct bgp *bgp);

#endif /* _FRR_BGP_MIDR_NODE_H */
