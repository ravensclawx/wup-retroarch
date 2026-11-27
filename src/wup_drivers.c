/* RetroArch on the Wii U GamePad (wup-homebrew 2, libwup): its drivers for the pad, in the shape every console port
 * has (video, audio, input, the controller, the platform), registered in RetroArch's lists by gen.py.
 *
 *   Video: the game's frames and RGUI's menu onto the pad's 8-bit screen through a palette (below: half the memory and
 *     the writes of RGB565). A game at the largest whole scale that fits (a Game Boy's 160 x 144: 480 x 432), centred; RGUI at the
 *     pad's shape (424 x 240, gen.py) twice over (848 x 480). Each picture row is made once and copied for the rows it
 *     is repeated on. Vsync adaptive. RetroArch's framerate, when asked for, beside the game.
 *   Audio: 16-bit stereo at 48 kHz into libwup's speaker ring (RetroArch's flush made integer: gen.py).
 *   Controller: the pad's buttons as RetroArch's (button n is RETRO_DEVICE_ID_JOYPAD_n, with a built-in profile for
 *     the bindings: gen.py), both sticks, the rumble motor. Home: the menu over a game; with no game, back to the
 *     Homebrew Menu.
 *   Platform: everything of RetroArch's in its own folder, the one its .wup is in (/apps/retroarch: libwup's
 *     wup_app_dir): its settings, saves and states, the games (roms/), and the cores (cores/), libraries loaded as
 *     RetroArch runs (HAVE_DYNAMIC: libwup's dlopen, include/dlfcn.h). Nothing at the filesystem's root. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "wup.h"
#include "gfx.h"

#include "retroarch.h"
#include "configuration.h"
#include "defaults.h"
#include "command.h"
#include "gfx/video_driver.h"
#include "audio/audio_driver.h"
#include "input/input_driver.h"
#include "frontend/frontend_driver.h"
#include "file/file_path.h"
#include "string/stdstring.h"
#include "paths.h"
#ifdef HAVE_MENU
#include "menu/menu_driver.h"
#include "tasks/tasks_internal.h"
#endif

/* an abort or a failed assert (RetroArch's, or a core's) leaves a note, logs/abort.txt in its folder: who called it
   (in a core: the library and the offset in it), and the memory free then */
#include <dlfcn.h>
#include <unistd.h>
static const char *base_dir(void) {                    /* RetroArch's folder: its .wup's */
   const char *d = wup_app_dir();
   return d && *d ? d : "/apps/retroarch";
}
static void abort_note(const char *what, const char *detail, void *from) {
   char path[96]; snprintf(path, sizeof path, "%s/logs/abort.txt", base_dir());
   FILE *f = fopen(path, "w");
   if (f) {
      unsigned off = 0; const char *lib = wup_dl_where(from, &off);
      extern size_t wup_mem_free(void);
      fprintf(f, "%s %s\nfrom %p (%s + 0x%x)\nfree memory %u KB\n", what, detail ? detail : "", from, lib ? lib : "RetroArch", off, (unsigned)(wup_mem_free() >> 10));
      fclose(f);
   }
}
/* a path RetroArch would make a folder of (gen.py: retro_vfs_mkdir_impl): refused if it is not text (a pointer to
   memory since reused), with a note of who asked (logs/badpath.txt: the caller, and what on the stack looks like code) */
