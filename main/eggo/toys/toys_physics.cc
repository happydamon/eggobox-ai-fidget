#include "eggo/audio_sfx.h"
#include "eggo/gfx.h"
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

inline float Rand01() {
    return static_cast<float>(esp_random() & 0xFFFFu) / 65535.0f;
}
inline float RandRange(float lo, float hi) { return lo + (hi - lo) * Rand01(); }
}  // namespace

// ============================================================================
// 1. soft_jelly（软体果冻怪）— Flagship Edition
// 16-node Verlet + area-pressure preservation + translucent glass membrane +
// inertia-lagged expressive eyes that wince "> <" on hard wall impact + sparks
// ============================================================================
class SoftJellyToy : public ToyBase {
public:
    const char* id() const override { return "soft_jelly"; }
    const char* name() const override { return "果冻怪"; }
    ToyCategory category() const override { return ToyCategory::PHYSICS; }

    void onEnter(const ToyContext& ctx) override {
        ctx_ = ctx;
        ResetBlob(240.0f, 240.0f);
        sparks_.clear();
        ripples_.clear();
        wince_timer_ = 0.0f;
        shiver_timer_ = 0.0f;
        squish_flash_ = 0.0f;
        eye_x_spring_.Snap(240.0f);
        eye_y_spring_.Snap(236.0f);
    }

    void onUpdate(float dt, const ImuState& imu, float /*mic_rms*/) override {
        dt = std::clamp(dt, 0.004f, 0.030f);
        time_ += dt;

        // Snappy handheld gravity + instant wrist-flick linear impulse
        float g_scale = imu.gravity_scale;
        float gx = imu.gravity_x * 1380.0f * g_scale + imu.linear_ax * 1650.0f;
        float gy = imu.gravity_y * 1380.0f * g_scale + imu.linear_ay * 1650.0f;

        if (imu.is_shaking && imu.shake_intensity > 0.28f) {
            shiver_timer_ = std::max(shiver_timer_, 0.55f);
            float phase = time_ * 54.0f;
            for (int i = 0; i < kRingNodes; ++i) {
                float a = kTwoPi * static_cast<float>(i) / kRingNodes;
                float amp = 1.6f * imu.shake_intensity;
                px_[i] += std::cos(a + phase) * amp;
                py_[i] += std::sin(a - phase) * amp;
            }
        }

        if (hit_cooldown_ > 0.0f) hit_cooldown_ -= dt;
        if (wince_timer_ > 0.0f) wince_timer_ = std::max(0.0f, wince_timer_ - dt);
        if (shiver_timer_ > 0.0f) shiver_timer_ = std::max(0.0f, shiver_timer_ - dt);
        squish_flash_ = std::max(0.0f, squish_flash_ - dt * 3.8f);

        blink_timer_ -= dt;
        if (blink_timer_ <= -0.13f) blink_timer_ = RandRange(2.3f, 4.8f);

        // Two physics sub-steps per frame for juicy, rock-solid springiness
        constexpr int kSubSteps = 2;
        float sdt = dt / static_cast<float>(kSubSteps);
        constexpr float kDamp = 0.991f;

        const float chord1 = 2.0f * kRestRadius * std::sin(kPi / kRingNodes);
        const float chord2 = 2.0f * kRestRadius * std::sin(2.0f * kPi / kRingNodes);
        const float chord4 = 2.0f * kRestRadius * std::sin(4.0f * kPi / kRingNodes);
        const float rest_area = kPi * kRestRadius * kRestRadius;

        for (int sub = 0; sub < kSubSteps; ++sub) {
            for (int i = 0; i < kTotalNodes; ++i) {
                if (dragging_ && i == drag_node_) continue;
                float vx = (px_[i] - ox_[i]) * kDamp;
                float vy = (py_[i] - oy_[i]) * kDamp;
                ox_[i] = px_[i];
                oy_[i] = py_[i];
                px_[i] += vx + gx * sdt * sdt;
                py_[i] += vy + gy * sdt * sdt;
            }

            if (dragging_ && drag_node_ >= 0) {
                float dx = touch_x_ - px_[drag_node_];
                float dy = touch_y_ - py_[drag_node_];
                px_[drag_node_] += dx * 0.55f;
                py_[drag_node_] += dy * 0.55f;
                // Softly pull neighbor ring nodes for tactile elastic pinch
                if (drag_node_ < kRingNodes) {
                    int n1 = (drag_node_ + 1) % kRingNodes;
                    int n2 = (drag_node_ + kRingNodes - 1) % kRingNodes;
                    px_[n1] += dx * 0.16f;
                    py_[n1] += dy * 0.16f;
                    px_[n2] += dx * 0.16f;
                    py_[n2] += dy * 0.16f;
                }
            }

            // Spring + internal gas-pressure preservation iterations
            for (int iter = 0; iter < 5; ++iter) {
                for (int i = 0; i < kRingNodes; ++i) {
                    SolveDist(i, (i + 1) % kRingNodes, chord1, 0.62f);
                    SolveDist(i, (i + 2) % kRingNodes, chord2, 0.34f);
                    SolveDist(i, (i + 4) % kRingNodes, chord4, 0.18f);
                    SolveDist(i, kCenterIdx, kRestRadius, 0.24f);
                }

                // True 2D polygon area pressure -> realistic sideways bulge when slammed on wall!
                float area = 0.0f;
                for (int i = 0; i < kRingNodes; ++i) {
                    int j = (i + 1) % kRingNodes;
                    area += (px_[i] * py_[j] - px_[j] * py_[i]);
                }
                area *= 0.5f;
                float area_err = std::clamp((rest_area - area) / rest_area, -0.45f, 0.55f);
                if (std::fabs(area_err) > 0.01f) {
                    float p_push = area_err * 3.8f;
                    for (int i = 0; i < kRingNodes; ++i) {
                        int prev = (i + kRingNodes - 1) % kRingNodes;
                        int next = (i + 1) % kRingNodes;
                        float tx = px_[next] - px_[prev];
                        float ty = py_[next] - py_[prev];
                        float tlen = std::sqrt(tx * tx + ty * ty);
                        if (tlen > 1e-3f) {
                            // Outward normal for CCW ring
                            float nx = ty / tlen;
                            float ny = -tx / tlen;
                            if (!(dragging_ && i == drag_node_)) {
                                px_[i] += nx * p_push;
                                py_[i] += ny * p_push;
                            }
                        }
                    }
                }

                // Prevent center inversion
                float cx = px_[kCenterIdx], cy = py_[kCenterIdx];
                for (int i = 0; i < kRingNodes; ++i) {
                    float dx = px_[i] - cx, dy = py_[i] - cy;
                    float d = std::sqrt(dx * dx + dy * dy);
                    if (d < kRestRadius * 0.48f && d > 1e-3f) {
                        float push = (kRestRadius * 0.48f - d) * 0.45f;
                        px_[i] += (dx / d) * push;
                        py_[i] += (dy / d) * push;
                    }
                }

                // Elastic bounce on 480x480 screen walls
                constexpr float kPad = 14.0f;
                for (int i = 0; i < kTotalNodes; ++i) {
                    float vx = px_[i] - ox_[i];
                    float vy = py_[i] - oy_[i];
                    float impact = 0.0f;
                    float ix = px_[i], iy = py_[i];
                    if (px_[i] < kPad) {
                        px_[i] = kPad;
                        ox_[i] = px_[i] + vx * 0.72f;
                        impact = std::max(impact, std::fabs(vx));
                        ix = kPad;
                    } else if (px_[i] > 480.0f - kPad) {
                        px_[i] = 480.0f - kPad;
                        ox_[i] = px_[i] + vx * 0.72f;
                        impact = std::max(impact, std::fabs(vx));
                        ix = 480.0f - kPad;
                    }
                    if (py_[i] < kPad) {
                        py_[i] = kPad;
                        oy_[i] = py_[i] + vy * 0.72f;
                        impact = std::max(impact, std::fabs(vy));
                        iy = kPad;
                    } else if (py_[i] > 480.0f - kPad) {
                        py_[i] = 480.0f - kPad;
                        oy_[i] = py_[i] + vy * 0.72f;
                        impact = std::max(impact, std::fabs(vy));
                        iy = 480.0f - kPad;
                    }
                    if (impact > 3.2f && hit_cooldown_ <= 0.0f) {
                        hit_cooldown_ = 0.13f;
                        squish_flash_ = std::clamp(impact * 0.14f, 0.35f, 1.0f);
                        if (impact > 5.0f) {
                            wince_timer_ = 0.42f;
                            SpawnImpactFX(ix, iy, std::min(12, static_cast<int>(impact * 1.4f)));
                        }
                        AudioSfxService::GetInstance().Play(SfxType::BUBBLE_POP);
                    }
                }
            }
        }

        // Compute true visual centroid of boundary ring
        float cx = 0.0f, cy = 0.0f;
        for (int i = 0; i < kRingNodes; ++i) {
            cx += px_[i];
            cy += py_[i];
        }
        cx /= static_cast<float>(kRingNodes);
        cy /= static_cast<float>(kRingNodes);
        centroid_x_ = cx;
        centroid_y_ = cy;

        // Expressive eyes lag smoothly with underdamped spring inertia behind centroid!
        eye_x_spring_.Step(cx + imu.gravity_x * 12.0f, dt, 15.0f, 0.58f);
        eye_y_spring_.Step(cy - 4.0f + imu.gravity_y * 12.0f, dt, 15.0f, 0.58f);
        spec_dx_ += (-0.32f - imu.gravity_x * 0.16f - spec_dx_) * std::min(1.0f, dt * 10.0f);
        spec_dy_ += (-0.36f - imu.gravity_y * 0.16f - spec_dy_) * std::min(1.0f, dt * 10.0f);

        // Update impact sparks & ripple rings
        for (auto& s : sparks_) {
            s.x += s.vx * dt;
            s.y += s.vy * dt;
            s.vx *= 0.93f;
            s.vy *= 0.93f;
            s.life -= dt;
        }
        sparks_.erase(std::remove_if(sparks_.begin(), sparks_.end(),
                                     [](const Spark& s) { return s.life <= 0.0f; }),
                      sparks_.end());

        for (auto& r : ripples_) {
            r.r += 165.0f * dt;
            r.alpha -= 360.0f * dt;
        }
        ripples_.erase(std::remove_if(ripples_.begin(), ripples_.end(),
                                      [](const Ripple& r) { return r.alpha <= 3.0f; }),
                       ripples_.end());
    }

