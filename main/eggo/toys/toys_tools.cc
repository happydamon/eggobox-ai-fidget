#include "eggo/audio_sfx.h"
#include "eggo/gfx.h"
#include "eggo/toy_base.h"

#include <esp_random.h>
#include <esp_timer.h>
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
inline float Rand01() { return static_cast<float>(esp_random() & 0xFFFFu) / 65535.0f; }
inline float RandRange(float lo, float hi) { return lo + (hi - lo) * Rand01(); }

// Shared fast WatchOS Retina-AA 7-segment rounded bold digits
void DrawBoldWatchStr(Canvas480& fb, float cx, float cy, const char* str, float scale,
                      uint16_t col) {
    static constexpr uint8_t kSegs[10] = {
        0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F,
    };
    int len = 0;
    while (str[len] != '\0') len++;
    float step = 36.0f * scale;
    float hw = 12.5f * scale;
    float hh = 23.0f * scale;
    float r = std::max(2.2f, 3.3f * scale);
    float total_w = 0.0f;
    for (int i = 0; i < len; ++i) {
        total_w += (str[i] == ':' || str[i] == '.') ? (step * 0.45f) : step;
    }
    float x = cx - total_w * 0.5f;
    for (int i = 0; i < len; ++i) {
        char ch = str[i];
        if (ch == ':') {
            float mx = x + step * 0.22f;
            fb.FillCircleFast(mx, cy - hh * 0.42f, r * 1.05f, col, 255);
            fb.FillCircleFast(mx, cy + hh * 0.42f, r * 1.05f, col, 255);
            x += step * 0.45f;
            continue;
        }
        if (ch == '.') {
            float mx = x + step * 0.22f;
            fb.FillCircleFast(mx, cy + hh - r * 0.5f, r * 1.05f, col, 255);
            x += step * 0.45f;
            continue;
        }
        float mx = x + step * 0.5f;
        if (ch >= '0' && ch <= '9') {
            uint8_t m = kSegs[ch - '0'];
            float x0 = mx - hw, x1 = mx + hw;
            float y0 = cy - hh, ym = cy, y1 = cy + hh;
            float g = 2.4f * scale;
            if (m & 0x01) fb.DrawCapsuleFast(x0 + g, y0, x1 - g, y0, r, col, 255);
            if (m & 0x02) fb.DrawCapsuleFast(x1, y0 + g, x1, ym - g, r, col, 255);
            if (m & 0x04) fb.DrawCapsuleFast(x1, ym + g, x1, y1 - g, r, col, 255);
            if (m & 0x08) fb.DrawCapsuleFast(x0 + g, y1, x1 - g, y1, r, col, 255);
            if (m & 0x10) fb.DrawCapsuleFast(x0, ym + g, x0, y1 - g, r, col, 255);
            if (m & 0x20) fb.DrawCapsuleFast(x0, y0 + g, x0, ym - g, r, col, 255);
            if (m & 0x40) fb.DrawCapsuleFast(x0 + g, ym, x1 - g, ym, r, col, 255);
        }
        x += step;
    }
}
}  // namespace

// ============================================================================
// 18. stopwatch（精准秒表）— Apple Watch Chronograph Precision Stopwatch
// 60-second sweeping orange hand + MM:SS.cc digital readout + Lap recorder
// ============================================================================
class StopwatchToy : public ToyBase {
public:
    const char* id() const override { return "stopwatch"; }
    const char* name() const override { return "秒表"; }
    ToyCategory category() const override { return ToyCategory::UTILITY; }

    void onEnter(const ToyContext& ctx) override {
        ctx_ = ctx;
        last_clock_us_ = esp_timer_get_time();
    }

