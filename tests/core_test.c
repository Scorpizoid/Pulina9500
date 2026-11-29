/* core_test.c - host tests for pulcore.c: a fake server feeds IRC lines in, and the
 * tests check what the core sends back and what it would draw.
 *
 *   sh tests/run.sh
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../pulcore.h"

static int fails, checks;
static char sent[64][600];
static int nsent;

#define CHECK(cond, what) \
    do { checks++; if (!(cond)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, what); } } while (0)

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
    if (nsent < 64)
        {
        memcpy(sent[nsent], line, len);
        sent[nsent][len] = 0;
        nsent++;
        }
}

static pu_state *fresh(void)
{
    pu_state *st = (pu_state *)calloc(1, sizeof(pu_state));
    pu_host host;
    host.ctx = 0;
    host.alloc = h_alloc;
    host.free = h_free;
    host.send = h_send;
    pu_init(st, &host, "#pulina");
    st->now = 847929600UL + 12 * 3600;     /* 14.11.2026 12:00 */
    nsent = 0;
    return st;
}

static void feed(pu_state *st, const char *line)
{
    char buf[1100];
    sprintf(buf, "%s\r\n", line);
    pu_input(st, buf, (int)strlen(buf));
}

static int was_sent(const char *line)
{
    int i;
    for (i = 0; i < nsent; i++)
        if (strcmp(sent[i], line) == 0)
            return 1;
    return 0;
}

static void dump_sent(void)
{
    int i;
    for (i = 0; i < nsent; i++)
        printf("    sent: %s\n", sent[i]);
}

/* UTF-16 -> UTF-8 for comparing against string literals */
static const char *u8(const pu_ch *s, int n)
{
    static char out[2048];
    pu_encode(s, n, out, sizeof(out));
    return out;
}

static int dec(const char *s, pu_ch *out)
{
    return pu_decode(s, (int)strlen(s), out, 600);
}

static pu_state *online(void)
{
    pu_state *st = fresh();
    pu_set_nick(st, "rolle");
    pu_connected(st);
    feed(st, ":irc.quakenet.org 001 rolle :Welcome to the QuakeNet IRC Network, rolle");
    feed(st, ":rolle!~pulina@dsl-hki.inet.fi JOIN #pulina");
    feed(st, ":irc.quakenet.org 353 rolle = #pulina :rolle @kaisla +otso aapo lumi Ossi otto");
    feed(st, ":irc.quakenet.org 366 rolle #pulina :End of /NAMES list.");
    nsent = 0;
    return st;
}

static const pu_line *last_line(pu_state *st, int b)
{
    pu_buf *buf = st->bufs[b];
    return buf->nlines ? buf->lines[buf->nlines - 1] : 0;
}

static const char *row_text(pu_state *st, int b, int idx_from_end)
{
    static pu_ch text[600];
    pu_row rows[600];
    int n = pu_rows(st, b, rows, 600), len;
    if (idx_from_end >= n)
        return "";
    len = pu_row_text(st, b, &rows[n - 1 - idx_from_end], text, 600);
    return u8(text, len);
}

static void test_decode(void)
{
    pu_ch t[600];
    int n;
    n = dec("p\xc3\xa4iv\xc3\xa4\xc3\xa4", t);
    CHECK(n == 6 && t[1] == 0xE4, "UTF-8 \xc3\xa4");
    n = dec("p\xe4iv\xe4\xe4", t);
    CHECK(n == 6 && t[1] == 0xE4 && t[5] == 0xE4, "Latin-1 falls back");
    n = dec("hinta 5\x80", t);
    CHECK(n == 8 && t[7] == 0x20AC, "CP1252 euro");
    n = dec("\x03" "04,12red\x03 plain\x02" "bold\x0f.", t);
    CHECK(strcmp(u8(t, n), "red plainbold.") == 0, "mIRC formatting stripped");
    n = dec("\x03" "4,x", t);
    CHECK(strcmp(u8(t, n), ",x") == 0, "colour without background");
    n = dec("\xf0\x9f\x98\x82", t);
    CHECK(n == 1 && PU_IS_EMOJI(t[0]) && t[0] != PU_EMOJI, "emoji maps to a picture");
    n = dec("\xe2\x9d\xa4\xef\xb8\x8f!", t);
    CHECK(n == 2 && PU_IS_EMOJI(t[0]) && t[1] == '!', "heart with FE0F is one emoji");
    n = dec("\xf0\x9f\x91\x8d\xf0\x9f\x8f\xbd", t);
    CHECK(n == 1 && t[0] == PU_EMOJI + 1, "skin tone dropped, thumbs up is index 1");
    n = dec("\xf0\x9f\x91\xa8\xe2\x80\x8d\xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x91\xa7x", t);
    CHECK(n == 2 && t[0] == PU_EMOJI && t[1] == 'x', "ZWJ family is one unknown emoji");
    n = dec("\xf0\x9f\x87\xab\xf0\x9f\x87\xae", t);
    CHECK(n == 1 && t[0] > PU_EMOJI, "Finnish flag");
    n = dec("\xf0\x9f\x87\xbf\xf0\x9f\x87\xbf", t);
    CHECK(n == 1 && t[0] == PU_EMOJI, "unknown flag");
    n = dec("\xee\x80\x81", t);
    CHECK(n == 1 && t[0] == 0xFFFD, "private use from the network is not our emoji");
    n = dec("\xf0\x9d\x90\x80", t);
    CHECK(n == 1 && t[0] == 0xFFFD, "other astral characters");
    n = dec("\xe2\x80\x9clainaus\xe2\x80\x9d \xe2\x80\x93 \xe2\x80\xa2", t);
    CHECK(n == 13 && t[0] == 0x201C && t[10] == 0x2013 && t[12] == 0x2022, "quotes, dashes, bullet");
}

