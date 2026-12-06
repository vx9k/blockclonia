/* Health: a lumped physiological model of the player's body.
 *
 * The body is simulated, not scored. There is no hit-point bar: injuries
 * change tissues and organs, and what the player feels (heart rate, blood
 * pressure, oxygen saturation, consciousness, how fast they can move) falls
 * out of the model.
 *
 * - Circulation: blood volume drives preload (Frank-Starling), the heart
 *   pumps HR x stroke volume, and mean arterial pressure is cardiac output
 *   times vascular resistance. A baroreflex raises heart rate and
 *   constricts vessels when pressure falls, so haemorrhage walks through
 *   the textbook shock classes by itself. A myocardium starved of oxygen
 *   throws ectopic beats and can fibrillate.
 * - Pressure out of range for too long: a hypertensive crisis loads the
 *   left ventricle and can bleed into the brain; hypotension starves the
 *   coronaries. Both add to a myocardial strain dose that makes the heart
 *   irritable (atrial fibrillation, ventricular tachycardia, heart block,
 *   VF) and wears off once the pressure is back to normal.
 * - Respiration: an oxygen store drained by metabolism and refilled by
 *   breathing, arterial saturation from the Severinghaus dissociation
 *   curve, a pulmonary shunt for damaged or flooded lungs, CO2 retention
 *   when holding breath and an involuntary gasp (aspiration) when drowning.
 * - Metabolism: running costs about 4 J/kg/m, swimming more. A critical
 *   power model (aerobic ceiling plus a finite anaerobic reserve) gives
 *   stamina; lactate, glycogen, fat, body water and core temperature
 *   follow from the same energy budget.
 * - Injuries: bruising, sprains, closed and open fractures, dislocated
 *   shoulders and elbows, cuts (venous or arterial) that clot or keep
 *   bleeding, abrasions, internal bleeding, concussion and intracranial
 *   bleeding, pneumothorax, crush injury and crush syndrome, wound
 *   contamination, infection and sepsis.
 * - Resuscitation: an automated defibrillator's pads on the chest watch
 *   the rhythm and shock ventricular fibrillation and pulseless VT by
 *   themselves; the chance that a shock brings a heartbeat back falls
 *   with every minute of arrest. Nothing restarts asystole or PEA.
 * - Heat and cold: a skin temperature per body part between the core and
 *   the surroundings (convection, radiation, clothing that stops
 *   insulating when wet, evaporation, the ground under the feet), with
 *   vasomotor control; frostbite where tissue freezes and burns from the
 *   Henriques-Moritz damage integral where it overheats.
 *
 * Fast processes (heartbeats, bleeding, breathing, oxygen) run in real
 * time. Slow ones (digestion, dehydration, healing, infection) run on the
 * survival clock, HEALTH_CLOCK times faster: one in-game day is an hour of
 * play. docs/design/health.md lists which process runs on which clock. */
#ifndef MC_HEALTH_H
#define MC_HEALTH_H

#include "autonomic.h"
#include "circulation.h"
#include "conduction.h"
#include "inventory.h"
#include "medbag.h"
#include <stddef.h>
#include <stdint.h>

#define HEALTH_CLOCK 24.0     /* game-clock speed-up: one day is an hour of play */
#define HEALTH_WAVE_HZ 240    /* monitor waveform sample rate */
#define HEALTH_WAVE_LEN 1440  /* 6 s of waveform history */
#define HEALTH_MAX_WOUNDS 24
#define HEALTH_LOG 5

#define BLOOD_NORMAL 5.25f    /* L, 70 mL/kg for 75 kg */
#define WATER_NORMAL 42.0f    /* L of total body water */
#define GLYCOGEN_MAX 2000.0f  /* kcal */
#define FAT_NORMAL 90000.0f   /* kcal of mobilisable fat */

typedef enum { BP_HEAD, BP_CHEST, BP_ABDOMEN, BP_LARM, BP_RARM, BP_LLEG, BP_RLEG, BP_COUNT } body_part_id;
typedef enum { ORG_BRAIN, ORG_HEART, ORG_LUNGS, ORG_LIVER, ORG_KIDNEYS, ORG_GUT, ORG_COUNT } organ_id;
typedef enum { FX_NONE, FX_CLOSED, FX_OPEN } fracture_kind;
/* Cardiac rhythms. Only ever append: tests and logs refer to them by
 * number. VT has a pulse; RHYTHM_PVT is the same arrhythmia fast enough
 * that the ventricle no longer ejects. RHYTHM_AVB3 is complete heart
 * block with a slow ventricular escape rhythm; the three before it are
 * its milder grades: every impulse through but slowly (first degree),
 * slower each beat until one is dropped (Wenckebach), or dropped without
 * warning (Mobitz II). RHYTHM_FLUTTER is atrial flutter: the atria
 * circling at 300 a minute, the AV node passing every second or fourth.
 * RHYTHM_SVT is a re-entrant tachycardia through the AV node itself. */
typedef enum {
    RHYTHM_SINUS,
    RHYTHM_VF,
    RHYTHM_ASYSTOLE,
    RHYTHM_AF,
    RHYTHM_VT,
    RHYTHM_PVT,
    RHYTHM_PEA,
    RHYTHM_AVB3,
    RHYTHM_AVB1,
    RHYTHM_WENCK,
    RHYTHM_MOBITZ2,
    RHYTHM_FLUTTER,
    RHYTHM_SVT,
    RHYTHM_COUNT
} rhythm_kind;
typedef enum { AIRWAY_AIR, AIRWAY_WATER, AIRWAY_BLOCKED } airway_state;
/* From worst to best, so steps compare in order. The bottom three keep
 * the eyes shut and the body out of the player's hands (health_awake). */