    void onTouch(const TouchEvent& ev) override {
        if (ev.type == TouchType::DOWN) {
            float best_d = 115.0f;
            int best_i = -1;
            for (int i = 0; i < kTotalNodes; ++i) {
                float dx = px_[i] - ev.x;
                float dy = py_[i] - ev.y;
                float d = std::sqrt(dx * dx + dy * dy);
                if (d < best_d) {
                    best_d = d;
                    best_i = i;
                }
            }
            if (best_i >= 0) {
                dragging_ = true;
                drag_node_ = best_i;
                touch_x_ = ev.x;
                touch_y_ = ev.y;
                prev_tx_ = ev.x;
                prev_ty_ = ev.y;
                AudioSfxService::GetInstance().Play(SfxType::BUBBLE_POP);
            }
        } else if (ev.type == TouchType::MOVE && dragging_) {
            prev_tx_ = touch_x_;
            prev_ty_ = touch_y_;
            touch_x_ = ev.x;
            touch_y_ = ev.y;
        } else if (ev.type == TouchType::UP && dragging_) {
            float fx = std::clamp((touch_x_ - prev_tx_) * 1.15f, -26.0f, 26.0f);
            float fy = std::clamp((touch_y_ - prev_ty_) * 1.15f, -26.0f, 26.0f);
            for (int i = 0; i < kTotalNodes; ++i) {
                ox_[i] = px_[i] - fx * 0.42f;
                oy_[i] = py_[i] - fy * 0.42f;
            }
            dragging_ = false;
            drag_node_ = -1;
            AudioSfxService::GetInstance().Play(SfxType::BUBBLE_POP);
        }
    }

    void onRender(Canvas480& fb) override {
        fb.ClearBlack();
        Rgb pri = UnpackRgb(ctx_.primary_rgb);
        Rgb inner_rgb = LerpRgb(pri, {255, 255, 255}, 0.28f + squish_flash_ * 0.22f);
        uint16_t outer_be = PackBe565(pri.r, pri.g, pri.b);
        uint16_t inner_be = PackBe565(inner_rgb.r, inner_rgb.g, inner_rgb.b);
        uint16_t wht_be = PackHexBe565(0xFFFFFF);

        float cx = centroid_x_;
        float cy = centroid_y_;

        // Impact ripple waves
        for (const auto& r : ripples_) {
            fb.DrawRingFast(r.x, r.y, r.r, 3.0f, inner_be, static_cast<uint8_t>(r.alpha));
        }

        // Layer 1: Soft ambient glow halo behind jelly
        fb.DrawGlowFast(cx, cy, kRestRadius * 0.85f, kRestRadius * 1.65f, outer_be,
                        static_cast<uint8_t>(75 + squish_flash_ * 65.0f));

        // Layer 2: WatchOS 3-layer translucent jewel jelly body (Retina-AA!)
        Rgb deep_rgb = ScaleRgb(pri, 0.72f);
        Rgb core_rgb = LerpRgb(pri, {255, 255, 255}, 0.42f + squish_flash_ * 0.20f);
        fb.FillPolyFast(px_, py_, kRingNodes, PackBe565(deep_rgb.r, deep_rgb.g, deep_rgb.b), 255);
        float mx[kRingNodes], my[kRingNodes];
        float ix[kRingNodes], iy[kRingNodes];
        for (int i = 0; i < kRingNodes; ++i) {
            mx[i] = cx + (px_[i] - cx) * 0.90f;
            my[i] = cy + (py_[i] - cy) * 0.90f;
            ix[i] = cx + (px_[i] - cx) * 0.62f - 4.0f;
            iy[i] = cy + (py_[i] - cy) * 0.62f - 6.0f;
        }
        fb.FillPolyFast(mx, my, kRingNodes, outer_be, 255);
        fb.FillPolyFast(ix, iy, kRingNodes, PackBe565(core_rgb.r, core_rgb.g, core_rgb.b), 165);

        // Smooth Retina-AA glossy glass rim + domed specular highlights
        for (int i = 0; i < kRingNodes; ++i) {
            int j = (i + 1) % kRingNodes;
            fb.DrawCapsuleFast(px_[i], py_[i], px_[j], py_[j], 3.2f, wht_be, 108);
        }
        float hx = cx + spec_dx_ * kRestRadius * 0.86f;
        float hy = cy + spec_dy_ * kRestRadius * 0.86f;
        fb.FillEllipseRotFast(hx, hy, 25.0f, 11.0f, -0.52f, wht_be, 215);
        fb.FillCircleFast(hx - 18.0f, hy + 18.0f, 5.2f, wht_be, 185);

        // Layer 3: Expressive Bog-style living eyes lagging smoothly with inertia!
        float ex = eye_x_spring_.pos;
        float ey = eye_y_spring_.pos;
        if (shiver_timer_ > 0.0f) {
            ex += std::sin(time_ * 68.0f) * 3.5f;
            ey += std::cos(time_ * 58.0f) * 2.5f;
        }
        float ex_l = ex - 24.0f;
        float ex_r = ex + 24.0f;
        uint16_t dark_be = PackHexBe565(0x0B0F1A);

        if (wince_timer_ > 0.0f) {
            // Crisp "> <" wince on hard wall slam!
            fb.DrawCapsuleFast(ex_l - 9.0f, ey - 7.0f, ex_l + 6.0f, ey, 3.0f, dark_be, 255);
            fb.DrawCapsuleFast(ex_l + 6.0f, ey, ex_l - 9.0f, ey + 7.0f, 3.0f, dark_be, 255);
            fb.DrawCapsuleFast(ex_r + 9.0f, ey - 7.0f, ex_r - 6.0f, ey, 3.0f, dark_be, 255);
            fb.DrawCapsuleFast(ex_r - 6.0f, ey, ex_r + 9.0f, ey + 7.0f, 3.0f, dark_be, 255);
            fb.DrawRingFast(ex, ey + 18.0f, 4.5f, 2.4f, dark_be, 240);
        } else if (blink_timer_ < 0.0f) {
            fb.DrawCapsuleFast(ex_l - 10.0f, ey, ex_l + 10.0f, ey, 3.0f, dark_be, 255);
            fb.DrawCapsuleFast(ex_r - 10.0f, ey, ex_r + 10.0f, ey, 3.0f, dark_be, 255);
        } else {
            // Porcelain-shaded WatchOS sclera + iris halo + obsidian pupil + dual catchlights
            fb.FillRRectVGradSmooth(ex_l - 13.0f, ey - 16.0f, 26.0f, 32.0f, 12.0f,
                                    {255, 255, 255}, {216, 228, 244}, 255);
            fb.FillRRectVGradSmooth(ex_r - 13.0f, ey - 16.0f, 26.0f, 32.0f, 12.0f,
                                    {255, 255, 255}, {216, 228, 244}, 255);
            float po_x = std::clamp((centroid_x_ - ex) * 0.25f, -5.0f, 5.0f);
            float po_y = std::clamp((centroid_y_ - ey) * 0.25f, -5.0f, 5.0f);
            fb.FillCircleFast(ex_l + po_x, ey + po_y, 7.6f, dark_be, 255);
            fb.FillCircleFast(ex_r + po_x, ey + po_y, 7.6f, dark_be, 255);
            fb.DrawRingFast(ex_l + po_x, ey + po_y, 6.4f, 1.4f, outer_be, 125);
            fb.DrawRingFast(ex_r + po_x, ey + po_y, 6.4f, 1.4f, outer_be, 125);
            fb.FillCircleFast(ex_l + po_x - 2.4f, ey + po_y - 2.4f, 2.5f, wht_be, 255);
            fb.FillCircleFast(ex_r + po_x - 2.4f, ey + po_y - 2.4f, 2.5f, wht_be, 255);
            fb.FillCircleFast(ex_l + po_x + 2.2f, ey + po_y + 2.2f, 1.2f, PackHexBe565(0xD8F8FF), 220);
            fb.FillCircleFast(ex_r + po_x + 2.2f, ey + po_y + 2.2f, 1.2f, PackHexBe565(0xD8F8FF), 220);
            // Rosy cheeks + smooth tapered Bezier smile
            fb.FillCircleFast(ex_l - 12.0f, ey + 15.0f, 6.5f, PackHexBe565(0xFF5C8A), 78);
            fb.FillCircleFast(ex_r + 12.0f, ey + 15.0f, 6.5f, PackHexBe565(0xFF5C8A), 78);
            fb.DrawQuadBezierSmooth(ex - 9.0f, ey + 16.0f, ex, ey + 24.5f, ex + 9.0f, ey + 16.0f,
                                    1.4f, 2.2f, 1.4f, dark_be, 235);
        }

        // Layer 4: Impact sparks
        for (const auto& s : sparks_) {
            uint8_t a = static_cast<uint8_t>(std::clamp(s.life * 480.0f, 0.0f, 255.0f));
            fb.FillCircleFast(s.x, s.y, 4.5f * (s.life + 0.2f), wht_be, a);
        }
    }

private:
    static constexpr int kRingNodes = 16;
    static constexpr int kCenterIdx = 16;
    static constexpr int kTotalNodes = 17;
    static constexpr float kRestRadius = 76.0f;

