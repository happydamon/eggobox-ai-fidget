#include "eggo/audio_sfx.h"
#include "eggo/eggo_manager.h"
#include "eggo/gfx.h"
#include "eggo/settings_store.h"
#include "eggo/toy_base.h"

#include <esp_random.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

namespace eggo {

namespace {
constexpr float kPi = 3.14159265358979f;
constexpr float kTwoPi = 6.28318530717959f;
inline float Rand01() { return static_cast<float>(esp_random() & 0xFFFFu) / 65535.0f; }
inline float RandRange(float lo, float hi) { return lo + (hi - lo) * Rand01(); }
}  // namespace

// ============================================================================
// 23. control_center（控制中心）— Apple Watch Brightness, Volume & Quick Toggles!
// ============================================================================
class ControlCenterToy : public ToyBase {
public:
    const char* id() const override { return "control_center"; }
    const char* name() const override { return "控制中心"; }
    ToyCategory category() const override { return ToyCategory::UTILITY; }

    void onEnter(const ToyContext& ctx) override {
        ctx_ = ctx;
        drag_target_ = 0;
        bright_disp_ = static_cast<float>(SettingsStore::GetInstance().GetBrightness());
        vol_disp_ = static_cast<float>(SettingsStore::GetInstance().GetSfxVolume());
    }

    void onUpdate(float dt, const ImuState& /*imu*/, float /*mic_rms*/) override {
        dt = std::clamp(dt, 0.004f, 0.040f);
        float tb = static_cast<float>(SettingsStore::GetInstance().GetBrightness());
        float tv = static_cast<float>(SettingsStore::GetInstance().GetSfxVolume());
        bright_disp_ += (tb - bright_disp_) * std::min(1.0f, dt * 18.0f);
        vol_disp_ += (tv - vol_disp_) * std::min(1.0f, dt * 18.0f);
    }

    void onTouch(const TouchEvent& ev) override {
        // Vertical slider tracks: Brightness (x=42..222, y=68..282), Volume (x=258..438, y=68..282)
        auto apply_slider = [&](int target, int16_t y) {
            float frac = 1.0f - std::clamp((static_cast<float>(y) - 72.0f) / 206.0f, 0.0f, 1.0f);
            if (target == 1) {
                int pct = std::clamp(10 + static_cast<int>(frac * 90.0f + 0.5f), 10, 100);
                EggoManager::GetInstance().SetBrightness(pct, false);
            } else if (target == 2) {
                int vol = std::clamp(static_cast<int>(frac * 100.0f + 0.5f), 0, 100);
                SettingsStore::GetInstance().SetSfxVolume(vol);
            }
        };

        if (ev.type == TouchType::DOWN) {
            if (ev.y >= 64 && ev.y <= 290) {
                if (ev.x >= 34 && ev.x <= 230) {
                    drag_target_ = 1;
                    apply_slider(1, ev.y);
                    return;
                }
                if (ev.x >= 250 && ev.x <= 446) {
                    drag_target_ = 2;
                    apply_slider(2, ev.y);
                    return;
                }
            }
        } else if (ev.type == TouchType::MOVE && drag_target_ != 0) {
            apply_slider(drag_target_, ev.y);
            return;
        } else if (ev.type == TouchType::UP && drag_target_ != 0) {
            if (drag_target_ == 2) {
                AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, 1);
            }
            drag_target_ = 0;
            return;
        }

