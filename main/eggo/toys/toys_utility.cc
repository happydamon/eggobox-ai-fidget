#include "eggo/audio_sfx.h"
#include "eggo/gfx.h"
#include "eggo/settings_store.h"
#include "eggo/toy_base.h"

#include <esp_random.h>
#include <esp_timer.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace eggo {

namespace {
constexpr float kPi = 3.14159265358979f;
constexpr float kTwoPi = 6.28318530717959f;
inline float Rand01() { return static_cast<float>(esp_random() & 0xFFFFu) / 65535.0f; }
inline float RandRange(float lo, float hi) { return lo + (hi - lo) * Rand01(); }
}  // namespace

// ============================================================================
// 11. liquid_pomodoro（Apple Watch 液面蓝宝石番茄钟）— Luxury Edition
// 360-degree true-gravity rotated 32-column shallow-water fluid inside a
// circular sapphire glass chronometer dial + 4x4 Bayer-dithered optical depth
// & caustic shader (ZERO horizontal bands!) + SF-Rounded Watchface numerals
// ============================================================================
class LiquidPomodoroToy : public ToyBase {
public:
    const char* id() const override { return "liquid_pomodoro"; }
    const char* name() const override { return "液面番茄钟"; }
    ToyCategory category() const override { return ToyCategory::UTILITY; }

    void onEnter(const ToyContext& ctx) override {
        ctx_ = ctx;
        last_clock_us_ = esp_timer_get_time();
        SettingsStore::GetInstance().GetPomodoroPresets(presets_);
        if (!external_started_) {
            preset_idx_ = 2;
            total_sec_ = static_cast<float>(presets_[preset_idx_] * 60);
            remain_sec_ = total_sec_;
            running_ = true;
            finished_ = false;
            task_label_ = "专注时刻";
        }
        external_started_ = false;
        h_.fill(0.0f);
        v_.fill(0.0f);
        h_back_.fill(0.0f);
        v_back_.fill(0.0f);
        down_x_ = 0.0f;
        down_y_ = 1.0f;
        prev_down_x_ = 0.0f;
        last_orient_ = DeviceOrientation::FACE_UP;
        bubbles_.clear();
        for (int i = 0; i < kNumBubbles; ++i) {
            bubbles_.push_back({RandRange(-130.0f, 130.0f), RandRange(20.0f, 165.0f),
                                RandRange(2.8f, 6.4f), RandRange(28.0f, 68.0f),
                                RandRange(0.0f, kTwoPi)});
        }
        SplashColumn(kCols / 2, 210.0f);
    }