typedef enum { CONS_UNCONSCIOUS, CONS_PAIN, CONS_VOICE, CONS_DROWSY, CONS_CONFUSED, CONS_ALERT } consciousness;
typedef enum { WOUND_CUT, WOUND_OPEN_FRACTURE, WOUND_ABRASION, WOUND_BURN, WOUND_FROSTBITE } wound_kind;
typedef enum { DISLOC_NONE, DISLOC_SHOULDER, DISLOC_ELBOW } dislocation_kind;
typedef enum { FROST_NONE, FROST_NIP, FROST_SUPERFICIAL, FROST_DEEP } frostbite_stage;
typedef enum { BANDAGE_NONE, BANDAGE_STERILE, BANDAGE_IMPROVISED } bandage_kind;

typedef enum {
    DEATH_NONE,
    DEATH_BLOOD_LOSS,
    DEATH_DROWNING,
    DEATH_SUFFOCATION,
    DEATH_HEAD_INJURY,
    DEATH_CARDIAC,
    DEATH_SEPSIS,
    DEATH_DEHYDRATION,
    DEATH_STARVATION,
    DEATH_HYPOTHERMIA,
    DEATH_HYPERTHERMIA,
    DEATH_TRAUMA,
    DEATH_BURNS,
    DEATH_OVERDOSE,
} death_cause;

/* The vest's knob, as the mockup's dial reads clockwise: OFF, MON, AED,
 * then the manual energies 50-360 J. */
#define DEFIB_POSITIONS 10

typedef enum {
    TREAT_BANDAGE,
    TREAT_SPLINT,
    TREAT_DISINFECT,
    TREAT_PAINKILLER,
    TREAT_ANTIBIOTIC,
    TREAT_EAT,
    TREAT_DRINK,
    TREAT_COOL,           /* cool a burn under water (needs water nearby) */
    TREAT_REDUCE,         /* pop a dislocated joint back in */
    TREAT_VEST,           /* the defibrillator vest on (a few seconds), or off again */
    TREAT_ADRENALINE,     /* adrenaline auto-injector into the thigh */
    TREAT_SHOCK,          /* AED: override, shock now whatever the rhythm; manual: the shock button */
    TREAT_MORPHINE,       /* 10 mg of oral morphine */
    TREAT_NALOXONE,       /* naloxone nasal spray: blocks opioids for about an hour */
    TREAT_SPIRITS,        /* a drink of spirits (14 g of ethanol) */
    TREAT_DEFIB_UP,       /* the vest's knob one position clockwise */
    TREAT_DEFIB_DOWN,     /* and one back */
    TREAT_DEFIB_CHARGE,   /* manual: charge to the dial */
    TREAT_DEFIB_SYNC,     /* manual: synchronise shocks to the R wave, or not */
    TREAT_DEFIB_DISARM,   /* manual: dump the charge */
    TREAT_CPR,            /* the compression device strapped on (a few seconds), or off again */
    TREAT_CPR_RUN,        /* the compression device started, or stopped */
    TREAT_CPR_DEEPER,     /* its depth one step deeper */
    TREAT_CPR_SHALLOWER,  /* and one step shallower */
    TREAT_DEFIB_SET       /* + a knob position (0..DEFIB_POSITIONS-1): turn the knob straight there */
} treatment;
#define TREAT_COUNT ((int)TREAT_DEFIB_SET + DEFIB_POSITIONS)

typedef struct {
    uint8_t part, kind, bandage, arterial;
    float depth;          /* 0..1 */
    float bleed0;         /* mL/min when fresh and uncompressed */
    float bleed;          /* mL/min right now */
    float clot;           /* 0..1 */
    float contamination;  /* 0..1 */
    float infection;      /* 0..1 */
    float closure;        /* 0..1 healed */
    float bandage_age;    /* game hours */
    float area;           /* 0..1 of the part (abrasions, burns) */
} wound;

typedef struct {
    float integrity;      /* 0..1, soft tissue (bruising, crush) */
    uint8_t fracture;     /* fracture_kind */
    uint8_t splinted;
    uint8_t dislocated;   /* dislocation_kind */
    float fracture_heal;  /* 0..1 */
    float sprain;         /* 0..1 severity, heals to 0 */
    float internal;       /* internal bleeding, mL/min */
    float pain;           /* 0..10 local */
    float pain_spike;     /* 0..10, decays: a joint going out or being put back */

    /* Heat and cold. For the limbs the shell is the hand or the foot,
     * where cold bites first. */
    float skin;           /* degrees C, shell (skin and the tissue under it) */
    float surface;        /* K above the shell at the basal layer: the fast burn layer */
    float burn_omega;     /* Henriques-Moritz damage integral at the basal layer */
    float burn_area;      /* 0..1 of the part that took the heat */
    float burn_age;       /* game hours since the burn */
    float cool_time;      /* s of water cooling left (TREAT_COOL) */
    uint8_t burn;         /* degree 0..3 */
    uint8_t burn_cooled;  /* cooled in time: the burn stops deepening */
    uint8_t frost;        /* frostbite_stage */
    float freeze_time;    /* s of tissue freezing (weighted by how cold) */
    float frost_heal;     /* 0..1 */

    /* Crush: a weight resting on the part. */
    float crush;          /* 0..1 of the part's muscle necrotic */
    float crush_released; /* part of `crush` already reperfused */
    float crush_load;     /* kg on it during the last step */
    float crush_next;     /* kg reported for the coming step (health_crush) */
} body_part;

