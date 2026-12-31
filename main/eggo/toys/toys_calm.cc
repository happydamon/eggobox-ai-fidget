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
inline float Rand01() { return static_cast<float>(esp_random() & 0xFFFFu) / 65535.0f; }
inline float RandRange(float lo, float hi) { return lo + (hi - lo) * Rand01(); }
}  // namespace

// ============================================================================
// 8. box_breathing（四边方框呼吸）
// Classic 4-4-4-4 square breathing: orb with glowing comet tail glides around 4 edges
// ============================================================================
class BoxBreathingToy : public ToyBase {
public:
    const char* id() const override { return "box_breathing"; }
    const char* name() const override { return "方框呼吸"; }
    ToyCategory category() const override { return ToyCategory::CALM; }

    void onEnter(const ToyContext& ctx) override {
        ctx_ = ctx;
        phase_ = 0;
        phase_t_ = 0.0f;
        trail_idx_ = 0;
        trail_filled_ = 0;
        AudioSfxService::GetInstance().Play(SfxType::WIND_CHIME, 0);
    }

    void onUpdate(float dt, const ImuState& /*imu*/, float /*mic_rms*/) override {
        dt = std::clamp(dt, 0.004f, 0.033f);
        phase_t_ += dt;
        if (phase_t_ >= 4.0f) {
            phase_t_ -= 4.0f;
            phase_ = (phase_ + 1) & 3;
            AudioSfxService::GetInstance().Play(SfxType::WIND_CHIME, phase_);
        }

        float ox, oy;
        GetOrbPos(phase_, phase_t_ * 0.25f, ox, oy);
        trail_[trail_idx_] = {ox, oy};
        trail_idx_ = (trail_idx_ + 1) % kTrailLen;
        if (trail_filled_ < kTrailLen) trail_filled_++;
    }

    void onTouch(const TouchEvent& ev) override {
        if (ev.type == TouchType::TAP) {
            // Tap restarts cycle gently
            phase_ = 0;
            phase_t_ = 0.0f;
            AudioSfxService::GetInstance().Play(SfxType::WIND_CHIME, 0);
        }
    }

    void onRender(Canvas480& fb) override {
        fb.ClearBlack();
        Rgb pri = UnpackRgb(ctx_.primary_rgb);
        Rgb sec = UnpackRgb(ctx_.secondary_rgb);

        // Glowing square breathing path
        fb.DrawRoundedRectAA(kLeft, kTop, kSize, kSize, 18.0f, 3.0f, ScaleRgb(pri, 0.32f), 200);

        // Corner accent dots
        const float cx[4] = {kLeft, kLeft + kSize, kLeft + kSize, kLeft};
        const float cy[4] = {kTop, kTop, kTop + kSize, kTop + kSize};
        for (int i = 0; i < 4; ++i) {
            fb.FillCircleAA(cx[i], cy[i], 5.0f, ScaleRgb(pri, 0.65f), 210);
        }

        // Compute breathing expansion [0..1]
        float u = std::clamp(phase_t_ * 0.25f, 0.0f, 1.0f);
        float smooth_u = u * u * (3.0f - 2.0f * u);
        float breath = 0.0f;
        const char* guide = "吸气";
        if (phase_ == 0) {
            breath = smooth_u;
            guide = "吸气";
        } else if (phase_ == 1) {
            breath = 1.0f;
            guide = "屏息";
        } else if (phase_ == 2) {
            breath = 1.0f - smooth_u;
            guide = "呼气";
        } else {
            breath = 0.0f;
            guide = "屏息";
        }

        // Central breathing aura rings expanding & contracting smoothly
        float aura_r = 52.0f + breath * 78.0f;
        fb.DrawGlowOrb(240, 240, aura_r * 0.45f, aura_r * 1.28f, ScaleRgb(pri, 0.22f),
                       LerpRgb(pri, sec, breath * 0.5f), 115);
        fb.DrawCircleRingAA(240, 240, aura_r, 3.2f, LerpRgb(pri, {255, 255, 255}, 0.3f), 220);
        fb.DrawCircleRingAA(240, 240, aura_r * 0.72f, 1.5f, sec, 130);

        // Minimal Chinese guide + seconds countdown
        fb.DrawUtf8Text(240, 224, guide, LerpRgb(pri, {255, 255, 255}, 0.65f), 250, true);
        char sec_buf[8];
        int rem = std::clamp(4 - static_cast<int>(phase_t_), 1, 4);
        std::snprintf(sec_buf, sizeof(sec_buf), "%d", rem);
        fb.DrawVectorText(240, 268, sec_buf, 3.2f, pri, 210, true);

        // Smooth fading comet tail along square edge
        for (int i = 0; i < trail_filled_; ++i) {
            int idx = (trail_idx_ - 1 - i + kTrailLen) % kTrailLen;
            float fade = 1.0f - static_cast<float>(i) / static_cast<float>(kTrailLen);
            float r = 2.5f + fade * 8.5f;
            uint8_t a = static_cast<uint8_t>(fade * fade * 200.0f);
            fb.FillCircleAA(trail_[idx].x, trail_[idx].y, r, pri, a);
        }

        // Leading glowing orb
        float ox, oy;
        GetOrbPos(phase_, u, ox, oy);
        fb.DrawGlowOrb(ox, oy, 11.0f, 34.0f, {255, 255, 255}, pri, 195);
    }

private:
    static constexpr float kLeft = 58.0f;
    static constexpr float kTop = 58.0f;
    static constexpr float kSize = 364.0f;
    static constexpr int kTrailLen = 26;

