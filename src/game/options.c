#include "options.h"
#include "gamemode.h"
#include "gpucaps.h"
#include "health.h"
#include "inventory.h"
#include "mob.h"
#include "net.h"
#include "world.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#ifndef MC_VERSION
#define MC_VERSION "dev"
#endif
#ifndef MC_BUILD_TYPE
#define MC_BUILD_TYPE "unknown build"
#endif

/* ------------------------------------------------------------ value lists */

/* A set of names an option takes, which --list prints and completions
 * offer. Each comes from the table the game itself uses where one exists. */
typedef struct {
    const char *name;  /* --list NAME */
    const char *what;  /* one of them, for messages: "item" */
    const char *about; /* what they are for, in the --list overview */
    int (*count)(void);
    const char *(*get)(int i);
} value_list;

#define ITEM_NAMES_MAX 1024
#define ITEM_NAME_LEN 48
static struct {
    int n;
    item_id id[ITEM_NAMES_MAX];
    char name[ITEM_NAMES_MAX][ITEM_NAME_LEN];
} g_items;

/* The names as --give takes them: lower case, spaces as underscores, so
 * they need no quoting in a shell. Built on first use (main thread only). */
static void items_build(void)
{
    if (g_items.n) return;
    for (item_id id = 1; id < ITEM_END && g_items.n < ITEM_NAMES_MAX; id++) {
        if (!item_valid(id)) continue;
        const char *s = item_get(id)->name;
        char *d = g_items.name[g_items.n];
        size_t k = 0;
        for (; s[k] && k + 1 < ITEM_NAME_LEN; k++) d[k] = (char)(s[k] == ' ' ? '_' : tolower((unsigned char)s[k]));
        d[k] = '\0';
        g_items.id[g_items.n++] = id;
    }
}

static int items_count(void)
{
    items_build();
    return g_items.n;
}
static const char *items_get(int i)
{
    items_build();
    return g_items.name[i];
}

item_id options_item_find(const char *name)
{
    items_build();
    for (int i = 0; i < g_items.n; i++) {
        const char *a = g_items.name[i];
        size_t k = 0;
        while (a[k] && name[k] && a[k] == (name[k] == ' ' ? '_' : (char)tolower((unsigned char)name[k]))) k++;
        if (!a[k] && !name[k]) return g_items.id[i];
    }
    return 0;
}

/* "vest" and "cpr" put the defibrillator vest and the compression device
 * on rather than causing an injury, so they follow HEALTH_DEBUG_KINDS
 * instead of being among them. */
static int injuries_count(void) { return HEALTH_DEBUG_COUNT + 2; }
static const char *injuries_get(int i)
{
    return i < HEALTH_DEBUG_COUNT ? HEALTH_DEBUG_KINDS[i].name : (i == HEALTH_DEBUG_COUNT ? "vest" : "cpr");
}

/* --npcs: "well" for a healthy one, or what --hurt takes. */
static int npc_states_count(void) { return injuries_count() + 1; }
static const char *npc_states_get(int i) { return i < injuries_count() ? injuries_get(i) : "well"; }

static int creatures_count(void) { return MOB_KINDS; }
static const char *creatures_get(int i) { return mobs_kind_name(i); }

static const char *const GAITS[GAIT_COUNT] = {"stand", "walk", "jog", "run", "sneak", "crouch", "dead"};
static int gaits_count(void) { return GAIT_COUNT; }
static const char *gaits_get(int i) { return GAITS[i]; }

int options_gait_find(const char *name)
{
    for (int i = 0; i < GAIT_COUNT; i++)
        if (strcmp(name, GAITS[i]) == 0) return i;
    return -1;
}

static const char *const SCREENS[] = {"title",    "worlds",   "backups",      "create",    "multiplayer", "pause",
                                      "settings", "controls", "debug-health", "inventory", "game"};
static int screens_count(void) { return (int)(sizeof SCREENS / sizeof SCREENS[0]); }
static const char *screens_get(int i) { return SCREENS[i]; }

/* camera_mode_parse's order; test_options checks the two agree. */
static const char *const CAMERAS[] = {"first", "back", "front", "free"};
static int cameras_count(void) { return 4; }
static const char *cameras_get(int i) { return CAMERAS[i]; }

/* The OPTION_POSE_* order, from 1. */
static const char *const POSES[] = {"stand", "crouch", "sit", "back", "side", "front", "kneel", "crawl", "prone"};
static int poses_count(void) { return (int)(sizeof POSES / sizeof POSES[0]); }
static const char *poses_get(int i) { return POSES[i]; }

static const char *const MODES[MODE_COUNT] = {"survival", "creative", "hardcore", "spectator"};
static int modes_count(void) { return MODE_COUNT; }
static const char *modes_get(int i) { return MODES[i]; }

/* cli_color_mode's order. */
static const char *const COLORS[] = {"auto", "always", "never"};
static int colors_count(void) { return 3; }
static const char *colors_get(int i) { return COLORS[i]; }

static const char *const SHELLS[] = {"bash", "zsh", "fish"};
static int shells_count(void) { return 3; }
static const char *shells_get(int i) { return SHELLS[i]; }

static const value_list L_ITEMS = {"items", "item", "what --give takes, with an optional :COUNT", items_count,
                                   items_get};
static const value_list L_INJURIES = {"injuries", "injury", "what --hurt takes", injuries_count, injuries_get};
static const value_list L_NPC_STATES = {"npc-states", "NPC state", "what --npcs takes", npc_states_count,
                                        npc_states_get};