        if (ev.type == TouchType::TAP && ev.y >= 300) {
            auto& store = SettingsStore::GetInstance();
            auto& mgr = EggoManager::GetInstance();
            bool left = (ev.x < 240);
            bool top_row = (ev.y < 378);
            if (top_row && left) {
                bool next = !store.GetAutoRotate();
                store.SetAutoRotate(next);
                AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, next ? 2 : 0);
            } else if (top_row && !left) {
                mgr.OnPhysicalButtonLongPress();
            } else if (!top_row && left) {
                std::string cur = mgr.GetGravityPreset();
                std::string next = (cur == "earth") ? "moon" : ((cur == "moon") ? "zero_g" : "earth");
                mgr.SetGravityPreset(next);
                AudioSfxService::GetInstance().Play(SfxType::WATER_BUBBLE);
            } else {
                mgr.RequestSleep();
            }
        }
    }

    void onRender(Canvas480& fb) override {
        fb.ClearBlack();
        auto& store = SettingsStore::GetInstance();
        auto& mgr = EggoManager::GetInstance();
        uint16_t wht_be = PackHexBe565(0xFFFFFF);

        fb.DrawUtf8Text(240, 36, "控制中心", {226, 232, 240}, 235, true);

        // 1. Giant Apple Watch Vertical Sun Brightness Slider (Left: x=42..222, y=68..282)
        float b_frac = std::clamp((bright_disp_ - 10.0f) / 90.0f, 0.0f, 1.0f);
        DrawVerticalSlider(fb, 42.0f, 68.0f, 180.0f, 214.0f, b_frac, {253, 224, 71}, {245, 158, 11});
        // Dynamic glowing sun icon inside slider
        float scx = 132.0f, scy = 228.0f;
        uint16_t sun_col = (b_frac > 0.35f) ? PackHexBe565(0x0F172A) : PackHexBe565(0xFDE047);
        fb.FillCircleFast(scx, scy, 11.0f + b_frac * 3.0f, sun_col, 255);
        float ray_in = 16.0f + b_frac * 3.0f, ray_out = 21.0f + b_frac * 7.0f;
        for (int i = 0; i < 8; ++i) {
            float a = static_cast<float>(i) * (kPi * 0.25f);
            fb.DrawCapsuleFast(scx + std::cos(a) * ray_in, scy + std::sin(a) * ray_in,
                               scx + std::cos(a) * ray_out, scy + std::sin(a) * ray_out,
                               2.2f, sun_col, 245);
        }
        char bbuf[16];
        std::snprintf(bbuf, sizeof(bbuf), "%d%%", static_cast<int>(bright_disp_ + 0.5f));
        fb.DrawVectorText(132.0f, 104.0f, bbuf, 2.5f,
                          (b_frac > 0.78f) ? Rgb{12, 16, 24} : Rgb{255, 255, 255}, 250, true);

        // 2. Giant Apple Watch Vertical Volume Slider (Right: x=258..438, y=68..282)
        float v_frac = std::clamp(vol_disp_ / 100.0f, 0.0f, 1.0f);
        DrawVerticalSlider(fb, 258.0f, 68.0f, 180.0f, 214.0f, v_frac, {56, 189, 248}, {37, 99, 235});
        uint16_t spk_col = (v_frac > 0.35f) ? PackHexBe565(0x0F172A) : PackHexBe565(0x38BDF8);
        fb.FillRRectFast(332.0f, 220.0f, 12.0f, 18.0f, 3.0f, spk_col, 255);
        fb.FillTriangleFast(340.0f, 220.0f, 355.0f, 210.0f, 355.0f, 248.0f, spk_col);
        if (v_frac > 0.08f) {
            fb.DrawRingArcFast(357.0f, 229.0f, 10.0f, -0.75f, 0.75f, 3.0f, spk_col, 250);
        }
        if (v_frac > 0.48f) {
            fb.DrawRingArcFast(357.0f, 229.0f, 17.0f, -0.82f, 0.82f, 3.0f, spk_col, 245);
        }
        char vbuf[16];
        std::snprintf(vbuf, sizeof(vbuf), "%d%%", static_cast<int>(vol_disp_ + 0.5f));
        fb.DrawVectorText(348.0f, 104.0f, vbuf, 2.5f,
                          (v_frac > 0.78f) ? Rgb{12, 16, 24} : Rgb{255, 255, 255}, 250, true);

        // 3. 2x2 Glossy Quick Toggle Tiles (y=302..446)
        auto draw_tile = [&](float x, float y, const char* lbl, bool on, uint32_t hex) {
            Rgb acc = UnpackRgb(hex);
            if (on) {
                fb.FillRRectVGradSmooth(x, y, 192.0f, 66.0f, 24.0f,
                                        LerpRgb(acc, {255, 255, 255}, 0.20f), ScaleRgb(acc, 0.72f), 255);
            } else {
                fb.FillRRectVGradSmooth(x, y, 192.0f, 66.0f, 24.0f, {30, 38, 54}, {16, 21, 32}, 255);
            }
            fb.DrawUtf8Text(static_cast<int>(x + 96.0f), static_cast<int>(y + 33.0f), lbl,
                            on ? Rgb{8, 12, 20} : Rgb{226, 232, 240}, 255, true);
        };

        bool auto_rot = store.GetAutoRotate();
        bool linked = (store.GetRunMode() == RunMode::LINKED);
        std::string g_pre = mgr.GetGravityPreset();
        const char* g_lbl = (g_pre == "moon") ? "重力 · 月球"
                                              : ((g_pre == "zero_g") ? "重力 · 失重" : "重力 · 地球");

        draw_tile(42.0f, 302.0f, auto_rot ? "自动旋转 开" : "自动旋转 关", auto_rot, 0x34D399);
        draw_tile(246.0f, 302.0f, linked ? "小智联动 开" : "静默纯盘", linked, 0xA78BFA);
        draw_tile(42.0f, 380.0f, g_lbl, g_pre != "earth", 0x38BDF8);
        draw_tile(246.0f, 380.0f, "立即息屏", false, 0xFB7185);

        std::string ip = mgr.GetLanIp();
        if (!ip.empty()) {
            std::string ip_lbl = "Studio: " + ip;
            fb.DrawUtf8Text(240, 462, ip_lbl, {100, 116, 139}, 215, true);
        }
        (void)wht_be;
    }

