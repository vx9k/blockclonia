#include "menu.h"
#include "anim.h"
#include "gamemode.h"
#include "health.h"
#include "palette.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ROW_H 18.0f

/* Per-frame layout state. Items are numbered in drawing order; that number
 * is what keyboard focus and the hover animations refer to. */
typedef struct {
    menu *m;
    ui *u;
    const menu_input *in;
    int n;             /* next item number */
    int activate;      /* item activated by the keyboard this frame, -1 none */
    int adjust;        /* -1/+1 for the focused item (Left/Right) */
    int mouse_moved;
    int text_focus;    /* the focused item is a text field (set while laying out) */
    int focus0;        /* the focus before this frame's arrow keys */
    menu_action action;
} ctx;

void menu_init(menu *m)
{
    memset(m, 0, sizeof *m);
    m->screen = SCREEN_TITLE;
    m->back_to = SCREEN_TITLE;
    m->drag = -1;
    m->last_mx = m->last_my = -1.0f;
}

void menu_open(menu *m, int screen)
{
    if (screen == SCREEN_SETTINGS || screen == SCREEN_CONTROLS) {
        if (m->screen == SCREEN_TITLE || m->screen == SCREEN_PAUSE) m->back_to = m->screen;
    }
    m->screen = screen;
    m->age = 0.0f;
    m->focus = screen == SCREEN_SETTINGS ? SETTINGS_TABS : 0; /* past the tabs, on the first setting */
    if (screen == SCREEN_DELETE_WORLD) m->focus = 1; /* Cancel: a stray Enter keeps the world */
    m->note[0] = '\0';
    m->drag = -1;
    for (int i = 0; i < MENU_MAX_ITEMS; i++) m->hover[i] = 0.0f;
}

static int over(const ctx *c, float x, float y, float w, float h)
{
    return c->in->mx >= x && c->in->mx < x + w && c->in->my >= y && c->in->my < y + h;
}

/* Entry animation: items slide in from the left, one after another. */
static float entry(const ctx *c, int i, float *dx)
{
    float t = ease_out_cubic((c->m->age - 0.035f * (float)i) / 0.28f);
    *dx = -(1.0f - t) * 14.0f;
    return t;
}

/* Common item bookkeeping: hover moves the focus, the highlight eases in. */
static int item(ctx *c, float x, float y, float w, float h, int *hot)
{
    int i = c->n++;
    *hot = over(c, x, y, w, h);
    if (*hot && c->mouse_moved) c->m->focus = i;
    if (i >= 0 && i < MENU_MAX_ITEMS)
        c->m->hover[i] = anim_approach(c->m->hover[i], c->m->focus == i ? 1.0f : 0.0f, 18.0f, c->in->dt);
    return i;
}

static float hover_of(const ctx *c, int i) { return i >= 0 && i < MENU_MAX_ITEMS ? c->m->hover[i] : 0.0f; }

/* The item frame shared by buttons and setting rows: a dark cell whose
 * border warms to the monitor green, with an accent bar sliding in. */
static void cell(ui *u, float x, float y, float w, float h, float hv, float a)
{
    ui_rect(u, x, y, w, h, ui_alpha(pal_mix(ui_rgba(18, 17, 17, 215), C_FILL_RED, hv), a));
    ui_frame(u, x, y, w, h, 1, ui_alpha(pal_mix(C_BORDER, C_ACCENT, hv * 0.85f), a));
    if (hv > 0.02f) ui_rect(u, x + 1, y + 1, 2.0f * hv + 0.01f, h - 2, ui_alpha(C_ACCENT, a * hv));
}

static int button(ctx *c, float x, float y, float w, const char *label)
{
    int hot = 0;
    int i = item(c, x, y, w, ROW_H, &hot);
    float dx = 0.0f, a = entry(c, i, &dx);
    float hv = hover_of(c, i);
    cell(c->u, x + dx, y, w, ROW_H, hv, a);
    ui_text(c->u, x + dx + 8 + 3.0f * hv, y + 6, 1, ui_alpha(pal_mix(C_TEXT, C_HEAD, hv), a), label);
    int pressed = (hot && c->in->click) || c->activate == i;
    c->m->clicked |= pressed;
    return pressed;
}

static int slider(ctx *c, float x, float y, float w, const char *label, int *v, int lo, int hi, int step,
                  const char *unit)
{
    int hot = 0;
    int i = item(c, x, y, w, ROW_H, &hot);
    float dx = 0.0f, a = entry(c, i, &dx);
    float hv = hover_of(c, i);
    int old = *v;
    const float tx = x + 8, tw = w - 16;
    if (hot && c->in->click) {
        c->m->drag = i;
        c->m->clicked = 1;
    }
    if (c->m->drag == i) {
        if (!c->in->mouse_down) {
            c->m->drag = -1;
        } else {
            float t = anim_clamp01((c->in->mx - tx) / tw);
            int nv = lo + (int)lroundf(t * (float)(hi - lo) / (float)step) * step;
            *v = nv < lo ? lo : (nv > hi ? hi : nv);
        }
    }
    if (c->m->focus == i && c->adjust) {
        int nv = *v + c->adjust * step;
        *v = nv < lo ? lo : (nv > hi ? hi : nv);
    }
    cell(c->u, x + dx, y, w, ROW_H, hv, a);
    ui_text(c->u, x + dx + 8 + 3.0f * hv, y + 4, 1, ui_alpha(pal_mix(C_TEXT, C_HEAD, hv), a), label);
    char b[32] = {0};
    snprintf(b, sizeof b, "%d%s", *v, unit);
    ui_text(c->u, x + dx + w - 8 - ui_text_width(b, 1), y + 4, 1, ui_alpha(C_ACCENT, a), b);
    float t = (float)(*v - lo) / (float)(hi - lo);
    ui_rect(c->u, tx + dx, y + ROW_H - 5, tw, 2, ui_alpha(C_BACK, a));
    ui_rect(c->u, tx + dx, y + ROW_H - 5, tw * t, 2, ui_alpha(pal_mix(C_DIM, C_ACCENT, 0.4f + 0.6f * hv), a));
    ui_rect(c->u, tx + dx + tw * t - 1, y + ROW_H - 7, 3, 6, ui_alpha(C_HEAD, a));
    return *v != old;
}

