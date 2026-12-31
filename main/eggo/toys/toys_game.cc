#include "eggo/audio_sfx.h"
#include "eggo/gfx.h"
#include "eggo/settings_store.h"
#include "eggo/toy_base.h"

#include <esp_heap_caps.h>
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
inline float Rand01() { return static_cast<float>(esp_random() & 0xFFFFu) / 65535.0f; }
inline float RandRange(float lo, float hi) { return lo + (hi - lo) * Rand01(); }

constexpr Rgb kMacaronColors[6] = {
    {255, 148, 168},
    {255, 212, 128},
    {140, 232, 185},
    {135, 206, 255},
    {198, 162, 255},
    {255, 175, 132},
};
}  // namespace

// ============================================================================
// 14. water_ring（怀旧水压套圈机）— Flagship Edition
// True 2D underwater buoyancy + drag + continuous nozzle jet velocity field,
// 2 glossy translucent glass pegs + 10 tumbling 3D macaron rings + stacking + fireworks
// ============================================================================
class WaterRingToy : public ToyBase {
public:
    const char* id() const override { return "water_ring"; }
    const char* name() const override { return "水压套圈"; }
    ToyCategory category() const override { return ToyCategory::GAME; }

    void onEnter(const ToyContext& ctx) override {
        ctx_ = ctx;
        ResetRings();
    }

    void onUpdate(float dt, const ImuState& imu, float /*mic_rms*/) override {
        dt = std::clamp(dt, 0.004f, 0.030f);
        time_ += dt;

        // Continuous press-and-hold nozzle jet stream!
        if (left_held_) {
            left_jet_flash_ = 1.0f;
            ApplyJetStream(0, dt, false);
        } else {
            left_jet_flash_ = std::max(0.0f, left_jet_flash_ - dt * 3.8f);
        }
        if (right_held_) {
            right_jet_flash_ = 1.0f;
            ApplyJetStream(1, dt, false);
        } else {
            right_jet_flash_ = std::max(0.0f, right_jet_flash_ - dt * 3.8f);
        }
        if (jet_sfx_cd_ > 0.0f) jet_sfx_cd_ -= dt;

        // Underwater gravity + lateral tilt steering (responsive even at gentle angles)
        float g_scale = std::max(0.20f, imu.gravity_scale);
        float gx = (imu.gravity_x * 360.0f + imu.linear_ax * 220.0f) * g_scale;
        float gy = (155.0f + imu.gravity_y * 145.0f) * g_scale;

        int hooked_now = 0;
        for (int i = 0; i < kNumRings; ++i) {
            auto& r = rings_[i];
            if (r.peg >= 0) {
                float px = kPegX[r.peg];
                float target_y = kPegBaseY - 12.0f - r.stack_slot * 12.5f;
                r.x += (px - r.x) * std::min(1.0f, dt * 18.0f);
                r.y += (target_y - r.y) * std::min(1.0f, dt * 13.0f);
                // Smoothly flatten stacked rings horizontally onto the peg
                r.rot += (0.0f - r.rot) * std::min(1.0f, dt * 10.0f);
                r.vx *= 0.78f;
                r.vy *= 0.78f;
                hooked_now++;
                continue;
            }

            // Buoyancy + lateral water drift + subtle water current wave
            r.vx += (gx + std::sin(time_ * 2.2f + r.y * 0.03f) * 14.0f) * dt;
            r.vy += gy * dt;

            // Hydrodynamic drag (velocity-proportional + quadratic feel)
            float drag_x = std::pow(0.952f, dt * 60.0f);
            float drag_y = std::pow(0.958f, dt * 60.0f);
            r.vx *= drag_x;
            r.vy *= drag_y;
            r.x += r.vx * dt;
            r.y += r.vy * dt;

            // 3D tumbling spin in water currents
            r.rot_vel *= std::pow(0.94f, dt * 60.0f);
            r.rot_vel += (r.vx * 0.015f - r.rot * 1.4f) * dt;
            r.rot += r.rot_vel * dt;

            // Soft ring-to-ring repulsion so rings spread organically at tank floor
            for (int j = i + 1; j < kNumRings; ++j) {
                auto& o = rings_[j];
                if (o.peg >= 0) continue;
                float dx = o.x - r.x, dy = o.y - r.y;
                float d2 = dx * dx + dy * dy;
                constexpr float kMinD = 24.0f;
                if (d2 < kMinD * kMinD && d2 > 0.2f) {
                    float d = std::sqrt(d2);
                    float push = (kMinD - d) * 0.35f;
                    float ux = dx / d, uy = dy / d;
                    r.x -= ux * push;
                    r.y -= uy * push;
                    o.x += ux * push;
                    o.y += uy * push;
                }
            }

            // Tank bounds
            constexpr float kLeft = 36.0f, kRight = 444.0f, kTop = 62.0f, kBot = 376.0f;
            if (r.x < kLeft) { r.x = kLeft; r.vx = std::fabs(r.vx) * 0.52f; }
            if (r.x > kRight) { r.x = kRight; r.vx = -std::fabs(r.vx) * 0.52f; }
            if (r.y < kTop) { r.y = kTop; r.vy = std::fabs(r.vy) * 0.45f; }
            if (r.y > kBot) { r.y = kBot; r.vy = -std::fabs(r.vy) * 0.30f; }

            // Thread onto either slender glass peg while descending over the rounded tip!
            if (r.vy > -18.0f) {
                for (int p = 0; p < 2; ++p) {
                    float dx = std::fabs(r.x - kPegX[p]);
                    if (dx < 17.5f && r.y >= kPegTopY - 10.0f && r.y <= kPegBaseY - 14.0f) {
                        r.peg = p;
                        r.stack_slot = peg_count_[p]++;
                        hooked_now++;
                        SpawnSparks(kPegX[p], r.y, 10, kMacaronColors[r.color_idx % 6]);
                        AudioSfxService::GetInstance().Play(SfxType::PENTATONIC_NOTE,
                                                            (hooked_now - 1) % 8);
                        break;
                    }
                }
            }
        }

        // Trigger fireworks celebration when all 10 rings are stacked!
        if (hooked_now == kNumRings && score_ < kNumRings) {
            win_timer_ = 2.8f;
            AudioSfxService::GetInstance().Play(SfxType::SCORE_CHIME);
            SpawnSparks(158.0f, 190.0f, 24, {255, 224, 130});
            SpawnSparks(322.0f, 190.0f, 24, {130, 240, 255});
        }
        score_ = hooked_now;

        if (win_timer_ > 0.0f) {
            win_timer_ -= dt;
            fw_acc_ += dt;
            if (fw_acc_ >= 0.45f) {
                fw_acc_ = 0.0f;
                SpawnSparks(RandRange(90.0f, 390.0f), RandRange(90.0f, 230.0f), 16,
                            kMacaronColors[esp_random() % 6]);
            }
        }

        // Shake strongly to release all rings and start fresh
        if (imu.is_shaking && imu.shake_intensity > 0.44f && score_ > 0) {
            ResetRings();
            AudioSfxService::GetInstance().Play(SfxType::WATER_BUBBLE);
        }

        // Update rising jet bubbles
        for (auto& b : bubbles_) {
            b.x += (b.vx + std::sin(time_ * 7.0f + b.y * 0.05f) * 18.0f) * dt;
            b.y += b.vy * dt;
            b.vy *= 0.992f;
            b.life -= dt;
        }
        bubbles_.erase(std::remove_if(bubbles_.begin(), bubbles_.end(),
                                      [](const Bubble& b) { return b.life <= 0.0f || b.y < 52.0f; }),
                       bubbles_.end());

        // Update celebration sparks
        for (auto& sp : sparks_) {
            sp.x += sp.vx * dt;
            sp.y += sp.vy * dt;
            sp.vy += 120.0f * dt;
            sp.vx *= 0.95f;
            sp.life -= dt;
        }
        sparks_.erase(std::remove_if(sparks_.begin(), sparks_.end(),
                                     [](const Spark& s) { return s.life <= 0.0f; }),
                      sparks_.end());
    }

