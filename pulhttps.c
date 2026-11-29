/* pulhttps.c
 * One HTTPS GET over BearSSL as a byte pump, see pulhttps.h. C89, no C library
 * besides the memcpy BearSSL needs anyway, no writable static data.
 */

#include "pulhttps.h"

/* What chat.pulina.fi takes (checked 2026-11-21): ECDHE-ECDSA with an AEAD, TLS 1.2 */
static const uint16_t ph_suites[] =
    {
    BR_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256,
    BR_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,
    BR_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384
    };

static void cat(char *d, int *n, int max, const char *s)
{
    while (*s && *n < max - 1)
        d[(*n)++] = *s++;
    d[*n] = 0;
}

static int lower(int c)
{
    return c >= 'A' && c <= 'Z' ? c + 32 : c;
}

static int fail(ph_fetch *f, int err)
{
    f->error = err;
    f->state = PH_FAILED;
    return PH_FAILED;
}

/* "HTTP/1.1 200 OK", then Content-Length if there is one */
static void parse_head(ph_fetch *f)
{
    const char *h = f->head, *p;
    int i;
    if (h[0] != 'H' || h[1] != 'T' || h[2] != 'T' || h[3] != 'P' || h[4] != '/')
        {
        fail(f, PH_E_HEAD);
        return;
        }
    for (p = h; *p && *p != ' '; p++)
        ;
    while (*p == ' ')
        p++;
    f->status = 0;
    while (*p >= '0' && *p <= '9')
        f->status = f->status * 10 + (*p++ - '0');
    if (f->status != 200)
        {
        fail(f, PH_E_STATUS);
        return;
        }
    for (p = h; *p; p++)
        {
        static const char want[] = "\ncontent-length:";
        static const char chunked[] = "\ntransfer-encoding: chunked";
        for (i = 0; want[i] && lower(p[i]) == want[i]; i++)
            ;
        if (!want[i])
            {
            const char *q = p + i;
            while (*q == ' ')
                q++;
            f->content_length = 0;
            while (*q >= '0' && *q <= '9')
                f->content_length = f->content_length * 10 + (*q++ - '0');
            }
        for (i = 0; chunked[i] && lower(p[i]) == chunked[i]; i++)
            ;
        if (!chunked[i])
            {
            fail(f, PH_E_HEAD);     /* an HTTP/1.0 request should never get one */
            return;
            }
        }
}

/* Decrypted bytes from the server: headers, then the body */
static void take(ph_fetch *f, const unsigned char *p, size_t n)
{
    while (n > 0 && f->state < 0)
        {
        if (!f->in_body)
            {
            if (f->head_len >= (int)sizeof(f->head) - 1)
                {
                fail(f, PH_E_HEAD);
                return;
                }
            f->head[f->head_len++] = (char)*p++;
            n--;
            if (f->head_len >= 4 && f->head[f->head_len - 4] == '\r' && f->head[f->head_len - 3] == '\n' &&
                f->head[f->head_len - 2] == '\r' && f->head[f->head_len - 1] == '\n')
                {
                f->head[f->head_len] = 0;
                parse_head(f);
                if (f->state >= 0)
                    return;
                f->in_body = 1;
                if (f->content_length == 0)
                    f->state = PH_DONE;
                }
            }
        else
            {
            long k = (long)n;
            if (f->content_length >= 0 && k > f->content_length - f->body_len)
                k = f->content_length - f->body_len;
            if (k > f->body_max - f->body_len)
                {
                fail(f, PH_E_TOO_BIG);
                return;
                }
            memcpy(f->body + f->body_len, p, (size_t)k);
            f->body_len += k;
            p += k;
            n -= (size_t)k;
            if (f->content_length >= 0 && f->body_len >= f->content_length)
                f->state = PH_DONE;
            }
        }
}

/* The whole answer came, or the server ended it */
static int finish(ph_fetch *f)
{
    if (f->in_body && (f->content_length < 0 || f->body_len >= f->content_length))
        {
        f->state = PH_DONE;
        return PH_DONE;
        }
    return fail(f, PH_E_CLOSED);
}

