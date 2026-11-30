/* Layout regressions for the health HUD and the H panel: the readouts
 * that sit at a fixed distance from the right edge of their box, and the
 * H panel fitting the screen at every GUI scale. Drawing only reads the
 * body, so these set it to the widest readouts directly rather than
 * playing out a scenario. Also the one-line condition (hud_condition)
 * read from the same alerts. */
#include "debug.h"
#include "hud.h"
#include "mem.h"
#include "test_util.h"
#include "ui.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    float x0, y0, x1, y1;
} box;

static const ui_vertex *quad_v(const ui *u, int q) { return u->v + (size_t)q * 4; }

static box quad_box(const ui *u, int q)
{
    const ui_vertex *v = quad_v(u, q);
    box b = {v[0].x, v[0].y, v[0].x, v[0].y};
    for (int k = 1; k < 4; k++) {
        b.x0 = fminf(b.x0, v[k].x);
        b.y0 = fminf(b.y0, v[k].y);
        b.x1 = fmaxf(b.x1, v[k].x);
        b.y1 = fmaxf(b.y1, v[k].y);
    }
    return b;
}

/* Text samples the font; fills sample the atlas's one white texel. */
static int is_glyph(const ui *u, int q) { return quad_v(u, q)[0].u != quad_v(u, q)[1].u; }

/* No quad of a glyph drawn with its baseline in [y0, y1) (screen pixels)
 * reaches past x1 (screen pixels): the fixed-position readouts that used
 * to run off the edge of their backdrop box at wide values. */
static int row_overflows(const ui *u, int mine, float y0, float y1, float x1)
{
    for (int q = 0; q < mine; q++) {
        if (!is_glyph(u, q)) continue;
        box b = quad_box(u, q);
        float cy = (b.y0 + b.y1) * 0.5f;
        if (cy >= y0 && cy < y1 && b.x1 > x1 + 0.5f) return 1;
    }
    return 0;
}

static int any_off_screen(const ui *u, int mine, int fb_w, int fb_h)
{
    for (int q = 0; q < mine; q++) {
        box b = quad_box(u, q);
        if (b.x0 < -0.5f || b.y0 < -0.5f || b.x1 > (float)fb_w + 0.5f || b.y1 > (float)fb_h + 0.5f) return 1;
    }
    return 0;
}

/* The widest the vitals strip ever gets: 3-digit blood pressure both
 * ways, SpO2 and wetness pinned at 100%, and a radiant heat readout. */
static health *widest_vitals(void)
{
    health *h = new_body(90);
    health_env e = calm_env();
    live(h, &e, 1.0);
    h->hr = 190.0f;
    h->sbp = 200.0f;
    h->dbp = 120.0f;
    h->spo2_shown = h->sao2 = 1.0f;
    h->wet = 1.0f;
    h->air_temp = -40.0f;
    h->radiant = 25000.0f;
    return h;
}

typedef struct {
    int w, h, gui;
} screen_size;

static const screen_size SIZES[] = {
    {640, 360, 0}, {800, 600, 0}, {1280, 720, 0}, {1920, 1080, 0}, {960, 540, 2}, {1920, 1080, 4},
};

/* Regression for the SpO2/wet readouts in the vitals strip: they draw
 * right-aligned to the box's own edge now, whatever their width, instead
 * of at a fixed offset that "SpO2 100%" and "Wet 100%" ran past. */
static void test_vitals_fits(void)
{
    health *h = widest_vitals();
    hud_state s;
    memset(&s, 0, sizeof s);
    ui_vertex *mem = mem_alloc(sizeof(ui_vertex) * 4 * 512);
    for (size_t i = 0; i < sizeof SIZES / sizeof SIZES[0]; i++) {
        const screen_size *sz = &SIZES[i];
        for (int debug = 0; debug < 2; debug++) {
            s.debug = debug;
            ui u;
            ui_begin(&u, mem, 512, sz->w, sz->h);
            ui_set_scale(&u, sz->gui, sz->w, sz->h);
            hud_draw(&u, h, &s);
            const float x = 4, y = debug ? DEBUG_LEFT_BOTTOM : 4, w = 152;
            float edge = (x + w) * u.scale;
            CHECK(!row_overflows(&u, u.quads, (y + 2) * u.scale, (y + 11) * u.scale, edge));  /* BP / SpO2 */
            CHECK(!row_overflows(&u, u.quads, (y + 42) * u.scale, (y + 51) * u.scale, edge)); /* Air / Wet */
            CHECK(u.overflow == 0);
        }
    }
    mem_free(mem);
    mem_free(h);
}

