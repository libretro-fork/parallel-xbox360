#include "core_upscaler.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <retro_atomic.h>

static retro_atomic_int_t upscaler_control;
static retro_atomic_int_t upscaler_lod_bias;

void xe_upscaler_control_store(int wanted, unsigned phase)
{
   unsigned word = wanted ? (XE_UPSCALER_WANTED | (phase & XE_UPSCALER_PHASE_MASK)) : 0;
   retro_atomic_store_release_int(&upscaler_control, (int)word);
}

unsigned xe_upscaler_control_load(void)
{
   return (unsigned)retro_atomic_load_acquire_int(&upscaler_control);
}

unsigned xe_upscaler_lod_bias_quarters(float mip_bias)
{
   /* (not a number compares false: none) */
   if (!(mip_bias < 0.0f)) return 0;
   if (mip_bias <= -0.25f * (float)XE_UPSCALER_LOD_BIAS_MAX) return XE_UPSCALER_LOD_BIAS_MAX;
   return (unsigned)(-mip_bias * 4.0f + 0.5f);
}

void xe_upscaler_lod_bias_store(unsigned quarters)
{
   if (quarters > XE_UPSCALER_LOD_BIAS_MAX) quarters = XE_UPSCALER_LOD_BIAS_MAX;
   retro_atomic_store_release_int(&upscaler_lod_bias, (int)quarters);
}

unsigned xe_upscaler_lod_bias_load(void)
{
   return (unsigned)retro_atomic_load_acquire_int(&upscaler_lod_bias);
}

unsigned xe_upscaler_factor(const xe_upscaler_range *range, unsigned native_w,
    unsigned native_h, unsigned max_factor)
{
   unsigned factor, best = 0;
   unsigned long best_distance = 0;
   if (!range || !native_w || !native_h) return 0;
   for (factor = 1; factor <= max_factor; factor++)
   {
      unsigned long w = (unsigned long)native_w * factor;
      unsigned long h = (unsigned long)native_h * factor;
      unsigned long distance;
      if (w < range->min_width || h < range->min_height) continue;
      if (w > range->max_width || h > range->max_height) break;
      distance = w > range->want_width ? w - range->want_width : range->want_width - w;
      if (!best || distance <= best_distance)
      {
         best = factor;
         best_distance = distance;
      }
   }
   return best;
}

int xe_upscaler_hold_on(xe_upscaler_hold *hold, int answered, int running,
    uint64_t now_ms)
{
   if (answered) return 0;
   if (!running) return 1;
   if (!hold->counting)
   {
      hold->counting = 1;
      hold->since = now_ms;
   }
   return now_ms - hold->since < XE_UPSCALER_HOLD_MS;
}

unsigned xe_upscaler_jitter_phase(unsigned output_width, unsigned render_width)
{
   double ratio;
   unsigned phase;
   if (!output_width || !render_width) return 8;
   ratio = (double)output_width / (double)render_width;
   phase = (unsigned)ceil(8.0 * ratio * ratio);
   return phase < 8 ? 8 : phase > 64 ? 64 : phase;
}

static float halton(unsigned index, unsigned base)
{
   float result = 0.f, fraction = 1.f;
   for (index++; index > 0; index /= base)
   {
      fraction /= (float)base;
      result += fraction * (float)(index % base);
   }
   return result;
}

void xe_upscaler_jitter(unsigned index, unsigned phase, float *x, float *y)
{
   if (!phase)
   {
      *x = *y = 0.f;
      return;
   }
   index %= phase;
   *x = halton(index, 2) - 0.5f;
   *y = halton(index, 3) - 0.5f;
}

void xe_upscaler_probe(const xe_upscaler_viewport *viewport, const float *clip,
    float *q)
{
   const double w = clip[3];
   const double x = (double)clip[0] * viewport->ndc_scale[0] + viewport->ndc_offset[0] * w;
   const double up = (double)clip[1] * viewport->ndc_scale[1] + viewport->ndc_offset[1] * w;
   const double y = viewport->y_up ? -up : up;
   const double z = (double)clip[2] * viewport->ndc_scale[2] + viewport->ndc_offset[2] * w;
   q[0] = (float)(viewport->x * w + 0.5 * viewport->width * (x + w));
   q[1] = (float)(viewport->y * w + 0.5 * viewport->height * (y + w));
   q[2] = (float)(viewport->z_min * w + ((double)viewport->z_max - viewport->z_min) * z);
   q[3] = (float)w;
}

