/*
 * sri18n.c — the translations of the srclient window (included in srui.c, X11, and srwin.c, Win32):
 * po/LANG.po -> srclient.mo, read without libintl. The menu of languages, lang= — the window's code.
 */
/* ---------- translations: po/LANG.po -> LOCALEDIR/LANG/LC_MESSAGES/srclient.mo (msgfmt; the launcher
   builds them into build/srss-client/share/locale). LOCALEDIR: $SR_LOCALEDIR, else BINDIR/../share/locale,
   else BINDIR/locale. The .mo is read here (its originals are sorted: binary search), no libintl —
   the language changes at once and the code builds anywhere. _() — the text in the window's
   language, N_() — marks a text translated where it is shown ---------- */
#define N_(s) s
#define _(s) tr(s)
static char *mo; static unsigned mo_n, mo_o, mo_t; static int mo_sw;   /* the catalog shown; byte order */
static char lang_env[16];                   /* the language of the locale ("" — C, POSIX) */
static char lang_set[16];                   /* chosen in the menu (srclient.conf lang=), "" — as the locale */
static int ru;                              /* the language shown is Russian: decimal comma, the DTU codes page */
static char locdir[600];
struct lng { char code[16], name[64]; };
static struct lng lngs[16]; static int nlng; /* the catalogs found (the menu) */
static unsigned mo_u32(const char *m, unsigned o, int sw)
{
    unsigned v; memcpy(&v, m + o, 4);
    return sw ? (v >> 24) | (v >> 8 & 0xff00) | (v << 8 & 0xff0000) | (v << 24) : v;
}
/* the catalog of language CODE (malloc'ed; 0 — none or broken): every string inside the file and
   ending with NUL — a broken file is not read past its end */
static char *mo_read(const char *code, unsigned *n, unsigned *o, unsigned *t, int *sw)
{
    char p[700]; FILE *f; long sz; char *m; unsigned i;
    if (!code[0] || !locdir[0]) return 0;
    snprintf(p, sizeof p, "%s/%s/LC_MESSAGES/srclient.mo", locdir, code);
    if (!(f = fopen(p, "rb"))) return 0;
    fseek(f, 0, SEEK_END); sz = ftell(f); rewind(f);
    if (sz < 28 || sz > 4 << 20 || !(m = malloc(sz + 1))) { fclose(f); return 0; }
    if (fread(m, 1, sz, f) != (size_t)sz) { fclose(f); free(m); return 0; }
    fclose(f);
    if (mo_u32(m, 0, 0) == 0x950412deU) *sw = 0; else if (mo_u32(m, 0, 1) == 0x950412deU) *sw = 1;
    else { free(m); return 0; }
    *n = mo_u32(m, 8, *sw); *o = mo_u32(m, 12, *sw); *t = mo_u32(m, 16, *sw);
    if (*n > 100000 || *o > sz || *t > sz || *n * 8 > sz - *o || *n * 8 > sz - *t) { free(m); return 0; }
    for (i = 0; i < *n * 2; i++) {
        unsigned b = i < *n ? *o + i * 8 : *t + (i - *n) * 8, l = mo_u32(m, b, *sw), off = mo_u32(m, b + 4, *sw);
        if (off >= sz || l >= sz - off || m[off + l]) { free(m); return 0; }
    }
    return m;
}
static const char *tr(const char *s)
{
    unsigned lo = 0, hi = mo_n, k; int c;
    if (!mo) return s;
    while (lo < hi) {
        k = (lo + hi) / 2;
        if (!(c = strcmp(s, mo + mo_u32(mo, mo_o + k * 8 + 4, mo_sw)))) return mo + mo_u32(mo, mo_t + k * 8 + 4, mo_sw);
        if (c < 0) hi = k; else lo = k + 1;
    }
    return s;
}
/* a header field of a catalog (the translation of ""): X-Native-Language — its name in the menu */
static void mo_field(const char *m, unsigned n, unsigned o, unsigned t, int sw, const char *k, char *v, int vs)
{
    const char *h, *e; int kl = strlen(k);
    v[0] = 0;
    if (!n || mo_u32(m, o, sw)) return;              /* entry 0: the empty msgid */
    for (h = m + mo_u32(m, t + 4, sw); *h; h = e + (*e == '\n')) {
        e = strchr(h, '\n'); if (!e) e = h + strlen(h);
        if (!strncmp(h, k, kl) && h[kl] == ':') { snprintf(v, vs, "%.*s", (int)(e - h - kl - 1), h + kl + 1); break; }
    }
    while (*v == ' ') memmove(v, v + 1, strlen(v));
}
static void lang_scan(const char *a0)        /* LOCALEDIR, the catalogs in it */
{
    char d[600], p[700], *s; const char *e = getenv("SR_LOCALEDIR"); DIR *dd; struct dirent *de; struct stat st;
    snprintf(d, sizeof d, "%s", a0 ? a0 : "");
    if ((s = strrchr(d, '/')) || (s = strrchr(d, '\\'))) *s = 0; else strcpy(d, ".");   /* or \\ (Windows) */
    if (e && *e) snprintf(locdir, sizeof locdir, "%s", e);
    else {
        snprintf(locdir, sizeof locdir, "%s/../share/locale", d);
        if (stat(locdir, &st)) snprintf(locdir, sizeof locdir, "%s/locale", d);
    }
    nlng = 0;
    if (!(dd = opendir(locdir))) return;
    while ((de = readdir(dd)) && nlng < 16) {
        unsigned n, o, t; int sw; char *m;
        if (de->d_name[0] == '.' || strlen(de->d_name) >= sizeof lngs[0].code) continue;
        snprintf(p, sizeof p, "%s", de->d_name);
        if (!(m = mo_read(p, &n, &o, &t, &sw))) continue;
        snprintf(lngs[nlng].code, sizeof lngs[0].code, "%s", p);
        mo_field(m, n, o, t, sw, "X-Native-Language", lngs[nlng].name, sizeof lngs[0].name);
        if (!lngs[nlng].name[0]) snprintf(lngs[nlng].name, sizeof lngs[0].name, "%s", p);
        free(m); nlng++;
    }
    closedir(dd);
}
static void lang_apply(void)                 /* the catalog of the chosen language, or of the locale */
{
    const char *c = lang_set[0] ? lang_set : lang_env;
    free(mo); mo = 0;
    if (strcmp(c, "en")) mo = mo_read(c, &mo_n, &mo_o, &mo_t, &mo_sw);
    ru = mo && !strncmp(c, "ru", 2);
}
static const char *lang_name(const char *code)
{
    int i;
    for (i = 0; i < nlng; i++) if (!strcmp(lngs[i].code, code)) return lngs[i].name;
    return "English";
}
