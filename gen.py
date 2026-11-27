#!/usr/bin/env python3
"""wup-retroarch's prebuild: the changes RetroArch and Gambatte need on the GamePad (an ARM9 at 108 MHz without
floating point, about 1 MB of heap), applied to libwup's checkouts (third_party/retroarch, third_party/gambatte) where they
are not yet. Each is a small checked, idempotent text edit, in #ifdef __WUP__; the larger ones are files of their own.
  RetroArch
  - the pad's drivers in its driver lists (video, audio, input, controller, platform: src/wup_drivers.c), and a built-in
    controller profile for the GamePad (the bindings);
  - RGUI: RGB565, at the pad's shape (16:9), its background drawn into its frame (no second frame), no box-art buffers;
  - memory: the settings tables sized by their entries, the audio buffers for a 1024-sample chunk, a ratio of 4 and no
    slow-motion headroom, the dummy core's frame 16 x 12; one player by default (as DINGUX: 8 ran past MAX_USERS);
  - speed: the audio flush integer all through (src/audio_flush.inc), the nearest resampler by default;
  - the Quick Menu without overlays (the pad's video driver draws none).
  Gambatte
  - the ROM read from its file, never a second copy in memory (src/gambatte_load.inc), and paged when it does not fit:
    bank 0 resident, the others through 16 KB slots (patches/gambatte-rom-paging.patch);
  - its audio filter Cosine (integer) by default; two unused includes of C++ streams out (they would need locales)."""
import os, sys
HERE = os.path.dirname(os.path.abspath(__file__))
LIBWUP = os.environ.get('LIBWUP') or next((p for p in (os.path.join(HERE, '..', 'libwup'), os.path.join(HERE, '..', 'wup-homebrew', 'libwup')) if os.path.isdir(p)), None)
if not LIBWUP: sys.exit('libwup not found: set LIBWUP to wup-homebrew/libwup')
sys.path.insert(0, os.path.join(LIBWUP, 'tools'))
import deps
deps.fetch('retroarch', 'gambatte', 'quicknes', 'libretro-core-info')
RA, GB = deps.DEPS['retroarch'][0], deps.DEPS['gambatte'][0]

def edit(path, old, new, done):
    p = os.path.join(path)
    s = open(p).read()
    if done in s: return
    if old not in s: sys.exit('gen.py: %s changed upstream (looking for %r)' % (p, old[:60]))
    open(p, 'w').write(s.replace(old, new, 1))

def entry(path, before, line):
    edit(os.path.join(RA, path), before, '#if defined(__WUP__)\n   %s,\n#endif\n%s' % (line, before), line)

entry('frontend/frontend_driver.c', '#if defined(PSP) || defined(VITA)\n   &frontend_ctx_psp,', '&frontend_ctx_wup')
entry('gfx/video_driver.c', '#ifdef PSP\n   &video_psp1,', '&video_wup')
entry('audio/audio_driver.c', '#if defined(PSP) || defined(VITA) || defined(ORBIS)\n  &audio_psp,', '&audio_wup')
entry('input/input_driver.c', '#if defined(PSP) || defined(VITA)\n   &psp_joypad,', '&wup_joypad')
entry('input/input_driver.c', '#if defined(SN_TARGET_PSP2) || defined(PSP) || defined(VITA)\n   &input_psp,', '&input_wup')
for path, psp, ours in (('gfx/video_driver.h', 'extern video_driver_t video_psp1;', 'extern video_driver_t video_wup;'),
                        ('audio/audio_driver.h', 'extern audio_driver_t audio_psp;', 'extern audio_driver_t audio_wup;'),
                        ('input/input_driver.h', 'extern input_driver_t input_psp;', 'extern input_driver_t input_wup;'),
                        ('input/input_driver.h', 'extern input_device_driver_t psp_joypad;', 'extern input_device_driver_t wup_joypad;'),
                        ('frontend/frontend_driver.h', 'extern frontend_ctx_driver_t frontend_ctx_psp;', 'extern frontend_ctx_driver_t frontend_ctx_wup;')):
    edit(os.path.join(RA, path), psp, psp + '\n' + ours, ours)