void xe_upscaler_viewport_move(xe_upscaler_viewport *viewport, float x, float y)
{
   if (!(viewport->width > 0.f) || !(viewport->height > 0.f)) return;
   viewport->ndc_offset[0] += 2.f * x / viewport->width;
   viewport->ndc_offset[1] += (viewport->y_up ? -2.f : 2.f) * y / viewport->height;
}

uint64_t xe_upscaler_signature(uint64_t vertex_shader, uint64_t pixel_shader,
    uint32_t vertex_count, uint32_t primitive_type)
{
   uint64_t h = vertex_shader * UINT64_C(0x9E3779B97F4A7C15);
   h ^= pixel_shader + UINT64_C(0xBF58476D1CE4E5B9) + (h << 6) + (h >> 2);
   h ^= (((uint64_t)primitive_type << 32) | vertex_count) * UINT64_C(0x94D049BB133111EB);
   return h ^ (h >> 31);
}

/* Draws counted by signature in a frame, and the frame's sampled draws. */
#define SEEN_SLOTS    16384u /* at most half used */
#define RECORDS       512u
#define INDEX_SLOTS   2048u
#define SAMPLE_TARGET 256u
#define HYPOTHESES    24u

typedef struct seen_slot {
   uint64_t signature;
   uint32_t count, frame;
} seen_slot;

typedef struct record {
   uint64_t key;
   float q[XE_UPSCALER_PROBES][4];
} record;

struct xe_upscaler_tracker {
   seen_slot seen[SEEN_SLOTS];
   record buffers[2][RECORDS];
   uint16_t index[INDEX_SLOTS]; /* previous frame's records by key, +1 */
   uint32_t pairs[RECORDS];     /* a solve's matched records: current << 16 | previous */
   record *current, *previous;
   uint32_t current_count, previous_count, pass_start;
   uint32_t frame, seen_used, draws, sample_mask;
};

static uint32_t hash64(uint64_t value)
{
   value ^= value >> 33;
   value *= UINT64_C(0xFF51AFD7ED558CCD);
   value ^= value >> 33;
   return (uint32_t)value;
}

xe_upscaler_tracker *xe_upscaler_tracker_new(void)
{
   xe_upscaler_tracker *tracker = (xe_upscaler_tracker *)calloc(1, sizeof(*tracker));
   if (!tracker) return NULL;
   tracker->current = tracker->buffers[0];
   tracker->previous = tracker->buffers[1];
   tracker->frame = 1;
   return tracker;
}

void xe_upscaler_tracker_free(xe_upscaler_tracker *tracker)
{
   free(tracker);
}

void xe_upscaler_tracker_next_frame(xe_upscaler_tracker *tracker, int reset)
{
   record *swap;
   uint32_t i, mask = 0;
   if (!tracker) return;
   swap = tracker->previous;
   tracker->previous = tracker->current;
   tracker->current = swap;
   tracker->previous_count = reset ? 0 : tracker->current_count;
   tracker->current_count = tracker->pass_start = 0;
   memset(tracker->index, 0, sizeof(tracker->index));
   for (i = 0; i < tracker->previous_count; i++)
   {
      uint32_t slot = hash64(tracker->previous[i].key) & (INDEX_SLOTS - 1);
      while (tracker->index[slot]) slot = (slot + 1) & (INDEX_SLOTS - 1);
      tracker->index[slot] = (uint16_t)(i + 1);
   }
   /* One draw in a power of two is sampled, for about SAMPLE_TARGET of as
    * many draws as this frame had: the sets of two rates nest. */
   while (tracker->draws > SAMPLE_TARGET * (mask + 1)) mask = (mask << 1) | 1;
   tracker->sample_mask = mask;
   tracker->draws = 0;
   tracker->seen_used = 0;
   if (++tracker->frame == 0)
   {
      memset(tracker->seen, 0, sizeof(tracker->seen));
      tracker->frame = 1;
   }
}