    struct Spark {
        float x, y, vx, vy, life;
    };
    struct Ripple {
        float x, y, r, alpha;
    };

    void ResetBlob(float cx, float cy) {
        for (int i = 0; i < kRingNodes; ++i) {
            float a = kTwoPi * static_cast<float>(i) / kRingNodes;
            px_[i] = ox_[i] = cx + std::cos(a) * kRestRadius;
            py_[i] = oy_[i] = cy + std::sin(a) * kRestRadius;
        }
        px_[kCenterIdx] = ox_[kCenterIdx] = cx;
        py_[kCenterIdx] = oy_[kCenterIdx] = cy;
        centroid_x_ = cx;
        centroid_y_ = cy;
    }

    void SpawnImpactFX(float x, float y, int count) {
        if (ripples_.size() < 6) ripples_.push_back({x, y, 10.0f, 210.0f});
        for (int i = 0; i < count && sparks_.size() < 40; ++i) {
            float a = RandRange(0.0f, kTwoPi);
            float sp = RandRange(90.0f, 260.0f);
            sparks_.push_back({x, y, std::cos(a) * sp, std::sin(a) * sp, RandRange(0.26f, 0.55f)});
        }
    }

    void SolveDist(int a, int b, float rest, float stiff) {
        float dx = px_[b] - px_[a];
        float dy = py_[b] - py_[a];
        float d = std::sqrt(dx * dx + dy * dy);
        if (d < 1e-4f) return;
        float diff = (d - rest) / d * 0.5f * stiff;
        float cx = dx * diff;
        float cy = dy * diff;
        if (!(dragging_ && a == drag_node_)) {
            px_[a] += cx;
            py_[a] += cy;
        }
        if (!(dragging_ && b == drag_node_)) {
            px_[b] -= cx;
            py_[b] -= cy;
        }
    }

    ToyContext ctx_{};
    float px_[kTotalNodes]{};
    float py_[kTotalNodes]{};
    float ox_[kTotalNodes]{};
    float oy_[kTotalNodes]{};
    float centroid_x_ = 240.0f, centroid_y_ = 240.0f;
    Spring1D eye_x_spring_, eye_y_spring_;
    float spec_dx_ = -0.32f, spec_dy_ = -0.36f;
    bool dragging_ = false;
    int drag_node_ = -1;
    float touch_x_ = 0, touch_y_ = 0, prev_tx_ = 0, prev_ty_ = 0;
    float time_ = 0.0f;
    float blink_timer_ = 3.0f;
    float hit_cooldown_ = 0.0f;
    float squish_flash_ = 0.0f;
    float wince_timer_ = 0.0f;
    float shiver_timer_ = 0.0f;
    std::vector<Spark> sparks_;
    std::vector<Ripple> ripples_;
};

// ============================================================================
// 2. marble_maze（重力迷宫）— Full-Screen SQUARE 9x9 Randomized DFS Labyrinth!
// Native 480x480 square AMOLED design: freshly generated unique solvable square
// maze on EVERY open, glowing beveled corridors, 3 golden stars, radiant portal!
// ============================================================================
class MarbleMazeToy : public ToyBase {
public:
    const char* id() const override { return "marble_maze"; }
    const char* name() const override { return "重力迷宫"; }
    ToyCategory category() const override { return ToyCategory::PHYSICS; }

    void onEnter(const ToyContext& ctx) override {
        ctx_ = ctx;
        GenerateMaze();
    }

    void onUpdate(float dt, const ImuState& imu, float /*mic_rms*/) override {
        dt = std::clamp(dt, 0.004f, 0.030f);
        time_ += dt;
        if (hit_cd_ > 0.0f) hit_cd_ -= dt;

        if (win_t_ > 0.0f) {
            win_t_ -= dt;
            if (win_t_ <= 0.0f) GenerateMaze();
            return;
        }

        if (imu.is_shaking && imu.shake_intensity > 0.38f) {
            GenerateMaze();
            AudioSfxService::GetInstance().Play(SfxType::BUBBLE_POP);
            return;
        }

        float g_scale = std::max(0.25f, imu.gravity_scale);
        float ax = (imu.gravity_x * 1820.0f + imu.linear_ax * 820.0f) * g_scale;
        float ay = (imu.gravity_y * 1820.0f + imu.linear_ay * 820.0f) * g_scale;
        if (touch_down_) {
            ax += (touch_x_ - bx_) * 6.5f;
            ay += (touch_y_ - by_) * 6.5f;
        }

        vx_ += ax * dt;
        vy_ += ay * dt;
        float damp = std::pow(0.966f, dt * 60.0f);
        vx_ *= damp;
        vy_ *= damp;
        float spd = std::hypot(vx_, vy_);
        if (spd > 660.0f) {
            vx_ = vx_ / spd * 660.0f;
            vy_ = vy_ / spd * 660.0f;
        }

        constexpr int kSub = 4;
        float sdt = dt / kSub;
        constexpr float kHitR = kMarbleR + kWallHalf;
        for (int s = 0; s < kSub; ++s) {
            bx_ += vx_ * sdt;
            by_ += vy_ * sdt;

            // 1. Outer square arena bounds
            if (bx_ < kOrgX + kHitR) {
                bx_ = kOrgX + kHitR;
                if (vx_ < 0.0f) { vx_ = -vx_ * 0.42f; PlayWallHit(std::fabs(vx_)); }
            } else if (bx_ > kMaxX - kHitR) {
                bx_ = kMaxX - kHitR;
                if (vx_ > 0.0f) { vx_ = -vx_ * 0.42f; PlayWallHit(std::fabs(vx_)); }
            }
            if (by_ < kOrgY + kHitR) {
                by_ = kOrgY + kHitR;
                if (vy_ < 0.0f) { vy_ = -vy_ * 0.42f; PlayWallHit(std::fabs(vy_)); }
            } else if (by_ > kMaxY - kHitR) {
                by_ = kMaxY - kHitR;
                if (vy_ > 0.0f) { vy_ = -vy_ * 0.42f; PlayWallHit(std::fabs(vy_)); }
            }

            // 2. Local neighborhood interior square wall segment collisions (capsule-vs-circle!)
            int cc = std::clamp(static_cast<int>((bx_ - kOrgX) / kCell), 0, kGrid - 1);
            int cr = std::clamp(static_cast<int>((by_ - kOrgY) / kCell), 0, kGrid - 1);

            auto collide_seg = [&](float x0, float y0, float x1, float y1) {
                float sx = x1 - x0, sy = y1 - y0;
                float l2 = sx * sx + sy * sy;
                float t = std::clamp(((bx_ - x0) * sx + (by_ - y0) * sy) / l2, 0.0f, 1.0f);
                float px = x0 + sx * t, py = y0 + sy * t;
                float dx = bx_ - px, dy = by_ - py;
                float d2 = dx * dx + dy * dy;
                if (d2 < kHitR * kHitR && d2 > 1e-4f) {
                    float d = std::sqrt(d2);
                    float ux = dx / d, uy = dy / d;
                    bx_ = px + ux * kHitR;
                    by_ = py + uy * kHitR;
                    float vn = vx_ * ux + vy_ * uy;
                    if (vn < 0.0f) {
                        vx_ -= 1.42f * vn * ux;
                        vy_ -= 1.42f * vn * uy;
                        PlayWallHit(-vn);
                    }
                }
            };

            // Horizontal interior walls near (cr, cc)
            for (int r = std::max(1, cr); r <= std::min(kGrid - 1, cr + 1); ++r) {
                float wy = kOrgY + static_cast<float>(r) * kCell;
                for (int c = std::max(0, cc - 1); c <= std::min(kGrid - 1, cc + 1); ++c) {
                    if (!h_wall_[r][c]) continue;
                    float wx0 = kOrgX + static_cast<float>(c) * kCell;
                    collide_seg(wx0, wy, wx0 + kCell, wy);
                }
            }
            // Vertical interior walls near (cr, cc)
            for (int r = std::max(0, cr - 1); r <= std::min(kGrid - 1, cr + 1); ++r) {
                float wy0 = kOrgY + static_cast<float>(r) * kCell;
                for (int c = std::max(1, cc); c <= std::min(kGrid - 1, cc + 1); ++c) {
                    if (!v_wall_[r][c]) continue;
                    float wx = kOrgX + static_cast<float>(c) * kCell;
                    collide_seg(wx, wy0, wx, wy0 + kCell);
                }
            }

            // 3. Collectible energy stars
            for (int i = 0; i < kNumStars; ++i) {
                if (!stars_[i].collected &&
                    std::hypot(bx_ - stars_[i].x, by_ - stars_[i].y) < kMarbleR + 10.0f) {
                    stars_[i].collected = true;
                    stars_got_++;
                    AudioSfxService::GetInstance().Play(SfxType::PENTATONIC_NOTE, stars_got_ + 2);
                }
            }

            // 4. Radiant square exit portal!
            if (std::hypot(bx_ - goal_x_, by_ - goal_y_) < kGoalR) {
                win_t_ = 0.85f;
                wins_++;
                AudioSfxService::GetInstance().Play(SfxType::SCORE_CHIME);
                return;
            }
        }

        trail_[trail_head_] = {bx_, by_};
        trail_head_ = (trail_head_ + 1) % kTrailLen;
        if (trail_count_ < kTrailLen) trail_count_++;
    }

