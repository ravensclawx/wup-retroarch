#ifdef __WUP__
   /* (wup-retroarch, through gen.py) the pad's way: integer all through. RetroArch's own turns every sample to float,
      resamples in float, turns it back: on an ARM9 without floating point that was much of the CPU. Here: the input's
      16-bit frames, resampled linearly at a 16.16 step (the ratio RetroArch's rate control keeps, once a flush), the
      volume in 1/256, 16-bit to the driver. (No DSP filter, no mixer on the pad.) */
   {
      static uint32_t pos;                              /* 16.16, from the last frame of the previous flush */
      static int16_t prev_l, prev_r;
      const size_t in_frames = samples >> 1;
      int16_t *out           = audio_st->output_samples_conv_buf;
      const size_t cap       = (AUDIO_CHUNK_SIZE_NONBLOCKING * AUDIO_MAX_RATIO) - 2;   /* (frames: the buffer's size) */
      size_t n               = 0;
      double ratio;
      uint32_t step;
      int vol = (audio_st->mute_enable || (audio_fastforward_mute && is_fastforward))
            ? 0 : (int)(audio_st->volume_gain * 256.0f + 0.5f);
      if (!in_frames || !out)
         return;
      if (audio_st->flags & AUDIO_FLAG_CONTROL)
      {
         unsigned write_idx = audio_st->free_samples_count++ & (AUDIO_BUFFER_FREE_SAMPLES_COUNT - 1);
         int avail          = (int)audio_st->current_audio->write_avail(audio_st->context_audio_data);
         int half_size      = (int)(audio_st->buffer_size / 2);
         audio_st->free_samples_buf[write_idx] = avail;
         audio_st->source_ratio_current = audio_st->source_ratio_original
               * (1.0 + audio_st->rate_control_delta * ((double)(avail - half_size) / half_size));
      }
      ratio = audio_st->source_ratio_current;
      if (is_slowmotion)
         ratio *= slowmotion_ratio;
      if (ratio > AUDIO_MAX_RATIO) ratio = AUDIO_MAX_RATIO;
      if (ratio < 0.0625)          ratio = 0.0625;
      step = (uint32_t)(65536.0 / ratio);               /* (input frames per output frame) */
      for (;;)
      {
         size_t i = pos >> 16;                          /* (0: between the last flush's frame and this one's first) */
         int a_l, a_r, b_l, b_r, t;
         if (i >= in_frames || n >= cap)
            break;
         if (i) { a_l = data[2 * i - 2]; a_r = data[2 * i - 1]; }
         else   { a_l = prev_l;          a_r = prev_r; }
         b_l = data[2 * i]; b_r = data[2 * i + 1];
         t   = (int)(pos & 0xffff);
         a_l += ((b_l - a_l) * t) >> 16;
         a_r += ((b_r - a_r) * t) >> 16;
         if (vol != 256)
         {
            a_l = (a_l * vol) >> 8; a_r = (a_r * vol) >> 8;
            if (a_l > 32767) a_l = 32767; else if (a_l < -32768) a_l = -32768;
            if (a_r > 32767) a_r = 32767; else if (a_r < -32768) a_r = -32768;
         }
         out[2 * n] = (int16_t)a_l; out[2 * n + 1] = (int16_t)a_r;
         n++;
         pos += step;
      }
      pos   -= (uint32_t)in_frames << 16;
      if ((int32_t)pos < 0) pos = 0;
      prev_l = data[2 * in_frames - 2]; prev_r = data[2 * in_frames - 1];
      if (n)
         audio_st->current_audio->write(audio_st->context_audio_data, out, n * 2 * sizeof(int16_t));
      return;
   }
#endif