static int cycle(ctx *c, float x, float y, float w, const char *label, int *v, const char *const *names, int count)
{
    int hot = 0;
    int i = item(c, x, y, w, ROW_H, &hot);
    float dx = 0.0f, a = entry(c, i, &dx);
    float hv = hover_of(c, i);
    int old = *v;
    if ((hot && c->in->click) || c->activate == i) {
        *v = (*v + 1) % count;
        c->m->clicked = 1;
    }
    if (c->m->focus == i && c->adjust) *v = (*v + c->adjust + count) % count;
    cell(c->u, x + dx, y, w, ROW_H, hv, a);
    ui_text(c->u, x + dx + 8 + 3.0f * hv, y + 6, 1, ui_alpha(pal_mix(C_TEXT, C_HEAD, hv), a), label);
    const char *name = names[*v < 0 || *v >= count ? 0 : *v];
    char b[48] = {0};
    snprintf(b, sizeof b, hv > 0.5f ? "< %s >" : "%s", name);
    ui_text(c->u, x + dx + w - 8 - ui_text_width(b, 1), y + 6, 1, ui_alpha(C_ACCENT, a), b);
    return *v != old;
}

/* ------------------------------------------------------------ title */

/* A lead II complex, for the trace under the logo: P, QRS, T. */
static float ecg_shape(float p)
{
    float v = 0.12f * expf(-powf((p - 0.12f) / 0.035f, 2.0f));
    v -= 0.15f * expf(-powf((p - 0.235f) / 0.012f, 2.0f));
    v += 1.0f * expf(-powf((p - 0.26f) / 0.014f, 2.0f));
    v -= 0.25f * expf(-powf((p - 0.285f) / 0.013f, 2.0f));
    v += 0.28f * expf(-powf((p - 0.5f) / 0.06f, 2.0f));
    return v;
}

static void ecg_sweep(ui *u, float x, float y, float w, float h, double time, float a)
{
    const float sweep = 2.4f, beat = 70.0f; /* s per sweep, px per beat */
    float cursor = (float)fmod(time / (double)sweep, 1.0) * w;
    int cols = (int)w;
    float prev = 0.0f;
    for (int cx = 0; cx < cols; cx++) {
        float behind = fmodf(cursor - (float)cx + w, w);
        if (behind > w - 14.0f) { /* the blank gap ahead of the cursor */
            prev = 0.0f;
            continue;
        }
        float v = ecg_shape(fmodf((float)cx, beat) / beat);
        float lo = v < prev ? v : prev, hi = v > prev ? v : prev;
        prev = v;
        float fade = 1.0f - 0.75f * behind / w;
        float y0 = y + h * 0.7f - hi * h * 0.7f, y1 = y + h * 0.7f - lo * h * 0.7f;
        ui_rect(u, x + (float)cx, y0, 1, y1 - y0 < 1.0f ? 1.0f : y1 - y0, ui_alpha(C_ACCENT, a * fade));
    }
    /* The bright writing head. */
    float v = ecg_shape(fmodf(cursor, beat) / beat);
    ui_rect(u, x + cursor - 1, y + h * 0.7f - v * h * 0.7f - 1, 3, 3, ui_alpha(C_HEAD, a));
}

static void title_screen(ctx *c)
{
    ui *u = c->u;
    menu *m = c->m;
    float fade = ease_out_cubic(m->age / 0.6f);
    /* Darken the left of the slowly turning world so the text reads. */
    uint32_t dark = ui_rgba(8, 7, 7, (int)(225.0f * fade)), clear = ui_rgba(8, 7, 7, 0);
    ui_rect(u, 0, 0, u->w * 0.2f, u->h, dark);
    ui_rect4(u, u->w * 0.2f, 0, u->w * 0.5f, u->h, dark, clear, clear, dark);
    ui_rect(u, 0, 0, u->w, u->h, ui_rgba(0, 0, 0, (int)(50.0f * fade)));

    const float x0 = 32.0f, y0 = floorf(u->h * 0.17f);
    const char *logo = "HEMALITH";
    float lx = x0;
    for (int i = 0; logo[i]; i++) {
        const char ch[2] = {logo[i], 0};
        float t = ease_out_back((m->age - 0.05f * (float)i) / 0.45f);
        float bob = sinf((float)m->time * 1.6f + (float)i * 0.55f) * 1.2f;
        float ly = y0 + bob - (1.0f - t) * 10.0f;
        uint32_t col = i < 4 ? C_ACCENT : C_STONE; /* HEMA, blood; LITH, stone */
        ui_text_shadow(u, lx, ly, 5, ui_alpha(col, anim_clamp01(t)), ch);
        lx += (float)(UI_CELL_W * 5);
    }
    float logo_w = ui_text_width(logo, 5);
    ecg_sweep(u, x0, y0 + 46, logo_w, 18, m->time, fade);
    ui_text_shadow(u, x0, y0 + 70, 1, ui_alpha(C_DIM, fade), "Real physics. A body that works like one.");

    float by = y0 + 96;
    if (button(c, x0, by, 150, "Play")) {
        m->host_pick = 0;
        menu_open(m, SCREEN_WORLDS);
        c->action = MENU_WORLDS;
    }
    if (button(c, x0, by + 22, 150, "Multiplayer")) {
        menu_open(m, SCREEN_MULTIPLAYER);
        c->action = MENU_MP;
    }
    if (button(c, x0, by + 44, 150, "Settings")) menu_open(m, SCREEN_SETTINGS);
    if (button(c, x0, by + 66, 150, "Controls")) menu_open(m, SCREEN_CONTROLS);
    if (button(c, x0, by + 88, 150, "Quit")) c->action = MENU_QUIT;

    ui_text_shadow(u, 6, u->h - 12, 1, ui_alpha(C_DIM, fade), m->footer);
    const char *keys = "Arrows + Enter or mouse   F2: screenshot";
    ui_text_shadow(u, u->w - 6 - ui_text_width(keys, 1), u->h - 12, 1, ui_alpha(C_DIM, fade * 0.8f), keys);
}

/* ------------------------------------------------------------ panels */

