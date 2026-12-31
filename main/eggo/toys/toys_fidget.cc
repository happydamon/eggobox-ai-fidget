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
// 5. bubble_wrap（无限泡泡纸）— Truly Infinite Honeycomb Staggered Bubbles!
// 38 compact tactile bubbles in organic staggered honeycomb layout; popped
// bubbles elastically re-inflate automatically after a few seconds (infinite!)
// ============================================================================
class BubbleWrapToy : public ToyBase {
public:
    const char* id() const override { return "bubble_wrap"; }
    const char* name() const override { return "无限泡泡纸"; }
    ToyCategory category() const override { return ToyCategory::FIDGET; }

    void onEnter(const ToyContext& ctx) override {
        ctx_ = ctx;
        pop_count_ = 0;
        InflateAll(false);
    }

    void onUpdate(float dt, const ImuState& imu, float /*mic_rms*/) override {
        dt = std::clamp(dt, 0.004f, 0.033f);
        if (shake_cd_ > 0.0f) shake_cd_ -= dt;

        // Shake to pop-inflate every popped bubble in a wave!
        if (imu.is_shaking && imu.shake_intensity > 0.32f && shake_cd_ <= 0.0f) {
            bool any_popped = false;
            for (const auto& b : bubbles_) {
                if (b.popped) {
                    any_popped = true;
                    break;
                }
            }
            if (any_popped) {
                shake_cd_ = 0.7f;
                for (auto& b : bubbles_) {
                    if (b.popped) {
                        b.popped = false;
                        b.scale = 0.16f;
                        b.scale_v = 8.5f;
                        b.ring_r = b.r * 0.6f;
                        b.ring_a = 150.0f;
                    }
                }
                AudioSfxService::GetInstance().Play(SfxType::SCORE_CHIME);
            }
        }

        for (auto& b : bubbles_) {
            if (!b.popped) {
                // Bouncy underdamped spring inflation so regrown bubbles pop back with life!
                float force = (1.0f - b.scale) * 210.0f - b.scale_v * 15.0f;
                b.scale_v += force * dt;
                b.scale = std::clamp(b.scale + b.scale_v * dt, 0.10f, 1.25f);
                if (b.ring_a > 2.0f) {
                    b.ring_r += 95.0f * dt;
                    b.ring_a = std::max(0.0f, b.ring_a - 340.0f * dt);
                }
            } else {
                b.ring_r += 165.0f * dt;
                b.ring_a = std::max(0.0f, b.ring_a - 520.0f * dt);
                // Truly infinite: each popped bubble organically re-inflates after 2.6..4.4s!
                b.regrow_t -= dt;
                if (b.regrow_t <= 0.0f) {
                    b.popped = false;
                    b.scale = 0.15f;
                    b.scale_v = 9.2f;
                    b.ring_r = b.r * 0.55f;
                    b.ring_a = 135.0f;
                }
            }
        }

        for (auto& p : sparks_) {
            p.x += p.vx * dt;
            p.y += p.vy * dt;
            p.vx *= 0.92f;
            p.vy *= 0.92f;
            p.life -= dt;
        }
        sparks_.erase(std::remove_if(sparks_.begin(), sparks_.end(),
                                     [](const Spark& s) { return s.life <= 0.0f; }),
                      sparks_.end());
    }

    void onTouch(const TouchEvent& ev) override {
        if (ev.type == TouchType::DOWN || ev.type == TouchType::MOVE) {
            TryPopAt(static_cast<float>(ev.x), static_cast<float>(ev.y));
        }
    }

