/* pulcore.c
 * Pulina's IRC client core, see pulcore.h. The rules follow pulina-app
 * (github.com/pulinairc/pulina-app, a fork of Lobby): ui/lib.js for grouping,
 * reactions, replies, emoticons, nick colours and the event summaries,
 * core/src/net.rs for the session (stand-in nicks, taking the wanted nick back)
 * and core/src/irc.rs for decoding and splitting long messages.
 */

#include "pulcore.h"
#include "emoji_tab.h"

#define PU_CAP_CHANNEL 500
#define PU_CAP_OTHER 200
#define PU_KEEPALIVE_TICKS 8        /* 2 min of silence: ask the server */
#define PU_DEAD_TICKS 20            /* 5 min: the link is gone */
#define PU_JOIN_WAIT_TICKS 2        /* waiting for Q's hidden host before joining */
#define PU_NICK_MAX 15              /* QuakeNet */
#define PU_PARTS_MAX 4              /* pieces one long message may become */
#define PU_NAMES_SHOWN 3
#define PU_QUIT_REASON 120
#define PU_GUESS_USERHOST 63        /* until our own JOIN tells the real length */
#define PU_COMPLETE_MAX 64
#define PU_QBOT "Q@CServe.quakenet.org"
/* Line ids grow in steps, starting high: history can go before and between lines
 * without changing their ids (find_id needs them in order) */
#define PU_ID_BASE (1UL << 30)
#define PU_ID_STEP 1024UL
#define PU_SAME_LINE 120            /* backlog.rs SAME_LINE_MS: the log knows minutes only */
#define PU_UNIX_2000 946684800UL    /* 1.1.2000 in Unix seconds */

#define ALLOC(st, n) ((st)->host.alloc((st)->host.ctx, (n)))
#define FREE(st, p) ((st)->host.free((st)->host.ctx, (p)))

/* ===========================================================================
 * Small helpers (no C library on the phone)
 * =========================================================================== */

static int slen(const char *s)
{
    int n = 0;
    while (s[n])
        n++;
    return n;
}

static void scopyn(char *d, const char *s, int n, int max)
{
    int i;
    if (n > max - 1)
        n = max - 1;
    for (i = 0; i < n && s[i]; i++)
        d[i] = s[i];
    d[i] = 0;
}

static void scopy(char *d, const char *s, int max)
{
    scopyn(d, s, max, max);
}

static void mmove(void *dst, const void *src, int n)
{
    char *d = (char *)dst;
    const char *s = (const char *)src;
    if (d < s)
        while (n-- > 0)
            *d++ = *s++;
    else
        {
        d += n;
        s += n;
        while (n-- > 0)
            *--d = *--s;
        }
}

/* IRC case: QuakeNet uses rfc1459, where [ ] \ ~ are the capitals of { } | ^ */
static int ilow(int c)
{
    if (c >= 'A' && c <= 'Z')
        return c + 32;
    if (c == '[')
        return '{';
    if (c == ']')
        return '}';
    if (c == '\\')
        return '|';
    if (c == '~')
        return '^';
    return c;
}

static int same(const char *a, const char *b)
{
    while (*a && *b && ilow((unsigned char)*a) == ilow((unsigned char)*b))
        {
        a++;
        b++;
        }
    return *a == 0 && *b == 0;
}

static int icmp(const char *a, const char *b)
{
    while (*a && *b && ilow((unsigned char)*a) == ilow((unsigned char)*b))
        {
        a++;
        b++;
        }
    return ilow((unsigned char)*a) - ilow((unsigned char)*b);
}

static int eq(const char *a, const char *b)
{
    while (*a && *a == *b)
        {
        a++;
        b++;
        }
    return *a == *b;
}

static int ieq_prefix(const char *s, const char *prefix)
{
    while (*prefix && ilow((unsigned char)*s) == ilow((unsigned char)*prefix))
        {
        s++;
        prefix++;
        }
    return *prefix == 0;
}

static int is_channel(const char *s)
{
    return *s == '#' || *s == '&' || *s == '+' || *s == '!';
}

static int has_char(const char *set, int c)
{
    while (*set)
        if (*set++ == c)
            return 1;
    return 0;
}

static int num_str(char *out, long v)
{
    char tmp[12];
    int n = 0, i = 0;
    if (v < 0)
        {
        out[i++] = '-';
        v = -v;
        }
    do
        {
        tmp[n++] = (char)('0' + v % 10);
        v /= 10;
        }
    while (v && n < 11);
    while (n)
        out[i++] = tmp[--n];
    out[i] = 0;
    return i;
}

static long str_num(const char *s)
{
    long v = 0;
    while (*s >= '0' && *s <= '9')
        v = v * 10 + (*s++ - '0');
    return v;
}

/* Letters of the Latin-1 range, lower case */
static int clow(int c)
{
    if (c < 0x80)
        return ilow(c);
    if (c >= 0xC0 && c <= 0xDE && c != 0xD7)
        return c + 32;
    return c;
}

/* \p{L}, \p{N} and _ as far as it matters here: what a nick may not touch */
static int is_word(int c)
{
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')
        return 1;
    if (c < 0xC0)
        return c == 0xAA || c == 0xB5 || c == 0xBA;
    if (c == 0xD7 || c == 0xF7 || PU_IS_EMOJI(c))
        return 0;
    if (c >= 0x2000 && c < 0x2C00)
        return 0;
    if (c >= 0x3000 && c < 0x3040)
        return 0;
    return 1;
}

/* ===========================================================================
 * Text: UTF-8 (CP1252 for old clients), mIRC formatting, emoji
 * =========================================================================== */

static const unsigned short pu_cp1252[32] =
    {
    0x20AC, 0xFFFD, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
    0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0xFFFD, 0x017D, 0xFFFD,
    0xFFFD, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
    0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0xFFFD, 0x017E, 0x0178
    };

int pu_emoji_count(void)
{
    return PU_EMOJI_COUNT;
}

const char *pu_emoji_fallback(int n)
{
    if (n < 0 || n >= PU_EMOJI_COUNT)
        n = 0;
    return pu_emoji_text[n];
}

static int emoji_index(unsigned long cp)
{
    int lo = 0, hi = PU_EMOJI_SORTED - 1;
    while (lo <= hi)
        {
        int mid = (lo + hi) / 2;
        unsigned long c = pu_emoji_cp[pu_emoji_by_cp[mid]];
        if (c == cp)
            return pu_emoji_by_cp[mid];
        if (c < cp)
            lo = mid + 1;
        else
            hi = mid - 1;
        }
    return -1;
}

static int is_pictograph(unsigned long c)
{
    return (c >= 0x1F000 && c <= 0x1FAFF) || (c >= 0x2600 && c <= 0x27BF) ||
           (c >= 0x2300 && c <= 0x23FF) || (c >= 0x2B00 && c <= 0x2BFF);
}

static int utf8_valid(const unsigned char *s, int n)
{
    int i = 0, k, need;
    while (i < n)
        {
        unsigned char c = s[i];
        if (c < 0x80)
            {
            i++;
            continue;
            }
        if (c >= 0xC2 && c <= 0xDF)
            need = 1;
        else if (c >= 0xE0 && c <= 0xEF)
            need = 2;
        else if (c >= 0xF0 && c <= 0xF4)
            need = 3;
        else
            return 0;
        if (i + need >= n)
            return 0;
        for (k = 1; k <= need; k++)
            if ((s[i + k] & 0xC0) != 0x80)
                return 0;
        i += need + 1;
        }
    return 1;
}

static unsigned long next_cp(const unsigned char *s, int *pi, int utf8)
{
    int i = *pi;
    unsigned long c = s[i];
    if (!utf8 || c < 0x80)
        {
        *pi = i + 1;
        if (!utf8 && c >= 0x80 && c < 0xA0)
            return pu_cp1252[c - 0x80];
        return c;
        }
    if (c < 0xE0)
        {
        *pi = i + 2;
        return ((c & 0x1F) << 6) | (s[i + 1] & 0x3F);
        }
    if (c < 0xF0)
        {
        *pi = i + 3;
        return ((c & 0x0F) << 12) | ((unsigned long)(s[i + 1] & 0x3F) << 6) | (s[i + 2] & 0x3F);
        }
    *pi = i + 4;
    return ((c & 0x07) << 18) | ((unsigned long)(s[i + 1] & 0x3F) << 12) |
           ((unsigned long)(s[i + 2] & 0x3F) << 6) | (s[i + 3] & 0x3F);
}

/* \x03 colours: up to two digits, then ",bg" only after a foreground (lib.js FORMATTING) */
static void skip_colour(const unsigned char *s, int n, int *pi)
{
    int i = *pi, k;
    for (k = 0; k < 2 && i < n && s[i] >= '0' && s[i] <= '9'; k++)
        i++;
    if (k > 0 && i + 1 < n && s[i] == ',' && s[i + 1] >= '0' && s[i + 1] <= '9')
        {
        i++;
        for (k = 0; k < 2 && i < n && s[i] >= '0' && s[i] <= '9'; k++)
            i++;
        }
    *pi = i;
}

int pu_decode(const char *src, int n, pu_ch *out, int max)
{
    const unsigned char *s = (const unsigned char *)src;
    int utf8 = utf8_valid(s, n), i = 0, o = 0, joined = 0, j, idx;
    unsigned long c, c2;
    while (i < n && o < max)
        {
        c = next_cp(s, &i, utf8);
        if (c == 3)
            {
            skip_colour(s, n, &i);
            continue;
            }
        if (c < 0x20 || c == 0x7F)
            {
            if (c == 9)
                out[o++] = ' ';
            continue;       /* bold, italics, reset, CTCP marks ... */
            }
        if (c == 0xFE0F || c == 0xFE0E || c == 0x20E3 || (c >= 0x1F3FB && c <= 0x1F3FF))
            continue;       /* presentation selectors, keycaps, skin tones */
        if (c == 0x200D)
            {
            joined = 1;     /* a ZWJ sequence shows as its first emoji */
            continue;
            }
        if (joined)
            {
            joined = 0;
            if (is_pictograph(c))
                continue;
            }
        if (c >= 0x1F1E6 && c <= 0x1F1FF)
            {
            idx = -1;
            j = i;
            if (j < n)
                {
                c2 = next_cp(s, &j, utf8);
                if (c2 >= 0x1F1E6 && c2 <= 0x1F1FF)
                    {
                    i = j;
                    idx = emoji_index(0x110000UL + 26 * (c - 0x1F1E6) + (c2 - 0x1F1E6));
                    }
                }
            out[o++] = (pu_ch)(PU_EMOJI + (idx > 0 ? idx : 0));
            continue;
            }
        idx = emoji_index(c);
        if (idx > 0)
            out[o++] = (pu_ch)(PU_EMOJI + idx);
        else if (c >= 0x10000)
            out[o++] = (pu_ch)(is_pictograph(c) ? PU_EMOJI : 0xFFFD);
        else if (PU_IS_EMOJI(c) || (c >= 0xD800 && c < 0xE000))
            out[o++] = 0xFFFD;
        else
            out[o++] = (pu_ch)c;
        }
    return o;
}

static int put8(char *out, int o, int max, unsigned long c)
{
    int need = c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
    if (o + need > max)
        return -1;
    switch (need)
        {
    case 1:
        out[o] = (char)c;
        break;
    case 2:
        out[o] = (char)(0xC0 | (c >> 6));
        out[o + 1] = (char)(0x80 | (c & 0x3F));
        break;
    case 3:
        out[o] = (char)(0xE0 | (c >> 12));
        out[o + 1] = (char)(0x80 | ((c >> 6) & 0x3F));
        out[o + 2] = (char)(0x80 | (c & 0x3F));
        break;
    default:
        out[o] = (char)(0xF0 | (c >> 18));
        out[o + 1] = (char)(0x80 | ((c >> 12) & 0x3F));
        out[o + 2] = (char)(0x80 | ((c >> 6) & 0x3F));
        out[o + 3] = (char)(0x80 | (c & 0x3F));
        break;
        }
    return o + need;
}

int pu_encode(const pu_ch *s, int n, char *out, int max)
{
    int i, o = 0, r, idx;
    unsigned long c;
    max--;      /* room for the NUL */
    for (i = 0; i < n; i++)
        {
        c = s[i];
        if (PU_IS_EMOJI(c))
            {
            idx = (int)(c - PU_EMOJI);
            if (idx <= 0 || idx >= PU_EMOJI_COUNT)
                continue;
            c = pu_emoji_cp[idx];
            if (c >= 0x110000UL)
                {
                c -= 0x110000UL;
                if (o + 8 > max)
                    break;
                o = put8(out, o, max, 0x1F1E6 + c / 26);
                o = put8(out, o, max, 0x1F1E6 + c % 26);
                continue;
                }
            r = put8(out, o, max, c);
            if (r < 0)
                break;
            o = r;
            if (pu_emoji_vs[idx])
                {
                r = put8(out, o, max, 0xFE0F);
                if (r < 0)
                    break;
                o = r;
                }
            continue;
            }
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < n && s[i + 1] >= 0xDC00 && s[i + 1] < 0xE000)
            {
            c = 0x10000UL + ((c - 0xD800) << 10) + (s[i + 1] - 0xDC00);
            i++;
            }
        else if (c >= 0xD800 && c < 0xE000)
            continue;
        if (c == 0x2029 || c == 0x2028 || c == '\n' || c == '\r')
            c = ' ';
        if (c < 0x20)
            continue;
        r = put8(out, o, max, c);
        if (r < 0)
            break;
        o = r;
        }
    out[o] = 0;
    return o;
}