    void onTouch(const TouchEvent& ev) override {
        if (ev.type == TouchType::DOWN || ev.type == TouchType::MOVE) {
            touch_down_ = true;
            touch_x_ = static_cast<float>(ev.x);
            touch_y_ = static_cast<float>(ev.y);
        } else if (ev.type == TouchType::UP) {
            touch_down_ = false;
        }
    }

    void onRender(Canvas480& fb) override {
        fb.ClearBlack();
        Rgb pri = UnpackRgb(ctx_.primary_rgb);
        uint16_t frame_be = PackHexBe565(0x334155);
        uint16_t wall_be = PackBe565(pri.r, pri.g, pri.b);
        Rgb wall_hi = LerpRgb(pri, {255, 255, 255}, 0.35f);
        uint16_t wall_hi_be = PackBe565(wall_hi.r, wall_hi.g, wall_hi.b);

        // Full-screen sculpted square dark obsidian labyrinth base + brushed titanium outer frame!
        fb.FillRRectFast(kOrgX - 6.0f, kOrgY - 6.0f, kArenaW + 12.0f, kArenaW + 12.0f, 18.0f,
                         frame_be, 255);
        fb.FillRRectFast(kOrgX - 1.0f, kOrgY - 1.0f, kArenaW + 2.0f, kArenaW + 2.0f, 13.0f,
                         PackHexBe565(0x060A12), 255);

        // Subtle recessed corridor grid lines (Apple Watch precision aesthetic)
        uint16_t grid_be = PackHexBe565(0x0E1624);
        for (int i = 1; i < kGrid; ++i) {
            int p = static_cast<int>(kOrgX + static_cast<float>(i) * kCell);
            fb.FillHLine(static_cast<int>(kOrgX + 4), static_cast<int>(kMaxX - 4), p, grid_be);
        }

        // Draw coalesced horizontal interior walls (super crisp & fast!)
        for (int r = 1; r < kGrid; ++r) {
            float wy = kOrgY + static_cast<float>(r) * kCell;
            int c = 0;
            while (c < kGrid) {
                if (!h_wall_[r][c]) { c++; continue; }
                int c0 = c;
                while (c < kGrid && h_wall_[r][c]) c++;
                float x0 = kOrgX + static_cast<float>(c0) * kCell;
                float x1 = kOrgX + static_cast<float>(c) * kCell;
                fb.DrawCapsuleFast(x0, wy, x1, wy, kWallHalf, wall_be, 240);
                fb.FillHLine(static_cast<int>(x0), static_cast<int>(x1), static_cast<int>(wy - 1),
                             wall_hi_be);
            }
        }
        // Draw coalesced vertical interior walls
        for (int c = 1; c < kGrid; ++c) {
            float wx = kOrgX + static_cast<float>(c) * kCell;
            int r = 0;
            while (r < kGrid) {
                if (!v_wall_[r][c]) { r++; continue; }
                int r0 = r;
                while (r < kGrid && v_wall_[r][c]) r++;
                float y0 = kOrgY + static_cast<float>(r0) * kCell;
                float y1 = kOrgY + static_cast<float>(r) * kCell;
                fb.DrawCapsuleFast(wx, y0, wx, y1, kWallHalf, wall_be, 240);
            }
        }

        // Collectible spinning golden energy stars
        uint16_t star_col = PackHexBe565(0xFDE047);
        for (int i = 0; i < kNumStars; ++i) {
            if (stars_[i].collected) continue;
            fb.DrawStarFast(stars_[i].x, stars_[i].y, 9.0f, 4.0f, time_ * 2.8f + i, star_col);
        }

        // Pulsing radiant golden exit portal
        float gp = 0.5f + 0.5f * std::sin(time_ * 4.5f);
        uint16_t gold = PackHexBe565(0xFFD166);
        fb.DrawGlowFast(goal_x_, goal_y_, kGoalR * 0.7f, kGoalR + 16.0f + gp * 4.0f, gold, 155);
        fb.FillCircleFast(goal_x_, goal_y_, kGoalR, PackHexBe565(0x04070D), 255);
        fb.DrawRingFast(goal_x_, goal_y_, kGoalR, 3.2f, gold, 255);

        if (win_t_ > 0.0f) {
            float a = win_t_ / 0.85f;
            fb.DrawRingFast(goal_x_, goal_y_, 18.0f + (1.0f - a) * 195.0f, 7.5f,
                            PackHexBe565(0x00F5D4), static_cast<uint8_t>(a * 235.0f));
        } else {
            for (int i = 0; i < trail_count_; ++i) {
                int idx = (trail_head_ - 1 - i + kTrailLen) % kTrailLen;
                float fade = 1.0f - static_cast<float>(i) / static_cast<float>(kTrailLen);
                fb.FillCircleFast(trail_[idx].x, trail_[idx].y, kMarbleR * (0.35f + fade * 0.52f),
                                  PackHexBe565(0x7DD3FC), static_cast<uint8_t>(fade * 85.0f));
            }
            fb.FillCircleFast(bx_ + 1.5f, by_ + 2.5f, kMarbleR, PackHexBe565(0x020408), 140);
            fb.FillCircleFast(bx_, by_, kMarbleR, PackHexBe565(0x94A3B8), 255);
            fb.FillCircleFast(bx_ - 1.5f, by_ - 1.8f, kMarbleR * 0.78f, PackHexBe565(0xE2E8F0), 255);
            fb.FillCircleFast(bx_ - 3.0f, by_ - 3.2f, 3.2f, PackHexBe565(0xFFFFFF), 255);
        }

        // Compact WatchOS level badge centered along top bezel
        char buf[24];
        std::snprintf(buf, sizeof(buf), "LV %02d  * %d/%d", wins_ + 1, stars_got_, kNumStars);
        fb.DrawVectorText(240.0f, 20.0f, buf, 1.8f, {226, 232, 240}, 230, true);
    }

private:
    static constexpr int kGrid = 9;
    static constexpr float kCell = 44.0f;
    static constexpr float kArenaW = kGrid * kCell;          // 396px square fits inside curved corners!
    static constexpr float kOrgX = (480.0f - kArenaW) * 0.5f;  // 42.0f
    static constexpr float kOrgY = (480.0f - kArenaW) * 0.5f;  // 42.0f
    static constexpr float kMaxX = kOrgX + kArenaW;
    static constexpr float kMaxY = kOrgY + kArenaW;
    static constexpr float kWallHalf = 3.0f;
    static constexpr float kMarbleR = 10.0f;
    static constexpr float kGoalR = 14.5f;
    static constexpr int kTrailLen = 7;
    static constexpr int kNumStars = 3;
    struct Pt { float x, y; };
    struct Star { float x, y; bool collected; };

