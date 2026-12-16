#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <nds.h>
#include "api.h"
#include "net.h"
#include "image.h"
#include "util.h"
#include "settings.h"
#include "cJSON.h"
#include "pow.h"

meta_t meta;
api_state_t api;

static net_conn *conn;        /* kept open between requests: a secure connection costs seconds here */
static int phase, wait_frames; /* wait_frames: frames to let the screen draw before the next blocking step */
static char *job_body;
static char arg1[96], arg2[32];
static pow_t pw;

void api_init(void) { memset(&api, 0, sizeof api); }

void api_exit(void)
{
    net_conn_close(conn);
    conn = NULL;
    free(job_body);
    job_body = NULL;
}

const char *api_stage_text(void)
{
    switch (api.stage) {
    case STAGE_NETWORK: return "Connecting to the Internet...";
    case STAGE_CHALLENGE: return "Getting the anti-spam check...";
    case STAGE_SOLVING: return "Solving the anti-spam check...";
    case STAGE_UPLOADING: return "Sending...";
    case STAGE_WAITING: return "Talking to PictoCard...";
    default: return "Working...";
    }
}

static void set_error(const char *msg) { snprintf(api.error, sizeof api.error, "%s", msg); }

static void copy_str(char *dst, size_t len, const cJSON *obj, const char *key)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, key);
    snprintf(dst, len, "%s", cJSON_IsString(v) ? v->valuestring : "");
}

/* POST/GET to /api/v1/<route>; returns parsed JSON for 2xx, else NULL with api.error set */
static cJSON *call(const char *method, const char *route, const char *body, size_t len)
{
    char url[256];
    snprintf(url, sizeof url, "%s/api/v1/%s", settings.server, route);
    http_response res;
    int rc;
    /* A failed connect or TLS handshake happens before anything is sent, so it is safe to try again;
     * Wi-Fi hiccups make these fail now and then. */
    for (int attempt = 0;; attempt++) {
        rc = http_request(&conn, method, url, "application/json", body, len, &res);
        if (rc >= 0 || attempt >= 2 || (!strstr(res.error, "secure connection") && !strstr(res.error, "Could not connect"))) break;
        http_response_free(&res);
    }
    if (rc < 0) {
        set_error(res.error);
        api.status = 0;
        http_response_free(&res);
        return NULL;
    }
    api.status = res.status;
    cJSON *json = res.body ? cJSON_Parse(res.body) : NULL;
    if (res.status < 200 || res.status >= 300 || !json) {
        const cJSON *err = json ? cJSON_GetObjectItemCaseSensitive(json, "error") : NULL;
        if (cJSON_IsString(err)) set_error(err->valuestring);
        else if (res.status == 429) set_error("Too many requests. Please wait a few minutes and try again.");
        else if (res.status == 404) set_error("This PictoCard server does not support the DS app yet.");
        else snprintf(api.error, sizeof api.error, "The PictoCard server had a problem (HTTP %d). Please try again.", res.status);
        cJSON_Delete(json);
        json = NULL;
    }
    http_response_free(&res);
    return json;
}

static int load_named(const cJSON *arr, named_t *out, int max)
{
    int n = 0;
    const cJSON *item;
    cJSON_ArrayForEach(item, arr)
    {
        if (n >= max) break;
        copy_str(out[n].id, sizeof out[n].id, item, "id");
        copy_str(out[n].name, sizeof out[n].name, item, "name");
        copy_str(out[n].group, sizeof out[n].group, item, "group");
        n++;
    }
    return n;
}

static void finish(int ok)
{
    free(job_body);
    job_body = NULL;
    api.ok = ok;
    api.stage = STAGE_DONE;
    api.finished = 1;
    api.busy = 0;
}

static void step_connect(void)
{
    if (phase == 0) {
        char ip[20];
        if (net_start(ip, sizeof ip) < 0) {
            set_error("Could not connect to the Internet. Check the Wi-Fi connection saved in the DS's settings and try again.");
            finish(0);
            return;
        }
        api.stage = STAGE_WAITING;
        phase = 1;
        wait_frames = 2;
        return;
    }
    cJSON *json = call("GET", "meta", NULL, 0);
    if (!json) {
        finish(0);
        return;
    }
    memset(&meta, 0, sizeof meta);
    meta.wii_enabled = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(json, "wiiEnabled"));
    copy_str(meta.pictocard_wii, sizeof meta.pictocard_wii, json, "pictocardWiiNumber");
    copy_str(meta.min_client, sizeof meta.min_client, json, "minClientVersion");
    const cJSON *max = cJSON_GetObjectItemCaseSensitive(json, "maxTextLength");
    meta.max_text = cJSON_IsNumber(max) ? max->valueint : 500;
    meta.font_count = load_named(cJSON_GetObjectItemCaseSensitive(json, "fonts"), meta.fonts, MAX_FONTS);
    meta.letterhead_count = load_named(cJSON_GetObjectItemCaseSensitive(json, "letterheads"), meta.letterheads, MAX_LETTERHEADS);
    meta.loaded = 1;
    cJSON_Delete(json);
    finish(1);
}

