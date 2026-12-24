/* Host harness for the Tarot Muse app: compiles the production app against a
 * fake gadget API and drives it only through exported callbacks and fake UI
 * objects, so layout, pagination and navigation are checked without a board. */
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "gadget.h"
#include "../tarot.c"

/* ---- Fake gadget state ---- */
#define FAKE_MAX_OBJ 512
#define FAKE_MAX_TEXT 4096
#define FAKE_SCREEN_W 480
#define FAKE_SCREEN_H 480
#define TEST_SAFE 32
#define TEST_SAFE_RIGHT (FAKE_SCREEN_W - TEST_SAFE)
#define TEST_SAFE_BOTTOM (FAKE_SCREEN_H - TEST_SAFE)

typedef struct {
    int active;
    int type;
    int parent;
    int props[256];
    int on_events;
    char *text;
} fake_obj_t;

static fake_obj_t obj[FAKE_MAX_OBJ];
static int next_obj;
static int safe_inset_queries;
static int screen_width_queries;
static int screen_height_queries;
static int exited;
static char reply_text[FAKE_MAX_TEXT];
static char last_sent[FAKE_MAX_TEXT];
static int chat_sends;
static int chat_opens;
static int chat_send_fail_code;
static int chat_open_fail_times;
static int chat_open_fail_code;
static int chat_read_fail;
static int chat_op_counter;
static int fake_chat_role;
#define FAKE_MAX_LOGS 64
static char log_lines[FAKE_MAX_LOGS][200];
static int log_count;
static int ticks;
static int fake_now;
static int timer_id, timer_ms, timer_repeat;
static int tmr_active[9], tmr_due[9], tmr_period[9], tmr_repeat[9];
static int listened;
static uint32_t fake_random_state;

/* ---- Fake vibration device ---- */
#define FAKE_VIBRATION_HANDLE 42
#define FAKE_MAX_HAPTICS 32
typedef struct {
    int32_t device;
    int32_t action;
    float ms;
    int32_t params_len;
    int text_empty;
} fake_haptic_t;

static int fake_vibration_absent;
static int vibration_present;
static int dev_find_calls;
static int dev_find_vibration_calls;
static int dev_call_count;
static int dev_call_invalid;
static int dev_call_bad_args;
static fake_haptic_t haptic[FAKE_MAX_HAPTICS];

static void *xmalloc(size_t n)
{
    void *p = malloc(n);
    assert(p);
    return p;
}

static char *xstrdup(const char *s)
{
    size_t n = strlen(s) + 1;
    char *p = xmalloc(n);
    memcpy(p, s, n);
    return p;
}

static void fake_reset(void)
{
    for (int i = 0; i < FAKE_MAX_OBJ; i++) {
        free(obj[i].text);
        memset(&obj[i], 0, sizeof obj[i]);
    }
    next_obj = 2;
    obj[UI_ROOT].active = 1;
    obj[UI_ROOT].type = W_OBJ;
    obj[UI_ROOT].props[P_WIDTH] = FAKE_SCREEN_W;
    obj[UI_ROOT].props[P_HEIGHT] = FAKE_SCREEN_H;
    safe_inset_queries = 0;
    screen_width_queries = screen_height_queries = 0;
    exited = 0;
    reply_text[0] = 0;
    last_sent[0] = 0;
    chat_sends = chat_opens = ticks = 0;
    chat_send_fail_code = 0;
    chat_open_fail_times = 0;
    chat_open_fail_code = ERR_OFFLINE;
    chat_read_fail = 0;
    chat_op_counter = 0;
    fake_chat_role = ROLE_MUSE;
    log_count = 0;
    fake_now = 1000;
    timer_id = timer_ms = timer_repeat = 0;
    memset(tmr_active, 0, sizeof tmr_active);
    listened = 0;
    fake_random_state = 0x12345678u;
    vibration_present = !fake_vibration_absent;
    dev_find_calls = dev_find_vibration_calls = 0;
    dev_call_count = dev_call_invalid = dev_call_bad_args = 0;
    memset(haptic, 0, sizeof haptic);
}

/* ---- Fake system API ---- */
int32_t sys_millis(void) { return fake_now; }
int64_t sys_time(void) { return 0; }
void sys_log(const char *text)
{
    if (log_count < FAKE_MAX_LOGS)
        snprintf(log_lines[log_count++], sizeof log_lines[0], "%s", text);
}
int32_t sys_info(int32_t key)
{
    switch (key) {
    case INFO_SCREEN_WIDTH:
        screen_width_queries++;
        return FAKE_SCREEN_W;
    case INFO_SCREEN_HEIGHT:
        screen_height_queries++;
        return FAKE_SCREEN_H;
    case INFO_ROUND: return 0;
    case INFO_SAFE_INSET:
        safe_inset_queries++;
        return 0; /* Mosaico reports zero; the app must not depend on it. */
    case INFO_TOUCH: return 1;
    case INFO_BUTTONS: return 1 << BUTTON_PRIMARY;
    case INFO_KNOB: return 0;
    case INFO_MEM_BUDGET: return 2 * 1024 * 1024;
    case INFO_MEM_USED: return 0;
    case INFO_CONNECTED: return 1;
    default: return ERR_ARG;
    }
}
int32_t sys_random(void)
{
    fake_random_state = fake_random_state * 1664525u + 1013904223u;
    return (int32_t)(fake_random_state >> 1);
}
int32_t sys_timer(int32_t id, int32_t ms, int32_t repeat)
{
    assert(id >= 1 && id <= 8 && ms >= 10 && (repeat == 0 || repeat == 1));
    timer_id = id;
    timer_ms = ms;
    timer_repeat = repeat;
    tmr_active[id] = 1;
    tmr_period[id] = ms;
    tmr_repeat[id] = repeat;
    tmr_due[id] = fake_now + ms;
    return 0;
}
int32_t sys_timer_stop(int32_t id)
{
    assert(id >= 1 && id <= 8);
    tmr_active[id] = 0;
    return 0;
}

/* Advances the fake clock and fires timers in due order, up to ms. */
static void fake_advance(int32_t ms)
{
    int32_t end = fake_now + ms;
    for (int guard = 0; guard < 100000; guard++) {
        int best = 0;
        int32_t best_due = end + 1;
        for (int id = 1; id <= 8; id++) {
            if (tmr_active[id] && tmr_due[id] <= end && tmr_due[id] < best_due) {
                best = id;
                best_due = tmr_due[id];
            }
        }
        if (!best) break;
        fake_now = tmr_due[best];
        int id = best;
        if (tmr_repeat[id]) tmr_due[id] += tmr_period[id];
        else tmr_active[id] = 0;
        ticks++;
        on_event(EV_TIMER, id, 0);
    }
    fake_now = end;
}
int32_t sys_frame_rate(int32_t fps) { (void)fps; return 0; }
void sys_keep_awake(int32_t on) { (void)on; }
void sys_exit(void) { exited = 1; }
int32_t sys_brightness(int32_t percent) { (void)percent; return 0; }

/* ---- Fake chat API ---- */
int32_t chat_open(void)
{
    chat_opens++;
    if (chat_open_fail_times > 0) {
        chat_open_fail_times--;
        return chat_open_fail_code;
    }
    return 0;
}
void chat_close(void) {}
int32_t chat_latest(int32_t n) { (void)n; return 0; }
int32_t chat_info(int32_t id, int32_t key)
{
    (void)id;
    return key == CHAT_INFO_ROLE ? fake_chat_role : 0;
}
int32_t chat_text(int32_t id, int32_t offset, void *buf, int32_t buf_size)
{
    (void)id;
    assert(offset >= 0 && buf_size > 0);
    if (chat_read_fail) return ERR_FAILED;
    size_t len = strlen(reply_text);
    if ((size_t)offset >= len) {
        ((char *)buf)[0] = 0;
        return 0;
    }
    size_t n = len - (size_t)offset;
    if (n >= (size_t)buf_size) n = (size_t)buf_size - 1;
    memcpy(buf, reply_text + offset, n);
    ((char *)buf)[n] = 0;
    return (int32_t)n;
}
int32_t chat_send(const char *text)
{
    chat_sends++;
    snprintf(last_sent, sizeof last_sent, "%s", text);
    if (chat_send_fail_code) return chat_send_fail_code;
    return ++chat_op_counter;
}
static void confirm_send(void)
{
    assert(chat_op_counter > 0);
    on_event(EV_DONE, chat_op_counter, 0);
}

void muse_talk_key(int32_t on) { listened = on; }
int32_t muse_mode(void) { return MUSE_IDLE; }

/* ---- Fake device API ---- */
int32_t dev_find(const char *name)
{
    assert(name);
    dev_find_calls++;
    if (!strcmp(name, DEV_VIBRATION)) {
        dev_find_vibration_calls++;
        return vibration_present ? FAKE_VIBRATION_HANDLE : ERR_NOT_FOUND;
    }
    return ERR_NOT_FOUND;
}

int32_t dev_call(int32_t device, int32_t action, const void *params, int32_t params_len, const char *text)
{
    if (!vibration_present || device != FAKE_VIBRATION_HANDLE) {
        dev_call_invalid++;
        return ERR_HANDLE;
    }
    if (dev_call_count >= FAKE_MAX_HAPTICS) {
        dev_call_bad_args++;
        return ERR_FAILED;
    }
    fake_haptic_t *h = &haptic[dev_call_count++];
    h->device = device;
    h->action = action;
    h->params_len = params_len;
    h->text_empty = text && text[0] == 0;
    h->ms = 0.0f;
    if (!params || params_len != (int32_t)sizeof(float)) {
        dev_call_bad_args++;
        return ERR_ARG;
    }
    memcpy(&h->ms, params, sizeof h->ms);
    const float ms = h->ms;
    if (action != DEV_VIBRATION_BUZZ || !h->text_empty || !(ms >= 1.0f && ms <= 1000.0f)) {
        dev_call_bad_args++;
        return ERR_ARG;
    }
    return 0;
}

/* ---- Fake UI API ---- */
static int32_t font_px(int32_t font)
{
    switch (font) {
    case FONT_14: return 14;
    case FONT_16: return 16;
    case FONT_20: return 20;
    case FONT_28: return 28;
    case FONT_48: return 48;
    default: return 14;
    }
}

static int32_t font_line_height(int32_t font)
{
    switch (font) {
    case FONT_14: return 16;
    case FONT_16: return 18;
    case FONT_20: return 22;
    case FONT_28: return 30;
    case FONT_48: return 52;
    default: return 16;
    }
}