    bool onMcpCommand(const std::string& cmd, const cJSON* /*params*/) override {
        if (cmd == "toggle_pause") {
            running_ = !running_;
            last_clock_us_ = esp_timer_get_time();
            AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, running_ ? 2 : 0);
            return true;
        }
        if (cmd == "reset") {
            running_ = false;
            elapsed_s_ = 0.0f;
            lap_elapsed_s_ = 0.0f;
            lap_count_ = 0;
            last_clock_us_ = esp_timer_get_time();
            AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, 0);
            return true;
        }
        return false;
    }

    void onUpdate(float /*dt*/, const ImuState& /*imu*/, float /*mic_rms*/) override {
        int64_t now_us = esp_timer_get_time();
        if (last_clock_us_ == 0) last_clock_us_ = now_us;
        float real_dt = std::clamp(static_cast<float>(now_us - last_clock_us_) * 1e-6f, 0.0f, 2.0f);
        last_clock_us_ = now_us;
        if (running_) {
            elapsed_s_ += real_dt;
            lap_elapsed_s_ += real_dt;
        }
    }

    void onTouch(const TouchEvent& ev) override {
        if (ev.type != TouchType::TAP) return;
        // Bottom two circular WatchOS buttons: Left = Lap/Reset, Right = Start/Pause
        if (ev.y >= 340) {
            if (ev.x < 240) {
                if (running_) {
                    // Record Lap
                    laps_.insert(laps_.begin(), lap_elapsed_s_);
                    if (laps_.size() > 3) laps_.resize(3);
                    lap_elapsed_s_ = 0.0f;
                    lap_count_++;
                    AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, 1);
                } else {
                    // Reset
                    elapsed_s_ = 0.0f;
                    lap_elapsed_s_ = 0.0f;
                    lap_count_ = 0;
                    laps_.clear();
                    AudioSfxService::GetInstance().Play(SfxType::WOOD_CLACK, 0);
                }
                return;
            } else {
                running_ = !running_;
                AudioSfxService::GetInstance().Play(SfxType::KEY_CLICK_BLUE, running_ ? 0 : 1);
                return;
            }
        }
        // Tapping the main dial also toggles Start / Pause
        running_ = !running_;
        AudioSfxService::GetInstance().Play(SfxType::KEY_CLICK_BLUE, running_ ? 0 : 1);
    }

    void onRender(Canvas480& fb) override {
        fb.ClearBlack();
        uint16_t org_be = PackHexBe565(0xFB923C);
        uint16_t wht_be = PackHexBe565(0xFFFFFF);

        // Chronograph 60-second dial ring + 12 crisp hour/5s index markers
        constexpr float cx = 240.0f, cy = 204.0f, R = 164.0f;
        fb.FillCircleFast(cx, cy, R, PackHexBe565(0x070B12), 255);
        fb.DrawRingFast(cx, cy, R + 1.5f, 3.0f, PackHexBe565(0x283446), 255);
        for (int i = 0; i < 60; ++i) {
            bool major = (i % 5 == 0);
            if (!major && (i % 2 != 0)) continue;  // 30 crisp ticks = fast & ultra-clean
            float a = static_cast<float>(i) * (kTwoPi / 60.0f) - kPi * 0.5f;
            float r0 = major ? (R - 14.0f) : (R - 8.0f);
            float r1 = R - 3.0f;
            fb.DrawCapsuleFast(cx + std::cos(a) * r0, cy + std::sin(a) * r0,
                               cx + std::cos(a) * r1, cy + std::sin(a) * r1,
                               major ? 1.8f : 1.0f,
                               major ? PackHexBe565(0xCBD5E1) : PackHexBe565(0x475569), 235);
        }

        // Glowing sweeping progress arc + needle tip for current 60s revolution
        float sec_mod = std::fmod(elapsed_s_, 60.0f);
        float hand_a = -kPi * 0.5f + (sec_mod / 60.0f) * kTwoPi;
        if (sec_mod > 0.05f) {
            fb.DrawRingArcFast(cx, cy, R - 18.0f, -kPi * 0.5f, hand_a, 4.5f, org_be, 235);
        }
        fb.FillCircleFast(cx + std::cos(hand_a) * (R - 18.0f),
                          cy + std::sin(hand_a) * (R - 18.0f), 5.0f, wht_be, 255);

        // Digital MM:SS.cc readout
        int total_cs = static_cast<int>(elapsed_s_ * 100.0f);
        int mins = (total_cs / 6000) % 100;
        int secs = (total_cs / 100) % 60;
        int cs = total_cs % 100;
        char tbuf[16];
        std::snprintf(tbuf, sizeof(tbuf), "%02d:%02d.%02d", mins, secs, cs);
        DrawBoldWatchStr(fb, cx, cy - 10.0f, tbuf, 1.02f, wht_be);

        // Latest Lap pills inside lower half of dial
        if (!laps_.empty()) {
            char lbuf[32];
            int lcs = static_cast<int>(laps_[0] * 100.0f);
            std::snprintf(lbuf, sizeof(lbuf), "LAP %d  %02d:%02d.%02d", lap_count_,
                          (lcs / 6000) % 100, (lcs / 100) % 60, lcs % 100);
            fb.DrawVectorText(cx, cy + 54.0f, lbuf, 1.9f, {251, 146, 60}, 230, true);
        }

        // Bottom two WatchOS action pills: Left (计次 / 复位), Right (开始 / 暂停)
        fb.FillRRectVGradSmooth(28.0f, 392.0f, 196.0f, 62.0f, 31.0f, {36, 46, 64}, {18, 24, 36},
                                255);
        fb.DrawUtf8Text(126, 423, running_ ? "计次" : "复位", {235, 242, 250}, 250, true);

        Rgb r_top = running_ ? Rgb{255, 110, 90} : Rgb{52, 211, 153};
        Rgb r_bot = running_ ? Rgb{190, 40, 40} : Rgb{16, 140, 98};
        fb.FillRRectVGradSmooth(256.0f, 392.0f, 196.0f, 62.0f, 31.0f, r_top, r_bot, 255);
        fb.DrawUtf8Text(354, 423, running_ ? "暂停" : "开始", {255, 255, 255}, 255, true);
    }

private:
    ToyContext ctx_{};
    bool running_ = false;
    int64_t last_clock_us_ = 0;
    float elapsed_s_ = 0.0f;
    float lap_elapsed_s_ = 0.0f;
    int lap_count_ = 0;
    std::vector<float> laps_;
};

// ============================================================================
// 19. timer（极速计时器）— Apple Watch Countdown Timer with Quick Presets
// ============================================================================
class TimerToy : public ToyBase {
public:
    const char* id() const override { return "timer"; }
    const char* name() const override { return "计时器"; }
    ToyCategory category() const override { return ToyCategory::UTILITY; }

