/* 塔羅 v1: theme -> reader suggests count -> shuffle (gesture entropy) ->
* cut -> fan pick -> reveal -> reading. Behavioural isolation: every
* chat_send carries the whole session record + session-only instruction.
* Record lives in RAM only. */
#include <math.h>
#include <string.h>
#include "gadget.h"

GADGET_MANIFEST("{\"api\":\"1.3\",\"name\":\"tarot\",\"title\":\"塔羅\",\"icon\":\"spark\",\"color\":\"purple\",\"uses\":[\"chat.read\",\"chat.send\",\"vibration\"]}");

#define BG 0x0B0B10
#define GOLD 0xC7A252
#define PALE 0xE8E2D4
#define DIM 0x8A8578
#define CARD_BG 0x1A1626
/* Mosaico-first fixed 480x480 geometry: an intentional exception documented in
 * SPEC.md. Screen dimensions are read from sys_info for the full-screen
 * background; INFO_SAFE_INSET is deliberately never used (Mosaico reports 0). */
#define W 480
#define H 480
#define SAFE 32
#define SAFE_RIGHT (W - SAFE)
#define SAFE_BOTTOM (H - SAFE)
#define CONTENT_W (W - 2 * SAFE)
#define CONTENT_H (H - 2 * SAFE)

enum { S_THEME, S_WAIT, S_SUGGEST, S_SHUFFLE, S_GATHER, S_CUT, S_MERGE, S_FAN, S_REVEAL, S_READ };
static int32_t state;
static char record[3072]; /* session record, RAM only */
static char reply[4096]; /* last reader reply, tag stripped */
static char pending_msg[4096]; /* last reader request, reused on retry */
static int32_t wait_for; /* 1 = suggestion, 2 = reading */
static int32_t pending_op; /* chat_send operation id awaiting EV_DONE */
static int32_t send_confirmed; /* new send confirmed by EV_DONE success */
static int32_t chat_open_ok; /* chat_open() subscription is open */
static int32_t wait_failed;
static int32_t wait_error;
static int32_t wait_sent;
static int32_t wait_prev_state;
enum { WAIT_ERR_NONE, WAIT_ERR_SEND, WAIT_ERR_TIMEOUT, WAIT_ERR_READ };
static int32_t listen_until; /* voice theme only in this window */
static int32_t draw_count = 3;
static char positions[5][32];
static int32_t next_count = 3;
static char next_pos[5][32];

/* deck */
static uint8_t deck[78], rev[78];
static uint32_t entropy = 0x9E3779B9u, rng_state;
static int32_t shuffle_dist, last_x, last_y, touching;
static int32_t cut_point = 39, cut_done, cut_dragging, shuffle_prog;
static int32_t shuffle_last_milestone;
static int32_t vibration_dev;
static int32_t fan_nsel, picked[5];
static int32_t screen_w = W, screen_h = H;

/* Haptic durations for the standard vibration buzz action (ms, 1..1000). */
#define HAPTIC_SHORT_MS 30
#define HAPTIC_COMPLETE_MS 120

static int32_t clamp_i32(int32_t v, int32_t lo, int32_t hi)
{
if (v < lo) return lo;
if (v > hi) return hi;
return v;
}

static void haptic_buzz(int32_t ms)
{
    if (vibration_dev <= 0) return;
    ms = clamp_i32(ms, 1, 1000);
    const float ms_param = (float)ms;
    dev_call(vibration_dev, DEV_VIBRATION_BUZZ, &ms_param, (int32_t)sizeof ms_param, "");
}

#define TIMER_ANIM 6
#define TIMER_CHAT 7
#define CHAT_TIMEOUT_MS 45000
#define SHUFFLE_THRESHOLD 3500
#define GATHER_MS 360
#define MERGE_MS 260
#define SHUFFLE_CARD_W 64
#define SHUFFLE_CARD_H 100
#define SHUFFLE_MIN_Y 76
#define SHUFFLE_MAX_Y 292
#define SHUFFLE_AREA_TOP 64
#define SHUFFLE_AREA_BOTTOM 392
#define SHUFFLE_HOME_ROT 30
#define SHUFFLE_MAX_ROT 60
#define GATHER_X ((W - SHUFFLE_CARD_W) / 2)
#define GATHER_Y ((H - SHUFFLE_CARD_H) / 2)
#define CUT_PILE_W 110
#define CUT_PILE_H 170
#define CUT_PILE_Y 118
#define CUT_MERGED_Y 155
#define CUT_LEFT_X 64
#define CUT_RIGHT_X 306
#define CUT_TRACK_X SAFE
#define CUT_TRACK_Y 326
#define CUT_TRACK_W CONTENT_W
#define CUT_TRACK_H 10
#define CUT_TRACK_TOL 4
#define CUT_MARKER_W 18
#define CUT_MARKER_H 24
#define CUT_MARKER_Y (CUT_TRACK_Y - 7)
#define CUT_MERGE_X ((W - CUT_PILE_W) / 2)

static int32_t backs[18], back_x[18], back_y[18], back_rot[18];
static int32_t home_x[18], home_y[18], off_x[18], off_y[18], home_rot[18];
static int32_t gather_start, gather_from_x[18], gather_from_y[18], gather_from_rot[18];
static int32_t merge_start, merge_from_l, merge_from_r, merge_card_l, merge_card_r;
static int32_t anim_ticks;
static int32_t pile_l, pile_r, cut_upper_label, cut_lower_label, cut_marker;

/* paging */
static int32_t page, npages;
static char pagebuf[1200];

static const char *majors[22] = {
"愚者","魔術師","女祭司","皇后","皇帝","教皇","戀人","戰車","力量","隱者",
"命運之輪","正義","倒吊人","死神","節制","惡魔","高塔","星星","月亮","太陽","審判","世界"
};
static const char *suits[4] = { "權杖","聖杯","寶劍","錢幣"};
static const char *ranks[14] = {
"一","二","三","四","五","六","七","八","九","十","侍從","騎士","皇后","國王"
};

static void card_name(int32_t c, char *out)
{
if (c < 22) { strcpy(out, majors[c]); return;}
c -= 22;
strcpy(out, suits[c / 14]);
strcat(out, ranks[c % 14]);
}

static uint32_t rnd(void)
{
rng_state ^= rng_state << 13;
rng_state ^= rng_state >> 17;
rng_state ^= rng_state << 5;
return rng_state;
}

/* Largest UTF-8 prefix of s no longer than max bytes, at a character boundary. */
static size_t utf8_prefix_bytes(const char *s, size_t max)
{
const unsigned char *p = (const unsigned char *)s;
size_t n = max;
while (n > 0 && (p[n] & 0xC0) == 0x80) n--;
return n;
}

