#include "eggo/audio_sfx.h"
#include "eggo/gfx.h"
#include "eggo/toy_base.h"

#include <esp_random.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>

namespace eggo {

namespace {
constexpr float kPi = 3.14159265358979f;
constexpr float kTwoPi = 6.28318530717959f;
}  // namespace

// ============================================================================
// 22. beat_pad（节奏乐坊）— Teenage Engineering Style Drum Pad + Ethereal Handpan!
// Mode 0: 3x3 Backlit Silicone Drum Machine (9 real-time synthesized drums + shake shaker!)
// Mode 1: Brushed-Titanium D-Minor Kurd Handpan (center Ding + 8 harmonious tone fields!)
// Bonus: Built-in 108 BPM lo-fi groove loop backing beat so you can jam effortlessly!
// ============================================================================
class BeatPadToy : public ToyBase {
public:
    const char* id() const override { return "beat_pad"; }
    const char* name() const override { return "节奏乐坊"; }
    ToyCategory category() const override { return ToyCategory::FIDGET; }

    void onEnter(const ToyContext& ctx) override {
        ctx_ = ctx;
        mode_ = 0;  // 0 = Drum Pad, 1 = Handpan
        groove_on_ = false;
        groove_step_ = 0;
        groove_acc_ = 0.0f;
        beat_flash_ = 0.0f;
        shake_cd_ = 0.0f;
        tilt_x_ = tilt_y_ = 0.0f;
        pad_glow_.fill(0.0f);
        pan_glow_.fill(0.0f);
        ripples_.clear();
        sparks_.clear();
    }

    void onUpdate(float dt, const ImuState& imu, float /*mic_rms*/) override {
        dt = std::clamp(dt, 0.004f, 0.040f);
        time_ += dt;
        if (shake_cd_ > 0.0f) shake_cd_ -= dt;
        beat_flash_ = std::max(0.0f, beat_flash_ - dt * 3.8f);

        tilt_x_ += (imu.gravity_x - tilt_x_) * std::min(1.0f, dt * 10.0f);
        tilt_y_ += (imu.gravity_y - tilt_y_) * std::min(1.0f, dt * 10.0f);

        for (float& g : pad_glow_) g = std::max(0.0f, g - dt * 3.6f);
        for (float& g : pan_glow_) g = std::max(0.0f, g - dt * 2.4f);

        // Shake instrument like a rhythmic maraca / shaker!
        if (imu.is_shaking && imu.shake_intensity > 0.28f && shake_cd_ <= 0.0f) {
            shake_cd_ = 0.16f;
            AudioSfxService::GetInstance().Play(SfxType::DRUM_SHAKER);
            SpawnShakerSparks();
        }

        // Optional 108 BPM 8-step lo-fi backing groove loop (eighth notes = 0.2778s)
        if (groove_on_) {
            groove_acc_ += dt;
            constexpr float kStepSec = 0.2778f;
            if (groove_acc_ >= kStepSec) {
                groove_acc_ -= kStepSec;
                int s = groove_step_;
                groove_step_ = (groove_step_ + 1) & 7;
                if (s == 0 || s == 3) {
                    AudioSfxService::GetInstance().Play(SfxType::DRUM_KICK);
                    if (mode_ == 0) pad_glow_[6] = std::max(pad_glow_[6], 0.65f);
                    beat_flash_ = 1.0f;
                } else if (s == 4) {
                    AudioSfxService::GetInstance().Play(SfxType::DRUM_SNARE);
                    if (mode_ == 0) pad_glow_[7] = std::max(pad_glow_[7], 0.65f);
                    beat_flash_ = 0.75f;
                } else if ((s & 1) == 1) {
                    AudioSfxService::GetInstance().Play(SfxType::DRUM_HIHAT, 0);
                    if (mode_ == 0) pad_glow_[1] = std::max(pad_glow_[1], 0.50f);
                }
            }
        }

        for (auto& r : ripples_) {
            r.r += 235.0f * dt;
            r.a -= 360.0f * dt;
        }
        ripples_.erase(std::remove_if(ripples_.begin(), ripples_.end(),
                                      [](const Ripple& r) { return r.a <= 2.0f; }),
                       ripples_.end());

        for (auto& sp : sparks_) {
            sp.x += sp.vx * dt;
            sp.y += sp.vy * dt;
            sp.vx *= 0.93f;
            sp.vy *= 0.93f;
            sp.life -= dt;
        }
        sparks_.erase(std::remove_if(sparks_.begin(), sparks_.end(),
                                     [](const Spark& s) { return s.life <= 0.0f; }),
                      sparks_.end());
    }

