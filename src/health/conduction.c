/* The heart's timing (conduction.h). */
#include "conduction.h"

#include "chance.h"
#include "health.h"

#include <math.h>
#include <string.h>

#define AV_REFRACTORY 0.25   /* s, the AV node after passing a sinus impulse */
/* A ventricular action potential's length, from human action potentials
 * recorded in vivo (Franz et al. 1988, CREDITS.md). Most of the change
 * with rate comes at once: a beat is shorter the less time the muscle had
 * to recover since the last one ended (restitution, on its diastolic
 * interval DI), APD = steady - 0.30 exp(-DI / 0.12) s. The rest comes over
 * minutes as the muscle adapts to the rate, here over ~30 s of cycles
 * (cl_mem): steady = 0.30 s at 70 bpm, 10 ms less per 100 ms of shorter
 * cycle. Together: 0.30 s at 70 bpm, 0.28 at 85, 0.16 at 200, about as QT
 * follows Bazett's relation. The curve's slope passes 1, and beats start
 * to alternate long and short, only above ~260 bpm. */
#define APD_REST 0.30
#define APD_SLOPE 0.13
#define CL_REST 0.857
#define CL_ADAPT 30.0
#define APD_FALL 0.30
#define APD_TAU 0.12

static double urand(uint32_t *s) { return (double)chance_unit(s); }

void cond_init(conduction *k)
{
    memset(k, 0, sizeof *k);
    k->t_atria = k->t_vent = k->prev_vent = -1.0;
    k->pending_av = k->pending_ect = k->esc_ref = -1.0;
    k->next_af = k->next_own = -1.0;
    k->ap_free = -1.0;
    k->rhythm = -1;
    k->sa_phase = 0.98f;
    k->apd = k->apd_prev = (float)APD_REST;
    k->cl_mem = (float)CL_REST;
}

double cond_apd(double di, double cl)
{
    double steady = APD_REST + APD_SLOPE * (fmin(fmax(cl, 0.15), 2.0) - CL_REST);
    return fmax(steady - APD_FALL * exp(-fmax(di, 0.0) / APD_TAU), 0.05);
}

float cond_atria_on(int rhythm)
{
    /* Flutter's atria beat 300 times a minute, too fast to fill and push;
     * in SVT they contract with the ventricles, against shut valves. */
    return (rhythm == RHYTHM_AF || rhythm == RHYTHM_FLUTTER || rhythm == RHYTHM_SVT || rhythm == RHYTHM_VF ||
            rhythm == RHYTHM_ASYSTOLE)
               ? 0.0f
               : 1.0f;
}

float cond_vent_on(int rhythm)
{
    /* Fibrillating muscle only quivers, out of step, and moves no blood:
     * even a weak squeeze fired hundreds of times a minute would pump once
     * the pressure has fallen to the veins'. */
    return (rhythm == RHYTHM_VF || rhythm == RHYTHM_ASYSTOLE) ? 0.0f : 1.0f;
}

static int sinus_node_runs(int r)
{
    /* SVT's circuit fires the atria backwards each turn, resetting the node. */
    return r != RHYTHM_AF && r != RHYTHM_FLUTTER && r != RHYTHM_ASYSTOLE && r != RHYTHM_VF && r != RHYTHM_SVT;
}
/* Rhythms that drive the ventricles from a circuit or focus of their own,
 * which the atria's impulses can't get into; SVT's circuit runs through
 * the AV node, so it holds the node too. */
static int own_focus(int r) { return r == RHYTHM_VT || r == RHYTHM_PVT || r == RHYTHM_VF || r == RHYTHM_SVT; }

/* s a ventricle can't fire again after a beat. Its action potential
 * shortens with the rate, as the QT interval does (about with the root
 * of the last interval): 0.3 s at rest, 0.19 s (~315 a minute) at the
 * fastest, so a fast AF or VT can run near 300. */
/* The ventricles take no new activation until the last one's action
 * potential is over. */
static double vent_refractory(const conduction *k) { return (double)k->apd; }

/* Whether the ventricles would take an activation at t. */
static int takes(const conduction *k, double t, int force)
{
    return force || k->t_vent < 0.0 || t >= k->t_vent + vent_refractory(k);
}

static int fire_vent(conduction *k, double t, int ectopic, int force, float scale)
{
    if (!takes(k, t, force)) return 0;
    /* A forced beat can land before the last one has ended: no rest at all. */
    double di = k->t_vent >= 0.0 ? t - k->t_vent - (double)k->apd : 1.0;
    if (k->t_vent >= 0.0) {
        double cl = fmin(t - k->t_vent, 2.0);
        k->cl_mem += (float)((cl - (double)k->cl_mem) * (1.0 - exp(-cl / CL_ADAPT)));
    }
    k->apd_prev = k->apd;
    k->apd = (float)(cond_apd(di, (double)k->cl_mem) * (double)scale);
    k->prev_ectopic = k->last_ectopic;
    k->prev_pre = k->preexcited;
    k->prev_vent = k->t_vent;
    k->t_vent = t;
    k->esc_ref = t;
    k->last_ectopic = ectopic;
    k->preexcited = 0;
    k->beats++;
    return 1;
}

