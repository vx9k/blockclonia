#include "hud.h"
#include "debug.h"
#include "palette.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static const uint32_t SEV[4] = {PAL_SEV0, PAL_SEV1, PAL_SEV2, PAL_SEV3};

static float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

static int blink(const health *h, double hz) { return fmod(h->t * hz, 1.0) < 0.5; }

/* The heart glyph flashes on each beat. */
static uint32_t beat_color(const health *h)
{
    int beat = health_rhythm_perfusing(h->rhythm) && h->t - h->last_r < 0.12;
    return beat ? ui_rgba(255, 90, 90, 255) : ui_rgba(170, 40, 40, 255);
}

/* ------------------------------------------------------------ traces */

/* Monitor sweep: the ring buffer maps straight onto the trace width, the
 * newest sample sits at the cursor and a short gap ahead of it is blank,
 * like a bedside monitor erasing the previous sweep. Each column draws
 * the min..max of its samples joined to its neighbour, so narrow QRS
 * spikes survive the decimation. */
static void trace_sweep(ui *u, const float *buf, int pos, float x, float y, float w, float h, float lo, float hi,
                        uint32_t col)
{
    int cols = (int)w;
    if (cols < 2) return;
    const int n = HEALTH_WAVE_LEN;
    int cursor = (pos - 1 + n) % n;
    int gap = n / 24; /* 0.25 s */
    float prev = 0.0f;
    int have_prev = 0;
    for (int c = 0; c < cols; c++) {
        int k0 = (int)((long)c * n / cols), k1 = (int)((long)(c + 1) * n / cols);
        if (k1 <= k0) k1 = k0 + 1; /* wider than the history: repeat a sample */
        int ahead = (k0 - cursor + n) % n;
        if (ahead > 0 && ahead <= gap) {
            have_prev = 0;
            continue;
        }
        float mn = 1e9f, mx = -1e9f, last = 0.0f;
        for (int k = k0; k < k1; k++) {
            last = buf[k];
            if (last < mn) mn = last;
            if (last > mx) mx = last;
        }
        if (have_prev) {
            if (prev < mn) mn = prev;
            if (prev > mx) mx = prev;
        }
        prev = last;
        have_prev = 1;
        float t0 = clamp01((mx - lo) / (hi - lo)), t1 = clamp01((mn - lo) / (hi - lo));
        float y0 = y + h - t0 * h, y1 = y + h - t1 * h;
        ui_rect(u, x + (float)c, y0, 1.0f, y1 - y0 < 1.0f ? 1.0f : y1 - y0, col);
    }
}

/* Scrolling strip of the last `samples` samples, newest on the right. */
static void trace_scroll(ui *u, const float *buf, int pos, int samples, float x, float y, float w, float h, float lo,
                         float hi, uint32_t col)
{
    int cols = (int)w;
    if (cols < 2) return;
    const int n = HEALTH_WAVE_LEN;
    int start = (pos - samples + n) % n;
    float prev = 0.0f;
    for (int c = 0; c < cols; c++) {
        int a = c * samples / cols, b = (c + 1) * samples / cols;
        float mn = 1e9f, mx = -1e9f;
        for (int k = a; k < b; k++) {
            float v = buf[(start + k) % n];
            if (v < mn) mn = v;
            if (v > mx) mx = v;
        }
        if (c) {
            if (prev < mn) mn = prev;
            if (prev > mx) mx = prev;
        }
        prev = buf[(start + b - 1) % n];
        float t0 = clamp01((mx - lo) / (hi - lo)), t1 = clamp01((mn - lo) / (hi - lo));
        float y0 = y + h - t0 * h, y1 = y + h - t1 * h;
        ui_rect(u, x + (float)c, y0, 1.0f, y1 - y0 < 1.0f ? 1.0f : y1 - y0, col);
    }
}

/* --------------------------------------------------------- effects */

static void vignette(ui *u, float strength, uint32_t rgb)
{
    if (strength <= 0.01f) return;
    float e = (0.12f + 0.28f * strength) * (u->h < u->w ? u->h : u->w);
    uint32_t c = ui_alpha(rgb | 0xff000000u, 0.9f * strength), z = ui_alpha(rgb, 0.0f);
    ui_rect4(u, 0, 0, u->w, e, c, c, z, z);
    ui_rect4(u, 0, u->h - e, u->w, e, z, z, c, c);
    ui_rect4(u, 0, 0, e, u->h, c, z, z, c);
    ui_rect4(u, u->w - e, 0, e, u->h, z, c, c, z);
}

static void effects(ui *u, const health *h, const hud_state *s)
{
    if (h->dead) return;
    if (!health_awake(h)) {
        /* The post pass draws the dark and the glimpses through it; only a
         * faint word says how deep it is, never a number. */
        const char *t = health_depth_word(health_depth(h));
        if (t) ui_text(u, (u->w - ui_text_width(t, 1)) * 0.5f, u->h * 0.8f, 1, ui_rgba(98, 94, 94, 120), t);
        if (s->dying) {
            char b[48] = {0};
            int left = (int)ceilf(HEALTH_GIVE_UP_S - s->give_up);
            if (s->give_up > 0.0f) snprintf(b, sizeof b, "Giving up... %d", left);
            else snprintf(b, sizeof b, "Hold Space to give up");
            ui_text(u, (u->w - ui_text_width(b, 1)) * 0.5f, u->h * 0.8f + 14, 1,
                    s->give_up > 0.0f ? ui_rgba(200, 120, 120, 220) : ui_rgba(130, 124, 124, 150), b);
        }
        return;
    }
    /* Grey-out, tunnel vision and dimming are drawn over the world by the
     * renderer's post pass, under this overlay. */
    health_senses sn = health_get_senses(h);
    if (sn.jaundice > 0.0f) ui_rect(u, 0, 0, u->w, u->h, ui_rgba(200, 170, 20, (int)(45.0f * sn.jaundice)));
    if (h->hurt_flash > 0.0f) vignette(u, 0.6f * h->hurt_flash, ui_rgba(200, 0, 0, 0));
    if (h->wake_flash > 0.0f) vignette(u, 0.7f * h->wake_flash, ui_rgba(255, 255, 255, 0));
    /* The heart has stopped: a red edge that beats, and plain words. How
     * long is left is never shown; the dark closing in says it. */
    const float alarm = health_arrest_alarm(h);
    if (alarm > 0.0f) {
        vignette(u, 0.7f * alarm, ui_rgba(170, 0, 0, 0));
        const char *t = "Your heart has stopped";
        ui_text(u, (u->w - ui_text_width(t, 2)) * 0.5f, u->h * 0.3f, 2,
                ui_rgba(230, 70, 60, (int)(140.0f + 115.0f * alarm)), t);
    }
}

/* ------------------------------------------------------------- HUD */

typedef struct {
    char text[64];
    uint32_t key;
    int sev;
} alert;

static const char *side_name(int part) { return part == BP_LARM || part == BP_LLEG ? "left" : "right"; }

typedef struct {
    alert *a;
    int n, max;
} alert_list;

static void add_alert(alert_list *l, uint32_t key, int sev, const char *fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 4, 5)))
#endif
    ;

static void add_alert(alert_list *l, uint32_t key, int sev, const char *fmt, ...)
{
    if (l->n >= l->max) return;
    alert *al = &l->a[l->n++];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(al->text, sizeof al->text, fmt, ap);
    va_end(ap);
    al->key = key;
    al->sev = sev;
}

/* Keys stay the same while an alert's text changes (bleeding rate,
 * degrees), so the animation can follow it; the line number makes them
 * unique. */
#define KEY ((uint32_t)__LINE__ * 16u)

/* What the defibrillator is doing, as its voice prompts and screen put
 * it. */
static int defib_prompt(const health *h, char *buf, size_t n)
{
    const defib_state *d = &h->defib;
    int arrest = !health_rhythm_perfusing(h->rhythm);
    /* The AED analyses again straight after a shock; say the shock went
     * first, or the player never hears that it did. */
    if (d->shocks && d->since_shock < 2.0f && (d->phase == DEFIB_ANALYSE || d->phase == DEFIB_MONITOR)) {
        snprintf(buf, n, "Defibrillator: shock %d delivered", d->shocks);
        return 3;
    }
    switch (d->phase) {
    case DEFIB_ANALYSE: snprintf(buf, n, "Defibrillator: analysing rhythm"); return arrest ? 3 : 1;
    case DEFIB_CHARGE:
        snprintf(buf, n,
                 d->knob == DEFIB_KNOB_AED ? "Defibrillator: shock advised, charging %.0f J"
                                           : "Defibrillator: charging %.0f J",
                 (double)d->joules);
        return 3;
    case DEFIB_CLEAR: snprintf(buf, n, "Defibrillator: stand clear, shock in %.0f", ceil((double)d->timer)); return 3;
    case DEFIB_READY: snprintf(buf, n, "Defibrillator: %.0f J charged, J to shock", (double)d->joules); return 3;
    case DEFIB_SYNC: snprintf(buf, n, "Defibrillator: SYNC, shocking on the next R wave"); return 3;
    default: break;
    }
    const int left = (int)ceilf(h->cpr.interval);
    if (d->shocks && d->since_shock < 5.0f) snprintf(buf, n, "Defibrillator: shock %d delivered", d->shocks);
    else if (left > 0 && d->knob == DEFIB_KNOB_AED)
        snprintf(buf, n, "Defibrillator: continue CPR, analysing in %d:%02d", left / 60, left % 60);
    else if (d->knob == DEFIB_KNOB_MANUAL) snprintf(buf, n, "Defibrillator: manual, %.0f J", (double)d->dial);
    else if (d->knob == DEFIB_KNOB_MONITOR) snprintf(buf, n, "Defibrillator: monitor only");
    else if (d->knob == DEFIB_KNOB_OFF) snprintf(buf, n, "Defibrillator off");
    else if (arrest) snprintf(buf, n, "Defibrillator: no shock advised");
    else snprintf(buf, n, "Vest on: monitoring");
    return arrest || d->since_shock < 5.0f ? 3 : 0;
}