static const value_list L_CREATURES = {"creatures", "creature", "what --mobs takes", creatures_count, creatures_get};
static const value_list L_GAITS = {"gaits", "gait", "what --figures takes", gaits_count, gaits_get};
static const value_list L_SCREENS = {"screens", "screen", "what --screen opens", screens_count, screens_get};
static const value_list L_CAMERAS = {"cameras", "camera", "what --camera takes", cameras_count, cameras_get};
static const value_list L_POSES = {"poses", "pose", "what --pose takes", poses_count, poses_get};
static const value_list L_MODES = {"modes", "mode", "what --mode takes", modes_count, modes_get};
static const value_list L_COLORS = {"colors", "colour setting", "what --color takes", colors_count, colors_get};
static const value_list L_SHELLS = {"shells", "shell", "what --completions writes for", shells_count, shells_get};

static const value_list *const LISTS[] = {&L_ITEMS,   &L_INJURIES, &L_CREATURES, &L_NPC_STATES, &L_GAITS, &L_SCREENS,
                                          &L_CAMERAS, &L_POSES,    &L_MODES,     &L_COLORS,     &L_SHELLS};
#define LIST_COUNT (int)(sizeof LISTS / sizeof LISTS[0])

static int list_find(const value_list *l, const char *v)
{
    int n = l->count();
    for (int i = 0; i < n; i++)
        if (strcmp(v, l->get(i)) == 0) return i;
    return -1;
}

/* ------------------------------------------------------------ the table */

typedef enum {
    OPT_FLAG,   /* no value: sets an int to 1 */
    OPT_INT,    /* an int in [lo, hi] */
    OPT_U32,    /* a uint32_t in [lo, hi] */
    OPT_STR,    /* any text up to hi bytes */
    OPT_CHOICE, /* one name from values: stores its index + 1 */
    OPT_LIST,   /* comma list of names from values: stores the text */
    OPT_FUNC,   /* parsed by parse() */
    OPT_ACTION, /* prints something and exits */
} opt_kind;

typedef enum { G_WORLD, G_WINDOW, G_PLAY, G_NET, G_AUTO, G_INFO, G_COUNT } opt_group;
static const char *const GROUP_NAMES[G_COUNT] = {
    "World", "Window and graphics", "Playing and testing", "Multiplayer", "Automation", "Information",
};

typedef enum { C_NONE, C_FILE, C_DIR } opt_compl;
typedef enum { A_NONE, A_HELP, A_VERSION, A_LIST, A_COMPLETIONS } opt_action;

#define NO_FIELD ((size_t)-1)

typedef struct {
    const char *name; /* without the dashes */
    const char *arg;  /* the value's name in help, NULL for a flag */
    opt_group group;
    opt_kind kind;
    size_t off; /* the field, or NO_FIELD */
    long long lo, hi;
    const value_list *values;
    int (*parse)(options *o, const char *v); /* OPT_FUNC: 1 if v is valid */
    void (*after)(options *o, const char *v); /* what else the option sets */
    const char *help;
    const char *def;     /* "(default: ...)", NULL for none */
    const char *example; /* a valid value: shown in help for lists, used by the tests */
    const char *want;    /* OPT_FUNC: what a valid value looks like */
    opt_compl complete;
    opt_action action;
    int counted; /* OPT_LIST: each name may end in :COUNT */
} option_def;

/* Default locations, filled in from options_io at parse time. */
#define DEF_WORLD "\001world"
#define DEF_CONFIG "\001config"

static int parse_int_pair(const char *s, char sep, long long lo, long long hi, long long *a, long long *b)
{
    char *end = NULL;
    errno = 0;
    long long x = strtoll(s, &end, 10);
    if (errno || end == s || *end != sep || x < lo || x > hi) return 0;
    const char *t = end + 1;
    long long y = strtoll(t, &end, 10);
    if (errno || end == t || *end || y < lo || y > hi) return 0;
    *a = x;
    *b = y;
    return 1;
}

static int p_size(options *o, const char *v)
{
    long long w = 0, h = 0;
    if (!parse_int_pair(v, 'x', 64, 16384, &w, &h)) return 0;
    o->width = (int)w;
    o->height = (int)h;
    return 1;
}

static int p_spawn(options *o, const char *v)
{
    long long x = 0, z = 0;
    if (!parse_int_pair(v, ',', -(WORLD_LIMIT - 64), WORLD_LIMIT - 64, &x, &z)) return 0;
    o->spawn_x = (int)x;
    o->spawn_z = (int)z;
    o->have_spawn = 1;
    return 1;
}

static int p_look(options *o, const char *v)
{
    char *end = NULL;
    errno = 0;
    float x = strtof(v, &end);
    if (errno || end == v || *end != ',' || !(fabsf(x) <= 3600.0f)) return 0;
    const char *t = end + 1;
    float y = strtof(t, &end);
    if (errno || end == t || *end || !(fabsf(y) <= 3600.0f)) return 0;
    o->look_yaw = x;
    o->look_pitch = y;
    o->have_look = 1;
    return 1;
}

static int p_name(options *o, const char *v)
{
    if (!net_name_valid(v)) return 0;
    o->name = v;
    return 1;
}

static void a_seed(options *o, const char *v)
{
    (void)v;
    o->have_seed = 1;
}
static void a_radius(options *o, const char *v)
{
    (void)v;
    o->have_radius = 1;
}
static void a_time(options *o, const char *v)
{
    o->time_of_day = (double)strtol(v, NULL, 10) / 24.0; /* already checked: 0-23 */
    o->have_time = 1;
}
static void a_world(options *o, const char *v)
{
    (void)v;
    o->world_given = 1;
}
static void a_no_save(options *o, const char *v)
{
    (void)v;
    o->world_dir = NULL;
    o->world_given = 1;
}
static void a_no_vsync(options *o, const char *v)
{
    (void)v;
    o->vsync = 0;
    o->no_vsync = 1;
}
static void a_screen(options *o, const char *v) { o->screen = v; }

#define F(field) offsetof(options, field)

