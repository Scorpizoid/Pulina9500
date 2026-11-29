/* pulcore.h
 * Pulina for the Nokia 9500: the IRC client and Pulina's own rules (grouped lines,
 * "nick: emoji" reactions, "nick: text" replies, highlights, emoticons) in plain C89.
 * It builds for the phone (GCC 2.9), for WINS (MSVC6) and for the host tests.
 *
 * No writable static data and no C library: everything lives in a pu_state that the
 * caller allocates zeroed, and memory comes through pu_host.alloc.
 *
 * Text is UTF-16 like Symbian's TText. Emoji are private-use characters PU_EMOJI + n,
 * where n indexes the table in emoji_tab.h (n = 0: an emoji with no picture here).
 */

#ifndef PULCORE_H
#define PULCORE_H

#ifdef __cplusplus
extern "C" {
#endif

typedef unsigned short pu_ch;
typedef unsigned long pu_time;          /* local seconds since 1.1.2000 */

#define PU_EMOJI 0xE000
#define PU_EMOJI_MAX 0x0400
#define PU_IS_EMOJI(c) ((c) >= PU_EMOJI && (c) < PU_EMOJI + PU_EMOJI_MAX)

#define PU_NICK 32                      /* nicks and buffer names, bytes with the NUL */
#define PU_TEXT 512                     /* characters kept of one line */
#define PU_REACTS 4                     /* different emoji shown under one line */
#define PU_BUFS 16                      /* #pulina, Highlightit and private chats */
#define PU_GROUP_GAP (5 * 60)           /* lines closer than this group under one nick */
#define PU_REPLY_WINDOW (30 * 60)       /* how far back "nick: text" looks for what it answers */

/* Line kinds. The first three are chat; JOIN..MODE are events, summed up in one row. */
enum
    {
    PU_MSG, PU_ACTION, PU_NOTICE,
    PU_JOIN, PU_PART, PU_QUIT, PU_NICKCHG, PU_KICK, PU_MODE,
    PU_TOPIC, PU_INFO, PU_ERROR
    };

#define PU_IS_CHAT(k) ((k) <= PU_NOTICE)
#define PU_IS_EVENT(k) ((k) >= PU_JOIN && (k) <= PU_MODE)

#define PU_F_OWN 1
#define PU_F_HILITE 2

typedef struct pu_react
    {
    pu_ch emoji;
    unsigned char count;
    unsigned char mine;
    } pu_react;

typedef struct pu_line
    {
    unsigned long id;
    pu_time ts;
    unsigned char kind;
    unsigned char flags;
    unsigned char nreact;
    char nick[PU_NICK];     /* who; for NICKCHG the old nick, for KICK the one kicked */
    char where[PU_NICK];    /* Highlightit: the buffer it was said in */
    unsigned long quote;    /* id of the line this one answers, 0 = none */
    pu_react react[PU_REACTS];
    int len;
    pu_ch text[1];          /* allocated to len */
    } pu_line;

enum { PU_BUF_CHANNEL, PU_BUF_QUERY, PU_BUF_HILITES };

typedef struct pu_member
    {
    char nick[PU_NICK];
    char mode;              /* '@', '+' or 0 */
    } pu_member;

typedef struct pu_buf
    {
    int kind;
    char name[PU_NICK];
    int joined;             /* channel: we are on it now */
    pu_line **lines;
    int nlines, cap;
    unsigned long read_upto;    /* id of the newest line seen */
    unsigned long sep_after;    /* "Uudet" goes after this id while the buffer is open */
    int unread, hilites;
    pu_ch *topic;
    int topic_len;
    pu_member *members;
    int nmembers, capmembers;
    int names_fresh;        /* a NAMES reply is rebuilding the list */
    } pu_buf;

typedef struct pu_host
    {
    void *ctx;
    void *(*alloc)(void *ctx, int size);    /* zeroed memory, NULL when out of it */
    void (*free)(void *ctx, void *p);
    void (*send)(void *ctx, const char *line, int len);    /* one IRC line, no CRLF */
    } pu_host;

/* What the UI should look at after a call; it clears these itself. */
#define PU_CH_LINES 1           /* lines in some buffer (see dirty_bufs) */
#define PU_CH_BUFS 2            /* buffers opened, closed or renamed */
#define PU_CH_MEMBERS 4
#define PU_CH_TOPIC 8
#define PU_CH_STATUS 16         /* nick or registration changed */

enum { PU_UI_NONE, PU_UI_NAMES };

typedef struct pu_state
    {
    pu_host host;
    pu_time now;            /* set by the caller before every call */
    char channel[PU_NICK];  /* the one channel joined on sign-on: "#pulina" */
    char wanted[PU_NICK];   /* the nick asked for */
    char me[PU_NICK];       /* the nick in use */
    char quser[PU_NICK];    /* optional Q account, signed in after registration */
    char qpass[64];
    int registered;
    int nick_tries;
    int userhost_len;       /* length of our user@host as others see it */
    pu_buf *bufs[PU_BUFS];
    int nbufs;              /* bufs[0] = the channel, bufs[1] = Highlightit */
    int active;
    int foreground;
    unsigned long next_id;
    unsigned long hint_id;  /* the line the next own "nick: text" answers */
    char inbuf[1024];
    int inlen;
    int overflow;           /* dropping the rest of an over-long line */
    int idle_ticks;
    int ping_sent;
    int changed;            /* PU_CH_* */
    unsigned long dirty_bufs;   /* bit per buffer with new or changed lines */
    int open_request;       /* buffer the UI should switch to, -1 = none */
    int ui_request;         /* PU_UI_* */
    int alert;              /* a highlight or private message came in: beep */
    int alert_buf;
    int quitting;           /* /quit: the UI should not reconnect */
    int join_wait;          /* ticks left before joining without Q's hidden host */
    unsigned long react_hint;   /* the line our next reaction goes under */
    char ignores[8][PU_NICK];
    int nignores;
    /* Scratch space, here instead of on the 9500's small stack */
    pu_ch line_ch[PU_TEXT + 8];     /* an incoming or echoed line */
    pu_ch tx_ch[PU_TEXT + 8];       /* what the user typed */
    pu_ch info_ch[PU_TEXT + 8];     /* an info line being built */
    char tx_utf[PU_TEXT * 3 + 8];   /* the same as UTF-8 */
    char out[600];                  /* an IRC line being built */
    int out_n;
    } pu_state;

/* Setup. pu_init also opens the channel buffer and Highlightit. */
void pu_init(pu_state *st, const pu_host *host, const char *channel);
void pu_free(pu_state *st);
void pu_set_nick(pu_state *st, const char *nick);
int pu_valid_nick(const char *nick);    /* an IRC nick QuakeNet takes */

/* Connection: call pu_connected when the socket is up, feed it what arrives, and
 * pu_tick every 15 seconds. pu_tick returns 1 when the link looks dead. */
void pu_connected(pu_state *st);
void pu_input(pu_state *st, const char *bytes, int n);
void pu_disconnected(pu_state *st, const pu_ch *why, int len);
int pu_tick(pu_state *st);
void pu_quit(pu_state *st, const char *message);

/* What the user does */
enum { PU_OK, PU_ERR_OFFLINE, PU_ERR_NOTARGET, PU_ERR_USAGE, PU_QUITTING };
int pu_say(pu_state *st, int b, const pu_ch *text, int len);
int pu_react_to(pu_state *st, int b, int line, int emoji);
void pu_reply_hint(pu_state *st, int b, int line);
void pu_set_active(pu_state *st, int b);
void pu_set_foreground(pu_state *st, int fg);
void pu_close_buf(pu_state *st, int b);
int pu_open_query(pu_state *st, const char *nick);
int pu_find_buf(const pu_state *st, const char *name);

/* #pulina's history from chat.pulina.fi/backlog, as JSON. utc_offset = local time
 * minus UTC in seconds. Lines the buffer has already seen live (the same nick and
 * text within two minutes) are left out; history never counts as unread. Returns
 * how many lines came in, -1 if it was not the JSON expected. */
int pu_history(pu_state *st, int b, const char *json, int len, long utc_offset);

/* For the next fetch: Unix milliseconds of the newest chat line minus two minutes,
 * as decimal digits ("/backlog?after=..." as backlog.rs asks), or "" when the
 * buffer has no chat lines yet. Returns the length. */
int pu_history_after(const pu_state *st, int b, long utc_offset, char *out, int max);

/* Rows to draw for a buffer, oldest first */
enum { PU_ROW_LINE, PU_ROW_EVENTS, PU_ROW_DAY, PU_ROW_UNREAD };

typedef struct pu_row
    {
    int type;
    int line;               /* index of the (first) line in the buffer */
    int count;              /* events: how many lines this row sums up */
    int cont;               /* line: same group as the row above (no time or nick) */
    int quote;              /* line: index of the line it answers, -1 = none */
    } pu_row;

int pu_rows(const pu_state *st, int b, pu_row *rows, int max);     /* rows may be NULL */
int pu_row_text(const pu_state *st, int b, const pu_row *row, pu_ch *out, int max);

/* Helpers the UI uses too */
int pu_members_sorted(const pu_state *st, int b, int *order, int max);
int pu_complete(const pu_state *st, int b, const pu_ch *word, int len, int nth, char *out);
int pu_last_other(const pu_state *st, int b);   /* newest chat line not our own, -1 = none */
int pu_find_line(const pu_state *st, int b, unsigned long id);  /* index of a line, -1 = gone */
void pu_clock(pu_time t, pu_ch out[5]);         /* "hh:mm" */
void pu_nick_rgb(const char *nick, int light, int *r, int *g, int *b);

/* Text */
int pu_decode(const char *s, int n, pu_ch *out, int max);   /* UTF-8, else CP1252 */
int pu_encode(const pu_ch *s, int n, char *out, int max);   /* to UTF-8 */
int pu_emoticons(pu_ch *s, int len);                        /* ":D" -> emoji, in place */
int pu_mentions(const pu_ch *text, int len, const char *nick);
int pu_emoji_count(void);
const char *pu_emoji_fallback(int n);   /* short text for an emoji with no picture */
int pu_parse_reaction(const pu_ch *text, int len, char *nick, pu_ch *emoji);
int pu_parse_address(const pu_ch *text, int len, char *nick);  /* chars of "nick: ", 0 = none */

#ifdef __cplusplus
}
#endif

#endif