    void onEnter(const ToyContext& ctx) override {
        ctx_ = ctx;
        last_clock_us_ = esp_timer_get_time();
        if (total_s_ <= 0.0f) {
            total_s_ = 180.0f;
            remain_s_ = 180.0f;
        }
    }

    void onUpdate(float dt, const ImuState& /*imu*/, float /*mic_rms*/) override {
        int64_t now_us = esp_timer_get_time();
        if (last_clock_us_ == 0) last_clock_us_ = now_us;
        float real_dt = std::clamp(static_cast<float>(now_us - last_clock_us_) * 1e-6f, 0.0f, 2.0f);
        last_clock_us_ = now_us;
        dt = std::clamp(dt, 0.004f, 0.040f);
        if (running_ && !finished_) {
            remain_s_ -= real_dt;
            if (remain_s_ <= 0.0f) {
                remain_s_ = 0.0f;
                running_ = false;
                finished_ = true;
                done_t_ = 0.0f;
                AudioSfxService::GetInstance().Play(SfxType::SINGING_BOWL);
            }
        }
        if (finished_) done_t_ += dt;
    }

    void onTouch(const TouchEvent& ev) override {
        if (ev.type != TouchType::TAP) return;
        // Top 4 quick-preset pills (1M / 3M / 5M / 10M)
        if (ev.y <= 78) {
            static constexpr int kPre[4] = {1, 3, 5, 10};
            int idx = std::clamp((ev.x - 24) / 108, 0, 3);
            total_s_ = static_cast<float>(kPre[idx] * 60);
            remain_s_ = total_s_;
            running_ = false;
            finished_ = false;
            AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, idx);
            return;
        }
        // Bottom row: -1M | Start/Pause | +1M
        if (ev.y >= 384) {
            if (ev.x < 138) {
                total_s_ = std::max(60.0f, total_s_ - 60.0f);
                if (!running_) remain_s_ = total_s_;
                else remain_s_ = std::min(remain_s_, total_s_);
                finished_ = false;
                AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, 0);
            } else if (ev.x > 342) {
                total_s_ = std::min(5400.0f, total_s_ + 60.0f);
                if (!running_) remain_s_ = total_s_;
                finished_ = false;
                AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, 1);
            } else {
                if (finished_) {
                    remain_s_ = total_s_;
                    finished_ = false;
                    running_ = true;
                } else {
                    running_ = !running_;
                }
                AudioSfxService::GetInstance().Play(SfxType::KEY_CLICK_BLUE, running_ ? 0 : 1);
            }
            return;
        }
        // Tap center dial to Start/Pause or Reset when done
        if (finished_) {
            remain_s_ = total_s_;
            finished_ = false;
            running_ = false;
            AudioSfxService::GetInstance().Play(SfxType::WOOD_CLACK, 0);
        } else {
            running_ = !running_;
            AudioSfxService::GetInstance().Play(SfxType::KEY_CLICK_BLUE, running_ ? 0 : 1);
        }
    }

    void onRender(Canvas480& fb) override {
        fb.ClearBlack();
        uint16_t amb_be = PackHexBe565(0xF59E0B);
        uint16_t wht_be = PackHexBe565(0xFFFFFF);

        // Top 4 quick-select preset chips: 1分 / 3分 / 5分 / 10分
        static constexpr int kPre[4] = {1, 3, 5, 10};
        static constexpr const char* kLbl[4] = {"1分", "3分", "5分", "10分"};
        for (int i = 0; i < 4; ++i) {
            float px = 26.0f + i * 110.0f;
            bool sel = (static_cast<int>(std::round(total_s_ / 60.0f)) == kPre[i]);
            if (sel) {
                fb.FillRRectVGradSmooth(px, 18.0f, 98.0f, 40.0f, 20.0f, {253, 211, 77},
                                        {217, 119, 6}, 255);
            } else {
                fb.FillRRectFast(px, 18.0f, 98.0f, 40.0f, 20.0f, PackHexBe565(0x161E2E), 255);
            }
            fb.DrawUtf8Text(static_cast<int>(px + 49.0f), 38, kLbl[i],
                            sel ? Rgb{8, 12, 20} : Rgb{210, 222, 238}, 250, true);
        }

        // Center Apple Watch amber countdown ring
        constexpr float cx = 240.0f, cy = 224.0f, R = 136.0f;
        float prog = std::clamp(remain_s_ / std::max(1.0f, total_s_), 0.0f, 1.0f);
        fb.FillCircleFast(cx, cy, R - 8.0f, PackHexBe565(0x070B12), 255);
        fb.DrawRingFast(cx, cy, R, 12.0f, PackHexBe565(0x1A2233), 255);
        if (prog > 0.005f) {
            float end_a = -kPi * 0.5f + kTwoPi * prog;
            fb.DrawRingArcFast(cx, cy, R, -kPi * 0.5f, end_a, 12.0f, amb_be, 255);
            fb.FillCircleFast(cx + std::cos(end_a) * R, cy + std::sin(end_a) * R, 7.0f, wht_be,
                              255);
        } else if (finished_) {
            uint8_t pa = static_cast<uint8_t>(140 + std::sin(done_t_ * 7.0f) * 100.0f);
            fb.DrawRingFast(cx, cy, R, 12.0f, PackHexBe565(0x34D399), pa);
        }

        // Big MM:SS countdown numerals
        int sec_i = static_cast<int>(std::ceil(remain_s_));
        char tbuf[16];
        std::snprintf(tbuf, sizeof(tbuf), "%02d:%02d", sec_i / 60, sec_i % 60);
        DrawBoldWatchStr(fb, cx, cy - 8.0f, tbuf, 1.30f, wht_be);
        fb.DrawUtf8Text(static_cast<int>(cx), static_cast<int>(cy + 50.0f),
                        finished_ ? "时间到" : (running_ ? "倒计时中" : "已就绪"),
                        finished_ ? Rgb{52, 211, 153} : Rgb{251, 191, 36}, 235, true);

        // Bottom controls: [-1分]  [开始/暂停]  [+1分]
        fb.FillRRectVGradSmooth(24.0f, 392.0f, 106.0f, 60.0f, 30.0f, {36, 46, 64}, {18, 24, 36},
                                255);
        fb.DrawUtf8Text(77, 422, "-1分", {232, 238, 246}, 250, true);

        Rgb mt = running_ ? Rgb{245, 158, 11} : Rgb{52, 211, 153};
        Rgb mb = running_ ? Rgb{180, 83, 9} : Rgb{16, 140, 98};
        fb.FillRRectVGradSmooth(142.0f, 392.0f, 196.0f, 60.0f, 30.0f, mt, mb, 255);
        fb.DrawUtf8Text(240, 422, finished_ ? "再来一次" : (running_ ? "暂停" : "开始"),
                        {255, 255, 255}, 255, true);

        fb.FillRRectVGradSmooth(350.0f, 392.0f, 106.0f, 60.0f, 30.0f, {36, 46, 64}, {18, 24, 36},
                                255);
        fb.DrawUtf8Text(403, 422, "+1分", {232, 238, 246}, 250, true);
    }