/* s an impulse takes from the atria to the ventricles in the rhythm, or
 * -1 where the AV node or the bundle below it blocks it. Wenckebach is a
 * tiring AV node: each impulse arrives sooner in its recovery and is held
 * longer, by less each time (the typical periodicity: the second PR grows
 * most), until one fails and the node rests; groups of 3:2 to 5:4. Mobitz
 * II is disease below the node: the PR never changes, and an impulse is
 * lost without warning. */
static double av_delay(conduction *k, const conduction_input *in, uint32_t *rng)
{
    const double pr = (double)in->av_delay;
    switch (in->rhythm) {
    case RHYTHM_AVB1: return pr + COND_AVB1_EXTRA;
    case RHYTHM_WENCK:
        if (k->wb_n >= k->wb_len) {
            k->wb_n = 0;
            k->wb_len = 2 + (int)(3.0 * urand(rng));
            return -1.0;
        }
        return pr + 0.06 + 0.16 * (1.0 - ldexp(1.0, -k->wb_n++));
    case RHYTHM_MOBITZ2: return urand(rng) < COND_MOBITZ_DROP ? -1.0 : pr;
    default: return pr;
    }
}

/* An atrial impulse at t reaches the AV node, and the accessory pathway
 * if there is one; node 0 where the node takes it no further (flutter's
 * blocked waves). The ventricles take whichever path is quicker: the
 * pathway does not hold an impulse back as the node does, so it gets there
 * first (the short PR and the delta wave of pre-excitation), and it passes
 * whatever finds it recovered, however fast the atria go. */
static void atrial_impulse(conduction *k, const conduction_input *in, double t, double recovery, int node)
{
    k->t_atria = t;
    if (in->rhythm == RHYTHM_AVB3 || own_focus(in->rhythm)) return;
    if (k->pending_av >= 0.0) return;
    double d = -1.0;
    if (node && t >= k->av_free) {
        d = av_delay(k, in, &k->rng);
        if (d >= 0.0) k->av_free = t + recovery;
    }
    int pre = 0;
    if (in->accessory && t >= k->ap_free) {
        k->ap_free = t + COND_AP_REFRACTORY;
        if (d < 0.0 || COND_AP_DELAY < d) {
            d = COND_AP_DELAY;
            pre = 1;
        }
    }
    if (d < 0.0) return;
    k->pending_av = t + d;
    k->pending_pre = pre;
}

