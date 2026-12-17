/* PictoCard for Nintendo DS: the live card preview on the top screen, the form on the touch screen. Cards go out
 * through PictoCard's JSON API, by email or as a letter to a Wii Message Board from PictoCard's own Wii Number. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <dirent.h>
#include <sys/stat.h>
#include <nds.h>
#include "app.h"
#include "api.h"
#include "doodle.h"
#include "font.h"
#include "gfx.h"
#include "image.h"
#include "input.h"
#include "kb.h"
#include "settings.h"
#include <dsupdate.h>
#include "theme.h"
#include "util.h"
#include "version.h"
#include "wiino.h"

#define BOTTOM 192
#define TEXT_BYTES 2048

typedef struct {
    int method; /* 0 email, 1 wii */
    char recipient_email[256];
    char sender_name[64];
    char sender_email[128];
    char recipient_wii[20];
    char message[TEXT_BYTES];
    char card_text[TEXT_BYTES];
    int font;       /* index into meta.fonts */
    int color;      /* index into the text colour palette, -1 follows the background */
    int dark;       /* card background */
    int attach;     /* wii: 0 none, 1 picture, 2 PictoCard */
    int doodle;     /* 1: the card is a doodle drawn on the DS, 0: a full PictoCard around a picture */
    int letterhead; /* index into meta.letterheads, -1 default */
    char picture_name[64];
    unsigned char *picture_jpeg; /* for sending */
    size_t picture_len;
    unsigned char *preview_jpeg; /* smaller, for live previews (the same buffer when the picture is small) */
    size_t preview_len;
    int preview_shared;
} draft_t;

typedef struct {
    const char *name;
    u32 rgb;
} swatch_t;

static const swatch_t PALETTE[] = {
    { "Black", 0x111111 }, { "White", 0xf5f5f7 }, { "Red", 0xd62d20 },  { "Orange", 0xf08a24 },
    { "Gold", 0xc9a227 },  { "Green", 0x2e9e4f }, { "Teal", 0x14a3a3 }, { "Blue", 0x1f6fd1 },
    { "Sky", 0x4fb4ea },   { "Purple", 0x7d4cc4 }, { "Pink", 0xe0569b }, { "Brown", 0x7a4b2a },
};
#define PALETTE_COUNT ((int)(sizeof PALETTE / sizeof *PALETTE))

static draft_t draft;

enum { SCR_CONNECT, SCR_FORM, SCR_PICK, SCR_FILES, SCR_KEYBOARD, SCR_DOODLE, SCR_REVIEW, SCR_VERIFY, SCR_DONE };
enum {
    F_NONE, F_METHOD, F_REC_EMAIL, F_SENDER_NAME, F_SENDER_EMAIL, F_REC_WII, F_FRIEND, F_ATTACH, F_LETTERHEAD,
    F_PICTURE, F_FONT, F_COLOR, F_BACKGROUND, F_MESSAGE, F_CARD_TEXT, F_REVIEW, F_SEND, F_EDIT, F_CODE,
    F_VERIFY_SEND, F_VERIFY_BACK, F_ANOTHER, F_EXIT, F_RETRY, F_UP, F_FILE
};

/* ── Rows: every list on the touch screen is made of these ─────────────── */
enum { R_INFO, R_FIELD, R_BUTTON, R_ITEM };
typedef struct {
    int id;
    int kind;
    int primary; /* a button drawn as the main one; for fields, the value is a placeholder */
    int has_swatch;
    u32 swatch;
    int selected; /* picker rows: the current choice */
    char label[80];
    char value[120];
} row_t;

#define MAX_ROWS 200
#define ROW_H 28
#define LIST_Y 22
#define LIST_H (192 - LIST_Y)
static row_t rows[MAX_ROWS];
static int row_count;
static int scroll;          /* pixels */
static int focus_id = F_METHOD;
static int focus;           /* row index */
static int rows_locked;     /* picker and file rows are made when opened, not rebuilt */

static int screen = SCR_CONNECT, return_screen = SCR_FORM;
static int frame, quit;
static int d_top = 1, d_bottom = 1;
static int version, preview_version = -1, requested_version = -1, changed_frame;
static image_t *preview_card, *preview_letter[MAX_LETTER_PAGES];
static int preview_letters, letter_page, show_card, pending_review;
static char preview_error[256];
static char verify_ticket[64], verify_email[128], verify_code[8];
static int done_wii;
static char screen_title[40];

/* alerts and "working" notices are drawn over the touch screen */
static char alert_text[256];
static int alert_on, alert_error;
static void (*work_fn)(void);
static char work_text[64];
static int work_wait;

static void dirty_all(void) { d_top = d_bottom = 1; }
#ifdef AUTOTEST
static int st_i_dbg, st_f_dbg;
#endif

static void show_alert(const char *text, int error)
{
    snprintf(alert_text, sizeof alert_text, "%s", text);
    alert_error = error;
    alert_on = 1;
    dirty_all();
}

static void draft_changed(void)
{
    version++;
    changed_frame = frame;
    d_top = 1;
}

/* ── Small helpers ──────────────────────────────────────────────────── */

static int count_chars(const char *s)
{
    int n = 0;
    for (; *s; s++) n += (*s & 0xC0) != 0x80;
    return n;
}

/* The shape the server accepts: name@domain.tld, with one @ and no spaces. */
static int valid_email(const char *s)
{
    const char *at = strchr(s, '@');
    if (!at || at == s || strchr(at + 1, '@') || strpbrk(s, " \t\r\n")) return 0;
    for (const char *p = at + 2; at[1] && *p; p++)
        if (*p == '.' && p[1]) return 1;
    return 0;
}

static int version_newer(const char *a, const char *b)
{
    int x[3] = { 0, 0, 0 }, y[3] = { 0, 0, 0 };
    sscanf(a, "%d.%d.%d", &x[0], &x[1], &x[2]);
    sscanf(b, "%d.%d.%d", &y[0], &y[1], &y[2]);
    for (int i = 0; i < 3; i++)
        if (x[i] != y[i]) return x[i] > y[i];
    return 0;
}

/* s cut to fit max_w pixels, with "..." when it does not */
static void fit_text(char *out, size_t len, const char *s, int max_w)
{
    snprintf(out, len, "%s", s);
    for (char *p = out; *p; p++)
        if (*p == '\n') *p = ' ';
    if (ds_width(out) <= max_w) return;
    size_t n = strlen(out);
    while (n > 0) {
        n = (size_t)utf8_prev(out, (int)n);
        out[n] = 0;
        char tmp[256];
        snprintf(tmp, sizeof tmp, "%s...", out);
        if (ds_width(tmp) <= max_w) {
            snprintf(out, len, "%.*s", (int)len - 1, tmp);
            return;
        }
    }
}

static u32 draft_text_color(void)
{
    if (draft.color >= 0 && draft.color < PALETTE_COUNT) return PALETTE[draft.color].rgb;
    return draft.dark ? 0xf5f5f7 : 0x111111;
}

static int makes_card(void) { return draft.method == 0 || draft.attach == 2; }
/* a doodle replaces the whole PictoCard layout: no text, font or background on the picture */
static int is_doodle(void) { return draft.doodle && makes_card(); }
static int styled_card(void) { return makes_card() && !is_doodle(); }
static int has_picture_field(void) { return draft.method == 0 || draft.attach != 0; }

/* ── Draft → JSON ─────────────────────────────────────────────────────── */

