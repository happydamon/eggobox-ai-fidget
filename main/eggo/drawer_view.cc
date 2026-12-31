#include "eggo/drawer_view.h"

#include "eggo/audio_sfx.h"

#include <esp_heap_caps.h>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace eggo {

namespace {
constexpr float kPi = 3.14159265358979f;
constexpr float kTwoPi = 6.28318530717959f;
constexpr int kSprSz = 128;
constexpr int kSprC = 64;
constexpr int kSprR = 60;

struct IconGradient {
    uint32_t top_hex;
    uint32_t bot_hex;
    uint32_t accent_hex;
};

IconGradient GradientForToy(const std::string& id, uint32_t pri_rgb) {
    if (id == "mood_face")       return {0x222A3A, 0x0B0F19, pri_rgb};
    if (id == "soft_jelly")      return {0xFF6B9D, 0xC81D66, 0xFF6B9D};
    if (id == "marble_maze")     return {0x38BDF8, 0x1D4ED8, 0x38BDF8};
    if (id == "liquid_pomodoro") return {0x2DD4BF, 0x0F766E, 0x2DD4BF};
    if (id == "water_ring")      return {0x22D3EE, 0x0369A1, 0x22D3EE};
    if (id == "candle")          return {0xFDBA74, 0xEA580C, 0xFB923C};
    if (id == "pool")            return {0x10B981, 0x064E3B, 0x34D399};
    if (id == "beat_pad")        return {0x1E1B4B, 0x090B14, 0xF472B6};
    if (id == "control_center")  return {0x475569, 0x0F172A, 0xFDE047};
    if (id == "fluid_aurora")    return {0x0EA5E9, 0x1E1B4B, 0x67E8F9};
    if (id == "wooden_fish")     return {0xD97706, 0x451A03, 0xFDE047};
    if (id == "whack_mole")      return {0xFB923C, 0x9A3412, 0xFDE047};
    if (id == "game_2048")       return {0xF59E0B, 0xB45309, 0xFEF08A};
    if (id == "dungeon_9")       return {0xE11D48, 0x4C0519, 0xFDA4AF};
    if (id == "lock_pick")       return {0x10B981, 0x064E3B, 0xFDE047};
    if (id == "lights_out")      return {0x06B6D4, 0x164E63, 0x67E8F9};
    if (id == "simon_says")      return {0x1E293B, 0x090D16, 0x38BDF8};
    if (id == "bop_it")          return {0x8B5CF6, 0x3B0764, 0xFDE047};
    if (id == "stopwatch")       return {0xFB923C, 0x9A3412, 0xFDBA74};
    if (id == "timer")           return {0xF59E0B, 0xB45309, 0xF59E0B};
    if (id == "counter")         return {0x818CF8, 0x4338CA, 0x818CF8};
    if (id == "hourglass")       return {0xFCD34D, 0xB45309, 0xFBBF24};
    if (id == "imu_cal")         return {0x34D399, 0x047857, 0x34D399};
    if (id == "zen_sand")        return {0xFCD34D, 0xB45309, 0xFBBF24};
    if (id == "dice_box")        return {0xA78BFA, 0x5B21B6, 0xA78BFA};
    if (id == "bubble_wrap")     return {0x60A5FA, 0x2563EB, 0x60A5FA};
    if (id == "mech_key")        return {0xF472B6, 0xBE185D, 0xF472B6};
    if (id == "ratchet_dial")    return {0x94A3B8, 0x334155, 0xCBD5E1};
    if (id == "box_breathing")   return {0x5EEAD4, 0x0D9488, 0x5EEAD4};
    if (id == "rain_window")     return {0x7DD3FC, 0x1E40AF, 0x7DD3FC};
    if (id == "decision_wheel")  return {0xFBBF24, 0xD97706, 0xF59E0B};
    if (id == "bubble_level")    return {0x4ADE80, 0x15803D, 0x4ADE80};
    if (id == "gravity_catch")   return {0xC084FC, 0x6D28D9, 0xC084FC};
    return {pri_rgb, 0x1E293B, pri_rgb};
}

inline float Clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

inline void SpPx(uint16_t* spr, int x, int y, uint16_t col, uint8_t alpha) {
    if (static_cast<unsigned>(x) >= kSprSz || static_cast<unsigned>(y) >= kSprSz || alpha <= 3) {
        return;
    }
    uint16_t& p = spr[y * kSprSz + x];
    p = (alpha >= 252) ? col : BlendBe565Fast(p, col, alpha);
}

// ===== Subpixel SDF Anti-Aliased 128x128 WatchOS Sprite Bakers (Baked ONCE in PSRAM!) =====
void SpFillCircleAA(uint16_t* spr, float cx, float cy, float r, uint16_t col, uint8_t alpha) {
    if (r <= 0.25f || alpha <= 3) return;
    int y0 = std::max(0, static_cast<int>(std::floor(cy - r - 1.2f)));
    int y1 = std::min(kSprSz - 1, static_cast<int>(std::ceil(cy + r + 1.2f)));
    int x0 = std::max(0, static_cast<int>(std::floor(cx - r - 1.2f)));
    int x1 = std::min(kSprSz - 1, static_cast<int>(std::ceil(cx + r + 1.2f)));
    for (int py = y0; py <= y1; ++py) {
        float dy = (py + 0.5f) - cy;
        for (int px = x0; px <= x1; ++px) {
            float dx = (px + 0.5f) - cx;
            float d = std::sqrt(dx * dx + dy * dy);
            float cov = Clamp01((r + 0.65f - d) * (1.0f / 1.3f));
            if (cov > 0.01f) {
                SpPx(spr, px, py, col, static_cast<uint8_t>(static_cast<float>(alpha) * cov + 0.5f));
            }
        }
    }
}

void SpRingAA(uint16_t* spr, float cx, float cy, float r, float thick, uint16_t col, uint8_t alpha) {
    float ro = r + thick * 0.5f;
    float ri = std::max(0.0f, r - thick * 0.5f);
    int y0 = std::max(0, static_cast<int>(std::floor(cy - ro - 1.2f)));
    int y1 = std::min(kSprSz - 1, static_cast<int>(std::ceil(cy + ro + 1.2f)));
    int x0 = std::max(0, static_cast<int>(std::floor(cx - ro - 1.2f)));
    int x1 = std::min(kSprSz - 1, static_cast<int>(std::ceil(cx + ro + 1.2f)));
    for (int py = y0; py <= y1; ++py) {
        float dy = (py + 0.5f) - cy;
        for (int px = x0; px <= x1; ++px) {
            float dx = (px + 0.5f) - cx;
            float d = std::sqrt(dx * dx + dy * dy);
            float cov = std::min(Clamp01((ro + 0.65f - d) * (1.0f / 1.3f)),
                                 Clamp01((d - ri + 0.65f) * (1.0f / 1.3f)));
            if (cov > 0.01f) {
                SpPx(spr, px, py, col, static_cast<uint8_t>(static_cast<float>(alpha) * cov + 0.5f));
            }
        }
    }
}

void SpCapsuleAA(uint16_t* spr, float x0, float y0, float x1, float y1, float rad, uint16_t col,
                 uint8_t alpha) {
    int ix0 = std::max(0, static_cast<int>(std::floor(std::min(x0, x1) - rad - 1.5f)));
    int ix1 = std::min(kSprSz - 1, static_cast<int>(std::ceil(std::max(x0, x1) + rad + 1.5f)));
    int iy0 = std::max(0, static_cast<int>(std::floor(std::min(y0, y1) - rad - 1.5f)));
    int iy1 = std::min(kSprSz - 1, static_cast<int>(std::ceil(std::max(y0, y1) + rad + 1.5f)));
    float vx = x1 - x0, vy = y1 - y0;
    float len2 = vx * vx + vy * vy;
    for (int py = iy0; py <= iy1; ++py) {
        float fy = py + 0.5f;
        for (int px = ix0; px <= ix1; ++px) {
            float fx = px + 0.5f;
            float t = (len2 > 0.001f) ? (((fx - x0) * vx + (fy - y0) * vy) / len2) : 0.0f;
            t = Clamp01(t);
            float dx = fx - (x0 + vx * t);
            float dy = fy - (y0 + vy * t);
            float d = std::sqrt(dx * dx + dy * dy);
            float cov = Clamp01((rad + 0.65f - d) * (1.0f / 1.3f));
            if (cov > 0.01f) {
                SpPx(spr, px, py, col, static_cast<uint8_t>(static_cast<float>(alpha) * cov + 0.5f));
            }
        }
    }
}

void SpArcAA(uint16_t* spr, float cx, float cy, float r, float a0, float a1, float thick,
             uint16_t col, uint8_t alpha) {
    float span = a1 - a0;
    if (span <= 0.005f) return;
    float sx = std::cos(a0), sy = std::sin(a0);
    float ex = std::cos(a1), ey = std::sin(a1);
    bool reflex = (span > kPi);
    float ro = r + thick * 0.5f;
    float ri = std::max(0.0f, r - thick * 0.5f);
    int y0 = std::max(0, static_cast<int>(std::floor(cy - ro - 1.5f)));
    int y1 = std::min(kSprSz - 1, static_cast<int>(std::ceil(cy + ro + 1.5f)));
    int x0 = std::max(0, static_cast<int>(std::floor(cx - ro - 1.5f)));
    int x1 = std::min(kSprSz - 1, static_cast<int>(std::ceil(cx + ro + 1.5f)));
    float cap_r = thick * 0.5f;
    float csx = cx + sx * r, csy = cy + sy * r;
    float cex = cx + ex * r, cey = cy + ey * r;
    for (int py = y0; py <= y1; ++py) {
        float dy = (py + 0.5f) - cy;
        for (int px = x0; px <= x1; ++px) {
            float dx = (px + 0.5f) - cx;
            float c0 = sx * dy - sy * dx;
            float c1 = ex * dy - ey * dx;
            bool in_arc = reflex ? (c0 >= 0.0f || c1 <= 0.0f) : (c0 >= 0.0f && c1 <= 0.0f);
            float cov = 0.0f;
            if (in_arc) {
                float d = std::sqrt(dx * dx + dy * dy);
                cov = std::min(Clamp01((ro + 0.65f - d) * (1.0f / 1.3f)),
                               Clamp01((d - ri + 0.65f) * (1.0f / 1.3f)));
            }
            float ds = std::hypot((px + 0.5f) - csx, (py + 0.5f) - csy);
            float de = std::hypot((px + 0.5f) - cex, (py + 0.5f) - cey);
            cov = std::max(cov, Clamp01((cap_r + 0.65f - ds) * (1.0f / 1.3f)));
            cov = std::max(cov, Clamp01((cap_r + 0.65f - de) * (1.0f / 1.3f)));
            if (cov > 0.01f) {
                SpPx(spr, px, py, col, static_cast<uint8_t>(static_cast<float>(alpha) * cov + 0.5f));
            }
        }
    }
}

void SpFillRRectAA(uint16_t* spr, float x, float y, float w, float h, float r, uint16_t col,
                   uint8_t alpha) {
    float cx = x + w * 0.5f, cy = y + h * 0.5f;
    float bx = w * 0.5f - r, by = h * 0.5f - r;
    int y0 = std::max(0, static_cast<int>(std::floor(y - 1.2f)));
    int y1 = std::min(kSprSz - 1, static_cast<int>(std::ceil(y + h + 1.2f)));
    int x0 = std::max(0, static_cast<int>(std::floor(x - 1.2f)));
    int x1 = std::min(kSprSz - 1, static_cast<int>(std::ceil(x + w + 1.2f)));
    for (int py = y0; py <= y1; ++py) {
        float dy = std::fabs((py + 0.5f) - cy) - by;
        for (int px = x0; px <= x1; ++px) {
            float dx = std::fabs((px + 0.5f) - cx) - bx;
            float ox = std::max(dx, 0.0f), oy = std::max(dy, 0.0f);
            float sdf = std::sqrt(ox * ox + oy * oy) + std::min(std::max(dx, dy), 0.0f) - r;
            float cov = Clamp01((0.65f - sdf) * (1.0f / 1.3f));
            if (cov > 0.01f) {
                SpPx(spr, px, py, col, static_cast<uint8_t>(static_cast<float>(alpha) * cov + 0.5f));
            }
        }
    }
}

void SpFillTriAA(uint16_t* spr, float x0, float y0, float x1, float y1, float x2, float y2,
                 uint16_t col, uint8_t alpha) {
    // Signed-distance anti-aliased triangle via 3 edge distances
    float area = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0);
    if (std::fabs(area) < 0.1f) return;
    if (area < 0.0f) { std::swap(x1, x2); std::swap(y1, y2); }
    float ex0 = x1 - x0, ey0 = y1 - y0, l0 = std::hypot(ex0, ey0);
    float ex1 = x2 - x1, ey1 = y2 - y1, l1 = std::hypot(ex1, ey1);
    float ex2 = x0 - x2, ey2 = y0 - y2, l2 = std::hypot(ex2, ey2);
    int ix0 = std::max(0, static_cast<int>(std::floor(std::min({x0, x1, x2}) - 1.5f)));
    int ix1 = std::min(kSprSz - 1, static_cast<int>(std::ceil(std::max({x0, x1, x2}) + 1.5f)));
    int iy0 = std::max(0, static_cast<int>(std::floor(std::min({y0, y1, y2}) - 1.5f)));
    int iy1 = std::min(kSprSz - 1, static_cast<int>(std::ceil(std::max({y0, y1, y2}) + 1.5f)));
    for (int py = iy0; py <= iy1; ++py) {
        float fy = py + 0.5f;
        for (int px = ix0; px <= ix1; ++px) {
            float fx = px + 0.5f;
            float d0 = ((fx - x0) * ey0 - (fy - y0) * ex0) / l0;
            float d1 = ((fx - x1) * ey1 - (fy - y1) * ex1) / l1;
            float d2 = ((fx - x2) * ey2 - (fy - y2) * ex2) / l2;
            float sdf = std::max({d0, d1, d2});
            float cov = Clamp01((0.65f - sdf) * (1.0f / 1.3f));
            if (cov > 0.01f) {
                SpPx(spr, px, py, col, static_cast<uint8_t>(static_cast<float>(alpha) * cov + 0.5f));
            }
        }
    }
}

