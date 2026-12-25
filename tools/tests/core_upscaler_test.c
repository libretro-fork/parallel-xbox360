/* The upscaler's factor, jitter, camera map and capture constants. C89. */
#include "libretro/core_upscaler.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The capture shader's push constants. */
typedef char capture_is_128_bytes[sizeof(xe_upscaler_capture) == 128 ? 1 : -1];

static int failures;
#define CHECK(condition) do { if (!(condition)) { \
   printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); failures++; } } while (0)

static unsigned long seed = 12345;
static double rnd(void)
{
   seed = (seed * 1103515245ul + 12345ul) & 0xfffffffful;
   return (double)((seed >> 8) & 0xfffffful) / 16777216.0;
}

/* Row-major 4x4. */
static void mul(const double *a, const double *b, double *out)
{
   int i, j, k;
   double r[16];
   for (i = 0; i < 4; i++)
      for (j = 0; j < 4; j++)
      {
         r[i * 4 + j] = 0;
         for (k = 0; k < 4; k++) r[i * 4 + j] += a[i * 4 + k] * b[k * 4 + j];
      }
   memcpy(out, r, sizeof(r));
}

static void identity(double *m)
{
   int i;
   for (i = 0; i < 16; i++) m[i] = (i % 5) == 0 ? 1.0 : 0.0;
}

static void translate(double *m, double x, double y, double z)
{
   identity(m);
   m[3] = x; m[7] = y; m[11] = z;
}

static void rotate_y(double *m, double angle)
{
   identity(m);
   m[0] = cos(angle); m[2] = sin(angle);
   m[8] = -sin(angle); m[10] = cos(angle);
}

/* Direct3D: x, y in -w..w, z in 0..w, looking down +z. */
static void perspective(double *m, double fov, double aspect, double zn, double zf)
{
   const double f = 1.0 / tan(fov * 0.5);
   memset(m, 0, 16 * sizeof(double));
   m[0] = f / aspect;
   m[5] = f;
   m[10] = zf / (zf - zn);
   m[11] = -zn * zf / (zf - zn);
   m[14] = 1.0;
}

static void camera(double *view_projection, double x, double z, double yaw)
{
   double t[16], r[16], p[16];
   translate(t, -x, -1.5, -z);
   rotate_y(r, -yaw);
   perspective(p, 1.0, 16.0 / 9.0, 0.1, 500.0);
   mul(r, t, t);
   mul(p, t, view_projection);
}

static void clip_of(const double *m, const double *point, float *clip)
{
   int i;
   for (i = 0; i < 4; i++)
      clip[i] = (float)(m[i * 4] * point[0] + m[i * 4 + 1] * point[1] +
          m[i * 4 + 2] * point[2] + m[i * 4 + 3]);
}

#define DRAWS 3000
#define VERTICES 5 /* four probes and one that is not a probe */
static double points[DRAWS][VERTICES][3];
static double velocity[DRAWS][3];
static xe_upscaler_viewport viewport;

static void make_scene(int flat)
{
   int d, v, c;
   for (d = 0; d < DRAWS; d++)
   {
      const double cx = rnd() * 60.0 - 30.0, cy = rnd() * 6.0, cz = 8.0 + rnd() * 80.0;
      for (v = 0; v < VERTICES; v++)
      {
         points[d][v][0] = cx + rnd() * 2.0 - 1.0;
         points[d][v][1] = flat ? 0.0 : cy + rnd() * 2.0 - 1.0;
         points[d][v][2] = cz + rnd() * 2.0 - 1.0;
      }
      for (c = 0; c < 3; c++) velocity[d][c] = rnd() * 0.6 - 0.3;
   }
}

/* A frame's draws: every @moving-th draw moved by itself by @t. @first..@last. */
static void draw_frame(xe_upscaler_tracker *tracker, const double *view_projection,
    int first, int last, int moving, double t, uint64_t salt)
{
   int d, v, c;
   for (d = first; d < last; d++)
   {
      float *q = xe_upscaler_tracker_draw(tracker,
          xe_upscaler_signature(salt + (uint64_t)(d % 97), 7, 300 + (uint32_t)(d % 5), 4));
      if (!q) continue;
      for (v = 0; v < XE_UPSCALER_PROBES; v++)
      {
         double point[3];
         float clip[4];
         for (c = 0; c < 3; c++)
            point[c] = points[d][v][c] + (moving && d % moving == 0 ? velocity[d][c] * t : 0.0);
         clip_of(view_projection, point, clip);
         xe_upscaler_probe(&viewport, clip, q + v * 4);
      }
   }
}

/* The largest error, in pixels, of where @map says the still draws'
 * fifth vertex was. */