edit(os.path.join(RA, 'menu/drivers/rgui.c'), 'string_is_equal(driver_ident, "xvideo"))',
     'string_is_equal(driver_ident, "xvideo") ||\n            string_is_equal(driver_ident, "wup"))', '"wup"')
for kind in ('array', 'path'):                       # (sized by the bytes of their strings, not their number: 628 KB)
    edit(os.path.join(RA, 'configuration.c'),
         '   struct config_%s_setting  *tmp    = (struct config_%s_setting*)calloc(1, (*size + 1)' % (kind, kind),
         '#ifdef __WUP__                                         /* (their real number: under 128) */\n   if (*size > 127) *size = 127;\n#endif\n'
         '   struct config_%s_setting  *tmp    = (struct config_%s_setting*)calloc(1, (*size + 1)' % (kind, kind),
         'if (*size > 127) *size = 127;\n#endif\n   struct config_%s_setting' % kind)
edit(os.path.join(RA, 'audio/audio_defines.h'), '#define AUDIO_CHUNK_SIZE_NONBLOCKING   2048\n\n#define AUDIO_MAX_RATIO                16',
     '#ifdef __WUP__                       /* (the buffers are sized by these: 768 KB at 2048 x 16) */\n'
     '#define AUDIO_CHUNK_SIZE_NONBLOCKING   1024\n#define AUDIO_MAX_RATIO                4\n#else\n'
     '#define AUDIO_CHUNK_SIZE_NONBLOCKING   2048\n\n#define AUDIO_MAX_RATIO                16\n#endif', '768 KB at 2048 x 16')
edit(os.path.join(RA, 'audio/audio_driver.c'), '   src_data.ratio           = audio_st->source_ratio_current;\n',
     '   src_data.ratio           = audio_st->source_ratio_current;\n#ifdef __WUP__                                 /* (the buffers hold no more: a core under 12 kHz) */\n'
     '   if (src_data.ratio > AUDIO_MAX_RATIO) src_data.ratio = AUDIO_MAX_RATIO;\n#endif\n', 'a core under 12 kHz')
# RGUI's thumbnail buffers (180 KB, for box art: not on the pad) and the dummy core's frame (150 KB, never shown): no
for name, w in (('fs_thumbnail', '        '), ('mini_thumbnail', '            '), ('mini_left_thumbnail', '       ')):
    sz = 'rgui->%s.max_width * rgui->%s.max_height' % (name, name)
    edit(os.path.join(RA, 'menu/drivers/rgui.c'),
         '   rgui->%s.data%s= (uint16_t*)calloc(\n         %s, sizeof(uint16_t));\n\n   if (!rgui->%s.data)\n      return false;' % (name, w, sz, name),
         '#ifdef __WUP__                                         /* (no box art on the pad: its memory) */\n   rgui->%s.data = NULL;\n#else\n'
         '   rgui->%s.data%s= (uint16_t*)calloc(\n         %s, sizeof(uint16_t));\n\n   if (!rgui->%s.data)\n      return false;\n#endif' % (name, name, w, sz, name),
         '   rgui->%s.data = NULL;\n#else' % name)
edit(os.path.join(RA, 'cores/dynamic_dummy.c'), '   dummy_frame_buf = (uint16_t*)calloc(frame_buf_width * frame_buf_height, sizeof(uint16_t));',
     '#ifdef __WUP__                                         /* (never shown: the menu covers it; its memory) */\n   frame_buf_width = 16; frame_buf_height = 12;\n#endif\n'
     '   dummy_frame_buf = (uint16_t*)calloc(frame_buf_width * frame_buf_height, sizeof(uint16_t));', 'frame_buf_width = 16; frame_buf_height = 12;')