    void onTouch(const TouchEvent& ev) override {
        if (ev.type == TouchType::UP) {
            last_hit_idx_ = -1;
            return;
        }
        if (ev.type != TouchType::DOWN && ev.type != TouchType::MOVE) return;

        // Top WatchOS segmented mode & backing-groove control bar (y: 12..72, DOWN only)
        if (ev.type == TouchType::DOWN && ev.y >= 12 && ev.y <= 72) {
            if (ev.x >= 38 && ev.x < 176) {
                mode_ = 0;
                last_hit_idx_ = -1;
                AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, 0);
                return;
            }
            if (ev.x >= 176 && ev.x < 314) {
                mode_ = 1;
                last_hit_idx_ = -1;
                AudioSfxService::GetInstance().Play(SfxType::HANDPAN_NOTE, 0);
                return;
            }
            if (ev.x >= 314 && ev.x <= 446) {
                groove_on_ = !groove_on_;
                groove_step_ = 0;
                groove_acc_ = 0.25f;
                AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, groove_on_ ? 2 : 0);
                return;
            }
        }

        if (mode_ == 0) {
            // 3x3 Backlit Drum Pads (x: 34..446, y: 80..448) — instant DOWN + smooth slide-roll!
            if (ev.x >= 34 && ev.x <= 446 && ev.y >= 80 && ev.y <= 448) {
                int col = std::clamp((ev.x - 42) / 134, 0, 2);
                int row = std::clamp((ev.y - 84) / 120, 0, 2);
                int idx = row * 3 + col;
                if (ev.type == TouchType::MOVE && idx == last_hit_idx_) return;
                last_hit_idx_ = idx;
                pad_glow_[idx] = 1.0f;
                const auto& p = kPads[idx];
                AudioSfxService::GetInstance().Play(p.sfx, p.param);
                if (ripples_.size() < 6) {
                    float cx = 42.0f + col * 134.0f + 62.0f;
                    float cy = 84.0f + row * 120.0f + 55.0f;
                    ripples_.push_back({cx, cy, 26.0f, 225.0f, PackHexBe565(p.hex)});
                }
            }
        } else {
            // Ethereal Handpan hit test: center Ding (idx=0) or 8 radial tone fields (idx=1..8)
            float dx = static_cast<float>(ev.x) - kPanCx;
            float dy = static_cast<float>(ev.y) - kPanCy;
            float dist = std::hypot(dx, dy);
            if (dist <= kPanR + 12.0f) {
                int note = 0;
                float hx = kPanCx, hy = kPanCy;
                if (dist > 56.0f) {
                    float ang = std::atan2(dy, dx) + kPi * 0.5f;
                    if (ang < 0.0f) ang += kTwoPi;
                    int sector = static_cast<int>(std::floor((ang + kPi / 8.0f) / (kTwoPi / 8.0f))) & 7;
                    note = 1 + sector;
                    float a = -kPi * 0.5f + static_cast<float>(sector) * (kTwoPi / 8.0f);
                    hx = kPanCx + std::cos(a) * kFieldRingR;
                    hy = kPanCy + std::sin(a) * kFieldRingR;
                }
                if (ev.type == TouchType::MOVE && note == last_hit_idx_) return;
                last_hit_idx_ = note;
                pan_glow_[note] = 1.0f;
                AudioSfxService::GetInstance().Play(SfxType::HANDPAN_NOTE, note);
                if (ripples_.size() < 6) {
                    ripples_.push_back({hx, hy, 22.0f, 240.0f, PackHexBe565(kPanColors[note])});
                }
            }
        }
    }

    void onRender(Canvas480& fb) override {
        fb.ClearBlack();
        Rgb pri = UnpackRgb(ctx_.primary_rgb);

        // Top Apple Watch segmented selector bar (blazing-fast FillRRectFast + cached UTF-8!)
        auto draw_tab = [&](float x, float w, const char* txt, bool active, uint32_t hi_hex) {
            uint16_t bg = active ? PackHexBe565(hi_hex) : PackHexBe565(0x161E2E);
            fb.FillRRectFast(x, 22.0f, w, 42.0f, 21.0f, bg, 255);
            if (!active) {
                fb.FillHLineSpanAA(x + 20.0f, x + w - 20.0f, 23, PackHexBe565(0x2D3B55), 180);
            }
            fb.DrawUtf8Text(static_cast<int>(x + w * 0.5f), 43, txt,
                            active ? Rgb{8, 12, 20} : Rgb{218, 226, 238}, 255, true);
        };
        draw_tab(42.0f, 130.0f, "电子鼓垫", mode_ == 0, ctx_.primary_rgb);
        draw_tab(180.0f, 130.0f, "空灵手碟", mode_ == 1, 0x38BDF8);
        draw_tab(318.0f, 120.0f, groove_on_ ? "伴奏 ON" : "伴奏", groove_on_, 0x34D399);

        if (mode_ == 0) {
            RenderDrumPads(fb);
        } else {
            RenderHandpan(fb, pri);
        }

        // Expanding luminous sound ripples
        for (const auto& r : ripples_) {
            fb.DrawRingFast(r.x, r.y, r.r, 3.5f, r.col, static_cast<uint8_t>(r.a));
        }

        // Maraca shaker sparkles
        uint16_t wht_be = PackHexBe565(0xFFFFFF);
        for (const auto& sp : sparks_) {
            uint8_t a = static_cast<uint8_t>(std::clamp(sp.life * 520.0f, 0.0f, 255.0f));
            fb.FillCircleFast(sp.x, sp.y, 2.8f, sp.col, a);
            fb.FillCircleFast(sp.x, sp.y, 1.3f, wht_be, a);
        }
    }