int wup_path_refused(const char *path, void *from) {
   const unsigned char *p = (const unsigned char *)path;
   int n = 0;
   if (!p) return 1;
   for (; p[n] && n < 255; n++) if (p[n] < 0x20 || p[n] > 0x7e) break;
   if (!p[n]) return 0;
   char note[96]; snprintf(note, sizeof note, "%s/logs/badpath.txt", base_dir());
   FILE *f = fopen(note, "w");
   if (f) {
      extern char __bss_start[];
      volatile uint32_t mark = 0; const uint32_t *sp = (const uint32_t *)&mark;
      fprintf(f, "mkdir of a path that is not text (%d good bytes), from %p\nstack:", n, from);
      for (int i = 0, k = 0; i < 400 && k < 24; i++)
         if (sp[i] >= 0x80000u && sp[i] < (uint32_t)__bss_start) { fprintf(f, " %08x", (unsigned)sp[i]); k++; }
      fprintf(f, "\n");
      fclose(f);
   }
   return 1;
}
void abort(void) { abort_note("abort", NULL, __builtin_return_address(0)); _exit(134); }
void __assert_func(const char *file, int line, const char *func, const char *expr) {
   char d[200]; snprintf(d, sizeof d, "%s:%d %s: %s", file ? file : "", line, func ? func : "", expr ? expr : "");
   abort_note("assert", d, __builtin_return_address(0)); _exit(134);
}

/* ================= video =================
   The pad's 8-bit screen (854 x 480, 256 colours from a palette): a frame is written as indices, through a hash from
   each RGB565 colour to its index, given as colours appear (a Game Boy's frame has at most 56; RGUI a dozen). Half the
   bytes of an RGB565 screen to write, and half the memory: the rest of screen 1 goes to the heap (libwup). Should a
   game ever show more than 255 colours, the palette starts over (that frame may show a few wrong for a moment).
   Index 0 is black: the borders. */
typedef struct {
   const uint16_t *menu;           /* RGUI's frame (its own buffer), menu_w x menu_h */
   unsigned menu_w, menu_h;
   bool menu_on, cleared;
   bool menu_new;                  /* RGUI drew its frame again (it gives it only then): to the screen */
   unsigned last_w, last_h;        /* the game's last frame size: the screen cleared when it changes */
} wup_video_t;

static uint8_t *scr;                                   /* the 8-bit screen */
static unsigned stride;
static bool video_nonblock;                            /* (fast forward: no waiting for the screen) */
/* RGB565 -> index: a hash of 1024 places (3 KB; a table of every colour was 64 KB), open addressing; index 0: none */
#define HASH_N 1024
static uint16_t hash_rgb[HASH_N];
static uint8_t hash_idx[HASH_N];
static unsigned pal_n = 1;
static uint16_t last_c; static unsigned last_i;         /* (runs of one colour: most of a frame) */
static inline unsigned hash_of(uint16_t c) { return (unsigned)(c * 0x9e37u) >> 6 & (HASH_N - 1); }

static unsigned pal_add(uint16_t c) {
   if (pal_n == 256) { memset(hash_idx, 0, sizeof hash_idx); pal_n = 1; last_i = 0; }   /* (full: start over) */
   unsigned i = pal_n++, h = hash_of(c);
   unsigned r = c >> 11, g = c >> 5 & 63, b = c & 31;
   while (hash_idx[h]) h = (h + 1) & (HASH_N - 1);
   hash_rgb[h] = c; hash_idx[h] = (uint8_t)i;
   wup_palette((int)i, (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2));
   return i;
}
static inline unsigned px(uint16_t c) {
   if (c == last_c && last_i) return last_i;
   unsigned h = hash_of(c), i;
   while ((i = hash_idx[h]) && hash_rgb[h] != c) h = (h + 1) & (HASH_N - 1);
   if (!i) i = pal_add(c);
   last_c = c; last_i = i;
   return i;
}
static inline uint16_t to565(uint32_t c) { return (uint16_t)((c >> 8 & 0xf800) | (c >> 5 & 0x07e0) | (c >> 3 & 0x001f)); }

static char osd_shown[160];                            /* (what the on-screen text shows: below) */
static void clear_screen(void) { memset(scr, 0, stride * GFX_H); osd_shown[0] = 0; }

/* rows of src (w x h, pitch bytes, RGB565 or XRGB8888) to the screen at x0 (a multiple of 4), y0, each pixel
   scale x scale: a row made once (word stores at 2 and 3 times), copied for the rows it repeats on */