# Gambatte reads the ROM from its file, straight into its own memory: RetroArch would hold a second copy (a 512 KB
# game took 1 MB, which the pad has not got)
GBS = os.path.join(GB, 'libgambatte')
edit(os.path.join(GBS, 'src/mem/cartridge.cpp'),
     '      memcpy(memptrs_.romdata(), romdata, ((romsize / 0x4000) * 0x4000ul) * sizeof(unsigned char));',
     '#ifdef __WUP__                       /* (the ROM from its file: libretro.cpp) */\n'
     '      if (gambatte_wup_rom_read) gambatte_wup_rom_read(memptrs_.romdata(), (romsize / 0x4000) * 0x4000ul); else\n#endif\n'
     '      memcpy(memptrs_.romdata(), romdata, ((romsize / 0x4000) * 0x4000ul) * sizeof(unsigned char));',
     'if (gambatte_wup_rom_read) gambatte_wup_rom_read')
edit(os.path.join(GBS, 'src/mem/cartridge.cpp'), '   int Cartridge::loadROM(const void *data,',
     '#ifdef __WUP__\n   extern void (*gambatte_wup_rom_read)(unsigned char *dst, unsigned long n);\n#endif\n   int Cartridge::loadROM(const void *data,',
     'extern void (*gambatte_wup_rom_read)')
edit(os.path.join(GBS, 'libretro/libretro.cpp'), '   info->need_fullpath = false;',
     '#ifdef __WUP__\n   info->need_fullpath = true;          /* (the ROM read from its file, once: retro_load_game) */\n#else\n   info->need_fullpath = false;\n#endif',
     'info->need_fullpath = true;          /* (the ROM read')
edit(os.path.join(GBS, 'libretro/libretro.cpp'), 'bool retro_load_game(const struct retro_game_info *info)\n{\n   bool can_dupe = false;\n',
     open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'src', 'gambatte_load.inc')).read() + '{\n   bool can_dupe = false;\n',
     'static bool wup_load_game(const struct retro_game_info *info);')
# ROM paging (patches/gambatte-rom-paging.patch: memptrs and the cartridge), after the edits above
import subprocess
if 'gambatte_wup_bank_read' not in open(os.path.join(GBS, 'src/mem/memptrs.h')).read():
    r = subprocess.run(['patch', '-p1', '--forward', '-i', os.path.join(os.path.dirname(os.path.abspath(__file__)), 'patches', 'gambatte-rom-paging.patch')],
                       cwd=GB, capture_output=True, text=True)
    if r.returncode: sys.exit('gen.py: patches/gambatte-rom-paging.patch: ' + r.stdout + r.stderr)
edit(os.path.join(GBS, 'libretro/libretro.cpp'), 'void retro_unload_game()\n{\n   rom_loaded = false;\n',
     'void retro_unload_game()\n{\n   rom_loaded = false;\n#ifdef __WUP__\n   wup_rom_close();                     /* (the ROM file: paging) */\n#endif\n',
     'wup_rom_close();                     /* (the ROM file')

edit(os.path.join(RA, 'audio/audio_driver.c'),
     '   size_t outsamples_max          = AUDIO_CHUNK_SIZE_NONBLOCKING * 2 * AUDIO_MAX_RATIO * slowmotion_ratio;',
     '#ifdef __WUP__                                         /* (no room for slow motion\'s 3 times: its ratio is held) */\n'
     '   size_t outsamples_max          = AUDIO_CHUNK_SIZE_NONBLOCKING * 2 * AUDIO_MAX_RATIO;\n#else\n'
     '   size_t outsamples_max          = AUDIO_CHUNK_SIZE_NONBLOCKING * 2 * AUDIO_MAX_RATIO * slowmotion_ratio;\n#endif',
     "no room for slow motion")
edit(os.path.join(RA, 'audio/audio_driver.c'),
     '   if (is_slowmotion)\n      src_data.ratio       *= slowmotion_ratio;\n',
     '   if (is_slowmotion)\n      src_data.ratio       *= slowmotion_ratio;\n#ifdef __WUP__\n'
     '   if (src_data.ratio > AUDIO_MAX_RATIO) src_data.ratio = AUDIO_MAX_RATIO;   /* (the buffers\' size) */\n#endif\n',
     "the buffers' size) */")
