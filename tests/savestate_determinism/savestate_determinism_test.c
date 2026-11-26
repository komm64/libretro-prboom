/* Regression test: save states must be frame-exact and deterministic.
 *
 * Loads a Doom 1 IWAD, navigates into E1M1 with scripted joypad input,
 * then for multiple save points (different sub-tic phases) checks:
 *   1. retro_serialize() -> retro_unserialize() -> retro_serialize()
 *      produces byte-for-byte identical state (0 differing bytes).
 *   2. Continuing M=120 frames with scripted joypad input vs unserializing
 *      and replaying the same M=120 frames with the same inputs produces:
 *      - 0 differing video frames (byte-for-byte identical pixels),
 *      - 0 differing audio batches (identical sample counts & PCM bytes),
 *      - byte-for-byte identical final serialized state.
 *
 * Usage:
 *   savestate_determinism_test <core.so|core.dll> <iwad.wad> [system_dir]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <direct.h>
typedef HMODULE lib_handle_t;
#define LIB_OPEN(p)    LoadLibraryA(p)
#define LIB_SYM(h, n)  GetProcAddress((h), (n))
#define LIB_CLOSE(h)   FreeLibrary(h)
#else
#include <dlfcn.h>
#include <unistd.h>
#include <sys/stat.h>
typedef void *lib_handle_t;
#define LIB_OPEN(p)    dlopen((p), RTLD_NOW)
#define LIB_SYM(h, n)  dlsym((h), (n))
#define LIB_CLOSE(h)   dlclose(h)
#endif

#include "libretro.h"

#define TEST_FRAMES 120
#define MAX_AUDIO_PER_FRAME 8192 /* stereo int16 samples per frame cap */

typedef struct {
   unsigned char *pixels;
   size_t         size;
   unsigned       w;
   unsigned       h;
} recorded_video_t;

typedef struct {
   int16_t *samples;
   size_t   frames; /* stereo frames */
} recorded_audio_t;

typedef struct {
   recorded_video_t video[TEST_FRAMES];
   recorded_audio_t audio[TEST_FRAMES];
   unsigned char   *final_state;
   size_t           final_state_size;
} run_capture_t;

static enum retro_pixel_format g_pix_fmt = RETRO_PIXEL_FORMAT_0RGB1555;
static const char *g_sys_dir  = ".";
static const char *g_save_dir = ".";
static uint16_t    g_joypad_mask = 0;

static unsigned char *g_cur_video = NULL;
static size_t         g_cur_video_size = 0;
static size_t         g_cur_video_cap  = 0;
static unsigned       g_cur_w = 0;
static unsigned       g_cur_h = 0;

static int16_t       *g_cur_audio = NULL;
static size_t         g_cur_audio_frames = 0;
static size_t         g_cur_audio_cap    = 0;

static void log_cb(enum retro_log_level level, const char *fmt, ...)
{
   (void)level;
   (void)fmt;
}

static void video_refresh(const void *data, unsigned w, unsigned h, size_t pitch)
{
   size_t bpp;
   size_t row_bytes;
   size_t total;
   unsigned y;
   const unsigned char *src;

   if (!data || !w || !h)
      return;

   bpp = (g_pix_fmt == RETRO_PIXEL_FORMAT_XRGB8888) ? 4u : 2u;
   row_bytes = (size_t)w * bpp;
   total = row_bytes * (size_t)h;

   if (total > g_cur_video_cap)
   {
      unsigned char *nb = (unsigned char *)realloc(g_cur_video, total);
      if (!nb)
         return;
      g_cur_video = nb;
      g_cur_video_cap = total;
   }

   src = (const unsigned char *)data;
   for (y = 0; y < h; y++)
      memcpy(g_cur_video + (size_t)y * row_bytes, src + (size_t)y * pitch, row_bytes);

   g_cur_video_size = total;
   g_cur_w = w;
   g_cur_h = h;
}

static void append_audio(const int16_t *samples, size_t frames)
{
   size_t need = g_cur_audio_frames + frames;
   if (need > g_cur_audio_cap)
   {
      size_t ncap = g_cur_audio_cap ? g_cur_audio_cap * 2 : 2048;
      int16_t *nb;
      while (ncap < need)
         ncap *= 2;
      nb = (int16_t *)realloc(g_cur_audio, ncap * 2 * sizeof(int16_t));
      if (!nb)
         return;
      g_cur_audio = nb;
      g_cur_audio_cap = ncap;
   }
   memcpy(g_cur_audio + g_cur_audio_frames * 2, samples, frames * 2 * sizeof(int16_t));
   g_cur_audio_frames += frames;
}