int pu_emoticons(pu_ch *s, int len)
{
    int i = 0, j, k, t, m;
    while (i < len)
        {
        if (s[i] == ' ')
            {
            i++;
            continue;
            }
        j = i;
        while (j < len && s[j] != ' ')
            j++;
        if (j - i >= 2 && j - i <= 3)
            {
            for (t = 0; t < PU_EMOTICON_COUNT; t++)
                {
                const char *tok = pu_emoticon_tok[t];
                for (k = 0; k < j - i && tok[k] && s[i + k] == (unsigned char)tok[k]; k++)
                    ;
                if (k == j - i && tok[k] == 0)
                    break;
                }
            if (t < PU_EMOTICON_COUNT)
                {
                s[i] = (pu_ch)(PU_EMOJI + pu_emoticon_emoji[t]);
                m = j - i - 1;
                for (k = i + 1; k + m < len; k++)
                    s[k] = s[k + m];
                len -= m;
                j = i + 1;
                }
            }
        i = j;
        }
    return len;
}

int pu_mentions(const pu_ch *t, int len, const char *nick)
{
    int nl = slen(nick), i, k;
    if (nl == 0)
        return 0;
    for (i = 0; i + nl <= len; i++)
        {
        if (i > 0 && is_word(t[i - 1]))
            continue;
        for (k = 0; k < nl; k++)
            if (clow(t[i + k]) != clow((unsigned char)nick[k]))
                break;
        if (k < nl)
            continue;
        if (i + nl < len && is_word(t[i + nl]))
            continue;
        return 1;
        }
    return 0;
}

/* The "nick" of "nick: ..." or "nick, ...": its length, or 0 */
static int nick_part(const pu_ch *t, int len, char *nick)
{
    int i = 0, k;
    while (i < len && t[i] != ':' && t[i] != ',')
        {
        if (t[i] <= ' ' || t[i] >= 0x80)
            return 0;
        i++;
        }
    if (i == 0 || i >= len || i >= PU_NICK)
        return 0;
    if (nick)
        {
        for (k = 0; k < i; k++)
            nick[k] = (char)t[k];
        nick[i] = 0;
        }
    return i;
}

/* lib.js REACTION_RE: nick, ":" or ",", then nothing but emoji */
int pu_parse_reaction(const pu_ch *t, int len, char *nick, pu_ch *emoji)
{
    int i = nick_part(t, len, nick), n = 0;
    pu_ch first = 0;
    if (!i)
        return 0;
    i++;
    while (i < len && t[i] == ' ')
        i++;
    while (i < len && PU_IS_EMOJI(t[i]))
        {
        if (!n)
            first = t[i];
        n++;
        i++;
        }
    while (i < len && t[i] == ' ')
        i++;
    if (!n || i != len)
        return 0;
    if (emoji)
        *emoji = first;
    return 1;
}

/* lib.js ADDRESS_RE: nick, ":" or ",", at least one space, then the text */
int pu_parse_address(const pu_ch *t, int len, char *nick)
{
    int i = nick_part(t, len, nick), k;
    if (!i)
        return 0;
    k = i + 1;
    if (k >= len || t[k] != ' ')
        return 0;
    while (k < len && t[k] == ' ')
        k++;
    return k < len ? k : 0;
}

/* ===========================================================================
 * Text being built (info lines, summaries)
 * =========================================================================== */

typedef struct tb
    {
    pu_ch *s;
    int n, max;
    } tb;

static void tb_utf8(tb *t, const char *s)
{
    t->n += pu_decode(s, slen(s), t->s + t->n, t->max - t->n);
}

static void tb_ch(tb *t, const pu_ch *s, int n)
{
    while (n-- > 0 && t->n < t->max)
        t->s[t->n++] = *s++;
}

static void tb_ch1(tb *t, int c)
{
    if (t->n < t->max)
        t->s[t->n++] = (pu_ch)c;
}

static void tb_num(tb *t, long v)
{
    char tmp[16];
    num_str(tmp, v);
    tb_utf8(t, tmp);
}

/* "%1", "%2", "%3" in f stand for a, b, c; each part is decoded on its own */
static int fmt(pu_ch *out, int max, const char *f, const char *a, const char *b, const char *c)
{
    tb t;
    int start = 0, i = 0;
    char piece[200];
    t.s = out;
    t.n = 0;
    t.max = max;
    for (;;)
        {
        if (f[i] == 0 || (f[i] == '%' && f[i + 1] >= '1' && f[i + 1] <= '3'))
            {
            scopyn(piece, f + start, i - start, sizeof(piece));
            tb_utf8(&t, piece);
            if (f[i] == 0)
                break;
            tb_utf8(&t, f[i + 1] == '1' ? (a ? a : "") : f[i + 1] == '2' ? (b ? b : "") : (c ? c : ""));
            i += 2;
            start = i;
            }
        else
            i++;
        }
    return t.n;
}

/* ===========================================================================
 * Buffers, lines, members
 * =========================================================================== */

static pu_buf *buf_new(pu_state *st, int kind, const char *name)
{
    pu_buf *b;
    if (st->nbufs >= PU_BUFS)
        return 0;
    b = (pu_buf *)ALLOC(st, sizeof(pu_buf));
    if (!b)
        return 0;
    b->kind = kind;
    scopy(b->name, name, PU_NICK);
    b->cap = kind == PU_BUF_CHANNEL ? PU_CAP_CHANNEL : PU_CAP_OTHER;
    b->lines = (pu_line **)ALLOC(st, b->cap * sizeof(pu_line *));
    if (!b->lines)
        {
        FREE(st, b);
        return 0;
        }
    st->bufs[st->nbufs++] = b;
    st->changed |= PU_CH_BUFS;
    return b;
}

static void buf_free(pu_state *st, pu_buf *b)
{
    int i;
    for (i = 0; i < b->nlines; i++)
        FREE(st, b->lines[i]);
    FREE(st, b->lines);
    if (b->topic)
        FREE(st, b->topic);
    if (b->members)
        FREE(st, b->members);
    FREE(st, b);
}

int pu_find_buf(const pu_state *st, const char *name)
{
    int i;
    for (i = 0; i < st->nbufs; i++)
        if (st->bufs[i]->kind != PU_BUF_HILITES && same(st->bufs[i]->name, name))
            return i;
    return -1;
}

static unsigned long newest_id(const pu_buf *b)
{
    return b->nlines ? b->lines[b->nlines - 1]->id : 0;
}

static int visible(const pu_state *st, int bi)
{
    return bi == st->active && st->foreground;
}

static pu_line *line_add(pu_state *st, int bi, int kind, const char *nick,
                         const pu_ch *text, int len, int flags)
{
    pu_buf *b = st->bufs[bi];
    pu_line *l;
    if (len > PU_TEXT)
        len = PU_TEXT;
    if (len < 0)
        len = 0;
    l = (pu_line *)ALLOC(st, sizeof(pu_line) + len * sizeof(pu_ch));
    if (!l)
        return 0;
    l->id = (st->next_id += PU_ID_STEP);   /* room between lines for history */
    l->ts = st->now;
    l->kind = (unsigned char)kind;
    l->flags = (unsigned char)flags;
    scopy(l->nick, nick ? nick : "", PU_NICK);
    if (len)
        mmove(l->text, text, len * (int)sizeof(pu_ch));
    l->len = len;
    if (b->nlines >= b->cap)
        {
        FREE(st, b->lines[0]);
        mmove(b->lines, b->lines + 1, (b->nlines - 1) * (int)sizeof(pu_line *));
        b->nlines--;
        }
    b->lines[b->nlines++] = l;
    if (visible(st, bi))
        b->read_upto = l->id;
    else if (PU_IS_CHAT(kind) && !(flags & PU_F_OWN))
        {
        b->unread++;
        if ((flags & PU_F_HILITE) || b->kind == PU_BUF_QUERY)
            b->hilites++;
        }
    st->changed |= PU_CH_LINES;
    st->dirty_bufs |= 1UL << bi;
    return l;
}

/* Where info lines go: the open buffer, but never Highlightit */
static int info_buf(const pu_state *st)
{
    return st->bufs[st->active]->kind == PU_BUF_HILITES ? 0 : st->active;
}

static void info(pu_state *st, int bi, int kind, const char *f, const char *a, const char *b, const char *c)
{
    int n = fmt(st->info_ch, PU_TEXT, f, a, b, c);
    if (bi < 0)
        bi = info_buf(st);
    line_add(st, bi, kind, "", st->info_ch, n, 0);
}

static int member_find(const pu_buf *b, const char *nick)
{
    int i;
    for (i = 0; i < b->nmembers; i++)
        if (same(b->members[i].nick, nick))
            return i;
    return -1;
}

static void member_add(pu_state *st, pu_buf *b, const char *nick, char mode)
{
    int i = member_find(b, nick);
    if (i >= 0)
        {
        if (mode)
            b->members[i].mode = mode;
        return;
        }
    if (b->nmembers >= b->capmembers)
        {
        int cap = b->capmembers ? b->capmembers * 2 : 64;
        pu_member *m = (pu_member *)ALLOC(st, cap * sizeof(pu_member));
        if (!m)
            return;
        if (b->nmembers)
            mmove(m, b->members, b->nmembers * (int)sizeof(pu_member));
        if (b->members)
            FREE(st, b->members);
        b->members = m;
        b->capmembers = cap;
        }
    scopy(b->members[b->nmembers].nick, nick, PU_NICK);
    b->members[b->nmembers].mode = mode;
    b->nmembers++;
    st->changed |= PU_CH_MEMBERS;
}

static void member_del(pu_state *st, pu_buf *b, int i)
{
    mmove(&b->members[i], &b->members[i + 1], (b->nmembers - i - 1) * (int)sizeof(pu_member));
    b->nmembers--;
    st->changed |= PU_CH_MEMBERS;
}

static void set_topic(pu_state *st, pu_buf *b, const char *text)
{
    int n = pu_decode(text, slen(text), st->info_ch, PU_TEXT);
    if (b->topic)
        FREE(st, b->topic);
    b->topic = 0;
    b->topic_len = 0;
    if (n > 0)
        {
        b->topic = (pu_ch *)ALLOC(st, n * sizeof(pu_ch));
        if (b->topic)
            {
            mmove(b->topic, st->info_ch, n * (int)sizeof(pu_ch));
            b->topic_len = n;
            }
        }
    st->changed |= PU_CH_TOPIC;
}

static int ignored(const pu_state *st, const char *nick)
{
    int i;
    for (i = 0; i < st->nignores; i++)
        if (same(st->ignores[i], nick))
            return 1;
    return 0;
}

/* lib.js lastByNick: the newest chat line from that nick among lines[0..n) */
static int last_by_nick_in(pu_line *const *lines, int n, const char *nick)
{
    int i;
    for (i = n - 1; i >= 0; i--)
        if (PU_IS_CHAT(lines[i]->kind) && same(lines[i]->nick, nick))
            return i;
    return -1;
}

static int last_by_nick(const pu_buf *b, const char *nick)
{
    return last_by_nick_in(b->lines, b->nlines, nick);
}

static int find_id(const pu_buf *b, unsigned long id)
{
    int lo = 0, hi = b->nlines - 1;
    while (lo <= hi)
        {
        int mid = (lo + hi) / 2;
        unsigned long m = b->lines[mid]->id;
        if (m == id)
            return mid;
        if (m < id)
            lo = mid + 1;
        else
            hi = mid - 1;
        }
    return -1;
}

static void react_line(pu_line *l, pu_ch emoji, int mine)
{
    int i;
    for (i = 0; i < l->nreact; i++)
        if (l->react[i].emoji == emoji)
            break;
    if (i == l->nreact)
        {
        if (l->nreact >= PU_REACTS)
            return;
        l->react[i].emoji = emoji;
        l->react[i].count = 0;
        l->react[i].mine = 0;
        l->nreact++;
        }
    if (l->react[i].count < 255)
        l->react[i].count++;
    if (mine)
        l->react[i].mine = 1;
}

static void add_reaction(pu_state *st, int bi, int li, pu_ch emoji, int mine)
{
    react_line(st->bufs[bi]->lines[li], emoji, mine);
    st->changed |= PU_CH_LINES;
    st->dirty_bufs |= 1UL << bi;
}

/* Which of lines[0..n) a "nick: text" said at `now` answers (app.js + lib.js
 * replyTarget): their latest, unless that went to someone else and they said
 * something to this speaker in the window */