/* Regression for the monitor's arterial pressure readout: three-digit
 * systolic and diastolic once ran past the monitor's own frame. It now
 * lives on the vest's screen, the panel's right-hand column. */
static void test_monitor_bp_fits(void)
{
    health *h = widest_vitals();
    health_vest_wear(h);
    hud_state s;
    memset(&s, 0, sizeof s);
    s.panel = 1;
    ui_vertex *mem = mem_alloc(sizeof(ui_vertex) * 4 * 8192);
    for (size_t i = 0; i < sizeof SIZES / sizeof SIZES[0]; i++) {
        const screen_size *sz = &SIZES[i];
        ui u;
        ui_begin(&u, mem, 8192, sz->w, sz->h);
        ui_set_scale(&u, sz->gui, sz->w, sz->h);
        /* Mirrors panel()'s own fit, 632 x 352 (the most a 640 x 360
         * window holds), to know where the screen lands: the device's
         * column is the last 218 px but an 8 px margin, its screen 10 px
         * inside that, and the pressure row 82 px down it. */
        ui probe = u;
        ui_fit(&probe, 632.0f + 8.0f, 352.0f + 8.0f);
        float x0 = floorf((probe.w - 632.0f) * 0.5f), y0 = floorf((probe.h - 352.0f) * 0.5f);
        float sx = x0 + 632.0f - 8.0f - 218.0f + 10.0f, sy = y0 + 20.0f + 10.0f;
        float edge = (sx + 218.0f - 20.0f) * probe.scale;
        hud_draw(&u, h, &s);
        CHECK(!row_overflows(&u, u.quads, (sy + 80.0f) * probe.scale, (sy + 90.0f) * probe.scale, edge));
        CHECK(!any_off_screen(&u, u.quads, sz->w, sz->h));
        CHECK(u.overflow == 0);
    }
    mem_free(mem);
    mem_free(h);
}

/* The HUD starts under the F3 overlay's left column; it must stay above
 * DEBUG_LEFT_BOTTOM with every optional line showing. */
static void test_debug_left_bottom(void)
{
    ui_vertex *mem = mem_alloc(sizeof(ui_vertex) * 4 * 4096);
    debug_frames frames;
    memset(&frames, 0, sizeof frames);
    debug_info d;
    memset(&d, 0, sizeof d);
    d.frames = &frames;
    d.gpu = "GPU";
    d.versions = "versions";
    d.api = "api";
    d.audio = "audio";
    ui u;
    ui_begin(&u, mem, 4096, 1280, 720);
    debug_draw(&u, &d);
    float bottom = 0.0f;
    for (int q = 0; q < u.quads; q++) {
        box b = quad_box(&u, q);
        if (b.x0 < 8.0f * u.scale) bottom = fmaxf(bottom, b.y1 / u.scale); /* the left column's strips */
    }
    CHECK(bottom > 50.0f && bottom <= DEBUG_LEFT_BOTTOM);
    mem_free(mem);
}

/* main.c fills a 128-byte versions line (allocator, SDL, Vulkan, driver);
 * the longest one still draws as one line, so the HUD below keeps its place. */
static void test_debug_long_versions(void)
{
    ui_vertex *mem = mem_alloc(sizeof(ui_vertex) * 4 * 4096);
    debug_frames frames;
    memset(&frames, 0, sizeof frames);
    char versions[128] = {0};
    memset(versions, 'v', sizeof versions - 1);
    const char *head = "mimalloc 3.6.1  SDL 3.4.20  Vulkan 1.4.341";
    for (size_t i = 0; head[i] != '\0'; i++) versions[i] = head[i];
    debug_info d;
    memset(&d, 0, sizeof d);
    d.frames = &frames;
    d.gpu = "GPU";
    d.versions = versions;
    d.api = "api";
    d.audio = "audio";
    ui u;
    ui_begin(&u, mem, 4096, 1280, 720);
    debug_draw(&u, &d);
    float bottom = 0.0f;
    for (int q = 0; q < u.quads; q++) {
        box b = quad_box(&u, q);
        if (b.x0 < 8.0f * u.scale) bottom = fmaxf(bottom, b.y1 / u.scale);
    }
    CHECK(u.quads > 127);
    CHECK(bottom > 50.0f && bottom <= DEBUG_LEFT_BOTTOM);
    mem_free(mem);
}