static void append_record(const char *s)
{
if (!s) return;
const size_t cap = sizeof record - 1;
size_t cur = strlen(record);
char *nl = strchr(record, '\n');
size_t head = nl ? (size_t)(nl - record + 1) : 0;
if (head > cap) head = cap;
size_t add = strlen(s);
if (add > cap - head) add = utf8_prefix_bytes(s, cap - head);
while (cur + add > cap) {
if (cur <= head) break;
size_t need = cur + add - cap;
if (need > cur - head) need = cur - head;
/* Prefer dropping whole lines after the preserved theme line. */
char *cutp = memchr(record + head + need, '\n', cur - (head + need));
size_t cut = cutp ? (size_t)(cutp - record) + 1 : head + need;
if (cut > cur) cut = cur;
if (cut < cur) {
const unsigned char *p = (const unsigned char *)record;
while (cut < cur && (p[cut] & 0xC0) == 0x80) cut++;
}
if (cut <= head) cut = head + 1;
if (cut > cur) cut = cur;
memmove(record + head, record + cut, cur - cut + 1);
cur -= cut - head;
}
if (cur + add > cap) add = cap - cur;
if (add) memcpy(record + cur, s, add);
record[cur + add] = 0;
}

/* ---- UI helpers ---- */
static int32_t btn_ids[16], btn_acts[16], n_btns;

static int32_t label_align(const char *text, int32_t font, int32_t color, int32_t x, int32_t y, int32_t w, int32_t align)
{
int32_t id = ui_create(W_LABEL, UI_ROOT);
ui_set_text(id, P_TEXT, text);
ui_set(id, P_TEXT_FONT, font);
ui_set(id, P_TEXT_COLOR, color);
ui_set(id, P_LONG_MODE, LONG_WRAP);
ui_set(id, P_TEXT_LINE_SPACE, 8);
ui_set(id, P_WIDTH, w);
ui_set(id, P_TEXT_ALIGN, align);
ui_set(id, P_X, x);
ui_set(id, P_Y, y);
ui_set(id, P_CLICKABLE, 0);
return id;
}

static int32_t label(const char *text, int32_t font, int32_t color, int32_t x, int32_t y, int32_t w)
{
return label_align(text, font, color, x, y, w, TEXT_ALIGN_CENTER);
}

static void button_style_h(const char *text, int32_t act, int32_t x, int32_t y, int32_t w, int32_t h, int32_t primary)
{
int32_t b = ui_create(W_BUTTON, UI_ROOT);
ui_set(b, P_X, x); ui_set(b, P_Y, y);
ui_set(b, P_WIDTH, w); ui_set(b, P_HEIGHT, h);
ui_set(b, P_BG_COLOR, primary? GOLD: CARD_BG);
ui_set(b, P_BORDER_COLOR, primary? GOLD: GOLD);
ui_set(b, P_BORDER_WIDTH, primary? 2: 1);
ui_set(b, P_RADIUS, 12);
int32_t l = ui_create(W_LABEL, b);
ui_set_text(l, P_TEXT, text);
ui_set(l, P_TEXT_FONT, FONT_20);
ui_set(l, P_TEXT_COLOR, primary? BG: PALE);
ui_align(l, ALIGN_CENTER, 0, 0);
ui_on(b, UI_CLICKED);
if (n_btns < 16) { btn_ids[n_btns] = b; btn_acts[n_btns] = act; n_btns++;}
}

static void button_h(const char *text, int32_t act, int32_t x, int32_t y, int32_t w, int32_t h)
{
button_style_h(text, act, x, y, w, h, 0);
}

static void button(const char *text, int32_t act, int32_t x, int32_t y, int32_t w)
{
button_h(text, act, x, y, w, 56);
}

#define FOOTER_Y 400
#define FOOTER_H 48
static void footer_button(const char *text, int32_t act, int32_t x, int32_t w)
{
button_h(text, act, x, FOOTER_Y, w, FOOTER_H);
}

static void footer_button_styled(const char *text, int32_t act, int32_t x, int32_t w, int32_t primary)
{
button_style_h(text, act, x, FOOTER_Y, w, FOOTER_H, primary);
}

static void screen(void)
{
ui_clean(UI_ROOT);
ui_set(UI_ROOT, P_BG_COLOR, BG);
int32_t bg = ui_create(W_OBJ, UI_ROOT);
ui_set(bg, P_X, 0); ui_set(bg, P_Y, 0);
ui_set(bg, P_WIDTH, screen_w); ui_set(bg, P_HEIGHT, screen_h);
ui_set(bg, P_BG_COLOR, BG);
ui_set(bg, P_BORDER_WIDTH, 0);
ui_set(bg, P_RADIUS, 0);
ui_set(bg, P_CLICKABLE, 0);
n_btns = 0;
}

static int32_t card_back(int32_t x, int32_t y, int32_t w, int32_t h, int32_t rot, int32_t sel)
{
int32_t c = ui_create(W_OBJ, UI_ROOT);
ui_set(c, P_X, x); ui_set(c, P_Y, y);
ui_set(c, P_WIDTH, w); ui_set(c, P_HEIGHT, h);
ui_set(c, P_BG_COLOR, CARD_BG);
ui_set(c, P_BORDER_COLOR, sel? 0xFFE9A8: GOLD);
ui_set(c, P_BORDER_WIDTH, sel? 3: 1);
ui_set(c, P_RADIUS, 8);
ui_set(c, P_CLICKABLE, 0);
ui_set(c, P_TRANSFORM_PIVOT_X, w / 2);
ui_set(c, P_TRANSFORM_PIVOT_Y, h / 2);
if (rot) ui_set(c, P_TRANSFORM_ROTATION, rot);
int32_t l = ui_create(W_LABEL, c);
ui_set_text(l, P_TEXT, "");
ui_set(l, P_TEXT_FONT, FONT_20);
ui_set(l, P_TEXT_COLOR, GOLD);
ui_align(l, ALIGN_CENTER, 0, 0);
return c;
}

/* ---- paging for long text ---- */
#define BODY_X SAFE
#define BODY_Y 72
#define BODY_W CONTENT_W
#define BODY_H 312
#define BODY_LINE_SPACE 8
#define TITLE_Y SAFE
#define COUNTER_Y 34
#define COUNTER_W 80
#define MAX_PAGES 512
static int32_t page_starts[MAX_PAGES], page_ends[MAX_PAGES];
static uint16_t cp_off[4096];
static int32_t cp_count, line_h;

static void int_text(char *out, int32_t v)
{
char tmp[12];
int32_t k = 0;
if (v < 0) { *out++ = '-'; v = -v; }
do tmp[k++] = (char)('0' + v % 10); while (v /= 10);
while (k) *out++ = tmp[--k];
*out = 0;
}

static int32_t utf8_char_len(const char *s, int32_t i, int32_t len)
{
uint8_t c = (uint8_t)s[i];
int32_t n = 1;
if ((c & 0xE0) == 0xC0) n = 2;
else if ((c & 0xF0) == 0xE0) n = 3;
else if ((c & 0xF8) == 0xF0) n = 4;
if (i + n > len) n = len - i;
return n < 1 ? 1 : n;
}