static double map_error(const double *map, const double *now, const double *then, int moving)
{
   double worst = 0.0;
   int d, i;
   for (d = 0; d < DRAWS; d++)
   {
      float clip[4], q_now[4], q_then[4];
      double p[4], x, y, error;
      if (moving && d % moving == 0) continue;
      clip_of(now, points[d][4], clip);
      if (clip[3] < 0.5f) continue;
      xe_upscaler_probe(&viewport, clip, q_now);
      clip_of(then, points[d][4], clip);
      if (clip[3] < 0.5f) continue;
      xe_upscaler_probe(&viewport, clip, q_then);
      /* as the capture pass has it: (X, Y, depth, 1) */
      x = q_now[0] / q_now[3];
      y = q_now[1] / q_now[3];
      for (i = 0; i < 4; i++)
         p[i] = map[i * 4] * x + map[i * 4 + 1] * y +
             map[i * 4 + 2] * (q_now[2] / q_now[3]) + map[i * 4 + 3];
      error = fabs(p[0] / p[3] - q_then[0] / q_then[3]);
      if (error > worst) worst = error;
      error = fabs(p[1] / p[3] - q_then[1] / q_then[3]);
      if (error > worst) worst = error;
   }
   return worst;
}

/* A frontend as RetroArch is with DLSS: no request before it has shown a
 * frame and its loader thread is done, @loads_in frames later. */
typedef struct frontend { unsigned shown, loads_in; uint64_t now; } frontend;
static unsigned start_game(frontend *f, unsigned frame_ms, unsigned *runs)
{
   xe_upscaler_hold hold;
   xe_upscaler_range range;
   unsigned factor = 0;
   int running = 0, answered;
   memset(&hold, 0, sizeof(hold));
   memset(&range, 0, sizeof(range));
   *runs = 0;
   for (;;)
   {
      answered = f->shown && f->shown >= f->loads_in;
      if (answered)
      {
         range.want_width = 2970; range.min_width = 1707; range.min_height = 960;
         range.max_width = 5120; range.max_height = 2880;
         factor = xe_upscaler_factor(&range, 1280, 720, 4);
      }
      if (!xe_upscaler_hold_on(&hold, answered, running, f->now)) return factor;
      running = 1;
      (*runs)++;
      f->shown++;
      f->now += frame_ms;
   }
}

static void test_start(void)
{
   frontend f;
   unsigned runs;
   /* 1280 wide is under what DLSS takes for 5120: the game that starts
    * before the answer is never upscaled. */
   f.shown = 0; f.loads_in = 1; f.now = 0;
   CHECK(start_game(&f, 16, &runs) == 2 && runs == 1);
   f.shown = 0; f.loads_in = 90; f.now = (uint64_t)-300; /* (the clock wraps) */
   CHECK(start_game(&f, 16, &runs) == 2 && runs == 90);
   /* One that has it at once holds nothing back. */
   f.shown = 5; f.loads_in = 1; f.now = 7;
   CHECK(start_game(&f, 16, &runs) == 2 && runs == 0);
   /* One that never answers gets its game all the same. */
   f.shown = 0; f.loads_in = 1000000; f.now = 1;
   CHECK(start_game(&f, 100, &runs) == 0 && runs == XE_UPSCALER_HOLD_MS / 100 + 1);
}

static void test_factor(void)
{
   xe_upscaler_range range;
   range.want_width = 2560; range.min_width = 640; range.min_height = 360;
   range.max_width = 3840; range.max_height = 2160;
   CHECK(xe_upscaler_factor(&range, 1280, 720, 7) == 2);
   range.want_width = 1920; /* 1280 and 2560 as near: the larger */
   CHECK(xe_upscaler_factor(&range, 1280, 720, 7) == 2);
   range.want_width = 1280;
   CHECK(xe_upscaler_factor(&range, 1280, 720, 7) == 1);
   range.want_width = 3840;
   CHECK(xe_upscaler_factor(&range, 1280, 720, 7) == 3);
   CHECK(xe_upscaler_factor(&range, 1280, 720, 2) == 2);
   range.max_width = 1000;
   CHECK(xe_upscaler_factor(&range, 1280, 720, 7) == 0);
   range.max_width = 3840; range.min_width = 5000;
   CHECK(xe_upscaler_factor(&range, 1280, 720, 3) == 0);
   CHECK(xe_upscaler_factor(&range, 0, 720, 3) == 0);
   CHECK(xe_upscaler_factor(NULL, 1280, 720, 3) == 0);
}

