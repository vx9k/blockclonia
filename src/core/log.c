#include "log.h"
#include "os.h"

static int g_color;

void log_set_color(int on) { g_color = on; }

const char *log_tag(log_level level)
{
    static const char *const PLAIN[] = {"[info] ", "[warn] ", "[error] ", "[fatal] "};
    static const char *const COLOR[] = {"[info] ", "\033[33m[warn]\033[0m ", "\033[1;31m[error]\033[0m ",
                                        "\033[1;31m[fatal]\033[0m "};
    int i = level >= LOG_INFO && level <= LOG_FATAL ? (int)level : 0;
    return g_color ? COLOR[i] : PLAIN[i];
}

static void (*g_hook)(void *user);
static void *g_hook_user;
static OS_THREAD_LOCAL int g_hook_thread;
static OS_THREAD_LOCAL int g_hook_running;

void log_set_fatal_hook(void (*fn)(void *user), void *user)
{
    g_hook = fn;
    g_hook_user = user;
    g_hook_thread = 1;
}

void log_run_fatal_hook(void)
{
    if (!g_hook || !g_hook_thread || g_hook_running) return;
    g_hook_running = 1;
    fprintf(stderr, "%srunning shutdown hook\n", log_tag(LOG_FATAL));
    g_hook(g_hook_user);
}