static char *draft_json(int for_send)
{
    sb_t b = { 0 };
    sb_putc(&b, '{');
    int wii = draft.method == 1;
    sb_key_str(&b, "method", wii ? "wii" : "email");
    sb_key_str(&b, "senderName", draft.sender_name);
    sb_key_str(&b, "cardText", draft.message);
    sb_key_str(&b, "wiiCardText", draft.card_text);
    if (meta.font_count) sb_key_str(&b, "font", meta.fonts[draft.font].id);
    char hex[8];
    snprintf(hex, sizeof hex, "#%06x", (unsigned)draft_text_color());
    sb_key_str(&b, "textColor", hex);
    sb_key_str(&b, "background", draft.dark ? "dark" : "light");
    if (is_doodle()) sb_key_str(&b, "cardType", "doodle");
    sb_key_str(&b, "wiiAttach", draft.attach == 1 ? "image" : draft.attach == 2 ? "card" : "none");
    sb_key_str(&b, "letterhead", draft.letterhead >= 0 ? meta.letterheads[draft.letterhead].id : "");
    if (has_picture_field()) {
        if (for_send && draft.picture_jpeg) sb_key_b64(&b, "image", draft.picture_jpeg, draft.picture_len);
        else if (draft.preview_jpeg) sb_key_b64(&b, "image", draft.preview_jpeg, draft.preview_len);
    }
    if (for_send) {
        if (wii) sb_key_str(&b, "recipientWii", draft.recipient_wii);
        else {
            sb_key_str(&b, "recipientEmail", draft.recipient_email);
            sb_key_str(&b, "senderEmail", draft.sender_email);
        }
    }
    sb_putc(&b, '}');
    if (b.failed) {
        free(b.s);
        return NULL;
    }
    return b.s;
}

/* ── Pictures ─────────────────────────────────────────────────────────── */

static pic_t *pending_picture;
static char pending_name[64];
static int pending_doodle;

static void clear_picture(void)
{
    if (!draft.preview_shared) free(draft.preview_jpeg);
    free(draft.picture_jpeg);
    draft.picture_jpeg = draft.preview_jpeg = NULL;
    draft.picture_len = draft.preview_len = 0;
    draft.preview_shared = 0;
    draft.picture_name[0] = 0;
}

/* Encode a decoded picture (or the doodle) as the draft's JPEGs. The DS has no FPU, so encoding is slow: pictures
 * are cut down first, and a picture small enough to preview as it is is encoded once. */
static void build_rows(void);

static void store_pending_picture(void)
{
    pic_t *img = pending_picture;
    pending_picture = NULL;
    if (!img) return;
    pic_t *big = pending_doodle ? NULL : pic_fit(img, 640, 480);
    const pic_t *send = pending_doodle ? img : big;
    size_t full_len = 0, prev_len = 0;
    unsigned char *full = send ? pic_encode_jpeg(send, 85, &full_len) : NULL;
    unsigned char *prev = full;
    int shared = 1;
    if (full && !pending_doodle && (send->w > 320 || send->h > 240)) {
        pic_t *small = pic_fit(send, 320, 240);
        prev = small ? pic_encode_jpeg(small, 75, &prev_len) : NULL;
        pic_free(small);
        shared = 0;
    } else prev_len = full_len;
    pic_free(big);
    pic_free(img);
    if (!full || !prev) {
        free(full);
        if (!shared) free(prev);
        show_alert("The DS ran out of memory preparing that picture.", 1);
        return;
    }
    clear_picture();
    draft.picture_jpeg = full;
    draft.picture_len = full_len;
    draft.preview_jpeg = prev;
    draft.preview_len = prev_len;
    draft.preview_shared = shared;
    draft.doodle = pending_doodle;
    snprintf(draft.picture_name, sizeof draft.picture_name, "%s", pending_name);
    draft_changed();
    screen = SCR_FORM;
    rows_locked = 0;
    build_rows();
    dirty_all();
}

static void queue_picture(pic_t *img, const char *name, int doodle)
{
    pic_free(pending_picture);
    pending_picture = img;
    pending_doodle = doodle;
    snprintf(pending_name, sizeof pending_name, "%s", name);
    snprintf(work_text, sizeof work_text, "Getting the picture ready...");
    work_fn = store_pending_picture;
    work_wait = 2;
    dirty_all();
}

/* ── File browser ────────────────────────────────────────────────────── */

typedef struct {
    char name[64];
    int dir;
} file_t;
#define MAX_FILES 300
static file_t files[MAX_FILES];
static int file_count;
static char cwd[320] = "fat:/";

static int is_image_name(const char *n)
{
    const char *dot = strrchr(n, '.');
    if (!dot) return 0;
    return !strcasecmp(dot, ".jpg") || !strcasecmp(dot, ".jpeg") || !strcasecmp(dot, ".png") || !strcasecmp(dot, ".bmp");
}

static int file_cmp(const void *a, const void *b)
{
    const file_t *x = a, *y = b;
    if (x->dir != y->dir) return y->dir - x->dir;
    return strcasecmp(x->name, y->name);
}

static row_t *add_row(int kind, int id, const char *label, const char *value);

static void open_files(void)
{
    file_count = 0;
    DIR *d = opendir(cwd);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) && file_count < MAX_FILES) {
            if (e->d_name[0] == '.') continue;
            int dir = e->d_type == DT_DIR;
            if (!dir && !is_image_name(e->d_name)) continue;
            snprintf(files[file_count].name, sizeof files[file_count].name, "%s", e->d_name);
            files[file_count].dir = dir;
            file_count++;
        }
        closedir(d);
    }
    qsort(files, file_count, sizeof files[0], file_cmp);
    row_count = 0;
    if (strcmp(cwd, "fat:/")) add_row(R_ITEM, F_UP, ".. (up one folder)", NULL);
    for (int i = 0; i < file_count; i++) {
        char label[80];
        snprintf(label, sizeof label, files[i].dir ? "%s/" : "%s", files[i].name);
        add_row(R_ITEM, F_FILE + i, label, NULL);
    }
    if (!file_count) add_row(R_INFO, F_NONE, "No pictures in this folder", NULL);
    rows_locked = 1;
    scroll = 0;
    focus = 0;
    screen = SCR_FILES;
    snprintf(screen_title, sizeof screen_title, "Choose a picture");
    dirty_all();
}

static void load_file(const char *path, const char *name)
{
    struct stat st;
    if (stat(path, &st) != 0 || st.st_size > 1500000) {
        show_alert("That file is too big for the DS (1.5 MB at most). Use a smaller picture.", 1);
        return;
    }
    size_t len;
    unsigned char *data = read_file(path, &len, 1500000);
    if (!data) {
        show_alert("Could not read that file.", 1);
        return;
    }
    pic_t *img = pic_decode(data, len, 400000);
    free(data);
    if (!img) {
        show_alert(pic_error(), 1);
        return;
    }
    queue_picture(img, name, 0);
}

static void file_picked(int index)
{
    char path[400];
    if (files[index].dir) {
        size_t n = strlen(cwd);
        snprintf(cwd + n, sizeof cwd - n, "%s/", files[index].name);
        open_files();
        return;
    }
    snprintf(path, sizeof path, "%s%s", cwd, files[index].name);
    load_file(path, files[index].name);
}

static void files_up(void)
{
    size_t n = strlen(cwd);
    if (n > 0 && cwd[n - 1] == '/') cwd[--n] = 0;
    char *slash = strrchr(cwd, '/');
    if (slash && slash > strchr(cwd, ':')) slash[1] = 0;
    else strcpy(cwd, "fat:/");
    open_files();
}

/* ── Rows for each screen ───────────────────────────────────────────── */

static row_t *add_row(int kind, int id, const char *label, const char *value)
{
    if (row_count >= MAX_ROWS) return &rows[MAX_ROWS - 1];
    row_t *r = &rows[row_count++];
    memset(r, 0, sizeof *r);
    r->kind = kind;
    r->id = id;
    if (label) snprintf(r->label, sizeof r->label, "%s", label);
    if (value) snprintf(r->value, sizeof r->value, "%s", value);
    return r;
}

static void field(int id, const char *label, const char *value, const char *placeholder)
{
    int empty = !value || !*value;
    char shown[120];
    fit_text(shown, sizeof shown, empty ? placeholder : value, 226);
    add_row(R_FIELD, id, label, shown)->primary = empty;
}