static void test_jitter(void)
{
   float x, y, x2, y2, sum_x = 0.f, sum_y = 0.f;
   unsigned i, phase;
   CHECK(xe_upscaler_jitter_phase(3840, 3840) == 8);
   CHECK(xe_upscaler_jitter_phase(3840, 1920) == 32);
   CHECK(xe_upscaler_jitter_phase(3840, 1280) == 64);
   CHECK(xe_upscaler_jitter_phase(0, 0) == 8);
   phase = 32;
   for (i = 0; i < phase; i++)
   {
      xe_upscaler_jitter(i, phase, &x, &y);
      CHECK(x >= -0.5f && x < 0.5f && y >= -0.5f && y < 0.5f);
      xe_upscaler_jitter(i + phase, phase, &x2, &y2);
      CHECK(x == x2 && y == y2);
      sum_x += x; sum_y += y;
   }
   CHECK(fabs(sum_x / phase) < 0.05 && fabs(sum_y / phase) < 0.05);
   xe_upscaler_jitter(5, 0, &x, &y);
   CHECK(x == 0.f && y == 0.f);
   xe_upscaler_control_store(1, 32);
   CHECK(xe_upscaler_control_load() == (XE_UPSCALER_WANTED | 32u));
   xe_upscaler_control_store(0, 32);
   CHECK(xe_upscaler_control_load() == 0);
   /* the texture LOD bias: quarter levels below zero, bounded */
   CHECK(xe_upscaler_lod_bias_quarters(0.0f) == 0 && xe_upscaler_lod_bias_quarters(0.75f) == 0);
   CHECK(xe_upscaler_lod_bias_quarters(-1.0f) == 4 && xe_upscaler_lod_bias_quarters(-2.0f) == 8);
   CHECK(xe_upscaler_lod_bias_quarters(-1.585f) == 6 && xe_upscaler_lod_bias_quarters(-0.1f) == 0);
   CHECK(xe_upscaler_lod_bias_quarters(-2.585f) == 10 && xe_upscaler_lod_bias_quarters(-100.0f) == 15);
   CHECK(xe_upscaler_lod_bias_quarters((float)(0.0 * HUGE_VAL)) == 0);
   CHECK(xe_upscaler_lod_bias_load() == 0);
   xe_upscaler_lod_bias_store(6);
   CHECK(xe_upscaler_lod_bias_load() == 6);
   xe_upscaler_lod_bias_store(99);
   CHECK(xe_upscaler_lod_bias_load() == XE_UPSCALER_LOD_BIAS_MAX);
   xe_upscaler_lod_bias_store(0);
}

static void test_probe(void)
{
   float clip[4], q[4];
   clip[0] = 0.f; clip[1] = 0.f; clip[2] = 1.f; clip[3] = 4.f;
   xe_upscaler_probe(&viewport, clip, q);
   CHECK(fabs(q[0] / q[3] - 1280.0) < 1e-3 && fabs(q[1] / q[3] - 720.0) < 1e-3);
   CHECK(fabs(q[2] / q[3] - 0.25) < 1e-6 && q[3] == 4.f);
   clip[0] = -4.f; clip[1] = 4.f; /* left, and up in clip space: the top */
   xe_upscaler_probe(&viewport, clip, q);
   CHECK(fabs(q[0] / q[3]) < 1e-3 && fabs(q[1] / q[3]) < 1e-3);
}