    void onRender(Canvas480& fb) override {
        fb.ClearBlack();
        Rgb pri = UnpackRgb(ctx_.primary_rgb);
        Rgb sec = UnpackRgb(ctx_.secondary_rgb);
        uint16_t wht_be = PackHexBe565(0xFFFFFF);

        for (int i = 0; i < static_cast<int>(bubbles_.size()); ++i) {
            const auto& b = bubbles_[i];
            Rgb base = (b.tone == 0) ? pri : ((b.tone == 1) ? LerpRgb(pri, sec, 0.45f) : sec);
            uint16_t base_be = PackBe565(base.r, base.g, base.b);
            uint16_t body_be = PackBe565(base.r * 58 / 100, base.g * 58 / 100, base.b * 58 / 100);
            uint16_t rim_be = PackBe565(std::min(255, base.r + 75), std::min(255, base.g + 75),
                                        std::min(255, base.b + 75));

            if (!b.popped) {
                float r = b.r * b.scale;
                // Plump glossy WatchOS dome bubble (fast Retina-AA!)
                fb.FillCircleFast(b.x, b.y, r, body_be, 235);
                fb.FillCircleFast(b.x - r * 0.08f, b.y - r * 0.10f, r * 0.72f, base_be, 145);
                fb.DrawRingFast(b.x, b.y, r - 1.0f, 2.2f, rim_be, 235);
                // Crisp specular glass reflection crescent
                fb.FillEllipseRotFast(b.x - r * 0.30f, b.y - r * 0.32f, r * 0.32f, r * 0.17f,
                                      -0.55f, wht_be, 215);
                fb.FillCircleFast(b.x + r * 0.28f, b.y + r * 0.30f, r * 0.11f, wht_be, 110);
                if (b.ring_a > 4.0f) {
                    fb.DrawRingFast(b.x, b.y, b.ring_r, 2.0f, rim_be,
                                    static_cast<uint8_t>(b.ring_a));
                }
            } else {
                // Soft deflated translucent dimple waiting to re-inflate
                uint16_t dim_be = PackBe565(base.r / 5, base.g / 5, base.b / 5);
                fb.DrawRingFast(b.x, b.y, b.r * 0.72f, 1.5f, dim_be, 145);
                fb.DrawCapsuleFast(b.x - 6.0f, b.y - 4.0f, b.x + 5.0f, b.y + 4.0f, 1.0f, dim_be, 115);
                fb.DrawCapsuleFast(b.x + 5.0f, b.y - 4.0f, b.x - 5.0f, b.y + 4.0f, 1.0f, dim_be, 115);
                if (b.ring_a > 4.0f) {
                    fb.DrawRingFast(b.x, b.y, b.ring_r, 2.8f, wht_be,
                                    static_cast<uint8_t>(b.ring_a));
                }
            }
        }

        for (const auto& s : sparks_) {
            uint8_t a = static_cast<uint8_t>(std::clamp(s.life * 520.0f, 0.0f, 255.0f));
            fb.FillCircleFast(s.x, s.y, 2.6f, wht_be, a);
        }
    }

private:
    struct Bubble {
        float x, y, r;
        bool popped;
        float scale, scale_v;
        float ring_r, ring_a;
        float regrow_t;
        uint8_t tone;
    };
    struct Spark {
        float x, y, vx, vy, life;
    };

    void InflateAll(bool animated) {
        bubbles_.clear();
        bubbles_.reserve(39);
        // Organic honeycomb staggered packing (6 rows x 6-7 cols, compact R ~ 25px, gentle jitter!)
        constexpr float kDx = 64.0f;
        constexpr float kDy = 60.0f;
        constexpr float kStartY = 86.0f;
        for (int row = 0; row < 6; ++row) {
            bool odd = (row & 1) != 0;
            int cols = odd ? 6 : 7;
            float row_w = static_cast<float>(cols - 1) * kDx;
            float start_x = 240.0f - row_w * 0.5f;
            for (int col = 0; col < cols; ++col) {
                float jx = (static_cast<float>(esp_random() % 700) / 100.0f) - 3.5f;
                float jy = (static_cast<float>(esp_random() % 700) / 100.0f) - 3.5f;
                float bx = start_x + static_cast<float>(col) * kDx + jx;
                float by = kStartY + static_cast<float>(row) * kDy + jy;
                // Trim the 4 extreme corners so bubbles hug the rounded AMOLED bezel gracefully
                float dx_c = std::fabs(bx - 240.0f);
                float dy_c = std::fabs(by - 240.0f);
                if (dx_c > 168.0f && dy_c > 152.0f) continue;
                float r = 23.2f + (static_cast<float>(esp_random() % 340) / 100.0f);
                uint8_t tone = static_cast<uint8_t>((row * 3 + col) % 3);
                bubbles_.push_back({bx, by, r, false, animated ? 0.15f : 1.0f, 0.0f, r, 0.0f, 0.0f,
                                    tone});
            }
        }
    }