    struct Pt {
        float x, y;
    };

    static void GetOrbPos(int phase, float u, float& x, float& y) {
        u = std::clamp(u, 0.0f, 1.0f);
        if (phase == 0) {
            x = kLeft + u * kSize;
            y = kTop;
        } else if (phase == 1) {
            x = kLeft + kSize;
            y = kTop + u * kSize;
        } else if (phase == 2) {
            x = kLeft + (1.0f - u) * kSize;
            y = kTop + kSize;
        } else {
            x = kLeft;
            y = kTop + (1.0f - u) * kSize;
        }
    }

    ToyContext ctx_{};
    int phase_ = 0;
    float phase_t_ = 0.0f;
    std::array<Pt, kTrailLen> trail_{};
    int trail_idx_ = 0;
    int trail_filled_ = 0;
};

// ============================================================================
// 9. candle（光影电子烛火）— Flagship Edition
// Multi-layer luminous fluid flame + warm additive candlelight glow + rising embers +
// dual-mic blow detection with S-curve smoke wisps + match-strike swipe/shake relight
// ============================================================================
class CandleToy : public ToyBase {
public:
    const char* id() const override { return "candle"; }
    const char* name() const override { return "光影烛火"; }
    ToyCategory category() const override { return ToyCategory::CALM; }

    void onEnter(const ToyContext& ctx) override {
        ctx_ = ctx;
        lit_ = true;
        blow_accum_ = 0.0f;
        sleep_countdown_ = -1.0f;
        lean_spring_.Snap(0.0f);
        height_spring_.Snap(1.0f);
        smoke_.clear();
        embers_.clear();
        match_sparks_.clear();
    }

