// s4-regdom: the Wi-Fi regulatory domain, without iw/libnl (the S-4 has neither). Talks nl80211 over generic netlink.
//   s4-regdom get            print the current country ("00" = world rules: no 5 GHz on many channels)
//   s4-regdom reload         ask cfg80211 to load regulatory.db again (after the firmware path or file changed)
//   s4-regdom set CC         request country CC (two letters, e.g. US, DE)
//   s4-regdom band           print the bands the Wi-Fi chip may use: "any", "5" or "2.4"
//   s4-regdom band any|2.4   set them (until the next restart)
// The chip's firmware picks the access point itself, both when joining and when roaming later, without regard to
// wpa_supplicant's freq_list; only its own band setting holds. brcmfmac takes firmware commands through its nl80211
// vendor command (what the "wl" tool uses).
// The kernel only accepts a country if it can find it in a signed regulatory.db (wireless-regdb). MIT.
#include <errno.h>
#include <linux/genetlink.h>
#include <linux/netlink.h>
#include <linux/nl80211.h>
#include <net/if.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static int sock = -1;
static unsigned seq = 1;

static struct nlattr* addAttr(struct nlmsghdr* h, unsigned short type, const void* data, unsigned short len) {
    struct nlattr* a = (struct nlattr*)((char*)h + NLMSG_ALIGN(h->nlmsg_len));
    a->nla_type = type;
    a->nla_len = NLA_HDRLEN + len;
    if (len) memcpy((char*)a + NLA_HDRLEN, data, len);
    h->nlmsg_len = NLMSG_ALIGN(h->nlmsg_len) + NLA_ALIGN(a->nla_len);
    return a;
}

static struct nlmsghdr* start(char* buf, unsigned short family, unsigned char cmd, unsigned short flags) {
    memset(buf, 0, 4096);
    struct nlmsghdr* h = (struct nlmsghdr*)buf;
    h->nlmsg_len = NLMSG_LENGTH(GENL_HDRLEN);
    h->nlmsg_type = family;
    h->nlmsg_flags = NLM_F_REQUEST | flags;
    h->nlmsg_seq = seq++;
    struct genlmsghdr* g = NLMSG_DATA(h);
    g->cmd = cmd;
    g->version = 1;
    return h;
}

// Sends h and reads replies; cb (if any) gets each attribute of each data message. Returns 0 or -errno.
typedef void (*AttrFn)(struct nlattr* a, void* ctx);
static int talk(struct nlmsghdr* h, AttrFn cb, void* ctx) {
    h->nlmsg_flags |= NLM_F_ACK;
    if (send(sock, h, h->nlmsg_len, 0) < 0) return -errno;
    char buf[16384];
    for (;;) {
        ssize_t n = recv(sock, buf, sizeof buf, 0);
        if (n < 0) return -errno;
        for (struct nlmsghdr* r = (struct nlmsghdr*)buf; NLMSG_OK(r, (unsigned)n); r = NLMSG_NEXT(r, n)) {
            if (r->nlmsg_type == NLMSG_ERROR) return ((struct nlmsgerr*)NLMSG_DATA(r))->error;
            if (r->nlmsg_type == NLMSG_DONE) return 0;
            if (!cb) continue;
            struct nlattr* a = (struct nlattr*)((char*)NLMSG_DATA(r) + GENL_HDRLEN);
            int left = (int)r->nlmsg_len - NLMSG_LENGTH(GENL_HDRLEN);
            while (left >= NLA_HDRLEN && a->nla_len >= NLA_HDRLEN && a->nla_len <= left) {
                cb(a, ctx);
                left -= NLA_ALIGN(a->nla_len);
                a = (struct nlattr*)((char*)a + NLA_ALIGN(a->nla_len));
            }
        }
    }
}

static void familyId(struct nlattr* a, void* ctx) {
    if (a->nla_type == CTRL_ATTR_FAMILY_ID) *(unsigned short*)ctx = *(unsigned short*)((char*)a + NLA_HDRLEN);
}
static void alpha2(struct nlattr* a, void* ctx) {
    if (a->nla_type == NL80211_ATTR_REG_ALPHA2 && !((char*)ctx)[0]) memcpy(ctx, (char*)a + NLA_HDRLEN, 2);
}

