/*
 * create_if.c - raw netlink NL80211_CMD_NEW_INTERFACE / DEL_INTERFACE.
 * No libnl, no hostapd. Creates a P2P-GO or AP interface on a wiphy.
 * Build: aarch64-linux-gnu-gcc -static -I<kernel>/include/uapi create_if.c -o create_if
 * Usage: create_if add <phy> <name> <iftype-num>   (iftype: 4=monitor 3=AP 9=P2P-GO 10=P2P-CLIENT)
 *        create_if del <ifname>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/socket.h>
#include <linux/netlink.h>
#include <linux/genetlink.h>
#include <linux/nl80211.h>
#include <net/if.h>

#define MAX_NL 8192

#ifndef NLA_HDRLEN
#define NLA_HDRLEN ((int)NLA_ALIGN(sizeof(struct nlattr)))
#endif
#ifndef NLA_DATA
#define NLA_DATA(nla) ((char *)(nla) + NLA_HDRLEN)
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
	gh->cmd = cmd; gh->version = 0;
	m->len = NLMSG_HDRLEN + GENL_HDRLEN;
}
static void add_attr(struct nlmsg *m, int type, const void *data, int dlen)
{
	struct nlattr *a = (struct nlattr *)(m->buf + m->len);
	a->nla_type = type; a->nla_len = NLA_HDRLEN + dlen;
	memcpy((char *)a + NLA_HDRLEN, data, dlen);
	m->len += NLA_ALIGN(NLA_HDRLEN + dlen);
}
static void finish(struct nlmsg *m)
{
	((struct nlmsghdr *)m->buf)->nlmsg_len = m->len;
}
static int resolve_family(int sock)
{
	struct nlmsg m; char rbuf[MAX_NL];
	const char *name = "nl80211";
	int rlen; struct nlmsghdr *nh;
	nl_init(&m, GENL_ID_CTRL, NLM_F_REQUEST, 1);
	genl_init(&m, CTRL_CMD_GETFAMILY);
	add_attr(&m, CTRL_ATTR_FAMILY_NAME, name, strlen(name) + 1);
	finish(&m);
	send(sock, m.buf, m.len, 0);
	rlen = recv(sock, rbuf, sizeof(rbuf), 0);
	for (nh = (struct nlmsghdr *)rbuf; NLMSG_OK(nh, rlen);
	     nh = NLMSG_NEXT(nh, rlen)) {
		struct genlmsghdr *gh;
		struct nlattr *na;
		int alen, naoff;
		if (nh->nlmsg_type == NLMSG_ERROR) continue;
		gh = (struct genlmsghdr *)NLMSG_DATA(nh);
		alen = nh->nlmsg_len - NLMSG_HDRLEN - GENL_HDRLEN;
		naoff = GENL_HDRLEN;
		while (alen >= (int)NLA_HDRLEN) {
			na = (struct nlattr *)((char *)gh + naoff);
			if (na->nla_len < NLA_HDRLEN || na->nla_len > alen) break;
			if (na->nla_type == CTRL_ATTR_FAMILY_ID)
				return *(unsigned short *)NLA_DATA(na);
			naoff += NLA_ALIGN(na->nla_len);
			alen -= NLA_ALIGN(na->nla_len);
		}
	}
	return -1;
}
static int check_reply(int sock)
{
	char rbuf[MAX_NL];
	int rlen = recv(sock, rbuf, sizeof(rbuf), 0);
	struct nlmsghdr *nh;
	if (rlen < 0) return -1;
	for (nh = (struct nlmsghdr *)rbuf; NLMSG_OK(nh, rlen);
	     nh = NLMSG_NEXT(nh, rlen)) {
		if (nh->nlmsg_type == NLMSG_ERROR) {
			struct nlmsgerr *e = (struct nlmsgerr *)NLMSG_DATA(nh);
			return e->error;
		}
	}
	return 0;
}
int main(int argc, char **argv)
{
	int sock, fam, ret;
	struct nlmsg m;
	if (argc < 2) {
		fprintf(stderr, "usage: create_if add <phy> <name> <iftype> | del <ifname>\n");
		return 1;
	}
	sock = socket(AF_NETLINK, SOCK_RAW, NETLINK_GENERIC);
	if (sock < 0) { perror("socket"); return 1; }
	fam = resolve_family(sock);
	if (fam < 0) { fprintf(stderr, "no nl80211\n"); return 1; }
	printf("nl80211 family=%d\n", fam);

	if (!strcmp(argv[1], "add") && argc >= 5) {
		unsigned int wiphy = (unsigned int)strtoul(argv[2], NULL, 0);
		const char *name = argv[3];
		unsigned int type = (unsigned int)strtoul(argv[4], NULL, 0);
		nl_init(&m, fam, NLM_F_REQUEST | NLM_F_ACK, 2);
		genl_init(&m, NL80211_CMD_NEW_INTERFACE);
		add_attr(&m, NL80211_ATTR_WIPHY, &wiphy, 4);
		add_attr(&m, NL80211_ATTR_IFNAME, name, strlen(name) + 1);
		add_attr(&m, NL80211_ATTR_IFTYPE, &type, 4);
		finish(&m);
		ret = send(sock, m.buf, m.len, 0);
		printf("send=%d\n", ret);
		ret = check_reply(sock);
		printf("add %s type=%u reply=%d (%s)\n", name, type, ret,
		       ret ? strerror(-ret) : "OK");
	} else if (!strcmp(argv[1], "del") && argc >= 3) {
		int ifidx = if_nametoindex(argv[2]);
		if (!ifidx) { fprintf(stderr, "no iface %s\n", argv[2]); return 1; }
		nl_init(&m, fam, NLM_F_REQUEST | NLM_F_ACK, 3);
		genl_init(&m, NL80211_CMD_DEL_INTERFACE);
		add_attr(&m, NL80211_ATTR_IFINDEX, &ifidx, 4);
		finish(&m);
		send(sock, m.buf, m.len, 0);
		ret = check_reply(sock);
		printf("del %s reply=%d (%s)\n", argv[2], ret,
		       ret ? strerror(-ret) : "OK");
	}
	close(sock);
	return 0;
}