static unsigned long quote_in(pu_line *const *lines, int n, const char *speaker,
                              const pu_ch *text, int len, pu_time now)
{
    char them[PU_NICK], to[PU_NICK], to2[PU_NICK];
    int last, i;
    const pu_line *l;
    if (!pu_parse_address(text, len, them))
        return 0;
    last = last_by_nick_in(lines, n, them);
    if (last < 0)
        return 0;
    l = lines[last];
    if (pu_parse_address(l->text, l->len, to) && !same(to, speaker))
        {
        for (i = last - 1; i >= 0; i--)
            {
            const pu_line *c = lines[i];
            if (now - c->ts >= PU_REPLY_WINDOW)
                break;
            if (PU_IS_CHAT(c->kind) && same(c->nick, them) &&
                pu_parse_address(c->text, c->len, to2) && same(to2, speaker))
                {
                last = i;
                break;
                }
            }
        }
    l = lines[last];
    if (now - l->ts >= PU_REPLY_WINDOW)
        return 0;
    return l->id;
}

/* The same for a line said here or arriving now; our own replies remember the line
 * picked with Vastaa */
static unsigned long reply_quote(pu_state *st, const pu_buf *b, const char *speaker,
                                 const pu_ch *text, int len, int own)
{
    char them[PU_NICK];
    int i;
    unsigned long hint = st->hint_id;
    if (own)
        st->hint_id = 0;
    if (own && hint && pu_parse_address(text, len, them))
        {
        i = find_id(b, hint);
        if (i >= 0 && same(b->lines[i]->nick, them))
            return hint;
        }
    return quote_in(b->lines, b->nlines, speaker, text, len, st->now);
}

/* A chat line, said here or arriving: reactions, highlights, replies (app.js appendLine) */
static void chat_line(pu_state *st, int bi, int kind, const char *nick, const pu_ch *text, int len, int own)
{
    pu_buf *b = st->bufs[bi];
    char target[PU_NICK];
    pu_ch emoji;
    unsigned long quote;
    int t, flags = own ? PU_F_OWN : 0;
    pu_line *l;
    if (!own && ignored(st, nick))
        return;
    if (kind == PU_MSG && pu_parse_reaction(text, len, target, &emoji))
        {
        t = -1;
        if (own && st->react_hint)
            {
            t = find_id(b, st->react_hint);
            if (t >= 0 && !same(b->lines[t]->nick, target))
                t = -1;
            }
        if (t < 0)
            t = last_by_nick(b, target);
        if (own)
            st->react_hint = 0;
        if (t >= 0)
            {
            add_reaction(st, bi, t, emoji, own);
            return;
            }
        }
    if (!own && b->kind == PU_BUF_CHANNEL &&
        (pu_mentions(text, len, st->me) || (st->wanted[0] && pu_mentions(text, len, st->wanted))))
        flags |= PU_F_HILITE;
    quote = kind == PU_MSG ? reply_quote(st, b, nick, text, len, own) : 0;
    l = line_add(st, bi, kind, nick, text, len, flags);
    if (!l)
        return;
    l->quote = quote;
    if (flags & PU_F_HILITE)
        {
        pu_line *copy = line_add(st, 1, kind, nick, text, len, PU_F_HILITE);
        if (copy)
            scopy(copy->where, b->name, PU_NICK);
        }
    if (!own && ((flags & PU_F_HILITE) || b->kind == PU_BUF_QUERY) && !visible(st, bi))
        {
        st->alert = 1;
        st->alert_buf = bi;
        }
}

static void event_line(pu_state *st, int bi, int kind, const char *nick, const char *text)
{
    int n = text ? pu_decode(text, slen(text), st->line_ch, PU_TEXT) : 0;
    line_add(st, bi, kind, nick, st->line_ch, n, 0);
}

/* ===========================================================================
 * Sending
 * =========================================================================== */

static void o_str(pu_state *st, const char *s)
{
    while (*s && st->out_n < (int)sizeof(st->out) - 1)
        st->out[st->out_n++] = *s++;
}

static void o_mem(pu_state *st, const char *s, int n)
{
    while (n-- > 0 && st->out_n < (int)sizeof(st->out) - 1)
        st->out[st->out_n++] = *s++;
}

static void o_send(pu_state *st)
{
    st->out[st->out_n] = 0;
    if (st->host.send && st->out_n > 0)
        st->host.send(st->host.ctx, st->out, st->out_n);
    st->out_n = 0;
}

static void send2(pu_state *st, const char *a, const char *b)
{
    st->out_n = 0;
    o_str(st, a);
    if (b)
        o_str(st, b);
    o_send(st);
}

static void send4(pu_state *st, const char *a, const char *b, const char *c, const char *d)
{
    st->out_n = 0;
    o_str(st, a);
    o_str(st, b);
    o_str(st, c);
    if (d)
        o_str(st, d);
    o_send(st);
}

/* irc.rs split_text: pieces of at most max bytes, at a space in the later half if any */
static int split_at(const char *s, int n, int max)
{
    int cut, i;
    if (n <= max)
        return n;
    cut = max;
    while (cut > 0 && ((unsigned char)s[cut] & 0xC0) == 0x80)
        cut--;
    for (i = cut; i > max / 2; i--)
        if (s[i] == ' ')
            return i;
    return cut > 0 ? cut : max;
}

/* PRIVMSG (or a CTCP ACTION) in pieces, each shown here as our own line */
static void send_text(pu_state *st, int bi, const char *target, const char *utf, int n, int kind)
{
    int room, parts = 0, cut, shown;
    room = 510 - (1 + slen(st->me) + 1 + (st->userhost_len ? st->userhost_len : PU_GUESS_USERHOST)
                  + 9 + slen(target) + 2);
    if (kind == PU_ACTION)
        room -= 9;
    if (room < 40)
        room = 40;
    while (n > 0 && *utf == ' ')
        {
        utf++;
        n--;
        }
    while (n > 0 && parts < PU_PARTS_MAX)
        {
        cut = split_at(utf, n, room);
        st->out_n = 0;
        o_str(st, "PRIVMSG ");
        o_str(st, target);
        o_str(st, kind == PU_ACTION ? " :\001ACTION " : " :");
        o_mem(st, utf, cut);
        if (kind == PU_ACTION)
            o_str(st, "\001");
        o_send(st);
        if (bi >= 0)
            {
            shown = pu_decode(utf, cut, st->line_ch, PU_TEXT);
            chat_line(st, bi, kind, st->me, st->line_ch, shown, 1);
            }
        utf += cut;
        n -= cut;
        while (n > 0 && *utf == ' ')
            {
            utf++;
            n--;
            }
        parts++;
        }
}

static const char *target_of(const pu_state *st, int bi)
{
    const pu_buf *b = st->bufs[bi];
    if (b->kind == PU_BUF_HILITES || (b->kind == PU_BUF_CHANNEL && !b->joined))
        return 0;
    return b->name;
}

/* One word off the front of s (in place); returns it, s moves past it */
static char *word(char **s)
{
    char *w, *p = *s;
    while (*p == ' ')
        p++;
    w = p;
    while (*p && *p != ' ')
        p++;
    if (*p)
        *p++ = 0;
    while (*p == ' ')
        p++;
    *s = p;
    return w;
}

static int is_cmd(const char *name, const char *a, const char *b)
{
    return same(name, a) || (b && same(name, b));
}

static void send_mode_nicks(pu_state *st, const char *chan, const char *mode, char *args)
{
    /* "+o" for every nick listed, six at a time like ircu takes */
    char *nicks[6];
    int n = 0, i;
    char *w;
    while (*args && n < 6)
        {
        w = word(&args);
        if (*w)
            nicks[n++] = w;
        }
    if (!n)
        return;
    st->out_n = 0;
    o_str(st, "MODE ");
    o_str(st, chan);
    o_str(st, " ");
    o_mem(st, mode, 1);
    for (i = 0; i < n; i++)
        o_mem(st, mode + 1, 1);
    for (i = 0; i < n; i++)
        {
        o_str(st, " ");
        o_str(st, nicks[i]);
        }
    o_send(st);
}

static void ban_mask(char *out, int max, const char *who)
{
    if (has_char(who, '!') || has_char(who, '@'))
        scopy(out, who, max);
    else
        {
        scopy(out, who, max - 5);
        scopy(out + slen(out), "!*@*", 5);
        }
}

/* /commands; the text is already UTF-8 in st->tx_utf and starts after the "/" */
static int command(pu_state *st, int bi, char *s)
{
    char *name = word(&s), *arg;
    const char *chan = target_of(st, bi);
    char mask[PU_NICK * 3];
    int q;
    if (st->bufs[bi]->kind != PU_BUF_CHANNEL)
        chan = st->bufs[0]->joined ? st->bufs[0]->name : 0;

    if (is_cmd(name, "say", 0))
        {
        if (!st->registered)
            return PU_ERR_OFFLINE;
        if (!target_of(st, bi))
            return PU_ERR_NOTARGET;
        send_text(st, bi, target_of(st, bi), s, slen(s), PU_MSG);
        return PU_OK;
        }
    if (is_cmd(name, "names", 0))
        {
        st->ui_request = PU_UI_NAMES;
        return PU_OK;
        }
    if (is_cmd(name, "query", "q"))
        {
        arg = word(&s);
        if (!*arg)
            return PU_ERR_USAGE;
        q = pu_open_query(st, arg);
        if (q < 0)
            return PU_ERR_NOTARGET;
        st->open_request = q;
        if (*s && st->registered)
            send_text(st, q, st->bufs[q]->name, s, slen(s), PU_MSG);
        return PU_OK;
        }
    if (is_cmd(name, "wc", "close"))
        {
        if (bi < 2)
            return PU_ERR_NOTARGET;
        pu_close_buf(st, bi);
        return PU_OK;
        }
    if (is_cmd(name, "ignore", "unignore"))
        {
        int i;
        arg = word(&s);
        if (!*arg)
            return PU_ERR_USAGE;
        for (i = 0; i < st->nignores && !same(st->ignores[i], arg); i++)
            ;
        if (same(name, "ignore"))
            {
            if (i == st->nignores && st->nignores < 8)
                scopy(st->ignores[st->nignores++], arg, PU_NICK);
            info(st, -1, PU_INFO, "Et n\xc3\xa4" "e en\xc3\xa4\xc3\xa4 k\xc3\xa4ytt\xc3\xa4j\xc3\xa4n %1 viestej\xc3\xa4.", arg, 0, 0);
            }
        else
            {
            if (i < st->nignores)
                {
                mmove(st->ignores[i], st->ignores[i + 1], (st->nignores - i - 1) * PU_NICK);
                st->nignores--;
                }
            info(st, -1, PU_INFO, "%1 n\xc3\xa4kyy taas.", arg, 0, 0);
            }
        return PU_OK;
        }
    if (is_cmd(name, "clear", 0))
        {
        pu_buf *b = st->bufs[bi];
        int i;
        for (i = 0; i < b->nlines; i++)
            FREE(st, b->lines[i]);
        b->nlines = 0;
        st->changed |= PU_CH_LINES;
        st->dirty_bufs |= 1UL << bi;
        return PU_OK;
        }
    if (is_cmd(name, "topic", "t") && !*s)
        {
        pu_buf *b = st->bufs[bi]->kind == PU_BUF_CHANNEL ? st->bufs[bi] : st->bufs[0];
        tb t;
        t.s = st->info_ch;
        t.n = 0;
        t.max = PU_TEXT;
        if (b->topic_len)
            {
            tb_utf8(&t, "Aihe: ");
            tb_ch(&t, b->topic, b->topic_len);
            }
        else
            tb_utf8(&t, "Kanavalla ei ole aihetta.");
        line_add(st, info_buf(st), PU_INFO, "", st->info_ch, t.n, 0);
        return PU_OK;
        }
    if (is_cmd(name, "nick", 0))
        {
        arg = word(&s);
        if (!pu_valid_nick(arg))
            return PU_ERR_USAGE;
        if (!st->registered)
            {
            scopy(st->wanted, arg, PU_NICK);
            scopy(st->me, arg, PU_NICK);
            st->changed |= PU_CH_STATUS;
            }
        send2(st, "NICK ", arg);
        return PU_OK;
        }

    /* The rest go to the server */
    if (!st->registered)
        return PU_ERR_OFFLINE;
    if (is_cmd(name, "me", 0))
        {
        if (!target_of(st, bi))
            return PU_ERR_NOTARGET;
        send_text(st, bi, target_of(st, bi), s, slen(s), PU_ACTION);
        return PU_OK;
        }
    if (is_cmd(name, "msg", "m"))
        {
        arg = word(&s);
        if (!*arg || !*s)
            return PU_ERR_USAGE;
        if (has_char(arg, '@'))
            q = -1;     /* services like Q: no window, and no echo of a password */
        else if (is_channel(arg))
            q = pu_find_buf(st, arg);
        else
            q = pu_open_query(st, arg);
        send_text(st, q, arg, s, slen(s), PU_MSG);
        return PU_OK;
        }
    if (is_cmd(name, "notice", 0))
        {
        arg = word(&s);
        if (!*arg || !*s)
            return PU_ERR_USAGE;
        send4(st, "NOTICE ", arg, " :", s);
        if (!has_char(arg, '@'))
            info(st, -1, PU_INFO, "-> %1: %2", arg, s, 0);
        return PU_OK;
        }
    if (is_cmd(name, "join", "j"))
        {
        arg = word(&s);
        if (!*arg)
            return PU_ERR_USAGE;
        if (is_channel(arg))
            send4(st, "JOIN ", arg, *s ? " " : "", *s ? s : 0);
        else
            send4(st, "JOIN #", arg, *s ? " " : "", *s ? s : 0);
        return PU_OK;
        }
    if (is_cmd(name, "part", "leave"))
        {
        if (st->bufs[bi]->kind != PU_BUF_CHANNEL)
            return PU_ERR_NOTARGET;
        send4(st, "PART ", st->bufs[bi]->name, " :", *s ? s : "Pulina");
        return PU_OK;
        }
    if (is_cmd(name, "topic", "t"))
        {
        if (!chan)
            return PU_ERR_NOTARGET;
        send4(st, "TOPIC ", chan, " :", s);
        return PU_OK;
        }
    if (is_cmd(name, "whois", "wi"))
        {
        arg = word(&s);
        if (!*arg)
            {
            if (st->bufs[bi]->kind != PU_BUF_QUERY)
                return PU_ERR_USAGE;
            arg = st->bufs[bi]->name;
            }
        send2(st, "WHOIS ", arg);
        return PU_OK;
        }
    if (is_cmd(name, "away", 0))
        {
        if (*s)
            send2(st, "AWAY :", s);
        else
            send2(st, "AWAY", 0);
        return PU_OK;
        }
    if (is_cmd(name, "quit", 0))
        {
        pu_quit(st, *s ? s : 0);
        return PU_QUITTING;
        }
    if (is_cmd(name, "quote", "raw"))
        {
        if (!*s)
            return PU_ERR_USAGE;
        send2(st, s, 0);
        return PU_OK;
        }
    if (!chan)
        return PU_ERR_NOTARGET;
    if (is_cmd(name, "invite", 0))
        {
        arg = word(&s);
        if (!*arg)
            return PU_ERR_USAGE;
        send4(st, "INVITE ", arg, " ", chan);
        return PU_OK;
        }
    if (is_cmd(name, "kick", "k") || is_cmd(name, "kickban", "kb"))
        {
        int ban = is_cmd(name, "kickban", "kb");
        arg = word(&s);
        if (!*arg)
            return PU_ERR_USAGE;
        if (ban)
            {
            ban_mask(mask, sizeof(mask), arg);
            send4(st, "MODE ", chan, " +b ", mask);
            }
        st->out_n = 0;
        o_str(st, "KICK ");
        o_str(st, chan);
        o_str(st, " ");
        o_str(st, arg);
        o_str(st, " :");
        o_str(st, *s ? s : arg);
        o_send(st);
        return PU_OK;
        }
    if (is_cmd(name, "ban", "unban"))
        {
        arg = word(&s);
        if (!*arg)
            return PU_ERR_USAGE;
        ban_mask(mask, sizeof(mask), arg);
        send4(st, "MODE ", chan, same(name, "ban") ? " +b " : " -b ", mask);
        return PU_OK;
        }
    if (is_cmd(name, "bans", 0))
        {
        send4(st, "MODE ", chan, " +b", 0);
        return PU_OK;
        }
    if (is_cmd(name, "mode", 0))
        {
        if (!*s)
            send2(st, "MODE ", chan);
        else
            send4(st, "MODE ", chan, " ", s);
        return PU_OK;
        }
    if (is_cmd(name, "op", "deop") || is_cmd(name, "voice", "devoice"))
        {
        const char *mode = same(name, "op") ? "+o" : same(name, "deop") ? "-o" :
                           same(name, "voice") ? "+v" : "-v";
        if (!*s)
            return PU_ERR_USAGE;
        send_mode_nicks(st, chan, mode, s);
        return PU_OK;
        }

    /* Anything else as irssi does: the command and its arguments as they are */
    st->out_n = 0;
    for (arg = name; *arg; arg++)
        *arg = (char)(*arg >= 'a' && *arg <= 'z' ? *arg - 32 : *arg);
    o_str(st, name);
    if (*s)
        {
        o_str(st, " ");
        o_str(st, s);
        }
    o_send(st);
    return PU_OK;
}