/* The vest's defibrillator with its pads on the chest. Its knob picks
 * what it does: only watch the rhythm, run as an AED (analyse, charge and
 * shock by itself on an energy ladder), or manual, where the player reads
 * the trace, sets the energy, charges and shocks, optionally synchronised
 * to the R wave. */
typedef enum {
    DEFIB_OFF,     /* pads off */
    DEFIB_MONITOR, /* watching the rhythm */
    DEFIB_ANALYSE, /* AED: analysing */
    DEFIB_CHARGE,  /* charging towards `joules` */
    DEFIB_CLEAR,   /* AED: the stand-clear countdown */
    DEFIB_READY,   /* manual: charged, waiting for the shock button */
    DEFIB_SYNC     /* manual, synchronised: waiting for the next R wave to shock on */
} defib_phase;

/* The AED is first: the pads go on with the knob there. */
typedef enum { DEFIB_KNOB_AED, DEFIB_KNOB_MONITOR, DEFIB_KNOB_MANUAL, DEFIB_KNOB_OFF } defib_knob;

typedef struct {
    int phase;         /* defib_phase; DEFIB_OFF while the pads are off */
    int seen;          /* rhythm found by the last analysis, -1 before one */
    int advice;        /* last analysis: 1 shock advised, 0 no shock advised */
    int shocks;        /* delivered since the pads went on */
    float timer;       /* s left in the phase */
    float joules;      /* charge stored for the next shock */
    float since_shock; /* s since the last shock */
    int knob;          /* defib_knob */
    int sync;          /* manual shocks wait for the R wave */
    float dial;        /* J the manual setting charges to, one of the dial's steps */
} defib_state;

/* The defibrillator vest: pads, monitor and AED in one, put on in a few
 * seconds. The AED (defib) runs only while it is worn. */
typedef struct {
    int worn;
    int wet;       /* the chest was in water last step: it won't go on */
    float fitting; /* s left of putting it on, 0 when not */
    int queued;    /* out cold: the treatment waiting out health_action_delay, plus 1; 0 none */
    float wait;    /* s until it happens */
} vest_state;

/* The compression device: a strap-on chest unit that pushes the sternum
 * down 102 times a minute (resuscitation.md). Running, it moves about a
 * quarter of the heart's normal output; deeper pushes more blood and
 * cracks more ribs. It holds still while the AED analyses or warns to
 * stand clear, as a rescuer's hands come off the chest. */
enum { CPR_SHALLOW, CPR_GUIDE, CPR_DEEP, CPR_DEPTHS }; /* 4, 5 and 6 cm */
typedef struct {
    int worn;
    float fitting; /* s left of strapping it on, 0 when not */
    int running;   /* switched on */
    int depth;      /* CPR_SHALLOW..CPR_DEEP */
    float interval; /* s of compressions the AED waits out before it analyses again */
    double t0;      /* s, when it last started: the strokes' phase */
} cpr_state;

/* What the rest of the game tells the body each step. */
/* Individual constitution, drawn once per body (health_init_varied) from
 * the seed, within a healthy adult's normal range; health_init leaves it
 * at the population mean instead, so the reference body tests check exact
 * numbers against never changes. `vary` also turns on the small
 * beat-to-beat and breath-to-breath noise health_step adds when set. */
typedef struct {
    float hr_rest;    /* bpm, resting heart rate: 55..85, mean 64 */
    float map_set;    /* mmHg, mean arterial pressure set-point: 85..101, mean 93 */
    float pain_gain;  /* x perceived pain: 0.8..1.2 */
    float clot_gain;  /* x clotting speed: 0.75..1.35 */
    float metab_gain; /* x BMR, VO2max and critical power: 0.92..1.1 */
    float cold_bias;  /* degrees C added to the shiver threshold: -0.4..0.4 */
    float heart_size;   /* x the heart's chamber volumes: 0.85..1.15 */
    float art_stiff;    /* x the arteries' stiffness: 0.75..1.25 */
    float blood_per_kg; /* mL of blood per kg: 65..75, mean 70 */
    float baro_gain;    /* x the baroreflex's gain: 0.7..1.3 */
    float venous_tone;  /* x the veins' unstressed volume: 0.9..1.1 */
    float symp_noise;   /* x the sympathetic nerves' random traffic: 0.5..1.5 */
    float hr_max;       /* bpm, the sinus node's fastest: 185..215, mean 200 (no aging) */
    float mass;         /* kg, the whole body: 60..90, mean 75, at a fixed 1.75 m (skel_masses) */
    int vary;
    int accessory;      /* born with an accessory pathway beside the AV node (Wolff-Parkinson-White): 1 in 500 */
    int dual_node;      /* a slow and a fast way into the AV node, the circuit of AV nodal re-entry: 1 in 300 */
} health_baseline;

/* How the body is held, as the circulation feels it: m above the heart of
 * the head, the carotid sinus, the legs' veins and the gut's, and how
 * folded the legs are (0..1); how it lies (HEALTH_LIE_*), and s it has
 * stood still. Unless given is set, the body stands. */
enum { HEALTH_UPRIGHT, HEALTH_LIE_BACK, HEALTH_LIE_SIDE, HEALTH_LIE_FRONT };
typedef struct {
    int given;
    float h_head, h_neck, h_legs, h_splanch, legs_folded;
    int lying;
    float still_s;
} health_posture;

