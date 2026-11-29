/* history_fetch.c - the history prototype on the PC: fetch #pulina's history from
 * chat.pulina.fi over BearSSL (pulhttps.c, the same byte pump the 9500 uses), merge
 * it into the core (pu_history) and show what came. Then two fetches that must fail:
 * a clock in 2040 (the certificates have expired) and the wrong server name.
 *
 *   sh tests/fetch.sh
 */

#define _CRT_RAND_S
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include "../pulhttps.h"
#include "../pulcore.h"

#define HOST "chat.pulina.fi"
#define BODY_MAX (256 * 1024)

static unsigned char body[BODY_MAX];
static ph_fetch fetch;      /* about 20 KB: not on the stack */

static double cpu_ms(void)
{
    FILETIME c, e, k, u;
    ULARGE_INTEGER t;
    GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u);
    t.LowPart = u.dwLowDateTime;
    t.HighPart = u.dwHighDateTime;
    return (double)t.QuadPart / 10000.0;
}

static SOCKET dial(const char *host)
{
    struct addrinfo hints, *res, *a;
    SOCKET s = INVALID_SOCKET;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, "443", &hints, &res) != 0)
        return INVALID_SOCKET;
    for (a = res; a; a = a->ai_next)
        {
        s = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (s != INVALID_SOCKET && connect(s, a->ai_addr, (int)a->ai_addrlen) == 0)
            break;
        if (s != INVALID_SOCKET)
            closesocket(s);
        s = INVALID_SOCKET;
        }
    freeaddrinfo(res);
    return s;
}

/* One fetch through the byte pump, the way the 9500's active object will drive it */
static int run(const char *sni, const char *path, time_t when, double *cpu, int *rounds)
{
    unsigned char seed[48], *buf;
    size_t len;
    unsigned int r;
    int i, state, n;
    double t0;
    SOCKET s = dial(HOST);
    if (s == INVALID_SOCKET)
        {
        printf("  cannot connect to %s\n", HOST);
        return -1;
        }
    for (i = 0; i < (int)sizeof(seed); i += 4)
        {
        rand_s(&r);
        memcpy(seed + i, &r, 4);
        }
    t0 = cpu_ms();
    *rounds = 0;
    ph_start(&fetch, sni, path, "Pulina9500/1.1 (prototype)",
             719528UL + (unsigned long)(when / 86400), (unsigned long)(when % 86400),
             seed, sizeof(seed), body, BODY_MAX);
    for (;;)
        {
        state = ph_next(&fetch, &buf, &len);
        if (state == PH_WANT_SEND)
            {
            n = send(s, (const char *)buf, (int)len, 0);
            ph_sent(&fetch, n > 0 ? (size_t)n : 0);
            if (n <= 0)
                break;
            }
        else if (state == PH_WANT_RECV)
            {
            n = recv(s, (char *)buf, (int)len, 0);
            ph_received(&fetch, n > 0 ? (size_t)n : 0);
            }
        else
            break;
        (*rounds)++;
        }
    closesocket(s);
    *cpu = cpu_ms() - t0;
    return state;
}

static void *h_alloc(void *ctx, int size)
{
    (void)ctx;
    return calloc(1, size);
}

static void h_free(void *ctx, void *p)
{
    (void)ctx;
    free(p);
}

static void h_send(void *ctx, const char *line, int len)
{
    (void)ctx;
    (void)line;
    (void)len;
}

static void show_row(pu_state *st, pu_row *row)
{
    pu_ch text[600];
    char out[1800];
    const pu_line *l = st->bufs[0]->lines[row->line];
    pu_ch clock[5];
    int n = pu_row_text(st, 0, row, text, 600);
    pu_encode(text, n, out, sizeof(out));
    if (strlen(out) > 60)
        strcpy(out + 57, "...");
    pu_clock(l->ts, clock);
    if (row->type == PU_ROW_DAY)
        printf("    ---- %s ----\n", out);
    else
        printf("    %c%c:%c%c %12s%s %s%s\n", clock[0], clock[1], clock[3], clock[4], row->cont ? "" : l->nick,
               l->kind == PU_ACTION ? " *" : "", out, l->nreact ? "  [+reaktio]" : row->quote >= 0 ? "  [vastaus]" : "");
}