/* A centred panel that grows in from 96% with the screen's fade. */
static void panel(ui *u, float age, float w, float h, float *x, float *y, const char *title)
{
    float t = ease_out_cubic(age / 0.22f);
    float s = 0.96f + 0.04f * t;
    float pw = w * s, ph = h * s;
    *x = floorf((u->w - w) * 0.5f);
    *y = floorf((u->h - h) * 0.5f);
    float px = (u->w - pw) * 0.5f, py = (u->h - ph) * 0.5f;
    ui_rect(u, px, py, pw, ph, ui_alpha(C_PANEL, t));
    ui_frame(u, px, py, pw, ph, 1, ui_alpha(C_BORDER, t));
    ui_text(u, *x + 8, *y + 6, 1, ui_alpha(C_HEAD, t), title);
    ui_rect(u, px + 1, *y + 16, pw - 2, 1, ui_alpha(C_BORDER, t));
}

static void pause_screen(ctx *c)
{
    ui *u = c->u;
    menu *m = c->m;
    ui_rect(u, 0, 0, u->w, u->h, ui_rgba(0, 0, 0, (int)(150.0f * ease_out_cubic(m->age / 0.25f))));
    float x = 0.0f, y = 0.0f;
    float h = m->can_open ? 184.0f : 162.0f;
    const float w = 200;
    if (m->can_switch) h += 22.0f;
    panel(u, m->age, w, h, &x, &y, "PAUSED");
    if (m->status[0]) ui_text_wrap(u, x + 8, y + 22, w - 16, 2, 1, C_DIM, m->status);
    float by = y + 46, bw = w - 16;
    if (button(c, x + 8, by, bw, "Resume")) c->action = MENU_RESUME;
    if (m->can_open) {
        by += 22;
        if (button(c, x + 8, by, bw, "Open to other players")) c->action = MENU_MP_OPEN;
    }
    if (m->can_switch) {
        by += 22;
        char label[48] = {0};
        snprintf(label, sizeof label, "Mode: %s", m->mode_now ? m->mode_now : "?");
        if (button(c, x + 8, by, bw, label)) c->action = MENU_MODE;
    }
    if (button(c, x + 8, by + 22, bw, "Settings")) menu_open(m, SCREEN_SETTINGS);
    if (button(c, x + 8, by + 44, bw, "Controls")) menu_open(m, SCREEN_CONTROLS);
    if (button(c, x + 8, by + 66, bw, "Save and quit to title")) c->action = MENU_TO_TITLE;
    if (button(c, x + 8, by + 88, bw, "Quit game")) c->action = MENU_QUIT;
}

static void backdrop(ctx *c)
{
    /* Settings and controls sit over whatever opened them. */
    if (c->m->back_to == SCREEN_TITLE) {
        ui_rect(c->u, 0, 0, c->u->w, c->u->h, ui_rgba(8, 7, 7, 190));
    } else {
        ui_rect(c->u, 0, 0, c->u->w, c->u->h, ui_rgba(0, 0, 0, 150));
    }
}

/* A tab heading: highlighted when it is the open one. */
static int tab_button(ctx *c, float x, float y, float w, const char *label, int active)
{
    int hot = 0;
    int i = item(c, x, y, w, ROW_H, &hot);
    float dx = 0.0f, a = entry(c, i, &dx);
    float hv = hover_of(c, i);
    ui *u = c->u;
    ui_rect(u, x, y, w, ROW_H, ui_alpha(active ? C_FILL_RED : ui_rgba(18, 17, 17, 200), a));
    ui_frame(u, x, y, w, ROW_H, 1, ui_alpha(pal_mix(C_BORDER, C_ACCENT, active ? 1.0f : hv * 0.7f), a));
    ui_text(u, x + (w - ui_text_width(label, 1)) * 0.5f, y + 6, 1, ui_alpha(active ? C_HEAD : C_TEXT, a), label);
    if (c->m->focus == i && c->adjust) c->m->tab = (c->m->tab + c->adjust + SETTINGS_TABS) % SETTINGS_TABS;
    return (hot && c->in->click) || c->activate == i;
}

static int settings_video(ctx *c, settings *s, float rx, float ry, float rw)
{
    static const char *const ONOFF[] = {"Off", "On"};
    int changed = 0;
    changed |= slider(c, rx, ry, rw, "Field of view", &s->fov, SETTINGS_FOV_MIN, SETTINGS_FOV_MAX, 1, UI_CH_DEGREE);
    changed |= cycle(c, rx, ry + 20, rw, "View bobbing", &s->view_bob, ONOFF, 2);
    changed |= cycle(c, rx, ry + 40, rw, "Sprint FOV effect", &s->fov_effects, ONOFF, 2);
    changed |= slider(c, rx, ry + 60, rw, "Render distance", &s->render_distance, SETTINGS_RD_MIN, SETTINGS_RD_MAX, 1,
                      "");
    changed |= cycle(c, rx, ry + 80, rw, "Texture filtering (distance)", &s->filtering, ONOFF, 2);
    changed |= slider(c, rx, ry + 100, rw, "Brightness (nights)", &s->brightness, 0, 100, 5, "%");
    changed |= cycle(c, rx, ry + 120, rw, "Smooth lighting", &s->smooth_light, ONOFF, 2);
    static const char *const BLOOM[] = {"Off", "On", "Auto"}; /* BLOOM_OFF, BLOOM_ON, BLOOM_AUTO */
    changed |= cycle(c, rx, ry + 140, rw, "Bloom", &s->bloom, BLOOM, 3);
    changed |= cycle(c, rx, ry + 160, rw, "Light flicker", &s->flicker, ONOFF, 2);
    /* SHADOW_OFF, SHADOW_ON, SHADOW_AUTO, as bloom's */
    changed |= cycle(c, rx, ry + 180, rw, "Sun shadows", &s->shadows, BLOOM, 3);
    changed |= cycle(c, rx, ry + 200, rw, "Leaves and grass sway", &s->sway, ONOFF, 2);
    changed |= slider(c, rx, ry + 220, rw, "Third-person distance (F5)", &s->camera_distance, SETTINGS_CAM_MIN,
                      SETTINGS_CAM_MAX, 1, " m");
    static const char *const SIDES[] = {"Centre", "Right", "Left"}; /* CAM_SIDE_* */
    changed |= cycle(c, rx, ry + 240, rw, "Third-person shoulder (V)", &s->camera_side, SIDES, 3);
    return changed;
}

/* The frame-rate limits offered; any value in range loads, and the cycle
 * starts from the nearest one. */