    bool onMcpCommand(const std::string& cmd, const cJSON* params) override {
        if (cmd == "toggle_pause") {
            if (!finished_) {
                running_ = !running_;
                last_clock_us_ = esp_timer_get_time();
                AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, running_ ? 2 : 0);
            }
            return true;
        }
        if (cmd == "reset") {
            remain_sec_ = total_sec_;
            running_ = true;
            finished_ = false;
            last_clock_us_ = esp_timer_get_time();
            SplashColumn(kCols / 2, 210.0f);
            AudioSfxService::GetInstance().Play(SfxType::WATER_BUBBLE);
            return true;
        }
        if (cmd != "start_pomodoro" || !cJSON_IsObject(params)) return false;
        auto* mins = cJSON_GetObjectItem(params, "minutes");
        auto* lbl = cJSON_GetObjectItem(params, "label");
        if (cJSON_IsNumber(mins) && mins->valuedouble > 0.0) {
            float m = std::clamp(static_cast<float>(mins->valuedouble), 0.1f, 180.0f);
            total_sec_ = m * 60.0f;
            remain_sec_ = total_sec_;
            running_ = true;
            finished_ = false;
            external_started_ = true;
            if (cJSON_IsString(lbl) && lbl->valuestring[0] != '\0') {
                task_label_ = lbl->valuestring;
            } else {
                task_label_ = "专注倒计时";
            }
            SplashColumn(kCols / 2, 230.0f);
            AudioSfxService::GetInstance().Play(SfxType::WIND_CHIME, 1);
            return true;
        }
        return false;
    }

    void onUpdate(float dt, const ImuState& imu, float /*mic_rms*/) override {
        int64_t now_us = esp_timer_get_time();
        if (last_clock_us_ == 0) last_clock_us_ = now_us;
        float real_dt = std::clamp(static_cast<float>(now_us - last_clock_us_) * 1e-6f, 0.0f, 2.0f);
        last_clock_us_ = now_us;

        dt = std::clamp(dt, 0.004f, 0.030f);
        time_ += dt;

        SettingsStore::GetInstance().GetPomodoroPresets(presets_);

        // 90-degree physical rotation switches 5 / 15 / 25 min presets
        bool is_side = (imu.orientation == DeviceOrientation::RIGHT_90 ||
                        imu.orientation == DeviceOrientation::LEFT_270 ||
                        imu.orientation == DeviceOrientation::DOWN_180 ||
                        imu.orientation == DeviceOrientation::UP_0);
        if (is_side && imu.orientation != last_orient_ && orient_cd_ <= 0.0f) {
            bool changed_90 = (last_orient_ != DeviceOrientation::FACE_UP &&
                               last_orient_ != DeviceOrientation::FACE_DOWN);
            if (changed_90) {
                preset_idx_ = (preset_idx_ + 1) % 3;
                total_sec_ = static_cast<float>(presets_[preset_idx_] * 60);
                remain_sec_ = total_sec_;
                running_ = true;
                finished_ = false;
                orient_cd_ = 1.1f;
                SplashColumn(3, 280.0f);
                SplashColumn(kCols - 4, -280.0f);
                AudioSfxService::GetInstance().Play(SfxType::WATER_BUBBLE);
                if (ctx_.show_toast) {
                    char buf[32];
                    std::snprintf(buf, sizeof(buf), "番茄钟 %d 分钟", presets_[preset_idx_]);
                    ctx_.show_toast(buf);
                }
            }
            last_orient_ = imu.orientation;
        }
        if (orient_cd_ > 0.0f) orient_cd_ -= dt;

        // Exact hardware-clock countdown progression (ZERO FPS drift!)
        if (running_ && !finished_) {
            remain_sec_ -= real_dt;
            if (remain_sec_ <= 0.0f) {
                remain_sec_ = 0.0f;
                running_ = false;
                finished_ = true;
                finish_pulse_ = 0.0f;
                SplashColumn(kCols / 2, 260.0f);
                AudioSfxService::GetInstance().Play(SfxType::SINGING_BOWL);
                if (ctx_.emit_ai_event) {
                    std::string msg = "用户的番茄钟「" + task_label_ +
                                      "」已经计时结束，请轻声提醒休息一下，并温柔询问要不要切到方框呼吸放松一下。";
                    ctx_.emit_ai_event("pomodoro_done", msg, false);
                }
            }
        }
        if (finished_) finish_pulse_ += dt;

        // True 360-degree gravity horizon vector — responds smoothly from the VERY FIRST degree!
        float g2d = std::hypot(imu.raw_gx, imu.raw_gy);
        float tgt_dx = 0.0f;
        float tgt_dy = 1.0f;
        if (imu.gravity_scale > 0.05f) {
            if (g2d > 0.24f) {
                // Full 360° true gravity orientation when held upright / rotated / upside down
                tgt_dx = imu.raw_gx / g2d;
                tgt_dy = imu.raw_gy / g2d;
            } else {
                // Smooth proportional tilt when nearly flat on desk (zero dead-band!)
                float tilt_angle = std::clamp(imu.gravity_x * 1.15f, -1.25f, 1.25f);
                tgt_dx = std::sin(tilt_angle);
                tgt_dy = std::cos(tilt_angle);
            }
        }

        // Snappy critically-damped tracking of liquid horizon
        float k_track = std::min(1.0f, dt * 16.0f);
        down_x_ += (tgt_dx - down_x_) * k_track;
        down_y_ += (tgt_dy - down_y_) * k_track;
        float dn = std::hypot(down_x_, down_y_);
        if (dn > 1e-3f) {
            down_x_ /= dn;
            down_y_ /= dn;
        }

        // Surface tangent vector (perpendicular to down vector)
        float tang_x = down_y_;
        float tang_y = -down_x_;

        // Excite 32-column shallow-water wave from lateral acceleration & angular tilt change
        float tang_acc = imu.linear_ax * tang_x + imu.linear_ay * tang_y;
        float rot_slosh = (down_x_ - prev_down_x_) / std::max(0.005f, dt);
        prev_down_x_ = down_x_;
        float slosh = tang_acc * 420.0f + rot_slosh * 135.0f;
        if (std::fabs(slosh) > 6.0f) {
            float imp = std::clamp(slosh, -420.0f, 420.0f) * dt * 11.0f;
            v_[1] += imp;
            v_[2] += imp * 0.72f;
            v_[3] += imp * 0.35f;
            v_[kCols - 2] -= imp;
            v_[kCols - 3] -= imp * 0.72f;
            v_[kCols - 4] -= imp * 0.35f;
            v_back_[2] += imp * 0.65f;
            v_back_[kCols - 3] -= imp * 0.65f;
        }
        if (imu.is_shaking && imu.shake_intensity > 0.22f) {
            int idx = static_cast<int>(esp_random() % (kCols - 2)) + 1;
            v_[idx] += RandRange(-290.0f, 290.0f) * imu.shake_intensity;
            v_back_[kCols - 1 - idx] += RandRange(-230.0f, 230.0f) * imu.shake_intensity;
        }
        if (running_) {
            v_[6] += std::sin(time_ * 2.6f) * 22.0f * dt;
            v_[kCols - 7] += std::cos(time_ * 2.2f) * 22.0f * dt;
            v_back_[9] += std::cos(time_ * 1.9f) * 18.0f * dt;
        }

        StepWaveArray(h_, v_, dt, 56.0f, 1.85f, 250.0f);
        StepWaveArray(h_back_, v_back_, dt, 42.0f, 1.65f, 195.0f);

        // Update bubbles in liquid-local (u along surface, v along gravity) coordinates!
        float fill_frac = finished_ ? 0.14f
                                    : std::clamp(remain_sec_ / std::max(1.0f, total_sec_), 0.10f, 0.88f);
        float surf_v = kVesselR * (1.0f - 2.0f * fill_frac);  // +R (empty) .. -R (full)
        float speed_mul = running_ ? 1.0f : 0.30f;
        for (auto& b : bubbles_) {
            b.v -= b.vy * dt * speed_mul;  // Rise strictly opposite to gravity!
            b.u += std::sin(time_ * 2.8f + b.phase) * 12.0f * dt * speed_mul;
            float max_u = std::sqrt(std::max(100.0f, kVesselR * kVesselR - b.v * b.v)) - 10.0f;
            b.u = std::clamp(b.u, -max_u, max_u);
            if (b.v < surf_v + 6.0f) {
                b.v = RandRange(std::max(surf_v + 24.0f, 40.0f), kVesselR - 14.0f);
                float mu = std::sqrt(std::max(100.0f, kVesselR * kVesselR - b.v * b.v)) - 14.0f;
                b.u = RandRange(-mu, mu);
                b.r = RandRange(2.8f, 6.4f);
            }
        }
    }

    void onTouch(const TouchEvent& ev) override {
        if (ev.type == TouchType::LONG_PRESS) {
            remain_sec_ = total_sec_;
            running_ = false;
            finished_ = false;
            SplashColumn(kCols / 2, 240.0f);
            AudioSfxService::GetInstance().Play(SfxType::WATER_BUBBLE);
            if (ctx_.show_toast) ctx_.show_toast("番茄钟已重置");
        } else if (ev.type == TouchType::TAP) {
            // Tap bottom preset pills (5M / 15M / 25M) inside lower bezel
            if (ev.y >= 332 && ev.y <= 388) {
                for (int i = 0; i < 3; ++i) {
                    float px = 172.0f + i * 68.0f;
                    if (std::fabs(ev.x - px) < 30.0f) {
                        preset_idx_ = i;
                        total_sec_ = static_cast<float>(presets_[preset_idx_] * 60);
                        remain_sec_ = total_sec_;
                        running_ = true;
                        finished_ = false;
                        SplashColumn(kCols / 2, 220.0f);
                        AudioSfxService::GetInstance().Play(SfxType::WATER_BUBBLE);
                        return;
                    }
                }
            }
            if (finished_) {
                remain_sec_ = total_sec_;
                running_ = true;
                finished_ = false;
                SplashColumn(kCols / 2, 210.0f);
                AudioSfxService::GetInstance().Play(SfxType::WIND_CHIME, 0);
            } else {
                running_ = !running_;
                SplashColumn(kCols / 2, 165.0f);
                AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, running_ ? 1 : 0);
            }
        } else if (ev.type == TouchType::MOVE) {
            float rx = static_cast<float>(ev.x) - 240.0f;
            float ry = static_cast<float>(ev.y) - 240.0f;
            float u = rx * down_y_ - ry * down_x_;
            int col = std::clamp(static_cast<int>((u + kVesselR) / (2.0f * kVesselR) * kCols), 1,
                                 kCols - 2);
            v_[col] += std::clamp((ev.dx * down_x_ + ev.dy * down_y_) * 12.0f, -140.0f, 140.0f);
        }
    }

    void onRender(Canvas480& fb) override {
        fb.ClearBlack();
        Rgb pri = UnpackRgb(ctx_.primary_rgb);
        Rgb sec = UnpackRgb(ctx_.secondary_rgb);

        float fill_frac = finished_ ? 0.14f
                                    : std::clamp(remain_sec_ / std::max(1.0f, total_sec_), 0.12f, 0.86f);
        float pulse = finished_ ? (0.35f + 0.35f * std::sin(finish_pulse_ * 5.2f)) : 0.0f;
        float base_v = kVesselR * (1.0f - 2.0f * fill_frac);

        // Precompute smooth wave LUTs ONCE per frame
        for (int i = 0; i < kWaveLutSize; ++i) {
            float u_norm = static_cast<float>(i) / static_cast<float>(kWaveLutSize - 1);
            float f = u_norm * static_cast<float>(kCols - 1);
            int c0 = static_cast<int>(f);
            int c1 = std::min(kCols - 1, c0 + 1);
            float t = f - static_cast<float>(c0);
            float st = t * t * (3.0f - 2.0f * t);
            wave_lut_[i] = h_[c0] + (h_[c1] - h_[c0]) * st;
            back_wave_lut_[i] = h_back_[c0] + (h_back_[c1] - h_back_[c0]) * st;
        }

        // Deep midnight sapphire circular vessel interior
        fb.FillCircleFast(240.0f, 240.0f, kVesselR, PackHexBe565(0x070C16), 255);

        // Build silky 28-point fluid surface polygons (eliminates polygonal kinks completely!)
        float tang_x = down_y_;
        float tang_y = -down_x_;
        constexpr int kPts = 28;
        float bx_poly[kPts + 2], by_poly[kPts + 2];
        float fx_poly[kPts + 2], fy_poly[kPts + 2];
        float span_u = kVesselR + 18.0f;

        for (int i = 0; i < kPts; ++i) {
            float frac = static_cast<float>(i) / static_cast<float>(kPts - 1);
            float u = -span_u + frac * 2.0f * span_u;
            int ui = std::clamp(static_cast<int>(u + kVesselR + 2.0f), 0, kWaveLutSize - 1);
            // Blend subtle continuous sine swell into spring height so crest is organically curved
            float swell = std::sin(frac * 9.42f + time_ * 2.6f) * 2.2f;
            float vb = base_v - 11.0f + back_wave_lut_[ui] - swell * 0.7f;
            float vf = base_v + wave_lut_[ui] + swell;
            bx_poly[i] = 240.0f + u * tang_x + vb * down_x_;
            by_poly[i] = 240.0f + u * tang_y + vb * down_y_;
            fx_poly[i] = 240.0f + u * tang_x + vf * down_x_;
            fy_poly[i] = 240.0f + u * tang_y + vf * down_y_;
        }
        float deep_v = kVesselR + 50.0f;
        bx_poly[kPts]     = 240.0f + span_u * tang_x + deep_v * down_x_;
        by_poly[kPts]     = 240.0f + span_u * tang_y + deep_v * down_y_;
        bx_poly[kPts + 1] = 240.0f - span_u * tang_x + deep_v * down_x_;
        by_poly[kPts + 1] = 240.0f - span_u * tang_y + deep_v * down_y_;
        fx_poly[kPts]     = bx_poly[kPts];
        fy_poly[kPts]     = by_poly[kPts];
        fx_poly[kPts + 1] = bx_poly[kPts + 1];
        fy_poly[kPts + 1] = by_poly[kPts + 1];

        // Precompute circle chord bounds ONCE (zero per-row sqrtf inside both wave passes!)
        static bool kChordReady = false;
        static int16_t kChordHalf[480];
        if (!kChordReady) {
            float r2 = kVesselR * kVesselR;
            for (int py = 0; py < 480; ++py) {
                float dy = (py + 0.5f) - 240.0f;
                float rem = r2 - dy * dy;
                kChordHalf[py] = (rem > 0.0f) ? static_cast<int16_t>(std::sqrt(rem)) : -1;
            }
            kChordReady = true;
        }

        // Ultra-fast pre-inverted-slope circle-clipped scanline liquid filler (up to 32 vertices!)
        auto fill_liquid_in_circle = [&](const float* xs, const float* ys, int n,
                                         Rgb top_c, Rgb bot_c) {
            float slope[32];
            float p_miny = 480.0f, p_maxy = 0.0f;
            int j = n - 1;
            for (int i = 0; i < n; ++i) {
                if (ys[i] < p_miny) p_miny = ys[i];
                if (ys[i] > p_maxy) p_maxy = ys[i];
                float dy = ys[j] - ys[i];
                slope[i] = (std::fabs(dy) > 1e-4f) ? ((xs[j] - xs[i]) / dy) : 0.0f;
                j = i;
            }
            int y0 = std::max(static_cast<int>(240.0f - kVesselR), static_cast<int>(std::floor(p_miny)));
            int y1 = std::min(static_cast<int>(240.0f + kVesselR), static_cast<int>(std::ceil(p_maxy)));
            constexpr float inv_diam = 1.0f / (2.0f * kVesselR);
            constexpr float top_y_ref = 240.0f - kVesselR;
            float nodes[32];
            for (int py = y0; py <= y1; ++py) {
                int16_t dx_c = kChordHalf[py];
                if (dx_c < 0) continue;
                int cmin = 240 - dx_c;
                int cmax = 240 + dx_c;

                float fy = py + 0.5f;
                int cnt = 0;
                j = n - 1;
                for (int i = 0; i < n; ++i) {
                    if ((ys[i] < fy && ys[j] >= fy) || (ys[j] < fy && ys[i] >= fy)) {
                        nodes[cnt++] = xs[i] + (fy - ys[i]) * slope[i];
                    }
                    j = i;
                }
                if (cnt < 2) continue;
                if (cnt == 2) {
                    if (nodes[0] > nodes[1]) std::swap(nodes[0], nodes[1]);
                } else {
                    for (int i = 1; i < cnt; ++i) {
                        float key = nodes[i];
                        int k = i - 1;
                        while (k >= 0 && nodes[k] > key) { nodes[k + 1] = nodes[k]; --k; }
                        nodes[k + 1] = key;
                    }
                }

                float vt = std::clamp((static_cast<float>(py) - top_y_ref) * inv_diam, 0.0f, 1.0f);
                Rgb rc = LerpRgb(top_c, bot_c, vt);
                uint16_t col = PackBe565(rc.r, rc.g, rc.b);

                for (int i = 0; i + 1 < cnt; i += 2) {
                    float fl = std::max(static_cast<float>(cmin), nodes[i]);
                    float fr = std::min(static_cast<float>(cmax), nodes[i + 1]);
                    if (fl < fr) fb.FillHLineSpanAA(fl, fr, py, col, 255);
                }
            }
        };

        // Layer 1: Deeper jewel-toned back wave — SOLID 32-bit FillHLine (ZERO PSRAM reads!)
        Rgb back_top = ScaleRgb(LerpRgb(pri, sec, 0.55f), 0.42f + pulse * 0.18f);
        Rgb back_bot = ScaleRgb(sec, 0.18f);
        fill_liquid_in_circle(bx_poly, by_poly, kPts + 2, back_top, back_bot);

        // Layer 2: Vibrant luminous front liquid body — SOLID 32-bit FillHLine (ZERO PSRAM reads!)
        Rgb front_top = LerpRgb(pri, {255, 255, 255}, 0.16f + pulse * 0.22f);
        Rgb front_bot = ScaleRgb(LerpRgb(pri, sec, 0.25f), 0.34f + pulse * 0.12f);
        fill_liquid_in_circle(fx_poly, fy_poly, kPts + 2, front_top, front_bot);

        // Layer 3: Gleaming luminous surface meniscus ribbon along front wave crest!
        uint16_t crest_be = PackBe565(
            static_cast<uint8_t>(std::min(255, pri.r + 115)),
            static_cast<uint8_t>(std::min(255, pri.g + 115)),
            static_cast<uint8_t>(std::min(255, pri.b + 115)));
        for (int i = 0; i < kPts - 1; ++i) {
            float mx = 0.5f * (fx_poly[i] + fx_poly[i + 1]) - 240.0f;
            float my = 0.5f * (fy_poly[i] + fy_poly[i + 1]) - 240.0f;
            if (mx * mx + my * my < (kVesselR - 3.0f) * (kVesselR - 3.0f)) {
                fb.DrawCapsuleFast(fx_poly[i], fy_poly[i], fx_poly[i + 1], fy_poly[i + 1], 2.6f,
                                   crest_be, 255);
            }
        }

        // Layer 4: Crisp glossy rising bubbles inside the liquid (solid fast circles!)
        uint16_t wht_be = PackHexBe565(0xFFFFFF);
        for (const auto& b : bubbles_) {
            int ui = std::clamp(static_cast<int>(b.u + kVesselR + 2.0f), 0, kWaveLutSize - 1);
            if (b.v > base_v + wave_lut_[ui] + 7.0f) {
                float sx = 240.0f + b.u * tang_x + b.v * down_x_;
                float sy = 240.0f + b.u * tang_y + b.v * down_y_;
                fb.DrawRingFast(sx, sy, b.r, 1.8f, wht_be, 185);
                fb.FillCircleFast(sx - b.r * 0.32f, sy - b.r * 0.32f, b.r * 0.30f, wht_be, 255);
            }
        }

        // Layer 5: Brushed-titanium sapphire glass vessel rim + 12 WatchOS hour index dots!
        fb.DrawRingFast(240.0f, 240.0f, kVesselR + 1.5f, 3.8f, PackHexBe565(0x334155), 255);
        fb.DrawRingArcFast(240.0f, 240.0f, kVesselR - 8.5f, -2.52f, -1.62f, 3.6f, wht_be, 95);
        for (int m = 0; m < 12; ++m) {
            float a = static_cast<float>(m) * (kTwoPi / 12.0f) - kPi * 0.5f;
            bool major = (m % 3 == 0);
            float rm = kVesselR + 11.0f;
            fb.FillCircleFast(240.0f + std::cos(a) * rm, 240.0f + std::sin(a) * rm,
                              major ? 2.6f : 1.6f,
                              major ? PackHexBe565(0xCBD5E1) : PackHexBe565(0x475569), 240);
        }

        // Layer 6: Apple Watch Chronograph Outer Progress Ring
        float prog = std::clamp(remain_sec_ / std::max(1.0f, total_sec_), 0.0f, 1.0f);
        uint16_t pri_be = PackBe565(pri.r, pri.g, pri.b);
        fb.DrawRingFast(240.0f, 240.0f, 211.0f, 10.5f, PackHexBe565(0x141D2F), 255);
        if (prog > 0.005f) {
            float end_a = -kPi * 0.5f + kTwoPi * prog;
            fb.DrawRingArcFast(240.0f, 240.0f, 211.0f, -kPi * 0.5f, end_a, 10.5f, pri_be, 255);
            float bx = 240.0f + std::cos(end_a) * 211.0f;
            float by = 240.0f + std::sin(end_a) * 211.0f;
            fb.FillCircleFast(bx, by, 6.2f, wht_be, 255);
        }

        // WatchOS Retina-AA bold rounded MM:SS numerals (fast single pass + frosted readability pill!)
        fb.FillRRectFast(114.0f, 180.0f, 252.0f, 84.0f, 24.0f, PackHexBe565(0x060A12), 115);
        int sec_i = static_cast<int>(std::ceil(remain_sec_));
        char tbuf[16];
        std::snprintf(tbuf, sizeof(tbuf), "%02d:%02d", sec_i / 60, sec_i % 60);
        auto draw_big_digit = [&](float cx, float cy, char ch) {
            static constexpr uint8_t kSegs[10] = {
                0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F
            };
            if (ch == ':') {
                fb.FillCircleFast(cx, cy - 14.0f, 4.4f, wht_be, 255);
                fb.FillCircleFast(cx, cy + 14.0f, 4.4f, wht_be, 255);
                return;
            }
            if (ch < '0' || ch > '9') return;
            uint8_t m = kSegs[ch - '0'];
            constexpr float hw = 16.5f, hh = 30.0f, r = 4.0f;
            float x0 = cx - hw, x1 = cx + hw;
            float y0 = cy - hh, ym = cy, y1 = cy + hh;
            if (m & 0x01) fb.DrawCapsuleFast(x0 + 3, y0, x1 - 3, y0, r, wht_be, 255);
            if (m & 0x02) fb.DrawCapsuleFast(x1, y0 + 3, x1, ym - 3, r, wht_be, 255);
            if (m & 0x04) fb.DrawCapsuleFast(x1, ym + 3, x1, y1 - 3, r, wht_be, 255);
            if (m & 0x08) fb.DrawCapsuleFast(x0 + 3, y1, x1 - 3, y1, r, wht_be, 255);
            if (m & 0x10) fb.DrawCapsuleFast(x0, ym + 3, x0, y1 - 3, r, wht_be, 255);
            if (m & 0x20) fb.DrawCapsuleFast(x0, y0 + 3, x0, ym - 3, r, wht_be, 255);
            if (m & 0x40) fb.DrawCapsuleFast(x0 + 3, ym, x1 - 3, ym, r, wht_be, 255);
        };
        static constexpr float kOffsets[5] = {-92.0f, -44.0f, 0.0f, 44.0f, 92.0f};
        for (int i = 0; i < 5 && tbuf[i] != '\0'; ++i) {
            draw_big_digit(240.0f + kOffsets[i], 222.0f, tbuf[i]);
        }

        // Status label + 3 fast Retina-AA frosted WatchOS preset pills (ZERO slow DrawRoundedRectAA!)
        fb.DrawUtf8Text(240, 286, finished_ ? "专注完成" : (running_ ? task_label_ : "已暂停"),
                        {244, 249, 255}, 245, true);

        for (int i = 0; i < 3; ++i) {
            float px = 172.0f + i * 68.0f;
            bool act = (static_cast<int>(std::round(total_sec_ / 60.0f)) == presets_[i]);
            if (act) {
                fb.FillRRectVGradSmooth(px - 26.0f, 344.0f, 52.0f, 26.0f, 13.0f,
                                        LerpRgb(pri, {255, 255, 255}, 0.25f), pri, 255);
            } else {
                fb.FillRRectFast(px - 27.2f, 342.8f, 54.4f, 28.4f, 14.2f, PackHexBe565(0x334155),
                                 255);
                fb.FillRRectFast(px - 26.0f, 344.0f, 52.0f, 26.0f, 13.0f, PackHexBe565(0x0E1626),
                                 255);
            }
            char pbuf[8];
            std::snprintf(pbuf, sizeof(pbuf), "%dM", presets_[i]);
            fb.DrawVectorText(px, 357.0f, pbuf, 1.7f,
                              act ? Rgb{6, 10, 18} : Rgb{220, 232, 245}, 250, true);
        }
    }

