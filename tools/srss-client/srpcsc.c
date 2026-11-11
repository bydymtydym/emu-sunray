/*
 * srpcsc.c — card readers of this host (PC/SC, pcsc-lite) for srclient.c (included in it).
 * A card in a reader goes to the session as into the slot of a DTU. As is: the infoReq has its real ATR
 * (type=Asyncunknown), the server reads it with its card scripts (/etc/opt/SUNWut/smartcard, *.cfg)
 * — its APDUs (controlSmartCard command=apduInf) go to the card (SCardTransmit), so does a reset
 * (cardReset) and the protocol (cardProto); field names and formats — utauthd.jar SmartCardID
 * (atr.hs, atr.hist_len, rec_len: hex; apdu_result 1 ok, 0 error) — for cards whose number is
 * not read here (sc_identify): those known are emulated (the card is not held). The list of
 * readers, the type and number of a card — srui.c, menu Cards.
 * libpcsclite.so.1 is opened with dlopen: no build dependency; without it (Solaris 10) or without
 * pcscd there are no readers. Windows: winscard.dll (the same API). -DNO_PCSC: none at all.
 */
#if !defined(NO_PCSC) && !defined(_WIN32)
#include <dlfcn.h>
#endif

/* card readers of this host; card_rdr: the card in the session comes from reader N */
/* type, id: the card's number as its script on the server reads it (sc_identify; none: unknown card);
   own: the server takes the card by its own ATR (Payflex), else the ATR of the emulated type */
struct rd { char name[128], atr[80], type[40], id[40]; int present, own; unsigned long st; unsigned char ab[36]; int al; };
static struct rd rds[8]; static int nrd, card_rdr = -1;
static int rdr_auto = 1;                /* a card put into a reader goes to the session (srui.c: menu, saved) */
static int rdr_asis;                    /* the card goes as is (its APDUs to it), else adapted (srui.c: menu, saved) */
static void rdr_inserted(int r);        /* srui.c (or the NO_UI stubs): a card put into reader R */
static void rdr_removed(int r);         /* ... taken out (the session's card: out) */

/* "atr=HEX atr.hist_len=K atr.hs=I" of an ATR (K, I in hex: SmartCardID parses them with radix 16):
   I — the index of the first historical byte (after T0 and the interface bytes TA/TB/TC/TDi) */
static void atr_fields(const unsigned char *a, int n, char *out, int sz)
{
    int k = n > 1 ? a[1] & 15 : 0, y = n > 1 ? a[1] >> 4 : 0, i = 2, j; char hx[80];
    while (y) {
        i += (y & 1) + (y >> 1 & 1) + (y >> 2 & 1);
        if (!(y & 8) || i >= n) break;
        y = a[i++] >> 4;
    }
    for (j = 0; j < n && j < 36; j++) sprintf(hx + 2 * j, "%02x", a[j]);
    hx[2 * j] = 0;
    snprintf(out, sz, "atr=%s atr.hist_len=%02x atr.hs=%02x", hx, k, i);
}

#ifndef NO_PCSC
/* pcsc-lite on Linux: LONG = long, DWORD = unsigned long, SCARDCONTEXT/SCARDHANDLE = LONG;
   Windows (LLP64): long and unsigned long are 32-bit as LONG and DWORD, the context and handle —
   ULONG_PTR, the ATR in SCARD_READERSTATE — 36 bytes */
#ifdef _WIN32
typedef ULONG_PTR sc_hd;
#define SC_ATR_MAX 36
#else
typedef long sc_hd;
#define SC_ATR_MAX 33
#endif
typedef struct { const char *szReader; void *pvUserData; unsigned long dwCurrentState, dwEventState, cbAtr;
                 unsigned char rgbAtr[SC_ATR_MAX]; } SC_RS;