    void onTouch(const TouchEvent& ev) override {
        if (ev.type == TouchType::DOWN) {
            if (ev.y >= 345) {
                bool is_left = (ev.x < 240);
                if (is_left) left_held_ = true;
                else right_held_ = true;
                ApplyJetStream(is_left ? 0 : 1, 0.016f, true);
            } else if (score_ >= kNumRings) {
                ResetRings();
            }
        } else if (ev.type == TouchType::UP) {
            left_held_ = false;
            right_held_ = false;
        }
    }

    void onRender(Canvas480& fb) override {
        fb.ClearBlack();
        Rgb water = {52, 210, 238};
        Rgb pri = UnpackRgb(ctx_.primary_rgb);
        uint16_t water_be = PackBe565(water.r, water.g, water.b);
        uint16_t wht_be = PackHexBe565(0xFFFFFF);

        // WatchOS deep ocean sapphire glass tank with Retina-AA metallic bezel & glossy top glint
        fb.FillRRectVGradSmooth(16.0f, 46.0f, 448.0f, 352.0f, 26.0f, {72, 165, 195}, {20, 68, 92},
                                255);
        fb.FillRRectVGradSmooth(19.0f, 49.0f, 442.0f, 346.0f, 23.0f, {10, 48, 72}, {3, 18, 30},
                                255);
        // Subtle top glass specular reflection bar
        fb.FillRRectFast(44.0f, 56.0f, 392.0f, 4.0f, 2.0f, wht_be, 42);

        if (left_jet_flash_ > 0.05f) {
            fb.DrawGlowFast(110.0f, 366.0f, 16.0f, 82.0f, water_be,
                            static_cast<uint8_t>(left_jet_flash_ * 120.0f));
        }
        if (right_jet_flash_ > 0.05f) {
            fb.DrawGlowFast(370.0f, 366.0f, 16.0f, 82.0f, water_be,
                            static_cast<uint8_t>(right_jet_flash_ * 120.0f));
        }

        // Nozzle vents
        fb.FillRRectFast(82.0f, 386.0f, 52.0f, 8.0f, 4.0f, water_be,
                         static_cast<uint8_t>(115 + left_jet_flash_ * 135.0f));
        fb.FillRRectFast(346.0f, 386.0f, 52.0f, 8.0f, 4.0f, water_be,
                         static_cast<uint8_t>(115 + right_jet_flash_ * 135.0f));

        // Two crisp translucent glass target pegs
        for (int p = 0; p < 2; ++p) {
            float px = kPegX[p];
            fb.FillRRectFast(px - 6.0f, kPegTopY, 12.0f, kPegBaseY - kPegTopY, 6.0f,
                             PackHexBe565(0x23768C), 215);
            fb.DrawHairlineV(static_cast<int>(px - 2.0f), static_cast<int>(kPegTopY + 4),
                             static_cast<int>(kPegBaseY - 4), {220, 252, 255}, 215);
            fb.FillCircleFast(px, kPegTopY + 3.0f, 5.5f, PackHexBe565(0xE1FCFF), 250);
            fb.FillRRectFast(px - 28.0f, kPegBaseY - 4.0f, 56.0f, 12.0f, 6.0f,
                             PackHexBe565(0x1A6B7D), 235);
        }

        // Crisp glossy rising jet bubbles (fast scanline circles!)
        for (const auto& b : bubbles_) {
            uint8_t a = static_cast<uint8_t>(std::clamp(b.life * 210.0f, 0.0f, 195.0f));
            fb.FillCircleFast(b.x, b.y, b.r, PackHexBe565(0xBAE6FD), a / 2);
            fb.DrawRingFast(b.x, b.y, b.r, 1.5f, wht_be, a);
        }

        // 10 crisp 3D-tumbling macaron rings (fast scanline ellipses & rings!)
        uint16_t bg_be = PackHexBe565(0x062030);
        for (const auto& r : rings_) {
            Rgb col = kMacaronColors[r.color_idx % 6];
            uint16_t cbe = PackBe565(col.r, col.g, col.b);
            if (r.peg >= 0) {
                fb.FillEllipseFast(r.x, r.y, 22.0f, 7.5f, cbe, 255);
                fb.FillEllipseFast(r.x, r.y, 12.0f, 3.8f, bg_be, 255);
                fb.FillHLine(static_cast<int>(r.x - 14), static_cast<int>(r.x - 4),
                             static_cast<int>(r.y - 3), wht_be);
            } else {
                float squeeze = 0.48f + 0.52f * std::fabs(std::cos(r.rot));
                float rx = 18.0f;
                float ry = 18.0f * squeeze;
                if (squeeze > 0.86f) {
                    fb.DrawRingFast(r.x, r.y, 16.5f, 5.8f, cbe, 255);
                    fb.FillCircleFast(r.x - 9.0f, r.y - 10.0f, 2.5f, wht_be, 220);
                } else {
                    fb.FillEllipseFast(r.x, r.y, rx, ry, cbe, 255);
                    fb.FillEllipseFast(r.x, r.y, rx * 0.54f, ry * 0.50f, bg_be, 255);
                    fb.FillCircleFast(r.x - rx * 0.45f, r.y - ry * 0.35f, 2.5f, wht_be, 220);
                }
            }
        }

        // Celebration sparks
        for (const auto& sp : sparks_) {
            uint8_t a = static_cast<uint8_t>(std::clamp(sp.life * 340.0f, 0.0f, 255.0f));
            fb.FillCircleFast(sp.x, sp.y, 4.0f, PackBe565(sp.col.r, sp.col.g, sp.col.b), a);
        }

        // Apple Watch SF-Rounded score HUD
        char sbuf[16];
        std::snprintf(sbuf, sizeof(sbuf), "%02d/%02d", score_, kNumRings);
        fb.DrawWatchDigits(240.0f, 22.0f, sbuf, 22.0f, 2.8f,
                           score_ == kNumRings ? Rgb{135, 255, 195} : Rgb{255, 255, 255}, water,
                           245);
        if (score_ == kNumRings) {
            fb.DrawUtf8Text(240, 108, "通关!", {255, 248, 210}, 240, true);
        }

        // Sleek WatchOS frosted glass jet trigger pads (fast Retina-AA bordered pill!)
        auto draw_jet_btn = [&](float x, float flash, const char* lbl) {
            Rgb c = LerpRgb(water, pri, 0.35f);
            Rgb bd = LerpRgb(c, {255, 255, 255}, flash * 0.55f);
            Rgb top_c = LerpRgb(ScaleRgb(c, 0.24f), {255, 255, 255}, flash * 0.40f);
            Rgb bot_c = ScaleRgb(c, 0.12f + flash * 0.25f);
            fb.FillRRectFast(x - 1.5f, 408.5f, 201.0f, 59.0f, 23.5f, PackBe565(bd.r, bd.g, bd.b),
                             255);
            fb.FillRRectVGradSmooth(x, 410.0f, 198.0f, 56.0f, 22.0f, top_c, bot_c, 255);
            fb.DrawUtf8Text(static_cast<int>(x + 99), 438, lbl, {255, 255, 255}, 250, true);
        };
        draw_jet_btn(22, left_jet_flash_, "左喷流");
        draw_jet_btn(260, right_jet_flash_, "右喷流");
    }

private:
    static constexpr int kNumRings = 10;
    static constexpr float kPegX[2] = {156.0f, 324.0f};
    static constexpr float kPegTopY = 172.0f;
    static constexpr float kPegBaseY = 336.0f;