/* ui_fit drops to the largest whole scale that holds a view. */
static void test_ui_fit(void)
{
    ui u;
    ui_begin(&u, NULL, 0, 960, 540);
    ui_set_scale(&u, 2, 960, 540);
    CHECK(u.w == 480.0f && u.h == 270.0f);
    ui_fit(&u, 636.0f, 356.0f);
    CHECK(u.scale == 1.0f && u.w == 960.0f && u.h == 540.0f);
    ui_begin(&u, NULL, 0, 1920, 1080);
    ui_set_scale(&u, 4, 1920, 1080);
    ui_fit(&u, 636.0f, 356.0f);
    CHECK(u.scale == 3.0f && u.w == 640.0f && u.h == 360.0f);
    ui_begin(&u, NULL, 0, 1280, 720);
    ui_fit(&u, 636.0f, 356.0f); /* already fits: unchanged */
    CHECK(u.scale == 2.0f && u.w == 640.0f);
    ui_begin(&u, NULL, 0, 500, 300);
    ui_fit(&u, 636.0f, 356.0f); /* too small even at 1: stays at 1 */
    CHECK(u.scale == 1.0f && u.w == 500.0f);
}

/* The one-line condition shown outside the game (Discord's status). */
static void test_condition(void)
{
    char buf[128] = {0};
    health *h = new_body(7);
    hud_condition(h, buf, sizeof buf);
    CHECK(strcmp(buf, "Healthy") == 0);

    health_arrest(h, RHYTHM_VF);
    hud_condition(h, buf, sizeof buf);
    CHECK(strncmp(buf, "Dead man walking (CARDIAC ARREST", 32) == 0);

    h->dead = 1;
    h->cause = DEATH_BLOOD_LOSS;
    hud_condition(h, buf, sizeof buf);
    CHECK(strcmp(buf, health_death_text(DEATH_BLOOD_LOSS)) == 0);
    mem_free(h);

    /* A bleeding arm reads as hurt, naming the bleeding. */
    h = new_body(7);
    health_env e = calm_env();
    health_cut(h, BP_LARM, 0.6f, 0, 0.0f);
    live(h, &e, 2.0);
    hud_condition(h, buf, sizeof buf);
    CHECK(strncmp(buf, "Healthy", 7) != 0 && strstr(buf, "Bleeding") != NULL);
    mem_free(h);
}

/* The glyph quads drawn in colour c, whatever their alpha. */
static int glyphs_in(const ui *u, uint32_t c, float *y_min, float *y_max)
{
    int n = 0;
    *y_min = 1e9f;
    *y_max = -1e9f;
    for (int q = 0; q < u->quads; q++) {
        if (!is_glyph(u, q) || (quad_v(u, q)[0].rgba & 0xFFFFFFu) != (c & 0xFFFFFFu)) continue;
        n++;
        *y_min = fminf(*y_min, quad_v(u, q)[0].y);
        *y_max = fmaxf(*y_max, quad_v(u, q)[0].y);
    }
    return n;
}

/* The voice in its colour: level when sober, riding a wave when drunk,
 * with red and cyan ghosts when the brain is short of oxygen. */
static void test_thought_style_drawn(void)
{
    health *h = new_body(63);
    hud_state s;
    memset(&s, 0, sizeof s);
    snprintf(s.voice.now.text, sizeof s.voice.now.text, "So cold. So very cold.");
    s.voice.now.voice = VOICE_BODY;
    s.voice.now.feeling = FEEL_COLD;
    s.voice.now.age = 1.0f;
    s.voice.now.life = 6.0f;
    thought_style st = thoughts_style(&s.voice.now, h);
    const uint32_t icy = ui_rgba(st.r, st.g, st.b, 255);
    ui_vertex *mem = mem_alloc(sizeof(ui_vertex) * 4 * 4096);
    ui u;
    float lo = 0.0f, hi = 0.0f;
    ui_begin(&u, mem, 4096, 1280, 720);
    hud_draw(&u, h, &s);
    CHECK(glyphs_in(&u, icy, &lo, &hi) == 18 && hi - lo < 0.5f);
    CHECK(glyphs_in(&u, ui_rgba(255, 60, 60, 127), &lo, &hi) == 0);

    h->bac = 2.5f;
    ui_begin(&u, mem, 4096, 1280, 720);
    hud_draw(&u, h, &s);
    CHECK(glyphs_in(&u, icy, &lo, &hi) == 18 && hi - lo > 2.0f * u.scale);

    h->bac = 0.0f;
    h->sao2 = 0.6f;
    int ghosts = 0;
    for (int f = 0; f < 10; f++) {
        s.voice.now.age = 1.0f + 0.1f * (float)f;
        ui_begin(&u, mem, 4096, 1280, 720);
        hud_draw(&u, h, &s);
        ghosts += glyphs_in(&u, ui_rgba(255, 60, 60, 127), &lo, &hi);
    }
    CHECK(ghosts > 10);
    s.hide_thoughts = 1;
    ui_begin(&u, mem, 4096, 1280, 720);
    hud_draw(&u, h, &s);
    CHECK(glyphs_in(&u, icy, &lo, &hi) == 0);
    mem_free(mem);
    mem_free(h);
}