static void test_map(void)
{
   xe_upscaler_tracker *tracker = xe_upscaler_tracker_new();
   double a[16], b[16], c[16], map[16], error;
   unsigned flags, matched, agreeing, frame;
   int i;
   CHECK(tracker != NULL);
   if (!tracker) return;
   make_scene(0);
   camera(a, 0.0, 0.0, 0.0);
   camera(b, 0.4, 0.3, 0.02);
   camera(c, 0.9, 0.5, 0.05);

   /* the first frame follows nothing */
   draw_frame(tracker, a, 0, DRAWS, 0, 0.0, 0);
   flags = xe_upscaler_tracker_solve(tracker, 0.25, map, &matched, &agreeing);
   CHECK(flags == 0 && matched == 0 && map[0] == 1.0 && map[3] == 0.0);
   /* (twice more: the rate settles on this many draws) */
   for (frame = 0; frame < 2; frame++)
   {
      xe_upscaler_tracker_next_frame(tracker, 0);
      draw_frame(tracker, a, 0, DRAWS, 0, 0.0, 0);
   }
   /* nothing moved */
   flags = xe_upscaler_tracker_solve(tracker, 0.25, map, &matched, &agreeing);
   CHECK(flags == (XE_UPSCALER_SOLVED | XE_UPSCALER_STILL));
   CHECK(matched >= 400 && matched <= 2048 && agreeing == matched);
   for (i = 0; i < 16; i++) CHECK(map[i] == ((i % 5) == 0 ? 1.0 : 0.0));

   /* the camera moved */
   xe_upscaler_tracker_next_frame(tracker, 0);
   draw_frame(tracker, b, 0, DRAWS, 0, 0.0, 0);
   flags = xe_upscaler_tracker_solve(tracker, 0.25, map, &matched, &agreeing);
   error = map_error(map, b, a, 0);
   printf("camera: matched %u agreeing %u error %.5f px\n", matched, agreeing, error);
   CHECK(flags == XE_UPSCALER_SOLVED && agreeing * 100 >= matched * 99 && error < 0.05);

   /* ...and so did four draws in ten, each its own way */
   xe_upscaler_tracker_next_frame(tracker, 0);
   draw_frame(tracker, c, 0, DRAWS, 0, 0.0, 0);
   xe_upscaler_tracker_solve(tracker, 0.25, map, NULL, NULL);
   xe_upscaler_tracker_next_frame(tracker, 0);
   draw_frame(tracker, b, 0, DRAWS, 2, 1.0, 0);
   flags = xe_upscaler_tracker_solve(tracker, 0.25, map, &matched, &agreeing);
   error = map_error(map, b, c, 2);
   printf("half moving: matched %u agreeing %u error %.5f px\n", matched, agreeing, error);
   CHECK(flags == XE_UPSCALER_SOLVED && agreeing * 100 >= matched * 45 &&
       agreeing * 100 <= matched * 60 && error < 0.05);

   /* a cut: other draws */
   xe_upscaler_tracker_next_frame(tracker, 0);
   draw_frame(tracker, a, 0, DRAWS, 0, 0.0, 1000);
   flags = xe_upscaler_tracker_solve(tracker, 0.25, map, &matched, &agreeing);
   CHECK(flags == 0 && matched == 0 && map[0] == 1.0 && map[5] == 1.0 && map[3] == 0.0);

   /* a reset forgets the frame before */
   xe_upscaler_tracker_next_frame(tracker, 1);
   draw_frame(tracker, a, 0, DRAWS, 0, 0.0, 1000);
   CHECK(xe_upscaler_tracker_solve(tracker, 0.25, map, &matched, NULL) == 0 && matched == 0);

   /* two passes a frame (tiles), each solved by itself */
   xe_upscaler_tracker_next_frame(tracker, 0);
   draw_frame(tracker, a, 0, DRAWS / 2, 0, 0.0, 1000);
   flags = xe_upscaler_tracker_solve(tracker, 0.25, map, &matched, NULL);
   CHECK(flags == (XE_UPSCALER_SOLVED | XE_UPSCALER_STILL) && matched > 0);
   draw_frame(tracker, a, DRAWS / 2, DRAWS, 0, 0.0, 1000);
   flags = xe_upscaler_tracker_solve(tracker, 0.25, map, &agreeing, NULL);
   CHECK(flags == (XE_UPSCALER_SOLVED | XE_UPSCALER_STILL) && agreeing > 0);
   CHECK(xe_upscaler_tracker_solve(tracker, 0.25, map, &matched, NULL) == 0 && matched == 0);

   /* a dropped draw leaves no probes */
   xe_upscaler_tracker_next_frame(tracker, 1);
   xe_upscaler_tracker_next_frame(tracker, 1);
   CHECK(xe_upscaler_tracker_draw(tracker, 42) != NULL);
   xe_upscaler_tracker_drop(tracker);
   xe_upscaler_tracker_next_frame(tracker, 0);
   CHECK(xe_upscaler_tracker_draw(tracker, 42) != NULL);
   xe_upscaler_tracker_drop(tracker);
   CHECK(xe_upscaler_tracker_solve(tracker, 0.25, map, &matched, NULL) == 0 && matched == 0);

   /* flat draws (the ground): no draw's probes span space and neither do
    * four draws'; the map found holds on the plane to within the
    * tolerance it was found with */
   make_scene(1);
   xe_upscaler_tracker_next_frame(tracker, 1);
   draw_frame(tracker, a, 0, 200, 0, 0.0, 0);
   xe_upscaler_tracker_next_frame(tracker, 0);
   draw_frame(tracker, b, 0, 200, 0, 0.0, 0);
   flags = xe_upscaler_tracker_solve(tracker, 0.25, map, &matched, &agreeing);
   error = map_error(map, b, a, 0);
   printf("flat: matched %u agreeing %u error %.5f px\n", matched, agreeing, error);
   CHECK(flags == XE_UPSCALER_SOLVED && agreeing * 100 >= matched * 95 && error < 0.25);

   /* more signatures than are counted: no crash, the rest untracked */
   xe_upscaler_tracker_next_frame(tracker, 1);
   for (i = 0; i < 20000; i++)
      xe_upscaler_tracker_draw(tracker, xe_upscaler_signature((uint64_t)i, 1, 3, 4));
   xe_upscaler_tracker_next_frame(tracker, 0);
   xe_upscaler_tracker_free(tracker);
   xe_upscaler_tracker_free(NULL);
   xe_upscaler_tracker_next_frame(NULL, 0);
   CHECK(xe_upscaler_tracker_draw(NULL, 1) == NULL);
   CHECK(xe_upscaler_tracker_solve(NULL, 0.25, map, NULL, NULL) == 0);
}