static int utf8_next(const char *s, uint32_t *cp)
{
    const unsigned char *p = (const unsigned char *)s;
    if (p[0] < 0x80) { *cp = p[0]; return 1; }
    if ((p[0] & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) {
        *cp = ((uint32_t)(p[0] & 0x1F) << 6) | (p[1] & 0x3F);
        return 2;
    }
    if ((p[0] & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
        *cp = ((uint32_t)(p[0] & 0x0F) << 12) | ((uint32_t)(p[1] & 0x3F) << 6) | (p[2] & 0x3F);
        return 3;
    }
    if ((p[0] & 0xF8) == 0xF0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80 && (p[3] & 0xC0) == 0x80) {
        *cp = ((uint32_t)(p[0] & 0x07) << 18) | ((uint32_t)(p[1] & 0x3F) << 12) |
              ((uint32_t)(p[2] & 0x3F) << 6) | (p[3] & 0x3F);
        return 4;
    }
    *cp = p[0];
    return 1;
}

static int32_t glyph_width(int32_t font, uint32_t cp)
{
    int32_t px = font_px(font);
    if (cp == '\n' || cp == '\r') return 0;
    if (cp == ' ') return px / 3;
    if (cp < 0x80) {
        if (strchr("ilI.,:;'|!()[]", (int)cp)) return px * 3 / 10;
        if (strchr("mwMW@#%&", (int)cp)) return px * 4 / 5;
        return px * 3 / 5;
    }
    return px; /* CJK and Thai are full-width in this model. */
}

static int32_t text_line_count(int32_t font, int32_t width, const char *text)
{
    if (!text || !*text) return 1;
    int32_t lines = 1, cur = 0;
    const char *p = text;
    while (*p) {
        uint32_t cp;
        int n = utf8_next(p, &cp);
        if (cp == '\n' || cp == '\r') {
            lines++;
            cur = 0;
            p += n;
            continue;
        }
        int32_t gw = glyph_width(font, cp);
        if (cur > 0 && cur + gw > width) {
            lines++;
            cur = 0;
        }
        cur += gw;
        p += n;
    }
    return lines;
}

static int32_t text_width_single_line(int32_t font, const char *text)
{
    int32_t w = 0, best = 0;
    const char *p = text ? text : "";
    while (*p) {
        uint32_t cp;
        int n = utf8_next(p, &cp);
        if (cp == '\n' || cp == '\r') {
            if (w > best) best = w;
            w = 0;
        } else {
            w += glyph_width(font, cp);
        }
        p += n;
    }
    return w > best ? w : best;
}

int32_t ui_text_width(int32_t font, const char *text)
{
    assert(text);
    return text_width_single_line(font, text);
}

int32_t ui_text_height(int32_t font, int32_t width, const char *text)
{
    assert(text && width >= 1);
    assert(strlen(text) <= FAKE_MAX_TEXT);
    return text_line_count(font, width, text) * font_line_height(font);
}

static int32_t obj_prop(int id, int prop) { return obj[id].props[prop]; }

int32_t ui_create(int32_t type, int32_t parent)
{
    assert(parent > 0 && parent < FAKE_MAX_OBJ && obj[parent].active);
    assert(next_obj < FAKE_MAX_OBJ);
    int32_t id = next_obj++;
    obj[id].active = 1;
    obj[id].type = type;
    obj[id].parent = parent;
    return id;
}

int32_t ui_delete(int32_t id)
{
    assert(id > UI_ROOT && id < FAKE_MAX_OBJ && obj[id].active);
    obj[id].active = 0;
    free(obj[id].text);
    obj[id].text = NULL;
    return 0;
}

int32_t ui_clean(int32_t id)
{
    assert(id == UI_ROOT);
    for (int i = 2; i < FAKE_MAX_OBJ; i++) {
        free(obj[i].text);
        memset(&obj[i], 0, sizeof obj[i]);
    }
    next_obj = 2;
    return 0;
}

int32_t ui_set(int32_t id, int32_t prop, int32_t value)
{
    assert(id > 0 && id < FAKE_MAX_OBJ && obj[id].active);
    assert(prop > 0 && prop < 256);
    obj[id].props[prop] = value;
    return 0;
}

int32_t ui_get(int32_t id, int32_t prop)
{
    assert(id > 0 && id < FAKE_MAX_OBJ && obj[id].active);
    assert(prop > 0 && prop < 256);
    return obj[id].props[prop];
}

int32_t ui_set_text(int32_t id, int32_t prop, const char *text)
{
    assert(id > 0 && id < FAKE_MAX_OBJ && obj[id].active);
    assert(prop == P_TEXT || prop == P_OPTIONS);
    assert(text && strlen(text) <= FAKE_MAX_TEXT);
    free(obj[id].text);
    obj[id].text = xstrdup(text);
    return 0;
}

int32_t ui_get_text(int32_t id, int32_t prop, void *buf, int32_t buf_size)
{
    (void)prop;
    assert(id > 0 && id < FAKE_MAX_OBJ && obj[id].active && buf && buf_size > 0);
    const char *text = obj[id].text ? obj[id].text : "";
    size_t len = strlen(text);
    size_t n = len < (size_t)buf_size - 1 ? len : (size_t)buf_size - 1;
    memcpy(buf, text, n);
    ((char *)buf)[n] = 0;
    return (int32_t)len;
}

int32_t ui_on(int32_t id, int32_t events)
{
    assert(id > 0 && id < FAKE_MAX_OBJ && obj[id].active);
    obj[id].on_events = events;
    return 0;
}

int32_t ui_align(int32_t id, int32_t align, int32_t dx, int32_t dy)
{
    assert(id > 0 && id < FAKE_MAX_OBJ && obj[id].active);
    obj[id].props[P_ALIGN] = align;
    obj[id].props[P_X] = dx;
    obj[id].props[P_Y] = dy;
    return 0;
}

int32_t ui_align_to(int32_t id, int32_t base, int32_t align, int32_t dx, int32_t dy)
{
    (void)base; (void)align; (void)dx; (void)dy;
    assert(id > 0 && id < FAKE_MAX_OBJ && obj[id].active);
    return 0;
}

/* ---- Geometry helpers (what the gadget would show) ---- */
static void label_size(int id, int32_t *w, int32_t *h)
{
    int32_t width = obj[id].props[P_WIDTH];
    int32_t font = obj[id].props[P_TEXT_FONT];
    const char *text = obj[id].text ? obj[id].text : "";
    int32_t line_space = obj[id].props[P_TEXT_LINE_SPACE];
    if (!font) font = FONT_DEFAULT;
    if (!width) width = text_width_single_line(font, text);
    int32_t lines = text_line_count(font, width > 0 ? width : 1, text);
    *w = width;
    *h = obj[id].props[P_HEIGHT];
    if (!*h) *h = lines * font_line_height(font) + (lines - 1) * line_space;
}

static void obj_rect(int id, int32_t *x, int32_t *y, int32_t *w, int32_t *h)
{
    if (id == UI_ROOT) {
        *x = 0; *y = 0; *w = FAKE_SCREEN_W; *h = FAKE_SCREEN_H;
        return;
    }
    assert(id > 0 && id < FAKE_MAX_OBJ && obj[id].active);
    int32_t ww = obj[id].props[P_WIDTH];
    int32_t hh = obj[id].props[P_HEIGHT];
    if (obj[id].type == W_LABEL) {
        label_size(id, &ww, &hh);
    } else {
        if (!ww) ww = 0;
        if (!hh) hh = 0;
    }
    int32_t px, py, pw, ph;
    obj_rect(obj[id].parent, &px, &py, &pw, &ph);
    int32_t align = obj[id].props[P_ALIGN];
    int32_t dx = obj[id].props[P_X];
    int32_t dy = obj[id].props[P_Y];
    if (align == ALIGN_DEFAULT) {
        *x = px + dx;
        *y = py + dy;
    } else {
        switch (align) {
        case ALIGN_CENTER:
            *x = px + (pw - ww) / 2 + dx;
            *y = py + (ph - hh) / 2 + dy;
            break;
        case ALIGN_TOP_LEFT:
            *x = px + dx; *y = py + dy;
            break;
        case ALIGN_TOP_MID:
            *x = px + (pw - ww) / 2 + dx; *y = py + dy;
            break;
        case ALIGN_TOP_RIGHT:
            *x = px + pw - ww + dx; *y = py + dy;
            break;
        case ALIGN_BOTTOM_LEFT:
            *x = px + dx; *y = py + ph - hh + dy;
            break;
        case ALIGN_BOTTOM_MID:
            *x = px + (pw - ww) / 2 + dx; *y = py + ph - hh + dy;
            break;
        case ALIGN_BOTTOM_RIGHT:
            *x = px + pw - ww + dx; *y = py + ph - hh + dy;
            break;
        case ALIGN_LEFT_MID:
            *x = px + dx; *y = py + (ph - hh) / 2 + dy;
            break;
        case ALIGN_RIGHT_MID:
            *x = px + pw - ww + dx; *y = py + (ph - hh) / 2 + dy;
            break;
        default:
            assert(!"unsupported fake align");
            *x = *y = 0;
            break;
        }
    }
    *w = ww;
    *h = hh;
}

/* ---- Test helpers at the public UI seam ---- */
static int is_full_screen_bg(int id)
{
    int32_t x, y, w, h;
    obj_rect(id, &x, &y, &w, &h);
    return obj[id].type == W_OBJ && obj[id].parent == UI_ROOT &&
           x == 0 && y == 0 && w == FAKE_SCREEN_W && h == FAKE_SCREEN_H;
}

#define TEST_PI 3.14159265358979323846

/* Bounds of an object after P_TRANSFORM_ROTATION around its pivot. */
static void transformed_rect(int id, double *x1, double *y1, double *x2, double *y2)
{
    int32_t x, y, w, h;
    obj_rect(id, &x, &y, &w, &h);
    int angle = obj[id].props[P_TRANSFORM_ROTATION];
    if (!angle) {
        *x1 = x; *y1 = y; *x2 = x + w; *y2 = y + h;
        return;
    }
    double px = obj[id].props[P_TRANSFORM_PIVOT_X];
    double py = obj[id].props[P_TRANSFORM_PIVOT_Y];
    double rad = (double)angle * TEST_PI / 180.0;
    double c = cos(rad), s = sin(rad);
    double ox[4] = { -px, w - px, w - px, -px };
    double oy[4] = { -py, -py, h - py, h - py };
    double minx = 1e9, miny = 1e9, maxx = -1e9, maxy = -1e9;
    for (int i = 0; i < 4; i++) {
        double rx = x + px + ox[i] * c - oy[i] * s;
        double ry = y + py + ox[i] * s + oy[i] * c;
        if (rx < minx) minx = rx;
        if (rx > maxx) maxx = rx;
        if (ry < miny) miny = ry;
        if (ry > maxy) maxy = ry;
    }
    *x1 = minx; *y1 = miny; *x2 = maxx; *y2 = maxy;
}

static void assert_safe_screen(const char *screen)
{
    int bg = 0;
    for (int id = 2; id < next_obj; id++) {
        if (!obj[id].active) continue;
        if (is_full_screen_bg(id)) {
            bg++;
            assert(obj[id].props[P_BG_COLOR] == 0x0B0B10);
            continue;
        }
        double x1, y1, x2, y2;
        transformed_rect(id, &x1, &y1, &x2, &y2);
        if (!(x1 >= TEST_SAFE - 1e-4 && y1 >= TEST_SAFE - 1e-4 &&
              x2 <= TEST_SAFE_RIGHT + 1e-4 && y2 <= TEST_SAFE_BOTTOM + 1e-4)) {
            fprintf(stderr, "%s: object %d (type %d, parent %d, text %s, rot %d) outside safe rect: "
                    "x=[%.2f,%.2f] y=[%.2f,%.2f]\n", screen, id, obj[id].type, obj[id].parent,
                    obj[id].text ? obj[id].text : "(null)", obj[id].props[P_TRANSFORM_ROTATION],
                    x1, x2, y1, y2);
            assert(0);
        }
    }
    assert(bg == 1);
    assert(obj[UI_ROOT].props[P_BG_COLOR] == 0x0B0B10);
}

static int find_button(const char *text)
{
    for (int id = 2; id < next_obj; id++) {
        if (!obj[id].active || obj[id].type != W_BUTTON) continue;
        for (int c = 2; c < next_obj; c++) {
            if (!obj[c].active || obj[c].parent != id || obj[c].type != W_LABEL) continue;
            if (obj[c].text && !strcmp(obj[c].text, text)) return id;
        }
    }
    return 0;
}

static void click(const char *text)
{
    int b = find_button(text);
    if (!b) {
        fprintf(stderr, "no button labelled %s\n", text);
        assert(0);
    }
    assert(obj[b].on_events & UI_CLICKED);
    on_event(EV_UI, b, UI_CLICKED);
}

static int active_button_count(void)
{
    int n = 0;
    for (int id = 2; id < next_obj; id++)
        if (obj[id].active && obj[id].type == W_BUTTON) n++;
    return n;
}

static void assert_footer(const char *screen, const char *const *labels, int n)
{
    assert(active_button_count() == n);
    int rects[16][4];
    for (int i = 0; i < n; i++) {
        int b = find_button(labels[i]);
        if (!b) {
            fprintf(stderr, "%s: missing footer button %s\n", screen, labels[i]);
            assert(0);
        }
        obj_rect(b, &rects[i][0], &rects[i][1], &rects[i][2], &rects[i][3]);
        assert(rects[i][0] >= TEST_SAFE && rects[i][0] + rects[i][2] <= TEST_SAFE_RIGHT);
        assert(rects[i][1] == 400 && rects[i][1] + rects[i][3] <= 448);
    }
    for (int i = 0; i < n; i++) {
        for (int j = i + 1; j < n; j++) {
            assert(rects[i][1] == rects[j][1]);
            assert(rects[i][0] + rects[i][2] <= rects[j][0] ||
                   rects[j][0] + rects[j][2] <= rects[i][0]);
        }
    }
}

static int find_body_label(void)
{
    int found = 0, id = 0;
    for (int i = 2; i < next_obj; i++) {
        if (!obj[i].active || obj[i].type != W_LABEL || obj[i].parent != UI_ROOT) continue;
        if (obj[i].props[P_X] == 32 && obj[i].props[P_Y] == 72) {
            found++;
            id = i;
        }
    }
    assert(found == 1);
    return id;
}

static void copy_body_text(char *out, size_t cap)
{
    int id = find_body_label();
    assert(obj[id].text);
    snprintf(out, cap, "%s", obj[id].text);
}

static int parse_counter(char *text, size_t cap)
{
    int found = 0;
    for (int i = 2; i < next_obj; i++) {
        if (!obj[i].active || obj[i].type != W_LABEL || obj[i].parent != UI_ROOT) continue;
        if (obj[i].props[P_TEXT_FONT] == FONT_16 && obj[i].props[P_TEXT_COLOR] == 0x8A8578 &&
            obj[i].props[P_Y] == 34) {
            assert(obj[i].text);
            snprintf(text, cap, "%s", obj[i].text);
            found++;
        }
    }
    assert(found == 1);
    return found;
}

static void assert_text_metrics(const char *screen)
{
    int id = find_body_label();
    assert(obj[id].props[P_TEXT_FONT] == FONT_20);
    assert(obj[id].props[P_TEXT_COLOR] == 0xE8E2D4);
    assert(obj[id].props[P_TEXT_ALIGN] == TEXT_ALIGN_LEFT);
    assert(obj[id].props[P_LONG_MODE] == LONG_WRAP);
    assert(obj[id].props[P_TEXT_LINE_SPACE] == 8);
    assert(obj[id].props[P_WIDTH] == 416);
    assert(obj[id].parent == UI_ROOT);
    const char *text = obj[id].text ? obj[id].text : "";
    int32_t lines = text_line_count(FONT_20, 416, text);
    int32_t height = lines * 22 + (lines - 1) * 8;
    if (height > 312) {
        fprintf(stderr, "%s: page body overflows: %d lines = %d px\n", screen, lines, height);
        assert(0);
    }
    int32_t x, y, w, h;
    obj_rect(id, &x, &y, &w, &h);
    assert(y == 72 && h == height && y + h <= 384);
    assert(w == 416);
}

static void assert_title_and_counter(const char *screen, const char *title, int page, int total)
{
    int title_id = 0, title_found = 0;
    for (int i = 2; i < next_obj; i++) {
        if (!obj[i].active || obj[i].type != W_LABEL || obj[i].parent != UI_ROOT) continue;
        if (obj[i].text && !strcmp(obj[i].text, title)) {
            title_id = i;
            title_found++;
        }
    }
    assert(title_found == 1);
    assert(obj[title_id].props[P_TEXT_FONT] == FONT_20);
    assert(obj[title_id].props[P_TEXT_COLOR] == 0xC7A252);
    assert(obj[title_id].props[P_X] == 32 && obj[title_id].props[P_Y] == 32);
    assert(obj[title_id].props[P_TEXT_ALIGN] == TEXT_ALIGN_LEFT);

    int32_t x, y, w, h;
    obj_rect(title_id, &x, &y, &w, &h);
    assert(x == 32 && y == 32 && x + w <= TEST_SAFE_RIGHT && y + h <= TEST_SAFE_BOTTOM);

    char expected[32];
    snprintf(expected, sizeof expected, "%d/%d", page + 1, total);
    char got[32];
    parse_counter(got, sizeof got);
    assert(!strcmp(got, expected));

    int counter_id = 0;
    for (int i = 2; i < next_obj; i++) {
        if (!obj[i].active || obj[i].type != W_LABEL || obj[i].parent != UI_ROOT) continue;
        if (obj[i].text && !strcmp(obj[i].text, got)) counter_id = i;
    }
    assert(counter_id);
    assert(obj[counter_id].props[P_TEXT_FONT] == FONT_16);
    assert(obj[counter_id].props[P_TEXT_COLOR] == 0x8A8578);
    assert(obj[counter_id].props[P_TEXT_ALIGN] == TEXT_ALIGN_RIGHT);
    assert(obj[counter_id].props[P_Y] == 34);
    obj_rect(counter_id, &x, &y, &w, &h);
    assert(x + w == TEST_SAFE_RIGHT && y == 34 && x >= TEST_SAFE);
    (void)screen;
}

static void assert_valid_utf8(const char *s)
{
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        if (*p < 0x80) { p++; continue; }
        int n;
        if ((p[0] & 0xE0) == 0xC0) n = 2;
        else if ((p[0] & 0xF0) == 0xE0) n = 3;
        else if ((p[0] & 0xF8) == 0xF0) n = 4;
        else assert(0);
        for (int i = 1; i < n; i++) assert((p[i] & 0xC0) == 0x80);
        p += n;
    }
}

static void fresh_app(void)
{
    fake_reset();
    on_start();
}

/* ---- Test data ---- */
static void build_mixed_reply(char *buf, size_t cap, const char *tag)
{
    static const char *paragraphs[] = {
        "現況：你而家嘅處境好似一張被風吹起嘅牌，表面平靜，但底下有好多未講出口嘅諗法。請你先停一停，睇清楚自己真正想要乜。\n",
        "阻力：สมองกับใจยังไม่ตรงกัน，猶豫令你錯過咗一啲機會。你有時太在意別人點睇，反而忽略自己嘅界線。\n",
        "建議：一步一步嚟，唔好一次過迫自己決定所有事。先揀一件細小但重要嘅事去做，慢慢建立節奏。\n\n",
    };
    size_t n = 0;
    buf[0] = 0;
    for (int rep = 0; rep < 4; rep++) {
        for (size_t i = 0; i < sizeof paragraphs / sizeof paragraphs[0]; i++) {
            size_t len = strlen(paragraphs[i]);
            assert(n + len < cap);
            memcpy(buf + n, paragraphs[i], len);
            n += len;
            buf[n] = 0;
        }
    }
    if (tag) {
        size_t len = strlen(tag);
        assert(n + len < cap);
        memcpy(buf + n, tag, len);
        n += len;
        buf[n] = 0;
    }
}

static void expected_reply(const char *raw, char *out, size_t cap)
{
    const char *tag = strstr(raw, "[[TAROT");
    size_t len = tag ? (size_t)(tag - raw) : strlen(raw);
    if (tag) {
        while (len > 0 && (raw[len - 1] == '\n' || raw[len - 1] == ' ')) len--;
    }
    assert(len < cap);
    memcpy(out, raw, len);
    out[len] = 0;
}

static void counter_parts(const char *screen, int *page, int *total)
{
    char text[32];
    parse_counter(text, sizeof text);
    int p = 0, t = 0;
    assert(sscanf(text, "%d/%d", &p, &t) == 2);
    assert(p >= 1 && t >= 1 && p <= t);
    (void)screen;
    *page = p - 1;
    *total = t;
}

typedef enum { MODE_READING, MODE_SUGGESTION } page_mode_t;

static void assert_footer_for(page_mode_t mode, int page, int total)
{
    if (page < total - 1) {
        if (page == 0) {
            const char *want[] = {"下一頁"};
            assert_footer(mode == MODE_READING ? "reading" : "suggestion", want, 1);
        } else {
            const char *want[] = {"上一頁", "下一頁"};
            assert_footer(mode == MODE_READING ? "reading" : "suggestion", want, 2);
        }
    } else if (mode == MODE_READING) {
        const char *want[] = {"跟建議繼續", "問新方向", "完結"};
        assert_footer("reading_last", want, 3);
    } else {
        if (page == 0) {
            const char *want[] = {"開始洗牌"};
            assert_footer("suggestion_last", want, 1);
        } else {
            const char *want[] = {"上一頁", "開始洗牌"};
            assert_footer("suggestion_last", want, 2);
        }
    }
}

static void assert_haptics_valid(void)
{
    assert(dev_call_invalid == 0);
    assert(dev_call_bad_args == 0);
    for (int i = 0; i < dev_call_count; i++) {
        assert(haptic[i].device == FAKE_VIBRATION_HANDLE);
        assert(haptic[i].action == DEV_VIBRATION_BUZZ);
        assert(haptic[i].params_len == (int32_t)sizeof(float));
        assert(haptic[i].text_empty);
        assert(haptic[i].ms >= 1.0f && haptic[i].ms <= 1000.0f);
    }
}

static void start_shuffle(void)
{
    fresh_app();
    click("感情");
    confirm_send();
    snprintf(reply_text, sizeof reply_text,
             "先靜心。\n[[TAROT count=3 positions=現況|阻力|建議]]");
    on_event(EV_CHAT, CHAT_DONE, 100);
    click("開始洗牌");
    assert(state == S_SHUFFLE);
}

static int find_fan_card(int index)
{
    int seen = 0;
    for (int id = 2; id < next_obj; id++) {
        if (!obj[id].active || obj[id].type != W_OBJ || obj[id].parent != UI_ROOT) continue;
        if (obj[id].props[P_WIDTH] == 30 && obj[id].props[P_HEIGHT] == 46) {
            if (seen == index) return id;
            seen++;
        }
    }
    assert(0);
}

static void tap_object(int id)
{
    int32_t x, y, w, h;
    obj_rect(id, &x, &y, &w, &h);
    on_event(EV_TOUCH_DOWN, x + w / 2, y + h / 2);
    on_event(EV_TOUCH_UP, x + w / 2, y + h / 2);
}

static int find_label_starts(const char *prefix)
{
    int found = 0, id = 0;
    for (int i = 2; i < next_obj; i++) {
        if (!obj[i].active || obj[i].type != W_LABEL || obj[i].parent != UI_ROOT) continue;
        if (obj[i].text && !strncmp(obj[i].text, prefix, strlen(prefix))) {
            found++;
            id = i;
        }
    }
    assert(found == 1);
    return id;
}

static int label_text_contains(const char *needle)
{
    for (int i = 2; i < next_obj; i++) {
        if (!obj[i].active || obj[i].type != W_LABEL) continue;
        if (obj[i].text && strstr(obj[i].text, needle)) return 1;
    }
    return 0;
}

static void get_object_rect(int id, int32_t *x, int32_t *y, int32_t *w, int32_t *h)
{
    obj_rect(id, x, y, w, h);
}

static int count_objects(int parent, int type, int32_t w, int32_t h)
{
    int n = 0;
    for (int id = 2; id < next_obj; id++) {
        if (!obj[id].active || obj[id].parent != parent || obj[id].type != type) continue;
        if (w > 0 && obj[id].props[P_WIDTH] != w) continue;
        if (h > 0 && obj[id].props[P_HEIGHT] != h) continue;
        n++;
    }
    return n;
}

static void collect_objects(int parent, int type, int32_t w, int32_t h, int *ids, int max)
{
    int n = 0;
    for (int id = 2; id < next_obj; id++) {
        if (!obj[id].active || obj[id].parent != parent || obj[id].type != type) continue;
        if (w > 0 && obj[id].props[P_WIDTH] != w) continue;
        if (h > 0 && obj[id].props[P_HEIGHT] != h) continue;
        assert(n < max);
        ids[n++] = id;
    }
}

static int parse_prefixed_count(const char *prefix)
{
    int id = find_label_starts(prefix);
    const char *p = obj[id].text + strlen(prefix);
    while (*p == ' ') p++;
    char *end = NULL;
    long v = strtol(p, &end, 10);
    assert(end && end != p);
    return (int)v;
}

static void find_cut_piles(int *left, int *right)
{
    int ids[4];
    int n = 0;
    for (int i = 2; i < next_obj; i++) {
        if (obj[i].active && obj[i].parent == UI_ROOT && obj[i].type == W_OBJ &&
            obj[i].props[P_WIDTH] == 110 && obj[i].props[P_HEIGHT] == 170) {
            assert(n < 4);
            ids[n++] = i;
        }
    }
    assert(n == 2);
    int32_t lx, ly, lw, lh, rx, ry, rw, rh;
    obj_rect(ids[0], &lx, &ly, &lw, &lh);
    obj_rect(ids[1], &rx, &ry, &rw, &rh);
    if (lx <= rx) {
        *left = ids[0];
        *right = ids[1];
    } else {
        *left = ids[1];
        *right = ids[0];
    }
}

static int find_marker(void)
{
    int found = 0, id = 0;
    for (int i = 2; i < next_obj; i++) {
        if (!obj[i].active || obj[i].parent != UI_ROOT || obj[i].type != W_OBJ) continue;
        if (obj[i].props[P_WIDTH] == 18 && obj[i].props[P_HEIGHT] == 24) {
            found++;
            id = i;
        }
    }
    assert(found == 1);
    return id;
}

static int find_track(void)
{
    int found = 0, id = 0;
    for (int i = 2; i < next_obj; i++) {
        if (!obj[i].active || obj[i].parent != UI_ROOT || obj[i].type != W_OBJ) continue;
        if (obj[i].props[P_WIDTH] == 416 && obj[i].props[P_HEIGHT] == 10) {
            found++;
            id = i;
        }
    }
    assert(found == 1);
    return id;
}

static void assert_button_bg(const char *text, int color)
{
    int b = find_button(text);
    assert(b);
    assert(obj[b].props[P_BG_COLOR] == color);
}

static void assert_cut_piles(const char *screen)
{
    int left, right;
    find_cut_piles(&left, &right);
    int32_t lx, ly, lw, lh, rx, ry, rw, rh;
    obj_rect(left, &lx, &ly, &lw, &lh);
    obj_rect(right, &rx, &ry, &rw, &rh);
    assert(lx >= TEST_SAFE && ly >= TEST_SAFE && lx + lw <= TEST_SAFE_RIGHT && ly + lh <= TEST_SAFE_BOTTOM);
    assert(rx >= TEST_SAFE && ry >= TEST_SAFE && rx + rw <= TEST_SAFE_RIGHT && ry + rh <= TEST_SAFE_BOTTOM);
    assert(lx + lw + 40 <= rx);
    assert(ly == ry);
    int upper = parse_prefixed_count("上堆");
    int lower = parse_prefixed_count("下堆");
    assert(upper >= 1 && upper <= 77);
    assert(lower >= 1 && lower <= 77);
    assert(upper + lower == 78);
    int marker = find_marker();
    int32_t mx, my, mw, mh;
    obj_rect(marker, &mx, &my, &mw, &mh);
    assert(mx >= TEST_SAFE && my >= TEST_SAFE && mx + mw <= TEST_SAFE_RIGHT && my + mh <= TEST_SAFE_BOTTOM);
    int track = find_track();
    int32_t tx, ty, tw, th;
    obj_rect(track, &tx, &ty, &tw, &th);
    assert(tx >= TEST_SAFE && ty >= TEST_SAFE && tx + tw <= TEST_SAFE_RIGHT && ty + th <= TEST_SAFE_BOTTOM);
    assert(marker != track);
    (void)screen;
}

static void assert_cut_buttons(int before_cut)
{
    if (before_cut) {
        const char *want[] = {"切牌", "抽牌"};
        assert_footer("cut_before", want, 2);
        assert(!find_button("再切一次"));
        assert_button_bg("切牌", 0xC7A252);
        assert_button_bg("抽牌", 0x1A1626);
    } else {
        const char *want[] = {"再切一次", "抽牌"};
        assert_footer("cut_after", want, 2);
        assert(!find_button("切牌"));
        assert_button_bg("再切一次", 0x1A1626);
        assert_button_bg("抽牌", 0xC7A252);
    }
}

static void enter_cut_and_check(void)
{
    fresh_app();
    click("感情");
    confirm_send();
    snprintf(reply_text, sizeof reply_text,
             "先靜心。\n[[TAROT count=3 positions=現況|阻力|建議]]");
    on_event(EV_CHAT, CHAT_DONE, 50);
    click("開始洗牌");
    click("跳過");
    assert_safe_screen("cut_enter");
    assert_cut_piles("cut_enter");
    assert_cut_buttons(1);
}

static void start_reading_with_reply(const char *reading_raw)
{
    fresh_app();
    click("感情");
    confirm_send();
    snprintf(reply_text, sizeof reply_text,
             "先靜心。\n[[TAROT count=3 positions=現況|阻力|建議]]");
    on_event(EV_CHAT, CHAT_DONE, 10);
    click("開始洗牌");
    click("跳過");
    click("抽牌");
    for (int i = 0; i < 3; i++) tap_object(find_fan_card(i));
    click("開牌");
    click("解讀");
    assert(chat_sends == 2);
    confirm_send();
    snprintf(reply_text, sizeof reply_text, "%s", reading_raw);
    on_event(EV_CHAT, CHAT_DONE, 11);
}

static int count_substr(const char *hay, const char *needle)
{
    int n = 0;
    size_t len = strlen(needle);
    const char *p = hay;
    while ((p = strstr(p, needle)) != NULL) {
        n++;
        p += len;
    }
    return n;
}

static void build_long_mixed_reply(char *buf, size_t cap, int target_bytes, const char *tag)
{
    static const char *unit =
        "現況：你而家嘅處境好似一張被風吹起嘅牌，表面平靜，但底下有好多未講出口嘅諗法。"
        "สมองกับใจยังไม่ตรงกัน，猶豫令你錯過咗一啲機會。\n";
    size_t unit_len = strlen(unit), n = 0;
    buf[0] = 0;
    while (n + unit_len < (size_t)target_bytes &&
           n + unit_len + (tag ? strlen(tag) : 0) < cap) {
        memcpy(buf + n, unit, unit_len);
        n += unit_len;
        buf[n] = 0;
    }
    if (tag) {
        size_t len = strlen(tag);
        assert(n + len < cap);
        memcpy(buf + n, tag, len);
        n += len;
        buf[n] = 0;
    }
    assert_valid_utf8(buf);
}

static void assert_last_sent_valid(void)
{
    assert(last_sent[0] != 0);
    assert(strlen(last_sent) <= 4096);
    assert_valid_utf8(last_sent);
    assert(strstr(last_sent, "主題：感情") != NULL);
    assert(count_substr(last_sent, "主題：感情") == 1);
}

static void go_to_last_reading_actions(void)
{
    for (int guard = 0; guard < 128 && !find_button("跟建議繼續"); guard++)
        on_event(EV_GESTURE, GESTURE_LEFT, 0);
    assert(find_button("跟建議繼續"));
}

static void play_one_reading_round(const char *reading_raw)
{
    assert(state == S_SHUFFLE);
    click("跳過");
    click("抽牌");
    assert(state == S_FAN);
    tap_object(find_fan_card(0));
    assert(find_button("開牌"));
    click("開牌");
    assert(state == S_REVEAL);
    click("解讀");
    assert(state == S_WAIT);
    assert_last_sent_valid();
    confirm_send();
    snprintf(reply_text, sizeof reply_text, "%s", reading_raw);
    fake_chat_role = ROLE_MUSE;
    on_event(EV_CHAT, CHAT_DONE, 300 + chat_sends);
    assert(state == S_READ);
    go_to_last_reading_actions();
}

/* ---- Tests ---- */
static void test_chat_long_session_utf8_trim(void)
{
    fresh_app();
    click("感情");
    assert(chat_sends == 1);
    confirm_send();
    assert_last_sent_valid();
    snprintf(reply_text, sizeof reply_text,
             "先靜心。\n[[TAROT count=1 positions=建議]]");
    fake_chat_role = ROLE_MUSE;
    on_event(EV_CHAT, CHAT_DONE, 200);
    assert(state == S_SUGGEST);
    assert(find_button("開始洗牌"));

    static char reading[FAKE_MAX_TEXT];
    build_long_mixed_reply(reading, sizeof reading, 2100,
                           "\n[[TAROT count=1 positions=建議]]");
    click("開始洗牌");
    for (int round = 0; round < 4; round++) {
        play_one_reading_round(reading);
        assert(state == S_READ);
        assert_last_sent_valid();
        assert(strstr(last_sent, "今輪抽到：") != NULL);
        if (round < 3) {
            click("跟建議繼續");
            assert(state == S_SHUFFLE);
        }
    }
    assert(chat_sends == 5);
    assert(state == S_READ);
}

static void test_chat_send_failure_retry_no_record_dup(void)
{
    fresh_app();
    chat_send_fail_code = ERR_OFFLINE;
    click("感情");
    assert(chat_sends == 1);
    assert(state == S_WAIT);
    assert(find_button("重試"));
    assert(find_button("返回"));
    assert(label_text_contains("傳送失敗"));
    static char first[FAKE_MAX_TEXT];
    snprintf(first, sizeof first, "%s", last_sent);
    assert_valid_utf8(first);
    assert(count_substr(first, "主題：感情") == 1);

    /* The failed send must not put user or session content in the log. */
    for (int i = 0; i < log_count; i++) {
        assert(!strstr(log_lines[i], "感情"));
        assert(!strstr(log_lines[i], "主題："));
    }

    chat_send_fail_code = 0;
    click("重試");
    assert(chat_sends == 2);
    assert(state == S_WAIT);
    assert(!find_button("重試"));
    assert(!strcmp(last_sent, first));
    assert(count_substr(last_sent, "主題：感情") == 1);
    confirm_send();

    snprintf(reply_text, sizeof reply_text,
             "先靜心。\n[[TAROT count=1 positions=建議]]");
    fake_chat_role = ROLE_MUSE;
    on_event(EV_CHAT, CHAT_DONE, 401);
    assert(state == S_SUGGEST);
    assert(find_button("開始洗牌"));
}

static void test_chat_ev_done_timeout_retry_and_events(void)
{
    fresh_app();
    click("感情");
    assert(chat_sends == 1);
    assert(state == S_WAIT);
    static char first[FAKE_MAX_TEXT];
    snprintf(first, sizeof first, "%s", last_sent);
    int op1 = chat_op_counter;
    assert(op1 > 0);

    /* An EV_DONE error for the send operation shows the retry action. */
    on_event(EV_DONE, op1, ERR_TIMEOUT);
    assert(state == S_WAIT);
    assert(find_button("重試"));
    assert(label_text_contains("傳送失敗"));

    click("重試");
    assert(chat_sends == 2);
    assert(strcmp(last_sent, first) == 0);
    int op2 = chat_op_counter;
    assert(op2 > op1);
    assert(!find_button("重試"));

    /* A stale EV_DONE from the earlier operation is ignored. */
    on_event(EV_DONE, op1, ERR_FAILED);
    assert(state == S_WAIT && !find_button("重試"));

    /* The send op landing successfully doesn't complete the wait; only a
     * completed Muse message does. */
    on_event(EV_DONE, op2, 0);
    assert(state == S_WAIT && !find_button("重試"));
    fake_chat_role = ROLE_APP;
    snprintf(reply_text, sizeof reply_text, "not a muse reply");
    on_event(EV_CHAT, CHAT_DONE, 501);
    assert(state == S_WAIT && !find_button("重試"));
    fake_chat_role = ROLE_MUSE;
    reply_text[0] = 0;
    on_event(EV_CHAT, CHAT_DONE, 502);
    assert(state == S_WAIT && !find_button("重試"));

    /* No reply in time shows the timeout error with retry. */
    fake_advance(60000);
    assert(state == S_WAIT);
    assert(find_button("重試"));
    assert(label_text_contains("等唔到"));
    assert(chat_sends == 2);

    click("重試");
    assert(chat_sends == 3);
    assert(strcmp(last_sent, first) == 0);
    assert(!find_button("重試"));
    confirm_send();
    snprintf(reply_text, sizeof reply_text,
             "先靜心。\n[[TAROT count=1 positions=建議]]");
    on_event(EV_CHAT, CHAT_DONE, 503);
    assert(state == S_SUGGEST);
    assert(!find_button("重試"));
    fake_advance(120000);
    assert(state == S_SUGGEST);
    assert(!find_button("重試"));

    for (int i = 0; i < log_count; i++) {
        assert(!strstr(log_lines[i], "感情"));
        assert(!strstr(log_lines[i], "主題："));
    }
}

static void test_startup_looks_up_vibration_device(void)
{
    fresh_app();
    assert(dev_find_vibration_calls == 1);
    assert(dev_find_calls == 1);
    assert(dev_call_count == 0); /* startup doesn't buzz by itself */
    assert_safe_screen("theme_with_vibration");
    assert(find_button("感情"));
}

static void test_shuffle_milestone_pulses_dedupe(void)
{
    start_shuffle();
    assert(state == S_SHUFFLE);
    assert(dev_call_count == 0);
    int32_t x = 60;
    on_event(EV_TOUCH_DOWN, x, 200);
    int stage = 0; /* 0: wait for 25%, 1: 50%, 2: 75% */
    for (int guard = 0; guard < 200 && stage < 3; guard++) {
        x = (x == 60) ? 160 : 60;
        on_event(EV_TOUCH_MOVE, x, 200);
        int pct = parse_prefixed_count("洗牌進度");
        if (stage == 0 && pct >= 25) {
            assert(pct < 50);
            assert(dev_call_count == 1);
            assert(haptic[0].ms >= 1.0f && haptic[0].ms <= 100.0f);
            for (int k = 0; k < 4; k++) {
                x = (x == 160) ? 120 : 160;
                on_event(EV_TOUCH_MOVE, x, 200);
                assert(parse_prefixed_count("洗牌進度") < 50);
                assert(dev_call_count == 1);
            }
            stage = 1;
        } else if (stage == 1 && pct >= 50) {
            assert(pct < 75);
            assert(dev_call_count == 2);
            assert(haptic[1].ms >= 1.0f && haptic[1].ms <= 100.0f);
            for (int k = 0; k < 4; k++) {
                x = (x == 160) ? 120 : 160;
                on_event(EV_TOUCH_MOVE, x, 200);
                assert(parse_prefixed_count("洗牌進度") < 75);
                assert(dev_call_count == 2);
            }
            stage = 2;
        } else if (stage == 2 && pct >= 75) {
            assert(pct < 100);
            assert(dev_call_count == 3);
            assert(haptic[2].ms >= 1.0f && haptic[2].ms <= 100.0f);
            for (int k = 0; k < 4; k++) {
                x = (x == 160) ? 120 : 160;
                on_event(EV_TOUCH_MOVE, x, 200);
                assert(state == S_SHUFFLE);
                assert(parse_prefixed_count("洗牌進度") < 100);
                assert(dev_call_count == 3);
            }
            stage = 3;
        }
    }
    assert(stage == 3);
    assert(state == S_SHUFFLE);
    on_event(EV_TOUCH_UP, x, 200);
    assert_haptics_valid();
}

static void test_shuffle_threshold_half(void)
{
    start_shuffle();
    assert(state == S_SHUFFLE);
    int32_t x = 60;
    on_event(EV_TOUCH_DOWN, x, 200);
    /* 34 x 100 px = 3400 px is below the new 3500 px threshold. */
    for (int i = 0; i < 34; i++) {
        x = (x == 60) ? 160 : 60;
        on_event(EV_TOUCH_MOVE, x, 200);
    }
    assert(state == S_SHUFFLE);
    assert(parse_prefixed_count("洗牌進度") < 100);
    x = (x == 60) ? 160 : 60;
    on_event(EV_TOUCH_MOVE, x, 200);
    assert(state == S_GATHER);
    assert(label_text_contains("洗牌進度 100%"));
    on_event(EV_TOUCH_UP, x, 200);
    fake_advance(500);
    assert(state == S_CUT);
}

static void test_shuffle_dynamic_translation_tumble_no_clump(void)
{
    start_shuffle();
    int cards[18];
    collect_objects(UI_ROOT, W_OBJ, 64, 100, cards, 18);
    int32_t init_x[18], init_y[18], init_rot[18];
    for (int i = 0; i < 18; i++) {
        int32_t x, y, w, h;
        obj_rect(cards[i], &x, &y, &w, &h);
        init_x[i] = x; init_y[i] = y;
        init_rot[i] = obj[cards[i]].props[P_TRANSFORM_ROTATION];
    }
    on_event(EV_TOUCH_DOWN, 240, 190);
    static const int32_t path[][2] = {
        {300, 190}, {300, 240}, {280, 280}, {240, 300}, {200, 300},
        {160, 280}, {140, 240}, {140, 190}, {160, 140}, {200, 100},
        {240, 100}, {280, 140}
    };
    for (size_t i = 0; i < sizeof path / sizeof path[0]; i++)
        on_event(EV_TOUCH_MOVE, path[i][0], path[i][1]);
    assert(state == S_SHUFFLE);
    assert_safe_screen("shuffle_dynamic");
    int moved = 0, moved_far = 0, max_disp = 0, max_rot = 0;
    int32_t cur_x[18], cur_y[18];
    for (int i = 0; i < 18; i++) {
        int32_t x, y, w, h;
        obj_rect(cards[i], &x, &y, &w, &h);
        cur_x[i] = x; cur_y[i] = y;
        int32_t dx = x - init_x[i], dy = y - init_y[i];
        int32_t disp = (int32_t)sqrt((double)(dx * dx + dy * dy));
        if (dx || dy) moved++;
        if (disp >= 24) moved_far++;
        if (disp > max_disp) max_disp = disp;
        int32_t dr = obj[cards[i]].props[P_TRANSFORM_ROTATION] - init_rot[i];
        if (dr < 0) dr = -dr;
        if (dr > max_rot) max_rot = dr;
    }
    assert(moved >= 8);
    assert(moved_far >= 4);
    assert(max_disp >= 32);
    assert(max_rot >= 35);
    for (int i = 0; i < 18; i++) {
        for (int j = i + 1; j < 18; j++) {
            int32_t dx = cur_x[i] - cur_x[j], dy = cur_y[i] - cur_y[j];
            assert(dx * dx + dy * dy >= 18 * 18);
        }
    }
    on_event(EV_TOUCH_UP, 280, 140);
}

static void test_shuffle_completion_pulse_longer(void)
{
    start_shuffle();
    assert(dev_call_count == 0);
    int32_t x = 60;
    on_event(EV_TOUCH_DOWN, x, 200);
    int guard = 0;
    for (; guard < 200 && state == S_SHUFFLE; guard++) {
        x = (x == 60) ? 160 : 60;
        on_event(EV_TOUCH_MOVE, x, 200);
    }
    assert(state == S_GATHER);
    assert(dev_call_count == 4); /* 25, 50, 75, then completion */
    const float milestone_ms = haptic[0].ms;
    const float completion_ms = haptic[3].ms;
    assert(milestone_ms >= 1.0f && milestone_ms <= 100.0f);
    assert(completion_ms > milestone_ms);
    assert(completion_ms >= 1.0f && completion_ms <= 1000.0f);
    on_event(EV_TOUCH_UP, x, 200);
    fake_advance(500);
    assert(state == S_CUT);
    assert(dev_call_count == 4); /* gathering into cut adds no extra pulse */
    assert_haptics_valid();
}

static void test_cut_confirm_pulse(void)
{
    start_shuffle();
    click("跳過");
    assert(state == S_CUT);
    assert(dev_call_count == 1); /* skipping completes the shuffle */
    const float completion_ms = haptic[0].ms;
    assert(completion_ms >= 1.0f && completion_ms <= 1000.0f);
    click("切牌");
    assert(state == S_MERGE);
    assert(dev_call_count == 2);
    const float cut_ms = haptic[1].ms;
    assert(cut_ms >= 1.0f && cut_ms <= 100.0f);
    assert(cut_ms < completion_ms);
    fake_advance(1000);
    assert(state == S_CUT);
    assert(dev_call_count == 2);
    assert_haptics_valid();
}

static void test_card_select_pulse(void)
{
    start_shuffle();
    click("跳過");
    click("抽牌");
    assert(state == S_FAN);
    const int initial = dev_call_count;
    assert(initial == 1); /* skip's completion pulse */
    assert(haptic[0].ms >= 1.0f && haptic[0].ms <= 1000.0f);

    tap_object(find_fan_card(0));
    assert(state == S_FAN);
    assert(dev_call_count == initial + 1);
    const float select_ms = haptic[initial].ms;
    assert(select_ms >= 1.0f && select_ms <= 100.0f);
    assert(select_ms < haptic[0].ms);

    /* Deselecting the same card isn't a new selection. */
    tap_object(find_fan_card(0));
    assert(dev_call_count == initial + 1);

    tap_object(find_fan_card(0));
    tap_object(find_fan_card(1));
    tap_object(find_fan_card(2));
    assert(dev_call_count == initial + 4);
    for (int i = 0; i < 4; i++) {
        const float ms = haptic[initial + i].ms;
        assert(ms >= 1.0f && ms <= 100.0f);
        assert(ms < haptic[0].ms);
    }
    assert(find_button("開牌"));
    click("開牌");
    assert(state == S_REVEAL);
    assert(dev_call_count == initial + 4);
    assert_haptics_valid();
}

static void test_no_vibration_device_fallback(void)
{
    fake_vibration_absent = 1;
    start_shuffle();
    assert(dev_find_calls == 1 && dev_find_vibration_calls == 1);
    assert(dev_call_count == 0 && dev_call_invalid == 0);

    /* Shuffle milestones and completion stay silent visual-only. */
    int32_t x = 60;
    on_event(EV_TOUCH_DOWN, x, 200);
    for (int guard = 0; guard < 200 && state == S_SHUFFLE; guard++) {
        x = (x == 60) ? 160 : 60;
        on_event(EV_TOUCH_MOVE, x, 200);
    }
    assert(state == S_GATHER);
    on_event(EV_TOUCH_UP, x, 200);
    assert(dev_call_count == 0 && dev_call_invalid == 0);
    fake_advance(500);
    assert(state == S_CUT);

    /* Cut confirmation and repeated cutting still work without a motor. */
    click("切牌");
    assert(state == S_MERGE);
    fake_advance(1000);
    assert(state == S_CUT && cut_done);
    click("再切一次");
    assert(state == S_CUT && !cut_done);
    click("切牌");
    fake_advance(1000);
    assert(state == S_CUT && cut_done);
    assert(dev_call_count == 0 && dev_call_invalid == 0);

    /* Card selection and the rest of the reading flow carry on normally. */
    click("抽牌");
    assert(state == S_FAN);
    for (int i = 0; i < 3; i++) {
        tap_object(find_fan_card(i));
        assert(state == S_FAN);
    }
    assert(dev_call_count == 0 && dev_call_invalid == 0);
    click("開牌");
    assert(state == S_REVEAL);
    click("解讀");
    assert(state == S_WAIT);
    confirm_send();
    snprintf(reply_text, sizeof reply_text, "現況：平穩。");
    on_event(EV_CHAT, CHAT_DONE, 77);
    assert(state == S_READ);
    assert_safe_screen("reading_without_vibration");
    assert(dev_call_count == 0 && dev_call_invalid == 0);
    assert_haptics_valid();
}

static void test_theme_safe_area(void)
{
    fresh_app();
    assert(chat_opens == 1);
    assert(listened == 1);
    assert_safe_screen("theme");
    assert(safe_inset_queries == 0);
    assert(screen_width_queries > 0 && screen_height_queries > 0);
    assert(find_button("感情"));
    assert(find_button("事業"));
    assert(find_button("財務"));
    assert(find_button("健康"));
    assert(find_button("其他"));
}

static void test_reading_single_page_shows_actions_immediately(void)
{
    static const char reply[] = "現況：平穩。\n阻力：猶豫。\n\n建議：先觀察，再行動。";
    start_reading_with_reply(reply);
    assert_safe_screen("reading_single");
    assert_title_and_counter("reading_single", "解讀", 0, 1);
    assert_text_metrics("reading_single");
    char body[FAKE_MAX_TEXT];
    copy_body_text(body, sizeof body);
    assert(!strcmp(body, reply));
    const char *want[] = {"跟建議繼續", "問新方向", "完結"};
    assert_footer("reading_single", want, 3);
    int page = -1, total = -1;
    counter_parts("reading_single", &page, &total);
    assert(page == 0 && total == 1);
    /* Swiping past either edge on a single page stays put. */
    on_event(EV_GESTURE, GESTURE_LEFT, 0);
    on_event(EV_GESTURE, GESTURE_RIGHT, 0);
    assert_title_and_counter("reading_single", "解讀", 0, 1);
    /* Follow-suggestion starts the next round's shuffle. */
    click("跟建議繼續");
    assert_safe_screen("shuffle_follow_suggestion");
    assert(find_button("跳過"));
}

static void test_reading_multi_page_pagination_footer_and_swipes(void)
{
    static char raw[FAKE_MAX_TEXT];
    static char expected[FAKE_MAX_TEXT];
    static char pages[64][FAKE_MAX_TEXT];
    build_mixed_reply(raw, sizeof raw, "\n[[TAROT count=3 positions=現況|阻力|建議]]");
    expected_reply(raw, expected, sizeof expected);
    assert(strlen(expected) > 1500);
    start_reading_with_reply(raw);
    assert_safe_screen("reading_multi");

    int total = 0, page = 0;
    counter_parts("reading_multi", &page, &total);
    assert(total > 1 && total < 64);
    assert(page == 0);
    size_t joined_len = 0;
    static char joined[FAKE_MAX_TEXT];
    joined[0] = 0;
    for (int p = 0; p < total; p++) {
        int cur = -1, tot = -1;
        counter_parts("reading_multi", &cur, &tot);
        assert(cur == p && tot == total);
        assert_title_and_counter("reading_multi", "解讀", p, total);
        assert_text_metrics("reading_multi");
        assert_footer_for(MODE_READING, p, total);
        assert_safe_screen("reading_multi");
        copy_body_text(pages[p], sizeof pages[p]);
        assert_valid_utf8(pages[p]);
        if (p < total - 1) assert(pages[p][0] != 0);
        size_t len = strlen(pages[p]);
        assert(joined_len + len < sizeof joined);
        memcpy(joined + joined_len, pages[p], len);
        joined_len += len;
        joined[joined_len] = 0;
        if (p < total - 1) {
            if (p % 2 == 0) click("下一頁");
            else on_event(EV_GESTURE, GESTURE_LEFT, 0);
        }
    }
    assert(!strcmp(joined, expected));
    /* Boundary: swiping further left on the last page does nothing. */
    on_event(EV_GESTURE, GESTURE_LEFT, 0);
    int cur = -1;
    counter_parts("reading_multi", &cur, &total);
    assert(cur == total - 1);
    /* Swipe-back goes to the previous page; the previous button also works. */
    on_event(EV_GESTURE, GESTURE_RIGHT, 0);
    counter_parts("reading_multi", &cur, &total);
    assert(cur == total - 2);
    char body[FAKE_MAX_TEXT];
    copy_body_text(body, sizeof body);
    assert(!strcmp(body, pages[total - 2]));
    assert_footer_for(MODE_READING, cur, total);
    if (cur > 0) {
        click("上一頁");
        counter_parts("reading_multi", &cur, &total);
        assert(cur == total - 3);
        copy_body_text(body, sizeof body);
        assert(!strcmp(body, pages[total - 3]));
    }
    /* Back at page 0, a right swipe does nothing. */
    while (cur > 0) {
        on_event(EV_GESTURE, GESTURE_RIGHT, 0);
        counter_parts("reading_multi", &cur, &total);
    }
    on_event(EV_GESTURE, GESTURE_RIGHT, 0);
    counter_parts("reading_multi", &cur, &total);
    assert(cur == 0);
}

static void test_suggestion_pagination_and_start_shuffle(void)
{
    static char raw[FAKE_MAX_TEXT];
    static char expected[FAKE_MAX_TEXT];
    static char pages[64][FAKE_MAX_TEXT];
    build_mixed_reply(raw, sizeof raw, "\n[[TAROT count=3 positions=現況|阻力|建議]]");
    expected_reply(raw, expected, sizeof expected);
    fresh_app();
    click("事業");
    confirm_send();
    snprintf(reply_text, sizeof reply_text, "%s", raw);
    on_event(EV_CHAT, CHAT_DONE, 3);
    assert_safe_screen("suggestion_multi");

    int page = 0, total = 0;
    counter_parts("suggestion_multi", &page, &total);
    assert(total > 1);
    int p = 0;
    size_t joined_len = 0;
    static char joined[FAKE_MAX_TEXT];
    joined[0] = 0;
    while (p < total) {
        int cur = -1, tot = -1;
        counter_parts("suggestion_multi", &cur, &tot);
        assert(cur == p && tot == total);
        assert_title_and_counter("suggestion_multi", "點切入", p, total);
        assert_text_metrics("suggestion_multi");
        assert_footer_for(MODE_SUGGESTION, p, total);
        assert_safe_screen("suggestion_multi");
        copy_body_text(pages[p], sizeof pages[p]);
        assert_valid_utf8(pages[p]);
        size_t len = strlen(pages[p]);
        assert(joined_len + len < sizeof joined);
        memcpy(joined + joined_len, pages[p], len);
        joined_len += len;
        joined[joined_len] = 0;
        if (p == total - 1) break;
        if (p % 2 == 0) click("下一頁");
        else on_event(EV_GESTURE, GESTURE_LEFT, 0);
        p++;
    }
    assert(p == total - 1);
    assert(!strcmp(joined, expected));
    /* On the last suggestion page, start-shuffle moves to the shuffle screen. */
    click("開始洗牌");
    assert_safe_screen("shuffle_from_suggestion");
    assert(find_button("跳過"));
    int card_count = 0;
    for (int id = 2; id < next_obj; id++) {
        if (!obj[id].active || obj[id].type != W_OBJ) continue;
        if (obj[id].parent == UI_ROOT && obj[id].props[P_WIDTH] == 64 && obj[id].props[P_HEIGHT] == 100)
            card_count++;
    }
    assert(card_count == 18);
}

static void test_pagination_utf8_no_split(void)
{
    static char raw[FAKE_MAX_TEXT];
    static char expected[FAKE_MAX_TEXT];
    raw[0] = 0;
    for (int i = 0; i < 80; i++) {
        assert(strlen(raw) + 40 < sizeof raw);
        strcat(raw, "塔羅牌😀สมอง corazón ");
        if (i % 11 == 10) strcat(raw, "\n\n");
    }
    strcpy(expected, raw);
    start_reading_with_reply(raw);
    assert_safe_screen("utf8_reading");
    int page = 0, total = 0;
    counter_parts("utf8_reading", &page, &total);
    assert(total > 1);
    static char joined[FAKE_MAX_TEXT];
    joined[0] = 0;
    size_t joined_len = 0;
    for (int p = 0; p < total; p++) {
        int cur = -1, tot = -1;
        counter_parts("utf8_reading", &cur, &tot);
        assert(cur == p && tot == total);
        assert_title_and_counter("utf8_reading", "解讀", p, total);
        assert_text_metrics("utf8_reading");
        assert_footer_for(MODE_READING, p, total);
        char body[FAKE_MAX_TEXT];
        copy_body_text(body, sizeof body);
        assert_valid_utf8(body);
        size_t len = strlen(body);
        assert(joined_len + len < sizeof joined);
        memcpy(joined + joined_len, body, len);
        joined_len += len;
        joined[joined_len] = 0;
        if (p < total - 1) on_event(EV_GESTURE, GESTURE_LEFT, 0);
    }
    assert(!strcmp(joined, expected));
}

static void test_pagination_many_short_lines(void)
{
    static char raw[FAKE_MAX_TEXT];
    static char expected[FAKE_MAX_TEXT];
    memset(raw, '\n', 1000);
    raw[1000] = 0;
    memcpy(expected, raw, 1001);
    start_reading_with_reply(raw);
    assert_safe_screen("newline_reading");
    int page = 0, total = 0;
    counter_parts("newline_reading", &page, &total);
    assert(total > 100);
    static char joined[FAKE_MAX_TEXT];
    joined[0] = 0;
    size_t joined_len = 0;
    for (int p = 0; p < total; p++) {
        int cur = -1, tot = -1;
        counter_parts("newline_reading", &cur, &tot);
        assert(cur == p && tot == total);
        assert_title_and_counter("newline_reading", "解讀", p, total);
        assert_text_metrics("newline_reading");
        assert_footer_for(MODE_READING, p, total);
        char body[FAKE_MAX_TEXT];
        copy_body_text(body, sizeof body);
        size_t len = strlen(body);
        assert(joined_len + len < sizeof joined);
        memcpy(joined + joined_len, body, len);
        joined_len += len;
        joined[joined_len] = 0;
        if (p < total - 1) click("下一頁");
    }
    assert(!strcmp(joined, expected));
}

static void test_all_screens_safe_rects_and_flow(void)
{
    fresh_app();
    assert_safe_screen("theme");
    click("感情");
    confirm_send();
    assert_safe_screen("thinking");
    snprintf(reply_text, sizeof reply_text,
             "先靜心。\n[[TAROT count=3 positions=現況|阻力|建議]]");
    on_event(EV_CHAT, CHAT_DONE, 4);
    assert_safe_screen("suggestion_single");
    assert_title_and_counter("suggestion_single", "點切入", 0, 1);
    assert_text_metrics("suggestion_single");
    const char *last_want[] = {"開始洗牌"};
    assert_footer("suggestion_single", last_want, 1);
    click("開始洗牌");
    assert_safe_screen("shuffle");
    assert(find_button("跳過"));
    /* Finger movement keeps all 18 cards inside the content area. */
    on_event(EV_TOUCH_DOWN, 100, 150);
    on_event(EV_TOUCH_MOVE, 460, 20);
    on_event(EV_TOUCH_UP, 460, 20);
    assert_safe_screen("shuffle_after_move");
    /* Swipe left/right doesn't page away from shuffle, and skip goes to cut. */
    click("跳過");
    assert_safe_screen("cut");
    assert_cut_piles("cut_before");
    assert_cut_buttons(1);
    click("切牌");
    assert_safe_screen("cut_merging");
    fake_advance(1000);
    assert_safe_screen("cut_done");
    assert_cut_buttons(0);
    click("抽牌");
    assert_safe_screen("fan");
    for (int i = 0; i < 3; i++) {
        tap_object(find_fan_card(i));
        assert_safe_screen("fan_selected");
    }
    assert(find_button("開牌"));
    click("開牌");
    assert_safe_screen("reveal");
    click("解讀");
    confirm_send();
    assert_safe_screen("reading_thinking");
    static const char read_reply[] = "現況：平穩。\n阻力：猶豫。\n\n建議：先觀察，再行動。";
    snprintf(reply_text, sizeof reply_text, "%s", read_reply);
    on_event(EV_CHAT, CHAT_DONE, 5);
    assert_safe_screen("reading_single");
    /* Ending actions are wired: ask new direction returns to the theme screen. */
    click("問新方向");
    assert_safe_screen("theme_from_reading");
    assert(find_button("感情"));
}

static void reveal_for_count(int count)
{
    fresh_app();
    click("健康");
    confirm_send();
    snprintf(reply_text, sizeof reply_text,
             "先靜心。\n[[TAROT count=%d positions=一|二|三|四|五]]", count);
    on_event(EV_CHAT, CHAT_DONE, 20);
    click("開始洗牌");
    click("跳過");
    click("抽牌");
    assert_safe_screen("fan");
    for (int i = 0; i < count; i++) {
        tap_object(find_fan_card(i));
        assert_safe_screen("fan_selected");
    }
    assert(find_button("開牌"));
    click("開牌");
    assert_safe_screen("reveal");
    assert(find_button("解讀"));
}

static void test_reveal_safe_for_each_draw_count(void)
{
    for (int count = 1; count <= 5; count++) {
        fflush(stdout);
        pid_t pid = fork();
        assert(pid >= 0);
        if (pid == 0) {
            reveal_for_count(count);
            _exit(0);
        }
        int status = 0;
        assert(waitpid(pid, &status, 0) == pid);
        if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
            fprintf(stderr, "FAIL reveal count=%d\n", count);
            exit(1);
        }
    }
    printf("ok reveal_safe_for_each_draw_count\n");
}

