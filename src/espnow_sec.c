/*
 * espnow_sec.c - WOO-side ESP-NOW CCMP secure RX/TX tool/daemon.
 *
 * Features:
 *   - raw nl80211 mgmt RX/TX (no libnl), protected action frames (d0/e0)
 *   - AES-128 key derivation: KEK = AES-ECB(PMK, LMK)
 *   - CCMP encrypt/decrypt (AES-CCM, M=8, L=2, 13-byte nonce, 22-byte AAD)
 *   - ESP-NOW v1/v2 vendor element parse/build, v2 multi-element reassembly
 *   - per-peer LMK table, per-peer RX PN anti-replay window (64)
 *   - TX PN from explicit -P or persistent state file (-S)
 *
 * Self-contained AES-128/CCM (no OpenSSL dependency); static friendly.
 *
 * Usage:
 *   espnow_sec selftest
 *   espnow_sec rx [-i IFACE]... [-t SEC] [-c COUNT] -p PMK [-k MAC=LMK]... [-L LMK] [-v]
 *   espnow_sec tx <ifname> <freq_mhz> <da-mac> <payload> [-p PMK] [-k DA=LMK|-L LMK]
 *                 [-P PN] [-S statefile] [-V 1|2] [-x] [-n] [-v]
 *
 * Key format: 32 hex chars or 16 raw ASCII chars.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <time.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <linux/netlink.h>
#include <linux/genetlink.h>
#include <linux/nl80211.h>
#include <net/if.h>

#define MAX_NL 16384
#ifndef NLA_HDRLEN
#define NLA_HDRLEN ((int)NLA_ALIGN(sizeof(struct nlattr)))
#endif
#ifndef NLA_DATA
#define NLA_DATA(nla) ((char *)(nla) + NLA_HDRLEN)
#endif

#define ESP_NOW_OUI "\x18\xfe\x34"
#define ESP_NOW_CATEGORY 0x7f
#define ESP_NOW_TYPE 0x04
#define ESP_V1 1
#define ESP_V2 2
#define MAX_IFACES 8
#define MAX_PEERS 32
#define MAX_PAYLOAD 2048
#define MAX_FRAME 4096
#define PN_WINDOW 64

/* ===================== AES-128 (encrypt only) ===================== */
struct aes128_ctx {
    uint8_t rk[176];
};

static const uint8_t aes_sbox[256] = {
    0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
    0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
    0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
    0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
    0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
    0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
    0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
    0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
    0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
    0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
    0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
    0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
    0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
    0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
    0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
    0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16
};

static const uint8_t aes_rcon[11] = {
    0x00,0x01,0x02,0x04,0x08,0x10,0x20,0x40,0x80,0x1b,0x36
};

static uint8_t xtime(uint8_t x)
{
    return (uint8_t)((x << 1) ^ ((x >> 7) * 0x1b));
}

static void aes128_init(struct aes128_ctx *c, const uint8_t key[16])
{
    int i, bytes = 16, rcon_i = 1;
    uint8_t t[4];

    memcpy(c->rk, key, 16);
    while (bytes < 176) {
        memcpy(t, c->rk + bytes - 4, 4);
        if ((bytes % 16) == 0) {
            uint8_t tmp = t[0];
            t[0] = (uint8_t)(aes_sbox[t[1]] ^ aes_rcon[rcon_i++]);
            t[1] = aes_sbox[t[2]];
            t[2] = aes_sbox[t[3]];
            t[3] = aes_sbox[tmp];
        }
        for (i = 0; i < 4; i++) {
            c->rk[bytes] = (uint8_t)(c->rk[bytes - 16] ^ t[i]);
            bytes++;
        }
    }
}

static void aes_shift_rows(uint8_t s[16])
{
    uint8_t t[16];
    int r, c;
    for (r = 0; r < 4; r++)
        for (c = 0; c < 4; c++)
            t[4 * c + r] = s[4 * ((c + r) % 4) + r];
    memcpy(s, t, 16);
}

static void aes_mix_columns(uint8_t s[16])
{
    int c;
    for (c = 0; c < 4; c++) {
        uint8_t *p = s + 4 * c;
        uint8_t a0 = p[0], a1 = p[1], a2 = p[2], a3 = p[3];
        uint8_t t = (uint8_t)(a0 ^ a1 ^ a2 ^ a3);
        p[0] = (uint8_t)(a0 ^ t ^ xtime((uint8_t)(a0 ^ a1)));
        p[1] = (uint8_t)(a1 ^ t ^ xtime((uint8_t)(a1 ^ a2)));
        p[2] = (uint8_t)(a2 ^ t ^ xtime((uint8_t)(a2 ^ a3)));
        p[3] = (uint8_t)(a3 ^ t ^ xtime((uint8_t)(a3 ^ a0)));
    }
}

static void aes128_encrypt_block(const struct aes128_ctx *c,
                                 const uint8_t in[16], uint8_t out[16])
{
    uint8_t s[16];
    int i, round;

    memcpy(s, in, 16);
    for (i = 0; i < 16; i++)
        s[i] ^= c->rk[i];
    for (round = 1; round <= 10; round++) {
        for (i = 0; i < 16; i++)
            s[i] = aes_sbox[s[i]];
        aes_shift_rows(s);
        if (round != 10)
            aes_mix_columns(s);
        for (i = 0; i < 16; i++)
            s[i] ^= c->rk[round * 16 + i];
    }
    memcpy(out, s, 16);
}

static void derive_key(const uint8_t pmk[16], const uint8_t lmk[16],
                       uint8_t key[16])
{
    struct aes128_ctx c;
    aes128_init(&c, pmk);
    aes128_encrypt_block(&c, lmk, key);
}

/* ===================== AES-CCM (M=8, L=2) ===================== */
static void ccm_ctr_xor(const struct aes128_ctx *ctx, const uint8_t nonce[13],
                        uint8_t *buf, int len)
{
    uint8_t a[16], s[16];
    int off, ctr = 1;

    while (len > 0) {
        int chunk = len > 16 ? 16 : len;
        a[0] = 0x01; /* L-1, L=2 */
        memcpy(a + 1, nonce, 13);
        a[14] = (uint8_t)(ctr >> 8);
        a[15] = (uint8_t)(ctr & 0xff);
        aes128_encrypt_block(ctx, a, s);
        for (off = 0; off < chunk; off++)
            buf[off] ^= s[off];
        buf += chunk;
        len -= chunk;
        ctr++;
    }
}

static void ccm_tag(const struct aes128_ctx *ctx, const uint8_t nonce[13],
                    const uint8_t *aad, int alen,
                    const uint8_t *pt, int len, uint8_t tag[8])
{
    uint8_t x[16], b[16], e[16];
    int off, i;

    /* B0: Adata=1, M'=3 (M=8), L'=1 (L=2) => 0x40|0x18|0x01 = 0x59 */
    memset(b, 0, sizeof(b));
    b[0] = 0x59;
    memcpy(b + 1, nonce, 13);
    b[14] = (uint8_t)(len >> 8);
    b[15] = (uint8_t)(len & 0xff);
    aes128_encrypt_block(ctx, b, x);

    if (alen > 0) {
        uint8_t abuf[256];
        int n = 2 + alen;
        if (alen >= 0xff00 || n > (int)sizeof(abuf)) {
            /* our AAD is fixed 22 bytes; reject overly large */
            memset(tag, 0, 8);
            return;
        }
        abuf[0] = (uint8_t)(alen >> 8);
        abuf[1] = (uint8_t)(alen & 0xff);
        memcpy(abuf + 2, aad, alen);
        memset(abuf + n, 0, 16); /* enough padding for final partial block */
        for (off = 0; off < n; off += 16) {
            for (i = 0; i < 16; i++)
                x[i] ^= abuf[off + i];
            aes128_encrypt_block(ctx, x, e);
            memcpy(x, e, 16);
        }
    }

    for (off = 0; off < len; off += 16) {
        int chunk = len - off > 16 ? 16 : len - off;
        memset(b, 0, sizeof(b));
        memcpy(b, pt + off, chunk);
        for (i = 0; i < 16; i++)
            x[i] ^= b[i];
        aes128_encrypt_block(ctx, x, e);
        memcpy(x, e, 16);
    }
    memcpy(tag, x, 8);
}