static void blit(const void *src, unsigned w, unsigned h, unsigned pitch, bool rgb32, int x0, int y0, int scale) {
   for (unsigned y = 0; y < h; y++) {
      uint8_t *d = scr + (unsigned)(y0 + (int)y * scale) * stride + (unsigned)x0;
      const uint16_t *s = (const uint16_t *)((const uint8_t *)src + y * pitch);
      const uint32_t *s32 = (const uint32_t *)s;
      #define SRC(x) (rgb32 ? px(to565(s32[x])) : px(s[x]))
      if (scale == 3 && !(w & 3)) {                    /* (four pixels, twelve bytes: three words) */
         uint32_t *d32 = (uint32_t *)d;
         for (unsigned x = 0; x < w; x += 4) {
            uint32_t a = SRC(x), b = SRC(x + 1), c = SRC(x + 2), e = SRC(x + 3);
            d32[0] = a | a << 8 | a << 16 | b << 24;
            d32[1] = b | b << 8 | c << 16 | c << 24;
            d32[2] = c | e << 8 | e << 16 | e << 24;
            d32 += 3;
         }
      } else if (scale == 2 && !(w & 1)) {             /* (two pixels, a word) */
         uint32_t *d32 = (uint32_t *)d;
         for (unsigned x = 0; x < w; x += 2) { uint32_t a = SRC(x), b = SRC(x + 1); *d32++ = a | a << 8 | b << 16 | b << 24; }
      } else {
         for (unsigned x = 0; x < w; x++) { uint8_t i = (uint8_t)SRC(x); for (int k = 0; k < scale; k++) *d++ = i; }
      }
      #undef SRC
      uint8_t *row = scr + (unsigned)(y0 + (int)y * scale) * stride + (unsigned)x0;
      for (int k = 1; k < scale; k++) memcpy(row + (unsigned)k * stride, row, w * (unsigned)scale);
   }
}

/* ---- on the screen, beside the game: RetroArch's framerate, when its setting asks for it (Settings > On-Screen
   Display > Notifications > Display Framerate: frames run in the last second), in the margin at the left. Drawn with
   libwup's text into a small strip of RGB565 (allocated the first time), then onto the screen through the palette;
   when it changes. Nothing else is drawn over RetroArch. */
static uint32_t osd_t0;
static int osd_frames;
static char osd_fps[24];
static px_t *osd_strip;
#define OSD_H 22
static void osd_count(void) {
   uint32_t now = wup_us();
   osd_frames++;
   if (!osd_t0) osd_t0 = now;
   if (now - osd_t0 >= 1000000u) {
      unsigned tenths = (unsigned)((uint64_t)osd_frames * 10000000u / (now - osd_t0));
      snprintf(osd_fps, sizeof osd_fps, "%u.%u FPS", tenths / 10, tenths % 10);
      osd_frames = 0; osd_t0 = now;
   }
}
static void osd_line(int x, int y, int w, const char *text, bool centred) {   /* (w: a multiple of 4, at most 192) */
   (void)centred;
   if (w > 192) w = 192;
   if (!osd_strip && !(osd_strip = (px_t *)malloc(192 * OSD_H * sizeof(px_t)))) return;
   memset(osd_strip, 0, (size_t)w * OSD_H * sizeof(px_t));
   if (text && *text) {
      gfx_target(osd_strip, w, OSD_H);
      gfx_text(&font_small, 12, OSD_H - 6, text, RGB(200, 200, 200));
   }
   blit(osd_strip, (unsigned)w, OSD_H, (unsigned)w * sizeof(px_t), false, x, y, 1);
}
static void osd_draw(int left, bool fps_show) {
   const char *now = fps_show ? osd_fps : "";
   if (!strcmp(now, osd_shown)) return;
   strlcpy(osd_shown, now, sizeof osd_shown);
   if (left >= 24) osd_line(0, 6, left & ~3, now, false);
}
/* vsync, adaptive: a frame done early waits for the screen's refresh (59.94 a second, the game's pace); a frame that
   ran late does not, or each slow frame would cost two refreshes */