float *xe_upscaler_tracker_draw(xe_upscaler_tracker *tracker, uint64_t signature)
{
   uint32_t slot, ordinal;
   seen_slot *seen;
   uint64_t key;
   if (!tracker) return NULL;
   slot = hash64(signature) & (SEEN_SLOTS - 1);
   for (;;)
   {
      seen = &tracker->seen[slot];
      if (seen->frame != tracker->frame)
      {
         if (tracker->seen_used >= SEEN_SLOTS / 2) return NULL;
         tracker->seen_used++;
         seen->frame = tracker->frame;
         seen->signature = signature;
         seen->count = 0;
         break;
      }
      if (seen->signature == signature) break;
      slot = (slot + 1) & (SEEN_SLOTS - 1);
   }
   ordinal = seen->count++;
   tracker->draws++;
   key = signature + (uint64_t)ordinal * UINT64_C(0xD6E8FEB86659FD93);
   if ((hash64(key ^ UINT64_C(0xA5A5A5A55A5A5A5A)) & tracker->sample_mask) ||
       tracker->current_count >= RECORDS)
      return NULL;
   tracker->current[tracker->current_count].key = key;
   return tracker->current[tracker->current_count++].q[0];
}

void xe_upscaler_tracker_drop(xe_upscaler_tracker *tracker)
{
   if (tracker && tracker->current_count > tracker->pass_start) tracker->current_count--;
}

static const record *find_previous(const xe_upscaler_tracker *tracker, uint64_t key)
{
   uint32_t slot = hash64(key) & (INDEX_SLOTS - 1);
   while (tracker->index[slot])
   {
      const record *candidate = &tracker->previous[tracker->index[slot] - 1];
      if (candidate->key == key) return candidate;
      slot = (slot + 1) & (INDEX_SLOTS - 1);
   }
   return NULL;
}

/* @a (4x4, rows) inverted in place by Gauss-Jordan with partial pivoting
 * over rows scaled to their largest entry. False when singular. */
static int invert4(double *a)
{
   double inverse[16], scale[4];
   int i, j, k;
   for (i = 0; i < 4; i++)
   {
      scale[i] = 0.0;
      for (j = 0; j < 4; j++)
      {
         inverse[i * 4 + j] = i == j ? 1.0 : 0.0;
         if (fabs(a[i * 4 + j]) > scale[i]) scale[i] = fabs(a[i * 4 + j]);
      }
      if (scale[i] == 0.0) return 0;
   }
   for (k = 0; k < 4; k++)
   {
      int pivot = k;
      double best = fabs(a[k * 4 + k]) / scale[k], value;
      for (i = k + 1; i < 4; i++)
         if (fabs(a[i * 4 + k]) / scale[i] > best)
         {
            best = fabs(a[i * 4 + k]) / scale[i];
            pivot = i;
         }
      if (best < 1e-9) return 0;
      if (pivot != k)
      {
         for (j = 0; j < 4; j++)
         {
            value = a[k * 4 + j]; a[k * 4 + j] = a[pivot * 4 + j]; a[pivot * 4 + j] = value;
            value = inverse[k * 4 + j]; inverse[k * 4 + j] = inverse[pivot * 4 + j]; inverse[pivot * 4 + j] = value;
         }
         value = scale[k]; scale[k] = scale[pivot]; scale[pivot] = value;
      }
      value = 1.0 / a[k * 4 + k];
      for (j = 0; j < 4; j++)
      {
         a[k * 4 + j] *= value;
         inverse[k * 4 + j] *= value;
      }
      for (i = 0; i < 4; i++)
      {
         if (i == k) continue;
         value = a[i * 4 + k];
         if (value == 0.0) continue;
         for (j = 0; j < 4; j++)
         {
            a[i * 4 + j] -= value * a[k * 4 + j];
            inverse[i * 4 + j] -= value * inverse[k * 4 + j];
         }
      }
   }
   memcpy(a, inverse, sizeof(inverse));
   return 1;
}

static void multiply4(const double *a, const double *b, double *out)
{
   int i, j;
   for (i = 0; i < 4; i++)
      for (j = 0; j < 4; j++)
         out[i * 4 + j] = a[i * 4] * b[j] + a[i * 4 + 1] * b[4 + j] +
             a[i * 4 + 2] * b[8 + j] + a[i * 4 + 3] * b[12 + j];
}