private:
    static constexpr int kCols = 32;
    static constexpr int kNumBubbles = 22;
    static constexpr float kVesselR = 186.0f;
    static constexpr int kWaveLutSize = 376;

    struct Bubble {
        float u, v, r, vy, phase;
    };

    void SplashColumn(int col, float impulse) {
        col = std::clamp(col, 1, kCols - 2);
        v_[col] += impulse;
        v_[col - 1] += impulse * 0.55f;
        v_[col + 1] += impulse * 0.55f;
        v_back_[col] += impulse * 0.45f;
    }

    static void StepWaveArray(std::array<float, kCols>& h, std::array<float, kCols>& v,
                              float dt, float tension, float damp, float spread) {
        constexpr int kSub = 2;
        float sdt = dt / static_cast<float>(kSub);
        float acc[kCols];
        for (int s = 0; s < kSub; ++s) {
            for (int i = 0; i < kCols; ++i) {
                float left = (i > 0) ? h[i - 1] : h[i];
                float right = (i + 1 < kCols) ? h[i + 1] : h[i];
                float lap = left + right - 2.0f * h[i];
                acc[i] = -tension * h[i] - damp * v[i] + spread * lap;
            }
            for (int i = 0; i < kCols; ++i) {
                v[i] += acc[i] * sdt;
                h[i] += v[i] * sdt;
                h[i] = std::clamp(h[i], -68.0f, 68.0f);
            }
        }
    }

    ToyContext ctx_{};
    int64_t last_clock_us_ = 0;
    int presets_[3] = {5, 15, 25};
    int preset_idx_ = 2;
    float total_sec_ = 1500.0f;
    float remain_sec_ = 1500.0f;
    bool running_ = true;
    bool finished_ = false;
    bool external_started_ = false;
    std::string task_label_ = "专注时刻";
    float time_ = 0.0f;
    float finish_pulse_ = 0.0f;
    float down_x_ = 0.0f, down_y_ = 1.0f;
    float prev_down_x_ = 0.0f;
    float orient_cd_ = 0.0f;
    DeviceOrientation last_orient_ = DeviceOrientation::FACE_UP;
    std::array<float, kCols> h_{};
    std::array<float, kCols> v_{};
    std::array<float, kCols> h_back_{};
    std::array<float, kCols> v_back_{};
    float wave_lut_[kWaveLutSize]{};
    float back_wave_lut_[kWaveLutSize]{};
    int16_t wave_i_[kWaveLutSize]{};
    int16_t back_wave_i_[kWaveLutSize]{};
    uint8_t caust_u_[kWaveLutSize]{};
    uint8_t depth_r_[384]{};
    uint8_t depth_g_[384]{};
    uint8_t depth_b_[384]{};
    std::vector<Bubble> bubbles_;
};