    void onUpdate(float dt, const ImuState& imu, float mic_rms) override {
        dt = std::clamp(dt, 0.004f, 0.030f);
        time_ += dt;

        // Shake to relight when extinguished
        if (!lit_) {
            if (imu.is_shaking && imu.shake_intensity > 0.30f) {
                Relight(240.0f, 286.0f);
            }
            if (sleep_countdown_ > 0.0f) {
                sleep_countdown_ -= dt;
                if (sleep_countdown_ <= 0.0f && ctx_.request_sleep) {
                    ctx_.request_sleep();
                }
            }
        } else {
            // Flame floats anti-gravity with realistic organic buoyancy & turbulence
            float target_lean = std::clamp(-imu.gravity_x * 86.0f - imu.linear_ax * 55.0f, -84.0f, 84.0f);
            float flicker = std::sin(time_ * 11.3f) * 4.2f + std::cos(time_ * 19.7f) * 2.6f;
            float target_h = 1.0f + std::sin(time_ * 8.4f) * 0.045f;

            // Dual-mic wind/blow detection
            constexpr float kBlowThresh = 0.12f;
            if (mic_rms > kBlowThresh) {
                float gust = std::clamp((mic_rms - kBlowThresh) * 5.6f, 0.25f, 2.5f);
                float dir = (std::sin(time_ * 27.0f) >= 0.0f) ? 1.0f : -1.0f;
                target_lean += dir * 64.0f * gust;
                target_h = std::max(0.22f, 1.0f - 0.55f * gust);
                blow_accum_ += dt * (0.95f + gust);
                if (blow_accum_ >= 0.36f) {
                    Extinguish();
                }
            } else {
                blow_accum_ = std::max(0.0f, blow_accum_ - dt * 1.8f);
            }

            lean_spring_.Step(target_lean + flicker, dt, 15.0f, 0.52f);
            height_spring_.Step(target_h, dt, 12.0f, 0.72f);

            // Spawn rising glowing embers swaying anti-gravity
            ember_acc_ += dt;
            if (ember_acc_ >= 0.22f && embers_.size() < 14) {
                ember_acc_ = 0.0f;
                float hx = 240.0f + lean_spring_.pos * 0.65f + RandRange(-8.0f, 8.0f);
                float hy = 286.0f - 95.0f * height_spring_.pos;
                embers_.push_back({hx, hy, -imu.gravity_x * 38.0f + RandRange(-14.0f, 14.0f),
                                   RandRange(-92.0f, -48.0f), RandRange(0.75f, 1.45f),
                                   RandRange(0.0f, 6.28f)});
            }
        }

        // Update embers
        for (auto& e : embers_) {
            e.x += (e.vx + std::sin(time_ * 5.0f + e.phase) * 16.0f - imu.gravity_x * 26.0f) * dt;
            e.y += e.vy * dt;
            e.life -= dt;
        }
        embers_.erase(std::remove_if(embers_.begin(), embers_.end(),
                                     [](const Ember& e) { return e.life <= 0.0f || e.y < 10.0f; }),
                      embers_.end());

        // Update graceful S-curve smoke wisps after blow-out
        if (!lit_ && smoke_emit_timer_ > 0.0f) {
            smoke_emit_timer_ -= dt;
            smoke_spawn_acc_ += dt;
            if (smoke_spawn_acc_ >= 0.055f && smoke_.size() < 48) {
                smoke_spawn_acc_ = 0.0f;
                smoke_.push_back({240.0f + RandRange(-2.5f, 2.5f), 286.0f,
                                  -imu.gravity_x * 24.0f + RandRange(-8.0f, 8.0f),
                                  RandRange(-72.0f, -46.0f), RandRange(6.5f, 11.0f), 1.0f,
                                  time_ * 3.0f});
            }
        }
        for (auto& s : smoke_) {
            s.x += (s.vx + std::sin(time_ * 3.2f + s.y * 0.032f + s.phase) * 26.0f) * dt;
            s.y += s.vy * dt;
            s.r += 16.0f * dt;
            s.life -= dt * 0.36f;
        }
        smoke_.erase(std::remove_if(smoke_.begin(), smoke_.end(),
                                    [](const Smoke& s) { return s.life <= 0.0f; }),
                     smoke_.end());

        // Update match-strike ignition sparks
        for (auto& ms : match_sparks_) {
            ms.x += ms.vx * dt;
            ms.y += ms.vy * dt;
            ms.vy += 260.0f * dt;
            ms.life -= dt;
        }
        match_sparks_.erase(std::remove_if(match_sparks_.begin(), match_sparks_.end(),
                                           [](const Spark& p) { return p.life <= 0.0f; }),
                            match_sparks_.end());
    }

    void onTouch(const TouchEvent& ev) override {
        if (!lit_) {
            // Swipe across wick like striking a match, or tap to relight!
            if (ev.type == TouchType::MOVE) {
                float dist_wick = std::hypot(ev.x - 240.0f, ev.y - 290.0f);
                float swipe_v = std::hypot(static_cast<float>(ev.dx), static_cast<float>(ev.dy));
                if (dist_wick < 95.0f && swipe_v > 6.0f) {
                    Relight(static_cast<float>(ev.x), static_cast<float>(ev.y));
                }
            } else if (ev.type == TouchType::TAP) {
                Relight(240.0f, 286.0f);
            }
        } else {
            if (ev.type == TouchType::TAP) {
                lean_spring_.vel += (ev.x < 240 ? 290.0f : -290.0f);
            } else if (ev.type == TouchType::MOVE) {
                lean_spring_.vel += std::clamp(static_cast<float>(ev.dx) * 18.0f, -260.0f, 260.0f);
            }
        }
    }