/* The capture shader's arithmetic, as upscaler_capture.cs.glsl does it. */
static void shader_motion(const xe_upscaler_capture *capture, int px, int py,
    float depth, float *motion)
{
   const float sx = ((float)px + 0.5f) * capture->source_scale[0] + capture->source_offset[0];
   const float sy = ((float)py + 0.5f) * capture->source_scale[1] + capture->source_offset[1];
   const float x = sx - capture->jitter[0], y = sy - capture->jitter[1];
   float then[4];
   int r;
   for (r = 0; r < 4; r++)
      then[r] = capture->map[r] * x + capture->map[4 + r] * y +
          capture->map[8 + r] * depth + capture->map[12 + r];
   motion[0] = (then[0] / then[3] - x) * capture->motion_scale[0];
   motion[1] = (then[1] / then[3] - y) * capture->motion_scale[1];
}

static void test_capture(void)
{
   xe_upscaler_capture capture;
   xe_upscaler_resolve resolve;
   double map[16];
   float stretch_x, stretch_y, motion[2];
   identity(map);
   memset(&resolve, 0, sizeof(resolve));
   /* 720p at 2x, whole */
   resolve.x1 = 1280; resolve.y1 = 720;
   resolve.picture_width = 1280; resolve.picture_height = 720;
   resolve.scale_x = resolve.scale_y = 2;
   resolve.source_width = 2560; resolve.source_height = 1440;
   resolve.output_width = 2560; resolve.output_height = 1440;
   CHECK(xe_upscaler_capture_setup(&capture, &resolve, map, 0.25f, -0.25f,
       XE_UPSCALER_CAPTURE_FILL, 1.f, &stretch_x, &stretch_y));
   CHECK(capture.rect[0] == 0 && capture.rect[1] == 0 && capture.rect[2] == 2560 && capture.rect[3] == 1440);
   CHECK(capture.source_scale[0] == 1.f && capture.source_scale[1] == 1.f);
   CHECK(capture.source_offset[0] == 0.f && capture.motion_scale[0] == 1.f && stretch_x == 1.f && stretch_y == 1.f);
   CHECK(capture.source_max[0] == 2559 && capture.source_max[1] == 1439);
   CHECK(capture.flags == XE_UPSCALER_CAPTURE_FILL && capture.far_depth == 1.f);
   shader_motion(&capture, 100, 50, 0.5f, motion);
   CHECK(motion[0] == 0.f && motion[1] == 0.f);
   /* the lower of two tiles: drawn 360 lines up the render target */
   resolve.y0 = 360; resolve.window_y = -360;
   CHECK(xe_upscaler_capture_setup(&capture, &resolve, map, 0.f, 0.f, 0, 1.f, NULL, NULL));
   CHECK(capture.rect[1] == 720 && capture.rect[3] == 1440 && capture.source_offset[1] == -720.f);
   CHECK((720 + 0.5f) * capture.source_scale[1] + capture.source_offset[1] == 0.5f);
   /* 1152x640 stretched to a 1280x720 picture, 1x */
   resolve.y0 = 0; resolve.window_y = 0; resolve.x1 = 1152; resolve.y1 = 640;
   resolve.picture_width = 1152; resolve.picture_height = 640;
   resolve.scale_x = resolve.scale_y = 1;
   resolve.source_width = 1152; resolve.source_height = 640;
   resolve.output_width = 1280; resolve.output_height = 720;
   CHECK(xe_upscaler_capture_setup(&capture, &resolve, map, 0.f, 0.f, 0, 0.f, &stretch_x, &stretch_y));
   CHECK(capture.rect[2] == 1280 && capture.rect[3] == 720);
   CHECK(fabs(capture.source_scale[0] - 0.9f) < 1e-6 && fabs(stretch_x - 1280.f / 1152.f) < 1e-6);
   CHECK(fabs(stretch_y - 720.f / 640.f) < 1e-6);
   /* nothing to write */
   resolve.x1 = 0;
   CHECK(!xe_upscaler_capture_setup(&capture, &resolve, map, 0.f, 0.f, 0, 0.f, NULL, NULL));
   resolve.x1 = 1152; resolve.output_width = 0;
   CHECK(!xe_upscaler_capture_setup(&capture, &resolve, map, 0.f, 0.f, 0, 0.f, NULL, NULL));
}

/* A camera move end to end: a jittered pixel's motion out of the capture
 * arithmetic is where the surface was, in output pixels. */