static void test_reading_last_actions_and_single_finish(void)
{
    fresh_app();
    click("其他");
    confirm_send();
    snprintf(reply_text, sizeof reply_text, "先靜心。\n[[TAROT count=1 positions=建議]]");
    on_event(EV_CHAT, CHAT_DONE, 30);
    click("開始洗牌");
    click("跳過");
    click("抽牌");
    tap_object(find_fan_card(0));
    click("開牌");
    click("解讀");
    confirm_send();
    snprintf(reply_text, sizeof reply_text, "只有一頁。");
    on_event(EV_CHAT, CHAT_DONE, 31);
    assert_safe_screen("reading_one");
    click("完結");
    assert(exited == 1);
}

static void test_shuffle_spread_gesture_gather_to_cut(void)
{
    fresh_app();
    click("感情");
    confirm_send();
    snprintf(reply_text, sizeof reply_text,
             "先靜心。\n[[TAROT count=3 positions=現況|阻力|建議]]");
    on_event(EV_CHAT, CHAT_DONE, 60);
    click("開始洗牌");
    assert_safe_screen("shuffle_start");
    assert(state == S_SHUFFLE);
    assert(find_button("跳過"));
    assert(label_text_contains("洗牌進度 0%"));

    int cards[18];
    collect_objects(UI_ROOT, W_OBJ, 64, 100, cards, 18);
    int ncards = 0;
    for (int id = 2; id < next_obj; id++) {
        if (obj[id].active && obj[id].parent == UI_ROOT && obj[id].type == W_OBJ &&
            obj[id].props[P_WIDTH] == 64 && obj[id].props[P_HEIGHT] == 100)
            ncards++;
    }
    assert(ncards == 18);

    int32_t init_x[18], init_y[18], init_rot[18];
    int32_t min_x = 10000, max_x = -10000, min_y = 10000, max_y = -10000;
    for (int i = 0; i < 18; i++) {
        int32_t x, y, w, h;
        obj_rect(cards[i], &x, &y, &w, &h);
        init_x[i] = x;
        init_y[i] = y;
        init_rot[i] = obj[cards[i]].props[P_TRANSFORM_ROTATION];
        if (x < min_x) min_x = x;
        if (x > max_x) max_x = x;
        if (y < min_y) min_y = y;
        if (y > max_y) max_y = y;
    }
    assert(max_x - min_x >= 300);
    assert(max_y - min_y >= 180);
    for (int i = 0; i < 18; i++) {
        for (int j = i + 1; j < 18; j++) {
            int32_t dx = init_x[i] - init_x[j], dy = init_y[i] - init_y[j];
            assert(dx * dx + dy * dy >= 30 * 30);
        }
    }

    /* Touch movement near cards moves and rotates some without clumping. */
    on_event(EV_TOUCH_DOWN, 240, 190);
    static const int32_t path[][2] = {
        {300, 190}, {300, 240}, {280, 280}, {240, 300}, {200, 300},
        {160, 280}, {140, 240}, {140, 190}, {160, 140}, {200, 100},
        {240, 100}, {280, 140}
    };
    for (size_t i = 0; i < sizeof path / sizeof path[0]; i++)
        on_event(EV_TOUCH_MOVE, path[i][0], path[i][1]);
    assert(state == S_SHUFFLE);
    assert_safe_screen("shuffle_after_gesture");
    int moved = 0, rotated = 0;
    int32_t cur_x[18], cur_y[18];
    for (int i = 0; i < 18; i++) {
        int32_t x, y, w, h;
        obj_rect(cards[i], &x, &y, &w, &h);
        cur_x[i] = x;
        cur_y[i] = y;
        if (x != init_x[i] || y != init_y[i]) moved++;
        if (obj[cards[i]].props[P_TRANSFORM_ROTATION] != init_rot[i]) rotated++;
    }
    assert(moved > 0);
    assert(rotated > 0);
    min_x = max_x = cur_x[0];
    for (int i = 0; i < 18; i++) {
        if (cur_x[i] < min_x) min_x = cur_x[i];
        if (cur_x[i] > max_x) max_x = cur_x[i];
        for (int j = i + 1; j < 18; j++) {
            int32_t dx = cur_x[i] - cur_x[j], dy = cur_y[i] - cur_y[j];
            assert(dx * dx + dy * dy >= 15 * 15);
        }
    }
    assert(max_x - min_x >= 200);
    int prog_id = find_label_starts("洗牌進度");
    assert(strcmp(obj[prog_id].text, "洗牌進度 0%") != 0);

    /* Reach the threshold: cards gather to a centered deck, then cut directly. */
    int32_t gx = 60, gy = 120;
    on_event(EV_TOUCH_UP, 280, 140);
    on_event(EV_TOUCH_DOWN, gx, gy);
    for (int step = 0; step < 40 && state == S_SHUFFLE; step++) {
        gx = (step % 2) ? 60 : 420;
        gy = (step % 2) ? 120 : 280;
        on_event(EV_TOUCH_MOVE, gx, gy);
    }
    assert(state != S_SHUFFLE);
    on_event(EV_TOUCH_UP, gx, gy);
    assert_safe_screen("shuffle_gather_start");
    assert(label_text_contains("洗牌進度 100%"));
    assert(!label_text_contains("洗好喇"));
    assert(!find_button("再切一次"));

    /* Mid-gather cards have moved toward the center (still no ready screen). */
    fake_advance(160);
    assert_safe_screen("shuffle_gather_mid");
    assert(!label_text_contains("洗好喇"));
    int32_t mid_min_x = 10000, mid_max_x = -10000;
    int gcards = 0;
    for (int id = 2; id < next_obj; id++) {
        if (!obj[id].active || obj[id].parent != UI_ROOT || obj[id].type != W_OBJ) continue;
        if (obj[id].props[P_WIDTH] != 64 || obj[id].props[P_HEIGHT] != 100) continue;
        int32_t x, y, w, h;
        obj_rect(id, &x, &y, &w, &h);
        gcards++;
        if (x < mid_min_x) mid_min_x = x;
        if (x > mid_max_x) mid_max_x = x;
    }
    assert(gcards == 18);
    assert(mid_max_x - mid_min_x < max_x - min_x);

    /* The gather completes quickly and goes directly to the cut screen. */
    fake_advance(500);
    assert(state == S_CUT);
    assert_safe_screen("shuffle_to_cut");
    assert_cut_piles("shuffle_to_cut");
    assert_cut_buttons(1);
    assert(!label_text_contains("洗好喇"));
    assert(!find_button("跳過"));
}