/* Heart, breathing, blood, fire and weight on the body. */
static void alerts_vital(const health *h, alert_list *l)
{
    float bleed = h->bleed_ext + h->bleed_int;
    int arrest = !health_rhythm_perfusing(h->rhythm);
    if (h->rhythm == RHYTHM_ASYSTOLE) add_alert(l, KEY, 3, "CARDIAC ARREST");
    else if (arrest) add_alert(l, KEY, 3, "CARDIAC ARREST (%s)", health_rhythm_short(h->rhythm));
    else if (h->rhythm == RHYTHM_VT) add_alert(l, KEY, 3, "Racing heartbeat (VT)");
    else if (h->rhythm == RHYTHM_AVB3) add_alert(l, KEY, 3, "Slow heartbeat (heart block)");
    else if (h->rhythm == RHYTHM_WENCK || h->rhythm == RHYTHM_MOBITZ2)
        add_alert(l, KEY, 2, "Skipped heartbeats (AV block)");
    else if (h->rhythm == RHYTHM_AF) add_alert(l, KEY, 2, "Irregular heartbeat (AF)");
    else if (h->rhythm == RHYTHM_FLUTTER) add_alert(l, KEY, 2, "Fast heartbeat (atrial flutter)");
    else if (h->rhythm == RHYTHM_SVT) add_alert(l, KEY, 2, "Racing heart (SVT): hold B to bear down");
    if (h->defib.phase != DEFIB_OFF) {
        char t[64] = {0};
        int sev = defib_prompt(h, t, sizeof t);
        add_alert(l, KEY, sev, "%s", t);
    }
    if (h->cpr.worn) {
        const float cm = health_cpr_depth_cm(h->cpr.depth);
        if (health_cpr_pumping(h)) add_alert(l, KEY, 1, "Compressions %.0f cm", (double)cm);
        else if (h->cpr.running) add_alert(l, KEY, 2, "Compressions held for the AED");
        else if (arrest) add_alert(l, KEY, 3, "Compression device off: Z starts it");
    }
    if (!arrest && h->rosc > 0.1f && health_awake(h)) add_alert(l, KEY, 2, "After the arrest: rest, keep warm, drink");
    if (h->in_fire) add_alert(l, KEY, 3, "ON FIRE");
    float pinned = 0.0f;
    for (int i = 0; i < BP_COUNT; i++) pinned += h->part[i].crush_load;
    if (pinned > 0.0f) add_alert(l, KEY, 3, "Crushed: pinned under %.0f kg", (double)pinned);
    if (bleed >= 5.0f) add_alert(l, KEY, bleed > 30.0f ? 3 : 2, "Bleeding %.0f mL/min", (double)bleed);
    if (!h->breathing && health_awake(h) && !arrest)
        add_alert(l, KEY, h->sao2 < 0.85f || h->lung_water > 0.02f ? 3 : 1, "%s",
                  h->lung_water > 0.02f ? "Drowning" : (pinned > 0.0f ? "Can't breathe" : "Holding breath"));
    if (h->sao2 < 0.9f && !arrest) add_alert(l, KEY, h->sao2 < 0.8f ? 3 : 2, "Low oxygen");
    /* A crisis by the ACC/AHA line (180/120); dizziness when the systolic
     * no longer keeps the head perfused; angina from an ischaemic heart. */
    if (!arrest && (h->sbp >= 180.0f || h->dbp >= 120.0f))
        add_alert(l, KEY, 3, "Hypertensive crisis %.0f/%.0f", (double)h->sbp, (double)h->dbp);
    else if (!arrest && h->sbp < 90.0f && health_awake(h))
        add_alert(l, KEY, h->sbp < 75.0f ? 3 : 2, "Dizzy: low blood pressure");
    if (!arrest && h->ischemia > 1.0f && health_awake(h)) add_alert(l, KEY, 3, "Chest pain");
}

/* Burns, broken bones, joints, frostbite and crushed muscle. */
static void alerts_injury(const health *h, alert_list *l)
{
    int burn = 0;
    float burned = 0.0f;
    for (int i = 0; i < BP_COUNT; i++) {
        const body_part *p = &h->part[i];
        if (p->burn > burn) burn = p->burn;
        if (p->burn) burned += p->burn_area * health_part_area(i) * 100.0f;
    }
    if (burn)
        add_alert(l, KEY, burn >= 2 && burned > 15.0f ? 3 : burn, "Burned: %s degree, %.0f%% of body",
                  burn == 1 ? "1st" : (burn == 2 ? "2nd" : "3rd"), (double)(burned < 1.0f ? 1.0f : burned));
    if (h->radiant > 2500.0f && !h->in_fire) add_alert(l, KEY, 2, "Scorching heat");
    for (int i = 0; i < BP_COUNT; i++)
        if (h->part[i].fracture)
            add_alert(l, KEY + (uint32_t)i, 2, "Broken %s%s", health_bone_name(i),
                      h->part[i].splinted ? " (splinted)" : "");
    for (int i = BP_LARM; i <= BP_RARM; i++)
        if (h->part[i].dislocated)
            add_alert(l, KEY + (uint32_t)i, 2, "Dislocated %s %s", side_name(i),
                      h->part[i].dislocated == DISLOC_ELBOW ? "elbow" : "shoulder");
    int frost = 0, frost_part = 0;
    for (int i = 0; i < BP_COUNT; i++)
        if (h->part[i].frost > frost) {
            frost = h->part[i].frost;
            frost_part = i;
        }
    if (frost)
        add_alert(l, KEY, frost, "%s: %s",
                  frost == FROST_NIP ? "Frostnip" : (frost == FROST_DEEP ? "Deep frostbite" : "Frostbite"),
                  health_part_name(frost_part));
    if (h->myoglobin > 5.0f || h->potassium > 6.0f) {
        add_alert(l, KEY, 3, "Crush syndrome: drink");
        return;
    }
    for (int i = 0; i < BP_COUNT; i++)
        if (h->part[i].crush > 0.3f && h->part[i].crush_load <= 0.0f) {
            add_alert(l, KEY, 2, "Crushed %s", health_part_name(i));
            break;
        }
}

/* Water, food, temperature, infection, pain and fatigue. */
static void alerts_needs(const health *h, alert_list *l)
{
    float hyd = health_hydration(h), hun = health_hunger(h);
    if (hyd < 0.35f) add_alert(l, KEY, hyd < 0.15f ? 3 : 1, "%s", hyd < 0.15f ? "Severely dehydrated" : "Thirsty");
    if (hun > 0.7f) add_alert(l, KEY, hun > 0.95f ? 3 : 1, "%s", hun > 0.95f ? "Starving" : "Hungry");
    if (h->temp < 35.0f)
        add_alert(l, KEY, h->temp < 32.0f ? 3 : 2, "Hypothermia %.1f" UI_CH_DEGREE "C", (double)h->temp);
    else if (h->temp > 38.3f)
        add_alert(l, KEY, h->temp > 40.0f ? 3 : 1, "%s %.1f" UI_CH_DEGREE "C",
                  h->sepsis > 0.1f ? "Fever" : "Overheating", (double)h->temp);
    float cold = 99.0f;
    for (int i = 0; i < BP_COUNT; i++) cold = h->part[i].skin < cold ? h->part[i].skin : cold;
    if (h->wet > 0.5f)
        add_alert(l, KEY, h->air_temp < 10.0f ? 2 : 1, "%s", h->air_temp < 10.0f ? "Soaked and freezing" : "Soaked");
    else if (cold < 8.0f || (h->air_temp < 5.0f && health_skin_mean(h) < 26.0f))
        add_alert(l, KEY, cold < 2.0f ? 2 : 1, "Freezing");
    float inf = 0.0f;
    for (int i = 0; i < h->wound_count; i++) inf = inf > h->wounds[i].infection ? inf : h->wounds[i].infection;
    if (h->sepsis > 0.2f) add_alert(l, KEY, 3, "Sepsis");
    else if (inf > 0.3f) add_alert(l, KEY, 2, "Infected wound");
    if (h->pain > 6.0f) add_alert(l, KEY, 2, "Severe pain");
    if (health_stamina(h) < 0.1f) add_alert(l, KEY, 1, "Exhausted");
    if (h->vagal > 0.15f && health_awake(h)) add_alert(l, KEY, 2, "Fainting: crouch (Shift)");
    float dep = health_resp_depression(h);
    if (dep > 0.35f) add_alert(l, KEY, 3, "Overdose: breathing %.0f/min", (double)h->rr);
    else if (h->opioid > 3.0f && h->naloxone <= 0.0f) add_alert(l, KEY, 1, "Morphine");
    if (h->bac >= 0.5f)
        add_alert(l, KEY, h->bac > 2.5f ? 3 : (h->bac > 1.2f ? 2 : 1), "Drunk %.1f g/L", (double)h->bac);
    if (health_impaired(h)) add_alert(l, KEY, 2, "Confused");
}
#undef KEY

/* The conditions worth a line on the HUD, most urgent first. */
static int collect_alerts(const health *h, alert *a, int max)
{
    alert_list l = {a, 0, max};
    alerts_vital(h, &l);
    alerts_injury(h, &l);
    alerts_needs(h, &l);
    return l.n;
}

void hud_condition(const health *h, char *buf, size_t n)
{
    if (h->dead) {
        snprintf(buf, n, "%s", health_death_text(h->cause));
        return;
    }
    alert a[HUD_ALERTS] = {0};
    int count = collect_alerts(h, a, HUD_ALERTS), top = -1;
    for (int i = 0; i < count; i++)
        if (top < 0 || a[i].sev > a[top].sev) top = i;
    int sev = top >= 0 ? a[top].sev : 0;
    /* No circulation, or past the ~3 minutes of starved tissue after which
     * shock no longer turns around (health.h): alive, but not for long. */
    const char *word = "Healthy";
    if (!health_rhythm_perfusing(h->rhythm) || h->shock_debt >= 3.0f) word = "Dead man walking";
    else if (sev >= 3 || !health_awake(h)) word = "Almost dead";
    else if (sev == 2) word = "Badly hurt";
    else if (sev == 1) word = "Hurt";
    if (sev > 0) snprintf(buf, n, "%s (%s)", word, a[top].text);
    else snprintf(buf, n, "%s", word);
}

static float approach(float cur, float target, float dt, float tau)
{
    return cur + (target - cur) * (1.0f - expf(-dt / tau));
}

