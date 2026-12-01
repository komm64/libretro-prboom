/* Regression lane: savestates must be complete, load-stable snapshots.
 *
 * Boots the core, starts a new game, plays several hundred frames with
 * scripted movement/turning/firing/use input, and verifies at several
 * points (in menus and during level play, on both tic and sub-tic frames):
 *   1. serialize -> unserialize -> serialize produces byte-identical buffers
 *      with identical reported sizes, even with distinct sentinel fill bytes
 *      in the destination buffers.
 *   2. Branching from a saved point -- continuing N frames directly vs
 *      unserializing the snapshot and running the same N frames with the
 *      same inputs -- yields identical video frames on every frame and
 *      byte-identical final serialized buffers.
 *
 *   ./savestate_roundtrip_test <core> <iwad>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>

#ifdef _WIN32
#include <windows.h>
#include <process.h>
#define LIB_OPEN(p)    ((void*)LoadLibraryA(p))
#define LIB_SYM(h, n)  ((void*)GetProcAddress((HMODULE)(h), n))
#else
#include <dlfcn.h>
#include <unistd.h>
#include <sys/wait.h>
#define LIB_OPEN(p)    dlopen(p, RTLD_NOW)
#define LIB_SYM(h, n)  dlsym(h, n)
#endif

#include "libretro.h"

#define BRANCH_FRAMES 60

static unsigned long cur_frame_hash = 0;
static unsigned      cur_frame_w    = 0;
static unsigned      cur_frame_h    = 0;
static unsigned      pix_bytes      = 2;
static uint32_t      cur_buttons    = 0;
static char          sysdir[]       = ".";
static int           verbose        = 0;

static void log_cb(enum retro_log_level level, const char *fmt, ...)
{
   va_list ap;
   if (!verbose)
      return;
   (void)level;
   va_start(ap, fmt);
   vfprintf(stderr, fmt, ap);
   va_end(ap);
}

static void video_refresh(const void *data, unsigned w, unsigned h,
      size_t pitch)
{
   unsigned long hsh = 2166136261UL;
   if (data && w && h)
   {
      const unsigned char *p = (const unsigned char*)data;
      unsigned y;
      size_t row_bytes = (size_t)w * pix_bytes;
      for (y = 0; y < h; y++)
      {
         size_t x;
         const unsigned char *row = p + (size_t)y * pitch;
         for (x = 0; x < row_bytes; x++)
            hsh = (hsh ^ row[x]) * 16777619UL;
      }
      cur_frame_w = w;
      cur_frame_h = h;
   }
   cur_frame_hash = hsh & 0xffffffffUL;
}

static void audio_sample(int16_t l, int16_t r)
{
   (void)l;
   (void)r;
}

static size_t audio_batch(const int16_t *data, size_t frames)
{
   (void)data;
   return frames;
}

static void input_poll(void)
{
}

static int16_t input_state(unsigned port, unsigned device, unsigned index,
      unsigned id)
{
   (void)index;
   if (port == 0 && device == RETRO_DEVICE_JOYPAD && id < 16)
      return (cur_buttons & (1u << id)) ? 1 : 0;
   return 0;
}

static bool environ_cb(unsigned cmd, void *data)
{
   switch (cmd)
   {
      case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
         ((struct retro_log_callback*)data)->log = log_cb;
         return true;
      case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
      {
         enum retro_pixel_format fmt = *(const enum retro_pixel_format*)data;
         pix_bytes = (fmt == RETRO_PIXEL_FORMAT_XRGB8888) ? 4u : 2u;
         return true;
      }
      case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
      case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
         *(const char**)data = sysdir;
         return true;
      case RETRO_ENVIRONMENT_GET_CAN_DUPE:
         *(bool*)data = true;
         return true;
      case RETRO_ENVIRONMENT_GET_VARIABLE:
         ((struct retro_variable*)data)->value = NULL;
         return false;
      case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
         *(bool*)data = false;
         return true;
      case RETRO_ENVIRONMENT_GET_CURRENT_SOFTWARE_FRAMEBUFFER:
         return false;
      default:
         break;
   }
   return false;
}

/* Scripted input timeline:
 *   frames  60..124 : open menu -> New Game -> Episode 1 -> default skill
 *   frames 180..480 : move, turn, strafe, fire, press use
 */
