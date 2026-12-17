// SPDX-License-Identifier: GPL-2.0-only
/*
 * A test peer for the XNU end of the FKI Ethernet interface. A separate
 * network namespace runs the real Linux IP stack at this end. No packet
 * loopback or alternate data path: every frame crosses fki_net_send/recv.
 * Only the disposable QEMU guest may instantiate it.
 */
#include <linux/cpufeature.h>
#include <linux/dmi.h>
#include <linux/etherdevice.h>
#include <linux/module.h>
#include <linux/workqueue.h>
#include <asm/processor.h>
#include "fki.h"
#include "rx_linked.h"
#include "rx_io.h"
#include "rx_frame.h"

struct rx_peer {
	struct delayed_work poll;
	struct sk_buff_head tx;
	struct net_device *dev;
	bool running;
	u8 frame[ETH_FRAME_LEN + 4];
};

static struct net_device *peer;

static long peer_packet(unsigned int op, void *payload, unsigned int length)
{
#if RX_HAS_IO
	if (op == RX_NET_RECV && !fki_net_pending())
		return 0;
	return rx_darwin_frame(op, payload, length);
#else
	unsigned long flags = fki_enter(NULL, NULL);
	long rc = op == RX_NET_SEND ? fki_net_send(payload, length) : fki_net_recv(payload, length);

	fki_leave(flags, NULL);
	return rc;
#endif
}

static void exchange(struct work_struct *work)
{
	struct rx_peer *p = container_of(to_delayed_work(work), struct rx_peer, poll);
	struct net_device *dev = p->dev;
	struct sk_buff *skb;
	bool more = false;
	unsigned int i;

	/* FKI's world transitions must run in process context. Each visit
	 * owns the FPU state and restores interrupt state before returning. */
	for (i = 0; i < 64 && READ_ONCE(p->running); i++) {
		long rc;
		bool sent = false;

		skb = skb_dequeue(&p->tx);
		if (skb) {
			if (skb->len >= ETH_HLEN && skb->len <= sizeof(p->frame) &&
			    !skb_copy_bits(skb, 0, p->frame, skb->len)) {
				rc = peer_packet(RX_NET_SEND, p->frame, skb->len);
				if (rc == skb->len) {
					dev->stats.tx_packets++;
					dev->stats.tx_bytes += skb->len;
					sent = true;
				}
			}
			if (!sent)
				dev->stats.tx_dropped++;
			consume_skb(skb);
		}
		rc = peer_packet(RX_NET_RECV, p->frame, sizeof(p->frame));
		if (rc == 0 && !sent)
			break;
		if (rc == 0)
			continue;
		if (rc < ETH_HLEN || rc > sizeof(p->frame)) {
			dev->stats.rx_dropped++;
			continue;
		}
		skb = netdev_alloc_skb_ip_align(dev, rc);
		if (!skb) {
			dev->stats.rx_dropped++;
			continue;
		}
		skb_put_data(skb, p->frame, rc);
		skb->protocol = eth_type_trans(skb, dev);
		dev->stats.rx_packets++;
		dev->stats.rx_bytes += rc;
		netif_rx(skb);
	}
	if (!READ_ONCE(p->running))
		return;
	if (netif_queue_stopped(dev) && skb_queue_len(&p->tx) < 64)
		netif_wake_queue(dev);
	more = !skb_queue_empty(&p->tx) || fki_net_pending() > 0;
	schedule_delayed_work(&p->poll, more ? 0 : msecs_to_jiffies(8));
}

static netdev_tx_t peer_tx(struct sk_buff *skb, struct net_device *dev)
{
	struct rx_peer *p = netdev_priv(dev);

	skb_queue_tail(&p->tx, skb);
	if (skb_queue_len(&p->tx) >= 128)
		netif_stop_queue(dev);
	mod_delayed_work(system_wq, &p->poll, 0);
	return NETDEV_TX_OK;
}

static int peer_up(struct net_device *dev)
{
	struct rx_peer *p = netdev_priv(dev);

	WRITE_ONCE(p->running, true);
	netif_start_queue(dev);
	schedule_delayed_work(&p->poll, 0);
	return 0;
}

static int peer_down(struct net_device *dev)
{
	struct rx_peer *p = netdev_priv(dev);

	WRITE_ONCE(p->running, false);
	netif_tx_disable(dev);
	cancel_delayed_work_sync(&p->poll);
	skb_queue_purge(&p->tx);
	return 0;
}

static const struct net_device_ops peer_ops = {
	.ndo_open = peer_up,
	.ndo_stop = peer_down,
	.ndo_start_xmit = peer_tx,
	.ndo_validate_addr = eth_validate_addr,
};

static int __init start_peer(void)
{
	struct rx_peer *p;
	int rc;

	if (!boot_cpu_has(X86_FEATURE_HYPERVISOR) ||
	    !dmi_match(DMI_PRODUCT_NAME, "ryxunx-fki-test") ||
	    fki_version() != FKI_VERSION)
		return -ENODEV;
	peer = alloc_etherdev(sizeof(*p));
	if (!peer)
		return -ENOMEM;
	p = netdev_priv(peer);
	p->dev = peer;
	skb_queue_head_init(&p->tx);
	INIT_DELAYED_WORK(&p->poll, exchange);
	strscpy(peer->name, "rxpeer0", IFNAMSIZ);
	peer->netdev_ops = &peer_ops;
	peer->max_mtu = ETH_DATA_LEN;
	/* Same locally administered address as XnuEthernet's ARP probe. */
	eth_hw_addr_set(peer, ((const u8[]){2, 0x58, 0x4e, 0x55, 0, 1}));
	rc = register_netdev(peer);
	if (rc)
		free_netdev(peer);
	return rc;
}

static void __exit stop_peer(void)
{
	unregister_netdev(peer);
	free_netdev(peer);
}

module_init(start_peer);
module_exit(stop_peer);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("ryxunx VM-only endpoint for FKI network integration tests");