typedef struct {
    double speed;         /* horizontal speed, m/s */
    double submerged;     /* 0..1 of the body in water */
    int on_ground;
    int jumped;           /* a jump started this step */
    int actions;          /* blocks broken or placed this step */
    int airway;           /* airway_state */
    int invulnerable;     /* fly mode: vitals still run, no new injuries */
    double water_temp;    /* degrees C */
    /* The thermal surroundings (thermo.c). */
    double air_temp;      /* degrees C of the air around the body */
    double radiant;       /* W/m^2 of radiant heat reaching the skin from fires */
    double contact_temp;  /* degrees C of the surface under the feet */
    int in_fire;          /* the body is standing in flames */
    double wind;          /* m/s of air moving past besides the body's own speed */
    health_posture posture; /* how the body is held; left zero, it stands */
    float fear;           /* 0..1: a predator hunting the body nearby (mobs_fear) */
    float dark;           /* 0..1: how dark it is around the eyes (lightfx_dark) */
    float bearing_down;   /* 0..1 straining against a closed throat (Valsalva) */
} health_env;

typedef struct health {
    body_part part[BP_COUNT];
    float organ[ORG_COUNT];           /* function 0..1 */
    wound wounds[HEALTH_MAX_WOUNDS];
    int wound_count;

    /* Fluids and energy. */
    float blood, rbc;                 /* L of whole blood and of red cells */
    float water;                      /* L total body water */
    float stomach_water, stomach_kcal;
    float glycogen, fat;              /* kcal */
    float bleed_ext, bleed_int;       /* mL/min, for display */

    /* Circulation. */
    float hr, sv, co, svr, map, sbp, dbp;
    float symp;                       /* sympathetic tone 0..1 */
    float ischemia;                   /* myocardial oxygen debt */
    float strain;                     /* myocardial strain dose from pressure out of range, ~crisis-minutes */
    float catechol;                   /* ng/mL of circulating adrenaline above the resting level */
    float surge;                      /* s left of an endogenous catecholamine surge */
    float surge_ng; /* ng/mL/s it releases */
    float
        sa_reserve; /* 0..1 the sinus node's reserve for a surge past base.hr_max: spent in seconds, back in minutes */
    int rhythm;
    float arrest_time;                /* s without circulation */
    float vf_coarse; /* 0..1: VF's amplitude, 1 when it starts, fading as the myocardium tires */
    float cpr_since; /* s since the last chest compression, large when none */
    int last_beat_pvc; /* the last beat was an ectopic one */
    double last_r, prev_r,
        next_r; /* s, ventricular activations: last, before it, and next already on its way (-1 none) */
    defib_state defib;
    vest_state vest;
    cpr_state cpr;
    medbag bag; /* what was taken from the medical bag (medbag.h) */
    /* What a code leaves behind. */
    float stun; /* 0..1 of the myocardium stunned by arrest and shocks: recovers over hours */
    float scar; /* 0..1 of it scarred for good (until death) */
    float rosc; /* 0..1, the unsteady spell after the pulse returns: low pressure, re-arrest */
    /* The simulated heart and vessels, its timing and its nerves. */
    float brain_flow; /* the brain's blood flow over its resting flow */
    float plasma_deficit; /* mL the circulating volume is short of this body's normal */

    /* Respiration. */
    float rr, breath_phase;
    int breathing;
    float o2_store;                   /* L of O2 in lungs + blood reserve */
    float pao2, sao2, spo2_shown, paco2, etco2;
    float lung_water;                 /* L aspirated */
    float pneumothorax;               /* 0..1 lung collapsed */
    float apnea_time, gasp_timer;

    /* Metabolism and temperature. */
    float power;                      /* W metabolic */
    float vo2;                        /* L/min */
    float wbal;                       /* J of anaerobic reserve */
    float lactate;                    /* mmol/L */
    float shock_debt;                 /* minutes of starved tissue: past ~3, shock turns irreversible */
    float temp;                       /* core, degrees C */
    float vaso; /* 0 vasoconstricted .. 1 dilated skin */
    float pressor; /* 0..1, vasopressin and angiotensin II released by a falling volume */
    float sweat_w; /* W of sweat being evaporated */
    float sweat_acc; /* L of sweat not yet taken from body water */
    float wet; /* 0..1 clothing soaked */
    float heat_loss; /* W from the core to the skin and water, for display */
    float burn_tbsa; /* % of body surface with 2nd/3rd degree burns */
    /* The surroundings the body felt on its last step (HUD). */
    float air_temp, radiant; /* degrees C, W/m^2 */
    int in_fire;

    /* Crush syndrome. */
    float reperfused; /* kg of dead muscle whose contents are washing out */
    float myoglobin; /* g in the plasma */
    float potassium; /* mmol/L in the plasma */

    /* Nervous system. */
    float brain_o2;                   /* 0..1 of normal cerebral oxygen delivery */
    float ich;                        /* mL intracranial blood */
    float ich_rate;                   /* mL/min */
    float icp;                        /* mmHg */
    float concussion;                 /* s of unconsciousness left */
    float confusion;                  /* s of confusion left */
    float anoxic; /* 0..1 brain hurt by poor flow: confusion, lapses, slow, weak; heals over days */
    float pain;                       /* 0..10 perceived */
    float painkiller, antibiotic;     /* game hours of effect left */
    float pk_load; /* painkiller doses (1 g) still in the liver's daily budget */
    float hepatotox; /* liver function still to be lost to an overdose (0..1) */
    float gut_upset; /* game hours of diarrhoea left (antibiotics with nothing to treat) */
    float crash; /* 0..1 owed after an adrenaline rush: shaky and tired once it wears off */
    float pain_ref; /* slow reference a sudden jump in pain is measured against */
    /* Drugs. */
    float opioid_gut; /* mg of swallowed morphine still to absorb */
    float opioid; /* mg of morphine in the body */
    float naloxone; /* game hours of opioid blockade left */
    float alcohol_gut; /* g of ethanol in the stomach */
    float bac; /* g/L of alcohol in the blood (about per mille) */
    float drink_load; /* g of ethanol drunk over the last few days: steady drinking */
    /* The vasovagal reflex: a sudden pain or the sight of blood can turn the
     * nervous system the wrong way, dropping the pulse and the vessels' tone
     * together until the brain runs short and the body faints. */
    float vagal; /* 0..1 strength of the reflex now */
    float faint_drive; /* s left of what set it off */
    float blood_seen; /* mL/min of bleeding the eyes have got used to */
    float down; /* s a body that came round stays lying before it can get up */
    float tongue; /* 0..1 of the throat the tongue closes while out cold on the back, drawn each time */
    float leg_pool; /* mL of plasma filtered into the legs' tissues standing still */
    float empty_t; /* s the heart has been firing with nothing to pump */
    /* Fear of a hunting predator: fight-or-flight without a wound. */
    float fear; /* 0..1 felt now */
    float fear_ref; /* slow reference a sudden fright is measured against */
    float dark; /* 0..1 how dark it is to the eyes, which take a while to adjust */
    float sepsis;                     /* 0..1 */
    int conscious; /* consciousness, the step the level is on */
    float level; /* 0..1 how awake: 1 alert, 0 unresponsive */
    float lapse; /* s left of a drowsy body's brief blackout */
    float glimpse; /* s left of an unresponsive body's eyes opening on the world */

    int dead, cause;
    float hurt_flash; /* 0..1, for the screen */
    float wake_flash; /* 0..1, white: coming round after a shock */
    double t; /* s since spawn */
    uint32_t rng;

    health_baseline base; /* this body's constitution */
    uint32_t vrng; /* short-term variability, its own stream so it never shifts an injury */
    float rr_noise, spo2_noise; /* wandering state for `base.vary` */

    /* Monitor traces, ring buffers written at HEALTH_WAVE_HZ. */
    float ecg[HEALTH_WAVE_LEN];       /* mV */
    float art[HEALTH_WAVE_LEN];       /* mmHg */
    float pleth[HEALTH_WAVE_LEN];     /* 0..1 */
    float capno[HEALTH_WAVE_LEN];     /* mmHg */
    int wave_pos;
    float wave_acc;
    int64_t wave_n; /* samples written since the body began, so a reader can tell a wrap from a step */

    /* Recent events for the HUD. */
    char log[HEALTH_LOG][72];
    float log_age[HEALTH_LOG];
    uint32_t log_count; /* events logged so far: a new one asks for a durable save */

    /* The simulated heart and vessels (circulation.c, conduction.c,
     * autonomic.c). Only the server steps them; clients get the vitals
     * and traces above, so none of this goes over the network. */
    circ cv;
    conduction cond;
    autonomic ans;
    double atria_prev; /* s, the atria's activation before cond.t_atria */
} health;

