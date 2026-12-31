#include "eggo/hatching_view.h"

#include "eggo/audio_sfx.h"
#include "eggo/settings_store.h"

#include <esp_random.h>
#include <algorithm>
#include <cmath>

namespace eggo {

namespace {
constexpr float kPi = 3.14159265358979f;
constexpr float kTwoPi = 6.28318530717959f;
constexpr float kEggRx = 86.0f;
constexpr float kEggRy = 114.0f;
constexpr float kHatchDur = 1.15f;

inline float Rand01() { return static_cast<float>(esp_random() & 0xFFFFu) / 65535.0f; }
inline float RandRange(float lo, float hi) { return lo + (hi - lo) * Rand01(); }

inline uint32_t LerpHex(uint32_t a, uint32_t b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    int ar = (a >> 16) & 0xFF, ag = (a >> 8) & 0xFF, ab = a & 0xFF;
    int br = (b >> 16) & 0xFF, bg = (b >> 8) & 0xFF, bb = b & 0xFF;
    int r = ar + static_cast<int>((br - ar) * t);
    int g = ag + static_cast<int>((bg - ag) * t);
    int bl = ab + static_cast<int>((bb - ab) * t);
    return (static_cast<uint32_t>(std::clamp(r, 0, 255)) << 16) |
           (static_cast<uint32_t>(std::clamp(g, 0, 255)) << 8) |
           static_cast<uint32_t>(std::clamp(bl, 0, 255));
}

inline float EggHalfWidth(float ny, float rx) {
    if (ny <= -1.0f || ny >= 1.0f) return 0.0f;
    float taper = 1.0f + 0.19f * ny;
    return rx * taper * std::sqrt(1.0f - ny * ny);
}

inline float HatchZigzagNy(float nx) {
    float p = (nx + 1.0f) * 2.5f;
    int seg = static_cast<int>(std::floor(p));
    float f = p - static_cast<float>(seg);
    float tri = (seg & 1) ? (1.0f - f) : f;
    return -0.05f + (tri - 0.5f) * 0.22f;
}
}  // namespace

void HatchingView::Reset() {
    ex_ = 240.0f;
    ey_ = 226.0f;
    vx_ = 0.0f;
    vy_ = 0.0f;
    hop_y_ = 0.0f;
    hop_vy_ = 0.0f;
    wobble_amp_ = 0.0f;
    wobble_phase_ = 0.0f;
    ripple_t_ = 1.0f;
    squash_x_.Snap(1.0f);
    squash_y_.Snap(1.0f);
    time_ = 0.0f;
    palette_idx_ = 0;
    shake_count_ = 0;
    cracks_ = 0;
    bursting_ = false;
    burst_timer_ = 0.0f;
    shake_cd_ = 0.35f;
    tap_cd_ = 0.0f;
    hit_cd_ = 0.0f;
    particles_.clear();
}

void HatchingView::SpawnBurst(float x, float y, int count, uint32_t hex_a, uint32_t hex_b,
                              float spd_min, float spd_max, bool stars) {
    uint16_t ca = PackHexBe565(hex_a);
    uint16_t cb = PackHexBe565(hex_b);
    for (int i = 0; i < count && particles_.size() < 48; ++i) {
        float ang = RandRange(0.0f, kTwoPi);
        float spd = RandRange(spd_min, spd_max);
        float ml = RandRange(0.42f, 0.88f);
        particles_.push_back({x + std::cos(ang) * RandRange(8.0f, 34.0f),
                              y + std::sin(ang) * RandRange(8.0f, 34.0f),
                              std::cos(ang) * spd, std::sin(ang) * spd - 45.0f,
                              RandRange(3.2f, 6.8f), ml, ml, (i & 1) ? ca : cb,
                              stars && ((i & 1) == 0)});
    }
}

void HatchingView::TriggerShakeColor() {
    shake_count_++;
    shake_cd_ = 0.30f;
    palette_idx_ = (palette_idx_ + 1) % static_cast<int>(std::size(kBuiltInPalettes));
    const auto& pal = kBuiltInPalettes[palette_idx_];
    SettingsStore::GetInstance().SetPalette(pal.id, 0);

    squash_x_.Snap(1.18f);
    squash_y_.Snap(0.84f);
    hop_vy_ = -195.0f;
    ripple_t_ = 0.0f;

    // Bog-style celebratory sparkle burst + 3-note ascending crystal chime!
    SpawnBurst(ex_, ey_, 18, pal.primary_rgb, 0xFFFFFF, 85.0f, 215.0f, true);
    AudioSfxService::GetInstance().Play(SfxType::EGG_COLOR_CHIME, palette_idx_);
}

void HatchingView::TriggerCrack() {
    if (bursting_ || tap_cd_ > 0.0f) return;
    tap_cd_ = 0.24f;
    const auto& pal = kBuiltInPalettes[palette_idx_];
    cracks_++;

    if (cracks_ < 3) {
        wobble_amp_ = 10.0f + cracks_ * 3.5f;
        wobble_phase_ = 0.0f;
        squash_x_.Snap(1.09f);
        squash_y_.Snap(0.91f);
        SpawnBurst(ex_ + (cracks_ & 1 ? 20.0f : -20.0f), ey_ - 10.0f, 8, pal.primary_rgb, 0xFFFFFF,
                   55.0f, 145.0f, false);
        AudioSfxService::GetInstance().Play(SfxType::EGG_CRACK);
    } else {
        // 3rd tap: split shell along jagged zig-zag equator & hatch!
        cracks_ = 3;
        bursting_ = true;
        burst_timer_ = 0.0f;
        wobble_amp_ = 0.0f;
        SettingsStore::GetInstance().SetPalette(pal.id, 0);
        SettingsStore::GetInstance().SetHatched(true);
        SpawnBurst(ex_, ey_, 28, pal.primary_rgb, 0xFFFFFF, 115.0f, 285.0f, true);
        AudioSfxService::GetInstance().Play(SfxType::SCORE_CHIME);
    }
}

bool HatchingView::Update(float dt, const ImuState& imu) {
    dt = std::clamp(dt, 0.004f, 0.040f);
    time_ += dt;
    if (shake_cd_ > 0.0f) shake_cd_ -= dt;
    if (tap_cd_ > 0.0f) tap_cd_ -= dt;
    if (hit_cd_ > 0.0f) hit_cd_ -= dt;

    for (auto& p : particles_) {
        p.x += p.vx * dt;
        p.y += p.vy * dt;
        p.vy += 260.0f * dt;
        p.life -= dt;
    }
    particles_.erase(std::remove_if(particles_.begin(), particles_.end(),
                                    [](const Particle& p) { return p.life <= 0.0f; }),
                     particles_.end());

    if (bursting_) {
        burst_timer_ += dt;
        return burst_timer_ >= kHatchDur;
    }

    // Gentle gravity rolling + elastic wall bounce inside square screen
    float gx = imu.gravity_x * 680.0f * imu.gravity_scale;
    float gy = imu.gravity_y * 680.0f * imu.gravity_scale;
    // Soft centering tether when flat so the egg rests proudly in center
    vx_ += (gx + (240.0f - ex_) * 1.4f) * dt;
    vy_ += (gy + (226.0f - ey_) * 1.4f) * dt;
    float damp = std::pow(0.93f, dt * 60.0f);
    vx_ *= damp;
    vy_ *= damp;
    ex_ += vx_ * dt;
    ey_ += vy_ * dt;

    constexpr float kMinX = 112.0f, kMaxX = 368.0f, kMinY = 128.0f, kMaxY = 336.0f;
    bool hit = false;
    if (ex_ < kMinX) { ex_ = kMinX; vx_ = std::fabs(vx_) * 0.62f; squash_x_.Snap(0.88f); squash_y_.Snap(1.10f); hit = true; }
    if (ex_ > kMaxX) { ex_ = kMaxX; vx_ = -std::fabs(vx_) * 0.62f; squash_x_.Snap(0.88f); squash_y_.Snap(1.10f); hit = true; }
    if (ey_ < kMinY) { ey_ = kMinY; vy_ = std::fabs(vy_) * 0.62f; squash_x_.Snap(1.10f); squash_y_.Snap(0.88f); hit = true; }
    if (ey_ > kMaxY) { ey_ = kMaxY; vy_ = -std::fabs(vy_) * 0.62f; squash_x_.Snap(1.10f); squash_y_.Snap(0.88f); hit = true; }
    if (hit && hit_cd_ <= 0.0f && std::hypot(vx_, vy_) > 80.0f) {
        hit_cd_ = 0.16f;
        AudioSfxService::GetInstance().Play(SfxType::EGG_CRACK);
    }

    // Spring squash/stretch + hop settle
    squash_x_.Step(1.0f, dt, 18.0f, 0.56f);
    squash_y_.Step(1.0f, dt, 18.0f, 0.56f);
    hop_y_ += hop_vy_ * dt;
    hop_vy_ += 940.0f * dt;
    if (hop_y_ > 0.0f) {
        hop_y_ = 0.0f;
        if (hop_vy_ > 45.0f) {
            hop_vy_ = -hop_vy_ * 0.28f;
            squash_x_.Snap(1.07f);
            squash_y_.Snap(0.93f);
        } else {
            hop_vy_ = 0.0f;
        }
    }

    if (ripple_t_ < 1.0f) {
        ripple_t_ = std::min(1.0f, ripple_t_ + dt * 2.2f);
    }
    if (wobble_amp_ > 0.1f) {
        wobble_phase_ += dt * 36.0f;
        wobble_amp_ *= std::pow(0.84f, dt * 60.0f);
    } else {
        wobble_amp_ = 0.0f;
    }

    if (imu.is_shaking && imu.shake_intensity > 0.24f && shake_cd_ <= 0.0f) {
        TriggerShakeColor();
    }
    // Only explicit screen touch TAP (or button click) cracks the egg — shaking ONLY changes color!
    return false;
}

void HatchingView::OnTouch(const TouchEvent& ev) {
    if (ev.type == TouchType::TAP) {
        TriggerCrack();
    }
}

void HatchingView::DrawEggBody(Canvas480& fb, float cx, float cy, float rx, float ry,
                               uint32_t hi_hex, uint32_t mid_hex, uint32_t lo_hex,
                               int half_mode, uint8_t alpha) const {
    if (alpha < 6) return;
    int y0 = std::max(0, static_cast<int>(std::floor(cy - ry)));
    int y1 = std::min(Canvas480::kHeight - 1, static_cast<int>(std::ceil(cy + ry)));

    for (int py = y0; py <= y1; ++py) {
        float ny = (static_cast<float>(py) - cy) / ry;
        if (ny <= -1.0f || ny >= 1.0f) continue;
        if (half_mode == 1 && ny > 0.07f) continue;
        if (half_mode == 2 && ny < -0.17f) continue;

        float hw = EggHalfWidth(ny, rx);
        if (hw < 1.0f) continue;

        float vt = (ny + 1.0f) * 0.5f;
        uint32_t row_hex = (vt < 0.38f)
                               ? LerpHex(hi_hex, mid_hex, vt / 0.38f)
                               : LerpHex(mid_hex, lo_hex, (vt - 0.38f) / 0.62f * 0.78f);
        uint16_t col = PackHexBe565(row_hex);

        bool full_row = (half_mode == 0) || (half_mode == 1 && ny < -0.17f) ||
                        (half_mode == 2 && ny > 0.07f);
        if (full_row) {
            fb.FillHLineSpanAA(cx - hw, cx + hw, py, col, alpha);
        } else {
            int xl = static_cast<int>(std::floor(cx - hw));
            int xr = static_cast<int>(std::ceil(cx + hw));
            int seg_start = -1;
            float inv_hw = 1.0f / hw;
            for (int px = xl; px <= xr; ++px) {
                float nx = (static_cast<float>(px) - cx) * inv_hw;
                float cut = HatchZigzagNy(nx);
                bool keep = (half_mode == 1) ? (ny <= cut) : (ny >= cut);
                if (keep) {
                    if (seg_start < 0) seg_start = px;
                } else if (seg_start >= 0) {
                    fb.FillHLineSpanAA(static_cast<float>(seg_start), static_cast<float>(px), py,
                                       col, alpha);
                    seg_start = -1;
                }
            }
            if (seg_start >= 0) {
                fb.FillHLineSpanAA(static_cast<float>(seg_start), static_cast<float>(xr + 1), py,
                                   col, alpha);
            }
        }
    }

    // Subtle shell spots & glossy upper-left specular oval
    uint16_t spot = PackHexBe565(lo_hex);
    uint16_t wht = PackHexBe565(0xFFFFFF);
    if (half_mode == 0 || half_mode == 1) {
        fb.FillEllipseRotFast(cx + rx * 0.36f, cy - ry * 0.24f, rx * 0.16f, ry * 0.13f, 0.35f,
                              spot, static_cast<uint8_t>(alpha * 55 / 255));
        fb.FillEllipseRotFast(cx - rx * 0.34f, cy - ry * 0.42f, rx * 0.15f, ry * 0.23f, -0.42f,
                              wht, static_cast<uint8_t>(alpha * 105 / 255));
        fb.FillCircleFast(cx - rx * 0.44f, cy - ry * 0.14f, rx * 0.06f, wht,
                          static_cast<uint8_t>(alpha * 75 / 255));
    }
    if (half_mode == 0 || half_mode == 2) {
        fb.FillEllipseRotFast(cx - rx * 0.36f, cy + ry * 0.36f, rx * 0.20f, ry * 0.14f, -0.25f,
                              spot, static_cast<uint8_t>(alpha * 60 / 255));
        fb.FillEllipseRotFast(cx + rx * 0.26f, cy + ry * 0.50f, rx * 0.13f, ry * 0.10f, 0.20f,
                              spot, static_cast<uint8_t>(alpha * 50 / 255));
    }
}

void HatchingView::DrawCracks(Canvas480& fb, float cx, float cy, float rx, float ry,
                              uint32_t accent_hex) const {
    if (cracks_ == 0) return;
    uint16_t dark = PackHexBe565(0x090D16);
    uint16_t glow = PackHexBe565(accent_hex);
    float pulse = 0.5f + 0.5f * std::sin(time_ * 7.0f);
    uint8_t ga = (cracks_ >= 2) ? static_cast<uint8_t>(70 + pulse * 85.0f) : 0;

    auto seg = [&](float x0, float y0, float x1, float y1, float w) {
        float ax = cx + x0 * rx, ay = cy + y0 * ry;
        float bx = cx + x1 * rx, by = cy + y1 * ry;
        if (ga > 0) fb.DrawCapsuleFast(ax, ay, bx, by, w + 2.4f, glow, ga);
        fb.DrawCapsuleFast(ax, ay, bx, by, w, dark, 245);
    };

    // Crack 1: bold fissure
    seg(0.54f, -0.26f, 0.28f, -0.12f, 2.4f);
    seg(0.28f, -0.12f, 0.16f, -0.26f, 2.0f);
    seg(0.28f, -0.12f, 0.14f, 0.02f, 2.0f);

    if (cracks_ >= 2) {
        // Crack 2: equatorial zig-zag spanning shell + glowing core light
        seg(0.14f, 0.02f, -0.10f, -0.10f, 2.6f);
        seg(-0.10f, -0.10f, -0.34f, 0.05f, 2.6f);
        seg(-0.34f, 0.05f, -0.74f, -0.06f, 2.5f);
        seg(0.54f, -0.26f, 0.78f, -0.10f, 2.4f);
        seg(-0.10f, -0.10f, -0.18f, -0.36f, 2.0f);
        fb.DrawGlowFast(cx, cy - 4.0f, 12.0f, 56.0f, glow,
                        static_cast<uint8_t>(55 + pulse * 55.0f));
    }
}

void HatchingView::Render(Canvas480& fb) {
    fb.ClearBlack();
    const auto& pal = kBuiltInPalettes[palette_idx_];
    uint32_t hi_hex = LerpHex(pal.primary_rgb, 0xFFFFFF, 0.45f);
    uint32_t mid_hex = pal.primary_rgb;
    uint32_t lo_hex = LerpHex(pal.primary_rgb, 0x101422, 0.42f);
    uint16_t acc_be = PackHexBe565(pal.primary_rgb);

    float breath = std::sin(time_ * 2.2f);
    float flash_surge = (ripple_t_ < 1.0f) ? (1.0f - ripple_t_) : 0.0f;
    // Lush Version-1-width seamless rounded-rect AMOLED bezel glow hugging physical corners (R=104px)!
    float gw = 16.0f + flash_surge * 14.0f;
    uint8_t ga = static_cast<uint8_t>(std::min(255.0f, 118.0f + breath * 26.0f + flash_surge * 135.0f));
    fb.DrawScreenBezelGlow(0.0f, 104.0f, gw, acc_be, ga);

    if (bursting_) {
        float u = std::clamp(burst_timer_ / kHatchDur, 0.0f, 1.0f);
        // Radiant burst ring
        if (u < 0.65f) {
            float ru = u / 0.65f;
            fb.DrawRingFast(ex_, ey_, 56.0f + ru * 175.0f, 8.0f * (1.0f - ru) + 2.0f, acc_be,
                            static_cast<uint8_t>((1.0f - ru) * 230.0f));
        }
        // Happy emerging eyes glowing in the center!
        float face_u = std::clamp((u - 0.18f) / 0.65f, 0.0f, 1.0f);
        if (face_u > 0.05f) {
            uint8_t fa = static_cast<uint8_t>(face_u * 255.0f);
            fb.FillRRectFast(240.0f - 86.0f - 40.0f, 168.0f, 80.0f, 94.0f, 38.0f,
                             PackHexBe565(0xF6FAFF), fa);
            fb.FillRRectFast(240.0f + 86.0f - 40.0f, 168.0f, 80.0f, 94.0f, 38.0f,
                             PackHexBe565(0xF6FAFF), fa);
            fb.FillCircleFast(240.0f - 86.0f, 215.0f, 20.0f, PackHexBe565(0x0B0F1A), fa);
            fb.FillCircleFast(240.0f + 86.0f, 215.0f, 20.0f, PackHexBe565(0x0B0F1A), fa);
            fb.FillCircleFast(240.0f - 93.0f, 207.0f, 6.0f, PackHexBe565(0xFFFFFF), fa);
            fb.FillCircleFast(240.0f + 79.0f, 207.0f, 6.0f, PackHexBe565(0xFFFFFF), fa);
        }
        // Split top & bottom egg shell halves tumbling apart!
        if (u < 0.78f) {
            float su = u / 0.78f;
            uint8_t sa = static_cast<uint8_t>((1.0f - su * su) * 255.0f);
            float top_dx = -su * 105.0f;
            float top_dy = -44.0f * std::sin(su * 2.1f) + su * su * 175.0f;
            DrawEggBody(fb, ex_ + top_dx, ey_ + top_dy, kEggRx, kEggRy, hi_hex, mid_hex, lo_hex, 1,
                        sa);
            float bot_dx = su * 70.0f;
            float bot_dy = 22.0f * su + su * su * 215.0f;
            DrawEggBody(fb, ex_ + bot_dx, ey_ + bot_dy, kEggRx, kEggRy, hi_hex, mid_hex, lo_hex, 2,
                        sa);
        }
    } else {
        // Bog-style dual luminous expanding shockwave rings on shake color change!
        if (ripple_t_ < 1.0f) {
            float u = ripple_t_;
            float rr = 92.0f + u * 148.0f;
            uint8_t ra = static_cast<uint8_t>((1.0f - u) * 230.0f);
            fb.DrawRingFast(ex_, ey_, rr, 8.0f * (1.0f - u) + 2.0f, acc_be, ra);
            if (u < 0.72f) {
                float u2 = u / 0.72f;
                fb.DrawRingFast(ex_, ey_, 74.0f + u2 * 130.0f, 4.5f * (1.0f - u2) + 1.2f,
                                PackHexBe565(0xFFFFFF), static_cast<uint8_t>((1.0f - u2) * 190.0f));
            }
        }

        // Radiant glow halo behind egg (surges brightly when switching color!)
        fb.DrawGlowFast(ex_, ey_ + 6.0f, 70.0f, 158.0f + flash_surge * 42.0f, acc_be,
                        static_cast<uint8_t>(74.0f + flash_surge * 130.0f));

        // Ground shadow beneath egg
        float sh = std::max(0.55f, 1.0f + hop_y_ * 0.008f);
        fb.FillEllipseFast(ex_, ey_ + kEggRy + 12.0f, 66.0f * sh, 13.0f * sh,
                           PackHexBe565(0x0B0F1A), 165);

        float wob_x = std::sin(wobble_phase_) * wobble_amp_;
        float cx = ex_ + wob_x;
        float cy = ey_ + hop_y_ + breath * 2.5f;
        float rx = kEggRx * squash_x_.pos;
        float ry = kEggRy * squash_y_.pos;

        DrawEggBody(fb, cx, cy, rx, ry, hi_hex, mid_hex, lo_hex, 0, 255);
        DrawCracks(fb, cx, cy, rx, ry, pal.primary_rgb);

        // Brief one-time onboarding hint (fades out cleanly after 4s or upon first interaction!)
        if (shake_count_ == 0 && cracks_ == 0 && time_ < 4.5f) {
            float fade_in = std::clamp(time_ / 0.45f, 0.0f, 1.0f);
            float fade_out = std::clamp((4.5f - time_) / 0.9f, 0.0f, 1.0f);
            uint8_t pa = static_cast<uint8_t>(225.0f * std::min(fade_in, fade_out));
            if (pa > 6) {
                fb.DrawUtf8Text(240, 398, "摇一摇换色 · 轻点破壳", {226, 232, 240}, pa, true);
            }
        }

        for (int i = 0; i < static_cast<int>(std::size(kBuiltInPalettes)); ++i) {
            float dx = 240.0f + (i - 2) * 24.0f;
            bool sel = (i == palette_idx_);
            fb.FillCircleFast(dx, 434.0f, sel ? 6.0f : 3.5f,
                              PackHexBe565(kBuiltInPalettes[i].primary_rgb), sel ? 255 : 120);
        }
    }

    // Sparkles & shell chips
    for (const auto& p : particles_) {
        float a = std::clamp(p.life / p.max_life, 0.0f, 1.0f);
        if (p.is_star) {
            fb.DrawStarFast(p.x, p.y, p.r * 1.8f * a, p.r * 0.8f * a, time_ * 4.0f, p.col);
        } else {
            fb.FillCircleFast(p.x, p.y, p.r * a, p.col, static_cast<uint8_t>(a * 240.0f));
        }
    }
}

}  // namespace eggo
