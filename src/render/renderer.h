/* Vulkan renderer tuned for low-end GPUs: 4-byte vertices in a few large
 * vertex pool buffers, back-facing face groups skipped per section, push
 * constants instead of uniform buffers, reversed-Z depth, no discard, CPU
 * frustum culling, fog.
 *
 * The baseline is Vulkan 1.0 with no optional features: render passes, a
 * fence per frame slot and 1.0 barriers. Where the device offers more, it
 * is used (gpucaps.h decides): multi-draw indirect (all terrain in one
 * call per pool block and pass), timeline semaphores, dynamic rendering
 * and synchronization2, a pipeline cache kept on disk, anisotropic
 * filtering, 1.4 host image copies, VK_EXT_memory_budget and GPU
 * timestamps. HM_VK_API and
 * HM_VK_DISABLE turn them off for testing the fallbacks. */
#ifndef HM_RENDERER_H
#define HM_RENDERER_H

#include "entity.h"
#include "lightfx.h"
#include "mathlib.h"
#include "physics.h"
#include "sky.h"
#include "ui.h"
#include "world.h"
#include <stdint.h>

typedef struct SDL_Window SDL_Window;

typedef struct {
    int vsync;
    int validate;
    int render_radius;
    int gpu_index;       /* -1: pick automatically */
    uint32_t pool_mb;    /* smallest vertex pool, in MB; 0: from the render radius alone */
    int screenshots;     /* a screenshot is planned: readable swapchain from the start */
    int filtering;       /* trilinear + up to 8x anisotropic minification (see renderer_set_filtering) */
    int smooth_light;    /* see renderer_set_smooth_light */
    int bloom;           /* BLOOM_OFF, BLOOM_ON or BLOOM_AUTO (bloom.h) */
    int shadows;         /* SHADOW_OFF, SHADOW_ON or SHADOW_AUTO (shadow.h) */
    /* Pipeline cache file, kept between runs so pipelines build faster.
     * NULL: "hemalith.pipelines" in the working directory; "": none. */
    const char *pipeline_cache;
} render_opts;

#define RENDER_MAX_ENTS 2048
#define RENDER_MAX_VIEW_MODEL 26 /* both arms and a held item model (VIEWMODEL_MAX) */

typedef struct {
    dvec3 eye;
    float yaw, pitch, fov;
    float roll;          /* radians about the view axis */
    /* Game entities: ents[0, ent_opaque) are opaque, the next ent_trans
     * are blended (cards with transparent texels, crack overlays). */
    const entity_instance *ents;
    int ent_opaque, ent_trans;
    /* The first-person arm and held item, in view space (x right, y up,
     * -z forward), drawn last over a cleared depth buffer. */
    const entity_instance *view_model; /* at most RENDER_MAX_VIEW_MODEL */
    int view_model_count;
    float time;          /* s, drives animated textures */
    int sway;            /* leaves and plants move in the wind (the setting) */
    float daylight;      /* 0 night .. 1 noon: scales the light */
    float sky[3];        /* sky and fog colour; all zero: the default day sky */
    float fog[3];        /* the fog's own colour when it differs from the sky's (lightfx_fog); all zero: the sky's */
    lightfx_frame lfx;   /* sky colour, sun, held light and floor for the block shaders; all zero: daylight alone */
    float sun_dir[3]; /* toward the sun, a unit vector (thermo_sun): the sky's glow; zero: none */
    float stars;         /* how much of the night sky shows, 0..1 (sky_visibility); 0 draws no stars or moon */
    quat star_rot;       /* the star field's orientation (sky_rotation) */
    sky_star moon;       /* sky_moon */
    int has_selection;
    ipos selection;
    int underwater;
    float under_fog[3]; /* inside a liquid: the colour it fades to (fluid_view) */
    float under_range;  /* and the distance to full fade, m */
    int hide_crosshair;
    /* Blurred and double vision, 0..1 (health_senses): the world is drawn
     * filtered, under a sharp crosshair and overlay; both 0 draws it
     * straight to the screen. */
    float blur, doubled;
    /* What a failing brain or a drowsy one takes from the eyes, 0..1
     * (health_senses): colour, the edges of the view and light. */
    float grey, tunnel, dim;
    /* Passing out, 0..1 (health_senses): the uneven dark closing in, the
     * beat it pulses with, and the dreams of a starved brain. */
    float ragged, beat, dream;
    float slow_time; /* s, wraps daily: the post pass's slow noise, which an hourly wrap would make jump */
    int ui_quads;        /* overlay quads written to renderer_ui_buffer() this frame */
} render_view;