static void test_cut_interactions_merge_and_repeated_cut(void)
{
    enter_cut_and_check();

    int left, right;
    find_cut_piles(&left, &right);
    int32_t lx, ly, lw, lh;
    obj_rect(left, &lx, &ly, &lw, &lh);
    int marker = find_marker();
    int32_t mx0, my0, mw, mh;
    obj_rect(marker, &mx0, &my0, &mw, &mh);

    int track = find_track();
    int32_t tx, ty, tw, th;
    obj_rect(track, &tx, &ty, &tw, &th);

    /* Tap the right end of the track: clamped to 77/1. */
    on_event(EV_TOUCH_DOWN, tx + tw - 1, ty + th / 2);
    on_event(EV_TOUCH_UP, tx + tw - 1, ty + th / 2);
    assert(parse_prefixed_count("上堆") == 77);
    assert(parse_prefixed_count("下堆") == 1);
    assert_safe_screen("cut_tap_right");
    int32_t mx_right, my_right, mw2, mh2;
    obj_rect(find_marker(), &mx_right, &my_right, &mw2, &mh2);
    assert(mx_right > mx0);

    /* Tap the left end: clamped to 1/77. */
    on_event(EV_TOUCH_DOWN, tx + 1, ty + th / 2);
    on_event(EV_TOUCH_UP, tx + 1, ty + th / 2);
    assert(parse_prefixed_count("上堆") == 1);
    assert(parse_prefixed_count("下堆") == 77);
    int32_t mx_left, my_left, mw3, mh3;
    obj_rect(find_marker(), &mx_left, &my_left, &mw3, &mh3);
    assert(mx_left < mx_right);

    /* Horizontal drag anywhere in the pile area updates the split, clamped. */
    on_event(EV_TOUCH_DOWN, lx + lw / 2, ly + lh / 2);
    on_event(EV_TOUCH_MOVE, 10000, ly + lh / 2);
    assert(parse_prefixed_count("上堆") == 77);
    assert(parse_prefixed_count("下堆") == 1);
    on_event(EV_TOUCH_MOVE, -10000, ly + lh / 2);
    assert(parse_prefixed_count("上堆") == 1);
    assert(parse_prefixed_count("下堆") == 77);
    on_event(EV_TOUCH_MOVE, 188, ly + lh / 2);
    on_event(EV_TOUCH_UP, 188, ly + lh / 2);
    assert(parse_prefixed_count("上堆") >= 1);
    assert(parse_prefixed_count("下堆") >= 1);
    assert(parse_prefixed_count("上堆") + parse_prefixed_count("下堆") == 78);
    assert_safe_screen("cut_after_drag");
    int chosen_cut = parse_prefixed_count("上堆");
    assert(chosen_cut > 1 && chosen_cut < 77);

    /* Before cutting, draw is available and works (secondary action). */
    int b_draw = find_button("抽牌");
    assert(b_draw);

    /* Cut rotates the deck, then animates the piles merging. */
    uint8_t before_deck[78], before_rev[78];
    memcpy(before_deck, deck, 78);
    memcpy(before_rev, rev, 78);
    click("切牌");
    assert_safe_screen("cut_merge_start");
    assert(!find_button("再切一次"));
    int32_t sep_start = -1;
    {
        int ml, mr;
        find_cut_piles(&ml, &mr);
        int32_t ax, ay, aw, ah, bx, by, bw, bh;
        obj_rect(ml, &ax, &ay, &aw, &ah);
        obj_rect(mr, &bx, &by, &bw, &bh);
        sep_start = bx - ax;
        assert(sep_start > 40);
        assert(ay == CUT_PILE_Y && by == CUT_PILE_Y);
    }
    fake_advance(80);
    assert_safe_screen("cut_merge_mid");
    int32_t sep_mid = -1;
    {
        int ml, mr;
        find_cut_piles(&ml, &mr);
        int32_t ax, ay, aw, ah, bx, by, bw, bh;
        obj_rect(ml, &ax, &ay, &aw, &ah);
        obj_rect(mr, &bx, &by, &bw, &bh);
        sep_mid = bx - ax;
        assert(sep_mid < sep_start);
        assert(ay == by);
        assert(ay > CUT_PILE_Y && ay < 155); /* animates vertically to the merged pile */
    }
    assert(!find_button("再切一次"));
    fake_advance(500);
    assert_safe_screen("cut_merge_done");
    assert_cut_buttons(0);
    assert(count_objects(UI_ROOT, W_OBJ, 110, 170) == 1);
    int merged_id = 0;
    for (int id = 2; id < next_obj; id++) {
        if (obj[id].active && obj[id].parent == UI_ROOT && obj[id].type == W_OBJ &&
            obj[id].props[P_WIDTH] == 110 && obj[id].props[P_HEIGHT] == 170)
            merged_id = id;
    }
    assert(merged_id);
    int32_t cx, cy, cw, ch;
    obj_rect(merged_id, &cx, &cy, &cw, &ch);
    assert(cx + cw / 2 >= 220 && cx + cw / 2 <= 260);
    assert(cy == 155);
    assert(cx >= TEST_SAFE && cx + cw <= TEST_SAFE_RIGHT);
    assert(cy >= TEST_SAFE && cy + ch <= TEST_SAFE_BOTTOM);

    /* Upper pile moved below lower pile: deck rotated by upper count. */
    for (int i = 0; i < 78; i++) {
        assert(deck[i] == before_deck[(i + chosen_cut) % 78]);
        assert(rev[i] == before_rev[(i + chosen_cut) % 78]);
    }

    /* Cut again returns to split selection on the current deck. */
    uint8_t after_first_deck[78], after_first_rev[78];
    memcpy(after_first_deck, deck, 78);
    memcpy(after_first_rev, rev, 78);
    click("再切一次");
    assert_safe_screen("cut_again");
    assert_cut_piles("cut_again");
    assert_cut_buttons(1);
    assert(!memcmp(after_first_deck, deck, 78));
    assert(!memcmp(after_first_rev, rev, 78));
    int first_cut = parse_prefixed_count("上堆");
    (void)first_cut;

    /* Choose a different split and cut again. */
    int track2 = find_track();
    int32_t tx2, ty2, tw2, th2;
    obj_rect(track2, &tx2, &ty2, &tw2, &th2);
    on_event(EV_TOUCH_DOWN, tx2 + tw2 / 4, ty2 + th2 / 2);
    on_event(EV_TOUCH_UP, tx2 + tw2 / 4, ty2 + th2 / 2);
    int second_cut = parse_prefixed_count("上堆");
    assert(second_cut >= 1 && second_cut <= 77);
    uint8_t deck2[78], rev2[78];
    memcpy(deck2, deck, 78);
    memcpy(rev2, rev, 78);
    click("切牌");
    fake_advance(1000);
    assert_safe_screen("cut_second_done");
    assert_cut_buttons(0);
    for (int i = 0; i < 78; i++) {
        assert(deck[i] == deck2[(i + second_cut) % 78]);
        assert(rev[i] == rev2[(i + second_cut) % 78]);
    }

    /* Drawing after cutting goes to the fan. */
    click("抽牌");
    assert_safe_screen("fan_after_cut");
    assert(state == S_FAN);
    (void)find_fan_card(0);
}

