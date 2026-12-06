/* The command line (options.c) and its helpers (cli.c): every option in the
 * table parses its example, bad values fail with a message naming what is
 * allowed, typos get the nearest name, and help, --list and the completion
 * scripts all cover the whole table. */
#include "camera.h"
#include "cli.h"
#include "gamemode.h"
#include "health.h"
#include "log.h"
#include "mob.h"
#include "options.h"
#include "test_util.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MAX_ARGS 32

static struct {
    options o;
    options_result r;
    char out[1 << 17];
    char err[1 << 13];
} g_run;

static FILE *tmp_file(void)
{
    FILE *f = tmpfile();
    if (!f) {
        perror("tmpfile");
        abort();
    }
    return f;
}

static void slurp(FILE *f, char *buf, size_t cap)
{
    buf[0] = '\0';
    if (fflush(f) == 0 && fseek(f, 0, SEEK_SET) == 0) {
        size_t n = fread(buf, 1, cap - 1, f);
        buf[n] = '\0';
    }
    (void)fclose(f);
}

/* Parses the NULL-terminated words after the program name with output to
 * temporary files, as if stdout and stderr were (or were not) terminals. */
static options_result run_n(int tty, const cli_env *env, const char *const *words, size_t max)
{
    static char store[MAX_ARGS][512];
    char *argv[MAX_ARGS] = {0};
    int argc = 0;
    snprintf(store[argc], sizeof store[argc], "hemalith");
    argv[argc] = store[argc];
    argc++;
    for (; argc < MAX_ARGS && (size_t)(argc - 1) < max && words[argc - 1]; argc++) {
        snprintf(store[argc], sizeof store[argc], "%s", words[argc - 1]);
        argv[argc] = store[argc];
    }
    options_io io = {0};
    io.out = tmp_file();
    io.err = tmp_file();
    io.out_tty = io.err_tty = tty;
    io.width = 80;
    if (env) io.env = *env;
    io.world = "/home/x/.local/share/hemalith/worlds/world";
    io.config = "/home/x/.config/hemalith/hemalith.cfg";
    g_run.r = options_parse(&g_run.o, argc, argv, &io);
    slurp(io.out, g_run.out, sizeof g_run.out);
    slurp(io.err, g_run.err, sizeof g_run.err);
    return g_run.r;
}

static options_result run_tty(int tty, const cli_env *env, const char *const *words)
{
    return run_n(tty, env, words, MAX_ARGS);
}

#define RUN(...) run_tty(0, NULL, (const char *const[]){__VA_ARGS__, NULL})
#define HAS(buf, s) (strstr((buf), (s)) != NULL)

static void test_color_decide(void)
{
    cli_env none = {0};
    CHECK(cli_color_decide(CLI_COLOR_AUTO, 1, &none) == 1);
    CHECK(cli_color_decide(CLI_COLOR_AUTO, 0, &none) == 0);
    CHECK(cli_color_decide(CLI_COLOR_ALWAYS, 0, &none) == 1);
    CHECK(cli_color_decide(CLI_COLOR_NEVER, 1, &none) == 0);
    cli_env no = {.no_color = ""}; /* present, even empty, means off */
    CHECK(cli_color_decide(CLI_COLOR_AUTO, 1, &no) == 0);
    CHECK(cli_color_decide(CLI_COLOR_ALWAYS, 1, &no) == 1); /* the flag wins */
    cli_env force = {.clicolor_force = "1"};
    CHECK(cli_color_decide(CLI_COLOR_AUTO, 0, &force) == 1);
    cli_env force0 = {.clicolor_force = "0", .force_color = "false"};
    CHECK(cli_color_decide(CLI_COLOR_AUTO, 0, &force0) == 0);
    cli_env fc = {.force_color = "3"};
    CHECK(cli_color_decide(CLI_COLOR_AUTO, 0, &fc) == 1);
    cli_env dumb = {.term = "dumb"};
    CHECK(cli_color_decide(CLI_COLOR_AUTO, 1, &dumb) == 0);
    cli_env xterm = {.term = "xterm-256color"};
    CHECK(cli_color_decide(CLI_COLOR_AUTO, 1, &xterm) == 1);

    const cli_palette *off = cli_palette_get(0), *on = cli_palette_get(1);
    CHECK(!*off->bold && !*off->red && !*off->reset && !*off->cyan);
    CHECK(on->bold[0] == '\033' && on->reset[0] == '\033');
}

static void test_edit_distance(void)
{
    CHECK(cli_edit_distance("kitten", "sitting") == 3);
    CHECK(cli_edit_distance("", "abc") == 3);
    CHECK(cli_edit_distance("seed", "seed") == 0);
    CHECK(cli_edit_distance("sed", "seed") == 1);
    char longer[80] = {0};
    memset(longer, 'a', 70);
    CHECK(cli_edit_distance(longer, "a") == 255);

    static const char *const NAMES[] = {"seed", "screen", "screenshot", "size", NULL, "radius"};
    CHECK(strcmp(cli_nearest("sed", NAMES, 6), "seed") == 0);
    CHECK(strcmp(cli_nearest("raduis", NAMES, 6), "radius") == 0);
    CHECK(strcmp(cli_nearest("scr", NAMES, 6), "screen") == 0);
    CHECK(cli_nearest("zzzzzz", NAMES, 6) == NULL);
    CHECK(cli_nearest("seed", NAMES, 0) == NULL);
}

static void test_wrap(void)
{
    FILE *f = tmp_file();
    cli_wrap(f, "one two three four five six seven eight nine ten", 4, 4, 20);
    fputc('\n', f);
    cli_wrap(f, "short averyveryverylongwordindeed end", 0, 2, 12);
    fputc('\n', f);
    cli_wrap(f, "forced\nbreak", 0, 3, 80);
    char buf[512] = {0};
    slurp(f, buf, sizeof buf);
    /* Every line fits, except one made of a single word too long to. */
    int col = 0, worst = 0;
    for (const char *s = buf; *s; s++) {
        col = *s == '\n' ? 0 : col + 1;
        if (col > worst && !HAS(buf, "averyvery")) worst = col;
    }
    CHECK(HAS(buf, "one two three\n    four five six\n"));
    CHECK(HAS(buf, "short\n  averyveryverylongwordindeed\n  end"));
    CHECK(HAS(buf, "forced\n   break"));
    CHECK(worst <= 20);
}

static void test_defaults(void)
{
    const char *const none[] = {NULL};
    CHECK(run_tty(0, NULL, none) == OPTIONS_RUN);
    const options *o = &g_run.o;
    CHECK(o->radius == 8 && o->width == 1280 && o->height == 720 && o->vsync == 1);
    CHECK(o->gpu == -1 && o->threads == -1 && !o->have_seed && !o->play);
    CHECK(strcmp(o->world_dir, "/home/x/.local/share/hemalith/worlds/world") == 0);
    CHECK(strcmp(o->config, "/home/x/.config/hemalith/hemalith.cfg") == 0);
    CHECK(!g_run.out[0] && !g_run.err[0]);
}

/* Every option in the table, given its example, starts the game; their
 * names are unique and look like options. */
static void test_every_option(void)
{
    int n = options_count();
    CHECK(n > 30);
    for (int i = 0; i < n; i++) {
        char name[40] = {0};
        snprintf(name, sizeof name, "%s", options_name(i));
        CHECK(name[0] == '-' && name[1] == '-' && islower((unsigned char)name[2]));
        for (int j = 0; j < i; j++) CHECK(strcmp(name, options_name(j)) != 0);
        const char *ex = options_example(i);
        if (!strcmp(name, "--list") || !strcmp(name, "--completions")) continue; /* they print and stop */
        options_result r = ex ? RUN(name, ex) : RUN(name);
        if (!strcmp(name, "--help") || !strcmp(name, "--version")) CHECK(r == OPTIONS_DONE);
        else {
            CHECK(r == OPTIONS_RUN);
            if (r != OPTIONS_RUN) fprintf(stderr, "%s %s: %s\n", name, ex ? ex : "", g_run.err);
        }
    }
}