// Bake VisionOS / watchOS 11 Liquid Glass 3D jewel sphere backdrop with true spherical lighting,
// curved glass dome specular crescent, chromatic caustic rim bounce & Bayer dithering!
void BakeWatchOsOrbBackdrop(uint16_t* spr, uint32_t top_hex, uint32_t bot_hex,
                            uint32_t rim_hex, bool dark_card) {
    Rgb tc = UnpackRgb(top_hex);
    Rgb bc = UnpackRgb(bot_hex);
    Rgb rc = UnpackRgb(rim_hex);
    constexpr float cx = static_cast<float>(kSprC);
    constexpr float cy = static_cast<float>(kSprC);
    constexpr float R = static_cast<float>(kSprR);

    for (int py = 0; py < kSprSz; ++py) {
        float dy = (py + 0.5f) - cy;
        for (int px = 0; px < kSprSz; ++px) {
            float dx = (px + 0.5f) - cx;
            float d = std::sqrt(dx * dx + dy * dy);
            if (d > R + 1.0f) {
                spr[py * kSprSz + px] = 0;
                continue;
            }
            float nx = dx / R;
            float ny = dy / R;
            float r2 = nx * nx + ny * ny;
            float nz = std::sqrt(std::max(0.0f, 1.0f - std::min(1.0f, r2)));

            // Rich diagonal jewel gradient + subtle 3D spherical convexity shading
            float gt = Clamp01((ny * 0.68f + nx * 0.36f + 0.90f) * 0.55f);
            float rr = tc.r + (bc.r - tc.r) * gt;
            float gg = tc.g + (bc.g - tc.g) * gt;
            float bb = tc.b + (bc.b - tc.b) * gt;

            // True 3D Lambertian spherical shading (gentle dark vignette near curved edges)
            float ndotl = Clamp01(-nx * 0.36f - ny * 0.50f + nz * 0.78f);
            float shade = dark_card ? (0.80f + 0.24f * ndotl) : (0.68f + 0.40f * ndotl);
            rr = std::min(255.0f, rr * shade);
            gg = std::min(255.0f, gg * shade);
            bb = std::min(255.0f, bb * shade);

            // VisionOS Liquid Glass upper-dome soft sheen
            float hx = (nx + 0.24f) * 1.40f;
            float hy = (ny + 0.44f) * 2.25f;
            float sheen = std::exp(-(hx * hx + hy * hy)) * (dark_card ? 0.18f : 0.34f);
            rr += (255.0f - rr) * sheen;
            gg += (255.0f - gg) * sheen;
            bb += (255.0f - bb) * sheen;

            // Crisp curved glass specular arc along the upper-left inner dome (VisionOS signature!)
            if (d > R - 9.0f && d < R - 1.2f) {
                float arc_r = Clamp01(1.0f - std::fabs(d - (R - 3.6f)) / 2.8f);
                float tl_dir = Clamp01(-nx * 0.58f - ny * 0.82f - 0.12f);
                float glass_arc = arc_r * arc_r * tl_dir * tl_dir * (dark_card ? 0.30f : 0.58f);
                rr += (255.0f - rr) * glass_arc;
                gg += (255.0f - gg) * glass_arc;
                bb += (255.0f - bb) * glass_arc;
            }

            // Chromatic bottom-right caustic subsurface bounce light (glows through lower glass rim)
            if (d > R - 11.0f && d <= R + 0.2f) {
                float br_dir = Clamp01(nx * 0.52f + ny * 0.85f - 0.10f);
                float br_band = Clamp01(1.0f - std::fabs(d - (R - 3.8f)) / 5.2f);
                float caustic = br_dir * br_dir * br_band * (dark_card ? 0.28f : 0.44f);
                rr = std::min(255.0f, rr + rc.r * caustic * 0.72f);
                gg = std::min(255.0f, gg + rc.g * caustic * 0.72f);
                bb = std::min(255.0f, bb + rc.b * caustic * 0.72f);
            }

            // Smooth bevel rim: for dark_card (mood_face), inset the luminous ring safely
            // INSIDE the outer circle silhouette (at R - 4.2px) so outer edges have ZERO stair-stepping!
            if (dark_card) {
                float rim_d = std::fabs(d - (R - 4.2f));
                if (rim_d < 2.6f) {
                    float w = Clamp01(1.0f - rim_d / 2.6f);
                    w = w * w * (3.0f - 2.0f * w) * 0.86f;
                    rr = rr * (1.0f - w) + rc.r * w;
                    gg = gg * (1.0f - w) + rc.g * w;
                    bb = bb * (1.0f - w) + rc.b * w;
                }
            } else if (d > R - 2.8f && d <= R + 0.3f) {
                float rim_t = Clamp01(1.0f - std::fabs(d - (R - 1.2f)) / 1.6f);
                float dir = Clamp01((-nx * 0.62f - ny * 0.78f + 0.48f) * 0.90f);
                float w = rim_t * 0.48f;
                float tr = dir * 255.0f + (1.0f - dir) * (rc.r * 0.45f);
                float tg = dir * 255.0f + (1.0f - dir) * (rc.g * 0.45f);
                float tb = dir * 255.0f + (1.0f - dir) * (rc.b * 0.45f);
                rr = rr * (1.0f - w) + tr * w;
                gg = gg * (1.0f - w) + tg * w;
                bb = bb * (1.0f - w) + tb * w;
            }

            // Smooth 2.0px outer feather against pure black so scaled blit has ZERO jaggies!
            float outer_cov = Clamp01((R + 0.5f - d) * (1.0f / 2.0f));
            int ir = std::clamp(static_cast<int>(rr * outer_cov + 0.5f), 0, 255);
            int ig = std::clamp(static_cast<int>(gg * outer_cov + 0.5f), 0, 255);
            int ib = std::clamp(static_cast<int>(bb * outer_cov + 0.5f), 0, 255);
            uint16_t px565 = PackBe565Dither(ir, ig, ib, px, py);
            if (px565 == 0 && outer_cov > 0.12f) px565 = PackBe565(8, 8, 8);
            spr[py * kSprSz + px] = px565;
        }
    }
}