typedef struct { unsigned long dwProtocol, cbPciLength; } SC_IO;
#define SC_SCOPE_SYSTEM 2
#define SC_SHARE_SHARED 2
#define SC_PROTO_T0 1
#define SC_PROTO_T1 2
#define SC_LEAVE 0
#define SC_RESET 1
#define SC_ST_CHANGED 2
#define SC_ST_PRESENT 0x20
#define SC_ST_MUTE 0x200
#define SC_E_TIMEOUT 0x8010000AL
#define SC_E_NO_READERS 0x8010002EL
static struct {
    long (*Establish)(unsigned long, const void *, const void *, sc_hd *);
    long (*Release)(sc_hd);
    long (*List)(sc_hd, const char *, char *, unsigned long *);
    long (*Change)(sc_hd, unsigned long, SC_RS *, unsigned long);
    long (*Connect)(sc_hd, const char *, unsigned long, unsigned long, sc_hd *, unsigned long *);
    long (*Reconnect)(sc_hd, unsigned long, unsigned long, unsigned long, unsigned long *);
    long (*Disconnect)(sc_hd, unsigned long);
    long (*Transmit)(sc_hd, const SC_IO *, const unsigned char *, unsigned long, SC_IO *, unsigned char *, unsigned long *);
    long (*CStat)(sc_hd, char *, unsigned long *, unsigned long *, unsigned long *, unsigned char *, unsigned long *);
} pc;
static int sc_state;                    /* 0 not tried, 1 library loaded, -1 none */
static sc_hd sc_ctx;                    /* the PC/SC context (0: none yet / pcscd gone) */
static sc_hd sc_h; static unsigned long sc_proto;   /* the card in the session: handle, T=0 / T=1 */
static double sc_next;

static int sc_load(void)
{
#ifdef _WIN32
    static const char *names[] = { "SCardEstablishContext", "SCardReleaseContext", "SCardListReadersA",
        "SCardGetStatusChangeA", "SCardConnectA", "SCardReconnect", "SCardDisconnect", "SCardTransmit", "SCardStatusA" };
    HMODULE l = LoadLibraryA("winscard.dll"); void **f = (void **)&pc; unsigned i;
    if (!l) { fprintf(stderr, "pcsc: no winscard.dll: no card readers\n"); return -1; }
    for (i = 0; i < sizeof names / sizeof *names; i++)
        if (!(f[i] = (void *)GetProcAddress(l, names[i]))) { fprintf(stderr, "pcsc: no %s in winscard.dll\n", names[i]); return -1; }
#else
    static const char *names[] = { "SCardEstablishContext", "SCardReleaseContext", "SCardListReaders",
        "SCardGetStatusChange", "SCardConnect", "SCardReconnect", "SCardDisconnect", "SCardTransmit", "SCardStatus" };
    void *l = dlopen("libpcsclite.so.1", RTLD_NOW), **f = (void **)&pc; unsigned i;
    if (!l) l = dlopen("libpcsclite.so", RTLD_NOW);
    if (!l) { fprintf(stderr, "pcsc: no libpcsclite: no card readers\n"); return -1; }
    for (i = 0; i < sizeof names / sizeof *names; i++)
        if (!(f[i] = dlsym(l, names[i]))) { fprintf(stderr, "pcsc: no %s in libpcsclite\n", names[i]); return -1; }
#endif
    return 1;
}
/* send an APDU to card H; resp: data + SW1 SW2; -1: no answer */
static int sc_tx(sc_hd h, unsigned long proto, const unsigned char *c, int n, unsigned char *r, int rsz)
{
    SC_IO io; unsigned long rl = rsz; io.dwProtocol = proto; io.cbPciLength = sizeof io;
    if (pc.Transmit(h, &io, c, n, 0, r, &rl) || rl < 2) return -1;
    return (int)rl;
}
/* the server's APDU: head = CLA INS P1 P2, tdata (-> Lc data), rlen (-> Le; < 0 none). T=0: SW 61xx —
   GET RESPONSE, 6Cxx — again with Le xx (as PC/SC programs do; the data with the last SW).
   *res: 1 the card answered, 0 not. Returns the data length in out (max osz) */