/* Height of one label with the body's line spacing. ui_text_height() measures
 * wrapped text without line spacing; each extra line adds the 8 px gap. */
static int32_t body_text_height(const char *text)
{
int32_t raw = ui_text_height(FONT_20, BODY_W, text);
if (raw < 0) return BODY_H + 1;
int32_t lines = (line_h > 0 && raw > 0) ? (raw + line_h - 1) / line_h : 1;
if (lines < 1) lines = 1;
return raw + (lines - 1) * BODY_LINE_SPACE;
}

static int32_t range_fits(int32_t s, int32_t e)
{
char saved = reply[e];
reply[e] = 0;
int32_t h = body_text_height(reply + s);
reply[e] = saved;
return h <= BODY_H;
}

/* Split reply at whole UTF-8 characters into measured pages that fit the body
 * area. Every byte of reply belongs to exactly one page. */
static void count_pages(void)
{
int32_t len = (int32_t)strlen(reply);
int32_t lh = ui_text_height(FONT_20, BODY_W, "");
line_h = lh > 0 ? lh : 1;
int32_t i = 0, n = 0;
while (i < len) {
if (n >= (int32_t)(sizeof cp_off / sizeof cp_off[0]) - 1) break;
cp_off[n++] = (uint16_t)i;
i += utf8_char_len(reply, i, len);
}
cp_off[n] = (uint16_t)len;
cp_count = n;
npages = 0;
page = 0;
if (len == 0) {
page_starts[0] = 0; page_ends[0] = 0; npages = 1;
return;
}
int32_t c = 0;
while (c < cp_count && npages < MAX_PAGES) {
int32_t s = cp_off[c];
int32_t remain = cp_count - c;
/* Exponential then binary search keeps probes near the page's size. */
int32_t good = 0, bad = remain, probe = 1;
while (probe <= remain) {
if (range_fits(s, cp_off[c + probe])) {
good = probe;
if (probe == remain) break;
probe *= 2;
if (probe > remain) probe = remain;
} else {
bad = probe;
break;
}
}
if (good == remain) {
page_starts[npages] = s; page_ends[npages] = cp_off[cp_count]; npages++;
c = cp_count;
break;
}
if (good == 0) good = 1; /* unreachable: one line fits the body */
while (good + 1 < bad) {
int32_t mid = good + (bad - good) / 2;
if (range_fits(s, cp_off[c + mid])) good = mid;
else bad = mid;
}
page_starts[npages] = s; page_ends[npages] = cp_off[c + good]; npages++;
c += good;
}
if (npages == 0) {
page_starts[0] = 0; page_ends[0] = 0; npages = 1;
} else if (c < cp_count) {
/* Unreachable for a 4 KB reply (a page always holds at least 9 bytes),
 * but never drop text even if the page table fills. */
page_ends[npages - 1] = cp_off[cp_count];
}
}

static void show_text_page(const char *title)
{
screen();
label_align(title, FONT_20, GOLD, SAFE, TITLE_Y, 300, TEXT_ALIGN_LEFT);
char dots[24];
int_text(dots, page + 1);
char *q = dots + strlen(dots);
*q++ = '/';
int_text(q, npages);
label_align(dots, FONT_16, DIM, SAFE_RIGHT - COUNTER_W, COUNTER_Y, COUNTER_W, TEXT_ALIGN_RIGHT);
int32_t s = page_starts[page], e = page_ends[page];
int32_t n = e - s;
if (n > (int32_t)sizeof pagebuf - 1) n = sizeof pagebuf - 1;
memcpy(pagebuf, reply + s, n);
pagebuf[n] = 0;
int32_t body = ui_create(W_LABEL, UI_ROOT);
ui_set_text(body, P_TEXT, pagebuf);
ui_set(body, P_TEXT_FONT, FONT_20);
ui_set(body, P_TEXT_COLOR, PALE);
ui_set(body, P_LONG_MODE, LONG_WRAP);
ui_set(body, P_TEXT_LINE_SPACE, BODY_LINE_SPACE);
ui_set(body, P_WIDTH, BODY_W);
ui_set(body, P_TEXT_ALIGN, TEXT_ALIGN_LEFT);
ui_set(body, P_X, BODY_X);
ui_set(body, P_Y, BODY_Y);
ui_set(body, P_CLICKABLE, 0);
if (page < npages - 1) {
if (page > 0) footer_button("上一頁", 90, SAFE, 120);
footer_button("下一頁", 91, SAFE_RIGHT - 120, 120);
} else if (state == S_SUGGEST) {
if (page > 0) footer_button("上一頁", 90, SAFE, 120);
footer_button("開始洗牌", 1, SAFE_RIGHT - 160, 160);
} else {
footer_button("跟建議繼續", 7, SAFE, 160);
footer_button("問新方向", 8, SAFE + 168, 140);
footer_button("完結", 9, SAFE + 316, 100);
}
}

/* ---- chat ---- */
static const char *INSTR =
"你係塔羅解讀者。只可以依據下面呢個 session 記錄解讀，"
"唔可以參考任何以往記憶、其他對話或者用戶背景。廣東話口語，直白分析，"
"唔好講廢話。";

static void msg_append(char *dst, size_t *len, size_t cap, const char *src)
{
if (!src || *len >= cap) return;
size_t add = strlen(src);
if (add > cap - *len) add = utf8_prefix_bytes(src, cap - *len);
memcpy(dst + *len, src, add);
*len += add;
dst[*len] = 0;
}

static void build_reader_message(const char *ask)
{
const size_t cap = sizeof pending_msg - 1;
size_t len = 0;
pending_msg[0] = 0;
msg_append(pending_msg, &len, cap, INSTR);
msg_append(pending_msg, &len, cap, "\n記錄：\n");
size_t ask_len = strlen(ask);
size_t fixed = len + 1 + ask_len;
size_t room = cap > fixed ? cap - fixed : 0;
size_t rec_len = strlen(record);
if (rec_len > room) rec_len = utf8_prefix_bytes(record, room);
if (rec_len) {
memcpy(pending_msg + len, record, rec_len);
len += rec_len;
pending_msg[len] = 0;
}
msg_append(pending_msg, &len, cap, "\n");
msg_append(pending_msg, &len, cap, ask);
}

static void show_wait_screen(int32_t failed)
{
screen();
card_back(W / 2 - 45, 150, 90, 140, 0, 0);
if (!failed) {
label("解讀者思考中…", FONT_20, DIM, 90, 320, 300);
} else {
const char *text = "傳送失敗，請重試";
if (wait_error == WAIT_ERR_TIMEOUT) text = "等唔到回覆，請重試";
else if (wait_error == WAIT_ERR_READ) text = "讀取失敗，請重試";
label(text, FONT_20, GOLD, SAFE, 316, CONTENT_W);
footer_button_styled("重試", 16, SAFE, 196, 1);
footer_button("返回", 17, SAFE_RIGHT - 196, 196);
}
}