void DrawIconGlyph(uint16_t* spr, const std::string& id, float ox, float oy, uint16_t ink,
                   uint16_t cut_col, uint8_t alpha) {
    float cx = static_cast<float>(kSprC) + ox;
    float cy = static_cast<float>(kSprC) + oy;

    if (id == "mood_face") {
        SpFillRRectAA(spr, cx - 22.0f, cy - 20.0f, 15.0f, 21.0f, 7.2f, ink, alpha);
        SpFillRRectAA(spr, cx + 7.0f, cy - 20.0f, 15.0f, 21.0f, 7.2f, ink, alpha);
        SpArcAA(spr, cx, cy + 4.0f, 19.0f, 0.28f, kPi - 0.28f, 5.8f, ink, alpha);
    } else if (id == "soft_jelly") {
        // Bouncy smiling 3D translucent slime blob + cute eyes + rosy blush + glass shine
        SpFillCircleAA(spr, cx, cy + 5.0f, 23.5f, ink, alpha);
        SpFillCircleAA(spr, cx - 12.0f, cy - 11.0f, 12.5f, ink, alpha);
        SpFillCircleAA(spr, cx + 12.0f, cy - 11.0f, 12.5f, ink, alpha);
        if (alpha > 200) {
            SpFillCircleAA(spr, cx - 9.0f, cy + 2.0f, 4.4f, cut_col, 255);
            SpFillCircleAA(spr, cx + 9.0f, cy + 2.0f, 4.4f, cut_col, 255);
            SpFillCircleAA(spr, cx - 10.2f, cy + 0.6f, 1.5f, PackHexBe565(0xFFFFFF), 240);
            SpFillCircleAA(spr, cx + 7.8f, cy + 0.6f, 1.5f, PackHexBe565(0xFFFFFF), 240);
            SpArcAA(spr, cx, cy + 7.0f, 7.2f, 0.25f, kPi - 0.25f, 3.0f, cut_col, 240);
            SpFillCircleAA(spr, cx - 14.0f, cy + 9.5f, 3.2f, PackHexBe565(0xFDA4AF), 185);
            SpFillCircleAA(spr, cx + 14.0f, cy + 9.5f, 3.2f, PackHexBe565(0xFDA4AF), 185);
        }
    } else if (id == "marble_maze") {
        // Native SQUARE Neon Labyrinth with interlocking corridors + gleaming metallic marble
        float s = 26.0f;
        // Outer square frame (with top-right exit opening)
        SpCapsuleAA(spr, cx - s, cy - s, cx + s * 0.28f, cy - s, 3.2f, ink, alpha);
        SpCapsuleAA(spr, cx - s, cy - s, cx - s, cy + s, 3.2f, ink, alpha);
        SpCapsuleAA(spr, cx - s, cy + s, cx + s, cy + s, 3.2f, ink, alpha);
        SpCapsuleAA(spr, cx + s, cy - s * 0.12f, cx + s, cy + s, 3.2f, ink, alpha);
        // Inner square maze walls
        SpCapsuleAA(spr, cx - s, cy - 2.0f, cx - 3.0f, cy - 2.0f, 2.8f, ink, alpha);
        SpCapsuleAA(spr, cx + 6.0f, cy - s, cx + 6.0f, cy + 10.0f, 2.8f, ink, alpha);
        SpCapsuleAA(spr, cx - 10.0f, cy + 12.0f, cx + 14.0f, cy + 12.0f, 2.8f, ink, alpha);
        // Gleaming 3D gold/pearl rolling marble + exit star
        if (alpha > 200) {
            SpFillCircleAA(spr, cx - 13.0f, cy - 14.0f, 7.2f, PackHexBe565(0xFDE047), 255);
            SpFillCircleAA(spr, cx - 15.2f, cy - 16.2f, 2.5f, PackHexBe565(0xFFFFFF), 245);
            SpFillCircleAA(spr, cx + 19.0f, cy - 19.0f, 5.0f, PackHexBe565(0x6EE7B7), 250);
        } else {
            SpFillCircleAA(spr, cx - 13.0f, cy - 14.0f, 7.0f, ink, alpha);
        }
    } else if (id == "liquid_pomodoro") {
        // Chronograph dial with smooth wave liquid inside + crown nib
        SpCapsuleAA(spr, cx - 6.0f, cy - 34.0f, cx + 6.0f, cy - 34.0f, 2.8f, ink, alpha);
        SpRingAA(spr, cx, cy + 2.0f, 26.5f, 4.8f, ink, alpha);
        // Smooth wave-clipped lower fill
        for (int py = static_cast<int>(cy); py <= static_cast<int>(cy + 27); ++py) {
            float dy = (py + 0.5f) - (cy + 2.0f);
            float rem = 23.0f * 23.0f - dy * dy;
            if (rem <= 0.0f) continue;
            float dx_max = std::sqrt(rem);
            for (int px = static_cast<int>(cx - dx_max); px <= static_cast<int>(cx + dx_max); ++px) {
                float wave_y = cy + 3.0f + std::sin(((px - cx) / 22.0f) * 2.8f) * 3.8f;
                if (py >= wave_y) {
                    SpPx(spr, px, py, ink, static_cast<uint8_t>(alpha * 85 / 100));
                }
            }
        }
    } else if (id == "water_ring") {
        // Dual slim glass pegs + stacked rings
        SpCapsuleAA(spr, cx - 15.0f, cy - 22.0f, cx - 15.0f, cy + 22.0f, 3.4f, ink, alpha);
        SpCapsuleAA(spr, cx + 15.0f, cy - 22.0f, cx + 15.0f, cy + 22.0f, 3.4f, ink, alpha);
        SpRingAA(spr, cx - 15.0f, cy + 9.0f, 11.5f, 4.5f, ink, alpha);
        SpRingAA(spr, cx + 15.0f, cy - 7.0f, 11.5f, 4.5f, ink, alpha);
    } else if (id == "candle") {
        // Multi-layered luminous teardrop flame + white-hot core + subtle wax cup
        SpFillCircleAA(spr, cx, cy + 6.0f, 17.5f, ink, alpha);
        SpFillTriAA(spr, cx, cy - 31.0f, cx - 17.0f, cy + 4.5f, cx + 17.0f, cy + 4.5f, ink, alpha);
        if (alpha > 200) {
            SpFillCircleAA(spr, cx, cy + 8.0f, 11.0f, PackHexBe565(0xFDE047), 235);
            SpFillTriAA(spr, cx, cy - 14.0f, cx - 9.8f, cy + 7.0f, cx + 9.8f, cy + 7.0f,
                        PackHexBe565(0xFDE047), 235);
            SpFillCircleAA(spr, cx, cy + 10.5f, 5.5f, PackHexBe565(0xFFFFFF), 245);
            SpCapsuleAA(spr, cx, cy + 20.0f, cx, cy + 28.0f, 2.2f, PackHexBe565(0x451A03), 230);
        }
    } else if (id == "pool") {
        // Flagship Apple Watch Emerald Velvet Billiards: 3D Obsidian 8-Ball + Pearlescent Cue Ball!
        // Soft ground contact shadows
        SpFillCircleAA(spr, cx + 10.0f, cy - 2.0f, 22.5f, PackHexBe565(0x022C22), 145);
        SpFillCircleAA(spr, cx - 16.0f, cy + 16.0f, 15.5f, PackHexBe565(0x022C22), 135);
        // Sculpted 3D Obsidian 8-ball (top-right hero ball)
        float bx = cx + 8.0f, by = cy - 5.0f;
        SpFillCircleAA(spr, bx, by, 21.5f, PackHexBe565(0x0B0F1A), alpha);
        SpFillCircleAA(spr, bx - 3.5f, by - 4.0f, 16.0f, PackHexBe565(0x1E293B),
                       static_cast<uint8_t>(alpha * 72 / 100));
        // Crisp white medallion + miniature "8" figure-eight
        SpFillCircleAA(spr, bx + 1.5f, by + 1.0f, 9.2f, PackHexBe565(0xF8FAFC), alpha);
        SpRingAA(spr, bx + 1.5f, by - 1.6f, 2.5f, 1.8f, PackHexBe565(0x0B0F1A), alpha);
        SpRingAA(spr, bx + 1.5f, by + 3.4f, 3.0f, 1.8f, PackHexBe565(0x0B0F1A), alpha);
        // Glassy 8-ball specular sheen
        SpFillCircleAA(spr, bx - 8.0f, by - 9.0f, 4.5f, PackHexBe565(0xFFFFFF), 215);
        // Pearlescent white Cue Ball colliding from lower-left
        float qx = cx - 18.0f, qy = cy + 13.0f;
        SpFillCircleAA(spr, qx, qy, 14.5f, PackHexBe565(0xCBD5E1), alpha);
        SpFillCircleAA(spr, qx - 1.8f, qy - 2.0f, 11.8f, PackHexBe565(0xFFFFFF), alpha);
        SpFillCircleAA(spr, qx - 4.8f, qy - 5.2f, 3.2f, PackHexBe565(0xFFFFFF), 245);
        // Subtle red training dot on cue ball (pro tournament detail!)
        SpFillCircleAA(spr, qx + 3.5f, qy + 3.0f, 2.4f, PackHexBe565(0xEF4444), 230);
    } else if (id == "beat_pad") {
        // Teenage Engineering / VisionOS vivid 2x2 glowing silicone drum pads
        if (alpha > 200) {
            SpFillRRectAA(spr, cx - 27.0f, cy - 27.0f, 24.0f, 24.0f, 7.0f, PackHexBe565(0xF43F5E), 255);
            SpFillRRectAA(spr, cx + 3.0f, cy - 27.0f, 24.0f, 24.0f, 7.0f, PackHexBe565(0x22D3EE), 255);
            SpFillRRectAA(spr, cx - 27.0f, cy + 3.0f, 24.0f, 24.0f, 7.0f, PackHexBe565(0xFBBF24), 255);
            SpFillRRectAA(spr, cx + 3.0f, cy + 3.0f, 24.0f, 24.0f, 7.0f, PackHexBe565(0xA78BFA), 255);
            // Crisp upper glass reflections on each pad
            SpCapsuleAA(spr, cx - 21.0f, cy - 22.0f, cx - 9.0f, cy - 22.0f, 1.8f, PackHexBe565(0xFFFFFF), 195);
            SpCapsuleAA(spr, cx + 9.0f, cy - 22.0f, cx + 21.0f, cy - 22.0f, 1.8f, PackHexBe565(0xFFFFFF), 195);
            SpCapsuleAA(spr, cx - 21.0f, cy + 8.0f, cx - 9.0f, cy + 8.0f, 1.8f, PackHexBe565(0xFFFFFF), 195);
            SpCapsuleAA(spr, cx + 9.0f, cy + 8.0f, cx + 21.0f, cy + 8.0f, 1.8f, PackHexBe565(0xFFFFFF), 195);
        } else {
            SpFillRRectAA(spr, cx - 27.0f, cy - 27.0f, 24.0f, 24.0f, 7.0f, ink, alpha);
            SpFillRRectAA(spr, cx + 3.0f, cy - 27.0f, 24.0f, 24.0f, 7.0f, ink, alpha);
            SpFillRRectAA(spr, cx - 27.0f, cy + 3.0f, 24.0f, 24.0f, 7.0f, ink, alpha);
            SpFillRRectAA(spr, cx + 3.0f, cy + 3.0f, 24.0f, 24.0f, 7.0f, ink, alpha);
        }
    } else if (id == "control_center") {
        // VisionOS Control Center: vertical sun brightness slider + dual pill switches!
        if (alpha > 200) {
            // Left: vertical sun brightness capsule
            SpFillRRectAA(spr, cx - 26.0f, cy - 27.0f, 21.0f, 54.0f, 10.5f, PackHexBe565(0x1E293B), 240);
            SpFillRRectAA(spr, cx - 26.0f, cy - 6.0f, 21.0f, 33.0f, 10.5f, PackHexBe565(0xFDE047), 255);
            SpFillCircleAA(spr, cx - 15.5f, cy + 16.0f, 4.8f, PackHexBe565(0x1E293B), 235);
            // Top-right: mint ON toggle switch
            SpFillRRectAA(spr, cx + 1.0f, cy - 24.0f, 29.0f, 18.0f, 9.0f, PackHexBe565(0x34D399), 255);
            SpFillCircleAA(spr, cx + 20.5f, cy - 15.0f, 6.8f, PackHexBe565(0xFFFFFF), 255);
            // Bottom-right: frosted sky OFF toggle switch
            SpFillRRectAA(spr, cx + 1.0f, cy + 6.0f, 29.0f, 18.0f, 9.0f, PackHexBe565(0x334155), 245);
            SpFillCircleAA(spr, cx + 10.5f, cy + 15.0f, 6.8f, PackHexBe565(0xCBD5E1), 255);
        } else {
            SpFillRRectAA(spr, cx - 26.0f, cy - 27.0f, 21.0f, 54.0f, 10.5f, ink, alpha);
            SpFillRRectAA(spr, cx + 1.0f, cy - 24.0f, 29.0f, 18.0f, 9.0f, ink, alpha);
            SpFillRRectAA(spr, cx + 1.0f, cy + 6.0f, 29.0f, 18.0f, 9.0f, ink, alpha);
        }
    } else if (id == "fluid_aurora") {
        // Luminous Aurora Plasma Waves + sparkling stardust
        if (alpha > 200) {
            SpArcAA(spr, cx - 6.0f, cy + 14.0f, 26.0f, -2.55f, -0.55f, 8.5f, PackHexBe565(0x22D3EE), 235);
            SpArcAA(spr, cx + 7.0f, cy - 10.0f, 26.0f, 0.58f, 2.55f, 8.5f, PackHexBe565(0xA855F7), 230);
            SpArcAA(spr, cx, cy + 3.0f, 19.0f, -2.40f, -0.45f, 6.2f, PackHexBe565(0x6EE7B7), 245);
            SpArcAA(spr, cx + 2.0f, cy - 3.0f, 17.0f, 0.65f, 2.45f, 5.2f, PackHexBe565(0xF472B6), 230);
            SpFillCircleAA(spr, cx - 18.0f, cy - 16.0f, 3.8f, PackHexBe565(0xFFFFFF), 245);
            SpFillCircleAA(spr, cx + 19.0f, cy + 14.0f, 3.2f, PackHexBe565(0xFEF08A), 240);
        } else {
            SpArcAA(spr, cx - 4.0f, cy + 12.0f, 25.0f, -2.5f, -0.55f, 8.0f, ink, alpha);
            SpArcAA(spr, cx + 5.0f, cy - 9.0f, 25.0f, 0.60f, 2.5f, 8.0f, ink, alpha);
        }
    } else if (id == "wooden_fish") {
        // Carved 3D Golden Sandalwood Temple Block (木鱼) + swinging mallet stick!
        if (alpha > 200) {
            // Warm carved wooden fish body
            SpFillCircleAA(spr, cx - 2.0f, cy + 8.0f, 24.0f, PackHexBe565(0xFEF3C7), 255);
            SpFillCircleAA(spr, cx + 11.0f, cy + 9.0f, 16.0f, PackHexBe565(0xFDE68A), 255);
            // Hollow acoustic slit + circular notch cutout
            SpCapsuleAA(spr, cx - 23.0f, cy + 12.0f, cx + 2.0f, cy + 12.0f, 3.6f, PackHexBe565(0x451A03), 250);
            SpFillCircleAA(spr, cx + 4.0f, cy + 12.0f, 6.2f, PackHexBe565(0x451A03), 250);
            // Subtle glossy crown sheen
            SpArcAA(spr, cx - 2.0f, cy + 8.0f, 17.5f, -2.55f, -1.05f, 3.2f, PackHexBe565(0xFFFFFF), 200);
            // Slanted striker mallet above
            SpCapsuleAA(spr, cx - 2.0f, cy - 22.0f, cx + 25.0f, cy - 28.0f, 3.2f, PackHexBe565(0xFBBF24), 255);
            SpFillCircleAA(spr, cx - 5.0f, cy - 20.0f, 6.8f, PackHexBe565(0xFFFFFF), 255);
        } else {
            SpFillCircleAA(spr, cx - 2.0f, cy + 8.0f, 24.0f, ink, alpha);
            SpFillCircleAA(spr, cx + 11.0f, cy + 9.0f, 16.0f, ink, alpha);
            SpCapsuleAA(spr, cx - 2.0f, cy - 22.0f, cx + 25.0f, cy - 28.0f, 3.2f, ink, alpha);
        }
    } else if (id == "whack_mole") {
        // Cute pop-up mole with helmet shine + burrow rim
        SpFillRRectAA(spr, cx - 26.0f, cy + 13.0f, 52.0f, 12.0f, 6.0f,
                      (alpha > 200) ? PackHexBe565(0x451A03) : ink, alpha);
        SpFillCircleAA(spr, cx, cy + 1.0f, 19.5f, (alpha > 200) ? PackHexBe565(0xFEF3C7) : ink,
                       alpha);
        if (alpha > 200) {
            // Helmet cap + cute eyes & rosy nose
            SpArcAA(spr, cx, cy - 3.0f, 18.0f, kPi + 0.15f, kTwoPi - 0.15f, 7.5f,
                    PackHexBe565(0x94A3B8), 255);
            SpFillCircleAA(spr, cx - 6.5f, cy + 1.5f, 2.8f, PackHexBe565(0x0F172A), 255);
            SpFillCircleAA(spr, cx + 6.5f, cy + 1.5f, 2.8f, PackHexBe565(0x0F172A), 255);
            SpFillCircleAA(spr, cx, cy + 7.5f, 3.6f, PackHexBe565(0xFB7185), 255);
        }
    } else if (id == "game_2048") {
        // Crisp 2x2 glowing layered number-tile mosaic
        if (alpha > 200) {
            SpFillRRectAA(spr, cx - 26.0f, cy - 26.0f, 23.0f, 23.0f, 6.0f, PackHexBe565(0xFEF9C3), 255);
            SpFillRRectAA(spr, cx + 3.0f, cy - 26.0f, 23.0f, 23.0f, 6.0f, PackHexBe565(0xFDBA74), 255);
            SpFillRRectAA(spr, cx - 26.0f, cy + 3.0f, 23.0f, 23.0f, 6.0f, PackHexBe565(0xFB7185), 255);
            SpFillRRectAA(spr, cx + 3.0f, cy + 3.0f, 23.0f, 23.0f, 6.0f, PackHexBe565(0xFFFFFF), 255);
            SpFillCircleAA(spr, cx + 14.5f, cy + 14.5f, 5.2f, PackHexBe565(0xF59E0B), 255);
        } else {
            SpFillRRectAA(spr, cx - 26.0f, cy - 26.0f, 23.0f, 23.0f, 6.0f, ink, alpha);
            SpFillRRectAA(spr, cx + 3.0f, cy - 26.0f, 23.0f, 23.0f, 6.0f, ink, alpha);
            SpFillRRectAA(spr, cx - 26.0f, cy + 3.0f, 23.0f, 23.0f, 6.0f, ink, alpha);
            SpFillRRectAA(spr, cx + 3.0f, cy + 3.0f, 23.0f, 23.0f, 6.0f, ink, alpha);
        }
    } else if (id == "dungeon_9") {
        // Gleaming crossed sword & dungeon shield crest
        SpFillRRectAA(spr, cx - 19.0f, cy - 18.0f, 38.0f, 38.0f, 12.0f,
                      (alpha > 200) ? PackHexBe565(0x1E293B) : ink, alpha);
        SpCapsuleAA(spr, cx - 20.0f, cy + 20.0f, cx + 20.0f, cy - 20.0f, 4.0f, ink, alpha);
        SpCapsuleAA(spr, cx - 18.0f, cy + 6.0f, cx - 6.0f, cy + 18.0f, 3.2f,
                    (alpha > 200) ? PackHexBe565(0xFDE047) : ink, alpha);
        if (alpha > 200) {
            SpFillCircleAA(spr, cx + 14.0f, cy + 14.0f, 6.0f, PackHexBe565(0x34D399), 255);
        }
    } else if (id == "lock_pick") {
        // Minimalist Pop-the-Lock circular ring + shackle + golden dot + needle!
        SpArcAA(spr, cx, cy - 17.0f, 12.5f, kPi, kTwoPi, 4.5f, ink, alpha);
        SpRingAA(spr, cx, cy + 7.0f, 22.0f, 6.2f, ink, alpha);
        if (alpha > 200) {
            SpFillCircleAA(spr, cx + 15.5f, cy - 8.5f, 5.5f, PackHexBe565(0xFDE047), 255);
            SpCapsuleAA(spr, cx + 14.0f, cy + 21.0f, cx + 22.0f, cy + 29.0f, 3.0f,
                        PackHexBe565(0xFFFFFF), 255);
        }
    } else if (id == "lights_out") {
        // 3x3 neon-crystal light grid with glowing cross pattern
        for (int r = -1; r <= 1; ++r) {
            for (int c = -1; c <= 1; ++c) {
                bool lit = (r == 0 || c == 0);
                uint16_t col = (alpha > 200)
                                   ? (lit ? PackHexBe565(0xFFFFFF) : PackHexBe565(0x0E3A4A))
                                   : ink;
                SpFillRRectAA(spr, cx + c * 18.0f - 7.0f, cy + r * 18.0f - 7.0f, 14.0f, 14.0f, 4.0f,
                              col, lit ? alpha : static_cast<uint8_t>(alpha * 65 / 100));
            }
        }
    } else if (id == "simon_says") {
        // 4-quadrant luminous Simon musical ring!
        if (alpha > 200) {
            SpArcAA(spr, cx, cy, 22.0f, kPi + 0.14f, 1.5f * kPi - 0.14f, 10.5f,
                    PackHexBe565(0x34D399), 255);
            SpArcAA(spr, cx, cy, 22.0f, 1.5f * kPi + 0.14f, kTwoPi - 0.14f, 10.5f,
                    PackHexBe565(0x38BDF8), 255);
            SpArcAA(spr, cx, cy, 22.0f, 0.14f, 0.5f * kPi - 0.14f, 10.5f,
                    PackHexBe565(0xFBBF24), 255);
            SpArcAA(spr, cx, cy, 22.0f, 0.5f * kPi + 0.14f, kPi - 0.14f, 10.5f,
                    PackHexBe565(0xFB7185), 255);
            SpFillCircleAA(spr, cx, cy, 7.5f, PackHexBe565(0xFFFFFF), 240);
        } else {
            SpRingAA(spr, cx, cy, 22.0f, 10.5f, ink, alpha);
        }
    } else if (id == "bop_it") {
        // Dynamic lightning motion wave + directional arrow badge
        SpCapsuleAA(spr, cx - 24.0f, cy, cx - 10.0f, cy - 16.0f, 4.2f, ink, alpha);
        SpCapsuleAA(spr, cx - 10.0f, cy - 16.0f, cx + 6.0f, cy + 16.0f, 4.2f, ink, alpha);
        SpCapsuleAA(spr, cx + 6.0f, cy + 16.0f, cx + 22.0f, cy - 10.0f, 4.2f,
                    (alpha > 200) ? PackHexBe565(0xFDE047) : ink, alpha);
        SpFillCircleAA(spr, cx + 22.0f, cy - 10.0f, 5.2f,
                       (alpha > 200) ? PackHexBe565(0x34D399) : ink, alpha);
    } else if (id == "stopwatch") {
        // Apple Watch Chronograph stopwatch + luminous coral-orange sweep hand
        SpCapsuleAA(spr, cx - 7.0f, cy - 33.0f, cx + 7.0f, cy - 33.0f, 3.0f, ink, alpha);
        SpCapsuleAA(spr, cx + 18.0f, cy - 23.0f, cx + 25.0f, cy - 16.0f, 2.8f, ink, alpha);
        SpRingAA(spr, cx, cy + 4.0f, 25.0f, 4.8f, ink, alpha);
        SpCapsuleAA(spr, cx, cy + 4.0f, cx + 14.0f, cy - 9.0f, 3.0f,
                    (alpha > 200) ? PackHexBe565(0xFEF08A) : ink, alpha);
        SpFillCircleAA(spr, cx, cy + 4.0f, 4.8f, ink, alpha);
    } else if (id == "timer") {
        // WatchOS countdown ring + play pointer
        SpRingAA(spr, cx, cy, 26.5f, 4.2f, ink, static_cast<uint8_t>(alpha * 42 / 100));
        SpArcAA(spr, cx, cy, 26.5f, -kPi * 0.5f, kPi * 0.95f, 5.2f, ink, alpha);
        SpFillTriAA(spr, cx - 6.0f, cy - 11.0f, cx - 6.0f, cy + 11.0f, cx + 12.0f, cy, ink, alpha);
    } else if (id == "counter") {
        // Tactile "+1" tally counter
        SpRingAA(spr, cx, cy, 27.0f, 4.2f, ink, static_cast<uint8_t>(alpha * 65 / 100));
        SpCapsuleAA(spr, cx - 15.0f, cy, cx + 15.0f, cy, 4.2f, ink, alpha);
        SpCapsuleAA(spr, cx, cy - 15.0f, cx, cy + 15.0f, 4.2f, ink, alpha);
    } else if (id == "hourglass") {
        // Sculpted WatchOS sand hourglass
        SpCapsuleAA(spr, cx - 22.0f, cy - 28.0f, cx + 22.0f, cy - 28.0f, 3.2f, ink, alpha);
        SpCapsuleAA(spr, cx - 22.0f, cy + 28.0f, cx + 22.0f, cy + 28.0f, 3.2f, ink, alpha);
        SpFillTriAA(spr, cx - 18.0f, cy - 24.0f, cx + 18.0f, cy - 24.0f, cx, cy + 1.0f, ink, alpha);
        SpFillTriAA(spr, cx - 18.0f, cy + 24.0f, cx + 18.0f, cy + 24.0f, cx, cy - 1.0f, ink, alpha);
        if (alpha > 200) {
            SpFillTriAA(spr, cx - 10.0f, cy - 20.0f, cx + 10.0f, cy - 20.0f, cx, cy - 6.0f,
                        cut_col, 220);
        }
    } else if (id == "imu_cal") {
        // Precision gyro crosshair + center orb
        SpRingAA(spr, cx, cy, 24.0f, 4.0f, ink, alpha);
        SpCapsuleAA(spr, cx - 32.0f, cy, cx - 14.0f, cy, 2.4f, ink, alpha);
        SpCapsuleAA(spr, cx + 14.0f, cy, cx + 32.0f, cy, 2.4f, ink, alpha);
        SpCapsuleAA(spr, cx, cy - 32.0f, cx, cy - 14.0f, 2.4f, ink, alpha);
        SpCapsuleAA(spr, cx, cy + 14.0f, cx, cy + 32.0f, 2.4f, ink, alpha);
        SpFillCircleAA(spr, cx, cy, 8.0f, ink, alpha);
    } else if (id == "zen_sand") {
        // Minimalist zen mountain dune + falling sand grains
        SpFillTriAA(spr, cx, cy - 15.0f, cx - 28.0f, cy + 21.0f, cx + 28.0f, cy + 21.0f, ink, alpha);
        SpFillCircleAA(spr, cx, cy - 26.0f, 4.2f, ink, alpha);
        SpFillCircleAA(spr, cx - 9.0f, cy - 21.0f, 2.8f, ink, static_cast<uint8_t>(alpha * 80 / 100));
        SpFillCircleAA(spr, cx + 9.0f, cy - 21.0f, 2.8f, ink, static_cast<uint8_t>(alpha * 80 / 100));
    } else if (id == "dice_box") {
        // Crisp rounded 5-pip die
        SpFillRRectAA(spr, cx - 24.0f, cy - 24.0f, 48.0f, 48.0f, 11.0f, ink, alpha);
        if (alpha > 200) {
            SpFillCircleAA(spr, cx - 11.0f, cy - 11.0f, 4.6f, cut_col, 255);
            SpFillCircleAA(spr, cx + 11.0f, cy - 11.0f, 4.6f, cut_col, 255);
            SpFillCircleAA(spr, cx, cy, 4.6f, cut_col, 255);
            SpFillCircleAA(spr, cx - 11.0f, cy + 11.0f, 4.6f, cut_col, 255);
            SpFillCircleAA(spr, cx + 11.0f, cy + 11.0f, 4.6f, cut_col, 255);
        }
    } else if (id == "bubble_wrap") {
        // Tactile cluster of 3 glossy bubbles
        SpFillCircleAA(spr, cx - 13.0f, cy - 10.0f, 11.5f, ink, alpha);
        SpFillCircleAA(spr, cx + 14.0f, cy - 7.0f, 9.8f, ink, alpha);
        SpFillCircleAA(spr, cx - 1.0f, cy + 14.0f, 12.2f, ink, alpha);
        if (alpha > 200) {
            SpFillCircleAA(spr, cx - 16.5f, cy - 13.5f, 3.2f, cut_col, 160);
            SpFillCircleAA(spr, cx + 11.0f, cy - 10.0f, 2.8f, cut_col, 160);
            SpFillCircleAA(spr, cx - 4.5f, cy + 10.5f, 3.4f, cut_col, 160);
        }
    } else if (id == "mech_key") {
        // Sculpted mechanical keycap top + bevel base
        SpFillRRectAA(spr, cx - 26.0f, cy - 26.0f, 52.0f, 52.0f, 13.0f, ink, alpha);
        if (alpha > 200) {
            SpFillRRectAA(spr, cx - 16.0f, cy - 18.0f, 32.0f, 30.0f, 7.0f, cut_col, 235);
            SpFillRRectAA(spr, cx - 11.0f, cy - 13.0f, 22.0f, 20.0f, 5.0f, ink, 255);
        }
    } else if (id == "ratchet_dial") {
        // Precision machined crown gear
        SpRingAA(spr, cx, cy, 20.0f, 6.2f, ink, alpha);
        for (int i = 0; i < 8; ++i) {
            float a = i * (kPi * 0.25f);
            SpCapsuleAA(spr, cx + std::cos(a) * 18.0f, cy + std::sin(a) * 18.0f,
                        cx + std::cos(a) * 29.0f, cy + std::sin(a) * 29.0f, 3.4f, ink, alpha);
        }
        SpFillCircleAA(spr, cx, cy, 6.5f, ink, alpha);
    } else if (id == "box_breathing") {
        // WatchOS Mindfulness lotus / nested breathing rings
        for (int i = 0; i < 6; ++i) {
            float a = i * (kPi / 3.0f);
            SpFillCircleAA(spr, cx + std::cos(a) * 12.0f, cy + std::sin(a) * 12.0f, 14.5f, ink,
                           static_cast<uint8_t>(alpha * 48 / 100));
        }
        SpRingAA(spr, cx, cy, 26.0f, 3.5f, ink, alpha);
        SpFillCircleAA(spr, cx, cy, 8.0f, ink, alpha);
    } else if (id == "rain_window") {
        // Diagonal falling glossy raindrops
        SpCapsuleAA(spr, cx - 15.0f, cy - 19.0f, cx - 21.0f, cy - 3.0f, 4.0f, ink, alpha);
        SpCapsuleAA(spr, cx + 3.0f, cy - 22.0f, cx - 3.0f, cy - 6.0f, 4.0f, ink, alpha);
        SpCapsuleAA(spr, cx + 19.0f, cy - 13.0f, cx + 13.0f, cy + 3.0f, 4.0f, ink, alpha);
        SpCapsuleAA(spr, cx - 5.0f, cy + 6.0f, cx - 11.0f, cy + 22.0f, 4.0f, ink, alpha);
        SpCapsuleAA(spr, cx + 12.0f, cy + 8.0f, cx + 6.0f, cy + 24.0f, 4.0f, ink, alpha);
    } else if (id == "decision_wheel") {
        // Segmented fortune wheel + top pointer triangle
        SpRingAA(spr, cx, cy + 3.0f, 24.0f, 4.5f, ink, alpha);
        for (int i = 0; i < 6; ++i) {
            float a = i * (kPi / 3.0f);
            SpCapsuleAA(spr, cx, cy + 3.0f, cx + std::cos(a) * 23.0f, cy + 3.0f + std::sin(a) * 23.0f,
                        2.4f, ink, alpha);
        }
        SpFillCircleAA(spr, cx, cy + 3.0f, 6.5f, ink, alpha);
        SpFillTriAA(spr, cx, cy - 22.0f, cx - 7.5f, cy - 33.0f, cx + 7.5f, cy - 33.0f, ink, alpha);
    } else if (id == "bubble_level") {
        // Precision spirit level capsule + center bubble
        SpFillRRectAA(spr, cx - 30.0f, cy - 13.0f, 60.0f, 26.0f, 13.0f, ink, alpha);
        if (alpha > 200) {
            SpFillCircleAA(spr, cx, cy, 8.2f, cut_col, 255);
            SpCapsuleAA(spr, cx - 13.0f, cy - 11.0f, cx - 13.0f, cy + 11.0f, 1.8f, cut_col, 220);
            SpCapsuleAA(spr, cx + 13.0f, cy - 11.0f, cx + 13.0f, cy + 11.0f, 1.8f, cut_col, 220);
        }
    } else if (id == "gravity_catch") {
        // Falling bright star + curved catching paddle
        SpFillTriAA(spr, cx, cy - 27.0f, cx - 11.0f, cy - 6.0f, cx + 11.0f, cy - 6.0f, ink, alpha);
        SpFillTriAA(spr, cx, cy + 2.0f, cx - 11.0f, cy - 19.0f, cx + 11.0f, cy - 19.0f, ink, alpha);
        SpFillRRectAA(spr, cx - 26.0f, cy + 14.0f, 52.0f, 11.0f, 5.5f, ink, alpha);
    } else {
        SpFillCircleAA(spr, cx, cy, 18.0f, ink, alpha);
    }
}