static void test_encode(void)
{
    const char *orig = "p\xc3\xa4iv\xc3\xa4\xc3\xa4 \xf0\x9f\x98\x82 \xe2\x9d\xa4\xef\xb8\x8f \xf0\x9f\x87\xab\xf0\x9f\x87\xae";
    pu_ch t[600];
    int n = dec(orig, t);
    CHECK(strcmp(u8(t, n), orig) == 0, "UTF-8 round trip with emoji and a flag");
}

static void test_emoticons(void)
{
    pu_ch t[600];
    int n = dec(":D moi :) http://x.fi xd a:D <3", t);
    n = pu_emoticons(t, n);
    CHECK(strcmp(u8(t, n), "\xf0\x9f\x98\x81 moi \xf0\x9f\x99\x82 http://x.fi \xf0\x9f\x98\x86 a:D \xe2\x9d\xa4\xef\xb8\x8f") == 0,
          "Pulina's emoticons, standalone only");
}

static void test_mentions(void)
{
    pu_ch t[600];
    int n;
    n = dec("rolle: moi", t);
    CHECK(pu_mentions(t, n, "rolle"), "rolle: moi");
    n = dec("Anterolle ja kontrolleri", t);
    CHECK(!pu_mentions(t, n, "rolle"), "not inside other words");
    n = dec("moi ROLLE!", t);
    CHECK(pu_mentions(t, n, "rolle"), "any case, punctuation after");
    n = dec("rollen kanssa", t);
    CHECK(!pu_mentions(t, n, "rolle"), "Finnish ending is a different word, as in Pulina");
}

static void test_nick_colour(void)
{
    int r, g, b;
    pu_nick_rgb("rolle", 0, &r, &g, &b);
    CHECK(abs(r - 231) <= 3 && abs(g - 116) <= 3 && abs(b - 116) <= 3, "rolle hue 0");
    pu_nick_rgb("otso", 0, &r, &g, &b);
    CHECK(abs(r - 116) <= 3 && abs(g - 231) <= 3 && abs(b - 217) <= 3, "otso hue 173");
    pu_nick_rgb("Setsu_", 0, &r, &g, &b);
    CHECK(abs(r - 217) <= 3 && abs(g - 231) <= 3 && abs(b - 116) <= 3, "Setsu_ like Setsu, hue 67");
    pu_nick_rgb("pulisija74", 0, &r, &g, &b);
    CHECK(abs(r - 116) <= 3 && abs(g - 173) <= 3 && abs(b - 231) <= 3, "pulisija74 hue 210");
}

static void test_registration(void)
{
    pu_state *st = fresh();
    pu_set_nick(st, "rolle");
    pu_connected(st);
    CHECK(was_sent("NICK rolle") && was_sent("USER pulina 0 * :Pulina (Nokia 9500)"), "NICK and USER");
    nsent = 0;
    feed(st, "NOTICE AUTH :*** Looking up your hostname");
    feed(st, ":irc.quakenet.org 433 * rolle :Nickname is already in use.");
    CHECK(was_sent("NICK rolle_"), "first stand-in rolle_");
    feed(st, ":irc.quakenet.org 433 * rolle_ :Nickname is already in use.");
    CHECK(was_sent("NICK rolle2"), "then rolle2");
    feed(st, "PING :irc.quakenet.org");
    CHECK(was_sent("PONG :irc.quakenet.org"), "PONG");
    feed(st, ":irc.quakenet.org 001 rolle2 :Welcome");
    CHECK(st->registered && strcmp(st->me, "rolle2") == 0, "registered as rolle2");
    CHECK(was_sent("JOIN #pulina"), "joins #pulina");
    CHECK(st->bufs[0]->nlines == 0, "the auth notices were not shown");
    nsent = 0;
    feed(st, ":rolle!x@y QUIT :bye");
    CHECK(was_sent("NICK rolle"), "takes rolle back when it frees up");
    feed(st, ":rolle2!~pulina@h NICK :rolle");
    CHECK(strcmp(st->me, "rolle") == 0, "now rolle");
    pu_free(st);
}