# the nearest resampler by default (as RS90 / MIYOO): sinc's tables cost 33 KB and much of the CPU
edit(os.path.join(RA, 'configuration.c'), '#if defined(RS90) || defined(MIYOO)\nstatic const enum audio_resampler_driver_enum',
     '#if defined(RS90) || defined(MIYOO) || defined(__WUP__)\nstatic const enum audio_resampler_driver_enum',
     'defined(MIYOO) || defined(__WUP__)\nstatic const enum audio_resampler_driver_enum')
# RGUI's background drawn straight into its frame at each redraw (the pattern and the border), not kept in a second
# frame of its own (150 KB; it holds no wallpaper on the pad)
edit(os.path.join(RA, 'menu/drivers/rgui.c'),
     '   else if (background_buf->data)\n      memcpy(frame_buf->data, background_buf->data,\n            (size_t)frame_buf->width * (size_t)frame_buf->height * sizeof(uint16_t));\n',
     '   else if (background_buf->data)\n      memcpy(frame_buf->data, background_buf->data,\n            (size_t)frame_buf->width * (size_t)frame_buf->height * sizeof(uint16_t));\n'
     '#ifdef __WUP__                                         /* (no background frame: drawn here) */\n'
     '   else\n   {\n      rgui_fill_rect(frame_buf->data, fb_width, fb_height, 0, 0, fb_width, fb_height,\n'
     '            rgui->colors.bg_dark_color, rgui->colors.bg_light_color, (rgui->flags & RGUI_FLAG_BG_THICKNESS) ? true : false);\n'
     '      if (rgui->flags & RGUI_FLAG_BORDER_ENABLE)\n         rgui_render_border(rgui, frame_buf->data, fb_width, fb_height);\n   }\n#endif\n',
     '/* (no background frame: drawn here) */')
edit(os.path.join(RA, 'menu/drivers/rgui.c'),
     '   rgui->background_buf.data      = (uint16_t*)calloc(\n         rgui->background_buf.width * rgui->background_buf.height, sizeof(uint16_t));\n\n   if (!rgui->background_buf.data)\n      return false;',
     '#ifdef __WUP__                                         /* (drawn into the frame instead: rgui_render_background) */\n   rgui->background_buf.data = NULL;\n#else\n'
     '   rgui->background_buf.data      = (uint16_t*)calloc(\n         rgui->background_buf.width * rgui->background_buf.height, sizeof(uint16_t));\n\n   if (!rgui->background_buf.data)\n      return false;\n#endif',
     '   rgui->background_buf.data = NULL;\n#else')
# the GamePad's controller profile, built in (as the consoles' are): RetroArch acts on a button only through a
# binding, and an unknown platform has none
edit(os.path.join(RA, 'input/input_autodetect_builtin.c'), '#ifdef _3DS\n   DECL_AUTOCONF_DEVICE("3DS Controller"',
     '#ifdef __WUP__\n   DECL_AUTOCONF_DEVICE("Wii U GamePad", "wup", WUP_GAMEPAD_BINDS),\n#endif\n#ifdef _3DS\n   DECL_AUTOCONF_DEVICE("3DS Controller"',
     'DECL_AUTOCONF_DEVICE("Wii U GamePad", "wup"')