/* Whether @map takes the probe @now to where @then is on the screen:
 * -1 when either is at or behind the eye, where it is nowhere. */
static int probe_agrees(const double *map, const float *now, const float *then,
    double tolerance)
{
   double p[4], x, y;
   int i;
   if (!(now[3] > 1e-6f) || !(then[3] > 1e-6f)) return -1;
   for (i = 0; i < 4; i++)
      p[i] = map[i * 4] * now[0] + map[i * 4 + 1] * now[1] +
          map[i * 4 + 2] * now[2] + map[i * 4 + 3] * now[3];
   if (!(p[3] > 1e-9)) return 0;
   x = p[0] / p[3] - (double)then[0] / then[3];
   y = p[1] / p[3] - (double)then[1] / then[3];
   return fabs(x) <= tolerance && fabs(y) <= tolerance;
}

static unsigned count_agreeing(const xe_upscaler_tracker *tracker, unsigned pairs,
    const double *map, double tolerance, unsigned *matched)
{
   unsigned i, p, agreeing = 0, total = 0;
   for (i = 0; i < pairs; i++)
   {
      const record *now = &tracker->current[tracker->pairs[i] >> 16];
      const record *then = &tracker->previous[tracker->pairs[i] & 0xffffu];
      for (p = 0; p < XE_UPSCALER_PROBES; p++)
      {
         const int agrees = probe_agrees(map, now->q[p], then->q[p], tolerance);
         if (agrees < 0) continue;
         total++;
         agreeing += (unsigned)agrees;
      }
   }
   if (matched) *matched = total;
   return agreeing;
}

/* The map that takes four probes to where they were, when they span
 * space: then = map now, for each. */
static int probes_map(const float *const *now, const float *const *then, double *map)
{
   double a[16], b[16];
   int i, j;
   for (j = 0; j < 4; j++)
   {
      if (!(now[j][3] > 1e-6f) || !(then[j][3] > 1e-6f)) return 0;
      for (i = 0; i < 4; i++)
      {
         /* (each probe over its w: a column is a point, not its scale) */
         a[i * 4 + j] = (double)now[j][i] / now[j][3];
         b[i * 4 + j] = (double)then[j][i] / now[j][3];
      }
   }
   if (!invert4(a)) return 0;
   multiply4(b, a, map);
   for (j = 0; j < 4; j++)
      if (probe_agrees(map, now[j], then[j], 1.0 / 64.0) != 1) return 0;
   return 1;
}

/* Least squares over the probes that agree with @map: then = refined now.
 * False when they do not span space. */
static int refine_map(const xe_upscaler_tracker *tracker, unsigned pairs,
    const double *map, double tolerance, double *refined)
{
   double normal[16], cross[16];
   unsigned i, p;
   int r, c;
   memset(normal, 0, sizeof(normal));
   memset(cross, 0, sizeof(cross));
   for (i = 0; i < pairs; i++)
   {
      const record *now = &tracker->current[tracker->pairs[i] >> 16];
      const record *then = &tracker->previous[tracker->pairs[i] & 0xffffu];
      for (p = 0; p < XE_UPSCALER_PROBES; p++)
      {
         double n[4], t[4];
         if (probe_agrees(map, now->q[p], then->q[p], tolerance) != 1) continue;
         for (r = 0; r < 4; r++)
         {
            n[r] = (double)now->q[p][r] / now->q[p][3];
            t[r] = (double)then->q[p][r] / now->q[p][3];
         }
         for (r = 0; r < 4; r++)
            for (c = 0; c < 4; c++)
            {
               normal[r * 4 + c] += n[r] * n[c];
               cross[r * 4 + c] += t[r] * n[c];
            }
      }
   }
   if (!invert4(normal)) return 0;
   multiply4(cross, normal, refined);
   return 1;
}