static const char *select_value(int id, u32 *swatch, int *has)
{
    *has = 0;
    switch (id) {
    case F_METHOD: return draft.method ? "Wii letter (Message Board)" : "Email";
    case F_ATTACH: return draft.attach == 0 ? "Nothing" : draft.attach == 1 ? "A picture" : "A PictoCard";
    case F_LETTERHEAD: return draft.letterhead >= 0 ? meta.letterheads[draft.letterhead].name : "Default";
    case F_FONT: return meta.font_count ? meta.fonts[draft.font].name : "Default";
    case F_COLOR:
        if (draft.color >= 0) {
            *has = 1;
            *swatch = PALETTE[draft.color].rgb;
            return PALETTE[draft.color].name;
        }
        return "Match the background";
    case F_BACKGROUND: return draft.dark ? "Dark" : "Light";
    case F_PICTURE: return draft.picture_jpeg ? draft.picture_name : "Tap to choose";
    }
    return "";
}

static void select_field(int id, const char *label)
{
    u32 sw = 0;
    int has = 0;
    const char *v = select_value(id, &sw, &has);
    row_t *r = add_row(R_FIELD, id, label, v);
    r->has_swatch = has;
    r->swatch = sw;
    if (id == F_PICTURE && !draft.picture_jpeg) r->primary = 1;
}

static void wii_number_text(char *out, size_t len, const char *digits)
{
    if (strlen(digits) != 16) {
        snprintf(out, len, "%s", digits);
        return;
    }
    snprintf(out, len, "%.4s %.4s %.4s %.4s", digits, digits + 4, digits + 8, digits + 12);
}

static void build_form(void)
{
    char buf[200];
    snprintf(screen_title, sizeof screen_title, "Send a PictoCard");
    select_field(F_METHOD, "Send to");
    if (draft.method == 0) {
        field(F_REC_EMAIL, "Recipient's email", draft.recipient_email, "friend@example.com");
        field(F_SENDER_NAME, "Your name", draft.sender_name, "Your name");
        field(F_SENDER_EMAIL, "Your email (for a verification code)", draft.sender_email, "you@example.com");
    } else {
        wii_number_text(buf, sizeof buf, draft.recipient_wii);
        field(F_REC_WII, "Wii Number", buf, "0000 0000 0000 0000");
        add_row(R_BUTTON, F_FRIEND, "Ask PictoCard to add that Wii", NULL);
        field(F_SENDER_NAME, "Your name", draft.sender_name, "Your name");
        select_field(F_LETTERHEAD, "Letterhead");
        select_field(F_ATTACH, "Attach");
    }
    if (has_picture_field()) select_field(F_PICTURE, is_doodle() ? "Doodle" : "Picture");
    if (styled_card()) {
        select_field(F_FONT, "Font");
        select_field(F_COLOR, "Text colour");
        select_field(F_BACKGROUND, "Card background");
    }
    if (draft.method == 0) field(F_MESSAGE, "Message on the card", draft.message, "Tap to write");
    else {
        field(F_MESSAGE, "Letter", draft.message, "Tap to write");
        if (styled_card()) field(F_CARD_TEXT, "Text on the card", draft.card_text, "Tap to write");
    }
    add_row(R_BUTTON, F_REVIEW, "Review and send", NULL)->primary = 1;
}

static void build_review(void)
{
    char buf[200];
    snprintf(screen_title, sizeof screen_title, "Ready to send?");
    if (draft.method == 0) {
        add_row(R_INFO, F_NONE, "To", draft.recipient_email);
        add_row(R_INFO, F_NONE, "From", draft.sender_name);
        add_row(R_INFO, F_NONE, "Verification code goes to", draft.sender_email);
    } else {
        wii_number_text(buf, sizeof buf, draft.recipient_wii);
        add_row(R_INFO, F_NONE, "To (Wii Number)", buf);
        add_row(R_INFO, F_NONE, "From", draft.sender_name);
    }
    add_row(R_BUTTON, F_SEND, "Send", NULL)->primary = 1;
    add_row(R_BUTTON, F_EDIT, "Change something", NULL);
}

static void build_verify(void)
{
    snprintf(screen_title, sizeof screen_title, "Check your email");
    char msg[200];
    snprintf(msg, sizeof msg, "We sent a code to %s", verify_email);
    add_row(R_INFO, F_NONE, "Verification", msg);
    field(F_CODE, "6-digit code", verify_code, "Tap to type it");
    add_row(R_BUTTON, F_VERIFY_SEND, "Verify and send", NULL)->primary = 1;
    add_row(R_BUTTON, F_VERIFY_BACK, "Back", NULL);
}

static void build_done(void)
{
    snprintf(screen_title, sizeof screen_title, "Sent!");
    add_row(R_INFO, F_NONE, done_wii ? "Your letter is on its way" : "Your PictoCard is on its way",
            done_wii ? "Shows up on the Wii Message Board soon." : "It was sent by email.");
    add_row(R_BUTTON, F_ANOTHER, "Send another", NULL)->primary = 1;
    add_row(R_BUTTON, F_EXIT, "Exit", NULL);
}

static void build_connect(void)
{
    snprintf(screen_title, sizeof screen_title, "PictoCard");
    if (api.busy) add_row(R_INFO, F_NONE, "Please wait", api_stage_text());
    else {
        add_row(R_INFO, F_NONE, "Could not reach PictoCard", api.error[0] ? api.error : "Check the Wi-Fi settings.");
        add_row(R_BUTTON, F_RETRY, "Try again", NULL)->primary = 1;
    }
}

static void build_rows(void)
{
    if (rows_locked) return;
    row_count = 0;
    switch (screen) {
    case SCR_FORM: build_form(); break;
    case SCR_REVIEW: build_review(); break;
    case SCR_VERIFY: build_verify(); break;
    case SCR_DONE: build_done(); break;
    default: build_connect(); break;
    }
    /* the focused field stays focused */
    int found = -1;
    for (int i = 0; i < row_count; i++)
        if (rows[i].id == focus_id && rows[i].kind != R_INFO) found = i;
    if (found < 0)
        for (int i = 0; i < row_count; i++)
            if (rows[i].kind != R_INFO) {
                found = i;
                break;
            }
    focus = found < 0 ? 0 : found;
    int max_scroll = row_count * ROW_H - LIST_H;
    if (max_scroll < 0) max_scroll = 0;
    if (scroll > max_scroll) scroll = max_scroll;
}

static void rows_changed(void)
{
    build_rows();
    d_bottom = 1;
}

/* ── Pickers ──────────────────────────────────────────────────────────── */

static int pick_field;

static void pick_item(int id, const char *label, int selected)
{
    row_t *r = add_row(R_ITEM, id, label, NULL);
    r->selected = selected;
}

static void open_pick(int field_id)
{
    pick_field = field_id;
    row_count = 0;
    int sel_row = 0;
    switch (field_id) {
    case F_ATTACH:
        snprintf(screen_title, sizeof screen_title, "Attach");
        pick_item(0, "Nothing", draft.attach == 0);
        pick_item(1, "A picture", draft.attach == 1);
        pick_item(2, "A PictoCard", draft.attach == 2);
        break;
    case F_LETTERHEAD:
        snprintf(screen_title, sizeof screen_title, "Letterhead");
        pick_item(-1, "Default", draft.letterhead < 0);
        for (int i = 0; i < meta.letterhead_count; i++) pick_item(i, meta.letterheads[i].name, draft.letterhead == i);
        break;
    case F_FONT:
        snprintf(screen_title, sizeof screen_title, "Font");
        for (int i = 0; i < meta.font_count; i++) pick_item(i, meta.fonts[i].name, draft.font == i);
        break;
    case F_COLOR:
        snprintf(screen_title, sizeof screen_title, "Text colour");
        pick_item(-1, "Match the background", draft.color < 0);
        for (int i = 0; i < PALETTE_COUNT; i++) {
            pick_item(i, PALETTE[i].name, draft.color == i);
            rows[row_count - 1].has_swatch = 1;
            rows[row_count - 1].swatch = PALETTE[i].rgb;
        }
        break;
    case F_PICTURE:
        snprintf(screen_title, sizeof screen_title, "Picture");
        pick_item(1, "Draw a doodle", 0);
        pick_item(2, "Browse the SD card", 0);
        if (draft.picture_jpeg) pick_item(0, "Remove the picture", 0);
        break;
    }
    for (int i = 0; i < row_count; i++)
        if (rows[i].selected) sel_row = i;
    rows_locked = 1;
    focus = sel_row;
    scroll = sel_row * ROW_H - 2 * ROW_H;
    if (scroll < 0) scroll = 0;
    screen = SCR_PICK;
    dirty_all();
}