private:
    static void DrawVerticalSlider(Canvas480& fb, float x, float y, float w, float h, float frac,
                                   Rgb top_c, Rgb bot_c) {
        fb.FillRRectFast(x - 1.5f, y - 1.5f, w + 3.0f, h + 3.0f, 33.5f, PackHexBe565(0x283447), 255);
        fb.FillRRectVGradSmooth(x, y, w, h, 32.0f, {22, 28, 42}, {10, 14, 22}, 255);
        float fill_h = std::max(38.0f, h * std::clamp(frac, 0.0f, 1.0f));
        float fy = y + (h - fill_h);
        fb.FillRRectVGradSmooth(x + 3.0f, fy + 3.0f, w - 6.0f, fill_h - 6.0f, 29.0f, top_c, bot_c,
                                255);
    }

    ToyContext ctx_{};
    int drag_target_ = 0;  // 0=none, 1=brightness, 2=volume
    float bright_disp_ = 85.0f;
    float vol_disp_ = 75.0f;
};

// ============================================================================
// 24. fluid_aurora（极光流体）— Real-Time 60x60 2D Touch + Gravity Plasma Fluid!
// Drag fingers to swirl iridescent neon aurora ribbons; tilt to pour glowing plasma;
// shake for an Aurora Supernova harmonic chord burst!
// ============================================================================
class FluidAuroraToy : public ToyBase {
public:
    const char* id() const override { return "fluid_aurora"; }
    const char* name() const override { return "极光流体"; }
    ToyCategory category() const override { return ToyCategory::CALM; }

    void onEnter(const ToyContext& ctx) override {
        ctx_ = ctx;
        const size_t n = kN * kN;
        vx_.assign(n, 0.0f);
        vy_.assign(n, 0.0f);
        vx2_.assign(n, 0.0f);
        vy2_.assign(n, 0.0f);
        r_.assign(n, 0.0f);
        g_.assign(n, 0.0f);
        b_.assign(n, 0.0f);
        r2_.assign(n, 0.0f);
        g2_.assign(n, 0.0f);
        b2_.assign(n, 0.0f);
        hue_ = 175.0f;
        shake_cd_ = 0.0f;
        // Initial welcoming swirling aurora bloom in center
        SpawnSupernova();
    }