/* clang-format off */
static const option_def OPTS[] = {
    {"seed", "N", G_WORLD, OPT_U32, F(seed), 0, UINT32_MAX, NULL, NULL, a_seed,
     "world seed", "random, or the saved world's", "1337", NULL, C_NONE, A_NONE, 0},
    {"world", "DIR", G_WORLD, OPT_STR, F(world_dir), 1, 199, NULL, NULL, a_world,
     "save directory", DEF_WORLD, "/tmp/world", NULL, C_DIR, A_NONE, 0},
    {"no-save", NULL, G_WORLD, OPT_FLAG, NO_FIELD, 0, 0, NULL, NULL, a_no_save,
     "do not load or save the world", NULL, NULL, NULL, C_NONE, A_NONE, 0},
    {"config", "FILE", G_WORLD, OPT_STR, F(config), 1, 399, NULL, NULL, NULL,
     "settings file", DEF_CONFIG, "/tmp/blockclonia.cfg", NULL, C_FILE, A_NONE, 0},
    {"time", "HH", G_WORLD, OPT_INT, NO_FIELD, 0, 23, NULL, NULL, a_time,
     "start at this hour of the day", NULL, "21", NULL, C_NONE, A_NONE, 0},
    {"mode", "NAME", G_WORLD, OPT_CHOICE, F(mode), 0, 0, &L_MODES, NULL, NULL,
     "play this session in this mode; the world keeps its own", NULL, "creative", NULL, C_NONE, A_NONE, 0},
    {"spawn", "X,Z", G_WORLD, OPT_FUNC, NO_FIELD, 0, 0, NULL, p_spawn, NULL,
     "spawn position in blocks", "the nearest dry land", "100,-40", "two whole numbers, e.g. 100,-40", C_NONE, A_NONE, 0},
    {"look", "YAW,PITCH", G_WORLD, OPT_FUNC, NO_FIELD, 0, 0, NULL, p_look, NULL,
     "initial view angles in degrees", NULL, "90,-10", "two angles in degrees, e.g. 90,-10", C_NONE, A_NONE, 0},

    {"size", "WxH", G_WINDOW, OPT_FUNC, NO_FIELD, 0, 0, NULL, p_size, NULL,
     "window size in pixels", "1280x720", "1920x1080", "WIDTHxHEIGHT, each 64-16384, e.g. 1920x1080", C_NONE, A_NONE, 0},
    {"radius", "N", G_WINDOW, OPT_INT, F(radius), 2, 32, NULL, NULL, a_radius,
     "render distance in chunks", "the settings file's, else sized to this machine", "8", NULL, C_NONE, A_NONE, 0},
    {"no-vsync", NULL, G_WINDOW, OPT_FLAG, NO_FIELD, 0, 0, NULL, NULL, a_no_vsync,
     "uncapped frame rate", NULL, NULL, NULL, C_NONE, A_NONE, 0},
    {"gpu", "N", G_WINDOW, OPT_INT, F(gpu), 0, 64, NULL, NULL, NULL,
     "Vulkan device index", "the fastest device", "0", NULL, C_NONE, A_NONE, 0},
    {"pool-mb", "N", G_WINDOW, OPT_U32, F(pool_mb), 1, 512, NULL, NULL, NULL,
     "GPU vertex pool size in MB", "from the render distance", "64", NULL, C_NONE, A_NONE, 0},
    {"threads", "N", G_WINDOW, OPT_INT, F(threads), 0, 64, NULL, NULL, NULL,
     "worker threads", "cores - 1, fewer on low memory", "4", NULL, C_NONE, A_NONE, 0},
    {"validate", NULL, G_WINDOW, OPT_FLAG, F(validate), 0, 0, NULL, NULL, NULL,
     "turn on the Vulkan validation layers", NULL, NULL, NULL, C_NONE, A_NONE, 0},
    {"no-sound", NULL, G_WINDOW, OPT_FLAG, F(no_sound), 0, 0, NULL, NULL, NULL,
     "do not open an audio device", NULL, NULL, NULL, C_NONE, A_NONE, 0},

    {"play", NULL, G_PLAY, OPT_FLAG, F(play), 0, 0, NULL, NULL, NULL,
     "skip the menus and play the default world (or --world)", NULL, NULL, NULL, C_NONE, A_NONE, 0},
    {"screen", "NAME", G_PLAY, OPT_CHOICE, NO_FIELD, 0, 0, &L_SCREENS, NULL, a_screen,
     "open this screen at start (backups: of the first world listed)", NULL, "settings", NULL, C_NONE, A_NONE, 0},
    {"debug", NULL, G_PLAY, OPT_FLAG, F(debug), 0, 0, NULL, NULL, NULL,
     "start with the F3 overlay on", NULL, NULL, NULL, C_NONE, A_NONE, 0},
    {"muscles", NULL, G_PLAY, OPT_FLAG, F(muscles), 0, 0, NULL, NULL, NULL,
     "start with the F4 muscle view on, showing each muscle's strength", NULL, NULL, NULL, C_NONE, A_NONE, 0},
    {"camera", "NAME", G_PLAY, OPT_CHOICE, F(camera), 0, 0, &L_CAMERAS, NULL, NULL,
     "start in this view (free: the debug camera)", "first", "back", NULL, C_NONE, A_NONE, 0},
    {"pose", "NAME", G_PLAY, OPT_CHOICE, F(pose), 0, 0, &L_POSES, NULL, NULL,
     "start in this posture (crouch: held until the end; back, side, front: lying; crawl: on hands and knees)", "stand", "sit", NULL, C_NONE, A_NONE, 0},
    {"give", "LIST", G_PLAY, OPT_LIST, F(give), 0, 255, &L_ITEMS, NULL, NULL,
     "start with these items, NAME or NAME:COUNT", NULL, "log:8,sand:4", NULL, C_NONE, A_NONE, 1},
    {"mobs", "LIST", G_PLAY, OPT_LIST, F(mobs), 0, 255, &L_CREATURES, NULL, NULL,
     "stand these creatures 4 m in front of you", NULL, "wolf,boar", NULL, C_NONE, A_NONE, 0},
    {"npcs", "LIST", G_PLAY, OPT_LIST, F(npcs), 0, 255, &L_NPC_STATES, NULL, NULL,
     "stand NPCs 4 m in front of you, one per name: well, or an injury --hurt takes", NULL, "well,vfib", NULL,
     C_NONE, A_NONE, 0},
    {"figures", "LIST", G_PLAY, OPT_LIST, F(figures), 0, 255, &L_GAITS, NULL, NULL,
     "stand players' figures 4 m in front of you, moving on the spot", NULL, "walk,run", NULL, C_NONE, A_NONE, 0},
    {"hurt", "LIST", G_PLAY, OPT_LIST, F(hurt), 0, 255, &L_INJURIES, NULL, NULL,
     "start injured (vest, cpr: put the defibrillator vest or the compressor on)", NULL, "fracture,bleed", NULL, C_NONE, A_NONE, 0},
    {"health-panel", NULL, G_PLAY, OPT_FLAG, F(open_panel), 0, 0, NULL, NULL, NULL,
     "start with the health panel (H) open", NULL, NULL, NULL, C_NONE, A_NONE, 0},
    {"demo", NULL, G_PLAY, OPT_FLAG, F(demo), 0, 0, NULL, NULL, NULL,
     "scripted structural-collapse demo", NULL, NULL, NULL, C_NONE, A_NONE, 0},

    {"host", NULL, G_NET, OPT_FLAG, F(host), 0, 0, NULL, NULL, NULL,
     "let others join this world over UDP", NULL, NULL, NULL, C_NONE, A_NONE, 0},
    {"join", "ADDR[:PORT]", G_NET, OPT_STR, F(join), 1, 199, NULL, NULL, NULL,
     "play in the world another player hosts", NULL, "192.168.1.20", NULL, C_NONE, A_NONE, 0},
    {"port", "N", G_NET, OPT_INT, F(port), 1, 65535, NULL, NULL, NULL,
     "UDP port to host on", "27450", "27451", NULL, C_NONE, A_NONE, 0},
    {"client-server", NULL, G_NET, OPT_FLAG, F(client_server), 0, 0, NULL, NULL, NULL,
     "with --host: players connect to this game only, not to each other (their addresses stay private)",
     NULL, NULL, NULL, C_NONE, A_NONE, 0},
    {"name", "NAME", G_NET, OPT_FUNC, NO_FIELD, 0, 0, NULL, p_name, NULL,
     "the name other players see: 1-16 letters, digits, spaces, -, _ or .", NULL, "Alice", "1-16 letters, digits, spaces, -, _ or .", C_NONE, A_NONE, 0},

    {"frames", "N", G_AUTO, OPT_INT, F(frames), 1, INT_MAX, NULL, NULL, NULL,
     "quit after N frames", NULL, "150", NULL, C_NONE, A_NONE, 0},
    {"screenshot", "FILE", G_AUTO, OPT_STR, F(screenshot), 1, 399, NULL, NULL, NULL,
     "write a PNG of the last frame", NULL, "shot.png", NULL, C_FILE, A_NONE, 0},
    {"bench", NULL, G_AUTO, OPT_FLAG, F(bench), 0, 0, NULL, NULL, NULL,
     "run the CPU benchmarks and exit (no window)", NULL, NULL, NULL, C_NONE, A_NONE, 0},
    {"sound-render", "DIR", G_AUTO, OPT_STR, F(sound_render), 1, 899, NULL, NULL, NULL,
     "write every sound as WAV files into DIR and exit (no window)", NULL, "build/sound", NULL, C_DIR, A_NONE, 0},
    {"mem-stats", NULL, G_AUTO, OPT_FLAG, F(mem_stats), 0, 0, NULL, NULL, NULL,
     "print allocator statistics at exit", NULL, NULL, NULL, C_NONE, A_NONE, 0},

    {"help", NULL, G_INFO, OPT_ACTION, NO_FIELD, 0, 0, NULL, NULL, NULL,
     "show this help (also -h)", NULL, NULL, NULL, C_NONE, A_HELP, 0},
    {"version", NULL, G_INFO, OPT_ACTION, NO_FIELD, 0, 0, NULL, NULL, NULL,
     "show the version and how it was built", NULL, NULL, NULL, C_NONE, A_VERSION, 0},
    {"list", "NAME", G_INFO, OPT_ACTION, NO_FIELD, 0, 0, NULL, NULL, NULL,
     "list the valid names for an option, e.g. --list items; alone, the lists there are",
     NULL, "items", NULL, C_NONE, A_LIST, 0},
    {"completions", "SHELL", G_INFO, OPT_ACTION, NO_FIELD, 0, 0, &L_SHELLS, NULL, NULL,
     "print a shell completion script, e.g. eval \"$(blockclonia --completions bash)\"",
     NULL, "bash", NULL, C_NONE, A_COMPLETIONS, 0},
    {"color", "WHEN", G_INFO, OPT_CHOICE, F(color), 0, 0, &L_COLORS, NULL, NULL,
     "colour the help, errors and log; auto: on a terminal, unless NO_COLOR is set",
     "auto", "never", NULL, C_NONE, A_NONE, 0},
};
/* clang-format on */
#define OPT_COUNT (int)(sizeof OPTS / sizeof OPTS[0])