    void PlayWallHit(float vn) {
        if (vn > 65.0f && hit_cd_ <= 0.0f) {
            AudioSfxService::GetInstance().Play(SfxType::WOOD_CLACK, 0);
            hit_cd_ = 0.075f;
        }
    }

    void GenerateMaze() {
        for (int r = 0; r <= kGrid; ++r) {
            for (int c = 0; c <= kGrid; ++c) {
                h_wall_[r][c] = true;
                v_wall_[r][c] = true;
            }
        }
        bool vis[kGrid][kGrid]{};
        int sr_stack[kGrid * kGrid];
        int sc_stack[kGrid * kGrid];
        int sp = 0;

        // Randomized start corner -> opposite exit corner on every fresh run!
        int corner = static_cast<int>(esp_random() % 4);
        int start_r = (corner & 1) ? (kGrid - 1) : 0;
        int start_c = (corner & 2) ? (kGrid - 1) : 0;
        int goal_r = (kGrid - 1) - start_r;
        int goal_c = (kGrid - 1) - start_c;

        vis[start_r][start_c] = true;
        sr_stack[sp] = start_r;
        sc_stack[sp] = start_c;
        sp++;

        while (sp > 0) {
            int cr = sr_stack[sp - 1];
            int cc = sc_stack[sp - 1];
            int dirs[4] = {0, 1, 2, 3};
            for (int i = 3; i > 0; --i) {
                int j = static_cast<int>(esp_random() % (i + 1));
                std::swap(dirs[i], dirs[j]);
            }
            bool carved = false;
            for (int d = 0; d < 4; ++d) {
                int nr = cr, nc = cc;
                if (dirs[d] == 0) nr--;
                else if (dirs[d] == 1) nr++;
                else if (dirs[d] == 2) nc--;
                else nc++;
                if (nr < 0 || nr >= kGrid || nc < 0 || nc >= kGrid || vis[nr][nc]) continue;

                if (nr == cr - 1) h_wall_[cr][cc] = false;
                else if (nr == cr + 1) h_wall_[nr][cc] = false;
                else if (nc == cc - 1) v_wall_[cr][cc] = false;
                else v_wall_[cr][nc] = false;

                vis[nr][nc] = true;
                sr_stack[sp] = nr;
                sc_stack[sp] = nc;
                sp++;
                carved = true;
                break;
            }
            if (!carved) sp--;
        }

        // Carve 3 extra shortcuts so the square labyrinth has fun alternative routes
        for (int k = 0; k < 3; ++k) {
            int rr = 1 + static_cast<int>(esp_random() % (kGrid - 2));
            int cc = 1 + static_cast<int>(esp_random() % (kGrid - 2));
            if (esp_random() & 1) h_wall_[rr][cc] = false;
            else v_wall_[rr][cc] = false;
        }

        bx_ = kOrgX + (static_cast<float>(start_c) + 0.5f) * kCell;
        by_ = kOrgY + (static_cast<float>(start_r) + 0.5f) * kCell;
        goal_x_ = kOrgX + (static_cast<float>(goal_c) + 0.5f) * kCell;
        goal_y_ = kOrgY + (static_cast<float>(goal_r) + 0.5f) * kCell;
        vx_ = vy_ = 0.0f;
        trail_count_ = 0;
        win_t_ = 0.0f;
        stars_got_ = 0;

        // Place 3 golden stars across interior cells
        for (int i = 0; i < kNumStars; ++i) {
            int r = 1 + static_cast<int>(esp_random() % (kGrid - 2));
            int c = 1 + static_cast<int>(esp_random() % (kGrid - 2));
            stars_[i] = {kOrgX + (static_cast<float>(c) + 0.5f) * kCell,
                         kOrgY + (static_cast<float>(r) + 0.5f) * kCell, false};
        }
    }

    ToyContext ctx_{};
    bool h_wall_[kGrid + 1][kGrid + 1]{};
    bool v_wall_[kGrid + 1][kGrid + 1]{};
    Star stars_[kNumStars]{};
    int stars_got_ = 0;
    float bx_ = 64.0f, by_ = 64.0f, vx_ = 0.0f, vy_ = 0.0f;
    float goal_x_ = 416.0f, goal_y_ = 416.0f;
    float time_ = 0.0f, win_t_ = 0.0f, hit_cd_ = 0.0f;
    int wins_ = 0;
    bool touch_down_ = false;
    float touch_x_ = 240.0f, touch_y_ = 240.0f;
    std::array<Pt, kTrailLen> trail_{};
    int trail_head_ = 0, trail_count_ = 0;
};

// ============================================================================
// 3. zen_sand（禅意流沙）— Ultra-Smooth 320-Grain 360-Deg Gravity Flowing Sand Box!
// O(N) 32x32 spatial piling & avalanche physics (<0.5ms sim, 50+ FPS), finger push ripples,
// shake galaxy swirl, and 3 curated luminous sand palettes!
// ============================================================================
class ZenSandToy : public ToyBase {
public:
    const char* id() const override { return "zen_sand"; }
    const char* name() const override { return "禅意流沙"; }
    ToyCategory category() const override { return ToyCategory::PHYSICS; }

    void onEnter(const ToyContext& ctx) override {
        ctx_ = ctx;
        palette_idx_ = 0;
        ripples_.clear();
        SpawnSand();
    }