static void test_cut_track_and_knob_drag(void)
{
    enter_cut_and_check();
    assert(label_text_contains("滑桿"));

    int track = find_track();
    int32_t tx, ty, tw, th;
    obj_rect(track, &tx, &ty, &tw, &th);

    /* Dragging directly on the visible track updates the split continuously. */
    on_event(EV_TOUCH_DOWN, tx + tw / 4, ty + th / 2);
    on_event(EV_TOUCH_MOVE, tx + tw * 3 / 4, ty + th / 2);
    int right_split = parse_prefixed_count("上堆");
    assert(right_split > 50 && right_split < 77);
    on_event(EV_TOUCH_MOVE, tx + tw / 4, ty + th / 2);
    int left_split = parse_prefixed_count("上堆");
    assert(left_split >= 1 && left_split < 30);
    on_event(EV_TOUCH_UP, tx + tw / 4, ty + th / 2);

    /* The knob can be grabbed at its lower edge and dragged too. */
    int marker = find_marker();
    int32_t mx, my, mw, mh;
    obj_rect(marker, &mx, &my, &mw, &mh);
    on_event(EV_TOUCH_DOWN, mx + mw / 2, my + mh - 1);
    on_event(EV_TOUCH_MOVE, tx + tw - 1, ty + th / 2);
    assert(parse_prefixed_count("上堆") == 77);
    assert(parse_prefixed_count("下堆") == 1);
    on_event(EV_TOUCH_UP, tx + tw - 1, ty + th / 2);
    assert_safe_screen("cut_track_drag");
}