    void onUpdate(float dt, const ImuState& imu, float /*mic_rms*/) override {
        dt = std::clamp(dt, 0.004f, 0.040f);
        time_ += dt;
        hue_ = std::fmod(hue_ + dt * 38.0f, 360.0f);
        if (shake_cd_ > 0.0f) shake_cd_ -= dt;

        if (imu.is_shaking && imu.shake_intensity > 0.34f && shake_cd_ <= 0.0f) {
            shake_cd_ = 0.85f;
            SpawnSupernova();
            AudioSfxService::GetInstance().Play(SfxType::AURORA_CHORD);
        }

        // Gentle autonomous ambient swirl ribbons so screen is always alive & hypnotic
        if (!touch_down_ && std::fmod(time_, 2.4f) < dt) {
            float a = time_ * 1.3f;
            float sx = 30.0f + std::cos(a) * 14.0f;
            float sy = 30.0f + std::sin(a * 1.4f) * 14.0f;
            InjectSplat(sx, sy, -std::sin(a) * 14.0f, std::cos(a) * 14.0f, hue_, 2.6f);
        }

        // Gravity tilt gently pours aurora plasma across the square screen!
        float gx = imu.gravity_x * 16.0f * imu.gravity_scale * dt;
        float gy = imu.gravity_y * 16.0f * imu.gravity_scale * dt;

        // Semi-Lagrangian advection + soft curl damping (60x60 = 3600 cells -> <2ms!)
        const float adv = dt * 2.1f;
        const float v_damp = std::pow(0.955f, dt * 60.0f);
        const float d_fade = std::pow(0.985f, dt * 60.0f);

        for (int y = 0; y < kN; ++y) {
            for (int x = 0; x < kN; ++x) {
                int idx = y * kN + x;
                float u = vx_[idx] + gx;
                float v = vy_[idx] + gy;
                float sx = std::clamp(static_cast<float>(x) - u * adv, 0.0f, static_cast<float>(kN - 1.001f));
                float sy = std::clamp(static_cast<float>(y) - v * adv, 0.0f, static_cast<float>(kN - 1.001f));
                int x0 = static_cast<int>(sx);
                int y0 = static_cast<int>(sy);
                int x1 = std::min(kN - 1, x0 + 1);
                int y1 = std::min(kN - 1, y0 + 1);
                float fx = sx - static_cast<float>(x0);
                float fy = sy - static_cast<float>(y0);
                float w00 = (1.0f - fx) * (1.0f - fy);
                float w10 = fx * (1.0f - fy);
                float w01 = (1.0f - fx) * fy;
                float w11 = fx * fy;

                int i00 = y0 * kN + x0, i10 = y0 * kN + x1;
                int i01 = y1 * kN + x0, i11 = y1 * kN + x1;

                vx2_[idx] = (vx_[i00] * w00 + vx_[i10] * w10 + vx_[i01] * w01 + vx_[i11] * w11 + gx) * v_damp;
                vy2_[idx] = (vy_[i00] * w00 + vy_[i10] * w10 + vy_[i01] * w01 + vy_[i11] * w11 + gy) * v_damp;
                r2_[idx] = (r_[i00] * w00 + r_[i10] * w10 + r_[i01] * w01 + r_[i11] * w11) * d_fade;
                g2_[idx] = (g_[i00] * w00 + g_[i10] * w10 + g_[i01] * w01 + g_[i11] * w11) * d_fade;
                b2_[idx] = (b_[i00] * w00 + b_[i10] * w10 + b_[i01] * w01 + b_[i11] * w11) * d_fade;
            }
        }
        vx_.swap(vx2_);
        vy_.swap(vy2_);
        r_.swap(r2_);
        g_.swap(g2_);
        b_.swap(b2_);

        // Soft reflective wall boundary
        for (int i = 0; i < kN; ++i) {
            vx_[i * kN] *= -0.4f;
            vx_[i * kN + (kN - 1)] *= -0.4f;
            vy_[i] *= -0.4f;
            vy_[(kN - 1) * kN + i] *= -0.4f;
        }
    }

    void onTouch(const TouchEvent& ev) override {
        float gx = static_cast<float>(ev.x) * (static_cast<float>(kN) / 480.0f);
        float gy = static_cast<float>(ev.y) * (static_cast<float>(kN) / 480.0f);
        if (ev.type == TouchType::DOWN) {
            touch_down_ = true;
            prev_x_ = gx;
            prev_y_ = gy;
            hue_ = std::fmod(hue_ + 36.0f, 360.0f);
            InjectSplat(gx, gy, RandRange(-10.0f, 10.0f), RandRange(-10.0f, 10.0f), hue_, 3.2f);
            AudioSfxService::GetInstance().Play(SfxType::WIND_CHIME, static_cast<int>(hue_ / 45.0f));
        } else if (ev.type == TouchType::MOVE && touch_down_) {
            float dvx = std::clamp((gx - prev_x_) * 26.0f, -45.0f, 45.0f);
            float dvy = std::clamp((gy - prev_y_) * 26.0f, -45.0f, 45.0f);
            InjectSplat(gx, gy, dvx, dvy, hue_, 2.8f);
            prev_x_ = gx;
            prev_y_ = gy;
        } else if (ev.type == TouchType::UP) {
            touch_down_ = false;
        }
    }