    void onUpdate(float dt, const ImuState& imu, float /*mic_rms*/) override {
        dt = std::clamp(dt, 0.004f, 0.032f);
        if (shake_cd_ > 0.0f) shake_cd_ -= dt;

        // Shake throws all grains into a sparkling vortex swirl!
        if (imu.is_shaking && imu.shake_intensity > 0.28f) {
            for (auto& p : grains_) {
                float dx = p.x - 240.0f;
                float dy = p.y - 240.0f;
                float inv = 1.0f / std::max(18.0f, std::sqrt(dx * dx + dy * dy));
                // Tangential swirl + random burst
                p.vx += (-dy * inv * 460.0f + RandRange(-220.0f, 220.0f)) * dt * 4.5f;
                p.vy += (dx * inv * 460.0f + RandRange(-220.0f, 220.0f)) * dt * 4.5f;
            }
            if (shake_cd_ <= 0.0f) {
                shake_cd_ = 0.22f;
                AudioSfxService::GetInstance().PlayAmbient(SfxType::SAND_RUSTLE, 0.55f);
            }
        }

        // 1. Build ultra-fast O(N) 32x32 spatial density grid (13.5px cells) for realistic piling!
        std::memset(cell_cnt_, 0, sizeof(cell_cnt_));
        std::memset(cell_cx_, 0, sizeof(cell_cx_));
        std::memset(cell_cy_, 0, sizeof(cell_cy_));

        for (const auto& p : grains_) {
            int cx = std::clamp(static_cast<int>((p.x - kBoxMin) * kInvCell), 0, kGrid - 1);
            int cy = std::clamp(static_cast<int>((p.y - kBoxMin) * kInvCell), 0, kGrid - 1);
            int idx = cy * kGrid + cx;
            cell_cnt_[idx]++;
            cell_cx_[idx] += p.x;
            cell_cy_[idx] += p.y;
        }

        float gx = imu.gravity_x * 920.0f * imu.gravity_scale + imu.linear_ax * 380.0f;
        float gy = imu.gravity_y * 920.0f * imu.gravity_scale + imu.linear_ay * 380.0f;
        float damp = std::pow(0.935f, dt * 60.0f);
        float total_speed = 0.0f;

        for (auto& p : grains_) {
            p.vx += gx * dt;
            p.vy += gy * dt;

            // Granular piling & avalanche pressure gradient from 3x3 neighbor cells (zero O(N^2)!)
            int cx = std::clamp(static_cast<int>((p.x - kBoxMin) * kInvCell), 0, kGrid - 1);
            int cy = std::clamp(static_cast<int>((p.y - kBoxMin) * kInvCell), 0, kGrid - 1);
            int idx = cy * kGrid + cx;
            int cnt = cell_cnt_[idx];
            if (cnt > 1) {
                float mx = cell_cx_[idx] / static_cast<float>(cnt);
                float my = cell_cy_[idx] / static_cast<float>(cnt);
                float rx = p.x - mx;
                float ry = p.y - my;
                float d2 = rx * rx + ry * ry;
                if (d2 > 0.25f) {
                    float push = std::min(580.0f, static_cast<float>(cnt - 1) * 145.0f);
                    float inv_d = 1.0f / std::sqrt(d2);
                    p.vx += rx * inv_d * push * dt;
                    p.vy += ry * inv_d * push * dt;
                } else {
                    p.vx += RandRange(-95.0f, 95.0f) * dt;
                    p.vy += RandRange(-95.0f, 95.0f) * dt;
                }
            }
            // Density-gradient slope slide (grains naturally flow from tall piles into open pockets!)
            int c_l = (cx > 0) ? cell_cnt_[idx - 1] : 5;
            int c_r = (cx + 1 < kGrid) ? cell_cnt_[idx + 1] : 5;
            int c_u = (cy > 0) ? cell_cnt_[idx - kGrid] : 5;
            int c_d = (cy + 1 < kGrid) ? cell_cnt_[idx + kGrid] : 5;
            p.vx += static_cast<float>(c_l - c_r) * 140.0f * dt;
            p.vy += static_cast<float>(c_u - c_d) * 140.0f * dt;

            // Interactive finger push & swirl field
            if (finger_down_) {
                float fx = p.x - finger_x_;
                float fy = p.y - finger_y_;
                float d2 = fx * fx + fy * fy;
                constexpr float kFingerR = 64.0f;
                if (d2 < kFingerR * kFingerR && d2 > 0.5f) {
                    float d = std::sqrt(d2);
                    float w = 1.0f - d / kFingerR;
                    float inv = 1.0f / d;
                    p.vx += (fx * inv * 1250.0f * w + finger_vx_ * 0.45f * w) * dt * 3.0f;
                    p.vy += (fy * inv * 1250.0f * w + finger_vy_ * 0.45f * w) * dt * 3.0f;
                }
            }

            p.vx *= damp;
            p.vy *= damp;
            p.vx = std::clamp(p.vx, -680.0f, 680.0f);
            p.vy = std::clamp(p.vy, -680.0f, 680.0f);
            p.x += p.vx * dt;
            p.y += p.vy * dt;

            // Rounded-square sandbox wall containment with soft granular bounce
            float min_b = kBoxMin + p.r;
            float max_b = kBoxMax - p.r;
            if (p.x < min_b) { p.x = min_b; p.vx = std::fabs(p.vx) * 0.28f; }
            if (p.x > max_b) { p.x = max_b; p.vx = -std::fabs(p.vx) * 0.28f; }
            if (p.y < min_b) { p.y = min_b; p.vy = std::fabs(p.vy) * 0.28f; }
            if (p.y > max_b) { p.y = max_b; p.vy = -std::fabs(p.vy) * 0.28f; }

            // Trim the 4 physical rounded glass corners smoothly (R = 82px)
            float dx_c = std::fabs(p.x - 240.0f) - (kHalfBox - kCornerR);
            float dy_c = std::fabs(p.y - 240.0f) - (kHalfBox - kCornerR);
            if (dx_c > 0.0f && dy_c > 0.0f) {
                float d = std::sqrt(dx_c * dx_c + dy_c * dy_c);
                float max_cr = kCornerR - p.r;
                if (d > max_cr && d > 0.1f) {
                    float nx = (p.x >= 240.0f ? 1.0f : -1.0f) * (dx_c / d);
                    float ny = (p.y >= 240.0f ? 1.0f : -1.0f) * (dy_c / d);
                    p.x -= nx * (d - max_cr);
                    p.y -= ny * (d - max_cr);
                    float vn = p.vx * nx + p.vy * ny;
                    if (vn > 0.0f) {
                        p.vx -= 1.25f * vn * nx;
                        p.vy -= 1.25f * vn * ny;
                    }
                }
            }

            total_speed += std::fabs(p.vx) + std::fabs(p.vy);
        }

        // Gentle sand rustle sound when sand cascades briskly
        float avg_sp = total_speed / static_cast<float>(kNumGrains);
        if (avg_sp > 85.0f && shake_cd_ <= 0.0f) {
            shake_cd_ = 0.26f;
            AudioSfxService::GetInstance().PlayAmbient(
                SfxType::SAND_RUSTLE, std::clamp((avg_sp - 70.0f) / 360.0f, 0.12f, 0.42f));
        }

        finger_vx_ *= 0.80f;
        finger_vy_ *= 0.80f;

        for (auto& r : ripples_) {
            r.r += 165.0f * dt;
            r.a -= 320.0f * dt;
        }
        ripples_.erase(std::remove_if(ripples_.begin(), ripples_.end(),
                                      [](const Ripple& r) { return r.a <= 3.0f; }),
                       ripples_.end());
    }

    void onTouch(const TouchEvent& ev) override {
        if (ev.type == TouchType::DOWN) {
            // Top subtle palette pill (y: 12..62, x: 160..320) cycles sand color themes
            if (ev.y >= 12 && ev.y <= 62 && ev.x >= 150 && ev.x <= 330) {
                palette_idx_ = (palette_idx_ + 1) % 3;
                AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, palette_idx_);
                return;
            }
            finger_down_ = true;
            finger_x_ = static_cast<float>(ev.x);
            finger_y_ = static_cast<float>(ev.y);
            finger_vx_ = finger_vy_ = 0.0f;
            ripples_.push_back({finger_x_, finger_y_, 18.0f, 185.0f});
        } else if (ev.type == TouchType::MOVE && finger_down_) {
            float nx = static_cast<float>(ev.x);
            float ny = static_cast<float>(ev.y);
            finger_vx_ = std::clamp((nx - finger_x_) * 45.0f, -900.0f, 900.0f);
            finger_vy_ = std::clamp((ny - finger_y_) * 45.0f, -900.0f, 900.0f);
            finger_x_ = nx;
            finger_y_ = ny;
            if (ripples_.size() < 6) {
                ripples_.push_back({nx, ny, 14.0f, 140.0f});
            }
            AudioSfxService::GetInstance().PlayAmbient(SfxType::SAND_RUSTLE, 0.25f);
        } else if (ev.type == TouchType::UP) {
            finger_down_ = false;
        }
    }

    void onRender(Canvas480& fb) override {
        fb.ClearBlack();
        uint16_t* dst = fb.Buffer();
        if (dst == nullptr) return;

        Rgb c1, c2, c3;
        if (palette_idx_ == 0) {
            c1 = UnpackRgb(ctx_.primary_rgb);
            c2 = UnpackRgb(ctx_.secondary_rgb);
            c3 = LerpRgb(c1, {255, 250, 230}, 0.62f);
        } else if (palette_idx_ == 1) {
            c1 = {251, 191, 36};   // Sahara Gold
            c2 = {45, 212, 191};   // Oasis Turquoise
            c3 = {254, 243, 199};  // Champagne Sparkle
        } else {
            c1 = {244, 114, 182};  // Sakura Rose
            c2 = {167, 139, 250};  // Amethyst Violet
            c3 = {253, 230, 138};  // Warm Stardust
        }

        uint16_t cols[3] = {
            PackBe565(c1.r, c1.g, c1.b),
            PackBe565(c2.r, c2.g, c2.b),
            PackBe565(c3.r, c3.g, c3.b),
        };
        uint16_t dim_cols[3] = {
            PackBe565(c1.r * 68 / 100, c1.g * 68 / 100, c1.b * 68 / 100),
            PackBe565(c2.r * 68 / 100, c2.g * 68 / 100, c2.b * 68 / 100),
            PackBe565(c3.r * 72 / 100, c3.g * 72 / 100, c3.b * 72 / 100),
        };
        uint16_t hi_be = PackHexBe565(0xFFFFFF);

        // Subtle curved glass sandbox frame hugging the rounded AMOLED corners
        fb.DrawScreenBezelGlow(12.0f, 92.0f, 4.0f, PackBe565(c1.r / 2, c1.g / 2, c1.b / 2), 110);

        // Blazing-fast direct 320-grain luminous crystalline sand blit (~1.5ms total!)
        for (const auto& p : grains_) {
            int ix = static_cast<int>(p.x + 0.5f);
            int iy = static_cast<int>(p.y + 0.5f);
            if (ix < 5 || ix >= 474 || iy < 5 || iy >= 474) continue;
            uint16_t core = cols[p.tone];
            uint16_t edge = dim_cols[p.tone];
            // Sculpted rounded 7x7 / 5x5 jewel sand grain (zero float loops!)
            if (p.big) {
                uint16_t* r0 = dst + (iy - 3) * 480 + ix;
                uint16_t* r1 = dst + (iy - 2) * 480 + ix;
                uint16_t* r2 = dst + (iy - 1) * 480 + ix;
                uint16_t* r3 = dst + iy * 480 + ix;
                uint16_t* r4 = dst + (iy + 1) * 480 + ix;
                uint16_t* r5 = dst + (iy + 2) * 480 + ix;
                uint16_t* r6 = dst + (iy + 3) * 480 + ix;
                r0[-1] = r0[0] = r0[1] = edge;
                r1[-2] = edge; r1[-1] = hi_be; r1[0] = core; r1[1] = core; r1[2] = edge;
                r2[-3] = edge; r2[-2] = core; r2[-1] = core; r2[0] = core; r2[1] = core; r2[2] = core; r2[3] = edge;
                r3[-3] = edge; r3[-2] = core; r3[-1] = core; r3[0] = core; r3[1] = core; r3[2] = core; r3[3] = edge;
                r4[-3] = edge; r4[-2] = core; r4[-1] = core; r4[0] = core; r4[1] = core; r4[2] = core; r4[3] = edge;
                r5[-2] = edge; r5[-1] = core; r5[0] = core; r5[1] = core; r5[2] = edge;
                r6[-1] = r6[0] = r6[1] = edge;
            } else {
                uint16_t* r0 = dst + (iy - 2) * 480 + ix;
                uint16_t* r1 = dst + (iy - 1) * 480 + ix;
                uint16_t* r2 = dst + iy * 480 + ix;
                uint16_t* r3 = dst + (iy + 1) * 480 + ix;
                uint16_t* r4 = dst + (iy + 2) * 480 + ix;
                r0[-1] = r0[0] = r0[1] = edge;
                r1[-2] = edge; r1[-1] = core; r1[0] = core; r1[1] = core; r1[2] = edge;
                r2[-2] = edge; r2[-1] = core; r2[0] = core; r2[1] = core; r2[2] = edge;
                r3[-2] = edge; r3[-1] = core; r3[0] = core; r3[1] = core; r3[2] = edge;
                r4[-1] = r4[0] = r4[1] = edge;
            }
        }

        // Subtle glowing zen finger ripples
        for (const auto& r : ripples_) {
            fb.DrawRingFast(r.x, r.y, r.r, 2.2f, cols[2], static_cast<uint8_t>(r.a));
        }

        // Minimalist top palette pill
        static constexpr const char* kPalNames[3] = {"主题流沙", "鎏金绿洲", "樱花星砂"};
        fb.FillRRectFast(174.0f, 18.0f, 132.0f, 34.0f, 17.0f, PackHexBe565(0x111827), 215);
        fb.DrawUtf8Text(240, 35, kPalNames[palette_idx_], LerpRgb(c1, {255, 255, 255}, 0.55f), 235,
                        true);
    }