static void leave_list(int to)
{
    rows_locked = 0;
    screen = to;
    scroll = 0;
    build_rows();
    dirty_all();
}

static void clear_attach_picture_if_needed(void)
{
    /* a picture that no longer has a place on the letter is dropped */
    if (!has_picture_field()) clear_picture();
}

static void picked(int id)
{
    switch (pick_field) {
    case F_ATTACH:
        draft.attach = id;
        clear_attach_picture_if_needed();
        break;
    case F_LETTERHEAD: draft.letterhead = id; break;
    case F_FONT: draft.font = id; break;
    case F_COLOR: draft.color = id; break;
    case F_PICTURE:
        if (id == 0) clear_picture();
        else if (id == 1) {
            leave_list(SCR_DOODLE);
            doodle_open();
            return;
        } else if (id == 2) {
            open_files();
            return;
        }
        break;
    }
    draft_changed();
    leave_list(SCR_FORM);
}

/* ── Validation, review and sending ─────────────────────────────────── */

static const char *validate(void)
{
    static char msg[160];
    if (draft.method == 0) {
        if (!valid_email(draft.recipient_email)) return "Please enter a valid recipient email address.";
        if (!draft.sender_name[0]) return "Your name is required.";
        if (!valid_email(draft.sender_email)) return "A valid sender email is required for verification.";
        if (!draft.picture_jpeg) return "Please draw a doodle or choose a picture for your card.";
    } else {
        if (!meta.wii_enabled) return "Wii delivery isn't set up yet. Please check back soon.";
        if (strlen(draft.recipient_wii) != 16) return "Enter the 16-digit Wii Number.";
        if (!wiino_valid(draft.recipient_wii)) return "That Wii Number doesn't look right. Please check it for typos.";
        if (!draft.message[0] && !(draft.attach == 1 && draft.picture_jpeg)) return "A message is required for Wii mail.";
        if (draft.attach && !draft.picture_jpeg) return "Please draw a doodle or choose a picture to attach.";
    }
    int max = meta.max_text ? meta.max_text : 500;
    if (count_chars(draft.message) > max || count_chars(draft.card_text) > max) {
        snprintf(msg, sizeof msg, "Messages can contain up to %d characters. Please shorten yours.", max);
        return msg;
    }
    return NULL;
}

static void request_preview(void)
{
    char *body = draft_json(0);
    if (body && api_preview(body)) {
        requested_version = version;
        d_top = 1;
    }
}

static void remember_sender(void)
{
    snprintf(settings.sender_name, sizeof settings.sender_name, "%s", draft.sender_name);
    snprintf(settings.sender_email, sizeof settings.sender_email, "%s", draft.sender_email);
    if (draft.method == 1 && wiino_valid(draft.recipient_wii))
        snprintf(settings.wii_number, sizeof settings.wii_number, "%s", draft.recipient_wii);
    settings_save();
}

static void go_review(void)
{
    const char *err = validate();
    if (err) {
        show_alert(err, 1);
        return;
    }
    remember_sender();
    if (preview_version != version) {
        pending_review = 1;
        if (!api.busy) request_preview();
        return;
    }
    letter_page = 0;
    show_card = 0;
    screen = SCR_REVIEW;
    focus_id = F_SEND;
    rows_locked = 0;
    build_rows();
    dirty_all();
}

static void start_send(void)
{
    const char *err = validate();
    if (err) {
        show_alert(err, 1);
        return;
    }
    char *body = draft_json(1);
    if (!body) {
        show_alert("The DS ran out of memory.", 1);
        return;
    }
    if (!api_send(body)) show_alert("Could not start sending. Please try again.", 1);
    dirty_all();
}

static void send_friend_request(void)
{
    if (!meta.wii_enabled) {
        show_alert("Wii delivery isn't set up yet. Please check back soon.", 1);
        return;
    }
    if (strlen(draft.recipient_wii) != 16 || !wiino_valid(draft.recipient_wii)) {
        show_alert("Enter the recipient's 16-digit Wii Number first.", 1);
        return;
    }
    remember_sender();
    if (api_friend(draft.recipient_wii)) dirty_all();
}

static void reset_draft(void)
{
    clear_picture();
    int method = draft.method, font = draft.font;
    memset(&draft, 0, sizeof draft);
    draft.method = method;
    draft.font = font;
    draft.color = -1;
    draft.letterhead = -1;
    snprintf(draft.sender_name, sizeof draft.sender_name, "%s", settings.sender_name);
    snprintf(draft.sender_email, sizeof draft.sender_email, "%s", settings.sender_email);
    snprintf(draft.recipient_wii, sizeof draft.recipient_wii, "%s", settings.wii_number);
    draft_changed();
}

/* ── Typing ───────────────────────────────────────────────────────────── */

static char *kb_target;
static char kb_before[TEXT_BYTES];
static int kb_field;
static char wii_edit[20];

static void start_kb(int id, const char *title, char *buf, size_t size, int max, int mode)
{
    kb_field = id;
    kb_target = buf;
    snprintf(kb_before, sizeof kb_before, "%s", buf);
    return_screen = screen;
    screen = SCR_KEYBOARD;
    kb_open(title, buf, size, max, mode);
    d_top = d_bottom = 1; /* the keyboard drew both */
}

static void kb_finished(int result)
{
    if (kb_field == F_REC_WII) {
        /* digits only */
        int n = 0;
        for (const char *p = wii_edit; *p && n < 16; p++)
            if (*p >= '0' && *p <= '9') draft.recipient_wii[n++] = *p;
        draft.recipient_wii[n] = 0;
    }
    if (result == KB_OK && kb_field == F_CODE) {
        /* typed on the verify screen */
    }
    if (kb_target && strcmp(kb_target, kb_before)) draft_changed();
    kb_target = NULL;
    screen = return_screen;
    rows_locked = 0;
    build_rows();
    dirty_all();
}

/* ── Activating rows ───────────────────────────────────────────────────── */

