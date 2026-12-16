#pragma once

typedef struct {
    char server[128];
    char sender_name[64];
    char sender_email[128];
    char wii_number[20]; /* the Wii letters go to, kept between runs */
    int light;           /* 1: light theme (the default on the DS is dark) */
} settings_t;

extern settings_t settings;

int settings_load(void);  /* from fat:/PictoCard/settings.txt, same format as the 3DS client; 0 without a card */
void settings_save(void); /* does nothing without a card */