static uint32_t vsync_last;
static void vsync(void) {
   if (!video_nonblock && wup_us() - vsync_last < 16000u) wup_vblank();
   vsync_last = wup_us();
}
static void shown(void) { wup_present8(0, 0); }       /* (screen 1 is write-through: nothing to clean; the first frame
                                                          fades the app in) */

/* the 8-bit screen, black, and the rest of screen 1 to the heap: at the very start (main), before RetroArch loads
   anything: a core started with a game loads it before the video driver starts, and needs that memory then */
static void screen_start(void) {
   if (scr) return;
   scr = wup_screen8(); stride = wup_stride8();
   wup_palette(0, 0);
   wup_large_take_screen_rest();
}
static void *wup_gfx_init(const video_info_t *video, input_driver_t **input, void **input_data) {
   wup_video_t *v = (wup_video_t *)calloc(1, sizeof *v);
   if (!v) return NULL;
   screen_start();
   clear_screen();
   if (input && input_data) {
      settings_t *settings = config_get_ptr();
      void *in = input_driver_init_wrap(&input_wup, settings->arrays.input_joypad_driver);
      *input = in ? &input_wup : NULL;
      *input_data = in;
   }
   (void)video;
   return v;
}

static bool wup_gfx_frame(void *data, const void *frame, unsigned width, unsigned height, uint64_t frame_count,
      unsigned pitch, const char *msg, video_frame_info_t *video_info) {
   wup_video_t *v = (wup_video_t *)data;
   (void)frame_count;
   if (!v) return true;
   osd_count();
#ifdef HAVE_MENU
   bool menu_alive = (video_info->menu_st_flags & MENU_ST_FLAG_ALIVE) ? true : false;
   if (v->menu_on) {
      menu_driver_frame(menu_alive, video_info);
      if (v->menu && v->menu_w && v->menu_h) {
         int scale = v->menu_w * 2 <= GFX_W && v->menu_h * 2 <= GFX_H ? 2 : 1;
         int x0 = ((GFX_W - (int)v->menu_w * scale) / 2) & ~3, y0 = (GFX_H - (int)v->menu_h * scale) / 2;
         if (!v->cleared) { clear_screen(); v->cleared = true; v->menu_new = true; }
         if (v->menu_new) {                             /* (only when RGUI drew it again: the menu is still most of
                                                           the time) */
            blit(v->menu, v->menu_w, v->menu_h, v->menu_w * 2, false, x0, y0, scale);
            v->menu_new = false;
            shown();
         }
      }
      wup_vblank();                                     /* (one frame per refresh: 59.94 a second) */
      return true;
   }
#endif
   if (!frame || !width || !height) { vsync(); return true; }   /* (a duped frame: the screen keeps the last) */
   bool rgb32 = video_state_get_ptr()->pix_fmt == RETRO_PIXEL_FORMAT_XRGB8888;   /* (the core's format) */
   int scale = 1;
   while ((int)width * (scale + 1) <= GFX_W && (int)height * (scale + 1) <= GFX_H) scale++;
   int x0 = ((GFX_W - (int)width * scale) / 2) & ~3, y0 = (GFX_H - (int)height * scale) / 2;   /* (x0: word stores) */
   if (width != v->last_w || height != v->last_h || v->cleared) { clear_screen(); v->last_w = width; v->last_h = height; v->cleared = false; }
   blit(frame, width, height, pitch, rgb32, x0, y0, scale);
   (void)msg;
   osd_draw(x0, video_info->fps_show);
   shown();
   vsync();
   return true;
}

