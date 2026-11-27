#ifdef __WUP__
/* (wup-retroarch, through gen.py) the ROM from its file, never all of it in RetroArch's memory: its first 16 KB here
   (the header, and what the cartridge checks read), then into the cartridge's memory: the whole ROM if it fits beside
   what RetroArch still needs (wup_fits: tried), else bank 0 and as many 16 KB slots as fit, the other banks read into
   them from the file as the game maps them (memptrs.cpp). The file stays open while the game runs. */
namespace gambatte
{
   void (*gambatte_wup_rom_read)(unsigned char *dst, unsigned long n);
   void (*gambatte_wup_bank_read)(unsigned bank, unsigned char *dst);
   unsigned gambatte_wup_rom_slots;
}
static FILE *wup_rom;
static long wup_rom_size;
static void wup_rom_read(unsigned char *dst, unsigned long n)
{
   fseek(wup_rom, 0, SEEK_SET);
   if (fread(dst, 1, n, wup_rom) != n) memset(dst, 0xff, n);
}
static void wup_bank_read(unsigned bank, unsigned char *dst)
{
   size_t got = 0;
   if ((long)bank * 0x4000 < wup_rom_size && fseek(wup_rom, (long)bank * 0x4000, SEEK_SET) == 0)
      got = fread(dst, 1, 0x4000, wup_rom);
   if (got < 0x4000) memset(dst + got, 0xff, 0x4000 - got);   /* (past the file's end: as an unpaged load pads) */
}
static void wup_rom_close(void)
{
   if (wup_rom) fclose(wup_rom);
   wup_rom = NULL;
   gambatte::gambatte_wup_rom_read = NULL;
   gambatte::gambatte_wup_bank_read = NULL;
}
/* what is kept free beside the cartridge's memory: what RetroArch allocates again once the game is loaded (RGUI's frame,
   203 KB, and the settings list as it grows, up to 155 KB: both are let go while a game loads, and taken back after),
   and the sound's buffers, a save state's */
static const size_t wup_reserve[] = { 208u << 10, 160u << 10, 80u << 10 };
/* the cartridge's memory with n ROM banks resident (memptrs.cpp: a guard bank either side, the RAM, CGB's work RAM) */
static size_t wup_chunk(size_t n) { return (n + 3) * 0x4000 + 0x8000 /* cartridge RAM, up to */ + 0x8000; }
/* will it fit, with the reserve beside it? (tried: the heap is two pools, and the cartridge's memory is one block) */
static bool wup_fits(size_t n)
{
   /* (through a volatile pointer: the compiler knows malloc and free, and an allocation only tested and freed it may
      take out and count as made: this test then always passed) */
   static void *(*volatile alloc)(size_t) = malloc;
   void *p[4] = { alloc(wup_chunk(n)) };
   bool ok = p[0] != NULL;
   for (int i = 0; i < 3 && ok; i++) ok = (p[i + 1] = alloc(wup_reserve[i])) != NULL;
   for (int i = 3; i >= 0; i--) free(p[i]);
   return ok;
}
static bool wup_load_game(const struct retro_game_info *info);
bool retro_load_game(const struct retro_game_info *info)
{
   static unsigned char head[0x4000];
   struct retro_game_info g;
   size_t avail, banks;
   bool ok;
   if (!info || info->data || !info->path)
      return wup_load_game(info);
   wup_rom_close();
   if (!(wup_rom = fopen(info->path, "rb")))
      return false;
   fseek(wup_rom, 0, SEEK_END); wup_rom_size = ftell(wup_rom); fseek(wup_rom, 0, SEEK_SET);
   if (wup_rom_size < 0x4000 || fread(head, 1, sizeof head, wup_rom) != sizeof head)
   {
      wup_rom_close();
      return false;
   }
   banks = 2;
   while (banks * 0x4000 < (size_t)wup_rom_size) banks <<= 1;
   if (wup_fits(banks))
      gambatte::gambatte_wup_rom_slots = 0;           /* (all of it) */
   else
   {
      avail = banks - 2;                              /* (slots: the most that fit, at least 8) */
      while (avail > 8 && !wup_fits(avail + 1)) avail--;
      gambatte::gambatte_wup_rom_slots = (unsigned)avail;
   }
   g      = *info;
   g.data = head;
   g.size = (size_t)wup_rom_size;
   gambatte::gambatte_wup_rom_read  = wup_rom_read;
   gambatte::gambatte_wup_bank_read = wup_bank_read;
   ok = wup_load_game(&g);
   /* (memptrs.cpp: what its allocation got) */
   if (gambatte::gambatte_wup_rom_slots)
      gambatte_log(RETRO_LOG_INFO, "[wup] ROM %ld KB: paged, %u slots of 16 KB\n", wup_rom_size >> 10, gambatte::gambatte_wup_rom_slots);
   else
      gambatte_log(RETRO_LOG_INFO, "[wup] ROM %ld KB: all in memory\n", wup_rom_size >> 10);
   if (!ok || !gambatte::gambatte_wup_rom_slots)
      wup_rom_close();                             /* (all in memory: the file is done with) */
   return ok;
}
static bool wup_load_game(const struct retro_game_info *info)
#else
bool retro_load_game(const struct retro_game_info *info)
#endif