private:
    ToyContext ctx_{};
    int64_t last_clock_us_ = 0;
    float total_s_ = 180.0f;
    float remain_s_ = 180.0f;
    bool running_ = false;
    bool finished_ = false;
    float done_t_ = 0.0f;
};

// ============================================================================
// 20. counter（质感计数器）— WatchOS Tactile Tally Clicker with Spring Pop
// ============================================================================
class CounterToy : public ToyBase {
public:
    const char* id() const override { return "counter"; }
    const char* name() const override { return "计数器"; }
    ToyCategory category() const override { return ToyCategory::UTILITY; }

    void onEnter(const ToyContext& ctx) override {
        ctx_ = ctx;
        pop_spring_.Snap(1.0f);
        ripples_.clear();
    }

    void onUpdate(float dt, const ImuState& /*imu*/, float /*mic_rms*/) override {
        dt = std::clamp(dt, 0.004f, 0.035f);
        pop_spring_.Step(1.0f, dt, 24.0f, 0.55f);
        for (auto& r : ripples_) {
            r.r += 260.0f * dt;
            r.a -= 360.0f * dt;
        }
        ripples_.erase(std::remove_if(ripples_.begin(), ripples_.end(),
                                      [](const Ripple& r) { return r.a <= 3.0f; }),
                       ripples_.end());
    }

    void onTouch(const TouchEvent& ev) override {
        if (ev.type != TouchType::TAP) return;
        if (ev.y >= 384) {
            if (ev.x < 240) {
                if (count_ > 0) count_--;
                pop_spring_.Snap(0.88f);
                AudioSfxService::GetInstance().Play(SfxType::WOOD_CLACK, 0);
            } else {
                count_ = 0;
                pop_spring_.Snap(0.82f);
                AudioSfxService::GetInstance().Play(SfxType::ZERO_DING);
            }
            return;
        }
        // Tap anywhere on main face to increment +1!
        if (count_ < 9999) count_++;
        pop_spring_.Snap(1.20f);
        ripples_.push_back({108.0f, 225.0f});
        if (count_ > 0 && (count_ % 10 == 0)) {
            AudioSfxService::GetInstance().Play(SfxType::SCORE_CHIME);
        } else {
            AudioSfxService::GetInstance().Play(SfxType::KEY_THOCK_MAHJONG, 0);
        }
    }