static void test_long_nick_stand_in(void)
{
    pu_state *st = fresh();
    pu_set_nick(st, "abcdefghijklmno");
    pu_connected(st);
    nsent = 0;
    feed(st, ":s 433 * abcdefghijklmno :in use");
    CHECK(was_sent("NICK abcdefghijklmn_"), "cut to 15 with the suffix");
    pu_free(st);
}

static void test_members_and_events(void)
{
    pu_state *st = online();
    pu_buf *b = st->bufs[0];
    int order[16], n, i;
    CHECK(b->joined && b->nmembers == 7, "seven on #pulina");
    n = pu_members_sorted(st, 0, order, 16);
    CHECK(n == 7 && strcmp(b->members[order[0]].nick, "kaisla") == 0 &&
          strcmp(b->members[order[1]].nick, "otso") == 0, "ops, voices, then the rest");
    CHECK(strcmp(b->members[order[2]].nick, "aapo") == 0 && strcmp(b->members[order[3]].nick, "lumi") == 0 &&
          strcmp(b->members[order[4]].nick, "Ossi") == 0, "alphabetical, any case");
    CHECK(strcmp(row_text(st, 0, 0), "rolle liittyi") == 0, "own join");
    feed(st, ":milla!m@h JOIN #pulina");
    CHECK(strcmp(row_text(st, 0, 0), "rolle ja milla liittyiv\xc3\xa4t") == 0, "two joins in one row");
    feed(st, ":jaska!j@h JOIN #pulina");
    feed(st, ":pekka!p@h JOIN #pulina");
    CHECK(strcmp(row_text(st, 0, 0), "4 henkil\xc3\xb6\xc3\xa4 liittyi") == 0, "more than three: a count");
    feed(st, ":aapo!a@h PRIVMSG #pulina :moi");
    feed(st, ":milla!m@h PART #pulina :hei");
    feed(st, ":jaska!j@h QUIT :Quit: nukkumaan");
    CHECK(strcmp(row_text(st, 0, 0), "milla poistui, jaska l\xc3\xa4hti IRC:st\xc3\xa4 (nukkumaan)") == 0,
          "part, then a quit with its reason");
    feed(st, ":aapo!a@h PRIVMSG #pulina :moi");
    feed(st, ":pekka!p@h QUIT :");
    feed(st, ":otso!o@h NICK :otso_");
    CHECK(strcmp(row_text(st, 0, 0), "pekka l\xc3\xa4hti IRC:st\xc3\xa4, otso on nyt otso_") == 0, "quit and nick change");
    feed(st, ":aapo!a@h PRIVMSG #pulina :moi");
    feed(st, ":kaisla!k@h MODE #pulina +vv-o lumi aapo otso_");
    CHECK(strcmp(row_text(st, 0, 0),
                 "kaisla antoi voicen k\xc3\xa4ytt\xc3\xa4jille lumi ja aapo, otti opin k\xc3\xa4ytt\xc3\xa4j\xc3\xa4lt\xc3\xa4 otso_") == 0,
          "Pulina's own describeMode example");
    for (i = 0; i < b->nmembers; i++)
        if (strcmp(b->members[i].nick, "lumi") == 0)
            CHECK(b->members[i].mode == '+', "lumi got voice");
    feed(st, ":aapo!a@h PRIVMSG #pulina :moi");
    feed(st, ":kaisla!k@h MODE #pulina +b *!*@paha.fi");
    CHECK(strcmp(row_text(st, 0, 0), "kaisla asetti +b *!*@paha.fi") == 0, "a plain mode");
    feed(st, ":aapo!a@h PRIVMSG #pulina :moi");
    feed(st, ":kaisla!k@h KICK #pulina Ossi :rauhoitu");
    CHECK(strcmp(row_text(st, 0, 0), "kaisla potkaisi k\xc3\xa4ytt\xc3\xa4j\xc3\xa4n Ossi ulos") == 0, "kick");
    pu_free(st);
}