static void test_cut_touch_target_scope(void)
{
    enter_cut_and_check();
    const int initial = parse_prefixed_count("上堆");
    assert(initial == 39);

    /* Touches starting in the title/subtitle area do not change the split,
     * even when they move horizontally across the screen. */
    on_event(EV_TOUCH_DOWN, 120, 70);
    on_event(EV_TOUCH_MOVE, 420, 70);
    on_event(EV_TOUCH_UP, 420, 70);
    assert(parse_prefixed_count("上堆") == initial);

    /* Touches starting in the footer area do not drag the split either. */
    on_event(EV_TOUCH_DOWN, 100, 430);
    on_event(EV_TOUCH_MOVE, 420, 430);
    on_event(EV_TOUCH_UP, 420, 430);
    assert(parse_prefixed_count("上堆") == initial);

    int track = find_track();
    int32_t tx, ty, tw, th;
    obj_rect(track, &tx, &ty, &tw, &th);

    /* A tap just outside the track's small tolerance does not jump the split. */
    on_event(EV_TOUCH_DOWN, tx + tw - 20, ty - 10);
    on_event(EV_TOUCH_UP, tx + tw - 20, ty - 10);
    assert(parse_prefixed_count("上堆") == initial);

    /* A tap on the actual track jumps the split. */
    on_event(EV_TOUCH_DOWN, tx + tw - 1, ty + th / 2);
    on_event(EV_TOUCH_UP, tx + tw - 1, ty + th / 2);
    assert(parse_prefixed_count("上堆") == 77);

    /* A drag that starts in the pile area updates the split. */
    int left, right;
    find_cut_piles(&left, &right);
    int32_t lx, ly, lw, lh;
    obj_rect(left, &lx, &ly, &lw, &lh);
    on_event(EV_TOUCH_DOWN, lx + lw / 2, ly + lh / 2);
    on_event(EV_TOUCH_MOVE, tx + tw / 2, ly + lh / 2);
    on_event(EV_TOUCH_UP, tx + tw / 2, ly + lh / 2);
    const int dragged = parse_prefixed_count("上堆");
    assert(dragged > 1 && dragged < 77);
    assert_safe_screen("cut_touch_scope");
}

