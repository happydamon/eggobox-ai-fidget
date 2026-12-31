#include "eggo/audio_sfx.h"

#include "application.h"
#include "audio_codec.h"
#include "board.h"
#include "eggo/settings_store.h"

#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace eggo {

namespace {
constexpr float kTwoPi = 6.28318530718f;
constexpr int kSynthRate = 16000;

uint32_t g_rng_state = 0x12345678u;
inline float NextNoise() {
    uint32_t x = g_rng_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    g_rng_state = x;
    return (static_cast<float>(x & 0xFFFFu) / 32768.0f) - 1.0f;
}

std::vector<int16_t> SynthesizeAtRate(SfxType type, int param, float gain, int sample_rate) {
    if (sample_rate < 8000 || sample_rate > 48000) sample_rate = kSynthRate;
    const float sr = static_cast<float>(sample_rate);
    int duration_ms = 60;
    switch (type) {
        case SfxType::BUBBLE_POP: duration_ms = 55; break;
        case SfxType::WOOD_CLACK: duration_ms = 42; break;
        case SfxType::KEY_CLICK_BLUE: duration_ms = (param == 1) ? 28 : 44; break;
        case SfxType::KEY_THOCK_MAHJONG: duration_ms = (param == 1) ? 34 : 58; break;
        case SfxType::KEY_LINEAR_RED: duration_ms = (param == 1) ? 26 : 40; break;
        case SfxType::KEY_TACTILE_BROWN: duration_ms = (param == 1) ? 30 : 48; break;
        case SfxType::KEY_HOLY_PANDA: duration_ms = (param == 1) ? 36 : 56; break;
        case SfxType::KEY_TOPRE: duration_ms = (param == 1) ? 36 : 62; break;
        case SfxType::RATCHET_TICK: duration_ms = 18; break;
        case SfxType::DICE_CLATTER: duration_ms = 48; break;
        case SfxType::WATER_BUBBLE: duration_ms = 90; break;
        case SfxType::ZERO_DING: duration_ms = 220; break;
        case SfxType::SINGING_BOWL: duration_ms = 340; break;
        case SfxType::WIND_CHIME: duration_ms = 200; break;
        case SfxType::SAND_RUSTLE: duration_ms = 65; break;
        case SfxType::RAIN_DROP: duration_ms = 45; break;
        case SfxType::EGG_TAP: duration_ms = 35; break;
        case SfxType::EGG_CRACK: duration_ms = 95; break;
        case SfxType::EGG_COLOR_CHIME: duration_ms = 240; break;
        case SfxType::SCORE_CHIME: duration_ms = 180; break;
        case SfxType::PENTATONIC_NOTE: duration_ms = 150; break;
        case SfxType::DRUM_KICK: duration_ms = 150; break;
        case SfxType::DRUM_SNARE: duration_ms = 130; break;
        case SfxType::DRUM_HIHAT: duration_ms = (param == 1) ? 135 : 52; break;
        case SfxType::DRUM_CLAP: duration_ms = 120; break;
        case SfxType::DRUM_TOM: duration_ms = 155; break;
        case SfxType::DRUM_COWBELL: duration_ms = 135; break;
        case SfxType::DRUM_CRASH: duration_ms = 230; break;
        case SfxType::DRUM_808: duration_ms = 240; break;
        case SfxType::DRUM_SHAKER: duration_ms = 75; break;
        case SfxType::HANDPAN_NOTE: duration_ms = 260; break;
        case SfxType::WOODEN_FISH: duration_ms = 140; break;
        case SfxType::AURORA_CHORD: duration_ms = 280; break;
    }

    int samples = (sample_rate * duration_ms) / 1000;
    // Guard against low contiguous heap: never risk OOM abort during SFX playback!
    size_t need_bytes = static_cast<size_t>(samples) * sizeof(int16_t);
    size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
    if (largest < need_bytes + 8192) {
        return {};
    }
    std::vector<int16_t> pcm(samples);
    float phase = 0.0f;
    float phase2 = 0.0f;
    float lp = 0.0f;

    // Pentatonic frequencies (C5 D5 E5 G5 A5 C6 D6 E6)
    static constexpr float kPentaHz[8] = {
        523.25f, 587.33f, 659.25f, 783.99f, 880.00f, 1046.50f, 1174.66f, 1318.51f
    };

    for (int i = 0; i < samples; ++i) {
        float t = static_cast<float>(i) / sr;
        float u = static_cast<float>(i) / static_cast<float>(samples);
        float sample = 0.0f;

        switch (type) {
            case SfxType::BUBBLE_POP: {
                // Rising pitch chirp "bo!"
                float freq = 260.0f + 780.0f * (u * u);
                phase += kTwoPi * freq / sr;
                float env = std::sin(3.14159f * u) * std::exp(-4.5f * u);
                sample = std::sin(phase) * env * 0.95f;
                break;
            }
            case SfxType::WOOD_CLACK: {
                // Hollow wooden knock "da"
                float freq = 520.0f + static_cast<float>((param % 5) * 35);
                phase += kTwoPi * freq / sr;
                phase2 += kTwoPi * (freq * 1.62f) / sr;
                float env = std::exp(-11.0f * u);
                sample = (0.65f * std::sin(phase) + 0.35f * std::sin(phase2) +
                          0.18f * NextNoise() * std::exp(-25.0f * u)) * env;
                break;
            }
            case SfxType::KEY_CLICK_BLUE: {
                // Realistic Cherry MX Blue: sharp click-jacket snap (0ms) + crisp housing bottom-out (10ms)!
                if (param == 1) {
                    // Upstroke spring return click
                    phase += kTwoPi * 3650.0f / sr;
                    phase2 += kTwoPi * 1650.0f / sr;
                    float env = std::exp(-20.0f * u);
                    sample = (0.55f * std::sin(phase) + 0.30f * std::sin(phase2) +
                              0.35f * NextNoise() * std::exp(-35.0f * u)) * env * 0.58f;
                } else {
                    float e_snap = std::exp(-36.0f * u);
                    float u2 = std::max(0.0f, u - 0.22f);
                    float e_bot = (u >= 0.22f) ? std::exp(-19.0f * u2) : 0.0f;
                    phase += kTwoPi * (3950.0f - 900.0f * u) / sr;
                    phase2 += kTwoPi * (1150.0f * std::exp(-2.0f * u2) + 420.0f) / sr;
                    float n = NextNoise();
                    lp = lp * 0.45f + n * 0.55f;
                    float hp = n - lp;
                    sample = (0.62f * std::sin(phase) + 0.52f * hp) * e_snap +
                             (0.58f * std::sin(phase2) + 0.25f * lp) * e_bot * 0.85f;
                    sample *= 0.92f;
                }
                break;
            }
            case SfxType::KEY_THOCK_MAHJONG: {
                // Authentic PBT Mahjong Thock: deep resonant 220Hz case cavity + creamy 680Hz marble clack
                float f_body = (param == 1) ? (340.0f + 80.0f * u) : (255.0f * std::exp(-1.8f * u) + 128.0f);
                float f_top = (param == 1) ? 920.0f : 690.0f;
                phase += kTwoPi * f_body / sr;
                phase2 += kTwoPi * f_top / sr;
                float env = std::exp((param == 1 ? -14.0f : -8.5f) * u);
                float n = NextNoise();
                lp = lp * 0.84f + n * 0.16f;  // Warm low-pass foam damping
                sample = (0.76f * std::sin(phase) + 0.30f * std::sin(phase2) * std::exp(-17.0f * u) +
                          0.28f * lp * std::exp(-26.0f * u)) * env * (param == 1 ? 0.62f : 0.96f);
                break;
            }
            case SfxType::KEY_LINEAR_RED: {
                // Silky Linear Red: clean lubricated low-friction bottom-out, zero clicky high-freq noise
                float f1 = (param == 1) ? 620.0f : (470.0f * std::exp(-1.4f * u) + 210.0f);
                phase += kTwoPi * f1 / sr;
                phase2 += kTwoPi * (f1 * 2.15f) / sr;
                float env = std::exp((param == 1 ? -16.0f : -12.5f) * u);
                float n = NextNoise();
                lp = lp * 0.78f + n * 0.22f;
                sample = (0.68f * std::sin(phase) + 0.22f * std::sin(phase2) * std::exp(-22.0f * u) +
                          0.16f * lp * std::exp(-30.0f * u)) * env * (param == 1 ? 0.50f : 0.82f);
                break;
            }
            case SfxType::KEY_TACTILE_BROWN: {
                // Tactile Brown: subtle early bump at u=0.05 + soft warm tactile clack at u=0.25
                if (param == 1) {
                    phase += kTwoPi * 1120.0f / sr;
                    float env = std::exp(-16.0f * u);
                    sample = (0.62f * std::sin(phase) + 0.22f * NextNoise() * std::exp(-28.0f * u)) *
                             env * 0.52f;
                } else {
                    float e1 = std::exp(-26.0f * u);
                    float u2 = std::max(0.0f, u - 0.18f);
                    float e2 = (u >= 0.18f) ? std::exp(-13.0f * u2) : 0.0f;
                    phase += kTwoPi * 1580.0f / sr;
                    phase2 += kTwoPi * (410.0f * std::exp(-1.5f * u2) + 190.0f) / sr;
                    float n = NextNoise();
                    lp = lp * 0.72f + n * 0.28f;
                    sample = (0.40f * std::sin(phase) + 0.24f * lp) * e1 +
                             (0.70f * std::sin(phase2) + 0.18f * lp) * e2;
                    sample *= 0.86f;
                }
                break;
            }
            case SfxType::KEY_HOLY_PANDA: {
                // Holy Panda: iconic loud rounded wooden "POP-THOCK" early tactile event + resonant body
                float f1 = (param == 1) ? 1380.0f : (330.0f * std::exp(-1.6f * u) + 165.0f);
                float f2 = (param == 1) ? 2350.0f : (1120.0f * std::exp(-2.2f * u) + 640.0f);
                phase += kTwoPi * f1 / sr;
                phase2 += kTwoPi * f2 / sr;
                float env = std::exp((param == 1 ? -13.0f : -9.5f) * u);
                float n = NextNoise();
                lp = lp * 0.65f + n * 0.35f;
                sample = (0.58f * std::sin(phase) + 0.48f * std::sin(phase2) * std::exp(-14.0f * u) +
                          0.26f * lp * std::exp(-22.0f * u)) * env * (param == 1 ? 0.68f : 0.96f);
                break;
            }
            case SfxType::KEY_TOPRE: {
                // Electro-capacitive Topre: velvety deep rubber-dome "thup-clack" raindrop thock
                float f1 = (param == 1) ? 840.0f : (195.0f * std::exp(-1.2f * u) + 95.0f);
                phase += kTwoPi * f1 / sr;
                phase2 += kTwoPi * (f1 * 2.6f) / sr;
                float env = (u < 0.04f ? (u / 0.04f) : 1.0f) *
                            std::exp((param == 1 ? -12.0f : -7.5f) * u);
                float n = NextNoise();
                lp = lp * 0.90f + n * 0.10f;
                sample = (0.82f * std::sin(phase) + 0.20f * std::sin(phase2) * std::exp(-16.0f * u) +
                          0.22f * lp * std::exp(-20.0f * u)) * env * (param == 1 ? 0.56f : 0.94f);
                break;
            }
            case SfxType::RATCHET_TICK: {
                // Sharp metallic micro-detent tick
                phase += kTwoPi * (2800.0f + (param & 3) * 140.0f) / sr;
                float env = std::exp(-16.0f * u);
                sample = (0.7f * std::sin(phase) + 0.3f * NextNoise()) * env * 0.75f;
                break;
            }
            case SfxType::DICE_CLATTER: {
                // Plastic die bounce
                float f1 = 980.0f + static_cast<float>((param % 7) * 90);
                phase += kTwoPi * f1 / sr;
                phase2 += kTwoPi * (f1 * 1.48f) / sr;
                float env = std::exp(-10.0f * u);
                sample = (0.55f * std::sin(phase) + 0.35f * std::sin(phase2) +
                          0.25f * NextNoise() * std::exp(-22.0f * u)) * env;
                break;
            }
            case SfxType::WATER_BUBBLE: {
                // Bloop-gurgle water jet
                float freq = 320.0f + 520.0f * std::pow(u, 1.4f);
                phase += kTwoPi * freq / sr;
                float env = std::sin(3.14159f * u) * std::exp(-2.2f * u);
                float n = NextNoise();
                lp = lp * 0.85f + n * 0.15f;
                sample = (0.75f * std::sin(phase) + 0.35f * lp) * env * 0.8f;
                break;
            }
            case SfxType::ZERO_DING: {
                // Pure crystal bell "ding!"
                phase += kTwoPi * 1318.5f / sr;
                phase2 += kTwoPi * 2637.0f / sr;
                float env = (u < 0.03f ? u / 0.03f : 1.0f) * std::exp(-5.0f * u);
                sample = (0.72f * std::sin(phase) + 0.28f * std::sin(phase2) * std::exp(-3.0f * u)) * env;
                break;
            }
            case SfxType::SINGING_BOWL: {
                // Resonant Tibetan bowl with warm shimmer beating
                float f0 = 396.0f;
                phase += kTwoPi * f0 / sr;
                phase2 += kTwoPi * (f0 * 2.756f) / sr;
                float beat = 0.82f + 0.18f * std::sin(kTwoPi * 4.2f * t);
                float env = (u < 0.06f ? u / 0.06f : 1.0f) * std::exp(-3.2f * u);
                sample = (0.70f * std::sin(phase) + 0.30f * std::sin(phase2) * std::exp(-2.0f * u)) *
                         beat * env * 0.85f;
                break;
            }
            case SfxType::WIND_CHIME: {
                // Gentle wind chime on breathing phase change
                float f = kPentaHz[std::abs(param) % 5 + 2];
                phase += kTwoPi * f / sr;
                phase2 += kTwoPi * (f * 2.0f) / sr;
                float env = (u < 0.04f ? u / 0.04f : 1.0f) * std::exp(-5.5f * u);
                sample = (0.75f * std::sin(phase) + 0.25f * std::sin(phase2)) * env * 0.65f;
                break;
            }
            case SfxType::SAND_RUSTLE: {
                // Soft filtered white noise rustle
                float n = NextNoise();
                lp = lp * 0.65f + n * 0.35f;
                float hp = n - lp;
                float env = std::sin(3.14159f * u);
                sample = hp * env * 0.22f;
                break;
            }
            case SfxType::RAIN_DROP: {
                // Subtle soft raindrop on glass
                float f = 600.0f + static_cast<float>((param % 5) * 120) + 280.0f * u;
                phase += kTwoPi * f / sr;
                float env = std::sin(3.14159f * u) * std::exp(-6.0f * u);
                sample = std::sin(phase) * env * 0.28f;
                break;
            }
            case SfxType::EGG_TAP: {
                // Hollow eggshell knock
                phase += kTwoPi * 780.0f / sr;
                float env = std::exp(-14.0f * u);
                sample = std::sin(phase) * env * 0.75f;
                break;
            }
            case SfxType::EGG_CRACK: {
                // Crisp double crackle
                float n = NextNoise();
                float env = std::exp(-12.0f * u) +
                            (u > 0.35f ? 0.8f * std::exp(-15.0f * (u - 0.35f)) : 0.0f);
                phase += kTwoPi * 1500.0f / sr;
                sample = (0.65f * n + 0.35f * std::sin(phase)) * env * 0.85f;
                break;
            }
            case SfxType::EGG_COLOR_CHIME: {
                // Bog-style joyful 3-note ascending crystal arpeggio chime per egg palette!
                int base_idx = std::abs(param) % 5;
                int step = (u < 0.30f) ? 0 : ((u < 0.60f) ? 1 : 2);
                float local_u = (step == 0) ? (u / 0.30f)
                                            : ((step == 1) ? ((u - 0.30f) / 0.30f)
                                                           : ((u - 0.60f) / 0.40f));
                float f = kPentaHz[(base_idx + step) % 8];
                phase += kTwoPi * f / sr;
                phase2 += kTwoPi * (f * 2.0f) / sr;
                float env = (local_u < 0.05f ? (local_u / 0.05f) : 1.0f) *
                            std::exp(-4.2f * local_u);
                sample = (0.72f * std::sin(phase) + 0.28f * std::sin(phase2) * std::exp(-2.5f * local_u)) *
                         env * 0.92f;
                break;
            }
            case SfxType::SCORE_CHIME: {
                // Bright two-note upward sparkle
                float f = (u < 0.45f) ? 880.0f : 1318.5f;
                phase += kTwoPi * f / sr;
                float env = std::exp(-4.5f * u);
                sample = std::sin(phase) * env * 0.78f;
                break;
            }
            case SfxType::PENTATONIC_NOTE: {
                float f = kPentaHz[std::abs(param) % 8];
                phase += kTwoPi * f / sr;
                phase2 += kTwoPi * (f * 2.0f) / sr;
                float env = (u < 0.03f ? u / 0.03f : 1.0f) * std::exp(-6.0f * u);
                sample = (0.78f * std::sin(phase) + 0.22f * std::sin(phase2)) * env * 0.78f;
                break;
            }
            case SfxType::DRUM_KICK: {
                // Punchy acoustic/electronic kick drum: rapid 195Hz -> 48Hz pitch drop + beater click
                float freq = 48.0f + 150.0f * std::exp(-24.0f * u);
                phase += kTwoPi * freq / sr;
                float click = NextNoise() * std::exp(-90.0f * u) * 0.30f;
                float env = std::exp(-5.8f * u);
                sample = (std::tanh(std::sin(phase) * 1.65f) * env + click) * 0.95f;
                break;
            }
            case SfxType::DRUM_SNARE: {
                // Crisp acoustic snare: 195Hz->145Hz shell tone + snappy band-passed wire rattle
                float freq = 145.0f + 55.0f * std::exp(-18.0f * u);
                phase += kTwoPi * freq / sr;
                float n = NextNoise();
                lp = lp * 0.42f + n * 0.58f;
                float wires = (n - lp * 0.55f) * std::exp(-7.5f * u);
                float body = std::sin(phase) * std::exp(-13.0f * u);
                sample = (0.55f * body + 0.78f * wires) * 0.92f;
                break;
            }
            case SfxType::DRUM_HIHAT: {
                // Metallic crisp closed/open hi-hat (param=0 closed, 1 open)
                float n = NextNoise();
                lp = lp * 0.30f + n * 0.70f;
                float hp = n - lp;
                phase += kTwoPi * 3680.0f / sr;
                phase2 += kTwoPi * 5420.0f / sr;
                float metal = 0.25f * std::sin(phase) * std::sin(phase2);
                float decay = (param == 1) ? 4.8f : 15.0f;
                sample = (hp * 0.85f + metal) * std::exp(-decay * u) * 0.82f;
                break;
            }
            case SfxType::DRUM_CLAP: {
                // Classic 808/909 triple-burst hand clap!
                float n = NextNoise();
                lp = lp * 0.52f + n * 0.48f;
                float bp = n - lp * 0.72f;
                float b0 = std::exp(-38.0f * u);
                float b1 = (u > 0.08f) ? std::exp(-38.0f * (u - 0.08f)) : 0.0f;
                float b2 = (u > 0.16f) ? std::exp(-32.0f * (u - 0.16f)) : 0.0f;
                float tail = (u > 0.20f) ? 0.65f * std::exp(-6.5f * (u - 0.20f)) : 0.0f;
                sample = bp * std::min(1.2f, b0 + b1 + b2 + tail) * 0.90f;
                break;
            }
            case SfxType::DRUM_TOM: {
                // Resonant rack/floor tom (param=0 high tom 210->125Hz, param=1 low tom 140->78Hz)
                float f_lo = (param == 1) ? 78.0f : 125.0f;
                float f_hi = (param == 1) ? 68.0f : 95.0f;
                float freq = f_lo + f_hi * std::exp(-14.0f * u);
                phase += kTwoPi * freq / sr;
                phase2 += kTwoPi * (freq * 1.52f) / sr;
                float env = std::exp(-5.4f * u);
                sample = (0.80f * std::sin(phase) + 0.20f * std::sin(phase2) * std::exp(-12.0f * u)) *
                         env * 0.92f;
                break;
            }
            case SfxType::DRUM_COWBELL: {
                // Iconic 808 dual-square metallic cowbell (540Hz + 800Hz)
                phase += kTwoPi * 540.0f / sr;
                phase2 += kTwoPi * 800.0f / sr;
                float s1 = (std::sin(phase) >= 0.0f) ? 1.0f : -1.0f;
                float s2 = (std::sin(phase2) >= 0.0f) ? 1.0f : -1.0f;
                float mix = 0.5f * (s1 + s2);
                lp = lp * 0.58f + mix * 0.42f;
                float env = std::exp(-7.5f * u);
                sample = lp * env * 0.78f;
                break;
            }
            case SfxType::DRUM_CRASH: {
                // Shimmering crash cymbal wash
                float n = NextNoise();
                lp = lp * 0.38f + n * 0.62f;
                float hp = n - lp * 0.65f;
                phase += kTwoPi * 2410.0f / sr;
                phase2 += kTwoPi * 3870.0f / sr;
                float env = (u < 0.02f ? u / 0.02f : 1.0f) * std::exp(-3.8f * u);
                sample = (0.72f * hp + 0.28f * std::sin(phase) * std::sin(phase2)) * env * 0.80f;
                break;
            }
            case SfxType::DRUM_808: {
                // Deep warm 808 sub-bass boom (110Hz -> 55Hz)
                float freq = 55.0f + 55.0f * std::exp(-18.0f * u);
                phase += kTwoPi * freq / sr;
                float env = (u < 0.015f ? u / 0.015f : 1.0f) * std::exp(-3.2f * u);
                sample = std::tanh(std::sin(phase) * 1.4f) * env * 0.94f;
                break;
            }
            case SfxType::DRUM_SHAKER: {
                // Crisp rhythmic maraca / shaker burst on shake!
                float n = NextNoise();
                lp = lp * 0.25f + n * 0.75f;
                float hp = n - lp;
                float env = std::sin(3.14159f * u) * std::exp(-3.2f * u);
                sample = hp * env * 0.62f;
                break;
            }
            case SfxType::HANDPAN_NOTE: {
                // Ethereal D-minor Kurd Handpan scale (D3 Ding + A3 C4 D4 E4 F4 A4 C5 D5)
                static constexpr float kHandpanHz[9] = {
                    146.83f, 220.00f, 261.63f, 293.66f, 329.63f,
                    349.23f, 440.00f, 523.25f, 587.33f
                };
                float f0 = kHandpanHz[std::abs(param) % 9];
                phase += kTwoPi * f0 / sr;
                phase2 += kTwoPi * (f0 * 2.0f) / sr;
                // Warm palm strike transient + singing steel harmonic overtone + gentle shimmer
                float attack = (u < 0.025f) ? (u / 0.025f) : 1.0f;
                float env1 = attack * std::exp(-3.4f * u);
                float env2 = attack * std::exp(-5.2f * u);
                float strike = NextNoise() * std::exp(-75.0f * u) * 0.16f;
                float shimmer = 0.88f + 0.12f * std::sin(kTwoPi * 5.2f * t);
                sample = ((0.68f * std::sin(phase) * env1) +
                          (0.28f * std::sin(phase2) * env2) + strike) *
                         shimmer * 0.90f;
                break;
            }
            case SfxType::WOODEN_FISH: {
                // Authentic hollow carved sandalwood temple block ("tok!")
                float f_base = (param == 1) ? 465.0f : 395.0f;
                float freq = f_base + 55.0f * std::exp(-34.0f * u);
                phase += kTwoPi * freq / sr;
                phase2 += kTwoPi * (f_base * 2.18f) / sr;
                float mallet = NextNoise() * std::exp(-85.0f * u) * 0.28f;
                float body = 0.72f * std::sin(phase) * std::exp(-8.8f * u);
                float hollow = 0.32f * std::sin(phase2) * std::exp(-16.0f * u);
                sample = (body + hollow + mallet) * 0.95f;
                break;
            }
            case SfxType::AURORA_CHORD: {
                // Ethereal luminous triad swell for Fluid Aurora supernova!
                float f1 = 440.0f;
                float f2 = 659.25f;
                phase += kTwoPi * f1 / sr;
                phase2 += kTwoPi * f2 / sr;
                float env = (u < 0.14f ? (u / 0.14f) : 1.0f) * std::exp(-3.2f * u);
                float shim = 0.85f + 0.15f * std::sin(kTwoPi * 6.0f * t);
                sample = (0.55f * std::sin(phase) + 0.45f * std::sin(phase2)) * env * shim * 0.82f;
                break;
            }
        }

        float scaled = std::clamp(sample * gain, -0.95f, 0.95f);
        pcm[i] = static_cast<int16_t>(scaled * 28000.0f);
    }
    return pcm;
}

}  // namespace