/* The whole body as a tagged record (tagged.h, health_tags.c) for saves:
 * every field, so a body loaded steps on exactly as the saved one would
 * have. Decode it into a scratch body that holds a fresh one's values,
 * then call health_loaded, which makes the text fields safe to print. */
struct tag_table;
extern const struct tag_table g_health_tags;
void health_loaded(health *h);

/* The whole body as bytes for a multiplayer client, whose HUD, limits and
 * sounds read the same struct the authority simulates. Every field goes
 * except the monitor traces, of which only the newest HEALTH_NET_WAVE
 * samples are sent: snapshots go out ten times a second, so they overlap.
 * Add a new field to the table in health.c too. health_decode validates
 * every field and leaves h untouched on failure (-1). */
#define HEALTH_NET_WAVE 32
#define HEALTH_NET_MAX 4096
size_t health_encode(const health *h, uint8_t *out, size_t cap);
int health_decode(health *h, const uint8_t *in, size_t len);

/* A healthy, rested and fed adult, at the population mean (HR_REST,
 * MAP_SET, ... in health.c) with no short-term variability: the reference
 * body the tests check exact numbers against. seed drives the model's own
 * random numbers (injuries, arrhythmia), so a run with the same inputs
 * replays exactly. */
void health_init(health *h, uint32_t seed);

/* As health_init, but also draws this body's constitution (health_baseline)
 * from seed and turns on short-term variability, both reproducible from
 * seed alone. What the game spawns and respawns players with. */
void health_init_varied(health *h, uint32_t seed);

/* Advances the body by dt seconds of real time. */
void health_step(health *h, const health_env *e, double dt);

/* Brings a new body to a settled rest standing still (30 s simulated on a
 * copy), so a spawn does not start with a start-up transient. Costs
 * ~75 ms; the game calls it once per spawn, tests only when they want it. */
void health_settle(health *h);

/* Scales and filters movement input by what the body can do. */
typedef struct {
    float move_scale;     /* multiply requested speed */
    int can_jump, can_sprint, can_act, has_control;
} health_limits;
health_limits health_get_limits(const health *h);

/* How the body changes what the player sees and feels, 0..1 each, for the
 * screen and the hands: a tremor (adrenaline, the crash after it, low
 * sugar, cold), a sway (a hurt brain, concussion, confusion, drink and
 * opioids), tunnel
 * vision (an adrenaline rush) and the yellow of jaundice (a failing
 * liver), blurred vision (the confusion after a concussion, a hurt brain,
 * heavy drinking) and double vision (a fresh concussion, very heavy
 * drinking). */