    void onRender(Canvas480& fb) override {
        uint16_t* dst = fb.Buffer();
        if (dst == nullptr) return;
        // Fast 2x2 sub-block bilinear upsample of 60x60 -> 480x480 (each grid cell = 8x8 -> 4x4 smooth!)
        for (int cy = 0; cy < kN; ++cy) {
            int cy1 = std::min(kN - 1, cy + 1);
            for (int cx = 0; cx < kN; ++cx) {
                int cx1 = std::min(kN - 1, cx + 1);
                int i00 = cy * kN + cx, i10 = cy * kN + cx1;
                int i01 = cy1 * kN + cx, i11 = cy1 * kN + cx1;

                auto pack_avg = [&](float r, float g, float b) -> uint16_t {
                    // Tone-map vibrant AMOLED glow on pure black!
                    int ir = std::clamp(static_cast<int>(r * 255.0f), 0, 255);
                    int ig = std::clamp(static_cast<int>(g * 255.0f), 0, 255);
                    int ib = std::clamp(static_cast<int>(b * 255.0f), 0, 255);
                    return PackBe565(static_cast<uint8_t>(ir), static_cast<uint8_t>(ig),
                                     static_cast<uint8_t>(ib));
                };

                uint16_t c00 = pack_avg(r_[i00], g_[i00], b_[i00]);
                uint16_t c10 = pack_avg(0.5f * (r_[i00] + r_[i10]), 0.5f * (g_[i00] + g_[i10]),
                                        0.5f * (b_[i00] + b_[i10]));
                uint16_t c01 = pack_avg(0.5f * (r_[i00] + r_[i01]), 0.5f * (g_[i00] + g_[i01]),
                                        0.5f * (b_[i00] + b_[i01]));
                uint16_t c11 = pack_avg(0.25f * (r_[i00] + r_[i10] + r_[i01] + r_[i11]),
                                        0.25f * (g_[i00] + g_[i10] + g_[i01] + g_[i11]),
                                        0.25f * (b_[i00] + b_[i10] + b_[i01] + b_[i11]));

                uint32_t p00 = (static_cast<uint32_t>(c00) << 16) | c00;
                uint32_t p10 = (static_cast<uint32_t>(c10) << 16) | c10;
                uint32_t p01 = (static_cast<uint32_t>(c01) << 16) | c01;
                uint32_t p11 = (static_cast<uint32_t>(c11) << 16) | c11;

                int py0 = cy * 8;
                int px0 = cx * 8;
                for (int dy = 0; dy < 4; ++dy) {
                    uint32_t* row = reinterpret_cast<uint32_t*>(dst + (py0 + dy) * 480 + px0);
                    row[0] = p00; row[1] = p00; row[2] = p10; row[3] = p10;
                }
                for (int dy = 4; dy < 8; ++dy) {
                    uint32_t* row = reinterpret_cast<uint32_t*>(dst + (py0 + dy) * 480 + px0);
                    row[0] = p01; row[1] = p01; row[2] = p11; row[3] = p11;
                }
            }
        }
    }

private:
    static constexpr int kN = 60;

    void InjectSplat(float cx, float cy, float fx, float fy, float hue_deg, float rad) {
        Rgb col = HsvToRgb(hue_deg, 0.88f, 1.0f);
        float cr = static_cast<float>(col.r) / 255.0f;
        float cg = static_cast<float>(col.g) / 255.0f;
        float cb = static_cast<float>(col.b) / 255.0f;
        int ir = static_cast<int>(std::ceil(rad * 1.5f));
        int x0 = std::max(0, static_cast<int>(cx) - ir);
        int x1 = std::min(kN - 1, static_cast<int>(cx) + ir);
        int y0 = std::max(0, static_cast<int>(cy) - ir);
        int y1 = std::min(kN - 1, static_cast<int>(cy) + ir);
        float inv_r2 = 1.0f / (rad * rad);
        for (int y = y0; y <= y1; ++y) {
            float dy = static_cast<float>(y) - cy;
            for (int x = x0; x <= x1; ++x) {
                float dx = static_cast<float>(x) - cx;
                float w = std::exp(-(dx * dx + dy * dy) * inv_r2);
                int idx = y * kN + x;
                vx_[idx] = std::clamp(vx_[idx] + fx * w, -55.0f, 55.0f);
                vy_[idx] = std::clamp(vy_[idx] + fy * w, -55.0f, 55.0f);
                r_[idx] = std::min(1.25f, r_[idx] + cr * w * 0.85f);
                g_[idx] = std::min(1.25f, g_[idx] + cg * w * 0.85f);
                b_[idx] = std::min(1.25f, b_[idx] + cb * w * 0.85f);
            }
        }
    }