void PrerenderBubbleSprite(uint16_t* spr, const std::string& id, uint32_t pri_rgb) {
    IconGradient g = GradientForToy(id, pri_rgb);
    bool dark_card = (id == "mood_face");
    BakeWatchOsOrbBackdrop(spr, g.top_hex, g.bot_hex, g.accent_hex, dark_card);

    uint16_t ink = (id == "mood_face") ? PackHexBe565(pri_rgb) : PackHexBe565(0xFFFFFF);
    uint16_t cut_col = PackHexBe565(g.bot_hex);

    // Subtle soft WatchOS drop shadow under glyph (instant 3D floating elevation!)
    if (id != "pool") {
        DrawIconGlyph(spr, id, 1.5f, 3.0f, PackHexBe565(0x04070D), cut_col, 86);
    }
    // Crisp pure-white SDF anti-aliased SF-Symbol glyph!
    DrawIconGlyph(spr, id, 0.0f, 0.0f, ink, cut_col, 255);
}
}  // namespace

DrawerView::~DrawerView() {
    if (sprites_ != nullptr) {
        heap_caps_free(sprites_);
        sprites_ = nullptr;
    }
}

void DrawerView::Reset() {
    cam_x_ = 0.0f;
    cam_y_ = 0.0f;
    vel_x_ = 0.0f;
    vel_y_ = 0.0f;
    dragging_ = false;
    drag_moved_ = false;
    snap_active_ = false;
    open_fade_ = 0.0f;
    centred_idx_ = 0;
}