    void onRender(Canvas480& fb) override {
        fb.ClearBlack();
        float fh = std::clamp(height_spring_.pos, 0.15f, 1.35f);
        float lean = lean_spring_.pos;
        float flick = 0.94f + 0.06f * std::sin(time_ * 23.0f) + 0.04f * std::cos(time_ * 37.0f);

        // Layer 1: Warm ambient night-light glow (fast concentric scanline glow!)
        if (lit_) {
            fb.DrawGlowFast(240.0f + lean * 0.35f, 185.0f, 34.0f, 188.0f * fh * flick,
                            PackHexBe565(0xFB923C), static_cast<uint8_t>(fh * 118.0f));
        }

        // Layer 2: Luxury brushed-titanium & warm-amber illuminated candle vessel (WatchOS finish!)
        fb.FillRRectVGradSmooth(170.0f, 312.0f, 140.0f, 168.0f, 24.0f,
                                lit_ ? Rgb{74, 82, 100} : Rgb{46, 56, 72}, {18, 24, 36}, 255);
        fb.FillRRectVGradSmooth(178.0f, 320.0f, 124.0f, 152.0f, 18.0f,
                                lit_ ? Rgb{92, 98, 118} : Rgb{58, 70, 88}, {28, 36, 50}, 255);
        // Subtle vertical brushed metallic specular strip
        fb.FillRRectVGradSmooth(190.0f, 328.0f, 16.0f, 132.0f, 8.0f,
                                lit_ ? Rgb{165, 174, 194} : Rgb{98, 112, 134}, {48, 58, 74}, 175);
        // Recessed warm-glow wax collar & rim
        fb.FillRRectVGradSmooth(190.0f, 286.0f, 100.0f, 32.0f, 12.0f,
                                lit_ ? Rgb{255, 224, 168} : Rgb{82, 94, 112},
                                lit_ ? Rgb{148, 102, 68} : Rgb{46, 56, 72}, 255);
        fb.FillEllipseFast(240.0f, 290.0f, 40.0f, 8.5f,
                           lit_ ? PackHexBe565(0xFEF3C7) : PackHexBe565(0x1E293B),
                           lit_ ? 185 : 210);

        // Wick
        fb.DrawCapsuleFast(240.0f, 290.0f, 240.0f + lean * 0.04f, 272.0f, 3.2f,
                           PackHexBe565(0x1E293B), 255);

        // Layer 3: Bog's silky 4-color dynamic flame (60 FPS!)
        if (lit_) {
            auto draw_flame_layer = [&](float w, float h, float ln, uint16_t col) {
                if (h < 4.0f) return;
                constexpr int kSteps = 14;
                for (int i = 0; i < kSteps; ++i) {
                    float t = static_cast<float>(i) / static_cast<float>(kSteps);
                    float cy = 274.0f - t * h;
                    float cx = 240.0f + ln * (t * t) +
                               std::sin(time_ * 18.0f + t * 5.0f) * (5.5f * t);
                    float rad = w * std::sin(t * 3.14159f) * (1.0f - t * 0.42f);
                    if (rad > 1.5f) fb.FillCircleFast(cx, cy, rad, col, 255);
                }
            };
            float flame_h = 148.0f * fh * flick;
            draw_flame_layer(40.0f * fh, flame_h,          lean,         PackHexBe565(0xEA580C));
            draw_flame_layer(28.0f * fh, flame_h * 0.78f,  lean * 0.75f, PackHexBe565(0xFACC15));
            draw_flame_layer(15.0f * fh, flame_h * 0.46f,  lean * 0.45f, PackHexBe565(0xFEF9C3));
            fb.FillEllipseFast(240.0f, 270.0f, 11.0f * fh, 15.0f * fh, PackHexBe565(0x38BDF8), 255);

            for (const auto& e : embers_) {
                uint8_t a = static_cast<uint8_t>(std::clamp(e.life * 220.0f, 0.0f, 240.0f));
                fb.FillCircleFast(e.x, e.y, 3.2f, PackHexBe565(0xFEF08A), a);
            }
        } else {
            if (smoke_emit_timer_ > 0.0f) {
                uint8_t ea = static_cast<uint8_t>(std::min(255.0f, smoke_emit_timer_ * 95.0f));
                fb.FillCircleFast(240.0f, 272.0f, 5.5f, PackHexBe565(0xEA580C), ea);
            }
            for (const auto& s : smoke_) {
                uint8_t a = static_cast<uint8_t>(std::clamp(s.life * 92.0f, 0.0f, 108.0f));
                fb.FillCircleFast(s.x, s.y, s.r, PackHexBe565(0x94A3B8), a);
            }
        }

        for (const auto& ms : match_sparks_) {
            uint8_t a = static_cast<uint8_t>(std::clamp(ms.life * 440.0f, 0.0f, 255.0f));
            fb.FillCircleFast(ms.x, ms.y, 3.5f, PackHexBe565(0xFEF08A), a);
        }
    }

private:
    struct Smoke {
        float x, y, vx, vy, r, life, phase;
    };
    struct Ember {
        float x, y, vx, vy, life, phase;
    };
    struct Spark {
        float x, y, vx, vy, life;
    };