typedef struct {
    float tremor, sway, tunnel, jaundice, blur, doubled;
    /* A clouded mind (consciousness below alert) slows and fumbles the
     * hands: s the controls lag, the share of actions that never happen,
     * stumbles a second while moving, and a brief blackout (0..1). */
    float lag, drop, stumble, blackout;
    /* What the eyes lose (0..1): colour (grey), the edges of the view
     * (tunnel, above) and light (dim). */
    float grey, dim;
    /* Passing out (0..1 each): the uneven dark closing in from the edges,
     * the weakening beat it pulses with, sound lost, the dreams of a
     * starved brain, and the surfacing after coming round (1 on waking). */
    float ragged, beat, muffle, dream, surface;
} health_senses;
health_senses health_get_senses(const health *h);

/* The share of the brain's oxygen store left before consciousness goes
 * (0..1): 1 with a full supply, 0 at the point of blacking out. */
float health_brain_reserve(const health *h);

/* How deep an unconscious body is: 0 awake, then 1 (answers to a voice),
 * 2 (to pain) and 3 (to nothing). The screen shows the word for it,
 * never a number; NULL for 0. */
int health_depth(const health *h);
const char *health_depth_word(int depth);

/* ----------------------------------------------------------- injuries */

/* Feet-first landing: dv is the speed lost in the impact, cushion scales
 * it for soft ground (leaves 0.35 .. stone 1). */
void health_fall(health *h, double dv, double cushion);

/* Blunt hit on one part (sideways collision, thrown object). dv in m/s of
 * velocity change of that part. */
void health_blunt(health *h, int part, double dv);

/* Commotio cordis: an object hitting the chest at speed m/s, hardness 0
 * (soft) to 1 (wood, stone), can stop a beating heart in VF if it lands
 * over the heart in the vulnerable moment before the T wave's peak.
 * health_commotio_risk is the chance it does when it lands there then;
 * health_chest_blow rolls it against the beat, returns 1 if it did. */
double health_commotio_risk(double speed, double hardness);
int health_chest_blow(health *h, double speed, double hardness);

/* A mass (kg) moving at speed (m/s) relative to the player hits it at a
 * height 0 (feet) .. 1 (top of head). softness 0..1 lowers the energy
 * delivered (leaves are mostly air). */
void health_struck(health *h, double mass, double speed, double height, double softness);

/* A cut. severity 0..1; arterial cuts do not clot on their own. */
void health_cut(health *h, int part, float severity, int arterial, float contamination);

/* Breaks the main bone of a part outright (open: through the skin). */
void health_break_bone(health *h, int part, int open);

/* Dislocates the shoulder of an arm (arms only; ignored for a broken or
 * already dislocated one). */
void health_dislocate(health *h, int part);

/* Road rash: skin scraped off area_fraction (0..1) of a part, with grit
 * ground in (contamination 0..1). */
void health_abrasion(health *h, int part, float area_fraction, float contamination);

/* A weight of mass_kg resting on a part for dt seconds. Call it every step
 * the weight is there: muscle under pressure dies with time, a weight on
 * the chest stops breathing, and releasing a crushed limb washes
 * myoglobin and potassium into the blood (crush syndrome). */
void health_crush(health *h, int part, double mass_kg, double dt);

/* A burn by its Henriques-Moritz damage integral omega (0.53 first
 * degree, 1 second, 10^4 third), over the half of the part facing the
 * heat unless the part already has a larger burn. */
void health_burn(health *h, int part, double omega);

/* Stops the heart in the given pulseless rhythm (RHYTHM_VF, _ASYSTOLE,
 * _PVT or _PEA), as if it had happened on its own; exposed for the debug
 * menu and for items (a taser, a lightning strike) that need to cause an
 * arrest directly instead of waiting for ischemia to. Ignores rhythms
 * that keep a pulse. */
void health_arrest(health *h, int rhythm);

/* Dying: unresponsive with the heart stopped or the brain already
 * failing, so only help from outside (or luck) brings the body back. The
 * player may then give up instead of waiting it out: holding Space for
 * HEALTH_GIVE_UP_S ends the life with the cause that was killing it.
 * health_give_up does nothing to a body that is not dying. */
#define HEALTH_GIVE_UP_S 5.0f
int health_dying(const health *h);
void health_give_up(health *h);

/* Below this share of its own volume (health_blood_normal) a body has bled
 * out: no compensation or refill brings it back, and the game has no
 * transfusion. */
#define HEALTH_BLED_OUT 0.5f

/* How far opioids and alcohol hold breathing down (0 none .. 1 apnoea),
 * and how far they sedate (past ~0.45 confused, ~0.85 out cold). Alcohol
 * lowers the opioid dose that stops breathing: the two act together on
 * the brainstem. */
float health_resp_depression(const health *h);
float health_sedation(const health *h);
/* The consciousness step a level falls on. */
int health_cons_of(float level);
/* Eyes open and in control: drowsy or better. */
int health_awake(const health *h);
/* How far a body may get up: 0 not at all (out cold, or lying a while
 * after coming round, which is what brought the blood back to the head),
 * 1 as far as sitting up, 2 to its feet. */
int health_rise(const health *h);
/* Awake but not clear: confused or drowsy. */
int health_impaired(const health *h);
/* "Alert", "Confused", "Drowsy", "Voice only", "Pain only", "Unresponsive". */
const char *health_cons_name(int cons);

/* What a monitor, a test or a headless tool reads off the heart, all
 * from the same step. Times are the body's clock (s, -1 none); samples
 * counts every trace sample written, so a reader can find the newest
 * ones without the ring's wrap hiding a long step. */
typedef struct {
    double t, last_r, prev_r, next_r;
    int64_t samples;
    int wave_pos, rhythm, last_beat_pvc, preexcited;
    float hr, st_mv;
} health_readout;
health_readout health_read(const health *h);