// ============================================================================
// 12. decision_wheel（灵感决策转盘）
// Glowing segmented wheel + top pointer, tap title to switch groups,
// shake/swipe to spin with inertia, detent ticks, winner highlight + AI event, MCP set_wheel
// ============================================================================
class DecisionWheelToy : public ToyBase {
public:
    const char* id() const override { return "decision_wheel"; }
    const char* name() const override { return "决策转盘"; }
    ToyCategory category() const override { return ToyCategory::UTILITY; }

    void onEnter(const ToyContext& ctx) override {
        ctx_ = ctx;
        ReloadGroups();
        wheel_angle_ = 0.0f;
        ang_vel_ = 0.0f;
        spinning_ = false;
        winner_idx_ = -1;
        last_seg_ = -1;
    }

    bool onMcpCommand(const std::string& cmd, const cJSON* params) override {
        if (cmd == "spin_wheel") {
            winner_idx_ = -1;
            Spin(RandRange(15.0f, 22.0f));
            return true;
        }
        if (cmd != "set_wheel") return false;
        ReloadGroups();
        group_idx_ = 0;  // Newly upserted group is at front
        winner_idx_ = -1;
        Spin(RandRange(14.0f, 20.0f));
        return true;
    }

    void onUpdate(float dt, const ImuState& imu, float /*mic_rms*/) override {
        dt = std::clamp(dt, 0.004f, 0.033f);
        if (shake_cd_ > 0.0f) shake_cd_ -= dt;

        if (imu.is_shaking && imu.shake_intensity > 0.32f && shake_cd_ <= 0.0f) {
            shake_cd_ = 0.7f;
            Spin(RandRange(15.0f, 24.0f));
        }

        if (spinning_) {
            wheel_angle_ += ang_vel_ * dt;
            if (wheel_angle_ >= kTwoPi) wheel_angle_ -= kTwoPi;
            if (wheel_angle_ < 0.0f) wheel_angle_ += kTwoPi;

            // Smooth cubic-feel friction deceleration
            float decel = 1.65f + std::fabs(ang_vel_) * 0.24f;
            if (ang_vel_ > 0.0f) ang_vel_ = std::max(0.0f, ang_vel_ - decel * dt);
            else ang_vel_ = std::min(0.0f, ang_vel_ + decel * dt);

            int seg = CurrentPointerSegment();
            if (seg != last_seg_) {
                last_seg_ = seg;
                AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, seg);
            }

            if (std::fabs(ang_vel_) < 0.05f) {
                ang_vel_ = 0.0f;
                spinning_ = false;
                winner_idx_ = CurrentPointerSegment();
                AudioSfxService::GetInstance().Play(SfxType::SCORE_CHIME);
                AnnounceWinner();
            }
        }
    }

    void onTouch(const TouchEvent& ev) override {
        if (ev.type == TouchType::TAP) {
            if (ev.y < 76) {
                // Tap title header cycles wheel group
                ReloadGroups();
                if (!groups_.empty()) {
                    group_idx_ = (group_idx_ + 1) % static_cast<int>(groups_.size());
                    winner_idx_ = -1;
                    AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, group_idx_);
                }
            } else if (!spinning_) {
                Spin(RandRange(14.0f, 22.0f));
            }
        } else if (ev.type == TouchType::UP) {
            float dist = std::hypot(static_cast<float>(ev.x - ev.start_x),
                                    static_cast<float>(ev.y - ev.start_y));
            if (dist > 45.0f && ev.start_y > 76) {
                float dir = (ev.x >= ev.start_x) ? 1.0f : -1.0f;
                Spin(dir * std::clamp(dist * 0.11f, 11.0f, 25.0f));
            }
        }
    }

    void onRender(Canvas480& fb) override {
        fb.ClearBlack();
        Rgb pri = UnpackRgb(ctx_.primary_rgb);
        Rgb sec = UnpackRgb(ctx_.secondary_rgb);

        if (groups_.empty()) ReloadGroups();
        const auto& grp = groups_[group_idx_ % static_cast<int>(groups_.size())];
        int n = static_cast<int>(grp.options.size());
        if (n < 2) return;

        // Top clickable group title pill
        fb.FillRoundedRectAA(90, 14, 300, 44, 20, ScaleRgb(pri, 0.20f), 225);
        fb.DrawRoundedRectAA(90, 14, 300, 44, 20, 1.8f, pri, 210);
        fb.DrawUtf8Text(240, 36, grp.title, {255, 255, 255}, 245, true);

        constexpr float cx = 240.0f;
        constexpr float cy = 262.0f;
        constexpr float R = 172.0f;
        float step = kTwoPi / static_cast<float>(n);

        // Soft ambient wheel halo
        fb.DrawCircleRingAA(cx, cy, R + 6.0f, 3.0f, ScaleRgb(pri, 0.45f), 190);

        // Draw wheel segments
        for (int i = 0; i < n; ++i) {
            float a0 = wheel_angle_ + i * step - kPi * 0.5f;
            float a1 = a0 + step;
            bool is_win = (!spinning_ && i == winner_idx_);
            float hue_mix = static_cast<float>(i) / static_cast<float>(n);
            Rgb seg_c = LerpRgb(pri, sec, hue_mix);
            if (is_win) seg_c = LerpRgb(seg_c, {255, 255, 255}, 0.45f);

            // Fill wedge as fan of triangles
            int sub = std::max(4, static_cast<int>(step * 10.0f));
            for (int k = 0; k < sub; ++k) {
                float ta = a0 + (a1 - a0) * (static_cast<float>(k) / sub);
                float tb = a0 + (a1 - a0) * (static_cast<float>(k + 1) / sub);
                fb.FillTriangleAA(cx, cy, cx + std::cos(ta) * R, cy + std::sin(ta) * R,
                                  cx + std::cos(tb) * R, cy + std::sin(tb) * R,
                                  ScaleRgb(seg_c, is_win ? 0.65f : (i & 1 ? 0.24f : 0.16f)), 245);
            }
            // Radial divider spoke
            fb.DrawLineAA(cx, cy, cx + std::cos(a0) * R, cy + std::sin(a0) * R, 2.2f,
                          ScaleRgb(pri, 0.72f), 220);

            // Segment option label
            float mid = (a0 + a1) * 0.5f;
            float lx = cx + std::cos(mid) * (R * 0.62f);
            float ly = cy + std::sin(mid) * (R * 0.62f);
            std::string short_opt = grp.options[i];
            if (short_opt.size() > 15) short_opt = short_opt.substr(0, 15);
            fb.DrawUtf8Text(static_cast<int>(lx), static_cast<int>(ly), short_opt,
                            is_win ? Rgb{255, 255, 255} : LerpRgb(seg_c, {255, 255, 255}, 0.55f),
                            245, true);
        }

        // Outer crisp wheel rim
        fb.DrawCircleRingAA(cx, cy, R, 3.5f, pri, 240);

        // Center hub button
        fb.DrawGlowOrb(cx, cy, 24.0f, 40.0f, ScaleRgb(pri, 0.28f), pri, 130);
        fb.DrawCircleRingAA(cx, cy, 26.0f, 2.6f, {255, 255, 255}, 220);
        fb.DrawVectorText(cx, cy, "GO", 2.4f, {255, 255, 255}, 240, true);

        // Top glowing pointer triangle
        fb.FillTriangleAA(cx, cy - R + 12.0f, cx - 14.0f, cy - R - 18.0f, cx + 14.0f,
                          cy - R - 18.0f, {255, 255, 255}, 255);
        fb.DrawGlowOrb(cx, cy - R + 2.0f, 3.0f, 16.0f, {255, 255, 255}, sec, 150);

        // Winner highlight banner at bottom
        if (!spinning_ && winner_idx_ >= 0 && winner_idx_ < n) {
            fb.FillRoundedRectAA(84, 428, 312, 42, 18, ScaleRgb(sec, 0.30f), 240);
            fb.DrawRoundedRectAA(84, 428, 312, 42, 18, 2.0f, sec, 245);
            fb.DrawUtf8Text(240, 449, grp.options[winner_idx_], {255, 255, 255}, 255, true);
        }
    }

