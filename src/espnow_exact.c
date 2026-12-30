/*
 * espnow_exact.c - send an ESP-NOW v2 frame using RPINOW's exact format.
 * Raw netlink NL80211_CMD_FRAME, no libnl.
 * Build: aarch64-linux-gnu-gcc -static -I<kernel>/include/uapi espnow_exact.c -o espnow_exact
 * Usage: espnow_exact <ifname> <da-hex> <payload-len>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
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

struct nlmsg { char buf[MAX_NL]; int len; };
static void nl_init(struct nlmsg *m, int type, int flags, int seq){
	struct nlmsghdr *nh=(struct nlmsghdr*)m->buf; memset(nh,0,sizeof(*nh));
	nh->nlmsg_type=type; nh->nlmsg_flags=flags; nh->nlmsg_seq=seq; m->len=NLMSG_HDRLEN; }
static void genl_init(struct nlmsg *m, int cmd){
	struct genlmsghdr *gh=(struct genlmsghdr*)(m->buf+NLMSG_HDRLEN); gh->cmd=cmd; gh->version=0;
	m->len=NLMSG_HDRLEN+GENL_HDRLEN; }
static void add_attr(struct nlmsg *m, int type, const void *data, int dlen){
	struct nlattr *a=(struct nlattr*)(m->buf+m->len); a->nla_type=type; a->nla_len=NLA_HDRLEN+dlen;
	memcpy((char*)a+NLA_HDRLEN,data,dlen); m->len+=NLA_ALIGN(NLA_HDRLEN+dlen); }
static void finish(struct nlmsg *m){ ((struct nlmsghdr*)m->buf)->nlmsg_len=m->len; }
static int resolve_family(int sock){
	struct nlmsg m; char rb[MAX_NL]; const char *name="nl80211"; int rl; struct nlmsghdr *nh;
	nl_init(&m,GENL_ID_CTRL,NLM_F_REQUEST,1); genl_init(&m,CTRL_CMD_GETFAMILY);
	add_attr(&m,CTRL_ATTR_FAMILY_NAME,name,strlen(name)+1); finish(&m);
	send(sock,m.buf,m.len,0); rl=recv(sock,rb,sizeof(rb),0);
	for(nh=(struct nlmsghdr*)rb;NLMSG_OK(nh,rl);nh=NLMSG_NEXT(nh,rl)){
		struct genlmsghdr *gh; struct nlattr *na; int alen,off;
		if(nh->nlmsg_type==NLMSG_ERROR) continue;
		gh=(struct genlmsghdr*)NLMSG_DATA(nh); alen=nh->nlmsg_len-NLMSG_HDRLEN-GENL_HDRLEN; off=GENL_HDRLEN;
		while(alen>=(int)NLA_HDRLEN){ na=(struct nlattr*)((char*)gh+off);
			if(na->nla_len<NLA_HDRLEN||na->nla_len>alen) break;
			if(na->nla_type==CTRL_ATTR_FAMILY_ID) return *(unsigned short*)NLA_DATA(na);
			off+=NLA_ALIGN(na->nla_len); alen-=NLA_ALIGN(na->nla_len); }
	} return -1; }
static int hex2bytes(const char *s, unsigned char *out, int max){
	int n=0; while(s[0]&&s[1]&&n<max){ char b[3]={s[0],s[1],0}; out[n++]=(unsigned char)strtoul(b,NULL,16); s+=2; } return n; }

int main(int argc, char **argv){
	int sock,fam,ifindex,rl; struct nlmsg m; char rb[MAX_NL]; struct nlmsghdr *nh;
	unsigned char frame[1600]; int flen;
	unsigned char sa[6]={0}, da[6]; struct ifreq ifr; int ls;
	const char *ifname=argc>1?argv[1]:"wlan0";
	const char *dahex=argc>2?argv[2]:"ffffffffffff";
	int plen=argc>3?atoi(argv[3]):12;
	if(plen<1) plen=1; if(plen>1470) plen=1470;

	ls=socket(AF_INET,SOCK_DGRAM,0);
	if(ls>=0){ memset(&ifr,0,sizeof(ifr)); strncpy(ifr.ifr_name,ifname,IFNAMSIZ-1);
		if(ioctl(ls,SIOCGIFHWADDR,&ifr)==0) memcpy(sa,ifr.ifr_hwaddr.sa_data,6); close(ls); }
	hex2bytes(dahex,da,6);

	/* --- MAC header (24B), RPINOW style --- */
	memset(frame,0,sizeof(frame));
	frame[0]=0xd0; frame[1]=0x00;                 /* Action, order=0 */
	/* duration = 0 (offset 2-3) */
	memcpy(frame+4,da,6);                          /* addr1 DA */
	memcpy(frame+10,sa,6);                         /* addr2 SA */
	memset(frame+16,0xff,6);                       /* addr3 BSSID = broadcast */
	/* seq ctrl (offset 22-23) = 0 */

	/* --- Body: category + OUI + 4 random + vendor element --- */
	int off=24;
	frame[off++]=0x7f;                             /* category vendor specific */
	frame[off++]=0x18; frame[off++]=0xfe; frame[off++]=0x34;  /* OUI */
	/* random 4 bytes (deterministic here) */
	frame[off++]=0x01; frame[off++]=0x02; frame[off++]=0x03; frame[off++]=0x04;
	/* vendor element: ID=0xdd, len=5+plen, OUI, type=0x04, ver=0x02 */
	frame[off++]=0xdd;
	frame[off++]=(unsigned char)(5+plen);
	frame[off++]=0x18; frame[off++]=0xfe; frame[off++]=0x34;
	frame[off++]=0x04;                             /* ESP_NOW_TYPE */
	frame[off++]=0x02;                             /* version 2, no more-data */
	{ int k; const char *p="ESPNOW-EXACT-TEST"; for(k=0;k<plen;k++) frame[off+k]=p[k%16]; }
	flen=off+plen;

	printf("EXACT frame len=%d (payload=%d) da=%02x%02x%02x%02x%02x%02x sa=%02x:%02x:%02x:%02x:%02x:%02x\n",
	       flen,plen,da[0],da[1],da[2],da[3],da[4],da[5],sa[0],sa[1],sa[2],sa[3],sa[4],sa[5]);

	sock=socket(AF_NETLINK,SOCK_RAW,NETLINK_GENERIC);
	if(sock<0){perror("socket");return 1;}
	fam=resolve_family(sock); if(fam<0){fprintf(stderr,"no nl80211\n");return 1;}
	ifindex=if_nametoindex(ifname); if(!ifindex){fprintf(stderr,"no iface\n");return 1;}

	nl_init(&m,fam,NLM_F_REQUEST|NLM_F_ACK,2); genl_init(&m,NL80211_CMD_FRAME);
	add_attr(&m,NL80211_ATTR_IFINDEX,&ifindex,4);
	add_attr(&m,NL80211_ATTR_FRAME,frame,flen);
	{ unsigned int freq=2412; add_attr(&m,NL80211_ATTR_WIPHY_FREQ,&freq,4); }
	finish(&m);
	if(send(sock,m.buf,m.len,0)<0){perror("send");return 1;}
	rl=recv(sock,rb,sizeof(rb),0);
	for(nh=(struct nlmsghdr*)rb;NLMSG_OK(nh,rl);nh=NLMSG_NEXT(nh,rl)){
		if(nh->nlmsg_type==NLMSG_ERROR){ struct nlmsgerr *e=(struct nlmsgerr*)NLMSG_DATA(nh);
			printf("NLMSG_ERROR: %d\n",e->error); return 1; }
		struct genlmsghdr *gh=(struct genlmsghdr*)NLMSG_DATA(nh);
		if(gh->cmd==NL80211_CMD_FRAME_TX_STATUS) printf("TX_STATUS received\n");
	}
	printf("exact mgmt_tx done\n");
	close(sock); return 0;
}