static void test_values_stored(void)
{
    CHECK(RUN("--seed", "4294967295", "--radius", "32", "--size", "1920x1080", "--time", "6") == OPTIONS_RUN);
    CHECK(g_run.o.seed == 4294967295u && g_run.o.have_seed);
    CHECK(g_run.o.radius == 32 && g_run.o.have_radius);
    CHECK(g_run.o.width == 1920 && g_run.o.height == 1080);
    CHECK(g_run.o.have_time && g_run.o.time_of_day == 0.25);

    CHECK(RUN("--seed=42", "--pool-mb=64", "--port", "27451") == OPTIONS_RUN);
    CHECK(g_run.o.seed == 42 && g_run.o.pool_mb == 64 && g_run.o.port == 27451);

    CHECK(RUN("--spawn", "-40,12", "--look", "90.5,-10") == OPTIONS_RUN);
    CHECK(g_run.o.have_spawn && g_run.o.spawn_x == -40 && g_run.o.spawn_z == 12);
    CHECK(g_run.o.have_look && g_run.o.look_yaw == 90.5f && g_run.o.look_pitch == -10.0f);

    CHECK(RUN("--no-save", "--no-vsync", "--play", "--debug") == OPTIONS_RUN);
    CHECK(g_run.o.world_dir == NULL && g_run.o.world_given);
    CHECK(g_run.o.vsync == 0 && g_run.o.no_vsync && g_run.o.play && g_run.o.debug && !g_run.o.muscles);
    CHECK(RUN("--play", "--muscles") == OPTIONS_RUN && g_run.o.muscles);

    CHECK(RUN("--world", "/tmp/w", "--screen", "settings", "--name", "Alice") == OPTIONS_RUN);
    CHECK(strcmp(g_run.o.world_dir, "/tmp/w") == 0 && g_run.o.world_given);
    CHECK(strcmp(g_run.o.screen, "settings") == 0 && strcmp(g_run.o.name, "Alice") == 0);

    for (int m = 0; m < MODE_COUNT; m++) {
        static const char *const NAMES[] = {"survival", "creative", "hardcore", "spectator"};
        CHECK(RUN("--mode", NAMES[m]) == OPTIONS_RUN && g_run.o.mode == m + 1);
    }
    static const char *const CAMS[] = {"first", "back", "front", "free"};
    for (int c = 0; c < 4; c++) {
        CHECK(RUN("--camera", CAMS[c]) == OPTIONS_RUN);
        CHECK(g_run.o.camera == camera_mode_parse(CAMS[c]) + 1);
    }
    {
        static const char *const POSES[] = {"stand", "crouch", "sit",   "back", "side",
                                            "front", "kneel",  "crawl", "prone"};
        static const int WANT[] = {OPTION_POSE_STAND, OPTION_POSE_CROUCH, OPTION_POSE_SIT,
                                   OPTION_POSE_BACK,  OPTION_POSE_SIDE,   OPTION_POSE_FRONT,
                                   OPTION_POSE_KNEEL, OPTION_POSE_CRAWL,  OPTION_POSE_PRONE};
        for (int k = 0; k < 9; k++) {
            CHECK(RUN("--pose", POSES[k]) == OPTIONS_RUN);
            CHECK(g_run.o.pose == WANT[k]);
        }
        CHECK(RUN("--play") == OPTIONS_RUN && g_run.o.pose == 0);
    }
    CHECK(RUN("--color", "never") == OPTIONS_RUN && g_run.o.color == CLI_COLOR_NEVER + 1);
}

static void test_bad_values(void)
{
    CHECK(RUN("--radius", "40") == OPTIONS_BAD);
    CHECK(HAS(g_run.err, "--radius 40: must be a whole number from 2 to 32"));
    CHECK(RUN("--radius", "8x") == OPTIONS_BAD);
    CHECK(RUN("--seed", "-1") == OPTIONS_BAD);
    CHECK(RUN("--frames", "0") == OPTIONS_BAD && HAS(g_run.err, "from 1"));
    CHECK(RUN("--size", "12") == OPTIONS_BAD && HAS(g_run.err, "expected WIDTHxHEIGHT"));
    CHECK(RUN("--look", "east") == OPTIONS_BAD && HAS(g_run.err, "two angles"));
    CHECK(RUN("--name", "") == OPTIONS_BAD);
    CHECK(RUN("--name", "a name far too long") == OPTIONS_BAD && HAS(g_run.err, "1-16 letters"));
    CHECK(RUN("--join", "") == OPTIONS_BAD && HAS(g_run.err, "characters"));
    CHECK(RUN("--mode", "creatve") == OPTIONS_BAD);
    CHECK(HAS(g_run.err, "no mode called 'creatve'; did you mean creative?"));
    CHECK(HAS(g_run.err, "survival, creative, hardcore, spectator"));
    CHECK(RUN("--screen", "nope") == OPTIONS_BAD && HAS(g_run.err, "It takes title, worlds"));
    CHECK(RUN("--play=yes") == OPTIONS_BAD && HAS(g_run.err, "--play takes no value"));
    CHECK(RUN("--seed") == OPTIONS_BAD && HAS(g_run.err, "--seed needs a value: --seed N"));
    /* An option after one that needs a value is not taken as its value. */
    CHECK(RUN("--give", "--play") == OPTIONS_BAD && HAS(g_run.err, "--give needs a value"));
    CHECK(HAS(g_run.err, "--list items"));
}

static void test_unknown_options(void)
{
    CHECK(RUN("--sed", "4") == OPTIONS_BAD);
    CHECK(HAS(g_run.err, "unknown option --sed; did you mean --seed?"));
    CHECK(HAS(g_run.err, "--help"));
    CHECK(RUN("--screenshoot=a.png") == OPTIONS_BAD && HAS(g_run.err, "did you mean --screenshot?"));
    CHECK(RUN("--wibble") == OPTIONS_BAD && !HAS(g_run.err, "did you mean"));
    CHECK(RUN("-seed", "1") == OPTIONS_BAD && HAS(g_run.err, "did you mean --seed?"));
    CHECK(RUN("world") == OPTIONS_BAD && HAS(g_run.err, "unexpected argument 'world'"));
    CHECK(RUN("--") == OPTIONS_BAD);
    CHECK(RUN("-h") == OPTIONS_DONE && HAS(g_run.out, "Usage:"));
}

static void test_give(void)
{
    CHECK(RUN("--give", "log:8,sand:4") == OPTIONS_RUN && strcmp(g_run.o.give, "log:8,sand:4") == 0);
    CHECK(RUN("--give", "Plant_Fibre,stick:2304") == OPTIONS_RUN);
    CHECK(RUN("--give", "stonee") == OPTIONS_BAD);
    CHECK(HAS(g_run.err, "--give: no item called 'stonee'; did you mean stone?"));
    CHECK(HAS(g_run.err, "hemalith --list items shows all"));
    CHECK(RUN("--give", "log:0") == OPTIONS_BAD && HAS(g_run.err, "the count must be 1-2304"));
    CHECK(RUN("--give", "log:2305") == OPTIONS_BAD);
    CHECK(RUN("--give", "log:x") == OPTIONS_BAD);
    CHECK(RUN("--give", "") == OPTIONS_BAD && HAS(g_run.err, "at least one name"));
    char longer[300] = {0};
    memset(longer, 'a', 280);
    CHECK(RUN("--give", longer) == OPTIONS_BAD && HAS(g_run.err, "longer than"));

    item_id fibre = options_item_find("plant_fibre");
    CHECK(fibre != 0);
    CHECK(options_item_find("Plant Fibre") == fibre && options_item_find("PLANT_FIBRE") == fibre);
    CHECK(options_item_find("plant") == 0 && options_item_find("plant_fibres") == 0 && options_item_find("") == 0);
}