void hud_update(hud_state *s, const health *h, float dt)
{
    s->clock = fmodf(s->clock + dt, 3600.0f);
    alert cur[HUD_ALERTS] = {0};
    int n = h->dead ? 0 : collect_alerts(h, cur, s->debug ? 3 : 6);
    hud_alert next[HUD_ALERTS] = {0};
    int m = 0;
    /* Current conditions in order, carrying over the state of ones already
     * shown; a new one starts off-screen at its row. */
    for (int i = 0; i < n; i++) {
        hud_alert a = {.slide = 1.0f, .alpha = 1.0f, .row = (float)i};
        for (int k = 0; k < s->alert_count; k++)
            if (s->alerts[k].key == cur[i].key) a = s->alerts[k];
        memcpy(a.text, cur[i].text, sizeof a.text);
        a.key = cur[i].key;
        a.sev = cur[i].sev;
        a.live = 1;
        next[m++] = a;
    }
    /* Cleared conditions stay below while they fade. */
    for (int k = 0; k < s->alert_count && m < HUD_ALERTS; k++) {
        int found = 0;
        for (int i = 0; i < n; i++) found |= s->alerts[k].key == cur[i].key;
        if (found) continue;
        next[m] = s->alerts[k];
        next[m++].live = 0;
    }
    s->alert_count = 0;
    for (int k = 0; k < m; k++) {
        hud_alert *a = &next[k];
        a->row = approach(a->row, (float)k, dt, 0.1f);
        if (a->live) {
            a->slide = approach(a->slide, 0.0f, dt, 0.09f);
            if (a->slide < 0.002f) a->slide = 0.0f;
            a->alpha = approach(a->alpha, 1.0f, dt, 0.05f);
        } else {
            a->alpha -= dt * 2.0f; /* half a second */
        }
        if (a->live || a->alpha > 0.0f) s->alerts[s->alert_count++] = *a;
    }
    s->animated = 1;
    if (dt > 0.0f) thoughts_step(&s->voice, h, dt);
}

/* The inner voice, above the hotbar: thoughts in quotes, what the body
 * feels in a cooler, plainer colour. */
static uint32_t hash32(uint32_t x)
{
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    return x ^ (x >> 16);
}

/* A thought drawn letter by letter: riding a sine when the head swims;
 * jittering, ghosting red and cyan and flickering to symbols when the
 * brain is short of oxygen. Runs on the thought's age, so it looks the
 * same at any frame rate. */
static void draw_styled(ui *u, float x, float y, uint32_t col, const thought_style *st, float age, uint32_t seed,
                        const char *s)
{
    static const char NOISE[] = "#%&/\\|<>*";
    uint32_t alpha = col >> 24;
    for (int i = 0; s[i]; i++) {
        if (s[i] == ' ') continue;
        char ch[2] = {s[i], 0};
        float cx = x + (float)(i * UI_CELL_W);
        float cy = y + st->wave * 2.5f * sinf(age * 3.0f + (float)i * 0.55f);
        /* Twelve fresh rolls a second per letter. */
        uint32_t r = hash32(seed ^ (uint32_t)i * 0x9E3779B1u ^ (uint32_t)(age * 12.0f) * 0x85EBCA6Bu);
        if ((float)(r & 0xFFu) < st->glitch * 110.0f) {
            cx += (float)((int)((r >> 8) % 5u) - 2) * 0.5f;
            cy += (float)((int)((r >> 12) % 3u) - 1) * 0.5f;
            ui_text(u, cx - 1.0f, cy, 1, ui_rgba(255, 60, 60, (int)(alpha / 2)), ch);
            ui_text(u, cx + 1.0f, cy, 1, ui_rgba(60, 230, 255, (int)(alpha / 2)), ch);
            if (((r >> 16) & 0xFu) < 3u) ch[0] = NOISE[(r >> 20) % (sizeof NOISE - 1)];
        }
        ui_text_shadow(u, cx, cy, 1, col, ch);
    }
}

static void draw_thought(ui *u, const health *h, const hud_state *s, float y)
{
    float a = thoughts_alpha(&s->voice);
    if (s->hide_thoughts || a <= 0.0f) return;
    char buf[THOUGHT_LEN + 2] = {0};
    const thought *t = &s->voice.now;
    if (t->voice == VOICE_INNER) snprintf(buf, sizeof buf, "\"%s\"", t->text);
    else snprintf(buf, sizeof buf, "%s", t->text);
    thought_style st = thoughts_style(t, h);
    /* A badly damaged brain's words shift as they are read. */
    uint32_t seed = t->seed ^ (st.garble > 0.5f ? (uint32_t)(t->age * 3.0f) * 0x9E3779B1u : 0u);
    char said[THOUGHT_LEN + 2] = {0};
    thoughts_garble(said, sizeof said, buf, st.garble, seed);
    float w = ui_text_width(said, 1);
    ui_rect(u, (u->w - w) * 0.5f - 4, y - 2, w + 8, 12, ui_rgba(0, 0, 0, (int)(90.0f * a)));
    draw_styled(u, (u->w - w) * 0.5f, y, ui_alpha(ui_rgba(st.r, st.g, st.b, 255), a), &st, t->age, t->seed, said);
}

/* Heart rate, pressure, SpO2, a live ECG strip, the four needs bars, and
 * the air around the body with how wet the clothes are. */
static void vitals(ui *u, const health *h, float x, float y)
{
    const float w = 152;
    ui_rect(u, x, y, w, 56, ui_rgba(0, 0, 0, 150));
    int arrest = !health_rhythm_perfusing(h->rhythm);
    ui_text(u, x + 3, y + 3, 1, beat_color(h), UI_CH_HEART);
    uint32_t hrc = arrest || h->hr > 140.0f || h->hr < 45.0f ? (blink(h, 2) ? C_ART : C_TEXT) : C_ECG;
    ui_textf(u, x + 11, y + 3, 1, hrc, "%3.0f", arrest ? 0.0 : (double)h->hr);
    ui_textf(u, x + 34, y + 3, 1, h->sbp < 90.0f ? C_ART : C_TEXT, "BP %3.0f/%-3.0f", (double)h->sbp, (double)h->dbp);
    /* The right-hand readouts end at the box's edge whatever their width. */
    char b[24] = {0};
    int sp = health_spo2_reading(h);
    if (sp < 0) snprintf(b, sizeof b, "SpO2 --");
    else snprintf(b, sizeof b, "SpO2 %d%%", sp);
    ui_text(u, x + w - 3 - ui_text_width(b, 1), y + 3, 1, sp < 0 ? C_DIM : (sp < 90 ? C_ART : C_PLETH), b);
    ui_rect(u, x + 3, y + 13, w - 6, 13, ui_rgba(0, 20, 8, 200));
    trace_scroll(u, h->ecg, h->wave_pos, HEALTH_WAVE_LEN / 2, x + 4, y + 14, w - 8, 11, -0.6f, 1.6f, C_ECG);

    /* Needs: blood, water, food, stamina. */
    struct {
        const char *l;
        float v;
        uint32_t c;
    } bars[4] = {
        {UI_CH_DROP, h->blood / health_blood_normal(h), ui_rgba(210, 40, 40, 255)},
        {"W", health_hydration(h), ui_rgba(60, 140, 240, 255)},
        {"F", 1.0f - health_hunger(h), ui_rgba(235, 150, 50, 255)},
        {"S", health_stamina(h), ui_rgba(235, 215, 60, 255)},
    };
    for (int i = 0; i < 4; i++) {
        float bx = x + 3 + (float)i * 37;
        ui_text(u, bx, y + 30, 1, bars[i].c, bars[i].l);
        float v = i == 0 ? clamp01((bars[i].v - 0.5f) / 0.5f) : bars[i].v; /* blood: 50% is fatal */
        ui_bar(u, bx + 7, y + 31, 27, 5, v, bars[i].c, C_BACK);
    }

    /* The air (blue when freezing, orange near a fire) and the clothes. */
    float ta = h->air_temp;
    uint32_t tc = h->radiant > 1000.0f ? ui_rgba(255, 150, 60, 255)
                                       : (ta < 0.0f ? ui_rgba(150, 200, 255, 255) : (ta > 30.0f ? SEV[1] : C_TEXT));
    char air[24] = {0};
    snprintf(air, sizeof air, "Air %.0f" UI_CH_DEGREE "C", (double)ta);
    ui_text(u, x + 3, y + 43, 1, tc, air);
    if (h->radiant > 1000.0f) {
        /* After the reading, which runs to four digits by lava. */
        float kx = fmaxf(x + 58, x + 3 + ui_text_width(air, 1) + 4);
        double kw = (double)(h->radiant / 1000.0f);
        ui_textf(u, kx, y + 43, 1, tc, kw < 10.0 ? "+%.1fkW" : "+%.0fkW", kw);
    }
    if (h->wet >= 0.05f) snprintf(b, sizeof b, "Wet %d%%", (int)lroundf(h->wet * 100.0f));
    else snprintf(b, sizeof b, "Dry");
    ui_text(u, x + w - 3 - ui_text_width(b, 1), y + 43, 1, h->wet >= 0.05f ? ui_rgba(90, 160, 255, 255) : C_DIM, b);
}

static void alert_line(ui *u, float x, float y, const char *text, int sev, float alpha, const health *h)
{
    uint32_t c = SEV[sev];
    if (sev == 3 && !blink(h, 1.5)) c = C_TEXT;
    ui_rect(u, x, y - 1, ui_text_width(text, 1) + 6, 10, ui_rgba(0, 0, 0, (int)(175.0f * alpha)));
    ui_rect(u, x, y - 1, 2, 10, ui_alpha(SEV[sev], alpha)); /* severity tab */
    ui_text(u, x + 4, y, 1, ui_alpha(c, alpha), text);
}