static void activate(int id)
{
    int max = meta.max_text ? meta.max_text : 500;
    switch (id) {
    case F_METHOD:
        draft.method = !draft.method;
        draft_changed();
        rows_changed();
        break;
    case F_BACKGROUND:
        draft.dark = !draft.dark;
        draft_changed();
        rows_changed();
        break;
    case F_REC_EMAIL: start_kb(id, "Recipient's email address", draft.recipient_email, sizeof draft.recipient_email, 120, KB_EMAIL); break;
    case F_SENDER_NAME: start_kb(id, "Your name", draft.sender_name, sizeof draft.sender_name, 60, KB_TEXT); break;
    case F_SENDER_EMAIL: start_kb(id, "Your email address", draft.sender_email, sizeof draft.sender_email, 120, KB_EMAIL); break;
    case F_REC_WII:
        snprintf(wii_edit, sizeof wii_edit, "%s", draft.recipient_wii);
        start_kb(id, "The Wii's 16-digit Wii Number", wii_edit, sizeof wii_edit, 16, KB_NUMBER);
        break;
    case F_MESSAGE: start_kb(id, draft.method ? "Letter" : "Message on the card", draft.message, sizeof draft.message, max, KB_MULTILINE); break;
    case F_CARD_TEXT: start_kb(id, "Text on the card", draft.card_text, sizeof draft.card_text, max, KB_MULTILINE); break;
    case F_CODE: start_kb(id, "6-digit code", verify_code, sizeof verify_code, 6, KB_NUMBER); break;
    case F_FRIEND: send_friend_request(); break;
    case F_REVIEW: go_review(); break;
    case F_SEND: start_send(); break;
    case F_EDIT:
        screen = SCR_FORM;
        focus_id = F_REVIEW;
        rows_changed();
        dirty_all();
        break;
    case F_VERIFY_SEND:
        if (strlen(verify_code) != 6) show_alert("Enter the 6-digit code from the email.", 1);
        else if (api_verify(verify_ticket, verify_code)) dirty_all();
        break;
    case F_VERIFY_BACK:
        screen = SCR_REVIEW;
        focus_id = F_SEND;
        rows_changed();
        dirty_all();
        break;
    case F_ANOTHER:
        reset_draft();
        screen = SCR_FORM;
        focus_id = F_METHOD;
        scroll = 0;
        rows_changed();
        dirty_all();
        break;
    case F_EXIT: quit = 1; break;
    case F_RETRY:
        if (api_connect()) rows_changed();
        break;
    case F_ATTACH:
    case F_LETTERHEAD:
    case F_FONT:
    case F_COLOR:
    case F_PICTURE: open_pick(id); break;
    }
}

/* ── Job results ─────────────────────────────────────────────────────── */

static void free_preview(void)
{
    sprite_free(preview_card);
    preview_card = NULL;
    for (int i = 0; i < preview_letters; i++) {
        sprite_free(preview_letter[i]);
        preview_letter[i] = NULL;
    }
    preview_letters = 0;
}

/* ── Update prompt ───────────────────────────────────────────────────── */

#define UPDATE_OWNER "larsenv"
#define UPDATE_REPO "PictoCard-Client"

static void update_check_now(void)
{
    char latest[24], text[200];
    if (DSUPDATE_Check(UPDATE_OWNER, UPDATE_REPO, "PictoCard", APP_VERSION, (long)time(NULL), latest, sizeof latest) == 1) {
        snprintf(text, sizeof text, "Version %s is available (you have %s). Download it from pictocard.net/app.", latest,
                 APP_VERSION);
        show_alert(text, 0);
    }
}

static void queue_DSUPDATE_Check(void)
{
#if !defined(AUTOTEST) || defined(AUTOTEST_UPDATE)
    snprintf(work_text, sizeof work_text, "Checking for updates...");
    work_fn = update_check_now;
    work_wait = 2;
#endif
}

static void job_done(void)
{
    int job = api.job;
    if (job == JOB_CONNECT) {
        if (api.ok) {
            screen = SCR_FORM;
            focus_id = F_METHOD;
            draft.font = 0;
            for (int i = 0; i < meta.font_count; i++)
                if (!strcmp(meta.fonts[i].id, "rodinntlg")) draft.font = i;
            rows_changed();
            if (version_newer(meta.min_client, APP_VERSION))
                show_alert("A newer PictoCard for DS is available. Download it from pictocard.net/app.", 1);
            else queue_DSUPDATE_Check();
            draft_changed();
        } else rows_changed();
        dirty_all();
        return;
    }
    if (job == JOB_PREVIEW) {
        if (api.ok) {
            free_preview();
            preview_card = api.card;
            for (int i = 0; i < api.letter_count; i++) preview_letter[i] = api.letter[i];
            preview_letters = api.letter_count;
            preview_error[0] = 0;
            if (letter_page >= preview_letters) letter_page = 0;
        } else {
            snprintf(preview_error, sizeof preview_error, "%s", api.error);
            if (pending_review) {
                pending_review = 0;
                show_alert(api.error, 1);
            }
        }
        preview_version = requested_version; /* don't retry the same draft in a loop */
        d_top = 1;
        if (pending_review && preview_version == version) {
            pending_review = 0;
            go_review();
        }
        return;
    }
    dirty_all();
    if (!api.ok) {
        if (job == JOB_VERIFY && api.status == 410) {
            screen = SCR_REVIEW;
            focus_id = F_SEND;
            rows_changed();
        }
        show_alert(api.error, 1);
        return;
    }
    if (job == JOB_FRIEND) {
        show_alert(!strcmp(api.result, "already") ? "PictoCard has already been added to that Wii. Nothing more to do!"
                                                  : "Friend request sent! It will appear on the Wii after its next WiiConnect24 check.", 0);
    } else if (job == JOB_SEND && !strcmp(api.result, "verify")) {
        snprintf(verify_ticket, sizeof verify_ticket, "%s", api.ticket);
        snprintf(verify_email, sizeof verify_email, "%s", api.verify_email[0] ? api.verify_email : draft.sender_email);
        verify_code[0] = 0;
        screen = SCR_VERIFY;
        focus_id = F_CODE;
        rows_changed();
    } else {
        done_wii = draft.method == 1;
        screen = SCR_DONE;
        focus_id = F_ANOTHER;
        rows_changed();
    }
}

/* ── Drawing ───────────────────────────────────────────────────────────── */

static int top_picture(const image_t **img, int *page, int *pages)
{
    *img = NULL;
    *page = 0;
    *pages = 0;
    if (draft.method == 1 && !show_card && preview_letters) {
        *page = letter_page < preview_letters ? letter_page : 0;
        *pages = preview_letters;
        *img = preview_letter[*page];
        return 1;
    }
    if (preview_card) {
        *img = preview_card;
        return 1;
    }
    if (preview_letters) {
        *img = preview_letter[0];
        *pages = preview_letters;
        return 1;
    }
    return 0;
}

static void centered(int y, u32 color, const char *s)
{
    ds_text((256 - ds_width(s)) / 2, y, color, s);
}

static void wrapped_center(int y, u32 color, const char *s, int max_w)
{
    int starts[12], lens[12];
    int n = text_wrap(s, max_w, starts, lens, 12);
    for (int i = 0; i < n; i++) {
        int w = ds_width_n(s + starts[i], lens[i]);
        ds_text_n((256 - w) / 2, y + i * 12, color, s + starts[i], lens[i]);
    }
}

static void draw_top(void)
{
    gfx_fill(0, 0, 256, 192, T.bg);
#ifdef AUTOTEST
    {
        char dbg[80];
        snprintf(dbg, sizeof dbg, "s%d f%d scr%d a%d w%d b%d j%d", st_i_dbg, st_f_dbg, screen, alert_on, work_fn != NULL, api.busy, api.job);
        ds_text(2, 180, 0xff00ff, dbg);
    }
#endif
    gfx_fill(0, 0, 256, 20, T.panel);
    ds_text(8, 4, T.text, "PictoCard");
    if (screen == SCR_CONNECT) {
        centered(80, T.text, api.busy ? api_stage_text() : "Not connected");
        return;
    }
    if (screen == SCR_DONE) {
        centered(80, T.ok, "Sent!");
        return;
    }
    const char *status = api.busy && api.job == JOB_PREVIEW ? "Updating the preview..." : "";
    if (*status) ds_text(248 - ds_width(status), 4, T.dim, status);
    const image_t *img;
    int page, pages;
    if (top_picture(&img, &page, &pages) && img) {
        int x = (256 - img->w) / 2, y = 22 + (PREVIEW_H - img->h) / 2;
        stage_blit(img, x, y, 0xFFFFFF, 255);
        if (pages > 1 || (draft.method == 1 && preview_card && preview_letters)) {
            char buf[48];
            if (pages > 1) snprintf(buf, sizeof buf, "Page %d/%d: L and R", page + 1, pages);
            else snprintf(buf, sizeof buf, "X: card or letter");
            ds_text(240 - ds_width(buf), 164, T.dim, buf);
        }
    } else if (preview_error[0]) {
        wrapped_center(70, T.error, preview_error, 220);
    } else {
        centered(76, T.dim, "Your card shows up here");
        centered(90, T.dim, "as you fill it in.");
    }
}