/* A dying, unresponsive player is told how to give up, and the counter
 * shows once Space is held; nothing shows for a body that isn't dying. */
static void test_give_up_line(void)
{
    health *h = new_body(9);
    health_env e = calm_env();
    health_arrest(h, RHYTHM_VF);
    live(h, &e, 25.0);
    CHECK(health_dying(h));
    hud_state s;
    memset(&s, 0, sizeof s);
    ui_vertex *mem = mem_alloc(sizeof(ui_vertex) * 4 * 4096);
    ui u;
    float lo = 0.0f, hi = 0.0f;
    const uint32_t hint = ui_rgba(120, 120, 135, 150), count = ui_rgba(200, 120, 120, 220);

    ui_begin(&u, mem, 4096, 1280, 720);
    hud_draw(&u, h, &s); /* not marked dying by the game: no line */
    CHECK(glyphs_in(&u, hint, &lo, &hi) == 0 && glyphs_in(&u, count, &lo, &hi) == 0);

    s.dying = 1;
    ui_begin(&u, mem, 4096, 1280, 720);
    hud_draw(&u, h, &s);
    CHECK(glyphs_in(&u, hint, &lo, &hi) > 0); /* "Hold Space to give up" */
    CHECK(glyphs_in(&u, count, &lo, &hi) == 0);

    s.give_up = 2.5f;
    ui_begin(&u, mem, 4096, 1280, 720);
    hud_draw(&u, h, &s);
    CHECK(glyphs_in(&u, hint, &lo, &hi) == 0);
    CHECK(glyphs_in(&u, count, &lo, &hi) > 0); /* "Giving up... 3" */

    /* Dead: the death screen, no counter. */
    health_give_up(h);
    CHECK(h->dead);
    ui_begin(&u, mem, 4096, 1280, 720);
    hud_draw(&u, h, &s);
    CHECK(glyphs_in(&u, count, &lo, &hi) == 0);
    mem_free(mem);
    mem_free(h);
}

/* Quads hud_draw makes for a body out cold in asystole, with or without
 * the vest, with the panel left open: -1 if any lands off the screen. */
static int out_cold_quads(int vest, ui_vertex *mem)
{
    health *h = new_body(81);
    if (vest) health_vest_wear(h);
    health_arrest(h, RHYTHM_ASYSTOLE);
    health_env e = calm_env();
    for (int i = 0; health_awake(h) && i < 30 * 60; i++) health_step(h, &e, PHYS_DT);
    live(h, &e, 20.0);
    hud_state s;
    memset(&s, 0, sizeof s);
    s.panel = 1;
    ui u;
    ui_begin(&u, mem, 4096, 1280, 720);
    ui_set_scale(&u, 2, 1280, 720);
    hud_draw(&u, h, &s);
    const int n = health_awake(h) || any_off_screen(&u, u.quads, 1280, 720) ? -1 : u.quads;
    mem_free(h);
    return n;
}

/* How wide the opaque black masks over the arrest view's ECG are, in
 * pixels: the tunnel it is seen through closing. */
static float tunnel_closed(const health *h, ui_vertex *mem)
{
    hud_state s;
    memset(&s, 0, sizeof s);
    ui u;
    ui_begin(&u, mem, 4096, 1280, 720);
    ui_set_scale(&u, 2, 1280, 720);
    hud_draw(&u, h, &s);
    float w = 0.0f;
    for (int q = 0; q < u.quads; q++) {
        const box b = quad_box(&u, q);
        if (quad_v(&u, q)[0].rgba == ui_rgba(0, 0, 0, 255) && b.x1 - b.x0 < 640.0f && b.y1 - b.y0 < 200.0f)
            w += b.x1 - b.x0;
    }
    return w;
}

/* Where the arrest view's text sits: the sum of its glyph positions. */
static float arrest_text_x(const health *h, hud_state *s, ui_vertex *mem)
{
    ui u;
    ui_begin(&u, mem, 4096, 1280, 720);
    ui_set_scale(&u, 2, 1280, 720);
    hud_draw(&u, h, s);
    float x = 0.0f;
    for (int q = 0; q < u.quads; q++) x += quad_box(&u, q).x0;
    return x;
}