typedef struct {
    int sections_drawn;
    int draw_calls;       /* vkCmdDraw* calls recorded */
    int indirect_draws;   /* draws inside those calls issued by multi-draw indirect */
    int occluded; /* sections in view that occlusion culling hid */
    uint32_t quads;
    uint32_t pool_used_kb, pool_total_kb;
    float cpu_ms;         /* CPU time renderer_end_frame took to record and submit (not the present) */
    float gpu_ms;         /* GPU time of a recent frame, from timestamps; 0 when unsupported */
    /* Device-local memory in use by this process and the budget the driver
     * grants it (VK_EXT_memory_budget), in MiB; both 0 when unknown. */
    uint32_t vram_used_mb, vram_budget_mb;
} render_stats;

typedef struct renderer renderer;

/* Creates the instance, device, swapchain, pipelines and GPU resources for
 * win. There is no error return: a Vulkan failure at start-up is fatal
 * (log_fatal), since the game cannot run without a device. */
renderer *renderer_create(SDL_Window *win, const render_opts *o);
/* Waits for the GPU and frees everything; NULL is ignored. */
void renderer_destroy(renderer *r);

/* Installs the mesh upload/free hooks on the world. */
void renderer_bind_world(renderer *r, world *w);
/* Follows a world_set_radius between frames: fog, culling and, when its
 * size steps, the light atlas (moved over with every section's light)
 * and the pipelines built around it. */
void renderer_set_radius(renderer *r, const world *w);

/* Waits for the frame slot and acquires an image. Returns 0 when the frame
 * should be skipped (minimised window, swapchain rebuilt). Mesh uploads
 * (jobs_poll) must happen between begin and end. */
int renderer_begin_frame(renderer *r);
void renderer_end_frame(renderer *r, const world *w, const physics *ph, const render_view *v, double alpha);

/* The overlay vertex buffer for the current frame (mapped, write-only), valid
 * between a successful renderer_begin_frame() and renderer_end_frame().
 * Returns NULL, with *max_quads 0, when no frame is active. */
ui_vertex *renderer_ui_buffer(renderer *r, int *max_quads, int *fb_w, int *fb_h);

/* Saves the next presented frame to path as a binary PPM. The first
 * request rebuilds the swapchain so its images can be read back. */
void renderer_request_screenshot(renderer *r, const char *path);
/* The framebuffer changed size: the swapchain is rebuilt next frame. */
void renderer_on_resize(renderer *r);
/* Switches between FIFO (FIFO_RELAXED where offered) and the fastest mode;
 * rebuilds the swapchain. */
void renderer_set_vsync(renderer *r, int on);
/* Terrain texture minification: 0 nearest texel of the nearest mip (sharp,
 * shimmers at a distance), 1 trilinear with up to 8x anisotropy where
 * supported. Magnification stays nearest either way (pixel art up close).
 * Takes effect with the next frame recorded; frames in flight keep theirs. */
void renderer_set_filtering(renderer *r, int enabled);
/* On, light blends across each face from the cells around its corners; off,
 * a face takes the light of the cell in front of it, in flat steps. */
void renderer_set_smooth_light(renderer *r, int enabled);
/* BLOOM_OFF, BLOOM_ON or BLOOM_AUTO, which keeps bloom on where the GPU's
 * timestamps show it costing under BLOOM_BUDGET_MS (off without them). */
void renderer_set_bloom(renderer *r, int mode);
/* SHADOW_OFF, SHADOW_ON or SHADOW_AUTO, which keeps the sun's shadow map
 * where the GPU draws it under SHADOW_BUDGET_MS; none without
 * GPUCAP_SHADOW. */
void renderer_set_shadows(renderer *r, int mode);
const char *renderer_device_name(const renderer *r);
/* The GPUs that can draw to the window, in Vulkan's order: their names
 * and device indices (as --gpu takes them). Returns how many, at most max. */
#define RENDER_MAX_GPUS 8
int renderer_gpus(const renderer *r, const char **names, int *ids, int max);
/* "Vulkan 1.3: multi-draw indirect, dynamic rendering, ...": the API
 * version in use and the optional features the renderer turned on. */
const char *renderer_api_string(const renderer *r);
render_stats renderer_stats(const renderer *r);

#endif