private:
    void ReloadGroups() {
        groups_ = SettingsStore::GetInstance().GetConfig().wheel_groups;
        if (groups_.empty()) groups_ = SettingsStore::DefaultWheelGroups();
        if (group_idx_ >= static_cast<int>(groups_.size())) group_idx_ = 0;
    }

    int CurrentPointerSegment() const {
        if (groups_.empty()) return 0;
        const auto& grp = groups_[group_idx_ % static_cast<int>(groups_.size())];
        int n = static_cast<int>(grp.options.size());
        if (n <= 0) return 0;
        float step = kTwoPi / static_cast<float>(n);
        // Pointer is at -PI/2, segment i starts at wheel_angle_ + i*step - PI/2
        float rel = std::fmod(kTwoPi - std::fmod(wheel_angle_, kTwoPi), kTwoPi);
        if (rel < 0.0f) rel += kTwoPi;
        return static_cast<int>(rel / step) % n;
    }

    void Spin(float velocity) {
        ang_vel_ = velocity;
        spinning_ = true;
        winner_idx_ = -1;
        last_seg_ = CurrentPointerSegment();
        AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, 0);
    }

    void AnnounceWinner() {
        if (groups_.empty() || winner_idx_ < 0 || !ctx_.emit_ai_event) return;
        const auto& grp = groups_[group_idx_ % static_cast<int>(groups_.size())];
        if (winner_idx_ >= static_cast<int>(grp.options.size())) return;
        std::string msg = "用户在决策转盘「" + grp.title + "」里转中了「" +
                          grp.options[winner_idx_] + "」，请用简短生动的一句话点评这个结果。";
        ctx_.emit_ai_event("wheel_result", msg, false);
    }

    ToyContext ctx_{};
    std::vector<WheelGroup> groups_;
    int group_idx_ = 0;
    float wheel_angle_ = 0.0f;
    float ang_vel_ = 0.0f;
    bool spinning_ = false;
    int winner_idx_ = -1;
    int last_seg_ = -1;
    float shake_cd_ = 0.0f;
};

