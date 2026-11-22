#include "pug_motion.h"
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define TAU 6.283185307f
typedef struct { float x, y, open, roll, gap; } pose_t;
typedef struct { uint8_t time, pose; } beat_t;
typedef struct {
    float height, width, tilt, curve, asymmetry;
    uint8_t count;
    beat_t beats[10];
} clip_t;
#include "pug_poses.inc"

_Static_assert(sizeof clips / sizeof clips[0] == PUG_EYE_COUNT, "missing Puglik clips");

static float clamp(float x, float lo, float hi) { return fmaxf(lo, fminf(x, hi)); }
static float mix(float a, float b, float t) { return a + (b - a) * t; }
static float ease(float x)
{
    x = clamp(x, 0, 1);
    return x * x * (3 - 2 * x);
}
static float hold(float t, float a, float b, float c, float d)
{
    return ease((t - a) / (b - a)) * (1 - ease((t - c) / (d - c)));
}
static float lid(float t, float start, float duration)
{
    return hold(t, start, start + .28f * duration, start + .41f * duration, start + duration);
}
static pose_t sample(const clip_t *clip, float t)
{
    float time = clamp(t, 0, 1) * 100;
    beat_t a = {0, POSE_REST}, b = {100, POSE_REST};
    for (unsigned j = 0; j < clip->count; j++) {
        if (time <= clip->beats[j].time) { b = clip->beats[j]; break; }
        a = clip->beats[j];
    }
    float k = ease((time - a.time) / (b.time - a.time));
    pose_t p = poses[a.pose], q = poses[b.pose];
    return (pose_t){mix(p.x, q.x, k), mix(p.y, q.y, k), mix(p.open, q.open, k),
                    mix(p.roll, q.roll, k), mix(p.gap, q.gap, k)};
}

static void blend(pug_eye_t *out, const pug_eye_t *a, const pug_eye_t *b, float k)
{
#define COMPONENT(field) out->field = mix(a->field, b->field, k);
    COMPONENT(x) COMPONENT(y) COMPONENT(width) COMPONENT(height)
    COMPONENT(opening) COMPONENT(slope) COMPONENT(tilt) COMPONENT(smile)
    COMPONENT(sleepy) COMPONENT(blink) COMPONENT(pupil_x) COMPONENT(pupil_y) COMPONENT(pupil_size)
#undef COMPONENT
}

void pug_motion(pug_motion_t *s, pug_eye_t eyes[2], int kind, float dt, float seconds,
                int size, float blink, float wink, float touch_x, float touch_y,
                float head_x, float head_y, float roll, float squash)
{
    bool first = eyes[0].width <= 0;
    if (first || s->clip != kind) {
        memcpy(s->from, eyes, sizeof s->from);
        s->age = 0;
        s->clip = kind;
    }
    s->age += dt;
    const clip_t *clip = &clips[kind];
    bool transition = kind == PUG_EYE_WAKE || kind == PUG_EYE_SETTLE;
    if (!transition && s->age >= 2 * seconds) s->age -= seconds;
    float progress = s->age / seconds;
    float t = transition ? clamp(progress, 0, 1) : progress - floorf(progress);
    float breath = sinf(TAU * t);
    float px = size / 384.0f;
    float alpha = first ? 1 : ease(s->age / .15f);
    squash = clamp(squash, -.22f, .22f);
    for (int i = 0; i < 2; i++) {
        float side = i ? 1 : -1;
        pose_t p = sample(clip, t - .017f - i * .005f);
        pose_t lag = sample(clip, t - .042f - i * .004f);
        pose_t gaze = sample(clip, t - i * .002f);
        float dx = .88f * p.x + .22f * (p.x - lag.x), dy = .81f * p.y + .22f * (p.y - lag.y);
        if (kind == PUG_EYE_GLANCE && (touch_x != 0 || touch_y != 0)) {
            gaze.x = gaze.y = dx = dy = p.roll = 0;
        } else if (kind == PIP_NEUTRAL) {
            gaze.x = 20 * hold(t, .16f, .185f, .41f, .449f) - 6 * hold(t, .51f, .54f, .65f, .69f);
            gaze.y = -7 * hold(t, .16f, .19f, .41f, .45f);
            dx *= .50f;
            dy *= .48f;
        } else if (kind == PIP_DIZZY) {
            gaze.x += 20 * sinf(TAU * t * 2);
            gaze.y += 13 * cosf(TAU * t * 2);
        }
        if (kind == PIP_AFRAID || kind == PIP_SICK || kind == PIP_RAGE || kind == PIP_NERVOUS || kind == PIP_FURIOUS)
            dx += 2 * hold(t, .49f, .54f, .69f, .85f) * sinf(TAU * t * (kind == PIP_RAGE ? 16 : 11));
        float opening = clip->height * p.open + clip->asymmetry * i;
        float smile = fmaxf(0, clip->curve), sleepy = fmaxf(0, -clip->curve);
        float wide = 1;
        if (transition || kind == PIP_ASLEEP) {
            float u = kind == PUG_EYE_WAKE ? t : 1 - t;
            wide = kind == PIP_ASLEEP ? 0 : ease((u - .10f - i * .066f) / .67f) * (1 - .66f * lid(u, .33f, .18f));
            opening = mix(.075f, 1, wide);
            sleepy = 1 - wide;
            dy = mix(4, 0, wide) + breath * .88f;
        }
        float closure = 0;
        if (!transition && kind != PIP_ASLEEP && kind != PIP_SHOCKED && kind != PIP_EXHAUSTED) {
            closure = fmaxf(blink, lid(t, .63f + (kind % 7) * .024f + i * .003f, .041f + (kind % 4) * .003f));
            if (kind == PUG_EYE_BLINK || kind == PIP_NERVOUS) closure = fmaxf(closure, lid(t, .31f + i * .002f, .039f));
            if (i) {
                closure = fmaxf(closure, wink);
                if (kind == PIP_CHEEKY || kind == PIP_PINKEYE || kind == PIP_SKEPTICAL || kind == PIP_ANNOYED)
                    closure = fmaxf(closure, lid(t, .31f, .128f));
            }
        }

        float dot = 11.5f * (1 + .10f * (gaze.open - 1));
        if (kind == PIP_AFRAID || kind == PIP_SURPRISED || kind == PIP_SHOCKED) dot *= .79f;
        if (kind == PIP_LOVE || kind == PIP_COMFY || kind == PIP_SHY) dot *= 1.15f;
        pug_eye_t e = {
            .x = size * .5f + px * (side * (55 + p.gap * .72f) + dx + 18 * head_x * wide),
            .y = size * .5f + px * (-side * 11 * wide + dy + breath * .8f + side * (p.roll * .59f + roll * 27) + 16 * head_y * wide),
            .width = px * 47 * clip->width * (1 + .07f * (1 - p.open) - .35f * squash),
            .height = px * 42 * (1 + .13f * (p.open - lag.open) + .50f * squash),
            .opening = clamp(opening, .035f, 1.42f),
            .slope = p.roll * .009f + side * clip->tilt * .008f + roll * .24f,
            .tilt = side * -clip->tilt * .017f, .smile = smile, .sleepy = sleepy, .blink = closure,
            .pupil_x = px * (-side * 7 + wide * (.72f * gaze.x + 22 * touch_x)),
            .pupil_y = px * (4 + wide * (.69f * gaze.y + gaze.roll * side * .09f + 18 * touch_y)),
            .pupil_size = px * dot,
        };
        blend(&eyes[i], &s->from[i], &e, alpha);
    }
}