    struct Ring {
        float x, y, vx, vy, rot, rot_vel;
        int color_idx;
        int peg;
        int stack_slot;
    };
    struct Bubble {
        float x, y, vx, vy, r, life;
    };
    struct Spark {
        float x, y, vx, vy, life;
        Rgb col;
    };

    void ResetRings() {
        peg_count_[0] = peg_count_[1] = 0;
        score_ = 0;
        win_timer_ = 0.0f;
        left_held_ = right_held_ = false;
        for (int i = 0; i < kNumRings; ++i) {
            rings_[i] = {RandRange(52.0f, 428.0f), RandRange(285.0f, 368.0f),
                         RandRange(-24.0f, 24.0f), 0.0f, RandRange(0.0f, 3.14f), 0.0f,
                         i % 6, -1, 0};
        }
        bubbles_.clear();
        sparks_.clear();
    }

    void SpawnSparks(float x, float y, int n, Rgb col) {
        for (int i = 0; i < n && sparks_.size() < 64; ++i) {
            float a = RandRange(0.0f, 6.2831853f);
            float sp = RandRange(70.0f, 220.0f);
            sparks_.push_back({x, y, std::cos(a) * sp, std::sin(a) * sp - 40.0f,
                               RandRange(0.45f, 0.95f), col});
        }
    }

    // Real 2D nozzle jet velocity field (supports both snappy tap burst and continuous hold!)
    void ApplyJetStream(int side, float dt, bool initial_burst) {
        float jet_x = (side == 0) ? 108.0f : 372.0f;
        float jet_y = 386.0f;
        float inward = (side == 0) ? 1.0f : -1.0f;

        if (initial_burst || jet_sfx_cd_ <= 0.0f) {
            jet_sfx_cd_ = 0.24f;
            AudioSfxService::GetInstance().Play(SfxType::WATER_BUBBLE);
        }

        float strength = initial_burst ? 1.0f : (dt * 12.5f);
        for (auto& r : rings_) {
            if (r.peg >= 0) continue;
            float dx = r.x - jet_x;
            float dy = jet_y - r.y;  // positive upward from nozzle
            if (dy < -10.0f || dy > 320.0f) continue;
            // Cone widens upward
            float cone_w = 88.0f + dy * 0.42f;
            if (std::fabs(dx) < cone_w) {
                float horiz_f = 1.0f - std::fabs(dx) / cone_w;
                float vert_f = 1.0f - dy / 340.0f;
                float p = horiz_f * vert_f;
                // Strong upward plume + gentle inward vortex curl near top
                r.vy -= (280.0f + 260.0f * p) * strength;
                r.vx += (inward * (72.0f + dy * 0.28f) + dx * 0.45f) * p * strength;
                r.rot_vel += (inward * 6.5f + RandRange(-3.0f, 3.0f)) * p * strength;
            }
        }

        int num_bub = initial_burst ? 10 : ((esp_random() % 3 == 0) ? 2 : 1);
        for (int i = 0; i < num_bub && bubbles_.size() < 56; ++i) {
            bubbles_.push_back({jet_x + RandRange(-20.0f, 20.0f), jet_y - RandRange(2.0f, 12.0f),
                                inward * RandRange(8.0f, 46.0f) + RandRange(-24.0f, 24.0f),
                                RandRange(-290.0f, -165.0f), RandRange(3.2f, 7.6f),
                                RandRange(0.75f, 1.45f)});
        }
    }

    ToyContext ctx_{};
    std::array<Ring, kNumRings> rings_{};
    int peg_count_[2] = {0, 0};
    int score_ = 0;
    float time_ = 0.0f;
    float win_timer_ = 0.0f;
    float fw_acc_ = 0.0f;
    float left_jet_flash_ = 0.0f;
    float right_jet_flash_ = 0.0f;
    bool left_held_ = false;
    bool right_held_ = false;
    float jet_sfx_cd_ = 0.0f;
    std::vector<Bubble> bubbles_;
    std::vector<Spark> sparks_;
};

// ============================================================================
// 15. gravity_catch（重力接接乐）
// 30-second tilt arcade: control glowing tray at bottom to catch falling colorful stars,
// pentatonic ascending chime per catch, high score in NVS, shake to instantly restart
// ============================================================================
class GravityCatchToy : public ToyBase {
public:
    const char* id() const override { return "gravity_catch"; }
    const char* name() const override { return "重力接接乐"; }
    ToyCategory category() const override { return ToyCategory::GAME; }

    void onEnter(const ToyContext& ctx) override {
        ctx_ = ctx;
        high_score_ = SettingsStore::GetInstance().GetConfig().catch_high_score;
        StartNewRound();
    }