    void TryPopAt(float x, float y) {
        for (auto& b : bubbles_) {
            if (b.popped) continue;
            float dx = x - b.x, dy = y - b.y;
            float hit_r = b.r + 5.0f;
            if (dx * dx + dy * dy <= hit_r * hit_r) {
                b.popped = true;
                b.ring_r = b.r * 0.65f;
                b.ring_a = 235.0f;
                b.regrow_t = 2.6f + (static_cast<float>(esp_random() % 180) / 100.0f);
                pop_count_++;
                AudioSfxService::GetInstance().Play(SfxType::BUBBLE_POP);
                for (int k = 0; k < 5; ++k) {
                    float a = kTwoPi * static_cast<float>(k) / 5.0f + 0.35f;
                    sparks_.push_back({b.x, b.y, std::cos(a) * 145.0f, std::sin(a) * 145.0f, 0.32f});
                }
            }
        }
    }

    ToyContext ctx_{};
    std::vector<Bubble> bubbles_;
    std::vector<Spark> sparks_;
    float shake_cd_ = 0.0f;
    uint32_t pop_count_ = 0;
};

// ============================================================================
// 6. mech_key（机械大键）— Giant Sculpted Keycap + Friendly Top Switch Pill (6 Switches!)
// 青轴(Clicky) / 麻将轴(Thocky) / 红轴(Linear) / 茶轴(Tactile) / 圣熊猫(Poppy) / 静电容(Topre)
// ============================================================================
class MechKeyToy : public ToyBase {
public:
    const char* id() const override { return "mech_key"; }
    const char* name() const override { return "机械大键"; }
    ToyCategory category() const override { return ToyCategory::FIDGET; }

    void onEnter(const ToyContext& ctx) override {
        ctx_ = ctx;
        press_depth_ = 0.0f;
        pressed_ = false;
        ripples_.clear();
    }

    void onUpdate(float dt, const ImuState& /*imu*/, float /*mic_rms*/) override {
        dt = std::clamp(dt, 0.004f, 0.033f);
        float target = pressed_ ? 1.0f : 0.0f;
        float speed = pressed_ ? 52.0f : 44.0f;
        press_depth_ += (target - press_depth_) * std::min(1.0f, dt * speed);

        for (auto& r : ripples_) {
            r.r += 360.0f * dt;
            r.a -= 460.0f * dt;
        }
        ripples_.erase(std::remove_if(ripples_.begin(), ripples_.end(),
                                      [](const Ripple& r) { return r.a <= 2.0f; }),
                       ripples_.end());
    }

    void onTouch(const TouchEvent& ev) override {
        if (ev.type == TouchType::DOWN) {
            // Top generous single switch selector pill (y: 12..82): tap left = prev, right/mid = next
            if (ev.y >= 10 && ev.y <= 82 && ev.x >= 72 && ev.x <= 408) {
                int step = (ev.x < 180) ? -1 : 1;
                switch_idx_ = (switch_idx_ + step + kNumSwitches) % kNumSwitches;
                AudioSfxService::GetInstance().Play(kSwitches[switch_idx_].sfx, 0);
                return;
            }
            // Ultra-generous instant-trigger central keycap press zone!
            if (ev.x >= 32 && ev.x <= 448 && ev.y >= 84 && ev.y <= 442) {
                pressed_ = true;
                // Instant visual keycap punch on frame 0 (zero lerp sluggishness!)
                press_depth_ = 0.86f;
                count_++;
                if (ripples_.size() < 4) {
                    ripples_.push_back({142.0f, 235.0f});
                }
                AudioSfxService::GetInstance().Play(kSwitches[switch_idx_].sfx, 0);
            }
        } else if (ev.type == TouchType::UP && pressed_) {
            pressed_ = false;
            // Instant crisp upstroke bounce + realistic release sound!
            press_depth_ = std::min(press_depth_, 0.42f);
            AudioSfxService::GetInstance().Play(kSwitches[switch_idx_].sfx, 1);
        }
    }