static const int FPS_STEPS[] = {0, 30, 60, 90, 120, 144, 165, 240};
#define FPS_COUNT ((int)(sizeof FPS_STEPS / sizeof FPS_STEPS[0]))

static int settings_display(ctx *c, settings *s, float rx, float ry, float rw)
{
    static const char *const ONOFF[] = {"Off", "On"};
    static const char *const GUI[] = {"Auto", "1x", "2x", "3x", "4x"};
    static const char *const FPS[FPS_COUNT] = {"Unlimited", "30", "60", "90", "120", "144", "165", "240"};
    int changed = 0;
    changed |= cycle(c, rx, ry, rw, "Fullscreen", &s->fullscreen, ONOFF, 2);
    changed |= cycle(c, rx, ry + 20, rw, "VSync", &s->vsync, ONOFF, 2);
    int k = 0;
    for (int i = 1; i < FPS_COUNT; i++)
        if (abs(FPS_STEPS[i] - s->max_fps) < abs(FPS_STEPS[k] - s->max_fps)) k = i;
    if (cycle(c, rx, ry + 40, rw, s->vsync ? "Frame limit (VSync off)" : "Frame limit", &k, FPS, FPS_COUNT)) {
        s->max_fps = FPS_STEPS[k];
        changed = 1;
    }
    changed |= cycle(c, rx, ry + 60, rw, "GUI scale", &s->gui_scale, GUI, SETTINGS_GUI_MAX + 1);
    /* "Auto", then each GPU by name; a GPU no longer there shows as Auto. */
    const menu *m = c->m;
    const char *names[MENU_GPUS + 1] = {"Auto"};
    int n = 1, g = 0;
    for (int i = 0; i < m->gpu_count && i < MENU_GPUS; i++) {
        if (m->gpu_values[i] == s->gpu) g = n;
        names[n++] = m->gpu_names[i];
    }
    if (n > 2 && cycle(c, rx, ry + 80, rw, "GPU", &g, names, n)) {
        s->gpu = g ? m->gpu_values[g - 1] : 0;
        changed = 1;
    }
    return changed;
}

static int settings_controls(ctx *c, settings *s, float rx, float ry, float rw)
{
    static const char *const ONOFF[] = {"Off", "On"};
    static const char *const SPRINT[] = {"Hold", "Toggle"};
    int changed = 0;
    changed |= slider(c, rx, ry, rw, "Mouse sensitivity", &s->sensitivity, SETTINGS_SENS_MIN, SETTINGS_SENS_MAX, 5,
                      "%");
    changed |= cycle(c, rx, ry + 20, rw, "Invert mouse", &s->invert_y, ONOFF, 2);
    changed |= cycle(c, rx, ry + 40, rw, "Sprint", &s->sprint_toggle, SPRINT, 2);
    changed |= cycle(c, rx, ry + 60, rw, "Key hints", &s->show_hints, ONOFF, 2);
    changed |= cycle(c, rx, ry + 80, rw, "Inner voice", &s->inner_voice, ONOFF, 2);
    static const char *const COLLAPSE[] = {"Stay in head", "Behind the body", "Look around"}; /* COLLAPSE_* */
    changed |= cycle(c, rx, ry + 100, rw, "Camera on collapse", &s->collapse_camera, COLLAPSE, 3);
    if (c->m->discord_ok) changed |= cycle(c, rx, ry + 120, rw, "Discord status", &s->discord, ONOFF, 2);
    return changed;
}

static int settings_audio(ctx *c, settings *s, float rx, float ry, float rw)
{
    static const char *const ONOFF[] = {"Off", "On"};
    int changed = 0;
    changed |= slider(c, rx, ry, rw, "Master volume", &s->volume_master, 0, 100, 5, "%");
    changed |= slider(c, rx, ry + 20, rw, "Effects", &s->volume_effects, 0, 100, 5, "%");
    changed |= slider(c, rx, ry + 40, rw, "Ambience (wind, water, fire)", &s->volume_ambient, 0, 100, 5, "%");
    changed |= slider(c, rx, ry + 60, rw, "Interface", &s->volume_ui, 0, 100, 5, "%");
    changed |= slider(c, rx, ry + 80, rw, "Body (heartbeat, breathing)", &s->volume_body, 0, 100, 5, "%");
    changed |= cycle(c, rx, ry + 100, rw, "Mute in background", &s->mute_unfocused, ONOFF, 2);
    static const char *const OUTPUT[] = {"Headphones", "Stereo speakers", "5.1 speakers", "7.1 speakers"};
    changed |= cycle(c, rx, ry + 120, rw, "Output", &s->audio_output, OUTPUT, 4);
    return changed;
}

static void settings_screen(ctx *c, settings *s)
{
    ui *u = c->u;
    menu *m = c->m;
    backdrop(c);
    float x = 0.0f, y = 0.0f;
    const float w = 300, h = 336;
    panel(u, m->age, w, h, &x, &y, "SETTINGS");
    static const char *const TABS[SETTINGS_TABS] = {"Video", "Display", "Controls", "Audio"};
    float tw = (w - 16 - 4.0f * (SETTINGS_TABS - 1)) / (float)SETTINGS_TABS;
    for (int t = 0; t < SETTINGS_TABS; t++)
        if (tab_button(c, x + 8 + (float)t * (tw + 4), y + 22, tw, TABS[t], m->tab == t)) m->tab = t;
    float rx = x + 8, rw = w - 16, ry = y + 48;
    int changed = 0;
    if (m->tab == 0) changed = settings_video(c, s, rx, ry, rw);
    else if (m->tab == 1) changed = settings_display(c, s, rx, ry, rw);
    else if (m->tab == 2) changed = settings_controls(c, s, rx, ry, rw);
    else changed = settings_audio(c, s, rx, ry, rw);
    if (button(c, x + w - 8 - 90, y + h - 8 - ROW_H, 90, "Done")) menu_open(m, m->back_to);
    if (changed) c->action = MENU_SETTINGS;
}

