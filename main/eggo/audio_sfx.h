#pragma once

#include <cstdint>

namespace eggo {

enum class SfxType : uint8_t {
    BUBBLE_POP = 0,
    WOOD_CLACK,
    KEY_CLICK_BLUE,
    KEY_THOCK_MAHJONG,
    KEY_LINEAR_RED,
    KEY_TACTILE_BROWN,
    KEY_HOLY_PANDA,
    KEY_TOPRE,
    RATCHET_TICK,
    DICE_CLATTER,
    WATER_BUBBLE,
    ZERO_DING,
    SINGING_BOWL,
    WIND_CHIME,
    SAND_RUSTLE,
    RAIN_DROP,
    EGG_TAP,
    EGG_CRACK,
    EGG_COLOR_CHIME,
    SCORE_CHIME,
    PENTATONIC_NOTE,
    // Drum Pad & Handpan instrument voices
    DRUM_KICK,
    DRUM_SNARE,
    DRUM_HIHAT,
    DRUM_CLAP,
    DRUM_TOM,
    DRUM_COWBELL,
    DRUM_CRASH,
    DRUM_808,
    DRUM_SHAKER,
    HANDPAN_NOTE,
    // Wooden fish & Aurora chord
    WOODEN_FISH,
    AURORA_CHORD,
};

class AudioSfxService {
public:
    static AudioSfxService& GetInstance();

    // Synthesizes a 16kHz mono clip and plays it via AudioService ONLY when
    // Xiaozhi is not actively speaking/listening/playing TTS.
    void Play(SfxType type, int param = 0);

    // Rate-limited ambient sound (sand rustle / rain drop)
    void PlayAmbient(SfxType type, float intensity = 0.5f);

    bool IsMutedByVoice() const;

private:
    AudioSfxService() = default;
    int64_t last_play_us_ = 0;
    int64_t last_ambient_us_ = 0;
};

}  // namespace eggo
