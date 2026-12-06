/* The muscle view (F4): a figure drawn as its muscles instead of its flesh,
 * every muscle's path (muscle.h) a thin box per straight piece, thicker
 * the stronger the muscle, coloured green to red. In the strength mode the
 * colour is what each muscle can still give (green fresh, red spent or
 * paralysed); in the effort mode, how hard it is working now (green at
 * rest, red flat out). A debugging aid for the muscle model.
 *
 * It only draws: the pose comes from avatar.c, the state from the body's
 * muscles, and it changes neither. */
#ifndef HM_MUSCLE_VIEW_H
#define HM_MUSCLE_VIEW_H

#include "avatar.h"
#include "entity.h"
#include "muscle.h"

typedef enum { MV_OFF, MV_STRENGTH, MV_EFFORT, MV_MODES } muscle_view_mode;

/* The colour 0xRRGGBB for v (0..1): green at 1, yellow at a half, red at 0. */
uint32_t muscle_view_colour(float v);

/* Each muscle's value for the mode, 1 good to 0 bad, from the body's
 * muscles and command; with no muscles yet (the body never went physical)
 * every muscle is fresh and at rest. out holds MU_COUNT. */
void muscle_view_values(muscle_view_mode mode, const muscles *mu, const muscle_cmd *cmd, float *out);

/* The muscles of a figure posed as pose (avatar_pose_get) with its feet at
 * feet (relative to the camera), coloured by value (MU_COUNT of them):
 * writes up to max instances and returns how many. */
int muscle_view_build(const avatar_pose *pose, const float feet[3], const float *value, entity_instance *out, int max);

/* Turns n of a figure's flesh boxes (avatar_build) into a faint glassy
 * ghost of it, drawn blended over the muscles: without the outline of the
 * head and belly the muscles alone read as a squat figure, the belly's
 * broad sheets being single lines. */
#define MUSCLE_VIEW_GHOST 0xC8D4DCu
void muscle_view_ghost(entity_instance *e, int n);

#endif