static void wup_gfx_set_nonblock_state(void *data, bool toggle, bool adaptive, unsigned swap) { (void)data; (void)adaptive; (void)swap; video_nonblock = toggle; }
static bool wup_gfx_alive(void *data) { (void)data; return true; }
static bool wup_gfx_focus(void *data) { (void)data; return true; }
static bool wup_gfx_suppress_screensaver(void *data, bool enable) { (void)data; (void)enable; return false; }
static bool wup_gfx_has_windowed(void *data) { (void)data; return false; }
static bool wup_gfx_set_shader(void *data, enum rarch_shader_type type, const char *path) { (void)data; (void)type; (void)path; return false; }
static void wup_gfx_free(void *data) { free(data); }
static void wup_gfx_viewport_info(void *data, struct video_viewport *vp) {
   (void)data; memset(vp, 0, sizeof *vp);
   vp->width = vp->full_width = GFX_W; vp->height = vp->full_height = GFX_H;
}

/* RGUI's frame: its own buffer, which stays until its next (drawn from where it is: a copy cost 150 KB) */
static void wup_set_texture_frame(void *data, const void *frame, bool rgb32, unsigned width, unsigned height, float alpha) {
   wup_video_t *v = (wup_video_t *)data;
   (void)alpha;
   if (!v || rgb32) return;
   v->menu = (uint16_t *)frame; v->menu_w = width; v->menu_h = height; v->menu_new = true;
}
static void wup_set_texture_enable(void *data, bool state, bool full_screen) {
   wup_video_t *v = (wup_video_t *)data;
   (void)full_screen;
   if (!v) return;
   if (v->menu_on != state) v->cleared = false;
   v->menu_on = state;
   if (!state) v->cleared = true;                       /* (the game's frame: the screen cleared first) */
}
static float wup_get_refresh_rate(void *data) { (void)data; return 59.94f; }
static const video_poke_interface_t wup_poke = {     /* (by name: the interface is long) */
   .get_refresh_rate = wup_get_refresh_rate,
   .set_texture_frame = wup_set_texture_frame,
   .set_texture_enable = wup_set_texture_enable,
};
static void wup_gfx_get_poke_interface(void *data, const video_poke_interface_t **iface) { (void)data; *iface = &wup_poke; }

video_driver_t video_wup = {
   wup_gfx_init, wup_gfx_frame, wup_gfx_set_nonblock_state, wup_gfx_alive, wup_gfx_focus,
   wup_gfx_suppress_screensaver, wup_gfx_has_windowed, wup_gfx_set_shader, wup_gfx_free, "wup",
   NULL, NULL, wup_gfx_viewport_info, NULL, NULL,
#ifdef HAVE_OVERLAY
   NULL,
#endif
   wup_gfx_get_poke_interface,
};

/* ================= audio ================= */
static bool audio_nonblock;
static void *wup_audio_init(const char *device, unsigned rate, unsigned latency, unsigned block_frames, unsigned *new_rate) {
   (void)device; (void)rate; (void)latency; (void)block_frames;
   if (wup_audio_open()) return NULL;
   if (new_rate) *new_rate = 48000;
   return (void *)1;
}
static ssize_t wup_audio_write(void *data, const void *buf, size_t size) {
   const int16_t *s = (const int16_t *)buf;
   int frames = (int)(size / 4), done = 0;
   (void)data;
   while (done < frames) {
      int k = wup_audio_queue(s + 2 * done, frames - done);
      done += k;
      if (done < frames) { if (audio_nonblock) break; wup_sleep(1); }
   }
   return (ssize_t)done * 4;
}
static bool wup_audio_stop(void *data) { (void)data; return true; }
static bool wup_audio_start(void *data, bool is_shutdown) { (void)data; (void)is_shutdown; return true; }
static bool wup_audio_alive(void *data) { (void)data; return true; }
static void wup_audio_set_nonblock_state(void *data, bool state) { (void)data; audio_nonblock = state; }
static void wup_audio_free(void *data) { (void)data; }
static bool wup_audio_use_float(void *data) { (void)data; return false; }
static size_t wup_audio_write_avail(void *data) { (void)data; return (size_t)wup_audio_room() * 4; }
static size_t wup_audio_buffer_size(void *data) { (void)data; return (size_t)(wup_audio_room() + wup_audio_queued()) * 4; }
audio_driver_t audio_wup = {
   wup_audio_init, wup_audio_write, wup_audio_stop, wup_audio_start, wup_audio_alive, wup_audio_set_nonblock_state,
   wup_audio_free, wup_audio_use_float, "wup", NULL, NULL, wup_audio_write_avail, wup_audio_buffer_size,
};

