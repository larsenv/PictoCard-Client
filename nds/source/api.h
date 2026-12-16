#pragma once
#include "gfx.h"

/* PictoCard's JSON API (/api/v1). The DS has one core and no threads, so a job runs from api_tick(), which the
 * main loop calls once a frame: it does one step (a secure connection, a request, a slice of the proof of work)
 * after the screen has had a frame to say what is about to happen. Only one job runs at a time. */
typedef struct {
    char id[48];
    char name[56];
    char group[48];
} named_t;

#define MAX_FONTS 24
#define MAX_LETTERHEADS 160

typedef struct {
    int loaded;
    int wii_enabled;
    char pictocard_wii[20]; /* the Wii Number letters come from; recipients add it as a friend */
    char min_client[16];
    int max_text;
    named_t fonts[MAX_FONTS];
    int font_count;
    named_t letterheads[MAX_LETTERHEADS];
    int letterhead_count;
} meta_t;

enum { JOB_NONE, JOB_CONNECT, JOB_PREVIEW, JOB_SEND, JOB_VERIFY, JOB_FRIEND };
enum { STAGE_IDLE, STAGE_NETWORK, STAGE_CHALLENGE, STAGE_SOLVING, STAGE_UPLOADING, STAGE_WAITING, STAGE_DONE };

#define MAX_LETTER_PAGES 8
/* the largest a preview picture is drawn: the top screen under its title bar */
#define PREVIEW_W 256
#define PREVIEW_H 172

typedef struct {
    int busy;
    int job;
    int stage;
    int progress;       /* 0..100, while solving */
    int finished;       /* set when a job completes; the UI clears it */
    int ok;
    int status;         /* HTTP status */
    char error[256];
    char result[24];    /* "sent", "verify", "already" ... */
    char ticket[64];
    char verify_email[128];
    image_t *card;      /* preview results, owned by the UI once finished */
    image_t *letter[MAX_LETTER_PAGES];
    int letter_count;
    int needs_image;
} api_state_t;

extern meta_t meta;
extern api_state_t api;

void api_init(void);
void api_exit(void);
void api_tick(void);
const char *api_stage_text(void);

int api_connect(void);
/* body is a JSON string built by the UI; the API takes ownership */
int api_preview(char *body);
int api_send(char *body);
int api_verify(const char *ticket, const char *code);
/* PictoCard sends a friend request to this Wii, so its letters are accepted */
int api_friend(const char *wii_number);