    void Relight(float sx, float sy) {
        lit_ = true;
        blow_accum_ = 0.0f;
        sleep_countdown_ = -1.0f;
        height_spring_.Snap(0.18f);
        height_spring_.vel = 4.2f;
        for (int i = 0; i < 16; ++i) {
            float a = RandRange(-kPi, 0.0f);
            float sp = RandRange(85.0f, 240.0f);
            match_sparks_.push_back({sx, sy, std::cos(a) * sp, std::sin(a) * sp - 40.0f,
                                     RandRange(0.28f, 0.58f)});
        }
        AudioSfxService::GetInstance().Play(SfxType::WIND_CHIME, 2);
    }

    void Extinguish() {
        lit_ = false;
        blow_accum_ = 0.0f;
        smoke_emit_timer_ = 3.6f;
        smoke_spawn_acc_ = 0.0f;
        sleep_countdown_ = 6.5f;  // Gentle fade-to-sleep if user lets it rest
        AudioSfxService::GetInstance().Play(SfxType::SAND_RUSTLE);
        if (ctx_.emit_ai_event) {
            ctx_.emit_ai_event("candle_blown_out",
                               "用户刚刚吹灭了床头的小烛火，请轻声温柔地说一句晚安。", false);
        }
    }

    ToyContext ctx_{};
    bool lit_ = true;
    float time_ = 0.0f;
    Spring1D lean_spring_;
    Spring1D height_spring_;
    float blow_accum_ = 0.0f;
    float smoke_emit_timer_ = 0.0f;
    float smoke_spawn_acc_ = 0.0f;
    float ember_acc_ = 0.0f;
    float sleep_countdown_ = -1.0f;
    std::vector<Smoke> smoke_;
    std::vector<Ember> embers_;
    std::vector<Spark> match_sparks_;
};

// ============================================================================
// 10. rain_window（雨滴玻璃窗）
// Misty night glass with glowing droplets sliding along gravity, merging, trails, finger wipe
// ============================================================================
class RainWindowToy : public ToyBase {
public:
    const char* id() const override { return "rain_window"; }
    const char* name() const override { return "雨滴玻璃"; }
    ToyCategory category() const override { return ToyCategory::CALM; }

    void onEnter(const ToyContext& ctx) override {
        ctx_ = ctx;
        drops_.clear();
        trails_.clear();
        for (int i = 0; i < 42; ++i) {
            SpawnDrop(RandRange(16, 464), RandRange(16, 464), RandRange(4.0f, 9.5f));
        }
    }

    void onUpdate(float dt, const ImuState& imu, float /*mic_rms*/) override {
        dt = std::clamp(dt, 0.004f, 0.033f);
        float gx = imu.gravity_x * imu.gravity_scale;
        float gy = imu.gravity_y * imu.gravity_scale;
        // Default gentle downward gravity when flat on desk
        float gmag = std::sqrt(gx * gx + gy * gy);
        if (gmag < 0.15f && imu.gravity_scale > 0.05f) {
            gy = 0.38f * imu.gravity_scale;
        }

        // Spawn fresh droplets gradually
        spawn_acc_ += dt;
        if (spawn_acc_ >= 0.16f && drops_.size() < 56) {
            spawn_acc_ = 0.0f;
            SpawnDrop(RandRange(16, 464), RandRange(16, 464), RandRange(3.8f, 7.2f));
            if (Rand01() < 0.35f) {
                AudioSfxService::GetInstance().PlayAmbient(SfxType::RAIN_DROP, 0.35f);
            }
        }

        // Move droplets (heavier drops slide faster, small drops cling by surface tension)
        for (auto& d : drops_) {
            float thresh = 4.6f;
            float slide = std::max(0.0f, d.r - thresh) * 28.0f;
            d.vx = d.vx * 0.88f + gx * slide * dt * 6.0f;
            d.vy = d.vy * 0.88f + gy * slide * dt * 6.0f;
            float ox = d.x, oy = d.y;
            d.x += d.vx * dt;
            d.y += d.vy * dt;

            float moved = std::fabs(d.x - ox) + std::fabs(d.y - oy);
            if (moved > 1.2f && trails_.size() < 160) {
                trails_.push_back({ox, oy, d.r * 0.55f, 145.0f});
            }
        }

        // Merge colliding droplets into bigger heavier ones
        for (size_t i = 0; i < drops_.size(); ++i) {
            if (!drops_[i].alive) continue;
            for (size_t j = i + 1; j < drops_.size(); ++j) {
                if (!drops_[j].alive) continue;
                float dx = drops_[i].x - drops_[j].x;
                float dy = drops_[i].y - drops_[j].y;
                float rr = drops_[i].r + drops_[j].r;
                if (dx * dx + dy * dy < rr * rr * 0.72f) {
                    float area = drops_[i].r * drops_[i].r + drops_[j].r * drops_[j].r;
                    drops_[i].r = std::min(16.5f, std::sqrt(area));
                    drops_[i].vx = (drops_[i].vx + drops_[j].vx) * 0.5f;
                    drops_[i].vy = (drops_[i].vy + drops_[j].vy) * 0.5f;
                    drops_[j].alive = false;
                }
            }
        }

        // Remove offscreen or merged drops
        drops_.erase(std::remove_if(drops_.begin(), drops_.end(), [](const Drop& d) {
                         return !d.alive || d.x < -20 || d.x > 500 || d.y < -20 || d.y > 500;
                     }),
                     drops_.end());

        // Fade water trails
        for (auto& tr : trails_) {
            tr.alpha -= 42.0f * dt;
        }
        trails_.erase(std::remove_if(trails_.begin(), trails_.end(),
                                     [](const Trail& t) { return t.alpha <= 3.0f; }),
                      trails_.end());
    }