unsigned xe_upscaler_tracker_solve(xe_upscaler_tracker *tracker, double tolerance,
    double *map, unsigned *matched, unsigned *agreeing)
{
   static const double identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
   double candidate[16], refined[16];
   const float *now[4], *then[4];
   unsigned pairs = 0, total = 0, best, count, i, p, step, tried = 0, flags = 0;
   memcpy(map, identity, sizeof(identity));
   if (matched) *matched = 0;
   if (agreeing) *agreeing = 0;
   if (!tracker) return 0;
   for (i = tracker->pass_start; i < tracker->current_count; i++)
   {
      const record *then = find_previous(tracker, tracker->current[i].key);
      if (then) tracker->pairs[pairs++] = (i << 16) | (uint32_t)(then - tracker->previous);
   }
   tracker->pass_start = tracker->current_count;
   if (!pairs) return 0;
   best = count_agreeing(tracker, pairs, identity, tolerance, &total);
   if (matched) *matched = total;
   if (!total) return 0;
   if (best == total)
   {
      if (agreeing) *agreeing = best;
      return XE_UPSCALER_SOLVED | XE_UPSCALER_STILL;
   }
   flags = XE_UPSCALER_STILL;
   /* A draw whose probes span space says where the camera went, if it
    * stood still in the world... */
   step = pairs > HYPOTHESES ? pairs / HYPOTHESES : 1;
   for (i = 0; i < pairs && tried < HYPOTHESES && best < total; i += step)
   {
      const record *a = &tracker->current[tracker->pairs[i] >> 16];
      const record *b = &tracker->previous[tracker->pairs[i] & 0xffffu];
      for (p = 0; p < 4; p++)
      {
         now[p] = a->q[p];
         then[p] = b->q[p];
      }
      if (!probes_map(now, then, candidate)) continue;
      tried++;
      count = count_agreeing(tracker, pairs, candidate, tolerance, NULL);
      if (count > best)
      {
         best = count;
         flags = 0;
         memcpy(map, candidate, sizeof(candidate));
      }
   }
   /* ...and where no draw did or none spans space (flat ones: walls, the
    * ground), four probes of four draws do. */
   for (i = 0; i < HYPOTHESES && pairs >= 4 && best * 2 < total; i++)
   {
      for (p = 0; p < 4; p++)
      {
         const uint32_t pair = tracker->pairs[(i * 7 + p * (pairs / 4) + (p * i) % (pairs / 4)) % pairs];
         now[p] = tracker->current[pair >> 16].q[(i + p) % XE_UPSCALER_PROBES];
         then[p] = tracker->previous[pair & 0xffffu].q[(i + p) % XE_UPSCALER_PROBES];
      }
      if (!probes_map(now, then, candidate)) continue;
      count = count_agreeing(tracker, pairs, candidate, tolerance, NULL);
      if (count > best)
      {
         best = count;
         flags = 0;
         memcpy(map, candidate, sizeof(candidate));
      }
   }
   if (!(flags & XE_UPSCALER_STILL) && refine_map(tracker, pairs, map, tolerance, refined))
   {
      count = count_agreeing(tracker, pairs, refined, tolerance, NULL);
      if (count >= best)
      {
         best = count;
         memcpy(map, refined, sizeof(refined));
      }
   }
   if (agreeing) *agreeing = best;
   /* A camera's map has most of the world behind it. Less than an eighth
    * of the probes, or fewer than a draw's, is a few draws that happen to
    * line up over a cut. */
   if (best < XE_UPSCALER_PROBES || best * 8 < total)
   {
      memcpy(map, identity, sizeof(identity));
      return 0;
   }
   return flags | XE_UPSCALER_SOLVED;
}

/* @map of points moved by (@x, @y): T(x, y) map T(-x, -y). */
static void move_map(const double *map, double x, double y, double *out)
{
   int i;
   double m[16];
   memcpy(m, map, sizeof(m));
   for (i = 0; i < 4; i++) m[i * 4 + 3] -= m[i * 4] * x + m[i * 4 + 1] * y;
   for (i = 0; i < 4; i++)
   {
      m[i] += x * m[12 + i];
      m[4 + i] += y * m[12 + i];
   }
   memcpy(out, m, sizeof(m));
}