    void SpawnSupernova() {
        for (int k = 0; k < 6; ++k) {
            float a = static_cast<float>(k) * (kTwoPi / 6.0f) + time_;
            InjectSplat(30.0f + std::cos(a) * 6.0f, 30.0f + std::sin(a) * 6.0f,
                        std::cos(a) * 32.0f, std::sin(a) * 32.0f,
                        std::fmod(hue_ + k * 52.0f, 360.0f), 4.2f);
        }
    }

    ToyContext ctx_{};
    std::vector<float> vx_, vy_, vx2_, vy2_, r_, g_, b_, r2_, g2_, b2_;
    float time_ = 0.0f;
    float hue_ = 175.0f;
    float shake_cd_ = 0.0f;
    bool touch_down_ = false;
    float prev_x_ = 30.0f, prev_y_ = 30.0f;
};

// ============================================================================
// 25. wooden_fish（电子木鱼）— Apple Watch Luxury Zen Temple Block + Auto-Tap!
// Sculpted glossy sandalwood fish, animated mallet strike, floating "功德 +1",
// persistent NVS merit counter, auto-tap meditation toggle, shake for bowl!
// ============================================================================
class WoodenFishToy : public ToyBase {
public:
    const char* id() const override { return "wooden_fish"; }
    const char* name() const override { return "电子木鱼"; }
    ToyCategory category() const override { return ToyCategory::CALM; }

    void onEnter(const ToyContext& ctx) override {
        ctx_ = ctx;
        auto_tap_ = false;
        auto_acc_ = 0.0f;
        mallet_t_ = 0.0f;
        reset_confirm_s_ = 0.0f;
        fish_scale_.Snap(1.0f);
        floats_.clear();
        ripples_.clear();
        shake_cd_ = 0.0f;
    }

    bool onMcpCommand(const std::string& cmd, const cJSON* params) override {
        if (cmd == "tap_fish") {
            int cnt = 1;
            if (cJSON_IsObject(params)) {
                auto* v = cJSON_GetObjectItem(params, "value");
                if (cJSON_IsNumber(v)) cnt = std::clamp(v->valueint, 1, 10);
            }
            StrikeFish(cnt, cnt >= 10);
            return true;
        }
        if (cmd == "reset_merit" || cmd == "reset") {
            DoResetMerit();
            return true;
        }
        return false;
    }

    void onUpdate(float dt, const ImuState& imu, float /*mic_rms*/) override {
        dt = std::clamp(dt, 0.004f, 0.040f);
        if (shake_cd_ > 0.0f) shake_cd_ -= dt;
        if (reset_confirm_s_ > 0.0f) reset_confirm_s_ = std::max(0.0f, reset_confirm_s_ - dt);
        if (mallet_t_ > 0.0f) mallet_t_ = std::max(0.0f, mallet_t_ - dt * 5.2f);
        fish_scale_.Step(1.0f, dt, 26.0f, 0.52f);

        if (auto_tap_) {
            auto_acc_ += dt;
            if (auto_acc_ >= 0.85f) {
                auto_acc_ = 0.0f;
                StrikeFish(1, false);
            }
        }

        // Shake triggers deep Singing Bowl golden blessing (+10 merit!)
        if (imu.is_shaking && imu.shake_intensity > 0.36f && shake_cd_ <= 0.0f) {
            shake_cd_ = 1.4f;
            StrikeFish(10, true);
        }

        for (auto& f : floats_) {
            f.y -= 72.0f * dt;
            f.life -= dt;
        }
        floats_.erase(std::remove_if(floats_.begin(), floats_.end(),
                                     [](const FloatMsg& f) { return f.life <= 0.0f; }),
                      floats_.end());

        for (auto& r : ripples_) {
            r.r += 205.0f * dt;
            r.a -= 290.0f * dt;
        }
        ripples_.erase(std::remove_if(ripples_.begin(), ripples_.end(),
                                      [](const Ripple& r) { return r.a <= 2.0f; }),
                       ripples_.end());
    }

