/* The health UI: an always-on HUD (vitals strip, needs, air temperature and
 * wetness, alerts, screen effects), the H panel (body diagram, per-part
 * status, organs, a bedside monitor with live ECG, arterial, pleth and
 * capnography traces, needs and supplies) and the death screen. Draws into
 * a ui batch.
 *
 * Alerts animate when hud_update runs each frame: a new one slides in from
 * the left, one that clears fades out, and the rest glide to their new
 * rows. Without hud_update they are drawn statically. */
#ifndef HM_HUD_H
#define HM_HUD_H

#include "health.h"
#include "thoughts.h"
#include "ui.h"

#define HUD_ALERTS 12

typedef struct {
    char text[64];
    uint32_t key;           /* identity across frames (the text may change) */
    int sev;
    float slide;            /* 1 off-screen to the left .. 0 in place */
    float alpha;            /* fades to 0 once the condition has cleared */
    float row;              /* animated row, in alert lines */
    int live;               /* the condition still holds */
} hud_alert;

typedef struct {
    int panel;              /* H panel open */
    int sel;                /* selected body part in the panel */
    char msg[128];          /* result of the last treatment */
    float msg_age;          /* s since msg was set */
    const char *held;       /* name of the block in hand */
    const char *mode_hint;  /* a line naming a mode without a body, or NULL */
    int no_body;            /* creative or spectator: no vitals to show */
    int debug;              /* F3 overlay is up: keep clear of its left column */
    const inventory *inv;   /* supplies for the panel, and the hotbar */
    int hide_hints;         /* the key hints setting is off */
    int hide_thoughts;      /* the inner voice setting is off */
    thoughts voice;         /* the inner voice, stepped by hud_update */
    int chat;               /* in a multiplayer game: T opens the chat */
    int sitting;            /* sat on the ground: C or Space gets up */
    int lying;              /* lying by choice: Space gets up a step, Alt+A/D rolls */
    int low;                /* kneeling, on hands and knees or prone: Space up a step, X down */
    int dying;              /* health_dying: the player may give up */
    float give_up;          /* s Space has been held towards giving up */
    /* The panel takes the mouse: where it is and a click this frame in,
     * what was clicked out (-1 for nothing). */
    float mx, my;
    int click;
    int pick_part, pick_treat;
    /* Alert animation, owned by hud_update. */
    hud_alert alerts[HUD_ALERTS];
    int alert_count;
    int animated;           /* hud_update has run: draw the animated list */
    float clock;            /* s of real time hud_update has seen: smooth motion at any frame rate */
} hud_state;

/* Advances the alert animation and the inner voice by dt seconds of real
 * time. */
void hud_update(hud_state *s, const health *h, float dt);

/* The HUD, plus the H panel or the death screen when they are showing. */
/* Draws the HUD, or the panel when it is open; the panel reports a body
 * part or treatment clicked in s->pick_part and s->pick_treat. */
void hud_draw(ui *u, const health *h, hud_state *s);

/* The key hint line at the bottom right. */
const char *hud_key_hint(const hud_state *s);

/* How the body is doing in one line, from the same alerts the HUD shows:
 * "Healthy", "Hurt", "Badly hurt", "Almost dead" or "Dead man walking",
 * followed by the most urgent alert in brackets, or how they died. For
 * places outside the game that show it in a word (Discord's status). */
void hud_condition(const health *h, char *buf, size_t n);

#endif
