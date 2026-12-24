/* The frontend's temporal upscaler
 * (RETRO_ENVIRONMENT_GET_HW_RENDER_UPSCALER_INTERFACE): the factor frames
 * are drawn at for it, the jitter a frame's geometry is drawn under, and
 * the motion its picture is handed over with. MSVC C89; no Vulkan.
 *
 * A title sends the GPU vertex shaders and constants and no camera. A few
 * vertices of some of a frame's depth-tested draws are run through the
 * shader interpreter (their probes: where they land on the render target,
 * homogeneous) and matched with the same vertices of the same draw of the
 * frame before. Whatever stood still in the world went from one to the
 * other through one 4x4 map, the camera's; the map most probes agree on
 * is found, and the capture pass reads each pixel's motion off the depth
 * buffer through it. What moved by itself gets the camera's motion. */
#ifndef XE_CORE_UPSCALER_H
#define XE_CORE_UPSCALER_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* ---- retro_run to the GPU thread: one word ------------------------------ */
#define XE_UPSCALER_WANTED     (1u << 31)
#define XE_UPSCALER_PHASE_MASK 0xffu
/* @phase: frames of the jitter sequence, 0 with @wanted 0. */
void xe_upscaler_control_store(int wanted, unsigned phase);
unsigned xe_upscaler_control_load(void);

/* The texture LOD bias the upscaler asks for, as a sampler's key carries it:
 * quarter levels below zero, 0 (none) to XE_UPSCALER_LOD_BIAS_MAX. */
#define XE_UPSCALER_LOD_BIAS_MAX 15u
unsigned xe_upscaler_lod_bias_quarters(float mip_bias);
void xe_upscaler_lod_bias_store(unsigned quarters);
unsigned xe_upscaler_lod_bias_load(void);

/* ---- The factor ---------------------------------------------------------- */
/* What the upscaler asks of a frame, in render pixels. */
typedef struct xe_upscaler_range {
  unsigned want_width;
  unsigned min_width, min_height;
  unsigned max_width, max_height;
} xe_upscaler_range;
/* The whole factor (1 to @max_factor) to draw @native_w x @native_h at: of
 * those the range takes, the one nearest the wanted width, the larger on a
 * tie; 0 when none fits. */
unsigned xe_upscaler_factor(const xe_upscaler_range *range, unsigned native_w,
    unsigned native_h, unsigned max_factor);

/* ---- The start of a game -------------------------------------------------- */
/* The factor stands for as long as a game runs, and a frontend that loads
 * its upscaler on a thread has no request to give before it has shown a
 * frame and the library is there. The game is held back for the answer,
 * a retro_run at a time. */
#define XE_UPSCALER_HOLD_MS 5000u
typedef struct xe_upscaler_hold {
  uint64_t since;
  int counting;
} xe_upscaler_hold;
/* Whether to go on holding at @now_ms. @answered: the request is known.
 * @running: called from a retro_run, which the time is counted from. */
int xe_upscaler_hold_on(xe_upscaler_hold *hold, int answered, int running,
    uint64_t now_ms);

/* ---- Jitter -------------------------------------------------------------- */
/* Frames of the Halton (2, 3) sequence for this ratio: 8 to 64. */
unsigned xe_upscaler_jitter_phase(unsigned output_width, unsigned render_width);
/* Each in [-0.5, 0.5); (0, 0) for phase 0. */
void xe_upscaler_jitter(unsigned index, unsigned phase, float *x, float *y);

/* ---- Probes -------------------------------------------------------------- */
#define XE_UPSCALER_PROBES 4
/* A draw's host viewport and the transform its vertex shader ends with. */
typedef struct xe_upscaler_viewport {
  float ndc_scale[3], ndc_offset[3];
  float x, y, width, height; /* render target pixels */
  float z_min, z_max;
  int y_up; /* NDC y runs up (Direct3D), not down (Vulkan) */
} xe_upscaler_viewport;
/* A clip-space position as the guest shader exports it to where it lands:
 * @q = (X w, Y w, depth w, w), X and Y render target pixels, y down. */
void xe_upscaler_probe(const xe_upscaler_viewport *viewport, const float *clip,
    float *q);
/* Moves what @viewport draws by (@x, @y) render target pixels, y down. */
void xe_upscaler_viewport_move(xe_upscaler_viewport *viewport, float x, float y);

/* ---- The frame's draws --------------------------------------------------- */
typedef struct xe_upscaler_tracker xe_upscaler_tracker;
/* All its memory, once: nothing is allocated while a title runs. */
xe_upscaler_tracker *xe_upscaler_tracker_new(void);
void xe_upscaler_tracker_free(xe_upscaler_tracker *tracker);
/* At a swap: this frame's probes are the ones the next is matched with.
 * @reset: the next frame follows nothing. */
void xe_upscaler_tracker_next_frame(xe_upscaler_tracker *tracker, int reset);
/* A depth-tested scene draw, counted among those of @signature. Returns
 * room for XE_UPSCALER_PROBES probes (4 floats each) when the draw is one
 * of those sampled, else NULL. */