static int32_t ensure_chat_open(void)
{
if (chat_open_ok) return 1;
int32_t rc = chat_open();
if (rc < 0) {
chat_open_ok = 0;
sys_log("tarot: chat open failed");
return 0;
}
chat_open_ok = 1;
return 1;
}

static void wait_send_failed(void)
{
wait_failed = 1;
wait_error = WAIT_ERR_SEND;
wait_sent = 0;
pending_op = 0;
send_confirmed = 0;
sys_timer_stop(TIMER_CHAT);
show_wait_screen(1);
}

static void wait_send_attempt(void)
{
pending_op = 0;
send_confirmed = 0;
wait_sent = 0;
wait_failed = 0;
wait_error = WAIT_ERR_NONE;
if (!ensure_chat_open()) {
wait_send_failed();
return;
}
int32_t rc = chat_send(pending_msg);
if (rc <= 0) {
sys_log("tarot: chat send failed");
wait_send_failed();
return;
}
pending_op = rc;
wait_sent = 1;
sys_timer_stop(TIMER_CHAT);
sys_timer(TIMER_CHAT, CHAT_TIMEOUT_MS, 0);
show_wait_screen(0);
}

static void send_to_reader(const char *ask)
{
wait_prev_state = state;
build_reader_message(ask);
state = S_WAIT;
wait_failed = 0;
wait_error = WAIT_ERR_NONE;
wait_sent = 0;
pending_op = 0;
send_confirmed = 0;
wait_send_attempt();
}

/* Parse [[TAROT count=N positions=a|b|c]] and strip it from reply. */
static void parse_tag(int32_t *count, char pos[5][32])
{
*count = 3;
for (int i = 0; i < 5; i++) strcpy(pos[i], "");
char *t = strstr(reply, "[[TAROT");
if (!t) return;
char *c = strstr(t, "count=");
if (c) { int32_t n = c[6] - '0'; if (n >= 1 && n <= 5) *count = n;}
char *p = strstr(t, "positions=");
if (p) {
p += 10;
int32_t idx = 0, j = 0;
while (*p && *p!= ']' && idx < 5) {
if (*p == '|') { pos[idx][j] = 0; idx++; j = 0; p++;}
else if (j < 30) pos[idx][j++] = *p++;
else p++;
}
if (idx < 5) pos[idx][j] = 0;
}
*t = 0; /* strip tag */
int32_t len = strlen(reply);
while (len > 0 && (reply[len - 1] == '\n' || reply[len - 1] == ' ')) reply[--len] = 0;
}

static void on_reply(void)
{
sys_timer_stop(TIMER_CHAT);
pending_op = 0;
send_confirmed = 0;
wait_failed = 0;
wait_error = WAIT_ERR_NONE;
wait_sent = 0;
if (wait_for == 1) {
parse_tag(&draw_count, positions);
append_record("解讀者建議：");
append_record(reply);
append_record("\n");
count_pages();
state = S_SUGGEST;
show_text_page("點切入");
} else if (wait_for == 2) {
parse_tag(&next_count, next_pos);
/* last line before tag may carry next direction; keep whole reply */
append_record("解讀：");
append_record(reply);
append_record("\n");
count_pages();
state = S_READ;
show_text_page("解讀");
}
wait_for = 0;
}

/* ---- screens ---- */
static const char *cats[5] = { "感情", "事業", "財務", "健康", "其他"};

static void show_theme(void)
{
state = S_THEME;
screen();
label("塔羅", FONT_20, GOLD, 90, SAFE, 300);
label("今日想問咩？", FONT_20, PALE, 90, 76, 300);
for (int i = 0; i < 5; i++)
button(cats[i], 10 + i, 140, 124 + i * 58, 200);
label("或者㩒住 talk button 講", FONT_16, DIM, 90, 424, 300);
muse_talk_key(1);
}

static void finalize_shuffle(void)
{
rng_state = entropy ^ (uint32_t)sys_random();
if (!rng_state) rng_state = 0x1234567;
for (int i = 0; i < 78; i++) { deck[i] = i; rev[i] = rnd() & 1;}
for (int i = 77; i > 0; i--) {
int32_t j = rnd() % (i + 1);
uint8_t t = deck[i]; deck[i] = deck[j]; deck[j] = t;
t = rev[i]; rev[i] = rev[j]; rev[j] = t;
}
}

static int32_t isqrt32(int32_t v)
{
if (v <= 0) return 0;
int32_t x = v, y = (x + 1) / 2;
while (y < x) { x = y; y = (x + v / x) / 2; }
return x;
}

static int32_t approach(int32_t cur, int32_t target, int32_t div)
{
int32_t diff = target - cur;
if (!diff) return cur;
int32_t step = diff / div;
if (!step) step = diff > 0 ? 1 : -1;
return cur + step;
}

static void shuffle_set_progress(int32_t pct)
{
pct = clamp_i32(pct, 0, 100);
char buf[32] = "洗牌進度 ";
int_text(buf + strlen(buf), pct);
strcat(buf, "%");
if (shuffle_prog) ui_set_text(shuffle_prog, P_TEXT, buf);
}

static void shuffle_progress_hook(int32_t pct)
{
for (int32_t milestone = 25; milestone <= 75; milestone += 25) {
if (pct >= milestone && shuffle_last_milestone < milestone) {
shuffle_last_milestone = milestone;
haptic_buzz(HAPTIC_SHORT_MS);
}
}
}

/* Half width/height of a centered card's rotated bounding box, rounded up so
 * an integer-positioned card never crosses the safe rect. */
static void rotated_half_extents(int32_t w, int32_t h, int32_t rot, int32_t *half_w, int32_t *half_h)
{
if (!rot) { *half_w = (w + 1) / 2; *half_h = (h + 1) / 2; return; }
float rad = (float)rot * (3.14159265f / 180.0f);
float c = cosf(rad), sn = sinf(rad);
if (c < 0) c = -c;
if (sn < 0) sn = -sn;
*half_w = (int32_t)ceilf(((float)w * c + (float)h * sn) * 0.5f);
*half_h = (int32_t)ceilf(((float)w * sn + (float)h * c) * 0.5f);
}