int options_count(void) { return OPT_COUNT; }

const char *options_name(int i)
{
    static char buf[40];
    snprintf(buf, sizeof buf, "--%s", OPTS[i].name);
    return buf;
}

const char *options_example(int i)
{
    if (OPTS[i].kind == OPT_FLAG || OPTS[i].action == A_HELP || OPTS[i].action == A_VERSION) return NULL;
    return OPTS[i].example;
}

static void store_int(options *o, size_t off, int v)
{
    if (off != NO_FIELD) memcpy((char *)o + off, &v, sizeof v);
}

static void store_str(options *o, size_t off, const char *v)
{
    if (off != NO_FIELD) memcpy((char *)o + off, &v, sizeof v);
}

/* ------------------------------------------------------------ output */

typedef struct {
    const options_io *io;
    const cli_palette *out, *err;
} printer;

static void error_head(const printer *p)
{
    fprintf(p->io->err, "%s%serror:%s ", p->err->bold, p->err->red, p->err->reset);
}

__attribute__((format(printf, 2, 3))) static void error_line(const printer *p, const char *fmt, ...)
{
    va_list ap;
    error_head(p);
    va_start(ap, fmt);
    (void)vfprintf(p->io->err, fmt, ap);
    va_end(ap);
    fputc('\n', p->io->err);
}