static void hud(ui *u, const health *h, const hud_state *s)
{
    /* With the F3 overlay up, the vitals move below its left column. */
    const float x = 4, y = s->debug ? DEBUG_LEFT_BOTTOM : 4;
    /* A memory gap after a code: what the vitals and the event log said is
     * gone for a few seconds. */
    const int gap = health_memory_gap(h);
    if (!s->no_body && !gap) vitals(u, h, x, y);
    float ay = y + 60;
    if (s->animated) {
        /* Slide in with an ease-out, fade when cleared. */
        float rows = 0.0f;
        for (int i = 0; i < s->alert_count; i++) {
            const hud_alert *a = &s->alerts[i];
            float w = ui_text_width(a->text, 1) + 12;
            float e = a->slide * a->slide;
            alert_line(u, x - w * e, ay + a->row * 10.0f, a->text, a->sev, clamp01(a->alpha) * (1.0f - 0.6f * e), h);
            if (a->row + 1.0f > rows) rows = a->row + 1.0f;
        }
        ay += floorf(rows * 10.0f + 0.5f);
    } else {
        alert al[8] = {0};
        int n = collect_alerts(h, al, s->debug ? 3 : 6);
        for (int i = 0; i < n; i++) {
            alert_line(u, x, ay, al[i].text, al[i].sev, 1.0f, h);
            ay += 10;
        }
    }
    /* Fresh events fade out. */
    for (int i = HEALTH_LOG - 1; i >= 0; i--) {
        float age = h->log_age[i];
        if (!h->log[i][0] || age > 6.0f || gap) continue;
        float a = age < 5.0f ? 1.0f : 6.0f - age;
        ui_rect(u, x, ay - 1, ui_text_width(h->log[i], 1) + 6, 10, ui_rgba(0, 0, 0, (int)(110.0f * a)));
        ui_text(u, x + 3, ay, 1, ui_alpha(C_HEAD, a), h->log[i]);
        ay += 10;
    }
    if (s->msg[0] && s->msg_age < 4.0f) {
        ui_text(u, (u->w - ui_text_width(s->msg, 1)) * 0.5f, u->h * 0.62f, 1,
                ui_alpha(C_HEAD, clamp01(4.0f - s->msg_age)), s->msg);
    }

    /* The hotbar owns the bottom 28 px. */
    float by = u->h - 14;
    draw_thought(u, h, s, by - 58);
    if (s->held) ui_text(u, (u->w - ui_text_width(s->held, 1)) * 0.5f, by - 30, 1, C_TEXT, s->held);
    if (s->mode_hint)
        ui_text_shadow(u, (u->w - ui_text_width(s->mode_hint, 1)) * 0.5f, by - 42, 1, C_DIM, s->mode_hint);
    if (!s->hide_hints) {
        const char *hint = hud_key_hint(s);
        ui_text_shadow(u, u->w - ui_text_width(hint, 1) - 4, by, 1, ui_alpha(C_DIM, 0.8f), hint);
    }
}

const char *hud_key_hint(const hud_state *s)
{
    /* Down on the ground, the way up comes first: nothing else says how. */
    if (s->lying)
        return s->chat ? "Space: up a step   Alt+A/D: roll   C: stand   T: chat"
                       : "Space: up a step   Alt+A/D: roll   C: stand up";
    if (s->low)
        return s->chat ? "Space: up a step   X: down a step   C: stand   T: chat"
                       : "Space: up a step   X: down a step   C: stand up";
    if (s->sitting)
        return s->chat ? "C: stand up   H: health   Tab: inventory   T: chat"
                       : "C: stand up   H: health   Tab: inventory";
    return s->chat ? "H: health   Tab: inventory   T: chat" : "H: health   Tab: inventory";
}

/* ----------------------------------------------------------- panel */

typedef struct {
    float x, y, w, h;
} rectf;

static int is_limb_part(int part) { return part >= BP_LARM; }

/* Back view, so the player's left is on the left. */
static rectf part_rect(int part, float bx, float by)
{
    switch (part) {
    case BP_HEAD: return (rectf){bx + 17, by, 16, 16};
    case BP_CHEST: return (rectf){bx + 12, by + 19, 26, 30};
    case BP_ABDOMEN: return (rectf){bx + 12, by + 51, 26, 22};
    case BP_LARM: return (rectf){bx + 1, by + 19, 9, 56};
    case BP_RARM: return (rectf){bx + 40, by + 19, 9, 56};
    case BP_LLEG: return (rectf){bx + 12, by + 75, 12, 72};
    default: return (rectf){bx + 26, by + 75, 12, 72};
    }
}

static void body_diagram(ui *u, const health *h, int sel, float bx, float by)
{
    char buf[160] = {0};
    for (int p = 0; p < BP_COUNT; p++) {
        rectf r = part_rect(p, bx, by);
        int sev = health_part_status(h, p, buf, sizeof buf);
        const body_part *bp = &h->part[p];
        uint32_t c = SEV[sev];
        if (bp->dislocated) {
            /* Out of its socket: the arm hangs low and away, leaving a gap. */
            ui_rect(u, p == BP_LARM ? r.x + r.w - 2 : r.x, r.y, 2, 6, ui_rgba(255, 90, 90, 220));
            r.x += p == BP_LARM ? -3.0f : 3.0f;
            r.y += 5.0f;
        }
        ui_rect(u, r.x, r.y, r.w, r.h, ui_alpha(c, 0.35f + 0.4f * (1.0f - bp->integrity)));
        ui_frame(u, r.x, r.y, r.w, r.h, 1, ui_alpha(c, 0.9f));
        if (bp->internal > 1.0f) ui_rect(u, r.x + 3, r.y + r.h * 0.35f, r.w - 6, r.h * 0.3f, ui_rgba(120, 0, 0, 200));
        if (bp->burn) {
            /* Orange over the burned share, from below (flames climb); a
             * charred core for full thickness. */
            float bh = floorf(r.h * (0.25f + 0.75f * bp->burn_area));
            ui_rect(u, r.x + 1, r.y + r.h - 1 - bh, r.w - 2, bh, ui_rgba(255, 130, 30, 90 + 50 * bp->burn));
            if (bp->burn == 3)
                ui_rect(u, r.x + 3, r.y + r.h - 1 - bh * 0.6f, r.w - 6, bh * 0.4f, ui_rgba(50, 25, 15, 230));
        }
        if (bp->frost) {
            /* Pale blue at the fingers, toes or face. */
            float fh = floorf(r.h * (is_limb_part(p) ? 0.22f : 0.3f));
            float fy = is_limb_part(p) ? r.y + r.h - 1 - fh : r.y + 1;
            ui_rect(u, r.x + 1, fy, r.w - 2, fh, ui_rgba(190, 225, 255, 110 + 45 * bp->frost));
        }
        if (bp->crush_load > 0.0f || bp->crush > 0.05f) {
            int pinned = bp->crush_load > 0.0f;
            uint32_t col = ui_rgba(120, 90, 160, pinned ? 240 : 170);
            ui_rect(u, r.x - 1, r.y + r.h * 0.4f, r.w + 2, pinned ? 6.0f : 3.0f, col);
        }
        if (bp->fracture) {
            /* A jagged break line across the middle. */
            float my = r.y + r.h * 0.5f, x0 = r.x + 1, x1 = r.x + r.w - 1, st = (x1 - x0) / 4;
            for (int k = 0; k < 4; k++)
                ui_line(u, x0 + st * (float)k, my + ((k & 1) ? 2.0f : -2.0f), x0 + st * (float)(k + 1),
                        my + ((k & 1) ? -2.0f : 2.0f), 1, bp->fracture == FX_OPEN ? C_ART : C_HEAD);
        }
        if (bp->splinted) {
            ui_rect(u, r.x - 2, r.y + 4, 2, r.h - 8, ui_rgba(150, 100, 50, 255));
            ui_rect(u, r.x + r.w, r.y + 4, 2, r.h - 8, ui_rgba(150, 100, 50, 255));
        }
        float bleed = 0.0f, inf = 0.0f;
        int bandaged = 0, grazed = 0;
        for (int i = 0; i < h->wound_count; i++) {
            const wound *w = &h->wounds[i];
            if (w->part != p) continue;
            bleed += w->bleed;
            inf = inf > w->infection ? inf : w->infection;
            bandaged |= w->bandage != BANDAGE_NONE;
            grazed |= w->kind == WOUND_ABRASION && w->closure < 0.8f;
        }
        if (grazed) /* road rash: raw scratches */
            for (int k = 0; k < 3; k++)
                ui_rect(u, r.x + 2, r.y + r.h * 0.72f + (float)k * 3, r.w - 4, 1, ui_rgba(200, 70, 60, 200));
        if (bandaged) ui_rect(u, r.x, r.y + r.h * 0.62f, r.w, 3, ui_rgba(235, 235, 225, 230));
        if (inf > 0.1f)
            for (int k = 0; k < 3; k++)
                ui_rect(u, r.x + 2 + (float)k * (r.w - 5) / 2, r.y + r.h * 0.25f + (float)(k & 1) * 3, 2, 2,
                        ui_rgba(170, 200, 40, (int)(120 + 135 * inf)));
        if (bleed >= 1.0f) {
            /* Drops on the outer side, clear of the neighbouring part. */
            int drops = bleed > 100.0f ? 3 : (bleed > 20.0f ? 2 : 1);
            float dx = p == BP_LARM || p == BP_LLEG ? r.x - 7 : r.x + r.w + 2;
            for (int k = 0; k < drops; k++) ui_text(u, dx, r.y + 2 + (float)k * 8, 1, C_ART, UI_CH_DROP);
        }
        const char num[2] = {(char)('1' + p), 0};
        ui_text(u, r.x + (r.w - 5) * 0.5f, r.y + 2, 1, ui_rgba(10, 10, 10, 220), num);
        if (p == sel)
            ui_frame(u, r.x - 1, r.y - 1, r.w + 2, r.h + 2, 1, blink(h, 2) ? C_HEAD : ui_rgba(255, 255, 255, 120));
    }
}

static void labelled_bar(ui *u, float x, float y, const char *label, float frac, uint32_t col, const char *value)
{
    ui_text(u, x, y, 1, C_DIM, label);
    ui_bar(u, x + 58, y + 1, 46, 5, frac, col, C_BACK);
    ui_text(u, x + 108, y, 1, C_TEXT, value);
}