float *xe_upscaler_tracker_draw(xe_upscaler_tracker *tracker,
    uint64_t signature);
/* The draw just returned has no probes after all. */
void xe_upscaler_tracker_drop(xe_upscaler_tracker *tracker);
uint64_t xe_upscaler_signature(uint64_t vertex_shader, uint64_t pixel_shader,
    uint32_t vertex_count, uint32_t primitive_type);

#define XE_UPSCALER_SOLVED (1u << 0) /* a map most matched probes agree on */
#define XE_UPSCALER_STILL  (1u << 1) /* ...and it is the identity */
/* The map of the draws since the last solve: @map, 16 doubles in rows,
 * takes a pixel's (X, Y, depth, 1) to where its surface was the frame
 * before, homogeneous. Probes agree within @tolerance pixels. Without
 * XE_UPSCALER_SOLVED @map is the identity and nothing is known of the
 * frame before. @matched, @agreeing: probes, may be NULL. */
unsigned xe_upscaler_tracker_solve(xe_upscaler_tracker *tracker,
    double tolerance, double *map, unsigned *matched, unsigned *agreeing);

/* ---- The frame's camera -------------------------------------------------- */
/* A frame's scene can come in several passes, each ending in a resolve:
 * tiles, or the world and then what is drawn over it. The camera is the
 * one most probes of any of them told of, kept in picture pixels, for a
 * pass of a few draws says little or nothing by itself. */
typedef struct xe_upscaler_camera {
  double map[16];
  uint32_t target;   /* the depth render target its depth is of */
  unsigned agreeing; /* probes; 0: none known */
  unsigned flags;    /* XE_UPSCALER_SOLVED, XE_UPSCALER_STILL */
} xe_upscaler_camera;
/* @map, @flags and @agreeing as a pass was solved, into @target at
 * (@offset_x, @offset_y) render target pixels from the picture: @map is
 * replaced with the frame's when that has more behind it. Returns the
 * flags of what @map is then. */
unsigned xe_upscaler_camera_take(xe_upscaler_camera *camera, uint32_t target,
    double offset_x, double offset_y, unsigned flags, unsigned agreeing,
    double *map);

/* ---- The capture pass ---------------------------------------------------- */
#define XE_UPSCALER_CAPTURE_FILL     (1u << 0) /* write outside the rectangle too */
/* The capture shader's push constants; 128 bytes, std430. */
typedef struct xe_upscaler_capture {
  float map[16];       /* columns */
  float source_scale[2], source_offset[2]; /* output pixel centre to RT pixel */
  float motion_scale[2]; /* RT pixels to output pixels */
  float jitter[2];     /* RT pixels the frame's geometry was moved by */
  int32_t rect[4];     /* output pixels written: x0 y0 x1 y1 */
  int32_t source_max[2];
  uint32_t flags;
  float far_depth;
} xe_upscaler_capture;
/* What one resolve of the scene gives the capture pass, in guest pixels
 * unless said: the rectangle resolved on the screen, the window offset
 * that puts it on the render target, and the size of the whole picture it
 * is a part of. */
typedef struct xe_upscaler_resolve {
  int32_t x0, y0, x1, y1;
  int32_t window_x, window_y;
  uint32_t picture_width, picture_height;
  uint32_t scale_x, scale_y;         /* draw resolution scale */
  uint32_t source_width, source_height; /* render target, host pixels */
  uint32_t output_width, output_height; /* the images handed over */
} xe_upscaler_resolve;
/* False when nothing of the output is covered. @stretch_x, @stretch_y:
 * output pixels a render target pixel takes. */
int xe_upscaler_capture_setup(xe_upscaler_capture *capture,
    const xe_upscaler_resolve *resolve, const double *map, float jitter_x,
    float jitter_y, unsigned flags, float far_depth, float *stretch_x,
    float *stretch_y);

/* ---- What a picture is handed over with ---------------------------------- */
#define XE_UPSCALER_FRAME_VALID    (1u << 0) /* depth and motion were captured */
#define XE_UPSCALER_FRAME_RESET    (1u << 1)
#define XE_UPSCALER_FRAME_INVERTED (1u << 2) /* depth 1 near, 0 far */
typedef struct xe_upscaler_frame {
  uint32_t flags;
  uint32_t serial;          /* one more each picture */
  uint32_t history;         /* serial of the last picture that followed nothing */
  float jitter_x, jitter_y; /* output pixels */
} xe_upscaler_frame;
/* The pictures the frontend was given. The GPU thread draws them at its own
 * pace: the next one given can be the same again, or some after the last,
 * while its motion is from the one just before it. */
#define XE_UPSCALER_GAP_MAX 4u
typedef struct xe_upscaler_shown {
  uint32_t serial;
  int known; /* 0: the last one shown had no depth and motion */
} xe_upscaler_shown;
/* What @frame's motion is to be scaled by to reach the last one given: 0 for
 * the same picture, else the pictures between, taken to have moved alike.
 * @reset: nothing of that one applies. */
unsigned xe_upscaler_follow(xe_upscaler_shown *shown,
    const xe_upscaler_frame *frame, int *reset);

#ifdef __cplusplus
}
#endif
#endif