__attribute__((format(printf, 2, 3))) static void hint_line(const printer *p, const char *fmt, ...)
{
    va_list ap;
    fputs(p->err->dim, p->io->err);
    va_start(ap, fmt);
    (void)vfprintf(p->io->err, fmt, ap);
    va_end(ap);
    fprintf(p->io->err, "%s\n", p->err->reset);
}

static const char *default_text(const option_def *d, const options_io *io)
{
    if (!d->def) return NULL;
    if (strcmp(d->def, DEF_WORLD) == 0) return io->world;
    if (strcmp(d->def, DEF_CONFIG) == 0) return io->config;
    return d->def;
}

/* The names of a short list joined with ", ", or NULL when the list is long
 * enough that --list should print it instead. */
static const char *inline_names(const value_list *l, char *buf, size_t cap)
{
    int n = l->count();
    if (n > 12) return NULL;
    size_t len = 0;
    buf[0] = '\0';
    for (int i = 0; i < n; i++) {
        int k = snprintf(buf + len, cap - len, "%s%s", i ? ", " : "", l->get(i));
        if (k < 0 || (size_t)k >= cap - len) return NULL;
        len += (size_t)k;
    }
    return buf;
}

#define HELP_COL 26 /* where descriptions start */

static void print_help(const printer *p)
{
    FILE *f = p->io->out;
    const cli_palette *c = p->out;
    int width = p->io->width;
    fprintf(f, "%sblockclonia%s %s: a voxel sandbox with real physics, heat and a simulated body\n\n", c->bold,
            c->reset, MC_VERSION);
    fprintf(f, "%sUsage:%s blockclonia [OPTION]...\n", c->bold, c->reset);
    fprintf(f, "       blockclonia --play --seed 1337 --give log:8,stone:32\n");
    for (int g = 0; g < G_COUNT; g++) {
        fprintf(f, "\n%s%s%s%s\n", c->bold, c->yellow, GROUP_NAMES[g], c->reset);
        for (int i = 0; i < OPT_COUNT; i++) {
            const option_def *d = &OPTS[i];
            if ((int)d->group != g) continue;
            int col = 2 + 2 + (int)strlen(d->name);
            fprintf(f, "  %s--%s%s", c->bold, d->name, c->reset);
            if (d->arg) {
                fprintf(f, " %s%s%s", c->cyan, d->arg, c->reset);
                col += 1 + (int)strlen(d->arg);
            }
            if (col + 2 > HELP_COL) {
                fprintf(f, "\n%*s", HELP_COL, "");
            } else {
                fprintf(f, "%*s", HELP_COL - col, "");
            }
            char text[512] = {0};
            char names[256] = {0};
            size_t len = (size_t)snprintf(text, sizeof text, "%s", d->help);
            if (d->kind == OPT_INT || d->kind == OPT_U32) {
                if (d->hi != INT_MAX && d->hi != UINT32_MAX && len < sizeof text)
                    len += (size_t)snprintf(text + len, sizeof text - len, ", %lld-%lld", d->lo, d->hi);
            }
            if (d->values && len < sizeof text) {
                const char *in = inline_names(d->values, names, sizeof names);
                if (in)
                    len += (size_t)snprintf(text + len, sizeof text - len, "; %s %s",
                                            d->kind == OPT_LIST ? "any of" : "one of", in);
                else
                    len += (size_t)snprintf(text + len, sizeof text - len, "; %d names, see --list %s",
                                            d->values->count(), d->values->name);
            }
            if (d->kind == OPT_LIST && len < sizeof text)
                (void)snprintf(text + len, sizeof text - len, "; e.g. %s", d->example);
            int end = cli_wrap(f, text, HELP_COL, HELP_COL, width);
            const char *def = default_text(d, p->io);
            if (def) {
                char dt[512] = {0};
                snprintf(dt, sizeof dt, "(default: %s)", def);
                /* Keep the default with the description when it fits. */
                fputs(c->dim, f);
                cli_wrap(f, dt, end, HELP_COL, width);
                fputs(c->reset, f);
            }
            fputc('\n', f);
        }
    }
    fprintf(f, "\n%s%sEnvironment%s\n", c->bold, c->yellow, c->reset);
    fprintf(f, "  %sMC_VK_API%s=%s1.2%s           cap the Vulkan version the renderer asks for (1.2-1.4)\n", c->bold,
            c->reset, c->cyan, c->reset);
    fprintf(f, "  %sMC_VK_DISABLE%s=%sLIST%s      turn renderer features off: all, or e.g. mdi,shadow\n", c->bold,
            c->reset, c->cyan, c->reset);
    fprintf(f, "  %sNO_COLOR%s                no colour unless --color always\n", c->bold, c->reset);
    fprintf(f, "\n%sValid names%s for --give, --hurt, --screen and the rest: %sblockclonia --list%s\n", c->bold,
            c->reset, c->cyan, c->reset);
    fprintf(f, "%sTab completion:%s eval \"$(blockclonia --completions bash)\" (or zsh, fish)\n", c->bold, c->reset);
}

