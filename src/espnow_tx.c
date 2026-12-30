/*
 * espnow_tx.c - raw netlink nl80211 mgmt_tx injector, no libnl dependency.
 *
 * Sends an 802.11 vendor-specific action frame (category 127, OUI 18:fe:34)
 * which is the carrier used by ESP-NOW. Uses NL80211_CMD_FRAME.
 *
 * Build: aarch64-linux-gnu-gcc -static -I<kernel>/include/uapi espnow_tx.c -o espnow_tx
 * Usage: espnow_tx <ifname> [da-hex]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <linux/netlink.h>
#include <linux/genetlink.h>
#include <linux/nl80211.h>
#include <net/if.h>
#include <arpa/inet.h>

#define MAX_NL 8192

/* userspace-only nlattr helpers (not exported by kernel UAPI headers) */
#ifndef NLA_HDRLEN
#define NLA_HDRLEN ((int)NLA_ALIGN(sizeof(struct nlattr)))
#endif
#ifndef NLA_DATA
#define NLA_DATA(nla) ((char *)(nla) + NLA_HDRLEN)
#endif
#ifndef NLA_OK
#define NLA_OK(nla, len) ((len) >= (int)NLA_HDRLEN && \
			  (nla)->nla_len >= NLA_HDRLEN && \
			  (nla)->nla_len <= (len))
#endif
#ifndef NLA_NEXT
#define NLA_NEXT(nla, len) ({ int _l = NLA_ALIGN((nla)->nla_len); \
			      (char *)(nla) + _l; (len) -= _l; })
#endif

struct nlmsg {
	char buf[MAX_NL];
	int len;
};

static void nl_init(struct nlmsg *m, int type, int flags, int seq)
{
	struct nlmsghdr *nh = (struct nlmsghdr *)m->buf;
	memset(nh, 0, sizeof(*nh));
	nh->nlmsg_type = type;
	nh->nlmsg_flags = flags;
	nh->nlmsg_seq = seq;
	m->len = NLMSG_HDRLEN;
}

static void genl_init(struct nlmsg *m, int cmd)
{
	struct genlmsghdr *gh = (struct genlmsghdr *)(m->buf + NLMSG_HDRLEN);
	gh->cmd = cmd;
	gh->version = 0;
	m->len = NLMSG_HDRLEN + GENL_HDRLEN;
}

static struct nlattr *add_attr(struct nlmsg *m, int type, const void *data, int dlen)
{
	struct nlattr *a = (struct nlattr *)(m->buf + m->len);
	a->nla_type = type;
	a->nla_len = NLA_HDRLEN + dlen;
	memcpy((char *)a + NLA_HDRLEN, data, dlen);
	m->len += NLA_ALIGN(NLA_HDRLEN + dlen);
	return a;
}

static void finish(struct nlmsg *m)
{
	((struct nlmsghdr *)m->buf)->nlmsg_len = m->len;
}

static int resolve_family(int sock)
{
	struct nlmsg m;
	char rbuf[MAX_NL];
	const char *name = "nl80211";
	int rlen;
	struct nlmsghdr *nh;

	nl_init(&m, GENL_ID_CTRL, NLM_F_REQUEST, 1);
	genl_init(&m, CTRL_CMD_GETFAMILY);
	add_attr(&m, CTRL_ATTR_FAMILY_NAME, name, strlen(name) + 1);
	finish(&m);

	if (send(sock, m.buf, m.len, 0) < 0) {
		perror("send GETFAMILY");
		return -1;
	}
	rlen = recv(sock, rbuf, sizeof(rbuf), 0);
	if (rlen <= 0) {
		perror("recv GETFAMILY");
		return -1;
	}
	for (nh = (struct nlmsghdr *)rbuf; NLMSG_OK(nh, rlen);
	     nh = NLMSG_NEXT(nh, rlen)) {
		struct genlmsghdr *gh;
		struct nlattr *na;
		int alen, naoff;
		if (nh->nlmsg_type == NLMSG_ERROR)
			continue;
		gh = (struct genlmsghdr *)NLMSG_DATA(nh);
		alen = nh->nlmsg_len - NLMSG_HDRLEN - GENL_HDRLEN;
		naoff = GENL_HDRLEN;
		while (alen >= (int)NLA_HDRLEN) {
			na = (struct nlattr *)((char *)gh + naoff);
			if (na->nla_len < NLA_HDRLEN || na->nla_len > alen)
				break;
			if (na->nla_type == CTRL_ATTR_FAMILY_ID)
				return *(unsigned short *)NLA_DATA(na);
			naoff += NLA_ALIGN(na->nla_len);
			alen -= NLA_ALIGN(na->nla_len);
		}
	}
	return -1;
}

static int hex2bytes(const char *s, unsigned char *out, int max)
{
	int n = 0;
	while (s[0] && s[1] && n < max) {
		char b[3] = { s[0], s[1], 0 };
		out[n++] = (unsigned char)strtoul(b, NULL, 16);
		s += 2;
	}
	return n;
}