/* What would help the selected part most, as a key hint. */
static int advice(const health *h, int part, char *buf, size_t n)
{
    const body_part *p = &h->part[part];
    float bleed = 0.0f, inf = 0.0f, grit = 0.0f;
    int wounds = 0, dressed = 1, arterial = 0, burn_open = 0;
    for (int i = 0; i < h->wound_count; i++) {
        const wound *w = &h->wounds[i];
        if (w->part != part) continue;
        wounds++;
        bleed += w->bleed;
        inf = inf > w->infection ? inf : w->infection;
        dressed &= w->bandage != BANDAGE_NONE;
        arterial |= w->arterial && w->bleed > 20.0f;
        burn_open |= w->kind == WOUND_BURN && w->bandage == BANDAGE_NONE;
        if (w->kind == WOUND_ABRASION && w->contamination > grit) grit = w->contamination;
    }
    int fresh_burn = (p->burn || p->surface > 5.0f) && !p->burn_cooled && p->burn_age < 3.0f && p->cool_time <= 0.0f;
    if (arterial) snprintf(buf, n, "B: pressure dressing now. An artery will not clot by itself; keep still.");
    else if (wounds && !dressed && bleed > 1.0f) snprintf(buf, n, "B: dress the wound to stop the bleeding.");
    else if (p->crush_load > 0.0f)
        snprintf(buf, n, "Pinned: get the weight off. Freed crushed muscle poisons the kidneys: drink.");
    else if (fresh_burn) snprintf(buf, n, "C: cool the burn under water now: early, it stops it deepening.");
    else if (p->dislocated && !p->fracture)
        snprintf(buf, n, "X: pull the joint back in. It hurts; a painkiller first makes it easier.");
    else if (burn_open) snprintf(buf, n, "B: dress the burn: it leaks plasma and gets infected. Drink to make up.");
    else if (p->frost == FROST_NIP) snprintf(buf, n, "Frostnip: warm it by a fire now and it recovers.");
    else if (p->frost) snprintf(buf, n, "Frostbite: rewarm gently by a fire. Don't rub it or let it refreeze.");
    else if (p->fracture && !p->splinted && part != BP_HEAD && part != BP_CHEST)
        snprintf(buf, n, "S: splint it (a splint, or 2 sticks + 1 fibre). Walking on it bleeds inside.");
    else if (inf > 0.3f) snprintf(buf, n, "A: antibiotics. Too deep for antiseptic now.");
    else if (inf > 0.05f) snprintf(buf, n, "D: clean the wound (antiseptic, or water nearby).");
    else if (grit > 0.3f) snprintf(buf, n, "D: scrub the grit out of the graze (antiseptic, or water).");
    else if (p->crush > 0.1f || h->myoglobin > 2.0f)
        snprintf(buf, n, "Crushed muscle: drink plenty to spare the kidneys.");
    else if (p->skin < 12.0f) snprintf(buf, n, "Numb with cold: get out of the wind, warm up by a fire.");
    else if (p->internal > 5.0f) snprintf(buf, n, "Internal bleeding: rest, keep warm, drink.");
    else if (part == BP_HEAD && (h->concussion > 0.0f || h->confusion > 0.0f)) snprintf(buf, n, "Concussed: rest.");
    else if (h->pain > 5.0f) snprintf(buf, n, "P: a painkiller eases pain for 6 h.");
    else return 0;
    return 1;
}

static int in_rect(const hud_state *s, float x, float y, float w, float h)
{
    int across = s->mx >= x && s->mx < x + w;
    return across && s->my >= y && s->my < y + h;
}

/* The treatment buttons along the bottom of the panel, with their keys and
 * what each risks when it is the wrong thing to do. */
static const struct {
    const char *name, *key, *note;
    int treat;
} BUTTONS[] = {
    {"Bandage", "B", "Pressure dressing on the selected part's wounds.", TREAT_BANDAGE},
    {"Splint", "S", "Holds a broken limb still.", TREAT_SPLINT},
    {"Disinfect", "D", "Antiseptic (or water nearby) on the wounds. It stings.", TREAT_DISINFECT},
    {"Cool burn", "C", "Under running water, early, so the burn stops deepening.", TREAT_COOL},
    {"Reduce", "X", "Pull a dislocated joint back in. Very painful.", TREAT_REDUCE},
    {"Painkiller", "P", "6 h of relief. Over 4 a day poisons the liver, a day later.", TREAT_PAINKILLER},
    {"Morphine", "M", "Strong relief. Too much, or with drink, and breathing stops.", TREAT_MORPHINE},
    {"Naloxone", "O", "Reverses an opioid overdose for about an hour.", TREAT_NALOXONE},
    {"Spirits", "L", "A drink: warm and numb, but heat and water leave faster.", TREAT_SPIRITS},
    {"Antibiotics", "A", "For infection. With none to treat, they only upset the gut.", TREAT_ANTIBIOTIC},
    {"Eat", "E", "The food in hand, else the best there is.", TREAT_EAT},
    {"Drink", "R", "Standing in or facing water, or a full bucket.", TREAT_DRINK},
    {"Adrenaline", "N", "For a stopped heart. On a beating one it races and can derail.", TREAT_ADRENALINE},
    {"Vest", "G", "Defibrillator vest on or off. Its AED shocks fibrillation by itself.", TREAT_VEST},
};

/* ---------------------------------------------------------- the device */

/* The vest's monitor-defibrillator, after the bench mockup: a graphite
 * plate with riveted corners, a phosphor screen with scanlines, the
 * selector knob (OFF, MON, AED, 50-360 J) and the numbered buttons. */
#define D_SUNK ui_rgba(24, 22, 22, 255)
#define D_PLATE ui_rgba(56, 52, 51, 255)
#define D_HI ui_rgba(82, 77, 75, 255)
#define D_LO ui_rgba(34, 32, 31, 255)
#define D_KEY ui_rgba(46, 43, 42, 255)
#define D_BONE ui_rgba(236, 231, 227, 255)
#define D_DIM ui_rgba(166, 160, 157, 255)
#define D_OFF ui_rgba(110, 104, 102, 255)
#define D_SCREEN ui_rgba(5, 13, 8, 255)
#define D_PHOS ui_rgba(109, 255, 155, 255)
#define D_AMBER ui_rgba(255, 191, 71, 255)
#define D_CHARGE ui_rgba(227, 178, 60, 255)
#define D_SHOCK ui_rgba(236, 122, 44, 255)

/* A raised (out = 1) or sunk edge, two pixels: light from the top left. */
static void bevel(ui *u, float x, float y, float w, float h, int out)
{
    const uint32_t a = out ? D_HI : D_LO, b = out ? D_LO : D_HI;
    ui_rect(u, x, y, w, 2, a);
    ui_rect(u, x, y, 2, h, a);
    ui_rect(u, x, y + h - 2, w, 2, b);
    ui_rect(u, x + w - 2, y, 2, h, b);
}

/* A filled disc as a fan of triangles (degenerate quads), clockwise. */
static void disc(ui *u, float cx, float cy, float r, float a0, float a1, int n, uint32_t col)
{
    for (int i = 0; i < n; i++) {
        const float t0 = a0 + (a1 - a0) * (float)i / (float)n, t1 = a0 + (a1 - a0) * (float)(i + 1) / (float)n;
        const float xy[8] = {cx,
                             cy,
                             cx + r * sinf(t0),
                             cy - r * cosf(t0),
                             cx + r * sinf(t1),
                             cy - r * cosf(t1),
                             cx + r * sinf(t1),
                             cy - r * cosf(t1)};
        ui_quad(u, xy, col);
    }
}

/* What the screen's status line says, short enough for it. */
static void screen_status(const health *h, char *b, size_t n)
{
    const defib_state *d = &h->defib;
    const int arrest = !health_rhythm_perfusing(h->rhythm);
    if (d->shocks && d->since_shock < 2.0f && (d->phase == DEFIB_ANALYSE || d->phase == DEFIB_MONITOR)) {
        snprintf(b, n, "SHOCK %d DELIVERED", d->shocks);
        return;
    }
    switch (d->phase) {
    case DEFIB_ANALYSE: snprintf(b, n, "ANALYSING - HANDS OFF"); return;
    case DEFIB_CHARGE:
        snprintf(b, n, d->knob == DEFIB_KNOB_AED ? "SHOCK ADVISED %.0f J" : "CHARGING %.0f J", (double)d->joules);
        return;
    case DEFIB_CLEAR: snprintf(b, n, "STAND CLEAR  %.0f", ceil((double)d->timer)); return;
    case DEFIB_READY: snprintf(b, n, "%.0f J READY - PRESS SHOCK", (double)d->joules); return;
    case DEFIB_SYNC: snprintf(b, n, "SYNC - WAITING FOR R"); return;
    default: break;
    }
    const int left = (int)ceilf(h->cpr.interval);
    if (d->shocks && d->since_shock < 5.0f) snprintf(b, n, "SHOCK %d DELIVERED", d->shocks);
    else if (left > 0 && d->knob == DEFIB_KNOB_AED) snprintf(b, n, "CPR - ANALYSE IN %d:%02d", left / 60, left % 60);
    else if (d->knob == DEFIB_KNOB_MANUAL) snprintf(b, n, "MANUAL %.0f J - K CHARGES", (double)d->dial);
    else if (d->knob == DEFIB_KNOB_MONITOR) snprintf(b, n, "MONITOR ONLY");
    else if (arrest) snprintf(b, n, "NO SHOCK ADVISED");
    else snprintf(b, n, "MONITORING");
}

/* One small trace row on the screen: label, sweep, reading at the right. */
static void screen_row(ui *u, const health *h, const float *buf, float x, float y, float w, float lo, float hi,
                       uint32_t col, const char *label, const char *value)
{
    ui_text(u, x, y, 1, ui_alpha(col, 0.6f), label);
    trace_sweep(u, buf, h->wave_pos, x + 30, y - 4, w - 30 - 48, 16, lo, hi, col);
    ui_text(u, x + w - ui_text_width(value, 1), y, 1, col, value);
}

/* The phosphor screen: the pads' ECG large, pressure, oximetry and
 * capnography below, the mode and shock count above, the device's prompt
 * at the foot. Off, it is dark glass. */
