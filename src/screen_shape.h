/* SPDX-License-Identifier: GPL-3.0-or-later
 * The picture's shape on a screen that is not 16:9 (docs/mt/screen-shape.md). Pure rules, used by the runtime
 * (runtime_shape.c, the game's cameras), the GPU library (the game's 2D, the presenter) and the tests; the app has
 * the same in ScreenShape.java. The game draws into 1920x1080 targets whatever the shape: the camera is given the
 * screen's shape, the finished picture is stretched to the screen, and the 2D is squeezed so that the stretch leaves
 * it in its proportions. */
#ifndef BB_SCREEN_SHAPE_H
#define BB_SCREEN_SHAPE_H
#include <math.h>
#include <stdint.h>

/* Shapes past these get bars: a portrait screen narrower than 3:4 would need more than 100 degrees of view up and
 * down, a screen wider than 32:9 more than 120 degrees to the sides, where the edges are pulled far apart. */
#define BB_SHAPE_NARROWEST (3.0 / 4.0)
#define BB_SHAPE_WIDEST (32.0 / 9.0)

/* The shape shown on a screen of width x height, as a multiple of 16:9 (below 1: taller). 1 exactly within 1 %,
 * and for no size: then nothing at all is changed. */
static inline float bb_shape_k(uint32_t width, uint32_t height) {
    if (!width || !height) return 1.0f;
    double shape = (double)width / height;
    if (shape < BB_SHAPE_NARROWEST) shape = BB_SHAPE_NARROWEST;
    if (shape > BB_SHAPE_WIDEST) shape = BB_SHAPE_WIDEST;
    const double k = shape / (16.0 / 9.0);
    return fabs(k - 1.0) < 0.01 ? 1.0f : (float)k;
}
/* The camera's vertical field of view in degrees: taller than 16:9 it widens so that the width of view stays. */
static inline float bb_shape_fovy(float fovy, float k) {
    const double rad = 3.14159265358979323846 / 180.0;
    return k < 1.0f ? (float)(2.0 * atan(tan(fovy * rad / 2.0) / k) / rad) : fovy;
}
/* What the game worked out as a place on its 1920x1080 screen with the changed camera, back to where it would be
 * with its own: the 2D is squeezed afterwards, which does the change the camera did. */
static inline float bb_shape_screen_x(float x, float k) { return k > 1.0f ? 960.0f + (x - 960.0f) * k : x; }
static inline float bb_shape_screen_y(float y, float k) { return k < 1.0f ? 540.0f + (y - 540.0f) / k : y; }
/* The 2D's squeeze about the middle of the screen (1 or less). */
static inline float bb_shape_squeeze_x(float k) { return k > 1.0f ? 1.0f / k : 1.0f; }
static inline float bb_shape_squeeze_y(float k) { return k < 1.0f ? k : 1.0f; }
#endif
