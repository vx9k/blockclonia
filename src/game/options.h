/* The command line: one table of options that drives parsing, --help,
 * --list, --completions and every error message, so they can't disagree.
 * Values are checked here, before a window opens: a misspelt item for
 * --give stops the game with the nearest valid name rather than being
 * skipped. Acting on the options (opening the world, giving the items) is
 * main.c's; this module only reads argv and writes text. */
#ifndef HM_OPTIONS_H
#define HM_OPTIONS_H

#include "cli.h"
#include "item.h"

#include <stdint.h>
#include <stdio.h>

/* --pose's values (0: not given). */
enum {
    OPTION_POSE_STAND = 1,
    OPTION_POSE_CROUCH,
    OPTION_POSE_SIT,
    OPTION_POSE_BACK,
    OPTION_POSE_SIDE,
    OPTION_POSE_FRONT,
    OPTION_POSE_KNEEL,
    OPTION_POSE_CRAWL,
    OPTION_POSE_PRONE
};

typedef struct {
    uint32_t seed;
    int have_seed;
    int radius, width, height, vsync, validate, gpu, threads;
    uint32_t pool_mb;
    const char *world_dir;
    int frames;
    const char *screenshot;
    int bench, demo, mem_stats;
    const char *sound_render; /* --sound-render: write every sound as WAVs here, then exit */
    int open_panel;      /* start with the health panel open (screenshots) */
    const char *hurt;    /* injuries to start with (screenshots, testing) */
    int have_look, have_spawn;
    float look_yaw, look_pitch;
    int spawn_x, spawn_z;
    int have_radius, no_vsync;
    const char *config;  /* settings file */
    int play;            /* skip the title screen */
    int world_given;     /* --world or --no-save: play that, never the backdrop */
    const char *screen;  /* open this screen at start (screenshots) */
    int debug;           /* start with F3 on */
    int muscles;         /* start with the F4 muscle view on */
    int camera;          /* --camera: CAM_* + 1, 0 for first person */
    int pose;            /* --pose: OPTION_POSE_*, 0 for standing */
    const char *give;    /* items to start with: "stone:32,apple:3" */
    const char *mobs;    /* creatures to stand in front of the player: "wolf,boar" */
    const char *npcs;    /* NPCs to stand in front of the player, each well or hurt: "well,vfib" */
    const char *figures; /* players' figures to stand in front: "walk,run" */
    int no_sound;
    int have_time;       /* --time */
    int mode;            /* --mode: MODE_* + 1, 0 for the world's own */
    double time_of_day;  /* 0..1 */
    int host;            /* --host: open the world to other players */
    int client_server;   /* --client-server: players connect to the host only */
    const char *join;    /* --join ADDR[:PORT]: play in someone else's world */
    int port;            /* --port: where to host (0: NET_PORT) */
    const char *name;    /* --name: shown to other players */
    int color;           /* --color: cli_color_mode + 1, 0 for auto */
    int log_color;       /* colour the log on stderr (decided by options_parse) */
} options;

/* Where the text goes and what the terminal is like. options_io_default
 * fills it from the real stdout, stderr and environment; tests pass files
 * and a fixed environment. */
typedef struct {
    FILE *out, *err;
    int out_tty, err_tty;
    int width; /* columns for --help */
    cli_env env;
    const char *world, *config; /* the default paths, shown in --help */
} options_io;

void options_io_default(options_io *io, const char *world, const char *config);

typedef enum {
    OPTIONS_RUN,  /* start the game */
    OPTIONS_DONE, /* printed what was asked (--help, --list, ...): exit 0 */
    OPTIONS_BAD,  /* printed an error: exit 2 */
} options_result;

options_result options_parse(options *o, int argc, char **argv, const options_io *io);

/* The --figures gaits, in the order of their names. */
typedef enum { GAIT_STAND, GAIT_WALK, GAIT_JOG, GAIT_RUN, GAIT_SNEAK, GAIT_CROUCH, GAIT_DEAD, GAIT_COUNT } options_gait;

/* A --figures token's gait, or -1. */
int options_gait_find(const char *name);

/* A --give name's item: the name shown in game, any case, with spaces as
 * underscores ("plant_fibre"). 0 if there is none. */
item_id options_item_find(const char *name);

/* The table, for tests and tools that check every option. */
int options_count(void);
const char *options_name(int i); /* "--seed" */
const char *options_example(int i); /* a valid value, NULL for a flag */

#endif