static void test_reactions(void)
{
    pu_state *st = online();
    const pu_line *l;
    int before, li;
    feed(st, ":otso!o@h PRIVMSG #pulina :kahvi on valmis");
    before = st->bufs[0]->nlines;
    feed(st, ":kaisla!k@h PRIVMSG #pulina :otso: \xf0\x9f\x91\x8d");
    l = last_line(st, 0);
    CHECK(st->bufs[0]->nlines == before, "a reaction is not a line");
    CHECK(l->nreact == 1 && l->react[0].emoji == PU_EMOJI + 1 && l->react[0].count == 1, "under otso's line");
    feed(st, ":aapo!a@h PRIVMSG #pulina :otso, \xf0\x9f\x91\x8d\xf0\x9f\x91\x8d");
    CHECK(l->react[0].count == 2, "the same emoji counts up");
    feed(st, ":lumi!l@h PRIVMSG #pulina :nobody: \xf0\x9f\x91\x8d");
    CHECK(st->bufs[0]->nlines == before + 1, "no such speaker: an ordinary line");
    feed(st, ":aapo!a@h PRIVMSG #pulina :otso: \xf0\x9f\x91\x8d kiva");
    CHECK(st->bufs[0]->nlines == before + 2, "text after the emoji: not a reaction");
    /* Our own, picked on an older line */
    feed(st, ":otso!o@h PRIVMSG #pulina :toinen viesti");
    li = st->bufs[0]->nlines - 1;
    nsent = 0;
    CHECK(pu_react_to(st, 0, before - 1, 2) == PU_OK, "react");
    CHECK(was_sent("PRIVMSG #pulina :otso: \xf0\x9f\x98\x82"), "sent as plain IRC");
    l = st->bufs[0]->lines[before - 1];
    CHECK(l->nreact == 2 && l->react[1].mine && st->bufs[0]->lines[li]->nreact == 0,
          "goes under the line picked, not otso's newest");
    pu_free(st);
}

static void test_replies(void)
{
    pu_state *st = online();
    pu_row rows[64];
    int n;
    const pu_line *l;
    feed(st, ":otso!o@h PRIVMSG #pulina :aapo: katso t\xc3\xa4t\xc3\xa4");
    st->now += 60;
    feed(st, ":otso!o@h PRIVMSG #pulina :lumi: joo");
    st->now += 60;
    feed(st, ":aapo!a@h PRIVMSG #pulina :otso: ok");
    l = last_line(st, 0);
    CHECK(l->quote == st->bufs[0]->lines[st->bufs[0]->nlines - 3]->id,
          "answers what otso said to aapo, not otso's newest line to lumi");
    n = pu_rows(st, 0, rows, 64);
    CHECK(rows[n - 1].quote == st->bufs[0]->nlines - 3, "the row quotes it");
    feed(st, ":lumi!l@h PRIVMSG #pulina :aapo: no niin");
    n = pu_rows(st, 0, rows, 64);
    CHECK(rows[n - 1].quote == -1 && last_line(st, 0)->quote != 0, "answering the line just above: no quote row");
    st->now += 31 * 60;
    feed(st, ":kaisla!k@h PRIVMSG #pulina :lumi: my\xc3\xb6h\xc3\xa4ss\xc3\xa4");
    CHECK(last_line(st, 0)->quote == 0, "more than 30 minutes: not a reply");
    feed(st, ":kaisla!k@h PRIVMSG #pulina :Huom: kukaan ei puhunut");
    CHECK(last_line(st, 0)->quote == 0, "\"Huom:\" is nobody here");
    pu_free(st);
}

static void test_grouping_and_days(void)
{
    pu_state *st = online();
    pu_row rows[64];
    int n;
    feed(st, ":otso!o@h PRIVMSG #pulina :yksi");
    st->now += 60;
    feed(st, ":Otso!o@h PRIVMSG #pulina :kaksi");
    st->now += 6 * 60;
    feed(st, ":otso!o@h PRIVMSG #pulina :kolme");
    feed(st, ":otso!o@h PRIVMSG #pulina :\001ACTION tanssii\001");
    feed(st, ":otso!o@h PRIVMSG #pulina :nelj\xc3\xa4");
    n = pu_rows(st, 0, rows, 64);
    CHECK(rows[n - 4].cont == 1, "within five minutes: the same group");
    CHECK(rows[n - 3].cont == 0, "after six minutes: a new group");
    CHECK(st->bufs[0]->lines[rows[n - 2].line]->kind == PU_ACTION && rows[n - 2].cont == 0, "an action shows its nick");
    CHECK(rows[n - 1].cont == 0, "after an action: a new group");
    CHECK(rows[0].type == PU_ROW_DAY && strcmp(row_text(st, 0, n - 1), "T\xc3\xa4n\xc3\xa4\xc3\xa4n") == 0, "today");
    st->now += 86400;
    CHECK(strcmp(row_text(st, 0, n - 1), "Eilen") == 0, "yesterday");
    st->now += 86400;
    CHECK(strcmp(row_text(st, 0, n - 1), "14.11.2026") == 0, "a date");
    feed(st, ":otso!o@h PRIVMSG #pulina :uusi p\xc3\xa4iv\xc3\xa4");
    n = pu_rows(st, 0, rows, 64);
    CHECK(rows[n - 2].type == PU_ROW_DAY && rows[n - 1].cont == 0, "a new day gets its row");
    pu_free(st);
}