// ============================================================================
// 13. bubble_level（气泡水平仪）
// High-contrast glowing spirit bubble + crosshair reticle + X/Y degree readout,
// locks center + soft emerald frame glow + crisp "ding" when |roll|<0.5° & |pitch|<0.5°
// ============================================================================
class BubbleLevelToy : public ToyBase {
public:
    const char* id() const override { return "bubble_level"; }
    const char* name() const override { return "气泡水平仪"; }
    ToyCategory category() const override { return ToyCategory::UTILITY; }

    void onEnter(const ToyContext& ctx) override {
        ctx_ = ctx;
        bx_ = 240.0f;
        by_ = 225.0f;
        roll_deg_ = 0.0f;
        pitch_deg_ = 0.0f;
        was_level_ = false;
        level_glow_ = 0.0f;
    }

    void onUpdate(float dt, const ImuState& imu, float /*mic_rms*/) override {
        dt = std::clamp(dt, 0.004f, 0.033f);
        // Smooth high-precision tilt readout
        roll_deg_ += (imu.roll - roll_deg_) * std::min(1.0f, dt * 14.0f);
        pitch_deg_ += (imu.pitch - pitch_deg_) * std::min(1.0f, dt * 14.0f);

        // Bubble floats opposite to tilt direction (spirit level physics)
        float max_r = 142.0f;
        float off_x = std::clamp(-roll_deg_ * 4.5f, -max_r, max_r);
        float off_y = std::clamp(-pitch_deg_ * 4.5f, -max_r, max_r);
        float dist = std::hypot(off_x, off_y);
        if (dist > max_r) {
            off_x = off_x / dist * max_r;
            off_y = off_y / dist * max_r;
        }
        bx_ += (240.0f + off_x - bx_) * std::min(1.0f, dt * 16.0f);
        by_ += (220.0f + off_y - by_) * std::min(1.0f, dt * 16.0f);

        bool now_level = (std::fabs(roll_deg_) < 0.5f && std::fabs(pitch_deg_) < 0.5f);
        if (now_level && !was_level_) {
            was_level_ = true;
            AudioSfxService::GetInstance().Play(SfxType::ZERO_DING);
        } else if (std::fabs(roll_deg_) > 1.1f || std::fabs(pitch_deg_) > 1.1f) {
            was_level_ = false;
        }

        float target_glow = now_level ? 1.0f : 0.0f;
        level_glow_ += (target_glow - level_glow_) * std::min(1.0f, dt * 8.0f);
    }

    void onTouch(const TouchEvent& /*ev*/) override {}