/* The drift out cold follows the frame clock, not the 60 Hz body: it
 * moves while the body has not stepped at all. */
static void test_arrest_drift_smooth(void)
{
    ui_vertex *mem = mem_alloc(sizeof(ui_vertex) * 4 * 4096);
    health *h = new_body(83);
    health_vest_wear(h);
    health_arrest(h, RHYTHM_ASYSTOLE);
    health_env e = calm_env();
    for (int i = 0; health_awake(h) && i < 30 * 60; i++) health_step(h, &e, PHYS_DT);
    live(h, &e, 40.0);
    hud_state s;
    memset(&s, 0, sizeof s);
    hud_update(&s, h, 1.0f / 144.0f);
    const float a = arrest_text_x(h, &s, mem);
    hud_update(&s, h, 0.25f);
    const float b = arrest_text_x(h, &s, mem);
    CHECK(health_panel_drift(h) > 0.2f);
    CHECK(fabsf(a - b) > 0.01f);
    mem_free(h);
    mem_free(mem);
}

/* The tunnel is open as consciousness goes and narrows as the brain
 * starves, so the ECG is not a fixed sliver from the first frame. */
static void test_arrest_tunnel(void)
{
    ui_vertex *mem = mem_alloc(sizeof(ui_vertex) * 4 * 4096);
    health *h = new_body(82);
    health_vest_wear(h);
    health_arrest(h, RHYTHM_ASYSTOLE);
    health_env e = calm_env();
    for (int i = 0; health_awake(h) && i < 30 * 60; i++) health_step(h, &e, PHYS_DT);
    const float first = tunnel_closed(h, mem);
    live(h, &e, 60.0);
    const float later = tunnel_closed(h, mem);
    CHECK(!health_awake(h) && first < 100.0f && later > first + 300.0f);
    mem_free(h);
    mem_free(mem);
}

/* Out cold with the vest on, its screen replaces the panel; without the
 * vest only the depth word is left. */
static void test_arrest_view(void)
{
    ui_vertex *mem = mem_alloc(sizeof(ui_vertex) * 4 * 4096);
    const int with = out_cold_quads(1, mem), without = out_cold_quads(0, mem);
    CHECK(with > 0 && without > 0 && with > without + 30);
    mem_free(mem);
}

/* ------------------------------------------------- the vest's device */

/* Where panel() puts the device on a 1280 x 720 screen, in logical
 * pixels: it mirrors the panel's fit and grid (632 x 352, 8 px margins
 * and gutters, columns 216, 166 and 218 wide, the device from 20 px down
 * to 5 px above the buttons' rule). */
typedef struct {
    float x, y, w, hh, scale;
} device_at;

static device_at device_where(ui_vertex *mem)
{
    ui u;
    ui_begin(&u, mem, 16, 1280, 720);
    ui_fit(&u, 632.0f + 8.0f, 352.0f + 8.0f);
    const float x0 = floorf((u.w - 632.0f) * 0.5f), y0 = floorf((u.h - 352.0f) * 0.5f);
    device_at d = {x0 + 8 + 216 + 8 + 166 + 8, y0 + 20, 218, 0, u.scale};
    d.hh = (y0 + 352 - 32) - 5 - d.y;
    return d;
}

/* The panel drawn once, with the mouse at (mx, my) and, if click, a click
 * there; returns what it picked. */
static int panel_click(ui *u, ui_vertex *mem, int max_quads, const health *h, float mx, float my, int click)
{
    hud_state s;
    memset(&s, 0, sizeof s);
    s.panel = 1;
    s.mx = mx;
    s.my = my;
    s.click = click;
    ui_begin(u, mem, max_quads, 1280, 720);
    hud_draw(u, h, &s);
    return s.pick_treat;
}

/* The device's colours, as hud.c draws them. */
#define T_PHOS ui_rgba(109, 255, 155, 255)
#define T_PLATE ui_rgba(53, 59, 42, 255)
#define T_BONE ui_rgba(236, 228, 200, 255)
#define T_CHARGE ui_rgba(227, 178, 60, 255)

/* Fills (not glyphs) of colour c, whatever their alpha. */
static int fills_in(const ui *u, uint32_t c)
{
    int n = 0;
    for (int q = 0; q < u->quads; q++) n += !is_glyph(u, q) && (quad_v(u, q)[0].rgba & 0xFFFFFFu) == (c & 0xFFFFFFu);
    return n;
}