/* --list prints names the parser accepts, one per line when piped, and
 * every name is unique and needs no quoting in a shell. */
static void test_list(void)
{
    static const char *const LISTS[] = {"items",   "injuries", "creatures", "npc-states", "gaits", "screens",
                                        "cameras", "poses",    "modes",     "colors",     "shells"};
    static const char *const OPT[] = {"--give",   "--hurt", "--mobs", "--npcs",  "--figures", "--screen",
                                      "--camera", "--pose", "--mode", "--color", NULL};
    static char names[1 << 15];
    for (size_t k = 0; k < sizeof LISTS / sizeof LISTS[0]; k++) {
        CHECK(RUN("--list", LISTS[k]) == OPTIONS_DONE);
        snprintf(names, sizeof names, "%s", g_run.out);
        int count = 0;
        char *save = NULL;
        for (char *t = strtok_r(names, "\n", &save); t; t = strtok_r(NULL, "\n", &save)) {
            count++;
            for (const char *c = t; *c; c++) CHECK(isalnum((unsigned char)*c) || *c == '_' || *c == '-');
            if (OPT[k]) {
                options_result r = RUN(OPT[k], t);
                CHECK(r == OPTIONS_RUN);
                if (r != OPTIONS_RUN) fprintf(stderr, "%s %s: %s", OPT[k], t, g_run.err);
            }
            /* Unique: the name appears once as a whole line. */
            char line[64] = {0};
            snprintf(line, sizeof line, "\n%s\n", t);
            static char again[1 << 15];
            CHECK(RUN("--list", LISTS[k]) == OPTIONS_DONE);
            snprintf(again, sizeof again, "\n%s", g_run.out);
            char *first = strstr(again, line);
            CHECK(first && !strstr(first + 1, line));
        }
        CHECK(count > 0);
    }
    CHECK(RUN("--list", "items") == OPTIONS_DONE && HAS(g_run.out, "\nlog\n") && HAS(g_run.out, "\nplant_fibre\n"));
    CHECK(RUN("--list", "injuries") == OPTIONS_DONE && HAS(g_run.out, "\nvest\ncpr\n"));

    CHECK(RUN("--list") == OPTIONS_DONE);
    for (size_t k = 0; k < sizeof LISTS / sizeof LISTS[0]; k++) CHECK(HAS(g_run.out, LISTS[k]));
    CHECK(RUN("--list", "itmes") == OPTIONS_BAD && HAS(g_run.err, "did you mean items?"));

    /* On a terminal: a count and columns. */
    cli_env none = {0};
    CHECK(run_tty(1, &none, (const char *const[]){"--list", "creatures", NULL}) == OPTIONS_DONE);
    CHECK(HAS(g_run.out, "2 creatures") && HAS(g_run.out, "boar") && HAS(g_run.out, "wolf"));
    CHECK(HAS(g_run.out, "  boar  wolf\n"));

    for (int k = 0; k < MOB_KINDS; k++) CHECK(mobs_kind_named(mobs_kind_name(k)) == k);
    CHECK(!strcmp(mobs_kind_name(-1), "") && !strcmp(mobs_kind_name(MOB_KINDS), ""));
    for (int k = 0; k < HEALTH_DEBUG_COUNT; k++) CHECK(RUN("--hurt", HEALTH_DEBUG_KINDS[k].name) == OPTIONS_RUN);
    CHECK(options_gait_find("run") == GAIT_RUN && options_gait_find("dead") == GAIT_DEAD);
    CHECK(options_gait_find("fly") == -1);
    CHECK(RUN("--figures", "walk,fly") == OPTIONS_BAD && HAS(g_run.err, "no gait called 'fly'"));
    CHECK(RUN("--mobs", "wolf,bore") == OPTIONS_BAD && HAS(g_run.err, "did you mean boar?"));
    CHECK(RUN("--hurt", "fractur") == OPTIONS_BAD && HAS(g_run.err, "did you mean fracture?"));
}

static void test_help(void)
{
    CHECK(RUN("--help") == OPTIONS_DONE);
    /* The game's name heads the page and its last line. */
    CHECK(strncmp(g_run.out, "hemalith ", 9) == 0 && HAS(g_run.out, ": a voxel sandbox with real physics"));
    CHECK(HAS(g_run.out, "the rest: hemalith --list\n"));
    for (int i = 0; i < options_count(); i++) {
        char want[48] = {0};
        snprintf(want, sizeof want, "  %s", options_name(i));
        CHECK(HAS(g_run.out, want));
    }
    static const char *const GROUPS[] = {"\nWorld\n",       "\nWindow and graphics\n", "\nPlaying and testing\n",
                                         "\nMultiplayer\n", "\nAutomation\n",          "\nInformation\n"};
    for (size_t k = 0; k < sizeof GROUPS / sizeof GROUPS[0]; k++) CHECK(HAS(g_run.out, GROUPS[k]));
    CHECK(HAS(g_run.out, "(default: 1280x720)"));
    CHECK(HAS(g_run.out, "/home/x/.config/hemalith/hemalith.cfg"));
    CHECK(HAS(g_run.out, "see --list items") && HAS(g_run.out, "e.g. log:8,sand:4"));
    CHECK(HAS(g_run.out, "2-32"));
    CHECK(!HAS(g_run.out, "\033[")); /* not a terminal */
    /* No line is wider than the terminal, except an unbreakable path. */
    int col = 0, worst = 0;
    for (const char *s = g_run.out; *s; s++) {
        col = *s == '\n' ? 0 : col + 1;
        if (col > worst) worst = col;
    }
    CHECK(worst <= 80);

    cli_env none = {0}, no = {.no_color = "1"};
    CHECK(run_tty(1, &none, (const char *const[]){"--help", NULL}) == OPTIONS_DONE && HAS(g_run.out, "\033[1m"));
    CHECK(run_tty(1, &no, (const char *const[]){"--help", NULL}) == OPTIONS_DONE && !HAS(g_run.out, "\033["));
    CHECK(run_tty(0, &none, (const char *const[]){"--color", "always", "--help", NULL}) == OPTIONS_DONE);
    CHECK(HAS(g_run.out, "\033["));
    CHECK(run_tty(1, &none, (const char *const[]){"--help", "--color=never", NULL}) == OPTIONS_DONE);
    CHECK(!HAS(g_run.out, "\033["));
    CHECK(run_tty(1, &none, (const char *const[]){"--sed", NULL}) == OPTIONS_BAD && HAS(g_run.err, "\033[31m"));
    CHECK(run_tty(1, &none, (const char *const[]){"--play", NULL}) == OPTIONS_RUN && g_run.o.log_color == 1);
    CHECK(run_tty(0, &none, (const char *const[]){"--play", NULL}) == OPTIONS_RUN && g_run.o.log_color == 0);

    CHECK(RUN("--version") == OPTIONS_DONE && HAS(g_run.out, "hemalith ") && HAS(g_run.out, "Vulkan 1.0"));
}