static int sc_apdu(const unsigned char *head, const unsigned char *td, int tl, int rlen, unsigned char *out,
                   int osz, unsigned *sw, int *res)
{
    unsigned char c[300], r[300]; int n = 0, rl, ol = 0, tries = 0;
    *res = 0; *sw = 0x6f00;
    if (!sc_h) return 0;
    memcpy(c, head, 4); n = 4;
    if (tl > 0) { c[n++] = tl; memcpy(c + n, td, tl); n += tl; }
    if (rlen >= 0) c[n++] = rlen & 0xff;
    while ((rl = sc_tx(sc_h, sc_proto, c, n, r, sizeof r)) >= 2 && tries++ < 16) {
        int k = rl - 2;
        *res = 1; *sw = r[k] << 8 | r[k + 1];
        if (k > osz - ol) k = osz - ol;
        memcpy(out + ol, r, k); ol += k;
        if (r[rl - 2] == 0x61) {                       /* more data: GET RESPONSE */
            c[0] = head[0]; c[1] = 0xc0; c[2] = c[3] = 0; c[4] = r[rl - 1]; n = 5;
        } else if (r[rl - 2] == 0x6c && n >= 5 && tries == 1) {   /* wrong Le: the right one */
            c[n - 1] = r[rl - 1]; ol = 0;
        } else break;
    }
    return ol;
}
/* the card in reader R: its type and number, read once (no PIN, nothing written) the way the
   server's script for its type reads it; the session gets an emulated card of that type with this
   number (srclient.c EMU, card_atr), the card itself stays free for the programs of this host.
     Payflex (Payflex-All.cfg; the last two bytes of the ATR history: 00a9 MicroPayflex, 01a9..08c9
       Payflex; old cards — the whole history): SELECT FILE 0002, READ RECORD 8; own ATR (own = 1);
     ACS ACOS3 (history 410138..., 14 bytes; Acos3_16K.cfg takes the issuer tag at 7, newer
       cards have another tag at 8): SELECT FILE FF00 (CLA 80), READ RECORD 8 — the serial
       (= GET CARD INFO); emulated as acos3_16k with the ATR of the older cards;
     contactless (PC/SC part 3 ATR 3B 8x 80 01): GET DATA UID (FF CA) — as MicroPayflex, the UID
       right-aligned in 8 bytes (not checked with a card yet).
   Other cards: no number — the session gets the card as is (rdr_pass), the server may know it */