void ph_start(ph_fetch *f, const char *host, const char *path, const char *agent,
              unsigned long days, unsigned long secs,
              const unsigned char *seed, int seed_len,
              unsigned char *body, long body_max)
{
    br_ssl_engine_context *eng = &f->sc.eng;
    int anchors;
    f->state = -1;
    f->error = 0;
    f->req_len = 0;
    f->req_sent = 0;
    f->head_len = 0;
    f->in_body = 0;
    f->status = 0;
    f->content_length = -1;
    f->body = body;
    f->body_len = 0;
    f->body_max = body_max;

    anchors = ph_anchors_init(f->anchors, PH_ANCHORS);
    br_ssl_client_zero(&f->sc);
    br_ssl_engine_set_versions(eng, BR_TLS12, BR_TLS12);
    br_ssl_engine_set_suites(eng, ph_suites, sizeof(ph_suites) / sizeof(ph_suites[0]));
    br_ssl_engine_set_hash(eng, br_sha256_ID, &br_sha256_vtable);
    br_ssl_engine_set_hash(eng, br_sha384_ID, &br_sha384_vtable);
    br_ssl_engine_set_prf_sha256(eng, &br_tls12_sha256_prf);
    br_ssl_engine_set_prf_sha384(eng, &br_tls12_sha384_prf);
    br_ssl_engine_set_ec(eng, &br_ec_all_m31);
    br_ssl_engine_set_ecdsa(eng, &br_ecdsa_i31_vrfy_asn1);
    br_ssl_engine_set_chacha20(eng, &br_chacha20_ct_run);
    br_ssl_engine_set_poly1305(eng, &br_poly1305_ctmul32_run);
    br_ssl_engine_set_chapol(eng, &br_sslrec_in_chapol_vtable, &br_sslrec_out_chapol_vtable);
    br_ssl_engine_set_aes_ctr(eng, &br_aes_ct_ctr_vtable);
    br_ssl_engine_set_ghash(eng, &br_ghash_ctmul32);
    br_ssl_engine_set_gcm(eng, &br_sslrec_in_gcm_vtable, &br_sslrec_out_gcm_vtable);

    br_x509_minimal_init(&f->xc, &br_sha256_vtable, f->anchors, (size_t)anchors);
    br_x509_minimal_set_hash(&f->xc, br_sha256_ID, &br_sha256_vtable);
    br_x509_minimal_set_hash(&f->xc, br_sha384_ID, &br_sha384_vtable);
    br_x509_minimal_set_ecdsa(&f->xc, &br_ec_all_m31, &br_ecdsa_i31_vrfy_asn1);
    br_x509_minimal_set_rsa(&f->xc, &br_rsa_i31_pkcs1_vrfy);
    br_x509_minimal_set_time(&f->xc, (uint32_t)days, (uint32_t)secs);
    br_ssl_engine_set_x509(eng, &f->xc.vtable);

    br_ssl_engine_set_buffer(eng, f->iobuf, sizeof(f->iobuf), 0);
    br_ssl_engine_inject_entropy(eng, seed, (size_t)seed_len);

    /* HTTP/1.0: no chunked answers, and the server closes when it is done */
    cat(f->request, &f->req_len, sizeof(f->request), "GET ");
    cat(f->request, &f->req_len, sizeof(f->request), path);
    cat(f->request, &f->req_len, sizeof(f->request), " HTTP/1.0\r\nHost: ");
    cat(f->request, &f->req_len, sizeof(f->request), host);
    cat(f->request, &f->req_len, sizeof(f->request), "\r\nUser-Agent: ");
    cat(f->request, &f->req_len, sizeof(f->request), agent);
    cat(f->request, &f->req_len, sizeof(f->request), "\r\nAccept: application/json\r\nConnection: close\r\n\r\n");

    if (!br_ssl_client_reset(&f->sc, host, 0))
        fail(f, br_ssl_engine_last_error(eng));
}

int ph_next(ph_fetch *f, unsigned char **buf, size_t *len)
{
    br_ssl_engine_context *eng = &f->sc.eng;
    for (;;)
        {
        unsigned st;
        if (f->state >= 0)
            return f->state;
        st = br_ssl_engine_current_state(eng);
        if (st == BR_SSL_CLOSED)
            {
            int err = br_ssl_engine_last_error(eng);
            if (err != BR_ERR_OK)
                return fail(f, err);
            return finish(f);
            }
        if (st & BR_SSL_SENDREC)
            {
            *buf = br_ssl_engine_sendrec_buf(eng, len);
            return PH_WANT_SEND;
            }
        if (st & BR_SSL_RECVAPP)
            {
            size_t n;
            unsigned char *p = br_ssl_engine_recvapp_buf(eng, &n);
            take(f, p, n);
            br_ssl_engine_recvapp_ack(eng, n);
            continue;
            }
        if ((st & BR_SSL_SENDAPP) && f->req_sent < f->req_len)
            {
            size_t n, k;
            unsigned char *p = br_ssl_engine_sendapp_buf(eng, &n);
            k = (size_t)(f->req_len - f->req_sent);
            if (k > n)
                k = n;
            memcpy(p, f->request + f->req_sent, k);
            br_ssl_engine_sendapp_ack(eng, k);
            f->req_sent += (int)k;
            if (f->req_sent == f->req_len)
                br_ssl_engine_flush(eng, 0);
            continue;
            }
        if (st & BR_SSL_RECVREC)
            {
            *buf = br_ssl_engine_recvrec_buf(eng, len);
            return PH_WANT_RECV;
            }
        return fail(f, BR_ERR_BAD_STATE);
        }
}

void ph_sent(ph_fetch *f, size_t n)
{
    if (f->state < 0)
        br_ssl_engine_sendrec_ack(&f->sc.eng, n);
}

void ph_received(ph_fetch *f, size_t n)
{
    if (f->state >= 0)
        return;
    if (n == 0)
        {
        /* The socket closed without TLS's own goodbye: fine once the answer is whole */
        finish(f);
        return;
        }
    br_ssl_engine_recvrec_ack(&f->sc.eng, n);
}

int ph_error(const ph_fetch *f)
{
    return f->error;
}

int ph_status(const ph_fetch *f)
{
    return f->status;
}