edit(os.path.join(RA, 'input/input_autodetect_builtin.c'), 'const char* const input_builtin_autoconfs[] =',
     '#ifdef __WUP__                       /* (the GamePad: wup_drivers.c numbers its buttons as RETRO_DEVICE_ID_JOYPAD_*) */\n'
     '#define WUP_GAMEPAD_BINDS \\\n'
     'DECL_BTN_EX(b, 0, "B") DECL_BTN_EX(y, 1, "Y") DECL_BTN_EX(select, 2, "-") DECL_BTN_EX(start, 3, "+") \\\n'
     'DECL_BTN_EX(up, 4, "D-Pad Up") DECL_BTN_EX(down, 5, "D-Pad Down") DECL_BTN_EX(left, 6, "D-Pad Left") \\\n'
     'DECL_BTN_EX(right, 7, "D-Pad Right") DECL_BTN_EX(a, 8, "A") DECL_BTN_EX(x, 9, "X") DECL_BTN_EX(l, 10, "L") \\\n'
     'DECL_BTN_EX(r, 11, "R") DECL_BTN_EX(l2, 12, "ZL") DECL_BTN_EX(r2, 13, "ZR") DECL_BTN_EX(l3, 14, "L Stick Button") \\\n'
     'DECL_BTN_EX(r3, 15, "R Stick Button") \\\n'
     'DECL_AXIS_EX(l_x_plus, +0, "L Stick Right") DECL_AXIS_EX(l_x_minus, -0, "L Stick Left") \\\n'
     'DECL_AXIS_EX(l_y_plus, +1, "L Stick Down") DECL_AXIS_EX(l_y_minus, -1, "L Stick Up") \\\n'
     'DECL_AXIS_EX(r_x_plus, +2, "R Stick Right") DECL_AXIS_EX(r_x_minus, -2, "R Stick Left") \\\n'
     'DECL_AXIS_EX(r_y_plus, +3, "R Stick Down") DECL_AXIS_EX(r_y_minus, -3, "R Stick Up")\n#endif\n'
     'const char* const input_builtin_autoconfs[] =',
     '#define WUP_GAMEPAD_BINDS')
# the audio: integer all through (src/audio_flush.inc)
edit(os.path.join(RA, 'audio/audio_driver.c'),
     '      bool is_slowmotion, bool is_fastforward)\n{\n   struct resampler_data src_data;\n',
     '      bool is_slowmotion, bool is_fastforward)\n{\n   struct resampler_data src_data;\n'
     + open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'src', 'audio_flush.inc')).read(),
     'the pad\'s way: integer all through')
# Gambatte: its own audio filter, Cosine (integer; Sinc is the heavier)
edit(os.path.join(GB, 'libgambatte/libretro/libretro_core_options.h'),
     '#if (defined(PS2) || defined(PSP) || defined(VITA) || defined(_3DS) || defined(DINGUX))\n      "cc"',
     '#if (defined(PS2) || defined(PSP) || defined(VITA) || defined(_3DS) || defined(DINGUX) || defined(__WUP__))\n      "cc"',
     'defined(DINGUX) || defined(__WUP__))\n      "cc"')
# RGUI at the GamePad's shape: 16:9, 424 x 240, shown twice over (848 x 480)
edit(os.path.join(RA, 'config.def.h'), '#define DEFAULT_RGUI_ASPECT RGUI_ASPECT_RATIO_4_3\n',
     '#ifdef __WUP__                                         /* (the GamePad: 854 x 480) */\n#define DEFAULT_RGUI_ASPECT RGUI_ASPECT_RATIO_16_9\n#else\n#define DEFAULT_RGUI_ASPECT RGUI_ASPECT_RATIO_4_3\n#endif\n',
     '#define DEFAULT_RGUI_ASPECT RGUI_ASPECT_RATIO_16_9')
# the float output buffer: the integer audio path (src/audio_flush.inc) writes none
edit(os.path.join(RA, 'audio/audio_driver.c'),
     '   out_samples_buf = (float*)memalign_alloc(64, outsamples_max * sizeof(float));\n',
     '#ifdef __WUP__                                         /* (unused: the integer path writes 16-bit) */\n'
     '   out_samples_buf = (float*)memalign_alloc(64, 64);\n#else\n'
     '   out_samples_buf = (float*)memalign_alloc(64, outsamples_max * sizeof(float));\n#endif\n',
     '   out_samples_buf = (float*)memalign_alloc(64, 64);')
# no overlays on the pad (its video driver draws none): their Quick Menu entry hidden
edit(os.path.join(RA, 'config.def.h'), '#define DEFAULT_QUICK_MENU_SHOW_OVERLAYS true\n',
     '#ifdef __WUP__                                         /* (the pad\'s video driver draws no overlays) */\n#define DEFAULT_QUICK_MENU_SHOW_OVERLAYS false\n#else\n#define DEFAULT_QUICK_MENU_SHOW_OVERLAYS true\n#endif\n',
     '#define DEFAULT_QUICK_MENU_SHOW_OVERLAYS false')