    void onTouch(const TouchEvent& ev) override {
        if (ev.type == TouchType::LONG_PRESS && ev.y >= 400) {
            DoResetMerit();
            return;
        }
        if (ev.type != TouchType::DOWN) return;
        // Top auto-tap meditation toggle pill (y: 12..72)
        if (ev.y >= 12 && ev.y <= 72 && ev.x >= 120 && ev.x <= 360) {
            auto_tap_ = !auto_tap_;
            auto_acc_ = 0.65f;
            reset_confirm_s_ = 0.0f;
            AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, auto_tap_ ? 2 : 0);
            return;
        }
        // Bottom-right merit reset pill (two-step tap confirm within 3s prevents accidental wipe!)
        if (ev.y >= 406 && ev.y <= 466 && ev.x >= 312 && ev.x <= 426) {
            if (SettingsStore::GetInstance().GetMeritCount() == 0) {
                reset_confirm_s_ = 0.0f;
                AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, 0);
                return;
            }
            if (reset_confirm_s_ > 0.0f) {
                DoResetMerit();
            } else {
                reset_confirm_s_ = 3.0f;
                AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, 1);
            }
            return;
        }
        reset_confirm_s_ = 0.0f;
        StrikeFish(1, false);
    }

    void onRender(Canvas480& fb) override {
        fb.ClearBlack();
        uint16_t gold_be = PackHexBe565(0xFCD34D);
        uint16_t amber_be = PackHexBe565(0xD97706);

        // Top WatchOS Auto-Meditation pill
        if (auto_tap_) {
            fb.FillRRectVGradSmooth(136.0f, 20.0f, 208.0f, 44.0f, 22.0f, {253, 224, 71},
                                    {217, 119, 6}, 255);
            fb.DrawUtf8Text(240, 42, "自动敲击 · 开启", {12, 16, 24}, 255, true);
        } else {
            fb.FillRRectVGradSmooth(136.0f, 20.0f, 208.0f, 44.0f, 22.0f, {28, 34, 48},
                                    {14, 18, 28}, 255);
            fb.DrawUtf8Text(240, 42, "自动敲击 · 关闭", {226, 232, 240}, 240, true);
        }

        // Expanding golden zen sound rings
        for (const auto& r : ripples_) {
            fb.DrawRingFast(240.0f, 268.0f, r.r, 4.0f, gold_be, static_cast<uint8_t>(r.a));
        }

        // Soft warm sandalwood halo behind Zen Fish
        fb.DrawGlowFast(240.0f, 272.0f, 80.0f, 178.0f, amber_be,
                        static_cast<uint8_t>(55 + mallet_t_ * 95.0f));

        // Sculpted 3D Sandalwood Temple Wooden Fish (scales elastically on strike!)
        float sc = fish_scale_.pos;
        float cx = 240.0f, cy = 276.0f;
        float rx = 122.0f * sc, ry = 94.0f * sc;

        // Main carved wooden dome body (floating cleanly on pure AMOLED black — no bottom half-ring!)
        fb.FillEllipseFast(cx, cy, rx, ry, PackHexBe565(0x5C2D0C), 255);
        fb.FillEllipseFast(cx - 5.0f, cy - 8.0f, rx * 0.90f, ry * 0.86f, PackHexBe565(0x92400E), 255);
        fb.FillEllipseFast(cx - 12.0f, cy - 20.0f, rx * 0.68f, ry * 0.56f, PackHexBe565(0xB45309), 210);
        // Glossy top sandalwood lacquer sheen
        fb.FillEllipseRotFast(cx - 32.0f * sc, cy - 42.0f * sc, 42.0f * sc, 16.0f * sc, -0.35f,
                              PackHexBe565(0xFDE68A), 125);
        // Carved acoustic mouth slit + circular resonance cavity
        fb.DrawCapsuleFast(cx - rx * 0.78f, cy + 12.0f * sc, cx + rx * 0.35f, cy + 12.0f * sc,
                           10.0f * sc, PackHexBe565(0x1C0A02), 255);
        fb.FillCircleFast(cx + rx * 0.36f, cy + 12.0f * sc, 19.0f * sc, PackHexBe565(0x1C0A02), 255);
        fb.DrawRingFast(cx + rx * 0.36f, cy + 12.0f * sc, 19.0f * sc, 2.5f, gold_be, 140);
        // Decorative carved lotus eye curve
        fb.DrawRingArcFast(cx - 38.0f * sc, cy - 16.0f * sc, 22.0f * sc, 0.3f, kPi - 0.3f, 3.2f,
                           gold_be, 145);

        // Animated wooden striker mallet swinging in from upper-right!
        float swing = mallet_t_;  // 1.0 = hitting fish, 0.0 = resting poised above
        float ang = -0.35f - (1.0f - swing) * 0.42f;
        float pivot_x = 408.0f, pivot_y = 212.0f;
        float hx = pivot_x - std::cos(ang) * 142.0f;
        float hy = pivot_y + std::sin(ang) * 142.0f;
        fb.DrawCapsuleFast(pivot_x, pivot_y, hx, hy, 7.5f, PackHexBe565(0xB45309), 255);
        fb.FillCircleFast(hx, hy, 22.0f, PackHexBe565(0xF59E0B), 255);
        fb.FillCircleFast(hx - 5.0f, hy - 5.0f, 9.0f, PackHexBe565(0xFEF3C4), 215);

        // Floating golden blessing texts ("功德 +1" / "烦恼 -1" / "好运 +1")
        for (const auto& f : floats_) {
            uint8_t a = static_cast<uint8_t>(std::clamp(f.life * 260.0f, 0.0f, 255.0f));
            fb.DrawUtf8Text(static_cast<int>(f.x), static_cast<int>(f.y), f.text,
                            {254, 240, 138}, a, true);
        }

        // Persistent lifetime Merit counter + sleek Reset pill at bottom
        int total = SettingsStore::GetInstance().GetMeritCount();
        char mbuf[48];
        std::snprintf(mbuf, sizeof(mbuf), "功德累计 %d", total);
        fb.DrawUtf8Text(198, 436, mbuf, {253, 224, 71}, 235, true);

        if (reset_confirm_s_ > 0.0f) {
            fb.FillRRectVGradSmooth(318.0f, 417.0f, 96.0f, 36.0f, 18.0f, {244, 63, 94},
                                    {190, 18, 60}, 255);
            fb.DrawUtf8Text(366, 435, "确认清零", {255, 255, 255}, 255, true);
        } else {
            fb.FillRRectVGradSmooth(326.0f, 417.0f, 76.0f, 36.0f, 18.0f, {26, 32, 46},
                                    {14, 18, 28}, 255);
            fb.DrawRoundedRectAA(326.0f, 417.0f, 76.0f, 36.0f, 18.0f, 1.2f, {100, 116, 139}, 140);
            fb.DrawUtf8Text(364, 435, "清零", {203, 213, 225}, 225, true);
        }
    }