int main(void)
{
    WSADATA wsa;
    pu_state *st;
    pu_host host;
    pu_row *rows;
    TIME_ZONE_INFORMATION tz;
    long offset;
    double cpu;
    int state, rounds, n, i, nrows, reactions = 0, quotes = 0, fails = 0;
    time_t now = time(NULL);

    WSAStartup(MAKEWORD(2, 2), &wsa);
    printf("1. GET https://%s/backlog?limit=300\n", HOST);
    state = run(HOST, "/backlog?limit=300", now, &cpu, &rounds);
    if (state != PH_DONE)
        {
        printf("  FAILED: state %d, error %d, HTTP %d\n", state, ph_error(&fetch), ph_status(&fetch));
        return 1;
        }
    printf("  HTTP %d, %ld bytes, %d socket rounds, %.0f ms CPU (handshake + decrypt)\n",
           ph_status(&fetch), fetch.body_len, rounds, cpu);

    st = (pu_state *)calloc(1, sizeof(pu_state));
    host.ctx = 0;
    host.alloc = h_alloc;
    host.free = h_free;
    host.send = h_send;
    pu_init(st, &host, "#pulina");
    strcpy(st->me, "Pulina9500test");
    GetTimeZoneInformation(&tz);
    offset = -tz.Bias * 60L;        /* Bias is UTC - local in minutes; DST left out here */
    st->now = (pu_time)((long)(now - 946684800L) + offset);
    n = pu_history(st, 0, (const char *)fetch.body, (int)fetch.body_len, offset);
    printf("2. pu_history: %d lines merged into #pulina (%d kept)\n", n, st->bufs[0]->nlines);
    if (n <= 0)
        fails++;
    for (i = 0; i < st->bufs[0]->nlines; i++)
        {
        if (st->bufs[0]->lines[i]->nreact)
            reactions++;
        if (st->bufs[0]->lines[i]->quote)
            quotes++;
        }
    printf("  %d lines with reactions, %d replies quoting a line, unread %d\n", reactions, quotes, st->bufs[0]->unread);
    nrows = pu_rows(st, 0, NULL, 0);
    rows = (pu_row *)calloc(nrows + 1, sizeof(pu_row));
    pu_rows(st, 0, rows, nrows);
    printf("  %d rows; the newest five:\n", nrows);
    for (i = nrows > 5 ? nrows - 5 : 0; i < nrows; i++)
        show_row(st, &rows[i]);

    printf("3. The same with the clock in 2040: must fail on the certificate\n");
    state = run(HOST, "/backlog?limit=1", (time_t)2215296000LL, &cpu, &rounds);
    printf("  state %s, BearSSL error %d (%s)\n", state == PH_FAILED ? "FAILED" : "done", ph_error(&fetch),
           ph_error(&fetch) == BR_ERR_X509_EXPIRED ? "BR_ERR_X509_EXPIRED, as it should" : "unexpected");
    if (ph_error(&fetch) != BR_ERR_X509_EXPIRED)
        fails++;

    printf("4. The same with the wrong server name: must fail\n");
    state = run("pulina.example.org", "/backlog?limit=1", now, &cpu, &rounds);
    printf("  state %s, BearSSL error %d (%s)\n", state == PH_FAILED ? "FAILED" : "done", ph_error(&fetch),
           ph_error(&fetch) == BR_ERR_X509_BAD_SERVER_NAME ? "BR_ERR_X509_BAD_SERVER_NAME, as it should" :
           ph_error(&fetch) > 0 ? "refused anyway" : "unexpected");
    if (state != PH_FAILED)
        fails++;

    printf("%s\n", fails ? "SOME CHECKS FAILED" : "all good");
    return fails ? 1 : 0;
}