static uint32_t scripted_buttons(int f)
{
   uint32_t b = 0;

   if (f >= 60 && f < 64)   b |= (1u << RETRO_DEVICE_ID_JOYPAD_START);
   if (f >= 80 && f < 84)   b |= (1u << RETRO_DEVICE_ID_JOYPAD_A);
   if (f >= 100 && f < 104) b |= (1u << RETRO_DEVICE_ID_JOYPAD_A);
   if (f >= 120 && f < 124) b |= (1u << RETRO_DEVICE_ID_JOYPAD_A);

   if (f >= 180 && f < 250) b |= (1u << RETRO_DEVICE_ID_JOYPAD_UP);
   if (f >= 200 && f < 225) b |= (1u << RETRO_DEVICE_ID_JOYPAD_RIGHT);
   if (f >= 210 && f < 250) b |= (1u << RETRO_DEVICE_ID_JOYPAD_X);
   if (f >= 250 && f < 310)
      b |= (1u << RETRO_DEVICE_ID_JOYPAD_UP)
         | (1u << RETRO_DEVICE_ID_JOYPAD_LEFT);
   if (f >= 270 && f < 315) b |= (1u << RETRO_DEVICE_ID_JOYPAD_X);
   if (f >= 310 && f < 380)
      b |= (1u << RETRO_DEVICE_ID_JOYPAD_UP)
         | (1u << RETRO_DEVICE_ID_JOYPAD_R);
   if (f >= 325 && f < 365) b |= (1u << RETRO_DEVICE_ID_JOYPAD_X);
   if (f >= 355 && f < 365) b |= (1u << RETRO_DEVICE_ID_JOYPAD_A);
   if (f >= 380 && f < 460)
      b |= (1u << RETRO_DEVICE_ID_JOYPAD_UP)
         | (1u << RETRO_DEVICE_ID_JOYPAD_RIGHT)
         | (1u << RETRO_DEVICE_ID_JOYPAD_X);
   return b;
}

static int compare_buffers(const char *label, const uint8_t *a, size_t sa,
      const uint8_t *b, size_t sb)
{
   size_t i, diffs = 0, first = 0;

   if (sa != sb)
   {
      printf("FAIL [%s]: serialize size changed (%lu vs %lu)\n",
            label, (unsigned long)sa, (unsigned long)sb);
      return 1;
   }
   for (i = 0; i < sa; i++)
   {
      if (a[i] != b[i])
      {
         if (diffs == 0)
            first = i;
         diffs++;
      }
   }
   if (diffs > 0)
   {
      printf("FAIL [%s]: %lu byte(s) differ (first at 0x%lx: %02x vs %02x)\n",
            label, (unsigned long)diffs, (unsigned long)first,
            (unsigned)a[first], (unsigned)b[first]);
      return 1;
   }
   return 0;
}