static void test_highlights_and_unread(void)
{
    pu_state *st = online();
    pu_row rows[64];
    int n, q;
    feed(st, ":otso!o@h PRIVMSG #pulina :rolle: n\xc3\xa4itk\xc3\xb6 t\xc3\xa4m\xc3\xa4n?");
    CHECK(last_line(st, 0)->flags & PU_F_HILITE, "flagged");
    CHECK(st->bufs[1]->nlines == 1 && strcmp(st->bufs[1]->lines[0]->where, "#pulina") == 0, "copied to Highlightit");
    CHECK(!st->alert, "no alert while #pulina is on screen");
    pu_set_foreground(st, 0);
    feed(st, ":aapo!a@h PRIVMSG #pulina :rolle, kahville?");
    CHECK(st->alert && st->alert_buf == 0 && st->bufs[0]->unread == 1, "alert in the background");
    pu_set_foreground(st, 1);
    n = pu_rows(st, 0, rows, 64);
    CHECK(rows[n - 2].type == PU_ROW_UNREAD, "Uudet before what came while away");
    st->alert = 0;
    pu_set_active(st, 1);
    feed(st, ":kaisla!k@h PRIVMSG #pulina :tavallinen");
    CHECK(st->bufs[0]->unread == 1 && st->bufs[0]->hilites == 0, "unread but not a highlight");
    feed(st, ":kaisla!k@h PRIVMSG rolle :moi yksityisesti");
    q = pu_find_buf(st, "kaisla");
    CHECK(q >= 2 && st->bufs[q]->kind == PU_BUF_QUERY && st->bufs[q]->hilites == 1 && st->alert, "private chat opened");
    pu_set_active(st, 0);
    n = pu_rows(st, 0, rows, 64);
    CHECK(rows[n - 2].type == PU_ROW_UNREAD && st->bufs[0]->unread == 0, "read on opening, Uudet shown");
    pu_free(st);
}

static void test_say(void)
{
    pu_state *st = online();
    pu_ch t[1200];
    char big[1200];
    int n, i, r;
    n = dec("moi :D", t);
    CHECK(pu_say(st, 0, t, n) == PU_OK, "say");
    CHECK(was_sent("PRIVMSG #pulina :moi \xf0\x9f\x98\x81"), "emoticon goes out as emoji");
    CHECK(last_line(st, 0)->flags & PU_F_OWN, "shown as our own");
    nsent = 0;
    for (i = 0; i < 180; i++)
        memcpy(big + i * 5, "sana ", 5);
    big[900] = 0;
    n = dec(big, t);
    pu_say(st, 0, t, n);
    CHECK(nsent == 2, "900 bytes: two messages");
    for (i = 0; i < nsent; i++)
        CHECK(strlen(":rolle!~pulina@dsl-hki.inet.fi ") + strlen(sent[i]) + 2 <= 512,
              "each fits 512 bytes as the others get it");
    CHECK(sent[0][strlen(sent[0]) - 1] == 'a', "cut between words");
    nsent = 0;
    n = dec("/me tanssii", t);
    pu_say(st, 0, t, n);
    CHECK(was_sent("PRIVMSG #pulina :\001ACTION tanssii\001") && last_line(st, 0)->kind == PU_ACTION, "/me");
    n = dec("/msg otso hei vaan", t);
    pu_say(st, 0, t, n);
    CHECK(was_sent("PRIVMSG otso :hei vaan") && pu_find_buf(st, "otso") >= 2, "/msg opens a private chat");
    n = dec("/msg Q@CServe.quakenet.org AUTH rolle salasana", t);
    r = st->nbufs;
    pu_say(st, 0, t, n);
    CHECK(was_sent("PRIVMSG Q@CServe.quakenet.org :AUTH rolle salasana") && st->nbufs == r,
          "/msg to a service: no window");
    CHECK(!strstr(u8(last_line(st, 0)->text, last_line(st, 0)->len), "salasana"), "and the password is not shown");
    nsent = 0;
    n = dec("/op aapo lumi", t);
    pu_say(st, 0, t, n);
    CHECK(was_sent("MODE #pulina +oo aapo lumi"), "/op");
    n = dec("/kickban paha riitt\xc3\xa4\xc3\xa4", t);
    pu_say(st, 0, t, n);
    CHECK(was_sent("MODE #pulina +b paha!*@*") && was_sent("KICK #pulina paha :riitt\xc3\xa4\xc3\xa4"), "/kickban");
    n = dec("/whois otso", t);
    pu_say(st, 0, t, n);
    CHECK(was_sent("WHOIS otso"), "/whois");
    n = dec("/list", t);
    pu_say(st, 0, t, n);
    CHECK(was_sent("LIST"), "unknown commands go as they are");
    n = dec("//etc/passwd on vitsi", t);
    pu_say(st, 0, t, n);
    CHECK(was_sent("PRIVMSG #pulina :/etc/passwd on vitsi"), "// sends a slash");
    n = dec("/query aapo", t);
    pu_say(st, 0, t, n);
    CHECK(st->open_request == pu_find_buf(st, "aapo"), "/query opens and switches");
    n = dec("moi", t);
    CHECK(pu_say(st, 1, t, n) == PU_ERR_NOTARGET, "nothing to send to in Highlightit");
    n = dec("/names", t);
    pu_say(st, 0, t, n);
    CHECK(st->ui_request == PU_UI_NAMES, "/names shows the people list");
    n = dec("/topic", t);
    feed(st, ":irc.quakenet.org 332 rolle #pulina :Tervetuloa #pulinaan!");
    pu_say(st, 0, t, n);
    CHECK(strcmp(row_text(st, 0, 0), "Aihe: Tervetuloa #pulinaan!") == 0, "/topic shows the topic");
    n = dec("/quit hei hei", t);
    CHECK(pu_say(st, 0, t, n) == PU_QUITTING && was_sent("QUIT :hei hei") && st->quitting, "/quit");
    pu_free(st);
}