static void shuffle_place_card(int32_t i, int32_t x, int32_t y, int32_t rot)
{
int32_t hw, hh;
rotated_half_extents(SHUFFLE_CARD_W, SHUFFLE_CARD_H, rot, &hw, &hh);
int32_t cx = clamp_i32(x + SHUFFLE_CARD_W / 2, SAFE + hw, SAFE_RIGHT - hw);
int32_t cy = clamp_i32(y + SHUFFLE_CARD_H / 2, SHUFFLE_AREA_TOP + hh, SHUFFLE_AREA_BOTTOM - hh);
x = cx - SHUFFLE_CARD_W / 2;
y = cy - SHUFFLE_CARD_H / 2;
back_x[i] = x; back_y[i] = y; back_rot[i] = rot;
if (backs[i]) {
ui_set(backs[i], P_X, x);
ui_set(backs[i], P_Y, y);
ui_set(backs[i], P_TRANSFORM_ROTATION, rot);
}
}

static void show_shuffle(void)
{
state = S_SHUFFLE;
shuffle_dist = 0;
shuffle_last_milestone = 0;
touching = 0;
cut_done = 0;
cut_point = 39;
sys_timer_stop(TIMER_ANIM);
screen();
label("洗下啲牌，諗住你條問題", FONT_20, PALE, SAFE, SAFE, CONTENT_W);
rng_state = entropy ^ (uint32_t)sys_random() ^ 0xA5A5A5A5u;
for (int i = 0; i < 18; i++) {
int32_t col = i % 6, row = i / 6;
int32_t x = clamp_i32(SAFE + col * 70 + (int32_t)(rnd() % 5) - 2,
                      SAFE, SAFE_RIGHT - SHUFFLE_CARD_W);
int32_t y = clamp_i32(78 + row * 105 + (int32_t)(rnd() % 7) - 3,
                      SHUFFLE_MIN_Y, SHUFFLE_MAX_Y);
int32_t rot = (int32_t)(rnd() % (2 * SHUFFLE_HOME_ROT + 1)) - SHUFFLE_HOME_ROT;
home_x[i] = x; home_y[i] = y; home_rot[i] = rot;
off_x[i] = 0; off_y[i] = 0;
backs[i] = card_back(x, y, SHUFFLE_CARD_W, SHUFFLE_CARD_H, rot, 0);
shuffle_place_card(i, x, y, rot);
}
shuffle_prog = label("洗牌進度 0%", FONT_16, GOLD, SAFE, 415, 280);
footer_button("跳過", 2, SAFE_RIGHT - 120, 120);
}

static void shuffle_candidate_center(int32_t i, int32_t hw, int32_t hh, int32_t *cx, int32_t *cy)
{
int32_t x = home_x[i] + off_x[i] + SHUFFLE_CARD_W / 2;
int32_t y = home_y[i] + off_y[i] + SHUFFLE_CARD_H / 2;
*cx = clamp_i32(x, SAFE + hw, SAFE_RIGHT - hw);
*cy = clamp_i32(y, SHUFFLE_AREA_TOP + hh, SHUFFLE_AREA_BOTTOM - hh);
}

static void shuffle_react(int32_t a, int32_t b, int32_t dx, int32_t dy)
{
int32_t energy = (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);
if (energy > 60) energy = 60;
const int32_t radius = 210;
int32_t dragx = clamp_i32(dx, -40, 40);
int32_t dragy = clamp_i32(dy, -40, 40);
int32_t nr[18];
for (int i = 0; i < 18; i++) {
int32_t cx = home_x[i] + SHUFFLE_CARD_W / 2;
int32_t cy = home_y[i] + SHUFFLE_CARD_H / 2;
int32_t ddx = cx - a, ddy = cy - b;
int32_t dist2 = ddx * ddx + ddy * ddy;
int32_t tx = 0, ty = 0, trot = home_rot[i];
if (dist2 < radius * radius) {
if (dist2 < 4) {
int32_t fx = (i % 3) - 1, fy = ((i / 3) % 3) - 1;
if (!fx && !fy) fx = 1;
ddx = fx * 12; ddy = fy * 12;
dist2 = ddx * ddx + ddy * ddy;
}
int32_t dist = isqrt32(dist2);
if (dist < 1) dist = 1;
int32_t dirx = ddx * 64 / dist;
int32_t diry = ddy * 64 / dist;
int32_t prox = radius - dist;
int32_t mag = 8 + prox / 4;
if (mag > 44) mag = 44;
if (mag < 4) mag = 4;
int32_t sign = (i & 1) ? 1 : -1;
int32_t swirl = mag * 2 / 3;
/* Local slide/swirl around the finger plus a push in the drag direction. */
tx = (dirx * mag - diry * sign * swirl) / 64 + dragx / 2;
ty = (diry * mag + dirx * sign * swirl) / 64 + dragy / 2;
int32_t delta = 12 + mag + energy / 3;
if (delta > 55) delta = 55;
trot = clamp_i32(home_rot[i] + sign * delta, -SHUFFLE_MAX_ROT, SHUFFLE_MAX_ROT);
}
off_x[i] = approach(off_x[i], tx, 2);
off_y[i] = approach(off_y[i], ty, 2);
nr[i] = approach(back_rot[i], trot, 2);
}
/* Keep neighboring cards visually separate after the local swirl. */
const int32_t min_sep = 24;
int32_t hw[18], hh[18];
for (int i = 0; i < 18; i++)
rotated_half_extents(SHUFFLE_CARD_W, SHUFFLE_CARD_H, nr[i], &hw[i], &hh[i]);
for (int iter = 0; iter < 4; iter++) {
int32_t px[18], py[18];
for (int i = 0; i < 18; i++)
shuffle_candidate_center(i, hw[i], hh[i], &px[i], &py[i]);
for (int i = 0; i < 18; i++) {
for (int j = i + 1; j < 18; j++) {
int32_t ddx = px[i] - px[j], ddy = py[i] - py[j];
int32_t dist2 = ddx * ddx + ddy * ddy;
if (dist2 >= min_sep * min_sep) continue;
int32_t dist = isqrt32(dist2);
if (dist < 1) {
ddx = (i < j) ? 64 : -64;
ddy = ((i + j) & 1) ? 45 : -45;
dist = 90;
}
int32_t push = (min_sep - dist + 1) / 2;
if (push < 1) push = 1;
int32_t mx = (ddx * push) / dist;
int32_t my = (ddy * push) / dist;
if (!mx && !my) mx = (i < j) ? push : -push;
off_x[i] = clamp_i32(off_x[i] + mx, -160, 160);
off_y[i] = clamp_i32(off_y[i] + my, -160, 160);
off_x[j] = clamp_i32(off_x[j] - mx, -160, 160);
off_y[j] = clamp_i32(off_y[j] - my, -160, 160);
shuffle_candidate_center(i, hw[i], hh[i], &px[i], &py[i]);
shuffle_candidate_center(j, hw[j], hh[j], &px[j], &py[j]);
}
}
}
for (int i = 0; i < 18; i++)
shuffle_place_card(i, home_x[i] + off_x[i], home_y[i] + off_y[i], nr[i]);
}

static void show_cut(void);