private:
    static constexpr int kNumGrains = 320;
    static constexpr int kGrid = 32;
    static constexpr float kBoxMin = 24.0f;
    static constexpr float kBoxMax = 456.0f;
    static constexpr float kHalfBox = (kBoxMax - kBoxMin) * 0.5f;  // 216.0f
    static constexpr float kCornerR = 82.0f;
    static constexpr float kInvCell = static_cast<float>(kGrid) / (kBoxMax - kBoxMin);

    struct Grain {
        float x, y, vx, vy, r;
        uint8_t tone;
        bool big;
    };
    struct Ripple {
        float x, y, r, a;
    };

    void SpawnSand() {
        grains_.clear();
        grains_.reserve(kNumGrains);
        for (int i = 0; i < kNumGrains; ++i) {
            bool big = (i % 3 == 0);
            uint8_t tone = (i % 9 == 0) ? 2 : static_cast<uint8_t>(i & 1);
            grains_.push_back({RandRange(80.0f, 400.0f), RandRange(160.0f, 410.0f),
                               RandRange(-20.0f, 20.0f), RandRange(-10.0f, 10.0f),
                               big ? 4.2f : 3.2f, tone, big});
        }
    }

    ToyContext ctx_{};
    std::vector<Grain> grains_;
    std::vector<Ripple> ripples_;
    int16_t cell_cnt_[kGrid * kGrid]{};
    float cell_cx_[kGrid * kGrid]{};
    float cell_cy_[kGrid * kGrid]{};
    int palette_idx_ = 0;
    bool finger_down_ = false;
    float finger_x_ = 240.0f, finger_y_ = 240.0f;
    float finger_vx_ = 0.0f, finger_vy_ = 0.0f;
    float shake_cd_ = 0.0f;
};

// ============================================================================
// 4. dice_box（物理骰子盒）
// 1..6 glowing 3D-beveled rounded dice, collision bounce on shake, settle total + AI event
// ============================================================================
class DiceBoxToy : public ToyBase {
public:
    const char* id() const override { return "dice_box"; }
    const char* name() const override { return "物理色子"; }
    ToyCategory category() const override { return ToyCategory::PHYSICS; }

    void onEnter(const ToyContext& ctx) override {
        ctx_ = ctx;
        dice_count_ = 2;
        SpawnDice();
    }

    bool onMcpCommand(const std::string& cmd, const cJSON* /*params*/) override {
        if (cmd == "roll_dice" || cmd == "reset") {
            rolling_ = true;
            settle_timer_ = 0.0f;
            result_announced_ = false;
            for (auto& d : dice_) {
                d.vx = RandRange(-520.0f, 520.0f);
                d.vy = RandRange(-520.0f, 520.0f);
                d.v_ang = RandRange(-22.0f, 22.0f);
                d.face = static_cast<int>(esp_random() % 6) + 1;
            }
            AudioSfxService::GetInstance().Play(SfxType::DICE_CLATTER, esp_random() & 7);
            return true;
        }
        return false;
    }

    void onUpdate(float dt, const ImuState& imu, float /*mic_rms*/) override {
        dt = std::clamp(dt, 0.004f, 0.033f);
        if (clatter_cd_ > 0.0f) clatter_cd_ -= dt;

        // Vigorous shake throws the dice
        if (imu.is_shaking && imu.shake_intensity > 0.25f) {
            if (!rolling_) {
                rolling_ = true;
                settle_timer_ = 0.0f;
                result_announced_ = false;
            }
            for (auto& d : dice_) {
                d.vx += (imu.ax * 720.0f + RandRange(-380.0f, 380.0f)) * dt * 2.5f;
                d.vy += (imu.ay * 720.0f + RandRange(-380.0f, 380.0f)) * dt * 2.5f;
                d.v_ang += RandRange(-18.0f, 18.0f);
                if (Rand01() < 0.28f) {
                    d.face = static_cast<int>(esp_random() % 6) + 1;
                }
            }
            if (clatter_cd_ <= 0.0f) {
                clatter_cd_ = 0.09f;
                AudioSfxService::GetInstance().Play(SfxType::DICE_CLATTER, esp_random() & 7);
            }
        }

        float gx = imu.gravity_x * 460.0f * imu.gravity_scale;
        float gy = imu.gravity_y * 460.0f * imu.gravity_scale;
        float max_speed = 0.0f;
        const float half = die_size_ * 0.5f;
        constexpr float kTopY = 78.0f;
        constexpr float kPad = 24.0f;

        for (size_t i = 0; i < dice_.size(); ++i) {
            auto& d = dice_[i];
            d.vx += gx * dt;
            d.vy += gy * dt;
            d.vx *= std::pow(0.945f, dt * 60.0f);
            d.vy *= std::pow(0.945f, dt * 60.0f);
            d.v_ang *= std::pow(0.92f, dt * 60.0f);
            d.x += d.vx * dt;
            d.y += d.vy * dt;
            d.ang += d.v_ang * dt;

            // Wall bounces
            bool hit = false;
            if (d.x < kPad + half) { d.x = kPad + half; d.vx = std::fabs(d.vx) * 0.72f; hit = std::fabs(d.vx) > 45.0f; }
            if (d.x > 480.0f - kPad - half) { d.x = 480.0f - kPad - half; d.vx = -std::fabs(d.vx) * 0.72f; hit = hit || std::fabs(d.vx) > 45.0f; }
            if (d.y < kTopY + half) { d.y = kTopY + half; d.vy = std::fabs(d.vy) * 0.72f; hit = hit || std::fabs(d.vy) > 45.0f; }
            if (d.y > 480.0f - kPad - half) { d.y = 480.0f - kPad - half; d.vy = -std::fabs(d.vy) * 0.72f; hit = hit || std::fabs(d.vy) > 45.0f; }

            if (hit && rolling_ && clatter_cd_ <= 0.0f) {
                clatter_cd_ = 0.08f;
                d.face = static_cast<int>(esp_random() % 6) + 1;
                AudioSfxService::GetInstance().Play(SfxType::DICE_CLATTER, d.face);
            }

            float sp = std::sqrt(d.vx * d.vx + d.vy * d.vy);
            if (sp > max_speed) max_speed = sp;
        }

        // Dice-to-dice elastic collision
        float min_sep = die_size_ * 1.06f;
        for (size_t i = 0; i < dice_.size(); ++i) {
            for (size_t j = i + 1; j < dice_.size(); ++j) {
                float dx = dice_[j].x - dice_[i].x;
                float dy = dice_[j].y - dice_[i].y;
                float d2 = dx * dx + dy * dy;
                if (d2 < min_sep * min_sep && d2 > 0.01f) {
                    float d = std::sqrt(d2);
                    float ux = dx / d, uy = dy / d;
                    float pen = (min_sep - d) * 0.5f;
                    dice_[i].x -= ux * pen;
                    dice_[i].y -= uy * pen;
                    dice_[j].x += ux * pen;
                    dice_[j].y += uy * pen;
                    float rvx = dice_[j].vx - dice_[i].vx;
                    float rvy = dice_[j].vy - dice_[i].vy;
                    float vn = rvx * ux + rvy * uy;
                    if (vn < 0.0f) {
                        float imp = -vn * 0.85f;
                        dice_[i].vx -= ux * imp;
                        dice_[i].vy -= uy * imp;
                        dice_[j].vx += ux * imp;
                        dice_[j].vy += uy * imp;
                        if (-vn > 50.0f && clatter_cd_ <= 0.0f) {
                            clatter_cd_ = 0.08f;
                            AudioSfxService::GetInstance().Play(SfxType::DICE_CLATTER,
                                                                static_cast<int>(i + j));
                        }
                    }
                }
            }
        }

        // Detect settle after roll
        if (rolling_) {
            if (max_speed < 28.0f && !imu.is_shaking) {
                settle_timer_ += dt;
                if (settle_timer_ >= 0.55f) {
                    rolling_ = false;
                    // Snap angles neatly toward 0
                    for (auto& d : dice_) {
                        d.ang = 0.0f;
                        d.v_ang = 0.0f;
                    }
                    AudioSfxService::GetInstance().Play(SfxType::ZERO_DING);
                    if (!result_announced_ && ctx_.emit_ai_event) {
                        result_announced_ = true;
                        int sum = TotalPips();
                        char msg[160];
                        std::snprintf(msg, sizeof(msg),
                                      "用户在骰子盒里掷出了 %d 颗骰子，总点数是 %d 点，请用简短俏皮的一句话点评一下手气。",
                                      dice_count_, sum);
                        ctx_.emit_ai_event("dice_result", msg, false);
                    }
                }
            } else {
                settle_timer_ = 0.0f;
            }
        }
    }