static void draw_row(int i, int y)
{
    const row_t *r = &rows[i];
    int sel = i == focus && r->kind != R_INFO;
    u32 bg = sel ? T.row_sel : T.row;
    int h = ROW_H - 2;
    if (r->kind == R_BUTTON) {
        bg = r->primary ? T.accent : sel ? T.row_sel : T.row;
        gfx_fill(6, y, 244, h, bg);
        const char *t = r->label;
        ds_text(6 + (244 - ds_width(t)) / 2, y + 8, r->primary ? T.accent_text : T.text, t);
        return;
    }
    if (r->kind == R_INFO) {
        gfx_fill(6, y, 244, h, T.panel);
        ds_text(12, y + 2, T.dim, r->label);
        char v[120];
        fit_text(v, sizeof v, r->value, 232);
        ds_text(12, y + 14, T.text, v);
        return;
    }
    gfx_fill(6, y, 244, h, bg);
    if (r->kind == R_ITEM) {
        char v[80];
        fit_text(v, sizeof v, r->label, r->has_swatch ? 190 : 214);
        ds_text(14, y + 8, T.text, v);
        if (r->selected) ds_text(236, y + 8, T.accent, "*");
        if (r->has_swatch) gfx_fill(214, y + 6, 18, 14, r->swatch);
        return;
    }
    ds_text(12, y + 2, T.dim, r->label);
    ds_text(12, y + 14, r->primary ? T.dim : T.text, r->value);
    if (r->has_swatch) gfx_fill(226, y + 8, 18, 12, r->swatch);
}

static void draw_bottom(void)
{
    gfx_fill(0, BOTTOM, 256, 192, T.bg);
    gfx_fill(0, BOTTOM, 256, 20, T.panel);
    ds_text(8, BOTTOM + 4, T.text, screen_title);
    if (screen == SCR_PICK || screen == SCR_FILES) ds_text(248 - ds_width("B: back"), BOTTOM + 4, T.dim, "B: back");
    gfx_clip(0, BOTTOM + LIST_Y, 256, LIST_H);
    for (int i = 0; i < row_count; i++) {
        int y = LIST_Y + i * ROW_H - scroll;
        if (y + ROW_H < 0 || y > 192) continue;
        draw_row(i, BOTTOM + y);
    }
    gfx_noclip();
    int total = row_count * ROW_H;
    if (total > LIST_H) {
        int bar_h = LIST_H * LIST_H / total, bar_y = LIST_Y + scroll * (LIST_H - bar_h) / (total - LIST_H);
        gfx_fill(252, BOTTOM + bar_y, 3, bar_h, T.line);
    }
}

static void draw_box(const char *text, u32 border, const char *foot, int progress)
{
    gfx_fill(10, BOTTOM + 36, 236, 112, border);
    gfx_fill(12, BOTTOM + 38, 232, 108, T.panel);
    wrapped_center(BOTTOM + 48, T.text, text, 216);
    if (progress >= 0) {
        gfx_fill(30, BOTTOM + 100, 196, 10, T.row);
        gfx_fill(30, BOTTOM + 100, 196 * progress / 100, 10, T.accent);
    }
    if (foot) centered(BOTTOM + 126, T.dim, foot);
}

static void draw_overlays(void)
{
    if (alert_on) draw_box(alert_text, alert_error ? T.error : T.ok, "Tap to continue", -1);
    else if (work_fn) draw_box(work_text, T.accent, NULL, -1);
    else if (api.busy && api.job != JOB_PREVIEW && api.job != JOB_CONNECT) {
        draw_box(api_stage_text(), T.accent, api.stage == STAGE_SOLVING ? "This can take a minute." : NULL,
                 api.stage == STAGE_SOLVING ? api.progress : -1);
    }
}

/* ── List handling ───────────────────────────────────────────────────── */

static int touch_down, touch_start_y, touch_start_scroll, dragging, touch_row;

static int row_at(int ty)
{
    if (ty < LIST_Y) return -1;
    int i = (ty - LIST_Y + scroll) / ROW_H;
    return i >= 0 && i < row_count ? i : -1;
}

static void scroll_to_focus(void)
{
    int top = focus * ROW_H, bottom = top + ROW_H;
    if (top < scroll) scroll = top;
    if (bottom > scroll + LIST_H) scroll = bottom - LIST_H;
    if (scroll < 0) scroll = 0;
}

static int list_selectable(int i) { return i >= 0 && i < row_count && rows[i].kind != R_INFO; }

/* returns the id of the row chosen this frame, or -1 */
static int list_update(const input_t *in)
{
    int chosen = -1;
    int max_scroll = row_count * ROW_H - LIST_H;
    if (max_scroll < 0) max_scroll = 0;
    if (in->down & (BTN_UP | BTN_DOWN)) {
        int step = (in->down & BTN_DOWN) ? 1 : -1, i = focus + step;
        while (i >= 0 && i < row_count && !list_selectable(i)) i += step;
        if (list_selectable(i)) {
            focus = i;
            scroll_to_focus();
            d_bottom = 1;
        }
    }
    if ((in->down & (BTN_L | BTN_R)) && row_count > 6) {
        scroll += (in->down & BTN_R) ? LIST_H - ROW_H : -(LIST_H - ROW_H);
        if (scroll < 0) scroll = 0;
        if (scroll > max_scroll) scroll = max_scroll;
        d_bottom = 1;
    }
    if ((in->down & BTN_A) && list_selectable(focus)) chosen = rows[focus].id;
    if (in->tap) {
        touch_down = 1;
        touch_start_y = in->ty;
        touch_start_scroll = scroll;
        dragging = 0;
        touch_row = row_at(in->ty);
    } else if (in->touch && touch_down) {
        int dy = in->ty - touch_start_y;
        if (!dragging && (dy > 5 || dy < -5) && max_scroll > 0) dragging = 1;
        if (dragging) {
            int s = touch_start_scroll - dy;
            if (s < 0) s = 0;
            if (s > max_scroll) s = max_scroll;
            if (s != scroll) {
                scroll = s;
                d_bottom = 1;
            }
        }
    } else if (!in->touch && touch_down) {
        touch_down = 0;
        if (!dragging && list_selectable(touch_row)) {
            focus = touch_row;
            chosen = rows[touch_row].id;
            d_bottom = 1;
        }
    }
    return chosen;
}

/* ── The main loop ─────────────────────────────────────────────────────── */

static void toggle_theme(void)
{
    settings.light = !settings.light;
    theme_set(settings.light);
    settings_save();
    dirty_all();
}