static void device_screen(ui *u, const health *h, float x, float y, float w, float hh)
{
    const defib_state *d = &h->defib;
    ui_rect(u, x, y, w, hh, D_SCREEN);
    for (int i = 1; 12.0f * (float)i < w - 2; i++)
        ui_rect(u, x + 12.0f * (float)i, y + 2, 1, hh - 4, ui_alpha(D_PHOS, 0.05f));
    for (int i = 1; 12.0f * (float)i < hh - 2; i++)
        ui_rect(u, x + 2, y + 12.0f * (float)i, w - 4, 1, ui_alpha(D_PHOS, 0.05f));
    const float ix = x + 6, iw = w - 12;
    if (d->knob != DEFIB_KNOB_OFF) {
        char b[48] = {0};
        const int arrest = !health_rhythm_perfusing(h->rhythm);
        ui_text(u, ix, y + 5, 1, ui_alpha(D_PHOS, 0.6f), "HR");
        ui_text(u, ix + 14, y + 5, 1, beat_color(h), UI_CH_HEART);
        snprintf(b, sizeof b, arrest ? "---" : "%.0f", (double)h->hr);
        ui_text(u, ix + 24, y + 5, 1, arrest && blink(h, 2) ? C_ART : D_PHOS, b);
        if (d->knob == DEFIB_KNOB_MANUAL) snprintf(b, sizeof b, "%.0f J%s", (double)d->dial, d->sync ? " SYNC" : "");
        else snprintf(b, sizeof b, "%s", d->knob == DEFIB_KNOB_AED ? "AED" : "MONITOR");
        ui_text(u, x + (w - ui_text_width(b, 1)) * 0.5f, y + 5, 1, D_AMBER, b);
        snprintf(b, sizeof b, "SHOCKS %d", d->shocks);
        ui_text(u, ix + iw - ui_text_width(b, 1), y + 5, 1, ui_alpha(D_PHOS, 0.6f), b);

        /* The pads' lead, large; the rhythm's name in its corner. */
        trace_sweep(u, h->ecg, h->wave_pos, ix, y + 18, iw, 50, -0.6f, 1.6f, D_PHOS);
        if (h->rhythm != RHYTHM_SINUS) {
            const char *r = health_rhythm_short(h->rhythm);
            ui_text(u, ix + iw - ui_text_width(r, 1), y + 18, 1, arrest ? C_ART : D_AMBER, r);
        }
        snprintf(b, sizeof b, "%.0f/%.0f", (double)h->sbp, (double)h->dbp);
        const float top = h->sbp > 150.0f ? 40.0f * ceilf((h->sbp + 20.0f) / 40.0f) : 160.0f;
        screen_row(u, h, h->art, ix, y + 82, iw, 0.0f, top, C_ART, "ART", b);
        const int sp = health_spo2_reading(h);
        if (sp < 0) snprintf(b, sizeof b, "--");
        else snprintf(b, sizeof b, "%d%%", sp);
        screen_row(u, h, h->pleth, ix, y + 101, iw, -0.05f, 1.1f, C_PLETH, "SpO2", b);
        snprintf(b, sizeof b, "%.0f RR%.0f", (double)h->etco2, (double)h->rr);
        screen_row(u, h, h->capno, ix, y + 120, iw, 0.0f, 50.0f, C_CO2, "CO2", b);
        screen_status(h, b, sizeof b);
        const int urgent = d->phase == DEFIB_CLEAR || d->phase == DEFIB_READY || d->phase == DEFIB_SYNC;
        ui_text(u, x + (w - ui_text_width(b, 1)) * 0.5f, y + hh - 14, 1, urgent && blink(h, 2) ? D_BONE : D_AMBER, b);
    }
    /* Scanlines and the dark edges of curved glass. */
    for (int i = 0; 3.0f * (float)i + 1 < hh; i++) ui_rect(u, x, y + 1 + 3.0f * (float)i, w, 1, ui_rgba(0, 0, 0, 70));
    const uint32_t dark = ui_rgba(0, 0, 0, 150), clear = ui_rgba(0, 0, 0, 0);
    ui_rect4(u, x, y, w, 10, dark, dark, clear, clear);
    ui_rect4(u, x, y + hh - 10, w, 10, clear, clear, dark, dark);
    ui_rect4(u, x, y, 10, hh, dark, clear, clear, dark);
    ui_rect4(u, x + w - 10, y, 10, hh, clear, dark, dark, clear);
    bevel(u, x - 2, y - 2, w + 4, hh + 4, 0);
}

/* A device key: a numbered tag, its name, its keyboard key boxed at the
 * right; `fill` of it lit in `lit` (the charge filling, a ready shock). */
static int device_key(ui *u, const hud_state *s, float x, float y, float w, float hh, const char *num, uint32_t num_col,
                      const char *name, const char *key, int live, float fill, uint32_t lit)
{
    const int hot = live && in_rect(s, x, y, w, hh);
    ui_rect(u, x, y, w, hh, hot ? D_HI : D_KEY);
    if (fill > 0.0f) ui_rect(u, x + 2, y + 2, (w - 4) * clamp01(fill), hh - 4, lit);
    bevel(u, x, y, w, hh, 1);
    float tx = x + 5;
    const float ty = y + (hh - 7) * 0.5f;
    if (num) {
        ui_rect(u, x + 4, y + 3, 11, hh - 6, live ? num_col : D_OFF);
        ui_text(u, x + 7, ty, 1, D_SUNK, num);
        tx = x + 19;
    }
    const int on = fill >= 1.0f;
    ui_text(u, tx, ty, 1, on ? D_SUNK : (live ? D_BONE : D_OFF), name);
    if (key) {
        const float kw = ui_text_width(key, 1) + 4;
        const uint32_t kc = on ? D_SUNK : (live ? D_DIM : D_OFF);
        ui_frame(u, x + w - kw - 4, y + (hh - 11) * 0.5f, kw, 11, 1, kc);
        ui_text(u, x + w - kw - 2, ty, 1, kc, key);
    }
    return hot && s->click;
}

/* The selector knob: the dial's labels round it from OFF at the lower
 * left, clockwise through MON and AED to 360 J at the lower right; the
 * set one lit (the modes in amber). A label is a button; so is either
 * half of the knob, turning it a notch that way. */
static void device_knob(ui *u, const health *h, hud_state *s, float cx, float cy)
{
    const float pi = 3.14159265f, r = 20.0f, label_r = 37.0f;
    const int at = health_defib_position(h);
    for (int p = 0; p < DEFIB_POSITIONS; p++) {
        const float a = (-135.0f + 30.0f * (float)p) * pi / 180.0f;
        const char *name = health_defib_position_name(p);
        const float tw = ui_text_width(name, 1), lx = cx + label_r * sinf(a), ly = cy - label_r * cosf(a);
        /* Labels sit outside the circle: anchored on their inner edge. */
        const float bx = sinf(a) < -0.1f ? lx - tw : (sinf(a) > 0.1f ? lx : lx - tw * 0.5f), by = ly - 3.5f;
        const int mode = p < 3, on = p == at;
        if (on) ui_rect(u, bx - 2, by - 2, tw + 4, 11, mode ? D_AMBER : D_BONE);
        ui_text(u, bx, by, 1, on ? D_SUNK : (mode ? D_AMBER : D_DIM), name);
        if (in_rect(s, bx - 2, by - 2, tw + 4, 11) && s->click) s->pick_treat = TREAT_DEFIB_SET + p;
    }
    disc(u, cx, cy + 1.5f, r + 3.0f, 0.0f, 2.0f * pi, 24, D_LO); /* its shadow and rim */
    disc(u, cx, cy, r + 2.0f, 0.0f, 2.0f * pi, 24, D_HI);
    for (int k = 0; k < 30; k++) /* the knurled grip */
        disc(u, cx, cy, r, (float)k * 2.0f * pi / 30.0f, (float)(k + 1) * 2.0f * pi / 30.0f, 1,
             (k & 1) ? ui_rgba(38, 36, 35, 255) : ui_rgba(50, 47, 46, 255));
    disc(u, cx, cy, 7.0f, 0.0f, 2.0f * pi, 12, ui_rgba(44, 41, 40, 255));
    const float a = (-135.0f + 30.0f * (float)at) * pi / 180.0f;
    ui_line(u, cx + 5.0f * sinf(a), cy - 5.0f * cosf(a), cx + (r - 2.0f) * sinf(a), cy - (r - 2.0f) * cosf(a), 3.0f,
            D_BONE);
    if (s->click && in_rect(s, cx - r, cy - r, r, 2 * r)) s->pick_treat = TREAT_DEFIB_DOWN;
    else if (s->click && in_rect(s, cx, cy - r, r, 2 * r)) s->pick_treat = TREAT_DEFIB_UP;
}

/* The compression device's strip, 20 px high: Z runs it (lit green while
 * it pushes, amber while it holds for the AED), - and + set the depth
 * either side of its readout. Being strapped on, just a note. */
static void compressor(ui *u, const health *h, hud_state *s, float x, float y, float w)
{
    if (!h->cpr.worn) {
        ui_text(u, x, y + 6, 1, D_DIM, "Strapping the compressor on...");
        return;
    }
    const int pumping = health_cpr_pumping(h);
    const char *name = pumping ? "CPR on" : (h->cpr.running ? "CPR held" : "CPR off");
    if (device_key(u, s, x, y, w - 86, 20, NULL, 0, name, "Z", 1, h->cpr.running ? 1.0f : 0.0f,
                   ui_alpha(pumping ? D_PHOS : D_AMBER, 0.35f)))
        s->pick_treat = TREAT_CPR_RUN;
    const float dx = x + w - 80;
    if (device_key(u, s, dx, y, 18, 20, NULL, 0, "-", NULL, h->cpr.depth > CPR_SHALLOW, 0.0f, 0))
        s->pick_treat = TREAT_CPR_SHALLOWER;
    char cm[16] = {0};
    snprintf(cm, sizeof cm, "%.0f cm", (double)health_cpr_depth_cm(h->cpr.depth));
    ui_rect(u, dx + 21, y, 38, 20, D_SUNK);
    bevel(u, dx + 21, y, 38, 20, 0);
    ui_text(u, dx + 21 + (38 - ui_text_width(cm, 1)) * 0.5f, y + 6.5f, 1, D_PHOS, cm);
    if (device_key(u, s, dx + 62, y, 18, 20, NULL, 0, "+", NULL, h->cpr.depth < CPR_DEEP, 0.0f, 0))
        s->pick_treat = TREAT_CPR_DEEPER;
}