static void test_motion(void)
{
   xe_upscaler_tracker *tracker = xe_upscaler_tracker_new();
   xe_upscaler_capture capture;
   xe_upscaler_resolve resolve;
   double a[16], b[16], map[16], worst = 0.0;
   const float jitter_x = 0.3f, jitter_y = -0.2f;
   unsigned flags;
   int d;
   CHECK(tracker != NULL);
   if (!tracker) return;
   make_scene(0);
   camera(a, 0.0, 0.0, 0.0);
   camera(b, -0.3, 0.6, -0.03);
   draw_frame(tracker, a, 0, 400, 0, 0.0, 0);
   xe_upscaler_tracker_next_frame(tracker, 0);
   draw_frame(tracker, b, 0, 400, 0, 0.0, 0);
   flags = xe_upscaler_tracker_solve(tracker, 0.25, map, NULL, NULL);
   CHECK(flags == XE_UPSCALER_SOLVED);
   memset(&resolve, 0, sizeof(resolve));
   resolve.x1 = 1280; resolve.y1 = 720;
   resolve.picture_width = 1280; resolve.picture_height = 720;
   resolve.scale_x = resolve.scale_y = 2;
   resolve.source_width = 2560; resolve.source_height = 1440;
   /* handed over at half the render target's size, to see the scale */
   resolve.output_width = 1280; resolve.output_height = 720;
   CHECK(xe_upscaler_capture_setup(&capture, &resolve, map, jitter_x, jitter_y, 0, 1.f, NULL, NULL));
   for (d = 0; d < DRAWS; d++)
   {
      float clip[4], now[4], then[4], motion[2];
      double x, y, truth_x, truth_y;
      int px, py;
      clip_of(b, points[d][4], clip);
      if (clip[3] < 0.5f) continue;
      xe_upscaler_probe(&viewport, clip, now);
      clip_of(a, points[d][4], clip);
      if (clip[3] < 0.5f) continue;
      xe_upscaler_probe(&viewport, clip, then);
      /* drawn jittered: the surface is seen at its place plus the jitter */
      x = now[0] / now[3] + jitter_x;
      y = now[1] / now[3] + jitter_y;
      if (x < 0 || y < 0 || x >= 2560 || y >= 1440) continue;
      px = (int)(x / 2.0); py = (int)(y / 2.0);
      shader_motion(&capture, px, py, now[2] / now[3], motion);
      /* the pixel's centre is not the vertex: what the map says of the
       * centre against the vertex's own motion, a pixel or so apart */
      truth_x = (then[0] / then[3] - now[0] / now[3]) * 0.5;
      truth_y = (then[1] / then[3] - now[1] / now[3]) * 0.5;
      if (fabs(motion[0] - truth_x) > worst) worst = fabs(motion[0] - truth_x);
      if (fabs(motion[1] - truth_y) > worst) worst = fabs(motion[1] - truth_y);
   }
   printf("motion: worst %.4f output px off a vertex's own\n", worst);
   CHECK(worst < 0.25);
   xe_upscaler_tracker_free(tracker);
}

/* Which way it goes, in numbers and not by the shader's own arithmetic: from
 * where a surface is to where it was (libretro.h, motion_vectors). The whole
 * scene moves right by 2 pixels and up by 3. */
static void test_direction(void)
{
   xe_upscaler_tracker *tracker = xe_upscaler_tracker_new();
   xe_upscaler_capture capture;
   xe_upscaler_resolve resolve;
   double a[16], b[16], move[16], map[16];
   float motion[2];
   int x, y;
   CHECK(tracker != NULL);
   if (!tracker) return;
   make_scene(0);
   camera(a, 0.0, 0.0, 0.0);
   /* of 2560 x 1440 pixels, with NDC y up */
   translate(move, 2.0 * 2.0 / 2560.0, 2.0 * 3.0 / 1440.0, 0.0);
   mul(move, a, b);
   draw_frame(tracker, a, 0, 400, 0, 0.0, 0);
   xe_upscaler_tracker_next_frame(tracker, 0);
   draw_frame(tracker, b, 0, 400, 0, 0.0, 0);
   CHECK(xe_upscaler_tracker_solve(tracker, 0.25, map, NULL, NULL) == XE_UPSCALER_SOLVED);
   memset(&resolve, 0, sizeof(resolve));
   resolve.x1 = 1280; resolve.y1 = 720;
   resolve.picture_width = 1280; resolve.picture_height = 720;
   resolve.scale_x = resolve.scale_y = 2;
   resolve.source_width = 2560; resolve.source_height = 1440;
   resolve.output_width = 2560; resolve.output_height = 1440;
   CHECK(xe_upscaler_capture_setup(&capture, &resolve, map, 0.3f, -0.2f, 0, 1.f, NULL, NULL));
   for (y = 100; y < 1440; y += 400)
      for (x = 100; x < 2560; x += 400)
      {
         shader_motion(&capture, x, y, 0.99f, motion);
         CHECK(fabs(motion[0] + 2.0) < 0.05 && fabs(motion[1] - 3.0) < 0.05);
      }
   xe_upscaler_tracker_free(tracker);
}