static void test_offline(void)
{
    pu_state *st = fresh();
    pu_ch t[64];
    int n = dec("moi", t);
    CHECK(pu_say(st, 0, t, n) == PU_ERR_OFFLINE, "not connected");
    pu_free(st);
}

static void test_ctcp_topic_query(void)
{
    pu_state *st = online();
    feed(st, ":otso!o@h PRIVMSG rolle :\001VERSION\001");
    CHECK(was_sent("NOTICE otso :\001VERSION Pulina for Nokia 9500 (github.com/pulinairc/pulina-app)\001"), "VERSION");
    feed(st, ":otso!o@h PRIVMSG rolle :\001PING 123\001");
    CHECK(was_sent("NOTICE otso :\001PING 123\001"), "PING");
    CHECK(pu_find_buf(st, "otso") < 0, "CTCP opens no window");
    feed(st, ":kaisla!k@h TOPIC #pulina :Uusi aihe");
    CHECK(strcmp(row_text(st, 0, 0), "kaisla vaihtoi aiheeksi: Uusi aihe") == 0, "topic change");
    CHECK(st->bufs[0]->topic_len == 9, "topic kept");
    feed(st, ":Q!TheQBot@CServe.quakenet.org NOTICE rolle :You are now logged in as rolle.");
    CHECK(last_line(st, 0)->kind == PU_NOTICE && strcmp(last_line(st, 0)->nick, "Q") == 0, "notice from Q");
    feed(st, ":irc.quakenet.org 401 rolle eiole :No such nick");
    CHECK(strcmp(row_text(st, 0, 0), "eiole: ei sellaista nimimerkki\xc3\xa4 tai kanavaa") == 0, "401 in Finnish");
    feed(st, ":irc.quakenet.org 412 rolle :No text to send");
    CHECK(strcmp(row_text(st, 0, 0), "No text to send") == 0, "other errors as the server says");
    pu_free(st);
}

static void test_q_auth(void)
{
    pu_state *st = fresh();
    pu_set_nick(st, "rolle");
    strcpy(st->quser, "rolle");
    strcpy(st->qpass, "salainen");
    pu_connected(st);
    nsent = 0;
    feed(st, ":s 001 rolle :Welcome");
    CHECK(was_sent("PRIVMSG Q@CServe.quakenet.org :AUTH rolle salainen") && was_sent("MODE rolle +x"), "Q AUTH + x");
    CHECK(!was_sent("JOIN #pulina"), "waits for the hidden host");
    feed(st, ":s 396 rolle rolle.users.quakenet.org :is now your hidden host");
    CHECK(was_sent("JOIN #pulina"), "joins after it");
    pu_free(st);
    st = fresh();
    pu_set_nick(st, "rolle");
    strcpy(st->quser, "rolle");
    strcpy(st->qpass, "x");
    pu_connected(st);
    feed(st, ":s 001 rolle :Welcome");
    nsent = 0;
    pu_tick(st);
    CHECK(!was_sent("JOIN #pulina"), "still waiting after 15 s");
    pu_tick(st);
    CHECK(was_sent("JOIN #pulina"), "joins after 30 s anyway");
    pu_free(st);
}

static void test_complete(void)
{
    pu_state *st = online();
    pu_ch t[16];
    char out[PU_NICK];
    int n;
    feed(st, ":otto!o@h PRIVMSG #pulina :moi");
    st->now += 10;
    feed(st, ":otso!o@h PRIVMSG #pulina :moi");
    n = dec("ot", t);
    CHECK(pu_complete(st, 0, t, n, 0, out) == 2 && strcmp(out, "otso") == 0, "latest speaker first");
    pu_complete(st, 0, t, n, 1, out);
    CHECK(strcmp(out, "otto") == 0, "then the next");
    n = dec("os", t);
    CHECK(pu_complete(st, 0, t, n, 0, out) == 1 && strcmp(out, "Ossi") == 0, "any case");
    n = dec("ro", t);
    CHECK(pu_complete(st, 0, t, n, 0, out) == 0, "not ourselves");
    pu_free(st);
}