static void ccm_encrypt(const uint8_t key[16], const uint8_t nonce[13],
                        const uint8_t *aad, int alen,
                        const uint8_t *pt, int len,
                        uint8_t *ct, uint8_t tag[8])
{
    struct aes128_ctx ctx;
    uint8_t t[8], a0[16], s0[16];
    int i;

    aes128_init(&ctx, key);
    ccm_tag(&ctx, nonce, aad, alen, pt, len, t);
    memcpy(ct, pt, len);
    ccm_ctr_xor(&ctx, nonce, ct, len);
    /* S0 masks tag: A0 = 0x01 || nonce || 0x0000 */
    a0[0] = 0x01;
    memcpy(a0 + 1, nonce, 13);
    a0[14] = 0;
    a0[15] = 0;
    aes128_encrypt_block(&ctx, a0, s0);
    for (i = 0; i < 8; i++)
        tag[i] = (uint8_t)(t[i] ^ s0[i]);
}

static int ccm_decrypt(const uint8_t key[16], const uint8_t nonce[13],
                       const uint8_t *aad, int alen,
                       const uint8_t *ct, int len, const uint8_t tag[8],
                       uint8_t *pt)
{
    struct aes128_ctx ctx;
    uint8_t t[8], a0[16], s0[16], diff = 0;
    int i;

    aes128_init(&ctx, key);
    memcpy(pt, ct, len);
    ccm_ctr_xor(&ctx, nonce, pt, len);
    ccm_tag(&ctx, nonce, aad, alen, pt, len, t);
    a0[0] = 0x01;
    memcpy(a0 + 1, nonce, 13);
    a0[14] = 0;
    a0[15] = 0;
    aes128_encrypt_block(&ctx, a0, s0);
    for (i = 0; i < 8; i++)
        diff |= (uint8_t)(t[i] ^ s0[i] ^ tag[i]);
    return diff == 0 ? 0 : -1;
}