/* The same draws as a backend whose NDC y runs up gives them (Direct3D 12):
 * the scale and offset of y the other way, and the same places. */
static void test_y_up(void)
{
   xe_upscaler_viewport down = viewport, up;
   float clip[4], a[4], b[4];
   int i;
   down.ndc_offset[0] = 0.1f; down.ndc_offset[1] = -0.2f;
   down.x = 64.f; down.y = 32.f;
   up = down;
   up.y_up = 1;
   up.ndc_scale[1] = -down.ndc_scale[1];
   up.ndc_offset[1] = -down.ndc_offset[1];
   for (i = 0; i < 2; i++)
   {
      int n;
      for (n = 0; n < 200; n++)
      {
         clip[3] = (float)(1.0 + rnd() * 9.0);
         clip[0] = (float)((rnd() * 2.0 - 1.0) * clip[3]);
         clip[1] = (float)((rnd() * 2.0 - 1.0) * clip[3]);
         clip[2] = (float)(rnd() * clip[3]);
         xe_upscaler_probe(&down, clip, a);
         xe_upscaler_probe(&up, clip, b);
         CHECK(fabs(a[0] - b[0]) < 1e-2 && fabs(a[1] - b[1]) < 1e-2 &&
             a[2] == b[2] && a[3] == b[3]);
         if (i)
         {
            /* moved by the jitter: right and down on the screen in both */
            xe_upscaler_viewport still = down;
            still.ndc_offset[0] = 0.1f; still.ndc_offset[1] = -0.2f;
            xe_upscaler_probe(&still, clip, b);
            CHECK(fabs((a[0] - b[0]) / a[3] - 0.375) < 1e-3);
            CHECK(fabs((a[1] - b[1]) / a[3] - 0.25) < 1e-3);
         }
      }
      xe_upscaler_viewport_move(&down, 0.375f, 0.25f);
      xe_upscaler_viewport_move(&up, 0.375f, 0.25f);
   }
   up.width = 0.f;
   down = up;
   xe_upscaler_viewport_move(&up, 1.f, 1.f);
   CHECK(!memcmp(&up, &down, sizeof(up)));
}

/* A place through @map, over its w. */
static void through(const double *map, double x, double y, double depth, double *out)
{
   double w = map[12] * x + map[13] * y + map[14] * depth + map[15];
   out[0] = (map[0] * x + map[1] * y + map[2] * depth + map[3]) / w;
   out[1] = (map[4] * x + map[5] * y + map[6] * depth + map[7]) / w;
}

static void test_camera(void)
{
   xe_upscaler_camera frame;
   double world[16], map[16], still[16], a[2], b[2];
   memset(&frame, 0, sizeof(frame));
   identity(still);
   identity(world);
   world[0] = 1.02; world[1] = 0.01; world[2] = 30.0; world[3] = -12.0;
   world[5] = 0.98; world[7] = 7.0; world[12] = 1e-5; world[13] = -2e-5; world[14] = 0.1;

   /* nothing known, nothing solved */
   memcpy(map, still, sizeof(map));
   CHECK(xe_upscaler_camera_take(&frame, 5, 0, 0, 0, 0, map) == 0);
   CHECK(!frame.agreeing && !memcmp(map, still, sizeof(map)));
   /* the scene */
   memcpy(map, world, sizeof(map));
   CHECK(xe_upscaler_camera_take(&frame, 5, 0, 0, XE_UPSCALER_SOLVED, 200, map) == XE_UPSCALER_SOLVED);
   CHECK(!memcmp(map, world, sizeof(map)) && frame.agreeing == 200);
   /* what is drawn over it: a few draws nothing is known of, then a few
    * that stood still */
   memcpy(map, still, sizeof(map));
   CHECK(xe_upscaler_camera_take(&frame, 5, 0, 0, 0, 0, map) == XE_UPSCALER_SOLVED);
   CHECK(!memcmp(map, world, sizeof(map)));
   memcpy(map, still, sizeof(map));
   CHECK(xe_upscaler_camera_take(&frame, 5, 0, 0, XE_UPSCALER_SOLVED | XE_UPSCALER_STILL, 12, map) == XE_UPSCALER_SOLVED);
   CHECK(!memcmp(map, world, sizeof(map)));
   /* unsolved for all that agree: a pass with ever so many probes */
   memcpy(map, still, sizeof(map));
   CHECK(xe_upscaler_camera_take(&frame, 5, 0, 0, 0, 400, map) == XE_UPSCALER_SOLVED);
   CHECK(!memcmp(map, world, sizeof(map)) && frame.agreeing == 200);
   /* the lower tile, 720 lines up the render target: the same places of the
    * picture went the same way */
   memcpy(map, still, sizeof(map));
   CHECK(xe_upscaler_camera_take(&frame, 5, 0, -720, 0, 0, map) == XE_UPSCALER_SOLVED);
   through(world, 900, 1000, 0.5, a);
   through(map, 900, 280, 0.5, b);
   CHECK(fabs(a[0] - b[0]) < 1e-9 && fabs(a[1] - 720 - b[1]) < 1e-9);
   /* a tile with more behind it is taken as it is, and is the frame's */
   memcpy(map, world, sizeof(map));
   map[3] = 5.0;
   CHECK(xe_upscaler_camera_take(&frame, 5, 32, -720, XE_UPSCALER_SOLVED, 300, map) == XE_UPSCALER_SOLVED);
   CHECK(map[3] == 5.0 && frame.agreeing == 300);
   through(map, 100, 200, 0.25, a);
   memcpy(map, still, sizeof(map));
   xe_upscaler_camera_take(&frame, 5, 0, 0, 0, 0, map);
   through(map, 100 - 32, 200 + 720, 0.25, b);
   CHECK(fabs(a[0] - 32 - b[0]) < 1e-9 && fabs(a[1] + 720 - b[1]) < 1e-9);
   /* another depth buffer: its own, and the frame's stays when it is less */
   memcpy(map, still, sizeof(map));
   CHECK(xe_upscaler_camera_take(&frame, 6, 0, 0, 0, 0, map) == 0 && !memcmp(map, still, sizeof(map)));
   CHECK(xe_upscaler_camera_take(&frame, 6, 0, 0, XE_UPSCALER_SOLVED | XE_UPSCALER_STILL, 20, map) ==
       (XE_UPSCALER_SOLVED | XE_UPSCALER_STILL));
   CHECK(frame.target == 5 && frame.agreeing == 300);
}