    void onRender(Canvas480& fb) override {
        fb.ClearBlack();
        uint16_t acc_be = PackHexBe565(0x818CF8);
        uint16_t wht_be = PackHexBe565(0xFFFFFF);

        constexpr float cx = 240.0f, cy = 208.0f, R = 148.0f;
        for (const auto& r : ripples_) {
            fb.DrawRingFast(cx, cy, r.r, 4.0f, acc_be, static_cast<uint8_t>(r.a));
        }

        fb.DrawGlowFast(cx, cy, 90.0f, 175.0f, acc_be, 56);
        fb.FillCircleFast(cx, cy, R, PackHexBe565(0x0A0E1B), 255);
        fb.DrawRingFast(cx, cy, R, 10.0f, PackHexBe565(0x1E2540), 255);

        // Progress ring fills every 100 counts (or 10-step ring glow!)
        float prog = static_cast<float>(count_ % 100) / 100.0f;
        if (count_ > 0 && prog == 0.0f) prog = 1.0f;
        if (prog > 0.005f) {
            fb.DrawRingArcFast(cx, cy, R, -kPi * 0.5f, -kPi * 0.5f + kTwoPi * prog, 10.0f, acc_be,
                               255);
        }

        char cbuf[16];
        std::snprintf(cbuf, sizeof(cbuf), "%d", count_);
        float digit_scale = ((count_ >= 1000) ? 1.35f : 1.75f) * pop_spring_.pos;
        DrawBoldWatchStr(fb, cx, cy, cbuf, digit_scale, wht_be);

        // Bottom [-1] and [清零] frosted WatchOS pills
        fb.FillRRectVGradSmooth(28.0f, 392.0f, 196.0f, 62.0f, 31.0f, {36, 46, 64}, {18, 24, 36},
                                255);
        fb.DrawUtf8Text(126, 423, "-1", {235, 242, 250}, 250, true);

        fb.FillRRectVGradSmooth(256.0f, 392.0f, 196.0f, 62.0f, 31.0f, {58, 42, 82}, {28, 20, 44},
                                255);
        fb.DrawUtf8Text(354, 423, "清零", {235, 224, 255}, 250, true);
    }

private:
    struct Ripple {
        float r, a;
    };
    ToyContext ctx_{};
    int count_ = 0;
    Spring1D pop_spring_;
    std::vector<Ripple> ripples_;
};

// ============================================================================
// 21. hourglass（重力沙漏）— 4-Way Gravity Auto-Reset Titanium & Champagne-Gold Hourglass!
// Supports ALL 4 directions (0 / 90 / 180 / 270 deg): rotating to any new edge flips the
// hourglass upright AND automatically resets sand to 100%; 96 individual falling & splashing
// golden sand grains with ZERO rigid center line!
// ============================================================================
class HourglassToy : public ToyBase {
public:
    const char* id() const override { return "hourglass"; }
    const char* name() const override { return "重力沙漏"; }
    ToyCategory category() const override { return ToyCategory::CALM; }

    void onEnter(const ToyContext& ctx) override {
        ctx_ = ctx;
        duration_s_ = kDurs[dur_idx_];
        elapsed_s_ = 0.0f;
        top_frac_ = 1.0f;
        finished_ = false;
        last_clock_us_ = esp_timer_get_time();
        tilt_x_ = 0.0f;
        last_side_ = -1;
        cand_side_ = -1;
        cand_hold_s_ = 0.0f;
        reset_flash_ = 0.0f;
        spawn_acc_ = 0.0f;
        grains_.clear();
    }

    bool onMcpCommand(const std::string& cmd, const cJSON* params) override {
        if (cmd == "set_hourglass" && cJSON_IsObject(params)) {
            auto* v = cJSON_GetObjectItem(params, "value");
            if (cJSON_IsNumber(v) && v->valueint > 0) {
                float target_s = static_cast<float>(v->valueint) * 60.0f;
                int best_idx = 0;
                float best_diff = 1e9f;
                for (int i = 0; i < 6; ++i) {
                    float diff = std::fabs(kDurs[i] - target_s);
                    if (diff < best_diff) {
                        best_diff = diff;
                        best_idx = i;
                    }
                }
                dur_idx_ = best_idx;
                duration_s_ = kDurs[dur_idx_];
            }
            elapsed_s_ = 0.0f;
            top_frac_ = 1.0f;
            finished_ = false;
            last_clock_us_ = esp_timer_get_time();
            grains_.clear();
            reset_flash_ = 1.0f;
            AudioSfxService::GetInstance().Play(SfxType::SAND_RUSTLE);
            return true;
        }
        if (cmd == "reset") {
            elapsed_s_ = 0.0f;
            top_frac_ = 1.0f;
            finished_ = false;
            last_clock_us_ = esp_timer_get_time();
            grains_.clear();
            reset_flash_ = 1.0f;
            AudioSfxService::GetInstance().Play(SfxType::SAND_RUSTLE);
            return true;
        }
        return false;
    }