int cond_step(conduction *k, const conduction_input *in, double t, double dt)
{
    uint32_t *rng = &k->rng;
    const float scale = in->apd_scale > 0.0f ? in->apd_scale : 1.0f;
    int r = in->rhythm, fired = 0;
    double rate = fmax(1.0, (double)in->sa_rate), sa_rr = 60.0 / rate;
    double end = t + dt;
    if (k->esc_ref < 0.0) k->esc_ref = t;
    if (r != k->rhythm) {
        k->rhythm = r;
        k->pending_av = -1.0;
        k->next_own = own_focus(r) ? t : -1.0;
        k->next_af = r == RHYTHM_AF || r == RHYTHM_FLUTTER ? t : -1.0;
        k->fl_n = 0;
        k->wb_n = 0;
        k->wb_len = 3;
    }
    /* An irritable ventricle: ectopic events come as a Poisson stream, and
     * each fires at its focus's coupling interval after a beat, the way
     * re-entrant ectopic beats keep a fixed coupling (0.40-0.55 s at rest,
     * shorter at speed). */
    if (k->pending_ect < 0.0 && in->irritability > 0.0f && !own_focus(r) && r != RHYTHM_ASYSTOLE) {
        double lambda = (double)in->irritability / 60.0;
        if (urand(rng) < 1.0 - exp(-lambda * dt)) {
            k->pending_ect = t + urand(rng) * dt;
            k->ect_coupling = (0.40 + 0.15 * urand(rng)) * fmin(1.0, sa_rr / 0.857);
        }
    }

    double now = t;
    for (int guard = 0; guard < 64; guard++) {
        double t_sa = sinus_node_runs(r) ? now + (1.0 - (double)k->sa_phase) * sa_rr : 1e300;
        double t_af = k->next_af >= 0.0 ? k->next_af : 1e300;
        double t_av = k->pending_av >= 0.0 ? k->pending_av : 1e300;
        double t_own = k->next_own >= 0.0 ? k->next_own : 1e300;
        double t_ect = 1e300;
        if (k->pending_ect >= 0.0) {
            /* Past this beat's coupling point, it waits for the next beat. */
            double at = k->t_vent >= 0.0 ? k->t_vent + k->ect_coupling : k->pending_ect;
            if (at >= k->pending_ect) t_ect = at;
        }
        int escapes = r == RHYTHM_SINUS || r == RHYTHM_AF || r == RHYTHM_AVB3 || r == RHYTHM_PEA || r == RHYTHM_AVB1 ||
                      r == RHYTHM_WENCK || r == RHYTHM_MOBITZ2 || r == RHYTHM_FLUTTER;
        double t_esc = escapes ? k->esc_ref + 60.0 / COND_ESCAPE_RATE : 1e300;

        double te = fmin(fmin(fmin(t_sa, t_af), fmin(t_av, t_own)), fmin(t_ect, t_esc));
        if (te >= end) break;
        te = fmax(te, now);
        if (sinus_node_runs(r)) k->sa_phase = (float)fmin(1.0, (double)k->sa_phase + (te - now) / sa_rr);
        now = te;

        if (te == t_sa) {
            k->sa_phase = 0.0f;
            atrial_impulse(k, in, te, AV_REFRACTORY, 1);
        } else if (te == t_af && r == RHYTHM_FLUTTER) {
            /* The node passes every second flutter wave, every fourth once
             * vagal tone slows its recovery past two cycles. A wave it blocks
             * still runs partway in and leaves it refractory (concealed
             * conduction), so the odd ratios are rare. */
            int ratio = COND_FLUTTER_AV * 70.0 / rate <= 2.0 * COND_FLUTTER_CYCLE ? 2 : 4;
            if (++k->fl_n >= ratio) k->fl_n = 0;
            atrial_impulse(k, in, te, 0.0, k->fl_n == 0);
            k->next_af = te + COND_FLUTTER_CYCLE;
        } else if (te == t_af) {
            /* Fibrillating atria hit the AV node 350-600 times a minute; it
             * passes whichever finds it recovered, and sympathetic tone
             * shortens its recovery. */
            double recovery = (0.30 + 0.15 * urand(rng)) * sqrt(70.0 / rate);
            atrial_impulse(k, in, te, recovery, 1);
            k->next_af = te + 60.0 / (350.0 + 250.0 * urand(rng));
        } else if (te == t_av) {
            k->pending_av = -1.0;
            if (fire_vent(k, te, 0, 0, scale)) {
                fired++;
                k->preexcited = k->pending_pre;
                /* The beat runs back up whichever path did not carry it and
                 * leaves it refractory, so the two don't take turns. */
                if (k->preexcited) k->av_free = fmax(k->av_free, te + AV_REFRACTORY);
                else if (in->accessory) k->ap_free = fmax(k->ap_free, te + COND_AP_REFRACTORY);
            }
        } else if (te == t_own) {
            if (r == RHYTHM_VF) {
                fired += fire_vent(k, te, 0, 1, scale);
                k->next_own = te + 0.15 + 0.10 * urand(rng);
            } else if (r == RHYTHM_SVT) {
                /* Each turn of the circuit crosses the node's slow way, so its
                 * cycle follows the node's conduction time: vagal tone slows
                 * it before it breaks, and adrenaline speeds it. */
                fired += fire_vent(k, te, 0, 0, scale);
                k->next_own = te + fmin(fmax(COND_SVT_CYCLE + 0.9 * ((double)in->av_delay - 0.16), 0.27), 0.6);
            } else {
                fired += fire_vent(k, te, 0, 1, scale);
                k->next_own = te + 60.0 / (r == RHYTHM_PVT ? COND_PVT_RATE : COND_VT_RATE);
            }
        } else if (te == t_ect) {
            k->pending_ect = -1.0;
            if (fire_vent(k, te, 1, 0, scale)) {
                fired++;
                /* It also runs back up into the AV node and leaves it
                 * refractory, so the next sinus impulse is blocked: the
                 * compensatory pause. */
                k->av_free = te + fmin(0.6, fmax(0.25, 0.75 * sa_rr));
                k->pending_av = -1.0;
            }
        } else {
            fired += fire_vent(k, te, 0, 0, scale);
            k->esc_ref = te;
        }
    }
    if (sinus_node_runs(r)) k->sa_phase = (float)fmin(1.0, (double)k->sa_phase + (end - now) / sa_rr);
    return fired;
}

double cond_next_vent(const conduction *k)
{
    const int r = k->rhythm;
    double next = 1e300;
    if (k->pending_av >= 0.0 && takes(k, k->pending_av, 0)) next = k->pending_av;
    if (own_focus(r) && k->next_own >= 0.0 && takes(k, k->next_own, r != RHYTHM_SVT)) next = fmin(next, k->next_own);
    if (k->pending_ect >= 0.0) {
        double at = k->t_vent >= 0.0 ? k->t_vent + k->ect_coupling : k->pending_ect;
        if (at >= k->pending_ect && takes(k, at, 0)) next = fmin(next, at);
    }
    if (r == RHYTHM_AVB3) next = fmin(next, k->esc_ref + 60.0 / COND_ESCAPE_RATE);
    return next < 1e300 ? next : -1.0;
}