/* ================= the controller ================= */
static uint16_t pad_bits;                              /* bit n: RETRO_DEVICE_ID_JOYPAD_n held */
static int16_t sticks[4];                              /* left x, y, right x, y: -0x7fff..0x7fff, down and right positive */
static const struct { unsigned wup, retro; } button_map[] = {
   { WUP_B, RETRO_DEVICE_ID_JOYPAD_B }, { WUP_Y, RETRO_DEVICE_ID_JOYPAD_Y }, { WUP_MINUS, RETRO_DEVICE_ID_JOYPAD_SELECT },
   { WUP_PLUS, RETRO_DEVICE_ID_JOYPAD_START }, { WUP_UP, RETRO_DEVICE_ID_JOYPAD_UP }, { WUP_DOWN, RETRO_DEVICE_ID_JOYPAD_DOWN },
   { WUP_LEFT, RETRO_DEVICE_ID_JOYPAD_LEFT }, { WUP_RIGHT, RETRO_DEVICE_ID_JOYPAD_RIGHT }, { WUP_A, RETRO_DEVICE_ID_JOYPAD_A },
   { WUP_X, RETRO_DEVICE_ID_JOYPAD_X }, { WUP_L, RETRO_DEVICE_ID_JOYPAD_L }, { WUP_R, RETRO_DEVICE_ID_JOYPAD_R },
   { WUP_ZL, RETRO_DEVICE_ID_JOYPAD_L2 }, { WUP_ZR, RETRO_DEVICE_ID_JOYPAD_R2 }, { WUP_L3, RETRO_DEVICE_ID_JOYPAD_L3 },
   { WUP_R3, RETRO_DEVICE_ID_JOYPAD_R3 },
};
static void *wup_joypad_init(void *data) {
   (void)data;
   input_autoconfigure_connect("Wii U GamePad", NULL, "wup", 0, 0, 0);   /* (its built-in profile: the bindings) */
   return (void *)-1;
}
static bool wup_joypad_query_pad(unsigned port) { return port == 0; }
static void wup_joypad_destroy(void) { }
static int32_t wup_joypad_button(unsigned port, uint16_t joykey) { return port == 0 && joykey < 16 && (pad_bits >> joykey & 1); }
static int16_t wup_joypad_axis_state(uint32_t joyaxis) {
   if (AXIS_NEG_GET(joyaxis) < 4) { int16_t v = sticks[AXIS_NEG_GET(joyaxis)]; return v < 0 ? v : 0; }
   if (AXIS_POS_GET(joyaxis) < 4) { int16_t v = sticks[AXIS_POS_GET(joyaxis)]; return v > 0 ? v : 0; }
   return 0;
}
static int16_t wup_joypad_axis(unsigned port, uint32_t joyaxis) { return port == 0 ? wup_joypad_axis_state(joyaxis) : 0; }
static int16_t wup_joypad_state(rarch_joypad_info_t *info, const struct retro_keybind *binds, unsigned port) {
   int16_t ret = 0;
   if (info->joy_idx != 0) return 0;
   (void)port;
   for (unsigned i = 0; i < RARCH_FIRST_CUSTOM_BIND; i++) {
      const uint64_t joykey = binds[i].joykey != NO_BTN ? binds[i].joykey : info->auto_binds[i].joykey;
      const uint32_t joyaxis = binds[i].joyaxis != AXIS_NONE ? binds[i].joyaxis : info->auto_binds[i].joyaxis;
      if ((uint16_t)joykey != NO_BTN && (uint16_t)joykey < 16 && (pad_bits >> (uint16_t)joykey & 1)) ret |= 1 << i;
      else if (joyaxis != AXIS_NONE && abs(wup_joypad_axis_state(joyaxis)) > (int)(info->axis_threshold * 0x8000)) ret |= 1 << i;
   }
   return ret;
}
static void wup_joypad_get_buttons(unsigned port, input_bits_t *state) {
   if (port == 0) { BITS_COPY16_PTR(state, pad_bits); } else BIT256_CLEAR_ALL_PTR(state);
}
static int16_t stick(int which, int axis, int flip) {
   int v = wup_stick(which, axis) * 0x7fff / 1100;    /* (libwup: about +-1100 at full tilt) */
   if (flip) v = -v;
   return (int16_t)(v > 0x7fff ? 0x7fff : v < -0x7fff ? -0x7fff : v);
}
static void wup_joypad_poll(void) {
   static unsigned held;
   unsigned b = wup_buttons();
   uint16_t bits = 0;
   for (unsigned i = 0; i < sizeof button_map / sizeof *button_map; i++) if (b & button_map[i].wup) bits |= (uint16_t)(1u << button_map[i].retro);
   pad_bits = bits;
   sticks[0] = stick(0, 0, 0); sticks[1] = stick(0, 1, 1);   /* (RetroArch: down positive; libwup: up positive) */
   sticks[2] = stick(1, 0, 0); sticks[3] = stick(1, 1, 1);
   if ((b & ~held) & WUP_HOME) {                      /* Home: the menu over the game; with no game, back to the
                                                         Homebrew Menu */
      if (retroarch_ctl(RARCH_CTL_IS_DUMMY_CORE, NULL)) command_event(CMD_EVENT_QUIT, NULL);
      else command_event(CMD_EVENT_MENU_TOGGLE, NULL);
   }
   held = b;
}
static bool wup_joypad_rumble(unsigned pad, enum retro_rumble_effect effect, uint16_t strength) {
   static uint16_t s[2];
   if (pad != 0 || (unsigned)effect > 1) return false;
   s[effect] = strength;
   wup_rumble(s[0] || s[1]);
   return true;
}
static const char *wup_joypad_name(unsigned pad) { return pad == 0 ? "Wii U GamePad" : NULL; }
input_device_driver_t wup_joypad = {
   wup_joypad_init, wup_joypad_query_pad, wup_joypad_destroy, wup_joypad_button, wup_joypad_state,
   wup_joypad_get_buttons, wup_joypad_axis, wup_joypad_poll, wup_joypad_rumble, NULL, wup_joypad_name, "wup",
};