static void sc_identify(int r)
{
    struct rd *d = rds + r; const unsigned char *hb; int k, hs, i, n = 0; char f[160], *p;
    sc_hd h; unsigned long pr; unsigned char o[16]; unsigned sw; int res, cla = 0;
    unsigned char sel[4] = { 0x00, 0xa4, 0x00, 0x00 }, fid[2] = { 0x00, 0x02 }, rr[4] = { 0x00, 0xb2, 0x00, 0x00 };
    static const unsigned char uid[4] = { 0xff, 0xca, 0x00, 0x00 };
    d->type[0] = d->id[0] = 0; d->own = 0;
    atr_fields(d->ab, d->al, f, sizeof f);
    snprintf(d->atr, sizeof d->atr, "%s", f + 4); if ((p = strchr(d->atr, ' '))) *p = 0;
    if (!(p = strstr(f, "atr.hist_len="))) return;
    k = strtol(p + 13, 0, 16); hs = strtol(strstr(f, "atr.hs=") + 7, 0, 16);
    if (hs + k > d->al) return;
    hb = d->ab + hs;
    if (k == 3) {
        unsigned v = hb[0] << 16 | hb[1] << 8 | hb[2];
        if (v == 0x3513ff || v == 0x351180 || v == 0x354080) strcpy(d->type, "MicroPayflex");
        else if (v == 0x351380) strcpy(d->type, "Payflex");
        else if (v == 0x354180) strcpy(d->type, "PayflexHID");
        d->own = d->type[0] != 0;
    } else if (k >= 9 && (hb[k - 1] == 0xa9 || hb[k - 1] == 0xc9)) {
        if (hb[k - 2] == 0 && hb[k - 1] == 0xa9) strcpy(d->type, "MicroPayflex");
        else if (hb[k - 2] == 1 || hb[k - 2] == 2 || hb[k - 2] == 4 || hb[k - 2] == 8) strcpy(d->type, "Payflex");
        d->own = d->type[0] != 0;
    } else if (k == 14 && hb[0] == 0x41 && hb[1] == 0x01 && hb[2] == 0x38) {
        strcpy(d->type, "acos3_16k"); cla = 0x80; fid[0] = 0xff; fid[1] = 0x00;
    } else if (d->al > 4 && d->ab[0] == 0x3b && (d->ab[1] & 0xf0) == 0x80 && d->ab[2] == 0x80 && d->ab[3] == 0x01)
        strcpy(d->type, "MicroPayflex"), cla = -1;
    if (!d->type[0]) return;
    sel[0] = rr[0] = cla > 0 ? cla : 0;
    if (pc.Connect(sc_ctx, d->name, SC_SHARE_SHARED, SC_PROTO_T0 | SC_PROTO_T1, &h, &pr)) { d->type[0] = 0; return; }
    {   sc_hd sh = sc_h; unsigned long sp = sc_proto;   /* sc_apdu works on sc_h: borrow it */
        sc_h = h; sc_proto = pr;
        if (cla < 0) {                                 /* contactless: the UID */
            if ((n = sc_apdu(uid, 0, 0, 0, o, sizeof o, &sw, &res)) > 0 && res && sw == 0x9000) {
                unsigned char b[8] = { 0 };
                if (n > 8) memcpy(b, o + n - 8, 8); else memcpy(b + 8 - n, o, n);
                memcpy(o, b, 8); n = 8;
            } else n = 0;
        } else {
            sc_apdu(sel, fid, 2, -1, o, sizeof o, &sw, &res);
            n = res && sw == 0x9000 ? sc_apdu(rr, 0, 0, 8, o, sizeof o, &sw, &res) : 0;
            if (!res || sw != 0x9000) n = 0;
        }
        if (n == 8) for (i = 0; i < 8; i++) sprintf(d->id + 2 * i, "%02x", o[i]);
        sc_h = sh; sc_proto = sp;
    }
    pc.Disconnect(h, SC_LEAVE);
    if (!d->id[0]) d->type[0] = d->own = 0;            /* no number: as is (the server reads it) */
}
/* readers and their cards, every 0.5 s (no pcscd: tried again every 10 s) */
static void sc_poll(double t)
{
    char buf[2048], *p; unsigned long bl = sizeof buf; long rv; int i, j, n = 0, chg = 0;
    struct rd nr[8]; SC_RS rs[8];
    if (t < sc_next || mock) return;
    sc_next = t + 0.5;
    if (!sc_state) {                                   /* SR_PCSC=0: the readers of this host are not looked at */
        const char *e = getenv("SR_PCSC");
        sc_state = e && !strcmp(e, "0") ? -1 : sc_load();
    }
    if (sc_state < 0) return;
    if (!sc_ctx && pc.Establish(SC_SCOPE_SYSTEM, 0, 0, &sc_ctx)) { sc_ctx = 0; sc_next = t + 10; return; }
    rv = pc.List(sc_ctx, 0, buf, &bl);
    if (rv == SC_E_NO_READERS) bl = 0;
    else if (rv) {                                     /* pcscd restarted or gone: a new context */
        fprintf(stderr, "pcsc: SCardListReaders: 0x%lx\n", (unsigned long)rv);
        pc.Release(sc_ctx); sc_ctx = 0; sc_h = 0; bl = 0; sc_next = t + 2;
    }
    /* the new list: readers known keep their state */
    for (p = buf; bl && p < buf + bl && *p && n < 8; p += strlen(p) + 1) {
        for (j = 0; j < nrd && strcmp(rds[j].name, p); j++) ;
        if (j < nrd) nr[n] = rds[j];
        else { memset(nr + n, 0, sizeof *nr); snprintf(nr[n].name, sizeof nr[n].name, "%s", p); chg = 1; }
        n++;
    }
    for (j = 0; j < nrd; j++) {                        /* readers gone */
        for (i = 0; i < n && strcmp(nr[i].name, rds[j].name); i++) ;
        if (i == n) {
            fprintf(stderr, "pcsc: reader gone: %s\n", rds[j].name);
            if (rds[j].present) rdr_removed(j);
            if (card_rdr == j) card_rdr = -1;
            chg = 1;
        }
    }
    if (card_rdr >= 0) {                               /* the session's reader: its new index */
        for (i = 0; i < n && strcmp(nr[i].name, rds[card_rdr].name); i++) ;
        card_rdr = i < n ? i : -1;
    }
    memcpy(rds, nr, n * sizeof *nr); nrd = n;
    if (n) {
        for (i = 0; i < n; i++) { rs[i].szReader = rds[i].name; rs[i].pvUserData = 0; rs[i].dwCurrentState = rds[i].st; }
        rv = pc.Change(sc_ctx, 0, rs, n);
        if (!rv) for (i = 0; i < n; i++) {
            int was = rds[i].present, now;
            if (!(rs[i].dwEventState & SC_ST_CHANGED)) continue;
            rds[i].st = rs[i].dwEventState & ~(unsigned long)SC_ST_CHANGED;
            now = (rds[i].st & SC_ST_PRESENT) && !(rds[i].st & SC_ST_MUTE);
            if (now == was) continue;
            rds[i].present = now; chg = 1;
            if (now) {
                rds[i].al = rs[i].cbAtr > 33 ? 33 : (int)rs[i].cbAtr; memcpy(rds[i].ab, rs[i].rgbAtr, rds[i].al);
                sc_identify(i);
                fprintf(stderr, "pcsc: card in %s: ATR %s%s%s%s%s\n", rds[i].name, rds[i].atr,
                        rds[i].type[0] ? ", " : "", rds[i].type, rds[i].id[0] ? "." : "", rds[i].id);
                rdr_inserted(i);
            } else {
                fprintf(stderr, "pcsc: card out of %s\n", rds[i].name);
                rdr_removed(i);
                rds[i].atr[0] = rds[i].type[0] = rds[i].id[0] = 0; rds[i].al = 0;
            }
        }
        else if (rv != (long)SC_E_TIMEOUT) fprintf(stderr, "pcsc: SCardGetStatusChange: 0x%lx\n", (unsigned long)rv);
    }
    if (chg) ui_card_changed();
}
/* the session takes the card of reader R (card(1)): 0 ok */
static int sc_take(int r)
{
    if (sc_state < 0 || !sc_ctx || r < 0 || r >= nrd || !rds[r].present) return -1;
    if (sc_h) { pc.Disconnect(sc_h, SC_RESET); sc_h = 0; }
    if (pc.Connect(sc_ctx, rds[r].name, SC_SHARE_SHARED, SC_PROTO_T0 | SC_PROTO_T1, &sc_h, &sc_proto)) {
        sc_h = 0; return -1;
    }
    fprintf(stderr, "pcsc: the session has the card of %s (T=%d)\n", rds[r].name, sc_proto == SC_PROTO_T1);
    return 0;
}
/* the card out of the session: reset (a PIN verified there does not stay for this host's programs) */
static void sc_drop(void)
{
    if (sc_h) { pc.Disconnect(sc_h, SC_RESET); sc_h = 0; fprintf(stderr, "pcsc: card released\n"); }
}
/* controlSmartCard for the card of a reader: the infoSmartCard answer (without the common fields
   _=1 fw hw namespace pn sn tag) into out; 0 — not ours */