    void onUpdate(float dt, const ImuState& imu, float /*mic_rms*/) override {
        // Use exact 64-bit hardware esp_timer clock so 1/3/5/10/15/30 min NEVER drift at any FPS!
        int64_t now_us = esp_timer_get_time();
        if (last_clock_us_ == 0) last_clock_us_ = now_us;
        float real_dt = std::clamp(static_cast<float>(now_us - last_clock_us_) * 1e-6f, 0.0f, 1.0f);
        last_clock_us_ = now_us;

        dt = std::clamp(dt, 0.004f, 0.040f);
        time_ += real_dt;
        if (reset_flash_ > 0.0f) reset_flash_ = std::max(0.0f, reset_flash_ - dt * 2.5f);
        tilt_x_ += (std::clamp(imu.raw_gx, -0.70f, 0.70f) - tilt_x_) * std::min(1.0f, dt * 10.0f);

        // Detect ANY of the 4 physical upright orientations (UP_0 / RIGHT_90 / DOWN_180 / LEFT_270).
        // Whenever rotated to a different edge (held >= 0.22s), auto-reset hourglass to 100% full!
        int cur_side = -1;
        switch (imu.orientation) {
            case DeviceOrientation::UP_0: cur_side = 0; break;
            case DeviceOrientation::RIGHT_90: cur_side = 1; break;
            case DeviceOrientation::DOWN_180: cur_side = 2; break;
            case DeviceOrientation::LEFT_270: cur_side = 3; break;
            default: cur_side = -1; break;  // flat on desk: keep current side & keep running!
        }

        if (cur_side >= 0) {
            if (last_side_ < 0) {
                last_side_ = cur_side;
                cand_side_ = cur_side;
                cand_hold_s_ = 0.0f;
            } else if (cur_side == last_side_) {
                cand_side_ = last_side_;
                cand_hold_s_ = 0.0f;
            } else if (cur_side == cand_side_) {
                cand_hold_s_ += real_dt;
                if (cand_hold_s_ >= 0.22f) {
                    last_side_ = cur_side;
                    cand_hold_s_ = 0.0f;
                    // Seamless 4-way flip reset!
                    elapsed_s_ = 0.0f;
                    top_frac_ = 1.0f;
                    finished_ = false;
                    grains_.clear();
                    spawn_acc_ = 0.0f;
                    reset_flash_ = 1.0f;
                    AudioSfxService::GetInstance().Play(SfxType::SAND_RUSTLE);
                }
            } else {
                cand_side_ = cur_side;
                cand_hold_s_ = 0.0f;
            }
        }

        // Exact hardware-clock sand progression (1.0x in Earth gravity; pauses in zero-G!)
        float flow_rate = (imu.gravity_scale > 0.05f) ? 1.0f : 0.0f;
        bool flowing = false;
        if (!finished_ && flow_rate > 0.0f) {
            elapsed_s_ += real_dt * flow_rate;
            if (elapsed_s_ >= duration_s_) {
                elapsed_s_ = duration_s_;
                top_frac_ = 0.0f;
                finished_ = true;
                AudioSfxService::GetInstance().Play(SfxType::SINGING_BOWL);
            } else {
                top_frac_ = std::clamp(1.0f - elapsed_s_ / duration_s_, 0.0f, 1.0f);
                flowing = true;
            }
        }
        flowing_now_ = flowing;

        // Spawn 96 organic cascading golden sand grains directly from the glass neck (ZERO solid line!)
        float bot_frac = 1.0f - top_frac_;
        float bot_sand_h = (kBotY - kCy - 12.0f) * std::pow(bot_frac, 0.62f);
        float mound_y = kBotY - 12.0f - bot_sand_h;
        if (flowing) {
            spawn_acc_ += dt;
            while (spawn_acc_ >= 0.0085f && grains_.size() < 96) {
                spawn_acc_ -= 0.0085f;
                grains_.push_back({kCx + RandRange(-3.6f, 3.6f), kCy - 1.0f + RandRange(0.0f, 4.0f),
                                   RandRange(-16.0f, 16.0f) + tilt_x_ * 38.0f,
                                   RandRange(72.0f, 138.0f), 1.0f, RandRange(1.6f, 2.5f), false,
                                   static_cast<uint8_t>(esp_random() % 3)});
            }
        }

        float grav = 420.0f * std::max(0.25f, flow_rate);
        for (auto& g : grains_) {
            g.vy += grav * dt;
            g.vx += tilt_x_ * 90.0f * dt;
            g.x += g.vx * dt;
            g.y += g.vy * dt;
            g.life -= dt * (g.splashed ? 2.6f : 0.75f);
            if (!g.splashed && g.y >= mound_y) {
                g.splashed = true;
                g.y = mound_y;
                g.vx = RandRange(-76.0f, 76.0f);
                g.vy = -RandRange(26.0f, 72.0f);
                g.life = 0.34f;
            }
            if (g.y > kBotY - 6.0f) g.life = 0.0f;
        }
        grains_.erase(std::remove_if(grains_.begin(), grains_.end(),
                                     [](const Grain& g) { return g.life <= 0.0f; }),
                      grains_.end());
    }