    void onUpdate(float dt, const ImuState& imu, float /*mic_rms*/) override {
        dt = std::clamp(dt, 0.004f, 0.033f);

        if (game_over_) {
            if (imu.is_shaking && imu.shake_intensity > 0.32f) {
                StartNewRound();
            }
            return;
        }

        // Countdown 30 seconds
        time_left_ -= dt;
        if (time_left_ <= 0.0f) {
            time_left_ = 0.0f;
            FinishRound();
            return;
        }

        // Tilt controls bottom glowing tray smoothly
        float target_x = 240.0f + imu.gravity_x * 280.0f;
        target_x = std::clamp(target_x, kTrayW * 0.5f + 16.0f, 480.0f - kTrayW * 0.5f - 16.0f);
        tray_x_ += (target_x - tray_x_) * std::min(1.0f, dt * 16.0f);
        catch_flash_ = std::max(0.0f, catch_flash_ - dt * 5.0f);

        // Spawn falling colorful star blocks (accelerating slightly over 30s)
        float spawn_interval = std::max(0.36f, 0.78f - (30.0f - time_left_) * 0.012f);
        spawn_acc_ += dt;
        if (spawn_acc_ >= spawn_interval) {
            spawn_acc_ = 0.0f;
            float sp = RandRange(165.0f, 255.0f) + (30.0f - time_left_) * 3.0f;
            stars_.push_back({RandRange(38.0f, 442.0f), 42.0f, sp,
                              static_cast<int>(esp_random() % 6), true});
        }

        // Move stars & check tray catch
        for (auto& s : stars_) {
            if (!s.alive) continue;
            s.y += s.vy * dt;
            if (s.y >= kTrayY - 16.0f && s.y <= kTrayY + 14.0f &&
                std::fabs(s.x - tray_x_) <= kTrayW * 0.5f + 14.0f) {
                s.alive = false;
                score_++;
                combo_++;
                catch_flash_ = 1.0f;
                AudioSfxService::GetInstance().Play(SfxType::PENTATONIC_NOTE, combo_ - 1);
                for (int k = 0; k < 6; ++k) {
                    float a = RandRange(-kPi, 0.0f);
                    float sp = RandRange(80.0f, 200.0f);
                    sparks_.push_back({s.x, kTrayY - 8.0f, std::cos(a) * sp, std::sin(a) * sp,
                                       kMacaronColors[s.color_idx], 0.42f});
                }
            } else if (s.y > 475.0f) {
                s.alive = false;
                combo_ = 0;
                misses_++;
                if (misses_ >= 3) {
                    FinishRound();
                    return;
                }
            }
        }
        stars_.erase(std::remove_if(stars_.begin(), stars_.end(),
                                    [](const StarBlock& s) { return !s.alive; }),
                     stars_.end());

        for (auto& p : sparks_) {
            p.x += p.vx * dt;
            p.y += p.vy * dt;
            p.life -= dt;
        }
        sparks_.erase(std::remove_if(sparks_.begin(), sparks_.end(),
                                     [](const Spark& p) { return p.life <= 0.0f; }),
                      sparks_.end());
    }

    void onTouch(const TouchEvent& ev) override {
        if (game_over_ && ev.type == TouchType::TAP) {
            StartNewRound();
            return;
        }
        // Also allow touch-drag assist if user plays flat on desk
        if (!game_over_ && (ev.type == TouchType::DOWN || ev.type == TouchType::MOVE)) {
            tray_x_ = std::clamp(static_cast<float>(ev.x), kTrayW * 0.5f + 16.0f,
                                 480.0f - kTrayW * 0.5f - 16.0f);
        }
    }

    void onRender(Canvas480& fb) override {
        fb.ClearBlack();
        Rgb pri = UnpackRgb(ctx_.primary_rgb);
        Rgb sec = UnpackRgb(ctx_.secondary_rgb);

        // Top HUD: Time | Score | Lives
        char tbuf[16], sbuf[16];
        std::snprintf(tbuf, sizeof(tbuf), "%02dS", static_cast<int>(std::ceil(time_left_)));
        std::snprintf(sbuf, sizeof(sbuf), "%d", score_);
        fb.DrawVectorText(72, 28, tbuf, 2.8f, pri, 240, true);
        fb.DrawVectorText(240, 28, sbuf, 3.6f, {255, 255, 255}, 255, true);
        for (int i = 0; i < 3; ++i) {
            bool alive = (i < 3 - misses_);
            fb.FillCircleAA(382.0f + i * 26.0f, 28.0f, 7.0f, alive ? sec : ScaleRgb(pri, 0.2f), 235);
        }

        // Falling glowing star blocks
        for (const auto& s : stars_) {
            Rgb c = kMacaronColors[s.color_idx];
            fb.DrawGlowOrb(s.x, s.y, 11.0f, 24.0f, LerpRgb(c, {255, 255, 255}, 0.4f), c, 130);
            fb.FillRoundedRectAA(s.x - 11, s.y - 11, 22, 22, 6, c, 245);
            fb.FillCircleAA(s.x - 3, s.y - 3, 3.0f, {255, 255, 255}, 220);
        }

        // Sparks
        for (const auto& p : sparks_) {
            uint8_t a = static_cast<uint8_t>(std::clamp(p.life * 520.0f, 0.0f, 255.0f));
            fb.FillCircleAA(p.x, p.y, 3.2f, p.col, a);
        }

        // Glowing catching tray
        Rgb tc = LerpRgb(pri, {255, 255, 255}, catch_flash_ * 0.65f);
        fb.FillRoundedRectAA(tray_x_ - kTrayW * 0.5f, kTrayY - 9.0f, kTrayW, 18.0f, 9.0f, tc, 250);
        fb.DrawRoundedRectAA(tray_x_ - kTrayW * 0.5f - 3, kTrayY - 12.0f, kTrayW + 6, 24.0f, 12.0f,
                             2.0f, pri, 150);

        // Game Over overlay card
        if (game_over_) {
            fb.FillRoundedRectAA(78, 126, 324, 228, 30, {12, 12, 18}, 235);
            fb.DrawRoundedRectAA(78, 126, 324, 228, 30, 3.0f, pri, 245);
            fb.DrawUtf8Text(240, 166, misses_ >= 3 ? "漏接3次" : "时间到", sec, 250, true);
            char sc[32], hi[32];
            std::snprintf(sc, sizeof(sc), "SCORE %d", score_);
            std::snprintf(hi, sizeof(hi), "BEST %d", high_score_);
            fb.DrawVectorText(240, 232, sc, 3.8f, {255, 255, 255}, 255, true);
            fb.DrawVectorText(240, 282, hi, 2.8f, pri, 230, true);
        }
    }

private:
    static constexpr float kTrayW = 104.0f;
    static constexpr float kTrayY = 434.0f;

    struct StarBlock {
        float x, y, vy;
        int color_idx;
        bool alive;
    };
    struct Spark {
        float x, y, vx, vy;
        Rgb col;
        float life;
    };

    void StartNewRound() {
        score_ = 0;
        combo_ = 0;
        misses_ = 0;
        time_left_ = 30.0f;
        tray_x_ = 240.0f;
        spawn_acc_ = 0.0f;
        game_over_ = false;
        stars_.clear();
        sparks_.clear();
        AudioSfxService::GetInstance().Play(SfxType::WIND_CHIME, 0);
    }

    void FinishRound() {
        game_over_ = true;
        if (score_ > high_score_) {
            high_score_ = score_;
            SettingsStore::GetInstance().SetCatchHighScore(high_score_);
        }
        AudioSfxService::GetInstance().Play(SfxType::SCORE_CHIME);
    }

    ToyContext ctx_{};
    int score_ = 0;
    int high_score_ = 0;
    int combo_ = 0;
    int misses_ = 0;
    float time_left_ = 30.0f;
    float tray_x_ = 240.0f;
    float spawn_acc_ = 0.0f;
    float catch_flash_ = 0.0f;
    bool game_over_ = false;
    std::vector<StarBlock> stars_;
    std::vector<Spark> sparks_;
};

// ============================================================================
// 16. pool（发光桌球）— Bog's Monochrome Glowing Pocket Billiards
// Pre-rendered PSRAM dark minimalist table + 3D shaded glowing billiard ball sprites,
// 120Hz elastic collisions, slingshot touch aim raycast + power arc, shake to re-rack!
// ============================================================================
class PoolToy : public ToyBase {
public:
    const char* id() const override { return "pool"; }
    const char* name() const override { return "发光桌球"; }
    ToyCategory category() const override { return ToyCategory::GAME; }

    ~PoolToy() override { FreeResources(); }