static void audio_sample(int16_t l, int16_t r)
{
   int16_t pair[2];
   pair[0] = l;
   pair[1] = r;
   append_audio(pair, 1);
}

static size_t audio_batch(const int16_t *data, size_t frames)
{
   if (data && frames)
      append_audio(data, frames);
   return frames;
}

static void input_poll(void) { }

static int16_t input_state(unsigned port, unsigned device, unsigned index, unsigned id)
{
   (void)index;
   if (port != 0 || device != RETRO_DEVICE_JOYPAD)
      return 0;
   if (id == RETRO_DEVICE_ID_JOYPAD_MASK)
      return (int16_t)g_joypad_mask;
   if (id < 16)
      return (g_joypad_mask & (1u << id)) ? 1 : 0;
   return 0;
}

static bool environ_cb(unsigned cmd, void *data)
{
   switch (cmd)
   {
      case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
         ((struct retro_log_callback *)data)->log = log_cb;
         return true;
      case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
         g_pix_fmt = *(const enum retro_pixel_format *)data;
         return (g_pix_fmt == RETRO_PIXEL_FORMAT_0RGB1555 ||
                 g_pix_fmt == RETRO_PIXEL_FORMAT_XRGB8888 ||
                 g_pix_fmt == RETRO_PIXEL_FORMAT_RGB565);
      case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
         *(const char **)data = g_sys_dir;
         return true;
      case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
         *(const char **)data = g_save_dir;
         return true;
      case RETRO_ENVIRONMENT_GET_CAN_DUPE:
         *(bool *)data = true;
         return true;
      case RETRO_ENVIRONMENT_GET_VARIABLE:
         ((struct retro_variable *)data)->value = NULL;
         return false;
      case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
         *(bool *)data = false;
         return true;
      case RETRO_ENVIRONMENT_GET_INPUT_BITMASKS:
         return true;
      case RETRO_ENVIRONMENT_SET_PERFORMANCE_LEVEL:
      case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS:
      case RETRO_ENVIRONMENT_SET_VARIABLES:
      case RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME:
      case RETRO_ENVIRONMENT_SET_CONTROLLER_INFO:
      case RETRO_ENVIRONMENT_SET_GEOMETRY:
      case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO:
      case RETRO_ENVIRONMENT_SET_CORE_OPTIONS:
      case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_INTL:
      case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY:
      case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2:
      case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2_INTL:
         return true;
      default:
         break;
   }
   return false;
}

typedef struct {
   lib_handle_t handle;
   void   (*retro_init)(void);
   void   (*retro_deinit)(void);
   void   (*retro_run)(void);
   bool   (*retro_load_game)(const struct retro_game_info *);
   void   (*retro_unload_game)(void);
   size_t (*retro_serialize_size)(void);
   bool   (*retro_serialize)(void *, size_t);
   bool   (*retro_unserialize)(const void *, size_t);
   void   (*retro_set_environment)(retro_environment_t);
   void   (*retro_set_video_refresh)(retro_video_refresh_t);
   void   (*retro_set_audio_sample)(retro_audio_sample_t);
   void   (*retro_set_audio_sample_batch)(retro_audio_sample_batch_t);
   void   (*retro_set_input_poll)(retro_input_poll_t);
   void   (*retro_set_input_state)(retro_input_state_t);
} core_api_t;

