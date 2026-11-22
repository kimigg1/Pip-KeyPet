/* Puglik's eye animation and display pose, shared by simulator and firmware. */
#pragma once

#include "moods.h"

enum { PUG_EYE_WAKE = PIP_MOOD_COUNT, PUG_EYE_BLINK, PUG_EYE_SETTLE, PUG_EYE_GLANCE, PUG_EYE_COUNT };

typedef struct {
    float x, y, width, height;    /* centre and half size in pixels */
    float opening, slope, tilt, smile, sleepy, blink;
    float pupil_x, pupil_y, pupil_size;
} pug_eye_t;

typedef struct {
    int clip;
    float age;                    /* seconds since the clip started */
    pug_eye_t from[2];            /* pose at the start of the blend */
} pug_motion_t;

/* Values of touch_x/y point toward a real touch / notification, in -1..1.
   head_x/y are the slower following motion, in the same coordinate system. */
void pug_motion(pug_motion_t *state, pug_eye_t eyes[2], int clip, float dt, float seconds,
                int size, float blink, float wink, float touch_x, float touch_y,
                float head_x, float head_y, float roll, float squash);
