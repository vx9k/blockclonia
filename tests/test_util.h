/* Shared by the unit test files: the CHECK macro, a flat test world and
 * helpers for the body model. */
#ifndef HM_TEST_UTIL_H
#define HM_TEST_UTIL_H

#include "health.h"
#include "jobs.h"
#include "physics.h"
#include "world.h"

#include <stdio.h>

extern int g_failed, g_checks;

/* One suite of checks, named after its function. A long suite is split
 * over "parts" processes: each runs every parts-th of the tests its
 * function calls through TEST_PART. */
typedef struct {
    const char *name;
    void (*run)(void);
    int parts;
} test_suite;

extern int g_part, g_parts; /* this process's part of the suite, and how many */
int test_part_take(void);   /* 1 when the next TEST_PART is this process's */
#define TEST_PART(fn)               \
    do {                            \
        if (test_part_take()) fn(); \
    } while (0)

/* Runs the suites named on the command line (every one when none is),
 * each in a child process, as many at once as the CPU has cores; "-j N"
 * sets how many, and "-j 1" runs them in this process. Returns main's
 * exit status. */
int test_run(const test_suite *suites, int n, int argc, char **argv);

#define CHECK(cond)                                                         \
    do {                                                                    \
        g_checks++;                                                         \
        if (!(cond)) {                                                      \
            g_failed++;                                                     \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                   \
    } while (0)

#define GROUND 13 /* first air block in the flat test world */
/* How many times slower this build runs than a plain one, for tests that
 * hold code to a time budget: ThreadSanitizer instruments every memory
 * access, and the mixer runs about 4 times slower under it. */
#ifndef HM_TEST_SLOWDOWN
#define HM_TEST_SLOWDOWN 1.0
#endif
#define GAME_H (3600.0 / HEALTH_CLOCK) /* real seconds in an hour of the game clock */

typedef struct {
    jobs *js;
    world w;
    physics ph;
} test_world;

/* A flat world (bedrock, stone, dirt, grass up to GROUND) loaded around
 * the origin with physics attached. */
void test_flat_gen(uint32_t seed, column *c);
void tw_init(test_world *t);
void tw_free(test_world *t);
void run_steps(test_world *t, player *p, const player_input *in, int n);

health *new_body(uint32_t seed);   /* mem_free it */
health_env calm_env(void);         /* standing still in mild air */
health_posture settled_posture(float crouch, int sit); /* a settled posture, as the circulation gets it */
void live(health *h, const health_env *e, double seconds); /* 60 Hz steps */

/* File-system helpers for the tests' scratch files. */
/* Makes a fresh directory "<temp>/<prefix>XXXXXX" in out ($TMPDIR or
 * /tmp). Returns 1, or 0 if none could be made. */
int tmp_dir_make(char *out, size_t cap, const char *prefix);
/* Creates a symlink at `link` pointing to `target`: 1 if made, 0 on
 * failure. */
int tmp_symlink(const char *target, const char *link);
/* Removes a file, symlink or empty directory; never follows a link. */
void tmp_remove(const char *path);
/* Sets an environment variable; NULL unsets it. */
void tmp_setenv(const char *name, const char *value);

/* Entry points of the other test files. */
void test_thermo_all(void);
void test_health2_all(void);
void test_bodies_all(void);
void test_visual_all(void);
void test_sound_all(void);
void test_ambi_all(void);
void test_audition_all(void);
void test_gpucaps_all(void);
void test_occlusion_all(void);
void test_png_all(void);
void test_health_debug_all(void);
void test_defib_all(void);
void test_cpr_all(void);
void test_death_all(void);
void test_cardio_all(void);
void test_hud_all(void);
void test_paths_all(void);
void test_options_all(void);
void test_cli_all(void);
void test_save_db_all(void);
void test_worlds_all(void);
void test_backups_all(void);
void test_discord_all(void);
void test_netcrypto_all(void);
void test_wire_all(void);
void test_tagged_all(void);
void test_save_body_all(void);
void test_save_writer_all(void);
void test_net_all(void);
void test_mp_all(void);
void test_ballistics_all(void);
void test_muzzle_all(void);
void test_recoil_all(void);
void test_gamemode_all(void);
void test_plants_all(void);
void test_worldgen_all(void);
void test_noise_all(void);
void test_trees_all(void);
void test_treetex_all(void);
void test_edge_all(void);
void test_tools_all(void);
void test_combat_all(void);
void test_invui_all(void);
void test_body_risks_all(void);
void test_light_all(void);
void test_lightfx_all(void);
void test_bloom_all(void);
void test_thoughts_all(void);
void test_drugs_all(void);
void test_faint_all(void);
void test_posture_all(void);
void test_fear_all(void);
void test_conscious_all(void);
void test_impair_all(void);
void test_dark_all(void);
void test_lamps_all(void);
void test_shadow_all(void);
void test_mobmodel_all(void);
void test_npc_all(void);
void test_skeleton_all(void);
void test_ragdoll_all(void);
void test_muscle_all(void);
void test_muscle_view_all(void);
void test_limp_all(void);
void test_avatar_all(void);
void test_blood_all(void);
void test_materials_all(void);
void test_strata_all(void);
void test_fluid_all(void);
void test_liquids_all(void);
void test_itemmodel_all(void);
void test_circulation_all(void);
void test_conduction_all(void);
void test_autonomic_all(void);

#endif