private:
    static constexpr float kPanCx = 240.0f;
    static constexpr float kPanCy = 266.0f;
    static constexpr float kPanR = 176.0f;
    static constexpr float kFieldRingR = 114.0f;

    struct DrumPadDef {
        const char* code;
        const char* zh;
        uint32_t hex;
        SfxType sfx;
        int param;
    };
    static constexpr DrumPadDef kPads[9] = {
        {"CRASH", "吊镲", 0xF59E0B, SfxType::DRUM_CRASH, 0},
        {"HI-HAT", "踩镲", 0x38BDF8, SfxType::DRUM_HIHAT, 0},
        {"BELL", "牛铃", 0x34D399, SfxType::DRUM_COWBELL, 0},
        {"TOM-H", "高通", 0xA78BFA, SfxType::DRUM_TOM, 0},
        {"TOM-L", "低通", 0x818CF8, SfxType::DRUM_TOM, 1},
        {"CLAP", "拍手", 0xFB7185, SfxType::DRUM_CLAP, 0},
        {"KICK", "底鼓", 0xFF6B6B, SfxType::DRUM_KICK, 0},
        {"SNARE", "军鼓", 0xFACC15, SfxType::DRUM_SNARE, 0},
        {"808", "重低音", 0x22D3EE, SfxType::DRUM_808, 0},
    };
    static constexpr uint32_t kPanColors[9] = {
        0xFDE047, 0x38BDF8, 0x60A5FA, 0x818CF8, 0xA78BFA,
        0xC084FC, 0xF472B6, 0xFB7185, 0x34D399,
    };
    static constexpr const char* kPanLabels[9] = {
        "D3", "A3", "C4", "D4", "E4", "F4", "A4", "C5", "D5"
    };

    struct Ripple {
        float x, y, r, a;
        uint16_t col;
    };
    struct Spark {
        float x, y, vx, vy, life;
        uint16_t col;
    };

    void RenderDrumPads(Canvas480& fb) {
        // ZERO-OVERDRAW single-pass Teenage Engineering MPC silicone drum pads!
        for (int i = 0; i < 9; ++i) {
            int row = i / 3;
            int col = i % 3;
            float g = pad_glow_[i];
            float shrink = g * 3.5f;
            float px = 42.0f + static_cast<float>(col) * 134.0f + shrink;
            float py = 84.0f + static_cast<float>(row) * 120.0f + shrink;
            float pw = 124.0f - shrink * 2.0f;
            float ph = 110.0f - shrink * 2.0f;

            Rgb acc = UnpackRgb(kPads[i].hex);
            uint16_t acc_be = PackHexBe565(kPads[i].hex);

            // Single-pass solid backlit silicone pad body + glowing Teenage Engineering LED bar
            Rgb body_c = LerpRgb(ScaleRgb(acc, 0.14f), LerpRgb(acc, {255, 255, 255}, 0.25f),
                                 g * 0.92f);
            fb.FillRRectFast(px, py, pw, ph, 20.0f, PackBe565(body_c.r, body_c.g, body_c.b), 255);
            fb.FillRRectFast(px + 14.0f, py + 12.0f, 28.0f, 4.5f, 2.2f, acc_be, 255);

            // Crisp cached UTF-8 label (zero redundant hint clutter!)
            Rgb txt_c = (g > 0.45f) ? Rgb{8, 12, 20} : LerpRgb(acc, {255, 255, 255}, 0.72f);
            fb.DrawUtf8Text(static_cast<int>(px + pw * 0.5f), static_cast<int>(py + ph * 0.58f),
                            kPads[i].zh, txt_c, 255, true);
        }
    }

    void RenderHandpan(Canvas480& fb, Rgb /*pri*/) {
        // Soft ethereal ambient aura around steel shell
        fb.DrawGlowFast(kPanCx, kPanCy, 120.0f, 208.0f, PackHexBe565(0x38BDF8),
                        static_cast<uint8_t>(42.0f + beat_flash_ * 32.0f));

        // Brushed titanium steel Handpan body (multi-layered concentric 3D metallic dome!)
        fb.FillCircleFast(kPanCx, kPanCy, kPanR, PackHexBe565(0x1B2436), 255);
        fb.FillCircleFast(kPanCx - tilt_x_ * 8.0f, kPanCy - tilt_y_ * 8.0f, kPanR * 0.90f,
                          PackHexBe565(0x263248), 210);
        fb.DrawRingFast(kPanCx, kPanCy, kPanR - 2.0f, 4.0f, PackHexBe565(0x64748B), 220);
        fb.DrawRingFast(kPanCx, kPanCy, kPanR - 9.0f, 1.8f, PackHexBe565(0x94A3B8), 115);

        // Specular metallic sheen shifting gracefully with wrist tilt!
        float sx = kPanCx - 54.0f - tilt_x_ * 26.0f;
        float sy = kPanCy - 62.0f - tilt_y_ * 26.0f;
        fb.FillEllipseRotFast(sx, sy, 68.0f, 26.0f, -0.58f, PackHexBe565(0xE2E8F0), 42);

        // 8 Surrounding harmonic dimple tone fields (D-Minor Kurd)
        for (int i = 0; i < 8; ++i) {
            float a = -kPi * 0.5f + static_cast<float>(i) * (kTwoPi / 8.0f);
            float fx = kPanCx + std::cos(a) * kFieldRingR;
            float fy = kPanCy + std::sin(a) * kFieldRingR;
            float g = pan_glow_[1 + i];
            Rgb fc = UnpackRgb(kPanColors[1 + i]);
            uint16_t fbe = PackHexBe565(kPanColors[1 + i]);

            if (g > 0.05f) {
                fb.DrawGlowFast(fx, fy, 16.0f, 54.0f, fbe, static_cast<uint8_t>(g * 165.0f));
            }
            // Sculpted oval dimple depression aligned radially toward center
            Rgb dimple_c = LerpRgb({18, 25, 38}, LerpRgb(fc, {255, 255, 255}, 0.25f), g * 0.85f);
            fb.FillCircleFast(fx, fy, 33.0f, PackBe565(dimple_c.r, dimple_c.g, dimple_c.b), 255);
            fb.DrawRingFast(fx, fy, 33.0f, 2.2f + g * 1.8f, fbe,
                            static_cast<uint8_t>(115.0f + g * 140.0f));
            fb.FillCircleFast(fx, fy, 11.0f, PackBe565(fc.r / 2, fc.g / 2, fc.b / 2),
                              static_cast<uint8_t>(90.0f + g * 140.0f));
            fb.DrawUtf8Text(static_cast<int>(fx), static_cast<int>(fy), kPanLabels[1 + i],
                            (g > 0.45f) ? Rgb{8, 12, 20} : LerpRgb(fc, {255, 255, 255}, 0.65f),
                            245, true);
        }

        // Center D3 Ding boss dome (deep singing copper-gold centerpiece)
        float dg = pan_glow_[0];
        Rgb dc = UnpackRgb(kPanColors[0]);
        uint16_t dbe = PackHexBe565(kPanColors[0]);
        if (dg > 0.05f) {
            fb.DrawGlowFast(kPanCx, kPanCy, 26.0f, 84.0f, dbe, static_cast<uint8_t>(dg * 190.0f));
        }
        Rgb center_c = LerpRgb({42, 34, 22}, LerpRgb(dc, {255, 255, 255}, 0.30f), dg * 0.85f);
        fb.FillCircleFast(kPanCx, kPanCy, 48.0f, PackBe565(center_c.r, center_c.g, center_c.b), 255);
        fb.DrawRingFast(kPanCx, kPanCy, 48.0f, 3.0f + dg * 2.0f, dbe,
                        static_cast<uint8_t>(165.0f + dg * 90.0f));
        fb.FillEllipseRotFast(kPanCx - 12.0f, kPanCy - 14.0f, 16.0f, 8.0f, -0.55f,
                              PackHexBe565(0xFFFFFF), 115);
        fb.DrawUtf8Text(static_cast<int>(kPanCx), static_cast<int>(kPanCy + 2.0f), kPanLabels[0],
                        (dg > 0.45f) ? Rgb{12, 16, 24} : Rgb{254, 240, 138}, 255, true);
    }

    void SpawnShakerSparks() {
        for (int i = 0; i < 10 && sparks_.size() < 40; ++i) {
            float a = (static_cast<float>(esp_random() % 628) / 100.0f);
            float sp = 90.0f + static_cast<float>(esp_random() % 180);
            uint16_t col = PackHexBe565(kPanColors[esp_random() % 9]);
            sparks_.push_back({240.0f + std::cos(a) * 40.0f, 250.0f + std::sin(a) * 40.0f,
                               std::cos(a) * sp, std::sin(a) * sp, 0.36f, col});
        }
    }

    ToyContext ctx_{};
    int mode_ = 0;
    int last_hit_idx_ = -1;
    bool groove_on_ = false;
    int groove_step_ = 0;
    float groove_acc_ = 0.0f;
    float beat_flash_ = 0.0f;
    float time_ = 0.0f;
    float shake_cd_ = 0.0f;
    float tilt_x_ = 0.0f, tilt_y_ = 0.0f;
    std::array<float, 9> pad_glow_{};
    std::array<float, 9> pan_glow_{};
    std::vector<Ripple> ripples_;
    std::vector<Spark> sparks_;
};

std::unique_ptr<ToyBase> CreateBeatPadToy() { return std::make_unique<BeatPadToy>(); }

}  // namespace eggo