/* ================= input (the controller alone) ================= */
static void *wup_input_init(const char *joypad_driver) { (void)joypad_driver; return (void *)-1; }
static void wup_input_free(void *data) { (void)data; }
static uint64_t wup_input_get_capabilities(void *data) { (void)data; return (1 << RETRO_DEVICE_JOYPAD) | (1 << RETRO_DEVICE_ANALOG); }
input_driver_t input_wup = {
   wup_input_init, NULL, NULL, wup_input_free, NULL, NULL, wup_input_get_capabilities, "wup", NULL, NULL,
};

/* ================= the platform ================= */
#define BASE base_dir()
static void dir_(enum default_dirs d, const char *sub) {
   fill_pathname_join(g_defaults.dirs[d], BASE, sub, sizeof(g_defaults.dirs[d]));
   mkdir(g_defaults.dirs[d], 0777);
}
static void wup_get_env(int *argc, char *argv[], void *args, void *params_data) {
   (void)argc; (void)argv; (void)args; (void)params_data;
   mkdir(BASE, 0777);
   dir_(DEFAULT_DIR_CORE, "cores"); dir_(DEFAULT_DIR_CORE_INFO, "info"); dir_(DEFAULT_DIR_ASSETS, "assets");
   dir_(DEFAULT_DIR_MENU_CONFIG, "config"); dir_(DEFAULT_DIR_REMAP, "config/remaps"); dir_(DEFAULT_DIR_PLAYLIST, "playlists");
   dir_(DEFAULT_DIR_SRAM, "saves"); dir_(DEFAULT_DIR_SAVESTATE, "states"); dir_(DEFAULT_DIR_SYSTEM, "system");
   dir_(DEFAULT_DIR_CACHE, "temp"); dir_(DEFAULT_DIR_LOGS, "logs"); dir_(DEFAULT_DIR_CHEATS, "cheats");
   dir_(DEFAULT_DIR_CORE_ASSETS, "downloads"); dir_(DEFAULT_DIR_THUMBNAILS, "thumbnails");
   strlcpy(g_defaults.dirs[DEFAULT_DIR_CONTENT_HISTORY], BASE, sizeof(g_defaults.dirs[DEFAULT_DIR_CONTENT_HISTORY]));
   dir_(DEFAULT_DIR_MENU_CONTENT, "roms");             /* (the games: beside it too) */
   fill_pathname_join(g_defaults.path_config, BASE, "retroarch.cfg", sizeof(g_defaults.path_config));
   /* the first start: RetroArch's defaults per platform are compiled into it (configuration.c), and an unknown one
      gets "null" drivers: the pad's are named here instead, with what suits a 108 MHz ARM9 without floating point
      (the nearest-sample resampler: the default, sinc, is floating point and heavy). RetroArch keeps the file. */
   struct stat st;
   if (stat(g_defaults.path_config, &st) != 0) {
      FILE *f = fopen(g_defaults.path_config, "w");
      if (f) {
         fputs("video_driver = \"wup\"\naudio_driver = \"wup\"\ninput_driver = \"wup\"\ninput_joypad_driver = \"wup\"\n"
               "menu_driver = \"rgui\"\naudio_resampler = \"nearest\"\naudio_out_rate = \"48000\"\n"
               "audio_latency = \"96\"\nvideo_threaded = \"false\"\nvideo_vsync = \"true\"\n"
               "input_max_users = \"1\"\n", f);
         fprintf(f, "rgui_browser_directory = \"%s/roms\"\n", BASE);
         fclose(f);
      }
   }
}
static void wup_get_name(char *s, size_t len) { strlcpy(s, "Wii U GamePad", len); }
static void wup_get_os(char *s, size_t len, int *major, int *minor) { strlcpy(s, "wup-homebrew", len); *major = 2; *minor = 0; }
static enum frontend_architecture wup_get_arch(void) { return FRONTEND_ARCH_ARM; }   /* (ARM926: ARMv5) */
static uint64_t wup_total_mem(void) { return 4u << 20; }
static uint64_t wup_free_mem(void) { extern size_t wup_mem_free(void); return wup_mem_free(); }
frontend_ctx_driver_t frontend_ctx_wup = {
   .environment_get = wup_get_env,
   .get_name = wup_get_name,
   .get_os = wup_get_os,
   .get_architecture = wup_get_arch,
   .get_total_mem = wup_total_mem,
   .get_free_mem = wup_free_mem,
   .ident = "wup",
};

/* ================= the start =================
   RetroArch built with HAVE_MAIN: rarch_main sets everything up and returns; the loop is here, as rarch_main's own */
WUP_APP("RetroArch");
int rarch_main(int argc, char *argv[], void *data);
int runloop_iterate(void);
void task_queue_check(void);
void main_exit(void *args);
int main(void) {
   static char self[96];
   snprintf(self, sizeof self, "%s/retroarch.wup", base_dir());
   static char *argv[] = { self, NULL };
   screen_start();
   if (rarch_main(1, argv, NULL)) return 1;
   while (runloop_iterate() != -1) task_queue_check();
   main_exit(NULL);
   return 0;
}