private:
    struct FloatMsg {
        float x, y, life;
        const char* text;
    };
    struct Ripple {
        float r, a;
    };

    void DoResetMerit() {
        SettingsStore::GetInstance().ResetMerit();
        reset_confirm_s_ = 0.0f;
        if (floats_.size() > 8) floats_.erase(floats_.begin());
        floats_.push_back({240.0f, 178.0f, 1.25f, "功德已清零"});
        ripples_.push_back({96.0f, 180.0f});
        AudioSfxService::GetInstance().Play(SfxType::WIND_CHIME, 0);
    }

    void StrikeFish(int delta, bool bowl) {
        SettingsStore::GetInstance().AddMerit(delta);
        mallet_t_ = 1.0f;
        fish_scale_.Snap(0.90f);
        ripples_.push_back({108.0f, bowl ? 250.0f : 205.0f});
        static constexpr const char* kPhrases[4] = {
            "功德 +1", "烦恼 -1", "好运 +1", "心境平和"
        };
        const char* txt = bowl ? "颂钵净化 · 功德 +10" : kPhrases[esp_random() % 4];
        if (floats_.size() > 8) floats_.erase(floats_.begin());
        floats_.push_back({240.0f + RandRange(-38.0f, 38.0f), 178.0f, 1.05f, txt});
        AudioSfxService::GetInstance().Play(bowl ? SfxType::SINGING_BOWL : SfxType::WOODEN_FISH,
                                            (esp_random() & 1u));
    }

    ToyContext ctx_{};
    bool auto_tap_ = false;
    float auto_acc_ = 0.0f;
    float mallet_t_ = 0.0f;
    float shake_cd_ = 0.0f;
    float reset_confirm_s_ = 0.0f;
    Spring1D fish_scale_;
    std::vector<FloatMsg> floats_;
    std::vector<Ripple> ripples_;
};

std::unique_ptr<ToyBase> CreateControlCenterToy() { return std::make_unique<ControlCenterToy>(); }
std::unique_ptr<ToyBase> CreateFluidAuroraToy() { return std::make_unique<FluidAuroraToy>(); }
std::unique_ptr<ToyBase> CreateWoodenFishToy() { return std::make_unique<WoodenFishToy>(); }

}  // namespace eggo