static void test_reveal_reversed_cards_upside_down(void)
{
    fresh_app();
    click("感情");
    confirm_send();
    snprintf(reply_text, sizeof reply_text,
             "先靜心。\n[[TAROT count=2 positions=現況|阻力]]");
    on_event(EV_CHAT, CHAT_DONE, 40);
    click("開始洗牌");
    click("跳過");
    click("抽牌");
    assert(state == S_FAN);
    tap_object(find_fan_card(0));
    tap_object(find_fan_card(2));
    assert(state == S_FAN && fan_nsel == 2);

    /* Deterministic orientation: first picked card reversed, second upright. */
    rev[picked[0]] = 1;
    rev[picked[1]] = 0;
    click("開牌");
    assert(state == S_REVEAL);

    int seen = 0;
    for (int id = 2; id < next_obj; id++) {
        if (!obj[id].active || obj[id].parent != UI_ROOT || obj[id].type != W_OBJ) continue;
        if (obj[id].props[P_WIDTH] != 110 || obj[id].props[P_HEIGHT] != 170) continue;
        int32_t x, y, w, h;
        obj_rect(id, &x, &y, &w, &h);
        /* Two-card layout places position 0 at x=110 and position 1 at x=260. */
        int order = (x < 200) ? 0 : 1;
        int rot = obj[id].props[P_TRANSFORM_ROTATION];
        int label = 0;
        for (int c = 2; c < next_obj; c++) {
            if (obj[c].active && obj[c].parent == id && obj[c].type == W_LABEL) label = c;
        }
        assert(label);
        char expected[32];
        card_name(deck[picked[order]], expected);
        assert(obj[label].text && !strcmp(obj[label].text, expected));
        if (rev[picked[order]]) {
            /* P_TRANSFORM_ROTATION takes degrees: a reversed card is a half
             * turn (180), not five full turns (1800, which looks upright). */
            assert(rot == 180);
        } else {
            assert(rot == 0);
        }
        seen++;
    }
    assert(seen == 2);
    assert_safe_screen("reveal_reversed");
}