static void controls_screen(ctx *c)
{
    ui *u = c->u;
    menu *m = c->m;
    backdrop(c);
    float x = 0.0f, y = 0.0f;
    const float w = 420, h = 24 + 12 * 24 + 8 + ROW_H + 8;
    panel(u, m->age, w, h, &x, &y, "CONTROLS");
    static const char *const KEYS[][2] = {
        {"W A S D", "Walk"},
        {"Ctrl / double-tap W", "Sprint"},
        {"Shift (hold)", "Crouch: sneak, won't fall off"},
        {"C", "Sit down / stand up (Space too)"},
        {"X / Alt+A D", "Go down a step / roll over"},
        {"Space", "Jump, swim up; hold: give up"},
        {"F", "Fly (creative)"},
        {"Left click (hold)", "Break / strike / fire"},
        {"Right click", "Place / use / aim (hold)"},
        {"Middle click", "Pick block"},
        {"1-9 / scroll", "Hotbar slot"},
        {"Q", "Drop item (Ctrl: stack)"},
        {"Tab / I", "Inventory and crafting"},
        {"H / G / J", "Health panel / vest / shock"},
        {"[ ] K Y", "Vest: turn the knob, charge, sync"},
        {"U / Z  - =", "Compressor: on / start; depth"},
        {"E / R", "Eat / drink"},
        {"B (hold)", "Bear down (Valsalva)"},
        {"F2 / F11", "Screenshot / fullscreen"},
        {"F3 / F4", "Debug (K: injuries) / muscles"},
        {"F5", "Camera: first, behind, front"},
        {"V", "Swap shoulder (camera behind)"},
        {"T / Esc", "Chat and commands (/npc) / pause"},
    };
    const int n = (int)(sizeof KEYS / sizeof KEYS[0]);
    for (int i = 0; i < n; i++) {
        int col = i / 12, row = i % 12; /* two columns: 12 rows hold every key */
        float kx = x + 8 + (float)col * 206, ky = y + 24 + (float)row * 24;
        float t = ease_out_cubic((m->age - 0.02f * (float)i) / 0.3f);
        ui_rect(u, kx, ky, 198, 20, ui_alpha(ui_rgba(255, 255, 255, 10), t));
        ui_text(u, kx + 4, ky + 3, 1, ui_alpha(C_ACCENT, t), KEYS[i][0]);
        ui_text(u, kx + 4, ky + 11, 1, ui_alpha(C_TEXT, t), KEYS[i][1]);
    }
    if (button(c, x + w - 8 - 90, y + h - 8 - ROW_H, 90, "Back")) menu_open(m, m->back_to);
}

/* Trigger any injury the body model supports, plus a heal/reset: for
 * testing bleeding, fractures, burns, organ failure and the rest without
 * having to get hurt first. The left side is the body: a figure whose
 * parts are clicked to pick them, tinted by how badly each is hurt, with
 * the organs and the whole body below it. The right side lists only what
 * fits the picked target. Opened straight from gameplay (K, with the F3
 * overlay up), so it has no back_to to return to: Back and Esc both just
 * resume. Doesn't touch health.h's health struct: main.c fills the
 * severities and the status line, and MENU_DEBUG_INJURE hands back an
 * index into HEALTH_DEBUG_KINDS through m->debug_kind. */
_Static_assert(HDBG_TARGET_COUNT <= MENU_DEBUG_TARGETS, "raise MENU_DEBUG_TARGETS");
/* Every target, the longest page of entries, Heal and Back each hold a
 * hover slot; 16 is more than any target's page. */
_Static_assert(HDBG_TARGET_COUNT + 16 + 2 <= MENU_MAX_ITEMS, "raise MENU_MAX_ITEMS for the debug health screen");

static const uint32_t SEV_COL[4] = {PAL_SEV0, PAL_SEV1, PAL_SEV2, PAL_SEV3};

/* One pickable target: a part of the figure (no label) or an organ row. */
static void debug_target(ctx *c, float x, float y, float w, float h, int target, const char *label)
{
    menu *m = c->m;
    int hot = 0;
    int i = item(c, x, y, w, h, &hot);
    float dx = 0.0f, a = entry(c, i, &dx);
    float hv = hover_of(c, i);
    int sel = m->debug_target == target;
    uint32_t sev = SEV_COL[m->debug_sev[target] & 3u];
    if (label) {
        cell(c->u, x + dx, y, w, h, sel ? 1.0f : hv, a);
        ui_rect(c->u, x + dx + 7, y + 6, 6, 6, ui_alpha(sev, a));
        ui_text(c->u, x + dx + 17, y + 6, 1, ui_alpha(pal_mix(C_TEXT, C_HEAD, hv), a), label);
    } else {
        /* A limb is its severity colour, dim when fine so a hurt part
         * stands out at a glance. */
        float lit = m->debug_sev[target] ? 0.85f : 0.35f;
        ui_rect(c->u, x + dx, y, w, h, ui_alpha(pal_mix(C_BACK, sev, lit + 0.15f * hv), a));
        ui_frame(c->u, x + dx, y, w, h, 1, ui_alpha(sel ? C_HEAD : pal_mix(C_BORDER, C_ACCENT, hv), a));
    }
    if (sel && label) ui_frame(c->u, x + dx, y, w, h, 1, ui_alpha(C_HEAD, a));
    if ((hot && c->in->click) || c->activate == i) {
        m->debug_target = target;
        m->debug_part = health_debug_target_part(target);
        c->m->clicked = 1;
    }
}