int main(int argc, char **argv)
{
	int sock, fam, ifindex, rlen, got_status = 0;
	struct nlmsg m;
	char rbuf[MAX_NL];
	struct nlmsghdr *nh;
	unsigned char frame[128];
	int flen;
	unsigned char sa[6] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
	struct ifreq ifr;
	int lsock;
	const char *ifname = argc > 1 ? argv[1] : "wlan0";
	const char *dahex = argc > 2 ? argv[2] : "ffffffffffff";
	unsigned char category = argc > 3 ? (unsigned char)strtoul(argv[3], NULL, 0) : 0x7f;
	int plen = argc > 4 ? atoi(argv[4]) : 11;  /* payload length, default 11 */

	/* Read the real MAC of the interface dynamically (avoid stale hardcoded SA). */
	lsock = socket(AF_INET, SOCK_DGRAM, 0);
	if (lsock >= 0) {
		memset(&ifr, 0, sizeof(ifr));
		strncpy(ifr.ifr_name, ifname, IFNAMSIZ - 1);
		if (ioctl(lsock, SIOCGIFHWADDR, &ifr) == 0)
			memcpy(sa, ifr.ifr_hwaddr.sa_data, 6);
		close(lsock);
	}

	sock = socket(AF_NETLINK, SOCK_RAW, NETLINK_GENERIC);
	if (sock < 0) { perror("socket"); return 1; }
	fam = resolve_family(sock);
	if (fam < 0) { fprintf(stderr, "nl80211 family not found\n"); return 1; }
	printf("nl80211 family id = %d\n", fam);

	ifindex = if_nametoindex(ifname);
	if (!ifindex) { fprintf(stderr, "no iface %s\n", ifname); return 1; }

	/* 802.11 Action frame: FC=0x00d0, DA, SA, BSSID, seq */
	memset(frame, 0, sizeof(frame));
	frame[0] = 0xd0;                 /* subtype Action, type Mgmt */
	frame[1] = 0x00;
	hex2bytes(dahex, frame + 4, 6);  /* addr1 = DA */
	memcpy(frame + 10, sa, 6);        /* addr2 = SA */
	memcpy(frame + 16, frame + 4, 6);/* addr3 = BSSID = DA */
	/* body: category (default 127 vendor specific), OUI 18:fe:34 */
	frame[24] = category;
	frame[25] = 0x18;
	frame[26] = 0xfe;
	frame[27] = 0x34;
	{
		int k;
		const char *pat = "ESPNOW-TEST";
		for (k = 0; k < plen && k < (int)sizeof(frame) - 28; k++)
			frame[28 + k] = pat[k % 11];
	}
	flen = 28 + plen;

	printf("frame len=%d da=%s sa=%02x:%02x:%02x:%02x:%02x:%02x cat=0x%02x\n",
	       flen, dahex, sa[0], sa[1], sa[2], sa[3], sa[4], sa[5], category);

	nl_init(&m, fam, NLM_F_REQUEST | NLM_F_ACK, 2);
	genl_init(&m, NL80211_CMD_FRAME);
	add_attr(&m, NL80211_ATTR_IFINDEX, &ifindex, 4);
	add_attr(&m, NL80211_ATTR_FRAME, frame, flen);
	/* freq 2412 (channel 1); driver ignores it during ROC but keep it explicit */
	{
		unsigned int freq = 2412;
		add_attr(&m, NL80211_ATTR_WIPHY_FREQ, &freq, 4);
	}
	finish(&m);

	if (send(sock, m.buf, m.len, 0) < 0) { perror("send FRAME"); return 1; }

	/* collect ACK / TX status */
	rlen = recv(sock, rbuf, sizeof(rbuf), 0);
	if (rlen < 0) { perror("recv status"); return 1; }
	for (nh = (struct nlmsghdr *)rbuf; NLMSG_OK(nh, rlen);
	     nh = NLMSG_NEXT(nh, rlen)) {
		struct genlmsghdr *gh;
		struct nlattr *na;
		int alen, naoff;
		if (nh->nlmsg_type == NLMSG_ERROR) {
			struct nlmsgerr *e = (struct nlmsgerr *)NLMSG_DATA(nh);
			fprintf(stderr, "NLMSG_ERROR: %d\n", e->error);
			return 1;
		}
		gh = (struct genlmsghdr *)NLMSG_DATA(nh);
		printf("rx cmd=%d\n", gh->cmd);
		if (gh->cmd == NL80211_CMD_FRAME_TX_STATUS) {
			alen = nh->nlmsg_len - NLMSG_HDRLEN - GENL_HDRLEN;
			naoff = GENL_HDRLEN;
			while (alen >= (int)NLA_HDRLEN) {
				na = (struct nlattr *)((char *)gh + naoff);
				if (na->nla_len < NLA_HDRLEN || na->nla_len > alen)
					break;
				if (na->nla_type == NL80211_ATTR_ACK)
					printf("TX status: %s\n",
					       *(unsigned char *)NLA_DATA(na) ? "ACK" : "NO-ACK");
				else if (na->nla_type == NL80211_ATTR_COOKIE)
					printf("cookie = %llu\n",
					       (unsigned long long)*(unsigned long long *)NLA_DATA(na));
				naoff += NLA_ALIGN(na->nla_len);
				alen -= NLA_ALIGN(na->nla_len);
			}
			got_status = 1;
		}
	}
	printf("mgmt_tx done (status=%d)\n", got_status);
	close(sock);
	return 0;
}
