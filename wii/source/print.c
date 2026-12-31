/* Printing the card to a network printer. */
#include <stdio.h>
#include <string.h>
#include <input_printer.h>
#include "app.h"
#include "print.h"

#define MAX_SHEETS 9
enum { ROW_PRINT = PRN_ITEMS, ROW_SEARCH, ROW_ADDRESS };
enum { IDLE, SEARCH, ADDRESS, PRINT };

static struct {
    image_t *sheet[MAX_SHEETS];
    void (*message)(const char *text, int error);
    PRN_Dialog dlg; /* printers and settings last until exit */
    pick_item_t rows[PRN_ITEMS + 3];
    int set_up, state, wait;
    char address[32];
} pr;

static void list(int selected);

/* does the work a few frames on, once the message saying so is on screen */
static void later(int state, const char *text)
{
    pr.state = state;
    pr.wait = 4;
    pr.message(text, 0);
}

static void chosen(int row)
{
    if (row < PRN_ITEMS) {
        PRN_DialogChange(&pr.dlg, row, 1);
        list(row);
    } else if (row == ROW_SEARCH) {
        pr.dlg.count = 0;
        pr.dlg.sel = 0;
        later(SEARCH, "Looking for printers...");
    } else if (row == ROW_ADDRESS) {
        pr.state = ADDRESS;
        pr.wait = 1;
        pr.address[0] = 0;
        osk_open("Printer IP address", pr.address, sizeof pr.address, sizeof pr.address - 1, 0, 0, 0);
    } else if (!pr.dlg.count) {
        later(SEARCH, "Looking for printers...");
    } else {
        later(PRINT, "Printing...");
    }
}

static void list(int selected)
{
    int n = 0, at = 0;
    memset(pr.rows, 0, sizeof pr.rows);
    for (int i = 0; i <= ROW_ADDRESS; i++) {
        pick_item_t *row = &pr.rows[n];
        if (i == PRN_ITEM_PAGES && pr.dlg.pages < 2) continue;
        if (i < PRN_ITEMS) PRN_DialogText(&pr.dlg, i, row->label, sizeof row->label);
        else
            snprintf(row->label, sizeof row->label, "%s",
                     i == ROW_PRINT ? "Print now" : i == ROW_SEARCH ? "Search for printers again" : "Add a printer by IP address");
        row->value = i;
        if (i == selected) at = i;
        n++;
    }
    picker_open("Print (A changes a setting)", pr.rows, n, at, chosen);
}

/* One dot of the page: the picture centered, scaled to fit, and turned a
 * quarter when it is wider than the paper is. */
static int print_row(void *user, int page, int y, uint8_t *rgb, int width)
{
    const image_t *img = pr.sheet[page];
    int height = *(const int *)user;
    int turned = img->w > img->h;
    int iw = turned ? img->h : img->w, ih = turned ? img->w : img->h;
    int margin = width / 20, bw = width - 2 * margin, bh = height - 2 * margin;
    float scale = (float)bw / iw;
    if (scale * ih > bh) scale = (float)bh / ih;
    int dw = (int)(iw * scale), dh = (int)(ih * scale);
    int left = (width - dw) / 2, top = (height - dh) / 2;

    memset(rgb, 255, (size_t)width * 3);
    if (y < top || y >= top + dh) return 0;
    for (int x = 0; x < dw; x++) {
        float u = (x + 0.5f) / scale - 0.5f, v = (y - top + 0.5f) / scale - 0.5f;
        float sx = turned ? v : u, sy = turned ? img->h - 1 - u : v;
        if (sx < 0) sx = 0;
        if (sy < 0) sy = 0;
        if (sx > img->w - 1) sx = img->w - 1;
        if (sy > img->h - 1) sy = img->h - 1;
        int x0 = (int)sx, y0 = (int)sy;
        int x1 = x0 + 1 < img->w ? x0 + 1 : x0, y1 = y0 + 1 < img->h ? y0 + 1 : y0;
        float fx = sx - x0, fy = sy - y0;
        uint32_t c[4] = { img->px[y0 * img->w + x0], img->px[y0 * img->w + x1], img->px[y1 * img->w + x0],
                          img->px[y1 * img->w + x1] };
        float weight[4] = { (1 - fx) * (1 - fy), fx * (1 - fy), (1 - fx) * fy, fx * fy };
        float sum[3] = { 0.5f, 0.5f, 0.5f };
        for (int k = 0; k < 4; k++) {
            float a = (c[k] >> 24) / 255.0f, white = 255 * (1 - a);
            sum[0] += weight[k] * (((c[k] >> 16) & 255) * a + white);
            sum[1] += weight[k] * (((c[k] >> 8) & 255) * a + white);
            sum[2] += weight[k] * ((c[k] & 255) * a + white);
        }
        for (int k = 0; k < 3; k++) rgb[(left + x) * 3 + k] = sum[k] > 255 ? 255 : (uint8_t)sum[k];
    }
    return 0;
}

int print_update(void)
{
    if (pr.state == IDLE) return 0;
    if (pr.state == ADDRESS) {
        if (osk_active()) return 0; /* the keyboard has the controls */
        if (pr.wait-- > 0) return 1;
        pr.state = IDLE;
        if (pr.address[0] && PRN_DialogAdd(&pr.dlg, pr.address) != PRN_OK) pr.message("That is not a printer's address.", 1);
        else list(ROW_PRINT);
        return 1;
    }
    if (--pr.wait > 0) return 1;
    int state = pr.state;
    pr.state = IDLE;
    if (state == SEARCH) {
        int found = PRN_DialogSearch(&pr.dlg, 4000);
        pr.message(found > 0 ? "Choose your settings, then Print now." : "No printer found. Add one by its IP address.", found <= 0);
        list(found > 0 ? ROW_PRINT : ROW_ADDRESS);
    } else {
        int width, height;
        PRN_DialogPageSize(&pr.dlg, &width, &height);
        int err = PRN_DialogPrint(&pr.dlg, print_row, &height);
        pr.message(err == PRN_OK ? "Sent to the printer." : PRN_ErrorText(err), err != PRN_OK);
    }
    return 1;
}

void print_open(image_t *const *sheets, int count, int current, void (*message)(const char *text, int error))
{
    if (count > MAX_SHEETS) count = MAX_SHEETS;
    if (count < 1) return;
    if (!pr.set_up) {
        PRN_DialogInit(&pr.dlg, count, 0);
        pr.set_up = 1;
    }
    for (int i = 0; i < count; i++) pr.sheet[i] = sheets[i];
    pr.dlg.pages = count;
    pr.dlg.page = current >= 0 && current < count ? current : 0;
    pr.message = message;
    if (pr.dlg.count) list(ROW_PRINT);
    else later(SEARCH, "Looking for printers...");
}
