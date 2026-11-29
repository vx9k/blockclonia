#include "cli.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <unistd.h>

void cli_env_read(cli_env *e)
{
    e->no_color = getenv("NO_COLOR");
    e->clicolor_force = getenv("CLICOLOR_FORCE");
    e->force_color = getenv("FORCE_COLOR");
    e->term = getenv("TERM");
}

int cli_color_decide(cli_color_mode mode, int is_tty, const cli_env *e)
{
    if (mode == CLI_COLOR_ALWAYS) return 1;
    if (mode == CLI_COLOR_NEVER) return 0;
    /* no-color.org: present at all means off, whatever the value. */
    if (e->no_color) return 0;
    if (e->clicolor_force && strcmp(e->clicolor_force, "0") != 0) return 1;
    if (e->force_color && strcmp(e->force_color, "0") != 0 && strcmp(e->force_color, "false") != 0) return 1;
    if (e->term && strcmp(e->term, "dumb") == 0) return 0;
    return is_tty;
}

const cli_palette *cli_palette_get(int color)
{
    static const cli_palette ON = {"\033[1m",  "\033[2m",  "\033[4m",  "\033[31m",
                                   "\033[33m", "\033[32m", "\033[36m", "\033[0m"};
    static const cli_palette OFF = {"", "", "", "", "", "", "", ""};
    return color ? &ON : &OFF;
}

int cli_isatty(FILE *f) { return isatty(fileno(f)) == 1; }

int cli_term_width(FILE *f)
{
    int w = 0;
    struct winsize ws = {0};
    if (cli_isatty(f) && ioctl(fileno(f), TIOCGWINSZ, &ws) == 0) w = ws.ws_col;
    if (w <= 0) {
        const char *c = getenv("COLUMNS");
        w = c ? (int)strtol(c, NULL, 10) : 0;
    }
    if (w <= 0) w = 80;
    return w < 40 ? 40 : w > 200 ? 200 : w;
}

int cli_edit_distance(const char *a, const char *b)
{
    size_t la = strlen(a), lb = strlen(b);
    if (la > 63 || lb > 63) return 255;
    int row[64] = {0};
    for (size_t j = 0; j <= lb; j++) row[j] = (int)j;
    for (size_t i = 1; i <= la; i++) {
        int diag = row[0];
        row[0] = (int)i;
        for (size_t j = 1; j <= lb; j++) {
            int up = row[j];
            int best = diag + (a[i - 1] != b[j - 1]);
            if (up + 1 < best) best = up + 1;
            if (row[j - 1] + 1 < best) best = row[j - 1] + 1;
            row[j] = best;
            diag = up;
        }
    }
    return row[lb] > 255 ? 255 : row[lb];
}

const char *cli_nearest(const char *word, const char *const *names, size_t n)
{
    size_t len = strlen(word);
    int limit = (int)len / 3 < 2 ? 2 : (int)len / 3;
    const char *best = NULL;
    int best_d = limit + 1;
    for (size_t i = 0; i < n; i++) {
        if (!names[i]) continue;
        /* Only the case wrong ("Creative") is the closest a name can be. */
        int d = strcasecmp(word, names[i]) == 0 ? 0 : cli_edit_distance(word, names[i]);
        /* A clear prefix ("--scr" for "--screen") is as good as one typo. */
        if (len >= 3 && strncmp(word, names[i], len) == 0 && d > 1) d = 1;
        if (d < best_d) {
            best_d = d;
            best = names[i];
        }
    }
    return best;
}

int cli_wrap(FILE *f, const char *text, int col, int indent, int width)
{
    const char *p = text;
    int line_start = col <= indent;
    while (*p) {
        while (*p == ' ') p++;
        if (!*p) break;
        if (*p == '\n') { /* a forced break */
            fprintf(f, "\n%*s", indent, "");
            col = indent;
            line_start = 1;
            p++;
            continue;
        }
        size_t w = strcspn(p, " \n");
        if (!line_start && col + 1 + (int)w > width) {
            fprintf(f, "\n%*s", indent, "");
            col = indent;
            line_start = 1;
        }
        if (!line_start) {
            fputc(' ', f);
            col++;
        }
        (void)fwrite(p, 1, w, f);
        col += (int)w;
        line_start = 0;
        p += w;
    }
    return col;
}