static void test_completions(void)
{
    static const char *const SHELL[] = {"bash", "zsh", "fish"};
    static const char *const MARK[] = {"complete -F _hemalith hemalith", "#compdef hemalith",
                                       "complete -c hemalith -l seed"};
    for (int s = 0; s < 3; s++) {
        CHECK(RUN("--completions", SHELL[s]) == OPTIONS_DONE && HAS(g_run.out, MARK[s]));
        for (int i = 0; i < options_count(); i++) {
            char want[48] = {0};
            snprintf(want, sizeof want, s == 2 ? "-l %s " : "%s", options_name(i) + (s == 2 ? 2 : 0));
            CHECK(HAS(g_run.out, want));
        }
        CHECK(HAS(g_run.out, "plant_fibre") && HAS(g_run.out, "fracture") && HAS(g_run.out, "spectator"));
    }
    CHECK(RUN("--completions", "tcsh") == OPTIONS_BAD && HAS(g_run.err, "no shell called 'tcsh'"));
    CHECK(RUN("--completions") == OPTIONS_BAD && HAS(g_run.err, "bash, zsh or fish"));
}

static void test_log_tag(void)
{
    log_set_color(0);
    CHECK(!strcmp(log_tag(LOG_WARN), "[warn] ") && !strcmp(log_tag(LOG_INFO), "[info] "));
    CHECK(!strcmp(log_tag(LOG_ERROR), "[error] ") && !strcmp(log_tag(LOG_FATAL), "[fatal] "));
    log_set_color(1);
    CHECK(HAS(log_tag(LOG_WARN), "[warn]") && HAS(log_tag(LOG_WARN), "\033[33m"));
    CHECK(HAS(log_tag(LOG_ERROR), "\033[1;31m[error]"));
    CHECK(!strcmp(log_tag(LOG_INFO), "[info] "));
    log_set_color(0);
}

/* One command line, what it should give, and a piece of the message when
 * it fails: every option at and past the edges of what it takes. */
typedef struct {
    const char *args[6]; /* NULL-terminated */
    options_result want;
    const char *msg;
} opt_case;

