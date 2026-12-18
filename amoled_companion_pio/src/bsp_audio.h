#pragma once

#include <stdint.h>
#include <stdbool.h>

enum class SoundId : uint8_t {
  BOOT = 0,
  NOTIFICATION = 1,
  TIMER_ALARM = 2,
  CLICK = 3,
  CHARGE = 4,
  RING = 5
};

/** Initialize ES8311 audio codec, I2S TX channel, NS415 amp, and async audio task. */
bool audio_init(void);

/** Queue a sound chime non-blockingly for playback on the speaker. */
void audio_play(SoundId id);

/** Set speaker volume level (0 = MUTE, 1 = LOW, 2 = MED, 3 = HIGH) and persist to NVS. */
void audio_set_volume_level(uint8_t level);

/** Return current speaker volume level (0..3). */
uint8_t audio_get_volume_level(void);

/** Return true if speaker sound output is currently enabled (level > 0). */
bool audio_is_enabled(void);

/** Return true if audio hardware initialized successfully. */
bool audio_is_ready(void);