static void debug_health_screen(ctx *c)
{
    ui *u = c->u;
    menu *m = c->m;
    ui_rect(u, 0, 0, u->w, u->h, ui_rgba(0, 0, 0, (int)(150.0f * ease_out_cubic(m->age / 0.25f))));
    if (m->debug_target < 0 || m->debug_target >= HDBG_TARGET_COUNT) m->debug_target = 0;
    float x = 0.0f, y = 0.0f;
    const float w = 620, h = 304;
    char title[48] = {0};
    snprintf(title, sizeof title, "DEBUG: HEALTH%s%s", m->debug_who[0] ? " - " : "", m->debug_who);
    panel(u, m->age, w, h, &x, &y, title);

    /* The figure, facing the viewer: the body's left is on screen right. */
    const float lw = 150, cx = x + 8 + lw * 0.5f, fy = y + 24;
    static const struct {
        float x, y, w, h;
    } FIG[BP_COUNT] = {
        [BP_HEAD] = {-12, 0, 24, 24},   [BP_CHEST] = {-22, 27, 44, 40}, [BP_ABDOMEN] = {-22, 70, 44, 30},
        [BP_LARM] = {25, 27, 14, 66},   [BP_RARM] = {-39, 27, 14, 66},  [BP_LLEG] = {2, 103, 19, 70},
        [BP_RLEG] = {-21, 103, 19, 70},
    };
    for (int p = 0; p < BP_COUNT; p++) debug_target(c, cx + FIG[p].x, fy + FIG[p].y, FIG[p].w, FIG[p].h, p, NULL);
    ui_text(u, x + 8, fy + 178, 1, C_DIM, "ORGANS");
    const float ow = (lw - 4) * 0.5f;
    for (int o = 0; o < ORG_COUNT; o++) {
        const int col = o % 2, row = o / 2; /* two to a row */
        debug_target(c, x + 8 + (float)col * (ow + 4), fy + 190 + (float)row * ROW_H, ow, ROW_H, HDBG_TARGET_ORGAN + o,
                     health_debug_target_name(HDBG_TARGET_ORGAN + o));
    }
    debug_target(c, x + 8, fy + 190 + 3 * ROW_H + 4, lw, ROW_H, HDBG_TARGET_BODY,
                 health_debug_target_name(HDBG_TARGET_BODY));

    /* What is wrong with the target, then what can be done to it. */
    const float rx = x + 8 + lw + 12, rw = w - (rx - x) - 8;
    ui_rect(u, rx - 6, y + 20, 1, h - 26, C_BORDER);
    ui_text(u, rx, y + 22, 1, SEV_COL[m->debug_sev[m->debug_target] & 3u], health_debug_target_name(m->debug_target));
    ui_text(u, rx, y + 34, 1, C_TEXT, m->debug_status);
    const float bw = (rw - 6) * 0.5f;
    int shown = 0;
    for (int i = 0; i < HEALTH_DEBUG_COUNT; i++) {
        if (!health_debug_fits(i, m->debug_target)) continue;
        const int col = shown % 2, row = shown / 2; /* two to a row */
        float bx = rx + (float)col * (bw + 6), by = y + 50 + (float)row * ROW_H;
        shown++;
        if (button(c, bx, by, bw, HEALTH_DEBUG_KINDS[i].label)) {
            m->debug_kind = i;
            c->action = MENU_DEBUG_INJURE;
        }
    }
    float by = y + h - 8 - ROW_H;
    if (button(c, rx, by, bw, "Heal (reset to new)")) c->action = MENU_DEBUG_RESET;
    if (button(c, rx + bw + 6, by, bw, "Back")) c->action = MENU_RESUME;
}

/* ------------------------------------------------------------ worlds */

#define WORLD_ROWS 7

/* A one-line text field: typing goes to the focused one. Only printable
 * ASCII up to cap - 1 bytes is taken, which is what the font draws and
 * what world names allow. Returns 1 when Enter is pressed on it. */
static int text_field(ctx *c, float x, float y, float w, const char *label, char *buf, size_t cap, const char *hint)
{
    int hot = 0;
    int i = item(c, x, y, w, ROW_H, &hot);
    float dx = 0.0f, a = entry(c, i, &dx);
    float hv = hover_of(c, i);
    int focused = c->m->focus == i;
    if (hot && c->in->click) c->m->focus = i;
    cell(c->u, x + dx, y, w, ROW_H, hv, a);
    ui_text(c->u, x + dx + 8, y + 6, 1, ui_alpha(C_DIM, a), label);
    size_t len = strlen(buf);
    if (focused) {
        c->text_focus = 1;
        for (int k = 0; k < c->in->text_len; k++) {
            char ch = c->in->text[k];
            if (ch >= 0x20 && ch <= 0x7e && len + 1 < cap) {
                buf[len++] = ch;
                buf[len] = '\0';
            }
        }
        if (c->in->backspace && len > 0) buf[--len] = '\0';
    }
    float tx = x + dx + 64;
    if (len) ui_text(c->u, tx, y + 6, 1, ui_alpha(C_TEXT, a), buf);
    else if (!focused) ui_text(c->u, tx, y + 6, 1, ui_alpha(C_DIM, a * 0.6f), hint);
    if (focused && fmod(c->m->time, 1.0) < 0.6) {
        float cx = tx + ui_text_width(buf, 1) + 1;
        ui_rect(c->u, cx, y + 4, 1, 10, ui_alpha(C_ACCENT, a));
    }
    return c->activate == i;
}

/* A scrolling list of up to WORLD_ROWS two-line rows from y, with *sel
 * and *scroll kept in range. Returns the row picked (a second click on
 * the selected row, or Enter), whether or not it is playable; -1 if none. */
static int list_rows(ctx *c, float x, float y, float w, const menu_world *rows, int n, int *sel, int *scroll)
{
    ui *u = c->u;
    menu *m = c->m;
    int picked = -1;
    if (*sel >= n) *sel = n - 1;
    if (*sel < 0) *sel = 0;
    /* Keep the selection in view; the keyboard moves it past the edges. */
    if (*sel < *scroll) *scroll = *sel;
    if (*sel >= *scroll + WORLD_ROWS) *scroll = *sel - WORLD_ROWS + 1;
    int shown = n - *scroll < WORLD_ROWS ? n - *scroll : WORLD_ROWS;
    for (int r = 0; r < shown; r++) {
        int k = *scroll + r;
        const menu_world *wd = &rows[k];
        float ry = y + (float)r * 22;
        int hot = 0;
        int i = item(c, x, ry, w, 20, &hot);
        float dx = 0.0f, a = entry(c, i, &dx);
        int is_sel = k == *sel;
        float hv = fmaxf(hover_of(c, i), is_sel ? 0.6f : 0.0f);
        cell(u, x + dx, ry, w, 20, hv, a);
        uint32_t col = wd->playable ? pal_mix(C_TEXT, C_HEAD, hv) : C_DIM;
        ui_text(u, x + 8 + dx, ry + 3, 1, ui_alpha(col, a), wd->name);
        ui_text(u, x + 8 + dx, ry + 11, 1, ui_alpha(C_DIM, a), wd->detail);
        if (m->focus == i) *sel = k;
        if (hot && c->in->click) {
            if (is_sel) picked = k;
            *sel = k;
        }
        if (c->activate == i) picked = k;
    }
    /* Arrowing off the first or last shown row scrolls the list instead
     * of leaving it; the focus stays on the edge row. */
    if (c->in->down && c->focus0 == shown - 1 && *sel + 1 < n) {
        (*sel)++;
        m->focus = shown - 1;
    } else if (c->in->up && c->focus0 == 0 && *scroll > 0) {
        (*sel)--;
        m->focus = 0;
    }
    return picked;
}