    void onTouch(const TouchEvent& ev) override {
        if (ev.type != TouchType::TAP) return;
        // Tap top/bottom bar to cycle 1 / 3 / 5 / 10 / 15 / 30 min, or tap center glass to reset sand!
        if (ev.y >= 412 || ev.y <= 56) {
            dur_idx_ = (dur_idx_ + 1) % kNumDurs;
            duration_s_ = kDurs[dur_idx_];
            elapsed_s_ = 0.0f;
            top_frac_ = 1.0f;
            finished_ = false;
            last_clock_us_ = esp_timer_get_time();
            grains_.clear();
            reset_flash_ = 0.8f;
            AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, dur_idx_);
        } else {
            elapsed_s_ = 0.0f;
            top_frac_ = 1.0f;
            finished_ = false;
            last_clock_us_ = esp_timer_get_time();
            grains_.clear();
            reset_flash_ = 0.8f;
            AudioSfxService::GetInstance().Play(SfxType::SAND_RUSTLE);
        }
    }

    void onRender(Canvas480& fb) override {
        fb.ClearBlack();
        uint16_t* dst = fb.Buffer();
        if (dst == nullptr) return;

        uint16_t sand_bright = PackHexBe565(0xFEF08A);
        uint16_t sand_mid = PackHexBe565(0xF59E0B);
        uint16_t sand_deep = PackHexBe565(0xD97706);
        uint16_t glass_hi = PackHexBe565(0x94A3B8);
        uint16_t glass_lo = PackHexBe565(0x475569);
        uint16_t wht_be = PackHexBe565(0xFFFFFF);

        auto bulb_half_w = [&](float py) -> float {
            float dy = std::fabs(py - kCy) / (kCy - kTopY);
            float s = std::sin(std::min(1.0f, dy) * kPi * 0.60f);
            return kNeckW + (kMaxW - kNeckW) * std::pow(s, 0.76f);
        };

        float top_sand_h = (kCy - kTopY - 12.0f) * std::pow(top_frac_, 0.62f);
        float bot_frac = 1.0f - top_frac_;
        float bot_sand_h = (kBotY - kCy - 12.0f) * std::pow(bot_frac, 0.62f);

        // Warm golden aura behind center waist (pulses softly when rotated & reset!)
        fb.BlitGlow(kCx, kCy, 165.0f, {245, 158, 11},
                    static_cast<uint8_t>(42.0f + reset_flash_ * 95.0f));

        for (int py = static_cast<int>(kTopY); py <= static_cast<int>(kBotY); ++py) {
            float fpy = static_cast<float>(py);
            float hw = bulb_half_w(fpy);
            fb.FillHLineSpanAA(kCx - hw, kCx + hw, py, PackHexBe565(0x090F1B), 255);

            auto draw_sand_span = [&](float x0, float x1, float v_shade, bool crest) {
                if (x1 - x0 < 1.0f) return;
                int ix0 = std::max(0, static_cast<int>(std::floor(x0)));
                int ix1 = std::min(479, static_cast<int>(std::ceil(x1)));
                uint16_t* row = dst + py * 480;
                float inv_w = 1.0f / std::max(4.0f, hw);
                for (int px = ix0; px <= ix1; ++px) {
                    float nx = (static_cast<float>(px) - kCx) * inv_w;
                    float light = 0.74f + 0.30f * (1.0f - std::fabs(nx + 0.22f)) + v_shade * 0.24f;
                    if (crest) light += 0.20f;
                    uint32_t h = static_cast<uint32_t>((px >> 1) * 374761393u + (py >> 1) * 668265263u);
                    h = (h ^ (h >> 13)) * 1274126177u;
                    float grain = (static_cast<float>((h >> 24) & 31u) - 15.0f) * 0.0085f;
                    float lv = std::clamp(light + grain, 0.38f, 1.18f);
                    int r = std::clamp(static_cast<int>(246.0f * lv), 0, 255);
                    int g = std::clamp(static_cast<int>(184.0f * lv * lv * 0.92f), 0, 255);
                    int b = std::clamp(static_cast<int>(64.0f * lv * lv * 0.85f), 0, 255);
                    row[px] = PackBe565(static_cast<uint8_t>(r), static_cast<uint8_t>(g),
                                        static_cast<uint8_t>(b));
                }
            };

            // Top chamber sand (tilts with gravity + concave funnel vortex while draining!)
            if (py < static_cast<int>(kCy) && top_frac_ > 0.004f) {
                float dist_neck = kCy - fpy;
                float tilt_shift = tilt_x_ * 20.0f;
                float max_h = top_sand_h + std::fabs(tilt_shift);
                if (dist_neck <= max_h) {
                    float shw = std::max(0.0f, hw - 4.5f);
                    float left_h = top_sand_h - tilt_shift;
                    float right_h = top_sand_h + tilt_shift;
                    float x_left = kCx - shw;
                    float x_right = kCx + shw;
                    if (dist_neck > std::min(left_h, right_h)) {
                        if (left_h < right_h) {
                            float frac = (dist_neck - left_h) / std::max(0.5f, right_h - left_h);
                            x_left = kCx - shw + frac * (2.0f * shw);
                        } else {
                            float frac = (dist_neck - right_h) / std::max(0.5f, left_h - right_h);
                            x_right = kCx + shw - frac * (2.0f * shw);
                        }
                    }
                    float dip_h = flowing_now_ ? std::min(16.0f, top_sand_h * 0.35f) : 0.0f;
                    float v_s = std::clamp(dist_neck / std::max(1.0f, top_sand_h), 0.0f, 1.0f);
                    bool crest = (dist_neck > top_sand_h - 4.0f);
                    if (dip_h > 1.5f && dist_neck > top_sand_h - dip_h) {
                        float hole_w = shw * 0.42f *
                                       ((dist_neck - (top_sand_h - dip_h)) / dip_h);
                        draw_sand_span(x_left, std::min(x_right, kCx - hole_w), v_s, crest);
                        draw_sand_span(std::max(x_left, kCx + hole_w), x_right, v_s, crest);
                    } else {
                        draw_sand_span(x_left, x_right, v_s, crest);
                    }
                }
            }

            // Bottom chamber sand (smooth conical mound with tilted apex!)
            if (py > static_cast<int>(kCy) && bot_frac > 0.004f) {
                float from_bot = kBotY - fpy;
                if (from_bot <= bot_sand_h) {
                    float shw = std::max(0.0f, hw - 4.5f);
                    float mound_t = std::clamp(1.0f - (from_bot / std::max(1.0f, bot_sand_h)), 0.0f, 1.0f);
                    float cone_w = std::min(shw, std::max(4.0f, shw * std::pow(mound_t, 0.58f) * 1.18f));
                    float apex_shift = tilt_x_ * 14.0f * (1.0f - mound_t);
                    float x0 = std::max(kCx - shw, kCx + apex_shift - cone_w);
                    float x1 = std::min(kCx + shw, kCx + apex_shift + cone_w);
                    float v_s = std::clamp(from_bot / std::max(1.0f, bot_sand_h), 0.0f, 1.0f);
                    draw_sand_span(x0, x1, v_s, from_bot > bot_sand_h - 4.5f);
                }
            }

            // Precision sapphire glass outer wall edges
            fb.FillHLineSpanAA(kCx - hw - 2.4f, kCx - hw + 1.2f, py, glass_hi, 235);
            fb.FillHLineSpanAA(kCx + hw - 1.2f, kCx + hw + 2.4f, py, glass_lo, 225);
        }

        // Pure organic falling & splashing golden sand grains (ZERO rigid vertical line!)
        for (const auto& g : grains_) {
            uint8_t ga = static_cast<uint8_t>(std::clamp(g.life * 290.0f, 0.0f, 255.0f));
            uint16_t gc = g.splashed ? sand_bright
                                     : ((g.tone == 0) ? sand_bright
                                                      : ((g.tone == 1) ? sand_mid : sand_deep));
            fb.FillCircleFast(g.x, g.y, g.splashed ? (g.rad * 0.78f) : g.rad, gc, ga);
        }

        // Apple Watch curved glass specular reflections
        fb.DrawQuadBezierSmooth(kCx - 116.0f, 102.0f, kCx - 112.0f, 148.0f, kCx - 64.0f, 188.0f,
                                1.6f, 3.2f, 1.2f, wht_be, 118);
        fb.DrawQuadBezierSmooth(kCx - 64.0f, 292.0f, kCx - 112.0f, 332.0f, kCx - 116.0f, 378.0f,
                                1.2f, 3.0f, 1.5f, wht_be, 92);
        fb.DrawQuadBezierSmooth(kCx + 114.0f, 112.0f, kCx + 110.0f, 152.0f, kCx + 76.0f, 182.0f,
                                1.0f, 1.8f, 0.8f, PackHexBe565(0x94A3B8), 72);

        // Machined brushed-titanium top & bottom Apple Watch end-caps
        fb.FillRRectVGradSmooth(84.0f, 44.0f, 312.0f, 18.0f, 9.0f, {178, 190, 208}, {58, 70, 90}, 255);
        fb.FillRRectVGradSmooth(84.0f, 418.0f, 312.0f, 18.0f, 9.0f, {178, 190, 208}, {58, 70, 90}, 255);
        fb.FillHLineSpanAA(96.0f, 384.0f, 46, wht_be, 120);
        fb.FillHLineSpanAA(96.0f, 384.0f, 420, wht_be, 110);

        // Minimalist countdown digits at top & clean duration label at bottom (zero hint clutter!)
        float rem_s = std::max(0.0f, duration_s_ - elapsed_s_);
        int ri = static_cast<int>(std::ceil(rem_s));
        char tbuf[16];
        std::snprintf(tbuf, sizeof(tbuf), "%02d:%02d", ri / 60, ri % 60);
        fb.DrawUtf8Text(240, 22, tbuf, {254, 240, 138}, 250, true);

        char hbuf[16];
        std::snprintf(hbuf, sizeof(hbuf), "%d 分钟", static_cast<int>(duration_s_ / 60.0f));
        fb.DrawUtf8Text(240, 456, hbuf, {180, 195, 215}, 215, true);
    }