/* Without the vest there is no monitor in the panel: no plate, no
 * phosphor. Worn, the plate and its screen are there; turned off, the
 * plate stays but the screen is dark glass. */
static void test_device_only_with_vest(void)
{
    enum { MAXQ = 8192 };
    ui_vertex *mem = mem_alloc(sizeof(ui_vertex) * 4 * MAXQ);
    health *h = new_body(71);
    ui u;
    float y0 = 0.0f, y1 = 0.0f;
    panel_click(&u, mem, MAXQ, h, 0, 0, 0);
    CHECK(u.overflow == 0 && fills_in(&u, T_PLATE) == 0 && glyphs_in(&u, T_PHOS, &y0, &y1) == 0);

    health_vest_wear(h);
    panel_click(&u, mem, MAXQ, h, 0, 0, 0);
    const device_at d = device_where(mem);
    CHECK(u.overflow == 0 && fills_in(&u, T_PLATE) > 0);
    CHECK(glyphs_in(&u, T_PHOS, &y0, &y1) > 10);
    /* The plate fills its column exactly: the grid's last 218 px, from
     * under the title to above the buttons. */
    int plate = 0;
    for (int q = 0; q < u.quads && !plate; q++) {
        if (is_glyph(&u, q) || (quad_v(&u, q)[0].rgba & 0xFFFFFFu) != (T_PLATE & 0xFFFFFFu)) continue;
        const box b = quad_box(&u, q);
        plate = fabsf(b.x0 - d.x * d.scale) < 0.5f && fabsf(b.x1 - b.x0 - d.w * d.scale) < 0.5f &&
                fabsf(b.y0 - d.y * d.scale) < 0.5f && fabsf(b.y1 - b.y0 - d.hh * d.scale) < 0.5f;
    }
    CHECK(plate);
    /* The phosphor stays on the screen: inside the plate's top 160 px. */
    CHECK(y0 >= d.y * d.scale && y1 <= (d.y + 170.0f) * d.scale);

    health_defib_turn(h, 0);
    panel_click(&u, mem, MAXQ, h, 0, 0, 0);
    CHECK(h->defib.knob == DEFIB_KNOB_OFF && fills_in(&u, T_PLATE) > 0);
    CHECK(glyphs_in(&u, T_PHOS, &y0, &y1) == 0);

    health_vest(h, 0);
    panel_click(&u, mem, MAXQ, h, 0, 0, 0);
    CHECK(fills_in(&u, T_PLATE) == 0);
    mem_free(h);
    mem_free(mem);
}

/* Every part of the device is a button: the four keys, each label on the
 * dial, and the knob's halves turning it a notch either way. A key that
 * can do nothing now is greyed and dead: Disarm with no charge, Charge
 * and Sync off the manual energies. */
static void test_device_clicks(void)
{
    enum { MAXQ = 8192 };
    ui_vertex *mem = mem_alloc(sizeof(ui_vertex) * 4 * MAXQ);
    health *h = new_body(72);
    health_vest_wear(h);
    health_defib_turn(h, 7);
    const device_at d = device_where(mem);
    ui u;
    /* The keys: 128 px in, from 168 px down, 80 px wide. */
    const float kx = d.x + 128 + 40, ky = d.y + 168;
    CHECK(panel_click(&u, mem, MAXQ, h, kx, ky + 10, 1) == TREAT_DEFIB_CHARGE);
    CHECK(panel_click(&u, mem, MAXQ, h, kx, ky + 35, 1) == TREAT_SHOCK);
    CHECK(panel_click(&u, mem, MAXQ, h, kx, ky + 59, 1) == TREAT_DEFIB_SYNC);
    CHECK(panel_click(&u, mem, MAXQ, h, kx, ky + 81, 1) == -1);
    health_defib_charge(h);
    CHECK(panel_click(&u, mem, MAXQ, h, kx, ky + 81, 1) == TREAT_DEFIB_DISARM);
    /* Hovering alone picks nothing. */
    CHECK(panel_click(&u, mem, MAXQ, h, kx, ky + 10, 0) == -1);
    /* On the AED only Shock (its override) is live. */
    health_defib_turn(h, 2);
    CHECK(panel_click(&u, mem, MAXQ, h, kx, ky + 10, 1) == -1);
    CHECK(panel_click(&u, mem, MAXQ, h, kx, ky + 35, 1) == TREAT_SHOCK);
    CHECK(panel_click(&u, mem, MAXQ, h, kx, ky + 59, 1) == -1);
    health_defib_turn(h, 7);

    /* The knob, 66 px in and 60 px under the keys' top: left half down,
     * right half up. */
    const float cx = d.x + 66, cy = ky + 60;
    CHECK(panel_click(&u, mem, MAXQ, h, cx - 8, cy, 1) == TREAT_DEFIB_DOWN);
    CHECK(panel_click(&u, mem, MAXQ, h, cx + 8, cy, 1) == TREAT_DEFIB_UP);

    /* Each label, 37 px out, clockwise from OFF at 225 degrees. */
    for (int p = 0; p < DEFIB_POSITIONS; p++) {
        const float a = (-135.0f + 30.0f * (float)p) * 3.14159265f / 180.0f;
        const float tw = ui_text_width(health_defib_position_name(p), 1);
        float lx = cx + 37.0f * sinf(a);
        if (sinf(a) < -0.1f) lx -= tw * 0.5f;
        else if (sinf(a) > 0.1f) lx += tw * 0.5f;
        CHECK(panel_click(&u, mem, MAXQ, h, lx, cy - 37.0f * cosf(a), 1) == TREAT_DEFIB_SET + p);
    }
    /* Outside the device, its column picks nothing. */
    CHECK(panel_click(&u, mem, MAXQ, h, cx, d.y + d.hh - 2, 1) == -1);
    mem_free(h);
    mem_free(mem);
}