static const opt_case CASES[] = {
    /* World */
    {{"--seed", "0"}, OPTIONS_RUN, NULL},
    {{"--seed", "4294967295"}, OPTIONS_RUN, NULL},
    {{"--seed", "4294967296"}, OPTIONS_BAD, "--seed 4294967296: must be a whole number from 0 to 4294967295"},
    {{"--seed", "-1"}, OPTIONS_BAD, "from 0 to"},
    {{"--seed", "12ab"}, OPTIONS_BAD, "--seed 12ab"},
    {{"--seed", ""}, OPTIONS_BAD, "whole number"},
    {{"--seed", "99999999999999999999999"}, OPTIONS_BAD, "whole number"},
    {{"--world", "w"}, OPTIONS_RUN, NULL},
    {{"--world", ""}, OPTIONS_BAD, "--world: must be 1-199 characters long"},
    {{"--no-save"}, OPTIONS_RUN, NULL},
    {{"--no-save=1"}, OPTIONS_BAD, "--no-save takes no value"},
    {{"--config", "a.cfg"}, OPTIONS_RUN, NULL},
    {{"--config", ""}, OPTIONS_BAD, "--config: must be 1-399 characters long"},
    {{"--time", "0"}, OPTIONS_RUN, NULL},
    {{"--time", "23"}, OPTIONS_RUN, NULL},
    {{"--time", "24"}, OPTIONS_BAD, "--time 24: must be a whole number from 0 to 23"},
    {{"--time", "-1"}, OPTIONS_BAD, "from 0 to 23"},
    {{"--time", "noon"}, OPTIONS_BAD, "from 0 to 23"},
    {{"--mode", "survival"}, OPTIONS_RUN, NULL},
    {{"--mode", "spectator"}, OPTIONS_RUN, NULL},
    {{"--mode", "Creative"}, OPTIONS_BAD, "did you mean creative?"},
    {{"--mode", "god"}, OPTIONS_BAD, "--mode: no mode called 'god'"},
    {{"--spawn", "0,0"}, OPTIONS_RUN, NULL},
    {{"--spawn", "-40,12"}, OPTIONS_RUN, NULL},
    {{"--spawn", "1,2,3"}, OPTIONS_BAD, "--spawn 1,2,3: expected two whole numbers"},
    {{"--spawn", "1"}, OPTIONS_BAD, "expected two whole numbers"},
    {{"--spawn", "1.5,2"}, OPTIONS_BAD, "expected two whole numbers"},
    {{"--spawn", "1999999937,0"}, OPTIONS_BAD, "expected two whole numbers"}, /* WORLD_LIMIT - 63 */
    {{"--spawn", "-1999999936,0"}, OPTIONS_RUN, NULL},
    {{"--look", "0,0"}, OPTIONS_RUN, NULL},
    {{"--look", "-180,89.5"}, OPTIONS_RUN, NULL},
    {{"--look", "3600,-3600"}, OPTIONS_RUN, NULL},
    {{"--look", "3601,0"}, OPTIONS_BAD, "--look 3601,0: expected two angles"},
    {{"--look", "nan,0"}, OPTIONS_BAD, "expected two angles"},
    {{"--look", "90"}, OPTIONS_BAD, "expected two angles"},
    {{"--look", "90,x"}, OPTIONS_BAD, "expected two angles"},
    /* Window and graphics */
    {{"--size", "64x64"}, OPTIONS_RUN, NULL},
    {{"--size", "16384x16384"}, OPTIONS_RUN, NULL},
    {{"--size", "63x100"}, OPTIONS_BAD, "--size 63x100: expected WIDTHxHEIGHT, each 64-16384"},
    {{"--size", "100x16385"}, OPTIONS_BAD, "expected WIDTHxHEIGHT"},
    {{"--size", "1280*720"}, OPTIONS_BAD, "expected WIDTHxHEIGHT"},
    {{"--size", "1280x"}, OPTIONS_BAD, "expected WIDTHxHEIGHT"},
    {{"--radius", "2"}, OPTIONS_RUN, NULL},
    {{"--radius", "32"}, OPTIONS_RUN, NULL},
    {{"--radius", "1"}, OPTIONS_BAD, "--radius 1: must be a whole number from 2 to 32"},
    {{"--radius", "33"}, OPTIONS_BAD, "from 2 to 32"},
    {{"--no-vsync"}, OPTIONS_RUN, NULL},
    {{"--gpu", "0"}, OPTIONS_RUN, NULL},
    {{"--gpu", "64"}, OPTIONS_RUN, NULL},
    {{"--gpu", "65"}, OPTIONS_BAD, "--gpu 65: must be a whole number from 0 to 64"},
    {{"--gpu", "-1"}, OPTIONS_BAD, "from 0 to 64"},
    {{"--pool-mb", "1"}, OPTIONS_RUN, NULL},
    {{"--pool-mb", "512"}, OPTIONS_RUN, NULL},
    {{"--pool-mb", "0"}, OPTIONS_BAD, "--pool-mb 0: must be a whole number from 1 to 512"},
    {{"--pool-mb", "513"}, OPTIONS_BAD, "from 1 to 512"},
    {{"--threads", "0"}, OPTIONS_RUN, NULL},
    {{"--threads", "64"}, OPTIONS_RUN, NULL},
    {{"--threads", "65"}, OPTIONS_BAD, "--threads 65: must be a whole number from 0 to 64"},
    {{"--validate"}, OPTIONS_RUN, NULL},
    {{"--validate=yes"}, OPTIONS_BAD, "--validate takes no value"},
    {{"--no-sound"}, OPTIONS_RUN, NULL},
    /* Playing and testing */
    {{"--play"}, OPTIONS_RUN, NULL},
    {{"--screen", "title"}, OPTIONS_RUN, NULL},
    {{"--screen", "debug-health"}, OPTIONS_RUN, NULL},
    {{"--screen", "game"}, OPTIONS_RUN, NULL},
    {{"--screen", "setings"}, OPTIONS_BAD, "--screen: no screen called 'setings'; did you mean settings?"},
    {{"--screen", "Settings"}, OPTIONS_BAD, "did you mean settings?"},
    {{"--debug"}, OPTIONS_RUN, NULL},
    {{"--camera", "first"}, OPTIONS_RUN, NULL},
    {{"--camera", "free"}, OPTIONS_RUN, NULL},
    {{"--camera", "third"}, OPTIONS_BAD, "--camera: no camera called 'third'"},
    {{"--camera", "fron"}, OPTIONS_BAD, "did you mean front?"},
    {{"--pose", "sit"}, OPTIONS_RUN, NULL},
    {{"--pose", "lie"}, OPTIONS_BAD, "--pose: no pose called 'lie'"},
    {{"--pose", "sti"}, OPTIONS_BAD, "did you mean sit?"},
    {{"--give", "log"}, OPTIONS_RUN, NULL},
    {{"--give", "log:1"}, OPTIONS_RUN, NULL},
    {{"--give", "LOG:64"}, OPTIONS_RUN, NULL},
    {{"--give", "log,log,log"}, OPTIONS_RUN, NULL},
    {{"--give", "log:-1"}, OPTIONS_BAD, "--give log:-1: the count must be 1-2304"},
    {{"--give", "log:"}, OPTIONS_BAD, "the count must be"},
    {{"--give", "log:1:2"}, OPTIONS_BAD, "the count must be"},
    {{"--give", "logs"}, OPTIONS_BAD, "no item called 'logs'; did you mean log?"},
    {{"--give", "log,,sand"}, OPTIONS_RUN, NULL}, /* empty names are skipped, as before */
    {{"--give", ","}, OPTIONS_RUN, NULL},
    {{"--give", "log,zzzzzzzzzzzz"}, OPTIONS_BAD, "no item called 'zzzzzzzzzzzz'"},
    {{"--mobs", "wolf"}, OPTIONS_RUN, NULL},
    {{"--mobs", "boar,wolf,boar"}, OPTIONS_RUN, NULL},
    {{"--mobs", "WOLF"}, OPTIONS_BAD, "did you mean wolf?"},
    {{"--mobs", "wolf:2"}, OPTIONS_BAD, "no creature called 'wolf:2'"}, /* no counts here */
    {{"--mobs", "dragon"}, OPTIONS_BAD, "--mobs: no creature called 'dragon'"},
    {{"--npcs", "well"}, OPTIONS_RUN, NULL},
    {{"--npcs", "well,vfib,cpr,bleed"}, OPTIONS_RUN, NULL},
    {{"--npcs", "vfb"}, OPTIONS_BAD, "did you mean vfib?"},
    {{"--npcs", "wolf"}, OPTIONS_BAD, "--npcs: no NPC state called 'wolf'"},
    {{"--figures", "stand,walk,jog,run,sneak,crouch,dead"}, OPTIONS_RUN, NULL},
    {{"--figures", "swim"}, OPTIONS_BAD, "It takes stand, walk, jog, run, sneak, crouch, dead."},
    {{"--hurt", "vest"}, OPTIONS_RUN, NULL},
    {{"--hurt", "bleed,fracture,vest"}, OPTIONS_RUN, NULL},
    {{"--hurt", "vest,cpr"}, OPTIONS_RUN, NULL},
    {{"--hurt", "bleeding"}, OPTIONS_BAD, "--hurt: no injury called 'bleeding'"},
    {{"--hurt", "bleeding"}, OPTIONS_BAD, "hemalith --list injuries shows all"},
    {{"--health-panel"}, OPTIONS_RUN, NULL},
    {{"--demo"}, OPTIONS_RUN, NULL},
    /* Multiplayer */
    {{"--host"}, OPTIONS_RUN, NULL},
    {{"--join", "10.0.0.1:27450"}, OPTIONS_RUN, NULL},
    {{"--join", "example.org"}, OPTIONS_RUN, NULL},
    {{"--port", "1"}, OPTIONS_RUN, NULL},
    {{"--port", "65535"}, OPTIONS_RUN, NULL},
    {{"--port", "0"}, OPTIONS_BAD, "--port 0: must be a whole number from 1 to 65535"},
    {{"--port", "65536"}, OPTIONS_BAD, "from 1 to 65535"},
    {{"--client-server"}, OPTIONS_RUN, NULL},
    {{"--name", "Bob"}, OPTIONS_RUN, NULL},
    {{"--name", "a.b-c_d e"}, OPTIONS_RUN, NULL},
    {{"--name", "0123456789abcdef"}, OPTIONS_RUN, NULL},
    {{"--name", "0123456789abcdefg"}, OPTIONS_BAD, "--name 0123456789abcdefg: expected 1-16 letters"},
    {{"--name", "<script>"}, OPTIONS_BAD, "expected 1-16 letters"},
    /* Automation */
    {{"--frames", "1"}, OPTIONS_RUN, NULL},
    {{"--frames", "2147483647"}, OPTIONS_RUN, NULL},
    {{"--frames", "2147483648"}, OPTIONS_BAD, "--frames 2147483648: must be a whole number from 1"},
    {{"--screenshot", "out.png"}, OPTIONS_RUN, NULL},
    {{"--screenshot", ""}, OPTIONS_BAD, "--screenshot: must be 1-399 characters long"},
    {{"--sound-render", "build/s1"}, OPTIONS_RUN, NULL},
    {{"--sound-render", ""}, OPTIONS_BAD, "--sound-render: must be 1-899 characters long"},
    {{"--bench"}, OPTIONS_RUN, NULL},
    {{"--mem-stats"}, OPTIONS_RUN, NULL},
    /* Information */
    {{"--help"}, OPTIONS_DONE, NULL},
    {{"--help=me"}, OPTIONS_BAD, "--help takes no value"},
    {{"--version"}, OPTIONS_DONE, NULL},
    {{"--list"}, OPTIONS_DONE, NULL},
    {{"--list", "modes"}, OPTIONS_DONE, NULL},
    {{"--list=modes"}, OPTIONS_DONE, NULL},
    {{"--list", "mods"}, OPTIONS_BAD, "did you mean modes?"},
    {{"--list", "xyzzy"}, OPTIONS_BAD, "--list: no list called 'xyzzy'"},
    {{"--completions", "zsh"}, OPTIONS_DONE, NULL},
    {{"--completions=fish"}, OPTIONS_DONE, NULL},
    {{"--completions", "bsh"}, OPTIONS_BAD, "did you mean bash?"},
    {{"--color", "auto"}, OPTIONS_RUN, NULL},
    {{"--color", "always"}, OPTIONS_RUN, NULL},
    {{"--color", "yes"}, OPTIONS_BAD, "--color: no colour setting called 'yes'"},
    /* Order and mixing */
    {{"--play", "--seed", "5", "--radius", "4"}, OPTIONS_RUN, NULL},
    {{"--seed", "5", "--seed", "6"}, OPTIONS_RUN, NULL}, /* the last one wins */
    {{"--play", "--bogus", "--help"}, OPTIONS_BAD, "unknown option --bogus"},
    {{"--help", "--bogus"}, OPTIONS_DONE, NULL}, /* help stops at once */
    {{"--radius", "--play"}, OPTIONS_BAD, "--radius needs a value: --radius N"},
    {{"--radius=", "4"}, OPTIONS_BAD, "--radius : must be a whole number"},
    {{"--=4"}, OPTIONS_BAD, "unknown option --"},
    {{"-"}, OPTIONS_BAD, "unexpected argument '-'"},
    {{"-x"}, OPTIONS_BAD, "unexpected argument '-x'"},
    {{"-play"}, OPTIONS_BAD, "unknown option -play; did you mean --play?"},
    {{"play"}, OPTIONS_BAD, "every option starts with --"},
};