static int say_one(pu_state *st, int bi, const pu_ch *text, int len)
{
    int i, n;
    for (i = 0; i < len && text[i] == ' '; i++)
        ;
    if (i == len)
        return PU_OK;
    n = pu_encode(text, len, st->tx_utf, sizeof(st->tx_utf));
    if (st->tx_utf[0] == '/' && st->tx_utf[1] != '/')
        return command(st, bi, st->tx_utf + 1);
    if (!st->registered)
        return PU_ERR_OFFLINE;
    if (!target_of(st, bi))
        return PU_ERR_NOTARGET;
    if (st->tx_utf[0] == '/')
        send_text(st, bi, target_of(st, bi), st->tx_utf + 1, n - 1, PU_MSG);
    else
        send_text(st, bi, target_of(st, bi), st->tx_utf, n, PU_MSG);
    return PU_OK;
}

int pu_say(pu_state *st, int bi, const pu_ch *text, int len)
{
    int start = 0, i, r = PU_OK, n;
    if (bi < 0 || bi >= st->nbufs)
        return PU_ERR_NOTARGET;
    if (len > PU_TEXT)
        len = PU_TEXT;
    mmove(st->tx_ch, text, len * (int)sizeof(pu_ch));
    n = pu_emoticons(st->tx_ch, len);
    /* Each line of a paste is a message of its own, as in irc.rs */
    for (i = 0; i <= n; i++)
        if (i == n || st->tx_ch[i] == 0x2029 || st->tx_ch[i] == 0x2028 || st->tx_ch[i] == '\n')
            {
            if (i > start)
                {
                r = say_one(st, bi, st->tx_ch + start, i - start);
                if (r != PU_OK)
                    break;
                }
            start = i + 1;
            }
    return r;
}

int pu_react_to(pu_state *st, int bi, int li, int emoji)
{
    const pu_line *l;
    int target = bi, n = 0;
    const char *nick;
    pu_ch text[PU_NICK + 4];
    if (bi < 0 || bi >= st->nbufs || li < 0 || li >= st->bufs[bi]->nlines)
        return PU_ERR_NOTARGET;
    if (!st->registered)
        return PU_ERR_OFFLINE;
    l = st->bufs[bi]->lines[li];
    if (!PU_IS_CHAT(l->kind) || !l->nick[0])
        return PU_ERR_NOTARGET;
    if (st->bufs[bi]->kind == PU_BUF_HILITES)
        target = pu_find_buf(st, l->where);
    else
        st->react_hint = l->id;
    if (target < 0 || !target_of(st, target))
        return PU_ERR_NOTARGET;
    for (nick = l->nick; *nick && n < PU_NICK; nick++)
        text[n++] = (unsigned char)*nick;
    text[n++] = ':';
    text[n++] = ' ';
    text[n++] = (pu_ch)(PU_EMOJI + emoji);
    n = pu_encode(text, n, st->tx_utf, sizeof(st->tx_utf));
    send_text(st, target, target_of(st, target), st->tx_utf, n, PU_MSG);
    return PU_OK;
}

void pu_reply_hint(pu_state *st, int bi, int li)
{
    st->hint_id = 0;
    if (bi >= 0 && bi < st->nbufs && li >= 0 && li < st->bufs[bi]->nlines &&
        st->bufs[bi]->kind != PU_BUF_HILITES)
        st->hint_id = st->bufs[bi]->lines[li]->id;
}

/* ===========================================================================
 * Setup and the session
 * =========================================================================== */

void pu_init(pu_state *st, const pu_host *host, const char *channel)
{
    st->host = *host;
    scopy(st->channel, channel, PU_NICK);
    st->open_request = -1;
    st->foreground = 1;
    st->next_id = PU_ID_BASE;
    buf_new(st, PU_BUF_CHANNEL, channel);
    buf_new(st, PU_BUF_HILITES, "Highlightit");
}

void pu_free(pu_state *st)
{
    while (st->nbufs > 0)
        buf_free(st, st->bufs[--st->nbufs]);
}

int pu_valid_nick(const char *nick)
{
    int i, c;
    for (i = 0; nick[i]; i++)
        {
        c = (unsigned char)nick[i];
        if ((c >= 'A' && c <= '}') || (i > 0 && ((c >= '0' && c <= '9') || c == '-')))
            continue;   /* A-Z [ \ ] ^ _ ` a-z { | } */
        return 0;
        }
    return i > 0 && i <= PU_NICK_MAX;
}

void pu_set_nick(pu_state *st, const char *nick)
{
    scopy(st->wanted, nick, PU_NICK);
    if (!st->registered)
        scopy(st->me, nick, PU_NICK);
    else
        send2(st, "NICK ", nick);
    st->changed |= PU_CH_STATUS;
}

void pu_connected(pu_state *st)
{
    st->registered = 0;
    st->nick_tries = 0;
    st->inlen = 0;
    st->overflow = 0;
    st->idle_ticks = 0;
    st->ping_sent = 0;
    st->quitting = 0;
    st->join_wait = 0;
    scopy(st->me, st->wanted, PU_NICK);
    send2(st, "NICK ", st->me);
    send2(st, "USER pulina 0 * :Pulina (Nokia 9500)", 0);
}

void pu_disconnected(pu_state *st, const pu_ch *why, int len)
{
    int i;
    tb t;
    if (st->registered)
        {
        t.s = st->info_ch;
        t.n = 0;
        t.max = PU_TEXT;
        tb_utf8(&t, "Yhteys katkesi");
        if (len > 0)
            {
            tb_utf8(&t, ": ");
            tb_ch(&t, why, len);
            }
        for (i = 0; i < st->nbufs; i++)
            if (st->bufs[i]->kind != PU_BUF_HILITES)
                line_add(st, i, PU_ERROR, "", st->info_ch, t.n, 0);
        }
    st->registered = 0;
    for (i = 0; i < st->nbufs; i++)
        {
        st->bufs[i]->joined = 0;
        st->bufs[i]->nmembers = 0;
        st->bufs[i]->names_fresh = 0;
        }
    st->changed |= PU_CH_STATUS | PU_CH_MEMBERS;
}

static void join_all(pu_state *st)
{
    int i;
    st->join_wait = 0;
    for (i = 0; i < st->nbufs; i++)
        if (st->bufs[i]->kind == PU_BUF_CHANNEL)
            send2(st, "JOIN ", st->bufs[i]->name);
}

int pu_tick(pu_state *st)
{
    st->idle_ticks++;
    if (st->join_wait > 0 && --st->join_wait == 0 && st->registered)
        join_all(st);
    if (st->idle_ticks >= PU_DEAD_TICKS)
        return 1;
    if (st->idle_ticks >= PU_KEEPALIVE_TICKS && !st->ping_sent)
        {
        send2(st, "PING :pulina", 0);
        st->ping_sent = 1;
        }
    return 0;
}

void pu_quit(pu_state *st, const char *message)
{
    send2(st, "QUIT :", message ? message : "Pulina (Nokia 9500)");
    st->quitting = 1;
}

void pu_set_active(pu_state *st, int bi)
{
    pu_buf *b;
    if (bi < 0 || bi >= st->nbufs)
        return;
    b = st->bufs[st->active];
    b->sep_after = 0;
    b->read_upto = newest_id(b);
    st->dirty_bufs |= 1UL << st->active;
    st->active = bi;
    b = st->bufs[bi];
    b->sep_after = b->unread ? b->read_upto : 0;
    b->read_upto = newest_id(b);
    b->unread = 0;
    b->hilites = 0;
    st->dirty_bufs |= 1UL << bi;
    st->changed |= PU_CH_LINES | PU_CH_BUFS;
}

void pu_set_foreground(pu_state *st, int fg)
{
    pu_buf *b = st->bufs[st->active];
    st->foreground = fg;
    if (fg && b->unread)
        {
        if (!b->sep_after)
            b->sep_after = b->read_upto;
        b->read_upto = newest_id(b);
        b->unread = 0;
        b->hilites = 0;
        st->dirty_bufs |= 1UL << st->active;
        st->changed |= PU_CH_LINES | PU_CH_BUFS;
        }
}

void pu_close_buf(pu_state *st, int bi)
{
    pu_buf *b;
    if (bi < 2 || bi >= st->nbufs)
        return;     /* the channel and Highlightit stay */
    b = st->bufs[bi];
    if (b->kind == PU_BUF_CHANNEL && b->joined && st->registered)
        send4(st, "PART ", b->name, " :", "Pulina");
    buf_free(st, b);
    mmove(&st->bufs[bi], &st->bufs[bi + 1], (st->nbufs - bi - 1) * (int)sizeof(pu_buf *));
    st->nbufs--;
    if (st->active == bi)
        st->active = 0;
    else if (st->active > bi)
        st->active--;
    st->dirty_bufs = ~0UL;
    st->changed |= PU_CH_BUFS | PU_CH_LINES;
}