    void onTouch(const TouchEvent& ev) override {
        if (ev.type != TouchType::TAP) return;
        // Top bar adjusts dice count (- / +)
        if (ev.y < 82) {
            if (ev.x < 210 && dice_count_ > 1) {
                dice_count_--;
                SpawnDice();
                AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, dice_count_);
            } else if (ev.x > 270 && dice_count_ < 6) {
                dice_count_++;
                SpawnDice();
                AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, dice_count_);
            }
            return;
        }
        // Tap playfield to toss dice as well
        rolling_ = true;
        settle_timer_ = 0.0f;
        result_announced_ = false;
        for (auto& d : dice_) {
            d.vx = RandRange(-420.0f, 420.0f);
            d.vy = RandRange(-420.0f, 420.0f);
            d.v_ang = RandRange(-14.0f, 14.0f);
            d.face = static_cast<int>(esp_random() % 6) + 1;
        }
        AudioSfxService::GetInstance().Play(SfxType::DICE_CLATTER, 3);
    }

    void onRender(Canvas480& fb) override {
        fb.ClearBlack();
        Rgb pri = UnpackRgb(ctx_.primary_rgb);
        Rgb sec = UnpackRgb(ctx_.secondary_rgb);

        // Top control bar: [-]  N DICE / TOTAL  [+]
        fb.FillRoundedRectAA(110, 18, 52, 42, 14, ScaleRgb(pri, 0.22f), 220);
        fb.DrawVectorText(136, 39, "-", 3.0f, pri, 240, true);
        fb.FillRoundedRectAA(318, 18, 52, 42, 14, ScaleRgb(pri, 0.22f), 220);
        fb.DrawVectorText(344, 39, "+", 3.0f, pri, 240, true);

        char top_lbl[24];
        if (!rolling_) {
            std::snprintf(top_lbl, sizeof(top_lbl), "SUM %d", TotalPips());
        } else {
            std::snprintf(top_lbl, sizeof(top_lbl), "%d DICE", dice_count_);
        }
        fb.DrawVectorText(240, 39, top_lbl, 2.8f, rolling_ ? pri : sec, 250, true);

        // Arena border
        fb.DrawRoundedRectAA(18, 72, 444, 390, 28, 2.0f, ScaleRgb(pri, 0.35f), 170);

        // Draw each glowing rounded die
        for (const auto& d : dice_) {
            DrawDie(fb, d, pri, sec);
        }
    }

private:
    struct Die {
        float x, y, vx, vy, ang, v_ang;
        int face;
    };

    int TotalPips() const {
        int s = 0;
        for (const auto& d : dice_) s += d.face;
        return s;
    }

    void SpawnDice() {
        dice_.clear();
        die_size_ = (dice_count_ <= 2) ? 108.0f : (dice_count_ <= 4 ? 92.0f : 78.0f);
        int cols = (dice_count_ <= 2) ? dice_count_ : (dice_count_ <= 4 ? 2 : 3);
        int rows = (dice_count_ + cols - 1) / cols;
        for (int i = 0; i < dice_count_; ++i) {
            int r = i / cols, c = i % cols;
            float x = 240.0f + (c - (cols - 1) * 0.5f) * (die_size_ + 26.0f);
            float y = 265.0f + (r - (rows - 1) * 0.5f) * (die_size_ + 26.0f);
            dice_.push_back({x, y, 0, 0, 0, 0, static_cast<int>(esp_random() % 6) + 1});
        }
        rolling_ = false;
        result_announced_ = true;
    }

    void DrawDie(Canvas480& fb, const Die& d, Rgb pri, Rgb sec) const {
        float sz = die_size_;
        float x0 = d.x - sz * 0.5f;
        float y0 = d.y - sz * 0.5f;
        float rad = sz * 0.2f;

        // Subtle 3D drop bevel + glowing body
        fb.FillRoundedRectAA(x0 + 4, y0 + 6, sz, sz, rad, ScaleRgb(pri, 0.22f), 180);
        fb.FillRoundedRectAA(x0, y0, sz, sz, rad, ScaleRgb(pri, 0.16f), 255);
        fb.DrawRoundedRectAA(x0, y0, sz, sz, rad, 3.2f, pri, 245);
        // Inner specular edge
        fb.DrawRoundedRectAA(x0 + 5, y0 + 5, sz - 10, sz - 10, rad * 0.7f, 1.4f,
                             LerpRgb(pri, {255, 255, 255}, 0.5f), 100);

        // Pips rotated by d.ang
        float off = sz * 0.24f;
        float pip_r = sz * 0.088f;
        float ca = std::cos(d.ang), sa = std::sin(d.ang);
        auto draw_pip = [&](float lx, float ly, bool accent) {
            float rx = d.x + lx * ca - ly * sa;
            float ry = d.y + lx * sa + ly * ca;
            Rgb col = accent ? sec : LerpRgb(pri, {255, 255, 255}, 0.72f);
            fb.DrawGlowOrb(rx, ry, pip_r, pip_r * 1.9f, col, col, 95);
        };

        switch (d.face) {
            case 1:
                draw_pip(0, 0, true);
                break;
            case 2:
                draw_pip(-off, -off, false);
                draw_pip(off, off, false);
                break;
            case 3:
                draw_pip(-off, -off, false);
                draw_pip(0, 0, true);
                draw_pip(off, off, false);
                break;
            case 4:
                draw_pip(-off, -off, false);
                draw_pip(off, -off, false);
                draw_pip(-off, off, false);
                draw_pip(off, off, false);
                break;
            case 5:
                draw_pip(-off, -off, false);
                draw_pip(off, -off, false);
                draw_pip(0, 0, true);
                draw_pip(-off, off, false);
                draw_pip(off, off, false);
                break;
            case 6:
            default:
                draw_pip(-off, -off, false);
                draw_pip(off, -off, false);
                draw_pip(-off, 0, false);
                draw_pip(off, 0, false);
                draw_pip(-off, off, false);
                draw_pip(off, off, false);
                break;
        }
    }

    ToyContext ctx_{};
    int dice_count_ = 2;
    float die_size_ = 108.0f;
    std::vector<Die> dice_;
    bool rolling_ = false;
    bool result_announced_ = true;
    float settle_timer_ = 0.0f;
    float clatter_cd_ = 0.0f;
};

std::unique_ptr<ToyBase> CreateSoftJellyToy() { return std::make_unique<SoftJellyToy>(); }
std::unique_ptr<ToyBase> CreateMarbleMazeToy() { return std::make_unique<MarbleMazeToy>(); }
std::unique_ptr<ToyBase> CreateZenSandToy() { return std::make_unique<ZenSandToy>(); }
std::unique_ptr<ToyBase> CreateDiceBoxToy() { return std::make_unique<DiceBoxToy>(); }

}  // namespace eggo
