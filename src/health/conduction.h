/* Conduction: when the heart's chambers fire. The sinus node sets the
 * atria going at the rate the nerves ask; the AV node passes each impulse
 * to the ventricles after a delay, unless it is still recovering; a slow
 * escape pacemaker below takes over when nothing comes through; and an
 * irritable ventricle adds early ectopic beats of its own. Each rhythm in
 * health.h is a mode of this timing.
 *
 * It only says when: how hard the chambers squeeze and what that does to
 * blood is circulation.c's, and the rate and delay the nerves ask for come
 * from autonomic.c. Events are timed exactly inside a step, not snapped to
 * it, so a PR interval is what it is at any frame rate. */
#ifndef MC_CONDUCTION_H
#define MC_CONDUCTION_H

#include <stdint.h>

#define COND_VT_RATE 165.0  /* bpm, monomorphic VT that still ejects */
#define COND_PVT_RATE 210.0 /* bpm: too fast to fill, so no pulse */
#define COND_ESCAPE_RATE 36.0 /* bpm, a ventricular escape pacemaker */
#define COND_AVB1_EXTRA 0.14  /* s added to the PR interval in first-degree block (PR over 0.2 s) */
#define COND_MOBITZ_DROP 0.3  /* chance Mobitz II blocks an impulse */
#define COND_FLUTTER_CYCLE 0.2 /* s, once round the flutter circuit in the right atrium: 300 a minute */
#define COND_FLUTTER_AV 0.33   /* s the AV node takes to recover in flutter, at a sinus drive of 70 */
#define COND_AP_DELAY 0.10     /* s, atria to ventricles through an accessory pathway: the short PR */
#define COND_AP_REFRACTORY 0.24 /* s, the pathway's recovery; under 0.25 s marks the dangerous ones */
#define COND_SVT_CYCLE 0.30    /* s once round an AV nodal re-entry circuit at a resting node (200 a minute) */

typedef struct {
    double t_atria, t_vent, prev_vent; /* s, last activations; -1 never */
    double pending_av;     /* s, when an impulse in the AV node reaches the ventricles; -1 none */
    double av_free;        /* s, when the AV node can conduct again */
    double next_af;        /* s, next fibrillating atrial wavelet */
    double next_own;       /* s, next beat of a ventricular focus (VT, VF) */
    double pending_ect;    /* s, when an ectopic focus became ready to fire; -1 none */
    double ect_coupling;   /* s after a beat that the waiting ectopic fires */
    double esc_ref;        /* s, where the escape pacemaker counts from */
    float sa_phase;        /* 0..1 to the next sinus firing */
    int last_ectopic;      /* the last ventricular beat was ectopic */
    int rhythm;            /* the mode last stepped, to restart foci on a change */
    int beats;             /* ventricular beats so far (wraps) */
    int wb_n, wb_len;      /* Wenckebach: impulses through in this group, and how many it lets through */
    double ap_free;        /* s, when the accessory pathway can conduct again */
    int fl_n;              /* flutter waves since the AV node last passed one */
    int pending_pre;       /* the impulse on its way took the accessory pathway */
    int preexcited;        /* the last ventricular beat came through the accessory pathway */
    uint32_t rng;          /* its own chance stream: nothing else that draws shifts an ectopic beat */
    float apd, apd_prev;   /* s, the action potential of the last ventricular beat and of the one before */
    float cl_mem;          /* s, the cycle length the ventricles' action potential has adapted to */
    int prev_ectopic;      /* the beat before the last was ectopic */
    int prev_pre;          /* the beat before the last came through the accessory pathway */
} conduction;

typedef struct {
    float sa_rate;      /* bpm the nerves ask of the sinus node */
    float av_delay;     /* s, PR interval */
    float irritability; /* ectopic ventricular beats per minute expected now */
    int rhythm;         /* rhythm_kind (health.h) */
    int accessory;      /* an accessory pathway beside the AV node (WPW) */
    float apd_scale;    /* x action potential duration: sympathetic tone and adrenaline shorten it; 0 means 1 */
} conduction_input;

void cond_init(conduction *k);

/* Advances from t to t + dt, drawing chance from k->rng. Returns how
 * many times the ventricles fired. */
int cond_step(conduction *k, const conduction_input *in, double t, double dt);

/* s a ventricular action potential lasts after a diastolic interval of
 * di seconds in a heart adapted to cycles of cl seconds (see
 * conduction.c), before sympathetic shortening. */
double cond_apd(double di, double cl);

/* When the next ventricular activation already on its way lands: an
 * impulse in the AV node, a focus's next beat, a waiting ectopic or, in
 * complete block, the escape; one that would find the ventricles
 * refractory doesn't count. -1 when none is. */
double cond_next_vent(const conduction *k);

/* How coordinated each contraction is in a rhythm (0..1). */
float cond_atria_on(int rhythm);
float cond_vent_on(int rhythm);

#endif