/* The whole device, w x hh at x, y. */
static void device(ui *u, const health *h, hud_state *s, float x, float y, float w, float hh)
{
    const defib_state *d = &h->defib;
    ui_rect(u, x, y, w, hh, D_PLATE);
    bevel(u, x, y, w, hh, 1);
    const float rv[4][2] = {{x + 5, y + 5}, {x + w - 9, y + 5}, {x + 5, y + hh - 9}, {x + w - 9, y + hh - 9}};
    for (int i = 0; i < 4; i++) {
        ui_rect(u, rv[i][0], rv[i][1], 4, 4, D_LO);
        ui_rect(u, rv[i][0], rv[i][1], 1, 1, D_HI);
    }
    const float sh = 150.0f;
    device_screen(u, h, x + 10, y + 10, w - 20, sh);

    /* Under the screen: 1 select on the left, 2 charge and 3 shock on
     * the right, as the steps go. */
    const float cy = y + 10 + sh + 8;
    const char *tape = "1 SELECT  [ ]";
    ui_rect(u, x + 10, cy, ui_text_width(tape, 1) + 8, 10, D_BONE);
    ui_text(u, x + 14, cy + 1, 1, D_SUNK, tape);
    device_knob(u, h, s, x + 66, cy + 60);

    const int manual = d->knob == DEFIB_KNOB_MANUAL, aed = d->knob == DEFIB_KNOB_AED;
    const float bx = x + 128, bw = w - 10 - 128;
    const float charge = d->phase == DEFIB_CHARGE ? d->joules / fmaxf(manual ? d->dial : d->joules + 1.0f, 1.0f)
                         : (d->phase == DEFIB_READY || d->phase == DEFIB_SYNC) ? 1.0f
                                                                               : 0.0f;
    if (device_key(u, s, bx, cy, bw, 20, "2", D_CHARGE, "Charge", "K", manual, charge, ui_alpha(D_CHARGE, 0.35f)))
        s->pick_treat = TREAT_DEFIB_CHARGE;
    const int ready = d->phase == DEFIB_READY || d->phase == DEFIB_SYNC || d->phase == DEFIB_CLEAR;
    if (device_key(u, s, bx, cy + 25, bw, 20, "3", D_SHOCK, "Shock", "J", manual || aed,
                   ready && blink(h, 2) ? 1.0f : 0.0f, ui_alpha(D_SHOCK, 0.6f)))
        s->pick_treat = TREAT_SHOCK;
    if (device_key(u, s, bx, cy + 50, bw, 18, NULL, 0, "Sync", "Y", manual, d->sync ? 1.0f : 0.0f,
                   ui_alpha(D_PHOS, 0.25f)))
        s->pick_treat = TREAT_DEFIB_SYNC;
    if (device_key(u, s, bx, cy + 72, bw, 18, NULL, 0, "Disarm", NULL, manual && (ready || d->phase == DEFIB_CHARGE),
                   0.0f, 0))
        s->pick_treat = TREAT_DEFIB_DISARM;
    if (h->cpr.worn || h->cpr.fitting > 0.0f) {
        compressor(u, h, s, x + 10, y + hh - 28, w - 20);
        return;
    }
    ui_text_wrap(u, x + 10, y + hh - 26, w - 20, 2, 1, D_DIM,
                 manual                          ? "Read the trace, charge, shock. Sync: rhythms with a pulse."
                 : aed                           ? "AED: it analyses and shocks by itself. J shocks now."
                 : d->knob == DEFIB_KNOB_MONITOR ? "Monitor: it watches and never shocks."
                                                 : "Off: the screen is dark.");
}

/* Without the vest the column is free: a note where the device goes,
 * and the compressor's strip at its foot once that is on. */
static void device_slot(ui *u, const health *h, hud_state *s, float x, float y, float w, float hh)
{
    ui_frame(u, x, y, w, hh, 1, ui_alpha(C_BORDER, 0.5f));
    const char *a = "No defibrillator", *b = "G puts the vest on";
    ui_text(u, x + (w - ui_text_width(a, 1)) * 0.5f, y + hh * 0.5f - 10, 1, C_DIM, a);
    ui_text(u, x + (w - ui_text_width(b, 1)) * 0.5f, y + hh * 0.5f + 2, 1, C_HINT, b);
    if (h->cpr.worn || h->cpr.fitting > 0.0f) {
        ui_rect(u, x + 4, y + hh - 32, w - 8, 28, D_PLATE);
        bevel(u, x + 4, y + hh - 32, w - 8, 28, 1);
        compressor(u, h, s, x + 10, y + hh - 28, w - 20);
    } else {
        const char *c = "U straps the compressor on";
        ui_text(u, x + (w - ui_text_width(c, 1)) * 0.5f, y + hh * 0.5f + 14, 1, C_HINT, c);
    }
}

/* The panel on a grid: 8 px margins and gutters. Column 1 is the body,
 * column 2 organs and body state, both with supplies and events under
 * them; column 3, the full height, is the vest's defibrillator (or the
 * empty slot where it goes); treatment buttons across the foot. 632 x 352
 * is the most a 640 x 360 window holds at the GUI's smallest scale. */
#define PANEL_W 632.0f /* 8 + COL1_W + 8 + COL2_W + 8 + COL3_W + 8 */
#define PANEL_H 352.0f
#define COL1_W 216.0f
#define COL2_W 166.0f
#define COL3_W 218.0f

static void panel(ui *u, const health *h, hud_state *s)
{
    ui_rect(u, 0, 0, u->w, u->h, ui_rgba(0, 0, 0, 140));
    const float pw = PANEL_W, ph = PANEL_H;
    /* Drop the GUI scale until the fixed-size panel fits whole: a high
     * override (or a small window) otherwise leaves logical pixels short
     * and runs the panel off the edge. Restored below, since the cursor
     * and anything drawn after read u->scale at its usual value. */
    const float saved_scale = u->scale, saved_w = u->w, saved_h = u->h;
    ui_fit(u, pw + 8, ph + 8);
    const float x0 = floorf((u->w - pw) * 0.5f), y0 = floorf((u->h - ph) * 0.5f);
    /* The mouse in the fitted panel's own pixels. */
    const float mscale = saved_scale / u->scale;
    const float smx = s->mx, smy = s->my;
    s->mx *= mscale;
    s->my *= mscale;
    ui_rect(u, x0, y0, pw, ph, C_PANEL);
    ui_frame(u, x0, y0, pw, ph, 1, C_BORDER);
    char buf[200] = {0};
    const float c1 = x0 + 8, c2 = c1 + COL1_W + 8, c3 = c2 + COL2_W + 8, top = y0 + 20;
    const float foot = y0 + ph - 32; /* the rule above the buttons */

    ui_text(u, c1, y0 + 5, 1, C_HEAD, "HEALTH");
    int mins = (int)(h->t / 60.0);
    const char *cons = health_cons_name(h->conscious);
    snprintf(buf, sizeof buf, "%s   core %.1f" UI_CH_DEGREE "C   air %.0f" UI_CH_DEGREE "C   alive %d:%02d", cons,
             (double)h->temp, (double)h->air_temp, mins / 60, mins % 60);
    ui_text(u, x0 + pw - 8 - ui_text_width(buf, 1), y0 + 5, 1, h->conscious == CONS_ALERT ? C_DIM : SEV[2], buf);
    ui_rect(u, x0 + 1, y0 + 15, pw - 2, 1, C_BORDER);

    /* Column 1: body diagram and per-part status; the selected part gets
     * its full status and what would help, below. */
    body_diagram(u, h, s->sel, c1 + 9, top + 6);
    const float lx = c1 + 76, lw = COL1_W - 76;
    for (int p = 0; p < BP_COUNT; p++) {
        float py = top + (float)p * 21;
        rectf r = part_rect(p, c1 + 9, top + 6);
        int hot = in_rect(s, r.x, r.y, r.w, r.h) || in_rect(s, lx - 3, py - 2, lw + 3, 20);
        if (hot) {
            ui_rect(u, lx - 3, py - 2, lw + 3, 20, ui_rgba(255, 255, 255, 3));
            if (s->click) s->pick_part = p;
        }
        int sev = health_part_status(h, p, buf, sizeof buf);
        if (p == s->sel) ui_rect(u, lx - 3, py - 2, lw + 3, 20, ui_rgba(255, 255, 255, 6));
        ui_textf(u, lx, py, 1, p == s->sel ? C_HEAD : SEV[sev], "%d %s", p + 1, health_part_name(p));
        ui_text_wrap(u, lx + 6, py + 10, lw - 6, 1, 1, sev ? SEV[sev] : C_DIM, buf);
    }
    int sel_sev = health_part_status(h, s->sel, buf, sizeof buf);
    const float dy = top + 156; /* below the diagram's feet */
    ui_textf(u, c1, dy, 1, C_HEAD, "%s (skin %.0f" UI_CH_DEGREE "C):", health_part_name(s->sel),
             (double)h->part[s->sel].skin);
    int nl = ui_text_wrap(u, c1, dy + 10, COL1_W, 2, 1, sel_sev ? SEV[sel_sev] : C_DIM, buf);
    if (advice(h, s->sel, buf, sizeof buf)) /* three lines in all, above the supplies */
        ui_text_wrap(u, c1, dy + 12 + (float)nl * 10, COL1_W, 3 - nl, 1, ui_rgba(250, 235, 150, 255), buf);

    /* Column 2: organs and body state. */
    const float ox = c2;
    ui_text(u, ox, top, 1, C_HEAD, "ORGANS");
    for (int o = 0; o < ORG_COUNT; o++) {
        int sev = health_organ_status(h, o, buf, sizeof buf);
        float ry = top + 11 + (float)o * 10;
        ui_text(u, ox, ry, 1, C_DIM, health_organ_name(o));
        ui_text(u, ox + 50, ry, 1, SEV[sev], buf);
    }
    float sy = top + 74;
    ui_text(u, ox, sy, 1, C_HEAD, "BODY");
    sy += 11;
    float vol = h->blood / health_blood_normal(h);
    snprintf(buf, sizeof buf, "%.2f L", (double)h->blood);
    labelled_bar(u, ox, sy, "Blood", clamp01((vol - 0.5f) / 0.5f), vol < 0.7f ? SEV[3] : ui_rgba(210, 40, 40, 255),
                 buf);
    sy += 10;
    float hyd = health_hydration(h);
    snprintf(buf, sizeof buf, "%.0f%%", (double)(hyd * 100.0f));
    labelled_bar(u, ox, sy, "Hydration", hyd, ui_rgba(60, 140, 240, 255), buf);
    sy += 10;
    float sat = 1.0f - health_hunger(h);
    snprintf(buf, sizeof buf, "%.0f%%", (double)(sat * 100.0f));
    labelled_bar(u, ox, sy, "Food", sat, ui_rgba(235, 150, 50, 255), buf);
    sy += 10;
    snprintf(buf, sizeof buf, "%.0f kcal", (double)h->glycogen);
    labelled_bar(u, ox, sy, "Glycogen", h->glycogen / GLYCOGEN_MAX, ui_rgba(200, 120, 220, 255), buf);
    sy += 10;
    snprintf(buf, sizeof buf, "%.0f%%", (double)(health_stamina(h) * 100.0f));
    labelled_bar(u, ox, sy, "Stamina", health_stamina(h), ui_rgba(235, 215, 60, 255), buf);
    sy += 10;
    snprintf(buf, sizeof buf, "%.1f/10", (double)h->pain);
    labelled_bar(u, ox, sy, "Pain", h->pain / 10.0f, h->pain > 6.0f ? SEV[3] : SEV[1], buf);
    sy += 10;
    snprintf(buf, sizeof buf, "%.1f" UI_CH_DEGREE "C", (double)h->temp);
    labelled_bar(u, ox, sy, "Core temp", clamp01((h->temp - 30.0f) / 12.0f),
                 h->temp < 35.0f ? ui_rgba(90, 160, 255, 255) : (h->temp > 38.3f ? SEV[2] : SEV[0]), buf);
    sy += 11;
    ui_textf(u, ox, sy, 1, C_DIM, "Hb %.1f g/dL   lactate %.1f", (double)health_hb(h), (double)h->lactate);
    sy += 10;
    ui_textf(u, ox, sy, 1, C_DIM, "CO %.1f L/min   SV %.0f mL", (double)h->co, (double)h->sv);
    sy += 10;
    ui_textf(u, ox, sy, 1, C_DIM, "PaCO2 %.0f   PaO2 %.0f mmHg", (double)h->paco2, (double)h->pao2);
    sy += 10;
    float loss = h->bleed_ext + h->bleed_int;
    ui_textf(u, ox, sy, 1, loss >= 5.0f ? SEV[3] : C_DIM, "Blood loss %.0f mL/min", (double)loss);

    /* Column 3: the vest's defibrillator, only while it is worn. */
    if (h->defib.phase != DEFIB_OFF) device(u, h, s, c3, top, COL3_W, foot - 5 - top);
    else device_slot(u, h, s, c3, top, COL3_W, foot - 5 - top);

    /* Under columns 1 and 2: supplies, events, the last result. */
    const float bw2 = COL1_W + 8 + COL2_W;
    float by = top + 201;
    ui_rect(u, x0 + 1, by - 5, c3 - 5 - x0, 1, C_BORDER);
    ui_text(u, c1, by, 1, C_HEAD, "SUPPLIES");
    struct {
        const char *name;
        item_id id;
    } sup[12] = {
        {"Bandages", I_BANDAGE},       {"Splints", I_SPLINT},
        {"Antiseptic", I_ANTISEPTIC},  {"Plant fibre", I_FIBRE},
        {"Sticks", I_STICK},           {"Painkillers", I_PAINKILLER},
        {"Apples", I_APPLE},           {"Water bucket", I_WATER_BUCKET},
        {"Antibiotics", I_ANTIBIOTIC}, {"Morphine", I_MORPHINE},
        {"Naloxone", I_NALOXONE},      {"Spirits", I_SPIRITS},
    };
    for (int i = 0; i < 12; i++) {
        const int col = i % 4, row = i / 4;
        int n = s->inv ? inv_count(s->inv, sup[i].id) : 0;
        ui_textf(u, c1 + (float)col * (bw2 / 4), by + 11 + (float)row * 10, 1, n ? C_TEXT : C_DIM, "%s %d", sup[i].name,
                 n);
    }
    const float ey = by + 45;
    ui_text(u, c1, ey, 1, C_HEAD, "EVENTS");
    for (int i = 0, n = 0; i < HEALTH_LOG && n < 3; i++) { /* the newest three */
        if (!h->log[i][0]) continue;
        ui_text_wrap(u, c1, ey + 11 + (float)n * 10, bw2, 1, 1, i == 0 ? C_TEXT : C_DIM, h->log[i]);
        n++;
    }
    const float ny = foot - 11; /* the last result, or the hovered button's note */
    if (s->msg[0] && s->msg_age < 10.0f)
        ui_text_wrap(u, c1, ny, bw2, 1, 1, ui_alpha(SEV[1], clamp01(10.0f - s->msg_age)), s->msg);
    ui_rect(u, x0 + 1, foot, pw - 2, 1, C_BORDER);
    /* Treatments as buttons (the keys still work); the hovered one says
     * what it does, and what it risks, where the last result shows. */
    const int nb = (int)(sizeof BUTTONS / sizeof BUTTONS[0]), per_row = (nb + 1) / 2;
    const float gap = 4, bw = (pw - 16 - (float)(per_row - 1) * gap) / (float)per_row;
    for (int i = 0; i < nb; i++) {
        float bx = c1 + (float)(i % per_row) * (bw + gap), by2 = foot + 4 + (i >= per_row ? 13.0f : 0.0f);
        int hot = in_rect(s, bx, by2, bw, 12);
        int risky = BUTTONS[i].treat == TREAT_ADRENALINE || BUTTONS[i].treat == TREAT_MORPHINE;
        ui_rect(u, bx, by2, bw, 12, hot ? ui_rgba(66, 58, 58, 255) : ui_rgba(30, 28, 28, 255));
        ui_frame(u, bx, by2, bw, 12, 1, risky ? ui_alpha(SEV[2], hot ? 1.0f : 0.6f) : (hot ? C_ACCENT : C_BORDER));
        char lab[24] = {0};
        snprintf(lab, sizeof lab, "%s %s", BUTTONS[i].key, BUTTONS[i].name);
        ui_text(u, bx + (bw - ui_text_width(lab, 1)) * 0.5f, by2 + 3, 1, hot ? C_HEAD : C_TEXT, lab);
        if (hot) {
            ui_rect(u, c1, ny - 1, bw2, 10, C_PANEL);
            ui_text_wrap(u, c1, ny, bw2, 1, 1, risky ? SEV[2] : C_HINT, BUTTONS[i].note);
            if (s->click) s->pick_treat = BUTTONS[i].treat;
        }
    }
    s->mx = smx;
    s->my = smy;
    u->scale = saved_scale;
    u->w = saved_w;
    u->h = saved_h;
}

