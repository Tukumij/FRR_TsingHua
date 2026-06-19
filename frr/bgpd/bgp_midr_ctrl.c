// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * MIDR Control Layer
 *
 * Evaluates peering policy from MIDR node table events and drives the BGP
 * peer FSM (peer_remote_as / peer_delete) accordingly.
 *
 * Also owns the MIDR peer-request UDP control channel (independent of PM):
 * after a new node picks its group it unicasts a PEER_REQUEST to each group
 * member's transport address; the member peers back, so both ends configure
 * each other and the (multi-hop eBGP) session establishes bidirectionally.
 */

#include "zebra.h"

#include "memory.h"
#include "frrevent.h"
#include "linklist.h"
#include "network.h" /* set_nonblocking */
#include "sockopt.h" /* sockopt_reuseaddr */
#include "sockunion.h"
#include "prefix.h"
#include "log.h"

#include "bgpd/bgpd.h"
#include "bgpd/bgp_midr.h"
#include "bgpd/bgp_midr_ctrl.h"

DEFINE_MTYPE_STATIC(BGPD, MIDR_CTRL_PENDING, "MIDR ctrl pending peer-request");

/* PEER_REQUEST retransmit: UDP is lossy, so resend until the session is up. */
#define MIDR_CTRL_RETX_INTERVAL 3 /* seconds */
#define MIDR_CTRL_RETX_MAX	5 /* attempts before giving up */

/* A pending peer-request to retransmit until its session reaches Established. */
struct midr_ctrl_pending {
	struct in_addr target_transport; /* resend destination + session key */
	int retries_left;
};

static void midr_try_connect(struct bgp *bgp,
			     const struct midr_node_entry *entry);
static void midr_ctrl_sendto(struct bgp_midr *mi, struct in_addr dst);
static void midr_ctrl_send_peer_request(struct bgp *bgp,
					const struct midr_node_entry *entry);
static void midr_ctrl_retx_timer(struct event *t);
static void midr_ctrl_udp_recv(struct event *t);

/* Build a union sockunion (AF_INET) from a bare in_addr. */
static void midr_su_from_in_addr(union sockunion *su, struct in_addr a)
{
	struct prefix p = {};

	p.family = AF_INET;
	p.prefixlen = IPV4_MAX_BITLEN;
	p.u.prefix4 = a;
	prefix2sockunion(&p, su);
}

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
/* Peer-request UDP control channel                                     */
/* ------------------------------------------------------------------ */

/* Low-level send: build a PEER_REQUEST carrying our identity and unicast it. */
static void midr_ctrl_sendto(struct bgp_midr *mi, struct in_addr dst)
{
	struct bgp *bgp = mi->bgp;
	struct midr_ctrl_msg msg = {};
	struct sockaddr_in sa = {};

	if (mi->ctrl_sock < 0 || !mi->transport_addr_set)
		return;

	msg.version = MIDR_CTRL_MSG_VERSION;
	msg.type = MIDR_CTRL_PEER_REQUEST;
	msg.requester_rid = bgp->router_id;
	msg.requester_transport = mi->local_transport_addr;
	msg.requester_asn = htonl(bgp->as);
	msg.target_group = htonl(mi->local_group_id);

	sa.sin_family = AF_INET;
	sa.sin_port = htons(MIDR_CTRL_UDP_PORT);
	sa.sin_addr = dst;

	if (sendto(mi->ctrl_sock, &msg, sizeof(msg), 0, (struct sockaddr *)&sa,
		   sizeof(sa)) < 0)
		zlog_warn("midr_ctrl: PEER_REQUEST sendto %pI4 failed: %s", &dst,
			  safe_strerror(errno));
}

/*
 * Notify a target node to peer back with us, and queue retransmits so a lost
 * datagram does not leave the reverse session unconfigured.
 */