/* a preview picture, cut down to the top screen as soon as it is decoded */
static image_t *preview_sprite(const cJSON *v)
{
    if (!cJSON_IsString(v) || !*v->valuestring) return NULL;
    size_t len;
    unsigned char *data = base64_decode(v->valuestring, &len);
    if (!data) return NULL;
    pic_t *full = pic_decode(data, len, 600000);
    free(data);
    if (!full) return NULL;
    pic_t *fit = pic_fit(full, PREVIEW_W, PREVIEW_H);
    pic_free(full);
    image_t *sprite = fit ? pic_sprite(fit) : NULL;
    pic_free(fit);
    return sprite;
}

static void step_preview(void)
{
    api.stage = STAGE_UPLOADING;
    cJSON *json = call("POST", "preview", job_body, strlen(job_body));
    if (!json) {
        finish(0);
        return;
    }
    api.card = preview_sprite(cJSON_GetObjectItemCaseSensitive(json, "card"));
    const cJSON *page;
    api.letter_count = 0;
    cJSON_ArrayForEach(page, cJSON_GetObjectItemCaseSensitive(json, "letter"))
    {
        if (api.letter_count >= MAX_LETTER_PAGES) break;
        image_t *img = preview_sprite(page);
        if (img) api.letter[api.letter_count++] = img;
    }
    api.needs_image = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(json, "needsImage"));
    cJSON_Delete(json);
    finish(1);
}

/* ── Proof of work: fetch a challenge for `purpose`, solve it a slice a frame, then call `then` ── */

static char pow_json[512];

static int get_challenge(const char *purpose)
{
    char req[64];
    snprintf(req, sizeof req, "{\"purpose\":\"%s\"}", purpose);
    cJSON *json = call("POST", "challenge", req, strlen(req));
    if (!json) return 0;
    const cJSON *ch = cJSON_GetObjectItemCaseSensitive(json, "challenge");
    const cJSON *d = cJSON_GetObjectItemCaseSensitive(json, "difficulty");
    if (!cJSON_IsString(ch) || !cJSON_IsNumber(d) || strlen(ch->valuestring) > 400) {
        set_error("The server sent an invalid anti-spam check.");
        cJSON_Delete(json);
        return 0;
    }
    char challenge[420];
    snprintf(challenge, sizeof challenge, "%s", ch->valuestring);
    int difficulty = d->valueint;
    cJSON_Delete(json);
    if (pow_begin(&pw, challenge, difficulty) < 0) {
        set_error("The server asked for more work than the DS can do.");
        return 0;
    }
    snprintf(pow_json, sizeof pow_json, "{\"challenge\":\"%s\",\"nonce\":\"", challenge);
    return 1;
}

/* One slice of the search (about 40 ms at 15,000 a second), then back to the main loop so the progress bar
 * can move. Returns 1 when solved, -1 when it can't be, 0 for more next time. */
static int solve_slice(void)
{
    int r = pow_step(&pw, 600);
    api.progress = pw.progress;
    return r;
}

static void finish_pow_json(void)
{
    size_t n = strlen(pow_json);
    snprintf(pow_json + n, sizeof pow_json - n, "%s\"}", pw.nonce);
}

/* body ends with '}'; add "pow": before it */
static char *with_pow(char *body)
{
    size_t len = strlen(body), plen = strlen(pow_json);
    char *out = realloc(body, len + plen + 16);
    if (!out) return NULL;
    char *end = strrchr(out, '}');
    size_t head = end ? (size_t)(end - out) : len;
    snprintf(out + head, plen + 16, "%s\"pow\":%s}", head > 1 ? "," : "", pow_json);
    return out;
}

