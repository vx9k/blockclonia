/* hemalith: entry point, input, and the fixed-timestep game loop. */
#include "anim.h"
#include "atmos.h"
#include "audio_device.h"
#include "audition.h"
#include "avatar.h"
#include "backups.h"
#include "bench.h"
#include "blood.h"
#include "camera.h"
#include "combat.h"
#include "debug.h"
#include "discord.h"
#include "fx.h"
#include "gamemode.h"
#include "health.h"
#include "hud.h"
#include "impair.h"
#include "interact.h"
#include "inventory.h"
#include "invui.h"
#include "jobs.h"
#include "lamps.h"
#include "light.h"
#include "lightfx.h"
#include "limp.h"
#include "log.h"
#include "mem.h"
#include "menu.h"
#include "mesher.h"
#include "mp.h"
#include "muscle_view.h"
#include "net.h"
#include "netkeys.h"
#include "npc.h"
#include "options.h"
#include "os.h"
#include "paths.h"
#include "physics.h"
#include "recoil.h"
#include "renderer.h"
#include "save.h"
#include "save_batch.h"
#include "save_db.h"
#include "settings.h"
#include "sky.h"
#include "sound.h"
#include "survival.h"
#include "sysinfo.h"
#include "thermo.h"
#include "ui.h"
#include "viewmodel.h"
#include "world.h"
#include "world_state.h"
#include "worldgen.h"
#include "worlds.h"

#include <SDL3/SDL.h>

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define REACH 5.0
#define MAX_STEPS_PER_FRAME 5
#define MESH_UPLOADS_PER_FRAME 128
/* Saving costs the game's thread only the encoding (the writer thread does
 * the disk work), so the autosave runs often: a crash loses at most this
 * much. A change to the body saves at once. */
#define AUTOSAVE_SECONDS 5.0

typedef struct {
    int keys[SDL_SCANCODE_COUNT]; /* by scancode: where a key is, whatever the layout prints on it */
    double mouse_dx, mouse_dy, last_x, last_y;
    int have_mouse, captured;
    int click_break, click_place, click_pick;
    int attack;         /* left button held in the game */
    int aim_down;       /* right button held in the game (raises a rifle to the eye) */
    int toggle_fly, toggle_sit, step_down, roll, want_shot, resized;
    int slot;           /* hotbar slot chosen with a number key, -1 none */
    int inv_open;       /* inventory screen (Tab / I) */
    int drop;           /* Q: 1 one item, 2 the whole stack */
    int ui_rclick;      /* right button pressed, for the inventory screen */
    double scroll;
    int panel;          /* health panel open */
    int sel_part;       /* body part selected in the panel */
    int treat;          /* treatment requested, -1 none */
    int vest_key;       /* a vest or compressor key (G J [ ] K Y, U Z - =) outside the panel; -1 none */
    int respawn;
    int give_up;        /* Space held long enough while dying */
    int screen;         /* menu screen, SCREEN_NONE while playing */
    int debug;          /* F3 overlay */
    int muscle_view;    /* F4: figures drawn as their muscles (muscle_view_mode) */
    int cycle_camera;   /* F5 pressed */
    int swap_shoulder;  /* V pressed */
    int lost_focus;     /* the window lost focus: pause */
    int focused;        /* the window has the keyboard (for mute in background) */
    int focus_changed;
    int toggle_fullscreen; /* F11 */
    int sprint_latch;   /* toggle-sprint mode: Ctrl flips this */
    int sprint_tap;     /* W double-tapped: sprint until W is released */
    double last_w;      /* time of the last W press */
    int sprint_toggle;  /* copy of the setting, for the key callback */
    /* Menu input, gathered by the callbacks and consumed once per frame. */
    int ui_click, ui_down, ui_up, ui_dn, ui_left, ui_right, ui_enter, ui_back;
    int ui_letter;      /* the navigation key this frame was W/A/S/D/Space */
    int ui_backspace;
    char text[16];      /* printable ASCII typed this frame, for text fields */
    int text_len;
    /* The chat and command line being typed (T). */
    int mp_active;      /* in a multiplayer session: T opens the chat */
    int playing;        /* in a world of one's own: T opens the command line */
    int chat_open, chat_send;
    char chat[NET_CHAT_MAX + 1];
    int chat_len;
} input_state;

static input_state g_in;

/* What a key or button did, the same for SDL's keys and buttons. */
enum { KEY_RELEASE, KEY_PRESS, KEY_REPEAT };
static paths g_paths; /* where files go unless --config or --world say otherwise */
static char g_mp_name[NET_NAME_MAX + 1]; /* the name typed in the multiplayer screen; o.name points here */

/* ---------------------------------------------------------- arguments */

/* long long: `long` is 32-bit on 32-bit ARM, where (long)UINT32_MAX is -1. */
static int parse_int(const char *s, long long lo, long long hi, long long *out)
{
    char *end = NULL;
    errno = 0;
    long long v = strtoll(s, &end, 10);
    if (errno || end == s || *end || v < lo || v > hi) return 0;
    *out = v;
    return 1;
}

/* -------------------------------------------------------------- input */

/* Seconds since SDL started, like the clock the game always had: the
 * sway and tremor take sinf of it, which a since-boot clock in float would
 * step coarsely. */
static double clock_s(void) { return (double)SDL_GetTicksNS() * 1e-9; }

static void set_captured(SDL_Window *win, int on)
{
    if (on == g_in.captured) return;
    /* Relative mode hides the cursor and reports raw, unaccelerated motion. */
    SDL_SetWindowRelativeMouseMode(win, on != 0);
    g_in.captured = on;
    g_in.have_mouse = 0;
}

/* Keys while a menu is open: navigation only. */
static void menu_key(int key, int action)
{
    if (action != KEY_PRESS && action != KEY_REPEAT) return;
    switch (key) {
    case SDL_SCANCODE_UP:
    case SDL_SCANCODE_W: g_in.ui_up = 1; break;
    case SDL_SCANCODE_DOWN:
    case SDL_SCANCODE_S:
    case SDL_SCANCODE_TAB: g_in.ui_dn = 1; break;
    case SDL_SCANCODE_LEFT:
    case SDL_SCANCODE_A: g_in.ui_left = 1; break;
    case SDL_SCANCODE_RIGHT:
    case SDL_SCANCODE_D: g_in.ui_right = 1; break;
    case SDL_SCANCODE_RETURN:
    case SDL_SCANCODE_KP_ENTER:
    case SDL_SCANCODE_SPACE: g_in.ui_enter = 1; break;
    case SDL_SCANCODE_ESCAPE: g_in.ui_back = 1; break;
    case SDL_SCANCODE_BACKSPACE: g_in.ui_backspace = 1; break;
    default: break;
    }
    /* A text field types these letters rather than moving with them. */
    switch (key) {
    case SDL_SCANCODE_W:
    case SDL_SCANCODE_A:
    case SDL_SCANCODE_S:
    case SDL_SCANCODE_D:
    case SDL_SCANCODE_SPACE: g_in.ui_letter = 1; break;
    default: break;
    }
}

static void key_cb(SDL_Window *win, int key, int sc, int action, int mods)
{
    (void)sc;
    (void)win;
    if (key < 0 || key >= SDL_SCANCODE_COUNT) return;
    if (action == KEY_PRESS) g_in.keys[key] = 1;
    else if (action == KEY_RELEASE) g_in.keys[key] = 0;
    if (action == KEY_PRESS && key == SDL_SCANCODE_F2) g_in.want_shot = 1;
    if (action == KEY_PRESS && key == SDL_SCANCODE_F11) g_in.toggle_fullscreen = 1;
    if (action == KEY_PRESS && key == SDL_SCANCODE_F3 && g_in.screen != SCREEN_TITLE) g_in.debug = !g_in.debug;
    if (action == KEY_PRESS && key == SDL_SCANCODE_F4 && g_in.screen == SCREEN_NONE)
        g_in.muscle_view = (g_in.muscle_view + 1) % MV_MODES;
    if (action == KEY_PRESS && key == SDL_SCANCODE_F5 && g_in.screen == SCREEN_NONE) g_in.cycle_camera = 1;
    if (action == KEY_PRESS && key == SDL_SCANCODE_V && g_in.screen == SCREEN_NONE) g_in.swap_shoulder = 1;
    if (g_in.screen != SCREEN_NONE) {
        menu_key(key, action);
        return;
    }
    if (g_in.chat_open) {
        /* Typing: the game sees none of these keys. */
        g_in.keys[key] = 0;
        if (action == KEY_RELEASE) return;
        if (key == SDL_SCANCODE_ESCAPE) g_in.chat_open = 0;
        else if (key == SDL_SCANCODE_RETURN || key == SDL_SCANCODE_KP_ENTER) g_in.chat_send = 1;
        else if (key == SDL_SCANCODE_BACKSPACE && g_in.chat_len > 0) {
            /* A whole UTF-8 character: back over its continuation bytes. */
            g_in.chat_len--;
            while (g_in.chat_len > 0 && ((unsigned char)g_in.chat[g_in.chat_len] & 0xC0) == 0x80) g_in.chat_len--;
        }
        g_in.chat[g_in.chat_len] = '\0';
        return;
    }
    if (action != KEY_PRESS) return;
    if (key == SDL_SCANCODE_W) {
        double t = clock_s();
        if (t - g_in.last_w < 0.28) g_in.sprint_tap = 1;
        g_in.last_w = t;
    }
    if (key == SDL_SCANCODE_LCTRL && g_in.sprint_toggle) g_in.sprint_latch = !g_in.sprint_latch;
    if (key == SDL_SCANCODE_ESCAPE) {
        /* Esc closes whatever is open first, and only then pauses. */
        if (g_in.inv_open) g_in.inv_open = 0;
        else if (g_in.panel) g_in.panel = 0;
        else g_in.screen = SCREEN_PAUSE;
    } else if (key == SDL_SCANCODE_TAB || key == SDL_SCANCODE_I) {
        g_in.inv_open = !g_in.inv_open;
        g_in.panel = 0;
    } else if (g_in.inv_open) {
        /* The inventory screen is mouse driven; number keys still pick a slot. */
        if (key >= SDL_SCANCODE_1 && key <= SDL_SCANCODE_9) g_in.slot = key - SDL_SCANCODE_1;
    } else if (key == SDL_SCANCODE_H) {
        g_in.panel = !g_in.panel;
    } else if (key == SDL_SCANCODE_K && g_in.debug && !g_in.panel) {
        g_in.screen = SCREEN_DEBUG_HEALTH; /* opens through the generic menu_open below */
    } else if (key == SDL_SCANCODE_RETURN || key == SDL_SCANCODE_KP_ENTER) {
        g_in.respawn = 1;
    } else if (key == SDL_SCANCODE_E) {
        g_in.treat = TREAT_EAT;
    } else if (key == SDL_SCANCODE_R) {
        g_in.treat = TREAT_DRINK;
    } else if (g_in.panel) {
        /* The panel is keyboard driven; movement is paused while it is open. */
        if (key >= SDL_SCANCODE_1 && key < (int)SDL_SCANCODE_1 + (int)BP_COUNT) g_in.sel_part = key - SDL_SCANCODE_1;
        else if (key == SDL_SCANCODE_UP) g_in.sel_part = (g_in.sel_part + BP_COUNT - 1) % BP_COUNT;
        else if (key == SDL_SCANCODE_DOWN) g_in.sel_part = (g_in.sel_part + 1) % BP_COUNT;
        else if (key == SDL_SCANCODE_B) g_in.treat = TREAT_BANDAGE;
        else if (key == SDL_SCANCODE_S) g_in.treat = TREAT_SPLINT;
        else if (key == SDL_SCANCODE_D) g_in.treat = TREAT_DISINFECT;
        else if (key == SDL_SCANCODE_P) g_in.treat = TREAT_PAINKILLER;
        else if (key == SDL_SCANCODE_A) g_in.treat = TREAT_ANTIBIOTIC;
        else if (key == SDL_SCANCODE_C) g_in.treat = TREAT_COOL;
        else if (key == SDL_SCANCODE_X) g_in.treat = TREAT_REDUCE;
        else if (key == SDL_SCANCODE_N) g_in.treat = TREAT_ADRENALINE;
        else if (key == SDL_SCANCODE_J) g_in.treat = TREAT_SHOCK;
        else if (key == SDL_SCANCODE_RIGHTBRACKET) g_in.treat = TREAT_DEFIB_UP;
        else if (key == SDL_SCANCODE_LEFTBRACKET) g_in.treat = TREAT_DEFIB_DOWN;
        else if (key == SDL_SCANCODE_K) g_in.treat = TREAT_DEFIB_CHARGE;
        else if (key == SDL_SCANCODE_Y) g_in.treat = TREAT_DEFIB_SYNC;
        else if (key == SDL_SCANCODE_G) g_in.treat = TREAT_VEST;
        else if (key == SDL_SCANCODE_U) g_in.treat = TREAT_CPR;
        else if (key == SDL_SCANCODE_Z) g_in.treat = TREAT_CPR_RUN;
        else if (key == SDL_SCANCODE_MINUS) g_in.treat = TREAT_CPR_SHALLOWER;
        else if (key == SDL_SCANCODE_EQUALS) g_in.treat = TREAT_CPR_DEEPER;
        else if (key == SDL_SCANCODE_M) g_in.treat = TREAT_MORPHINE;
        else if (key == SDL_SCANCODE_O) g_in.treat = TREAT_NALOXONE;
        else if (key == SDL_SCANCODE_L) g_in.treat = TREAT_SPIRITS;
    } else if (key == SDL_SCANCODE_G) {
        g_in.vest_key = TREAT_VEST;
    } else if (key == SDL_SCANCODE_J) {
        g_in.vest_key = TREAT_SHOCK;
    } else if (key == SDL_SCANCODE_U) {
        g_in.vest_key = TREAT_CPR;
    } else if (key == SDL_SCANCODE_Z) {
        g_in.vest_key = TREAT_CPR_RUN;
    } else if (key == SDL_SCANCODE_RIGHTBRACKET || key == SDL_SCANCODE_LEFTBRACKET) {
        /* The rest of the devices' controls, for when the heart stops:
         * health_quick_key ignores them otherwise. */
        g_in.vest_key = key == SDL_SCANCODE_RIGHTBRACKET ? TREAT_DEFIB_UP : TREAT_DEFIB_DOWN;
    } else if (key == SDL_SCANCODE_K) {
        g_in.vest_key = TREAT_DEFIB_CHARGE;
    } else if (key == SDL_SCANCODE_Y) {
        g_in.vest_key = TREAT_DEFIB_SYNC;
    } else if (key == SDL_SCANCODE_MINUS || key == SDL_SCANCODE_EQUALS) {
        g_in.vest_key = key == SDL_SCANCODE_EQUALS ? TREAT_CPR_DEEPER : TREAT_CPR_SHALLOWER;
    } else if (key == SDL_SCANCODE_T && (g_in.mp_active || g_in.playing)) {
        g_in.chat_open = 2; /* 2: the T itself must not be typed */
        g_in.chat_len = 0;
        g_in.chat[0] = '\0';
        memset(g_in.keys, 0, sizeof g_in.keys);
    } else if (key == SDL_SCANCODE_F) {
        g_in.toggle_fly = 1;
    } else if (key == SDL_SCANCODE_C) {
        g_in.toggle_sit = 1;
    } else if (key == SDL_SCANCODE_X) {
        g_in.step_down = 1;
    } else if ((key == SDL_SCANCODE_A || key == SDL_SCANCODE_D) && (mods & (int)SDL_KMOD_ALT)) {
        g_in.roll = key == SDL_SCANCODE_A ? -1 : 1;
    } else if (key == SDL_SCANCODE_Q) {
        g_in.drop = (mods & (int)SDL_KMOD_CTRL) ? 2 : 1;
    } else if (key >= SDL_SCANCODE_1 && key <= SDL_SCANCODE_9) {
        g_in.slot = key - SDL_SCANCODE_1;
    }
}

static void mouse_button_cb(SDL_Window *win, int button, int action, int mods)
{
    (void)mods;
    if (button == SDL_BUTTON_LEFT) {
        if (action == KEY_PRESS) g_in.ui_click = 1;
        g_in.ui_down = action == KEY_PRESS;
        if (action == KEY_RELEASE) g_in.attack = 0;
    }
    if (button == SDL_BUTTON_RIGHT && action == KEY_PRESS) g_in.ui_rclick = 1;
    if (button == SDL_BUTTON_RIGHT && action == KEY_RELEASE) g_in.aim_down = 0;
    if (action != KEY_PRESS || g_in.screen != SCREEN_NONE || g_in.inv_open || g_in.panel) return;
    if (!g_in.captured) {
        set_captured(win, 1); /* this click only takes the mouse */
        return;
    }
    if (button == SDL_BUTTON_LEFT) {
        g_in.click_break = 1;
        g_in.attack = 1;
    } else if (button == SDL_BUTTON_RIGHT) {
        g_in.click_place = 1;
        g_in.aim_down = 1;
    } else if (button == SDL_BUTTON_MIDDLE) g_in.click_pick = 1;
}

static void cursor_cb(SDL_Window *win, double x, double y, double dx, double dy)
{
    (void)win;
    if (g_in.have_mouse && g_in.captured) {
        g_in.mouse_dx += dx;
        g_in.mouse_dy += dy;
    }
    g_in.last_x = x;
    g_in.last_y = y;
    g_in.have_mouse = 1;
}

static void scroll_cb(SDL_Window *win, double dx, double dy)
{
    (void)win;
    (void)dx;
    g_in.scroll += dy;
}

/* Typed text for the menus' text fields: printable ASCII only, which is
 * what the font draws and what world names allow. */