static void update(const input_t *in)
{
    if (alert_on) {
        if (in->tap || (in->down & (BTN_A | BTN_B | BTN_START))) {
            alert_on = 0;
            dirty_all();
        }
        return;
    }
    if (work_fn || (api.busy && api.job != JOB_PREVIEW && api.job != JOB_CONNECT)) return;

    if (screen == SCR_KEYBOARD) {
        int t, b;
        int r = kb_update(in, &t, &b);
        if (t) d_top = 1;
        if (b) d_bottom = 1;
        if (r != KB_EDITING) kb_finished(r);
        return;
    }
    if (screen == SCR_DOODLE) {
        int t, b;
        int r = doodle_update(in, &t, &b);
        if (t) d_top = 1;
        if (b) d_bottom = 1;
        if (r == DOODLE_DONE) {
            if (!doodle_touched() && !draft.picture_jpeg) {
                screen = SCR_FORM;
                rows_locked = 0;
                build_rows();
                dirty_all();
                return;
            }
            pic_t *d = doodle_export();
            if (d) queue_picture(d, "Your doodle", 1);
            else show_alert("The DS ran out of memory.", 1);
            screen = SCR_FORM;
            rows_locked = 0;
            build_rows();
        } else if (r == DOODLE_CANCEL) {
            screen = SCR_FORM;
            rows_locked = 0;
            build_rows();
            dirty_all();
        }
        /* the doodle pad draws straight to both screens; flags are only for the frame after leaving it */
        return;
    }
    if (in->down & BTN_SELECT) toggle_theme();

    /* top screen: letter pages */
    if ((in->down & (BTN_L | BTN_R)) && screen == SCR_REVIEW && preview_letters > 1) {
        letter_page = (letter_page + ((in->down & BTN_R) ? 1 : preview_letters - 1)) % preview_letters;
        d_top = 1;
    }
    if ((in->down & BTN_X) && (screen == SCR_FORM || screen == SCR_REVIEW) && preview_card && preview_letters) {
        show_card = !show_card;
        d_top = 1;
    }

    int chosen = list_update(in);
    if (chosen >= 0) {
        if (screen != SCR_PICK && screen != SCR_FILES) focus_id = chosen; /* picker rows are values, not fields */
        switch (screen) {
        case SCR_PICK: picked(chosen); break;
        case SCR_FILES:
            if (chosen == F_UP) files_up();
            else if (chosen >= F_FILE) file_picked(chosen - F_FILE);
            break;
        default: activate(chosen);
        }
    }
    if (in->down & BTN_B) {
        if (screen == SCR_PICK) leave_list(SCR_FORM);
        else if (screen == SCR_FILES) {
            if (strcmp(cwd, "fat:/")) files_up();
            else leave_list(SCR_FORM);
        } else if (screen == SCR_REVIEW) activate(F_EDIT);
        else if (screen == SCR_VERIFY) activate(F_VERIFY_BACK);
    }
    if (in->down & BTN_START && screen == SCR_FORM) go_review();
    /* a quiet moment after the last change: update the preview */
#ifndef AUTOTEST /* the scripted run asks for previews only when reviewing, so it plays out the same every time */
    if (screen == SCR_FORM && meta.loaded && !api.busy && !pending_review && version != preview_version &&
        frame - changed_frame > 150)
        request_preview();
#endif
}

#ifdef AUTOTEST
/* A scripted run for trying the app in an emulator: it taps and types as a person would, against a server that
 * delivers nothing (tools/mock_server.py). Build with -DAUTOTEST and a DEFAULT_SERVER pointing at it. */
enum { T_WAIT_SCREEN, T_WAIT, T_WAIT_IDLE, T_WAIT_API, T_SHOT, T_DISMISS, T_WAIT_ALERT, T_PREVIEW, T_TAP, T_KEY, T_TEXT, T_STROKE, T_END };
/* the whole canvas (both screens) as a BMP on the card, for looking at what the app drew */
static void save_shot(const char *name)
{
    char path[64];
    mkdir("fat:/shots", 0777);
    snprintf(path, sizeof path, "fat:/shots/%s.bmp", name);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    const u16 *cv = gfx_canvas();
    unsigned size = 54 + 256 * 384 * 3;
    unsigned char head[54] = { 'B', 'M' };
    memcpy(head + 2, &size, 4);
    head[10] = 54;
    head[14] = 40;
    int w = 256, h = 384;
    memcpy(head + 18, &w, 4);
    memcpy(head + 22, &h, 4);
    head[26] = 1;
    head[28] = 24;
    fwrite(head, 1, 54, f);
    unsigned char row[256 * 3];
    for (int y = 383; y >= 0; y--) {
        for (int x = 0; x < 256; x++) {
            u16 c = cv[y * 256 + x];
            row[x * 3] = (c >> 10 & 31) << 3;
            row[x * 3 + 1] = (c >> 5 & 31) << 3;
            row[x * 3 + 2] = (c & 31) << 3;
        }
        fwrite(row, 1, sizeof row, f);
    }
    fclose(f);
}

typedef struct {
    int op, a, b, c, d;
    const char *s;
} step_t;

#define SHOT(name) { T_SHOT, 0, 0, 0, 0, name }
#define TAP_ROW(label) { T_TAP, 0, 0, 0, 0, label }
#define TYPE(text) { T_TEXT, 0, 0, 0, 0, text }
#define KB_OK_BUTTON { T_TAP, 217, 18 }

#ifdef SCENARIO_UPDATE
/* the update prompt, with APP_VERSION set below the newest release */
static const step_t SCRIPT[] = {
    { T_WAIT, 60 },
    SHOT("u0_checking"),
    { T_WAIT_ALERT },
    { T_WAIT, 20 },
    SHOT("u1_prompt"),
    { T_DISMISS },
    { T_WAIT, 30 },
    SHOT("u2_form"),
    { T_WAIT, 600 },
    { T_END },
};
#elif defined(SCENARIO_LIVE)
/* against the real server, with nothing sent: only previews of an empty card and an empty letter */
static const step_t SCRIPT[] = {
    { T_WAIT_SCREEN, SCR_FORM },
    { T_WAIT, 60 },
    SHOT("l1_form"),
    { T_PREVIEW },
    { T_WAIT, 5 },
    { T_WAIT_API },
    { T_WAIT, 60 },
    SHOT("l2_card"),
    TAP_ROW("Send to"),                 /* Wii letter */
    { T_WAIT, 30 },
    TAP_ROW("Letterhead"),
    { T_WAIT, 30 },
    TAP_ROW("Animal Crossing - City Folk - 1"),
    { T_WAIT, 30 },
    { T_PREVIEW },
    { T_WAIT, 5 },
    { T_WAIT_API },
    { T_WAIT, 60 },
    SHOT("l3_letter"),
    { T_WAIT, 600 },
    { T_END },
};
#elif defined(SCENARIO_B)
/* a Wii letter: Wii Number, friend request, letterhead, a picture from the SD card, then send */
static const step_t SCRIPT[] = {
    { T_WAIT_SCREEN, SCR_FORM },
    { T_WAIT, 240 },
    TAP_ROW("Send to"),                 /* Wii letter */
    { T_WAIT, 30 },
    TAP_ROW("Wii Number"),
    TYPE("3312950551375680"),
    { T_WAIT, 30 },
    KB_OK_BUTTON,
    TAP_ROW("Ask PictoCard to add that Wii"),
    { T_WAIT, 10 },
    { T_WAIT_API },
    { T_WAIT, 120 },
    SHOT("b1_friend"),
    { T_DISMISS },
    TAP_ROW("Letterhead"),
    { T_WAIT, 60 },
    SHOT("b2_letterheads"),
    TAP_ROW("Letterhead group 1 - 1"),
    { T_WAIT, 30 },
    TAP_ROW("Attach"),
    { T_WAIT, 60 },
    TAP_ROW("A picture"),
    { T_WAIT, 30 },
    TAP_ROW("Picture"),
    { T_WAIT, 60 },
    SHOT("b3_picturepicker"),
    TAP_ROW("Browse the SD card"),
    { T_WAIT, 120 },
    SHOT("b4_files"),
    TAP_ROW("photo.jpg"),
    { T_WAIT, 20 },
    SHOT("b5_loading"),
    { T_WAIT_IDLE },
    { T_WAIT, 300 },
    SHOT("b6_form"),
    TAP_ROW("Letter"),
    TYPE("Hello Wii!"),
    { T_KEY, BTN_START },
    { T_WAIT, 60 },
    { T_KEY, BTN_START },               /* review */
    { T_WAIT_SCREEN, SCR_REVIEW },
    { T_WAIT, 240 },
    SHOT("b7_review1"),
    { T_KEY, BTN_R },
    { T_WAIT, 60 },
    SHOT("b8_review2"),
    { T_KEY, BTN_A },                   /* send */
    { T_WAIT_SCREEN, SCR_DONE },
    { T_WAIT, 60 },
    SHOT("b9_done"),
    { T_WAIT, 600 },
    { T_END },
};
#else
static const step_t SCRIPT[] = {
    { T_WAIT_SCREEN, SCR_FORM },
    { T_WAIT, 240 },
    TAP_ROW("Recipient's email"),
    TYPE("bob@example.com"),
    { T_WAIT, 60 },
    SHOT("a1_keyboard"),
    KB_OK_BUTTON,
    TAP_ROW("Your name"),
    TYPE("Tester"),
    KB_OK_BUTTON,
    TAP_ROW("Your email (for a verification code)"),
    TYPE("me@example.com"),
    KB_OK_BUTTON,
    SHOT("a2_form"),
    TAP_ROW("Picture"),
    { T_WAIT, 30 },
    SHOT("a3_picker"),
    TAP_ROW("Draw a doodle"),
    { T_WAIT, 90 },
    { T_STROKE, 30, 30, 200, 100 },
    { T_TAP, 168, 154 },                /* red */
    { T_STROKE, 40, 110, 210, 30 },
    { T_TAP, 8 + 30 * 1 + 10, 167 },    /* dark green */
    { T_TAP, 9 + 35 + 5, 182 },         /* the fill tool */
    { T_TAP, 230, 130 },                /* fill the white area */
    { T_WAIT, 60 },
    SHOT("a4_doodle"),
    { T_TAP, 235, 182 },                /* done */
    { T_WAIT_IDLE },
    { T_WAIT, 120 },
    TAP_ROW("Message on the card"),
    TYPE("Hello from a DS!"),
    KB_OK_BUTTON,
    { T_WAIT, 60 },
    { T_KEY, BTN_START },               /* review */
    { T_WAIT_SCREEN, SCR_REVIEW },
    { T_WAIT, 240 },
    SHOT("a5_review"),
    TAP_ROW("Send"),
    { T_WAIT, 200 },
    SHOT("a6_solving"),
    { T_WAIT_SCREEN, SCR_VERIFY },
    { T_WAIT, 120 },
    TAP_ROW("6-digit code"),
    TYPE("123456"),
    SHOT("a7_code"),
    KB_OK_BUTTON,
    TAP_ROW("Verify and send"),
    { T_WAIT_SCREEN, SCR_DONE },
    { T_WAIT, 60 },
    SHOT("a8_done"),
    { T_KEY, BTN_SELECT },              /* the light theme */
    { T_WAIT, 30 },
    SHOT("a9_light"),
    { T_WAIT, 600 },
    { T_END },
};
#endif