static void start_gather(void)
{
if (state != S_SHUFFLE) return;
state = S_GATHER;
shuffle_dist = SHUFFLE_THRESHOLD;
shuffle_set_progress(100);
shuffle_progress_hook(100);
haptic_buzz(HAPTIC_COMPLETE_MS);
finalize_shuffle();
gather_start = sys_millis();
anim_ticks = 0;
for (int i = 0; i < 18; i++) {
gather_from_x[i] = back_x[i];
gather_from_y[i] = back_y[i];
gather_from_rot[i] = back_rot[i];
}
sys_timer(TIMER_ANIM, 16, 1);
}

static int32_t animation_elapsed(int32_t now, int32_t start)
{
anim_ticks++;
int32_t elapsed = now - start;
if (elapsed < anim_ticks * 16) elapsed = anim_ticks * 16;
if (elapsed < 0) elapsed = 0;
return elapsed;
}

static void tick_gather(int32_t now)
{
int32_t elapsed = animation_elapsed(now, gather_start);
if (elapsed >= GATHER_MS) {
sys_timer_stop(TIMER_ANIM);
for (int i = 0; i < 18; i++) shuffle_place_card(i, GATHER_X, GATHER_Y, 0);
show_cut();
return;
}
int32_t t = elapsed * 1000 / GATHER_MS;
for (int i = 0; i < 18; i++) {
int32_t x = gather_from_x[i] + ((GATHER_X - gather_from_x[i]) * t) / 1000;
int32_t y = gather_from_y[i] + ((GATHER_Y - gather_from_y[i]) * t) / 1000;
int32_t rot = gather_from_rot[i] * (1000 - t) / 1000;
shuffle_place_card(i, x, y, rot);
}
}

static int32_t cut_from_x(int32_t x)
{
int32_t off = clamp_i32(x - SAFE, 0, CONTENT_W - 1);
return 1 + off * 76 / (CONTENT_W - 1);
}

static int32_t in_cut_pile_area(int32_t x, int32_t y)
{
return x >= SAFE && x <= SAFE_RIGHT &&
       y >= CUT_PILE_Y && y <= CUT_TRACK_Y + CUT_TRACK_H;
}

static int32_t cut_marker_x(void)
{
return CUT_TRACK_X + (cut_point - 1) * (CUT_TRACK_W - CUT_MARKER_W) / 76;
}

static int32_t on_cut_knob(int32_t x, int32_t y)
{
int32_t mx = cut_marker_x();
return x >= mx - CUT_TRACK_TOL &&
       x <= mx + CUT_MARKER_W + CUT_TRACK_TOL &&
       y >= CUT_MARKER_Y - CUT_TRACK_TOL &&
       y <= CUT_MARKER_Y + CUT_MARKER_H + CUT_TRACK_TOL;
}

static int32_t on_cut_track(int32_t x, int32_t y)
{
if (on_cut_knob(x, y)) return 1;
return x >= CUT_TRACK_X - CUT_TRACK_TOL &&
       x <= CUT_TRACK_X + CUT_TRACK_W + CUT_TRACK_TOL &&
       y >= CUT_TRACK_Y - CUT_TRACK_TOL &&
       y <= CUT_TRACK_Y + CUT_TRACK_H + CUT_TRACK_TOL;
}

static void update_cut_ui(void)
{
if (cut_done || !cut_upper_label) return;
char buf[32] = "上堆 ";
int_text(buf + strlen(buf), cut_point);
ui_set_text(cut_upper_label, P_TEXT, buf);
strcpy(buf, "下堆 ");
int_text(buf + strlen(buf), 78 - cut_point);
ui_set_text(cut_lower_label, P_TEXT, buf);
if (cut_marker) {
int32_t x = cut_marker_x();
ui_set(cut_marker, P_X, x);
}
}

static void cut_set(int32_t v)
{
cut_point = clamp_i32(v, 1, 77);
update_cut_ui();
}

static void show_cut(void)
{
state = S_CUT;
cut_dragging = 0;
sys_timer_stop(TIMER_ANIM);
screen();
cut_upper_label = cut_lower_label = cut_marker = 0;
label("切牌", FONT_20, GOLD, SAFE, SAFE, CONTENT_W);
label(cut_done ? "已合併，可以再切或者抽牌" : "拖牌堆或滑桿揀切點，㩒切牌確認",
      FONT_16, cut_done ? GOLD : DIM, SAFE, 64, CONTENT_W);
if (!cut_done) {
pile_l = card_back(CUT_LEFT_X, CUT_PILE_Y, CUT_PILE_W, CUT_PILE_H, 0, 0);
pile_r = card_back(CUT_RIGHT_X, CUT_PILE_Y, CUT_PILE_W, CUT_PILE_H, 0, 1);
cut_upper_label = label_align("上堆", FONT_16, GOLD, CUT_LEFT_X - 10, 294, CUT_PILE_W + 20, TEXT_ALIGN_CENTER);
cut_lower_label = label_align("下堆", FONT_16, GOLD, CUT_RIGHT_X - 10, 294, CUT_PILE_W + 20, TEXT_ALIGN_CENTER);
int32_t tr = ui_create(W_OBJ, UI_ROOT);
ui_set(tr, P_X, CUT_TRACK_X); ui_set(tr, P_Y, CUT_TRACK_Y);
ui_set(tr, P_WIDTH, CUT_TRACK_W); ui_set(tr, P_HEIGHT, CUT_TRACK_H);
ui_set(tr, P_BG_COLOR, CARD_BG); ui_set(tr, P_BORDER_COLOR, GOLD);
ui_set(tr, P_BORDER_WIDTH, 1); ui_set(tr, P_RADIUS, 5);
ui_set(tr, P_CLICKABLE, 0);
cut_marker = ui_create(W_OBJ, UI_ROOT);
ui_set(cut_marker, P_Y, CUT_MARKER_Y);
ui_set(cut_marker, P_WIDTH, CUT_MARKER_W); ui_set(cut_marker, P_HEIGHT, CUT_MARKER_H);
ui_set(cut_marker, P_BG_COLOR, GOLD); ui_set(cut_marker, P_RADIUS, 8);
ui_set(cut_marker, P_CLICKABLE, 0);
update_cut_ui();
footer_button_styled("切牌", 3, SAFE, 196, 1);
footer_button_styled("抽牌", 4, 252, 196, 0);
} else {
card_back(CUT_MERGE_X, CUT_MERGED_Y, CUT_PILE_W, CUT_PILE_H, 0, 1);
footer_button_styled("再切一次", 15, SAFE, 196, 0);
footer_button_styled("抽牌", 4, 252, 196, 1);
}
}