# Gambatte: original Game Boy games in the colours a Game Boy Color gives them
edit(os.path.join(GB, 'libgambatte/libretro/libretro_core_options.h'),
     '         { "custom",   "Custom" },\n         { NULL, NULL },\n      },\n      "disabled"',
     '         { "custom",   "Custom" },\n         { NULL, NULL },\n      },\n#ifdef __WUP__\n      "GBC"\n#else\n      "disabled"\n#endif',
     '#ifdef __WUP__\n      "GBC"')
# QuickNES: its two frame buffers from the heap when a game loads (static, 188 KB of the app block); mapper 85 (VRC7:
# two Japanese games) left out, with its sound chip's 150 KB of tables (emu2413: not compiled)
QN = deps.DEPS['quicknes'][0]
edit(os.path.join(QN, 'libretro/libretro.cpp'), '\t   static uint16_t video_buffer[Nes_Emu::image_width * Nes_Emu::image_height];\n',
     '#ifdef __WUP__                       /* (the heap: the app block has no room for it) */\n'
     '\t   static uint16_t *video_buffer;\n\t   if (!video_buffer && !(video_buffer = (uint16_t *)malloc(sizeof(uint16_t) * Nes_Emu::image_width * Nes_Emu::image_height))) return;\n'
     '#else\n\t   static uint16_t video_buffer[Nes_Emu::image_width * Nes_Emu::image_height];\n#endif\n',
     '\t   static uint16_t *video_buffer;\n')
edit(os.path.join(QN, 'libretro/libretro.cpp'), '   static uint8_t video_buffer[videoBufferWidth * videoBufferHeight];\n   emu->set_pixels(video_buffer, videoBufferWidth);\n',
     '#ifdef __WUP__                       /* (the heap: the app block has no room for it) */\n'
     '   static uint8_t *video_buffer;\n   if (!video_buffer && !(video_buffer = (uint8_t *)malloc(videoBufferWidth * videoBufferHeight))) return false;\n'
     '#else\n   static uint8_t video_buffer[videoBufferWidth * videoBufferHeight];\n#endif\n   emu->set_pixels(video_buffer, videoBufferWidth);\n',
     '   static uint8_t *video_buffer;\n')
edit(os.path.join(QN, 'nes_emu/Nes_Mapper.cpp'), '#include "mappers/mapper085.hpp"\n',
     '#ifndef __WUP__                      /* (VRC7: not on the pad) */\n#include "mappers/mapper085.hpp"\n#endif\n', '(VRC7: not on the pad) */\n#include')
edit(os.path.join(QN, 'nes_emu/Nes_Mapper.cpp'), '    case  85: mapper = new Mapper085(); break;\n',
     '#ifndef __WUP__\n    case  85: mapper = new Mapper085(); break;\n#endif\n', '#ifndef __WUP__\n    case  85:')
# QuickNES reads the ROM from its file into the cartridge's own memory: RetroArch would hold a second copy (a 393 KB
# game took 786 KB while it loaded, more than the pad had left)
edit(os.path.join(QN, 'libretro/libretro.cpp'), '   info->need_fullpath    = false;\n',
     '#ifdef __WUP__\n   info->need_fullpath    = true;       /* (the ROM read from its file: retro_load_game) */\n#else\n   info->need_fullpath    = false;\n#endif\n',
     'info->need_fullpath    = true;       /* (the ROM read')
edit(os.path.join(QN, 'libretro/libretro.cpp'), '   Mem_File_Reader reader(info->data, info->size);\n   return !emu->load_ines(reader);\n}\n',
     '#ifdef __WUP__                       /* (the file itself, read in order: no copy of it in memory) */\n'
     '   if (!info->data && info->path)\n   {\n      Wup_File_Reader file(info->path);\n      return file.ok() && !emu->load_ines(file);\n   }\n#endif\n'
     '   Mem_File_Reader reader(info->data, info->size);\n   return !emu->load_ines(reader);\n}\n',
     'Wup_File_Reader file(info->path);')