#define SYM(h, n) do { \
   *(void**)(&n) = LIB_SYM(h, #n); \
   if (!n) { fprintf(stderr, "missing %s\n", #n); return 2; } \
} while (0)

static int write_blob(const char *path, const void *buf, size_t len)
{
   FILE *fp = fopen(path, "wb");
   if (!fp)
      return 0;
   if (len > 0 && fwrite(buf, 1, len, fp) != len)
   {
      fclose(fp);
      return 0;
   }
   return fclose(fp) == 0;
}

static uint8_t *read_blob(const char *path, size_t *len_out)
{
   FILE *fp = fopen(path, "rb");
   long sz;
   uint8_t *buf;

   if (!fp)
      return NULL;
   if (fseek(fp, 0, SEEK_END) != 0)
   {
      fclose(fp);
      return NULL;
   }
   sz = ftell(fp);
   if (sz < 0 || fseek(fp, 0, SEEK_SET) != 0)
   {
      fclose(fp);
      return NULL;
   }
   buf = (uint8_t*)malloc((size_t)(sz > 0 ? sz : 1));
   if (!buf)
   {
      fclose(fp);
      return NULL;
   }
   if (sz > 0 && fread(buf, 1, (size_t)sz, fp) != (size_t)sz)
   {
      free(buf);
      fclose(fp);
      return NULL;
   }
   fclose(fp);
   *len_out = (size_t)sz;
   return buf;
}

static int run_cold_check(const char *core_path, const char *iwad_path,
      const char *state_path, int warmup_frames, int start_frame,
      const char *end_state_path, const char *hashes_path)
{
   void *h;
   struct retro_game_info info;
   void   (*retro_init)(void);
   void   (*retro_deinit)(void);
   void   (*retro_run)(void);
   size_t (*retro_serialize_size)(void);
   bool   (*retro_serialize)(void*, size_t);
   bool   (*retro_unserialize)(const void*, size_t);
   bool   (*retro_load_game)(const struct retro_game_info*);
   void   (*retro_unload_game)(void);
   void   (*retro_set_environment)(retro_environment_t);
   void   (*retro_set_video_refresh)(retro_video_refresh_t);
   void   (*retro_set_audio_sample)(retro_audio_sample_t);
   void   (*retro_set_audio_sample_batch)(retro_audio_sample_batch_t);
   void   (*retro_set_input_poll)(retro_input_poll_t);
   void   (*retro_set_input_state)(retro_input_state_t);
   uint8_t *s0 = NULL, *s_after = NULL, *s_cont = NULL, *s_load = NULL;
   uint8_t *h_raw = NULL;
   size_t sz0 = 0, sz_after = 0, sz_cont = 0, sz_load = 0, h_len = 0;
   unsigned long h_cont[BRANCH_FRAMES];
   unsigned long h_load[BRANCH_FRAMES];
   int k, vdiffs = 0, first_vdiff = -1, failures = 0;
   char label[96];

   s0 = read_blob(state_path, &sz0);
   s_cont = read_blob(end_state_path, &sz_cont);
   h_raw = read_blob(hashes_path, &h_len);
   if (!s0 || !s_cont || !h_raw || h_len != sizeof(h_cont))
   {
      fprintf(stderr, "cold-check: failed to read input blobs\n");
      free(s0); free(s_cont); free(h_raw);
      return 2;
   }
   memcpy(h_cont, h_raw, sizeof(h_cont));
   free(h_raw);

   h = LIB_OPEN(core_path);
   if (!h)
   {
      fprintf(stderr, "cold-check: failed to load %s\n", core_path);
      free(s0); free(s_cont);
      return 2;
   }

   SYM(h, retro_init);
   SYM(h, retro_deinit);
   SYM(h, retro_run);
   SYM(h, retro_serialize_size);
   SYM(h, retro_serialize);
   SYM(h, retro_unserialize);
   SYM(h, retro_load_game);
   SYM(h, retro_unload_game);
   SYM(h, retro_set_environment);
   SYM(h, retro_set_video_refresh);
   SYM(h, retro_set_audio_sample);
   SYM(h, retro_set_audio_sample_batch);
   SYM(h, retro_set_input_poll);
   SYM(h, retro_set_input_state);

   retro_set_environment(environ_cb);
   retro_set_video_refresh(video_refresh);
   retro_set_audio_sample(audio_sample);
   retro_set_audio_sample_batch(audio_batch);
   retro_set_input_poll(input_poll);
   retro_set_input_state(input_state);

   retro_init();

   memset(&info, 0, sizeof(info));
   info.path = iwad_path;
   if (!retro_load_game(&info))
   {
      fprintf(stderr, "cold-check: retro_load_game failed for %s\n", iwad_path);
      retro_deinit();
      free(s0); free(s_cont);
      return 2;
   }

   /* Optionally run menu/title frames before loading the level savestate:
    * no GS_LEVEL frame has been rendered yet (viewplayer is still NULL). */
   cur_buttons = 0;
   for (k = 0; k < warmup_frames; k++)
      retro_run();

   if (!retro_unserialize(s0, sz0))
   {
      printf("FAIL [cold-rt frame %d warmup %d]: retro_unserialize failed\n",
            start_frame, warmup_frames);
      failures++;
      goto done;
   }

   sz_after = retro_serialize_size();
   s_after = (uint8_t*)malloc(sz_after);
   if (!s_after)
   {
      failures = 2;
      goto done;
   }
   memset(s_after, 0x55, sz_after);
   if (!retro_serialize(s_after, sz_after))
   {
      printf("FAIL [cold-rt frame %d warmup %d]: retro_serialize failed\n",
            start_frame, warmup_frames);
      failures++;
      goto done;
   }
   sprintf(label, "cold-rt frame %d warmup %d", start_frame, warmup_frames);
   if (compare_buffers(label, s0, sz0, s_after, sz_after) != 0)
      failures++;
   else
      printf("OK   [%s]: %lu bytes identical\n", label, (unsigned long)sz0);

   for (k = 0; k < BRANCH_FRAMES; k++)
   {
      cur_buttons = scripted_buttons(start_frame + 1 + k);
      retro_run();
      h_load[k] = cur_frame_hash;
   }
   sz_load = retro_serialize_size();
   s_load = (uint8_t*)malloc(sz_load);
   if (!s_load)
   {
      failures = 2;
      goto done;
   }
   memset(s_load, 0x33, sz_load);
   if (!retro_serialize(s_load, sz_load))
   {
      printf("FAIL [cold-branch frame %d warmup %d]: retro_serialize failed\n",
            start_frame, warmup_frames);
      failures++;
      goto done;
   }

   for (k = 0; k < BRANCH_FRAMES; k++)
   {
      if (h_cont[k] != h_load[k])
      {
         if (first_vdiff < 0)
            first_vdiff = k;
         vdiffs++;
      }
   }
   if (vdiffs > 0)
   {
      printf("FAIL [cold-branch video frame %d+%d warmup %d]: %d/%d frames differ "
             "(first at +%d: %08lx vs %08lx)\n",
             start_frame, BRANCH_FRAMES, warmup_frames, vdiffs, BRANCH_FRAMES,
             first_vdiff, h_cont[first_vdiff], h_load[first_vdiff]);
      failures++;
   }

   sprintf(label, "cold-branch state frame %d+%d warmup %d",
         start_frame, BRANCH_FRAMES, warmup_frames);
   if (compare_buffers(label, s_cont, sz_cont, s_load, sz_load) != 0)
      failures++;
   else if (vdiffs == 0)
      printf("OK   [cold-branch frame %d+%d warmup %d]: %d video frames & %lu state bytes identical\n",
            start_frame, BRANCH_FRAMES, warmup_frames, BRANCH_FRAMES,
            (unsigned long)sz_cont);

done:
   retro_unload_game();
   retro_deinit();
   free(s0);
   free(s_after);
   free(s_cont);
   free(s_load);
   return failures ? 1 : 0;
}

static int spawn_cold_check(const char *self, const char *core_path,
      const char *iwad_path, int start_frame, int warmup_frames,
      const uint8_t *s0, size_t sz0,
      const uint8_t *s_cont, size_t sz_cont,
      const unsigned long *h_cont, size_t h_bytes)
{
   char p_s0[128], p_end[128], p_hash[128];
   char s_warm[32], s_frame[32];
   int rc = 1;

   sprintf(p_s0,   ".cold_rt_%d_%d_s0.bin", start_frame, warmup_frames);
   sprintf(p_end,  ".cold_rt_%d_%d_end.bin", start_frame, warmup_frames);
   sprintf(p_hash, ".cold_rt_%d_%d_hash.bin", start_frame, warmup_frames);
   sprintf(s_warm, "%d", warmup_frames);
   sprintf(s_frame, "%d", start_frame);

   if (!write_blob(p_s0, s0, sz0) ||
       !write_blob(p_end, s_cont, sz_cont) ||
       !write_blob(p_hash, h_cont, h_bytes))
   {
      fprintf(stderr, "failed to write temp blobs for cold check\n");
      remove(p_s0); remove(p_end); remove(p_hash);
      return 1;
   }

   fflush(stdout);
   fflush(stderr);
#ifdef _WIN32
   {
      const char *cargv[10];
      cargv[0] = self;
      cargv[1] = "--cold-check";
      cargv[2] = core_path;
      cargv[3] = iwad_path;
      cargv[4] = p_s0;
      cargv[5] = s_warm;
      cargv[6] = s_frame;
      cargv[7] = p_end;
      cargv[8] = p_hash;
      cargv[9] = NULL;
      rc = (int)_spawnv(_P_WAIT, self, cargv);
   }
#else
   {
      pid_t pid = fork();
      if (pid == 0)
      {
         char *cargv[10];
         cargv[0] = (char*)self;
         cargv[1] = (char*)"--cold-check";
         cargv[2] = (char*)core_path;
         cargv[3] = (char*)iwad_path;
         cargv[4] = p_s0;
         cargv[5] = s_warm;
         cargv[6] = s_frame;
         cargv[7] = p_end;
         cargv[8] = p_hash;
         cargv[9] = NULL;
         execv(self, cargv);
         _exit(127);
      }
      else if (pid > 0)
      {
         int status = 0;
         if (waitpid(pid, &status, 0) == pid && WIFEXITED(status))
            rc = WEXITSTATUS(status);
      }
   }
#endif

   remove(p_s0);
   remove(p_end);
   remove(p_hash);
   return rc;
}

int main(int argc, char **argv)
{
   void *h;
   struct retro_game_info info;
   void   (*retro_init)(void);
   void   (*retro_deinit)(void);
   void   (*retro_run)(void);
   size_t (*retro_serialize_size)(void);
   bool   (*retro_serialize)(void*, size_t);
   bool   (*retro_unserialize)(const void*, size_t);
   bool   (*retro_load_game)(const struct retro_game_info*);
   void   (*retro_unload_game)(void);
   void   (*retro_set_environment)(retro_environment_t);
   void   (*retro_set_video_refresh)(retro_video_refresh_t);
   void   (*retro_set_audio_sample)(retro_audio_sample_t);
   void   (*retro_set_audio_sample_batch)(retro_audio_sample_batch_t);
   void   (*retro_set_input_poll)(retro_input_poll_t);
   void   (*retro_set_input_state)(retro_input_state_t);

   /* Checkpoints: menu (30, 90), early level (185), mid-action tic and
    * sub-tic frames with movement/turning/firing and delayed thinker
    * removals (229, 230, 231, 241, 264, 285, 340). */
   static const int rt_points[] = { 30, 90, 185, 229, 230, 231, 241, 264, 285, 340 };
   static const int br_points[] = { 215, 230, 231, 290, 350 };
   int n_rt = (int)(sizeof(rt_points) / sizeof(rt_points[0]));
   int n_br = (int)(sizeof(br_points) / sizeof(br_points[0]));
   int f, c, failures = 0;

   if (getenv("PRB_VERBOSE"))
      verbose = 1;

   if (argc >= 2 && strcmp(argv[1], "--cold-check") == 0)
   {
      if (argc < 9)
      {
         fprintf(stderr, "usage: %s --cold-check <core> <iwad> <s0> <warmup> <frame> <end> <hashes>\n",
               argv[0]);
         return 2;
      }
      return run_cold_check(argv[2], argv[3], argv[4], atoi(argv[5]),
            atoi(argv[6]), argv[7], argv[8]);
   }

   if (argc < 3)
   {
      fprintf(stderr, "usage: %s <core> <iwad>\n", argv[0]);
      return 2;
   }

   h = LIB_OPEN(argv[1]);
   if (!h)
   {
      fprintf(stderr, "failed to load %s\n", argv[1]);
      return 2;
   }

   SYM(h, retro_init);
   SYM(h, retro_deinit);
   SYM(h, retro_run);
   SYM(h, retro_serialize_size);
   SYM(h, retro_serialize);
   SYM(h, retro_unserialize);
   SYM(h, retro_load_game);
   SYM(h, retro_unload_game);
   SYM(h, retro_set_environment);
   SYM(h, retro_set_video_refresh);
   SYM(h, retro_set_audio_sample);
   SYM(h, retro_set_audio_sample_batch);
   SYM(h, retro_set_input_poll);
   SYM(h, retro_set_input_state);

   retro_set_environment(environ_cb);
   retro_set_video_refresh(video_refresh);
   retro_set_audio_sample(audio_sample);
   retro_set_audio_sample_batch(audio_batch);
   retro_set_input_poll(input_poll);
   retro_set_input_state(input_state);

   retro_init();

   memset(&info, 0, sizeof(info));
   info.path = argv[2];
   if (!retro_load_game(&info))
   {
      fprintf(stderr, "retro_load_game failed for %s\n", argv[2]);
      retro_deinit();
      return 2;
   }

   for (f = 0; f <= 360; f++)
   {
      cur_buttons = scripted_buttons(f);
      retro_run();

      /* 1. Immediate save -> load -> save round-trip checks */
      for (c = 0; c < n_rt; c++)
      {
         if (f == rt_points[c])
         {
            size_t sz1, sz2;
            uint8_t *b1, *b2;
            char label[64];

            sz1 = retro_serialize_size();
            b1  = (uint8_t*)malloc(sz1);
            if (!b1) return 2;
            memset(b1, 0xAA, sz1);
            if (!retro_serialize(b1, sz1))
            {
               printf("FAIL [rt frame %d]: first retro_serialize failed\n", f);
               failures++;
               free(b1);
               continue;
            }
            if (!retro_unserialize(b1, sz1))
            {
               printf("FAIL [rt frame %d]: retro_unserialize failed\n", f);
               failures++;
               free(b1);
               continue;
            }
            sz2 = retro_serialize_size();
            b2  = (uint8_t*)malloc(sz2);
            if (!b2) { free(b1); return 2; }
            memset(b2, 0x55, sz2);
            if (!retro_serialize(b2, sz2))
            {
               printf("FAIL [rt frame %d]: second retro_serialize failed\n", f);
               failures++;
               free(b1);
               free(b2);
               continue;
            }
            sprintf(label, "roundtrip frame %d", f);
            if (compare_buffers(label, b1, sz1, b2, sz2) != 0)
               failures++;
            else
               printf("OK   [%s]: %lu bytes identical\n", label, (unsigned long)sz1);

            free(b1);
            free(b2);
         }
      }

      /* 2. Branch equivalence: continue-without-load vs load-then-continue */
      for (c = 0; c < n_br; c++)
      {
         if (f == br_points[c])
         {
            size_t sz0, sz_after, sz_cont, sz_load;
            uint8_t *s0, *s_after, *s_cont, *s_load;
            unsigned long h_cont[BRANCH_FRAMES];
            unsigned long h_load[BRANCH_FRAMES];
            int k, vdiffs = 0, first_vdiff = -1;
            char label[64];

            sz0 = retro_serialize_size();
            s0  = (uint8_t*)malloc(sz0);
            if (!s0) return 2;
            memset(s0, 0xAA, sz0);
            if (!retro_serialize(s0, sz0))
            {
               printf("FAIL [branch frame %d]: initial retro_serialize failed\n", f);
               failures++;
               free(s0);
               continue;
            }

            /* Branch A: continue directly without loading */
            for (k = 0; k < BRANCH_FRAMES; k++)
            {
               cur_buttons = scripted_buttons(f + 1 + k);
               retro_run();
               h_cont[k] = cur_frame_hash;
            }
            sz_cont = retro_serialize_size();
            s_cont  = (uint8_t*)malloc(sz_cont);
            if (!s_cont) { free(s0); return 2; }
            memset(s_cont, 0xCC, sz_cont);
            if (!retro_serialize(s_cont, sz_cont))
            {
               printf("FAIL [branch frame %d]: branch A serialize failed\n", f);
               failures++;
               free(s0); free(s_cont);
               continue;
            }

            /* Branch B: restore s0, verify immediate round-trip, then run */
            if (!retro_unserialize(s0, sz0))
            {
               printf("FAIL [branch frame %d]: retro_unserialize failed\n", f);
               failures++;
               free(s0); free(s_cont);
               continue;
            }
            sz_after = retro_serialize_size();
            s_after  = (uint8_t*)malloc(sz_after);
            if (!s_after) { free(s0); free(s_cont); return 2; }
            memset(s_after, 0x55, sz_after);
            if (!retro_serialize(s_after, sz_after))
            {
               printf("FAIL [branch frame %d]: post-load serialize failed\n", f);
               failures++;
               free(s0); free(s_cont); free(s_after);
               continue;
            }
            sprintf(label, "branch-rt frame %d", f);
            if (compare_buffers(label, s0, sz0, s_after, sz_after) != 0)
               failures++;
            free(s_after);

            for (k = 0; k < BRANCH_FRAMES; k++)
            {
               cur_buttons = scripted_buttons(f + 1 + k);
               retro_run();
               h_load[k] = cur_frame_hash;
            }
            sz_load = retro_serialize_size();
            s_load  = (uint8_t*)malloc(sz_load);
            if (!s_load) { free(s0); free(s_cont); return 2; }
            memset(s_load, 0x33, sz_load);
            if (!retro_serialize(s_load, sz_load))
            {
               printf("FAIL [branch frame %d]: branch B serialize failed\n", f);
               failures++;
               free(s0); free(s_cont); free(s_load);
               continue;
            }

            for (k = 0; k < BRANCH_FRAMES; k++)
            {
               if (h_cont[k] != h_load[k])
               {
                  if (first_vdiff < 0)
                     first_vdiff = k;
                  vdiffs++;
               }
            }
            if (vdiffs > 0)
            {
               printf("FAIL [branch video frame %d+%d]: %d/%d frames differ "
                      "(first at +%d: %08lx vs %08lx)\n",
                      f, BRANCH_FRAMES, vdiffs, BRANCH_FRAMES, first_vdiff,
                      h_cont[first_vdiff], h_load[first_vdiff]);
               failures++;
            }

            sprintf(label, "branch state frame %d+%d", f, BRANCH_FRAMES);
            if (compare_buffers(label, s_cont, sz_cont, s_load, sz_load) != 0)
               failures++;
            else if (vdiffs == 0)
               printf("OK   [branch frame %d+%d]: %d video frames & %lu state bytes identical\n",
                      f, BRANCH_FRAMES, BRANCH_FRAMES, (unsigned long)sz_cont);

            /* Cold-core round-trip & branch check in a fresh process where no
             * GS_LEVEL frame has rendered yet (viewplayer == NULL): test both
             * immediate load right after retro_load_game (warmup 0) and load
             * after menu/title frames (warmup 10). */
            if (f == 230 || f == 290)
            {
               int warmup = (f == 230) ? 0 : 10;
               if (spawn_cold_check(argv[0], argv[1], argv[2], f, warmup,
                        s0, sz0, s_cont, sz_cont, h_cont, sizeof(h_cont)) != 0)
                  failures++;
            }

            /* Restore s0 so the main timeline continues cleanly from frame f */
            if (!retro_unserialize(s0, sz0))
            {
               printf("FAIL [branch frame %d]: restore to main timeline failed\n", f);
               failures++;
            }

            free(s0);
            free(s_cont);
            free(s_load);
         }
      }
   }

   retro_unload_game();
   retro_deinit();

   if (failures > 0)
   {
      printf("FAILED (%d failure(s))\n", failures);
      return 1;
   }
   printf("PASS\n");
   return 0;
}