static void print_version(const printer *p)
{
    FILE *f = p->io->out;
    const cli_palette *c = p->out;
    fprintf(f, "%sblockclonia%s %s\n", c->bold, c->reset, MC_VERSION);
#ifdef __clang_version__
    char cc[128] = {0};
    snprintf(cc, sizeof cc, "%s", __clang_version__);
    for (size_t n = strlen(cc); n && cc[n - 1] == ' '; n--) cc[n - 1] = '\0'; /* it ends in a space */
    fprintf(f, "  built     %s, clang %s\n", MC_BUILD_TYPE, cc);
#else
    fprintf(f, "  built     %s\n", MC_BUILD_TYPE);
#endif
    fprintf(f, "  needs     Vulkan %u.%u or newer\n", GPU_API_MAJOR(GPU_API_MIN), GPU_API_MINOR(GPU_API_MIN));
}

static void print_list_overview(const printer *p)
{
    FILE *f = p->io->out;
    const cli_palette *c = p->out;
    fprintf(f, "%sblockclonia --list NAME%s prints one of these:\n", c->bold, c->reset);
    for (int i = 0; i < LIST_COUNT; i++)
        fprintf(f, "  %s%-10s%s %4d  %s\n", c->cyan, LISTS[i]->name, c->reset, LISTS[i]->count(), LISTS[i]->about);
}

/* One name per line when piped (for scripts and completions), in columns
 * on a terminal. */
static void print_list(const printer *p, const value_list *l)
{
    FILE *f = p->io->out;
    int n = l->count();
    if (!p->io->out_tty) {
        for (int i = 0; i < n; i++) fprintf(f, "%s\n", l->get(i));
        return;
    }
    const cli_palette *c = p->out;
    fprintf(f, "%s%d %s%s: %s\n", c->bold, n, l->name, c->reset, l->about);
    int w = 0;
    for (int i = 0; i < n; i++) {
        int k = (int)strlen(l->get(i));
        if (k > w) w = k;
    }
    int cols = (p->io->width - 2) / (w + 2);
    if (cols < 1) cols = 1;
    int rows = (n + cols - 1) / cols;
    for (int r = 0; r < rows; r++) {
        fputs("  ", f);
        for (int k = 0; k < cols; k++) {
            int i = k * rows + r; /* down the columns, as ls does */
            if (i >= n) break;
            if (k == cols - 1 || i + rows >= n) fputs(l->get(i), f);
            else fprintf(f, "%-*s", w + 2, l->get(i));
        }
        fputc('\n', f);
    }
}

/* ------------------------------------------------------------ completions */

/* The names an option's value can be, space-separated: its list's, or for
 * --list the lists themselves. */
static void put_names(FILE *f, const option_def *d)
{
    int n = d->values ? d->values->count() : LIST_COUNT;
    for (int k = 0; k < n; k++) fprintf(f, "%s%s", k ? " " : "", d->values ? d->values->get(k) : LISTS[k]->name);
}

static void completions_bash(FILE *f)
{
    fputs("# blockclonia completion for bash: eval \"$(blockclonia --completions bash)\"\n"
          "_blockclonia() {\n"
          "    local cur=${COMP_WORDS[COMP_CWORD]} prev=${COMP_WORDS[COMP_CWORD-1]} words=\"\" pre=\"\"\n"
          "    case $prev in\n",
          f);
    for (int i = 0; i < OPT_COUNT; i++) {
        const option_def *d = &OPTS[i];
        if (!d->arg) continue;
        fprintf(f, "        --%s)", d->name);
        if (d->complete == C_FILE) fputs(" COMPREPLY=($(compgen -f -- \"$cur\")); return;;\n", f);
        else if (d->complete == C_DIR) fputs(" COMPREPLY=($(compgen -d -- \"$cur\")); return;;\n", f);
        else if (d->values || d->action == A_LIST) {
            fputs(" words=\"", f);
            put_names(f, d);
            fputs("\"", f);
            if (d->kind == OPT_LIST) fputs("; [[ $cur == *,* ]] && pre=${cur%,*},; compopt -o nospace 2>/dev/null", f);
            fputs(";;\n", f);
        } else {
            fputs(" return;;\n", f);
        }
    }
    fputs("        *) words=\"", f);
    for (int i = 0; i < OPT_COUNT; i++) fprintf(f, "%s--%s", i ? " " : "", OPTS[i].name);
    fputs("\";;\n"
          "    esac\n"
          "    COMPREPLY=($(compgen -P \"$pre\" -W \"$words\" -- \"${cur##*,}\"))\n"
          "}\n"
          "complete -F _blockclonia blockclonia\n",
          f);
}

static void completions_zsh(FILE *f)
{
    fputs("#compdef blockclonia\n"
          "# blockclonia completion for zsh: eval \"$(blockclonia --completions zsh)\"\n"
          "_blockclonia() {\n"
          "    _arguments -s \\\n",
          f);
    for (int i = 0; i < OPT_COUNT; i++) {
        const option_def *d = &OPTS[i];
        fprintf(f, "        '--%s[", d->name);
        for (const char *s = d->help; *s; s++) {
            /* Brackets end the description and a quote ends the word. */
            if (*s == '[' || *s == ']' || *s == '\'') continue;
            fputc(*s, f);
        }
        fputs("]", f);
        if (d->arg) {
            fprintf(f, ":%s:", d->arg);
            if (d->complete == C_FILE) fputs("_files", f);
            else if (d->complete == C_DIR) fputs("_files -/", f);
            else if (d->values || d->action == A_LIST) {
                fputs(d->kind == OPT_LIST ? "_sequence compadd - " : "(", f);
                put_names(f, d);
                if (d->kind != OPT_LIST) fputs(")", f);
            } else {
                fputs(" ", f);
            }
        }
        fputs("' \\\n", f);
    }
    fputs("        && return 0\n"
          "}\n"
          "compdef _blockclonia blockclonia\n",
          f);
}