/* ===================== helpers ===================== */
static int hexval(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int parse_hex(const char *s, uint8_t *out, int maxlen)
{
    int n = 0;
    if (s && s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
        s += 2;
    while (s && s[0] && s[1] && n < maxlen) {
        int hi = hexval(s[0]), lo = hexval(s[1]);
        if (hi < 0 || lo < 0)
            break;
        out[n++] = (uint8_t)((hi << 4) | lo);
        s += 2;
    }
    return (s && s[0] == '\0') ? n : -1;
}

/* 32 hex chars or 16 raw ASCII chars */
static int parse_key(const char *s, uint8_t out[16])
{
    size_t len;
    int i, allhex = 1;
    if (!s) return -1;
    len = strlen(s);
    if (len == 32) {
        for (i = 0; i < 32; i++)
            if (hexval((unsigned char)s[i]) < 0) { allhex = 0; break; }
        if (allhex) {
            if (parse_hex(s, out, 16) == 16)
                return 0;
        }
    }
    if (len == 16) {
        memcpy(out, s, 16);
        return 0;
    }
    return -1;
}

static int parse_mac(const char *s, uint8_t mac[6])
{
    int n = 0;
    if (!s) return -1;
    if (!strcmp(s, "bcast") || !strcmp(s, "broadcast")) {
        memset(mac, 0xff, 6);
        return 0;
    }
    while (*s && n < 6) {
        int hi, lo;
        if (*s == ':' || *s == '-' || *s == '.') { s++; continue; }
        hi = hexval((unsigned char)s[0]);
        lo = hexval((unsigned char)s[1]);
        if (hi < 0 || lo < 0) return -1;
        mac[n++] = (uint8_t)((hi << 4) | lo);
        s += 2;
    }
    while (*s == ':' || *s == '-' || *s == '.') s++;
    return (*s == '\0' && n == 6) ? 0 : -1;
}

static void fmt_mac(char out[18], const uint8_t mac[6])
{
    snprintf(out, 18, "%02x:%02x:%02x:%02x:%02x:%02x",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

static void fill_random(uint8_t *p, int n)
{
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd >= 0) {
        int r = read(fd, p, n);
        close(fd);
        if (r == n)
            return;
    }
    srand((unsigned)time(NULL) ^ (unsigned)getpid());
    for (int i = 0; i < n; i++)
        p[i] = (uint8_t)(rand() & 0xff);
}

static uint64_t fnv64(const uint8_t *d, int len)
{
    uint64_t h = UINT64_C(0xcbf29ce484222325);
    int i;
    for (i = 0; i < len; i++) {
        h ^= d[i];
        h *= UINT64_C(0x100000001b3);
    }
    return h;
}

static void print_payload(FILE *f, const uint8_t *p, int len)
{
    int i;
    for (i = 0; i < len; i++)
        fprintf(f, "%02x", p[i]);
}

static void print_text(FILE *f, const uint8_t *p, int len)
{
    int i;
    for (i = 0; i < len; i++) {
        unsigned char c = p[i];
        fputc((c >= 32 && c < 127) ? c : '.', f);
    }
}

/* ===================== ESP-NOW body parse/build ===================== */
static int parse_espnow_body(const uint8_t *body, int blen,
                             int *version, uint8_t *payload, int cap,
                             int *plen, int *nelem)
{
    int off, out = 0, ver = 0, els = 0;

    if (blen < 8)
        return -1;
    if (body[0] != ESP_NOW_CATEGORY ||
        memcmp(body + 1, ESP_NOW_OUI, 3) != 0)
        return -1;
    off = 8;
    while (off + 7 <= blen) {
        int elen, vb, v, chunk;
        if (body[off] != 0xdd)
            return -2;
        elen = body[off + 1];
        if (elen < 5 || off + 2 + elen > blen)
            return -2;
        if (memcmp(body + off + 2, ESP_NOW_OUI, 3) != 0 ||
            body[off + 5] != ESP_NOW_TYPE)
            return -2;
        vb = body[off + 6];
        v = vb & 0x0f;
        if (v != ESP_V1 && v != ESP_V2)
            return -2;
        if (ver == 0)
            ver = v;
        else if (ver != v)
            return -2;
        chunk = elen - 5;
        if (out + chunk > cap)
            return -2;
        memcpy(payload + out, body + off + 7, chunk);
        out += chunk;
        els++;
        off += 2 + elen;
        if (!(vb & 0x10))
            break;
    }
    if (els == 0)
        return -2;
    *version = ver;
    *plen = out;
    if (nelem)
        *nelem = els;
    return 0;
}

static int build_espnow_body(const uint8_t payload[], int plen, int version,
                             const uint8_t rand4[4],
                             uint8_t *body, int cap, int *bodylen)
{
    int off = 0, pos = 0, els = 0;

    if (cap < 12)
        return -1;
    body[off++] = ESP_NOW_CATEGORY;
    body[off++] = 0x18;
    body[off++] = 0xfe;
    body[off++] = 0x34;
    memcpy(body + off, rand4, 4);
    off += 4;

    if (version == ESP_V1) {
        int chunk = plen;
        if (chunk > 250)
            return -1;
        if (off + 7 + chunk > cap)
            return -1;
        body[off++] = 0xdd;
        body[off++] = (uint8_t)(5 + chunk);
        body[off++] = 0x18;
        body[off++] = 0xfe;
        body[off++] = 0x34;
        body[off++] = ESP_NOW_TYPE;
        body[off++] = 0x01;
        memcpy(body + off, payload, chunk);
        off += chunk;
        *bodylen = off;
        return 0;
    }

    if (version != ESP_V2)
        return -1;
    do {
        int chunk = plen - pos;
        int more;
        uint8_t vb;
        if (chunk > 250)
            chunk = 250;
        more = (pos + chunk) < plen;
        vb = (uint8_t)(more ? 0x12 : 0x02);
        if (off + 7 + chunk > cap)
            return -1;
        body[off++] = 0xdd;
        body[off++] = (uint8_t)(5 + chunk);
        body[off++] = 0x18;
        body[off++] = 0xfe;
        body[off++] = 0x34;
        body[off++] = ESP_NOW_TYPE;
        body[off++] = vb;
        if (chunk > 0)
            memcpy(body + off, payload + pos, chunk);
        off += chunk;
        pos += chunk;
        els++;
    } while (pos < plen);
    *bodylen = off;
    return els > 0 ? 0 : -1;
}

/* Build CCMP nonce: 00 || SA || PN5..PN0 */
static void ccmp_nonce(const uint8_t sa[6], uint64_t pn, uint8_t nonce[13])
{
    nonce[0] = 0x00;
    memcpy(nonce + 1, sa, 6);
    nonce[7] = (uint8_t)((pn >> 40) & 0xff);
    nonce[8] = (uint8_t)((pn >> 32) & 0xff);
    nonce[9] = (uint8_t)((pn >> 24) & 0xff);
    nonce[10] = (uint8_t)((pn >> 16) & 0xff);
    nonce[11] = (uint8_t)((pn >> 8) & 0xff);
    nonce[12] = (uint8_t)(pn & 0xff);
}

/* AAD for protected action d0/e0: 80 40 || DA || SA || BSSID || 00 00 */
static void ccmp_aad(const uint8_t da[6], const uint8_t sa[6],
                     const uint8_t bssid[6], uint8_t aad[22])
{
    aad[0] = 0x80;
    aad[1] = 0x40;
    memcpy(aad + 2, da, 6);
    memcpy(aad + 8, sa, 6);
    memcpy(aad + 14, bssid, 6);
    aad[20] = 0x00;
    aad[21] = 0x00;
}

static uint64_t ccmp_pn_from_header(const uint8_t *ccmp)
{
    return (uint64_t)ccmp[0] | ((uint64_t)ccmp[1] << 8) |
           ((uint64_t)ccmp[4] << 16) | ((uint64_t)ccmp[5] << 24) |
           ((uint64_t)ccmp[6] << 32) | ((uint64_t)ccmp[7] << 40);
}

static void ccmp_header_from_pn(uint64_t pn, uint8_t ccmp[8])
{
    ccmp[0] = (uint8_t)(pn & 0xff);
    ccmp[1] = (uint8_t)((pn >> 8) & 0xff);
    ccmp[2] = 0x00;
    ccmp[3] = 0xe0;
    ccmp[4] = (uint8_t)((pn >> 16) & 0xff);
    ccmp[5] = (uint8_t)((pn >> 24) & 0xff);
    ccmp[6] = (uint8_t)((pn >> 32) & 0xff);
    ccmp[7] = (uint8_t)((pn >> 40) & 0xff);
}

/* ===================== netlink helpers ===================== */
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

static void add_attr(struct nlmsg *m, int type, const void *data, int dlen)
{
    struct nlattr *a = (struct nlattr *)(m->buf + m->len);
    a->nla_type = type;
    a->nla_len = NLA_HDRLEN + dlen;
    memcpy((char *)a + NLA_HDRLEN, data, dlen);
    m->len += NLA_ALIGN(NLA_HDRLEN + dlen);
    ((struct nlmsghdr *)m->buf)->nlmsg_len = m->len;
}

static void add_u16(struct nlmsg *m, int type, uint16_t v)
{
    add_attr(m, type, &v, 2);
}

static void add_u32(struct nlmsg *m, int type, uint32_t v)
{
    add_attr(m, type, &v, 4);
}

static void add_u64(struct nlmsg *m, int type, uint64_t v)
{
    add_attr(m, type, &v, 8);
}

static void add_str(struct nlmsg *m, int type, const char *s)
{
    add_attr(m, type, s, (int)strlen(s) + 1);
}

static int resolve_family(int fd)
{
    struct nlmsg m;
    char rb[MAX_NL];
    int rl, seq = 1;
    struct nlmsghdr *nh;
    const char *name = "nl80211";

    nl_init(&m, GENL_ID_CTRL, NLM_F_REQUEST, seq);
    genl_init(&m, CTRL_CMD_GETFAMILY);
    add_str(&m, CTRL_ATTR_FAMILY_NAME, name);
    if (send(fd, m.buf, m.len, 0) < 0)
        return -1;
    for (;;) {
        rl = recv(fd, rb, sizeof(rb), 0);
        if (rl < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        for (nh = (struct nlmsghdr *)rb; NLMSG_OK(nh, rl);
             nh = NLMSG_NEXT(nh, rl)) {
            struct genlmsghdr *gh;
            struct nlattr *na;
            int alen, off;
            if (nh->nlmsg_type == NLMSG_ERROR)
                return -1;
            if (nh->nlmsg_seq != (uint32_t)seq)
                continue;
            gh = (struct genlmsghdr *)NLMSG_DATA(nh);
            alen = nh->nlmsg_len - NLMSG_HDRLEN - GENL_HDRLEN;
            off = GENL_HDRLEN;
            while (alen >= (int)NLA_HDRLEN) {
                na = (struct nlattr *)((char *)gh + off);
                if (na->nla_len < NLA_HDRLEN || na->nla_len > alen)
                    break;
                if (na->nla_type == CTRL_ATTR_FAMILY_ID)
                    return *(uint16_t *)NLA_DATA(na);
                alen -= NLA_ALIGN(na->nla_len);
                off += NLA_ALIGN(na->nla_len);
            }
        }
    }
}

static int send_ack(int fd, struct nlmsg *m, int seq)
{
    char rb[MAX_NL];
    int rl;
    struct nlmsghdr *nh;

    if (send(fd, m->buf, m->len, 0) < 0)
        return -errno;
    for (;;) {
        rl = recv(fd, rb, sizeof(rb), 0);
        if (rl < 0) {
            if (errno == EINTR) continue;
            return -errno;
        }
        for (nh = (struct nlmsghdr *)rb; NLMSG_OK(nh, rl);
             nh = NLMSG_NEXT(nh, rl)) {
            if (nh->nlmsg_type == NLMSG_ERROR &&
                nh->nlmsg_seq == (uint32_t)seq) {
                struct nlmsgerr *e = (struct nlmsgerr *)NLMSG_DATA(nh);
                return e->error;
            }
        }
    }
}

static uint64_t get_wdev(int fd, int fam, int ifindex)
{
    struct nlmsg m;
    char rb[MAX_NL];
    int rl, seq = 7;
    struct nlmsghdr *nh;

    nl_init(&m, fam, NLM_F_REQUEST, seq);
    genl_init(&m, NL80211_CMD_GET_INTERFACE);
    add_u32(&m, NL80211_ATTR_IFINDEX, (uint32_t)ifindex);
    if (send(fd, m.buf, m.len, 0) < 0)
        return 0;
    for (;;) {
        rl = recv(fd, rb, sizeof(rb), 0);
        if (rl < 0) {
            if (errno == EINTR) continue;
            return 0;
        }
        for (nh = (struct nlmsghdr *)rb; NLMSG_OK(nh, rl);
             nh = NLMSG_NEXT(nh, rl)) {
            struct genlmsghdr *gh;
            struct nlattr *na;
            int alen, off;
            if (nh->nlmsg_type == NLMSG_ERROR)
                return 0;
            if (nh->nlmsg_seq != (uint32_t)seq)
                continue;
            gh = (struct genlmsghdr *)NLMSG_DATA(nh);
            alen = nh->nlmsg_len - NLMSG_HDRLEN - GENL_HDRLEN;
            off = GENL_HDRLEN;
            while (alen >= (int)NLA_HDRLEN) {
                na = (struct nlattr *)((char *)gh + off);
                if (na->nla_len < NLA_HDRLEN || na->nla_len > alen)
                    break;
                if (na->nla_type == NL80211_ATTR_WDEV &&
                    na->nla_len >= NLA_HDRLEN + 8)
                    return *(uint64_t *)NLA_DATA(na);
                alen -= NLA_ALIGN(na->nla_len);
                off += NLA_ALIGN(na->nla_len);
            }
        }
    }
}

static int register_frame(int fd, int fam, uint64_t wdev, uint16_t frame_type)
{
    struct nlmsg m;
    int seq = 11;

    nl_init(&m, fam, NLM_F_REQUEST | NLM_F_ACK, seq);
    genl_init(&m, NL80211_CMD_REGISTER_FRAME);
    add_u64(&m, NL80211_ATTR_WDEV, wdev);
    add_u16(&m, NL80211_ATTR_FRAME_TYPE, frame_type);
    /* zero-length match: receive all d0/e0, including protected frames */
    add_attr(&m, NL80211_ATTR_FRAME_MATCH, "", 0);
    return send_ack(fd, &m, seq);
}

static int nl_send_mgmt(int fd, int fam, int ifindex, const uint8_t *frame,
                        int flen, unsigned int freq)
{
    struct nlmsg m;
    int seq = 3, rc;

    nl_init(&m, fam, NLM_F_REQUEST | NLM_F_ACK, seq);
    genl_init(&m, NL80211_CMD_FRAME);
    add_u32(&m, NL80211_ATTR_IFINDEX, (uint32_t)ifindex);
    add_attr(&m, NL80211_ATTR_FRAME, frame, flen);
    add_u32(&m, NL80211_ATTR_WIPHY_FREQ, (uint32_t)freq);
    rc = send_ack(fd, &m, seq);
    return rc;
}

static int parse_attrs(struct nlattr *start, int len, struct nlattr **tb, int max)
{
    struct nlattr *na = start;
    int rem = len, i;
    for (i = 0; i < max; i++)
        tb[i] = NULL;
    while (rem >= (int)NLA_HDRLEN) {
        if (na->nla_len < NLA_HDRLEN || na->nla_len > rem)
            break;
        if ((na->nla_type & NLA_TYPE_MASK) < max)
            tb[na->nla_type & NLA_TYPE_MASK] = na;
        rem -= NLA_ALIGN(na->nla_len);
        na = (struct nlattr *)((char *)na + NLA_ALIGN(na->nla_len));
    }
    return 0;
}

/* ===================== peer/key table & anti-replay ===================== */
struct peer {
    uint8_t mac[6];
    uint8_t lmk[16];
    int has_key;
    int pn_init;
    uint64_t highest_pn;
    uint64_t window;
    uint64_t rx_ok, rx_replay, rx_mic, rx_bad;
};

static struct peer peers[MAX_PEERS];
static int npeers;
static uint8_t g_pmk[16];
static int g_has_pmk;
static uint8_t g_default_lmk[16];
static int g_has_default_lmk;

static struct peer *find_peer(const uint8_t mac[6])
{
    int i;
    for (i = 0; i < npeers; i++)
        if (memcmp(peers[i].mac, mac, 6) == 0)
            return &peers[i];
    return NULL;
}

static struct peer *add_peer(const uint8_t mac[6], const uint8_t lmk[16])
{
    struct peer *p = find_peer(mac);
    if (p) {
        memcpy(p->lmk, lmk, 16);
        p->has_key = 1;
        return p;
    }
    if (npeers >= MAX_PEERS)
        return NULL;
    p = &peers[npeers++];
    memset(p, 0, sizeof(*p));
    memcpy(p->mac, mac, 6);
    memcpy(p->lmk, lmk, 16);
    p->has_key = 1;
    return p;
}

/* returns 0 if PN is acceptable (and records it), -1 if replay/too old */
static int replay_check(struct peer *p, uint64_t pn)
{
    if (pn == 0)
        return -1;
    if (!p->pn_init) {
        p->pn_init = 1;
        p->highest_pn = pn;
        p->window = 1;
        return 0;
    }
    if (pn > p->highest_pn) {
        uint64_t diff = pn - p->highest_pn;
        if (diff >= PN_WINDOW)
            p->window = 1;
        else
            p->window = (p->window << diff) | 1;
        p->highest_pn = pn;
        return 0;
    }
    {
        uint64_t diff = p->highest_pn - pn;
        if (diff >= PN_WINDOW)
            return -1;
        if (p->window & (UINT64_C(1) << diff))
            return -1;
        p->window |= (UINT64_C(1) << diff);
        return 0;
    }
}

/* ===================== selftest ===================== */
static int selftest(void)
{
    static const uint8_t PMK[16] = {'p','m','k','1','2','3','4','5','6','7','8','9','0','1','2','3'};
    static const uint8_t LMK[16] = {'l','m','k','1','2','3','4','5','6','7','8','9','0','1','2','3'};
    static const uint8_t SA[6] = {0x00,0x0a,0xf5,0x90,0x53,0x43};
    static const uint8_t DA[6] = {0xb4,0x3a,0x45,0x50,0x60,0x18};
    static const uint8_t BSSID[6] = {0xff,0xff,0xff,0xff,0xff,0xff};
    uint8_t key[16], nonce[13], aad[22], body[1024], ct[1024], pt[1024], tag[8];
    uint8_t payload[260], outpayload[260];
    int bodylen, plen, ver, nelem, i;
    uint64_t h;
    int fail = 0;
    struct peer rp = {0};

    derive_key(PMK, LMK, key);
    {
        static const uint8_t exp[16] = {
            0x75,0x08,0x81,0x95,0x62,0xd0,0xf6,0xfd,
            0x9a,0x19,0x14,0x86,0x31,0xbf,0x4a,0xb0
        };
        if (memcmp(key, exp, 16) != 0) {
            printf("SELFTEST AES key FAIL\n");
            fail++;
        } else {
            printf("SELFTEST AES key ok\n");
        }
    }

    /* v1: SELFTEST, fixed random dword a1b2c3d4, PN=1 */
    {
        static const uint8_t rand4[4] = {0xa1,0xb2,0xc3,0xd4};
        static const uint8_t text[8] = {'S','E','L','F','T','E','S','T'};
        ccmp_nonce(SA, 1, nonce);
        ccmp_aad(DA, SA, BSSID, aad);
        build_espnow_body(text, 8, ESP_V1, rand4, body, sizeof(body), &bodylen);
        ccm_encrypt(key, nonce, aad, 22, body, bodylen, ct, tag);
        memcpy(ct + bodylen, tag, 8);
        h = fnv64(ct, bodylen + 8);
        if (h != UINT64_C(0x3c6b2bfbd90e93ca)) {
            printf("SELFTEST CCM v1 FAIL fnv=%016llx\n", (unsigned long long)h);
            fail++;
        } else if (ccm_decrypt(key, nonce, aad, 22, ct, bodylen,
                               ct + bodylen, pt) != 0 ||
                   memcmp(pt, body, bodylen) != 0) {
            printf("SELFTEST CCM v1 decrypt FAIL\n");
            fail++;
        } else {
            ct[bodylen] ^= 1;
            if (ccm_decrypt(key, nonce, aad, 22, ct, bodylen,
                            ct + bodylen, pt) == 0) {
                printf("SELFTEST CCM v1 tamper FAIL\n");
                fail++;
            } else {
                printf("SELFTEST CCM v1 ok\n");
            }
        }
    }

    /* v2: 260 bytes pattern, fixed random dword 5a5a5a5a, PN=7 */
    {
        static const uint8_t rand4[4] = {0x5a,0x5a,0x5a,0x5a};
        for (i = 0; i < 260; i++)
            payload[i] = (uint8_t)((i * 7 + 3) & 0xff);
        ccmp_nonce(SA, 7, nonce);
        ccmp_aad(DA, SA, BSSID, aad);
        if (build_espnow_body(payload, 260, ESP_V2, rand4, body,
                              sizeof(body), &bodylen) != 0) {
            printf("SELFTEST v2 build FAIL\n");
            fail++;
        } else {
            ccm_encrypt(key, nonce, aad, 22, body, bodylen, ct, tag);
            memcpy(ct + bodylen, tag, 8);
            h = fnv64(ct, bodylen + 8);
            if (h != UINT64_C(0x789c7dcb6e908bb2)) {
                printf("SELFTEST CCM v2 FAIL fnv=%016llx\n",
                       (unsigned long long)h);
                fail++;
            } else if (ccm_decrypt(key, nonce, aad, 22, ct, bodylen,
                                   ct + bodylen, pt) != 0 ||
                       parse_espnow_body(pt, bodylen, &ver, outpayload,
                                         sizeof(outpayload), &plen,
                                         &nelem) != 0 ||
                       ver != ESP_V2 || plen != 260 || nelem != 2 ||
                       memcmp(outpayload, payload, 260) != 0) {
                printf("SELFTEST v2 parse FAIL ver=%d plen=%d nelem=%d\n",
                       ver, plen, nelem);
                fail++;
            } else {
                printf("SELFTEST CCM v2 ok (nelem=%d)\n", nelem);
            }
        }
    }

    /* anti-replay window */
    {
        int ok = 1;
        ok &= (replay_check(&rp, 1) == 0);
        ok &= (replay_check(&rp, 1) == -1);  /* exact replay */
        ok &= (replay_check(&rp, 3) == 0);
        ok &= (replay_check(&rp, 2) == 0);   /* out of order within window */
        ok &= (replay_check(&rp, 2) == -1);  /* duplicate */
        ok &= (replay_check(&rp, 100) == 0); /* jump */
        ok &= (replay_check(&rp, 36) == -1); /* 64 behind: too old */
        ok &= (replay_check(&rp, 37) == 0);  /* 63 behind: inside window */
        ok &= (replay_check(&rp, 37) == -1); /* duplicate */
        ok &= (replay_check(&rp, 0) == -1);  /* PN 0 invalid */
        if (!ok) {
            printf("SELFTEST replay FAIL\n");
            fail++;
        } else {
            printf("SELFTEST replay ok\n");
        }
    }

    if (fail == 0) {
        printf("SELFTEST PASS\n");
        return 0;
    }
    printf("SELFTEST FAIL count=%d\n", fail);
    return 1;
}

/* ===================== RX ===================== */
struct iface_entry {
    char name[IFNAMSIZ];
    int ifindex;
    uint64_t wdev;
};

static volatile sig_atomic_t g_stop;
static int g_verbose;
static int g_replay_off;
static const char *g_prog = "espnow_sec";

static void on_signal(int sig)
{
    (void)sig;
    g_stop = 1;
}

static const char *iface_for_wdev(struct iface_entry *ifs, int nifs, uint64_t wdev)
{
    int i;
    for (i = 0; i < nifs; i++)
        if (ifs[i].wdev == wdev)
            return ifs[i].name;
    return "?";
}

static int add_iface(struct iface_entry *ifs, int nifs, const char *name)
{
    int idx, i;
    for (i = 0; i < nifs; i++)
        if (strcmp(ifs[i].name, name) == 0)
            return nifs;
    if (nifs >= MAX_IFACES)
        return nifs;
    idx = if_nametoindex(name);
    if (!idx)
        return nifs;
    strncpy(ifs[nifs].name, name, IFNAMSIZ - 1);
    ifs[nifs].ifindex = idx;
    ifs[nifs].wdev = 0;
    return nifs + 1;
}

static int rx_process_frame(int fam, struct nlmsghdr *nh, struct iface_entry *ifs,
                            int nifs, int *rx_ok, int *rx_drop, int *rx_plain,
                            int *rx_ignored)
{
    struct genlmsghdr *gh;
    struct nlattr *tb[NL80211_ATTR_MAX + 1];
    int alen, flen;
    const uint8_t *frame;
    uint64_t wdev = 0;
    uint32_t freq = 0;
    int32_t rssi = 0;
    const char *ifname;
    char smac[18], dmac[18], bmac[18];

    if (nh->nlmsg_type != (uint32_t)fam)
        return 0;
    gh = (struct genlmsghdr *)NLMSG_DATA(nh);
    if (gh->cmd != NL80211_CMD_FRAME &&
        gh->cmd != NL80211_CMD_UNEXPECTED_FRAME)
        return 0;
    alen = nh->nlmsg_len - NLMSG_HDRLEN - GENL_HDRLEN;
    parse_attrs((struct nlattr *)((char *)gh + GENL_HDRLEN), alen, tb,
                NL80211_ATTR_MAX + 1);
    if (!tb[NL80211_ATTR_FRAME])
        return 0;
    frame = (const uint8_t *)NLA_DATA(tb[NL80211_ATTR_FRAME]);
    flen = tb[NL80211_ATTR_FRAME]->nla_len - NLA_HDRLEN;
    if (tb[NL80211_ATTR_WDEV] &&
        tb[NL80211_ATTR_WDEV]->nla_len >= NLA_HDRLEN + 8)
        wdev = *(uint64_t *)NLA_DATA(tb[NL80211_ATTR_WDEV]);
    if (tb[NL80211_ATTR_WIPHY_FREQ] &&
        tb[NL80211_ATTR_WIPHY_FREQ]->nla_len >= NLA_HDRLEN + 4)
        freq = *(uint32_t *)NLA_DATA(tb[NL80211_ATTR_WIPHY_FREQ]);
    if (tb[NL80211_ATTR_RX_SIGNAL_DBM] &&
        tb[NL80211_ATTR_RX_SIGNAL_DBM]->nla_len >= NLA_HDRLEN + 4)
        rssi = *(int32_t *)NLA_DATA(tb[NL80211_ATTR_RX_SIGNAL_DBM]);
    ifname = iface_for_wdev(ifs, nifs, wdev);

    if (flen < 24 + 8 + 8) {
        (*rx_ignored)++;
        return 0;
    }
    {
        const uint8_t *da = frame + 4;
        const uint8_t *sa = frame + 10;
        const uint8_t *bssid = frame + 16;
        int protected_frame = (frame[1] & 0x40) != 0;
        const uint8_t *body = frame + 24;
        int blen = flen - 24;
        uint8_t plain[MAX_FRAME];
        int plen = 0, ver = 0, nelem = 0;
        const uint8_t *dec_body = body;
        int dec_len = blen;
        uint64_t pn = 0;

        fmt_mac(smac, sa);
        fmt_mac(dmac, da);
        fmt_mac(bmac, bssid);

        if (protected_frame) {
            struct peer *p;
            uint8_t key[16], nonce[13], aad[22], tag[8];
            int ctlen;
            const uint8_t *ccmp = body;
            const uint8_t *ct;
            const uint8_t *mic;

            if (!g_has_pmk) {
                fprintf(stderr, "espnow_sec: no PMK configured\n");
                return -1;
            }
            if (blen < 8 + 8) {
                (*rx_drop)++;
                printf("RX_DROP iface=%s src=%s dst=%s reason=short\n",
                       ifname, smac, dmac);
                fflush(stdout);
                return 0;
            }
            pn = ccmp_pn_from_header(ccmp);
            p = find_peer(sa);
            if (!p && g_has_default_lmk)
                p = add_peer(sa, g_default_lmk);
            if (!p || !p->has_key) {
                (*rx_drop)++;
                printf("RX_DROP iface=%s src=%s dst=%s pn=%012llx reason=nokey\n",
                       ifname, smac, dmac, (unsigned long long)pn);
                fflush(stdout);
                return 0;
            }
            ct = ccmp + 8;
            ctlen = blen - 8 - 8;
            mic = body + blen - 8;
            if (ctlen < 0 || ctlen > (int)sizeof(plain) - 16) {
                (*rx_drop)++;
                printf("RX_DROP iface=%s src=%s dst=%s pn=%012llx reason=len\n",
                       ifname, smac, dmac, (unsigned long long)pn);
                fflush(stdout);
                return 0;
            }
            derive_key(g_pmk, p->lmk, key);
            ccmp_nonce(sa, pn, nonce);
            ccmp_aad(da, sa, bssid, aad);
            memcpy(tag, mic, 8);
            if (ccm_decrypt(key, nonce, aad, 22, ct, ctlen, tag, plain) != 0) {
                p->rx_mic++;
                (*rx_drop)++;
                printf("RX_DROP iface=%s src=%s dst=%s pn=%012llx reason=mic\n",
                       ifname, smac, dmac, (unsigned long long)pn);
                fflush(stdout);
                return 0;
            }
            if (!g_replay_off && replay_check(p, pn) != 0) {
                p->rx_replay++;
                (*rx_drop)++;
                printf("RX_DROP iface=%s src=%s dst=%s pn=%012llx reason=replay\n",
                       ifname, smac, dmac, (unsigned long long)pn);
                fflush(stdout);
                return 0;
            }
            dec_body = plain;
            dec_len = ctlen;
            if (parse_espnow_body(dec_body, dec_len, &ver, plain + MAX_FRAME / 2,
                                  MAX_PAYLOAD, &plen, &nelem) != 0) {
                p->rx_bad++;
                (*rx_drop)++;
                printf("RX_DROP iface=%s src=%s dst=%s pn=%012llx reason=badbody\n",
                       ifname, smac, dmac, (unsigned long long)pn);
                fflush(stdout);
                return 0;
            }
            p->rx_ok++;
            (*rx_ok)++;
            printf("RX_OK iface=%s src=%s dst=%s bssid=%s freq=%u rssi=%d crypt=1 pn=%012llx ver=%d elems=%d len=%d text=",
                   ifname, smac, dmac, bmac, freq, rssi, (unsigned long long)pn,
                   ver, nelem, plen);
            print_text(stdout, plain + MAX_FRAME / 2, plen);
            printf(" hex=");
            print_payload(stdout, plain + MAX_FRAME / 2, plen);
            printf("\n");
            fflush(stdout);
            return 1;
        } else {
            /* plaintext: only handle ESP-NOW vendor action bodies */
            if (blen < 8 || body[0] != ESP_NOW_CATEGORY ||
                memcmp(body + 1, ESP_NOW_OUI, 3) != 0) {
                (*rx_ignored)++;
                return 0;
            }
            if (parse_espnow_body(body, blen, &ver, plain, MAX_PAYLOAD,
                                  &plen, &nelem) != 0) {
                (*rx_ignored)++;
                return 0;
            }
            (*rx_plain)++;
            printf("RX_OK iface=%s src=%s dst=%s bssid=%s freq=%u rssi=%d crypt=0 pn=000000000000 ver=%d elems=%d len=%d text=",
                   ifname, smac, dmac, bmac, freq, rssi, ver, nelem, plen);
            print_text(stdout, plain, plen);
            printf(" hex=");
            print_payload(stdout, plain, plen);
            printf("\n");
            fflush(stdout);
            return 0;
        }
    }
}

static int cmd_rx(int argc, char **argv)
{
    int fd, fam, i, nifs = 0;
    struct iface_entry ifs[MAX_IFACES];
    const char *explicit_ifaces[MAX_IFACES];
    int nexplicit = 0;
    int seconds = 0, max_ok = 0, count_ok = 0;
    int rx_ok = 0, rx_drop = 0, rx_plain = 0, rx_ignored = 0;
    struct sockaddr_nl addr;
    struct timeval tv;
    time_t deadline = 0;
    int opt;

    optind = 1;
    opterr = 0;
    while ((opt = getopt(argc, argv, "i:t:c:p:k:L:r:v")) != -1) {
        switch (opt) {
        case 'i':
            if (nexplicit < MAX_IFACES)
                explicit_ifaces[nexplicit++] = optarg;
            break;
        case 'r':
            if (!strcmp(optarg, "off") || !strcmp(optarg, "0")) {
                g_replay_off = 1;
            } else if (!strcmp(optarg, "strict") || !strcmp(optarg, "1")) {
                g_replay_off = 0;
            } else {
                fprintf(stderr, "espnow_sec: -r expects strict|off\n");
                return 1;
            }
            break;
        case 't':
            seconds = atoi(optarg);
            break;
        case 'c':
            max_ok = atoi(optarg);
            break;
        case 'p':
            if (parse_key(optarg, g_pmk) != 0) {
                fprintf(stderr, "espnow_sec: bad PMK (need 32 hex or 16 ascii)\n");
                return 1;
            }
            g_has_pmk = 1;
            break;
        case 'k': {
            char tmp[128];
            char *eq;
            uint8_t mac[6], lmk[16];
            strncpy(tmp, optarg, sizeof(tmp) - 1);
            tmp[sizeof(tmp) - 1] = '\0';
            eq = strchr(tmp, '=');
            if (!eq) {
                fprintf(stderr, "espnow_sec: -k expects MAC=LMK\n");
                return 1;
            }
            *eq++ = '\0';
            if (parse_mac(tmp, mac) != 0 || parse_key(eq, lmk) != 0) {
                fprintf(stderr, "espnow_sec: bad -k %s\n", optarg);
                return 1;
            }
            if (!add_peer(mac, lmk)) {
                fprintf(stderr, "espnow_sec: peer table full\n");
                return 1;
            }
            break;
        }
        case 'L':
            if (parse_key(optarg, g_default_lmk) != 0) {
                fprintf(stderr, "espnow_sec: bad default LMK\n");
                return 1;
            }
            g_has_default_lmk = 1;
            break;
        case 'v':
            g_verbose = 1;
            break;
        default:
            fprintf(stderr, "usage: %s rx [-i IFACE]... [-t SEC] [-c COUNT] -p PMK [-k MAC=LMK]... [-L LMK] [-r strict|off] [-v]\n", g_prog);
            return 1;
        }
    }
    if (!g_has_pmk) {
        fprintf(stderr, "espnow_sec: rx requires -p PMK\n");
        return 1;
    }

    if (nexplicit == 0) {
        nifs = add_iface(ifs, nifs, "wlan0");
        nifs = add_iface(ifs, nifs, "ap0");
        nifs = add_iface(ifs, nifs, "p2p0");
    } else {
        for (i = 0; i < nexplicit; i++)
            nifs = add_iface(ifs, nifs, explicit_ifaces[i]);
    }
    if (nifs == 0) {
        fprintf(stderr, "espnow_sec: no wireless interface found\n");
        return 1;
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    fd = socket(AF_NETLINK, SOCK_RAW, NETLINK_GENERIC);
    if (fd < 0) {
        perror("socket");
        return 1;
    }
    memset(&addr, 0, sizeof(addr));
    addr.nl_family = AF_NETLINK;
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind");
        close(fd);
        return 1;
    }
    tv.tv_sec = 1;
    tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    fam = resolve_family(fd);
    if (fam < 0) {
        fprintf(stderr, "espnow_sec: failed to resolve nl80211\n");
        close(fd);
        return 1;
    }

    for (i = 0; i < nifs; i++) {
        int rc;
        ifs[i].wdev = get_wdev(fd, fam, ifs[i].ifindex);
        if (!ifs[i].wdev) {
            fprintf(stderr, "espnow_sec: cannot get wdev for %s\n", ifs[i].name);
            continue;
        }
        rc = register_frame(fd, fam, ifs[i].wdev, 0x00d0);
        if (rc && rc != -EALREADY)
            fprintf(stderr, "espnow_sec: register d0 on %s: %d (%s)\n",
                    ifs[i].name, rc, strerror(-rc));
        rc = register_frame(fd, fam, ifs[i].wdev, 0x00e0);
        if (rc && rc != -EALREADY && rc != -EINVAL)
            fprintf(stderr, "espnow_sec: register e0 on %s: %d (%s)\n",
                    ifs[i].name, rc, strerror(-rc));
        fprintf(stderr, "RX_READY iface=%s wdev=0x%llx\n", ifs[i].name,
                (unsigned long long)ifs[i].wdev);
    }
    fflush(stderr);

    if (seconds > 0)
        deadline = time(NULL) + seconds;
    while (!g_stop) {
        char rb[MAX_NL];
        int rl;
        struct nlmsghdr *nh;

        if (deadline && time(NULL) >= deadline)
            break;
        if (max_ok && count_ok >= max_ok)
            break;
        rl = recv(fd, rb, sizeof(rb), 0);
        if (rl < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
                continue;
            perror("recv");
            break;
        }
        for (nh = (struct nlmsghdr *)rb; NLMSG_OK(nh, rl);
             nh = NLMSG_NEXT(nh, rl)) {
            int r = rx_process_frame(fam, nh, ifs, nifs, &rx_ok, &rx_drop,
                                     &rx_plain, &rx_ignored);
            if (r > 0)
                count_ok++;
        }
    }
    close(fd);
    printf("RX_STATS ok=%d drop=%d plain=%d ignored=%d\n",
           rx_ok, rx_drop, rx_plain, rx_ignored);
    fflush(stdout);
    return 0;
}

/* ===================== TX ===================== */
static int state_load_pn(const char *path, const uint8_t da[6], uint64_t *pn,
                         int *found)
{
    FILE *f;
    char line[256], macstr[64];
    unsigned long long v;

    *found = 0;
    if (!path) return 0;
    f = fopen(path, "r");
    if (!f) return 0;
    while (fgets(line, sizeof(line), f)) {
        if (sscanf(line, "%63s %llx", macstr, &v) == 2) {
            uint8_t m[6];
            if (parse_mac(macstr, m) == 0 && memcmp(m, da, 6) == 0) {
                *pn = (uint64_t)v;
                *found = 1;
            }
        }
    }
    fclose(f);
    return 0;
}

static int state_store_pn(const char *path, const uint8_t da[6], uint64_t pn)
{
    FILE *f, *out;
    char line[256], macstr[64], da_str[18], tmp[512];
    unsigned long long v;

    if (!path) return 0;
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    fmt_mac(da_str, da);
    out = fopen(tmp, "w");
    if (!out) return -1;
    f = fopen(path, "r");
    if (f) {
        while (fgets(line, sizeof(line), f)) {
            if (sscanf(line, "%63s %llx", macstr, &v) == 2) {
                uint8_t m[6];
                if (parse_mac(macstr, m) == 0 && memcmp(m, da, 6) == 0)
                    continue;
                fprintf(out, "%s %012llx\n", macstr, v);
            }
        }
        fclose(f);
    }
    fprintf(out, "%s %012llx\n", da_str, (unsigned long long)pn);
    fclose(out);
    rename(tmp, path);
    return 0;
}

static int cmd_tx(int argc, char **argv)
{
    int opt, ifindex, fd, fam, rc;
    const char *statefile = NULL;
    int explicit_pn = 0, no_crypto = 0, hex_payload = 0, version = 0;
    uint64_t pn = 0;
    uint8_t pmk[16], lmk[16], key[16];
    int has_pmk = 0, has_lmk = 0;
    uint8_t da[6];
    uint8_t sa[6], bssid[6];
    uint8_t payload[MAX_PAYLOAD];
    int plen = 0;
    uint8_t body[MAX_FRAME], frame[MAX_FRAME];
    int bodylen = 0, hdrlen = 24, framelen = 0;
    uint8_t rand4[4] = {0,0,0,0};
    unsigned int freq;
    const char *ifname, *dastr;
    char da_str[18];
    struct ifreq ifr;

    optind = 1;
    opterr = 0;
    while ((opt = getopt(argc, argv, "p:k:L:P:S:V:xnhv")) != -1) {
        switch (opt) {
        case 'p':
            if (parse_key(optarg, pmk) != 0) {
                fprintf(stderr, "espnow_sec: bad PMK\n");
                return 1;
            }
            has_pmk = 1;
            break;
        case 'k': {
            char tmp[128], *eq;
            uint8_t m[6], k[16];
            strncpy(tmp, optarg, sizeof(tmp) - 1);
            tmp[sizeof(tmp) - 1] = '\0';
            eq = strchr(tmp, '=');
            if (!eq) { fprintf(stderr, "espnow_sec: -k expects MAC=LMK\n"); return 1; }
            *eq++ = '\0';
            if (parse_mac(tmp, m) != 0 || parse_key(eq, k) != 0) {
                fprintf(stderr, "espnow_sec: bad -k\n"); return 1;
            }
            add_peer(m, k);
            break;
        }
        case 'L':
            if (parse_key(optarg, lmk) != 0) {
                fprintf(stderr, "espnow_sec: bad LMK\n");
                return 1;
            }
            has_lmk = 1;
            break;
        case 'P':
            pn = strtoull(optarg, NULL, 0);
            explicit_pn = 1;
            break;
        case 'S':
            statefile = optarg;
            break;
        case 'V':
            version = atoi(optarg);
            if (version != 1 && version != 2) {
                fprintf(stderr, "espnow_sec: -V must be 1 or 2\n");
                return 1;
            }
            break;
        case 'x':
            hex_payload = 1;
            break;
        case 'n':
            no_crypto = 1;
            break;
        case 'v':
            g_verbose = 1;
            break;
        case 'h':
        default:
            fprintf(stderr, "usage: %s tx <ifname> <freq_mhz> <da-mac> <payload> [-p PMK] [-k DA=LMK|-L LMK] [-P PN] [-S statefile] [-V 1|2] [-x] [-n] [-v]\n", g_prog);
            return 1;
        }
    }
    if (argc - optind < 4) {
        fprintf(stderr, "espnow_sec: tx needs ifname freq da payload\n");
        return 1;
    }
    ifname = argv[optind];
    freq = (unsigned int)strtoul(argv[optind + 1], NULL, 0);
    dastr = argv[optind + 2];
    if (parse_mac(dastr, da) != 0) {
        fprintf(stderr, "espnow_sec: bad DA %s\n", dastr);
        return 1;
    }
    if (hex_payload) {
        int n = parse_hex(argv[optind + 3], payload, MAX_PAYLOAD);
        if (n < 0) {
            fprintf(stderr, "espnow_sec: bad hex payload\n");
            return 1;
        }
        plen = n;
    } else {
        plen = (int)strlen(argv[optind + 3]);
        if (plen > MAX_PAYLOAD) plen = MAX_PAYLOAD;
        memcpy(payload, argv[optind + 3], plen);
    }
    if (version == 0)
        version = plen <= 250 ? 1 : 2;
    if (version == 1 && plen > 250) {
        fprintf(stderr, "espnow_sec: v1 payload > 250 (use -V 2)\n");
        return 1;
    }
    if (!no_crypto) {
        struct peer *p = find_peer(da);
        if (!p) {
            if (has_lmk) {
                p = add_peer(da, lmk);
            } else {
                fprintf(stderr, "espnow_sec: no LMK for %s (use -k or -L)\n", dastr);
                return 1;
            }
        }
        if (!has_pmk) {
            fprintf(stderr, "espnow_sec: tx requires -p PMK\n");
            return 1;
        }
        derive_key(pmk, p->lmk, key);
    }

    ifindex = if_nametoindex(ifname);
    if (!ifindex) {
        fprintf(stderr, "espnow_sec: no iface %s\n", ifname);
        return 1;
    }
    memset(sa, 0, 6);
    fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd >= 0) {
        memset(&ifr, 0, sizeof(ifr));
        strncpy(ifr.ifr_name, ifname, IFNAMSIZ - 1);
        if (ioctl(fd, SIOCGIFHWADDR, &ifr) == 0)
            memcpy(sa, ifr.ifr_hwaddr.sa_data, 6);
        close(fd);
    }
    if (!strncmp(ifname, "ap", 2))
        memcpy(bssid, sa, 6);
    else
        memset(bssid, 0xff, 6);

    if (no_crypto) {
        pn = 0;
    } else if (explicit_pn) {
        if (pn == 0 || pn > UINT64_C(0xffffffffffff)) {
            fprintf(stderr, "espnow_sec: -P PN must be 1..0xffffffffffff\n");
            return 1;
        }
    } else if (statefile) {
        int found = 0;
        state_load_pn(statefile, da, &pn, &found);
        pn = found ? pn + 1 : 1;
        if (pn > UINT64_C(0xffffffffffff)) {
            fprintf(stderr, "espnow_sec: PN overflow\n");
            return 1;
        }
    } else {
        pn = 1;
    }

    fill_random(rand4, 4);
    if (build_espnow_body(payload, plen, version, rand4,
                          body, sizeof(body), &bodylen) != 0) {
        fprintf(stderr, "espnow_sec: build body failed\n");
        return 1;
    }

    frame[0] = 0xd0;
    frame[1] = no_crypto ? 0x00 : 0x40;
    frame[2] = 0x3a;
    frame[3] = 0x01;
    memcpy(frame + 4, da, 6);
    memcpy(frame + 10, sa, 6);
    memcpy(frame + 16, bssid, 6);
    frame[22] = 0x10;
    frame[23] = 0x00;
    if (no_crypto) {
        memcpy(frame + hdrlen, body, bodylen);
        framelen = hdrlen + bodylen;
    } else {
        uint8_t ccmp[8], nonce[13], aad[22], tag[8];
        ccmp_header_from_pn(pn, ccmp);
        ccmp_nonce(sa, pn, nonce);
        ccmp_aad(da, sa, bssid, aad);
        memcpy(frame + hdrlen, ccmp, 8);
        ccm_encrypt(key, nonce, aad, 22, body, bodylen,
                    frame + hdrlen + 8, tag);
        memcpy(frame + hdrlen + 8 + bodylen, tag, 8);
        framelen = hdrlen + 8 + bodylen + 8;
    }

    fd = socket(AF_NETLINK, SOCK_RAW, NETLINK_GENERIC);
    if (fd < 0) {
        perror("socket");
        return 1;
    }
    fam = resolve_family(fd);
    if (fam < 0) {
        fprintf(stderr, "espnow_sec: no nl80211\n");
        close(fd);
        return 1;
    }
    rc = nl_send_mgmt(fd, fam, ifindex, frame, framelen, freq);
    close(fd);
    if (rc != 0) {
        fprintf(stderr, "espnow_sec: mgmt_tx error: %d (%s)\n", rc,
                rc < 0 ? strerror(-rc) : "unknown");
        return 1;
    }
    if (!no_crypto && statefile)
        state_store_pn(statefile, da, pn);
    fmt_mac(da_str, da);
    printf("TX_OK iface=%s freq=%u da=%s pn=%012llx crypt=%d ver=%d payload_len=%d frame_len=%d\n",
           ifname, freq, da_str, (unsigned long long)pn, no_crypto ? 0 : 1,
           version, plen, framelen);
    if (g_verbose) {
        printf("TX_FRAME hex=");
        print_payload(stdout, frame, framelen);
        printf("\n");
    }
    fflush(stdout);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc > 0 && argv[0] && argv[0][0])
        g_prog = argv[0];
    if (argc < 2) {
        fprintf(stderr, "usage: %s selftest | rx ... | tx ...\n", g_prog);
        return 1;
    }
    if (!strcmp(argv[1], "selftest"))
        return selftest();
    if (!strcmp(argv[1], "rx")) {
        int rc = cmd_rx(argc - 1, argv + 1);
        return rc;
    }
    if (!strcmp(argv[1], "tx")) {
        int rc = cmd_tx(argc - 1, argv + 1);
        return rc;
    }
    fprintf(stderr, "espnow_sec: unknown command %s\n", argv[1]);
    return 1;
}