/* The knob's pointer, a bone line from the hub, aims at the set label. */
static void test_device_pointer(void)
{
    enum { MAXQ = 8192 };
    ui_vertex *mem = mem_alloc(sizeof(ui_vertex) * 4 * MAXQ);
    health *h = new_body(73);
    health_vest_wear(h);
    const device_at d = device_where(mem);
    const float cx = (d.x + 66) * d.scale, cy = (d.y + 168 + 60) * d.scale;
    for (int p = 0; p < DEFIB_POSITIONS; p++) {
        health_defib_turn(h, p);
        ui u;
        panel_click(&u, mem, MAXQ, h, 0, 0, 0);
        int found = 0;
        for (int q = 0; q < u.quads; q++) {
            if (is_glyph(&u, q) || (quad_v(&u, q)[0].rgba & 0xFFFFFFu) != (T_BONE & 0xFFFFFFu)) continue;
            const box b = quad_box(&u, q);
            const float mx = (b.x0 + b.x1) * 0.5f - cx, my = (b.y0 + b.y1) * 0.5f - cy;
            if (sqrtf(mx * mx + my * my) > 20.0f * d.scale) continue; /* a label's highlight */
            const float deg = atan2f(mx, -my) * 180.0f / 3.14159265f, want = -135.0f + 30.0f * (float)p;
            CHECK(fabsf(deg - want) < 3.0f);
            found++;
        }
        CHECK(found == 1);
    }
    mem_free(h);
    mem_free(mem);
}

/* The Charge key fills as the capacitor charges, and is full once ready. */
static void test_device_charge_fill(void)
{
    enum { MAXQ = 8192 };
    ui_vertex *mem = mem_alloc(sizeof(ui_vertex) * 4 * MAXQ);
    health *h = new_body(74);
    health_env e = calm_env();
    health_vest_wear(h);
    health_defib_turn(h, 7); /* 200 J */
    const device_at d = device_where(mem);
    const float full = (80.0f - 4.0f) * d.scale, left = (d.x + 128 + 2) * d.scale;
    float last = -1.0f;
    CHECK(health_defib_charge(h));
    for (int step = 0; step < 6; step++) {
        live(h, &e, 1.0);
        ui u;
        panel_click(&u, mem, MAXQ, h, 0, 0, 0);
        float width = 0.0f;
        for (int q = 0; q < u.quads; q++) {
            const box b = quad_box(&u, q);
            if (!is_glyph(&u, q) && (quad_v(&u, q)[0].rgba & 0xFFFFFFu) == (T_CHARGE & 0xFFFFFFu) &&
                fabsf(b.x0 - left) < 0.5f)
                width = b.x1 - b.x0;
        }
        const float want = h->defib.phase == DEFIB_CHARGE ? full * h->defib.joules / h->defib.dial : full;
        CHECK(fabsf(width - want) < 1.0f && width >= last);
        last = width;
    }
    CHECK(h->defib.phase == DEFIB_READY && fabsf(last - full) < 1.0f);
    mem_free(h);
    mem_free(mem);
}

/* The compressor's strip sits at the foot of the right-hand column, with
 * the vest or without: its run key, then - and + either side of the
 * depth. Only a depth it can still reach takes a click. Not worn, the
 * column only says how to put it on. */
