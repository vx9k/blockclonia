/* Command-line helpers that know nothing about the game's options: when to
 * use colour (the NO_COLOR, CLICOLOR_FORCE and FORCE_COLOR conventions),
 * the escape codes to use, word wrapping to the terminal's width and the
 * nearest name for a typo. The option table itself is options.c's; this
 * module never reads argv or prints on its own. */
#ifndef MC_CLI_H
#define MC_CLI_H

#include <stddef.h>
#include <stdio.h>

typedef enum { CLI_COLOR_AUTO, CLI_COLOR_ALWAYS, CLI_COLOR_NEVER } cli_color_mode;

/* What the environment says about colour, read once so tests can pass
 * their own. NULL means the variable is unset. */
typedef struct {
    const char *no_color;       /* NO_COLOR: any value, even empty, turns colour off */
    const char *clicolor_force; /* CLICOLOR_FORCE: on unless "0" */
    const char *force_color;    /* FORCE_COLOR: on unless "0" or "false" */
    const char *term;           /* TERM: "dumb" turns colour off */
} cli_env;

void cli_env_read(cli_env *e);

/* 1 if a stream should get colour: --color always/never win, then NO_COLOR,
 * then the forcing variables, then TERM=dumb, then whether it is a terminal. */
int cli_color_decide(cli_color_mode mode, int is_tty, const cli_env *e);

/* The escape codes, or empty strings when colour is off, so callers print
 * them unconditionally. */
typedef struct {
    const char *bold, *dim, *under, *red, *yellow, *green, *cyan, *reset;
} cli_palette;

const cli_palette *cli_palette_get(int color);

/* 1 if f is a terminal. */
int cli_isatty(FILE *f);

/* Columns of the terminal behind f: TIOCGWINSZ, else $COLUMNS, else 80,
 * clamped to 40..200 so help stays readable on very narrow or wide ones. */
int cli_term_width(FILE *f);

/* Levenshtein distance, capped at 255; names longer than 63 count as far. */
int cli_edit_distance(const char *a, const char *b);

/* The name closest to word, or NULL when none is close enough to be a typo
 * (more than a third of the word's letters, at least 2, would change). A
 * name that starts with the word counts as close ("--scr" -> "--screen"),
 * and one that differs only in case is the closest. */
const char *cli_nearest(const char *word, const char *const *names, size_t n);

/* Writes text wrapped to width, starting at column col (where the cursor
 * already is) and indenting continuation lines by indent spaces. Words
 * longer than a line are put on a line of their own. Returns the column
 * it ends at, so more text can follow on the same line. */
int cli_wrap(FILE *f, const char *text, int col, int indent, int width);

#endif