static void completions_fish(FILE *f)
{
    fputs("# blockclonia completion for fish: blockclonia --completions fish | source\n"
          "complete -c blockclonia -f\n",
          f);
    for (int i = 0; i < OPT_COUNT; i++) {
        const option_def *d = &OPTS[i];
        fprintf(f, "complete -c blockclonia -l %s", d->name);
        if (d->arg) {
            if (d->complete == C_FILE || d->complete == C_DIR) fputs(" -rF", f);
            else if (d->values || d->action == A_LIST) {
                fputs(" -xa '", f);
                put_names(f, d);
                fputs("'", f);
            } else {
                fputs(" -x", f);
            }
        }
        fputs(" -d '", f);
        for (const char *s = d->help; *s; s++)
            if (*s != '\'') fputc(*s, f);
        fputs("'\n", f);
    }
}

/* ------------------------------------------------------------ parsing */

static const option_def *find_option(const char *name, size_t len)
{
    for (int i = 0; i < OPT_COUNT; i++)
        if (strlen(OPTS[i].name) == len && strncmp(OPTS[i].name, name, len) == 0) return &OPTS[i];
    return NULL;
}

static void unknown_option(const printer *p, const char *a, size_t len)
{
    const char *names[OPT_COUNT] = {0};
    char word[64] = {0};
    snprintf(word, sizeof word, "%.*s", (int)(len < 60 ? len : 60), a);
    for (int i = 0; i < OPT_COUNT; i++) names[i] = OPTS[i].name;
    const char *near = cli_nearest(word, names, (size_t)OPT_COUNT);
    if (near) error_line(p, "unknown option --%s; did you mean --%s?", word, near);
    else error_line(p, "unknown option --%s", word);
    hint_line(p, "blockclonia --help lists every option.");
}

/* Reports a name that isn't in l, with the nearest one that is. */
static void unknown_name(const printer *p, const option_def *d, const char *name)
{
    int n = d->values->count();
    const char *near = NULL;
    const char *names[ITEM_NAMES_MAX] = {0};
    if (n <= ITEM_NAMES_MAX) {
        for (int i = 0; i < n; i++) names[i] = d->values->get(i);
        near = cli_nearest(name, names, (size_t)n);
    }
    if (near) error_line(p, "--%s: no %s called '%s'; did you mean %s?", d->name, d->values->what, name, near);
    else error_line(p, "--%s: no %s called '%s'", d->name, d->values->what, name);
    char buf[256] = {0};
    const char *in = inline_names(d->values, buf, sizeof buf);
    if (in) hint_line(p, "It takes %s.", in);
    else hint_line(p, "blockclonia --list %s shows all %d.", d->values->name, n);
}

static int check_list(const printer *p, const option_def *d, const char *v)
{
    if (!*v) {
        error_line(p, "--%s needs at least one name", d->name);
        return 0;
    }
    char buf[256] = {0};
    snprintf(buf, sizeof buf, "%s", v);
    char *save = NULL;
    for (char *t = strtok_r(buf, ",", &save); t; t = strtok_r(NULL, ",", &save)) {
        char *colon = d->counted ? strchr(t, ':') : NULL;
        if (colon) {
            *colon = '\0';
            char *end = NULL;
            errno = 0;
            long long n = strtoll(colon + 1, &end, 10);
            if (errno || end == colon + 1 || *end || n < 1 || n > 64 * INV_SLOTS) {
                error_line(p, "--%s %s:%s: the count must be 1-%d", d->name, t, colon + 1, 64 * INV_SLOTS);
                return 0;
            }
        }
        int ok = d->values == &L_ITEMS ? options_item_find(t) != 0 : list_find(d->values, t) >= 0;
        if (!ok) {
            unknown_name(p, d, t);
            return 0;
        }
    }
    return 1;
}

/* Checks v and stores it; prints the error and returns 0 if it is bad. */
static int apply_value(options *o, const printer *p, const option_def *d, const char *v)
{
    switch (d->kind) {
    case OPT_INT:
    case OPT_U32: {
        char *end = NULL;
        errno = 0;
        long long n = strtoll(v, &end, 10);
        if (errno || end == v || *end || n < d->lo || n > d->hi) {
            if (d->hi == INT_MAX) error_line(p, "--%s %s: must be a whole number from %lld", d->name, v, d->lo);
            else error_line(p, "--%s %s: must be a whole number from %lld to %lld", d->name, v, d->lo, d->hi);
            return 0;
        }
        if (d->kind == OPT_INT) store_int(o, d->off, (int)n);
        else if (d->off != NO_FIELD) {
            uint32_t u = (uint32_t)n;
            memcpy((char *)o + d->off, &u, sizeof u);
        }
        break;
    }
    case OPT_STR:
        if ((long long)strlen(v) < d->lo || (long long)strlen(v) > d->hi) {
            error_line(p, "--%s: must be %lld-%lld characters long", d->name, d->lo, d->hi);
            return 0;
        }
        store_str(o, d->off, v);
        break;
    case OPT_CHOICE: {
        int k = list_find(d->values, v);
        if (k < 0) {
            unknown_name(p, d, v);
            return 0;
        }
        store_int(o, d->off, k + 1);
        break;
    }
    case OPT_LIST:
        if ((long long)strlen(v) > d->hi) {
            error_line(p, "--%s: the list is longer than %lld characters", d->name, d->hi);
            return 0;
        }
        if (!check_list(p, d, v)) return 0;
        store_str(o, d->off, v);
        break;
    case OPT_FUNC:
        if (!d->parse(o, v)) {
            error_line(p, "--%s %s: expected %s", d->name, v, d->want);
            return 0;
        }
        break;
    case OPT_FLAG:
    case OPT_ACTION: break;
    }
    if (d->after) d->after(o, v);
    return 1;
}