int pu_open_query(pu_state *st, const char *nick)
{
    int i = pu_find_buf(st, nick);
    if (i >= 0)
        return i;
    if (st->nbufs >= PU_BUFS)
        {
        /* full: the oldest private chat not on screen makes room */
        for (i = 2; i < st->nbufs; i++)
            if (st->bufs[i]->kind == PU_BUF_QUERY && i != st->active)
                break;
        if (i == st->nbufs)
            return -1;
        pu_close_buf(st, i);
        }
    if (!buf_new(st, PU_BUF_QUERY, nick))
        return -1;
    return st->nbufs - 1;
}

/* net.rs stand_in_nick: milla_ first, then milla2, milla3 */
static void stand_in(pu_state *st)
{
    char suffix[8];
    int sl, bl;
    st->nick_tries++;
    if (st->nick_tries == 1)
        {
        suffix[0] = '_';
        suffix[1] = 0;
        }
    else
        num_str(suffix, st->nick_tries);
    sl = slen(suffix);
    bl = slen(st->wanted);
    if (bl > PU_NICK_MAX - sl)
        bl = PU_NICK_MAX - sl;
    scopyn(st->me, st->wanted, bl, PU_NICK);
    scopy(st->me + bl, suffix, PU_NICK - bl);
    send2(st, "NICK ", st->me);
    st->changed |= PU_CH_STATUS;
}

/* net.rs: the wanted nick back once whoever held it leaves or changes away from it */
static void reclaim(pu_state *st, const char *gone)
{
    if (st->registered && same(gone, st->wanted) && !same(st->me, st->wanted))
        send2(st, "NICK ", st->wanted);
}

/* ===========================================================================
 * From the server
 * =========================================================================== */

typedef struct ircmsg
    {
    char nick[PU_NICK];
    const char *userhost;
    int from_user;          /* nick!user@host, not a server */
    char *cmd;
    char *par[15];
    int npar;
    } ircmsg;

static int parse(char *p, ircmsg *m)
{
    int i;
    m->nick[0] = 0;
    m->userhost = "";
    m->from_user = 0;
    m->npar = 0;
    if (*p == '@')
        {
        while (*p && *p != ' ')
            p++;
        while (*p == ' ')
            p++;
        }
    if (*p == ':')
        {
        char *prefix = ++p;
        while (*p && *p != ' ')
            p++;
        if (*p)
            *p++ = 0;
        for (i = 0; prefix[i] && prefix[i] != '!'; i++)
            ;
        scopyn(m->nick, prefix, i, PU_NICK);
        if (prefix[i] == '!')
            {
            m->userhost = prefix + i + 1;
            m->from_user = 1;
            }
        while (*p == ' ')
            p++;
        }
    m->cmd = p;
    while (*p && *p != ' ')
        p++;
    if (*p)
        *p++ = 0;
    while (*p && m->npar < 15)
        {
        while (*p == ' ')
            p++;
        if (!*p)
            break;
        if (*p == ':')
            {
            m->par[m->npar++] = p + 1;
            break;
            }
        m->par[m->npar++] = p;
        while (*p && *p != ' ')
            p++;
        if (*p)
            *p++ = 0;
        }
    for (i = m->npar; i < 15; i++)
        m->par[i] = (char *)"";
    return *m->cmd != 0;
}

static void on_registered(pu_state *st, ircmsg *m)
{
    st->registered = 1;
    scopy(st->me, m->par[0], PU_NICK);
    st->changed |= PU_CH_STATUS;
    if (st->quser[0] && st->qpass[0])
        {
        /* Sign in to Q, hide the address with +x, and join once that is done */
        send4(st, "PRIVMSG " PU_QBOT " :AUTH ", st->quser, " ", st->qpass);
        send4(st, "MODE ", st->me, " +x", 0);
        st->join_wait = PU_JOIN_WAIT_TICKS;
        return;
        }
    join_all(st);
}

/* Q answered (or the hidden host came): join without waiting any longer */
static void join_now(pu_state *st)
{
    if (st->join_wait > 0)
        join_all(st);
}

static void on_ctcp(pu_state *st, ircmsg *m, char *inner)
{
    if (ieq_prefix(inner, "VERSION"))
        send4(st, "NOTICE ", m->nick, " :\001VERSION Pulina for Nokia 9500 "
              "(github.com/pulinairc/pulina-app)\001", 0);
    else if (ieq_prefix(inner, "PING"))
        {
        st->out_n = 0;
        o_str(st, "NOTICE ");
        o_str(st, m->nick);
        o_str(st, " :\001");
        o_str(st, inner);
        o_str(st, "\001");
        o_send(st);
        }
}

static void on_privmsg(pu_state *st, ircmsg *m, int notice)
{
    char *target = m->par[0], *text = m->par[1];
    int kind = notice ? PU_NOTICE : PU_MSG, bi, n, il;
    if (text[0] == 1)
        {
        char *inner = text + 1;
        il = slen(inner);
        if (il && inner[il - 1] == 1)
            inner[--il] = 0;
        if (!notice && ieq_prefix(inner, "ACTION"))
            {
            kind = PU_ACTION;
            text = inner + 6;
            if (*text == ' ')
                text++;
            }
        else
            {
            if (!notice && !is_channel(target))
                on_ctcp(st, m, inner);
            return;
            }
        }
    if (notice && (!st->registered || !m->from_user))
        return;     /* server notices: the connection burst */
    if (notice && st->join_wait && same(m->nick, "Q"))
        join_now(st);
    if (is_channel(target))
        bi = pu_find_buf(st, target);
    else if (notice)
        {
        bi = pu_find_buf(st, m->nick);
        if (bi < 0)
            bi = info_buf(st);
        }
    else
        bi = pu_open_query(st, m->nick);
    if (bi < 0)
        return;
    n = pu_decode(text, slen(text), st->line_ch, PU_TEXT);
    chat_line(st, bi, kind, m->nick, st->line_ch, n, 0);
}

/* While a server line is handled, st->tx_utf is free: it is scratch for the text below */
static void apply_modes(pu_state *st, int bi, ircmsg *m)
{
    pu_buf *b = st->bufs[bi];
    const char *modes = m->par[1];
    int a = 2, sign = '+', i;
    char *text = st->tx_utf;
    int tn = 0, k;
    for (; *modes; modes++)
        {
        int c = (unsigned char)*modes;
        if (c == '+' || c == '-')
            {
            sign = c;
            continue;
            }
        if (has_char("qaohvbeIk", c) || (sign == '+' && c == 'l'))
            {
            const char *arg = a < m->npar ? m->par[a++] : "";
            if ((c == 'o' || c == 'v') && *arg)
                {
                i = member_find(b, arg);
                if (i >= 0)
                    {
                    char cur = b->members[i].mode;
                    char mc = c == 'o' ? '@' : '+';
                    if (sign == '+' && (mc == '@' || cur != '@'))
                        b->members[i].mode = mc;
                    else if (sign == '-' && cur == mc)
                        b->members[i].mode = 0;     /* a voice under the op is not known */
                    st->changed |= PU_CH_MEMBERS;
                    }
                }
            }
        }
    /* The event keeps the mode text as it came: "+o-v kaisla otso" */
    for (k = 1; k < m->npar && tn < PU_TEXT - 2; k++)
        {
        const char *p = m->par[k];
        if (k > 1)
            text[tn++] = ' ';
        while (*p && tn < PU_TEXT - 2)
            text[tn++] = *p++;
        }
    text[tn] = 0;
    event_line(st, bi, PU_MODE, m->nick, text);
}

static void on_numeric(pu_state *st, ircmsg *m, int num)
{
    int bi;
    char *joined = st->tx_utf;
    switch (num)
        {
    case 1:
        on_registered(st, m);
        return;
    case 432:
    case 433:
    case 436:
    case 437:
        if (!st->registered)
            {
            if (st->nick_tries < 30)
                stand_in(st);
            }
        else
            info(st, -1, PU_ERROR, "Nimimerkki %1 on jo k\xc3\xa4yt\xc3\xb6ss\xc3\xa4.", m->par[1], 0, 0);
        return;
    case 332:
        bi = pu_find_buf(st, m->par[1]);
        if (bi >= 0)
            set_topic(st, st->bufs[bi], m->par[2]);
        return;
    case 353:
        bi = pu_find_buf(st, m->par[2]);
        if (bi >= 0)
            {
            pu_buf *b = st->bufs[bi];
            char *list = m->par[3], *w;
            if (!b->names_fresh)
                {
                b->nmembers = 0;
                b->names_fresh = 1;
                }
            while (*list)
                {
                char mode = 0;
                w = word(&list);
                while (*w == '@' || *w == '+' || *w == '%' || *w == '~' || *w == '&')
                    {
                    if (!mode || *w == '@')
                        mode = *w == '@' ? '@' : '+';
                    w++;
                    }
                if (*w)
                    member_add(st, b, w, mode);
                }
            st->changed |= PU_CH_MEMBERS;
            }
        return;
    case 366:
        bi = pu_find_buf(st, m->par[1]);
        if (bi >= 0)
            st->bufs[bi]->names_fresh = 0;
        return;
    case 396:
        join_now(st);
        return;
    case 301:
        bi = pu_find_buf(st, m->par[1]);
        info(st, bi, PU_INFO, "%1 on poissa: %2", m->par[1], m->par[2], 0);
        return;
    case 311:
        scopy(joined, m->par[2], PU_TEXT);
        scopy(joined + slen(joined), "@", PU_TEXT - slen(joined));
        scopy(joined + slen(joined), m->par[3], PU_TEXT - slen(joined));
        info(st, -1, PU_INFO, "%1 (%2): %3", m->par[1], joined, m->par[5]);
        return;
    case 312:
        info(st, -1, PU_INFO, "%1 palvelimella %2", m->par[1], m->par[2], 0);
        return;
    case 313:
        info(st, -1, PU_INFO, "%1 on IRC-operaattori", m->par[1], 0, 0);
        return;
    case 317:
        {
        char mins[12];
        num_str(mins, str_num(m->par[2]) / 60);
        info(st, -1, PU_INFO, "%1 on ollut hiljaa %2 min", m->par[1], mins, 0);
        return;
        }
    case 319:
        info(st, -1, PU_INFO, "%1 kanavilla %2", m->par[1], m->par[2], 0);
        return;
    case 330:
        info(st, -1, PU_INFO, "%1 on kirjautunut tunnuksella %2", m->par[1], m->par[2], 0);
        return;
    case 367:
        info(st, -1, PU_INFO, "Porttikielto: %1 (%2)", m->par[2], m->par[3], 0);
        return;
    case 401:
        info(st, -1, PU_ERROR, "%1: ei sellaista nimimerkki\xc3\xa4 tai kanavaa", m->par[1], 0, 0);
        return;
    case 403:
        info(st, -1, PU_ERROR, "%1: ei sellaista kanavaa", m->par[1], 0, 0);
        return;
    case 404:
        info(st, -1, PU_ERROR, "Viesti ei mennyt kanavalle %1: %2", m->par[1], m->par[2], 0);
        return;
    case 421:
        info(st, -1, PU_ERROR, "Tuntematon komento: %1", m->par[1], 0, 0);
        return;
    case 442:
        info(st, -1, PU_ERROR, "Et ole kanavalla %1", m->par[1], 0, 0);
        return;
    case 471:
        info(st, -1, PU_ERROR, "Kanava %1 on t\xc3\xa4ynn\xc3\xa4", m->par[1], 0, 0);
        return;
    case 473:
        info(st, -1, PU_ERROR, "Kanavalle %1 p\xc3\xa4\xc3\xa4see vain kutsulla", m->par[1], 0, 0);
        return;
    case 474:
        info(st, -1, PU_ERROR, "Sinulla on porttikielto kanavalle %1", m->par[1], 0, 0);
        return;
    case 475:
        info(st, -1, PU_ERROR, "Kanavalle %1 tarvitaan avain", m->par[1], 0, 0);
        return;
    case 477:
        info(st, -1, PU_ERROR, "Kanavalle %1 p\xc3\xa4\xc3\xa4see vain Q-tunnuksella", m->par[1], 0, 0);
        return;
    case 482:
        info(st, -1, PU_ERROR, "Et ole kanavan %1 operaattori", m->par[1], 0, 0);
        return;
    default:
        break;
        }
    if (num >= 400 && num < 600)
        {
        /* Other errors as the server says them */
        int k, n = 0;
        for (k = 1; k < m->npar; k++)
            {
            const char *p = m->par[k];
            if (k > 1 && n < PU_TEXT - 2)
                joined[n++] = ' ';
            while (*p && n < PU_TEXT - 2)
                joined[n++] = *p++;
            }
        joined[n] = 0;
        info(st, -1, PU_ERROR, "%1", joined, 0, 0);
        }
}

