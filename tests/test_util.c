#include "test_util.h"
#include "mem.h"
#include "survival.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int g_part, g_parts = 1;
int g_failed, g_checks;

int tmp_dir_make(char *out, size_t cap, const char *prefix)
{
    const char *tmp = getenv("TMPDIR");
    int n = snprintf(out, cap, "%s/%sXXXXXX", tmp && tmp[0] && strlen(tmp) < 200 ? tmp : "/tmp", prefix);
    if (n <= 0 || (size_t)n >= cap || mkdtemp(out) == NULL) return 0;
    /* macOS's temp folder is under /var, a symlink to /private/var, and
     * world files are opened without following symlinks anywhere in the
     * path, so tests work in the resolved folder. */
    char real[4096] = {0};
    if (realpath(out, real) == NULL || strlen(real) >= cap) return 0;
    memcpy(out, real, strlen(real) + 1);
    return 1;
}

int tmp_symlink(const char *target, const char *link) { return symlink(target, link) == 0; }

void tmp_remove(const char *path)
{
    if (unlink(path) != 0) (void)rmdir(path);
}

void tmp_setenv(const char *name, const char *value)
{
    if (value) setenv(name, value, 1);
    else unsetenv(name);
}

void test_flat_gen(uint32_t seed, column *c)
{
    (void)seed;
    memset(c->blocks, B_AIR, COL_VOL);
    for (int z = 0; z < CHUNK_W; z++)
        for (int x = 0; x < CHUNK_W; x++)
            for (int y = 0; y < GROUND; y++)
                c->blocks[col_index(x, y, z)] = y == 0 ? B_BEDROCK : (y < 10 ? B_STONE : (y < 12 ? B_DIRT : B_GRASS));
}

void tw_init(test_world *t)
{
    t->js = jobs_create(0);
    world_init(&t->w, 1, 3, t->js, NULL);
    t->w.generator = test_flat_gen;
    world_load_blocking(&t->w, 0.5, 0.5, 3);
    physics_init(&t->ph, &t->w);
    t->w.edit_user = &t->ph;
    t->w.on_block_changed = physics_on_block_changed;
}

void tw_free(test_world *t)
{
    physics_destroy(&t->ph);
    world_destroy(&t->w);
    jobs_destroy(t->js);
}

void run_steps(test_world *t, player *p, const player_input *in, int n)
{
    for (int i = 0; i < n; i++) physics_step(&t->ph, p, in);
}

health *new_body(uint32_t seed)
{
    health *h = mem_alloc(sizeof *h); /* 30 KB: too big for a test's stack */
    health_init(h, seed);
    return h;
}

health_env calm_env(void)
{
    health_env e = {0};
    e.on_ground = 1;
    e.airway = AIRWAY_AIR;
    e.water_temp = SURVIVAL_WATER_TEMP;
    e.air_temp = 20.0;
    e.contact_temp = 20.0;
    return e;
}

/* Steps the body at 60 Hz, like the game. */
void live(health *h, const health_env *e, double seconds)
{
    for (int i = 0, n = (int)(seconds * 60.0); i < n; i++) health_step(h, e, 1.0 / 60.0);
}

health_posture settled_posture(float crouch, int sit)
{
    posture p = {.kind = sit ? POSTURE_SIT : POSTURE_STAND,
                 .from = sit ? POSTURE_SIT : POSTURE_STAND,
                 .crouch = crouch};
    posture_heights ph = posture_get_heights(&p);
    return (health_posture){1, ph.h_head, ph.h_neck, ph.h_legs, ph.h_splanch, ph.legs_folded, ph.lying, ph.still_s};
}