static options_result run_action(const printer *p, const option_def *d, const char *v)
{
    switch (d->action) {
    case A_HELP: print_help(p); break;
    case A_VERSION: print_version(p); break;
    case A_LIST:
        if (!v) {
            print_list_overview(p);
            break;
        }
        for (int i = 0; i < LIST_COUNT; i++)
            if (strcmp(v, LISTS[i]->name) == 0) {
                print_list(p, LISTS[i]);
                return OPTIONS_DONE;
            }
        {
            const char *names[LIST_COUNT] = {0};
            for (int i = 0; i < LIST_COUNT; i++) names[i] = LISTS[i]->name;
            const char *near = cli_nearest(v, names, (size_t)LIST_COUNT);
            if (near) error_line(p, "--list: no list called '%s'; did you mean %s?", v, near);
            else error_line(p, "--list: no list called '%s'", v);
            hint_line(p, "blockclonia --list shows the lists there are.");
        }
        return OPTIONS_BAD;
    case A_COMPLETIONS:
        if (!v || list_find(&L_SHELLS, v) < 0) {
            if (v) unknown_name(p, d, v);
            else error_line(p, "--completions needs a shell: bash, zsh or fish");
            return OPTIONS_BAD;
        }
        if (strcmp(v, "bash") == 0) completions_bash(p->io->out);
        else if (strcmp(v, "zsh") == 0) completions_zsh(p->io->out);
        else completions_fish(p->io->out);
        break;
    case A_NONE: break;
    }
    return OPTIONS_DONE;
}

void options_io_default(options_io *io, const char *world, const char *config)
{
    memset(io, 0, sizeof *io);
    io->out = stdout;
    io->err = stderr;
    io->out_tty = cli_isatty(stdout);
    io->err_tty = cli_isatty(stderr);
    io->width = cli_term_width(stdout);
    cli_env_read(&io->env);
    io->world = world;
    io->config = config;
}

/* --color has to be known before anything is printed, wherever it is. */
static cli_color_mode color_prepass(int argc, char **argv)
{
    cli_color_mode m = CLI_COLOR_AUTO;
    for (int i = 1; i < argc; i++) {
        const char *v = NULL;
        if (!argv[i]) continue;
        if (strcmp(argv[i], "--color") == 0 && i + 1 < argc) v = argv[i + 1];
        else if (strncmp(argv[i], "--color=", 8) == 0) v = argv[i] + 8;
        int k = v ? list_find(&L_COLORS, v) : -1;
        if (k >= 0) m = (cli_color_mode)k;
    }
    return m;
}

options_result options_parse(options *o, int argc, char **argv, const options_io *io)
{
    memset(o, 0, sizeof *o);
    o->radius = 8;
    o->width = 1280;
    o->height = 720;
    o->vsync = 1;
    o->gpu = -1;
    o->threads = -1;
    o->world_dir = io->world;
    o->config = io->config;

    cli_color_mode cm = color_prepass(argc, argv);
    printer p = {io, cli_palette_get(cli_color_decide(cm, io->out_tty, &io->env)),
                 cli_palette_get(cli_color_decide(cm, io->err_tty, &io->env))};
    o->log_color = cli_color_decide(cm, io->err_tty, &io->env);

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-h") == 0) {
            print_help(&p);
            return OPTIONS_DONE;
        }
        if (strncmp(a, "--", 2) != 0 || !a[2]) {
            if (a[0] == '-' && a[1] && a[1] != '-' && find_option(a + 1, strlen(a + 1)))
                error_line(&p, "unknown option %s; did you mean -%s?", a, a);
            else error_line(&p, "unexpected argument '%s'; every option starts with --", a);
            hint_line(&p, "blockclonia --help lists every option.");
            return OPTIONS_BAD;
        }
        const char *name = a + 2;
        const char *eq = strchr(name, '=');
        size_t len = eq ? (size_t)(eq - name) : strlen(name);
        const option_def *d = find_option(name, len);
        if (!d) {
            unknown_option(&p, name, len);
            return OPTIONS_BAD;
        }
        const char *v = eq ? eq + 1 : NULL;
        if (!d->arg) {
            if (v) {
                error_line(&p, "--%s takes no value", d->name);
                return OPTIONS_BAD;
            }
            if (d->kind == OPT_ACTION) return run_action(&p, d, NULL);
            store_int(o, d->off, 1);
            if (d->after) d->after(o, NULL);
            continue;
        }
        /* The next word is the value unless it is another option; a leading
         * single dash is allowed for negative numbers (--spawn -40,12). */
        if (!v && i + 1 < argc && strncmp(argv[i + 1], "--", 2) != 0) v = argv[++i];
        if (d->kind == OPT_ACTION) return run_action(&p, d, v);
        if (!v) {
            error_line(&p, "--%s needs a value: --%s %s", d->name, d->name, d->arg);
            if (d->values) {
                char buf[256] = {0};
                const char *in = inline_names(d->values, buf, sizeof buf);
                if (in) hint_line(&p, "It takes %s.", in);
                else hint_line(&p, "blockclonia --list %s shows all %d.", d->values->name, d->values->count());
            }
            return OPTIONS_BAD;
        }
        if (!apply_value(o, &p, d, v)) return OPTIONS_BAD;
    }
    return OPTIONS_RUN;
}