static void handle(pu_state *st, char *line)
{
    ircmsg m;
    int bi, i, me;
    const char *cmd;
    if (!parse(line, &m))
        return;
    cmd = m.cmd;
    me = m.nick[0] && same(m.nick, st->me);
    if (cmd[0] >= '0' && cmd[0] <= '9')
        {
        on_numeric(st, &m, (int)str_num(cmd));
        return;
        }
    if (eq(cmd, "PING"))
        send2(st, "PONG :", m.par[0]);
    else if (eq(cmd, "PRIVMSG"))
        on_privmsg(st, &m, 0);
    else if (eq(cmd, "NOTICE"))
        on_privmsg(st, &m, 1);
    else if (eq(cmd, "JOIN"))
        {
        bi = pu_find_buf(st, m.par[0]);
        if (me)
            {
            if (bi < 0)
                {
                if (!buf_new(st, PU_BUF_CHANNEL, m.par[0]))
                    return;
                bi = st->nbufs - 1;
                st->open_request = bi;
                }
            st->bufs[bi]->joined = 1;
            st->bufs[bi]->nmembers = 0;
            st->bufs[bi]->names_fresh = 0;
            st->userhost_len = slen(m.userhost);
            st->changed |= PU_CH_STATUS | PU_CH_MEMBERS;
            }
        if (bi < 0)
            return;
        member_add(st, st->bufs[bi], m.nick, 0);
        event_line(st, bi, PU_JOIN, m.nick, 0);
        }
    else if (eq(cmd, "PART"))
        {
        bi = pu_find_buf(st, m.par[0]);
        if (bi < 0)
            return;
        i = member_find(st->bufs[bi], m.nick);
        if (i >= 0)
            member_del(st, st->bufs[bi], i);
        event_line(st, bi, PU_PART, m.nick, m.par[1]);
        if (me)
            {
            st->bufs[bi]->joined = 0;
            st->bufs[bi]->nmembers = 0;
            }
        }
    else if (eq(cmd, "KICK"))
        {
        char *by = st->tx_utf;     /* scratch, see apply_modes */
        bi = pu_find_buf(st, m.par[0]);
        if (bi < 0)
            return;
        i = member_find(st->bufs[bi], m.par[1]);
        if (i >= 0)
            member_del(st, st->bufs[bi], i);
        scopy(by, m.nick, PU_TEXT);
        scopy(by + slen(by), ":", PU_TEXT - slen(by));
        scopy(by + slen(by), m.par[2], PU_TEXT - slen(by));
        event_line(st, bi, PU_KICK, m.par[1], by);
        if (same(m.par[1], st->me))
            {
            st->bufs[bi]->joined = 0;
            st->bufs[bi]->nmembers = 0;
            }
        }
    else if (eq(cmd, "QUIT"))
        {
        for (bi = 0; bi < st->nbufs; bi++)
            {
            pu_buf *b = st->bufs[bi];
            if (b->kind == PU_BUF_CHANNEL && (i = member_find(b, m.nick)) >= 0)
                {
                member_del(st, b, i);
                event_line(st, bi, PU_QUIT, m.nick, m.par[0]);
                }
            else if (b->kind == PU_BUF_QUERY && same(b->name, m.nick))
                event_line(st, bi, PU_QUIT, m.nick, m.par[0]);
            }
        reclaim(st, m.nick);
        }
    else if (eq(cmd, "NICK"))
        {
        const char *nw = m.par[0];
        for (bi = 0; bi < st->nbufs; bi++)
            {
            pu_buf *b = st->bufs[bi];
            if (b->kind == PU_BUF_CHANNEL && (i = member_find(b, m.nick)) >= 0)
                {
                scopy(b->members[i].nick, nw, PU_NICK);
                st->changed |= PU_CH_MEMBERS;
                event_line(st, bi, PU_NICKCHG, m.nick, nw);
                }
            else if (b->kind == PU_BUF_QUERY && same(b->name, m.nick))
                {
                event_line(st, bi, PU_NICKCHG, m.nick, nw);
                scopy(b->name, nw, PU_NICK);
                st->changed |= PU_CH_BUFS;
                }
            }
        if (me)
            {
            scopy(st->me, nw, PU_NICK);
            if (st->registered)
                scopy(st->wanted, nw, PU_NICK);     /* picked after sign-on: wanted from now on */
            st->changed |= PU_CH_STATUS;
            }
        else
            reclaim(st, m.nick);
        }
    else if (eq(cmd, "MODE"))
        {
        bi = pu_find_buf(st, m.par[0]);
        if (bi >= 0 && is_channel(m.par[0]))
            apply_modes(st, bi, &m);
        }
    else if (eq(cmd, "TOPIC"))
        {
        bi = pu_find_buf(st, m.par[0]);
        if (bi < 0)
            return;
        set_topic(st, st->bufs[bi], m.par[1]);
        event_line(st, bi, PU_TOPIC, m.nick, m.par[1]);
        }
    else if (eq(cmd, "INVITE"))
        info(st, -1, PU_INFO, "%1 kutsui sinut kanavalle %2", m.nick, m.par[1], 0);
    else if (eq(cmd, "ERROR"))
        info(st, 0, PU_ERROR, "Palvelin sulki yhteyden: %1", m.par[0], 0, 0);
}

void pu_input(pu_state *st, const char *bytes, int n)
{
    int i;
    st->idle_ticks = 0;
    st->ping_sent = 0;
    for (i = 0; i < n; i++)
        {
        char c = bytes[i];
        if (c == '\n')
            {
            if (!st->overflow)
                {
                if (st->inlen > 0 && st->inbuf[st->inlen - 1] == '\r')
                    st->inlen--;
                st->inbuf[st->inlen] = 0;
                if (st->inlen > 0)
                    handle(st, st->inbuf);
                }
            st->inlen = 0;
            st->overflow = 0;
            }
        else if (st->inlen < (int)sizeof(st->inbuf) - 1)
            st->inbuf[st->inlen++] = c;
        else
            st->overflow = 1;
        }
}

/* ===========================================================================
 * #pulina's history: chat.pulina.fi/backlog (pulina-app backlog/pulina-backlog.py)
 *   {"lines": [{"ts": <ms>, "nick": "...", "kind": "msg"|"action", "text": "..."}]}
 * merged the way core/src/backlog.rs does it: a line the buffer already has (the
 * same nick and text within two minutes, the log knows minutes only) is left out.
 * =========================================================================== */

typedef struct jr
    {
    const char *s;
    int n, i;
    } jr;

static void j_ws(jr *r)
{
    while (r->i < r->n && (r->s[r->i] == ' ' || r->s[r->i] == '\t' || r->s[r->i] == '\n' || r->s[r->i] == '\r'))
        r->i++;
}

static int j_eat(jr *r, int c)
{
    j_ws(r);
    if (r->i < r->n && r->s[r->i] == c)
        {
        r->i++;
        return 1;
        }
    return 0;
}

static int j_hex4(jr *r, unsigned long *v)
{
    int k, c;
    *v = 0;
    if (r->i + 4 > r->n)
        return 0;
    for (k = 0; k < 4; k++)
        {
        c = r->s[r->i++];
        *v <<= 4;
        if (c >= '0' && c <= '9')
            *v |= (unsigned long)(c - '0');
        else if (c >= 'a' && c <= 'f')
            *v |= (unsigned long)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F')
            *v |= (unsigned long)(c - 'A' + 10);
        else
            return 0;
        }
    return 1;
}

/* A string as UTF-8 into out (cut short to fit; out may be NULL to skip it): the
 * bytes written, -1 if it is not a JSON string */
static int j_string(jr *r, char *out, int max)
{
    int o = 0, k;
    unsigned long c, c2;
    j_ws(r);
    if (r->i >= r->n || r->s[r->i] != '"')
        return -1;
    r->i++;
    while (r->i < r->n)
        {
        c = (unsigned char)r->s[r->i++];
        if (c == '"')
            {
            if (out && max > 0)
                out[o] = 0;
            return o;
            }
        if (c == '\\')
            {
            if (r->i >= r->n)
                return -1;
            c = (unsigned char)r->s[r->i++];
            switch (c)
                {
            case 'n':
                c = '\n';
                break;
            case 't':
                c = '\t';
                break;
            case 'r':
                c = '\r';
                break;
            case 'b':
                c = 8;
                break;
            case 'f':
                c = 12;
                break;
            case 'u':
                if (!j_hex4(r, &c))
                    return -1;
                if (c >= 0xD800 && c < 0xDC00 && r->i + 6 <= r->n && r->s[r->i] == '\\' && r->s[r->i + 1] == 'u')
                    {
                    r->i += 2;
                    if (!j_hex4(r, &c2))
                        return -1;
                    if (c2 >= 0xDC00 && c2 < 0xE000)
                        c = 0x10000UL + ((c - 0xD800) << 10) + (c2 - 0xDC00);
                    }
                break;
            default:
                break;      /* a quote, backslash or slash as itself */
                }
            if (out)
                {
                k = put8(out, o, max - 1, c);
                if (k >= 0)
                    o = k;
                }
            continue;
            }
        if (out && o < max - 1)
            out[o++] = (char)c;     /* raw UTF-8 bytes as they are */
        }
    return -1;
}

/* An integer's digits as a string: their count, -1 if none */
static int j_digits(jr *r, char *out, int max)
{
    int o = 0;
    j_ws(r);
    while (r->i < r->n && r->s[r->i] >= '0' && r->s[r->i] <= '9')
        {
        if (o < max - 1)
            out[o++] = r->s[r->i];
        r->i++;
        }
    out[o] = 0;
    return o > 0 ? o : -1;
}

/* Any value, unread */
static int j_skip(jr *r)
{
    int c, close;
    j_ws(r);
    if (r->i >= r->n)
        return 0;
    c = r->s[r->i];
    if (c == '"')
        return j_string(r, 0, 0) >= 0;
    if (c == '{' || c == '[')
        {
        close = c == '{' ? '}' : ']';
        r->i++;
        if (j_eat(r, close))
            return 1;
        do
            {
            if (c == '{' && (j_string(r, 0, 0) < 0 || !j_eat(r, ':')))
                return 0;
            if (!j_skip(r))
                return 0;
            }
        while (j_eat(r, ','));
        return j_eat(r, close);
        }
    while (r->i < r->n && r->s[r->i] != ',' && r->s[r->i] != '}' && r->s[r->i] != ']' &&
           (unsigned char)r->s[r->i] > ' ')
        r->i++;
    return 1;
}

/* Leaves r at the '[' of the top object's "lines" */
static int j_find_lines(jr *r)
{
    char key[16];
    if (!j_eat(r, '{'))
        return 0;
    do
        {
        if (j_string(r, key, sizeof(key)) < 0 || !j_eat(r, ':'))
            return 0;
        j_ws(r);
        if (eq(key, "lines"))
            return r->i < r->n && r->s[r->i] == '[';
        if (!j_skip(r))
            return 0;
        }
    while (j_eat(r, ','));
    return 0;
}

static unsigned long str_unum(const char *s)
{
    unsigned long v = 0;
    while (*s >= '0' && *s <= '9')
        v = v * 10 + (unsigned long)(*s++ - '0');
    return v;
}

typedef struct hrec
    {
    pu_time ts;
    int kind;               /* PU_MSG, PU_ACTION, -1 = something else */
    char nick[PU_NICK];
    int at, len;            /* its text in the pool */
    int pos;                /* goes before the buffer's line at this index */
    unsigned long id;       /* 0 = left out */
    } hrec;

/* One {"ts": .., "nick": .., "kind": .., "text": ..}; 0 = broken JSON */
static int j_line(pu_state *st, jr *r, hrec *h, pu_ch *pool, int *pool_n, int pool_max, long utc_offset)
{
    char key[16], digits[24], kind[16];
    int n;
    h->ts = 0;
    h->kind = -1;
    h->nick[0] = 0;
    h->at = *pool_n;
    h->len = 0;
    h->pos = 0;
    h->id = 0;
    if (!j_eat(r, '{'))
        return 0;
    if (j_eat(r, '}'))
        return 1;
    do
        {
        if (j_string(r, key, sizeof(key)) < 0 || !j_eat(r, ':'))
            return 0;
        if (eq(key, "ts"))
            {
            n = j_digits(r, digits, sizeof(digits));
            if (n < 0)
                return 0;
            if (n > 3)
                {
                digits[n - 3] = 0;      /* milliseconds to seconds */
                h->ts = (pu_time)((long)(str_unum(digits) - PU_UNIX_2000) + utc_offset);
                }
            }
        else if (eq(key, "nick"))
            {
            if (j_string(r, h->nick, PU_NICK) < 0)
                return 0;
            }
        else if (eq(key, "kind"))
            {
            if (j_string(r, kind, sizeof(kind)) < 0)
                return 0;
            h->kind = eq(kind, "msg") ? PU_MSG : eq(kind, "action") ? PU_ACTION : -1;
            }
        else if (eq(key, "text"))
            {
            n = j_string(r, st->tx_utf, sizeof(st->tx_utf));
            if (n < 0)
                return 0;
            h->at = *pool_n;
            h->len = pu_decode(st->tx_utf, n, pool + *pool_n, pool_max - *pool_n);
            *pool_n += h->len;
            }
        else if (!j_skip(r))
            return 0;
        }
    while (j_eat(r, ','));
    return j_eat(r, '}');
}

static int same_text(const pu_ch *a, const pu_ch *b, int n)
{
    while (n-- > 0)
        if (*a++ != *b++)
            return 0;
    return 1;
}