AudioSfxService& AudioSfxService::GetInstance() {
    static AudioSfxService instance;
    return instance;
}

bool AudioSfxService::IsMutedByVoice() const {
    auto& app = Application::GetInstance();
    DeviceState st = app.GetDeviceState();
    // Only yield while microphone is actively listening/recording user speech or testing audio!
    // During Xiaozhi Speaking/Notifying, interactive game SFX are mixed cleanly into AudioOutputTask!
    if (st == kDeviceStateListening || st == kDeviceStateAudioTesting ||
        st == kDeviceStateConnecting) {
        return true;
    }
    return false;
}

void AudioSfxService::Play(SfxType type, int param) {
    if (IsMutedByVoice()) {
        return;
    }
    int vol = SettingsStore::GetInstance().GetConfig().sfx_volume;
    if (vol <= 0) {
        return;
    }

    int64_t now = esp_timer_get_time();
    if (now - last_play_us_ < 16000) {  // Crisp rapid drumming (~60 hits/sec max)
        return;
    }
    last_play_us_ = now;

    auto* codec = Board::GetInstance().GetAudioCodec();
    if (codec == nullptr) return;

    auto& app = Application::GetInstance();
    DeviceState st = app.GetDeviceState();
    bool voice_speaking = (st == kDeviceStateSpeaking || st == kDeviceStateNotifying ||
                           !app.GetAudioService().IsPlaybackIdle());
    // Gently duck interactive SFX to 65% during Xiaozhi TTS so both voice & gameplay sound crisp!
    float gain = (static_cast<float>(vol) / 100.0f) * (voice_speaking ? 0.65f : 1.0f);
    auto out_pcm = SynthesizeAtRate(type, param, gain, codec->output_sample_rate());
    if (!out_pcm.empty()) {
        app.GetAudioService().PlayPcm(std::move(out_pcm));
    }
}

void AudioSfxService::PlayAmbient(SfxType type, float intensity) {
    auto& app = Application::GetInstance();
    DeviceState st = app.GetDeviceState();
    // Keep continuous ambient noise (rain/sand) quiet during speech so voice stays crystal-clear
    if (IsMutedByVoice() || st == kDeviceStateSpeaking || st == kDeviceStateNotifying ||
        !app.GetAudioService().IsPlaybackIdle()) {
        return;
    }
    int vol = SettingsStore::GetInstance().GetConfig().sfx_volume;
    if (vol <= 0) return;

    int64_t now = esp_timer_get_time();
    if (now - last_ambient_us_ < 180000) {
        return;
    }
    last_ambient_us_ = now;

    auto* codec = Board::GetInstance().GetAudioCodec();
    if (codec == nullptr) return;

    float gain = (static_cast<float>(vol) / 100.0f) * std::clamp(intensity, 0.1f, 0.8f);
    auto out_pcm = SynthesizeAtRate(type, static_cast<int>(now & 0xFF), gain,
                                    codec->output_sample_rate());
    if (!out_pcm.empty()) {
        Application::GetInstance().GetAudioService().PlayPcm(std::move(out_pcm));
    }
}

}  // namespace eggo