    void onRender(Canvas480& fb) override {
        fb.ClearBlack();
        const auto& sw = kSwitches[switch_idx_];
        Rgb acc = UnpackRgb(sw.color_hex);
        uint16_t acc_be = PackHexBe565(sw.color_hex);

        // Sleek single Apple Watch switch-selector pill at top (clean, zero stray horizontal bars!)
        fb.FillRRectFast(86.0f, 22.0f, 308.0f, 48.0f, 24.0f, PackHexBe565(0x161E2E), 255);
        char pill_buf[48];
        std::snprintf(pill_buf, sizeof(pill_buf), "‹  %s · %s  ›", sw.label_zh, sw.feel_zh);
        fb.DrawUtf8Text(240, 46, pill_buf, LerpRgb(acc, {255, 255, 255}, 0.58f), 255, true);

        // Rebound glow ripples (fast Retina-AA!)
        for (const auto& r : ripples_) {
            fb.DrawRingFast(240.0f, 254.0f, r.r, 4.0f, acc_be, static_cast<uint8_t>(r.a));
        }

        // ZERO-OVERDRAW anodized outer switch housing frame
        Rgb sock_c = LerpRgb(ScaleRgb(acc, 0.36f), acc, press_depth_ * 0.55f);
        fb.DrawRoundedRectAA(89.0f, 103.0f, 302.0f, 302.0f, 46.0f, 7.0f, sock_c, 255);

        // Giant sculpted PBT keycap (264 x 252!) — silky smooth, ZERO horizontal stripe artifacts!
        float dy = press_depth_ * 20.0f;
        float shrink = press_depth_ * 5.0f;
        float kx = 108.0f + shrink;
        float ky = 110.0f + dy + shrink * 0.5f;
        float kw = 264.0f - shrink * 2.0f;
        float kh = 252.0f - shrink * 2.0f;

        // Subtle 3D lower keycap skirt (cleanly tucked behind rounded bottom corners)
        float skirt_h = std::max(0.0f, 16.0f - dy * 0.65f);
        if (skirt_h > 1.5f) {
            Rgb skirt_c = ScaleRgb(acc, 0.48f);
            fb.FillRRectFast(kx + 2.0f, ky + kh - 44.0f, kw - 4.0f, 44.0f + skirt_h, 38.0f,
                             PackBe565(skirt_c.r, skirt_c.g, skirt_c.b), 255);
        }

        // Single-pass main PBT keycap top surface + crisp concave dish outline (NO bright horizontal bar!)
        Rgb top_c = LerpRgb(ScaleRgb(acc, 0.28f), LerpRgb(acc, {255, 255, 255}, 0.22f),
                            0.18f + press_depth_ * 0.45f);
        fb.FillRRectFast(kx, ky, kw, kh, 38.0f, PackBe565(top_c.r, top_c.g, top_c.b), 255);
        fb.DrawRoundedRectAA(kx + 24.0f, ky + 20.0f, kw - 48.0f, kh - 44.0f, 24.0f, 2.2f,
                             LerpRgb(acc, {255, 255, 255}, 0.25f + press_depth_ * 0.35f), 195);

        Rgb leg_c = LerpRgb(acc, {255, 255, 255}, 0.80f + press_depth_ * 0.20f);
        fb.DrawUtf8Text(240, static_cast<int>(ky + kh * 0.40f), sw.legend, leg_c, 255, true);
        fb.DrawUtf8Text(240, static_cast<int>(ky + kh * 0.64f), sw.label_zh,
                        LerpRgb(acc, {255, 255, 255}, 0.68f), 240, true);

        // 6 subtle switch indicator dots + combo count at bottom
        for (int i = 0; i < kNumSwitches; ++i) {
            float dx = 240.0f + (i - 2.5f) * 16.0f;
            bool sel = (i == switch_idx_);
            fb.FillCircleFast(dx, 424.0f, sel ? 4.5f : 2.6f,
                              PackHexBe565(kSwitches[i].color_hex), sel ? 255 : 105);
        }
        char cnt_buf[32];
        std::snprintf(cnt_buf, sizeof(cnt_buf), "连击 %lu", static_cast<unsigned long>(count_));
        fb.DrawUtf8Text(240, 450, cnt_buf, LerpRgb(acc, {255, 255, 255}, 0.55f), 235, true);
    }

private:
    struct SwitchProfile {
        const char* label_zh;
        const char* legend;
        const char* feel_zh;
        uint32_t color_hex;
        SfxType sfx;
    };
    static constexpr int kNumSwitches = 6;
    static constexpr SwitchProfile kSwitches[kNumSwitches] = {
        {"青轴", "BLUE", "清脆强段落", 0x38BDF8, SfxType::KEY_CLICK_BLUE},
        {"麻将轴", "THOCK", "圆润石子音", 0xA78BFA, SfxType::KEY_THOCK_MAHJONG},
        {"红轴", "RED", "轻柔直上直下", 0xFB7185, SfxType::KEY_LINEAR_RED},
        {"茶轴", "BROWN", "温润微段落", 0xF59E0B, SfxType::KEY_TACTILE_BROWN},
        {"圣熊猫", "PANDA", "木质大段落", 0xFBBF24, SfxType::KEY_HOLY_PANDA},
        {"静电容", "TOPRE", "雨滴胶碗音", 0x34D399, SfxType::KEY_TOPRE},
    };
    struct Ripple {
        float r, a;
    };
    ToyContext ctx_{};
    int switch_idx_ = 0;
    bool pressed_ = false;
    float press_depth_ = 0.0f;
    uint32_t count_ = 0;
    std::vector<Ripple> ripples_;
};