static void test_cases(void)
{
    for (size_t i = 0; i < sizeof CASES / sizeof CASES[0]; i++) {
        const opt_case *c = &CASES[i];
        options_result r = run_n(0, NULL, c->args, sizeof c->args / sizeof c->args[0]);
        CHECK(r == c->want);
        if (c->msg) CHECK(HAS(g_run.err, c->msg));
        if (r != c->want || (c->msg && !HAS(g_run.err, c->msg)))
            fprintf(stderr, "case %zu (%s %s): got %d, '%s'\n", i, c->args[0], c->args[1] ? c->args[1] : "", (int)r,
                    g_run.err);
        /* Only failures write to stderr, and they never start the game. */
        CHECK((r == OPTIONS_BAD) == (g_run.err[0] != '\0'));
    }
}

/* What the options store, read back field by field. */
static void test_stored_fields(void)
{
    CHECK(RUN("--seed", "5", "--seed", "6") == OPTIONS_RUN && g_run.o.seed == 6);
    CHECK(RUN("--gpu", "3", "--threads", "0", "--frames", "9") == OPTIONS_RUN);
    CHECK(g_run.o.gpu == 3 && g_run.o.threads == 0 && g_run.o.frames == 9);
    CHECK(RUN("--validate", "--no-sound", "--bench", "--mem-stats") == OPTIONS_RUN);
    CHECK(g_run.o.validate && g_run.o.no_sound && g_run.o.bench && g_run.o.mem_stats);
    CHECK(RUN("--sound-render", "out") == OPTIONS_RUN && !strcmp(g_run.o.sound_render, "out"));
    CHECK(RUN("--health-panel", "--demo", "--host", "--client-server") == OPTIONS_RUN);
    CHECK(g_run.o.open_panel && g_run.o.demo && g_run.o.host && g_run.o.client_server);
    CHECK(RUN("--config", "c.cfg", "--screenshot", "s.png", "--join", "h:1") == OPTIONS_RUN);
    CHECK(!strcmp(g_run.o.config, "c.cfg") && !strcmp(g_run.o.screenshot, "s.png") && !strcmp(g_run.o.join, "h:1"));
    CHECK(RUN("--mobs", "wolf", "--figures", "run", "--hurt", "vest") == OPTIONS_RUN);
    CHECK(!strcmp(g_run.o.mobs, "wolf") && !strcmp(g_run.o.figures, "run") && !strcmp(g_run.o.hurt, "vest"));
    CHECK(RUN("--time", "0") == OPTIONS_RUN && g_run.o.have_time && g_run.o.time_of_day == 0.0);
    CHECK(RUN("--time", "18") == OPTIONS_RUN && g_run.o.time_of_day == 0.75);
    /* A rejected value leaves no half-set state behind in what is returned. */
    CHECK(RUN("--size", "100x1") == OPTIONS_BAD && g_run.o.width == 1280 && g_run.o.height == 720);
    CHECK(RUN("--spawn", "5,x") == OPTIONS_BAD && !g_run.o.have_spawn);
    CHECK(RUN("--look", "5,x") == OPTIONS_BAD && !g_run.o.have_look);
    /* A world given after --no-save is played; --no-save after it wins. */
    CHECK(RUN("--no-save", "--world", "w") == OPTIONS_RUN && !strcmp(g_run.o.world_dir, "w"));
    CHECK(RUN("--world", "w", "--no-save") == OPTIONS_RUN && g_run.o.world_dir == NULL);
}

/* Every item --list prints is found again by options_item_find, in any
 * case and with spaces, and no two items share a name. */
static void test_item_names(void)
{
    CHECK(RUN("--list", "items") == OPTIONS_DONE);
    static char names[1 << 15];
    snprintf(names, sizeof names, "%s", g_run.out);
    int n = 0;
    item_id seen[1024] = {0};
    char *save = NULL;
    for (const char *t = strtok_r(names, "\n", &save); t && n < 1024; t = strtok_r(NULL, "\n", &save)) {
        item_id id = options_item_find(t);
        CHECK(id != 0 && item_valid(id));
        for (int k = 0; k < n; k++) CHECK(seen[k] != id);
        seen[n++] = id;
        char other[64] = {0};
        for (size_t k = 0; t[k] && k + 1 < sizeof other; k++)
            other[k] = (char)(t[k] == '_' ? ' ' : toupper((unsigned char)t[k]));
        CHECK(options_item_find(other) == id);
    }
    /* Every item the game can hold has a name here. */
    int valid = 0;
    for (item_id id = 1; id < ITEM_END; id++) valid += item_valid(id);
    CHECK(n == valid);
}

/* The help fits any terminal width and lists every option at each. */
static void test_help_widths(void)
{
    static const int WIDTHS[] = {40, 60, 80, 100, 132, 200};
    for (size_t w = 0; w < sizeof WIDTHS / sizeof WIDTHS[0]; w++) {
        options_io io = {0};
        io.out = tmp_file();
        io.err = tmp_file();
        io.width = WIDTHS[w];
        io.world = "/w";
        io.config = "/c";
        char a0[] = "hemalith", a1[] = "--help";
        char *argv[] = {a0, a1, NULL};
        CHECK(options_parse(&g_run.o, 2, argv, &io) == OPTIONS_DONE);
        slurp(io.out, g_run.out, sizeof g_run.out);
        slurp(io.err, g_run.err, sizeof g_run.err);
        /* Lines may pass the width only by an unbreakable word, which the
         * help has none of longer than its description column allows. */
        int col = 0, worst = 0;
        for (const char *s = g_run.out; *s; s++) {
            col = *s == '\n' ? 0 : col + 1;
            if (col > worst) worst = col;
        }
        CHECK(worst <= (WIDTHS[w] < 80 ? 80 : WIDTHS[w]));
        for (int i = 0; i < options_count(); i++) CHECK(HAS(g_run.out, options_name(i)));
        CHECK(!g_run.err[0]);
    }
}

/* The log keeps the caller's errno across its coloured tag, so a message
 * built with strerror(errno) reports the right error. */
static void test_log_errno(void)
{
    FILE *f = tmp_file();
    (void)fflush(stderr);
    int saved = dup(fileno(stderr));
    CHECK(saved >= 0 && dup2(fileno(f), fileno(stderr)) >= 0);
    log_set_color(1);
    errno = ENOENT;
    log_warn("open: %s", strerror(errno));
    CHECK(errno == ENOENT);
    log_set_color(0);
    (void)fflush(stderr);
    if (saved >= 0) {
        (void)dup2(saved, fileno(stderr));
        (void)close(saved);
    }
    char buf[256] = {0};
    slurp(f, buf, sizeof buf);
    char want[128] = {0};
    snprintf(want, sizeof want, "[warn]\033[0m open: %s\n", strerror(ENOENT));
    CHECK(HAS(buf, want));
}

/* Whole lines of --help at 80 columns, so a change to its layout or
 * wording is a deliberate one. Lines that count items are left out: they
 * change whenever an item is added. */
