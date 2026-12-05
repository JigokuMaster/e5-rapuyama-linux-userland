/*
 * hx_math.h - tiny math layer for the Hextris core.
 *
 * All game maths is single precision.  If your C library has no sinf/cosf/...
 * (some old embedded libms), compile with -DHX_DOUBLE_MATH and the macros fall
 * back to the double versions.
 */
#ifndef HX_MATH_H
#define HX_MATH_H

#include <math.h>

#define HX_PI       3.14159265358979f
#define HX_DEG2RAD  (HX_PI / 180.0f)
#define HX_SQRT3    1.73205081f

#ifdef HX_DOUBLE_MATH
#define HX_SIN(x)    ((float)sin((double)(x)))
#define HX_COS(x)    ((float)cos((double)(x)))
#define HX_POW(x, y) ((float)pow((double)(x), (double)(y)))
#define HX_FLOOR(x)  ((float)floor((double)(x)))
#define HX_CEIL(x)   ((float)ceil((double)(x)))
#else
#define HX_SIN(x)    sinf(x)
#define HX_COS(x)    cosf(x)
#define HX_POW(x, y) powf((x), (y))
#define HX_FLOOR(x)  floorf(x)
#define HX_CEIL(x)   ceilf(x)
#endif

#define HX_FABS(x)   ((x) < 0.0f ? -(x) : (x))

#endif /* HX_MATH_H */