// ============================================================================
// 7. ratchet_dial（棘轮旋钮）
// Precision glowing metallic ratchet ring, single-finger spin with angular inertia & ticks
// ============================================================================
class RatchetDialToy : public ToyBase {
public:
    const char* id() const override { return "ratchet_dial"; }
    const char* name() const override { return "棘轮旋钮"; }
    ToyCategory category() const override { return ToyCategory::FIDGET; }

    void onEnter(const ToyContext& ctx) override {
        ctx_ = ctx;
        angle_ = 0.0f;
        ang_vel_ = 0.0f;
        last_detent_ = 0;
        flash_ = 0.0f;
    }

    void onUpdate(float dt, const ImuState& /*imu*/, float /*mic_rms*/) override {
        dt = std::clamp(dt, 0.004f, 0.033f);
        if (!dragging_) {
            angle_ += ang_vel_ * dt;
            // Realistic ratchet detent damping + subtle snap toward nearest tooth when slow
            ang_vel_ *= std::pow(0.955f, dt * 60.0f);
            if (std::fabs(ang_vel_) < 0.06f) {
                float step = kTwoPi / kDetents;
                float nearest = std::round(angle_ / step) * step;
                angle_ += (nearest - angle_) * std::min(1.0f, dt * 12.0f);
                ang_vel_ *= 0.8f;
            }
        }

        int detent = static_cast<int>(std::floor(angle_ / (kTwoPi / kDetents)));
        if (detent != last_detent_) {
            last_detent_ = detent;
            flash_ = 1.0f;
            AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, detent);
        }
        flash_ = std::max(0.0f, flash_ - dt * 8.0f);
    }

    void onTouch(const TouchEvent& ev) override {
        float dx = static_cast<float>(ev.x) - 240.0f;
        float dy = static_cast<float>(ev.y) - 240.0f;
        float r = std::sqrt(dx * dx + dy * dy);
        if (ev.type == TouchType::DOWN && r > 40.0f) {
            dragging_ = true;
            prev_touch_ang_ = std::atan2(dy, dx);
            ang_vel_ = 0.0f;
        } else if (ev.type == TouchType::MOVE && dragging_ && r > 28.0f) {
            float cur = std::atan2(dy, dx);
            float da = cur - prev_touch_ang_;
            while (da > kPi) da -= kTwoPi;
            while (da < -kPi) da += kTwoPi;
            angle_ += da;
            ang_vel_ = ang_vel_ * 0.55f + (da / 0.02f) * 0.45f;
            prev_touch_ang_ = cur;
        } else if (ev.type == TouchType::UP) {
            dragging_ = false;
            ang_vel_ = std::clamp(ang_vel_, -24.0f, 24.0f);
        }
    }

    void onRender(Canvas480& fb) override {
        fb.ClearBlack();
        Rgb pri = UnpackRgb(ctx_.primary_rgb);
        Rgb sec = UnpackRgb(ctx_.secondary_rgb);

        // Outer metallic track ring
        fb.DrawCircleRingAA(240, 240, 198, 2.0f, ScaleRgb(pri, 0.35f), 170);

        // Fixed top pawl indicator triangle (flashes on every detent click)
        Rgb pawl_c = LerpRgb(sec, {255, 255, 255}, flash_ * 0.7f);
        fb.FillTriangleAA(240, 54, 228, 30, 252, 30, pawl_c, 255);
        if (flash_ > 0.05f) {
            fb.DrawGlowOrb(240, 52, 4.0f, 22.0f, {255, 255, 255}, pawl_c,
                           static_cast<uint8_t>(flash_ * 170.0f));
        }

        // Precision machined dial body
        fb.FillCircleAA(240, 240, 166, ScaleRgb(pri, 0.11f), 255);
        fb.DrawCircleRingAA(240, 240, 166, 3.2f, pri, 235);
        fb.DrawCircleRingAA(240, 240, 122, 1.8f, ScaleRgb(pri, 0.45f), 190);

        // 24 precision ticks around the rotor
        for (int i = 0; i < kDetents; ++i) {
            float a = angle_ + kTwoPi * static_cast<float>(i) / kDetents - kPi * 0.5f;
            bool major = (i % 6 == 0);
            float r0 = major ? 132.0f : 146.0f;
            float r1 = 162.0f;
            float ca = std::cos(a), sa = std::sin(a);
            Rgb tc = major ? LerpRgb(pri, {255, 255, 255}, 0.55f) : ScaleRgb(pri, 0.75f);
            fb.DrawLineAA(240.0f + ca * r0, 240.0f + sa * r0, 240.0f + ca * r1, 240.0f + sa * r1,
                          major ? 3.5f : 2.0f, tc, 235);
        }

        // Tactile finger dimple on the dial face
        float da = angle_ - kPi * 0.5f;
        float dx = 240.0f + std::cos(da) * 92.0f;
        float dy = 240.0f + std::sin(da) * 92.0f;
        fb.DrawGlowOrb(dx, dy, 16.0f, 34.0f, LerpRgb(pri, {255, 255, 255}, 0.4f), pri, 130);
        fb.DrawCircleRingAA(dx, dy, 17.0f, 2.2f, {255, 255, 255}, 210);

        // Center tick counter readout
        int norm_deg = static_cast<int>(std::fmod(angle_ * 180.0f / kPi, 360.0f));
        if (norm_deg < 0) norm_deg += 360;
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%03d", norm_deg);
        fb.DrawVectorText(240, 240, buf, 4.0f, LerpRgb(pri, {255, 255, 255}, 0.4f + flash_ * 0.4f),
                          245, true);
    }

private:
    static constexpr int kDetents = 24;
    ToyContext ctx_{};
    float angle_ = 0.0f;
    float ang_vel_ = 0.0f;
    int last_detent_ = 0;
    bool dragging_ = false;
    float prev_touch_ang_ = 0.0f;
    float flash_ = 0.0f;
};

std::unique_ptr<ToyBase> CreateBubbleWrapToy() { return std::make_unique<BubbleWrapToy>(); }
std::unique_ptr<ToyBase> CreateMechKeyToy() { return std::make_unique<MechKeyToy>(); }
std::unique_ptr<ToyBase> CreateRatchetDialToy() { return std::make_unique<RatchetDialToy>(); }

}  // namespace eggo