static int is_me(const pu_state *st, const char *nick)
{
    return (st->me[0] && same(nick, st->me)) || (st->wanted[0] && same(nick, st->wanted));
}

/* One history line onto the end of merged[]: as a reaction under an earlier line,
 * or as a line with its reply worked out from the lines before it */
static void history_add(pu_state *st, pu_line **merged, int *m, const hrec *h, const pu_ch *pool, int *added)
{
    const pu_ch *text = pool + h->at;
    char target[PU_NICK];
    pu_ch emoji;
    pu_line *l;
    int t, own = is_me(st, h->nick);
    if (h->kind == PU_MSG && pu_parse_reaction(text, h->len, target, &emoji))
        {
        t = last_by_nick_in(merged, *m, target);
        if (t >= 0)
            {
            react_line(merged[t], emoji, own);
            return;
            }
        }
    l = (pu_line *)ALLOC(st, sizeof(pu_line) + h->len * sizeof(pu_ch));
    if (!l)
        return;
    l->id = h->id;
    l->ts = h->ts;
    l->kind = (unsigned char)h->kind;
    l->flags = (unsigned char)(own ? PU_F_OWN : 0);
    if (!own && (pu_mentions(text, h->len, st->me) || pu_mentions(text, h->len, st->wanted)))
        l->flags |= PU_F_HILITE;    /* coloured, but no copy to Highlightit and no beep */
    scopy(l->nick, h->nick, PU_NICK);
    if (h->len)
        mmove(l->text, text, h->len * (int)sizeof(pu_ch));
    l->len = h->len;
    if (h->kind == PU_MSG)
        l->quote = quote_in(merged, *m, h->nick, text, h->len, h->ts);
    merged[(*m)++] = l;
    (*added)++;
}

int pu_history(pu_state *st, int bi, const char *json, int len, long utc_offset)
{
    jr r, count;
    pu_buf *b;
    hrec *recs;
    pu_ch *pool;
    pu_line **merged;
    int total = 0, nrec = 0, pool_n = 0, added = 0, i, j, k, p, kept, m, start, n, t;
    unsigned long prev, next, step;
    if (bi < 0 || bi >= st->nbufs || !json || len <= 0)
        return -1;
    b = st->bufs[bi];
    r.s = json;
    r.n = len;
    r.i = 0;
    if (!j_find_lines(&r))
        return -1;
    count = r;
    count.i++;
    if (!j_eat(&count, ']'))
        {
        do
            {
            if (!j_skip(&count))
                return -1;
            total++;
            }
        while (j_eat(&count, ','));
        if (!j_eat(&count, ']'))
            return -1;
        }
    if (total == 0)
        return 0;

    recs = (hrec *)ALLOC(st, total * (int)sizeof(hrec));
    pool = (pu_ch *)ALLOC(st, (len + 1) * (int)sizeof(pu_ch));
    merged = (pu_line **)ALLOC(st, (b->nlines + total) * (int)sizeof(pu_line *));
    if (!recs || !pool || !merged)
        {
        if (recs)
            FREE(st, recs);
        if (pool)
            FREE(st, pool);
        if (merged)
            FREE(st, merged);
        return -1;
        }

    /* Read the lines; keep messages and /me lines, oldest first */
    r.i++;
    for (i = 0; i < total; i++)
        {
        if (i > 0 && !j_eat(&r, ','))
            break;
        if (!j_line(st, &r, &recs[nrec], pool, &pool_n, len + 1, utc_offset))
            break;
        if (recs[nrec].kind >= 0 && recs[nrec].nick[0])
            nrec++;
        }

    /* Where each goes, and which the buffer has already seen live */
    n = b->nlines;
    p = 0;
    for (i = 0; i < nrec; i++)
        {
        hrec *h = &recs[i];
        h->id = 1;
        if (i > 0 && h->ts < recs[i - 1].ts)
            {
            h->id = 0;      /* out of order: the ids below need them sorted */
            h->ts = recs[i - 1].ts;
            }
        for (k = 0; k < n && h->id; k++)
            {
            const pu_line *l = b->lines[k];
            pu_time d = l->ts > h->ts ? l->ts - h->ts : h->ts - l->ts;
            if (d <= PU_SAME_LINE && PU_IS_CHAT(l->kind) && same(l->nick, h->nick) && l->len == h->len &&
                same_text(l->text, pool + h->at, h->len))
                h->id = 0;
            }
        while (p < n && b->lines[p]->ts <= h->ts)
            p++;
        h->pos = p;
        }

    /* Ids for each run of lines going into the same gap, spread out inside it */
    i = 0;
    while (i < nrec)
        {
        if (!recs[i].id)
            {
            i++;
            continue;
            }
        p = recs[i].pos;
        kept = 0;
        for (j = i; j < nrec && (!recs[j].id || recs[j].pos == p); j++)
            if (recs[j].id)
                kept++;
        prev = p > 0 ? b->lines[p - 1]->id : 0;
        next = p < n ? b->lines[p]->id : 0;
        if (p > 0 && p < n)
            {
            /* between two lines: drop the oldest of the run if they don't all fit */
            unsigned long room = next - prev - 1;
            for (k = i; k < j && (unsigned long)kept > room; k++)
                if (recs[k].id)
                    {
                    recs[k].id = 0;
                    kept--;
                    }
            step = (next - prev) / (unsigned long)(kept + 1);
            }
        else
            step = PU_ID_STEP;
        t = 0;
        for (k = i; k < j; k++)
            {
            if (!recs[k].id)
                continue;
            t++;
            if (p == n)
                recs[k].id = (st->next_id += PU_ID_STEP);
            else if (p == 0)
                recs[k].id = next - step * (unsigned long)(kept - t + 1);
            else
                recs[k].id = prev + step * (unsigned long)t;
            }
        i = j;
        }

    /* Merge, oldest first */
    m = 0;
    j = 0;
    for (k = 0; k <= n; k++)
        {
        while (j < nrec && recs[j].pos == k)
            {
            if (recs[j].id)
                history_add(st, merged, &m, &recs[j], pool, &added);
            j++;
            }
        if (k < n)
            merged[m++] = b->lines[k];
        }
    start = m > b->cap ? m - b->cap : 0;
    for (k = 0; k < start; k++)
        FREE(st, merged[k]);
    for (k = start; k < m; k++)
        b->lines[k - start] = merged[k];
    b->nlines = m - start;
    FREE(st, merged);
    FREE(st, pool);
    FREE(st, recs);
    if (added)
        {
        if (!b->unread)
            b->read_upto = newest_id(b);    /* history is never "Uudet" */
        st->changed |= PU_CH_LINES;
        st->dirty_bufs |= 1UL << bi;
        }
    return added;
}

int pu_history_after(const pu_state *st, int bi, long utc_offset, char *out, int max)
{
    const pu_buf *b;
    char tmp[16];
    unsigned long unix;
    int i, n = 0, k = 0;
    if (max > 0)
        out[0] = 0;
    if (bi < 0 || bi >= st->nbufs || max < 16)
        return 0;
    b = st->bufs[bi];
    for (i = b->nlines - 1; i >= 0 && !PU_IS_CHAT(b->lines[i]->kind); i--)
        ;
    if (i < 0)
        return 0;
    unix = (unsigned long)((long)b->lines[i]->ts - utc_offset) + PU_UNIX_2000 - PU_SAME_LINE;
    do
        {
        tmp[n++] = (char)('0' + unix % 10);
        unix /= 10;
        }
    while (unix && n < 15);
    while (n > 0)
        out[k++] = tmp[--n];
    out[k++] = '0';     /* seconds to milliseconds */
    out[k++] = '0';
    out[k++] = '0';
    out[k] = 0;
    return k;
}

/* ===========================================================================
 * Rows to draw
 * =========================================================================== */

#define ROW(t, li) \
    do { \
        if (rows && n < max) \
            { \
            rows[n].type = (t); rows[n].line = (li); rows[n].count = 1; \
            rows[n].cont = 0; rows[n].quote = -1; \
            } \
        n++; \
        last = (t); \
    } while (0)

int pu_rows(const pu_state *st, int bi, pu_row *rows, int max)
{
    const pu_buf *b;
    int n = 0, i, last = -1, prev = -1, sep = 0, quote, cont;
    long day = -1, d;
    if (bi < 0 || bi >= st->nbufs)
        return 0;
    b = st->bufs[bi];
    for (i = 0; i < b->nlines; i++)
        {
        const pu_line *l = b->lines[i];
        d = (long)(l->ts / 86400);
        if (d != day)
            {
            ROW(PU_ROW_DAY, i);
            day = d;
            prev = -1;
            }
        if (!sep && b->sep_after && l->id > b->sep_after && PU_IS_CHAT(l->kind) && !(l->flags & PU_F_OWN))
            {
            ROW(PU_ROW_UNREAD, i);
            sep = 1;
            prev = -1;
            }
        if (PU_IS_EVENT(l->kind))
            {
            if (last == PU_ROW_EVENTS)
                {
                if (rows && n - 1 < max)
                    rows[n - 1].count++;
                }
            else
                ROW(PU_ROW_EVENTS, i);
            prev = -1;
            continue;
            }
        quote = -1;
        if (l->quote)
            {
            quote = find_id(b, l->quote);
            if (quote == prev)
                quote = -1;     /* answers the line just above: no need to quote it */
            }
        cont = prev >= 0 && quote < 0 && l->kind == PU_MSG && b->lines[prev]->kind == PU_MSG &&
               same(b->lines[prev]->nick, l->nick) && l->ts - b->lines[prev]->ts < PU_GROUP_GAP;
        ROW(PU_ROW_LINE, i);
        if (rows && n - 1 < max)
            {
            rows[n - 1].quote = quote;
            rows[n - 1].cont = cont;
            }
        prev = PU_IS_CHAT(l->kind) ? i : -1;
        }
    return n;
}

/* civil_from_days (H. Hinnant), days counted from 1.1.2000 */
static void civil(long days, int *y, int *m, int *d)
{
    long z = days + 10957 + 719468, era, doe, yoe, doy, mp;
    era = z / 146097;
    doe = z - era * 146097;
    yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m = (int)(mp < 10 ? mp + 3 : mp - 9);
    *y = (int)(yoe + era * 400 + (*m <= 2));
}

/* lib.js dayLabel */
static void day_label(tb *t, pu_time ts, pu_time now)
{
    long d = (long)(ts / 86400), today = (long)(now / 86400);
    int y, m, dd;
    if (d == today)
        tb_utf8(t, "T\xc3\xa4n\xc3\xa4\xc3\xa4n");
    else if (d == today - 1)
        tb_utf8(t, "Eilen");
    else
        {
        civil(d, &y, &m, &dd);
        tb_num(t, dd);
        tb_ch1(t, '.');
        tb_num(t, m);
        tb_ch1(t, '.');
        tb_num(t, y);
        }
}

/* lib.js quitReason: what someone said on quitting, without "Quit:" */
static int quit_reason(const pu_line *l, int *start)
{
    int i = 0, n = l->len;
    if (n >= 5 && clow(l->text[0]) == 'q' && clow(l->text[1]) == 'u' && clow(l->text[2]) == 'i' &&
        clow(l->text[3]) == 't' && l->text[4] == ':')
        i = 5;
    while (i < n && l->text[i] == ' ')
        i++;
    while (n > i && l->text[n - 1] == ' ')
        n--;
    *start = i;
    n -= i;
    return n > PU_QUIT_REASON ? PU_QUIT_REASON : n;
}

/* 0 joined, 1 left, 2 quit without a reason, -1 a change of its own */
static int ev_cat(const pu_line *l)
{
    int start;
    if (l->kind == PU_JOIN)
        return 0;
    if (l->kind == PU_PART)
        return 1;
    if (l->kind == PU_QUIT && quit_reason(l, &start) == 0)
        return 2;
    return -1;
}

static int seen_before(const pu_buf *b, int from, int i, int cat)
{
    int k;
    for (k = from; k < i; k++)
        if (ev_cat(b->lines[k]) == cat && same(b->lines[k]->nick, b->lines[i]->nick))
            return 1;
    return 0;
}

static void sep(tb *t)
{
    if (t->n)
        tb_utf8(t, ", ");
}

/* lib.js names(): "a liittyi", "a, b ja c liittyiv\xe4t", "5 henkil\xf6\xe4 liittyi" */
static void names(tb *t, const pu_buf *b, int from, int count, int cat,
                  const char *one, const char *plural, const char *many)
{
    int i, n = 0, shown = 0;
    for (i = from; i < from + count; i++)
        if (ev_cat(b->lines[i]) == cat && !seen_before(b, from, i, cat))
            n++;
    if (!n)
        return;
    sep(t);
    if (n > PU_NAMES_SHOWN)
        {
        tb_num(t, n);
        tb_utf8(t, " ");
        tb_utf8(t, many);
        return;
        }
    for (i = from; i < from + count; i++)
        {
        if (ev_cat(b->lines[i]) != cat || seen_before(b, from, i, cat))
            continue;
        if (shown)
            tb_utf8(t, shown == n - 1 ? " ja " : ", ");
        tb_utf8(t, b->lines[i]->nick);
        shown++;
        }
    tb_utf8(t, " ");
    tb_utf8(t, n > 1 ? plural : one);
}