    void onEnter(const ToyContext& ctx) override {
        ctx_ = ctx;
        InitPockets();
        if (!inited_) RackFresh();
        else { dragging_ = false; phys_accum_ = 0.0f; }

        if (table_bg_ == nullptr) {
            table_bg_ = static_cast<uint16_t*>(
                heap_caps_malloc(480 * 480 * sizeof(uint16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
            if (table_bg_ != nullptr) PrerenderTableBg();
        }
        if (sprites_ == nullptr) {
            sprites_ = static_cast<BallSprite*>(
                heap_caps_malloc(kNumBalls * sizeof(BallSprite), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        }
        if (sprites_ != nullptr) PrerenderBallSprites();
    }

    void onExit() override { FreeResources(); }

    void onUpdate(float dt, const ImuState& imu, float /*mic_rms*/) override {
        dt = std::clamp(dt, 0.004f, 0.040f);
        if (sfx_bb_cd_ > 0.0f) sfx_bb_cd_ -= dt;
        if (sfx_rim_cd_ > 0.0f) sfx_rim_cd_ -= dt;

        if (imu.is_shaking && imu.shake_intensity > 0.36f) {
            RackFresh();
            AudioSfxService::GetInstance().Play(SfxType::BUBBLE_POP);
            return;
        }
        if (reracking_) {
            rerack_timer_ -= dt;
            if (rerack_timer_ <= 0.0f) {
                RackFresh();
                AudioSfxService::GetInstance().Play(SfxType::BUBBLE_POP);
            }
            return;
        }

        phys_accum_ += dt;
        while (phys_accum_ >= kFixedDt) {
            PhysicsStep(kFixedDt);
            phys_accum_ -= kFixedDt;
        }

        bool resting = AllBallsAtRest();
        if (resting && RemainingRackBalls() == 0) {
            reracking_ = true;
            rerack_timer_ = 0.75f;
            dragging_ = false;
            return;
        }
        if (resting && (cue_needs_respot_ || b_[0].st == 2)) {
            RespotCueBall();
        }
    }

    void onTouch(const TouchEvent& ev) override {
        if (!AllBallsAtRest() || b_[0].st != 0) {
            dragging_ = false;
            return;
        }
        if (ev.type == TouchType::DOWN) {
            dragging_ = true;
            drag_x0_ = drag_x_ = static_cast<float>(ev.x);
            drag_y0_ = drag_y_ = static_cast<float>(ev.y);
        } else if (ev.type == TouchType::MOVE && dragging_) {
            drag_x_ = static_cast<float>(ev.x);
            drag_y_ = static_cast<float>(ev.y);
        } else if (ev.type == TouchType::UP && dragging_) {
            dragging_ = false;
            float vx = drag_x0_ - drag_x_;
            float vy = drag_y0_ - drag_y_;
            float dist = std::hypot(vx, vy);
            if (dist >= 14.0f) {
                float power = std::clamp((dist - 14.0f) / (156.0f - 14.0f), 0.0f, 1.0f);
                float spd = 165.0f + power * (1180.0f - 165.0f);
                b_[0].vx = (vx / dist) * spd;
                b_[0].vy = (vy / dist) * spd;
                AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, 1);
            }
        }
    }

    void onRender(Canvas480& fb) override {
        // Blit pre-baked 480x480 SDF anti-aliased obsidian-emerald table (~4ms, ZERO jagged edges!)
        if (table_bg_ != nullptr) {
            std::memcpy(fb.Buffer(), table_bg_, 480 * 480 * sizeof(uint16_t));
        } else {
            fb.ClearBlack();
            fb.FillRRectFast(kTableMin, kTableMin, kTableMax - kTableMin, kTableMax - kTableMin,
                             10.0f, PackHexBe565(0x0A3224), 255);
        }

        // Slingshot aim raycast + power arc around cue ball
        if (dragging_ && b_[0].st == 0) {
            float vx = drag_x0_ - drag_x_;
            float vy = drag_y0_ - drag_y_;
            float dist = std::hypot(vx, vy);
            if (dist >= 14.0f) {
                float dx = vx / dist, dy = vy / dist;
                float power = std::clamp((dist - 14.0f) / (156.0f - 14.0f), 0.0f, 1.0f);
                float aim_ang = std::atan2(dy, dx);
                float half_span = 0.25f + power * (kPi - 0.25f);
                fb.DrawArcFast(b_[0].x, b_[0].y, kBallR + 8.5f, aim_ang - half_span,
                               aim_ang + half_span, 3.8f, PackHexBe565(0xFFFFFF),
                               static_cast<uint8_t>(135.0f + power * 115.0f));

                float aim_len = std::min(RaycastAim(b_[0].x, b_[0].y, dx, dy), 90.0f + power * 235.0f);
                uint16_t dot_be = PackHexBe565(0xE2E8F0);
                for (float d = kBallR + 14.0f; d < aim_len - 4.0f; d += 14.0f) {
                    float frac = d / std::max(1.0f, aim_len);
                    fb.FillCircleFast(b_[0].x + dx * d, b_[0].y + dy * d, 2.4f, dot_be,
                                      static_cast<uint8_t>((1.0f - frac * 0.65f) * 215.0f));
                }
            }
        }

        // Render active & potting balls using 1:1 pre-rendered shaded sprites!
        for (int i = 0; i < kNumBalls; ++i) {
            if (b_[i].st == 2) continue;
            if (b_[i].st == 0) {
                BlitBall1to1(fb, i, b_[i].x, b_[i].y);
            } else {
                float u = b_[i].pot_t;
                float fx = b_[i].pot_x0 + (b_[i].pot_px - b_[i].pot_x0) * u;
                float fy = b_[i].pot_y0 + (b_[i].pot_py - b_[i].pot_y0) * u;
                float r = kBallR * (1.0f - u * 0.72f);
                fb.FillCircleFast(fx, fy, r, PackHexBe565(0xE2E8F0),
                                  static_cast<uint8_t>((1.0f - u) * 235.0f));
            }
        }
    }

private:
    static constexpr int kNumBalls = 8;
    static constexpr int kNumPockets = 6;
    // Native SQUARE 6-pocket tournament billiards table fitting cleanly inside curved AMOLED corners!
    static constexpr float kTableMin = 42.0f;
    static constexpr float kTableMax = 438.0f;
    static constexpr float kPocketDrawR = 20.5f;
    static constexpr float kPocketCapR = 21.0f;
    static constexpr float kBallR = 13.5f;
    static constexpr int kSprSz = 42;
    static constexpr int kSprHalf = 21;
    static constexpr float kFixedDt = 1.0f / 120.0f;

    struct Ball {
        float x, y, vx, vy;
        int st;  // 0=active, 1=potting, 2=potted
        float pot_t, pot_x0, pot_y0, pot_px, pot_py;
    };
    struct BallSprite {
        uint16_t rgb[kSprSz * kSprSz];
        uint8_t alpha[kSprSz * kSprSz];
    };

    void FreeResources() {
        if (table_bg_ != nullptr) { heap_caps_free(table_bg_); table_bg_ = nullptr; }
        if (sprites_ != nullptr) { heap_caps_free(sprites_); sprites_ = nullptr; }
    }

    void InitPockets() {
        // Authentic 6 tournament pockets: 4 corners + 2 middle side pockets!
        pocket_x_[0] = kTableMin + 2.0f; pocket_y_[0] = kTableMin + 2.0f;
        pocket_x_[1] = kTableMax - 2.0f; pocket_y_[1] = kTableMin + 2.0f;
        pocket_x_[2] = kTableMin + 2.0f; pocket_y_[2] = kTableMax - 2.0f;
        pocket_x_[3] = kTableMax - 2.0f; pocket_y_[3] = kTableMax - 2.0f;
        pocket_x_[4] = kTableMin - 3.0f; pocket_y_[4] = 240.0f;
        pocket_x_[5] = kTableMax + 3.0f; pocket_y_[5] = 240.0f;
    }

    void RackFresh() {
        std::memset(b_, 0, sizeof(b_));
        cue_needs_respot_ = false;
        reracking_ = false;
        dragging_ = false;
        phys_accum_ = 0.0f;
        b_[0] = {240.0f, 348.0f, 0, 0, 0, 0, 0, 0, 0, 0};
        const float sp = kBallR * 2.0f + 0.8f;
        const float sx = sp * 0.8660254f;
        static constexpr float kOff[7][2] = {
            {0.0f, 1.0f}, {-1.0f, 0.5f}, {1.0f, 0.5f}, {-1.0f, -0.5f},
            {1.0f, -0.5f}, {0.0f, -1.0f}, {0.0f, 0.0f},
        };
        for (int i = 0; i < 7; ++i) {
            b_[i + 1] = {240.0f + kOff[i][0] * sx, 178.0f + kOff[i][1] * sp, 0, 0, 0, 0, 0, 0, 0, 0};
        }
        inited_ = true;
    }

    bool AllBallsAtRest() const {
        for (int i = 0; i < kNumBalls; ++i) {
            if (b_[i].st == 1) return false;
            if (b_[i].st == 0 && (b_[i].vx * b_[i].vx + b_[i].vy * b_[i].vy) > 0.25f) return false;
        }
        return true;
    }

    int RemainingRackBalls() const {
        int rem = 0;
        for (int i = 1; i < kNumBalls; ++i) if (b_[i].st != 2) rem++;
        return rem;
    }

    void RespotCueBall() {
        b_[0] = {240.0f, 348.0f, 0, 0, 0, 0, 0, 0, 0, 0};
        cue_needs_respot_ = false;
        AudioSfxService::GetInstance().Play(SfxType::BUBBLE_POP);
    }

    void PrerenderTableBg() {
        // Native Square Emerald Velvet Tournament Table with Mahogany/Titanium Cushions + 6 Pockets!
        constexpr float kOuterPad = 15.0f;
        constexpr float kOuterCornerR = 22.0f;
        constexpr float kPlayCornerR = 8.0f;
        constexpr float pr_hole = kPocketDrawR;
        constexpr float pr_rim = kPocketDrawR + 3.4f;

        auto rrect_sdf = [](float px, float py, float half_w, float half_h, float rad) {
            float qx = std::fabs(px - 240.0f) - (half_w - rad);
            float qy = std::fabs(py - 240.0f) - (half_h - rad);
            return std::hypot(std::max(qx, 0.0f), std::max(qy, 0.0f)) +
                   std::min(std::max(qx, qy), 0.0f) - rad;
        };

        const float play_half = (kTableMax - kTableMin) * 0.5f;  // 198px
        const float outer_half = play_half + kOuterPad;          // 213px

        for (int y = 0; y < 480; ++y) {
            uint16_t* row = table_bg_ + y * 480;
            float fy = static_cast<float>(y) + 0.5f;
            float dy = fy - 240.0f;
            for (int x = 0; x < 480; ++x) {
                float fx = static_cast<float>(x) + 0.5f;
                float dx = fx - 240.0f;
                float cr = 0.0f, cg = 0.0f, cb = 0.0f;

                float d_out = rrect_sdf(fx, fy, outer_half, outer_half, kOuterCornerR);
                if (d_out <= 1.5f) {
                    float out_cov = std::clamp((0.8f - d_out) * (1.0f / 1.6f), 0.0f, 1.0f);
                    float d_play = rrect_sdf(fx, fy, play_half, play_half, kPlayCornerR);
                    if (d_play <= 0.8f) {
                        // Luxury deep emerald tournament felt with warm studio overhead lighting
                        float rf = std::clamp(std::hypot(dx, dy) / 260.0f, 0.0f, 1.0f);
                        float felt_r = 7.0f + (1.0f - rf * rf) * 8.0f;
                        float felt_g = 38.0f + (1.0f - rf * rf) * 32.0f;
                        float felt_b = 28.0f + (1.0f - rf * rf) * 22.0f;
                        // Subtle inner cushion drop shadow
                        float edge_sh = std::clamp(-d_play / 10.0f, 0.55f, 1.0f);
                        cr = felt_r * edge_sh;
                        cg = felt_g * edge_sh;
                        cb = felt_b * edge_sh;
                        // Subtle baulk line at y=348 & rack spots
                        if (std::fabs(fy - 348.0f) < 0.8f && std::fabs(dx) < play_half - 10.0f) {
                            cr += 16.0f; cg += 32.0f; cb += 26.0f;
                        }
                        float dm = std::min(std::hypot(dx, fy - 178.0f), std::hypot(dx, fy - 348.0f));
                        if (dm < 3.4f) {
                            float w = std::clamp((3.4f - dm) * 0.45f, 0.0f, 0.65f);
                            cr = cr * (1.0f - w) + 120.0f * w;
                            cg = cg * (1.0f - w) + 165.0f * w;
                            cb = cb * (1.0f - w) + 145.0f * w;
                        }
                    } else {
                        // Sculpted dark walnut/titanium outer billiards rail with subtle sheen!
                        float rail_t = std::clamp(d_play / kOuterPad, 0.0f, 1.0f);
                        float bevel = std::sin(rail_t * kPi);
                        float light = std::clamp((-dx - dy) / 480.0f * 0.35f + 0.72f, 0.45f, 1.05f);
                        cr = (32.0f + 42.0f * bevel) * light;
                        cg = (26.0f + 32.0f * bevel) * light;
                        cb = (28.0f + 34.0f * bevel) * light;
                        // Subtle ivory diamond rail sights along top/bottom/left/right rails
                        if (std::fabs(d_play - kOuterPad * 0.5f) < 2.5f) {
                            bool sight = (std::fabs(std::fabs(dx) - 96.0f) < 2.5f && std::fabs(dy) > play_half) ||
                                         (std::fabs(std::fabs(dy) - 96.0f) < 2.5f && std::fabs(dx) > play_half);
                            if (sight) { cr = 225.0f; cg = 232.0f; cb = 240.0f; }
                        }
                    }
                    // Crisp emerald cushion lip line
                    float lip_d = std::fabs(d_play);
                    if (lip_d < 1.8f) {
                        float lw = std::clamp(1.0f - lip_d / 1.8f, 0.0f, 1.0f) * 0.65f;
                        cr = cr * (1.0f - lw) + 46.0f * lw;
                        cg = cg * (1.0f - lw) + 160.0f * lw;
                        cb = cb * (1.0f - lw) + 118.0f * lw;
                    }
                    cr *= out_cov;
                    cg *= out_cov;
                    cb *= out_cov;
                }

                // Razor-smooth SDF anti-aliased 6 recessed tournament pockets!
                for (int p = 0; p < kNumPockets; ++p) {
                    float pdx = fx - pocket_x_[p];
                    float pdy = fy - pocket_y_[p];
                    float pd2 = pdx * pdx + pdy * pdy;
                    if (pd2 <= pr_rim * pr_rim) {
                        float pd = std::sqrt(pd2);
                        float hole_cov = std::clamp((pr_hole - pd + 0.8f) * (1.0f / 1.6f), 0.0f, 1.0f);
                        cr *= (1.0f - hole_cov);
                        cg *= (1.0f - hole_cov);
                        cb *= (1.0f - hole_cov);
                        float rim_d = std::fabs(pd - (pr_hole + 0.6f));
                        if (rim_d < 2.3f) {
                            float rw = std::clamp(1.0f - rim_d / 2.3f, 0.0f, 1.0f);
                            rw = rw * rw * (3.0f - 2.0f * rw) * 0.85f;
                            cr = cr * (1.0f - rw) + 158.0f * rw;
                            cg = cg * (1.0f - rw) + 172.0f * rw;
                            cb = cb * (1.0f - rw) + 190.0f * rw;
                        }
                        break;
                    }
                }
                row[x] = PackBe565Dither(static_cast<int>(cr + 0.5f), static_cast<int>(cg + 0.5f),
                                         static_cast<int>(cb + 0.5f), x, y);
            }
        }
    }

    void PrerenderBallSprites() {
        // Authentic colorful glossy billiard palette: Cue, Yellow, Blue, Red, Purple, Orange, Green, 8-Ball
        static constexpr uint32_t kBallHex[kNumBalls] = {
            0xF8FAFC, 0xFACC15, 0x3B82F6, 0xEF4444,
            0xA855F7, 0xF97316, 0x22C55E, 0x111827,
        };
        constexpr float r = kBallR;
        constexpr float glow_r = static_cast<float>(kSprHalf) - 0.5f;
        for (int bi = 0; bi < kNumBalls; ++bi) {
            Rgb base = UnpackRgb(kBallHex[bi]);
            bool is_cue = (bi == 0);
            bool is_eight = (bi == 7);
            for (int y = 0; y < kSprSz; ++y) {
                for (int x = 0; x < kSprSz; ++x) {
                    float dx = (x + 0.5f) - kSprHalf;
                    float dy = (y + 0.5f) - kSprHalf;
                    float d = std::sqrt(dx * dx + dy * dy);
                    int idx = y * kSprSz + x;
                    if (d >= glow_r) {
                        sprites_[bi].rgb[idx] = 0;
                        sprites_[bi].alpha[idx] = 0;
                        continue;
                    }
                    if (d > r + 0.6f) {
                        float u = 1.0f - (d - r) / (glow_r - r);
                        float gs = is_cue ? 0.52f : (is_eight ? 0.35f : 0.42f);
                        uint8_t hr = is_eight ? 180 : base.r;
                        uint8_t hg = is_eight ? 195 : base.g;
                        uint8_t hb = is_eight ? 215 : base.b;
                        sprites_[bi].rgb[idx] = PackBe565(hr, hg, hb);
                        sprites_[bi].alpha[idx] = static_cast<uint8_t>(u * u * gs * 255.0f);
                        continue;
                    }
                    float cov = std::clamp((r + 0.6f - d) * (1.0f / 1.2f), 0.0f, 1.0f);
                    float nx = dx / r, ny = dy / r;
                    float nz = std::sqrt(std::max(0.0f, 1.0f - nx * nx - ny * ny));
                    float ndotl = std::clamp(-0.42f * nx - 0.46f * ny + 0.78f * nz, 0.0f, 1.0f);
                    float hdx = nx + 0.34f, hdy = ny + 0.36f;
                    float spec = std::exp(-(hdx * hdx + hdy * hdy) * 18.0f);
                    float rim = (nz < 0.38f) ? (1.0f - nz / 0.38f) : 0.0f;

                    float shade = 0.32f + 0.76f * ndotl;
                    float cr = base.r * shade + spec * 245.0f + rim * (is_eight ? 90.0f : 38.0f);
                    float cg = base.g * shade + spec * 245.0f + rim * (is_eight ? 105.0f : 38.0f);
                    float cb = base.b * shade + spec * 248.0f + rim * (is_eight ? 125.0f : 42.0f);

                    // Crisp white center medallion on the obsidian 8-ball & white number dot on color balls!
                    if (is_eight && d < 5.2f) {
                        float mc = std::clamp((5.2f - d) * 1.1f, 0.0f, 1.0f);
                        cr = cr * (1.0f - mc) + (235.0f + spec * 20.0f) * mc;
                        cg = cg * (1.0f - mc) + (240.0f + spec * 15.0f) * mc;
                        cb = cb * (1.0f - mc) + (248.0f + spec * 7.0f) * mc;
                    } else if (!is_cue && !is_eight && d < 4.2f) {
                        float mc = std::clamp((4.2f - d) * 1.1f, 0.0f, 1.0f) * 0.88f;
                        cr = cr * (1.0f - mc) + 245.0f * mc;
                        cg = cg * (1.0f - mc) + 248.0f * mc;
                        cb = cb * (1.0f - mc) + 252.0f * mc;
                    }

                    sprites_[bi].rgb[idx] = PackBe565(
                        static_cast<uint8_t>(std::clamp(static_cast<int>(cr), 0, 255)),
                        static_cast<uint8_t>(std::clamp(static_cast<int>(cg), 0, 255)),
                        static_cast<uint8_t>(std::clamp(static_cast<int>(cb), 0, 255)));
                    float ha = is_cue ? 0.52f : (is_eight ? 0.35f : 0.42f);
                    sprites_[bi].alpha[idx] = static_cast<uint8_t>(
                        std::clamp(static_cast<int>((cov + (1.0f - cov) * ha) * 255.0f), 0, 255));
                }
            }
        }
    }

    void BlitBall1to1(Canvas480& fb, int bi, float fx, float fy) const {
        if (sprites_ == nullptr || bi < 0 || bi >= kNumBalls) return;
        const BallSprite& sp = sprites_[bi];
        int ox = static_cast<int>(std::round(fx)) - kSprHalf;
        int oy = static_cast<int>(std::round(fy)) - kSprHalf;
        uint16_t* buf = fb.Buffer();
        for (int y = 0; y < kSprSz; ++y) {
            int dy = oy + y;
            if (static_cast<unsigned>(dy) >= 480) continue;
            uint16_t* dst = buf + dy * 480;
            const uint16_t* srgb = sp.rgb + y * kSprSz;
            const uint8_t* salp = sp.alpha + y * kSprSz;
            for (int x = 0; x < kSprSz; ++x) {
                uint8_t a = salp[x];
                if (a <= 3) continue;
                int dx = ox + x;
                if (static_cast<unsigned>(dx) >= 480) continue;
                dst[dx] = (a >= 252) ? srgb[x] : BlendBe565Fast(dst[dx], srgb[x], a);
            }
        }
    }

    void TriggerPot(int bi, int pi) {
        b_[bi].st = 1;
        b_[bi].vx = b_[bi].vy = 0.0f;
        b_[bi].pot_t = 0.0f;
        b_[bi].pot_x0 = b_[bi].x;
        b_[bi].pot_y0 = b_[bi].y;
        b_[bi].pot_px = pocket_x_[pi];
        b_[bi].pot_py = pocket_y_[pi];
        if (bi == 0) cue_needs_respot_ = true;
        AudioSfxService::GetInstance().Play(SfxType::PENTATONIC_NOTE, bi);
    }

    void PhysicsStep(float dt) {
        const float exp_damp = std::pow(0.9885f, dt * 60.0f);
        const float lin_drag = 32.0f * dt;
        for (int i = 0; i < kNumBalls; ++i) {
            if (b_[i].st == 1) {
                b_[i].pot_t += dt / 0.22f;
                if (b_[i].pot_t >= 1.0f) { b_[i].pot_t = 1.0f; b_[i].st = 2; }
                continue;
            }
            if (b_[i].st != 0) continue;
            b_[i].x += b_[i].vx * dt;
            b_[i].y += b_[i].vy * dt;
            b_[i].vx *= exp_damp;
            b_[i].vy *= exp_damp;
            float spd = std::hypot(b_[i].vx, b_[i].vy);
            if (spd <= 7.5f) { b_[i].vx = b_[i].vy = 0.0f; }
            else if (spd > lin_drag) {
                float ns = (spd - lin_drag) / spd;
                b_[i].vx *= ns;
                b_[i].vy *= ns;
            }
        }
        constexpr float kMinD = kBallR * 2.0f;
        for (int i = 0; i < kNumBalls; ++i) {
            if (b_[i].st != 0) continue;
            for (int j = i + 1; j < kNumBalls; ++j) {
                if (b_[j].st != 0) continue;
                float dx = b_[j].x - b_[i].x, dy = b_[j].y - b_[i].y;
                float d2 = dx * dx + dy * dy;
                if (d2 >= kMinD * kMinD || d2 < 1e-6f) continue;
                float d = std::sqrt(d2);
                float nx = dx / d, ny = dy / d;
                float ov = 0.5f * (kMinD - d) + 0.02f;
                b_[i].x -= nx * ov; b_[i].y -= ny * ov;
                b_[j].x += nx * ov; b_[j].y += ny * ov;
                float vn = (b_[j].vx - b_[i].vx) * nx + (b_[j].vy - b_[i].vy) * ny;
                if (vn < 0.0f) {
                    float imp = -0.5f * 1.95f * vn;
                    b_[i].vx -= imp * nx; b_[i].vy -= imp * ny;
                    b_[j].vx += imp * nx; b_[j].vy += imp * ny;
                    if (-vn > 30.0f && sfx_bb_cd_ <= 0.0f) {
                        AudioSfxService::GetInstance().Play(SfxType::WOOD_CLACK, 0);
                        sfx_bb_cd_ = 0.032f;
                    }
                }
            }
        }
        // Square 4-cushion reflection + 6 tournament pocket capture!
        constexpr float min_p = kTableMin + kBallR;
        constexpr float max_p = kTableMax - kBallR;
        for (int i = 0; i < kNumBalls; ++i) {
            if (b_[i].st != 0) continue;
            bool potted = false;
            for (int p = 0; p < kNumPockets; ++p) {
                float pdx = b_[i].x - pocket_x_[p], pdy = b_[i].y - pocket_y_[p];
                if (pdx * pdx + pdy * pdy <= kPocketCapR * kPocketCapR) {
                    TriggerPot(i, p);
                    potted = true;
                    break;
                }
            }
            if (potted) continue;
            if (b_[i].x < min_p) {
                b_[i].x = min_p;
                if (b_[i].vx < 0.0f) {
                    float vn = -b_[i].vx;
                    b_[i].vx = vn * 0.82f;
                    if (vn > 40.0f && sfx_rim_cd_ <= 0.0f) { AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, 0); sfx_rim_cd_ = 0.04f; }
                }
            } else if (b_[i].x > max_p) {
                b_[i].x = max_p;
                if (b_[i].vx > 0.0f) {
                    float vn = b_[i].vx;
                    b_[i].vx = -vn * 0.82f;
                    if (vn > 40.0f && sfx_rim_cd_ <= 0.0f) { AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, 0); sfx_rim_cd_ = 0.04f; }
                }
            }
            if (b_[i].y < min_p) {
                b_[i].y = min_p;
                if (b_[i].vy < 0.0f) {
                    float vn = -b_[i].vy;
                    b_[i].vy = vn * 0.82f;
                    if (vn > 40.0f && sfx_rim_cd_ <= 0.0f) { AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, 0); sfx_rim_cd_ = 0.04f; }
                }
            } else if (b_[i].y > max_p) {
                b_[i].y = max_p;
                if (b_[i].vy > 0.0f) {
                    float vn = b_[i].vy;
                    b_[i].vy = -vn * 0.82f;
                    if (vn > 40.0f && sfx_rim_cd_ <= 0.0f) { AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, 0); sfx_rim_cd_ = 0.04f; }
                }
            }
        }
    }

