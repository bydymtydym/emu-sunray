/*
 * srsv.c — the servers the window lists, the same for X11 (srui.c) and Win32 (srwin.c): the
 * announcements SRSS sends every 20 s to 224.101.101.101:7009 (host, interfaces, load, sessions);
 * the one connected to (sv_cur), the silent ones dropped. The window gives msock (the group joined
 * on its interfaces: sv_open), sv_changed (title, menus, tooltip), srvname, now, mock.
 */
/* ---------- servers (SRSS announcements) ---------- */
struct sv { char addr[32], host[64], ifs[3][80]; int nif, sessions, idles, cpus, clock; double load, seen;
            long up; };
static struct sv svs[16]; static int nsv, msock = -1;
static void sv_changed(struct sv *s);

static struct sv *sv_cur(void)
{
    int i, k; struct sv *b = 0;
    /* the announcement from the address connected to first: servers of other (isolated) terminal
       networks announce the same 192.168.0.1 among their interfaces (two test servers on one host) — of
       those, the freshest (a server gone or renumbered stops announcing: sv_expire) */
    for (i = 0; i < nsv; i++) if (!strcmp(svs[i].addr, srvname)) return &svs[i];
    for (i = 0; i < nsv; i++) {
        for (k = 0; k < svs[i].nif; k++) if (strstr(svs[i].ifs[k], srvname) && strchr(svs[i].ifs[k], ' ') &&
                                                !strncmp(strchr(svs[i].ifs[k], ' ') + 1, srvname, strlen(srvname)) &&
                                                (!b || svs[i].seen > b->seen)) { b = &svs[i]; break; }
    }
    return b;
}
/* servers silent for 2 min (an announcement every 20 s) — off the list */
#define SV_STALE 120
static int sv_expire(double t)
{
    int i, j = 0, n = nsv;
    for (i = 0; i < nsv; i++) if (mock || t - svs[i].seen <= SV_STALE) { if (i != j) svs[j] = svs[i]; j++; }
    nsv = j;
    return nsv != n;
}

static const char *hexip(const char *h)
{
    static char b[4][32]; static int k; struct in_addr a;
    a.s_addr = htonl(strtoul(h, 0, 16)); k = (k + 1) & 3;
    snprintf(b[k], sizeof b[k], "%s", inet_ntoa(a)); return b[k];
}
static int masklen(const char *h) { unsigned long m = strtoul(h, 0, 16); int n = 0; while (m & 0x80000000UL) { n++; m <<= 1; } return n; }
static void sv_read(void)
{
    char b[2048], v[64], *l; struct sockaddr_in a; socklen_t al = sizeof a; int n, i; struct sv *s;
    if ((n = recvfrom(msock, b, sizeof b - 1, 0, (struct sockaddr *)&a, &al)) <= 0) return;
    b[n] = 0;
    if (strncmp(b, "host=", 5)) return;
    for (i = 0; i < nsv && strcmp(svs[i].addr, inet_ntoa(a.sin_addr)); i++) ;
    if (i == nsv) { if (nsv >= 16) return; nsv++; memset(&svs[i], 0, sizeof svs[i]); }
    s = &svs[i]; snprintf(s->addr, sizeof s->addr, "%s", inet_ntoa(a.sin_addr)); s->seen = now(); s->nif = 0;
    for (l = strtok(b, "\n"); l; l = strtok(0, "\n")) {
        char *p;
        if (!strncmp(l, "host=", 5)) {
            sscanf(l, "host=%63s", s->host);
            if ((p = strstr(l, " cpus="))) s->cpus = atoi(p + 6);
            if ((p = strstr(l, " clock="))) s->clock = atoi(p + 7);
            if ((p = strstr(l, " load="))) s->load = atof(p + 6);
            if ((p = strstr(l, " starttime=")) && strstr(l, " time="))
                s->up = atol(strstr(l, " time=") + 6) - atol(p + 11);
        } else if (!strncmp(l, "interface=", 10) && s->nif < 3) {
            char nm[32] = "", ip[16] = "", mk[16] = "";
            sscanf(l, "interface=%31s", nm);
            if ((p = strstr(l, " ip="))) sscanf(p + 4, "%15s", ip);
            if ((p = strstr(l, " mask="))) sscanf(p + 6, "%15s", mk);
            snprintf(s->ifs[s->nif++], sizeof s->ifs[0], "%s %s/%d", nm, hexip(ip), masklen(mk));
        } else if (!strncmp(l, "sessions=", 9)) sscanf(l, "sessions=%d idles=%d", &s->sessions, &s->idles);
    }
    (void)v;
    sv_changed(s);
}