static void test_compressor_strip(void)
{
    enum { MAXQ = 8192 };
    ui_vertex *mem = mem_alloc(sizeof(ui_vertex) * 4 * MAXQ);
    const device_at d = device_where(mem);
    const float sx = d.x + 10, sy = d.y + d.hh - 28 + 10, sw = d.w - 20;
    ui u;
    for (int vest = 0; vest < 2; vest++) {
        health *h = new_body(73);
        if (vest) {
            health_vest_wear(h);
            health_defib_turn(h, 1); /* monitor only: the AED would hold it */
        }
        CHECK(panel_click(&u, mem, MAXQ, h, sx + 20, sy, 1) == -1);
        health_cpr_wear(h);
        CHECK(panel_click(&u, mem, MAXQ, h, sx + 20, sy, 1) == TREAT_CPR_RUN);
        CHECK(u.overflow == 0);
        CHECK(panel_click(&u, mem, MAXQ, h, sx + sw - 71, sy, 1) == TREAT_CPR_SHALLOWER);
        CHECK(panel_click(&u, mem, MAXQ, h, sx + sw - 9, sy, 1) == TREAT_CPR_DEEPER);
        CHECK(panel_click(&u, mem, MAXQ, h, sx + 20, sy, 0) == -1);
        health_cpr_depth(h, CPR_DEEP);
        CHECK(panel_click(&u, mem, MAXQ, h, sx + sw - 9, sy, 1) == -1);
        health_cpr_depth(h, CPR_SHALLOW);
        CHECK(panel_click(&u, mem, MAXQ, h, sx + sw - 71, sy, 1) == -1);
        /* Running, the key lights green. */
        const int idle = fills_in(&u, T_PHOS);
        health_arrest(h, RHYTHM_VF);
        health_cpr_run(h, 1);
        panel_click(&u, mem, MAXQ, h, 0, 0, 0);
        CHECK(health_cpr_pumping(h) && fills_in(&u, T_PHOS) > idle);
        mem_free(h);
    }
    mem_free(mem);
}

/* Sitting or lying, the hint line says how to get up, first; otherwise it is the
 * usual one, with the chat key in multiplayer. */
static void test_hud_key_hint(void)
{
    hud_state s = {0};
    CHECK(strcmp(hud_key_hint(&s), "H: health   Tab: inventory") == 0);
    s.chat = 1;
    CHECK(strstr(hud_key_hint(&s), "T: chat") != NULL && strstr(hud_key_hint(&s), "stand up") == NULL);
    s.sitting = 1;
    CHECK(strncmp(hud_key_hint(&s), "C: stand up", 11) == 0 && strstr(hud_key_hint(&s), "T: chat") != NULL);
    s.chat = 0;
    CHECK(strncmp(hud_key_hint(&s), "C: stand up", 11) == 0 && strstr(hud_key_hint(&s), "T: chat") == NULL);
    /* Lying, it says how to get up and roll over, ahead of sitting's. */
    s.lying = 1;
    CHECK(strncmp(hud_key_hint(&s), "Space: up a step", 16) == 0 && strstr(hud_key_hint(&s), "roll") != NULL);
    CHECK(strstr(hud_key_hint(&s), "T: chat") == NULL);
    s.chat = 1;
    CHECK(strstr(hud_key_hint(&s), "Alt+A/D") != NULL && strstr(hud_key_hint(&s), "T: chat") != NULL);
    /* Kneeling, on the hands or prone: up or down a step, no rolling. */
    s = (hud_state){.low = 1};
    CHECK(strncmp(hud_key_hint(&s), "Space: up a step", 16) == 0 && strstr(hud_key_hint(&s), "X: down") != NULL);
    CHECK(strstr(hud_key_hint(&s), "roll") == NULL && strstr(hud_key_hint(&s), "T: chat") == NULL);
    s.chat = 1;
    CHECK(strstr(hud_key_hint(&s), "C: stand") != NULL && strstr(hud_key_hint(&s), "T: chat") != NULL);
}

void test_hud_all(void)
{
    test_hud_key_hint();
    test_compressor_strip();
    test_device_only_with_vest();
    test_device_clicks();
    test_device_pointer();
    test_device_charge_fill();
    test_arrest_tunnel();
    test_arrest_drift_smooth();
    test_arrest_view();
    test_give_up_line();
    test_thought_style_drawn();
    test_ui_fit();
    test_debug_left_bottom();
    test_debug_long_versions();
    test_vitals_fits();
    test_monitor_bp_fits();
    test_condition();
}