static void show_cut_merge(void)
{
state = S_MERGE;
cut_dragging = 0;
merge_start = sys_millis();
anim_ticks = 0;
merge_from_l = CUT_LEFT_X;
merge_from_r = CUT_RIGHT_X;
sys_timer_stop(TIMER_ANIM);
screen();
label("切牌", FONT_20, GOLD, SAFE, SAFE, CONTENT_W);
label("合併牌堆…", FONT_16, GOLD, SAFE, 64, CONTENT_W);
merge_card_l = card_back(merge_from_l, CUT_PILE_Y, CUT_PILE_W, CUT_PILE_H, 0, 0);
merge_card_r = card_back(merge_from_r, CUT_PILE_Y, CUT_PILE_W, CUT_PILE_H, 0, 1);
pile_l = merge_card_l; pile_r = merge_card_r;
sys_timer(TIMER_ANIM, 16, 1);
}

static void tick_merge(int32_t now)
{
int32_t elapsed = animation_elapsed(now, merge_start);
if (elapsed >= MERGE_MS) {
sys_timer_stop(TIMER_ANIM);
cut_done = 1;
show_cut();
return;
}
int32_t t = elapsed * 1000 / MERGE_MS;
int32_t lx = merge_from_l + ((CUT_MERGE_X - merge_from_l) * t) / 1000;
int32_t rx = merge_from_r + ((CUT_MERGE_X - merge_from_r) * t) / 1000;
int32_t y = CUT_PILE_Y + ((CUT_MERGED_Y - CUT_PILE_Y) * t) / 1000;
ui_set(merge_card_l, P_X, lx); ui_set(merge_card_l, P_Y, y);
ui_set(merge_card_r, P_X, rx); ui_set(merge_card_r, P_Y, y);
}

static int32_t fan_x(int32_t i) { return SAFE + 9 + (i % 13) * 30;}
static int32_t fan_y(int32_t i) { return 100 + (i / 13) * 46;}

static void show_fan(void)
{
state = S_FAN;
screen();
char buf[40] = "揀牌 已揀 ";
char s[4] = { '0' + (char)fan_nsel, '/', '0' + (char)draw_count, 0};
strcat(buf, s);
label(buf, FONT_20, PALE, 90, SAFE, 300);
for (int i = 0; i < 78; i++) {
int32_t sel = 0;
for (int j = 0; j < fan_nsel; j++) if (picked[j] == i) sel = 1;
card_back(fan_x(i), fan_y(i) - (sel? 14: 0), 30, 46,
(i % 13 - 6) * 4, sel);
}
if (fan_nsel == draw_count) footer_button("開牌", 5, 160, 160);
}

static void show_reveal(void)
{
state = S_REVEAL;
screen();
label("開牌", FONT_20, GOLD, 190, SAFE, 100);
static const int32_t lay[5][5][2] = {
{{190,140}},
{{110,140},{260,140}},
{{40,140},{190,140},{340,140}},
{{40,74},{190,74},{340,74},{190,238}},
{{40,74},{190,74},{340,74},{110,238},{270,238}}
};
int32_t cw = draw_count <= 2? 110: 100, ch = draw_count <= 2? 170: 150;
for (int i = 0; i < draw_count; i++) {
int32_t di = picked[i]; /* fan slot -> deck index */
int32_t x = lay[draw_count - 1][i][0], y = lay[draw_count - 1][i][1];
if (positions[i][0]) {
int32_t lx = x - 10, lw = cw + 20;
if (lx < SAFE) lx = SAFE;
if (lx + lw > SAFE_RIGHT) lw = SAFE_RIGHT - lx;
label(positions[i], FONT_16, GOLD, lx, y - 28, lw);
}
int32_t c = ui_create(W_OBJ, UI_ROOT);
ui_set(c, P_X, x); ui_set(c, P_Y, y);
ui_set(c, P_WIDTH, cw); ui_set(c, P_HEIGHT, ch);
ui_set(c, P_BG_COLOR, 0x241E38);
ui_set(c, P_BORDER_COLOR, GOLD);
ui_set(c, P_BORDER_WIDTH, 1);
ui_set(c, P_RADIUS, 8);
ui_set(c, P_CLICKABLE, 0);
if (rev[di]) {
ui_set(c, P_TRANSFORM_PIVOT_X, cw / 2);
ui_set(c, P_TRANSFORM_PIVOT_Y, ch / 2);
ui_set(c, P_TRANSFORM_ROTATION, 180);
}
char name[32];
card_name(deck[di], name);
int32_t l = ui_create(W_LABEL, c);
ui_set_text(l, P_TEXT, name);
ui_set(l, P_TEXT_FONT, FONT_20);
ui_set(l, P_TEXT_COLOR, PALE);
ui_set(l, P_WIDTH, cw - 8);
ui_set(l, P_TEXT_ALIGN, TEXT_ALIGN_CENTER);
ui_set(l, P_LONG_MODE, LONG_WRAP);
ui_align(l, ALIGN_CENTER, 0, 0);
}
footer_button("解讀", 6, 160, 160);
}

static void ask_reading(void)
{
char ask[512] = "今輪抽到：";
for (int i = 0; i < draw_count; i++) {
int32_t di = picked[i];
char name[32];
card_name(deck[di], name);
strcat(ask, positions[i][0]? positions[i]: "位置");
strcat(ask, "=");
strcat(ask, name);
strcat(ask, rev[di]? "（逆位）": "（正位）");
strcat(ask, "；");
}
append_record(ask);
append_record("\n");
strcat(ask, "請解讀，尾段建議新方向同新抽牌數，"
"最後一行只寫 [[TAROT count=N positions=位置1|位置2]] 格式標記。");
wait_for = 2;
send_to_reader(ask);
}

static void ask_suggestion(const char *theme)
{
append_record("主題：");
append_record(theme);
append_record("\n");
wait_for = 1;
send_to_reader("請講點切入呢個主題，建議抽幾多張（1-5）同每個位置代表咩，"
"最後一行只寫 [[TAROT count=N positions=位置1|位置2]] 格式標記。");
}

static void act(int32_t a)
{
if (a >= 10 && a < 15) { ask_suggestion(cats[a - 10]); return;}
switch (a) {
case 1: show_shuffle(); break;
case 2:
if (state == S_SHUFFLE) {
haptic_buzz(HAPTIC_COMPLETE_MS);
finalize_shuffle();
show_cut();
} else if (state == S_GATHER) {
sys_timer_stop(TIMER_ANIM);
show_cut();
}
break;
case 3: {
if (state != S_CUT || cut_done) break;
uint8_t td[78], tr[78];
for (int i = 0; i < 78; i++) {
td[i] = deck[(i + cut_point) % 78];
tr[i] = rev[(i + cut_point) % 78];
}
memcpy(deck, td, 78); memcpy(rev, tr, 78);
haptic_buzz(HAPTIC_SHORT_MS);
show_cut_merge();
break;
}
case 15:
if (state == S_CUT && cut_done) { cut_done = 0; show_cut(); }
break;
case 4: fan_nsel = 0; show_fan(); break;
case 5: show_reveal(); break;
case 6: ask_reading(); break;
case 7: /* follow suggestion: new round, reshuffle */
draw_count = next_count;
memcpy(positions, next_pos, sizeof positions);
fan_nsel = 0;
show_shuffle();
break;
case 8: show_theme(); break;
case 9: sys_exit(); break;
case 16:
if (state == S_WAIT && wait_failed) wait_send_attempt();
break;
case 17:
if (state == S_WAIT && wait_failed) {
sys_timer_stop(TIMER_CHAT);
wait_for = 0;
pending_op = 0;
send_confirmed = 0;
wait_failed = 0;
wait_error = WAIT_ERR_NONE;
wait_sent = 0;
if (wait_prev_state == S_REVEAL) show_reveal();
else show_theme();
}
break;
case 90: page--; break;
case 91: page++; break;
}
if (a == 90 || a == 91) {
if (state == S_SUGGEST) show_text_page("點切入");
else if (state == S_READ) show_text_page("解讀");
}
}