static void step_send(void)
{
    if (phase == 0) {
        api.stage = STAGE_CHALLENGE;
        if (!get_challenge("send")) {
            finish(0);
            return;
        }
        api.stage = STAGE_SOLVING;
        phase = 1;
        return;
    }
    if (phase == 1) {
        int r = solve_slice();
        if (r < 0) {
            set_error("Could not solve the anti-spam check.");
            finish(0);
        } else if (r > 0) {
            finish_pow_json();
            char *full = with_pow(job_body);
            if (!full) {
                job_body = NULL;
                set_error("The DS ran out of memory.");
                finish(0);
                return;
            }
            job_body = full;
            api.stage = STAGE_UPLOADING;
            api.progress = 100;
            phase = 2;
            wait_frames = 2;
        }
        return;
    }
    cJSON *json = call("POST", "send", job_body, strlen(job_body));
    if (!json) {
        finish(0);
        return;
    }
    copy_str(api.result, sizeof api.result, json, "status");
    copy_str(api.ticket, sizeof api.ticket, json, "ticket");
    copy_str(api.verify_email, sizeof api.verify_email, json, "email");
    cJSON_Delete(json);
    finish(1);
}

static void step_verify(void)
{
    api.stage = STAGE_WAITING;
    cJSON *req = cJSON_CreateObject();
    cJSON_AddStringToObject(req, "ticket", arg1);
    cJSON_AddStringToObject(req, "code", arg2);
    char *body = cJSON_PrintUnformatted(req);
    cJSON_Delete(req);
    if (!body) {
        set_error("The DS ran out of memory.");
        finish(0);
        return;
    }
    cJSON *json = call("POST", "verify", body, strlen(body));
    free(body);
    if (!json) {
        finish(0);
        return;
    }
    copy_str(api.result, sizeof api.result, json, "status");
    cJSON_Delete(json);
    finish(1);
}

static void step_friend(void)
{
    if (phase == 0) {
        api.stage = STAGE_CHALLENGE;
        if (!get_challenge("friend")) {
            finish(0);
            return;
        }
        api.stage = STAGE_SOLVING;
        phase = 1;
        return;
    }
    if (phase == 1) {
        int r = solve_slice();
        if (r < 0) {
            set_error("Could not solve the anti-spam check.");
            finish(0);
        } else if (r > 0) {
            finish_pow_json();
            api.stage = STAGE_WAITING;
            phase = 2;
            wait_frames = 2;
        }
        return;
    }
    char body[640];
    snprintf(body, sizeof body, "{\"wiiNumber\":\"%s\",\"pow\":%s}", arg1, pow_json);
    cJSON *json = call("POST", "wii-friend", body, strlen(body));
    if (!json) {
        finish(0);
        return;
    }
    copy_str(api.result, sizeof api.result, json, "status");
    cJSON_Delete(json);
    finish(1);
}

void api_tick(void)
{
    if (!api.busy) return;
    if (wait_frames > 0) {
        wait_frames--;
        return;
    }
    switch (api.job) {
    case JOB_CONNECT: step_connect(); break;
    case JOB_PREVIEW: step_preview(); break;
    case JOB_SEND: step_send(); break;
    case JOB_VERIFY: step_verify(); break;
    case JOB_FRIEND: step_friend(); break;
    }
}

static int start(int job, char *body, const char *a1, const char *a2, int stage)
{
    if (api.busy) {
        free(body);
        return 0;
    }
    free(job_body);
    job_body = body;
    arg1[0] = arg2[0] = 0;
    if (a1) snprintf(arg1, sizeof arg1, "%s", a1);
    if (a2) snprintf(arg2, sizeof arg2, "%s", a2);
    api.error[0] = 0;
    api.result[0] = 0;
    api.progress = 0;
    api.ok = 0;
    api.status = 0;
    api.card = NULL;
    api.letter_count = 0;
    api.finished = 0;
    api.job = job;
    api.stage = stage;
    api.busy = 1;
    phase = 0;
    wait_frames = 2; /* the first thing the screen shows is what is about to happen */
    return 1;
}

int api_connect(void) { return start(JOB_CONNECT, NULL, NULL, NULL, STAGE_NETWORK); }
int api_preview(char *body) { return start(JOB_PREVIEW, body, NULL, NULL, STAGE_UPLOADING); }
int api_send(char *body) { return start(JOB_SEND, body, NULL, NULL, STAGE_CHALLENGE); }
int api_verify(const char *ticket, const char *code) { return start(JOB_VERIFY, NULL, ticket, code, STAGE_WAITING); }
int api_friend(const char *number) { return start(JOB_FRIEND, NULL, number, NULL, STAGE_CHALLENGE); }