static const char *const HELP_LINES[] = {
    "Usage: hemalith [OPTION]...\n",
    "       hemalith --play --seed 1337 --give log:8,stone:32\n",
    "\nWorld\n",
    "  --seed N                world seed (default: random, or the saved world's)\n",
    "  --world DIR             save directory (default:\n"
    "                          /home/x/.local/share/hemalith/worlds/world)\n",
    "  --no-save               do not load or save the world\n",
    "  --time HH               start at this hour of the day, 0-23\n",
    "  --mode NAME             play this session in this mode; the world keeps its\n"
    "                          own; one of survival, creative, hardcore, spectator\n",
    "  --spawn X,Z             spawn position in blocks (default: the nearest dry\n"
    "                          land)\n",
    "  --look YAW,PITCH        initial view angles in degrees\n",
    "\nWindow and graphics\n",
    "  --size WxH              window size in pixels (default: 1280x720)\n",
    "  --no-vsync              uncapped frame rate\n",
    "  --gpu N                 Vulkan device index, 0-64 (default: the GPU setting,\n"
    "                          else the fastest)\n",
    "  --pool-mb N             smallest GPU vertex pool in MB (it grows and shrinks),\n"
    "                          1-512 (default: from the render distance)\n",
    "  --validate              turn on the Vulkan validation layers\n",
    "\nPlaying and testing\n",
    "  --play                  skip the menus and play the default world (or --world)\n",
    "  --debug                 start with the F3 overlay on\n",
    "  --camera NAME           start in this view (free: the debug camera); one of\n"
    "                          first, back, front, free (default: first)\n",
    "  --pose NAME             start in this posture (crouch: held until the end;\n"
    "                          back, side, front: lying; crawl: on hands and knees);\n"
    "                          one of stand, crouch, sit, back, side, front, kneel,\n"
    "                          crawl, prone (default: stand)\n",
    "  --mobs LIST             stand these creatures 4 m in front of you; any of\n"
    "                          boar, wolf; e.g. wolf,boar\n",
    "  --figures LIST          stand players' figures 4 m in front of you, moving on\n"
    "                          the spot; any of stand, walk, jog, run, sneak, crouch,\n"
    "                          dead; e.g. walk,run\n",
    "  --health-panel          start with the health panel (H) open\n",
    "\nMultiplayer\n",
    "  --join ADDR[:PORT]      play in the world another player hosts\n",
    "  --port N                UDP port to host on, 1-65535 (default: 27450)\n",
    "  --name NAME             the name other players see: 1-16 letters, digits,\n"
    "                          spaces, -, _ or .\n",
    "\nAutomation\n",
    "  --frames N              quit after N frames\n",
    "  --screenshot FILE       write a PNG of the last frame\n",
    "\nInformation\n",
    "  --help                  show this help (also -h)\n",
    "  --color WHEN            colour the help, errors and log; auto: on a terminal,\n"
    "                          unless NO_COLOR is set; one of auto, always, never\n"
    "                          (default: auto)\n",
    "\nEnvironment\n",
    "  HM_VK_API=1.2           cap the Vulkan version the renderer asks for (1.0-1.4)\n",
    "  NO_COLOR                no colour unless --color always\n",
    "Valid names for --give, --hurt, --screen and the rest: hemalith --list\n",
};

static void test_help_lines(void)
{
    CHECK(RUN("--help") == OPTIONS_DONE);
    for (size_t i = 0; i < sizeof HELP_LINES / sizeof HELP_LINES[0]; i++) {
        CHECK(HAS(g_run.out, HELP_LINES[i]));
        if (!HAS(g_run.out, HELP_LINES[i])) fprintf(stderr, "help lacks: %s", HELP_LINES[i]);
    }
    /* The counted lines, with today's counts. */
    char want[160] = {0};
    CHECK(RUN("--list", "injuries") == OPTIONS_DONE);
    int injuries = 0;
    for (const char *s = g_run.out; *s; s++) injuries += *s == '\n';
    CHECK(injuries == HEALTH_DEBUG_COUNT + 2);
    CHECK(RUN("--help") == OPTIONS_DONE);
    snprintf(want, sizeof want,
             "(vest, cpr: put the defibrillator vest\n%26sor the compressor on); %d names, see --list injuries", "",
             injuries);
    CHECK(HAS(g_run.out, want));
}

/* Whole error messages, as a player sees them. */
typedef struct {
    const char *args[3];
    const char *err;
} err_case;

static const err_case ERRORS[] = {
    {{"--sed", "1"}, "error: unknown option --sed; did you mean --seed?\nhemalith --help lists every option.\n"},
    {{"--zzzzzz"}, "error: unknown option --zzzzzz\nhemalith --help lists every option.\n"},
    {{"--radius", "99"}, "error: --radius 99: must be a whole number from 2 to 32\n"},
    {{"--frames", "0"}, "error: --frames 0: must be a whole number from 1\n"},
    {{"--seed"}, "error: --seed needs a value: --seed N\n"},
    {{"--mode"}, "error: --mode needs a value: --mode NAME\nIt takes survival, creative, hardcore, spectator.\n"},
    {{"--play=1"}, "error: --play takes no value\n"},
    {{"--size", "big"}, "error: --size big: expected WIDTHxHEIGHT, each 64-16384, e.g. 1920x1080\n"},
    {{"--spawn", "x"}, "error: --spawn x: expected two whole numbers, e.g. 100,-40\n"},
    {{"--look", "x"}, "error: --look x: expected two angles in degrees, e.g. 90,-10\n"},
    {{"--world", ""}, "error: --world: must be 1-199 characters long\n"},
    {{"--give", "log:0"}, "error: --give log:0: the count must be 1-2304\n"},
    {{"--give", ""}, "error: --give needs at least one name\n"},
    {{"--mobs", "wolve"}, "error: --mobs: no creature called 'wolve'; did you mean wolf?\nIt takes boar, wolf.\n"},
    {{"--camera", "Back"},
     "error: --camera: no camera called 'Back'; did you mean back?\n"
     "It takes first, back, front, free.\n"},
    {{"--color", "on"}, "error: --color: no colour setting called 'on'\nIt takes auto, always, never.\n"},
    {{"--list", "item"},
     "error: --list: no list called 'item'; did you mean items?\n"
     "hemalith --list shows the lists there are.\n"},
    {{"--completions"}, "error: --completions needs a shell: bash, zsh or fish\n"},
    {{"-help"}, "error: unknown option -help; did you mean --help?\nhemalith --help lists every option.\n"},
    {{"seed"},
     "error: unexpected argument 'seed'; every option starts with --\n"
     "hemalith --help lists every option.\n"},
};

static void test_error_text(void)
{
    for (size_t i = 0; i < sizeof ERRORS / sizeof ERRORS[0]; i++) {
        const err_case *c = &ERRORS[i];
        CHECK(run_n(0, NULL, c->args, sizeof c->args / sizeof c->args[0]) == OPTIONS_BAD);
        CHECK(strcmp(g_run.err, c->err) == 0);
        if (strcmp(g_run.err, c->err) != 0) fprintf(stderr, "error case %zu: '%s'\n", i, g_run.err);
        CHECK(!g_run.out[0]); /* errors go to stderr only */
    }
    /* On a terminal the word "error" is bold red and the hint dim. */
    cli_env none = {0};
    CHECK(run_tty(1, &none, (const char *const[]){"--radius", "1", NULL}) == OPTIONS_BAD);
    CHECK(strstr(g_run.err, "\033[1m\033[31merror:\033[0m --radius 1:") == g_run.err);
    CHECK(run_tty(1, &none, (const char *const[]){"--sed", NULL}) == OPTIONS_BAD);
    CHECK(HAS(g_run.err, "\033[2mhemalith --help lists every option.\033[0m\n"));
}