GADGET_EXPORT(on_start) void on_start(void)
{
int32_t sw = sys_info(INFO_SCREEN_WIDTH);
int32_t sh = sys_info(INFO_SCREEN_HEIGHT);
screen_w = sw > 0 ? sw : W;
screen_h = sh > 0 ? sh : H;
vibration_dev = dev_find(DEV_VIBRATION);
if (vibration_dev <= 0) vibration_dev = 0;
record[0] = 0;
chat_open_ok = 0;
send_confirmed = 0;
wait_sent = 0;
pending_op = 0;
wait_failed = 0;
wait_error = WAIT_ERR_NONE;
ensure_chat_open();
show_theme();
sys_log("tarot: started");
}

GADGET_EXPORT(on_event) void on_event(int32_t type, int32_t a, int32_t b)
{
if (type == EV_UI && b == UI_CLICKED) {
for (int i = 0; i < n_btns; i++)
if (btn_ids[i] == a) { act(btn_acts[i]); return;}
} else if (type == EV_TOUCH_DOWN) {
touching = 1; last_x = a; last_y = b;
cut_dragging = 0;
if (state == S_CUT && !cut_done) {
int32_t track_hit = on_cut_track(a, b);
if (track_hit) cut_set(cut_from_x(a));
cut_dragging = track_hit || in_cut_pile_area(a, b);
}
if (state == S_FAN) {
int32_t best = -1, bd = 34 * 34;
for (int i = 0; i < 78; i++) {
int32_t dx = a - (fan_x(i) + 15), dy = b - (fan_y(i) + 23);
int32_t d = dx * dx + dy * dy;
if (d < bd) { bd = d; best = i;}
}
if (best >= 0) {
int32_t found = -1;
for (int j = 0; j < fan_nsel; j++) if (picked[j] == best) found = j;
if (found >= 0) {
for (int j = found; j < fan_nsel - 1; j++) picked[j] = picked[j + 1];
fan_nsel--;
} else if (fan_nsel < draw_count) {
picked[fan_nsel++] = best;
haptic_buzz(HAPTIC_SHORT_MS);
}
show_fan();
}
}
} else if (type == EV_TOUCH_MOVE) {
if (state == S_SHUFFLE && touching) {
int32_t dx = a - last_x, dy = b - last_y;
shuffle_dist += (dx < 0? -dx: dx) + (dy < 0? -dy: dy);
entropy = entropy * 33u ^ ((uint32_t)a * 73856093u ^ (uint32_t)b * 19349663u ^ (uint32_t)sys_millis());
last_x = a; last_y = b;
if (shuffle_dist >= SHUFFLE_THRESHOLD) {
start_gather();
} else {
int32_t pct = shuffle_dist * 100 / SHUFFLE_THRESHOLD;
shuffle_set_progress(pct);
shuffle_progress_hook(pct);
shuffle_react(a, b, dx, dy);
}
} else if (state == S_CUT && touching && cut_dragging && !cut_done) {
cut_set(cut_from_x(a));
}
} else if (type == EV_TOUCH_UP) {
touching = 0;
cut_dragging = 0;
} else if (type == EV_GESTURE && (state == S_SUGGEST || state == S_READ)) {
if (a == GESTURE_LEFT && page < npages - 1) act(91);
else if (a == GESTURE_RIGHT && page > 0) act(90);
} else if (type == EV_TIMER && a == TIMER_ANIM) {
int32_t now = sys_millis();
if (state == S_GATHER) tick_gather(now);
else if (state == S_MERGE) tick_merge(now);
} else if (type == EV_TIMER && a == TIMER_CHAT) {
if (state == S_WAIT && !wait_failed) {
sys_log("tarot: chat reply timeout");
wait_failed = 1;
wait_error = WAIT_ERR_TIMEOUT;
pending_op = 0;
show_wait_screen(1);
}
} else if (type == EV_DONE) {
if (state == S_WAIT && pending_op > 0 && a == pending_op) {
pending_op = 0;
if (b < 0) {
send_confirmed = 0;
if (!wait_failed) {
sys_log("tarot: chat send failed");
wait_send_failed();
}
} else {
send_confirmed = 1;
}
}
} else if (type == EV_MUSE) {
if (a == MUSE_LISTENING && state == S_THEME) listen_until = sys_millis() + 30000;
} else if (type == EV_CHAT) {
if ((a == CHAT_TEXT || (a == CHAT_BUSY && b != 0)) &&
    state == S_WAIT && wait_sent && !wait_failed) {
/* Live activity on a streaming reply extends the reply wait. */
sys_timer(TIMER_CHAT, CHAT_TIMEOUT_MS, 0);
} else if (a == CHAT_DONE && state == S_WAIT && wait_sent) {
if (!send_confirmed) {
sys_log("tarot: chat done ignored before send confirmed");
} else if (chat_info(b, CHAT_INFO_ROLE) != ROLE_MUSE) {
sys_log("tarot: chat done ignored non-muse role");
} else {
int32_t n = chat_text(b, 0, reply, sizeof reply - 1);
if (n > 0) {
reply[n] = 0;
on_reply();
} else if (n == 0) {
sys_log("tarot: chat done ignored empty reply");
} else {
sys_log("tarot: chat read failed");
if (!wait_failed) {
wait_failed = 1;
wait_error = WAIT_ERR_READ;
wait_sent = 0;
pending_op = 0;
send_confirmed = 0;
sys_timer_stop(TIMER_CHAT);
show_wait_screen(1);
}
}
}
} else if (a == CHAT_MESSAGE && state == S_THEME) {
/* voice theme: only right after gadget itself listened (talk button);
 * other chat messages (phone etc.) are ignored */
if (chat_info(b, CHAT_INFO_ROLE) == ROLE_USER && listen_until && sys_millis() - listen_until < 0) {
listen_until = 0;
char t[256];
int32_t n = chat_text(b, 0, t, sizeof t - 1);
if (n > 0) { t[n] = 0; ask_suggestion(t);}
}
}
}
}