static void worlds_screen(ctx *c)
{
    ui *u = c->u;
    menu *m = c->m;
    backdrop(c);
    float x = 0.0f, y = 0.0f;
    const float w = 360, h = 244;
    panel(u, m->age, w, h, &x, &y, m->host_pick ? "HOST A WORLD" : "WORLDS");
    int n = m->world_count;
    if (n == 0) ui_text(u, x + 8, y + 28, 1, C_DIM, "No worlds yet. Create one to start.");
    /* A second click on the selected row plays it. */
    int picked = list_rows(c, x + 8, y + 22, w - 16, m->worlds, n, &m->world_sel, &m->world_scroll);
    if (picked >= 0 && m->worlds[picked].playable) c->action = MENU_WORLD_PLAY;
    float by = y + h - 8 - ROW_H, bw = (w - 16 - 5 * 4) / 6;
    int have = n > 0 && m->world_sel < n;
    if (button(c, x + 8, by, bw, "Play") && have && m->worlds[m->world_sel].playable) c->action = MENU_WORLD_PLAY;
    if (button(c, x + 8 + (bw + 4), by, bw, "Create")) {
        m->text_name[0] = m->text_seed[0] = '\0';
        menu_open(m, SCREEN_CREATE_WORLD);
    }
    if (button(c, x + 8 + 2 * (bw + 4), by, bw, "Rename") && have) {
        snprintf(m->text_name, sizeof m->text_name, "%s", m->worlds[m->world_sel].name);
        menu_open(m, SCREEN_RENAME_WORLD);
    }
    if (button(c, x + 8 + 3 * (bw + 4), by, bw, "Backups") && have) {
        m->backup_sel = m->backup_scroll = 0;
        menu_open(m, SCREEN_BACKUPS);
        c->action = MENU_WORLD_BACKUPS;
    }
    if (button(c, x + 8 + 4 * (bw + 4), by, bw, "Delete") && have) menu_open(m, SCREEN_DELETE_WORLD);
    if (button(c, x + 8 + 5 * (bw + 4), by, bw, "Back")) menu_open(m, m->host_pick ? SCREEN_MULTIPLAYER : SCREEN_TITLE);
    if (m->note[0]) ui_text(u, x + 8, by - 12, 1, C_ART, m->note);
}

static void backups_screen(ctx *c)
{
    ui *u = c->u;
    menu *m = c->m;
    backdrop(c);
    float x = 0.0f, y = 0.0f;
    const float w = 360, h = 244;
    panel(u, m->age, w, h, &x, &y, "BACKUPS");
    const char *name = m->world_sel < m->world_count ? m->worlds[m->world_sel].name : "";
    ui_text(u, x + 8, y + 22, 1, C_DIM, name);
    int n = m->backup_count;
    if (n == 0)
        ui_text_wrap(u, x + 8, y + 40, w - 16, 2, 1, C_DIM,
                     "No backups yet. One is kept each time the world is played.");
    int picked = list_rows(c, x + 8, y + 34, w - 16, m->backups, n, &m->backup_sel, &m->backup_scroll);
    float by = y + h - 8 - ROW_H, bw = (w - 16 - 4) / 2;
    ui_text(u, x + 8, by - 24, 1, C_DIM, "Restoring first backs up the world as it is now.");
    if (m->note[0]) ui_text(u, x + 8, by - 12, 1, C_ART, m->note);
    if ((button(c, x + 8, by, bw, "Restore") || picked >= 0) && n > 0) c->action = MENU_WORLD_RESTORE;
    if (button(c, x + 8 + bw + 4, by, bw, "Back")) menu_open(m, SCREEN_WORLDS);
}

static void multiplayer_screen(ctx *c)
{
    static const char *const CONNECT[] = {"to each other", "to me only"};
    ui *u = c->u;
    menu *m = c->m;
    backdrop(c);
    float x = 0.0f, y = 0.0f;
    const float w = 320, h = 150;
    panel(u, m->age, w, h, &x, &y, "MULTIPLAYER");
    int join = text_field(c, x + 8, y + 24, w - 16, "Name", m->text_player, sizeof m->text_player, "your name");
    join |= text_field(c, x + 8, y + 46, w - 16, "Address", m->text_addr, sizeof m->text_addr,
                       "192.168.1.20 or host:port");
    cycle(c, x + 8, y + 68, w - 16, "Hosting: players connect", &m->client_server, CONNECT, 2);
    if (m->note[0]) ui_text_wrap(u, x + 8, y + 92, w - 16, 2, 1, C_ART, m->note);
    float by = y + h - 8 - ROW_H, bw = (w - 16 - 2 * 4) / 3;
    join |= button(c, x + 8, by, bw, "Join");
    if (button(c, x + 8 + bw + 4, by, bw, "Host a world")) {
        m->host_pick = 1;
        menu_open(m, SCREEN_WORLDS);
        c->action = MENU_WORLDS;
    }
    if (button(c, x + 8 + 2 * (bw + 4), by, bw, "Back")) menu_open(m, SCREEN_TITLE);
    if (join && m->screen == SCREEN_MULTIPLAYER) c->action = MENU_MP_JOIN;
}

