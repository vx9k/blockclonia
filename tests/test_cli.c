/* cli.c case by case: the colour rules in their order of precedence, edit
 * distances, which typos get a suggestion, word wrapping and the
 * terminal's width from $COLUMNS. */
#include "cli.h"
#include "test_util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    cli_color_mode mode;
    int tty;
    const char *no_color, *clicolor_force, *force_color, *term;
    int want;
} color_case;

static const color_case COLOR_CASES[] = {
    /* Nothing set: a terminal gets colour, a pipe doesn't. */
    {CLI_COLOR_AUTO, 1, NULL, NULL, NULL, NULL, 1},
    {CLI_COLOR_AUTO, 0, NULL, NULL, NULL, NULL, 0},
    /* --color always/never beat everything. */
    {CLI_COLOR_ALWAYS, 0, NULL, NULL, NULL, NULL, 1},
    {CLI_COLOR_ALWAYS, 0, "1", NULL, NULL, "dumb", 1},
    {CLI_COLOR_ALWAYS, 1, "", "0", "0", NULL, 1},
    {CLI_COLOR_NEVER, 1, NULL, NULL, NULL, NULL, 0},
    {CLI_COLOR_NEVER, 1, NULL, "1", "1", "xterm", 0},
    {CLI_COLOR_NEVER, 0, NULL, "1", NULL, NULL, 0},
    /* NO_COLOR: present at all means off, whatever its value. */
    {CLI_COLOR_AUTO, 1, "", NULL, NULL, NULL, 0},
    {CLI_COLOR_AUTO, 1, "0", NULL, NULL, NULL, 0},
    {CLI_COLOR_AUTO, 1, "1", NULL, NULL, NULL, 0},
    {CLI_COLOR_AUTO, 1, "false", NULL, NULL, "xterm", 0},
    /* ...and it wins over the forcing variables. */
    {CLI_COLOR_AUTO, 0, "1", "1", NULL, NULL, 0},
    {CLI_COLOR_AUTO, 0, "1", NULL, "1", NULL, 0},
    /* CLICOLOR_FORCE: on unless "0". */
    {CLI_COLOR_AUTO, 0, NULL, "1", NULL, NULL, 1},
    {CLI_COLOR_AUTO, 0, NULL, "yes", NULL, NULL, 1},
    {CLI_COLOR_AUTO, 0, NULL, "", NULL, NULL, 1},
    {CLI_COLOR_AUTO, 0, NULL, "0", NULL, NULL, 0},
    {CLI_COLOR_AUTO, 1, NULL, "0", NULL, NULL, 1}, /* "0" doesn't turn a terminal off */
    /* FORCE_COLOR: on unless "0" or "false". */
    {CLI_COLOR_AUTO, 0, NULL, NULL, "1", NULL, 1},
    {CLI_COLOR_AUTO, 0, NULL, NULL, "2", NULL, 1},
    {CLI_COLOR_AUTO, 0, NULL, NULL, "3", NULL, 1},
    {CLI_COLOR_AUTO, 0, NULL, NULL, "true", NULL, 1},
    {CLI_COLOR_AUTO, 0, NULL, NULL, "0", NULL, 0},
    {CLI_COLOR_AUTO, 0, NULL, NULL, "false", NULL, 0},
    {CLI_COLOR_AUTO, 1, NULL, NULL, "false", NULL, 1},
    /* Forcing beats TERM=dumb. */
    {CLI_COLOR_AUTO, 0, NULL, "1", NULL, "dumb", 1},
    {CLI_COLOR_AUTO, 0, NULL, NULL, "1", "dumb", 1},
    /* TERM=dumb turns a terminal off; other terms leave it to the tty. */
    {CLI_COLOR_AUTO, 1, NULL, NULL, NULL, "dumb", 0},
    {CLI_COLOR_AUTO, 1, NULL, NULL, NULL, "xterm-256color", 1},
    {CLI_COLOR_AUTO, 1, NULL, NULL, NULL, "linux", 1},
    {CLI_COLOR_AUTO, 1, NULL, NULL, NULL, "", 1},
    {CLI_COLOR_AUTO, 0, NULL, NULL, NULL, "xterm-256color", 0},
    {CLI_COLOR_AUTO, 0, NULL, NULL, NULL, "dumb", 0},
};

static void test_color_cases(void)
{
    for (size_t i = 0; i < sizeof COLOR_CASES / sizeof COLOR_CASES[0]; i++) {
        const color_case *c = &COLOR_CASES[i];
        cli_env e = {c->no_color, c->clicolor_force, c->force_color, c->term};
        int got = cli_color_decide(c->mode, c->tty, &e);
        CHECK(got == c->want);
        if (got != c->want) fprintf(stderr, "colour case %zu: got %d\n", i, got);
    }
}