    void onRender(Canvas480& fb) override {
        fb.ClearBlack();
        Rgb pri = UnpackRgb(ctx_.primary_rgb);
        Rgb green = {90, 245, 160};
        Rgb active = LerpRgb(pri, green, level_glow_);

        // Soft full-frame emerald glow when perfectly level (< 0.5 deg)
        if (level_glow_ > 0.02f) {
            uint8_t ga = static_cast<uint8_t>(level_glow_ * 220.0f);
            fb.DrawRoundedRectAA(8, 8, 464, 464, 34, 6.0f, green, ga);
            fb.DrawRoundedRectAA(16, 16, 448, 448, 28, 3.0f, green, ga / 2);
        }

        constexpr float cx = 240.0f;
        constexpr float cy = 220.0f;

        // Precision circular level dial + concentric rings + crosshair reticle
        fb.FillCircleAA(cx, cy, 174.0f, ScaleRgb(active, 0.09f), 255);
        fb.DrawCircleRingAA(cx, cy, 174.0f, 3.0f, active, 235);
        fb.DrawCircleRingAA(cx, cy, 114.0f, 1.5f, ScaleRgb(active, 0.45f), 170);
        fb.DrawCircleRingAA(cx, cy, 56.0f, 1.5f, ScaleRgb(active, 0.50f), 180);
        fb.DrawCircleRingAA(cx, cy, 34.0f, 2.2f, active, 225);  // Center zero bullseye

        // Crosshair axes & tick marks
        fb.DrawLineAA(cx - 172, cy, cx + 172, cy, 1.4f, ScaleRgb(active, 0.40f), 170);
        fb.DrawLineAA(cx, cy - 172, cx, cy + 172, 1.4f, ScaleRgb(active, 0.40f), 170);
        for (int t = -3; t <= 3; ++t) {
            if (t == 0) continue;
            float off = t * 46.0f;
            fb.DrawLineAA(cx + off, cy - 7, cx + off, cy + 7, 1.6f, ScaleRgb(active, 0.55f), 190);
            fb.DrawLineAA(cx - 7, cy + off, cx + 7, cy + off, 1.6f, ScaleRgb(active, 0.55f), 190);
        }

        // Spirit bubble with luminous halo & specular reflection
        fb.DrawGlowOrb(bx_, by_, 26.0f, 52.0f, LerpRgb(active, {255, 255, 255}, 0.35f), active,
                       155);
        fb.DrawCircleRingAA(bx_, by_, 27.0f, 2.4f, {255, 255, 255}, 220);
        fb.DrawEllipseAA(bx_ - 8.0f, by_ - 9.0f, 8.0f, 4.5f, {255, 255, 255}, 200);

        // Bottom precision X / Y tilt readout
        char xbuf[24], ybuf[24];
        std::snprintf(xbuf, sizeof(xbuf), "X %+05.1f", roll_deg_);
        std::snprintf(ybuf, sizeof(ybuf), "Y %+05.1f", pitch_deg_);
        fb.DrawVectorText(135, 434, xbuf, 3.2f, active, 245, true);
        fb.DrawVectorText(345, 434, ybuf, 3.2f, active, 245, true);
    }

private:
    ToyContext ctx_{};
    float bx_ = 240.0f, by_ = 220.0f;
    float roll_deg_ = 0.0f, pitch_deg_ = 0.0f;
    bool was_level_ = false;
    float level_glow_ = 0.0f;
};

// ============================================================================
// 16. imu_cal（重力在线校准）— Zero-Reflash 5-Second Gravity Axis Alignment
// Glowing mercury orb + real-time gravity direction arrow + tap pills for
// Swap XY / Invert X / Invert Y / Sensitivity -/+ saving live to NVS
// ============================================================================
class ImuCalToy : public ToyBase {
public:
    const char* id() const override { return "imu_cal"; }
    const char* name() const override { return "重力校准"; }
    ToyCategory category() const override { return ToyCategory::UTILITY; }

    void onEnter(const ToyContext& ctx) override {
        ctx_ = ctx;
        bx_ = kArenaCx;
        by_ = kArenaCy;
        vx_ = vy_ = 0.0f;
        trail_count_ = 0;
        last_gx_ = last_gy_ = 0.0f;
    }

    void onUpdate(float dt, const ImuState& imu, float /*mic_rms*/) override {
        dt = std::clamp(dt, 0.004f, 0.030f);
        last_gx_ = imu.gravity_x;
        last_gy_ = imu.gravity_y;
        last_ax_ = imu.ax;
        last_ay_ = imu.ay;
        last_az_ = imu.az;
        sensor_ok_ = imu.sensor_ok;

        // Mercury orb rolls crisply inside circular arena under live calibrated gravity
        vx_ += (imu.gravity_x * 920.0f + imu.linear_ax * 380.0f) * dt;
        vy_ += (imu.gravity_y * 920.0f + imu.linear_ay * 380.0f) * dt;
        float damp = std::pow(0.92f, dt * 60.0f);
        vx_ *= damp;
        vy_ *= damp;
        bx_ += vx_ * dt;
        by_ += vy_ * dt;

        // Confine orb smoothly to circular arena rim
        float dx = bx_ - kArenaCx;
        float dy = by_ - kArenaCy;
        float d = std::sqrt(dx * dx + dy * dy);
        float max_r = kArenaR - kOrbR - 3.0f;
        if (d > max_r && d > 1e-3f) {
            float nx = dx / d, ny = dy / d;
            bx_ = kArenaCx + nx * max_r;
            by_ = kArenaCy + ny * max_r;
            float vn = vx_ * nx + vy_ * ny;
            if (vn > 0.0f) {
                vx_ -= 1.45f * vn * nx;
                vy_ -= 1.45f * vn * ny;
            }
        }

        trail_[trail_head_] = {bx_, by_};
        trail_head_ = (trail_head_ + 1) % kTrailLen;
        if (trail_count_ < kTrailLen) trail_count_++;
    }