static void midr_ctrl_send_peer_request(struct bgp *bgp,
					const struct midr_node_entry *entry)
{
	struct bgp_midr *mi = bgp->midr_info;
	struct prefix locator;
	struct listnode *node;
	struct midr_ctrl_pending *p;

	if (!mi->transport_addr_set) {
		zlog_warn("midr_ctrl: local transport-address unset; cannot notify %pFX",
			  &entry->node_id);
		return;
	}

	midr_node_get_locator(entry, &locator);
	if (locator.family != AF_INET)
		return;

	midr_ctrl_sendto(mi, locator.u.prefix4);
	zlog_info("midr_ctrl: sent PEER_REQUEST to %pI4 (group %u)",
		  &locator.u.prefix4, mi->local_group_id);

	/* Enqueue (or refresh) a retransmit entry for this target. */
	for (ALL_LIST_ELEMENTS_RO(mi->ctrl_pending, node, p))
		if (p->target_transport.s_addr == locator.u.prefix4.s_addr) {
			p->retries_left = MIDR_CTRL_RETX_MAX;
			return;
		}

	p = XCALLOC(MTYPE_MIDR_CTRL_PENDING, sizeof(*p));
	p->target_transport = locator.u.prefix4;
	p->retries_left = MIDR_CTRL_RETX_MAX;
	listnode_add(mi->ctrl_pending, p);

	if (!mi->t_ctrl_retx)
		event_add_timer(bm->master, midr_ctrl_retx_timer, bgp,
				MIDR_CTRL_RETX_INTERVAL, &mi->t_ctrl_retx);
}

/* Resend pending PEER_REQUESTs; drop ones whose session is up or exhausted. */
static void midr_ctrl_retx_timer(struct event *t)
{
	struct bgp *bgp = EVENT_ARG(t);
	struct bgp_midr *mi = bgp->midr_info;
	struct listnode *node, *nnode;
	struct midr_ctrl_pending *p;

	for (ALL_LIST_ELEMENTS(mi->ctrl_pending, node, nnode, p)) {
		union sockunion su;
		struct peer *peer;

		midr_su_from_in_addr(&su, p->target_transport);
		peer = peer_lookup(bgp, &su);
		if (peer && peer->connection->status == Established) {
			list_delete_node(mi->ctrl_pending, node);
			XFREE(MTYPE_MIDR_CTRL_PENDING, p);
			continue;
		}
		if (--p->retries_left <= 0) {
			zlog_info("midr_ctrl: giving up PEER_REQUEST retransmit to %pI4",
				  &p->target_transport);
			list_delete_node(mi->ctrl_pending, node);
			XFREE(MTYPE_MIDR_CTRL_PENDING, p);
			continue;
		}
		midr_ctrl_sendto(mi, p->target_transport);
	}

	if (!list_isempty(mi->ctrl_pending))
		event_add_timer(bm->master, midr_ctrl_retx_timer, bgp,
				MIDR_CTRL_RETX_INTERVAL, &mi->t_ctrl_retx);
}

/* Read one PEER_REQUEST datagram and peer back with the requester. */
static void midr_ctrl_udp_recv(struct event *t)
{
	struct bgp *bgp = EVENT_ARG(t);
	struct bgp_midr *mi = bgp->midr_info;
	struct midr_ctrl_msg msg;
	ssize_t n;

	/* Keep listening regardless of how this datagram is handled. */
	event_add_read(bm->master, midr_ctrl_udp_recv, bgp, mi->ctrl_sock,
		       &mi->t_ctrl_read);

	n = recvfrom(mi->ctrl_sock, &msg, sizeof(msg), 0, NULL, NULL);
	if (n != (ssize_t)sizeof(msg)) {
		if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK)
			zlog_warn("midr_ctrl: recvfrom failed: %s",
				  safe_strerror(errno));
		return;
	}
	if (msg.version != MIDR_CTRL_MSG_VERSION)
		return;

	switch (msg.type) {
	case MIDR_CTRL_PEER_REQUEST: {
		uint32_t target_group = ntohl(msg.target_group);
		struct midr_node_entry req = {};

		/* Receiver-side filter: only act if the request targets our
		 * group; unrelated nodes ignore it (this is what makes the
		 * unavoidable broadcast harmless and the connect targeted). */
		if (target_group == 0 || target_group != mi->local_group_id) {
			zlog_debug("midr_ctrl: ignoring PEER_REQUEST from %pI4 (target group %u, ours %u)",
				   &msg.requester_rid, target_group,
				   mi->local_group_id);
			return;
		}

		/* The message is self-describing — build a transient entry and
		 * peer back; no dependency on the BGP-LS node table. */
		req.node_id.family = AF_INET;
		req.node_id.prefixlen = IPV4_MAX_BITLEN;
		req.node_id.u.prefix4 = msg.requester_rid;
		req.asn = ntohl(msg.requester_asn);
		req.group_id = target_group;
		req.transport_addr = msg.requester_transport;
		req.has_transport_addr = true;

		zlog_info("midr_ctrl: PEER_REQUEST from rid %pI4 transport %pI4 AS %u group %u — peering back",
			  &msg.requester_rid, &msg.requester_transport,
			  (unsigned int)req.asn, target_group);

		midr_try_connect(bgp, &req);
		break;
	}
	default:
		break;
	}
}