static void test_palette(void)
{
    const cli_palette *on = cli_palette_get(1), *off = cli_palette_get(0);
    const char *const on_codes[] = {on->bold, on->dim, on->under, on->red, on->yellow, on->green, on->cyan, on->reset};
    const char *const off_codes[] = {off->bold,   off->dim,   off->under, off->red,
                                     off->yellow, off->green, off->cyan,  off->reset};
    for (int i = 0; i < 8; i++) {
        const char *c = on_codes[i], *o = off_codes[i];
        CHECK(c != NULL && o != NULL);
        if (!c || !o) continue;
        CHECK(c[0] == '\033' && c[1] == '[' && c[strlen(c) - 1] == 'm');
        CHECK(o[0] == '\0');
        for (int j = 0; j < i; j++) CHECK(!on_codes[j] || strcmp(c, on_codes[j]) != 0);
    }
    CHECK(cli_palette_get(2) == on); /* any non-zero is on */
}

static void test_env_read(void)
{
    tmp_setenv("NO_COLOR", "x");
    tmp_setenv("CLICOLOR_FORCE", NULL);
    tmp_setenv("FORCE_COLOR", "2");
    cli_env e = {0};
    cli_env_read(&e);
    CHECK(e.no_color && strcmp(e.no_color, "x") == 0);
    CHECK(e.clicolor_force == NULL);
    CHECK(e.force_color && strcmp(e.force_color, "2") == 0);
    tmp_setenv("NO_COLOR", NULL);
    tmp_setenv("FORCE_COLOR", NULL);
    cli_env_read(&e);
    CHECK(e.no_color == NULL && e.force_color == NULL);
}

typedef struct {
    const char *a, *b;
    int want;
} distance_case;

static const distance_case DISTANCES[] = {
    {"", "", 0},
    {"a", "", 1},
    {"", "abc", 3},
    {"seed", "seed", 0},
    {"sed", "seed", 1},
    {"seeed", "seed", 1},
    {"seex", "seed", 1},
    {"raduis", "radius", 2}, /* a swap is two edits */
    {"kitten", "sitting", 3},
    {"flaw", "lawn", 2},
    {"intention", "execution", 5},
    {"screen", "screenshot", 4},
    {"abc", "xyz", 3},
    {"stonee", "stone", 1},
    {"plant_fiber", "plant_fibre", 2},
    {"Seed", "seed", 1}, /* case counts */
    {"no-vsync", "novsync", 1},
};

static void test_distance_cases(void)
{
    for (size_t i = 0; i < sizeof DISTANCES / sizeof DISTANCES[0]; i++) {
        const distance_case *c = &DISTANCES[i];
        CHECK(cli_edit_distance(c->a, c->b) == c->want);
        CHECK(cli_edit_distance(c->b, c->a) == c->want); /* symmetric */
    }
    char l63[64] = {0}, l64[65] = {0};
    memset(l63, 'a', 63);
    memset(l64, 'a', 64);
    CHECK(cli_edit_distance(l63, l63) == 0);
    CHECK(cli_edit_distance(l63, "") == 63);
    CHECK(cli_edit_distance(l64, l64) == 255); /* too long to measure: far */
    CHECK(cli_edit_distance("", l64) == 255);
}

typedef struct {
    const char *word;
    const char *want; /* NULL: no suggestion */
} nearest_case;

static const char *const OPTION_NAMES[] = {"seed",       "world", "no-save", "config", "time", "mode", "screen",
                                           "screenshot", "size",  "radius",  "give",   "hurt", "help", "host"};

static const nearest_case NEAREST[] = {
    {"sed", "seed"},
    {"seeds", "seed"},
    {"wrold", "world"},
    {"nosave", "no-save"},
    {"confg", "config"},
    {"tme", "time"},
    {"screenshoot", "screenshot"},
    {"scren", "screen"},
    {"scr", "screen"}, /* a prefix of both: the shorter, first */
    {"screens", "screen"},
    {"raduis", "radius"},
    {"radious", "radius"},
    {"giv", "give"},
    {"hrut", "hurt"},
    {"hel", "help"},
    {"x", NULL},
    {"zzzzzz", NULL},
    {"wibble", NULL},
    {"frames", NULL},
    {"validate", NULL},
    {"", NULL},
};