    float RaycastAim(float ox, float oy, float dx, float dy) const {
        constexpr float min_p = kTableMin + kBallR;
        constexpr float max_p = kTableMax - kBallR;
        float best = 360.0f;
        if (dx > 1e-4f) best = std::min(best, (max_p - ox) / dx);
        else if (dx < -1e-4f) best = std::min(best, (min_p - ox) / dx);
        if (dy > 1e-4f) best = std::min(best, (max_p - oy) / dy);
        else if (dy < -1e-4f) best = std::min(best, (min_p - oy) / dy);
        constexpr float r2 = (kBallR * 2.0f) * (kBallR * 2.0f);
        for (int i = 1; i < kNumBalls; ++i) {
            if (b_[i].st != 0) continue;
            float mx = ox - b_[i].x, my = oy - b_[i].y;
            float bb = mx * dx + my * dy;
            float cc = mx * mx + my * my - r2;
            if (cc > 0.0f && bb > 0.0f) continue;
            float dd = bb * bb - cc;
            if (dd >= 0.0f) {
                float t = -bb - std::sqrt(dd);
                if (t > 0.0f && t < best) best = t;
            }
        }
        return best;
    }

    ToyContext ctx_{};
    bool inited_ = false;
    Ball b_[kNumBalls]{};
    float pocket_x_[kNumPockets]{};
    float pocket_y_[kNumPockets]{};
    bool cue_needs_respot_ = false;
    bool reracking_ = false;
    float rerack_timer_ = 0.0f;
    bool dragging_ = false;
    float drag_x0_ = 0, drag_y0_ = 0, drag_x_ = 0, drag_y_ = 0;
    float phys_accum_ = 0.0f, sfx_bb_cd_ = 0.0f, sfx_rim_cd_ = 0.0f;
    uint16_t* table_bg_ = nullptr;
    BallSprite* sprites_ = nullptr;
};

std::unique_ptr<ToyBase> CreateWaterRingToy() { return std::make_unique<WaterRingToy>(); }
std::unique_ptr<ToyBase> CreateGravityCatchToy() { return std::make_unique<GravityCatchToy>(); }
std::unique_ptr<ToyBase> CreatePoolToy() { return std::make_unique<PoolToy>(); }

}  // namespace eggo