static int st_i, st_f, st_stuck;

static void autotest(input_t *in)
{
    const step_t *s = &SCRIPT[st_i];
    int advance = 0;
    switch (s->op) {
    case T_WAIT_SCREEN:
        advance = screen == s->a && !alert_on && !work_fn;
        if (!advance && ++st_stuck == 900) save_shot("stuck"); /* a picture of where it is waiting */
        break;
    case T_WAIT: advance = ++st_f >= s->a; break;
    case T_WAIT_IDLE: advance = !api.busy && !work_fn && !alert_on; break;
    case T_WAIT_API: advance = !api.busy; break;
    case T_SHOT: save_shot(s->s); advance = 1; break;
    case T_PREVIEW: request_preview(); advance = 1; break;
    case T_WAIT_ALERT: advance = alert_on; break;
    case T_DISMISS:
        if (alert_on) {
            in->tap = in->touch = 1;
            in->tx = 128;
            in->ty = 100;
        } else advance = 1;
        break;
    case T_TAP:
        if (alert_on) {
            in->tap = in->touch = 1;
            in->tx = 128;
            in->ty = 100;
            break;
        }
        st_f++;
        in->tx = s->a;
        in->ty = s->b;
        if (s->s) { /* a row of the list, found by its label and scrolled into view */
            int idx = -1;
            for (int r = 0; r < row_count; r++)
                if (!strcmp(rows[r].label, s->s)) idx = r;
            if (idx < 0) {
                st_f = 0; /* not there (yet): wait */
                break;
            }
            focus = idx;
            scroll_to_focus();
            in->tx = 128;
            in->ty = LIST_Y + idx * ROW_H - scroll + 14;
        }
        if (st_f == 1) in->tap = in->touch = 1;
        else if (st_f == 2) in->touch = 1;
        else advance = 1; /* released */
        break;
    case T_KEY: in->down |= s->a; advance = 1; break;
    case T_TEXT: kb_type(s->s); advance = 1; break;
    case T_STROKE: {
        st_f++;
        int n = 24, f = st_f - 1;
        if (f <= n) {
            in->touch = 1;
            in->tap = f == 0;
            in->tx = s->a + (s->c - s->a) * f / n;
            in->ty = s->b + (s->d - s->b) * f / n;
        } else advance = 1;
        break;
    }
    case T_END: break;
    }
    if (advance) {
        st_i++;
        st_f = 0;
        st_stuck = 0;
    }
    st_i_dbg = st_i;
    st_f_dbg = st_f;
    if (frame % 20 == 0) d_top = 1;
}
#endif

#ifdef POWBENCH
/* how fast the DS searches: hashes a second, shown on the top screen */
#include "pow.h"
static void powbench(void)
{
    pow_t p;
    pow_begin(&p, "benchmark-benchmark-benchmark-benchmark-benchmark", 30);
    cpuStartTiming(0);
    u32 t0 = cpuGetTiming();
    pow_step(&p, 3000);
    u32 ticks = cpuGetTiming() - t0;
    char line[64];
    gfx_fill(0, 0, 256, 192, 0x000000);
    snprintf(line, sizeof line, "3000 hashes: %lu ticks", (unsigned long)ticks);
    ds_text(8, 20, 0xffffff, line);
    snprintf(line, sizeof line, "%lu hashes/s", (unsigned long)(3000ULL * 33513982ULL / (ticks ? ticks : 1)));
    ds_text(8, 40, 0xffffff, line);
    snprintf(line, sizeof line, "18 bits: ~%lu s", (unsigned long)(262144ULL * ticks / 3000 / 33513982ULL));
    ds_text(8, 60, 0xffffff, line);
    for (;;) gfx_present(1, 1);
}
#endif

void app_run(void)
{
#ifdef POWBENCH
    powbench();
#endif
    settings_load();
    theme_set(settings.light);
    api_init();
    memset(&draft, 0, sizeof draft);
    reset_draft();
    screen = SCR_CONNECT;
    api_connect();
    build_rows();
    for (;;) {
        input_t in;
        input_poll(&in);
#ifdef AUTOTEST
        autotest(&in);
#endif
        frame++;
        update(&in);
        if (quit) break;
        if (work_fn && !alert_on) {
            if (work_wait > 0) work_wait--;
            else {
                void (*fn)(void) = work_fn;
                work_fn = NULL;
                fn();
                dirty_all();
            }
        }
        static int last_stage;
        if (api.busy && api.stage != last_stage) {
            last_stage = api.stage;
            if (api.job == JOB_CONNECT) {
                rows_changed();
                d_top = 1;
            } else d_bottom = 1;
        }
        int modal = alert_on || work_fn || (api.busy && api.job != JOB_PREVIEW && api.job != JOB_CONNECT);
        /* while the DS solves the anti-spam check only the box's bar is redrawn, and only when it moves */
        static int last_progress = -1;
        int d_box = 0;
        if (modal && api.busy && api.stage == STAGE_SOLVING && api.progress != last_progress) {
            last_progress = api.progress;
            d_box = 1;
        }
        if (screen == SCR_KEYBOARD || screen == SCR_DOODLE) {
            /* these screens drew themselves; copy what they say changed */
            gfx_present(d_top, d_bottom);
            d_top = d_bottom = 0;
        } else {
            if (d_top) draw_top();
            if (d_bottom) {
                draw_bottom();
                if (modal) draw_overlays();
            } else if (d_box) draw_overlays();
            gfx_present(d_top, d_bottom || d_box);
            d_top = d_bottom = 0;
        }
        api_tick();
        if (api.finished) {
            api.finished = 0;
            job_done();
        }
    }
    api_exit();
}