unsigned xe_upscaler_camera_take(xe_upscaler_camera *camera, uint32_t target,
    double offset_x, double offset_y, unsigned flags, unsigned agreeing,
    double *map)
{
   const int solved = (flags & XE_UPSCALER_SOLVED) != 0;
   if (camera->agreeing && camera->target == target &&
       (!solved || agreeing < camera->agreeing))
   {
      move_map(camera->map, offset_x, offset_y, map);
      return camera->flags;
   }
   if (solved && agreeing > 0 &&
       (camera->target == target || agreeing >= camera->agreeing))
   {
      move_map(map, -offset_x, -offset_y, camera->map);
      camera->target = target;
      camera->agreeing = agreeing;
      camera->flags = flags;
   }
   return flags;
}

unsigned xe_upscaler_follow(xe_upscaler_shown *shown,
    const xe_upscaler_frame *frame, int *reset)
{
   const uint32_t gap = frame->serial - shown->serial;
   const int known = shown->known;
   shown->serial = frame->serial;
   shown->known = 1;
   *reset = 0;
   if (known && !gap) return 0;
   /* (serials wrap: how far each is behind this picture) */
   if (!known || gap > XE_UPSCALER_GAP_MAX || frame->serial - frame->history < gap)
   {
      *reset = 1;
      return 1;
   }
   return gap;
}

int xe_upscaler_capture_setup(xe_upscaler_capture *capture,
    const xe_upscaler_resolve *resolve, const double *map, float jitter_x,
    float jitter_y, unsigned flags, float far_depth, float *stretch_x,
    float *stretch_y)
{
   double out_per_x, out_per_y;
   int r, c;
   long x0, y0, x1, y1;
   if (!resolve->picture_width || !resolve->picture_height || !resolve->scale_x ||
       !resolve->scale_y || !resolve->output_width || !resolve->output_height ||
       !resolve->source_width || !resolve->source_height ||
       resolve->x1 <= resolve->x0 || resolve->y1 <= resolve->y0)
      return 0;
   /* output pixels per guest pixel of the picture */
   out_per_x = (double)resolve->output_width / resolve->picture_width;
   out_per_y = (double)resolve->output_height / resolve->picture_height;
   x0 = (long)floor(resolve->x0 * out_per_x + 0.5);
   y0 = (long)floor(resolve->y0 * out_per_y + 0.5);
   x1 = (long)floor(resolve->x1 * out_per_x + 0.5);
   y1 = (long)floor(resolve->y1 * out_per_y + 0.5);
   if (x0 < 0) x0 = 0;
   if (y0 < 0) y0 = 0;
   if (x1 > (long)resolve->output_width) x1 = (long)resolve->output_width;
   if (y1 > (long)resolve->output_height) y1 = (long)resolve->output_height;
   if (x1 <= x0 || y1 <= y0) return 0;
   memset(capture, 0, sizeof(*capture));
   for (r = 0; r < 4; r++)
      for (c = 0; c < 4; c++)
         capture->map[c * 4 + r] = (float)map[r * 4 + c];
   /* An output pixel's centre a: the guest pixel a / out_per, moved onto
    * the render target by the window offset, times the scale. */
   capture->source_scale[0] = (float)(resolve->scale_x / out_per_x);
   capture->source_scale[1] = (float)(resolve->scale_y / out_per_y);
   capture->source_offset[0] = (float)((double)resolve->window_x * resolve->scale_x);
   capture->source_offset[1] = (float)((double)resolve->window_y * resolve->scale_y);
   capture->motion_scale[0] = (float)(out_per_x / resolve->scale_x);
   capture->motion_scale[1] = (float)(out_per_y / resolve->scale_y);
   capture->jitter[0] = jitter_x;
   capture->jitter[1] = jitter_y;
   capture->rect[0] = (int32_t)x0;
   capture->rect[1] = (int32_t)y0;
   capture->rect[2] = (int32_t)x1;
   capture->rect[3] = (int32_t)y1;
   capture->source_max[0] = (int32_t)resolve->source_width - 1;
   capture->source_max[1] = (int32_t)resolve->source_height - 1;
   capture->flags = flags;
   capture->far_depth = far_depth;
   if (stretch_x) *stretch_x = capture->motion_scale[0];
   if (stretch_y) *stretch_y = capture->motion_scale[1];
   return 1;
}