static int sc_control(const char *s, char *out, int osz)
{
    char cmd[32] = "apduInf", hx[80] = "", tdh[600] = "", *q; unsigned char head[4], td[300], o[300];
    int i, tl = 0, rlen = -1, ol, res; unsigned sw;
    if (!sc_h) return 0;
    if ((q = strstr(s, " command="))) sscanf(q + 9, "%31s", cmd);
    if (!strcmp(cmd, "cardReset")) {
        unsigned char a[40]; unsigned long al = sizeof a, st, pr; char f[160];
        if (pc.Reconnect(sc_h, SC_SHARE_SHARED, SC_PROTO_T0 | SC_PROTO_T1, SC_RESET, &sc_proto) ||
            pc.CStat(sc_h, 0, 0, &st, &pr, a, &al)) { snprintf(out, osz, "reset_result=0"); return 1; }
        atr_fields(a, (int)al, f, sizeof f);
        snprintf(out, osz, "%s reset_result=1", f);
        fprintf(stderr, "pcsc: card reset: %s\n", f);
        return 1;
    }
    if (!strcmp(cmd, "cardProto")) {               /* protocol=T=0|T=1 */
        unsigned long want = (q = strstr(s, " protocol=")) && strstr(q, "T=1") == q + 10 ? SC_PROTO_T1 : SC_PROTO_T0, got;
        int ok = !pc.Reconnect(sc_h, SC_SHARE_SHARED, want, SC_LEAVE, &got) && got == want;
        if (ok) sc_proto = got;
        snprintf(out, osz, "cardProto_result=%d", ok);
        fprintf(stderr, "pcsc: protocol T=%d: %s\n", want == SC_PROTO_T1, ok ? "ok" : "failed");
        return 1;
    }
    if (!strcmp(cmd, "cardPTS")) {                 /* PC/SC has no PTS of its own: the reader did it */
        snprintf(out, osz, "cardPTS_result=0");
        fprintf(stderr, "pcsc: cardPTS: not supported\n");
        return 1;
    }
    if ((q = strstr(s, " head="))) sscanf(q + 6, "%8s", hx);
    for (i = 0; i < 4; i++) { unsigned v = 0; if (sscanf(hx + 2 * i, "%2x", &v) != 1) v = 0; head[i] = v; }
    if ((q = strstr(s, " tdata="))) sscanf(q + 7, "%599s", tdh);
    for (tl = 0; tdh[2 * tl] && tdh[2 * tl + 1] && tl < 255; tl++) { unsigned v; sscanf(tdh + 2 * tl, "%2x", &v); td[tl] = v; }
    if ((q = strstr(s, " rlen="))) rlen = atoi(q + 6);
    if (strstr(s, " hash_bitmask=")) fprintf(stderr, "pcsc: hash_bitmask is not supported: the data as is\n");
    ol = sc_apdu(head, td, tl, rlen, o, rlen > 0 && rlen < 256 ? rlen : 256, &sw, &res);
    if (!res) { snprintf(out, osz, "apdu_result=0 proc_byte=00 rec_len=0000 status=6f00"); return 1; }
    q = out + snprintf(out, osz, "apdu_result=1 proc_byte=00 ");
    if (ol) {
        q += sprintf(q, "rec_data=");
        for (i = 0; i < ol; i++) q += sprintf(q, "%02x", o[i]);
        *q++ = ' ';
    }
    sprintf(q, "rec_len=%04x status=%04x", ol, sw);
    fprintf(stderr, "APDU %s %s%s -> %04x (%d bytes, card)\n", hx, tdh, rlen >= 0 ? " rlen" : "", sw, ol);
    return 1;
}
#else
static void sc_poll(double t) { (void)t; if (0) { rdr_inserted(0); rdr_removed(0); } }
static int sc_take(int r) { (void)r; return -1; }
static void sc_drop(void) { }
static int sc_control(const char *s, char *out, int osz) { (void)s; (void)out; (void)osz; return 0; }
#endif