/* 1 for rhythms that pump blood (sinus, AF, VT, heart block). */
int health_rhythm_perfusing(int rhythm);
/* 1 for the rhythms an AED shocks: VF and pulseless VT. */
int health_rhythm_shockable(int rhythm);
/* "Atrial fibrillation"; and the monitor's label, "AF" (at most 12
 * characters). Static strings, "?" for an unknown rhythm. */
const char *health_rhythm_name(int rhythm);
const char *health_rhythm_short(int rhythm);

/* -------------------------------------------------- debug injuries */

/* One entry per condition the model can be put into directly: --hurt and
 * the in-game debug menu (F3, K) both drive health_injure from this same
 * table, so the two stay in sync. part_kind says what `part` in
 * health_injure means for that entry: HDBG_ANY lets the caller choose any
 * body part, HDBG_ARM and HDBG_HEAD restrict or force it the way the
 * underlying injury does (a dislocated shoulder, a concussion), and
 * HDBG_SYSTEMIC ignores it (whole-body conditions: temperature, shock,
 * sepsis, cardiac rhythm). default_part is used when the caller doesn't
 * choose one (--hurt never does), or when it chooses one HDBG_ARM /
 * HDBG_HEAD can't use. */
typedef enum { HDBG_ANY, HDBG_ARM, HDBG_HEAD, HDBG_SYSTEMIC } health_debug_part_kind;

typedef struct {
    const char *name;                    /* --hurt token, e.g. "bleed" */
    const char *label;                   /* shown in the debug menu */
    health_debug_part_kind part_kind;
    uint8_t default_part;                /* body_part_id */
    int8_t organ; /* organ_id it is listed under, or -1 */
} health_debug_kind;

extern const health_debug_kind HEALTH_DEBUG_KINDS[];
#define HEALTH_DEBUG_COUNT 44

/* The debug menu's targets: the seven body parts, then the six organs,
 * then the whole body. Each entry is listed under every target it fits:
 * local injuries under the parts they can happen to, organ conditions
 * under their organ, the rest under the whole body. */
#define HDBG_TARGET_ORGAN ((int)BP_COUNT)
#define HDBG_TARGET_BODY ((int)BP_COUNT + (int)ORG_COUNT)
#define HDBG_TARGET_COUNT (HDBG_TARGET_BODY + 1)

/* The target's name ("Left arm", "Kidneys", "Whole body"); "" out of range. */
const char *health_debug_target_name(int target);

/* 1 if HEALTH_DEBUG_KINDS[kind] belongs on the target's page. */
int health_debug_fits(int kind, int target);

/* The body part a target hands health_injure: itself for a body part, -1
 * (the entry's own default) for an organ or the whole body. */
int health_debug_target_part(int target);

/* One line on the target's state for the debug menu: a part's wounds,
 * bones, burns and pain; an organ's function; the whole body's vitals.
 * Always terminated; empty for an unknown target. */
void health_debug_describe(const health *h, int target, char *buf, size_t n);

/* How badly the target is hurt, for shading the menu's figure: 0 fine,
 * 1 minor, 2 serious, 3 life- or limb-threatening. */
int health_debug_severity(const health *h, int target);

/* Looks a --hurt token up in HEALTH_DEBUG_KINDS; returns -1 if there is
 * no such name. */
int health_debug_find(const char *name);

/* Applies HEALTH_DEBUG_KINDS[kind] to the body. part chooses the body
 * part where part_kind is HDBG_ANY; it is ignored (or clamped to a valid
 * one) otherwise. Does nothing if kind is out of range or the body is
 * already dead. */
void health_injure(health *h, int kind, int part);

/* ------------------------------------------------------- treatments */

/* Applies a treatment to a part (ignored for systemic ones), using up
 * supplies from the inventory. Returns 1 if something was done; msg
 * explains either way. */
int health_treat(health *h, inventory *inv, int part, int what, int water_nearby, char *msg, size_t msg_size);

/* ---------------------------------------------------- defibrillation */

/* The defibrillator vest, from the medical bag. on = 1 starts putting it
 * on (about 3 s, longer out of breath; it fails if the body passes out
 * first) and returns 1, or 0 in water or once dead; on = 0 takes it off at
 * once. Worn, its AED runs by itself: it analyses any rhythm other than
 * sinus, charges for VF or pulseless VT and shocks after a countdown, and
 * never shocks a rhythm it did not find shockable. While it can still
 * shock, the arrest is not called after a minute. It comes off in water. */
int health_vest(health *h, int on);
/* A treatment key with the health panel closed does something now:
 * putting the vest or the compression device on or off (G, U) whenever
 * their controls answer and the body is awake, and the resuscitation
 * controls (health_arrest_control: [ ] K Y J, Z - =) only while the
 * heart has stopped and their device is on, awake or out cold. */
int health_quick_key(const health *h, int what);
/* A new body after death, varied by seed; what the medical bag has
 * given out stays given out. */
void health_respawn(health *h, uint32_t seed);
/* Already on, with no fitting: for tests and --hurt vest. */
void health_vest_wear(health *h);

/* The compression device, from the medical bag. on = 1 starts strapping
 * it on (about 4 s; it fails if the body passes out first) and returns 1,
 * or 0 once dead; on = 0 takes it off at once. health_cpr_run starts it
 * (returns 0 unless it is on) or stops it; health_cpr_depth sets
 * CPR_SHALLOW..CPR_DEEP. Pumping: on, running, and not held for the
 * AED. */