static void assert_logs_static(void)
{
    for (int i = 0; i < log_count; i++) {
        assert(strncmp(log_lines[i], "tarot: ", 7) == 0);
        assert(strlen(log_lines[i]) < 120);
    }
}

static int log_contains(const char *needle)
{
    for (int i = 0; i < log_count; i++)
        if (strstr(log_lines[i], needle)) return 1;
    return 0;
}

static void assert_no_log_contains(const char *needle)
{
    for (int i = 0; i < log_count; i++) assert(!strstr(log_lines[i], needle));
}

static void start_with_failed_open(int failures)
{
    fake_reset();
    chat_open_fail_times = failures;
    chat_open_fail_code = ERR_OFFLINE;
    on_start();
}

static void test_chat_open_startup_failure_reopened_on_send(void)
{
    start_with_failed_open(1);
    assert(chat_opens == 1);
    assert(state == S_THEME);
    assert(find_button("感情"));
    assert(log_contains("chat open failed"));

    click("感情");
    assert(chat_opens == 2); /* retried before the send */
    assert(chat_sends == 1);
    assert(state == S_WAIT);
    assert(!find_button("重試"));
    confirm_send();
    snprintf(reply_text, sizeof reply_text,
             "先靜心。\n[[TAROT count=2 positions=現況|阻力]]");
    fake_chat_role = ROLE_MUSE;
    on_event(EV_CHAT, CHAT_DONE, 501);
    assert(state == S_SUGGEST);
    assert(draw_count == 2);
    assert(find_button("開始洗牌"));
    assert_no_log_contains("先靜心");
    assert_logs_static();
}

static void test_chat_open_failure_at_send_retry_immediate(void)
{
    start_with_failed_open(2); /* startup and first send attempt fail offline */
    assert(chat_opens == 1);
    click("感情");
    assert(chat_opens == 2);
    assert(chat_sends == 0);
    assert(state == S_WAIT);
    assert(find_button("重試"));
    assert(find_button("返回"));
    assert(label_text_contains("傳送失敗"));
    assert(!label_text_contains("等唔到"));
    assert(!tmr_active[TIMER_CHAT]); /* no 45 s reply timer was armed */
    assert(log_contains("chat open failed"));

    /* No 45 s timeout: the failure screen stays the immediate send failure. */
    fake_advance(60000);
    assert(state == S_WAIT);
    assert(find_button("重試"));
    assert(label_text_contains("傳送失敗"));
    assert(!log_contains("reply timeout"));

    click("重試");
    assert(chat_opens == 3);
    assert(chat_sends == 1);
    assert(state == S_WAIT);
    assert(!find_button("重試"));
    assert(tmr_active[TIMER_CHAT]);
    confirm_send();
    snprintf(reply_text, sizeof reply_text,
             "先靜心。\n[[TAROT count=1 positions=建議]]");
    fake_chat_role = ROLE_MUSE;
    on_event(EV_CHAT, CHAT_DONE, 502);
    assert(state == S_SUGGEST);
    assert_no_log_contains("主題：");
    assert_no_log_contains("感情");
    assert_logs_static();
}

static void test_chat_history_done_before_send_confirmed_ignored(void)
{
    fake_reset();
    on_start();
    click("感情");
    assert(chat_sends == 1);
    assert(state == S_WAIT);
    int op = chat_op_counter;
    assert(op > 0);

    /* A pre-existing history Muse reply completes before EV_DONE confirms
     * the new send and must be ignored. */
    snprintf(reply_text, sizeof reply_text,
             "舊記憶回覆\n[[TAROT count=5 positions=一|二|三|四|五]]");
    fake_chat_role = ROLE_MUSE;
    on_event(EV_CHAT, CHAT_DONE, 601);
    assert(state == S_WAIT);
    assert(!find_button("重試"));
    assert(log_contains("before send confirmed"));
    assert_no_log_contains("舊記憶");

    on_event(EV_DONE, op, 0);
    assert(state == S_WAIT); /* confirmation alone does not finish the wait */

    snprintf(reply_text, sizeof reply_text,
             "新解讀\n[[TAROT count=2 positions=現況|阻力]]");
    on_event(EV_CHAT, CHAT_DONE, 602);
    assert(state == S_SUGGEST);
    assert(draw_count == 2);
    assert(find_button("開始洗牌"));
    assert_no_log_contains("新解讀");
    assert_logs_static();
}

static void test_chat_unexpected_done_diagnostics_and_empty_repeat(void)
{
    fake_reset();
    on_start();
    click("感情");
    confirm_send();

    /* Wrong role is ignored with a static log. */
    fake_chat_role = ROLE_USER;
    snprintf(reply_text, sizeof reply_text, "私人對話內容");
    on_event(EV_CHAT, CHAT_DONE, 701);
    assert(state == S_WAIT);
    assert(log_contains("non-muse role"));

    /* Repeated empty Muse completions are ignored without failing the wait. */
    fake_chat_role = ROLE_MUSE;
    reply_text[0] = 0;
    on_event(EV_CHAT, CHAT_DONE, 702);
    assert(state == S_WAIT);
    on_event(EV_CHAT, CHAT_DONE, 703);
    assert(state == S_WAIT);
    assert(log_contains("empty reply"));
    assert(!find_button("重試"));

    /* A later non-empty Muse completion still finishes the wait. */
    snprintf(reply_text, sizeof reply_text,
             "先靜心。\n[[TAROT count=1 positions=建議]]");
    on_event(EV_CHAT, CHAT_DONE, 704);
    assert(state == S_SUGGEST);
    assert_no_log_contains("私人對話");
    assert_no_log_contains("先靜心");
    assert_logs_static();
}

static void test_chat_read_failure_diagnostic_and_retry(void)
{
    fake_reset();
    on_start();
    click("感情");
    confirm_send();
    fake_chat_role = ROLE_MUSE;
    chat_read_fail = 1;
    snprintf(reply_text, sizeof reply_text, "讀取失敗內容");
    on_event(EV_CHAT, CHAT_DONE, 801);
    assert(state == S_WAIT);
    assert(find_button("重試"));
    assert(label_text_contains("讀取失敗"));
    assert(!tmr_active[TIMER_CHAT]);
    assert(log_contains("read failed"));
    assert_no_log_contains("讀取失敗內容");

    chat_read_fail = 0;
    click("重試");
    assert(chat_sends == 2);
    assert(state == S_WAIT);
    assert(!find_button("重試"));
    confirm_send();
    snprintf(reply_text, sizeof reply_text,
             "先靜心。\n[[TAROT count=1 positions=建議]]");
    on_event(EV_CHAT, CHAT_DONE, 802);
    assert(state == S_SUGGEST);
    assert_logs_static();
}

static void test_chat_live_activity_extends_reply_timeout(void)
{
    fake_reset();
    on_start();
    click("感情");
    confirm_send();

    fake_advance(40000);
    assert(state == S_WAIT && !find_button("重試"));
    on_event(EV_CHAT, CHAT_TEXT, 55);
    fake_advance(20000); /* 60 s total but only 20 s since live text */
    assert(state == S_WAIT && !find_button("重試"));
    on_event(EV_CHAT, CHAT_BUSY, 1);
    fake_advance(44000); /* 44 s since busy, still under the renewed 45 s */
    assert(state == S_WAIT && !find_button("重試"));
    fake_advance(2000); /* now past 45 s with no activity */
    assert(state == S_WAIT);
    assert(find_button("重試"));
    assert(label_text_contains("等唔到"));
    assert(log_contains("reply timeout"));
    assert_logs_static();
}

static void run_one(const char *name, void (*fn)(void))
{
    fflush(stdout);
    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        fn();
        _exit(0);
    }
    int status = 0;
    assert(waitpid(pid, &status, 0) == pid);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        fprintf(stderr, "FAIL %s\n", name);
        exit(1);
    }
    printf("ok %s\n", name);
}

int main(void)
{
    run_one("startup_looks_up_vibration_device", test_startup_looks_up_vibration_device);
    run_one("chat_long_session_utf8_trim", test_chat_long_session_utf8_trim);
    run_one("chat_send_failure_retry_no_record_dup",
            test_chat_send_failure_retry_no_record_dup);
    run_one("chat_ev_done_timeout_retry_and_events",
            test_chat_ev_done_timeout_retry_and_events);
    run_one("shuffle_milestone_pulses_dedupe", test_shuffle_milestone_pulses_dedupe);
    run_one("shuffle_threshold_half", test_shuffle_threshold_half);
    run_one("shuffle_dynamic_translation_tumble_no_clump",
            test_shuffle_dynamic_translation_tumble_no_clump);
    run_one("shuffle_completion_pulse_longer", test_shuffle_completion_pulse_longer);
    run_one("cut_confirm_pulse", test_cut_confirm_pulse);
    run_one("card_select_pulse", test_card_select_pulse);
    run_one("no_vibration_device_fallback", test_no_vibration_device_fallback);
    run_one("theme_safe_area", test_theme_safe_area);
    run_one("reading_single_page_shows_actions_immediately",
            test_reading_single_page_shows_actions_immediately);
    run_one("reading_multi_page_pagination_footer_and_swipes",
            test_reading_multi_page_pagination_footer_and_swipes);
    run_one("suggestion_pagination_and_start_shuffle",
            test_suggestion_pagination_and_start_shuffle);
    run_one("pagination_utf8_no_split", test_pagination_utf8_no_split);
    run_one("pagination_many_short_lines", test_pagination_many_short_lines);
    run_one("all_screens_safe_rects_and_flow", test_all_screens_safe_rects_and_flow);
    run_one("reveal_safe_for_each_draw_count", test_reveal_safe_for_each_draw_count);
    run_one("reveal_reversed_cards_upside_down", test_reveal_reversed_cards_upside_down);
    run_one("reading_last_actions_and_single_finish", test_reading_last_actions_and_single_finish);
    run_one("shuffle_spread_gesture_gather_to_cut", test_shuffle_spread_gesture_gather_to_cut);
    run_one("cut_interactions_merge_and_repeated_cut", test_cut_interactions_merge_and_repeated_cut);
    run_one("cut_track_and_knob_drag", test_cut_track_and_knob_drag);
    run_one("cut_touch_target_scope", test_cut_touch_target_scope);
    run_one("chat_open_startup_failure_reopened_on_send",
            test_chat_open_startup_failure_reopened_on_send);
    run_one("chat_open_failure_at_send_retry_immediate",
            test_chat_open_failure_at_send_retry_immediate);
    run_one("chat_history_done_before_send_confirmed_ignored",
            test_chat_history_done_before_send_confirmed_ignored);
    run_one("chat_unexpected_done_diagnostics_and_empty_repeat",
            test_chat_unexpected_done_diagnostics_and_empty_repeat);
    run_one("chat_read_failure_diagnostic_and_retry",
            test_chat_read_failure_diagnostic_and_retry);
    run_one("chat_live_activity_extends_reply_timeout",
            test_chat_live_activity_extends_reply_timeout);
    return 0;
}