static void test_nearest_cases(void)
{
    size_t n = sizeof OPTION_NAMES / sizeof OPTION_NAMES[0];
    for (size_t i = 0; i < sizeof NEAREST / sizeof NEAREST[0]; i++) {
        const nearest_case *c = &NEAREST[i];
        const char *got = cli_nearest(c->word, OPTION_NAMES, n);
        CHECK(c->want ? got && strcmp(got, c->want) == 0 : got == NULL);
        if (c->want ? !got || strcmp(got, c->want) != 0 : got != NULL)
            fprintf(stderr, "nearest '%s': got %s\n", c->word, got ? got : "nothing");
    }
    /* An exact name is its own nearest. */
    for (size_t i = 0; i < n; i++) CHECK(cli_nearest(OPTION_NAMES[i], OPTION_NAMES, n) == OPTION_NAMES[i]);
    const char *const holes[] = {NULL, "seed", NULL};
    CHECK(cli_nearest("sed", holes, 3) == holes[1]);
    CHECK(cli_nearest("sed", holes, 1) == NULL);
}

typedef struct {
    const char *text, *want;
    int col, indent, width, end;
} wrap_case;

static const wrap_case WRAPS[] = {
    {"", "", 0, 0, 20, 0},
    {"   ", "", 5, 2, 20, 5},
    {"word", "word", 0, 0, 20, 4},
    {"two words", "two words", 0, 0, 20, 9},
    {"two words", "two\nwords", 0, 0, 8, 5},
    {"two words", "two\n    words", 0, 4, 8, 9},
    {"a b c d e f", "a b c\nd e f", 0, 0, 5, 5},
    {"spaced    out", "spaced out", 0, 0, 40, 10},
    {"  leading", "leading", 0, 0, 40, 7},
    {"line\nbreak", "line\n  break", 0, 2, 40, 7},
    {"unbreakablewordthatislong next", "unbreakablewordthatislong\n  next", 0, 2, 10, 6},
    {"after", "after", 10, 10, 40, 15},          /* at the indent: no space first */
    {"more", " more", 12, 10, 40, 17},           /* past it: a space joins */
    {"tail end", "\n    tail end", 36, 4, 40, 12}, /* doesn't fit: a new line */
    {"x", " x", 38, 0, 40, 40},                  /* exactly fits */
    {"x", "\nx", 39, 0, 40, 1},                  /* one past */
};

static void test_wrap_cases(void)
{
    for (size_t i = 0; i < sizeof WRAPS / sizeof WRAPS[0]; i++) {
        const wrap_case *c = &WRAPS[i];
        FILE *f = tmpfile();
        if (!f) {
            CHECK(f != NULL);
            return;
        }
        int end = cli_wrap(f, c->text, c->col, c->indent, c->width);
        char buf[256] = {0};
        if (fflush(f) == 0 && fseek(f, 0, SEEK_SET) == 0) buf[fread(buf, 1, sizeof buf - 1, f)] = '\0';
        (void)fclose(f);
        CHECK(strcmp(buf, c->want) == 0);
        CHECK(end == c->end);
        if (strcmp(buf, c->want) != 0 || end != c->end) fprintf(stderr, "wrap case %zu: '%s' ends %d\n", i, buf, end);
    }
}

typedef struct {
    const char *columns; /* NULL: unset */
    int want;
} width_case;

static const width_case WIDTHS[] = {
    {NULL, 80},   {"", 80},     {"100", 100}, {"40", 40}, {"39", 40},  {"10", 40},    {"200", 200},
    {"201", 200}, {"500", 200}, {"0", 80},    {"-5", 80}, {"abc", 80}, {"120x", 120},
};

static void test_width_cases(void)
{
    char saved[64] = {0};
    const char *had = getenv("COLUMNS");
    if (had) snprintf(saved, sizeof saved, "%s", had);
    FILE *f = tmpfile(); /* never a terminal, so $COLUMNS decides */
    if (!f) {
        CHECK(f != NULL);
        return;
    }
    CHECK(cli_isatty(f) == 0);
    for (size_t i = 0; i < sizeof WIDTHS / sizeof WIDTHS[0]; i++) {
        tmp_setenv("COLUMNS", WIDTHS[i].columns);
        CHECK(cli_term_width(f) == WIDTHS[i].want);
    }
    (void)fclose(f);
    tmp_setenv("COLUMNS", had ? saved : NULL);
}

void test_cli_all(void)
{
    test_color_cases();
    test_palette();
    test_env_read();
    test_distance_cases();
    test_nearest_cases();
    test_wrap_cases();
    test_width_cases();
}