/* --list on a terminal: a heading with the count, then the names. */
static void test_list_tty(void)
{
    static const struct {
        const char *list, *head, *names;
    } TTY[] = {
        {"modes", "4 modes: what --mode takes\n", "  survival   creative   hardcore   spectator\n"},
        {"cameras", "4 cameras: what --camera takes\n", "  first  back   front  free\n"},
        {"colors", "3 colors: what --color takes\n", "  auto    always  never\n"},
        {"shells", "3 shells: what --completions writes for\n", "  bash  zsh   fish\n"},
        {"gaits", "7 gaits: what --figures takes\n", "stand"},
        {"screens", "11 screens: what --screen opens\n", "debug-health"},
        {"creatures", "2 creatures: what --mobs takes\n", "  boar  wolf\n"},
    };
    cli_env none = {.no_color = ""}; /* plain, to compare text */
    for (size_t i = 0; i < sizeof TTY / sizeof TTY[0]; i++) {
        CHECK(run_tty(1, &none, (const char *const[]){"--list", TTY[i].list, NULL}) == OPTIONS_DONE);
        CHECK(strncmp(g_run.out, TTY[i].head, strlen(TTY[i].head)) == 0);
        CHECK(HAS(g_run.out, TTY[i].names));
        if (!HAS(g_run.out, TTY[i].names)) fprintf(stderr, "list %s: '%s'\n", TTY[i].list, g_run.out);
    }
    /* Long lists fill the width, down the columns. */
    CHECK(run_tty(1, &none, (const char *const[]){"--list", "items", NULL}) == OPTIONS_DONE);
    int col = 0, worst = 0, lines = 0;
    for (const char *s = g_run.out; *s; s++) {
        if (*s == '\n') lines++;
        col = *s == '\n' ? 0 : col + 1;
        if (col > worst) worst = col;
    }
    CHECK(worst <= 80 && worst > 40 && lines > 5);
}

/* Each completion script offers each option the way its shell expects:
 * files for paths, the names for lists, nothing for numbers. */
static void test_completion_entries(void)
{
    CHECK(RUN("--completions", "bash") == OPTIONS_DONE);
    CHECK(HAS(g_run.out, "        --world) COMPREPLY=($(compgen -d -- \"$cur\")); return;;\n"));
    CHECK(HAS(g_run.out, "        --config) COMPREPLY=($(compgen -f -- \"$cur\")); return;;\n"));
    CHECK(HAS(g_run.out, "        --screenshot) COMPREPLY=($(compgen -f -- \"$cur\")); return;;\n"));
    CHECK(HAS(g_run.out, "        --seed) return;;\n"));
    CHECK(HAS(g_run.out, "        --mode) words=\"survival creative hardcore spectator\";;\n"));
    CHECK(HAS(g_run.out, "        --mobs) words=\"boar wolf\"; [[ $cur == *,* ]] && pre=${cur%,*},;"));
    CHECK(HAS(g_run.out, "        --list) words=\"items injuries creatures npc-states gaits screens cameras poses "
                         "modes colors shells\""));
    CHECK(!HAS(g_run.out, "        --play)")); /* flags take no value to complete */

    CHECK(RUN("--completions", "zsh") == OPTIONS_DONE);
    CHECK(HAS(g_run.out, "'--world[save directory]:DIR:_files -/' \\\n"));
    CHECK(HAS(g_run.out, "'--config[settings file]:FILE:_files' \\\n"));
    CHECK(HAS(g_run.out, "'--seed[world seed]:N: ' \\\n"));
    CHECK(HAS(g_run.out, ":NAME:(survival creative hardcore spectator)' \\\n"));
    CHECK(HAS(g_run.out, ":LIST:_sequence compadd - boar wolf' \\\n"));
    CHECK(HAS(g_run.out, "'--play[skip the menus and play the default world (or --world)]' \\\n"));
    /* Quotes and brackets would end the spec early; they are dropped. */
    CHECK(HAS(g_run.out, "'--figures[stand players figures 4 m in front of you"));

    CHECK(RUN("--completions", "fish") == OPTIONS_DONE);
    CHECK(HAS(g_run.out, "complete -c hemalith -l world -rF -d 'save directory'\n"));
    CHECK(HAS(g_run.out, "complete -c hemalith -l seed -x -d 'world seed'\n"));
    CHECK(HAS(g_run.out, "complete -c hemalith -l mode -xa 'survival creative hardcore spectator'"));
    CHECK(HAS(g_run.out, "complete -c hemalith -l play -d 'skip the menus"));
    CHECK(HAS(g_run.out, "-l figures -xa 'stand walk jog run sneak crouch dead' -d 'stand players figures"));
}

/* Piped, --list prints bare names one per line, nothing else: scripts and
 * completions read it as is. */
static void test_list_piped(void)
{
    static const struct {
        const char *list, *want;
    } PIPED[] = {
        {"modes", "survival\ncreative\nhardcore\nspectator\n"},
        {"cameras", "first\nback\nfront\nfree\n"},
        {"colors", "auto\nalways\nnever\n"},
        {"shells", "bash\nzsh\nfish\n"},
        {"gaits", "stand\nwalk\njog\nrun\nsneak\ncrouch\ndead\n"},
        {"creatures", "boar\nwolf\n"},
        {"screens", "title\nworlds\nbackups\ncreate\nmultiplayer\npause\nsettings\ncontrols\ndebug-health\n"
                    "inventory\ngame\n"},
    };
    for (size_t i = 0; i < sizeof PIPED / sizeof PIPED[0]; i++) {
        CHECK(RUN("--list", PIPED[i].list) == OPTIONS_DONE);
        CHECK(strcmp(g_run.out, PIPED[i].want) == 0);
        CHECK(!g_run.err[0]);
    }
    /* Even with colour forced, piped names stay bare. */
    CHECK(RUN("--color", "always", "--list", "modes") == OPTIONS_DONE);
    CHECK(strcmp(g_run.out, PIPED[0].want) == 0);
    /* The order of --figures' names is options_gait's. */
    for (int g = 0; g < GAIT_COUNT; g++) {
        CHECK(RUN("--list", "gaits") == OPTIONS_DONE);
        char *line = g_run.out;
        for (int k = 0; k < g && strchr(line, '\n'); k++) line = strchr(line, '\n') + 1;
        line[strcspn(line, "\n")] = '\0';
        CHECK(options_gait_find(line) == g);
    }
}

static void test_version_lines(void)
{
    CHECK(RUN("--version") == OPTIONS_DONE);
    CHECK(strncmp(g_run.out, "hemalith ", 9) == 0);
    CHECK(HAS(g_run.out, "\n  built     ") && HAS(g_run.out, ", clang "));
    CHECK(HAS(g_run.out, "\n  needs     Vulkan 1.0 or newer\n"));
    CHECK(!HAS(g_run.out, " \n")); /* no trailing spaces */
    cli_env none = {0};
    CHECK(run_tty(1, &none, (const char *const[]){"--version", NULL}) == OPTIONS_DONE);
    CHECK(strncmp(g_run.out, "\033[1mhemalith\033[0m ", 17) == 0);
}

void test_options_all(void)
{
    test_help_lines();
    test_error_text();
    test_list_tty();
    test_completion_entries();
    test_version_lines();
    test_list_piped();
    test_cases();
    test_stored_fields();
    test_item_names();
    test_help_widths();
    test_log_errno();
    test_color_decide();
    test_edit_distance();
    test_wrap();
    test_defaults();
    test_every_option();
    test_values_stored();
    test_bad_values();
    test_unknown_options();
    test_give();
    test_list();
    test_help();
    test_completions();
    test_log_tag();
}