int health_cpr(health *h, int on);
void health_cpr_wear(health *h); /* on at once: tests and --hurt */
int health_cpr_run(health *h, int on);
void health_cpr_depth(health *h, int depth);
int health_cpr_pumping(const health *h);
/* cm the device pushes at a depth setting (4, 5, 6), and the chance per
 * minute of it cracking a rib there. */
float health_cpr_depth_cm(int depth);
float health_cpr_rib_rate(int depth);
/* After a code, the brain's after-effects: 1 while the HUD forgets what
 * it showed (a memory gap of a few seconds now and then), else 0; and s
 * the hands answer late. */
int health_memory_gap(const health *h);
float health_reaction_lag(const health *h);
/* A pulse has just come back: starts the unsteady spell, longer and
 * deeper the longer the arrest lasted (health_shock calls it). */
void health_rosc(health *h);
/* Chance per second of the heart stopping again during the spell, at
 * exertion `ex` (0 rest .. 1 all-out); higher when cold or dry. */
float health_rearrest_rate(const health *h, float ex);

/* The heart's rhythm moves no blood (VF, pulseless VT, PEA, asystole). */
int health_heart_stopped(const health *h);
/* The warning that the heart has stopped, 0..1: 0 while it pumps or once
 * the body is out; while it doesn't and the body is still awake it beats
 * at 1 Hz, about the rate the heart last had, between 0.2 and 1. */
float health_arrest_alarm(const health *h);
/* The vest's controls answer: awake, or out cold in cardiac arrest with
 * the vest or the compression device on. Out cold with a beating heart
 * (a faint, a head blow, hypoxia) nothing does: the player can only
 * watch. Giving up is separate. */
int health_can_operate(const health *h);
/* `what` is one of the resuscitation controls: the vest's knob, charge,
 * sync, disarm and shock, and the compressor's run key and depth. While
 * the heart is stopped these, and putting the two devices on while
 * awake, are all that health_treat accepts. */
int health_arrest_control(int what);
/* Seconds an action taken out cold waits before it happens: 0 awake,
 * about 0.4 s as consciousness goes, up to 2.5 s as the brain starves or
 * dies. */
float health_action_delay(const health *h);
/* 0..1: how far the controls blur and drift out cold, on the same drivers
 * as health_action_delay. */
float health_panel_drift(const health *h);

/* One biphasic shock of `joules` through the pads, now. VF or pulseless
 * VT may stop and a beat return: likelier with more energy (most on the
 * first shock; refractory VF needs more), coarse rather than fine VF, a
 * short pause since the last compression, and normal potassium, acidity
 * and temperature; asystole and PEA stay. A beating heart fibrillates if
 * the shock lands on the T wave (a synchronised shock lands on the R
 * wave); otherwise sinus rhythm and heart block gain nothing, AF and VT
 * may convert to sinus, likelier with more energy. The skin under the
 * pads burns, more with more energy. h->defib.shocks counts the shocks
 * before this one. */
void health_shock(health *h, float joules);

/* The knob: DEFIB_KNOB_AED, _MONITOR, _MANUAL or _OFF, and the manual
 * energy, snapped to the dial's nearest step (health_defib_step). Turning
 * it drops any charge. */
void health_defib_knob(health *h, int knob, float joules);
/* The knob as a position on the dial (0..DEFIB_POSITIONS-1: OFF, MON,
 * AED, then 50-360 J), turning it to one, and a position's label. */
int health_defib_position(const health *h);
void health_defib_turn(health *h, int position);
const char *health_defib_position_name(int position);
/* The dial's next step up (dir > 0) or down from `joules`, within
 * 50-360 J; dir = 0 snaps to the nearest step. */
float health_defib_step(float joules, int dir);
/* Manual shocks wait for the R wave (1) or go at once (0). */
void health_defib_sync(health *h, int on);
/* The manual charge button: starts charging to the dial (about 5 s).
 * Returns 0 if the knob is not on manual or the pads are off. */
int health_defib_charge(health *h);
/* The manual shock button: shocks a charged device now, or, synchronised,
 * on the next R wave (the press lapses after 3 s without one, the charge
 * stays). Returns 0 when not charged. */
int health_defib_shock(health *h);
/* Dumps a manual charge, or a waiting synchronised shock, unused.
 * Returns 0 when there is none. */
int health_defib_disarm(health *h);

/* ---------------------------------------------------------- display */

/* Display names (static strings). */
const char *health_part_name(int part);
const char *health_bone_name(int part); /* "right forearm", "skull" */
const char *health_organ_name(int organ);
const char *health_death_text(int cause);

/* L of blood this body holds when full: its own 65..75 mL/kg, which the
 * thresholds for blood loss are measured against. */
float health_blood_normal(const health *h);

/* One-line status for a part, e.g. "Closed fracture (splinted), bleeding
 * 12 mL/min". Returns a severity 0 (fine) .. 3 (critical). */
int health_part_status(const health *h, int part, char *buf, size_t n);
int health_organ_status(const health *h, int organ, char *buf, size_t n);

/* Monitor readouts; spo2 is -1 when the oximeter has no pulse signal. */
int health_spo2_reading(const health *h);
float health_hydration(const health *h);  /* 0..1, 1 = fully hydrated */
float health_hunger(const health *h);     /* 0..1, 1 = starving */
float health_stamina(const health *h);    /* 0..1 anaerobic reserve */
float health_hb(const health *h);         /* g/dL */
float health_skin_mean(const health *h); /* degrees C, area-weighted */
float health_part_area(int part); /* share of the body surface (rule of nines) */

/* Adds a printf-style line to the event log the HUD shows; the oldest
 * line drops off. */
void health_log(health *h, const char *fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 2, 3)))
#endif
    ;

#endif