edit(os.path.join(QN, 'libretro/libretro.cpp'), 'bool retro_load_game(const struct retro_game_info *info)\n{\n',
     '#ifdef __WUP__\n#include <stdio.h>\nclass Wup_File_Reader : public Data_Reader {\n   FILE *f;\npublic:\n'
     '   Wup_File_Reader(const char *path) : f(fopen(path, "rb")) {\n      long n = 0;\n'
     '      if (f) { fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET); }\n      set_remain(n > 0 ? (uint64_t)n : 0);\n   }\n'
     '   ~Wup_File_Reader() { if (f) fclose(f); }\n   bool ok() const { return f != 0; }\nprotected:\n'
     '   const char *read_v(void *p, int n) { return fread(p, 1, (size_t)n, f) == (size_t)n ? 0 : "Read error"; }\n};\n#endif\n'
     'bool retro_load_game(const struct retro_game_info *info)\n{\n',
     'class Wup_File_Reader : public Data_Reader {')
# a core's name and file types from its info file, when it has one: RetroArch loaded the core for them, unloaded it,
# and loaded it again to run (two reads of it from flash, two relocations: twice the wait)
edit(os.path.join(RA, 'runloop.c'), '#ifdef HAVE_DYNAMIC\n   if (!(lib = libretro_get_system_info_lib(\n         path, &dummy_info, load_no_content)))\n',
     '#if defined(HAVE_DYNAMIC) && defined(__WUP__)\n   {\n      core_info_t *wup_info = NULL;\n      lib = NULL;\n'
     '      if (core_info_find(path, &wup_info) && wup_info && !string_is_empty(wup_info->core_name))\n      {\n'
     '         dummy_info.library_name     = wup_info->core_name;\n         dummy_info.library_version  = wup_info->display_version;\n'
     '         dummy_info.valid_extensions = wup_info->supported_extensions;\n'
     '         if (load_no_content)\n            *load_no_content         = wup_info->supports_no_game;\n         goto wup_have_info;\n      }\n   }\n#endif\n'
     '#ifdef HAVE_DYNAMIC\n   if (!(lib = libretro_get_system_info_lib(\n         path, &dummy_info, load_no_content)))\n',
     'goto wup_have_info;')
edit(os.path.join(RA, 'runloop.c'), '   retro_get_system_info(&dummy_info);\n#endif\n\n   memcpy(sysinfo, &dummy_info, sizeof(*sysinfo));\n',
     '   retro_get_system_info(&dummy_info);\n#endif\n\n#if defined(HAVE_DYNAMIC) && defined(__WUP__)\nwup_have_info:\n#endif\n   memcpy(sysinfo, &dummy_info, sizeof(*sysinfo));\n',
     'wup_have_info:\n#endif\n   memcpy')
edit(os.path.join(RA, 'runloop.c'), '   sysinfo->valid_extensions = runloop_st->current_valid_extensions;\n\n#ifdef HAVE_DYNAMIC\n   dylib_close(lib);\n#endif\n',
     '   sysinfo->valid_extensions = runloop_st->current_valid_extensions;\n\n#ifdef HAVE_DYNAMIC\n#ifdef __WUP__\n   if (lib)                             /* (not loaded: its info file answered) */\n#endif\n   dylib_close(lib);\n#endif\n',
     '(not loaded: its info file answered)')
# the audio statistics' samples (the "audio buffer" figures of the statistics display): 64, not 8192 (32 KB)
edit(os.path.join(RA, 'audio/audio_driver.h'), '#define AUDIO_BUFFER_FREE_SAMPLES_COUNT (8 * 1024)\n',
     '#ifdef __WUP__                       /* (32 KB of statistics at 8192) */\n#define AUDIO_BUFFER_FREE_SAMPLES_COUNT 64\n#else\n#define AUDIO_BUFFER_FREE_SAMPLES_COUNT (8 * 1024)\n#endif\n',
     '#define AUDIO_BUFFER_FREE_SAMPLES_COUNT 64')