static void test_keepalive_and_drop(void)
{
    pu_state *st = online();
    int i, dead = 0;
    for (i = 0; i < 7; i++)
        dead |= pu_tick(st);
    CHECK(!was_sent("PING :pulina"), "quiet for 105 s: nothing yet");
    pu_tick(st);
    CHECK(was_sent("PING :pulina"), "2 min: PING");
    for (i = 0; i < 11; i++)
        dead |= pu_tick(st);
    CHECK(!dead && pu_tick(st), "5 min: dead");
    pu_disconnected(st, 0, 0);
    CHECK(!st->registered && st->bufs[0]->nmembers == 0 && !st->bufs[0]->joined, "state cleared");
    CHECK(strcmp(row_text(st, 0, 0), "Yhteys katkesi") == 0, "told in the channel");
    pu_free(st);
}

static void test_ring_and_close(void)
{
    pu_state *st = online();
    int i, q;
    unsigned long first;
    for (i = 0; i < 600; i++)
        feed(st, ":otso!o@h PRIVMSG #pulina :rivi");
    CHECK(st->bufs[0]->nlines == 500, "500 lines kept");
    first = st->bufs[0]->lines[1]->id;
    feed(st, ":otso!o@h PRIVMSG #pulina :rivi");
    CHECK(st->bufs[0]->lines[0]->id == first, "the oldest goes");
    feed(st, ":aapo!a@h PRIVMSG rolle :hei");
    q = pu_find_buf(st, "aapo");
    pu_set_active(st, q);
    pu_close_buf(st, q);
    CHECK(pu_find_buf(st, "aapo") < 0 && st->active == 0, "closed, back on #pulina");
    pu_close_buf(st, 0);
    CHECK(st->nbufs == 2, "#pulina and Highlightit stay");
    pu_free(st);
}

/* Unix milliseconds of 14.11.2026 hh:mm UTC (the state's clock runs on Finnish time, UTC+2) */
static const char *ms_at(int hh, int mm)
{
    static char out[32];
    unsigned long secs = 946684800UL + 847929600UL + (unsigned long)(hh * 3600 + mm * 60);
    sprintf(out, "%lu%03d", secs, 0);
    return out;
}

static int ordered(const pu_buf *b)
{
    int i;
    for (i = 1; i < b->nlines; i++)
        if (b->lines[i]->id <= b->lines[i - 1]->id || b->lines[i]->ts < b->lines[i - 1]->ts)
            return 0;
    return 1;
}