    void onTouch(const TouchEvent& ev) override {
        if (ev.type == TouchType::DOWN || ev.type == TouchType::MOVE) {
            // Wipe droplets & trails under finger
            for (auto& d : drops_) {
                float dx = d.x - ev.x, dy = d.y - ev.y;
                if (dx * dx + dy * dy < 38.0f * 38.0f) {
                    d.alive = false;
                }
            }
            for (auto& t : trails_) {
                float dx = t.x - ev.x, dy = t.y - ev.y;
                if (dx * dx + dy * dy < 38.0f * 38.0f) {
                    t.alpha = 0.0f;
                }
            }
            if (ev.type == TouchType::MOVE) {
                AudioSfxService::GetInstance().PlayAmbient(SfxType::SAND_RUSTLE, 0.25f);
            }
        }
    }

    void onRender(Canvas480& fb) override {
        fb.ClearBlack();
        Rgb pri = UnpackRgb(ctx_.primary_rgb);
        Rgb sec = UnpackRgb(ctx_.secondary_rgb);
        Rgb mist = LerpRgb(pri, {140, 195, 240}, 0.55f);

        // Subtle night window pane crossbars
        fb.DrawLineAA(240, 12, 240, 468, 2.0f, ScaleRgb(mist, 0.14f), 140);
        fb.DrawLineAA(12, 240, 468, 240, 2.0f, ScaleRgb(mist, 0.14f), 140);

        // Water trails
        for (const auto& t : trails_) {
            fb.FillCircleAA(t.x, t.y, t.r, ScaleRgb(mist, 0.45f), static_cast<uint8_t>(t.alpha));
        }

        // Glowing translucent raindrops
        for (const auto& d : drops_) {
            Rgb col = (d.r > 9.0f) ? LerpRgb(mist, sec, 0.35f) : mist;
            fb.FillCircleAA(d.x, d.y, d.r, ScaleRgb(col, 0.42f), 205);
            fb.DrawCircleRingAA(d.x, d.y, d.r, 1.8f, LerpRgb(col, {255, 255, 255}, 0.35f), 210);
            fb.FillCircleAA(d.x - d.r * 0.28f, d.y - d.r * 0.28f, std::max(1.4f, d.r * 0.25f),
                            {255, 255, 255}, 215);
        }
    }

private:
    struct Drop {
        float x, y, vx, vy, r;
        bool alive;
    };
    struct Trail {
        float x, y, r, alpha;
    };

    void SpawnDrop(float x, float y, float r) {
        drops_.push_back({x, y, 0.0f, 0.0f, r, true});
    }

    ToyContext ctx_{};
    std::vector<Drop> drops_;
    std::vector<Trail> trails_;
    float spawn_acc_ = 0.0f;
};

std::unique_ptr<ToyBase> CreateBoxBreathingToy() { return std::make_unique<BoxBreathingToy>(); }
std::unique_ptr<ToyBase> CreateCandleToy() { return std::make_unique<CandleToy>(); }
std::unique_ptr<ToyBase> CreateRainWindowToy() { return std::make_unique<RainWindowToy>(); }

}  // namespace eggo