# fourteen path buffers of 8192 bytes each (the run loop's names, the recording's): 512 on the pad (107 KB)
for f_ in ('runloop.h', 'record/record_driver.h'):
    p_ = os.path.join(RA, f_); s_ = open(p_).read()
    if 'WUP_LONG_PATH' not in s_:
        if '[8192];' not in s_: sys.exit('gen.py: %s changed upstream (its 8192-byte paths)' % p_)
        s_ = s_.replace('[8192];', '[WUP_LONG_PATH];')
        i_ = s_.index('#include')
        s_ = s_[:i_] + '#ifdef __WUP__                       /* (the pad: its paths are short; 8192 each was 112 KB) */\n#define WUP_LONG_PATH 512\n#else\n#define WUP_LONG_PATH 8192\n#endif\n' + s_[i_:]
        open(p_, 'w').write(s_)
# save states written as they are: the compressing stream needs about 500 KB before it writes a byte (two 128 KB
# buffers, deflate's state), more than the pad has beside a game: the file could not be opened
edit(os.path.join(RA, 'config.def.h'), '#else\n#define DEFAULT_SAVESTATE_FILE_COMPRESSION true\n#endif\n',
     '#elif defined(__WUP__)               /* (the compressing stream: 500 KB the pad has not got beside a game) */\n#define DEFAULT_SAVESTATE_FILE_COMPRESSION false\n'
     '#else\n#define DEFAULT_SAVESTATE_FILE_COMPRESSION true\n#endif\n',
     '#elif defined(__WUP__)               /* (the compressing stream')
# a state file that cannot be opened ends the save with its error: RetroArch tried again at every frame, at 0% for ever
edit(os.path.join(RA, 'tasks/task_save.c'), '      if (!state->file)\n         return;\n   }\n\n   if (!state->data)\n',
     '      if (!state->file)\n#ifdef __WUP__                       /* (not tried again for ever: its error, and done) */\n      {\n'
     '         char err[PATH_MAX_LENGTH + 64];\n         snprintf(err, sizeof(err), "%s %s", msg_hash_to_str(MSG_FAILED_TO_SAVE_STATE_TO), state->path);\n'
     '         task_set_error(task, strdup(err));\n         task_save_handler_finished(task, state);\n         return;\n      }\n#else\n         return;\n#endif\n   }\n\n   if (!state->data)\n',
     '(not tried again for ever: its error, and done)')
# a folder is made only from a path of text: one with other bytes in it (a pointer to memory since reused: one was
# made of RGUI's frame) is refused, and noted (src/wup_drivers.c: logs/badpath.txt, with who asked)
edit(os.path.join(RA, 'libretro-common/vfs/vfs_implementation.c'), 'int retro_vfs_mkdir_impl(const char *dir)\n{\n',
     'int retro_vfs_mkdir_impl(const char *dir)\n{\n#if defined(__WUP__) && defined(RARCH_INTERNAL)\n'
     '   extern int wup_path_refused(const char *path, void *from);\n'
     '   if (wup_path_refused(dir, __builtin_return_address(0)))\n      return -1;\n#endif\n',
     'extern int wup_path_refused(const char *path, void *from);')
edit(os.path.join(RA, 'config.def.h'), '#if defined(DINGUX)\n#define DEFAULT_INPUT_MAX_USERS 1',
     '#if defined(DINGUX) || defined(__WUP__)               /* (one controller: and the build holds MAX_USERS) */\n#define DEFAULT_INPUT_MAX_USERS 1', '__WUP__)               /* (one controller')
edit(os.path.join(RA, 'input/input_defines.h'), '#define MAX_USERS                      16',
     '#ifndef MAX_USERS\n#define MAX_USERS                      16\n#endif', '#ifndef MAX_USERS')
for f in ('libgambatte/src/gambatte.cpp', 'libgambatte/libretro/libretro.cpp'):
    p = os.path.join(GB, f); s = open(p).read()
    t = s.replace('#include <sstream>\n', '').replace('#include <fstream>\n', '')
    if t != s: open(p, 'w').write(t)