/* ------------------------------------------------------------ death */

static void death_screen(ui *u, const health *h)
{
    ui_rect(u, 0, 0, u->w, u->h, ui_rgba(70, 0, 0, 205));
    const char *t = "YOU DIED";
    ui_text(u, (u->w - ui_text_width(t, 4)) * 0.5f, u->h * 0.3f, 4, ui_rgba(255, 220, 220, 255), t);
    const char *c = health_death_text(h->cause);
    ui_text(u, (u->w - ui_text_width(c, 2)) * 0.5f, u->h * 0.3f + 44, 2, C_TEXT, c);
    char b[96] = {0};
    int secs = (int)h->t;
    snprintf(b, sizeof b, "Survived %d min %02d s", secs / 60, secs % 60);
    ui_text(u, (u->w - ui_text_width(b, 1)) * 0.5f, u->h * 0.3f + 72, 1, C_DIM, b);
    for (int i = 0, n = 0; i < HEALTH_LOG && n < 3; i++) {
        if (!h->log[i][0]) continue;
        ui_text(u, (u->w - ui_text_width(h->log[i], 1)) * 0.5f, u->h * 0.3f + 90 + (float)n * 10, 1, C_DIM, h->log[i]);
        n++;
    }
    if (blink(h, 1)) {
        const char *r = "Press Enter to respawn";
        ui_text(u, (u->w - ui_text_width(r, 1)) * 0.5f, u->h * 0.3f + 130, 1, C_HEAD, r);
    }
}

/* Out cold in arrest with the vest or the compressor on: the vest's
 * screen seen through the dark, the trace narrowing as the brain's
 * reserve goes, and the devices' keys drifting further from the hand
 * (health_panel_drift). */
static void arrest_view(ui *u, const health *h, const hud_state *s)
{
    const float drift = health_panel_drift(h), t = s->clock; /* the frame clock: smooth at any rate */
    const float dx = 6.0f * drift * sinf(1.3f * t), dy = 6.0f * drift * cosf(0.9f * t);
    const float a = 1.0f - 0.5f * drift * (0.5f + 0.5f * sinf(7.0f * t));
    const float w = 300.0f, x = (u->w - w) * 0.5f, y = u->h * 0.35f, rh = 40.0f;
    ui_rect(u, x, y, w, rh, ui_rgba(0, 0, 0, 200));
    /* Without the vest's pads there is no trace to see. */
    if (h->vest.worn)
        trace_sweep(u, h->ecg, h->wave_pos, x + 4, y + 4, w - 8, rh - 8, -0.6f, 1.6f, ui_alpha(C_ECG, 0.8f));
    /* The tunnel closes in from both sides as the brain starves or dies
     * (open as consciousness goes, nearly shut near the end). */
    const float side = 0.45f * w * drift;
    ui_rect(u, x, y, side, rh, ui_rgba(0, 0, 0, 255));
    ui_rect(u, x + w - side, y, side, rh, ui_rgba(0, 0, 0, 255));
    char b[64] = {0};
    if (h->vest.worn) defib_prompt(h, b, sizeof b);
    else if (health_cpr_pumping(h))
        snprintf(b, sizeof b, "Compressions %.0f cm", (double)health_cpr_depth_cm(h->cpr.depth));
    else snprintf(b, sizeof b, "Compressor off");
    ui_text(u, (u->w - ui_text_width(b, 1)) * 0.5f + dx, y + rh + 8 + dy, 1, ui_rgba(206, 202, 202, (int)(200.0f * a)),
            b);
    const char *vest = h->defib.knob == DEFIB_KNOB_MANUAL ? "[ ]  knob   K  charge   J  shock   Y  sync"
                                                          : "[ ]  knob   J  shock now";
    const char *cpr = h->cpr.running ? "Z  stop CPR   - =  depth" : "Z  start CPR   - =  depth";
    const char *k1 = h->vest.queued ? "..." : h->vest.worn ? vest : cpr;
    const char *k2 = h->vest.queued || !h->vest.worn || !h->cpr.worn ? "" : cpr;
    const uint32_t kc = ui_rgba(160, 154, 154, (int)(170.0f * a));
    ui_text(u, (u->w - ui_text_width(k1, 1)) * 0.5f - dx, y + rh + 24 + dy, 1, kc, k1);
    ui_text(u, (u->w - ui_text_width(k2, 1)) * 0.5f - dx, y + rh + 36 + dy, 1, kc, k2);
}

void hud_draw(ui *u, const health *h, hud_state *s)
{
    s->pick_part = s->pick_treat = -1;
    if (h->dead) {
        death_screen(u, h);
        return;
    }
    effects(u, h, s);
    /* Out cold, only what the senses still reach: in arrest, the worn
     * devices' screen and keys; with a beating heart (watch only) nothing
     * but the depth word effects() drew. */
    if (!health_awake(h)) {
        if (health_can_operate(h)) arrest_view(u, h, s);
    } else if (s->panel) panel(u, h, s);
    else hud(u, h, s);
}