void midr_ctrl_init(struct bgp *bgp)
{
	struct bgp_midr *mi = bgp->midr_info;
	struct sockaddr_in sa = {};
	int sock;

	if (!mi)
		return;

	mi->ctrl_sock = -1;
	mi->ctrl_pending = list_new();

	sock = socket(AF_INET, SOCK_DGRAM, 0);
	if (sock < 0) {
		zlog_warn("midr_ctrl: UDP socket() failed: %s",
			  safe_strerror(errno));
		return;
	}
	sockopt_reuseaddr(sock);

	sa.sin_family = AF_INET;
	sa.sin_addr.s_addr = htonl(INADDR_ANY);
	sa.sin_port = htons(MIDR_CTRL_UDP_PORT);
	if (bind(sock, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
		zlog_warn("midr_ctrl: UDP bind(:%u) failed: %s",
			  MIDR_CTRL_UDP_PORT, safe_strerror(errno));
		close(sock);
		return;
	}
	set_nonblocking(sock);
	mi->ctrl_sock = sock;
	event_add_read(bm->master, midr_ctrl_udp_recv, bgp, sock,
		       &mi->t_ctrl_read);

	zlog_info("midr_ctrl: peer-request UDP channel on :%u",
		  MIDR_CTRL_UDP_PORT);
}

void midr_ctrl_finish(struct bgp *bgp)
{
	struct bgp_midr *mi = bgp->midr_info;
	struct listnode *node, *nnode;
	struct midr_ctrl_pending *p;

	if (!mi)
		return;

	event_cancel(&mi->t_ctrl_read);
	event_cancel(&mi->t_ctrl_retx);
	if (mi->ctrl_sock >= 0) {
		close(mi->ctrl_sock);
		mi->ctrl_sock = -1;
	}
	if (mi->ctrl_pending) {
		for (ALL_LIST_ELEMENTS(mi->ctrl_pending, node, nnode, p))
			XFREE(MTYPE_MIDR_CTRL_PENDING, p);
		list_delete(&mi->ctrl_pending);
	}
}

/* ------------------------------------------------------------------ */
/* Peer lifecycle                                                       */
/* ------------------------------------------------------------------ */

static void midr_try_connect(struct bgp *bgp,
			     const struct midr_node_entry *entry)
{
	union sockunion su;
	struct prefix locator;
	struct peer *peer;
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

	/*
	 * Dedup: a session toward this locator already exists.  This both
	 * avoids duplicating a peer and terminates the A<->B notify handshake
	 * — the side that receives the echoed PEER_REQUEST finds the peer it
	 * already created here and stops, so it sends no further notify.
	 */
	if (peer_lookup(bgp, &su))
		return;

	ret = peer_remote_as(bgp, &su, NULL, &asn, AS_EXTERNAL, NULL);
	if (ret != 0) {
		zlog_warn("midr_ctrl: peer_remote_as(%pFX AS %u) failed: %d",
			  &entry->node_id, asn, ret);
		return;
	}

	zlog_info("midr_ctrl: peering initiated with %pFX AS %u",
		  &entry->node_id, asn);

	/* MIDR peers may not be directly connected — allow multi-hop eBGP. */
	peer = peer_lookup(bgp, &su);
	if (peer) {
		struct bgp_midr *mi = bgp->midr_info;

		peer_ebgp_multihop_set(peer, MAXTTL);
		/* Activate BGP-LS so topology info flows directly between
		 * MIDR peers, not only via relay nodes. */
		peer_activate(peer, AFI_BGP_LS, SAFI_BGP_LS);
		/*
		 * Source the TCP from our own transport-address (loopback) so
		 * the far end sees a connection from the locator it configured
		 * as the neighbor.  Without this the SYN is sourced from the
		 * egress interface, the far end finds no matching neighbor, and
		 * the multi-hop loopback session stays stuck in Active.
		 */
		if (mi->transport_addr_set) {
			union sockunion local_su;

			midr_su_from_in_addr(&local_su, mi->local_transport_addr);
			peer_update_source_addr_set(peer, &local_su);
		}
	}

	/*
	 * Bidirectional build-up: ask the target to peer back with us over the
	 * UDP control channel.  Encapsulated here so every connect attempt
	 * (join orchestration or an incoming PEER_REQUEST) notifies the far
	 * end uniformly; the dedup above keeps the handshake from looping.
	 */
	midr_ctrl_send_peer_request(bgp, entry);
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
