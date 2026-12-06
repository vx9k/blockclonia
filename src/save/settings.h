/* Player settings: view, controls and interface options, kept in a small
 * text file ("key value" per line). Unknown keys and out-of-range values
 * are ignored, so an old or hand-edited file never breaks the game. */
#ifndef HM_SETTINGS_H
#define HM_SETTINGS_H

typedef struct {
    int fov;              /* degrees, vertical */
    int sensitivity;      /* percent of the default mouse speed */
    int invert_y;
    int view_bob;         /* head bob, landing dip, hurt shake */
    int fov_effects;      /* wider view while sprinting */
    int sprint_toggle;    /* 0: hold to sprint, 1: press to toggle */
    int gui_scale;        /* 0: automatic, else screen pixels per UI pixel */
    int vsync;
    int render_distance;  /* columns; applies at once */
    int show_hints;       /* key hints on the HUD */
    int filtering;        /* trilinear, and anisotropic where the GPU has it, filtering of distant textures */
    int volume_master;    /* percent */
    int volume_effects;   /* percent */
    int volume_ambient;   /* percent */
    int fullscreen;       /* borderless on the monitor the window is on */
    int max_fps;          /* frame-rate limit with VSync off; 0: none */
    int brightness;       /* percent: 0 keeps nights dark, 100 lifts them toward dusk */
    int volume_ui;        /* percent: menu clicks and the inventory */
    int volume_body;      /* percent: heartbeat and laboured breathing */
    int mute_unfocused;   /* silence while the window is in the background */
    int discord;          /* show what the player is doing as their Discord status */
    int inner_voice;      /* thoughts and body sensations on the HUD */
    int smooth_light;     /* light blends across faces; off: each face takes its own cell's light, flat */
    int bloom;            /* BLOOM_OFF, BLOOM_ON or BLOOM_AUTO (bloom.h): glow around light sources */
    int flicker;          /* flames and carried fire waver; off: they burn steady, for light-sensitive eyes */
    int shadows;          /* SHADOW_OFF, SHADOW_ON or SHADOW_AUTO (shadow.h): the sun's and moon's shadows */
    int sway; /* leaves and plants move in the wind; off: they stand still, for motion-sensitive eyes */
    int camera_distance; /* m from the head to a third-person camera */
    int collapse_camera; /* COLLAPSE_*: where the camera goes while the body is down or dead */
    int camera_side; /* CAM_SIDE_* in camera.h: the shoulder the view from behind looks over */
    int audio_output; /* AMBI_OUT_* (ambi_decode.h): 0 headphones, 1 stereo speakers, 2 5.1, 3 7.1 */
    int gpu; /* 0: the fastest GPU; N: Vulkan device N - 1, as --gpu numbers them */
} settings;

/* The camera while the player is unresponsive or dead: stays in the head,
 * follows the body from behind, or can be turned around the body. */
enum { COLLAPSE_OFF, COLLAPSE_BEHIND, COLLAPSE_LOOK };

#define SETTINGS_FOV_MIN 50
#define SETTINGS_FOV_MAX 110
#define SETTINGS_SENS_MIN 10
#define SETTINGS_SENS_MAX 300
#define SETTINGS_GUI_MAX 4
#define SETTINGS_RD_MIN 2
#define SETTINGS_RD_MAX 32
/* Values below SETTINGS_FPS_MIN (except 0, no limit) are raised to it. */
#define SETTINGS_FPS_MIN 20
#define SETTINGS_FPS_MAX 360
#define SETTINGS_CAM_MIN 2
#define SETTINGS_CAM_MAX 8
#define SETTINGS_GPU_MAX 65 /* --gpu's 0-64, plus one */

/* The values a fresh install starts with. */
void settings_default(settings *s);
/* Parses text into s (fields not mentioned keep their value). Returns the
 * number of keys applied. */
int settings_parse(settings *s, const char *text);
/* Writes the whole set as text; returns the length (always < cap). */
int settings_format(const settings *s, char *out, int cap);

/* The largest settings file read: the game writes ~300 bytes, and the
 * rest is room for comments a player adds. */
#define SETTINGS_MAX_FILE 65535

/* Reads path into s and returns the number of keys applied. Otherwise s
 * is unchanged and the result is SETTINGS_MISSING when there is no file
 * (saving creates one), or SETTINGS_UNUSABLE when there is one this build
 * cannot use: not a regular file (a symlink, say), unreadable, larger
 * than SETTINGS_MAX_FILE, or not empty yet without a single setting.
 * Saving must leave such a file alone: it is somebody's, and writing the
 * defaults over it would lose it. */
#define SETTINGS_MISSING (-1)
#define SETTINGS_UNUSABLE (-2)
int settings_load(settings *s, const char *path);
int settings_save(const settings *s, const char *path);

#endif
