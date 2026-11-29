/* Logging to stderr: one line per message with a [info], [warn], [error]
 * or [fatal] prefix, safe to call from worker threads. The prefix is
 * coloured by severity when log_set_color says so (a terminal); the text
 * stays the same, so grep '\[warn\]' works on a log file. log_fatal runs the
 * fatal hook (saving the world) and aborts; it is for states the game
 * cannot continue from, such as a lost GPU device, never for bad input. */
#ifndef MC_LOG_H
#define MC_LOG_H

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>

typedef enum { LOG_INFO, LOG_WARN, LOG_ERROR, LOG_FATAL } log_level;

/* "[warn] " and so on, with colour codes around the tag when it is on. */
const char *log_tag(log_level level);
/* Set once at start, before any worker thread logs. */
void log_set_color(int on);

/* flockfile keeps the message and its newline together when worker threads
 * log at the same time as the main thread. */
#define MC_LOCK_FILE flockfile
#define MC_UNLOCK_FILE funlockfile
/* clang-format off */
/* errno is kept across the tag so a message's strerror(errno), evaluated
 * after it, still reports the caller's error. */
#define MC_LOG_LINE(level, ...)                 \
    do {                                        \
        int mc_log_errno_ = errno;              \
        MC_LOCK_FILE(stderr);                   \
        (void)fputs(log_tag(level), stderr);    \
        errno = mc_log_errno_;                  \
        (void)fprintf(stderr, __VA_ARGS__);     \
        (void)fputc('\n', stderr);              \
        MC_UNLOCK_FILE(stderr);                 \
    } while (0)
#define log_info(...)  MC_LOG_LINE(LOG_INFO, __VA_ARGS__)
#define log_warn(...)  MC_LOG_LINE(LOG_WARN, __VA_ARGS__)
#define log_error(...) MC_LOG_LINE(LOG_ERROR, __VA_ARGS__)
#define log_fatal(...) do { MC_LOG_LINE(LOG_FATAL, __VA_ARGS__); log_run_fatal_hook(); abort(); } while (0)
/* clang-format on */

/* Registers a function to run before a fatal error aborts, such as saving
 * the world after the GPU device is lost. It runs only when the error is
 * raised on the thread that registered it (the one owning the state it
 * touches), and at most once, so a fatal error inside it still aborts. */
void log_set_fatal_hook(void (*fn)(void *user), void *user);
void log_run_fatal_hook(void);

#endif