private:
    static constexpr float kCx = 240.0f;
    static constexpr float kCy = 240.0f;
    static constexpr float kTopY = 60.0f;
    static constexpr float kBotY = 420.0f;
    static constexpr float kMaxW = 142.0f;
    static constexpr float kNeckW = 10.5f;

    struct Grain {
        float x, y, vx, vy, life, rad;
        bool splashed;
        uint8_t tone;
    };
    static constexpr int kNumDurs = 6;
    static constexpr float kDurs[kNumDurs] = {60.0f, 180.0f, 300.0f, 600.0f, 900.0f, 1800.0f};
    ToyContext ctx_{};
    int64_t last_clock_us_ = 0;
    float duration_s_ = 60.0f;
    float elapsed_s_ = 0.0f;
    bool finished_ = false;
    int dur_idx_ = 0;
    float top_frac_ = 1.0f;
    int last_side_ = -1;
    int cand_side_ = -1;
    float cand_hold_s_ = 0.0f;
    float reset_flash_ = 0.0f;
    bool flowing_now_ = false;
    float tilt_x_ = 0.0f;
    float time_ = 0.0f;
    float spawn_acc_ = 0.0f;
    std::vector<Grain> grains_;
};

std::unique_ptr<ToyBase> CreateStopwatchToy() { return std::make_unique<StopwatchToy>(); }
std::unique_ptr<ToyBase> CreateTimerToy() { return std::make_unique<TimerToy>(); }
std::unique_ptr<ToyBase> CreateCounterToy() { return std::make_unique<CounterToy>(); }
std::unique_ptr<ToyBase> CreateHourglassToy() { return std::make_unique<HourglassToy>(); }

}  // namespace eggo