static const char *mode_word(int c)
{
    switch (c)
        {
    case 'q':
        return "omistajan oikeudet";
    case 'a':
        return "yll\xc3\xa4pit\xc3\xa4j\xc3\xa4n oikeudet";
    case 'o':
        return "opin";
    case 'h':
        return "half-opin";
    default:
        return "voicen";
        }
}

#define PU_MODE_GROUPS 6
#define PU_MODE_ARGS 6
#define PU_MODE_PLAIN 8
#define PU_MODE_TOKENS 16

/* lib.js describeMode: "kaisla antoi voicen k\xe4ytt\xe4jille lumi ja aapo, otti opin ..." */
static void describe_mode(tb *t, const char *setter, const pu_ch *s, int len)
{
    int tok[PU_MODE_TOKENS][2], ntok = 0, i = 0, a = 1, k, g, c, arg, sign = '+';
    int gsign[PU_MODE_GROUPS], gmode[PU_MODE_GROUPS], garg[PU_MODE_GROUPS][PU_MODE_ARGS], gn[PU_MODE_GROUPS];
    int psign[PU_MODE_PLAIN], pmode[PU_MODE_PLAIN], parg[PU_MODE_PLAIN];
    int ngroups = 0, nplain = 0;
    while (i < len && ntok < PU_MODE_TOKENS)
        {
        while (i < len && s[i] == ' ')
            i++;
        if (i >= len)
            break;
        tok[ntok][0] = i;
        while (i < len && s[i] != ' ')
            i++;
        tok[ntok][1] = i - tok[ntok][0];
        ntok++;
        }
    if (!ntok)
        return;
    for (k = 0; k < tok[0][1]; k++)
        {
        c = s[tok[0][0] + k];
        if (c == '+' || c == '-')
            {
            sign = c;
            continue;
            }
        arg = -1;
        if (c < 0x80 && (has_char("qaohvbeIk", c) || (sign == '+' && c == 'l')) && a < ntok)
            arg = a++;
        if (arg >= 0 && has_char("qaohv", c))
            {
            for (g = 0; g < ngroups; g++)
                if (gsign[g] == sign && gmode[g] == c)
                    break;
            if (g == ngroups && ngroups < PU_MODE_GROUPS)
                {
                gsign[g] = sign;
                gmode[g] = c;
                gn[g] = 0;
                ngroups++;
                }
            if (g < ngroups && gn[g] < PU_MODE_ARGS)
                garg[g][gn[g]++] = arg;
            }
        else if (nplain < PU_MODE_PLAIN)
            {
            psign[nplain] = sign;
            pmode[nplain] = c;
            parg[nplain] = arg;
            nplain++;
            }
        }
    tb_utf8(t, setter);
    tb_utf8(t, " ");
    for (g = 0; g < ngroups; g++)
        {
        if (g)
            tb_utf8(t, ", ");
        tb_utf8(t, gsign[g] == '+' ? "antoi " : "otti ");
        tb_utf8(t, mode_word(gmode[g]));
        if (gsign[g] == '+')
            tb_utf8(t, gn[g] > 1 ? " k\xc3\xa4ytt\xc3\xa4jille " : " k\xc3\xa4ytt\xc3\xa4j\xc3\xa4lle ");
        else
            tb_utf8(t, gn[g] > 1 ? " k\xc3\xa4ytt\xc3\xa4jilt\xc3\xa4 " : " k\xc3\xa4ytt\xc3\xa4j\xc3\xa4lt\xc3\xa4 ");
        for (k = 0; k < gn[g]; k++)
            {
            if (k)
                tb_utf8(t, k == gn[g] - 1 ? " ja " : ", ");
            tb_ch(t, s + tok[garg[g][k]][0], tok[garg[g][k]][1]);
            }
        }
    if (nplain)
        {
        if (ngroups)
            tb_utf8(t, ", ");
        tb_utf8(t, "asetti ");
        for (k = 0; k < nplain; k++)
            {
            if (k)
                tb_ch1(t, ' ');
            tb_ch1(t, psign[k]);
            tb_ch1(t, pmode[k]);
            if (parg[k] >= 0)
                {
                tb_ch1(t, ' ');
                tb_ch(t, s + tok[parg[k]][0], tok[parg[k]][1]);
                }
            }
        }
}

static void extra_text(tb *t, const pu_line *l)
{
    int start, n, k;
    char by[PU_NICK];
    switch (l->kind)
        {
    case PU_QUIT:
        n = quit_reason(l, &start);
        tb_utf8(t, l->nick);
        tb_utf8(t, " l\xc3\xa4hti IRC:st\xc3\xa4 (");
        tb_ch(t, l->text + start, n);
        tb_ch1(t, ')');
        break;
    case PU_NICKCHG:
        tb_utf8(t, l->nick);
        tb_utf8(t, " on nyt ");
        tb_ch(t, l->text, l->len);
        break;
    case PU_KICK:
        for (k = 0; k < l->len && k < PU_NICK - 1 && l->text[k] != ':'; k++)
            by[k] = (char)l->text[k];
        by[k] = 0;
        tb_utf8(t, by);
        tb_utf8(t, " potkaisi k\xc3\xa4ytt\xc3\xa4j\xc3\xa4n ");
        tb_utf8(t, l->nick);
        tb_utf8(t, " ulos");
        break;
    case PU_MODE:
        describe_mode(t, l->nick, l->text, l->len);
        break;
    default:
        break;
        }
}

/* lib.js summarize */
static void summarize(tb *t, const pu_buf *b, int from, int count)
{
    int i, extras = 0;
    names(t, b, from, count, 0, "liittyi", "liittyiv\xc3\xa4t", "henkil\xc3\xb6\xc3\xa4 liittyi");
    names(t, b, from, count, 1, "poistui", "poistuivat", "henkil\xc3\xb6\xc3\xa4 poistui");
    names(t, b, from, count, 2, "l\xc3\xa4hti IRC:st\xc3\xa4", "l\xc3\xa4htiv\xc3\xa4t IRC:st\xc3\xa4",
          "henkil\xc3\xb6\xc3\xa4 l\xc3\xa4hti IRC:st\xc3\xa4");
    for (i = from; i < from + count; i++)
        if (ev_cat(b->lines[i]) < 0)
            extras++;
    if (extras > PU_NAMES_SHOWN)
        {
        sep(t);
        tb_num(t, extras);
        tb_utf8(t, " muutosta");
        return;
        }
    for (i = from; i < from + count; i++)
        if (ev_cat(b->lines[i]) < 0)
            {
            sep(t);
            extra_text(t, b->lines[i]);
            }
}

int pu_row_text(const pu_state *st, int bi, const pu_row *row, pu_ch *out, int max)
{
    const pu_buf *b;
    const pu_line *l;
    tb t;
    if (bi < 0 || bi >= st->nbufs)
        return 0;
    b = st->bufs[bi];
    if (row->line < 0 || row->line >= b->nlines)
        return 0;
    l = b->lines[row->line];
    t.s = out;
    t.n = 0;
    t.max = max;
    switch (row->type)
        {
    case PU_ROW_DAY:
        day_label(&t, l->ts, st->now);
        break;
    case PU_ROW_UNREAD:
        tb_utf8(&t, "Uudet");
        break;
    case PU_ROW_EVENTS:
        summarize(&t, b, row->line, row->count);
        break;
    default:
        if (l->kind == PU_TOPIC)
            {
            tb_utf8(&t, l->nick);
            tb_utf8(&t, " vaihtoi aiheeksi: ");
            }
        tb_ch(&t, l->text, l->len);
        break;
        }
    return t.n;
}

/* ===========================================================================
 * Helpers for the UI
 * =========================================================================== */

void pu_clock(pu_time t, pu_ch out[5])
{
    int m = (int)((t / 60) % 60), h = (int)((t / 3600) % 24);
    out[0] = (pu_ch)('0' + h / 10);
    out[1] = (pu_ch)('0' + h % 10);
    out[2] = ':';
    out[3] = (pu_ch)('0' + m / 10);
    out[4] = (pu_ch)('0' + m % 10);
}

/* lib.js nickHue + nickColor: FNV-1a of the lower-case nick without trailing _-`|^,
 * the purples skipped, hsl(hue 70% 68%); the light look uses 38% */
void pu_nick_rgb(const char *nick, int light, int *r, int *g, int *b)
{
    unsigned long h = 0x811C9DC5UL;
    int n = slen(nick), i, ch, hue, hp, l = light ? 380 : 680, s = 700, c, x, m, rr, gg, bb;
    while (n > 0 && has_char("_-`|^", nick[n - 1]))
        n--;
    for (i = 0; i < n; i++)
        {
        ch = (unsigned char)nick[i];
        if (ch >= 'A' && ch <= 'Z')
            ch += 32;
        h ^= (unsigned long)ch;
        h = (h * 0x01000193UL) & 0xFFFFFFFFUL;
        }
    hue = (int)(h % (360 - 85));
    if (hue >= 235)
        hue += 85;
    c = (1000 - (2 * l > 1000 ? 2 * l - 1000 : 1000 - 2 * l)) * s / 1000;
    hp = hue % 120;
    x = c * (60 - (hp > 60 ? hp - 60 : 60 - hp)) / 60;
    m = l - c / 2;
    switch (hue / 60)
        {
    case 0:
        rr = c; gg = x; bb = 0;
        break;
    case 1:
        rr = x; gg = c; bb = 0;
        break;
    case 2:
        rr = 0; gg = c; bb = x;
        break;
    case 3:
        rr = 0; gg = x; bb = c;
        break;
    case 4:
        rr = x; gg = 0; bb = c;
        break;
    default:
        rr = c; gg = 0; bb = x;
        break;
        }
    *r = (rr + m) * 255 / 1000;
    *g = (gg + m) * 255 / 1000;
    *b = (bb + m) * 255 / 1000;
}

static int mode_rank(char mode)
{
    return mode == '@' ? 0 : mode == '+' ? 1 : 2;
}

int pu_members_sorted(const pu_state *st, int bi, int *order, int max)
{
    const pu_buf *b;
    int n, i, j, v;
    if (bi < 0 || bi >= st->nbufs)
        return 0;
    b = st->bufs[bi];
    n = b->nmembers < max ? b->nmembers : max;
    for (i = 0; i < n; i++)
        {
        v = i;
        for (j = i; j > 0; j--)
            {
            const pu_member *p = &b->members[order[j - 1]], *q = &b->members[v];
            int d = mode_rank(p->mode) - mode_rank(q->mode);
            if (d < 0 || (d == 0 && icmp(p->nick, q->nick) <= 0))
                break;
            order[j] = order[j - 1];
            }
        order[j] = v;
        }
    return n;
}

int pu_complete(const pu_state *st, int bi, const pu_ch *wd, int len, int nth, char *out)
{
    const pu_buf *b;
    const char *cand[PU_COMPLETE_MAX];
    pu_time spoke[PU_COMPLETE_MAX];
    int n = 0, i, j, k, total;
    if (bi < 0 || bi >= st->nbufs || len <= 0)
        return 0;
    b = st->bufs[bi];
    total = b->kind == PU_BUF_QUERY ? 1 : b->nmembers;
    for (i = 0; i < total && n < PU_COMPLETE_MAX; i++)
        {
        const char *nick = b->kind == PU_BUF_QUERY ? b->name : b->members[i].nick;
        for (k = 0; k < len && nick[k] && clow(wd[k]) == clow((unsigned char)nick[k]); k++)
            ;
        if (k < len || same(nick, st->me))
            continue;
        cand[n] = nick;
        spoke[n] = 0;
        j = last_by_nick(b, nick);
        if (j >= 0)
            spoke[n] = b->lines[j]->ts + 1;
        n++;
        }
    /* lib.js nickMatches: the ones who spoke lately first */
    for (i = 1; i < n; i++)
        for (j = i; j > 0 && (spoke[j - 1] < spoke[j] ||
                              (spoke[j - 1] == spoke[j] && icmp(cand[j - 1], cand[j]) > 0)); j--)
            {
            const char *tc = cand[j];
            pu_time ts = spoke[j];
            cand[j] = cand[j - 1];
            spoke[j] = spoke[j - 1];
            cand[j - 1] = tc;
            spoke[j - 1] = ts;
            }
    if (!n)
        return 0;
    scopy(out, cand[nth % n], PU_NICK);
    return n;
}

int pu_find_line(const pu_state *st, int bi, unsigned long id)
{
    if (bi < 0 || bi >= st->nbufs || !id)
        return -1;
    return find_id(st->bufs[bi], id);
}

int pu_last_other(const pu_state *st, int bi)
{
    const pu_buf *b;
    int i;
    if (bi < 0 || bi >= st->nbufs)
        return -1;
    b = st->bufs[bi];
    for (i = b->nlines - 1; i >= 0; i--)
        if (PU_IS_CHAT(b->lines[i]->kind) && !(b->lines[i]->flags & PU_F_OWN) && b->lines[i]->nick[0])
            return i;
    return -1;
}