static void create_world_screen(ctx *c)
{
    ui *u = c->u;
    menu *m = c->m;
    backdrop(c);
    float x = 0.0f, y = 0.0f;
    const float w = 300, h = 168;
    panel(u, m->age, w, h, &x, &y, "CREATE WORLD");
    int go = text_field(c, x + 8, y + 24, w - 16, "Name", m->text_name, sizeof m->text_name, "New world");
    go |= text_field(c, x + 8, y + 46, w - 16, "Seed", m->text_seed, sizeof m->text_seed, "random");
    /* Survival, creative or hardcore; a spectator world makes no sense to
     * start in. Hardcore never allows cheats. */
    char label[48] = {0};
    float hw = (w - 16 - 4) / 2;
    snprintf(label, sizeof label, "Mode: %s", mode_name(m->new_mode));
    if (button(c, x + 8, y + 70, hw, label))
        m->new_mode = m->new_mode == MODE_HARDCORE ? MODE_SURVIVAL : m->new_mode + 1;
    if (m->new_mode == MODE_HARDCORE) m->new_cheats = 0;
    snprintf(label, sizeof label, "Allow cheats: %s", m->new_cheats ? "On" : "Off");
    if (button(c, x + 8 + hw + 4, y + 70, hw, label) && m->new_mode != MODE_HARDCORE) m->new_cheats = !m->new_cheats;
    ui_text(u, x + 8, y + 94, 1, C_DIM,
            m->new_mode == MODE_CREATIVE   ? "Fly, build freely, no body to look after."
            : m->new_mode == MODE_HARDCORE ? "One life. After death, you can only watch."
                                           : "Gather, build and stay alive.");
    if (m->note[0]) ui_text(u, x + 8, y + 108, 1, C_ART, m->note);
    float by = y + h - 8 - ROW_H, bw = hw;
    go |= button(c, x + 8, by, bw, "Create");
    if (button(c, x + 8 + bw + 4, by, bw, "Cancel")) menu_open(m, SCREEN_WORLDS);
    if (go && m->screen == SCREEN_CREATE_WORLD) c->action = MENU_WORLD_CREATE;
}

static void rename_world_screen(ctx *c)
{
    ui *u = c->u;
    menu *m = c->m;
    backdrop(c);
    float x = 0.0f, y = 0.0f;
    const float w = 300, h = 102;
    panel(u, m->age, w, h, &x, &y, "RENAME WORLD");
    int go = text_field(c, x + 8, y + 24, w - 16, "Name", m->text_name, sizeof m->text_name, "");
    if (m->note[0]) ui_text(u, x + 8, y + 48, 1, C_ART, m->note);
    float by = y + h - 8 - ROW_H, bw = (w - 16 - 4) / 2;
    go |= button(c, x + 8, by, bw, "Rename");
    if (button(c, x + 8 + bw + 4, by, bw, "Cancel")) menu_open(m, SCREEN_WORLDS);
    if (go && m->screen == SCREEN_RENAME_WORLD) c->action = MENU_WORLD_RENAME;
}

static void delete_world_screen(ctx *c)
{
    ui *u = c->u;
    menu *m = c->m;
    backdrop(c);
    float x = 0.0f, y = 0.0f;
    const float w = 300, h = 96;
    panel(u, m->age, w, h, &x, &y, "DELETE WORLD");
    char line[128] = {0};
    const char *name = m->world_sel < m->world_count ? m->worlds[m->world_sel].name : "";
    snprintf(line, sizeof line, "Delete \"%s\"? This cannot be undone.", name);
    ui_text_wrap(u, x + 8, y + 24, w - 16, 2, 1, C_TEXT, line);
    if (m->note[0]) ui_text(u, x + 8, y + 46, 1, C_ART, m->note);
    float by = y + h - 8 - ROW_H, bw = (w - 16 - 4) / 2;
    if (button(c, x + 8, by, bw, "Delete")) c->action = MENU_WORLD_DELETE;
    if (button(c, x + 8 + bw + 4, by, bw, "Cancel")) menu_open(m, SCREEN_WORLDS);
}

menu_action menu_frame(menu *m, ui *u, const menu_input *in, settings *s)
{
    /* A text field types W/A/S/D and Space; only the arrows, Tab and
     * Enter move or act while one has the focus. */
    menu_input typed = {0};
    if (m->text_focus && in->letter_nav) {
        typed = *in;
        typed.up = typed.down = typed.left = typed.right = typed.enter = 0;
        in = &typed;
    }
    ctx c = {m, u, in, 0, -1, 0, 0, 0, m->focus, MENU_NONE};
    int focus0 = m->focus, screen0 = m->screen, tab0 = m->tab;
    m->clicked = m->hovered = 0;
    m->age += in->dt;
    m->time += (double)in->dt;
    c.mouse_moved = in->mx >= 0.0f && (fabsf(in->mx - m->last_mx) + fabsf(in->my - m->last_my) > 0.5f);
    m->last_mx = in->mx;
    m->last_my = in->my;

    if (m->items > 0) {
        if (in->up) m->focus = (m->focus + m->items - 1) % m->items;
        if (in->down) m->focus = (m->focus + 1) % m->items;
        if (m->focus >= m->items) m->focus = 0;
    }
    if (in->enter) c.activate = m->focus;
    c.adjust = in->right - in->left;

    int screen = m->screen;
    switch (screen) {
    case SCREEN_TITLE: title_screen(&c); break;
    case SCREEN_PAUSE: pause_screen(&c); break;
    case SCREEN_SETTINGS: settings_screen(&c, s); break;
    case SCREEN_CONTROLS: controls_screen(&c); break;
    case SCREEN_DEBUG_HEALTH: debug_health_screen(&c); break;
    case SCREEN_WORLDS: worlds_screen(&c); break;
    case SCREEN_CREATE_WORLD: create_world_screen(&c); break;
    case SCREEN_RENAME_WORLD: rename_world_screen(&c); break;
    case SCREEN_BACKUPS: backups_screen(&c); break;
    case SCREEN_DELETE_WORLD: delete_world_screen(&c); break;
    case SCREEN_MULTIPLAYER: multiplayer_screen(&c); break;
    default: break;
    }
    m->text_focus = c.text_focus;
    /* The screen functions can switch screens through c.m. */
    /* cppcheck-suppress knownConditionTrueFalse */
    if (m->screen == screen) m->items = c.n;
    else m->items = 0; /* switched: the new screen lays out next frame */

    if (in->back && c.action == MENU_NONE && m->screen == screen) {
        if (screen == SCREEN_PAUSE || screen == SCREEN_DEBUG_HEALTH) c.action = MENU_RESUME;
        else if (screen == SCREEN_SETTINGS || screen == SCREEN_CONTROLS) menu_open(m, m->back_to);
        else if (screen == SCREEN_WORLDS) menu_open(m, m->host_pick ? SCREEN_MULTIPLAYER : SCREEN_TITLE);
        else if (screen == SCREEN_MULTIPLAYER) menu_open(m, SCREEN_TITLE);
        else if (screen >= SCREEN_CREATE_WORLD && screen <= SCREEN_DELETE_WORLD) menu_open(m, SCREEN_WORLDS);
    }
    m->hovered = m->focus != focus0 && m->screen == screen0 && m->items > 0;
    m->clicked |= m->screen != screen0 || m->tab != tab0;
    return c.action;
}