// The answer to a vendor command: NL80211_ATTR_VENDOR_DATA holds { length attribute (1), data attribute (2) }.
static void vendorData(struct nlattr* a, void* ctx) {
    if ((a->nla_type & NLA_TYPE_MASK) != NL80211_ATTR_VENDOR_DATA) return;
    struct nlattr* in = (struct nlattr*)((char*)a + NLA_HDRLEN);
    int left = a->nla_len - NLA_HDRLEN;
    while (left >= NLA_HDRLEN && in->nla_len >= NLA_HDRLEN && in->nla_len <= left) {
        if ((in->nla_type & NLA_TYPE_MASK) == 2 && in->nla_len >= NLA_HDRLEN + 4) memcpy(ctx, (char*)in + NLA_HDRLEN, 4);
        left -= NLA_ALIGN(in->nla_len);
        in = (struct nlattr*)((char*)in + NLA_ALIGN(in->nla_len));
    }
}

// The firmware's band setting for wlan0: 0 any, 1 5 GHz, 2 2.4 GHz. Written (set = 1) or read (set = 0).
// Returns 0 or -errno.
static int firmwareBand(unsigned short fam, unsigned* value, int set) {
    const struct { unsigned cmd; int len; unsigned offset, set, magic, value; } d = {
        set ? 142 : 141, 4, 20, (unsigned)set, 0, *value};  // WLC_SET_BAND, WLC_GET_BAND
    const unsigned ifindex = if_nametoindex("wlan0"), oui = 0x001018 /* Broadcom */, dcmd = 1;
    if (!ifindex) return -ENODEV;
    char buf[4096];
    struct nlmsghdr* h = start(buf, fam, NL80211_CMD_VENDOR, 0);
    addAttr(h, NL80211_ATTR_IFINDEX, &ifindex, 4);
    addAttr(h, NL80211_ATTR_VENDOR_ID, &oui, 4);
    addAttr(h, NL80211_ATTR_VENDOR_SUBCMD, &dcmd, 4);
    addAttr(h, NL80211_ATTR_VENDOR_DATA, &d, sizeof d);
    return talk(h, set ? NULL : vendorData, value);
}

int main(int argc, char** argv) {
    if (argc < 2 || (strcmp(argv[1], "set") == 0 && (argc < 3 || strlen(argv[2]) != 2))) {
        fprintf(stderr, "usage: s4-regdom get | reload | set CC | band [any|2.4]\n");
        return 2;
    }
    sock = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_GENERIC);
    struct sockaddr_nl local = {.nl_family = AF_NETLINK};
    if (sock < 0 || bind(sock, (struct sockaddr*)&local, sizeof local) < 0) {
        perror("netlink");
        return 1;
    }
    char buf[4096];
    struct nlmsghdr* h = start(buf, GENL_ID_CTRL, CTRL_CMD_GETFAMILY, 0);
    addAttr(h, CTRL_ATTR_FAMILY_NAME, "nl80211", 8);
    unsigned short fam = 0;
    int r = talk(h, familyId, &fam);
    if (r < 0 || !fam) {
        fprintf(stderr, "s4-regdom: nl80211 not found (%s)\n", strerror(-r));
        return 1;
    }
    if (strcmp(argv[1], "get") == 0) {
        char cc[3] = {0};
        r = talk(start(buf, fam, NL80211_CMD_GET_REG, 0), alpha2, cc);
        if (r < 0) {
            fprintf(stderr, "s4-regdom: %s\n", strerror(-r));
            return 1;
        }
        printf("%s\n", cc[0] ? cc : "?");
        return 0;
    }
    if (strcmp(argv[1], "band") == 0) {
        unsigned band = argc > 2 && strcmp(argv[2], "2.4") == 0 ? 2 : 0;
        r = firmwareBand(fam, &band, argc > 2);
        if (r < 0) {
            fprintf(stderr, "s4-regdom: %s\n", strerror(-r));
            return 1;
        }
        if (argc == 2) puts(band == 2 ? "2.4" : band == 1 ? "5" : "any");
        return 0;
    }
    if (strcmp(argv[1], "reload") == 0) r = talk(start(buf, fam, NL80211_CMD_RELOAD_REGDB, 0), NULL, NULL);
    else if (strcmp(argv[1], "set") == 0) {
        h = start(buf, fam, NL80211_CMD_REQ_SET_REG, 0);
        char cc[3] = {(char)(argv[2][0] & ~0x20), (char)(argv[2][1] & ~0x20), 0};
        addAttr(h, NL80211_ATTR_REG_ALPHA2, cc, 3);
        r = talk(h, NULL, NULL);
    } else {
        fprintf(stderr, "usage: s4-regdom get | reload | set CC | band [any|2.4]\n");
        return 2;
    }
    if (r < 0) {
        fprintf(stderr, "s4-regdom: %s\n", strerror(-r));
        return 1;
    }
    return 0;
}