    void onTouch(const TouchEvent& ev) override {
        if (ev.type != TouchType::TAP) return;
        auto axis = SettingsStore::GetInstance().GetImuAxisConfig();
        bool changed = false;

        // Row 1 (y: 326..384): 3 toggle pills — 交换XY | 反转X | 反转Y
        if (ev.y >= 322 && ev.y <= 388) {
            if (ev.x >= 20 && ev.x <= 162) {
                axis.swap_xy = !axis.swap_xy;
                changed = true;
            } else if (ev.x >= 170 && ev.x <= 310) {
                axis.invert_x = !axis.invert_x;
                changed = true;
            } else if (ev.x >= 318 && ev.x <= 460) {
                axis.invert_y = !axis.invert_y;
                changed = true;
            }
        }
        // Row 2 (y: 398..452): 灵敏度 - | 灵敏度 +
        else if (ev.y >= 394 && ev.y <= 460) {
            if (ev.x >= 24 && ev.x <= 232) {
                axis.sensitivity = std::clamp(axis.sensitivity - 0.15f, 0.50f, 2.00f);
                changed = true;
            } else if (ev.x >= 248 && ev.x <= 456) {
                axis.sensitivity = std::clamp(axis.sensitivity + 0.15f, 0.50f, 2.00f);
                changed = true;
            }
        }

        if (changed) {
            SettingsStore::GetInstance().SetImuCalibration(
                axis.swap_xy, axis.invert_x, axis.invert_y, axis.invert_z, axis.sensitivity);
            // Reset orb to center so user immediately feels the new axis direction cleanly
            bx_ = kArenaCx;
            by_ = kArenaCy;
            vx_ = vy_ = 0.0f;
            trail_count_ = 0;
            AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, 1);
            if (ctx_.show_toast) ctx_.show_toast("重力参数已实时保存");
        }
    }

    void onRender(Canvas480& fb) override {
        fb.ClearBlack();
        Rgb pri = UnpackRgb(ctx_.primary_rgb);
        Rgb sec = UnpackRgb(ctx_.secondary_rgb);
        auto axis = SettingsStore::GetInstance().GetImuAxisConfig();

        // Title & real-time telemetry (calibrated GX/GY + raw Z)
        fb.DrawUtf8Text(240, 20, sensor_ok_ ? "重力在线校准" : "IMU 未连接", {255, 255, 255}, 240, true);
        char tele[48];
        std::snprintf(tele, sizeof(tele), "X %+04.2f Y %+04.2f Z %+04.2f", last_ax_, last_ay_,
                      last_az_);
        fb.DrawVectorText(240.0f, 46.0f, tele, 1.75f, ScaleRgb(pri, 0.85f), 220, true);

        // WatchOS precision compass-grade gyroscope dial
        uint16_t pri_be = PackBe565(pri.r, pri.g, pri.b);
        uint16_t sec_be = PackBe565(sec.r, sec.g, sec.b);
        uint16_t wht_be = PackHexBe565(0xFFFFFF);
        fb.FillCircleFast(kArenaCx, kArenaCy, kArenaR, PackHexBe565(0x080D16), 255);
        fb.DrawRingFast(kArenaCx, kArenaCy, kArenaR + 1.0f, 3.2f, PackHexBe565(0x334155), 255);
        fb.DrawRingArcFast(kArenaCx, kArenaCy, kArenaR + 1.0f, -2.5f, -0.6f, 2.5f, pri_be, 185);
        fb.DrawRingFast(kArenaCx, kArenaCy, kArenaR * 0.56f, 1.4f, PackHexBe565(0x1E293B), 255);
        fb.DrawRingFast(kArenaCx, kArenaCy, 16.0f, 1.4f, PackHexBe565(0x334155), 210);
        fb.FillHLine(static_cast<int>(kArenaCx - kArenaR + 8),
                     static_cast<int>(kArenaCx + kArenaR - 8), static_cast<int>(kArenaCy),
                     PackHexBe565(0x1E293B));
        fb.DrawHairlineV(static_cast<int>(kArenaCx),
                         static_cast<int>(kArenaCy - kArenaR + 8),
                         static_cast<int>(kArenaCy + kArenaR - 8), ScaleRgb(pri, 0.28f), 160);

        // Live gravity direction vector arrow
        float gmag = std::hypot(last_gx_, last_gy_);
        if (gmag > 0.03f) {
            float len = std::min(kArenaR - 18.0f, gmag * (kArenaR - 16.0f));
            float ux = last_gx_ / gmag, uy = last_gy_ / gmag;
            float ax = kArenaCx + ux * len, ay = kArenaCy + uy * len;
            fb.DrawCapsuleFast(kArenaCx, kArenaCy, ax, ay, 2.5f, sec_be, 235);
            float bx1 = ax - ux * 13.0f - uy * 7.5f, by1 = ay - uy * 13.0f + ux * 7.5f;
            float bx2 = ax - ux * 13.0f + uy * 7.5f, by2 = ay - uy * 13.0f - ux * 7.5f;
            fb.FillTriangleFast(ax, ay, bx1, by1, bx2, by2, wht_be);
        }

        // Mercury orb trail & 3D shaded luminous orb
        for (int i = 0; i < trail_count_; ++i) {
            int idx = (trail_head_ - 1 - i + kTrailLen) % kTrailLen;
            float fade = 1.0f - static_cast<float>(i) / static_cast<float>(kTrailLen);
            fb.FillCircleFast(trail_[idx].x, trail_[idx].y, kOrbR * (0.4f + fade * 0.45f), pri_be,
                              static_cast<uint8_t>(fade * 80.0f));
        }
        fb.DrawGlowFast(bx_, by_, kOrbR * 0.7f, kOrbR * 1.9f, pri_be, 95);
        fb.FillCircleFast(bx_, by_, kOrbR, pri_be, 255);
        fb.FillCircleFast(bx_ - 3.5f, by_ - 3.5f, kOrbR * 0.65f,
                          PackBe565(std::min(255, pri.r + 55), std::min(255, pri.g + 55),
                                    std::min(255, pri.b + 55)),
                          180);
        fb.FillCircleFast(bx_ - 5.5f, by_ - 5.8f, 4.8f, wht_be, 255);

        // Row 1 & Row 2 fast Retina-AA WatchOS glass toggle pills (ZERO slow DrawRoundedRectAA!)
        auto draw_pill = [&](float x, float y, float w, float h, const char* lbl, bool on) {
            if (on) {
                fb.FillRRectVGradSmooth(x, y, w, h, 18.0f, LerpRgb(pri, {255, 255, 255}, 0.22f),
                                        ScaleRgb(pri, 0.82f), 255);
            } else {
                fb.FillRRectFast(x - 1.2f, y - 1.2f, w + 2.4f, h + 2.4f, 19.2f,
                                 PackHexBe565(0x334155), 255);
                fb.FillRRectVGradSmooth(x, y, w, h, 18.0f, {24, 32, 48}, {13, 18, 28}, 255);
            }
            fb.DrawUtf8Text(static_cast<int>(x + w * 0.5f), static_cast<int>(y + h * 0.5f), lbl,
                            on ? Rgb{6, 10, 18} : Rgb{232, 238, 246}, 255, true);
        };
        draw_pill(24.0f, 330.0f, 136.0f, 54.0f, axis.swap_xy ? "交换XY·开" : "交换XY", axis.swap_xy);
        draw_pill(172.0f, 330.0f, 136.0f, 54.0f, axis.invert_x ? "反转X·开" : "反转X", axis.invert_x);
        draw_pill(320.0f, 330.0f, 136.0f, 54.0f, axis.invert_y ? "反转Y·开" : "反转Y", axis.invert_y);

        // Row 2 sensitivity pills: 灵敏度 - | 灵敏度 +
        draw_pill(24.0f, 398.0f, 210.0f, 50.0f, "灵敏度 -", false);
        draw_pill(246.0f, 398.0f, 210.0f, 50.0f, "灵敏度 +", false);
    }

private:
    static constexpr float kArenaCx = 240.0f;
    static constexpr float kArenaCy = 192.0f;
    static constexpr float kArenaR = 114.0f;
    static constexpr float kOrbR = 18.0f;
    static constexpr int kTrailLen = 8;

    struct Pt {
        float x, y;
    };

    ToyContext ctx_{};
    float bx_ = kArenaCx, by_ = kArenaCy, vx_ = 0.0f, vy_ = 0.0f;
    float last_gx_ = 0.0f, last_gy_ = 0.0f;
    float last_ax_ = 0.0f, last_ay_ = 0.0f, last_az_ = 1.0f;
    bool sensor_ok_ = true;
    std::array<Pt, kTrailLen> trail_{};
    int trail_head_ = 0, trail_count_ = 0;
};

std::unique_ptr<ToyBase> CreateLiquidPomodoroToy() { return std::make_unique<LiquidPomodoroToy>(); }
std::unique_ptr<ToyBase> CreateDecisionWheelToy() { return std::make_unique<DecisionWheelToy>(); }
std::unique_ptr<ToyBase> CreateBubbleLevelToy() { return std::make_unique<BubbleLevelToy>(); }
std::unique_ptr<ToyBase> CreateImuCalToy() { return std::make_unique<ImuCalToy>(); }

}  // namespace eggo