#define LOAD_SYM(api, field) do { \
   *(void **)(&(api)->field) = (void *)LIB_SYM((api)->handle, #field); \
   if (!(api)->field) { \
      fprintf(stderr, "missing symbol: %s\n", #field); \
      return 0; \
   } \
} while (0)

static int load_core(core_api_t *api, const char *path)
{
   memset(api, 0, sizeof(*api));
   api->handle = LIB_OPEN(path);
   if (!api->handle)
   {
      fprintf(stderr, "failed to load core: %s\n", path);
      return 0;
   }
   LOAD_SYM(api, retro_init);
   LOAD_SYM(api, retro_deinit);
   LOAD_SYM(api, retro_run);
   LOAD_SYM(api, retro_load_game);
   LOAD_SYM(api, retro_unload_game);
   LOAD_SYM(api, retro_serialize_size);
   LOAD_SYM(api, retro_serialize);
   LOAD_SYM(api, retro_unserialize);
   LOAD_SYM(api, retro_set_environment);
   LOAD_SYM(api, retro_set_video_refresh);
   LOAD_SYM(api, retro_set_audio_sample);
   LOAD_SYM(api, retro_set_audio_sample_batch);
   LOAD_SYM(api, retro_set_input_poll);
   LOAD_SYM(api, retro_set_input_state);
   return 1;
}

static unsigned char *do_serialize(const core_api_t *api, size_t *out_size)
{
   size_t sz = api->retro_serialize_size();
   unsigned char *buf = (unsigned char *)malloc(sz);
   if (!buf)
      return NULL;
   /* Poison the buffer with a non-zero pattern to catch uninitialized padding! */
   memset(buf, 0xA5, sz);
   if (!api->retro_serialize(buf, sz))
   {
      free(buf);
      return NULL;
   }
   *out_size = sz;
   return buf;
}

static size_t count_diff_bytes(const unsigned char *a, size_t alen,
                               const unsigned char *b, size_t blen,
                               size_t *first_off)
{
   size_t minlen = (alen < blen) ? alen : blen;
   size_t i;
   size_t diffs = (alen > blen) ? (alen - blen) : (blen - alen);
   int found = 0;

   for (i = 0; i < minlen; i++)
   {
      if (a[i] != b[i])
      {
         if (!found)
         {
            if (first_off)
               *first_off = i;
            found = 1;
         }
         diffs++;
      }
   }
   if (!found && diffs > 0 && first_off)
      *first_off = minlen;
   return diffs;
}

static void step_frame(const core_api_t *api, uint16_t mask)
{
   g_joypad_mask = mask;
   g_cur_audio_frames = 0;
   api->retro_run();
}

static uint16_t script_input_for_frame(int f)
{
   if (f < 25)
      return (1u << RETRO_DEVICE_ID_JOYPAD_UP) | (1u << RETRO_DEVICE_ID_JOYPAD_Y);
   if (f < 40)
      return (1u << RETRO_DEVICE_ID_JOYPAD_RIGHT) | (1u << RETRO_DEVICE_ID_JOYPAD_UP);
   if (f < 50)
      return (1u << RETRO_DEVICE_ID_JOYPAD_X);
   if (f < 65)
      return (1u << RETRO_DEVICE_ID_JOYPAD_LEFT) | (1u << RETRO_DEVICE_ID_JOYPAD_UP);
   if (f < 75)
      return (1u << RETRO_DEVICE_ID_JOYPAD_A);
   if (f < 95)
      return (1u << RETRO_DEVICE_ID_JOYPAD_L) | (1u << RETRO_DEVICE_ID_JOYPAD_X);
   if (f < 110)
      return (1u << RETRO_DEVICE_ID_JOYPAD_R) | (1u << RETRO_DEVICE_ID_JOYPAD_UP);
   return (1u << RETRO_DEVICE_ID_JOYPAD_DOWN);
}

static int capture_run(const core_api_t *api, run_capture_t *cap)
{
   int f;
   memset(cap, 0, sizeof(*cap));
   for (f = 0; f < TEST_FRAMES; f++)
   {
      step_frame(api, script_input_for_frame(f));

      cap->video[f].w = g_cur_w;
      cap->video[f].h = g_cur_h;
      cap->video[f].size = g_cur_video_size;
      if (g_cur_video_size > 0)
      {
         cap->video[f].pixels = (unsigned char *)malloc(g_cur_video_size);
         if (!cap->video[f].pixels)
            return 0;
         memcpy(cap->video[f].pixels, g_cur_video, g_cur_video_size);
      }

      cap->audio[f].frames = g_cur_audio_frames;
      if (g_cur_audio_frames > 0)
      {
         size_t bytes = g_cur_audio_frames * 2 * sizeof(int16_t);
         cap->audio[f].samples = (int16_t *)malloc(bytes);
         if (!cap->audio[f].samples)
            return 0;
         memcpy(cap->audio[f].samples, g_cur_audio, bytes);
      }
   }
   cap->final_state = do_serialize(api, &cap->final_state_size);
   return cap->final_state != NULL;
}

static void free_capture(run_capture_t *cap)
{
   int f;
   for (f = 0; f < TEST_FRAMES; f++)
   {
      free(cap->video[f].pixels);
      free(cap->audio[f].samples);
   }
   free(cap->final_state);
   memset(cap, 0, sizeof(*cap));
}

static int run_savepoint_check(const core_api_t *api, const char *label)
{
   unsigned char *s0 = NULL;
   unsigned char *s0_re = NULL;
   size_t s0_sz = 0, s0_re_sz = 0;
   run_capture_t cap_a, cap_b;
   size_t imm_diffs, final_diffs;
   size_t first_imm = 0, first_final = 0;
   int f;
   int vid_diff_cnt = 0, first_vid = -1;
   int aud_diff_cnt = 0, first_aud = -1;
   int ok = 1;

   s0 = do_serialize(api, &s0_sz);
   if (!s0)
   {
      fprintf(stderr, "[%s] initial retro_serialize failed\n", label);
      return 0;
   }

   if (!capture_run(api, &cap_a))
   {
      fprintf(stderr, "[%s] live capture failed\n", label);
      free(s0);
      return 0;
   }

   if (!api->retro_unserialize(s0, s0_sz))
   {
      fprintf(stderr, "[%s] retro_unserialize failed\n", label);
      free_capture(&cap_a);
      free(s0);
      return 0;
   }

   s0_re = do_serialize(api, &s0_re_sz);
   if (!s0_re)
   {
      fprintf(stderr, "[%s] re-serialize failed\n", label);
      free_capture(&cap_a);
      free(s0);
      return 0;
   }

   imm_diffs = count_diff_bytes(s0, s0_sz, s0_re, s0_re_sz, &first_imm);

   if (!capture_run(api, &cap_b))
   {
      fprintf(stderr, "[%s] replay capture failed\n", label);
      free(s0_re);
      free_capture(&cap_a);
      free(s0);
      return 0;
   }

   for (f = 0; f < TEST_FRAMES; f++)
   {
      if (cap_a.video[f].size != cap_b.video[f].size ||
          (cap_a.video[f].size > 0 &&
           memcmp(cap_a.video[f].pixels, cap_b.video[f].pixels, cap_a.video[f].size) != 0))
      {
         if (first_vid < 0)
            first_vid = f;
         vid_diff_cnt++;
      }

      if (cap_a.audio[f].frames != cap_b.audio[f].frames ||
          (cap_a.audio[f].frames > 0 &&
           memcmp(cap_a.audio[f].samples, cap_b.audio[f].samples,
                  cap_a.audio[f].frames * 2 * sizeof(int16_t)) != 0))
      {
         if (first_aud < 0)
            first_aud = f;
         aud_diff_cnt++;
      }
   }

   final_diffs = count_diff_bytes(cap_a.final_state, cap_a.final_state_size,
                                  cap_b.final_state, cap_b.final_state_size,
                                  &first_final);

   printf("=== %s ===\n", label);
   printf("state size               : %u bytes\n", (unsigned)s0_sz);
   printf("immediate re-ser diffs   : %u bytes", (unsigned)imm_diffs);
   if (imm_diffs)
      printf(" (first at offset %u)", (unsigned)first_imm);
   printf("\n");
   printf("video frames differing   : %d / %d", vid_diff_cnt, TEST_FRAMES);
   if (first_vid >= 0)
      printf(" (first at frame %d)", first_vid);
   printf("\n");
   printf("audio frames differing   : %d / %d", aud_diff_cnt, TEST_FRAMES);
   if (first_aud >= 0)
      printf(" (first at frame %d)", first_aud);
   printf("\n");
   printf("final state diffs        : %u bytes", (unsigned)final_diffs);
   if (final_diffs)
      printf(" (first at offset %u)", (unsigned)first_final);
   printf("\n");

   if (imm_diffs != 0 || vid_diff_cnt != 0 || aud_diff_cnt != 0 || final_diffs != 0)
      ok = 0;

   free(s0_re);
   free_capture(&cap_b);
   free_capture(&cap_a);
   free(s0);
   return ok;
}

int main(int argc, char **argv)
{
   core_api_t api;
   struct retro_game_info info;
   int i, step;
   int all_ok = 1;

   if (argc < 3)
   {
      fprintf(stderr, "usage: %s <core.so|core.dll> <iwad.wad> [system_dir]\n", argv[0]);
      return 2;
   }

   if (argc >= 4)
      g_sys_dir = argv[3];
   else
      g_sys_dir = "../..";

   if (!load_core(&api, argv[1]))
      return 2;

   api.retro_set_environment(environ_cb);
   api.retro_set_video_refresh(video_refresh);
   api.retro_set_audio_sample(audio_sample);
   api.retro_set_audio_sample_batch(audio_batch);
   api.retro_set_input_poll(input_poll);
   api.retro_set_input_state(input_state);

   api.retro_init();

   memset(&info, 0, sizeof(info));
   info.path = argv[2];
   if (!api.retro_load_game(&info))
   {
      fprintf(stderr, "retro_load_game failed for %s\n", argv[2]);
      api.retro_deinit();
      LIB_CLOSE(api.handle);
      return 2;
   }

   /* Session 1: boot cleanly and navigate menu into E1M1:
    * A x 4 (Open Menu -> New Game -> Episode 1 -> Skill). */
   for (i = 0; i < 15; i++)
      step_frame(&api, 0);
   for (step = 0; step < 4; step++)
   {
      for (i = 0; i < 4; i++)
         step_frame(&api, (1u << RETRO_DEVICE_ID_JOYPAD_A));
      for (i = 0; i < 12; i++)
         step_frame(&api, 0);
   }

   /* Wait for melt/wipe to finish, then move & fire so physics, SFX, music,
    * interpolation and sub-tic state are all active. */
   for (i = 0; i < 60; i++)
      step_frame(&api, 0);
   for (i = 0; i < 10; i++)
      step_frame(&api, (1u << RETRO_DEVICE_ID_JOYPAD_UP) | (1u << RETRO_DEVICE_ID_JOYPAD_X));
   for (i = 0; i < 7; i++)
      step_frame(&api, (1u << RETRO_DEVICE_ID_JOYPAD_RIGHT) | (1u << RETRO_DEVICE_ID_JOYPAD_UP));

   /* Sanity-check that we are actually inside E1M1 (a loaded level's
    * serialize size reflects live thinkers and exceeds the 0x30000 floor). */
   if (api.retro_serialize_size() < 250000u)
   {
      fprintf(stderr, "ERROR: expected E1M1 to be loaded (serialize_size=%u)\n",
              (unsigned)api.retro_serialize_size());
      all_ok = 0;
   }

   /* Test 1: E1M1 mid-action save point A */
   if (!run_savepoint_check(&api, "e1m1_phase_a"))
      all_ok = 0;

   /* Advance 1 frame (different 35Hz/60fps sub-tic phase, mid-turn + fire) */
   step_frame(&api, (1u << RETRO_DEVICE_ID_JOYPAD_LEFT) | (1u << RETRO_DEVICE_ID_JOYPAD_X));

   /* Test 2: E1M1 mid-action save point B (different sub-tic phase) */
   if (!run_savepoint_check(&api, "e1m1_phase_b"))
      all_ok = 0;

   /* Test 3: Divergent branch replay (save S0, run Branch A, restore S0,
    * run a completely different Branch B with menu/combat/turning, restore S0,
    * re-run Branch A and require byte-identical video, audio and state). */
   {
      unsigned char *s0 = NULL, *s0_re = NULL;
      size_t s0_sz = 0, s0_re_sz = 0;
      run_capture_t cap_a, cap_b;
      size_t imm_diffs, final_diffs, first_imm = 0, first_final = 0;
      int f, vid_diff = 0, aud_diff = 0, first_vid = -1, first_aud = -1;

      s0 = do_serialize(&api, &s0_sz);
      if (!s0 || !capture_run(&api, &cap_a))
      {
         fprintf(stderr, "[e1m1_divergent_branch] Branch A capture failed\n");
         free(s0);
         all_ok = 0;
      }
      else
      {
         /* Restore S0 and play a divergent Branch B (turning, firing, opening menu) */
         if (!api.retro_unserialize(s0, s0_sz))
         {
            fprintf(stderr, "[e1m1_divergent_branch] restore before Branch B failed\n");
            all_ok = 0;
         }
         for (i = 0; i < 30; i++)
            step_frame(&api, (1u << RETRO_DEVICE_ID_JOYPAD_DOWN) |
                             (1u << RETRO_DEVICE_ID_JOYPAD_LEFT) |
                             (1u << RETRO_DEVICE_ID_JOYPAD_X));
         for (i = 0; i < 4; i++)
            step_frame(&api, (1u << RETRO_DEVICE_ID_JOYPAD_START));
         for (i = 0; i < 10; i++)
            step_frame(&api, (1u << RETRO_DEVICE_ID_JOYPAD_DOWN));
         for (i = 0; i < 20; i++)
            step_frame(&api, 0);

         /* Restore S0 again, verify immediate re-serialize, then replay Branch A */
         if (!api.retro_unserialize(s0, s0_sz))
         {
            fprintf(stderr, "[e1m1_divergent_branch] restore after Branch B failed\n");
            all_ok = 0;
         }
         s0_re = do_serialize(&api, &s0_re_sz);
         imm_diffs = s0_re ? count_diff_bytes(s0, s0_sz, s0_re, s0_re_sz, &first_imm) : 1;

         if (!capture_run(&api, &cap_b))
         {
            fprintf(stderr, "[e1m1_divergent_branch] Branch A replay failed\n");
            all_ok = 0;
         }
         else
         {
            for (f = 0; f < TEST_FRAMES; f++)
            {
               if (cap_a.video[f].size != cap_b.video[f].size ||
                   (cap_a.video[f].size > 0 &&
                    memcmp(cap_a.video[f].pixels, cap_b.video[f].pixels,
                           cap_a.video[f].size) != 0))
               {
                  if (first_vid < 0) first_vid = f;
                  vid_diff++;
               }
               if (cap_a.audio[f].frames != cap_b.audio[f].frames ||
                   (cap_a.audio[f].frames > 0 &&
                    memcmp(cap_a.audio[f].samples, cap_b.audio[f].samples,
                           cap_a.audio[f].frames * 2 * sizeof(int16_t)) != 0))
               {
                  if (first_aud < 0) first_aud = f;
                  aud_diff++;
               }
            }
            final_diffs = count_diff_bytes(cap_a.final_state, cap_a.final_state_size,
                                           cap_b.final_state, cap_b.final_state_size,
                                           &first_final);
            printf("=== e1m1_divergent_branch ===\n");
            printf("state size               : %u bytes\n", (unsigned)s0_sz);
            printf("immediate re-ser diffs   : %u bytes", (unsigned)imm_diffs);
            if (imm_diffs) printf(" (first at offset %u)", (unsigned)first_imm);
            printf("\n");
            printf("video frames differing   : %d / %d", vid_diff, TEST_FRAMES);
            if (first_vid >= 0) printf(" (first at frame %d)", first_vid);
            printf("\n");
            printf("audio frames differing   : %d / %d", aud_diff, TEST_FRAMES);
            if (first_aud >= 0) printf(" (first at frame %d)", first_aud);
            printf("\n");
            printf("final state diffs        : %u bytes", (unsigned)final_diffs);
            if (final_diffs) printf(" (first at offset %u)", (unsigned)first_final);
            printf("\n");
            if (imm_diffs != 0 || vid_diff != 0 || aud_diff != 0 || final_diffs != 0)
               all_ok = 0;
            free_capture(&cap_b);
         }
         free(s0_re);
         free_capture(&cap_a);
         free(s0);
      }
   }

   /* Session 2: title screen (non-level gamestate) */
   api.retro_unload_game();
   api.retro_deinit();
   api.retro_init();
   if (!api.retro_load_game(&info))
   {
      fprintf(stderr, "retro_load_game (session 2) failed for %s\n", argv[2]);
      api.retro_deinit();
      LIB_CLOSE(api.handle);
      return 2;
   }
   for (i = 0; i < 15; i++)
      step_frame(&api, 0);
   if (!run_savepoint_check(&api, "title_screen"))
      all_ok = 0;

   api.retro_unload_game();
   api.retro_deinit();
   LIB_CLOSE(api.handle);

   free(g_cur_video);
   free(g_cur_audio);

   if (!all_ok)
   {
      printf("FAIL\n");
      return 1;
   }
   printf("PASS\n");
   return 0;
}