static void test_follow(void)
{
   xe_upscaler_shown shown;
   xe_upscaler_frame frame;
   uint32_t start;
   int reset, wrap;
   for (wrap = 0; wrap < 2; wrap++)
   {
      start = wrap ? 0xfffffffeu : 100u;
      memset(&shown, 0, sizeof(shown));
      memset(&frame, 0, sizeof(frame));
      frame.serial = start; frame.history = start - 50;
      /* the first, and one after a picture without inputs */
      CHECK(xe_upscaler_follow(&shown, &frame, &reset) == 1 && reset);
      /* the same again */
      CHECK(xe_upscaler_follow(&shown, &frame, &reset) == 0 && !reset);
      frame.serial = start + 1;
      CHECK(xe_upscaler_follow(&shown, &frame, &reset) == 1 && !reset);
      /* two never given */
      frame.serial = start + 4;
      CHECK(xe_upscaler_follow(&shown, &frame, &reset) == 3 && !reset);
      /* a cut among those never given, and just before the first of them */
      frame.serial = start + 7; frame.history = start + 6;
      CHECK(xe_upscaler_follow(&shown, &frame, &reset) == 1 && reset);
      frame.serial = start + 9; frame.history = start + 7;
      CHECK(xe_upscaler_follow(&shown, &frame, &reset) == 2 && !reset);
      /* the cut itself */
      frame.serial = start + 10; frame.history = start + 10;
      CHECK(xe_upscaler_follow(&shown, &frame, &reset) == 1 && reset);
      CHECK(xe_upscaler_follow(&shown, &frame, &reset) == 0 && !reset);
      /* too long ago */
      frame.serial = start + 10 + XE_UPSCALER_GAP_MAX;
      CHECK(xe_upscaler_follow(&shown, &frame, &reset) == XE_UPSCALER_GAP_MAX && !reset);
      frame.serial += XE_UPSCALER_GAP_MAX + 1;
      CHECK(xe_upscaler_follow(&shown, &frame, &reset) == 1 && reset);
      shown.known = 0;
      CHECK(xe_upscaler_follow(&shown, &frame, &reset) == 1 && reset);
   }
}

int main(void)
{
   memset(&viewport, 0, sizeof(viewport));
   viewport.ndc_scale[0] = 1.f; viewport.ndc_scale[1] = -1.f; viewport.ndc_scale[2] = 1.f;
   viewport.width = 2560.f; viewport.height = 1440.f;
   viewport.z_min = 0.f; viewport.z_max = 1.f;
   test_factor();
   test_start();
   test_jitter();
   test_probe();
   test_map();
   test_capture();
   test_motion();
   test_direction();
   test_y_up();
   test_camera();
   test_follow();
   if (failures) { printf("%d failure(s)\n", failures); return 1; }
   printf("upscaler: all passed\n");
   return 0;
}