static void char_cb(SDL_Window *win, unsigned int cp)
{
    (void)win;
    if (g_in.chat_open && g_in.screen == SCREEN_NONE) {
        if (g_in.chat_open == 2) { /* the T that opened it */
            g_in.chat_open = 1;
            return;
        }
        /* UTF-8, shortest form; the font draws ASCII and shows the rest
         * as it can. Surrogates and controls are not text. */
        char u8[4] = {0};
        int n = 0;
        if (cp < 0x20 || cp == 0x7f || (cp >= 0xD800 && cp <= 0xDFFF) || cp > 0x10FFFF) return;
        if (cp < 0x80) u8[n++] = (char)cp;
        else if (cp < 0x800) {
            u8[n++] = (char)(0xC0 | cp >> 6);
            u8[n++] = (char)(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            u8[n++] = (char)(0xE0 | cp >> 12);
            u8[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            u8[n++] = (char)(0x80 | (cp & 0x3F));
        } else {
            u8[n++] = (char)(0xF0 | cp >> 18);
            u8[n++] = (char)(0x80 | ((cp >> 12) & 0x3F));
            u8[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            u8[n++] = (char)(0x80 | (cp & 0x3F));
        }
        if (g_in.chat_len + n > NET_CHAT_MAX) return;
        memcpy(g_in.chat + g_in.chat_len, u8, (size_t)n);
        g_in.chat_len += n;
        g_in.chat[g_in.chat_len] = '\0';
        return;
    }
    if (g_in.screen == SCREEN_NONE || cp < 0x20 || cp > 0x7e) return;
    if (g_in.text_len < (int)sizeof g_in.text) g_in.text[g_in.text_len++] = (char)cp;
}

static void resize_cb(SDL_Window *win, int w, int h)
{
    (void)win;
    (void)w;
    (void)h;
    g_in.resized = 1;
}

static void focus_cb(SDL_Window *win, int focused)
{
    (void)win;
    if (!focused) g_in.lost_focus = 1;
    g_in.focused = focused != 0;
    g_in.focus_changed = 1;
}

/* --------------------------------------------------------------- game */

typedef struct {
    world *w;
    physics *ph;
    const player *pl;
    const inventory *inv;
    const health *hl;
    const thermo *th;
    save_db *db;
    mp *const *mp; /* the session, if hosting: its players are saved too */
    const npcs *npcs; /* NULL on a client */
} save_ctx;

/* The world's on_save hook: the player goes into the batch that saves
 * the columns, so the two on disk always match. The hook's type fixes the
 * non-const parameter. */
/* cppcheck-suppress constParameterCallback */
static int save_player(void *user, save_batch *b)
{
    const save_ctx *sc = user;
    uint8_t *buf = mem_alloc(PLAYER_RECORD_MAX);
    size_t n = survival_encode_player(sc->pl, sc->inv, sc->hl, buf, PLAYER_RECORD_MAX);
    int ok = n && save_batch_player(b, SAVE_DB_LOCAL_PLAYER, buf, n) == 0;
    mem_free(buf);
    if (!ok || world_state_save(b, sc->th) != 0) {
        log_warn("could not save the player");
        return -1;
    }
    if (*sc->mp && mp_save_players(*sc->mp, b) != 0) {
        log_warn("could not save the other players");
        return -1;
    }
    if (sc->npcs && npcs_save(sc->npcs, b) != 0) {
        log_warn("could not save the NPCs");
        return -1;
    }
    return 0;
}

/* 1 if a saved player was loaded into pl, inv and hl (which hold a fresh
 * player for whatever the record lacks), -1 if it could not be read (a
 * database error). */
static int load_player(save_db *db, player *pl, inventory *inv, health *hl)
{
    if (!db) return 0;
    uint8_t *buf = mem_alloc(PLAYER_RECORD_MAX + 1);
    long n = save_db_get_player(db, SAVE_DB_LOCAL_PLAYER, buf, PLAYER_RECORD_MAX + 1);
    int r = n == -2 ? -1 : 0;
    if (n >= 0) r = survival_decode_player(pl, inv, hl, buf, (size_t)n) == 0 ? 1 : 0;
    if (n >= 0 && !r) log_warn("the saved player is corrupt; starting fresh");
    mem_free(buf);
    return r;
}

/* A fatal error (device lost, surface lost) must not take the player's
 * edits with it: the world lives in CPU memory and is still intact. */
static void save_on_fatal(void *user)
{
    save_ctx *sc = user;
    physics_settle_bodies(sc->ph, NULL);
    world_save_now(sc->w); /* and the player, through on_save */
    if (sc->db) save_db_flush(sc->db);
}

/* --give: "name:count" pairs, already checked by options_parse. */
static void give_items(inventory *inv, const char *list)
{
    char buf[256] = {0};
    snprintf(buf, sizeof buf, "%s", list);
    char *save = NULL;
    for (char *t = strtok_r(buf, ",", &save); t; t = strtok_r(NULL, ",", &save)) {
        char *colon = strchr(t, ':');
        long long n = 1;
        if (colon) {
            *colon = '\0';
            if (!parse_int(colon + 1, 1, 64 * INV_SLOTS, &n)) n = 1;
        }
        item_id id = options_item_find(t);
        if (id) inv_add(inv, id, (int)n);
    }
}

/* --mobs: a comma list of creatures, side by side 4 m in front. */
static void place_mobs(mobs *ms, const world *w, const player *p, const char *list)
{
    char buf[256] = {0};
    snprintf(buf, sizeof buf, "%s", list);
    char *save = NULL;
    int kinds[MOB_MAX] = {0}, n = 0;
    for (const char *t = strtok_r(buf, ",", &save); t && n < MOB_MAX; t = strtok_r(NULL, ",", &save)) {
        int k = mobs_kind_named(t);
        if (k < 0) log_warn("--mobs: no creature called '%s'", t);
        else kinds[n++] = k;
    }
    for (int i = 0; i < n; i++) mobs_add_ahead(ms, w, p, kinds[i], 4.0, 2.5 * (i - (n - 1) * 0.5));
}

static void apply_hurt(health *h, const char *list);

/* An NPC 4 m in front of p (aside metres to its right), well or with the
 * injuries in `hurt` (what --hurt takes, comma separated). Returns its
 * index, or -1 when there are already NPC_MAX. */
static int place_npc(npcs *s, const world *w, const player *p, double aside, const char *hurt)
{
    int i = npcs_add_ahead(s, w, p, 4.0, aside);
    if (i >= 0 && hurt && *hurt && strcmp(hurt, "well") != 0) apply_hurt(s->n[i].hl, hurt);
    return i;
}

/* --npcs: a comma list, one NPC per name, side by side. */
static void place_npcs(npcs *s, const world *w, const player *p, const char *list)
{
    char buf[256] = {0};
    snprintf(buf, sizeof buf, "%s", list);
    char *save = NULL, *names[NPC_MAX] = {0};
    int n = 0;
    for (char *t = strtok_r(buf, ",", &save); t && n < NPC_MAX; t = strtok_r(NULL, ",", &save)) names[n++] = t;
    for (int i = 0; i < n; i++) place_npc(s, w, p, 2.0 * (i - (n - 1) * 0.5), names[i]);
}

/* What blows, bullets and creatures can find in single player: the player
 * (index 0), then the NPCs; NULL where a body can't be hit (dead, or the
 * player without one). Returns how many. */
static int sp_targets_of(player *pl, health *hl, limp *self, npcs *s, player **tp, health **th, limp **lp)
{
    int prey = mode_body(pl->mode) && !hl->dead, n = 1;
    tp[0] = prey ? pl : NULL;
    th[0] = prey ? hl : NULL;
    lp[0] = self;
    for (int i = 0; i < s->count && n < PHYS_MAX_PLAYERS; i++, n++) {
        int live = !s->n[i].hl->dead;
        tp[n] = live ? &s->n[i].pl : NULL;
        th[n] = live ? s->n[i].hl : NULL;
        lp[n] = &s->n[i].lp;
    }
    return n;
}

/* A --figures figure: where it stands and how it moves. */
#define MAX_FIGURES 8
typedef struct {
    double x, z, odo; /* odo: metres walked on the spot */
    float speed, yaw;
    int sneak, dead;
    avatar_anim anim;
} figure;

/* --figures: a comma list of gaits, side by side 4 m in front, each
 * figure walking on the spot; side on when moving, facing you when not. */
static int place_figures(figure *f, const player *p, const char *list)
{
    static const struct {
        float speed;
        int sneak, dead;
    } GAITS[GAIT_COUNT] = {
        [GAIT_STAND] = {0.0f, 0, 0},
        [GAIT_WALK] = {1.4f, 0, 0},
        [GAIT_JOG] = {(float)WALK_SPEED, 0, 0},
        [GAIT_RUN] = {(float)SPRINT_SPEED, 0, 0},
        [GAIT_SNEAK] = {(float)SNEAK_SPEED, 1, 0},
        [GAIT_CROUCH] = {0.0f, 1, 0},
        [GAIT_DEAD] = {0.0f, 0, 1},
    };
    char buf[256] = {0};
    snprintf(buf, sizeof buf, "%s", list);
    char *save = NULL;
    int n = 0;
    for (const char *t = strtok_r(buf, ",", &save); t && n < MAX_FIGURES; t = strtok_r(NULL, ",", &save)) {
        int k = options_gait_find(t);
        if (k < 0) {
            log_warn("--figures: no gait called '%s'", t);
            continue;
        }
        f[n] = (figure){.speed = GAITS[k].speed, .sneak = GAITS[k].sneak, .dead = GAITS[k].dead};
        n++;
    }
    double sy = sin((double)p->yaw), cy = cos((double)p->yaw);
    for (int i = 0; i < n; i++) {
        double aside = 1.2 * (i - (n - 1) * 0.5);
        f[i].x = p->pos.x + sy * 4.0 + cy * aside;
        f[i].z = p->pos.z - cy * 4.0 + sy * aside;
        f[i].yaw = p->yaw + (f[i].speed > 0.0f ? 0.5f : 1.0f) * (float)HM_PI;
    }
    return n;
}

static void find_spawn(uint32_t seed, double *sx, double *sz)
{
    /* Walk outwards until we find dry land. */
    for (int r = 0; r < 4096; r += 16)
        for (int a = 0; a < 16; a++) {
            double ang = a * (2 * HM_PI / 16);
            int x = (int)(cos(ang) * r), z = (int)(sin(ang) * r);
            worldgen_point p = worldgen_sample(seed, x, z);
            if (p.height > SEA_LEVEL + 2 && !p.level) {
                *sx = x + 0.5;
                *sz = z + 0.5;
                return;
            }
        }
    *sx = *sz = 0.5;
}

/* Scripted demo: builds a stone tower with a long timber cantilever in
 * front of the player, then knocks out the tower's middle. */
typedef struct {
    int bx, by, bz, built;
} demo_state;

/* The world has one block-change hook; physics and the heat field both
 * need it. */
typedef struct {
    physics *ph;
    thermo *th;
    const world *w;
    mp *mp;         /* the session, when there is one */
    int client;     /* the world is someone else's: edits arrive from the host */
    sound *snd;
    fx_state *fx;
} world_hooks;

static void on_block_changed(void *user, int x, int y, int z, uint8_t old_id, uint8_t new_id)
{
    world_hooks *h = user;
    if (h->client) {
        /* The host simulates; physics here only predicts the player, so
         * nothing may wake its structure or water queues. What changed is
         * heard and seen as if done here. */
        dvec3 at = dv3(x + 0.5, y + 0.5, z + 0.5);
        if (new_id == B_AIR && old_id != B_AIR && !block_fluid(old_id)) {
            sound_play(h->snd, SND_BREAK, &at, old_id, 0.8f);
            fx_break(h->fx, old_id, x, y, z, 12);
        } else if (old_id == B_AIR && block_solid(new_id)) {
            sound_play(h->snd, SND_PLACE, &at, new_id, 0.8f);
        }
    } else {
        physics_on_block_changed(h->ph, x, y, z, old_id, new_id);
    }
    thermo_on_block_changed(h->th, h->w, x, y, z, old_id, new_id);
    if (h->mp) mp_on_block_changed(h->mp, x, y, z);
}

static void on_column_unload(void *user, const column *c)
{
    world_hooks *h = user;
    physics_on_column_unload(h->ph, c);
}

/* What the skin is exposed to: air, fires, the ground under the feet. */

/* --hurt: start with a chosen set of injuries, for screenshots and for
 * trying treatments without having to get hurt first. The names and what
 * they do come from health.h's HEALTH_DEBUG_KINDS, the same table the F3
 * debug menu (K) uses, so the two can't drift apart. */
static void apply_hurt(health *h, const char *list)
{
    char buf[256] = {0};
    snprintf(buf, sizeof buf, "%s", list);
    char *save = NULL;
    for (const char *t = strtok_r(buf, ",", &save); t; t = strtok_r(NULL, ",", &save)) {
        /* "vest" and "cpr" put the defibrillator vest and the
         * compression device on rather than causing an injury, so they
         * aren't in HEALTH_DEBUG_KINDS with the rest. */
        if (!strcmp(t, "vest")) {
            health_vest_wear(h);
            continue;
        }
        if (!strcmp(t, "cpr")) {
            health_cpr_wear(h);
            continue;
        }
        int kind = health_debug_find(t);
        if (kind < 0) log_warn("--hurt: unknown injury '%s'", t);
        else health_injure(h, kind, -1);
    }
}

static void demo_step(world *w, physics *ph, fx_state *fx, const player *p, demo_state *d, int frame)
{
    if (frame == 20) {
        /* A scatter of dropped items and a burst of debris in view. */
        static const item_id IDS[] = {B_LOG, I_APPLE, I_BANDAGE, B_GLASS, I_STICK, B_SAND, I_WATER_BUCKET, B_BRICK};
        for (int i = 0; i < 8; i++) {
            double a = -0.9 + 0.25 * i;
            physics_drop_item(ph, dv3(p->pos.x + sin(a) * 3.0, p->pos.y + 1.5, p->pos.z - cos(a) * 3.0), dv3(0, 1.0, 0),
                              IDS[i], 1 + i, 10.0f);
        }
    }
    if (frame == 100) fx_break(fx, B_GRASS, (int)floor(p->pos.x), (int)floor(p->pos.y), (int)floor(p->pos.z) - 3, 14);
    if (frame == 25) {
        /* A campfire with a block of ice and one of snow beside it. */
        int x = (int)floor(p->pos.x) - 3, z = (int)floor(p->pos.z) - 4;
        int y = world_surface_y(w, x, z);
        if (y > 0 && y + 1 < WORLD_H) {
            world_set(w, x, y, z, B_CAMPFIRE, 0);
            world_set(w, x + 1, y, z, B_ICE, 0);
            world_set(w, x - 1, y, z, B_SNOW, 0);
        }
    }
    if (frame == 30) {
        d->bx = (int)floor(p->pos.x) + 4;
        d->bz = (int)floor(p->pos.z) - 10;
        d->by = world_surface_y(w, d->bx, d->bz);
        if (d->by < 0 || d->by + 8 >= WORLD_H) return;
        for (int y = d->by; y < d->by + 8; y++) world_set(w, d->bx, y, d->bz, B_STONE, 0);
        for (int i = 1; i <= 5; i++) world_set(w, d->bx - i, d->by + 7, d->bz, B_PLANKS, 0);
        for (int i = 1; i <= 3; i++) world_set(w, d->bx - 5, d->by + 7 - i, d->bz, B_GLASS, 0);
        d->built = 1;
        log_info("demo: built tower and cantilever at %d,%d,%d", d->bx, d->by, d->bz);
    } else if (frame == 90 && d->built) {
        world_set(w, d->bx, d->by + 3, d->bz, B_AIR, 0);
        log_info("demo: removed the tower's middle block");
    }
}

/* ---------------------------------------------------------------- game */

/* Everything the loop owns. One instance, static: several members are
 * large (the health model keeps seconds of waveforms). */
typedef struct {
    options o;
    settings st;
    int settings_dirty;
    int snd_output;           /* the output the mixer runs (settings audio_output when it opened) */
    int cfg_vsync;            /* vsync as the settings file has it (--no-vsync is not saved) */
    int cfg_keep;             /* the settings file could not be used: never written over */
    uint32_t seed;
    int fps_frames; /* here, beside seed, it fills what would be padding */
    sys_info sys;
    sys_budget plan;          /* budgets for this machine (sysinfo.h) */
    SDL_Window *win;
    int quit;                 /* the window was closed or Quit chosen */
    world_entry *world_list;  /* WORLDS_MAX, refreshed when the list opens */
    menu_world *world_rows;
    backup_entry backup_list[BACKUPS_LIST_MAX]; /* the selected world's, for the backups screen */
    menu_world backup_rows[BACKUPS_LIST_MAX];
    jobs *js;
    renderer *rd;
    int backdrop;             /* the menus' fixed, unsaved world is loaded, not a player's */
    int world_count;
    int fullscreen;           /* what the window is now */
    int snd_inv_open;
    char world_path[WORLDS_PATH_MAX]; /* the world being played (o.world_dir points here) */
    char worlds_root[WORLDS_PATH_MAX];
    world w;
    physics ph;
    mobs mobs;                /* creatures (simulated here unless this is a client) */
    npcs npcs;                /* other people (simulated here unless this is a client) */
    avatar_anim npc_anims[NPC_MAX];
    lamps lamps;              /* lights that move, for the light jobs */
    combat cb;                /* blows and bullets in flight */
    thermo *th;
    world_hooks hooks;
    save_db *db;              /* NULL: not saving */
    save_ctx sc;
    double sx, sz;            /* spawn point */
    player pl;
    inventory inv;
    float inv_wheel;          /* wheel notches for the inventory screen's recipe list */
    health hl;
    hud_state hs;
    fx_state *fx;
    blood_state *blood;
    interact ia;
    invui iu;
    entity_instance *ents;
    entity_instance ghost[8 * AVATAR_BOXES]; /* the muscle view's glassy outlines, blended after the rest */
    int n_ghost;
    fx_crack crack;
    viewmodel vm;
    entity_instance vm_ents[VIEWMODEL_MAX];
    avatar_anim avatars[NET_MAX_PLAYERS]; /* the other players' strides, by player id */
    avatar_anim self_anim;                /* this player's own, seen looking down */
    limp lp;                              /* the player's ragdoll, once the body has gone limp */
    figure figs[MAX_FIGURES];             /* --figures */
    int nfigs;
    float eat_anim;           /* 1 at the start of eating, easing to 0 */
    float aim;                /* 0 rifle at the hip .. 1 down its sights */
    float flash;              /* the last muzzle flash's light, 1 when fired, fading */
    recoil rc;                /* the muzzle's climb and the hold bringing it back */
    int want_pose;            /* posture_kind the player wants (posture.c gets there) */
    impair imp;               /* a clouded mind's lag, fumbles and stumbles */
    world_rules rules;        /* the world's mode and whether it may switch */
    float bolt_t;             /* 0..1 through the cycle after a shot, 1 when done */
    float fog[3];             /* the fog's colour, easing toward the light at the eye */
    int fog_set;
    uint32_t death_rng;
    int actions;              /* blocks broken or placed since the last physics step */
    menu mn;
    camera_anim cam;
    camera_mode cam_mode;                 /* F5: first person, behind, in front, or the free camera */
    float cam_arm;                        /* m, the third-person arm's eased length */
    float cam_focus;                      /* m along the look to what it hits, eased (camera_shoulder) */
    float down_turn; /* quarter turns the collapse view took to clear a wall */
    dvec3 free_at;                        /* the free camera, once placed (free_set) */
    float free_yaw, free_pitch;
    int free_set;
    float orbit_yaw, orbit_pitch;         /* turned around a collapsed body (COLLAPSE_LOOK) */
    debug_frames dframes;
    float phys_ms;
    char versions[128];
    demo_state demo;
    double acc;               /* unsimulated time, s */
    int frame;
    int inv_was_open, panel_was_open;
    uint32_t body_logged; /* hl.log_count at the last save it asked for */
    double title_t, save_t;
    float *gpu_samples;       /* --frames: GPU frame times over the run's second half, ms */
    int gpu_sample_count;
    int last_step;            /* stride half-cycles, for footsteps */
    sound *snd;
    audio_device *audio;
    float landing;            /* hardest landing this frame, m/s */
    float swim_t, prev_hurt, prev_breath;
    double last_beat;         /* health.last_r of the last heartbeat heard */
    discord *dc;              /* NULL: the Discord status is off or this build has no application */
    int client;               /* playing in someone else's world */
    char world_name[SAVE_NAME_MAX + 1]; /* the name the world was given, "" for none */
    int64_t session_start, play_start; /* Unix seconds: the game started, the world was opened */
    mp *mp;                   /* multiplayer session, NULL in single player */
    char note[512];           /* why the last session ended, for the title */

    /* This frame. */
    int in_menu, frozen;
    float give_up_t; /* s Space has been held while dying */
    float look_dx, look_dy;   /* radians turned this frame, for the view model's lag */
    camera_pose pose;
    dvec3 eye;
    vec3 look;
    ray_hit hit;
    int rd_setting; /* the render distance setting last applied; --radius holds until it changes */
    int gpu_setting; /* the GPU setting last applied */
    int gpu_switch; /* it changed: frame_render starts the renderer again on it */
} game;

static int sp_targets(game *g, player **tp, health **th, limp **lp)
{
    return sp_targets_of(&g->pl, &g->hl, &g->lp, &g->npcs, tp, th, lp);
}

static game g_game;

/* Writes the settings file. A --no-vsync override is not written back
 * unless the player changed VSync in the menu (which clears it). */
static int save_settings(const game *g)
{
    if (g->cfg_keep) return 0; /* warned at start */
    settings s = g->st;
    if (g->o.no_vsync) s.vsync = g->cfg_vsync;
    return settings_save(&s, g->o.config);
}

/* ---------------------------------------------------------------- sound */

static uint8_t block_under(const world *w, const player *p)
{
    return world_get(w, (int)floor(p->pos.x), (int)floor(p->pos.y - 0.05), (int)floor(p->pos.z));
}

/* Wind rises with height and with the air rushing past a falling or
 * flying body, and drops away under a roof. */
static float wind_level(const world *w, const player *p, dvec3 eye)
{
    float height = clampf((float)(eye.y - SEA_LEVEL) / 60.0f, 0.0f, 1.0f);
    float rush = clampf((float)dv3_len(p->vel) / 30.0f, 0.0f, 1.0f);
    float wind = 0.25f + 0.45f * height + 0.6f * rush;
    for (int dy = 1; dy <= 8; dy++)
        if (block_opaque(world_get(w, (int)floor(eye.x), (int)floor(eye.y) + dy, (int)floor(eye.z)))) {
            wind *= 0.2f;
            break;
        }
    return clampf(wind, 0.0f, 1.0f);
}

/* Water within a few metres (a coarse 5x3x5 sample), or all around. */
static float water_level(const world *w, const player *p, dvec3 eye)
{
    if (p->submerged > 0.6) return 1.0f;
    int n = 0;
    for (int dz = -4; dz <= 4; dz += 2)
        for (int dy = -2; dy <= 2; dy += 2)
            for (int dx = -4; dx <= 4; dx += 2)
                n += world_get(w, (int)floor(eye.x) + dx, (int)floor(eye.y) + dy, (int)floor(eye.z) + dz) == B_WATER;
    return clampf((float)n / 18.0f, 0.0f, 1.0f);
}

/* Opens the device in the mixer's output format (unless --no-sound). */
static void open_audio(game *g)
{
    g->audio = g->o.no_sound ? NULL : audio_device_open(sound_render, g->snd, SOUND_RATE, sound_channels(g->snd));
    g->snd_output = g->st.audio_output;
    log_info("sound: %s, %d channels", g->audio ? audio_device_name(g->audio) : "off", sound_channels(g->snd));
}

static void apply_volumes(game *g)
{
    /* Muted while the window is in the background, if the player asked. */
    float master = g->st.mute_unfocused && !g_in.focused ? 0.0f : (float)g->st.volume_master / 100.0f;
    sound_set_volumes(g->snd, master, (float)g->st.volume_effects / 100.0f, (float)g->st.volume_ambient / 100.0f,
                      (float)g->st.volume_ui / 100.0f, (float)g->st.volume_body / 100.0f);
}

/* Per-step physics events worth hearing (they are cleared by the next step). */
static void sound_step_events(game *g)
{
    const physics *ph = &g->ph;
    for (int k = 0; k < ph->shatter_count; k++) {
        dvec3 p = dv3(ph->shatter_pos[k].x + 0.5, ph->shatter_pos[k].y + 0.5, ph->shatter_pos[k].z + 0.5);
        sound_play(g->snd, SND_SHATTER, &p, ph->shatter_block[k], 1.0f);
    }
    for (int k = 0; k < ph->splash_count; k++)
        sound_play(g->snd, SND_SPLASH, &ph->splash_pos[k], B_WATER, ph->splash_speed[k] / 10.0f);
    for (int k = 0; k < ph->thud_count; k++)
        sound_play(g->snd, SND_THUD, &ph->thud_pos[k], ph->thud_block[k], ph->thud_speed[k] / 10.0f);
}

static void sound_interact_events(game *g, const interact_out *io)
{
    static const int MAP[] = {
        [IE_DIG] = SND_DIG,          [IE_BREAK] = SND_BREAK,    [IE_PLACE] = SND_PLACE, [IE_FILL] = SND_BUCKET_FILL,
        [IE_POUR] = SND_BUCKET_POUR, [IE_FEED] = SND_FIRE_FEED, [IE_DROP] = SND_DROP};
    for (int i = 0; i < io->ev_count; i++) {
        const interact_event *e = &io->ev[i];
        if (e->kind >= 0 && e->kind <= IE_DROP) sound_play(g->snd, MAP[e->kind], &e->at, e->block, 0.8f);
    }
}

/* The body: footsteps with the stride, landings, swimming, being hurt, the
 * heart when it pounds and laboured breathing. */
static void sound_body(game *g, double dt)
{
    const player *pl = &g->pl;
    const health *h = &g->hl;
    dvec3 feet = pl->pos;
    int step = (int)floorf(g->cam.stride / (float)HM_PI);
    /* A limp body tumbling along the ground takes no steps. */
    if (step != g->last_step && pl->on_ground && !pl->flying && !g->lp.on && g->cam.bob > 0.2f) {
        float pace = (float)hypot(pl->vel.x, pl->vel.z) / (float)SPRINT_SPEED;
        sound_play(g->snd, SND_STEP, &feet, block_under(&g->w, pl), pl->sneaking ? 0.25f : 0.35f + 0.65f * pace);
    }
    g->last_step = step;
    if (g->landing > 2.5f) sound_play(g->snd, SND_LAND, &feet, block_under(&g->w, pl), g->landing / 10.0f);
    g->swim_t -= (float)dt;
    if (pl->submerged > 0.3 && !pl->flying && g_in.keys[SDL_SCANCODE_SPACE] && g->swim_t <= 0.0f) {
        sound_play(g->snd, SND_SWIM, &feet, B_WATER, 0.6f);
        g->swim_t = 0.7f;
    }
    if (h->hurt_flash > g->prev_hurt + 0.1f && !h->dead)
        sound_play(g->snd, SND_HURT, NULL, 0, clampf(h->hurt_flash, 0.2f, 1.0f));
    g->prev_hurt = h->hurt_flash;
    /* The heart is heard when it races, stumbles or labours against low
     * pressure; each sound is one simulated beat. */
    if (h->last_r != g->last_beat) {
        g->last_beat = h->last_r;
        float felt = fmaxf((h->hr - 105.0f) / 60.0f, (95.0f - h->sbp) / 40.0f);
        if (felt > 0.0f && !h->dead) sound_play(g->snd, SND_HEARTBEAT, NULL, 0, clampf(0.25f + felt, 0.0f, 1.0f));
    }
    /* A breath at the start of each breathing cycle when out of breath. */
    int breath_start = h->breath_phase < g->prev_breath;
    g->prev_breath = h->breath_phase;
    float effort = fmaxf(1.0f - health_stamina(h) * 2.5f, (h->rr - 22.0f) / 18.0f);
    if (breath_start && effort > 0.0f && h->breathing && !h->dead && pl->submerged < 0.9)
        sound_play(g->snd, SND_BREATH, NULL, 0, clampf(effort, 0.0f, 1.0f));
}

/* Once a frame: the ears, the ambience and the body's own sounds. */
static void frame_sound(game *g, double dt, const render_view *v)
{
    /* Passing out, the world reaches the ears as through water. */
    sound_listener(g->snd, v->eye, v->yaw, v->pitch,
                   v->underwater || (mode_body(g->pl.mode) && !g->hl.dead && health_get_senses(&g->hl).muffle > 0.5f));
    int on_title = g->backdrop;
    float wind = wind_level(&g->w, &g->pl, v->eye), water = water_level(&g->w, &g->pl, v->eye);
    sound_ambience(g->snd, wind * (on_title ? 0.6f : 1.0f), water);
    dvec3 fires[SOUND_MAX_FIRES] = {0};
    int nf = thermo_fires_near(g->th, &g->w, v->eye, 24.0, fires, SOUND_MAX_FIRES);
    sound_fires(g->snd, fires, nf);
    if (!g->in_menu && !on_title) sound_body(g, dt);
    /* The inventory screen opening and closing. */
    if (g_in.inv_open != g->snd_inv_open) sound_play(g->snd, g_in.inv_open ? SND_UI_OPEN : SND_UI_CLOSE, NULL, 0, 0.6f);
    g->snd_inv_open = g_in.inv_open;
    sound_update(g->snd, (float)dt);
}

/* The body can't hold itself up or look for itself: unresponsive, coming
 * round on the ground, or dead. */
static int body_down(const game *g)
{
    return mode_body(g->pl.mode) && (g->hl.dead || !health_awake(&g->hl) || g->hl.down > 0.0f);
}

/* The view this frame: the player's choice, unless the body is down and
 * the collapse setting takes the camera out of the head. */
static camera_mode view_mode(const game *g)
{
    if (g->cam_mode != CAM_FREE && body_down(g) && g->st.collapse_camera != COLLAPSE_OFF) return CAM_BEHIND;
    return g->cam_mode;
}

/* Drops a stack in front of the player (inventory closed with a stack on
 * the cursor, or thrown out of the window). */

static void offer_gpus(game *g);

static void open_start_screen(game *g)
{
    const options *o = &g->o;
    menu_init(&g->mn);
    offer_gpus(g);
    int skip_title = o->play || o->demo || o->open_panel || o->hurt;
    g_in.screen = skip_title ? SCREEN_NONE : SCREEN_TITLE;
    if (o->screen) {
        if (!strcmp(o->screen, "title")) g_in.screen = SCREEN_TITLE;
        else if (!strcmp(o->screen, "pause")) g_in.screen = SCREEN_PAUSE;
        else if (!strcmp(o->screen, "settings")) g_in.screen = SCREEN_SETTINGS;
        else if (!strcmp(o->screen, "controls")) g_in.screen = SCREEN_CONTROLS;
        else if (!strcmp(o->screen, "debug-health")) g_in.screen = SCREEN_DEBUG_HEALTH;
        else if (!strcmp(o->screen, "worlds")) g_in.screen = SCREEN_WORLDS;
        else if (!strcmp(o->screen, "backups")) g_in.screen = SCREEN_BACKUPS;
        else if (!strcmp(o->screen, "create")) g_in.screen = SCREEN_CREATE_WORLD;
        else if (!strcmp(o->screen, "multiplayer")) g_in.screen = SCREEN_MULTIPLAYER;
        else g_in.screen = SCREEN_NONE;
        g_in.inv_open = !strcmp(o->screen, "inventory");
    }
    if (g_in.screen != SCREEN_NONE) {
        /* Settings and controls return to the pause menu in a world, to
         * the title over the backdrop. */
        if (g_in.screen != SCREEN_TITLE) g->mn.screen = g->backdrop ? SCREEN_TITLE : SCREEN_PAUSE;
        menu_open(&g->mn, g_in.screen);
    }
}

/* Creates the default directories and copies files older builds kept in
 * the working directory there, once. The copies leave the originals alone
 * and never overwrite, so running an old build again still finds its own. */
static void use_xdg_paths(const options *o)
{
    char dir[PATHS_MAX] = {0};
    if (o->config == g_paths.config && g_paths.xdg_config && paths_parent(o->config, dir, sizeof dir) == 0) {
        if (paths_make_dirs(dir) != 0) log_warn("cannot create %s", dir);
        int r = save_copy_file("hemalith.cfg", o->config, SETTINGS_MAX_FILE);
        if (r > 0) log_info("copied ./hemalith.cfg to %s; settings are kept there now", o->config);
        if (r < 0) log_warn("could not copy ./hemalith.cfg to %s", o->config);
    }
    if (o->world_dir == g_paths.world && g_paths.xdg_world && !o->bench) {
        if (paths_make_dirs(o->world_dir) != 0) log_warn("cannot create %s", o->world_dir);
        int n = save_copy_world("world", o->world_dir);
        if (n > 0) log_info("copied %d files from ./world to %s; the world is kept there now", n, o->world_dir);
    }
}

/* Opens the world's database into *db, first bringing in a world older
 * builds kept as files in the same folder, and returns its seed (a new
 * world takes --seed or a random one). Saving is off if that fails. */
static uint32_t choose_seed(options *o, save_db **db)
{
    uint32_t seed = o->have_seed ? o->seed : (uint32_t)time(NULL) * 2654435761u;
    *db = NULL;
    if (!o->world_dir) return seed;
    if (save_ensure_dir(o->world_dir) == 0) *db = save_db_open(o->world_dir);
    if (!*db) {
        log_error("cannot open world '%s'; saving disabled", o->world_dir);
        o->world_dir = NULL;
        return seed;
    }
    /* Starting a new world over an old one that failed to import would
     * hide it for good, so a failed import turns saving off instead. */
    int n = save_db_import(*db, o->world_dir);
    if (n < 0) {
        log_error("could not import the world files in '%s'; saving disabled", o->world_dir);
        save_db_close(*db);
        *db = NULL;
        o->world_dir = NULL;
        return seed;
    }
    if (n > 0) log_info("imported %d world files into %s/world.db; they stay but are no longer read", n, o->world_dir);
    uint32_t saved = 0;
    int got = save_db_get_seed(*db, &saved);
    if (got == 0) {
        if (o->have_seed && saved != o->seed) log_warn("--seed ignored: world '%s' uses seed %u", o->world_dir, saved);
        /* Another generator's terrain would not join this one's without
         * seams, so such a world is left as it is (a world saved before
         * generators were recorded was made by the first). */
        int64_t gen = 1;
        save_db_get_meta(*db, "generator", &gen);
        if (gen != WORLDGEN_VERSION) {
            log_error("world '%s' was made by terrain generator %d, this build has only %d; saving disabled",
                      o->world_dir, (int)gen, WORLDGEN_VERSION);
            save_db_close(*db);
            *db = NULL;
            o->world_dir = NULL;
            return seed;
        }
        /* The world as it was before this session, should it go wrong. */
        backups_take(*db, o->world_dir, (int64_t)time(NULL));
        return saved;
    }
    if (got != -1) {
        /* Storing a new seed would change every column not saved yet. */
        log_error("cannot read world '%s'; saving disabled", o->world_dir);
        save_db_close(*db);
        *db = NULL;
        o->world_dir = NULL;
        return seed;
    }
    if (save_db_set_seed(*db, seed) != 0) log_warn("could not store the world seed");
    save_db_set_meta(*db, "generator", WORLDGEN_VERSION);
    return seed;
}

/* SDL events to the input callbacks above: everything SDL stays on this
 * side, and the game reads plain flags and key states. */
static void pump_events(game *g)
{
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        switch (e.type) {
        case SDL_EVENT_QUIT: /* also Ctrl+C in the terminal: the world is saved on the way out */
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED: g->quit = 1; break;
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP:
            key_cb(g->win, (int)e.key.scancode, (int)e.key.scancode,
                   e.type == SDL_EVENT_KEY_UP ? KEY_RELEASE
                   : e.key.repeat             ? KEY_REPEAT
                                              : KEY_PRESS,
                   (int)e.key.mod);
            break;
        case SDL_EVENT_TEXT_INPUT: {
            const char *t = e.text.text;
            size_t len = SDL_strlen(t);
            while (len > 0) {
                Uint32 cp = SDL_StepUTF8(&t, &len);
                if (!cp) break;
                char_cb(g->win, cp);
            }
            break;
        }
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
            mouse_button_cb(g->win, e.button.button, e.button.down ? KEY_PRESS : KEY_RELEASE, 0);
            break;
        case SDL_EVENT_MOUSE_MOTION:
            cursor_cb(g->win, (double)e.motion.x, (double)e.motion.y, (double)e.motion.xrel, (double)e.motion.yrel);
            break;
        case SDL_EVENT_MOUSE_WHEEL: scroll_cb(g->win, (double)e.wheel.x, (double)e.wheel.y); break;
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: resize_cb(g->win, e.window.data1, e.window.data2); break;
        case SDL_EVENT_WINDOW_FOCUS_GAINED: focus_cb(g->win, 1); break;
        case SDL_EVENT_WINDOW_FOCUS_LOST: focus_cb(g->win, 0); break;
        default: break;
        }
    }
}

static SDL_Window *open_window(const options *o)
{
    SDL_SetAppMetadata("hemalith", NULL, "io.github.vx9k.hemalith");
    if (!SDL_Init(SDL_INIT_VIDEO)) log_fatal("SDL_Init failed: %s", SDL_GetError());
    /* High pixel density: the swapchain gets the display's real pixels on
     * HiDPI screens (macOS, Wayland), sized by SDL_GetWindowSizeInPixels. */
    SDL_Window *win = SDL_CreateWindow("hemalith", o->width, o->height,
                                       SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    /* SDL loads the Vulkan loader here: no window also means no loader or driver. */
    if (!win) log_fatal("could not create a Vulkan window: %s", SDL_GetError());
    /* Text events for the menus' fields and the chat; SDL leaves them off. */
    SDL_StartTextInput(win);
    return win;
}

/* Borderless fullscreen at the desktop's mode on the display the window
 * is on (SDL's default fullscreen mode), so no mode switch flickers the
 * screen; leaving restores the windowed frame. */
static void set_fullscreen(game *g, int on)
{
    if (on == g->fullscreen) return;
    if (!SDL_SetWindowFullscreen(g->win, on != 0)) {
        log_warn("could not %s fullscreen: %s", on ? "enter" : "leave", SDL_GetError());
        return;
    }
    g->fullscreen = on;
    g_in.resized = 1;
}

/* The world, physics, heat, the player and their things. */
/* The menus' world: a fixed seed, place and hour, never saved, so the
 * title looks the same every time and no world of the player's is open
 * (or locked) while they choose, rename or delete one. */
#define BACKDROP_SEED 20231012u

/* Loads a world: the player's in dir (NULL: --no-save, nothing kept), or
 * the menus' backdrop. The renderer and job threads stay up across
 * worlds; everything that belongs to one world is made here and undone by
 * close_world. */
/* A new world starts without the last one's blood. */
static void restart_blood(game *g)
{
    if (!g->blood) return;
    blood_free(g->blood);
    blood_init(g->blood, g->plan.blood_stains, g->seed);
}

static void self_pose(const game *g, avatar_pose *out);
static void self_eyes(const game *g, const avatar_pose *p, float out[3]);

/* This frame's blood from the player's wounds, the arteries surging with
 * the pressure wave in the aorta. It leaves the body as it is drawn:
 * crouched, walking, or lying on the ground once it is down; seen from
 * the eyes, the figure stands with its eyes over the feet. A spectator
 * has no body to bleed. */
static void bleed(game *g, double dt)
{
    blood_source src[BLOOD_SOURCES] = {0};
    const player *pl = &g->pl;
    avatar_pose pose = {0};
    self_pose(g, &pose);
    dvec3 feet = pl->pos;
    if (view_mode(g) == CAM_FIRST && !g->hl.dead) { /* where add_self draws it */
        float to[3] = {0};
        self_eyes(g, &pose, to);
        feet.x += (double)(to[0] - pose.eyes[0]);
        feet.z += (double)(to[2] - pose.eyes[2]);
    }
    int n = mode_hands(pl->mode) ? blood_from_health(&g->hl, &pose, feet, src) : 0;
    blood_bleed(g->blood, 0, src, n, g->hl.cv.wave_ao, g->hl.map, g->hl.sao2, pl->vel, (float)dt);
    /* NPCs bleed the same way, from the figure as it is drawn. */
    _Static_assert(BLOOD_BODIES >= 1 + NPC_MAX, "a blood carry for the player and each NPC");
    for (int i = 0; i < g->npcs.count; i++) {
        const npc *c = &g->npcs.n[i];
        float lie = posture_get_shape(&c->pl.posture).lie;
        avatar_pose_get(&g->npc_anims[i], c->pl.yaw, c->pl.pitch * (1.0f - lie), c->hl->dead, &pose);
        n = blood_from_health(c->hl, &pose, c->pl.pos, src);
        blood_bleed(g->blood, 1 + i, src, n, c->hl->cv.wave_ao, c->hl->map, c->hl->sao2, c->pl.vel, (float)dt);
    }
    blood_step(g->blood, &g->w, (float)dt);
}

static void open_world(game *g, const char *dir, int backdrop)
{
    options *o = &g->o;
    g->backdrop = backdrop;
    g->db = NULL;
    if (backdrop) {
        o->world_dir = NULL;
        g->seed = BACKDROP_SEED;
    } else {
        if (dir && dir != g->world_path) snprintf(g->world_path, sizeof g->world_path, "%s", dir);
        o->world_dir = dir ? g->world_path : NULL;
        g->seed = choose_seed(o, &g->db);
    }
    log_info("%s, seed %u", backdrop ? "menu backdrop" : (o->world_dir ? o->world_dir : "unsaved world"), g->seed);

    world_init(&g->w, g->seed, o->radius, g->js, g->db);
    physics_init(&g->ph, &g->w);
    g->th = thermo_create(g->seed);
    thermo_set_climate(g->th, 1);
    g->hooks = (world_hooks){&g->ph, g->th, &g->w, NULL, 0, g->snd, g->fx};
    g->w.edit_user = &g->hooks;
    g->w.on_block_changed = on_block_changed;
    lamps_init(&g->lamps, thermo_glow, g->th);
    g->w.glow = lamps_glow;
    g->w.glow_user = &g->lamps;
    g->w.on_column_unload = on_column_unload;
    g->sc = (save_ctx){&g->w, &g->ph, &g->pl, &g->inv, &g->hl, g->th, g->db, &g->mp, &g->npcs};
    log_set_fatal_hook(save_on_fatal, &g->sc);
    renderer_bind_world(g->rd, &g->w);

    if (o->have_spawn && !backdrop) {
        g->sx = o->spawn_x + 0.5;
        g->sz = o->spawn_z + 0.5;
    } else {
        find_spawn(g->seed, &g->sx, &g->sz);
    }
    world_load_blocking(&g->w, g->sx, g->sz, 1);
    player_spawn(&g->pl, &g->w, g->sx, g->sz);
    if (o->have_look && !backdrop) {
        g->pl.yaw = o->look_yaw * (float)(HM_PI / 180.0);
        g->pl.pitch = clampf(o->look_pitch, -89.0f, 89.0f) * (float)(HM_PI / 180.0);
    }
    inv_starting_kit(&g->inv);
    /* A fresh body, which a saved one replaces. */
    health_init_varied(&g->hl, g->seed ^ 0x9E3779B9u);
    health_settle(&g->hl);
    int loaded = !o->have_spawn && !o->demo ? load_player(g->db, &g->pl, &g->inv, &g->hl) : 0;
    if (!backdrop && !o->demo && g->db && world_state_load(g->db, g->th) < 0)
        log_warn("the world's saved state is corrupt; the clock starts again");
    if (backdrop) thermo_set_day_time(g->th, THERMO_DAY_START);
    if (loaded < 0) {
        /* Playing on is fine; saving would write a fresh player over it. */
        log_error("cannot read the saved player in '%s'; saving disabled", o->world_dir);
        g->w.db = NULL;
        g->sc.db = NULL;
    }
    if (loaded > 0) {
        world_load_blocking(&g->w, g->pl.pos.x, g->pl.pos.z, 1);
        log_info("player restored from %s/world.db", o->world_dir);
    }
    g->rules = backdrop ? rules_new(MODE_SURVIVAL, 0) : rules_load(g->db);
    if (o->mode && !backdrop) g->rules = rules_new(o->mode - 1, 1);
    gamemode_apply(&g->pl, g->rules.mode);
    /* Only now: a save before this point would write the fresh player
     * over the saved one. */
    g->w.save_user = &g->sc;
    g->w.on_save = save_player;
    if (o->give && !backdrop) give_items(&g->inv, o->give);
    if (o->have_time && !backdrop) thermo_set_day_time(g->th, o->time_of_day);
    log_info("spawn at %.1f %.1f %.1f with %d worker threads", g->pl.pos.x, g->pl.pos.y, g->pl.pos.z,
             jobs_worker_count(g->js));

    impair_init(&g->imp, g->seed);
    if (o->hurt && !backdrop) apply_hurt(&g->hl, o->hurt);

    fx_init(g->fx, g->seed);
    restart_blood(g);
    mobs_init(&g->mobs, g->seed ^ 0x5EEDB0A5u);
    if (o->mobs && !backdrop) place_mobs(&g->mobs, &g->w, &g->pl, o->mobs);
    npcs_init(&g->npcs, g->seed ^ 0x4E9C5EEDu);
    if (!backdrop && !o->demo && g->db && npcs_load(&g->npcs, g->db) < 0) log_warn("could not read the saved NPCs");
    if (o->npcs && !backdrop) place_npcs(&g->npcs, &g->w, &g->pl, o->npcs);
    if (o->figures && !backdrop) g->nfigs = place_figures(g->figs, &g->pl, o->figures);
    combat_init(&g->cb, g->seed ^ 0xC0BA7u);
    /* Fitting the muscles takes tens of ms: here, not at the first blow. */
    if (!backdrop) muscle_fit(0);
    recoil_init(&g->rc, g->seed ^ 0x2EC011u);
    g->bolt_t = 1.0f;
    g->cb.th = g->th;
    interact_init(&g->ia, g->seed ^ 0xA5A5u);
    viewmodel_init(&g->vm);
    camera_init(&g->cam);
    g->death_rng = g->seed;
    g->hs.alert_count = 0;
    if (g->db) save_db_set_meta(g->db, "last_played", (int64_t)time(NULL));
    /* The name goes out to Discord, and world files are shared: only a
     * valid one is used. */
    g->world_name[0] = '\0';
    char name[SAVE_NAME_MAX + 1] = {0};
    long len = g->db ? save_db_get_text(g->db, "name", name, sizeof name) : -1;
    if (len > 0 && save_name_valid(name, (size_t)len)) memcpy(g->world_name, name, (size_t)len + 1);
    g->play_start = (int64_t)time(NULL);
}

/* Saves the world being played (the backdrop has nothing to save) and
 * frees everything open_world made. */
static void close_world(game *g)
{
    if (g->client) g->w.on_save = NULL; /* a client's world was never saved here */
    log_set_fatal_hook(NULL, NULL);
    physics_settle_bodies(&g->ph, NULL);
    world_save_now(&g->w); /* a host's joined players too: before the session ends */
    /* Leaving ends the session: a host's players are told. */
    mp_destroy(g->mp);
    g->mp = NULL;
    g->hooks.mp = NULL;
    g_in.mp_active = g_in.chat_open = 0;
    g->client = 0;
    world_destroy(&g->w); /* waits for the jobs and hands the meshes back to the renderer */
    npcs_free(&g->npcs);
    limp_free(&g->lp);
    save_db_close(g->db);
    g->db = NULL;
    physics_destroy(&g->ph);
    thermo_destroy(g->th);
    g->th = NULL;
    g->cb.th = NULL;
}

/* ---------------------------------------------------------- multiplayer */

/* Next to the settings file: this player's identity key and the keys of
 * hosts joined before. */
static void key_path(const game *g, const char *file, char *out, size_t cap)
{
    char dir[PATHS_MAX] = {0};
    if (paths_parent(g->o.config, dir, sizeof dir) != 0) snprintf(dir, sizeof dir, ".");
    snprintf(out, cap, "%s/%s", dir, file);
}

static void my_identity(const game *g, nc_keypair *id, char *name, size_t cap)
{
    char path[PATHS_MAX + 32] = {0};
    key_path(g, "identity.key", path, sizeof path);
    nc_init();
    netkeys_identity(path, id);
    if (g->o.name) {
        snprintf(name, cap, "%s", g->o.name);
    } else {
        char hex[2 * NC_KEY_BYTES + 1] = {0};
        nc_key_hex(id->pk, hex);
        snprintf(name, cap, "Player-%.4s", hex);
    }
}

static mp_world mp_ctx(game *g)
{
    static char known[PATHS_MAX + 32];
    key_path(g, "known_players", known, sizeof known);
    return (mp_world){&g->w,   &g->ph, g->th,    g->fx,  &g->pl, &g->hl,  &g->inv,
                      g->seed, known,  &g->mobs, &g->cb, g->db,  &g->npcs};
}

/* Opens the world being played to other players. */
static void start_host(game *g)
{
    nc_keypair id = {0};
    char name[NET_NAME_MAX + 1] = {0};
    my_identity(g, &id, name, sizeof name);
    net *n = net_host(&id, name, (uint16_t)g->o.port);
    nc_wipe(&id, sizeof id);
    if (!n) {
        snprintf(g->hs.msg, sizeof g->hs.msg, "Could not host (port in use?)");
        g->hs.msg_age = 0.0f;
        return;
    }
    if (g->o.client_server) net_no_mesh(n);
    net_stun(n);
    net_upnp(n);
    mp_world ctx = mp_ctx(g);
    g->mp = mp_create(n, &ctx);
    g->hooks.mp = g->mp;
    g_in.mp_active = 1;
}

/* Someone else's world: empty until the host sends it, never saved. */
static void open_remote_world(game *g, uint32_t seed)
{
    options *o = &g->o;
    g->backdrop = 0;
    g->db = NULL;
    o->world_dir = NULL;
    g->seed = seed;
    world_init(&g->w, seed, o->radius, g->js, NULL);
    physics_init(&g->ph, &g->w);
    g->th = thermo_create(seed);
    thermo_set_climate(g->th, 1);
    g->hooks = (world_hooks){&g->ph, g->th, &g->w, g->mp, 1, g->snd, g->fx};
    g->w.edit_user = &g->hooks;
    g->w.on_block_changed = on_block_changed;
    lamps_init(&g->lamps, thermo_glow, g->th);
    g->w.glow = lamps_glow;
    g->w.glow_user = &g->lamps;
    g->sc = (save_ctx){&g->w, &g->ph, &g->pl, &g->inv, &g->hl, g->th, NULL, &g->mp, NULL};
    npcs_init(&g->npcs, seed); /* the host's are drawn from what it sends */
    renderer_bind_world(g->rd, &g->w);
    memset(&g->pl, 0, sizeof g->pl);
    inv_init(&g->inv);
    health_init(&g->hl, seed);
    fx_init(g->fx, seed);
    restart_blood(g);
    interact_init(&g->ia, seed);
    viewmodel_init(&g->vm);
    camera_init(&g->cam);
    g->hs.alert_count = 0;
    g->world_name[0] = '\0';
    g->play_start = (int64_t)time(NULL);
    g->client = 1;
}

/* Streams the world around this player and, on a host, around every
 * joined player too. */
static void stream_world(game *g)
{
    int at[WORLD_ANCHORS][2] = {{0}};
    int n = g->mp && mp_is_host(g->mp) ? mp_anchors(g->mp, at, WORLD_ANCHORS) : 0;
    world_set_anchors(&g->w, &at[0][0], n, MP_ANCHOR_RADIUS);
    world_update(&g->w, g->pl.pos.x, g->pl.pos.y + PLAYER_EYE, g->pl.pos.z);
}

/* Polls the session until done() holds, it ends, the time runs out or the
 * window closes; the window stays responsive meanwhile. */
static int wait_session(game *g, int (*done)(const game *g), double seconds)
{
    double end = clock_s() + seconds;
    while (!mp_ended(g->mp, NULL) && !g->quit && clock_s() < end) {
        pump_events(g);
        double now = clock_s();
        mp_poll(g->mp, now);
        if (done(g)) return 1;
        if (g->w.grid) {
            world_update(&g->w, g->pl.pos.x, g->pl.pos.y + PLAYER_EYE, g->pl.pos.z);
            jobs_poll(g->js, MESH_UPLOADS_PER_FRAME);
        }
        mp_flush(g->mp, now);
        os_sleep(0.005);
    }
    return 0;
}

static int welcomed(const game *g)
{
    uint32_t seed = 0;
    return mp_welcome(g->mp, &seed);
}

static int ready(const game *g) { return mp_ready(g->mp); }

/* --join: the host's world replaces the one loaded at start. On failure
 * the menus come back, saying why. */
static void start_join(game *g, const char *where)
{
    char addr[200] = {0}, host_id[NETKEYS_HOST_MAX + 1] = {0};
    snprintf(addr, sizeof addr, "%s", where);
    long long port = NET_PORT;
    char *colon = strrchr(addr, ':');
    if (colon && parse_int(colon + 1, 1, 65535, &port)) *colon = '\0';
    snprintf(host_id, sizeof host_id, "%s:%lld", addr, port);
    char known[PATHS_MAX + 32] = {0};
    key_path(g, "known_hosts", known, sizeof known);
    uint8_t pinned[NC_KEY_BYTES] = {0};
    int have_pin = netkeys_known(known, host_id, pinned);
    if (have_pin < 0) {
        /* Joining without checking would quietly drop the protection. */
        snprintf(g->note, sizeof g->note, "Cannot read %s; not joining without checking the host's key", known);
        log_error("%s", g->note);
        return;
    }

    nc_keypair id = {0};
    char name[NET_NAME_MAX + 1] = {0};
    my_identity(g, &id, name, sizeof name);
    net *n = net_join(&id, name, addr, (uint16_t)port, 0, have_pin ? pinned : NULL);
    nc_wipe(&id, sizeof id);
    if (!n) {
        snprintf(g->note, sizeof g->note, "Cannot reach %s", host_id);
        return;
    }
    close_world(g);
    net_stun(n);
    mp_world ctx = mp_ctx(g);
    g->mp = mp_create(n, &ctx);
    log_info("joining %s as %s (if the host is behind a router, they type /punch with the address shown below)",
             host_id, name);
    uint32_t seed = 0;
    if (wait_session(g, welcomed, 65.0) && mp_welcome(g->mp, &seed)) {
        open_remote_world(g, seed);
        ctx = mp_ctx(g);
        mp_attach(g->mp, &ctx);
        if (wait_session(g, ready, 15.0)) {
            /* First visit: remember the host's key, so an impostor at
             * this address is caught next time. */
            const uint8_t *key = net_host_key(n);
            if (!have_pin && key && netkeys_pin(known, host_id, key) == 0)
                log_info("pinned the identity key of %s", host_id);
            g_in.mp_active = 1;
            g_in.screen = SCREEN_NONE;
            return;
        }
    }
    const char *why = "the host did not answer";
    mp_ended(g->mp, &why);
    snprintf(g->note, sizeof g->note, "Could not join %s: %s", host_id, why);
    log_error("%s", g->note);
    if (g->w.grid) {
        close_world(g);
    } else {
        mp_destroy(g->mp);
        g->mp = NULL;
        g->client = 0;
    }
    open_world(g, NULL, 1);
    g_in.screen = SCREEN_TITLE;
}

/* The settings' GPU choices: the renderer's names, so again after each
 * switch, and after the menu is reset. */
static void offer_gpus(game *g)
{
    int ids[MENU_GPUS] = {0};
    g->mn.gpu_count = renderer_gpus(g->rd, g->mn.gpu_names, ids, MENU_GPUS);
    for (int i = 0; i < g->mn.gpu_count; i++) g->mn.gpu_values[i] = ids[i] + 1;
}

/* Starts the renderer on the GPU --gpu names, else the settings' (0 there
 * is the fastest), and offers the GPUs it found in the settings. */
static void start_renderer(game *g)
{
    const options *o = &g->o;
    render_opts ro = {.vsync = o->vsync,
                      .validate = o->validate,
                      .render_radius = o->radius,
                      .gpu_index = o->gpu >= 0 ? o->gpu : g->st.gpu - 1,
                      .pool_mb = o->pool_mb,
                      .screenshots = o->screenshot != NULL,
                      .filtering = g->st.filtering,
                      .smooth_light = g->st.smooth_light,
                      .bloom = g->st.bloom,
                      .shadows = g->st.shadows,
                      .pipeline_cache = g_paths.pipelines};
    g->rd = renderer_create(g->win, &ro);
    offer_gpus(g);
}

/* Moves to the GPU the settings now name, between frames: the world hands
 * its meshes back to the old renderer, and meshes them again for the new
 * one, which gets the same window. */
static void switch_gpu(game *g)
{
    g->gpu_switch = 0;
    double t0 = clock_s();
    if (g->w.grid) world_release_meshes(&g->w);
    renderer_destroy(g->rd);
    start_renderer(g);
    if (g->w.grid) renderer_bind_world(g->rd, &g->w);
    log_info("switched GPU in %.0f ms", (clock_s() - t0) * 1000.0);
}

/* What lives across worlds: the job threads and the renderer. */
static void game_init_world(game *g)
{
    const options *o = &g->o;
    int workers = o->threads >= 0 ? o->threads : g->plan.workers;
    g->js = jobs_create(workers);
    start_renderer(g);
}

/* Whether the game starts in a world rather than over the backdrop: asked
 * to play, to show something only a world has, or given one by name. */
static int starts_in_world(const options *o)
{
    if (o->play || o->demo || o->open_panel || o->hurt || o->world_given) return 1;
    return o->screen && (!strcmp(o->screen, "game") || !strcmp(o->screen, "pause") || !strcmp(o->screen, "inventory") ||
                         !strcmp(o->screen, "debug-health"));
}

static void refresh_worlds(game *g);

static void refresh_backups(game *g, const world_entry *sel);

/* The posture each --pose starts in (OPTION_POSE_*; crouch is a held key). */
static const int POSE_OPTION[] = {POSTURE_STAND,      POSTURE_STAND,     POSTURE_STAND, POSTURE_SIT,   POSTURE_LIE_BACK,
                                  POSTURE_LIE_SIDE_L, POSTURE_LIE_FRONT, POSTURE_KNEEL, POSTURE_CRAWL, POSTURE_PRONE};

static void game_init(game *g)
{
    g->win = open_window(&g->o);
    g_in.focused = (SDL_GetWindowFlags(g->win) & SDL_WINDOW_INPUT_FOCUS) != 0;
    game_init_world(g);

    char mi[48] = {0};
    mem_version_string(mi, sizeof mi);
    int sv = SDL_GetVersion(); /* the library run with, which can be newer than the headers */
    /* The Vulkan version and features get their own lines in F3. */
    snprintf(g->versions, sizeof g->versions, "%s  SDL %d.%d.%d", mi, SDL_VERSIONNUM_MAJOR(sv),
             SDL_VERSIONNUM_MINOR(sv), SDL_VERSIONNUM_MICRO(sv));

    g->fx = mem_alloc(sizeof *g->fx);
    g->blood = mem_alloc(sizeof *g->blood);
    blood_init(g->blood, g->plan.blood_stains, g->seed);
    invui_init(&g->iu);
    g->ents = mem_alloc(sizeof(entity_instance) * RENDER_MAX_ENTS);
    g->world_list = mem_alloc(sizeof(world_entry) * WORLDS_MAX);
    g->world_rows = mem_alloc(sizeof(menu_world) * WORLDS_MAX);
    if (paths_parent(g_paths.world, g->worlds_root, sizeof g->worlds_root) != 0)
        snprintf(g->worlds_root, sizeof g->worlds_root, "worlds");
    if (starts_in_world(&g->o)) open_world(g, g->o.world_dir, 0);
    else open_world(g, NULL, 1);
    sound_config sc = {SOUND_RATE, g->st.audio_output, g->plan.audio_order, g->plan.audio_voices};
    g->snd = sound_create(g->seed, &sc);
    apply_volumes(g);
    open_audio(g);

    g_in.treat = -1;
    g_in.vest_key = -1;
    g_in.slot = -1;
    g_in.panel = g->o.open_panel;
    g_in.debug = g->o.debug;
    g_in.muscle_view = g->o.muscles ? MV_STRENGTH : MV_OFF;
    g->cam_mode = g->o.camera ? (camera_mode)(g->o.camera - 1) : CAM_FIRST;
    g->want_pose = POSE_OPTION[g->o.pose < 0 || g->o.pose > OPTION_POSE_PRONE ? 0 : g->o.pose];
    open_start_screen(g);
    refresh_worlds(g); /* --screen worlds opens the list without asking for it */
    if (g->mn.screen == SCREEN_BACKUPS) refresh_backups(g, g->world_count ? &g->world_list[0] : NULL);
    if (g->o.join) start_join(g, g->o.join);
    else if (g->o.host && !g->backdrop) start_host(g);
    snprintf(g->mn.footer, sizeof g->mn.footer, "%s", g->versions);
}

#ifndef HM_DISCORD_APP_ID
#define HM_DISCORD_APP_ID "" /* CMake sets it from -DHM_DISCORD_APP_ID */
#endif

/* Starts or stops the Discord status to match the setting. Builds without
 * an application ID never connect. */
static void apply_discord(game *g)
{
    if (g->st.discord && !g->dc) g->dc = discord_create(HM_DISCORD_APP_ID);
    else if (!g->st.discord && g->dc) {
        discord_destroy(g->dc);
        g->dc = NULL;
    }
}

/* What the status shows: the menus, or how the body is doing in which
 * world, with the time since it was opened. Sent only when it changes,
 * and discord.c limits how often. */
static void update_discord(game *g)
{
    if (!g->dc) return;
    if (g->backdrop) {
        discord_set(g->dc, "In the menus", NULL, g->session_start);
        return;
    }
    char cond[128] = {0}, where[64] = {0};
    hud_condition(&g->hl, cond, sizeof cond);
    if (g->world_name[0]) snprintf(where, sizeof where, "In %s", g->world_name);
    discord_set(g->dc, cond, where[0] ? where : NULL, g->play_start);
}

/* Menus, focus, the inventory screen opening and closing, and what that
 * freezes. */
/* A line for the HUD, shown for a few seconds. */
static void notice(game *g, const char *text)
{
    snprintf(g->hs.msg, sizeof g->hs.msg, "%s", text);
    g->hs.msg_age = 0.0f;
}

/* "/npc [injuries]": an NPC where the crosshair points (up to 32 m away,
 * else 4 m ahead), well or with the injuries --hurt takes, comma
 * separated. "/npc clear" takes them all away. */
static void npc_command(game *g, const char *args)
{
    if (g->client) {
        notice(g, "Only the host can place NPCs");
        return;
    }
    if (!strcmp(args, "clear")) {
        while (g->npcs.count) npcs_remove(&g->npcs, g->npcs.count - 1);
        notice(g, "NPCs cleared");
        return;
    }
    char buf[NET_CHAT_MAX + 1] = {0}, *save = NULL;
    snprintf(buf, sizeof buf, "%s", args);
    for (const char *t = strtok_r(buf, ",", &save); t; t = strtok_r(NULL, ",", &save))
        if (strcmp(t, "well") != 0 && strcmp(t, "vest") != 0 && strcmp(t, "cpr") != 0 && health_debug_find(t) < 0) {
            char line[96] = {0};
            snprintf(line, sizeof line, "No injury called '%.40s' (see hemalith --list)", t);
            notice(g, line);
            return;
        }
    ray_hit hit = physics_raycast(&g->w, g->eye, g->look, 32.0);
    int i = -1;
    if (hit.hit) {
        double x = hit.block.x + 0.5, z = hit.block.z + 0.5;
        i = npcs_add(&g->npcs, &g->w, x, z, (float)atan2(g->pl.pos.x - x, -(g->pl.pos.z - z)));
        if (i >= 0 && *args) apply_hurt(g->npcs.n[i].hl, args);
    } else {
        i = place_npc(&g->npcs, &g->w, &g->pl, 0.0, args);
    }
    notice(g, i < 0 ? "No room for another NPC (8 at most)" : "NPC placed");
}

/* A command typed on the chat line; 0 if it isn't one of the game's. */
static int game_command(game *g, const char *text)
{
    if (strncmp(text, "/npc", 4) != 0 || (text[4] != '\0' && text[4] != ' ')) return 0;
    npc_command(g, text[4] ? text + 5 : "");
    return 1;
}

static void frame_menus(game *g, double dt)
{
    if (g_in.lost_focus) {
        if (g_in.screen == SCREEN_NONE && !g->o.frames) {
            g_in.screen = SCREEN_PAUSE;
            g_in.inv_open = 0; /* closes below, returning any stack on the cursor */
        }
        g_in.lost_focus = 0;
    }
    if (g_in.screen != SCREEN_NONE && g->mn.screen != g_in.screen) menu_open(&g->mn, g_in.screen);
    g->in_menu = g_in.screen != SCREEN_NONE;
    set_captured(g->win, !g->in_menu && g_in.captured);
    if (g->in_menu && !g->mp) {
        g->acc = 0.0; /* the simulation stands still */
        memset(g_in.keys, 0, sizeof g_in.keys); /* no keys stuck down on return */
        g_in.click_break = g_in.click_place = g_in.click_pick = 0;
        g_in.attack = g_in.aim_down = 0;
    } else {
        /* Other players keep playing behind the menus. */
        if (g->in_menu) {
            memset(g_in.keys, 0, sizeof g_in.keys);
            g_in.click_break = g_in.click_place = g_in.click_pick = 0;
            g_in.attack = g_in.aim_down = 0;
        }
        g->acc += dt;
    }
    /* A stopped heart is the whole game while it lasts: no inventory and
     * no hotbar, only the vest and the compressor (health_treat). */
    const int arrest = mode_body(g->pl.mode) && health_heart_stopped(&g->hl);
    if (arrest) {
        g_in.inv_open = 0;
        g_in.slot = -1;
        if (!g_in.panel) g_in.scroll = 0;
    }
    /* The inventory screen frees the cursor; closing it takes it back. */
    if (g_in.inv_open && !g->inv_was_open) {
        set_captured(g->win, 0);
        g->iu.open_t = 0.0f;
    } else if (!g_in.inv_open && g->inv_was_open) {
        if (g->client) {
            inv_return_cursor(&g->inv);
            mp_client_op(g->mp, (mp_op){MP_OP_RETURN_CURSOR, 0, 0, 0});
        } else {
            survival_toss(&g->ph, &g->inv, &g->pl, inv_return_cursor(&g->inv));
        }
        if (!g->in_menu) set_captured(g->win, 1);
    }
    g->inv_was_open = g_in.inv_open;
    /* Out cold the panel is not drawn (only the vest's screen is), so it
     * can't stay open and hold a cursor with nothing to point at. */
    if (!health_awake(&g->hl) && !g->hl.dead) g_in.panel = 0;
    /* The health panel takes the mouse too. */
    if (g_in.panel && !g->panel_was_open) set_captured(g->win, 0);
    else if (!g_in.panel && g->panel_was_open && !g_in.inv_open && !g->in_menu) set_captured(g->win, 1);
    g->panel_was_open = g_in.panel;
    if (g->hl.dead) g_in.inv_open = 0;
    /* The panel, death and unconsciousness freeze the player's input, and
     * so does coming round on the ground after a faint. */
    g->frozen = g->in_menu || g_in.panel || g_in.inv_open || g_in.chat_open || g->hl.dead || !health_awake(&g->hl) ||
                g->hl.down > 0.0f;
    /* A dying player may give up rather than wait for help that may not
     * come: Space held for HEALTH_GIVE_UP_S. Letting go starts it over. */
    int dying = mode_body(g->pl.mode) && health_dying(&g->hl) && !g->in_menu && !g_in.chat_open;
    g->give_up_t = dying && g_in.keys[SDL_SCANCODE_SPACE] ? g->give_up_t + (float)dt : 0.0f;
    if (g->give_up_t >= HEALTH_GIVE_UP_S) {
        g_in.give_up = 1;
        g->give_up_t = 0.0f;
    }
    g->hs.dying = dying;
    g->hs.give_up = g->give_up_t;
    /* The vest's keys outside the panel; out cold, health_treat holds them
     * for as long as the starving brain takes. */
    if (g_in.vest_key >= 0 && health_quick_key(&g->hl, g_in.vest_key) && !g->in_menu && !g_in.chat_open)
        g_in.treat = g_in.vest_key;
    g_in.vest_key = -1;
    /* Looking around a collapsed body: the mouse turns the camera, not the
     * body, which can't move. */
    if (body_down(g) && g->st.collapse_camera == COLLAPSE_LOOK && !g->in_menu && !g_in.panel) {
        float sens = 0.0022f * (float)g->st.sensitivity / 100.0f;
        g->orbit_yaw += (float)g_in.mouse_dx * sens;
        g->orbit_pitch = clampf(g->orbit_pitch - (float)g_in.mouse_dy * sens, -0.7f, 1.4f);
    } else if (!body_down(g)) {
        g->orbit_yaw = g->orbit_pitch = g->down_turn = 0.0f;
    }
    if (g->frozen) g_in.mouse_dx = g_in.mouse_dy = 0;
}

#define AIM_S 0.2f    /* s to raise the rifle to the eye */
#define AIM_ZOOM 1.25f /* the view's magnification down the sights */

/* The view's scale at aim (0..1): narrows to 1 / AIM_ZOOM, eased. */
static float aim_zoom(float aim) { return 1.0f - (1.0f - 1.0f / AIM_ZOOM) * ease_in_out(clampf(aim, 0.0f, 1.0f)); }

static int held_gun(game *g)
{
    const item_stack *held = inv_held(&g->inv);
    return held->count && held->id == I_RIFLE;
}

/* Looking, the hotbar and the movement keys. */
static player_input frame_input(game *g, double now, double dt)
{
    const settings *st = &g->st;
    player *pl = &g->pl;
    /* Aiming narrows the view, and the mouse slows with it so a sight
     * picture moves as far on screen per hand movement. */
    const float sens = 0.0022f * (float)st->sensitivity / 100.0f * aim_zoom(g->aim);
    g->look_dx = (float)g_in.mouse_dx * sens;
    g->look_dy = (float)g_in.mouse_dy * sens;
    g_in.mouse_dx = g_in.mouse_dy = 0;
    if (g_in.scroll != 0) {
        if (g_in.inv_open) {
            g->inv_wheel += (float)g_in.scroll; /* scrolls the recipe list */
        } else if (!g->in_menu && !g_in.panel) {
            int s = g->inv.selected - (g_in.scroll > 0 ? 1 : -1);
            g->inv.selected = (s % INV_HOTBAR + INV_HOTBAR) % INV_HOTBAR;
        }
        g_in.scroll = 0;
    }
    if (g_in.slot >= 0 && g_in.slot < INV_HOTBAR) g->inv.selected = g_in.slot;
    g_in.slot = -1;
    if (g_in.cycle_camera) {
        g->cam_mode = camera_next(g->cam_mode, g_in.debug);
        g->free_set = 0;
        g_in.cycle_camera = 0;
    }
    if (g_in.swap_shoulder) {
        /* Only in the view it moves, so a stray V elsewhere changes nothing. */
        if (g->cam_mode == CAM_BEHIND) {
            g->st.camera_side = camera_side_next(g->st.camera_side);
            g->settings_dirty = 1;
        }
        g_in.swap_shoulder = 0;
    }
    if (g->cam_mode == CAM_FREE && !g->free_set) {
        vec3 back = look_dir(pl->yaw, pl->pitch); /* starts 3 m behind the head, the body in view */
        g->free_at = dv3(pl->pos.x - (double)back.x * 3.0, pl->pos.y + PLAYER_EYE - (double)back.y * 3.0,
                         pl->pos.z - (double)back.z * 3.0);
        g->free_yaw = pl->yaw;
        g->free_pitch = pl->pitch;
        g->free_set = 1;
    }
    if (g_in.toggle_fly) {
        gamemode_toggle_fly(pl);
        g_in.toggle_fly = 0;
    }

    /* C sits down or gets up, X goes a step further down (onto the knees,
     * the hands, the forearms and flat on the front, or from sitting onto
     * the back), Space a step back up the quickest way, and Alt with A or
     * D rolls over while lying. Nobody sits or lies in the air, in the
     * water or in flight. */
    static const int STEP_DOWN[POSTURE_KINDS] = {
        [POSTURE_STAND] = POSTURE_KNEEL,           [POSTURE_SIT] = POSTURE_LIE_BACK,
        [POSTURE_LIE_BACK] = POSTURE_LIE_BACK,     [POSTURE_LIE_SIDE_L] = POSTURE_LIE_SIDE_L,
        [POSTURE_LIE_SIDE_R] = POSTURE_LIE_SIDE_R, [POSTURE_LIE_FRONT] = POSTURE_LIE_FRONT,
        [POSTURE_KNEEL] = POSTURE_CRAWL,           [POSTURE_CRAWL] = POSTURE_PRONE,
        [POSTURE_PRONE] = POSTURE_LIE_FRONT,       [POSTURE_SIT_EDGE] = POSTURE_SIT_EDGE,
    };
    const int at = pl->posture.kind;
    if (g_in.toggle_sit) g->want_pose = g->want_pose == POSTURE_STAND ? POSTURE_SIT : POSTURE_STAND;
    if (g_in.step_down && at >= 0 && at < POSTURE_KINDS) g->want_pose = STEP_DOWN[at];
    if (g_in.roll && posture_lying(at)) g->want_pose = posture_roll(at, g_in.roll);
    if (at != POSTURE_STAND && posture_settled(&pl->posture) && g_in.keys[SDL_SCANCODE_SPACE] && !g->frozen)
        g->want_pose = posture_next(at, POSTURE_STAND);
    g_in.toggle_sit = g_in.step_down = g_in.roll = 0;
    if (pl->flying || pl->submerged > 0.3 || !mode_body(pl->mode)) g->want_pose = POSTURE_STAND;

    player_input in = {0};
    in.pose = g->want_pose;
    in.forward = (float)(g_in.keys[SDL_SCANCODE_W] - g_in.keys[SDL_SCANCODE_S]);
    in.right = (float)(g_in.keys[SDL_SCANCODE_D] - g_in.keys[SDL_SCANCODE_A]);
    in.jump = g_in.keys[SDL_SCANCODE_SPACE];
    in.descend = g_in.keys[SDL_SCANCODE_LSHIFT];
    in.sneak = g_in.keys[SDL_SCANCODE_LSHIFT] || g->o.pose == OPTION_POSE_CROUCH;
    g_in.sprint_toggle = st->sprint_toggle;
    if (!g_in.keys[SDL_SCANCODE_W]) g_in.sprint_tap = 0;
    if (!st->sprint_toggle) g_in.sprint_latch = 0;
    in.sprint = (st->sprint_toggle ? g_in.sprint_latch : g_in.keys[SDL_SCANCODE_LCTRL]) || g_in.sprint_tap;
    if (g->frozen) memset(&in, 0, sizeof in);
    in.pose = g->want_pose; /* a frozen body or a free camera leaves it where it is */
    if (g->cam_mode == CAM_FREE && !g->frozen) {
        /* The free camera takes the keys and the mouse; the body stands. */
        float up = (float)(g_in.keys[SDL_SCANCODE_SPACE] - g_in.keys[SDL_SCANCODE_LSHIFT]);
        g->free_at = camera_fly(g->free_at, g->free_yaw, g->free_pitch, in.forward, in.right, up,
                                in.sprint ? 24.0f : 8.0f, (float)dt);
        g->free_yaw = fmodf(g->free_yaw + g->look_dx, (float)(2 * HM_PI));
        g->free_pitch = clampf(g->free_pitch - g->look_dy * (st->invert_y ? -1.0f : 1.0f), -1.55f, 1.55f);
        g->look_dx = g->look_dy = 0.0f;
        memset(&in, 0, sizeof in);
        in.pose = g->want_pose;
        g_in.click_break = g_in.click_place = 0;
    }
    /* A clouded mind acts on the player's hands late and not always: the
     * look, the keys and the clicks all pass through it together. */
    if (mode_body(pl->mode) && !g->in_menu) {
        const health_senses hs = health_get_senses(&g->hl);
        impair_frame f = {.move = in,
                          .look_dx = g->look_dx,
                          .look_dy = g->look_dy,
                          .click_break = g_in.click_break,
                          .click_place = g_in.click_place};
        f = impair_step(&g->imp, &f, hs.lag, hs.drop, hs.stumble, now, (float)dt);
        in = f.move;
        g->look_dx = f.look_dx;
        g->look_dy = f.look_dy;
        g_in.click_break = f.click_break > 0;
        g_in.click_place = f.click_place > 0;
    }
    pl->yaw += g->look_dx;
    pl->pitch -= g->look_dy * (st->invert_y ? -1.0f : 1.0f);
    pl->pitch = clampf(pl->pitch, -1.55f, 1.55f);
    pl->yaw = fmodf(pl->yaw, (float)(2 * HM_PI));
    return in;
}

/* Fixed 60 Hz steps: physics, what it did to the body, and the body. */
static void frame_simulate(game *g, const player_input *raw, double dt)
{
    g->ph.contact[0].magnet = !g->hl.dead && !g->in_menu;
    int steps = 0;
    float landing = 0.0f; /* hardest landing this frame, for the camera */
    double t0 = clock_s();
    if (g->client) {
        /* The host simulates; this side predicts its own movement. */
        while (g->acc >= PHYS_DT && steps < MAX_STEPS_PER_FRAME) {
            mp_client_step(g->mp, raw, g_in.attack && !g->frozen, g->aim > 0.5f);
            if ((float)g->pl.fall_speed > landing) landing = (float)g->pl.fall_speed;
            g->acc -= PHYS_DT;
            steps++;
        }
        if (steps == MAX_STEPS_PER_FRAME) g->acc = 0.0;
        g->landing = landing;
        fx_step(g->fx, &g->w, dt);
        bleed(g, dt);
        g->phys_ms = anim_approach(g->phys_ms, (float)((clock_s() - t0) * 1000.0), 5.0f, (float)dt);
        g->pose = camera_update(&g->cam, &g->pl, landing, g->hl.hurt_flash, g->st.view_bob, g->st.fov_effects,
                                g->in_menu ? 0.0f : (float)dt);
        return;
    }
    player_input lim = *raw;
    survival_limit_input(&g->hl, &g->pl, &lim);
    const player_input *in = &lim;
    while (g->acc >= PHYS_DT && steps < MAX_STEPS_PER_FRAME) {
        /* Knocked out or dead, the ragdoll carries the body; before the
         * capture, so the impacts aren't counted twice. */
        if (!g->mp) lim.limp = limp_step(&g->lp, &g->pl, &g->hl, &g->w);
        survival_before sb = survival_capture(&g->pl);
        /* What the light shows of the player: to creatures, and to their own eyes. */
        const item_stack *held = &g->inv.slot[g->inv.selected];
        mob_sense me = {0};
        me.level = lightfx_seen(&g->w, g->pl.pos.x, g->pl.pos.y + PLAYER_EYE, g->pl.pos.z, thermo_daylight(g->th),
                                held->count ? held->id : 0, &me.fire);
        if (g->mp) {
            mp_host_step(g->mp, in);
        } else {
            /* The NPCs step with the player, after it. */
            player *ps[PHYS_MAX_PLAYERS] = {&g->pl};
            player_input ins[PHYS_MAX_PLAYERS] = {*in};
            int n = npcs_bodies(&g->npcs, &g->ph, ps, ins, 1, PHYS_MAX_PLAYERS);
            physics_step_players(&g->ph, ps, ins, n);
            if (!g->backdrop) {
                player *tp[PHYS_MAX_PLAYERS] = {0};
                health *th[PHYS_MAX_PLAYERS] = {0};
                mob_sense sense[PHYS_MAX_PLAYERS] = {me};
                limp *lp[PHYS_MAX_PLAYERS] = {0};
                int nt = sp_targets(g, tp, th, lp);
                for (int k = 1; k < nt; k++)
                    sense[k].level = lightfx_seen(&g->w, ps[k]->pos.x, ps[k]->pos.y + PLAYER_EYE, ps[k]->pos.z,
                                                  thermo_daylight(g->th), 0, &sense[k].fire);
                combat_targets t = {tp, th, nt, sense, lp};
                combat_creatures(&g->cb, &g->mobs, &g->ph, &t, thermo_daylight(g->th));
            }
        }
        if ((float)g->pl.fall_speed > landing) landing = (float)g->pl.fall_speed;
        health_env env = {0};
        survival_env(&g->w, &g->pl, &sb, g->actions, &env);
        /* B held, with nothing open that takes the keys: bearing down
         * against a closed throat (Valsalva), as one does to stop SVT. */
        env.bearing_down = g_in.keys[SDL_SCANCODE_B] && !g_in.panel && !g_in.inv_open && !g_in.chat_open ? 1.0f : 0.0f;
        survival_thermal(g->th, &g->w, &g->pl, &env);
        env.fear = mobs_fear(&g->mobs, &g->pl, thermo_daylight(g->th));
        env.dark = lightfx_dark(me.level);
        g->actions = 0;
        /* Creative and spectator freeze the body as it is: no falls,
         * fear, hunger or bleeding, until a mode with a body resumes it. */
        if (mode_body(g->pl.mode)) survival_impacts(&g->hl, &g->w, &g->ph.contact[0], &g->pl, &sb);
        /* Per-step physics events, cleared by the next step. */
        for (int k = 0; k < g->ph.shatter_count; k++)
            fx_break(g->fx, g->ph.shatter_block[k], g->ph.shatter_pos[k].x, g->ph.shatter_pos[k].y,
                     g->ph.shatter_pos[k].z, 24);
        for (int k = 0; k < g->ph.splash_count; k++)
            fx_splash(g->fx, g->ph.splash_pos[k], (double)g->ph.splash_speed[k]);
        sound_step_events(g);
        if (mode_body(g->pl.mode)) health_step(&g->hl, &env, PHYS_DT);
        if (!g->mp) npcs_live(&g->npcs, &g->ph, &g->w, g->th, &g->mobs, thermo_daylight(g->th));
        g->acc -= PHYS_DT;
        steps++;
    }
    if (steps == MAX_STEPS_PER_FRAME) g->acc = 0.0; /* too slow to keep up: slow down time instead */
    g->landing = landing;
    if (steps && physics_pickup(&g->ph, 0, inv_accept, &g->inv)) sound_play(g->snd, SND_PICKUP, NULL, 0, 0.7f);
    if (!g->in_menu || g->mp) {
        thermo_step(g->th, &g->w, dt, g->pl.pos);
        g->fx->wind = atmos_wind_at(&g->w, g->cb.wind_seed, g->cb.time, g->pl.pos);
        fx_step(g->fx, &g->w, dt);
        bleed(g, dt);
    }
    g->phys_ms = anim_approach(g->phys_ms, (float)((clock_s() - t0) * 1000.0), 5.0f, (float)dt);
    g->pose = camera_update(&g->cam, &g->pl, landing, g->hl.hurt_flash, g->st.view_bob, g->st.fov_effects,
                            g->in_menu ? 0.0f : (float)dt);
}

/* A client's hands: clicks, treatments and respawning go to the host,
 * which sends back what happened. The arm swings here at once. */
static void client_hands(game *g, double dt)
{
    if (!g->frozen) {
        if (g_in.click_break) mp_client_click(g->mp, MP_CLICK_BREAK);
        if (g_in.click_place) mp_client_click(g->mp, MP_CLICK_PLACE);
        if (g_in.click_pick) mp_client_click(g->mp, MP_CLICK_PICK);
        if (g_in.drop) mp_client_click(g->mp, g_in.drop == 2 ? MP_CLICK_DROP_ALL : MP_CLICK_DROP);
        if (g_in.click_break || (g_in.click_place && !held_gun(g))) g->ia.swing = 1.0f;
    }
    g->ia.swing = fmaxf(0.0f, g->ia.swing - (float)dt * 3.0f);
    g->ia.swinging = g_in.attack && g->hit.hit && !g->frozen;
    ipos at = {0, 0, 0};
    float progress = 0.0f;
    int cracking = mp_client_crack(g->mp, &at, &progress);
    g->crack = (fx_crack){cracking && !g->pl.flying, at.x, at.y, at.z, progress};
    g_in.click_break = g_in.click_place = g_in.click_pick = g_in.drop = 0;
    if (g_in.treat >= 0) {
        if (!g->hl.dead) {
            mp_client_op(g->mp, (mp_op){MP_OP_TREAT, (uint8_t)g_in.sel_part, (uint8_t)g_in.treat, 0});
            if (g_in.treat == TREAT_EAT || g_in.treat == TREAT_DRINK) g->eat_anim = 1.0f;
        }
        g_in.treat = -1;
    }
    if (g_in.respawn) {
        if (g->hl.dead) mp_client_op(g->mp, (mp_op){MP_OP_RESPAWN, 0, 0, 0});
        g_in.respawn = 0;
    }
    if (g_in.give_up) {
        mp_client_op(g->mp, (mp_op){MP_OP_GIVE_UP, 0, 0, 0});
        g_in.give_up = 0;
    }
    const char *msg = mp_take_message(g->mp);
    if (msg) {
        snprintf(g->hs.msg, sizeof g->hs.msg, "%s", msg);
        g->hs.msg_age = 0.0f;
    }
    g->hs.msg_age += (float)dt;
}

/* The hands: breaking, placing, using; then treatments and respawning. */
static void frame_interact(game *g, double dt)
{
    player *pl = &g->pl;
    /* The rifle comes up to the eye in about a fifth of a second while the
     * right button is held, and down as fast when it's let go. */
    int raise = g_in.aim_down && !g->frozen && !g->hl.dead && held_gun(g);
    /* Recoil climbs the look and the hold brings it back; the shot after
     * waits on the bolt. */
    float rdp = 0.0f, rdy = 0.0f;
    recoil_step(&g->rc, (float)dt, &rdp, &rdy);
    pl->pitch = clampf(pl->pitch + rdp, -1.55f, 1.55f);
    pl->yaw += rdy;
    g->bolt_t = held_gun(g) ? fminf(1.0f, g->bolt_t + (float)dt / COMBAT_CYCLE_S) : 1.0f;
    g->aim = clampf(g->aim + (raise ? 1.0f : -1.0f) * (float)dt / AIM_S, 0.0f, 1.0f);
    g->eye = dv3(pl->pos.x, pl->pos.y + PLAYER_EYE - (double)g->cam.crouch, pl->pos.z);
    g->look = look_dir(pl->yaw, pl->pitch);
    g->hit = physics_raycast(&g->w, g->eye, g->look, REACH);
    /* A spectator, a body that is down and the free camera select nothing. */
    if (!mode_hands(pl->mode) || body_down(g) || g->cam_mode == CAM_FREE) g->hit.hit = 0;
    if (g->client) {
        client_hands(g, dt);
        return;
    }
    health_limits lim = health_get_limits(&g->hl);
    int body = mode_body(pl->mode);
    int hands = !g->frozen && mode_hands(pl->mode) && (!body || (lim.has_control && lim.can_act));
    interact_input ii = {.attack = g_in.attack && !g->frozen,
                         .attack_click = g_in.click_break,
                         .use_click = g_in.click_place,
                         .pick_click = g_in.click_pick && !g->frozen,
                         .drop = g->frozen ? 0 : g_in.drop,
                         .can_act = hands,
                         .speed = !body ? 1.0f : 0.4f + 0.6f * lim.move_scale,
                         .dt = g->in_menu ? 0.0f : (float)dt};
    if (!g->backdrop && !g->in_menu) {
        /* A creature or player in reach takes the blow instead of the block
         * behind it; the rifle fires on right-click. */
        player *tp[PHYS_MAX_PLAYERS] = {0};
        health *th[PHYS_MAX_PLAYERS] = {0};
        limp *lp[PHYS_MAX_PLAYERS] = {0};
        int nt = sp_targets(g, tp, th, lp);
        tp[0] = &g->pl; /* the one striking, whatever its mode */
        th[0] = &g->hl;
        combat_targets t = g->mp ? mp_targets(g->mp) : (combat_targets){tp, th, nt, NULL, lp};
        double block_d = g->hit.hit ? dv3_len(dv3(g->hit.block.x + 0.5 - g->eye.x, g->hit.block.y + 0.5 - g->eye.y,
                                                  g->hit.block.z + 0.5 - g->eye.z))
                                    : 5.0;
        if (combat_aim(&g->mobs, &t, 0, g->eye, g->look, block_d)) ii.attack = 0;
        if (hands) {
            combat_out co = combat_frame(&g->cb, &g->mobs, &g->ph, &t, 0, &g->inv, g->eye, g->look, block_d,
                                         ii.attack_click, g->aim, (float)dt);
            if (co.fired) {
                sound_play(g->snd, SND_SHOT, NULL, 0, 1.0f);
                /* Flash and smoke leave the barrel's end, where the bullet did. */
                fx_muzzle(g->fx, co.at, dv3((double)co.dir.x, (double)co.dir.y, (double)co.dir.z),
                          ammo_get(CARTRIDGE_AMMO)->black);
                g->flash = 1.0f;
                recoil_fire(&g->rc, ammo_get(CARTRIDGE_AMMO), g->aim);
                g->bolt_t = 0.0f;
            }
            if (co.struck) sound_play(g->snd, SND_HIT, &co.at, 0, 0.8f);
            if (co.struck || co.fired) {
                ii.attack_click = 0;
                g->ia.swing = 1.0f;
            }
            if (co.msg) {
                snprintf(g->hs.msg, sizeof g->hs.msg, "%s", co.msg);
                g->hs.msg_age = 0.0f;
            }
        }
    }
    interact_out io = interact_frame(&g->ia, &g->w, &g->ph, g->th, pl, &g->inv, g->fx, g->eye, g->look, g->hit, &ii);
    g->actions += io.actions;
    sound_interact_events(g, &io);
    if (io.broke) survival_on_break(&g->hl, io.broken_id);
    if (io.eat) g_in.treat = TREAT_EAT;
    if (io.msg) {
        snprintf(g->hs.msg, sizeof g->hs.msg, "%s", io.msg);
        g->hs.msg_age = 0.0f;
    }
    g->crack = (fx_crack){g->ia.has_target && !pl->flying, g->ia.target.x, g->ia.target.y, g->ia.target.z,
                          g->ia.progress};
    g_in.click_break = g_in.click_place = g_in.click_pick = g_in.drop = 0;

    if (g_in.treat >= 0) {
        if (!g->hl.dead) {
            int water = survival_water_nearby(&g->w, pl, g->look) || inv_held(&g->inv)->id == I_WATER_BUCKET;
            int ok = health_treat(&g->hl, &g->inv, g_in.sel_part, g_in.treat, water, g->hs.msg, sizeof g->hs.msg);
            if (ok && (g_in.treat == TREAT_EAT || g_in.treat == TREAT_DRINK)) {
                g->eat_anim = 1.0f;
                sound_play(g->snd, g_in.treat == TREAT_EAT ? SND_EAT : SND_DRINK, NULL, 0, 0.8f);
            }
            g->hs.msg_age = 0.0f;
        }
        g_in.treat = -1;
    }
    if (g_in.give_up) {
        health_give_up(&g->hl);
        g_in.give_up = 0;
    }
    /* Hardcore's one life is spent the moment it ends, so quitting before
     * pressing respawn does not bring it back. */
    if (g->hl.dead && g->rules.hardcore && g->rules.mode == MODE_HARDCORE) {
        g->rules.mode = MODE_SPECTATOR;
        if (g->sc.db) rules_save(g->sc.db, &g->rules);
    }
    if (g_in.respawn) {
        if (g->hl.dead) {
            survival_drop_all(&g->ph, &g->inv, pl, &g->death_rng);
            int last = pl->mode == MODE_HARDCORE;
            dvec3 died = pl->pos;
            world_load_blocking(&g->w, g->sx, g->sz, 1);
            player_spawn(pl, &g->w, g->sx, g->sz);
            g->lp.on = 0; /* the new body stands up; the old one is not drawn */
            g->lp.react = 0.0f;
            /* Hardcore: no second life; the player watches from where they fell. */
            if (last) {
                pl->pos = pl->prev_pos = died;
                world_load_blocking(&g->w, died.x, died.z, 1);
            }
            gamemode_apply(pl, gamemode_after_death(pl->mode));
            health_respawn(&g->hl, g->seed ^ (uint32_t)g->frame * 2654435761u);
            health_settle(&g->hl);
            inv_starting_kit(&g->inv);
            g->hs.alert_count = 0;
            g_in.panel = 0;
            log_info("respawned");
            /* Loading the spawn may have unloaded the death site, saving the
             * player there with an emptied inventory; a crash before the next
             * autosave would bring them back alive at that spot. */
            world_save_now(&g->w);
        }
        g_in.respawn = 0;
    }
    g->hs.msg_age += (float)dt;
}

/* The light on a figure standing at p: its brightness, and the colour
 * that falls on the instances it built (entity_shine). */
static float figure_light(game *g, const lightfx_frame *lf, dvec3 eye, dvec3 p, float rgb[3])
{
    uint16_t l = world_light(&g->w, (int)floor(p.x), (int)floor(p.y), (int)floor(p.z));
    return lightfx_colour(lf, l, (float)dv3_len(dv3(p.x - eye.x, p.y - eye.y, p.z - eye.z)), rgb);
}

/* The other players as figures, among the opaque entities (which come
 * before the translucent ones). */
/* One person's figure, held the way the body is: kneeling, sitting,
 * lying, its head along the way it faces once it is down. 0 when there
 * is no room left for it. */
/* With the muscle view on (F4), the figure posed by a, its feet at feet,
 * drawn as its muscles instead of its flesh; lp has its muscles once it
 * has been physical. Returns whether it drew. */
static int add_muscles(game *g, const avatar_anim *a, float yaw, float pitch, int dead, const float feet[3],
                       const limp *lp, int *n_op, int n_tr)
{
    if (g_in.muscle_view == MV_OFF) return 0;
    int room = RENDER_MAX_ENTS - *n_op - n_tr;
    if (room <= 0) return 1;
    avatar_pose pose = {0};
    avatar_pose_get(a, yaw, pitch, dead, &pose);
    float *value = mem_alloc(sizeof(float[MU_COUNT]));
    muscle_view_values((muscle_view_mode)g_in.muscle_view, lp ? lp->mu : NULL, lp ? lp->cmd : NULL, value);
    entity_instance *e = mem_alloc(sizeof *e * (size_t)room);
    int k = muscle_view_build(&pose, feet, value, e, room);
    memmove(g->ents + *n_op + k, g->ents + *n_op, sizeof g->ents[0] * (size_t)n_tr);
    memcpy(g->ents + *n_op, e, sizeof e[0] * (size_t)k);
    *n_op += k;
    if (g->n_ghost + AVATAR_BOXES <= (int)(sizeof g->ghost / sizeof g->ghost[0])) {
        entity_instance *gh = g->ghost + g->n_ghost;
        int nb = avatar_build(a, feet, yaw, pitch, dead, 1.0f, gh, AVATAR_BOXES);
        muscle_view_ghost(gh, nb);
        g->n_ghost += nb;
    }
    mem_free(e);
    mem_free(value);
    return 1;
}

static int add_avatar(game *g, avatar_anim *a, const mp_avatar *av, const limp *lp, dvec3 eye, const lightfx_frame *lf,
                      float dt, int *n_op, int n_tr)
{
    if (RENDER_MAX_ENTS - *n_op - n_tr < AVATAR_BOXES) return 0;
    avatar_anim_update(a, av->pos.x, av->pos.z, av->sneaking, av->flying, dt);
    posture_shape sh = posture_get_shape(&av->pose);
    float yaw = av->yaw, pitch = av->pitch * (1.0f - sh.lie);
    if (!av->flying) {
        avatar_anim_hold(a, &sh);
        if (sh.lie > 0.0f || sh.roll != 0.0f) yaw = av->pose.facing;
    }
    avatar_anim_limp(a, lp && lp->on ? lp->rot : NULL, dt);
    const float feet[3] = {(float)(av->pos.x - eye.x), (float)(av->pos.y - eye.y), (float)(av->pos.z - eye.z)};
    if (add_muscles(g, a, yaw, pitch, av->dead, feet, lp, n_op, n_tr)) return 1;
    memmove(g->ents + *n_op + AVATAR_BOXES, g->ents + *n_op, sizeof g->ents[0] * (size_t)n_tr);
    float rgb[3] = {1.0f, 1.0f, 1.0f};
    float lit = figure_light(g, lf, eye, dv3(av->pos.x, av->pos.y + 1.0, av->pos.z), rgb);
    int k = avatar_build(a, feet, yaw, pitch, av->dead, lit, g->ents + *n_op, AVATAR_BOXES);
    entity_shine(g->ents + *n_op, k, rgb);
    *n_op += k;
    return 1;
}

static void add_players(game *g, dvec3 eye, double alpha, double now, const lightfx_frame *lf, float dt, int *n_op,
                        int n_tr)
{
    mp_avatar av[NET_MAX_PLAYERS];
    int count = mp_avatars(g->mp, now, alpha, av, NET_MAX_PLAYERS);
    for (int i = 0; i < count; i++) {
        avatar_anim *a = &g->avatars[av[i].id >= 0 && av[i].id < NET_MAX_PLAYERS ? av[i].id : i];
        if (!add_avatar(g, a, &av[i], NULL, eye, lf, dt, n_op, n_tr)) return;
    }
}

/* The NPCs simulated here, between their last two steps. */
static void add_npcs(game *g, dvec3 eye, double alpha, double now, const lightfx_frame *lf, float dt, int *n_op,
                     int n_tr)
{
    if (g->client) { /* the host's, as it last sent them */
        mp_avatar av[NPC_MAX] = {0};
        int n = mp_npcs(g->mp, now, av, NPC_MAX);
        for (int i = 0; i < n; i++)
            if (!add_avatar(g, &g->npc_anims[av[i].id], &av[i], NULL, eye, lf, dt, n_op, n_tr)) return;
        return;
    }
    for (int i = 0; i < g->npcs.count; i++) {
        const npc *c = &g->npcs.n[i];
        mp_avatar av = {.id = i,
                        .pos = dv3_lerp(c->pl.prev_pos, c->pl.pos, alpha),
                        .yaw = c->pl.yaw,
                        .pitch = c->pl.pitch,
                        .dead = c->hl->dead,
                        .pose = c->pl.posture};
        if (!add_avatar(g, &g->npc_anims[i], &av, &c->lp, eye, lf, dt, n_op, n_tr)) return;
    }
}

/* The --figures, on the ground where they stand, walking on the spot. */
static void add_figures(game *g, dvec3 eye, const lightfx_frame *lf, float dt, int *n_op, int n_tr)
{
    for (int i = 0; i < g->nfigs; i++) {
        if (RENDER_MAX_ENTS - *n_op - n_tr < AVATAR_BOXES) return;
        figure *f = &g->figs[i];
        f->odo += (double)(f->speed * dt);
        avatar_anim_update(&f->anim, f->odo, 0.0, f->sneak, 0, dt);
        double y = (double)world_surface_y(&g->w, (int)floor(f->x), (int)floor(f->z));
        memmove(g->ents + *n_op + AVATAR_BOXES, g->ents + *n_op, sizeof g->ents[0] * (size_t)n_tr);
        const float feet[3] = {(float)(f->x - eye.x), (float)(y - eye.y), (float)(f->z - eye.z)};
        float rgb[3] = {1.0f, 1.0f, 1.0f};
        float lit = figure_light(g, lf, eye, dv3(f->x, y + 1.0, f->z), rgb);
        int k = avatar_build(&f->anim, feet, f->yaw, 0.0f, f->dead, lit, g->ents + *n_op, AVATAR_BOXES);
        entity_shine(g->ents + *n_op, k, rgb);
        *n_op += k;
    }
}

/* Blood in the air and on the blocks, among the opaque entities. */
static void add_blood(game *g, dvec3 eye, const lightfx_frame *lf, float day, int *n_op, int n_tr)
{
    int room = RENDER_MAX_ENTS - *n_op - n_tr;
    int want = g->blood->drops + 4 * g->blood->max_stains; /* a stain is four boxes */
    int max = want < room ? want : room;
    if (max <= 0) return;
    memmove(g->ents + *n_op + max, g->ents + *n_op, sizeof g->ents[0] * (size_t)n_tr);
    int k = blood_build(g->blood, &g->w, lf, eye, day, g->ents + *n_op, max);
    memmove(g->ents + *n_op + k, g->ents + *n_op + max, sizeof g->ents[0] * (size_t)n_tr);
    *n_op += k;
}

/* The player's figure moves as the body does, held in its posture. */
static void self_anim_update(game *g, dvec3 ip, float dt)
{
    const player *pl = &g->pl;
    avatar_anim_update(&g->self_anim, ip.x, ip.z, pl->sneaking, pl->flying, dt);
    if (!pl->flying) {
        posture_shape sh = posture_get_shape(&pl->posture);
        avatar_anim_hold(&g->self_anim, &sh);
    }
    avatar_anim_limp(&g->self_anim, g->lp.on ? g->lp.rot : NULL, dt);
}

/* The yaw the player's figure is built with: where it faces, or once it
 * is going down, where its head points. */
static float body_yaw(const game *g)
{
    const player *pl = &g->pl;
    posture_shape sh = posture_get_shape(&pl->posture);
    return !pl->flying && (sh.lie > 0.0f || sh.roll != 0.0f) ? pl->posture.facing : pl->yaw;
}

/* The figure's pose this frame, relative to its feet; the head follows the
 * look up or down, less the further the body is down. */
static void self_pose(const game *g, avatar_pose *out)
{
    float lie = g->pl.flying ? 0.0f : posture_get_shape(&g->pl.posture).lie;
    avatar_pose_get(&g->self_anim, body_yaw(g), g->pl.pitch * (1.0f - lie), g->hl.dead, out);
}

/* Where the eyes are in first person, from the feet (avatar_self_eyes):
 * the camera and the body drawn under it both go by this. */
static void self_eyes(const game *g, const avatar_pose *p, float out[3])
{
    float lie = g->pl.flying ? 0.0f : posture_get_shape(&g->pl.posture).lie;
    /* Limp, the camera stays in the falling head. */
    avatar_self_eyes(p, g->lp.on && g->lp.react <= 0.0f ? 1.0f : lie, out);
}

/* The player's own body, seen from its eyes: the figure the others see,
 * without the head (the camera is in it) or the arms (the view model draws
 * them), standing where the player stands. The camera's bob and lean move
 * the view, not the body. */
static void add_self(game *g, dvec3 eye, double alpha, const lightfx_frame *lf, float dt, int *n_op, int n_tr)
{
    if (RENDER_MAX_ENTS - *n_op - n_tr < AVATAR_BOXES) return;
    const player *pl = &g->pl;
    dvec3 ip = dv3_lerp(pl->prev_pos, pl->pos, alpha);
    self_anim_update(g, ip, dt);
    memmove(g->ents + *n_op + AVATAR_BOXES, g->ents + *n_op, sizeof g->ents[0] * (size_t)n_tr);
    avatar_pose hp = {0};
    float to[3] = {0};
    self_pose(g, &hp);
    self_eyes(g, &hp, to);
    const float at[3] = {(float)(ip.x + (double)to[0] - eye.x), 0.0f, (float)(ip.z + (double)to[2] - eye.z)};
    float rgb[3] = {1.0f, 1.0f, 1.0f};
    float lit = figure_light(g, lf, eye, dv3(ip.x, ip.y + 1.0, ip.z), rgb);
    float lie = pl->flying ? 0.0f : posture_get_shape(&pl->posture).lie;
    int k = avatar_build_self(&g->self_anim, at, (float)(ip.y - eye.y), body_yaw(g), pl->pitch * (1.0f - lie), lit,
                              g->ents + *n_op, AVATAR_BOXES);
    memmove(g->ents + *n_op + k, g->ents + *n_op + AVATAR_BOXES, sizeof g->ents[0] * (size_t)n_tr);
    entity_shine(g->ents + *n_op, k, rgb);
    *n_op += k;
}

/* Metres from o along dir to the face of the block a raycast hit: the face
 * it entered through, between the block and the cell before it; max_dist
 * when nothing was hit. */
static double hit_distance(dvec3 o, vec3 dir, ray_hit h, double max_dist)
{
    if (!h.hit) return max_dist;
    double t = 0.0;
    if (h.block.x != h.before.x && dir.x != 0.0f)
        t = ((double)(h.block.x > h.before.x ? h.block.x : h.before.x) - o.x) / (double)dir.x;
    else if (h.block.y != h.before.y && dir.y != 0.0f)
        t = ((double)(h.block.y > h.before.y ? h.block.y : h.before.y) - o.y) / (double)dir.y;
    else if (h.block.z != h.before.z && dir.z != 0.0f)
        t = ((double)(h.block.z > h.before.z ? h.block.z : h.before.z) - o.z) / (double)dir.z;
    return t > 0.0 && t < max_dist ? t : max_dist;
}

/* The player's whole figure, for the third-person and free cameras: head
 * and all, held as the posture is. */
static void add_self_whole(game *g, dvec3 eye, double alpha, const lightfx_frame *lf, float dt, int lying, int *n_op,
                           int n_tr)
{
    if (RENDER_MAX_ENTS - *n_op - n_tr < AVATAR_BOXES) return;
    const player *pl = &g->pl;
    dvec3 ip = dv3_lerp(pl->prev_pos, pl->pos, alpha);
    self_anim_update(g, ip, dt);
    const float feet[3] = {(float)(ip.x - eye.x), (float)(ip.y - eye.y), (float)(ip.z - eye.z)};
    if (add_muscles(g, &g->self_anim, body_yaw(g), lying ? 0.0f : pl->pitch, g->hl.dead, feet, &g->lp, n_op, n_tr))
        return;
    memmove(g->ents + *n_op + AVATAR_BOXES, g->ents + *n_op, sizeof g->ents[0] * (size_t)n_tr);
    float rgb[3] = {1.0f, 1.0f, 1.0f};
    float lit = figure_light(g, lf, eye, dv3(ip.x, ip.y + 1.0, ip.z), rgb);
    int k = avatar_build(&g->self_anim, feet, body_yaw(g), lying ? 0.0f : pl->pitch, g->hl.dead, lit, g->ents + *n_op,
                         AVATAR_BOXES);
    memmove(g->ents + *n_op + k, g->ents + *n_op + AVATAR_BOXES, sizeof g->ents[0] * (size_t)n_tr);
    entity_shine(g->ents + *n_op, k, rgb);
    *n_op += k;
}

/* Creatures as figures among the opaque entities: the ones simulated here,
 * or on a client the ones the host last sent. */
static void add_mobs(game *g, dvec3 eye, double alpha, const lightfx_frame *lf, double now, int *n_op, int n_tr)
{
    const mobs *ms = g->client ? mp_client_mobs(g->mp) : &g->mobs;
    for (int i = 0; ms && i < ms->count; i++) {
        int room = RENDER_MAX_ENTS - *n_op - n_tr;
        if (room < MOB_FIGURE) return;
        const mob *m = &ms->m[i];
        dvec3 p = dv3_lerp(m->body.prev_pos, m->body.pos, alpha);
        if (dv3_len(dv3(p.x - eye.x, p.y - eye.y, p.z - eye.z)) > 160.0) continue;
        memmove(g->ents + *n_op + MOB_FIGURE, g->ents + *n_op, sizeof g->ents[0] * (size_t)n_tr);
        const float feet[3] = {(float)(p.x - eye.x), (float)(p.y - eye.y), (float)(p.z - eye.z)};
        float rgb[3] = {1.0f, 1.0f, 1.0f};
        float lit = figure_light(g, lf, eye, dv3(p.x, p.y + 0.5, p.z), rgb);
        int k = mob_figure(m, feet, lit, (float)fmod(now, 3600.0), g->ents + *n_op, MOB_FIGURE);
        entity_shine(g->ents + *n_op, k, rgb);
        /* Close the gap if the figure came out short. */
        if (k < MOB_FIGURE)
            memmove(g->ents + *n_op + k, g->ents + *n_op + MOB_FIGURE, sizeof g->ents[0] * (size_t)n_tr);
        *n_op += k;
    }
}

/* Tracers in flight, among the opaque entities. */
static void add_tracers(game *g, dvec3 eye, double alpha, int *n_op, int n_tr)
{
    enum { MAX_TRACERS = 16 };
    entity_instance t[MAX_TRACERS] = {0};
    int room = RENDER_MAX_ENTS - *n_op - n_tr;
    int k = combat_tracers(&g->cb, eye, alpha, t, room < MAX_TRACERS ? room : MAX_TRACERS);
    if (k <= 0) return;
    memmove(g->ents + *n_op + k, g->ents + *n_op, sizeof g->ents[0] * (size_t)n_tr);
    memcpy(g->ents + *n_op, t, sizeof t[0] * (size_t)k);
    *n_op += k;
}

_Static_assert(VIEWMODEL_MAX <= RENDER_MAX_VIEW_MODEL, "the renderer draws every part of the view model");

/* The view from a head turned by q: its yaw and pitch, and the roll that
 * keeps the head's crown at the top of the view. Looking near straight up
 * or down, the yaw comes from the crown instead, which still points
 * somewhere level. */
static void head_view(quat q, float *yaw, float *pitch, float *roll)
{
    const float f0[3] = {0.0f, 0.0f, -1.0f}, u0[3] = {0.0f, 1.0f, 0.0f};
    float f[3] = {0}, u[3] = {0};
    quat_apply(q, f0, f);
    quat_apply(q, u0, u);
    float flat = sqrtf(f[0] * f[0] + f[2] * f[2]);
    float y = flat > 0.2f ? atan2f(f[0], -f[2]) : atan2f(f[1] > 0.0f ? u[0] : -u[0], f[1] > 0.0f ? -u[2] : u[2]);
    float p = clampf(asinf(clampf(f[1], -1.0f, 1.0f)), -1.56f, 1.56f);
    vec3 look = look_dir(y, p), right = v3(cosf(y), 0.0f, sinf(y));
    vec3 up = v3(right.y * look.z - right.z * look.y, right.z * look.x - right.x * look.z,
                 right.x * look.y - right.y * look.x);
    *yaw = y;
    *pitch = p;
    *roll = atan2f(-(u[0] * right.x + u[1] * right.y + u[2] * right.z), u[0] * up.x + u[1] * up.y + u[2] * up.z);
}

/* The camera is far enough from the posed head for the whole figure to
 * be drawn; closer, it is inside the head. Measured to the head and not
 * along the arm, so a body lying against a wall stays drawn. */
static int head_clear(const game *g, dvec3 eye, double alpha)
{
    const player *pl = &g->pl;
    dvec3 ip = dv3_lerp(pl->prev_pos, pl->pos, alpha);
    avatar_pose hp = {0};
    self_pose(g, &hp);
    double dx = ip.x + (double)hp.eyes[0] - eye.x, dy = ip.y + (double)hp.eyes[1] - eye.y;
    double dz = ip.z + (double)hp.eyes[2] - eye.z;
    return dx * dx + dy * dy + dz * dz > 0.6 * 0.6;
}

/* Camera, sky, entities and the first-person arm for the renderer. */
static render_view build_view(game *g, double now, double dt, double alpha)
{
    const player *pl = &g->pl;
    dvec3 ip = dv3_lerp(pl->prev_pos, pl->pos, alpha);
    render_view v = {.eye = dv3(ip.x, ip.y + PLAYER_EYE, ip.z),
                     .yaw = pl->yaw,
                     .pitch = pl->pitch,
                     .fov = (float)g->st.fov * (float)(HM_PI / 180.0),
                     .has_selection = g->hit.hit && !g->in_menu,
                     .selection = g->hit.block};
    int on_title = g->backdrop;
    v.eye.x += (double)g->pose.dx;
    v.eye.y += (double)g->pose.dy;
    v.eye.z += (double)g->pose.dz;
    v.roll = g->pose.roll;
    v.pitch = clampf(v.pitch + g->pose.pitch_add, -1.56f, 1.56f);
    v.fov *= g->pose.fov_scale * aim_zoom(g->aim);
    if (on_title) {
        /* The title screen circles high above the player, whose
         * surroundings are what the world keeps loaded. */
        double t = now * 0.035, cx = pl->pos.x, cz = pl->pos.z;
        int gy = world_surface_y(&g->w, (int)floor(cx), (int)floor(cz));
        double h = (gy > 0 ? gy : SEA_LEVEL) + 22.0;
        v.eye = dv3(cx + cos(t) * 28.0, h, cz + sin(t) * 28.0);
        v.yaw = (float)(t - HM_PI * 0.5);
        v.pitch = -0.32f;
        v.roll = 0.0f;
    }
    camera_mode cm = on_title ? CAM_FIRST : view_mode(g);
    if (cm == CAM_FREE) {
        v.eye = g->free_at;
        v.yaw = g->free_yaw;
        v.pitch = g->free_pitch;
        v.roll = 0.0f;
    } else if (cm != CAM_FIRST) {
        /* On an arm from the head; a body that is down is looked at from
         * above, around its middle, and the mouse may turn the view. */
        dvec3 head = dv3(ip.x, ip.y + PLAYER_EYE - (double)g->cam.crouch, ip.z);
        float yaw = pl->yaw, pitch = pl->pitch;
        /* A body on the ground is seen from its side, where its length
         * shows; lying by choice, the look turns and tips the view. */
        int lying = !pl->flying && posture_get_shape(&pl->posture).lie > 0.5f, low = body_down(g) || lying;
        if (lying) yaw += 0.5f * (float)HM_PI;
        if (body_down(g)) {
            /* Around the head, wherever the fall put it: the ragdoll's, then
             * the posture's as the figure eases back to it. */
            avatar_pose hp = {0};
            self_pose(g, &hp);
            dvec3 at = dv3(ip.x + (double)hp.at[SK_HEAD][0], ip.y + (double)hp.at[SK_HEAD][1] + 0.15,
                           ip.z + (double)hp.at[SK_HEAD][2]);
            head = camera_toward(&g->w, dv3(ip.x, ip.y + 0.5, ip.z), at);
            pitch = -0.6f - g->orbit_pitch;
            /* Fallen against a wall, the view comes round to the open side
             * and stays there while it has room. */
            float want = yaw + g->orbit_yaw + g->down_turn;
            int front = cm == CAM_FRONT;
            float got = camera_roomiest(&g->w, head, want, front ? -pitch : pitch, front, (float)g->st.camera_distance);
            g->down_turn += got - want;
            yaw = got;
        } else if (low) {
            head = camera_body_pivot(&g->w, ip, pl->yaw);
            pitch = clampf(pl->pitch - 0.6f, -1.4f, -0.2f);
        }
        camera_view cv = {0};
        if (cm == CAM_BEHIND && !low) {
            /* Over a shoulder, turned in on what the look hits, so the
             * crosshair marks where the player aims. Eased, or the view
             * would jump as the look slides off an edge onto the distance. */
            vec3 look = look_dir(pl->yaw, pl->pitch);
            double far = hit_distance(head, look, physics_raycast(&g->w, head, look, 64.0), 64.0);
            if (g->cam_focus <= 0.0f) g->cam_focus = (float)far;
            g->cam_focus += ((float)far - g->cam_focus) * (1.0f - expf(-(float)dt / 0.08f));
            cv = camera_shoulder(&g->w, &g->cam_arm, head, yaw, pitch, camera_side_offset(g->st.camera_side),
                                 g->cam_focus, (float)g->st.camera_distance, (float)dt);
        } else {
            /* From the front the view mirrors the pitch; over a body on the
             * ground it still looks down on it. */
            cv = camera_third(&g->w, &g->cam_arm, head, yaw, cm == CAM_FRONT && low ? -pitch : pitch, cm == CAM_FRONT,
                              (float)g->st.camera_distance, (float)dt);
        }
        v.eye = cv.eye;
        v.yaw = cv.yaw;
        v.pitch = cv.pitch;
        v.roll = 0.0f;
    } else {
        g->cam_arm = 0.0f; /* eases out again from the head next time */
    }
    /* Going down or lying, the eyes are where the posed head has them, and
     * a body that is down looks where its head points: at the sky from
     * its back, the dirt from its front. */
    if (!on_title && cm == CAM_FIRST && !pl->flying && posture_get_shape(&pl->posture).lie > 0.0f) {
        avatar_pose hp = {0};
        float to[3] = {0};
        self_pose(g, &hp);
        self_eyes(g, &hp, to);
        v.eye = dv3(ip.x + (double)to[0], ip.y + (double)to[1], ip.z + (double)to[2]);
        if (body_down(g)) head_view(hp.q[SK_HEAD], &v.yaw, &v.pitch, &v.roll);
    }
    if (!on_title) {
        /* A hurt brain or a concussion: the view drifts and rolls. Only the
         * view: aiming follows the player's own look. */
        health_senses hs = health_get_senses(&g->hl);
        if (cm != CAM_FIRST && body_down(g)) {
            /* The camera has left the head: what the eyes don't see (the
             * dark, the tunnel, the doubling) isn't its view. A dimmer, greyer
             * world still says the body is down. */
            hs.sway = hs.blur = hs.doubled = hs.tunnel = hs.ragged = hs.beat = hs.dream = 0.0f;
            hs.dim = fminf(hs.dim, 0.45f);
            hs.grey = fmaxf(hs.grey, 0.5f);
        }
        float sway = hs.sway;
        v.roll += sway * 0.07f * sinf((float)now * 0.9f);
        v.yaw += sway * 0.03f * sinf((float)now * 0.53f);
        v.pitch += sway * 0.02f * sinf((float)now * 0.71f + 0.5f);
        v.blur = hs.blur;
        v.doubled = hs.doubled;
        v.grey = hs.grey;
        v.tunnel = hs.tunnel;
        v.dim = hs.dim;
        v.ragged = hs.ragged;
        v.beat = hs.beat;
        v.dream = hs.dream;
    }
    uint8_t eye_block = world_get(&g->w, (int)floor(v.eye.x), (int)floor(v.eye.y), (int)floor(v.eye.z));
    v.underwater = block_fluid(eye_block);
    if (v.underwater) fluid_view(eye_block, v.under_fog, &v.under_range);
    v.time = (float)fmod(now, 3600.0);
    v.slow_time = (float)fmod(now, 86400.0);
    v.sway = g->st.sway;
    /* Brightness lifts the darkest light toward dusk; days are unchanged. */
    v.daylight = fmaxf(thermo_daylight(g->th), 0.006f * (float)g->st.brightness);
    thermo_sky(g->th, v.sky);
    float sun[3] = {0.0f, 1.0f, 0.0f};
    thermo_sun(g->th, sun);
    memcpy(v.sun_dir, sun, sizeof v.sun_dir);
    const item_stack *carried = &g->inv.slot[g->inv.selected];
    uint32_t held_id = on_title || g->hl.dead || !carried->count ? 0 : carried->id;
    lightfx_build(&v.lfx, sun, thermo_daylight(g->th), held_id, g->st.brightness, now, g->st.flicker);
    /* A real flash is over in milliseconds; this one halves every 14 ms, so
     * it shows for a frame or two at any frame rate. */
    lightfx_flash(&v.lfx, g->flash);
    g->fx->flash = g->flash;
    g->flash *= expf(-(float)dt / 0.02f);
    v.stars = sky_visibility(thermo_daylight(g->th));
    v.star_rot = sky_rotation(thermo_day_time(g->th));
    v.moon = sky_moon(sun);
    uint16_t eye_light = world_light(&g->w, (int)floor(v.eye.x), (int)floor(v.eye.y), (int)floor(v.eye.z));
    float fog_to[3] = {0.0f, 0.0f, 0.0f};
    lightfx_fog(&v.lfx, v.sky, eye_light, fog_to);
    if (!g->fog_set) memcpy(g->fog, fog_to, sizeof g->fog);
    lightfx_ease(g->fog, fog_to, (float)dt);
    g->fog_set = 1;
    memcpy(v.fog, g->fog, sizeof v.fog);

    g->eat_anim = fmaxf(0.0f, g->eat_anim - (float)dt / 1.6f);
    if (!on_title && !g->hl.dead && !g->in_menu) {
        const item_stack *held = &g->inv.slot[g->inv.selected];
        float hand_rgb[3] = {1.0f, 1.0f, 1.0f};
        float hand_light = lightfx_colour(&v.lfx, eye_light, 0.3f, hand_rgb);
        viewmodel_input vi = {held->count ? held->id : 0,
                              g->ia.swing,
                              g->ia.swinging,
                              g->cam.stride,
                              g->cam.bob,
                              g->cam.sprint,
                              g->look_dx,
                              g->look_dy,
                              g->eat_anim > 0.0f ? 1.0f - g->eat_anim : 0.0f,
                              g->aim,
                              g->bolt_t < 1.0f ? g->bolt_t : 0.0f,
                              hand_light,
                              (float)dt};
        v.view_model = g->vm_ents;
        v.view_model_count = mode_hands(g->pl.mode) && cm == CAM_FIRST
                                 ? viewmodel_build(&g->vm, &vi, g->vm_ents, VIEWMODEL_MAX)
                                 : 0;
        entity_shine(g->vm_ents, v.view_model_count, hand_rgb);
        /* Shaking hands (adrenaline, the crash after it, low sugar, cold). */
        float tremor = health_get_senses(&g->hl).tremor;
        for (int i = 0; i < v.view_model_count && tremor > 0.01f; i++) {
            g->vm_ents[i].pos[0] += tremor * 0.006f * sinf((float)now * 47.0f);
            g->vm_ents[i].pos[1] += tremor * 0.005f * sinf((float)now * 61.0f + 1.3f);
        }
    }
    int n_op = 0, n_tr = 0;
    g->n_ghost = 0;
    fx_build_entities(g->fx, &g->ph, &g->crack, v.eye, alpha, v.time, v.daylight, &v.lfx, g->ents, RENDER_MAX_ENTS,
                      &n_op, &n_tr);
    if (g->mp) add_players(g, v.eye, alpha, now, &v.lfx, (float)dt, &n_op, n_tr);
    if (!on_title) {
        add_npcs(g, v.eye, alpha, now, &v.lfx, (float)dt, &n_op, n_tr);
        add_figures(g, v.eye, &v.lfx, (float)dt, &n_op, n_tr);
        if (cm == CAM_FIRST && mode_hands(g->pl.mode) && !g->hl.dead) {
            add_self(g, v.eye, alpha, &v.lfx, (float)dt, &n_op, n_tr);
        } else if (cm != CAM_FIRST && mode_hands(g->pl.mode) && (cm == CAM_FREE || head_clear(g, v.eye, alpha))) {
            add_self_whole(g, v.eye, alpha, &v.lfx, (float)dt, body_down(g), &n_op, n_tr);
        }
        add_mobs(g, v.eye, alpha, &v.lfx, now, &n_op, n_tr);
        add_tracers(g, v.eye, alpha, &n_op, n_tr);
    }
    /* Blood last: a long bleed leaves more stains than the frame has
     * room for, and they must not crowd out the bodies (the player's own
     * vanished once it bled out behind the camera). */
    add_blood(g, v.eye, &v.lfx, v.daylight, &n_op, n_tr);
    {
        int k = g->n_ghost < RENDER_MAX_ENTS - n_op - n_tr ? g->n_ghost : RENDER_MAX_ENTS - n_op - n_tr;
        if (k > 0) {
            memcpy(g->ents + n_op + n_tr, g->ghost, sizeof g->ghost[0] * (size_t)k);
            n_tr += k;
        }
    }
    v.ents = g->ents;
    v.ent_opaque = n_op;
    v.ent_trans = n_tr;
    /* The sights take its place; from behind it stays true (the camera is on
     * the line of the look), elsewhere it would point at nothing. */
    v.hide_crosshair = g->frozen || on_title || g->aim > 0.5f || (cm != CAM_FIRST && cm != CAM_BEHIND);
    return v;
}

static void draw_debug(game *g, ui *u, int fb_w, int fb_h, double alpha)
{
    const player *pl = &g->pl;
    dvec3 ip = dv3_lerp(pl->prev_pos, pl->pos, alpha);
    render_stats rs = renderer_stats(g->rd);
    debug_info di = {0};
    memset(&di, 0, sizeof di);
    di.frames = &g->dframes;
    di.phys_ms = g->phys_ms;
    di.x = ip.x;
    di.y = ip.y;
    di.z = ip.z;
    di.yaw = pl->yaw;
    di.pitch = pl->pitch;
    di.vx = pl->vel.x;
    di.vy = pl->vel.y;
    di.vz = pl->vel.z;
    di.on_ground = pl->on_ground;
    di.sprinting = pl->sprinting;
    di.sneaking = pl->sneaking;
    di.flying = pl->flying;
    di.submerged = pl->submerged;
    di.body_temp = g->hl.temp;
    di.air_temp = thermo_air(g->th, &g->w, g->eye.x, g->eye.y, g->eye.z);
    di.feels_like = health_skin_mean(&g->hl);
    di.day_time = thermo_day_time(g->th);
    di.heat_cells = thermo_cell_count(g->th);
    di.fires = thermo_fire_count(g->th);
    di.has_target = g->hit.hit;
    di.tx = g->hit.block.x;
    di.ty = g->hit.block.y;
    di.tz = g->hit.block.z;
    di.target_id = g->hit.id;
    di.target_temp = g->hit.hit ? thermo_block_temp(g->th, &g->w, g->hit.block.x, g->hit.block.y, g->hit.block.z)
                                : 0.0f;
    di.seed = g->seed;
    di.radius = g->w.radius;
    di.threads = jobs_worker_count(g->js);
    di.bodies = g->ph.body_count;
    di.items = g->ph.item_count;
    di.particles = g->fx->count;
    di.break_progress = g->ia.has_target ? g->ia.progress : 0.0f;
    di.fluid_updates = g->ph.fl.updates;
    di.last_collapse = g->ph.last_collapse;
    di.draw_calls = rs.draw_calls;
    di.indirect_draws = rs.indirect_draws;
    di.sections = rs.sections_drawn;
    di.quads = rs.quads;
    di.render_cpu_ms = rs.cpu_ms;
    di.gpu_ms = rs.gpu_ms;
    di.vram_used_mb = rs.vram_used_mb;
    di.vram_budget_mb = rs.vram_budget_mb;
    di.pool_used_kb = rs.pool_used_kb;
    di.pool_total_kb = rs.pool_total_kb;
    di.ui_quads = u->quads;
    mem_process_info(&di.rss, &di.commit);
    di.gpu = renderer_device_name(g->rd);
    di.versions = g->versions;
    di.api = renderer_api_string(g->rd);
    di.audio = g->audio ? audio_device_name(g->audio) : "off";
    sound_stats(g->snd, &di.snd_voices, &di.snd_load, &di.snd_order);
    di.width = fb_w;
    di.height = fb_h;
    debug_draw(u, &di);
}

/* ---------------------------------------------------------- worlds menu */

/* Fills the world screen's rows from the worlds folder. */
static void refresh_worlds(game *g)
{
    g->world_count = worlds_list(g->worlds_root, g->world_list, WORLDS_MAX);
    for (int i = 0; i < g->world_count; i++) {
        const world_entry *e = &g->world_list[i];
        menu_world *r = &g->world_rows[i];
        snprintf(r->name, sizeof r->name, "%.32s", e->info.name[0] ? e->info.name : e->folder);
        r->playable = 1;
        char when[32] = "never played";
        if (e->info.last_played > 0) {
            time_t t = (time_t)e->info.last_played;
            struct tm tmv = {0};
            if (localtime_r(&t, &tmv)) strftime(when, sizeof when, "played %Y-%m-%d %H:%M", &tmv);
        }
        switch (e->info.status) {
        case SAVE_PEEK_OK:
            if (e->info.generator != WORLDGEN_VERSION) {
                snprintf(r->detail, sizeof r->detail, "made by %s version of the game",
                         e->info.generator > WORLDGEN_VERSION ? "a newer" : "an older");
                r->playable = 0;
            } else {
                const char *mode = e->info.hardcore ? (e->info.mode == MODE_SPECTATOR ? "Hardcore, over" : "Hardcore")
                                                    : mode_name(e->info.mode);
                snprintf(r->detail, sizeof r->detail, "%s   seed %u   %s", mode, e->info.seed, when);
            }
            break;
        case SAVE_PEEK_LEGACY:
            snprintf(r->detail, sizeof r->detail, "made by an older version of the game");
            r->playable = 0;
            break;
        case SAVE_PEEK_IN_USE:
            snprintf(r->detail, sizeof r->detail, "open in another game");
            r->playable = 0;
            break;
        default:
            snprintf(r->detail, sizeof r->detail, "cannot be read (damaged, or not a world)");
            r->playable = 0;
            break;
        }
    }
    g->mn.worlds = g->world_rows;
    g->mn.world_count = g->world_count;
}

/* Fills the backups screen's rows for the selected world. */
static void refresh_backups(game *g, const world_entry *sel)
{
    int n = sel ? backups_list(sel->dir, g->backup_list, BACKUPS_LIST_MAX) : 0;
    int64_t now = (int64_t)time(NULL);
    for (int i = 0; i < n; i++) {
        menu_world *r = &g->backup_rows[i];
        time_t t = (time_t)g->backup_list[i].time;
        struct tm tmv = {0};
        snprintf(r->name, sizeof r->name, "%s", g->backup_list[i].name);
        if (localtime_r(&t, &tmv)) strftime(r->name, sizeof r->name, "%Y-%m-%d %H:%M:%S", &tmv);
        backups_age_text(now - g->backup_list[i].time, r->detail, sizeof r->detail);
        r->playable = 1;
    }
    g->mn.backups = g->backup_rows;
    g->mn.backup_count = n;
}

/* Leaves whatever world is loaded and plays the one in dir. */
static void play_world(game *g, const char *dir)
{
    char path[WORLDS_PATH_MAX] = {0};
    snprintf(path, sizeof path, "%s", dir); /* dir may point into the list close_world outlives */
    close_world(g);
    open_world(g, path, 0);
    g->note[0] = '\0';
    g_in.inv_open = 0;
    g_in.panel = 0;
    g_in.screen = SCREEN_NONE;
    set_captured(g->win, 1);
}

/* The world screens' requests. Problems go to the menu's note line. */
static void world_action(game *g, menu_action a)
{
    menu *m = &g->mn;
    const world_entry *sel = m->world_sel >= 0 && m->world_sel < g->world_count ? &g->world_list[m->world_sel] : NULL;
    switch (a) {
    case MENU_WORLDS: refresh_worlds(g); break;
    case MENU_WORLD_PLAY:
        if (sel) play_world(g, sel->dir);
        break;
    case MENU_WORLD_CREATE: {
        const char *name = m->text_name[0] ? m->text_name : "New world";
        if (!save_name_valid(name, strlen(name))) {
            snprintf(m->note, sizeof m->note, "Names are 1-32 letters, digits or signs, no edge spaces.");
            break;
        }
        uint32_t seed = worlds_seed_from_text(m->text_seed, (uint32_t)time(NULL) * 2654435761u);
        char dir[WORLDS_PATH_MAX] = {0};
        world_rules rules = rules_new(g->mn.new_mode, g->mn.new_cheats);
        if (worlds_create(g->worlds_root, name, seed, &rules, dir, sizeof dir) != 0) {
            snprintf(m->note, sizeof m->note, "Could not create the world (see the log).");
            break;
        }
        play_world(g, dir);
        break;
    }
    case MENU_WORLD_RENAME:
        if (!sel) break;
        if (!save_name_valid(m->text_name, strlen(m->text_name))) {
            snprintf(m->note, sizeof m->note, "Names are 1-32 letters, digits or signs, no edge spaces.");
            break;
        }
        if (worlds_rename(sel->dir, m->text_name) != 0) {
            snprintf(m->note, sizeof m->note, "Could not rename it (open in another game?).");
            break;
        }
        menu_open(m, SCREEN_WORLDS);
        refresh_worlds(g);
        break;
    case MENU_WORLD_BACKUPS: refresh_backups(g, sel); break;
    case MENU_WORLD_RESTORE: {
        int b = m->backup_sel;
        if (!sel || b < 0 || b >= m->backup_count) break;
        char when[32] = {0};
        snprintf(when, sizeof when, "%s", g->backup_rows[b].name);
        if (backups_restore(sel->dir, g->backup_list[b].name, (int64_t)time(NULL)) != 0) {
            refresh_backups(g, sel);
            snprintf(m->note, sizeof m->note, "Could not restore it (open in another game? see the log).");
            break;
        }
        menu_open(m, SCREEN_WORLDS);
        refresh_worlds(g);
        snprintf(m->note, sizeof m->note, "Restored the backup from %s.", when);
        break;
    }
    case MENU_WORLD_DELETE:
        if (!sel) break;
        if (worlds_delete(sel->dir) < 0) {
            snprintf(m->note, sizeof m->note, "Could not delete it (open in another game?).");
            break;
        }
        menu_open(m, SCREEN_WORLDS);
        refresh_worlds(g);
        break;
    default: break;
    }
}

/* The name from the multiplayer screen becomes this player's name. 0 if
 * it is not one other players may see. */
static int take_mp_name(game *g)
{
    if (!net_name_valid(g->mn.text_player)) {
        snprintf(g->mn.note, sizeof g->mn.note, "Names are 1-16 letters, digits, spaces, '-', '_' or '.'.");
        return 0;
    }
    snprintf(g_mp_name, sizeof g_mp_name, "%s", g->mn.text_player);
    g->o.name = g_mp_name;
    return 1;
}

/* Opens the world being played to others, from the menus. */
static void menu_host(game *g)
{
    g->o.client_server = g->mn.client_server;
    start_host(g);
    g->mn.host_pick = 0;
}

static void menu_join(game *g)
{
    menu *m = &g->mn;
    if (!take_mp_name(g)) return;
    if (!m->text_addr[0]) {
        snprintf(m->note, sizeof m->note, "Type the host's address first.");
        return;
    }
    g->note[0] = '\0';
    start_join(g, m->text_addr);
    if (g->mp) {
        set_captured(g->win, 1);
        return;
    }
    /* Back where the player was, with the reason. */
    menu_open(m, SCREEN_MULTIPLAYER);
    snprintf(m->note, sizeof m->note, "%.95s", g->note);
    g->note[0] = '\0';
    g_in.screen = SCREEN_MULTIPLAYER;
}

/* Menus take the mouse: returns the action, applied here. */
static void run_menu(game *g, ui *u, float mx, float my, double dt)
{
    menu_input mi = {.mouse_down = g_in.ui_down,
                     .click = g_in.ui_click,
                     .up = g_in.ui_up,
                     .down = g_in.ui_dn,
                     .left = g_in.ui_left,
                     .right = g_in.ui_right,
                     .enter = g_in.ui_enter,
                     .back = g_in.ui_back,
                     .letter_nav = g_in.ui_letter,
                     .text_len = g_in.text_len,
                     .backspace = g_in.ui_backspace,
                     .dt = (float)dt};
    memcpy(mi.text, g_in.text, sizeof mi.text);
    mi.mx = mx;
    mi.my = my;
    int mins = (int)(g->hl.t / 60.0);
    snprintf(g->mn.status, sizeof g->mn.status, "Alive %d:%02d   core %.1f" UI_CH_DEGREE "C   %s", mins / 60, mins % 60,
             (double)g->hl.temp, g->hl.dead ? "dead" : "");
    g->mn.can_open = !g->backdrop && !g->mp && !g->client;
    g->mn.can_switch = !g->backdrop && !g->client && g->rules.cheats && !g->rules.hardcore;
    g->mn.mode_now = mode_name(g->pl.mode);
    /* The debug menu works on the NPC within reach, if there is one. */
    int dn = g->client ? -1 : npcs_nearest(&g->npcs, g->pl.pos, NPC_REACH);
    health *dh = dn >= 0 ? g->npcs.n[dn].hl : &g->hl;
    if (g->mn.screen == SCREEN_DEBUG_HEALTH) {
        for (int t = 0; t < HDBG_TARGET_COUNT; t++) g->mn.debug_sev[t] = (uint8_t)health_debug_severity(dh, t);
        health_debug_describe(dh, g->mn.debug_target, g->mn.debug_status, sizeof g->mn.debug_status);
        if (dn >= 0) snprintf(g->mn.debug_who, sizeof g->mn.debug_who, "NPC %d", dn + 1);
        else g->mn.debug_who[0] = '\0';
    }
    menu_action act = menu_frame(&g->mn, u, &mi, &g->st);
    switch (act) {
    case MENU_RESUME:
        g_in.screen = SCREEN_NONE;
        set_captured(g->win, 1);
        break;
    case MENU_TO_TITLE:
        /* Saves and closes the world; the menus get their backdrop back. */
        close_world(g);
        open_world(g, NULL, 1);
        g_in.inv_open = 0;
        g_in.panel = 0;
        menu_open(&g->mn, SCREEN_TITLE); /* the menu's own screen too, or the copy below undoes it */
        g_in.screen = SCREEN_TITLE;
        break;
    case MENU_WORLDS:
    case MENU_WORLD_PLAY:
    case MENU_WORLD_CREATE:
    case MENU_WORLD_RENAME:
    case MENU_WORLD_DELETE:
    case MENU_WORLD_BACKUPS:
    case MENU_WORLD_RESTORE:
        if ((act == MENU_WORLD_PLAY || act == MENU_WORLD_CREATE) && g->mn.host_pick && !take_mp_name(g)) {
            menu_open(&g->mn, SCREEN_MULTIPLAYER);
            break;
        }
        world_action(g, act);
        if (g->mn.host_pick && !g->backdrop && !g->mp) menu_host(g);
        break;
    case MENU_MP: {
        if (!g->mn.text_player[0]) {
            nc_keypair id = {0};
            my_identity(g, &id, g->mn.text_player, sizeof g->mn.text_player);
            nc_wipe(&id, sizeof id);
        }
    } break;
    case MENU_MP_JOIN: menu_join(g); break;
    case MENU_MODE: {
        int next = rules_next_mode(&g->rules, g->pl.mode);
        g->rules.mode = next;
        gamemode_apply(&g->pl, next);
        if (g->mp) mp_set_mode(g->mp, next);
        if (g->sc.db) rules_save(g->sc.db, &g->rules);
        log_info("game mode: %s", mode_name(next));
    } break;
    case MENU_MP_OPEN:
        if (g->mn.text_player[0] && !take_mp_name(g)) break;
        menu_host(g);
        if (g->mp) {
            g_in.screen = SCREEN_NONE;
            set_captured(g->win, 1);
        }
        break;
    case MENU_QUIT: g->quit = 1; break;
    case MENU_SETTINGS:
        if (g->o.no_vsync && g->st.vsync) g->o.no_vsync = 0; /* turned back on in the menu: a real choice */
        renderer_set_vsync(g->rd, g->st.vsync);
        renderer_set_filtering(g->rd, g->st.filtering);
        renderer_set_smooth_light(g->rd, g->st.smooth_light);
        renderer_set_bloom(g->rd, g->st.bloom);
        renderer_set_shadows(g->rd, g->st.shadows);
        if (g->st.render_distance != g->rd_setting) /* frame_render applies it, between frames */
            g->o.radius = g->rd_setting = g->st.render_distance;
        if (g->st.gpu != g->gpu_setting) { /* a choice in the menu outranks --gpu */
            g->gpu_setting = g->st.gpu;
            g->o.gpu = -1;
            g->gpu_switch = 1;
        }
        set_fullscreen(g, g->st.fullscreen);
        if (g->st.audio_output != g->snd_output) { /* the device's channel count changes with it */
            audio_device_close(g->audio);
            g->audio = NULL;
            sound_set_output(g->snd, g->st.audio_output);
            open_audio(g);
        }
        apply_volumes(g);
        apply_discord(g);
        update_discord(g);
        g->settings_dirty = 1;
        break;
    case MENU_DEBUG_INJURE: health_injure(dh, g->mn.debug_kind, g->mn.debug_part); break;
    case MENU_DEBUG_RESET:
        health_init_varied(dh, g->seed ^ (uint32_t)g->frame * 2654435761u);
        health_settle(dh);
        log_info("debug menu: health reset");
        break;
    default: break;
    }
    if (g->mn.clicked) sound_play(g->snd, SND_UI_CLICK, NULL, 0, 0.7f);
    else if (g->mn.hovered) sound_play(g->snd, SND_UI_HOVER, NULL, 0, 0.4f);
    if (g_in.screen != SCREEN_NONE) g_in.screen = g->mn.screen;
    if (g->settings_dirty && g_in.screen != SCREEN_SETTINGS) {
        if (save_settings(g) != 0) log_warn("could not save settings to %s", g->o.config);
        g->settings_dirty = 0;
    }
}

/* The mouse in UI pixels, or -1 when unknown. */
static void cursor_ui(const game *g, const ui *u, int fb_w, int fb_h, float *mx, float *my)
{
    float wx = 0.0f, wy = 0.0f;
    int ww = 0, wh = 0;
    SDL_GetMouseState(&wx, &wy);
    SDL_GetWindowSize(g->win, &ww, &wh);
    *mx = *my = -1.0f;
    if (ww > 0 && wh > 0) {
        *mx = wx * (float)fb_w / (float)ww / u->scale;
        *my = wy * (float)fb_h / (float)wh / u->scale;
    }
}

/* Chat: the last lines above the hotbar, fading after ten seconds unless
 * the chat is open, and the line being typed. */
static void draw_chat(const game *g, ui *u, int fb_h)
{
    const mp_chat_line *lines = NULL;
    int n = g->mp ? mp_chat(g->mp, &lines) : 0;
    double now = clock_s();
    float y = (float)fb_h / u->scale - 64.0f;
    if (g_in.chat_open) {
        char line[NET_CHAT_MAX + 8] = {0};
        snprintf(line, sizeof line, "> %s_", g_in.chat);
        ui_rect(u, 4, y - 2, 330, 12, ui_rgba(0, 0, 0, 160));
        ui_text(u, 8, y, 1, ui_rgba(255, 255, 255, 255), line);
    }
    for (int i = n - 1; i >= 0; i--) {
        y -= 11.0f;
        double age = now - lines[i].at;
        float a = g_in.chat_open ? 1.0f : (float)fmin(1.0, fmax(0.0, (12.0 - age) / 2.0));
        if (a <= 0.0f) continue;
        char line[NET_NAME_MAX + NET_CHAT_MAX + 8] = {0};
        if (lines[i].who[0]) snprintf(line, sizeof line, "<%s> %s", lines[i].who, lines[i].text);
        else snprintf(line, sizeof line, "* %s", lines[i].text);
        ui_rect(u, 4, y - 2, 330, 11, ui_rgba(0, 0, 0, (int)(110.0f * a)));
        ui_text(u, 8, y, 1, ui_rgba(255, 255, lines[i].who[0] ? 255 : 160, (int)(255.0f * a)), line);
    }
}

/* The 2D overlay: HUD, hotbar, inventory, F3 and menus. Returns the quads. */
static int draw_overlay(game *g, double dt, double alpha)
{
    int max_quads = 0, fb_w = 0, fb_h = 0;
    ui_vertex *uv = renderer_ui_buffer(g->rd, &max_quads, &fb_w, &fb_h);
    ui u = {0};
    ui_begin(&u, uv, max_quads, fb_w, fb_h);
    ui_set_scale(&u, g->st.gui_scale, fb_w, fb_h);
    int on_title = g->backdrop;
    hud_state *hs = &g->hs;
    hs->panel = g_in.panel;
    hs->sel = g_in.sel_part;
    hs->held = NULL;
    hs->no_body = !mode_body(g->pl.mode);
    hs->mode_hint = g->pl.mode == MODE_CREATIVE    ? "Creative: no injuries, instant building"
                    : g->pl.mode == MODE_SPECTATOR ? "Spectator: fly through anything and watch"
                                                   : NULL;
    hs->debug = g_in.debug;
    hs->inv = &g->inv;
    hs->hide_hints = !g->st.show_hints;
    hs->hide_thoughts = !g->st.inner_voice;
    hs->chat = g->mp != NULL;
    hs->sitting = (g->pl.posture.kind == POSTURE_SIT || g->pl.posture.kind == POSTURE_SIT_EDGE) && !g->pl.flying;
    hs->lying = posture_lying(g->pl.posture.kind) && !g->pl.flying && !body_down(g);
    hs->low = g->pl.posture.kind >= POSTURE_KNEEL && g->pl.posture.kind <= POSTURE_PRONE && !g->pl.flying &&
              !body_down(g);
    hud_update(hs, &g->hl, g->in_menu ? 0.0f : (float)dt);
    float mx = 0.0f, my = 0.0f;
    cursor_ui(g, &u, fb_w, fb_h, &mx, &my);
    hs->mx = mx;
    hs->my = my;
    hs->click = g_in.panel && g_in.ui_click && !g->in_menu;
    hs->pick_part = hs->pick_treat = -1;
    if (!on_title) hud_draw(&u, &g->hl, hs);
    if (hs->pick_part >= 0) g_in.sel_part = hs->pick_part;
    if (hs->pick_treat >= 0) g_in.treat = hs->pick_treat;
    /* No hotbar while the heart is stopped: nothing in it answers then. */
    const int stopped = mode_body(g->pl.mode) && health_heart_stopped(&g->hl);
    if (!on_title && !g->hl.dead && !g_in.panel && !g_in.inv_open && !stopped)
        invui_hotbar(&u, &g->iu, &g->inv, (float)dt);
    if (g_in.inv_open && !g->in_menu && !g->hl.dead) {
        invui_input in = {mx,
                          my,
                          g_in.ui_click,
                          g_in.ui_rclick,
                          g_in.keys[SDL_SCANCODE_LSHIFT] || g_in.keys[SDL_SCANCODE_RSHIFT],
                          thermo_stations(g->th, &g->w, g->pl.pos),
                          g->inv_wheel,
                          (float)dt};
        g->inv_wheel = 0.0f;
        invui_result ir = invui_screen(&u, &g->iu, &g->inv, &in);
        if (g->client) {
            /* Shown at once; the host repeats each and has the last word. */
            if (ir.click_slot >= 0)
                mp_client_op(g->mp, (mp_op){MP_OP_CLICK, (uint8_t)ir.click_slot, (uint8_t)ir.click_button,
                                            (uint8_t)ir.click_shift});
            if (ir.crafted >= 0)
                mp_client_op(g->mp, (mp_op){MP_OP_CRAFT, (uint8_t)ir.crafted, (uint8_t)ir.craft_all, 0});
            if (ir.drop.count) mp_client_op(g->mp, (mp_op){MP_OP_DROP_CURSOR, 0, 0, 0});
        } else {
            survival_toss(&g->ph, &g->inv, &g->pl, ir.drop);
        }
        if (ir.crafted >= 0) sound_play(g->snd, SND_CRAFT, NULL, 0, 0.8f);
        else if (ir.changed) sound_play(g->snd, SND_UI_CLICK, NULL, 0, 0.5f);
    }
    if ((g->mp || g_in.chat_open) && !on_title) draw_chat(g, &u, fb_h);
    if (on_title && g->note[0] && g->in_menu)
        ui_text_shadow(&u, 32, (float)fb_h / u.scale - 24.0f, 1, ui_rgba(255, 140, 120, 255), g->note);
    if (g_in.debug && !on_title) draw_debug(g, &u, fb_w, fb_h, alpha);
    if (g->in_menu) run_menu(g, &u, mx, my, dt);
    return u.quads;
}

/* The lights that move (lamps.h): what other players carry, light-giving
 * items lying about, burning creatures and fresh muzzle flashes other
 * than this player's own, which block.frag lights from the eye. */
static void update_lamps(game *g, double now)
{
    if (g->mp) {
        mp_avatar av[NET_MAX_PLAYERS];
        int n = mp_avatars(g->mp, now, 1.0, av, NET_MAX_PLAYERS);
        for (int i = 0; i < n; i++)
            if (!av[i].dead)
                lamps_add(&g->lamps, dv3(av[i].pos.x, av[i].pos.y + 1.2, av[i].pos.z), lightfx_carried(av[i].held));
    }
    for (int i = 0; i < g->ph.item_count; i++)
        lamps_add(&g->lamps, g->ph.items[i].pos, lightfx_carried(g->ph.items[i].id));
    const mobs *ms = g->client ? mp_client_mobs(g->mp) : &g->mobs;
    for (int i = 0; ms && i < ms->count; i++)
        if (ms->m[i].burn_t > 0.0f) {
            dvec3 p = ms->m[i].body.pos;
            lamps_add(&g->lamps, dv3(p.x, p.y + 0.5, p.z), LAMPS_FIRE);
        }
    dvec3 fl[COMBAT_FLASHES];
    int k = combat_flashes(&g->cb, 0, (double)LAMPS_FLASH_S, fl, COMBAT_FLASHES);
    for (int i = 0; i < k; i++) lamps_add(&g->lamps, fl[i], LAMPS_FLASH);
    lamps_end(&g->lamps, &g->w);
}

static void frame_render(game *g, double now, double dt)
{
    update_lamps(g, now);
    if (g_in.want_shot) {
        renderer_request_screenshot(g->rd, "screenshot.png");
        g_in.want_shot = 0;
    }
    if (g->o.screenshot && g->o.frames && g->frame == g->o.frames - 1)
        renderer_request_screenshot(g->rd, g->o.screenshot);
    if (g->gpu_switch) switch_gpu(g);
    if (g->w.grid && g->w.radius != g->o.radius) {
        world_set_radius(&g->w, g->o.radius);
        renderer_set_radius(g->rd, &g->w);
    }
    if (!renderer_begin_frame(g->rd)) {
        jobs_poll(g->js, MESH_UPLOADS_PER_FRAME);
        world_schedule(&g->w);
        SDL_WaitEventTimeout(NULL, 50); /* minimised: wait without taking the events */
        return;
    }
    jobs_poll(g->js, MESH_UPLOADS_PER_FRAME);
    world_schedule(&g->w);
    double alpha = g->acc / PHYS_DT;
    render_view v = build_view(g, now, dt, alpha);
    frame_sound(g, dt, &v);
    v.ui_quads = draw_overlay(g, dt, alpha);
    renderer_end_frame(g->rd, &g->w, &g->ph, &v, alpha);
}

static int cmp_float(const void *a, const void *b)
{
    float x = *(const float *)a, y = *(const float *)b;
    return (x > y) - (x < y);
}

/* The GPU frame times a --frames run sampled: median and range. */
static void log_gpu_times(game *g)
{
    int n = g->gpu_sample_count;
    if (n > 0) {
        qsort(g->gpu_samples, (size_t)n, sizeof *g->gpu_samples, cmp_float);
        log_info("GPU frame time over %d frames: median %.3f ms (min %.3f, max %.3f)", n, (double)g->gpu_samples[n / 2],
                 (double)g->gpu_samples[0], (double)g->gpu_samples[n - 1]);
    }
    mem_free(g->gpu_samples);
    g->gpu_samples = NULL;
}

/* The window title (frame rate and a few counters) and the autosave. */
static void frame_bookkeeping(game *g, double now)
{
    if (g->frame < INT_MAX) g->frame++; /* int overflow is UB; only --frames and the demo read it */
    /* A --frames run measures the GPU once the terrain has streamed in,
     * so shader changes can be compared run against run. */
    if (g->o.frames && g->frame > g->o.frames / 2) {
        if (!g->gpu_samples) g->gpu_samples = mem_calloc((size_t)g->o.frames, sizeof *g->gpu_samples);
        float ms = renderer_stats(g->rd).gpu_ms;
        if (ms > 0.0f && g->gpu_sample_count < g->o.frames) g->gpu_samples[g->gpu_sample_count++] = ms;
    }
    g->fps_frames++;
    if (now - g->title_t >= 0.5) {
        double fps = g->fps_frames / (now - g->title_t);
        g->fps_frames = 0;
        g->title_t = now;
        render_stats rs = renderer_stats(g->rd);
        const item_stack *held = &g->inv.slot[g->inv.selected];
        char title[256] = {0};
        snprintf(title, sizeof title,
                 "hemalith | %.0f fps | %.1f %.1f %.1f | %s%s | draws %d | bodies %d | mesh %u/%u MB", fps, g->pl.pos.x,
                 g->pl.pos.y, g->pl.pos.z, held->count ? item_get(held->id)->name : "empty hand",
                 g->pl.flying ? " | fly" : "", rs.draw_calls, g->ph.body_count, rs.pool_used_kb / 1024,
                 rs.pool_total_kb / 1024);
        SDL_SetWindowTitle(g->win, title);
        update_discord(g);
    }
    if (g->hl.log_count != g->body_logged) {
        /* An injury, a treatment, a change of rhythm, death: what the body
         * went through is saved now and synced, not left to the autosave. */
        g->body_logged = g->hl.log_count;
        g->save_t = now;
        world_save_now(&g->w);
    } else if (now - g->save_t >= AUTOSAVE_SECONDS) {
        g->save_t = now;
        world_save_all(&g->w); /* the player and the columns edited since the last save */
    }
}

static void game_shutdown(game *g)
{
    if (g->settings_dirty && save_settings(g) != 0) log_warn("could not save settings to %s", g->o.config);
    log_info("saving and shutting down");
    discord_destroy(g->dc); /* closing the connection clears the status */
    g->dc = NULL;
    close_world(g);
    audio_device_close(g->audio); /* stops the callback before the mixer goes */
    sound_destroy(g->snd);
    mem_free(g->ents);
    mem_free(g->fx);
    blood_free(g->blood);
    mem_free(g->blood);
    mem_free(g->world_list);
    mem_free(g->world_rows);
    jobs_destroy(g->js);
    renderer_destroy(g->rd);
    SDL_DestroyWindow(g->win);
    SDL_Quit();
}

int main(int argc, char **argv)
{
#if defined(__x86_64__)
    /* Built for x86-64-v3: say so on an older CPU rather than dying on the
     * first AVX2 or FMA instruction with an illegal-instruction signal. */
    __builtin_cpu_init();
    if (!__builtin_cpu_supports("avx2") || !__builtin_cpu_supports("fma") || !__builtin_cpu_supports("bmi2")) {
        fprintf(stderr, "hemalith needs an x86-64-v3 CPU (AVX2, FMA, BMI2: Intel Haswell or AMD Excavator, "
                        "2013, or newer)\n");
        return 1;
    }
#endif
    game *g = &g_game;
    paths_resolve(&g_paths);
    options_io io = {0};
    options_io_default(&io, g_paths.world, g_paths.config);
    options_result parsed = options_parse(&g->o, argc, argv, &io);
    if (parsed != OPTIONS_RUN) return parsed == OPTIONS_DONE ? 0 : 2;
    log_set_color(g->o.log_color);
    sys_detect(&g->sys); /* before the allocator, which it sizes */
    sys_plan(&g->sys, &g->plan);
    mem_init(g->plan.arena_mb);
    sys_log(&g->sys, &g->plan);
    save_db_set_cache_kb(g->plan.sqlite_cache_kb);
    mesher_init();
    use_xdg_paths(&g->o);

    settings_default(&g->st);
    int got = settings_load(&g->st, g->o.config);
    if (got >= 0) log_info("settings from %s", g->o.config);
    /* A first run: pick the view distance for this machine. */
    if (got == SETTINGS_MISSING) g->st.render_distance = g->plan.render_distance;
    g->cfg_keep = got == SETTINGS_UNUSABLE;
    if (g->cfg_keep) log_warn("cannot use %s; playing with default settings and not saving over it", g->o.config);
    if (!g->o.have_radius) g->o.radius = g->st.render_distance;
    g->rd_setting = g->st.render_distance;
    g->gpu_setting = g->st.gpu;
    g->cfg_vsync = g->st.vsync; /* the file's value, kept while --no-vsync overrides it */
    if (!g->o.no_vsync) g->o.vsync = g->st.vsync;
    else g->st.vsync = 0;

    if (g->o.sound_render) return audition_render(g->o.sound_render, g->o.have_seed ? g->o.seed : 1337u) < 0;
    if (g->o.bench) {
        int r = bench_run(g->o.have_seed ? g->o.seed : 1337u);
        if (g->o.mem_stats) mem_print_stats();
        return r;
    }

    g->session_start = (int64_t)time(NULL);
    game_init(g);
    set_fullscreen(g, g->st.fullscreen);
    g->mn.discord_ok = HM_DISCORD_APP_ID[0] != '\0';
    apply_discord(g);
    update_discord(g);
    double prev = clock_s();
    g->title_t = g->save_t = prev;
    while (!g->quit) {
        pump_events(g);
        double now = clock_s();
        double dt = now - prev;
        prev = now;
        debug_frames_push(&g->dframes, (float)(dt * 1000.0));
        if (dt > 0.25) dt = 0.25;
        if (g_in.toggle_fullscreen) {
            g->st.fullscreen = !g->fullscreen;
            set_fullscreen(g, g->st.fullscreen);
            g->settings_dirty = 1;
            g_in.toggle_fullscreen = 0;
        }
        if (g_in.focus_changed) {
            apply_volumes(g);
            g_in.focus_changed = 0;
        }
        if (g_in.resized) {
            renderer_on_resize(g->rd);
            g_in.resized = 0;
        }
        if (g->mp) {
            mp_poll(g->mp, now);
            const char *why = NULL;
            if (mp_ended(g->mp, &why)) {
                /* The host left or dropped us: back to the menus, saying why. */
                snprintf(g->note, sizeof g->note, "Session ended: %s", why);
                close_world(g);
                open_world(g, NULL, 1);
                g_in.inv_open = g_in.panel = 0;
                menu_open(&g->mn, SCREEN_TITLE);
                g_in.screen = SCREEN_TITLE;
            }
        }
        g_in.playing = !g->backdrop && !g->client;
        if (g_in.chat_send) {
            int ours = g_in.chat_len && g_in.chat[0] == '/' && game_command(g, g_in.chat);
            if (g_in.chat_len && !ours) {
                if (g->mp) mp_say(g->mp, g_in.chat);
                else notice(g, "Commands: /npc [injuries], /npc clear");
            }
            g_in.chat_open = g_in.chat_send = g_in.chat_len = 0;
            g_in.chat[0] = '\0';
        }
        frame_menus(g, dt);
        player_input in = frame_input(g, now, dt);
        frame_simulate(g, &in, dt);
        frame_interact(g, dt);
        if (g->o.demo) demo_step(&g->w, &g->ph, g->fx, &g->pl, &g->demo, g->frame);
        stream_world(g);
        frame_render(g, now, dt);
        if (g->mp) mp_flush(g->mp, now);
        g_in.ui_click = g_in.ui_rclick = g_in.ui_up = g_in.ui_dn = g_in.ui_left = g_in.ui_right = g_in.ui_enter =
            g_in.ui_back = g_in.ui_letter = g_in.ui_backspace = g_in.text_len = 0;
        frame_bookkeeping(g, now);
        discord_poll(g->dc, now);
        if (g->o.frames && g->frame >= g->o.frames) break;
        /* Frame limit with VSync off: sleep out the rest of the frame. The
         * physics accumulator reads the clock, so it is unaffected. */
        if (!g->st.vsync && g->st.max_fps > 0) {
            int fps = g->st.max_fps < SETTINGS_FPS_MIN ? SETTINGS_FPS_MIN : g->st.max_fps;
            os_sleep(now + 1.0 / fps - clock_s());
        }
    }
    log_gpu_times(g);
    game_shutdown(g);
    if (g->o.mem_stats) mem_print_stats();
    return 0;
}
