/* pulhttps.h
 * One HTTPS GET over BearSSL, for #pulina's history (chat.pulina.fi/backlog), as a
 * byte pump: the caller owns the socket and moves bytes in and out, so the same code
 * runs on the 9500's active objects and in the PC tests.
 *
 * Only what chat.pulina.fi takes: TLS 1.2, ECDHE-ECDSA with ChaCha20-Poly1305 or
 * AES-GCM (ChaCha20 first: the fastest without AES hardware). The chain is checked
 * against the roots in anchors.c (Root YE, ISRG Root X2, ISRG Root X1).
 *
 *   ph_start(f, ...);
 *   for (;;)
 *       switch (ph_next(f, &buf, &len))
 *           {
 *           case PH_WANT_SEND: n = write(sock, buf, len); ph_sent(f, n); break;
 *           case PH_WANT_RECV: n = read(sock, buf, len); ph_received(f, n); break;
 *           case PH_DONE:      the body is f->body, f->body_len
 *           case PH_FAILED:    ph_error(f)
 *           }
 */

#ifndef PULHTTPS_H
#define PULHTTPS_H

#include "bearssl.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PH_ANCHORS 3

enum { PH_WANT_SEND, PH_WANT_RECV, PH_DONE, PH_FAILED };

/* Errors of our own, after BearSSL's (which are below 512) */
#define PH_E_CLOSED 600         /* the server closed before the whole answer came */
#define PH_E_STATUS 601         /* not HTTP 200 (ph_status says what) */
#define PH_E_HEAD 602           /* headers too long or not HTTP */
#define PH_E_TOO_BIG 603        /* more than body_max bytes */

typedef struct ph_fetch
    {
    br_ssl_client_context sc;
    br_x509_minimal_context xc;
    br_x509_trust_anchor anchors[PH_ANCHORS];
    unsigned char iobuf[BR_SSL_BUFSIZE_MONO];
    char request[256];
    int req_len, req_sent;
    char head[1024];            /* the response's status line and headers */
    int head_len;
    int in_body;
    int status;                 /* HTTP status */
    long content_length;        /* -1 = until the server closes */
    unsigned char *body;        /* the caller's buffer */
    long body_len, body_max;
    int state;                  /* PH_DONE / PH_FAILED once over, else -1 */
    int error;
    } ph_fetch;

/* days = days since 1.1.0000 (BearSSL's count; 1.1.1970 is day 719528), secs = UTC
 * seconds of that day: the certificates are checked against them. The seed should be
 * at least 32 bytes nobody can guess (BearSSL's own random generator grows from it). */
void ph_start(ph_fetch *f, const char *host, const char *path, const char *agent,
              unsigned long days, unsigned long secs,
              const unsigned char *seed, int seed_len,
              unsigned char *body, long body_max);
int ph_next(ph_fetch *f, unsigned char **buf, size_t *len);
void ph_sent(ph_fetch *f, size_t n);
void ph_received(ph_fetch *f, size_t n);    /* 0 = the server closed the socket */
int ph_error(const ph_fetch *f);
int ph_status(const ph_fetch *f);

/* anchors.c (tools/make_anchors.py) */
int ph_anchors_init(br_x509_trust_anchor *a, int max);

#ifdef __cplusplus
}
#endif

#endif