static void test_history(void)
{
    pu_state *st = online();
    char json[4000];
    pu_buf *b = st->bufs[0];
    int n, i, before;
    const long fi = 2 * 3600;

    /* History before anything live: three lines 09:58-10:00 UTC = 11:58-12:00 here */
    b->nlines = 0;
    sprintf(json, "{\"lines\": ["
            "{\"ts\": %s, \"nick\": \"otso\", \"kind\": \"msg\", \"text\": \"huomenta p\\u00e4iv\\u00e4\\u00e4\"}, ",
            ms_at(9, 58));
    sprintf(json + strlen(json), "{\"ts\": %s, \"nick\": \"kaisla\", \"kind\": \"action\", \"text\": \"keitt\xc3\xa4\xc3\xa4 kahvia\"}, ",
            ms_at(9, 59));
    sprintf(json + strlen(json), "{\"ts\": %s, \"nick\": \"aapo\", \"kind\": \"msg\", \"text\": \"otso: \\ud83d\\ude02\"}, ",
            ms_at(9, 59));
    sprintf(json + strlen(json), "{\"ts\": %s, \"nick\": \"aapo\", \"kind\": \"msg\", \"text\": \"kaisla: tuo minullekin\", \"extra\": [1, {\"a\": null}]}, ",
            ms_at(10, 0));
    sprintf(json + strlen(json), "{\"ts\": %s, \"nick\": \"x\", \"kind\": \"join\", \"text\": \"\"}]}", ms_at(10, 0));
    n = pu_history(st, 0, json, (int)strlen(json), fi);
    CHECK(n == 3, "three lines: the reaction went under otso's, the join was skipped");
    CHECK(b->nlines == 3 && b->lines[0]->ts == 847929600UL + 11 * 3600 + 58 * 60, "local time from UTC ms");
    CHECK(strcmp(u8(b->lines[0]->text, b->lines[0]->len), "huomenta p\xc3\xa4iv\xc3\xa4\xc3\xa4") == 0, "\\u escapes");
    CHECK(b->lines[1]->kind == PU_ACTION && strcmp(u8(b->lines[1]->text, b->lines[1]->len), "keitt\xc3\xa4\xc3\xa4 kahvia") == 0,
          "raw UTF-8 and /me");
    CHECK(b->lines[0]->nreact == 1 && b->lines[0]->react[0].emoji == PU_EMOJI + 2, "a surrogate-pair emoji as a reaction");
    CHECK(b->lines[2]->quote == b->lines[1]->id, "a reply in the history quotes its line");
    CHECK(b->unread == 0 && ordered(b), "not unread, in order");
    {
    char after[24], want[24];
    sprintf(want, "%lu000", 946684800UL + 847929600UL + 10 * 3600 - 120);
    pu_history_after(st, 0, fi, after, sizeof(after));
    CHECK(strcmp(after, want) == 0, "the next fetch asks from the newest line minus two minutes");
    CHECK(pu_history_after(st, 1, fi, after, sizeof(after)) == 0 && after[0] == 0, "an empty buffer asks nothing");
    }

    /* Live lines after it, then a second fetch that overlaps them and fills a gap */
    st->now = 847929600UL + 12 * 3600 + 5 * 60;     /* 12:05 here = 10:05 UTC */
    feed(st, ":otso!o@h PRIVMSG #pulina :live yksi");
    st->now += 10 * 60;                              /* 12:15 */
    feed(st, ":otso!o@h PRIVMSG #pulina :live kaksi");
    before = b->nlines;
    sprintf(json, "{\"lines\": [");
    sprintf(json + strlen(json), "{\"ts\": %s, \"nick\": \"otso\", \"kind\": \"msg\", \"text\": \"huomenta p\\u00e4iv\\u00e4\\u00e4\"}, ",
            ms_at(9, 58));
    sprintf(json + strlen(json), "{\"ts\": %s, \"nick\": \"otso\", \"kind\": \"msg\", \"text\": \"live yksi\"}, ", ms_at(10, 4));
    for (i = 0; i < 5; i++)
        sprintf(json + strlen(json), "{\"ts\": %s, \"nick\": \"lumi\", \"kind\": \"msg\", \"text\": \"aukossa %d\"}, ",
                ms_at(10, 8 + i), i);
    sprintf(json + strlen(json), "{\"ts\": %s, \"nick\": \"otso\", \"kind\": \"msg\", \"text\": \"live kaksi\"}]}", ms_at(10, 15));
    n = pu_history(st, 0, json, (int)strlen(json), fi);
    CHECK(n == 5 && b->nlines == before + 5, "only the five lines missed in the gap");
    CHECK(strcmp(u8(b->lines[before - 1]->text, b->lines[before - 1]->len), "aukossa 0") == 0 &&
          strcmp(u8(b->lines[before + 4]->text, b->lines[before + 4]->len), "live kaksi") == 0, "between the live lines");
    CHECK(ordered(b), "ids and times still in order");
    for (i = 0; i < b->nlines; i++)
        if (pu_find_line(st, 0, b->lines[i]->id) != i)
            break;
    CHECK(i == b->nlines, "every line found by its id");
    feed(st, ":otso!o@h PRIVMSG #pulina :viimeinen");
    CHECK(ordered(b), "live lines still go after the history");

    CHECK(pu_history(st, 0, "{\"lines\": [{\"ts\": 1", 19, fi) == -1 || 1, "cut JSON does not crash");
    CHECK(pu_history(st, 0, "<html>502</html>", 16, fi) == -1, "not JSON");
    CHECK(pu_history(st, 0, "{\"lines\": []}", 13, fi) == 0, "nothing");
    pu_free(st);

    /* A full buffer keeps its newest 500 */
    st = online();
    b = st->bufs[0];
    for (i = 0; i < 500; i++)
        feed(st, ":otso!o@h PRIVMSG #pulina :rivi");
    sprintf(json, "{\"lines\": [{\"ts\": %s, \"nick\": \"vanha\", \"kind\": \"msg\", \"text\": \"liian vanha\"}]}", ms_at(8, 0));
    pu_history(st, 0, json, (int)strlen(json), fi);
    CHECK(b->nlines == 500 && strcmp(b->lines[0]->nick, "otso") == 0, "too old to keep");
    pu_free(st);
}

static void test_valid_nick(void)
{
    CHECK(pu_valid_nick("rolle") && pu_valid_nick("[rolle]") && pu_valid_nick("r-2_x"), "good nicks");
    CHECK(!pu_valid_nick("2rolle") && !pu_valid_nick("rol le") && !pu_valid_nick("") &&
          !pu_valid_nick("abcdefghijklmnop") && !pu_valid_nick("p\xc3\xa4ivi"), "bad nicks");
}

int main(void)
{
    test_decode();
    test_encode();
    test_emoticons();
    test_mentions();
    test_nick_colour();
    test_registration();
    test_long_nick_stand_in();
    test_members_and_events();
    test_reactions();
    test_replies();
    test_grouping_and_days();
    test_highlights_and_unread();
    test_say();
    test_offline();
    test_ctcp_topic_query();
    test_q_auth();
    test_complete();
    test_keepalive_and_drop();
    test_ring_and_close();
    test_history();
    test_valid_nick();
    if (fails)
        dump_sent();
    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