void DrawerView::RebuildLayoutIfNeeded(const std::vector<std::string>& ordered_ids,
                                       const std::vector<std::unique_ptr<ToyBase>>& all_toys,
                                       uint32_t primary_rgb) {
    std::string sig = std::to_string(primary_rgb) + "|";
    for (const auto& id : ordered_ids) {
        sig += id;
        sig += ',';
    }
    if (sig == layout_sig_ && !items_.empty() && sprites_ != nullptr) return;
    layout_sig_ = sig;

    items_.clear();
    // Ring 0 center bubble: Return to Living Mood Face
    items_.push_back({"mood_face", "待机脸", primary_rgb, 0.0f, 0.0f});

    for (const auto& id : ordered_ids) {
        std::string label = id;
        for (const auto& t : all_toys) {
            if (id == t->id()) {
                label = t->name();
                break;
            }
        }
        IconGradient g = GradientForToy(id, primary_rgb);
        items_.push_back({id, label, g.accent_hex, 0.0f, 0.0f});
    }

    // Assign Apple Watch hexagonal honeycomb ring coordinates around (0, 0)
    static constexpr int8_t kDq[6] = {1, 0, -1, -1, 0, 1};
    static constexpr int8_t kDr[6] = {0, 1, 1, 0, -1, -1};
    max_cam_r_ = 0.0f;
    size_t placed = 1;
    for (int ring = 1; placed < items_.size(); ++ring) {
        int q = 0;
        int r = -ring;
        for (int side = 0; side < 6 && placed < items_.size(); ++side) {
            for (int step = 0; step < ring && placed < items_.size(); ++step) {
                float wx = kHexSpacing * (static_cast<float>(q) + 0.5f * static_cast<float>(r));
                float wy = kHexSpacing * (0.8660254f * static_cast<float>(r));
                items_[placed].wx = wx;
                items_[placed].wy = wy;
                max_cam_r_ = std::max(max_cam_r_, std::hypot(wx, wy));
                placed++;
                q += kDq[side];
                r += kDr[side];
            }
        }
    }

    int count = static_cast<int>(items_.size());
    size_t spr_px = static_cast<size_t>(kSpriteSz) * kSpriteSz;
    if (sprite_cap_ < count) {
        if (sprites_ != nullptr) heap_caps_free(sprites_);
        sprites_ = static_cast<uint16_t*>(
            heap_caps_malloc(static_cast<size_t>(count) * spr_px * sizeof(uint16_t),
                             MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        sprite_cap_ = (sprites_ != nullptr) ? count : 0;
    }
    if (sprites_ != nullptr) {
        for (int i = 0; i < count; ++i) {
            PrerenderBubbleSprite(sprites_ + static_cast<size_t>(i) * spr_px, items_[i].id,
                                  primary_rgb);
        }
    }
}

int DrawerView::FindNearestBubble(float cx, float cy, float* out_dist) const {
    int best = 0;
    float best_d2 = 1e18f;
    for (int i = 0; i < static_cast<int>(items_.size()); ++i) {
        float dx = items_[i].wx - cx;
        float dy = items_[i].wy - cy;
        float d2 = dx * dx + dy * dy;
        if (d2 < best_d2) {
            best_d2 = d2;
            best = i;
        }
    }
    if (out_dist != nullptr) *out_dist = std::sqrt(best_d2);
    return best;
}

int DrawerView::HitTestBubble(float tx, float ty) const {
    int best = -1;
    float best_d = 1e9f;
    for (int i = 0; i < static_cast<int>(items_.size()); ++i) {
        float dx = items_[i].wx - cam_x_;
        float dy = items_[i].wy - cam_y_;
        float d_ctr = std::hypot(dx, dy);
        if (d_ctr > kCullR) continue;
        float t = std::min(1.0f, d_ctr / kFisheyeR);
        float u = t * t * (3.0f - 2.0f * t);
        float scale = 1.04f - 0.42f * u;
        float r_hit = kSpriteR * scale + 8.0f;
        float sx = 240.0f + dx;
        float sy = 240.0f + dy;
        float dtap = std::hypot(tx - sx, ty - sy);
        if (dtap <= r_hit && dtap < best_d) {
            best_d = dtap;
            best = i;
        }
    }
    return best;
}

void DrawerView::Update(float dt) {
    dt = std::clamp(dt, 0.004f, 0.040f);
    if (open_fade_ < 1.0f) {
        open_fade_ = std::min(1.0f, open_fade_ + dt * 7.5f);
    }

    if (snap_active_) {
        snap_t_ += dt / 0.16f;
        float u = 1.0f - std::pow(1.0f - std::min(1.0f, snap_t_), 3.0f);
        cam_x_ = snap_x0_ + (snap_x1_ - snap_x0_) * u;
        cam_y_ = snap_y0_ + (snap_y1_ - snap_y0_) * u;
        if (snap_t_ >= 1.0f) {
            cam_x_ = snap_x1_;
            cam_y_ = snap_y1_;
            snap_active_ = false;
        }
    } else if (!dragging_) {
        cam_x_ += vel_x_ * dt;
        cam_y_ += vel_y_ * dt;
        float decay = std::pow(0.89f, dt * 60.0f);
        vel_x_ *= decay;
        vel_y_ *= decay;

        float cur_r = std::hypot(cam_x_, cam_y_);
        if (cur_r > max_cam_r_ && cur_r > 0.1f) {
            float nx = cam_x_ / cur_r, ny = cam_y_ / cur_r;
            float over = cur_r - max_cam_r_;
            cam_x_ -= nx * over * (1.0f - std::pow(0.76f, dt * 60.0f));
            cam_y_ -= ny * over * (1.0f - std::pow(0.76f, dt * 60.0f));
            vel_x_ *= 0.80f;
            vel_y_ *= 0.80f;
        }

        if (std::hypot(vel_x_, vel_y_) < 45.0f && cur_r <= max_cam_r_ + 4.0f && !items_.empty()) {
            vel_x_ = 0.0f;
            vel_y_ = 0.0f;
            float d_near = 0.0f;
            int near = FindNearestBubble(cam_x_, cam_y_, &d_near);
            if (d_near > 1.0f && d_near <= 60.0f) {
                snap_active_ = true;
                snap_x0_ = cam_x_;
                snap_y0_ = cam_y_;
                snap_x1_ = items_[near].wx;
                snap_y1_ = items_[near].wy;
                snap_t_ = 0.0f;
            }
        }
    }

    if (!items_.empty()) {
        int cur = FindNearestBubble(cam_x_, cam_y_, nullptr);
        if (cur != centred_idx_) {
            centred_idx_ = cur;
            AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, cur & 1);
        }
    }
}

DrawerView::Action DrawerView::OnTouch(const TouchEvent& ev,
                                       const std::vector<std::string>& /*ordered_ids*/) {
    Action act{};
    if (ev.type == TouchType::DOWN) {
        dragging_ = true;
        drag_moved_ = false;
        snap_active_ = false;
        vel_x_ = 0.0f;
        vel_y_ = 0.0f;
    } else if (ev.type == TouchType::MOVE && dragging_) {
        if (std::hypot(ev.x - ev.start_x, ev.y - ev.start_y) >= 10.0f) {
            drag_moved_ = true;
        }
        float dx = -static_cast<float>(ev.dx);
        float dy = -static_cast<float>(ev.dy);
        float cur_r = std::hypot(cam_x_, cam_y_);
        if (cur_r > max_cam_r_ && cur_r > 0.1f) {
            float nx = cam_x_ / cur_r, ny = cam_y_ / cur_r;
            float outward = dx * nx + dy * ny;
            if (outward > 0.0f) {
                dx -= outward * 0.68f * nx;
                dy -= outward * 0.68f * ny;
            }
        }
        cam_x_ += dx;
        cam_y_ += dy;
        vel_x_ = vel_x_ * 0.45f + std::clamp(dx * 55.0f, -1500.0f, 1500.0f) * 0.55f;
        vel_y_ = vel_y_ * 0.45f + std::clamp(dy * 55.0f, -1500.0f, 1500.0f) * 0.55f;
    } else if (ev.type == TouchType::UP) {
        dragging_ = false;
        if (!drag_moved_) {
            vel_x_ = 0.0f;
            vel_y_ = 0.0f;
        }
    } else if (ev.type == TouchType::TAP && !drag_moved_) {
        int hit = HitTestBubble(static_cast<float>(ev.x), static_cast<float>(ev.y));
        if (hit >= 0 && hit < static_cast<int>(items_.size())) {
            AudioSfxService::GetInstance().Play(SfxType::BUBBLE_POP);
            if (items_[hit].id == "mood_face") {
                act.close_drawer = true;
            } else {
                act.selected = true;
                act.toy_id = items_[hit].id;
            }
        }
    }
    return act;
}

void DrawerView::BlitBubbleScaled(Canvas480& fb, const uint16_t* spr, int sx, int sy, float scale,
                                  uint8_t alpha) const {
    if (spr == nullptr || alpha <= 4) return;
    float rf = static_cast<float>(kSpriteR) * scale;
    if (rf < 2.0f) return;
    float r_out = rf + 0.6f;
    float r_in = std::max(0.5f, rf - 1.9f);
    float r_out2 = r_out * r_out;
    float r_in2 = r_in * r_in;
    float inv_band = 1.0f / std::max(0.5f, r_out2 - r_in2);
    uint32_t inv_s = static_cast<uint32_t>((static_cast<float>(kSpriteR) / rf) * 65536.0f);
    uint32_t a32_base = (alpha >= 248) ? 32u : ((static_cast<uint32_t>(alpha) + 4u) >> 3);

    int y0 = std::max(0, static_cast<int>(std::floor(sy - r_out)));
    int y1 = std::min(Canvas480::kHeight - 1, static_cast<int>(std::ceil(sy + r_out)));
    uint16_t* buf = fb.Buffer();

    auto scale_on_black = [](uint16_t c_be, uint32_t a5) -> uint16_t {
        if (a5 >= 31u) return c_be;
        uint16_t src = static_cast<uint16_t>((c_be >> 8) | (c_be << 8));
        uint32_t s = (src | (static_cast<uint32_t>(src) << 16)) & 0x07E0F81FU;
        uint32_t res = ((s * a5) >> 5) & 0x07E0F81FU;
        uint16_t out = static_cast<uint16_t>(res | (res >> 16));
        return static_cast<uint16_t>((out >> 8) | (out << 8));
    };

    for (int py = y0; py <= y1; ++py) {
        int dy_i = py - sy;
        float dy = static_cast<float>(dy_i);
        float dy2 = dy * dy;
        float rem = r_out2 - dy2;
        if (rem <= 0.0f) continue;
        float dx_f = std::sqrt(rem);
        int lx = std::max(0, static_cast<int>(std::floor(sx - dx_f)));
        int rx = std::min(Canvas480::kWidth - 1, static_cast<int>(std::ceil(sx + dx_f)));
        if (lx > rx) continue;

        int src_y = std::clamp(kSpriteHalf + ((dy_i * static_cast<int>(inv_s)) >> 16), 0,
                               kSpriteSz - 1);
        const uint16_t* srow = spr + static_cast<size_t>(src_y) * kSpriteSz;
        uint16_t* drow = buf + static_cast<size_t>(py) * Canvas480::kWidth;

        // Compute fast branchless interior span (ZERO sqrt/hypot inside!)
        float rem_in = r_in2 - dy2;
        int in_l = rx + 1, in_r = lx - 1;
        if (rem_in > 0.0f) {
            float dxi = std::sqrt(rem_in);
            in_l = std::max(lx, static_cast<int>(std::ceil(sx - dxi)));
            in_r = std::min(rx, static_cast<int>(std::floor(sx + dxi)));
        }

        int32_t u_fp = (kSpriteHalf << 16) + (lx - sx) * static_cast<int32_t>(inv_s);

        // 1. Left 1-2px Retina-AA edge (ZERO hypot!)
        int l_end = std::min(rx, in_l - 1);
        for (int px = lx; px <= l_end; ++px) {
            int ux = u_fp >> 16;
            u_fp += static_cast<int32_t>(inv_s);
            if (static_cast<unsigned>(ux) >= kSpriteSz) continue;
            uint16_t c = srow[ux];
            if (c == 0) continue;
            float d2 = static_cast<float>((px - sx) * (px - sx)) + dy2;
            float cov = Clamp01((r_out2 - d2) * inv_band);
            uint32_t ea = static_cast<uint32_t>(static_cast<float>(a32_base) * cov + 0.5f);
            if (ea > 0u) drow[px] = scale_on_black(c, ea);
        }

        // 2. Blazing-fast branchless solid interior span (95%+ of pixels!)
        if (in_l <= in_r) {
            if (a32_base >= 31u) {
                for (int px = in_l; px <= in_r; ++px) {
                    drow[px] = srow[u_fp >> 16];
                    u_fp += static_cast<int32_t>(inv_s);
                }
            } else {
                for (int px = in_l; px <= in_r; ++px) {
                    drow[px] = scale_on_black(srow[u_fp >> 16], a32_base);
                    u_fp += static_cast<int32_t>(inv_s);
                }
            }
        }

        // 3. Right 1-2px Retina-AA edge (ZERO hypot!)
        int r_start = std::max(l_end + 1, in_r + 1);
        for (int px = r_start; px <= rx; ++px) {
            int ux = u_fp >> 16;
            u_fp += static_cast<int32_t>(inv_s);
            if (static_cast<unsigned>(ux) >= kSpriteSz) continue;
            uint16_t c = srow[ux];
            if (c == 0) continue;
            float d2 = static_cast<float>((px - sx) * (px - sx)) + dy2;
            float cov = Clamp01((r_out2 - d2) * inv_band);
            uint32_t ea = static_cast<uint32_t>(static_cast<float>(a32_base) * cov + 0.5f);
            if (ea > 0u) drow[px] = scale_on_black(c, ea);
        }
    }
}

void DrawerView::Render(Canvas480& fb, const std::vector<std::string>& ordered_ids,
                        const std::vector<std::unique_ptr<ToyBase>>& all_toys,
                        uint32_t primary_rgb, uint32_t /*secondary_rgb*/,
                        const std::string& ip_addr, RunMode mode) {
    RebuildLayoutIfNeeded(ordered_ids, all_toys, primary_rgb);
    fb.ClearBlack();

    const size_t spr_px = static_cast<size_t>(kSpriteSz) * kSpriteSz;
    for (int i = 0; i < static_cast<int>(items_.size()); ++i) {
        float dx = items_[i].wx - cam_x_;
        float dy = items_[i].wy - cam_y_;
        float d = std::hypot(dx, dy);
        if (d > kCullR) continue;

        float t = std::min(1.0f, d / kFisheyeR);
        float u = t * t * (3.0f - 2.0f * t);
        float scale = 1.04f - 0.42f * u;  // Big lush 125px center bubble -> smooth watchOS fisheye!
        float af = (1.0f - 0.14f * u) * open_fade_;
        if (d > kFisheyeR) {
            af *= std::max(0.25f, 1.0f - (d - kFisheyeR) / (kCullR - kFisheyeR));
        }
        uint8_t alpha = static_cast<uint8_t>(std::clamp(af * 255.0f, 0.0f, 255.0f));
        if (alpha <= 4) continue;

        int sx = static_cast<int>(std::round(240.0f + dx));
        int sy = static_cast<int>(std::round(240.0f + dy));
        if (sprites_ != nullptr) {
            BlitBubbleScaled(fb, sprites_ + static_cast<size_t>(i) * spr_px, sx, sy, scale, alpha);
        } else {
            fb.FillCircleFast(static_cast<float>(sx), static_cast<float>(sy), kSpriteR * scale,
                              PackHexBe565(items_[i].accent_hex), alpha);
        }
    }

    // Pure Apple Watch honeycomb — clean top with NO IP address bar!
    (void)ip_addr;
    (void)mode;

    // Floating Apple Watch focused app label pill at bottom (fast Retina-AA bordered pill!)
    if (centred_idx_ >= 0 && centred_idx_ < static_cast<int>(items_.size())) {
        const auto& cit = items_[centred_idx_];
        fb.FillRRectFast(132.5f, 422.5f, 215.0f, 41.0f, 20.5f, PackHexBe565(cit.accent_hex), 205);
        fb.FillRRectFast(134.0f, 424.0f, 212.0f, 38.0f, 19.0f, PackHexBe565(0x0B1018), 255);
        fb.DrawUtf8Text(240, 443, cit.name, UnpackRgb(cit.accent_hex), 255, true);
    }
}

}  // namespace eggo
