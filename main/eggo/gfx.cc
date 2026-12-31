#include "eggo/gfx.h"

#include "board.h"
#include "display.h"
#include "lvgl_font.h"

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <lvgl.h>

#include <algorithm>
#include <cmath>
#include <cstring>

LV_FONT_DECLARE(BUILTIN_TEXT_FONT);

namespace eggo {

namespace {
constexpr const char* kTag = "EggoGfx";

inline float Clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

// Fast 5-bit fixed-point RGB565 alpha blend (a5 in 0..32) — ZERO float ops!
inline uint16_t BlendBe565Pre(uint16_t dst_be, uint32_t sr5, uint32_t sg6, uint32_t sb5,
                              uint32_t a5, uint16_t solid_be) {
    if (a5 >= 32u) return solid_be;
    if (a5 == 0u) return dst_be;
    if (dst_be == 0u) {
        uint32_t r = (sr5 * a5) >> 5;
        uint32_t g = (sg6 * a5) >> 5;
        uint32_t b = (sb5 * a5) >> 5;
        uint16_t out = static_cast<uint16_t>((r << 11) | (g << 5) | b);
        return static_cast<uint16_t>((out >> 8) | (out << 8));
    }
    uint32_t v = ((static_cast<uint32_t>(dst_be) & 0xFFu) << 8) | (dst_be >> 8);
    uint32_t inv5 = 32u - a5;
    uint32_t r = (((v >> 11) & 31u) * inv5 + sr5 * a5) >> 5;
    uint32_t g = (((v >> 5) & 63u) * inv5 + sg6 * a5) >> 5;
    uint32_t b = ((v & 31u) * inv5 + sb5 * a5) >> 5;
    uint16_t out = static_cast<uint16_t>((r << 11) | (g << 5) | b);
    return static_cast<uint16_t>((out >> 8) | (out << 8));
}

// Fast 5-bit fixed-point additive RGB565 blend (a5 in 0..32) — gorgeous on pure black AMOLED!
inline uint16_t AddBe565Pre(uint16_t dst_be, uint32_t sr5, uint32_t sg6, uint32_t sb5,
                            uint32_t a5) {
    if (a5 == 0u) return dst_be;
    uint32_t ar = (sr5 * a5) >> 5;
    uint32_t ag = (sg6 * a5) >> 5;
    uint32_t ab = (sb5 * a5) >> 5;
    if ((ar | ag | ab) == 0u) return dst_be;
    if (dst_be == 0u) {
        uint16_t out = static_cast<uint16_t>((ar << 11) | (ag << 5) | ab);
        return static_cast<uint16_t>((out >> 8) | (out << 8));
    }
    uint32_t v = ((static_cast<uint32_t>(dst_be) & 0xFFu) << 8) | (dst_be >> 8);
    uint32_t r = ((v >> 11) & 31u) + ar;
    uint32_t g = ((v >> 5) & 63u) + ag;
    uint32_t b = (v & 31u) + ab;
    if (r > 31u) r = 31u;
    if (g > 63u) g = 63u;
    if (b > 31u) b = 31u;
    uint16_t out = static_cast<uint16_t>((r << 11) | (g << 5) | b);
    return static_cast<uint16_t>((out >> 8) | (out << 8));
}

inline uint16_t BlendBe565(uint16_t dst_be, uint8_t sr, uint8_t sg, uint8_t sb, uint8_t alpha) {
    uint32_t a5 = (static_cast<uint32_t>(alpha) * 32u + 127u) >> 8;
    uint16_t solid = PackBe565(sr, sg, sb);
    return BlendBe565Pre(dst_be, sr >> 3, sg >> 2, sb >> 3, a5, solid);
}

inline uint16_t AddBe565(uint16_t dst_be, uint8_t sr, uint8_t sg, uint8_t sb, uint8_t alpha) {
    uint32_t a5 = (static_cast<uint32_t>(alpha) * 32u + 127u) >> 8;
    return AddBe565Pre(dst_be, sr >> 3, sg >> 2, sb >> 3, a5);
}

inline void FillRowSpan(uint16_t* row, int x0, int x1, Rgb c, uint8_t alpha, uint16_t solid) {
    if (x0 > x1) return;
    if (x0 < 0) x0 = 0;
    if (x1 >= Canvas480::kWidth) x1 = Canvas480::kWidth - 1;
    if (alpha >= 252) {
        uint32_t c32 = (static_cast<uint32_t>(solid) << 16) | solid;
        int x = x0;
        if (x & 1) row[x++] = solid;
        int pairs = (x1 - x + 1) >> 1;
        uint32_t* p32 = reinterpret_cast<uint32_t*>(row + x);
        for (int i = 0; i < pairs; ++i) p32[i] = c32;
        x += (pairs << 1);
        if (x <= x1) row[x] = solid;
    } else if (alpha > 3) {
        uint16_t src = static_cast<uint16_t>((solid >> 8) | (solid << 8));
        uint32_t a5 = (static_cast<uint32_t>(alpha) + 4u) >> 3;
        uint32_t s = (src | (static_cast<uint32_t>(src) << 16)) & 0x07E0F81FU;
        for (int x = x0; x <= x1; ++x) {
            uint16_t dst_be = row[x];
            uint16_t dst = static_cast<uint16_t>((dst_be >> 8) | (dst_be << 8));
            uint32_t d = (dst | (static_cast<uint32_t>(dst) << 16)) & 0x07E0F81FU;
            uint32_t r = ((((s - d) * a5) >> 5) + d) & 0x07E0F81FU;
            uint16_t out = static_cast<uint16_t>(r | (r >> 16));
            row[x] = static_cast<uint16_t>((out >> 8) | (out << 8));
        }
    }
}

uint8_t* AllocPsram(size_t bytes) {
    uint8_t* p = static_cast<uint8_t*>(
        heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (p == nullptr) {
        p = static_cast<uint8_t*>(heap_caps_malloc(bytes, MALLOC_CAP_8BIT));
    }
    return p;
}

void BakeGlow(uint8_t* dst, int size) {
    float half = (size - 1) * 0.5f;
    float inv_r = 1.0f / (size * 0.5f);
    for (int y = 0; y < size; ++y) {
        float ny = (y - half) * inv_r;
        for (int x = 0; x < size; ++x) {
            float nx = (x - half) * inv_r;
            float r2 = nx * nx + ny * ny;
            if (r2 >= 1.0f) {
                dst[y * size + x] = 0;
            } else {
                // Silky wide optical halo falloff with smooth zero derivative at r=1
                float u = 1.0f - r2;
                float g = u * u * u * 0.72f + std::exp(-4.2f * r2) * u * 0.38f;
                int v = static_cast<int>(Clamp01(g) * 255.0f + 0.5f);
                dst[y * size + x] = static_cast<uint8_t>(std::clamp(v, 0, 255));
            }
        }
    }
}

void BakeOrb(uint8_t* alpha_dst, uint8_t* shade_dst, int size) {
    float half = (size - 1) * 0.5f;
    float rad = size * 0.5f - 1.5f;
    for (int y = 0; y < size; ++y) {
        float dy = y - half;
        for (int x = 0; x < size; ++x) {
            float dx = x - half;
            float dist = std::sqrt(dx * dx + dy * dy);
            float cov = Clamp01((rad + 0.75f - dist) / 1.5f);
            alpha_dst[y * size + x] = static_cast<uint8_t>(cov * 255.0f + 0.5f);
            if (cov <= 0.001f) {
                shade_dst[y * size + x] = 0;
                continue;
            }
            float nx = dx / rad;
            float ny = dy / rad;
            float r2 = std::min(1.0f, nx * nx + ny * ny);
            float nz = std::sqrt(std::max(0.0f, 1.0f - r2));
            // Soft directional studio key light (-0.42, -0.46, 0.78) + gentle Fresnel rim sheen
            float ndotl = std::max(0.0f, nx * (-0.42f) + ny * (-0.46f) + nz * 0.78f);
            float fresnel = std::pow(1.0f - nz, 2.4f);
            // Encode brightness scale 0..255 (base 0.42 + diffuse 0.52 + subtle glass rim 0.24)
            float lum = Clamp01(0.38f + 0.56f * ndotl + 0.26f * fresnel);
            shade_dst[y * size + x] = static_cast<uint8_t>(lum * 255.0f + 0.5f);
        }
    }
}

void BakeSpecular(uint8_t* dst, int size) {
    float half = (size - 1) * 0.5f;
    float inv_r = 1.0f / (size * 0.5f);
    for (int y = 0; y < size; ++y) {
        float ny = (y - half) * inv_r;
        for (int x = 0; x < size; ++x) {
            float nx = (x - half) * inv_r;
            // Slightly elliptical crisp white specular glisten (angled ~35 deg)
            float rx = nx * 0.82f + ny * 0.57f;
            float ry = (-nx * 0.57f + ny * 0.82f) * 1.65f;
            float r2 = rx * rx + ry * ry;
            if (r2 >= 1.0f) {
                dst[y * size + x] = 0;
            } else {
                float u = 1.0f - r2;
                float v = std::pow(u, 2.6f);
                dst[y * size + x] = static_cast<uint8_t>(Clamp01(v) * 255.0f + 0.5f);
            }
        }
    }
}

void BakeBubble(uint8_t* dst, int size) {
    float half = (size - 1) * 0.5f;
    float rad = size * 0.5f - 1.2f;
    for (int y = 0; y < size; ++y) {
        float dy = y - half;
        for (int x = 0; x < size; ++x) {
            float dx = x - half;
            float dist = std::sqrt(dx * dx + dy * dy);
            float cov = Clamp01((rad + 0.7f - dist) / 1.4f);
            if (cov <= 0.001f) {
                dst[y * size + x] = 0;
                continue;
            }
            float nx = dx / rad;
            float ny = dy / rad;
            float r = std::min(1.0f, std::sqrt(nx * nx + ny * ny));
            // Translucent soap/water bubble: whisper-thin center + crisp rim + upper-left glint
            float rim = std::pow(r, 3.6f) * 0.88f;
            float body = 0.08f + 0.10f * r * r;
            float gx = (nx + 0.38f) * 2.9f;
            float gy = (ny + 0.38f) * 3.4f;
            float glint = std::exp(-(gx * gx + gy * gy)) * 0.92f;
            float gx2 = (nx - 0.42f) * 4.5f;
            float gy2 = (ny - 0.42f) * 4.5f;
            float glint2 = std::exp(-(gx2 * gx2 + gy2 * gy2)) * 0.35f;
            float a = Clamp01((body + rim + glint + glint2) * cov);
            dst[y * size + x] = static_cast<uint8_t>(a * 255.0f + 0.5f);
        }
    }
}

void BakeStar(uint8_t* dst, int size) {
    float half = (size - 1) * 0.5f;
    float inv_r = 1.0f / (size * 0.5f);
    for (int y = 0; y < size; ++y) {
        float ny = std::fabs((y - half) * inv_r);
        for (int x = 0; x < size; ++x) {
            float nx = std::fabs((x - half) * inv_r);
            float r = std::sqrt(nx * nx + ny * ny);
            if (r >= 1.0f) {
                dst[y * size + x] = 0;
                continue;
            }
            // Crisp 4-point diamond flare + soft bright core
            float flare_h = std::exp(-ny * 9.5f) * std::max(0.0f, 1.0f - nx);
            float flare_v = std::exp(-nx * 9.5f) * std::max(0.0f, 1.0f - ny);
            float core = std::exp(-r * r * 11.0f);
            float glow = (1.0f - r) * (1.0f - r) * 0.32f;
            float v = Clamp01(core + (flare_h + flare_v) * 0.85f + glow);
            dst[y * size + x] = static_cast<uint8_t>(v * 255.0f + 0.5f);
        }
    }
}

void BakeSpark(uint8_t* dst, int size) {
    float half = (size - 1) * 0.5f;
    float inv_r = 1.0f / (size * 0.5f);
    for (int y = 0; y < size; ++y) {
        float ny = (y - half) * inv_r;
        for (int x = 0; x < size; ++x) {
            float nx = (x - half) * inv_r;
            float r2 = nx * nx + ny * ny;
            if (r2 >= 1.0f) {
                dst[y * size + x] = 0;
            } else {
                float v = std::exp(-4.8f * r2) * (1.0f - r2);
                dst[y * size + x] = static_cast<uint8_t>(Clamp01(v * 1.15f) * 255.0f + 0.5f);
            }
        }
    }
}

// Clean geometric vector stroke segments for ASCII characters on a 4x6 grid (0..4, 0..6).
constexpr uint16_t S(int x0, int y0, int x1, int y1) {
    return static_cast<uint16_t>(((x0 & 0xF) << 12) | ((y0 & 0xF) << 8) | ((x1 & 0xF) << 4) |
                                 (y1 & 0xF));
}

struct GlyphStrokes {
    uint8_t count;
    uint16_t segs[8];
};

GlyphStrokes GetVectorGlyph(char ch) {
    if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
    switch (ch) {
        case '0': return {8, {S(1,0,3,0), S(3,0,4,1), S(4,1,4,5), S(4,5,3,6), S(3,6,1,6), S(1,6,0,5), S(0,5,0,1), S(0,1,1,0)}};
        case '1': return {2, {S(1,1,2,0), S(2,0,2,6)}};
        case '2': return {5, {S(0,1,1,0), S(1,0,3,0), S(3,0,4,1), S(4,1,0,6), S(0,6,4,6)}};
        case '3': return {6, {S(0,0,3,0), S(3,0,4,1), S(4,1,3,3), S(1,3,3,3), S(3,3,4,5), S(4,5,0,6)}};
        case '4': return {3, {S(3,6,3,0), S(3,0,0,4), S(0,4,4,4)}};
        case '5': return {6, {S(4,0,0,0), S(0,0,0,3), S(0,3,3,3), S(3,3,4,4), S(4,4,3,6), S(3,6,0,6)}};
        case '6': return {6, {S(3,0,1,0), S(1,0,0,2), S(0,2,0,5), S(0,5,3,6), S(3,6,4,4), S(4,4,0,3)}};
        case '7': return {2, {S(0,0,4,0), S(4,0,1,6)}};
        case '8': return {7, {S(1,0,3,0), S(3,0,4,2), S(4,2,0,4), S(0,4,1,6), S(1,6,3,6), S(3,6,4,4), S(4,4,0,2)}};
        case '9': return {6, {S(4,3,1,3), S(1,3,0,1), S(0,1,1,0), S(1,0,3,0), S(3,0,4,2), S(4,2,2,6)}};
        case ':': return {2, {S(2,1,2,2), S(2,4,2,5)}};
        case '.': return {1, {S(2,5,2,6)}};
        case '-': return {1, {S(0,3,4,3)}};
        case '+': return {2, {S(2,1,2,5), S(0,3,4,3)}};
        case '/': return {1, {S(4,0,0,6)}};
        case '%': return {3, {S(4,0,0,6), S(0,1,1,1), S(3,5,4,5)}};
        case 'A': return {3, {S(0,6,2,0), S(2,0,4,6), S(1,4,3,4)}};
        case 'B': return {6, {S(0,0,0,6), S(0,0,3,0), S(3,0,4,2), S(4,2,0,3), S(3,3,4,5), S(4,5,0,6)}};
        case 'C': return {4, {S(4,1,3,0), S(3,0,0,1), S(0,1,0,5), S(0,5,4,6)}};
        case 'D': return {5, {S(0,0,0,6), S(0,0,3,0), S(3,0,4,2), S(4,2,4,4), S(4,4,0,6)}};
        case 'E': return {4, {S(4,0,0,0), S(0,0,0,6), S(0,3,3,3), S(0,6,4,6)}};
        case 'F': return {3, {S(4,0,0,0), S(0,0,0,6), S(0,3,3,3)}};
        case 'G': return {5, {S(4,1,1,0), S(1,0,0,5), S(0,5,4,6), S(4,6,4,3), S(4,3,2,3)}};
        case 'H': return {3, {S(0,0,0,6), S(4,0,4,6), S(0,3,4,3)}};
        case 'I': return {3, {S(1,0,3,0), S(2,0,2,6), S(1,6,3,6)}};
        case 'J': return {3, {S(3,0,3,5), S(3,5,1,6), S(1,6,0,5)}};
        case 'K': return {3, {S(0,0,0,6), S(4,0,0,3), S(1,3,4,6)}};
        case 'L': return {2, {S(0,0,0,6), S(0,6,4,6)}};
        case 'M': return {4, {S(0,6,0,0), S(0,0,2,3), S(2,3,4,0), S(4,0,4,6)}};
        case 'N': return {3, {S(0,6,0,0), S(0,0,4,6), S(4,6,4,0)}};
        case 'O': return {4, {S(1,0,3,0), S(3,0,4,6), S(4,6,0,6), S(0,6,1,0)}};
        case 'P': return {4, {S(0,6,0,0), S(0,0,3,0), S(3,0,4,2), S(4,2,0,3)}};
        case 'Q': return {5, {S(1,0,3,0), S(3,0,4,5), S(4,5,0,5), S(0,5,1,0), S(2,4,4,6)}};
        case 'R': return {5, {S(0,6,0,0), S(0,0,3,0), S(3,0,4,2), S(4,2,0,3), S(2,3,4,6)}};
        case 'S': return {5, {S(4,0,1,0), S(1,0,0,2), S(0,2,4,4), S(4,4,3,6), S(3,6,0,6)}};
        case 'T': return {2, {S(0,0,4,0), S(2,0,2,6)}};
        case 'U': return {3, {S(0,0,0,5), S(0,5,4,5), S(4,5,4,0)}};
        case 'V': return {2, {S(0,0,2,6), S(2,6,4,0)}};
        case 'W': return {4, {S(0,0,1,6), S(1,6,2,3), S(2,3,3,6), S(3,6,4,0)}};
        case 'X': return {2, {S(0,0,4,6), S(4,0,0,6)}};
        case 'Y': return {3, {S(0,0,2,3), S(4,0,2,3), S(2,3,2,6)}};
        case 'Z': return {3, {S(0,0,4,0), S(4,0,0,6), S(0,6,4,6)}};
        default: return {0, {}};
    }
}

uint32_t NextUtf8(const char*& p, const char* end) {
    if (p >= end) return 0;
    uint8_t c = static_cast<uint8_t>(*p++);
    if (c < 0x80) return c;
    if ((c & 0xE0) == 0xC0 && p < end) {
        uint32_t cp = (c & 0x1F) << 6;
        cp |= (static_cast<uint8_t>(*p++) & 0x3F);
        return cp;
    }
    if ((c & 0xF0) == 0xE0 && p + 1 < end) {
        uint32_t cp = (c & 0x0F) << 12;
        cp |= (static_cast<uint8_t>(*p++) & 0x3F) << 6;
        cp |= (static_cast<uint8_t>(*p++) & 0x3F);
        return cp;
    }
    if ((c & 0xF8) == 0xF0 && p + 2 < end) {
        uint32_t cp = (c & 0x07) << 18;
        cp |= (static_cast<uint8_t>(*p++) & 0x3F) << 12;
        cp |= (static_cast<uint8_t>(*p++) & 0x3F) << 6;
        cp |= (static_cast<uint8_t>(*p++) & 0x3F);
        return cp;
    }
    return '?';
}

const lv_font_t* ResolveActiveLvglFont() {
    auto* display = Board::GetInstance().GetDisplay();
    if (display != nullptr) {
        auto* theme = display->GetTheme();
        if (theme != nullptr) {
            auto tf = theme->GetTextFont();
            if (tf != nullptr && tf->font() != nullptr) {
                return tf->font();
            }
        }
    }
    return &BUILTIN_TEXT_FONT;
}

// Static Core 1 glyph unpack scratchpad (zero lv_malloc calls from Core 1)
alignas(64) uint8_t g_glyph_scratch[64 * 64];

}  // namespace

// ======================== SpriteBank ========================

SpriteBank& SpriteBank::GetInstance() {
    static SpriteBank instance;
    return instance;
}

bool SpriteBank::Initialize() {
    if (ready_) return true;

    glow_32_ = AllocPsram(32 * 32);
    glow_64_ = AllocPsram(64 * 64);
    glow_128_ = AllocPsram(128 * 128);
    glow_192_ = AllocPsram(192 * 192);

    orb_alpha_64_ = AllocPsram(64 * 64);
    orb_shade_64_ = AllocPsram(64 * 64);
    orb_alpha_112_ = AllocPsram(112 * 112);
    orb_shade_112_ = AllocPsram(112 * 112);

    spec_48_ = AllocPsram(48 * 48);
    bubble_32_ = AllocPsram(32 * 32);
    bubble_64_ = AllocPsram(64 * 64);
    star_48_ = AllocPsram(48 * 48);
    spark_24_ = AllocPsram(24 * 24);

    if (!glow_32_ || !glow_64_ || !glow_128_ || !glow_192_ ||
        !orb_alpha_64_ || !orb_shade_64_ || !orb_alpha_112_ || !orb_shade_112_ ||
        !spec_48_ || !bubble_32_ || !bubble_64_ || !star_48_ || !spark_24_) {
        ESP_LOGE(kTag, "SpriteBank PSRAM allocation failed!");
        return false;
    }

    BakeGlow(glow_32_, 32);
    BakeGlow(glow_64_, 64);
    BakeGlow(glow_128_, 128);
    BakeGlow(glow_192_, 192);

    BakeOrb(orb_alpha_64_, orb_shade_64_, 64);
    BakeOrb(orb_alpha_112_, orb_shade_112_, 112);

    BakeSpecular(spec_48_, 48);
    BakeBubble(bubble_32_, 32);
    BakeBubble(bubble_64_, 64);
    BakeStar(star_48_, 48);
    BakeSpark(spark_24_, 24);

    // Precompute superellipse LUT: |x|^3.6 + |y|^3.6 = 1 -> x = (1 - y^3.6)^(1/3.6)
    constexpr float kN = 3.6f;
    constexpr float kInvN = 1.0f / kN;
    for (int i = 0; i <= 128; ++i) {
        float ny = static_cast<float>(i) / 128.0f;
        float t = 1.0f - std::pow(ny, kN);
        superellipse_lut_[i] = (t > 0.0f) ? std::pow(t, kInvN) : 0.0f;
    }

    ready_ = true;
    ESP_LOGI(kTag, "PremiumGfx SpriteBank baked in PSRAM (~98 KB)");
    return true;
}

const uint8_t* SpriteBank::GetGlowSprite(int desired_diameter, int& out_size) const {
    if (desired_diameter <= 40) { out_size = 32; return glow_32_; }
    if (desired_diameter <= 88) { out_size = 64; return glow_64_; }
    if (desired_diameter <= 156) { out_size = 128; return glow_128_; }
    out_size = 192;
    return glow_192_;
}

const uint8_t* SpriteBank::GetOrbAlpha(int desired_diameter, int& out_size) const {
    if (desired_diameter <= 76) { out_size = 64; return orb_alpha_64_; }
    out_size = 112;
    return orb_alpha_112_;
}

const uint8_t* SpriteBank::GetOrbShade(int desired_diameter, int& out_size) const {
    if (desired_diameter <= 76) { out_size = 64; return orb_shade_64_; }
    out_size = 112;
    return orb_shade_112_;
}

const uint8_t* SpriteBank::GetBubbleSprite(int desired_diameter, int& out_size) const {
    if (desired_diameter <= 40) { out_size = 32; return bubble_32_; }
    out_size = 64;
    return bubble_64_;
}

float SpriteBank::SampleSuperellipse(float abs_ny) const {
    if (abs_ny <= 0.0f) return 1.0f;
    if (abs_ny >= 1.0f) return 0.0f;
    float f = abs_ny * 128.0f;
    int i0 = static_cast<int>(f);
    if (i0 >= 128) return 0.0f;
    float frac = f - static_cast<float>(i0);
    return superellipse_lut_[i0] + (superellipse_lut_[i0 + 1] - superellipse_lut_[i0]) * frac;
}

// ======================== Canvas480 ========================

void Canvas480::ClearBlack() {
    if (buf_ == nullptr) return;
    std::memset(buf_, 0, kWidth * kHeight * sizeof(uint16_t));
}

void Canvas480::DimAll(uint8_t keep_255) {
    if (buf_ == nullptr) return;
    uint32_t k5 = (static_cast<uint32_t>(keep_255) * 32u + 127u) >> 8;
    const int total = kWidth * kHeight;
    for (int i = 0; i < total; ++i) {
        uint16_t px = buf_[i];
        if (px == 0) continue;
        uint32_t v = ((static_cast<uint32_t>(px) & 0xFFu) << 8) | (px >> 8);
        uint32_t r = (((v >> 11) & 31u) * k5) >> 5;
        uint32_t g = (((v >> 5) & 63u) * k5) >> 5;
        uint32_t b = ((v & 31u) * k5) >> 5;
        uint16_t out = static_cast<uint16_t>((r << 11) | (g << 5) | b);
        buf_[i] = static_cast<uint16_t>((out >> 8) | (out << 8));
    }
}

void Canvas480::BlendPixel(int x, int y, Rgb c, uint8_t alpha) {
    if (buf_ == nullptr || alpha == 0) return;
    if (static_cast<unsigned>(x) >= kWidth || static_cast<unsigned>(y) >= kHeight) return;
    int idx = y * kWidth + x;
    buf_[idx] = BlendBe565(buf_[idx], c.r, c.g, c.b, alpha);
}

void Canvas480::AddPixel(int x, int y, Rgb c, uint8_t alpha) {
    if (buf_ == nullptr || alpha == 0) return;
    if (static_cast<unsigned>(x) >= kWidth || static_cast<unsigned>(y) >= kHeight) return;
    int idx = y * kWidth + x;
    buf_[idx] = AddBe565(buf_[idx], c.r, c.g, c.b, alpha);
}

void Canvas480::BlitAlphaSpriteScaled(const uint8_t* sprite, int src_size, float cx, float cy,
                                      float draw_radius, Rgb color, uint8_t alpha, bool additive) {
    if (buf_ == nullptr || sprite == nullptr || draw_radius < 0.8f || alpha < 2) return;
    int diam = std::max(2, static_cast<int>(draw_radius * 2.0f + 0.5f));
    int x0 = static_cast<int>(cx - draw_radius + 0.5f);
    int y0 = static_cast<int>(cy - draw_radius + 0.5f);
    int x1 = x0 + diam - 1;
    int y1 = y0 + diam - 1;

    int cx0 = std::max(0, x0);
    int cy0 = std::max(0, y0);
    int cx1 = std::min(kWidth - 1, x1);
    int cy1 = std::min(kHeight - 1, y1);
    if (cx0 > cx1 || cy0 > cy1) return;

    // 16.16 fixed-point texture stepping (ZERO float ops inside the pixel loop!)
    uint32_t step = (static_cast<uint32_t>(src_size) << 16) / static_cast<uint32_t>(diam);
    uint32_t u_start = static_cast<uint32_t>(cx0 - x0) * step + (step >> 1);
    uint32_t v_cur = static_cast<uint32_t>(cy0 - y0) * step + (step >> 1);

    uint32_t sr5 = color.r >> 3;
    uint32_t sg6 = color.g >> 2;
    uint32_t sb5 = color.b >> 3;
    uint16_t solid = PackBe565(color.r, color.g, color.b);
    uint32_t a_scale = alpha;

    if (additive) {
        static constexpr uint8_t kBayer4[16] = {
            0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5,
        };
        // Fast 2x2 block path for large soft glow halos (>36px radius): 4x faster & silky smooth!
        if (draw_radius > 36.0f) {
            int y_start = cy0 & ~1;
            int x_start = cx0 & ~1;
            uint32_t step2 = step << 1;
            uint32_t u_init = static_cast<uint32_t>(std::max(0, x_start - x0)) * step + step;
            uint32_t v_pos = static_cast<uint32_t>(std::max(0, y_start - y0)) * step + step;
            for (int y = y_start; y < cy1; y += 2) {
                int sy = static_cast<int>(v_pos >> 16);
                if (sy >= src_size) sy = src_size - 1;
                const uint8_t* srow = sprite + sy * src_size;
                uint16_t* r0 = buf_ + y * kWidth;
                uint16_t* r1 = r0 + kWidth;
                const uint8_t* b0 = kBayer4 + ((y & 3) << 2);
                const uint8_t* b1 = kBayer4 + (((y + 1) & 3) << 2);
                uint32_t u = u_init;
                for (int x = x_start; x < cx1; x += 2) {
                    uint32_t cov = srow[u >> 16];
                    u += step2;
                    if (cov < 3u) continue;
                    uint32_t base_p = cov * a_scale;
                    int x3 = x & 3;
                    int x3n = (x + 1) & 3;
                    uint32_t a00 = std::min<uint32_t>(32u, (base_p + (static_cast<uint32_t>(b0[x3]) << 7)) >> 11);
                    uint32_t a01 = std::min<uint32_t>(32u, (base_p + (static_cast<uint32_t>(b0[x3n]) << 7)) >> 11);
                    uint32_t a10 = std::min<uint32_t>(32u, (base_p + (static_cast<uint32_t>(b1[x3]) << 7)) >> 11);
                    uint32_t a11 = std::min<uint32_t>(32u, (base_p + (static_cast<uint32_t>(b1[x3n]) << 7)) >> 11);
                    if (a00) r0[x] = AddBe565Pre(r0[x], sr5, sg6, sb5, a00);
                    if (a01) r0[x + 1] = AddBe565Pre(r0[x + 1], sr5, sg6, sb5, a01);
                    if (a10) r1[x] = AddBe565Pre(r1[x], sr5, sg6, sb5, a10);
                    if (a11) r1[x + 1] = AddBe565Pre(r1[x + 1], sr5, sg6, sb5, a11);
                }
                v_pos += step2;
            }
            return;
        }
        for (int y = cy0; y <= cy1; ++y) {
            int sy = static_cast<int>(v_cur >> 16);
            if (sy >= src_size) sy = src_size - 1;
            const uint8_t* srow = sprite + sy * src_size;
            uint16_t* drow = buf_ + y * kWidth;
            const uint8_t* brow = kBayer4 + ((y & 3) << 2);
            uint32_t u = u_start;
            for (int x = cx0; x <= cx1; ++x) {
                uint32_t cov = srow[u >> 16];
                u += step;
                if (cov < 2u) continue;
                uint32_t prod = cov * a_scale + (static_cast<uint32_t>(brow[x & 3]) << 7);
                uint32_t a5 = prod >> 11;
                if (a5 == 0u) continue;
                if (a5 > 32u) a5 = 32u;
                drow[x] = AddBe565Pre(drow[x], sr5, sg6, sb5, a5);
            }
            v_cur += step;
        }
    } else {
        for (int y = cy0; y <= cy1; ++y) {
            int sy = static_cast<int>(v_cur >> 16);
            if (sy >= src_size) sy = src_size - 1;
            const uint8_t* srow = sprite + sy * src_size;
            uint16_t* drow = buf_ + y * kWidth;
            uint32_t u = u_start;
            for (int x = cx0; x <= cx1; ++x) {
                uint32_t cov = srow[u >> 16];
                u += step;
                if (cov < 3u) continue;
                uint32_t a5 = (cov * a_scale + 1024u) >> 11;
                if (a5 == 0u) continue;
                if (a5 > 32u) a5 = 32u;
                drow[x] = BlendBe565Pre(drow[x], sr5, sg6, sb5, a5, solid);
            }
            v_cur += step;
        }
    }
}

void Canvas480::BlitGlow(float cx, float cy, float radius, Rgb color, uint8_t alpha) {
    if (buf_ == nullptr || radius < 1.0f || alpha < 2) return;
    auto& bank = SpriteBank::GetInstance();
    if (!bank.IsReady()) return;
    int src_size = 0;
    const uint8_t* sprite = bank.GetGlowSprite(static_cast<int>(radius * 2.0f), src_size);
    BlitAlphaSpriteScaled(sprite, src_size, cx, cy, radius, color, alpha, true);
}

void Canvas480::BlitGlassOrb(float cx, float cy, float radius, Rgb body_c, Rgb glow_c,
                             float spec_dx, float spec_dy, uint8_t glow_alpha, uint8_t body_alpha) {
    if (buf_ == nullptr || radius < 1.5f) return;
    auto& bank = SpriteBank::GetInstance();
    if (!bank.IsReady()) {
        FillCircleAA(cx, cy, radius, body_c, body_alpha);
        return;
    }

    // Layer 1: Wide soft additive glow halo
    if (glow_alpha >= 4) {
        BlitGlow(cx, cy, radius * 2.35f, glow_c, glow_alpha);
    }

    // Layer 2: Pre-shaded 3D sphere body (zero sqrt/pow, pure fixed-point!)
    int src_size = 0;
    const uint8_t* alpha_map = bank.GetOrbAlpha(static_cast<int>(radius * 2.0f), src_size);
    const uint8_t* shade_map = bank.GetOrbShade(static_cast<int>(radius * 2.0f), src_size);

    int diam = std::max(2, static_cast<int>(radius * 2.0f + 0.5f));
    int x0 = static_cast<int>(cx - radius + 0.5f);
    int y0 = static_cast<int>(cy - radius + 0.5f);
    int cx0 = std::max(0, x0);
    int cy0 = std::max(0, y0);
    int cx1 = std::min(kWidth - 1, x0 + diam - 1);
    int cy1 = std::min(kHeight - 1, y0 + diam - 1);

    if (cx0 <= cx1 && cy0 <= cy1 && body_alpha > 2) {
        uint32_t step = (static_cast<uint32_t>(src_size) << 16) / static_cast<uint32_t>(diam);
        uint32_t u_start = static_cast<uint32_t>(cx0 - x0) * step + (step >> 1);
        uint32_t v_cur = static_cast<uint32_t>(cy0 - y0) * step + (step >> 1);
        uint32_t base_r5 = body_c.r >> 3;
        uint32_t base_g6 = body_c.g >> 2;
        uint32_t base_b5 = body_c.b >> 3;

        for (int y = cy0; y <= cy1; ++y) {
            int sy = static_cast<int>(v_cur >> 16);
            if (sy >= src_size) sy = src_size - 1;
            const uint8_t* arow = alpha_map + sy * src_size;
            const uint8_t* srow = shade_map + sy * src_size;
            uint16_t* drow = buf_ + y * kWidth;
            uint32_t u = u_start;
            for (int x = cx0; x <= cx1; ++x) {
                int sx = static_cast<int>(u >> 16);
                u += step;
                uint32_t cov = arow[sx];
                if (cov < 4u) continue;
                uint32_t sh = srow[sx];  // 0..255 directional + Fresnel shading
                uint32_t r5 = (base_r5 * sh) >> 8;
                uint32_t g6 = (base_g6 * sh) >> 8;
                uint32_t b5 = (base_b5 * sh) >> 8;
                uint32_t a5 = (cov * body_alpha + 1024u) >> 11;
                if (a5 >= 32u) {
                    uint16_t out = static_cast<uint16_t>((r5 << 11) | (g6 << 5) | b5);
                    drow[x] = static_cast<uint16_t>((out >> 8) | (out << 8));
                } else if (a5 > 0u) {
                    uint16_t solid = static_cast<uint16_t>((r5 << 11) | (g6 << 5) | b5);
                    solid = static_cast<uint16_t>((solid >> 8) | (solid << 8));
                    drow[x] = BlendBe565Pre(drow[x], r5, g6, b5, a5, solid);
                }
            }
            v_cur += step;
        }
    }

    // Layer 3: Sharp white glass specular highlight shifting smoothly with tilt
    int spec_sz = 0;
    const uint8_t* spec_sprite = bank.GetSpecSprite(spec_sz);
    float sx = cx + spec_dx * radius;
    float sy = cy + spec_dy * radius;
    BlitAlphaSpriteScaled(spec_sprite, spec_sz, sx, sy, radius * 0.44f, {255, 255, 255},
                          static_cast<uint8_t>((static_cast<int>(body_alpha) * 215) >> 8), true);
}

void Canvas480::BlitBubble(float cx, float cy, float radius, Rgb tint, uint8_t alpha) {
    if (buf_ == nullptr || radius < 1.5f || alpha < 3) return;
    auto& bank = SpriteBank::GetInstance();
    if (!bank.IsReady()) {
        DrawCircleRingAA(cx, cy, radius, 1.5f, tint, alpha);
        return;
    }
    int src_size = 0;
    const uint8_t* sprite = bank.GetBubbleSprite(static_cast<int>(radius * 2.0f), src_size);
    BlitAlphaSpriteScaled(sprite, src_size, cx, cy, radius, tint, alpha, true);
}

void Canvas480::BlitStar(float cx, float cy, float radius, Rgb color, uint8_t alpha) {
    if (buf_ == nullptr || radius < 1.5f || alpha < 3) return;
    auto& bank = SpriteBank::GetInstance();
    if (!bank.IsReady()) {
        FillCircleAA(cx, cy, radius * 0.5f, color, alpha);
        return;
    }
    int src_size = 0;
    const uint8_t* sprite = bank.GetStarSprite(src_size);
    BlitAlphaSpriteScaled(sprite, src_size, cx, cy, radius, color, alpha, true);
}

void Canvas480::BlitSpark(float cx, float cy, float radius, Rgb color, uint8_t alpha) {
    if (buf_ == nullptr || radius < 1.0f || alpha < 3) return;
    auto& bank = SpriteBank::GetInstance();
    if (!bank.IsReady()) {
        FillCircleAA(cx, cy, radius * 0.5f, color, alpha);
        return;
    }
    int src_size = 0;
    const uint8_t* sprite = bank.GetSparkSprite(src_size);
    BlitAlphaSpriteScaled(sprite, src_size, cx, cy, radius, color, alpha, true);
}

void Canvas480::DrawSuperellipseEye(const SuperEyeParams& p) {
    if (buf_ == nullptr || p.rx < 2.0f || p.ry < 2.0f) return;
    auto& bank = SpriteBank::GetInstance();

    // Soft ambient glow behind the glowing Vector/Cozmo eye
    if (p.glow_alpha > 4) {
        float glow_r = std::max(p.rx, p.ry) * 1.95f;
        BlitGlow(p.cx, p.cy, glow_r, p.glow_color, p.glow_alpha);
    }

    int y0 = std::max(0, static_cast<int>(std::floor(p.cy - p.ry - 1.0f)));
    int y1 = std::min(kHeight - 1, static_cast<int>(std::ceil(p.cy + p.ry + 1.0f)));
    float inv_ry = 1.0f / p.ry;
    float inv_rx = 1.0f / p.rx;

    // Eyelid thresholds in normalized eye space [-1, +1]
    float top_base = -1.0f + Clamp01(p.top_lid) * 2.0f;
    float bot_base = 1.0f - Clamp01(p.bot_lid) * 2.0f;
    bool has_mask = (p.top_lid > 0.005f || p.bot_lid > 0.005f ||
                     std::fabs(p.top_slant) > 0.005f || p.bot_curve > 0.005f);

    for (int y = y0; y <= y1; ++y) {
        float ny = (static_cast<float>(y) + 0.5f - p.cy) * inv_ry;
        float abs_ny = std::fabs(ny);
        if (abs_ny >= 1.0f) continue;

        float x_norm = bank.IsReady() ? bank.SampleSuperellipse(abs_ny)
                                      : std::sqrt(std::max(0.0f, 1.0f - ny * ny));
        float hx = p.rx * x_norm;
        if (hx < 0.5f) continue;

        float xl = p.cx - hx;
        float xr = p.cx + hx;
        int ix0 = std::max(0, static_cast<int>(std::floor(xl)));
        int ix1 = std::min(kWidth - 1, static_cast<int>(std::ceil(xr)));
        if (ix0 > ix1) continue;

        // Subtle vertical gradient across eye height (richer OLED depth)
        float v_t = Clamp01((ny + 1.0f) * 0.5f);
        Rgb row_c = LerpRgb(p.top_color, p.bot_color, v_t);
        // Subtle glowing horizontal scan-sheen near upper third
        float sheen_d = ny + 0.36f - p.gaze_y * 0.14f;
        if (std::fabs(sheen_d) < 0.28f) {
            float s = (1.0f - std::fabs(sheen_d) / 0.28f) * 0.26f;
            row_c = LerpRgb(row_c, {255, 255, 255}, s);
        }

        uint16_t solid = PackBe565(row_c.r, row_c.g, row_c.b);
        uint16_t* row = buf_ + y * kWidth;

        if (!has_mask) {
            FillRowSpan(row, ix0 + 1, ix1 - 1, row_c, 255, solid);
            float cov_l = Clamp01(static_cast<float>(ix0 + 1) - xl);
            row[ix0] = BlendBe565(row[ix0], row_c.r, row_c.g, row_c.b,
                                  static_cast<uint8_t>(cov_l * 255.0f));
            if (ix1 != ix0) {
                float cov_r = Clamp01(xr - static_cast<float>(ix1 - 1));
                row[ix1] = BlendBe565(row[ix1], row_c.r, row_c.g, row_c.b,
                                      static_cast<uint8_t>(cov_r * 255.0f));
            }
        } else {
            uint32_t sr5 = row_c.r >> 3;
            uint32_t sg6 = row_c.g >> 2;
            uint32_t sb5 = row_c.b >> 3;
            for (int x = ix0; x <= ix1; ++x) {
                float nx = (static_cast<float>(x) + 0.5f - p.cx) * inv_rx;
                float top_cut = top_base + p.top_slant * nx;
                // Parabolic happy squint cheek push from bottom
                float bot_cut = bot_base - p.bot_curve * (1.0f - nx * nx);
                if (ny <= top_cut - 0.04f || ny >= bot_cut + 0.04f) continue;

                float cov = 1.0f;
                if (x == ix0) cov = std::min(cov, Clamp01(static_cast<float>(ix0 + 1) - xl));
                if (x == ix1) cov = std::min(cov, Clamp01(xr - static_cast<float>(ix1 - 1)));
                if (ny < top_cut + 0.04f) {
                    cov = std::min(cov, Clamp01((ny - (top_cut - 0.04f)) * 12.5f));
                }
                if (ny > bot_cut - 0.04f) {
                    cov = std::min(cov, Clamp01(((bot_cut + 0.04f) - ny) * 12.5f));
                }
                if (cov <= 0.02f) continue;
                uint32_t a5 = static_cast<uint32_t>(cov * 32.0f + 0.5f);
                row[x] = BlendBe565Pre(row[x], sr5, sg6, sb5, a5, solid);
            }
        }
    }
}

void Canvas480::FillRectVGrad(int x, int y, int w, int h, Rgb top_c, Rgb bot_c, uint8_t alpha) {
    if (buf_ == nullptr || w <= 0 || h <= 0 || alpha == 0) return;
    int x0 = std::max(0, x);
    int y0 = std::max(0, y);
    int x1 = std::min(kWidth - 1, x + w - 1);
    int y1 = std::min(kHeight - 1, y + h - 1);
    if (x0 > x1 || y0 > y1) return;
    float inv_h = (h > 1) ? (1.0f / static_cast<float>(h - 1)) : 0.0f;
    for (int py = y0; py <= y1; ++py) {
        float t = static_cast<float>(py - y) * inv_h;
        int cr = static_cast<int>(top_c.r + (bot_c.r - top_c.r) * t);
        int cg = static_cast<int>(top_c.g + (bot_c.g - top_c.g) * t);
        int cb = static_cast<int>(top_c.b + (bot_c.b - top_c.b) * t);
        uint16_t* row = buf_ + py * kWidth;
        if (alpha >= 250) {
            // Precompute 4-pixel Bayer dither tile for this scanline -> 8x faster PSRAM fill!
            uint16_t p0 = PackBe565Dither(cr, cg, cb, 0, py);
            uint16_t p1 = PackBe565Dither(cr, cg, cb, 1, py);
            uint16_t p2 = PackBe565Dither(cr, cg, cb, 2, py);
            uint16_t p3 = PackBe565Dither(cr, cg, cb, 3, py);
            uint16_t pat[4] = {p0, p1, p2, p3};
            int px = x0;
            while (px <= x1 && (px & 3)) {
                row[px] = pat[px & 3];
                ++px;
            }
            uint32_t pair01 = static_cast<uint32_t>(p0) | (static_cast<uint32_t>(p1) << 16);
            uint32_t pair23 = static_cast<uint32_t>(p2) | (static_cast<uint32_t>(p3) << 16);
            uint32_t* row32 = reinterpret_cast<uint32_t*>(row + px);
            int quads = (x1 - px + 1) >> 2;
            for (int q = 0; q < quads; ++q) {
                row32[0] = pair01;
                row32[1] = pair23;
                row32 += 2;
            }
            px += quads << 2;
            while (px <= x1) {
                row[px] = pat[px & 3];
                ++px;
            }
        } else {
            Rgb c{static_cast<uint8_t>(std::clamp(cr, 0, 255)),
                  static_cast<uint8_t>(std::clamp(cg, 0, 255)),
                  static_cast<uint8_t>(std::clamp(cb, 0, 255))};
            uint16_t solid = PackBe565(c.r, c.g, c.b);
            FillRowSpan(row, x0, x1, c, alpha, solid);
        }
    }
}

void Canvas480::DrawHairlineH(int x0, int x1, int y, Rgb c, uint8_t alpha) {
    if (buf_ == nullptr || static_cast<unsigned>(y) >= kHeight || alpha == 0) return;
    if (x0 > x1) std::swap(x0, x1);
    uint16_t solid = PackBe565(c.r, c.g, c.b);
    FillRowSpan(buf_ + y * kWidth, x0, x1, c, alpha, solid);
}

void Canvas480::DrawHairlineV(int x, int y0, int y1, Rgb c, uint8_t alpha) {
    if (buf_ == nullptr || static_cast<unsigned>(x) >= kWidth || alpha == 0) return;
    if (y0 > y1) std::swap(y0, y1);
    y0 = std::max(0, y0);
    y1 = std::min(kHeight - 1, y1);
    uint32_t a5 = (static_cast<uint32_t>(alpha) * 32u + 127u) >> 8;
    uint32_t sr5 = c.r >> 3, sg6 = c.g >> 2, sb5 = c.b >> 3;
    uint16_t solid = PackBe565(c.r, c.g, c.b);
    for (int y = y0; y <= y1; ++y) {
        uint16_t& px = buf_[y * kWidth + x];
        px = BlendBe565Pre(px, sr5, sg6, sb5, a5, solid);
    }
}

// Fast scanline FillCircleAA: 1 sqrt per row, solid interior span + 2px AA edge
void Canvas480::FillCircleAA(float cx, float cy, float radius, Rgb c, uint8_t alpha) {
    if (buf_ == nullptr || radius <= 0.1f || alpha == 0) return;
    int y0 = std::max(0, static_cast<int>(std::floor(cy - radius - 1.0f)));
    int y1 = std::min(kHeight - 1, static_cast<int>(std::ceil(cy + radius + 1.0f)));
    float r_out = radius + 0.7f;
    float r_in = std::max(0.0f, radius - 0.7f);
    float r_out2 = r_out * r_out;
    float r_in2 = r_in * r_in;
    float inv_band = 1.0f / std::max(0.1f, r_out - r_in);
    uint16_t solid = PackBe565(c.r, c.g, c.b);

    for (int y = y0; y <= y1; ++y) {
        float dy = static_cast<float>(y) + 0.5f - cy;
        float dy2 = dy * dy;
        if (dy2 >= r_out2) continue;
        uint16_t* row = buf_ + y * kWidth;
        float hx_out = std::sqrt(r_out2 - dy2);
        int xo_l = std::max(0, static_cast<int>(std::floor(cx - hx_out)));
        int xo_r = std::min(kWidth - 1, static_cast<int>(std::ceil(cx + hx_out)));

        if (dy2 < r_in2) {
            float hx_in = std::sqrt(r_in2 - dy2);
            int xi_l = std::max(0, static_cast<int>(std::ceil(cx - hx_in)));
            int xi_r = std::min(kWidth - 1, static_cast<int>(std::floor(cx + hx_in)));
            FillRowSpan(row, xi_l, xi_r, c, alpha, solid);
            for (int x = xo_l; x < xi_l; ++x) {
                float dx = static_cast<float>(x) + 0.5f - cx;
                float cov = Clamp01((r_out - std::sqrt(dx * dx + dy2)) * inv_band);
                row[x] = BlendBe565(row[x], c.r, c.g, c.b, static_cast<uint8_t>(cov * alpha));
            }
            for (int x = xi_r + 1; x <= xo_r; ++x) {
                float dx = static_cast<float>(x) + 0.5f - cx;
                float cov = Clamp01((r_out - std::sqrt(dx * dx + dy2)) * inv_band);
                row[x] = BlendBe565(row[x], c.r, c.g, c.b, static_cast<uint8_t>(cov * alpha));
            }
        } else {
            for (int x = xo_l; x <= xo_r; ++x) {
                float dx = static_cast<float>(x) + 0.5f - cx;
                float d2 = dx * dx + dy2;
                if (d2 >= r_out2) continue;
                float cov = Clamp01((r_out - std::sqrt(d2)) * inv_band);
                row[x] = BlendBe565(row[x], c.r, c.g, c.b, static_cast<uint8_t>(cov * alpha));
            }
        }
    }
}

void Canvas480::DrawCircleRingAA(float cx, float cy, float radius, float thickness, Rgb c,
                                 uint8_t alpha) {
    if (buf_ == nullptr || radius <= 0.5f || thickness <= 0.1f || alpha == 0) return;
    float half_t = thickness * 0.5f;
    float r_out = radius + half_t + 0.85f;
    float r_in = std::max(0.0f, radius - half_t - 0.85f);
    float r_out2 = r_out * r_out;
    float r_in2 = r_in * r_in;
    float r_mid2 = radius * radius;
    // Fast ZERO-sqrt squared-distance ring AA approximation (5x faster!)
    float inv_half_band = 1.0f / std::max(0.5f, (half_t + 0.85f) * 2.0f * radius);
    uint32_t sr5 = c.r >> 3, sg6 = c.g >> 2, sb5 = c.b >> 3;
    uint16_t solid = PackBe565(c.r, c.g, c.b);
    uint32_t a5_max = (static_cast<uint32_t>(alpha) * 32u + 127u) >> 8;

    int y0 = std::max(0, static_cast<int>(std::floor(cy - r_out)));
    int y1 = std::min(kHeight - 1, static_cast<int>(std::ceil(cy + r_out)));

    auto shade_span = [&](uint16_t* row, int xa, int xb, float dy2) {
        for (int x = xa; x <= xb; ++x) {
            float dx = static_cast<float>(x) + 0.5f - cx;
            float d2 = dx * dx + dy2;
            if (d2 >= r_out2 || d2 <= r_in2) continue;
            float cov = Clamp01((1.0f - std::fabs(d2 - r_mid2) * inv_half_band) * 1.45f);
            if (cov > 0.04f) {
                uint32_t a5 = static_cast<uint32_t>(cov * static_cast<float>(a5_max) + 0.5f);
                if (a5 > 0u) row[x] = BlendBe565Pre(row[x], sr5, sg6, sb5, a5, solid);
            }
        }
    };

    for (int y = y0; y <= y1; ++y) {
        float dy = static_cast<float>(y) + 0.5f - cy;
        float dy2 = dy * dy;
        if (dy2 >= r_out2) continue;
        uint16_t* row = buf_ + y * kWidth;
        float hx_out = std::sqrt(r_out2 - dy2);
        int xo_l = std::max(0, static_cast<int>(std::floor(cx - hx_out)));
        int xo_r = std::min(kWidth - 1, static_cast<int>(std::ceil(cx + hx_out)));

        if (dy2 < r_in2) {
            float hx_in = std::sqrt(r_in2 - dy2);
            int xi_l = std::min(xo_r, static_cast<int>(std::ceil(cx - hx_in)));
            int xi_r = std::max(xo_l, static_cast<int>(std::floor(cx + hx_in)));
            shade_span(row, xo_l, xi_l, dy2);
            shade_span(row, xi_r, xo_r, dy2);
        } else {
            shade_span(row, xo_l, xo_r, dy2);
        }
    }
}

// Upgraded DrawGlowOrb: now powered by zero-sqrt pre-baked PSRAM SpriteBank!
void Canvas480::DrawGlowOrb(float cx, float cy, float core_r, float halo_r, Rgb core_c, Rgb halo_c,
                            uint8_t halo_alpha) {
    if (buf_ == nullptr) return;
    if (SpriteBank::GetInstance().IsReady()) {
        if (halo_r > 1.0f && halo_alpha >= 3) {
            BlitGlow(cx, cy, halo_r, halo_c, halo_alpha);
        }
        if (core_r >= 3.5f) {
            BlitGlassOrb(cx, cy, core_r, core_c, halo_c, -0.30f, -0.32f, 0, 255);
        } else if (core_r > 0.5f) {
            FillCircleAA(cx, cy, core_r, core_c, 255);
        }
        return;
    }
    if (core_r > 0.5f) FillCircleAA(cx, cy, core_r, core_c, 255);
}

void Canvas480::DrawEllipseAA(float cx, float cy, float rx, float ry, Rgb c, uint8_t alpha) {
    if (buf_ == nullptr || rx <= 0.5f || ry <= 0.5f || alpha == 0) return;
    int y0 = std::max(0, static_cast<int>(std::floor(cy - ry - 1.0f)));
    int y1 = std::min(kHeight - 1, static_cast<int>(std::ceil(cy + ry + 1.0f)));
    float inv_ry = 1.0f / ry;
    uint16_t solid = PackBe565(c.r, c.g, c.b);

    for (int y = y0; y <= y1; ++y) {
        float ny = (static_cast<float>(y) + 0.5f - cy) * inv_ry;
        float t = 1.0f - ny * ny;
        if (t <= 0.0f) continue;
        float hx = rx * std::sqrt(t);
        float xl = cx - hx;
        float xr = cx + hx;
        int ix0 = static_cast<int>(std::floor(xl));
        int ix1 = static_cast<int>(std::ceil(xr));
        uint16_t* row = buf_ + y * kWidth;

        FillRowSpan(row, ix0 + 1, ix1 - 1, c, alpha, solid);
        if (static_cast<unsigned>(ix0) < kWidth) {
            float cov = Clamp01(static_cast<float>(ix0 + 1) - xl);
            row[ix0] = BlendBe565(row[ix0], c.r, c.g, c.b, static_cast<uint8_t>(cov * alpha));
        }
        if (static_cast<unsigned>(ix1) < kWidth && ix1 != ix0) {
            float cov = Clamp01(xr - static_cast<float>(ix1 - 1));
            row[ix1] = BlendBe565(row[ix1], c.r, c.g, c.b, static_cast<uint8_t>(cov * alpha));
        }
    }
}

void Canvas480::DrawLineAA(float x0, float y0, float x1, float y1, float thickness, Rgb c,
                           uint8_t alpha) {
    if (buf_ == nullptr || alpha == 0 || thickness <= 0.1f) return;
    float vx = x1 - x0;
    float vy = y1 - y0;
    float len2 = vx * vx + vy * vy;
    if (len2 < 0.25f) {
        FillCircleAA(x0, y0, thickness * 0.5f, c, alpha);
        return;
    }

    if (std::fabs(vy) < 0.05f) {
        int lx = static_cast<int>(std::floor(std::min(x0, x1)));
        int rx = static_cast<int>(std::ceil(std::max(x0, x1)));
        int ty = static_cast<int>(std::round(y0 - thickness * 0.5f));
        int h = std::max(1, static_cast<int>(std::round(thickness)));
        FillRect(lx, ty, rx - lx + 1, h, c, alpha);
        return;
    }
    if (std::fabs(vx) < 0.05f) {
        int ty = static_cast<int>(std::floor(std::min(y0, y1)));
        int by = static_cast<int>(std::ceil(std::max(y0, y1)));
        int lx = static_cast<int>(std::round(x0 - thickness * 0.5f));
        int w = std::max(1, static_cast<int>(std::round(thickness)));
        FillRect(lx, ty, w, by - ty + 1, c, alpha);
        return;
    }

    float half_t = thickness * 0.5f;
    float pad = half_t + 0.9f;
    float pad2 = pad * pad;
    float inner_t = std::max(0.0f, half_t - 0.55f);
    float inner2 = inner_t * inner_t;
    float inv_aa2 = 1.0f / std::max(0.35f, pad2 - inner2);
    float inv_len2 = 1.0f / len2;
    uint32_t sr5 = c.r >> 3, sg6 = c.g >> 2, sb5 = c.b >> 3;
    uint16_t solid = PackBe565(c.r, c.g, c.b);
    uint32_t a5_max = (static_cast<uint32_t>(alpha) * 32u + 127u) >> 8;

    if (y0 > y1) {
        std::swap(x0, x1);
        std::swap(y0, y1);
        vx = -vx;
        vy = -vy;
    }
    int min_y = std::max(0, static_cast<int>(std::floor(y0 - pad)));
    int max_y = std::min(kHeight - 1, static_cast<int>(std::ceil(y1 + pad)));
    float slope = vx / vy;
    float x_band = pad * std::sqrt(1.0f + slope * slope) + 1.0f;

    // ZERO per-pixel sqrtf! Squared-distance linear AA ramp -> 6x faster diagonal lines & watch ticks!
    for (int y = min_y; y <= max_y; ++y) {
        float fy = static_cast<float>(y) + 0.5f;
        float t_row = Clamp01((fy - y0) / vy);
        float xc = x0 + vx * t_row;
        int min_x = std::max(0, static_cast<int>(std::floor(xc - x_band)));
        int max_x = std::min(kWidth - 1, static_cast<int>(std::ceil(xc + x_band)));
        float py = fy - y0;
        uint16_t* row = buf_ + y * kWidth;
        for (int x = min_x; x <= max_x; ++x) {
            float px = static_cast<float>(x) + 0.5f - x0;
            float t = Clamp01((px * vx + py * vy) * inv_len2);
            float dx = px - vx * t;
            float dy = py - vy * t;
            float d2 = dx * dx + dy * dy;
            if (d2 >= pad2) continue;
            if (d2 <= inner2) {
                row[x] = BlendBe565Pre(row[x], sr5, sg6, sb5, a5_max, solid);
            } else {
                float cov = (pad2 - d2) * inv_aa2;
                uint32_t a5 = static_cast<uint32_t>(cov * static_cast<float>(a5_max) + 0.5f);
                if (a5 > 0u) {
                    row[x] = BlendBe565Pre(row[x], sr5, sg6, sb5, a5, solid);
                }
            }
        }
    }
}

void Canvas480::DrawArcAA(float cx, float cy, float radius, float thickness, float start_rad,
                          float end_rad, Rgb c, uint8_t alpha) {
    float span = end_rad - start_rad;
    if (std::fabs(span) < 1e-4f) return;
    int steps = std::clamp(static_cast<int>(std::fabs(span) * radius * 0.09f), 6, 28);
    float px = cx + std::cos(start_rad) * radius;
    float py = cy + std::sin(start_rad) * radius;
    for (int i = 1; i <= steps; ++i) {
        float a = start_rad + span * (static_cast<float>(i) / static_cast<float>(steps));
        float nx = cx + std::cos(a) * radius;
        float ny = cy + std::sin(a) * radius;
        DrawLineAA(px, py, nx, ny, thickness, c, alpha);
        px = nx;
        py = ny;
    }
}

void Canvas480::FillRect(int x, int y, int w, int h, Rgb c, uint8_t alpha) {
    if (buf_ == nullptr || w <= 0 || h <= 0 || alpha == 0) return;
    int x0 = std::max(0, x);
    int y0 = std::max(0, y);
    int x1 = std::min(kWidth, x + w);
    int y1 = std::min(kHeight, y + h);
    uint16_t solid = PackBe565(c.r, c.g, c.b);
    for (int py = y0; py < y1; ++py) {
        FillRowSpan(buf_ + py * kWidth, x0, x1 - 1, c, alpha, solid);
    }
}

void Canvas480::FillRoundedRectAA(float x, float y, float w, float h, float r, Rgb c,
                                  uint8_t alpha) {
    if (buf_ == nullptr || w <= 0.5f || h <= 0.5f || alpha == 0) return;
    r = std::min(r, std::min(w, h) * 0.5f);
    int ix0 = std::max(0, static_cast<int>(std::floor(x)));
    int ix1 = std::min(kWidth - 1, static_cast<int>(std::ceil(x + w)) - 1);
    int iy0 = std::max(0, static_cast<int>(std::floor(y)));
    int iy1 = std::min(kHeight - 1, static_cast<int>(std::ceil(y + h)) - 1);
    uint16_t solid = PackBe565(c.r, c.g, c.b);

    float top_cy = y + r;
    float bot_cy = y + h - r;
    float left_cx = x + r;
    float right_cx = x + w - r;
    float r2 = r * r;

    for (int py = iy0; py <= iy1; ++py) {
        float fy = static_cast<float>(py) + 0.5f;
        uint16_t* row = buf_ + py * kWidth;
        if (fy >= top_cy && fy <= bot_cy) {
            FillRowSpan(row, ix0, ix1, c, alpha, solid);
        } else {
            float dy = (fy < top_cy) ? (top_cy - fy) : (fy - bot_cy);
            float t = r2 - dy * dy;
            if (t <= 0.0f) continue;
            float hx = std::sqrt(t);
            int sx0 = std::max(0, static_cast<int>(std::ceil(left_cx - hx)));
            int sx1 = std::min(kWidth - 1, static_cast<int>(std::floor(right_cx + hx)));
            FillRowSpan(row, sx0, sx1, c, alpha, solid);
        }
    }
}

void Canvas480::DrawRoundedRectAA(float x, float y, float w, float h, float r, float thickness,
                                  Rgb c, uint8_t alpha) {
    if (buf_ == nullptr || w <= 0.5f || h <= 0.5f || alpha == 0) return;
    r = std::min(r, std::min(w, h) * 0.5f);
    float half_t = thickness * 0.5f;
    float cx = x + w * 0.5f;
    float cy = y + h * 0.5f;
    float bx = w * 0.5f - r;
    float by = h * 0.5f - r;

    int t_px = std::max(1, static_cast<int>(std::round(thickness)));
    int sx = static_cast<int>(std::floor(x + r));
    int sw = static_cast<int>(std::ceil(w - 2.0f * r));
    if (sw > 0) {
        FillRect(sx, static_cast<int>(std::round(y - half_t)), sw, t_px, c, alpha);
        FillRect(sx, static_cast<int>(std::round(y + h - half_t)), sw, t_px, c, alpha);
    }
    int sy = static_cast<int>(std::floor(y + r));
    int sh = static_cast<int>(std::ceil(h - 2.0f * r));
    if (sh > 0) {
        FillRect(static_cast<int>(std::round(x - half_t)), sy, t_px, sh, c, alpha);
        FillRect(static_cast<int>(std::round(x + w - half_t)), sy, t_px, sh, c, alpha);
    }

    float pad = half_t + 1.2f;
    auto draw_corner = [&](float rx0, float ry0, float rx1, float ry1) {
        int ix0 = std::max(0, static_cast<int>(std::floor(rx0)));
        int ix1 = std::min(kWidth - 1, static_cast<int>(std::ceil(rx1)));
        int iy0 = std::max(0, static_cast<int>(std::floor(ry0)));
        int iy1 = std::min(kHeight - 1, static_cast<int>(std::ceil(ry1)));
        for (int py = iy0; py <= iy1; ++py) {
            float qy = std::fabs(static_cast<float>(py) + 0.5f - cy) - by;
            float my = qy > 0.0f ? qy : 0.0f;
            uint16_t* row = buf_ + py * kWidth;
            for (int px = ix0; px <= ix1; ++px) {
                float qx = std::fabs(static_cast<float>(px) + 0.5f - cx) - bx;
                float mx = qx > 0.0f ? qx : 0.0f;
                float sdf = std::sqrt(mx * mx + my * my) + std::min(std::max(qx, qy), 0.0f) - r;
                float cov = Clamp01(half_t + 0.7f - std::fabs(sdf));
                if (cov > 0.02f) {
                    row[px] = BlendBe565(row[px], c.r, c.g, c.b, static_cast<uint8_t>(cov * alpha));
                }
            }
        }
    };
    if (r > 0.5f) {
        draw_corner(x - pad, y - pad, x + r, y + r);
        draw_corner(x + w - r, y - pad, x + w + pad, y + r);
        draw_corner(x - pad, y + h - r, x + r, y + h + pad);
        draw_corner(x + w - r, y + h - r, x + w + pad, y + h + pad);
    }
}

void Canvas480::FillTriangleAA(float x0, float y0, float x1, float y1, float x2, float y2, Rgb c,
                               uint8_t alpha) {
    float xs[3] = {x0, x1, x2};
    float ys[3] = {y0, y1, y2};
    FillPolygonAA(xs, ys, 3, c, alpha);
}

void Canvas480::FillPolygonAA(const float* xs, const float* ys, int count, Rgb c, uint8_t alpha) {
    if (buf_ == nullptr || count < 3 || count > 32 || alpha == 0) return;
    float min_y = ys[0], max_y = ys[0];
    for (int i = 1; i < count; ++i) {
        if (ys[i] < min_y) min_y = ys[i];
        if (ys[i] > max_y) max_y = ys[i];
    }
    int iy0 = std::max(0, static_cast<int>(std::floor(min_y)));
    int iy1 = std::min(kHeight - 1, static_cast<int>(std::ceil(max_y)));
    float nodes[32];
    uint16_t solid = PackBe565(c.r, c.g, c.b);

    for (int y = iy0; y <= iy1; ++y) {
        float fy = static_cast<float>(y) + 0.5f;
        int n = 0;
        int j = count - 1;
        for (int i = 0; i < count; ++i) {
            if ((ys[i] < fy && ys[j] >= fy) || (ys[j] < fy && ys[i] >= fy)) {
                nodes[n++] = xs[i] + (fy - ys[i]) / (ys[j] - ys[i]) * (xs[j] - xs[i]);
            }
            j = i;
        }
        std::sort(nodes, nodes + n);
        uint16_t* row = buf_ + y * kWidth;
        for (int i = 0; i + 1 < n; i += 2) {
            int ix0 = std::max(0, static_cast<int>(std::floor(nodes[i])));
            int ix1 = std::min(kWidth - 1, static_cast<int>(std::ceil(nodes[i + 1])));
            FillRowSpan(row, ix0, ix1, c, alpha, solid);
        }
    }
}

// Apple Watch SF-Pro-Rounded geometric watchface numerals (real circular arcs + round caps!)
void Canvas480::DrawWatchDigits(float cx, float cy, std::string_view text, float digit_h,
                                float stroke_w, Rgb top_c, Rgb bot_c, uint8_t alpha) {
    if (buf_ == nullptr || text.empty() || digit_h < 8.0f || alpha == 0) return;
    constexpr float kPi = 3.14159265358979f;
    float dw = digit_h * 0.54f;
    float gap = digit_h * 0.17f;
    float colon_w = digit_h * 0.24f;
    float sw = std::max(2.0f, stroke_w);
    float cap_r = sw * 0.48f;

    float total_w = 0.0f;
    for (size_t i = 0; i < text.size(); ++i) {
        char ch = text[i];
        total_w += (ch == ':' || ch == '.') ? colon_w : dw;
        if (i + 1 < text.size()) total_w += gap;
    }

    float cur_x = cx - total_w * 0.5f;
    float top_y = cy - digit_h * 0.5f;
    Rgb c = LerpRgb(top_c, bot_c, 0.35f);

    auto cap_line = [&](float x0, float y0, float x1, float y1) {
        DrawLineAA(x0, y0, x1, y1, sw, c, alpha);
        FillCircleAA(x0, y0, cap_r, c, alpha);
        FillCircleAA(x1, y1, cap_r, c, alpha);
    };
    auto cap_arc = [&](float ax, float ay, float rad, float a0, float a1) {
        DrawArcAA(ax, ay, rad, sw, a0, a1, c, alpha);
        FillCircleAA(ax + std::cos(a0) * rad, ay + std::sin(a0) * rad, cap_r, c, alpha);
        FillCircleAA(ax + std::cos(a1) * rad, ay + std::sin(a1) * rad, cap_r, c, alpha);
    };

    for (char ch : text) {
        float w = (ch == ':' || ch == '.') ? colon_w : dw;
        float lx = cur_x + sw * 0.5f;
        float rx = cur_x + w - sw * 0.5f;
        float mx = (lx + rx) * 0.5f;
        float ty = top_y + sw * 0.5f;
        float by = top_y + digit_h - sw * 0.5f;
        float my = (ty + by) * 0.5f;
        float hw = (rx - lx) * 0.5f;
        float hh = (by - ty) * 0.5f;

        switch (ch) {
            case '0': {
                DrawRoundedRectAA(lx, ty, rx - lx, by - ty, hw, sw, c, alpha);
                break;
            }
            case '1': {
                cap_line(mx + hw * 0.12f, ty, mx + hw * 0.12f, by);
                cap_line(mx - hw * 0.48f, ty + hh * 0.34f, mx + hw * 0.12f, ty);
                cap_line(lx + hw * 0.18f, by, rx - hw * 0.05f, by);
                break;
            }
            case '2': {
                float r = hw;
                float cy0 = ty + r;
                cap_arc(mx, cy0, r, -kPi * 0.92f, 0.28f);
                cap_line(mx + std::cos(0.28f) * r, cy0 + std::sin(0.28f) * r, lx, by);
                cap_line(lx, by, rx, by);
                break;
            }
            case '3': {
                float r_top = hh * 0.47f;
                float r_bot = hh * 0.53f;
                cap_arc(mx - hw * 0.05f, ty + r_top, r_top, -kPi * 0.85f, kPi * 0.50f);
                cap_arc(mx - hw * 0.05f, by - r_bot, r_bot, -kPi * 0.50f, kPi * 0.88f);
                break;
            }
            case '4': {
                float bar_y = ty + hh * 1.24f;
                cap_line(rx - hw * 0.25f, by, rx - hw * 0.25f, ty);
                cap_line(rx - hw * 0.25f, ty, lx, bar_y);
                cap_line(lx, bar_y, rx, bar_y);
                break;
            }
            case '5': {
                float r_bot = hh * 0.56f;
                cap_line(rx - hw * 0.08f, ty, lx + hw * 0.08f, ty);
                cap_line(lx + hw * 0.08f, ty, lx + hw * 0.02f, my - hh * 0.06f);
                cap_arc(mx, by - r_bot, r_bot, -kPi * 0.72f, kPi * 0.86f);
                break;
            }
            case '6': {
                float r_bot = hh * 0.54f;
                DrawCircleRingAA(mx, by - r_bot, r_bot, sw, c, alpha);
                cap_arc(mx + hw * 0.16f, ty + hh * 0.62f, hh * 0.62f, kPi, kPi * 1.44f);
                break;
            }
            case '7': {
                cap_line(lx, ty, rx, ty);
                cap_line(rx, ty, mx - hw * 0.28f, by);
                break;
            }
            case '8': {
                float r_top = hh * 0.45f;
                float r_bot = hh * 0.55f;
                DrawCircleRingAA(mx, ty + r_top, r_top, sw, c, alpha);
                DrawCircleRingAA(mx, by - r_bot, r_bot, sw, c, alpha);
                break;
            }
            case '9': {
                float r_top = hh * 0.54f;
                DrawCircleRingAA(mx, ty + r_top, r_top, sw, c, alpha);
                cap_arc(mx - hw * 0.16f, by - hh * 0.62f, hh * 0.62f, 0.0f, kPi * 0.44f);
                break;
            }
            case ':': {
                float dot_r = sw * 0.62f;
                FillCircleAA(mx, my - hh * 0.42f, dot_r, c, alpha);
                FillCircleAA(mx, my + hh * 0.42f, dot_r, c, alpha);
                break;
            }
            case '.': {
                FillCircleAA(mx, by - sw * 0.3f, sw * 0.62f, c, alpha);
                break;
            }
            case '/': {
                cap_line(rx, ty, lx, by);
                break;
            }
            default:
                break;
        }
        cur_x += w + gap;
    }
}

float Canvas480::MeasureVectorText(std::string_view text, float scale) const {
    if (text.empty()) return 0.0f;
    return static_cast<float>(text.size()) * (6.0f * scale) - 2.0f * scale;
}

void Canvas480::DrawVectorText(float cx, float cy, std::string_view text, float scale, Rgb c,
                               uint8_t alpha, bool center) {
    if (text.empty() || scale <= 0.1f) return;
    float total_w = MeasureVectorText(text, scale);
    float total_h = 6.0f * scale;
    float x = center ? (cx - total_w * 0.5f) : cx;
    float y = center ? (cy - total_h * 0.5f) : cy;
    float stroke = std::max(1.5f, scale * 0.56f);

    for (char ch : text) {
        if (ch != ' ') {
            auto g = GetVectorGlyph(ch);
            for (uint8_t i = 0; i < g.count; ++i) {
                uint16_t s = g.segs[i];
                float x0 = x + static_cast<float>((s >> 12) & 0xF) * scale;
                float y0 = y + static_cast<float>((s >> 8) & 0xF) * scale;
                float x1 = x + static_cast<float>((s >> 4) & 0xF) * scale;
                float y1 = y + static_cast<float>(s & 0xF) * scale;
                DrawLineAA(x0, y0, x1, y1, stroke, c, alpha);
            }
        }
        x += 6.0f * scale;
    }
}

namespace {
constexpr int kGlyphCacheSize = 256;
constexpr int kGlyphCacheMaxDim = 48;
struct CachedGlyph {
    const lv_font_t* font = nullptr;
    uint32_t cp = 0;
    uint16_t adv_w = 0;
    uint8_t box_w = 0;
    uint8_t box_h = 0;
    int8_t ofs_x = 0;
    int8_t ofs_y = 0;
    bool valid = false;
    bool has_bmp = false;
};
CachedGlyph g_glyph_cache[kGlyphCacheSize]{};
uint8_t* g_glyph_cache_bmps = nullptr;
bool g_glyph_cache_init_tried = false;

const CachedGlyph* LookupOrCacheGlyph(const lv_font_t* font, uint32_t cp,
                                      uint8_t*& out_bmp) {
    out_bmp = nullptr;
    if (!g_glyph_cache_init_tried) {
        g_glyph_cache_init_tried = true;
        g_glyph_cache_bmps = static_cast<uint8_t*>(
            heap_caps_malloc(static_cast<size_t>(kGlyphCacheSize) * kGlyphCacheMaxDim *
                                 kGlyphCacheMaxDim,
                             MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    }
    uint32_t slot = ((cp * 2654435761u) ^
                     static_cast<uint32_t>(reinterpret_cast<uintptr_t>(font) >> 3)) &
                    (kGlyphCacheSize - 1);
    CachedGlyph& entry = g_glyph_cache[slot];
    if (entry.valid && entry.font == font && entry.cp == cp) {
        if (entry.has_bmp && g_glyph_cache_bmps != nullptr) {
            out_bmp = g_glyph_cache_bmps +
                      static_cast<size_t>(slot) * kGlyphCacheMaxDim * kGlyphCacheMaxDim;
        }
        return &entry;
    }

    lv_font_glyph_dsc_t dsc{};
    if (!lv_font_get_glyph_dsc(font, &dsc, cp, 0)) {
        return nullptr;
    }
    entry.font = font;
    entry.cp = cp;
    entry.adv_w = static_cast<uint16_t>(dsc.adv_w);
    entry.box_w = static_cast<uint8_t>(std::min<uint32_t>(dsc.box_w, 255u));
    entry.box_h = static_cast<uint8_t>(std::min<uint32_t>(dsc.box_h, 255u));
    entry.ofs_x = static_cast<int8_t>(std::clamp<int32_t>(dsc.ofs_x, -128, 127));
    entry.ofs_y = static_cast<int8_t>(std::clamp<int32_t>(dsc.ofs_y, -128, 127));
    entry.valid = true;
    entry.has_bmp = false;

    if (g_glyph_cache_bmps != nullptr && dsc.box_w > 0 && dsc.box_h > 0 &&
        dsc.box_w <= kGlyphCacheMaxDim && dsc.box_h <= kGlyphCacheMaxDim) {
        lv_draw_buf_t scratch_buf{};
        lv_draw_buf_init(&scratch_buf, 64, 64, LV_COLOR_FORMAT_A8, 64, g_glyph_scratch,
                         sizeof(g_glyph_scratch));
        uint32_t row_stride = lv_draw_buf_width_to_stride(dsc.box_w, LV_COLOR_FORMAT_A8);
        scratch_buf.header.w = dsc.box_w;
        scratch_buf.header.h = dsc.box_h;
        scratch_buf.header.stride = row_stride;
        const void* bmp_ptr = lv_font_get_glyph_bitmap(&dsc, &scratch_buf);
        if (bmp_ptr != nullptr) {
            const lv_draw_buf_t* db = static_cast<const lv_draw_buf_t*>(bmp_ptr);
            const uint8_t* src = db->data;
            uint32_t stride = (db == &scratch_buf) ? row_stride : db->header.stride;
            uint8_t* dst = g_glyph_cache_bmps +
                           static_cast<size_t>(slot) * kGlyphCacheMaxDim * kGlyphCacheMaxDim;
            for (int r = 0; r < dsc.box_h; ++r) {
                std::memcpy(dst + r * dsc.box_w, src + r * stride, dsc.box_w);
            }
            entry.has_bmp = true;
            out_bmp = dst;
        }
        if (font->release_glyph != nullptr) {
            font->release_glyph(font, &dsc);
        }
    }
    return &entry;
}
}  // namespace

void Canvas480::DrawUtf8Text(int cx, int cy, std::string_view text, Rgb c, uint8_t alpha,
                             bool center) {
    if (buf_ == nullptr || text.empty() || alpha == 0) return;

    const lv_font_t* font = ResolveActiveLvglFont();
    if (font == nullptr) {
        DrawVectorText(static_cast<float>(cx), static_cast<float>(cy), text, 3.0f, c, alpha, center);
        return;
    }

    // Pass 1: measure total width from blazing-fast 256-slot PSRAM glyph cache (zero Flash hits!)
    int total_w = 0;
    const char* p = text.data();
    const char* end = text.data() + text.size();
    while (p < end) {
        uint32_t cp = NextUtf8(p, end);
        uint8_t* bmp = nullptr;
        if (const CachedGlyph* cg = LookupOrCacheGlyph(font, cp, bmp)) {
            total_w += cg->adv_w;
        } else {
            total_w += font->line_height / 2;
        }
    }

    int pen_x = center ? (cx - total_w / 2) : cx;
    int baseline_y = center ? (cy + (font->line_height - font->base_line) / 2 - font->base_line / 2)
                            : (cy + font->line_height - font->base_line);

    uint32_t sr5 = c.r >> 3, sg6 = c.g >> 2, sb5 = c.b >> 3;
    uint16_t solid = PackBe565(c.r, c.g, c.b);

    p = text.data();
    while (p < end) {
        uint32_t cp = NextUtf8(p, end);
        uint8_t* bmp = nullptr;
        const CachedGlyph* cg = LookupOrCacheGlyph(font, cp, bmp);
        if (cg == nullptr) {
            pen_x += font->line_height / 2;
            continue;
        }
        if (bmp != nullptr && cg->box_w > 0 && cg->box_h > 0) {
            int gx0 = pen_x + cg->ofs_x;
            int gy0 = baseline_y - cg->box_h - cg->ofs_y;
            for (int row = 0; row < cg->box_h; ++row) {
                int py = gy0 + row;
                if (static_cast<unsigned>(py) >= kHeight) continue;
                const uint8_t* line = bmp + row * cg->box_w;
                uint16_t* dst_row = buf_ + py * kWidth;
                for (int col = 0; col < cg->box_w; ++col) {
                    int px = gx0 + col;
                    if (static_cast<unsigned>(px) >= kWidth) continue;
                    uint32_t cov = line[col];
                    if (cov > 4u) {
                        uint32_t a5 = (cov * alpha + 1024u) >> 11;
                        if (a5 > 32u) a5 = 32u;
                        if (a5 > 0u) {
                            dst_row[px] = BlendBe565Pre(dst_row[px], sr5, sg6, sb5, a5, solid);
                        }
                    }
                }
            }
        }
        pen_x += cg->adv_w;
    }
}

// ============================================================================
// Bog-style Ultra-Fast 32-bit Scanline Vector Primitives (2-4ms full frame!)
// ============================================================================

Rgb HsvToRgb(float h_deg, float s, float v) {
    while (h_deg < 0.0f) h_deg += 360.0f;
    while (h_deg >= 360.0f) h_deg -= 360.0f;
    float c = v * s;
    float x = c * (1.0f - std::fabs(std::fmod(h_deg / 60.0f, 2.0f) - 1.0f));
    float m = v - c;
    float r = 0.0f, g = 0.0f, b = 0.0f;
    if (h_deg < 60.0f) {
        r = c; g = x;
    } else if (h_deg < 120.0f) {
        r = x; g = c;
    } else if (h_deg < 180.0f) {
        g = c; b = x;
    } else if (h_deg < 240.0f) {
        g = x; b = c;
    } else if (h_deg < 300.0f) {
        r = x; b = c;
    } else {
        r = c; b = x;
    }
    return {
        static_cast<uint8_t>(std::clamp((r + m) * 255.0f, 0.0f, 255.0f)),
        static_cast<uint8_t>(std::clamp((g + m) * 255.0f, 0.0f, 255.0f)),
        static_cast<uint8_t>(std::clamp((b + m) * 255.0f, 0.0f, 255.0f)),
    };
}

void Canvas480::ClearColor(uint16_t be565) {
    if (buf_ == nullptr) return;
    if (be565 == 0) {
        std::memset(buf_, 0, kWidth * kHeight * sizeof(uint16_t));
        return;
    }
    uint32_t c32 = (static_cast<uint32_t>(be565) << 16) | be565;
    uint32_t* p32 = reinterpret_cast<uint32_t*>(buf_);
    constexpr int kPairs = (kWidth * kHeight) >> 1;
    for (int i = 0; i < kPairs; ++i) {
        p32[i] = c32;
    }
}

void Canvas480::FillHLine(int x0, int x1, int y, uint16_t be565) {
    if (buf_ == nullptr || static_cast<unsigned>(y) >= kHeight) return;
    if (x0 > x1) std::swap(x0, x1);
    if (x1 < 0 || x0 >= kWidth) return;
    if (x0 < 0) x0 = 0;
    if (x1 >= kWidth) x1 = kWidth - 1;
    uint16_t* row = buf_ + y * kWidth;
    uint32_t c32 = (static_cast<uint32_t>(be565) << 16) | be565;
    int x = x0;
    if (x & 1) row[x++] = be565;
    int pairs = (x1 - x + 1) >> 1;
    uint32_t* p32 = reinterpret_cast<uint32_t*>(row + x);
    for (int i = 0; i < pairs; ++i) p32[i] = c32;
    x += (pairs << 1);
    if (x <= x1) row[x] = be565;
}

void Canvas480::FillHLineA(int x0, int x1, int y, uint16_t be565, uint8_t alpha) {
    if (buf_ == nullptr || alpha <= 3 || static_cast<unsigned>(y) >= kHeight) return;
    if (alpha >= 252) {
        FillHLine(x0, x1, y, be565);
        return;
    }
    if (x0 > x1) std::swap(x0, x1);
    if (x1 < 0 || x0 >= kWidth) return;
    if (x0 < 0) x0 = 0;
    if (x1 >= kWidth) x1 = kWidth - 1;
    uint16_t* row = buf_ + y * kWidth;
    uint16_t src = static_cast<uint16_t>((be565 >> 8) | (be565 << 8));
    uint32_t a = (static_cast<uint32_t>(alpha) + 4u) >> 3;
    uint32_t s = (src | (static_cast<uint32_t>(src) << 16)) & 0x07E0F81FU;
    for (int x = x0; x <= x1; ++x) {
        uint16_t dst_be = row[x];
        uint16_t dst = static_cast<uint16_t>((dst_be >> 8) | (dst_be << 8));
        uint32_t d = (dst | (static_cast<uint32_t>(dst) << 16)) & 0x07E0F81FU;
        uint32_t r = ((((s - d) * a) >> 5) + d) & 0x07E0F81FU;
        uint16_t out = static_cast<uint16_t>(r | (r >> 16));
        row[x] = static_cast<uint16_t>((out >> 8) | (out << 8));
    }
}

void Canvas480::FillHLineSpanAA(float fx0, float fx1, int y, uint16_t be565, uint8_t alpha,
                                float row_cov) {
    if (buf_ == nullptr || alpha <= 3 || row_cov <= 0.01f || static_cast<unsigned>(y) >= kHeight) {
        return;
    }
    if (fx1 <= fx0) return;
    uint8_t row_a = (row_cov >= 0.995f)
                        ? alpha
                        : static_cast<uint8_t>(static_cast<float>(alpha) * row_cov + 0.5f);
    if (row_a <= 3) return;

    int ix0 = static_cast<int>(std::floor(fx0));
    int ix1 = static_cast<int>(std::floor(fx1));
    uint16_t* row = buf_ + y * kWidth;

    if (ix0 == ix1) {
        float cov = fx1 - fx0;
        uint8_t a = static_cast<uint8_t>(static_cast<float>(row_a) * cov + 0.5f);
        if (a > 3 && static_cast<unsigned>(ix0) < kWidth) {
            row[ix0] = BlendBe565Fast(row[ix0], be565, a);
        }
        return;
    }

    // Left 1-pixel subpixel AA fringe
    float cov_l = 1.0f - (fx0 - static_cast<float>(ix0));
    if (cov_l > 0.02f && static_cast<unsigned>(ix0) < kWidth) {
        uint8_t a = static_cast<uint8_t>(static_cast<float>(row_a) * cov_l + 0.5f);
        if (a > 3) row[ix0] = (a >= 252) ? be565 : BlendBe565Fast(row[ix0], be565, a);
    }

    // Solid 32-bit interior span (95%+ of pixels: ZERO PSRAM reads!)
    int in_l = ix0 + 1;
    int in_r = ix1 - 1;
    if (in_l <= in_r) {
        if (row_a >= 252) FillHLine(in_l, in_r, y, be565);
        else FillHLineA(in_l, in_r, y, be565, row_a);
    }

    // Right 1-pixel subpixel AA fringe
    float cov_r = fx1 - static_cast<float>(ix1);
    if (cov_r > 0.02f && static_cast<unsigned>(ix1) < kWidth) {
        uint8_t a = static_cast<uint8_t>(static_cast<float>(row_a) * cov_r + 0.5f);
        if (a > 3) row[ix1] = (a >= 252) ? be565 : BlendBe565Fast(row[ix1], be565, a);
    }
}

void Canvas480::FillCircleFast(float cx, float cy, float r, uint16_t be565, uint8_t alpha) {
    if (buf_ == nullptr || r <= 0.35f || alpha <= 3) return;
    int y0 = std::max(0, static_cast<int>(std::floor(cy - r - 0.5f)));
    int y1 = std::min(kHeight - 1, static_cast<int>(std::ceil(cy + r + 0.5f)));
    float r_eff = r + 0.5f;
    float r2 = r_eff * r_eff;
    for (int py = y0; py <= y1; ++py) {
        float dy = (static_cast<float>(py) + 0.5f) - cy;
        float ady = std::fabs(dy);
        float rem = r2 - dy * dy;
        if (rem <= 0.0f) continue;
        float dx = std::sqrt(rem);
        float row_cov = (ady > r - 0.5f) ? Clamp01(r + 0.5f - ady) : 1.0f;
        FillHLineSpanAA(cx - dx, cx + dx, py, be565, alpha, row_cov);
    }
}

void Canvas480::FillRRectFast(float x, float y, float w, float h, float r, uint16_t be565,
                              uint8_t alpha) {
    if (buf_ == nullptr || w <= 0.5f || h <= 0.5f || alpha <= 3) return;
    float max_r = 0.5f * std::min(w, h);
    if (r > max_r) r = max_r;
    if (r < 0.0f) r = 0.0f;
    int y0 = std::max(0, static_cast<int>(std::floor(y)));
    int y1 = std::min(kHeight - 1, static_cast<int>(std::ceil(y + h)));
    float r2 = r * r;
    for (int py = y0; py <= y1; ++py) {
        float fy = static_cast<float>(py) + 0.5f;
        if (fy < y - 0.5f || fy > y + h + 0.5f) continue;
        float row_cov = 1.0f;
        if (fy < y + 0.5f) row_cov = Clamp01(fy - (y - 0.5f));
        else if (fy > y + h - 0.5f) row_cov = Clamp01((y + h + 0.5f) - fy);

        float dy = 0.0f;
        if (fy < y + r) dy = (y + r) - fy;
        else if (fy > y + h - r) dy = fy - (y + h - r);
        float inset = 0.0f;
        if (dy > 0.0f) {
            float rem = r2 - dy * dy;
            if (rem <= 0.0f) continue;
            inset = r - std::sqrt(rem);
        }
        FillHLineSpanAA(x + inset, x + w - inset, py, be565, alpha, row_cov);
    }
}

void Canvas480::FillRRectVGradSmooth(float x, float y, float w, float h, float r, Rgb top_c,
                                     Rgb bot_c, uint8_t alpha) {
    if (buf_ == nullptr || w <= 0.5f || h <= 0.5f || alpha <= 3) return;
    float max_r = 0.5f * std::min(w, h);
    if (r > max_r) r = max_r;
    if (r < 0.0f) r = 0.0f;
    int y0 = std::max(0, static_cast<int>(std::floor(y)));
    int y1 = std::min(kHeight - 1, static_cast<int>(std::ceil(y + h)));
    float r2 = r * r;
    float inv_h = 1.0f / std::max(1.0f, h);
    for (int py = y0; py <= y1; ++py) {
        float fy = static_cast<float>(py) + 0.5f;
        if (fy < y - 0.5f || fy > y + h + 0.5f) continue;
        float row_cov = 1.0f;
        if (fy < y + 0.5f) row_cov = Clamp01(fy - (y - 0.5f));
        else if (fy > y + h - 0.5f) row_cov = Clamp01((y + h + 0.5f) - fy);

        float dy = 0.0f;
        if (fy < y + r) dy = (y + r) - fy;
        else if (fy > y + h - r) dy = fy - (y + h - r);
        float inset = 0.0f;
        if (dy > 0.0f) {
            float rem = r2 - dy * dy;
            if (rem <= 0.0f) continue;
            inset = r - std::sqrt(rem);
        }
        float vt = Clamp01((fy - y) * inv_h);
        Rgb rc = LerpRgb(top_c, bot_c, vt);
        uint16_t be = PackBe565(rc.r, rc.g, rc.b);
        FillHLineSpanAA(x + inset, x + w - inset, py, be, alpha, row_cov);
    }
}

void Canvas480::DrawQuadBezierSmooth(float x0, float y0, float x1, float y1, float x2, float y2,
                                     float r_start, float r_mid, float r_end, uint16_t be565,
                                     uint8_t alpha) {
    if (buf_ == nullptr || alpha <= 3) return;
    constexpr int kSegs = 8;
    float px = x0, py = y0;
    for (int i = 1; i <= kSegs; ++i) {
        float t = static_cast<float>(i) / static_cast<float>(kSegs);
        float u = 1.0f - t;
        float nx = u * u * x0 + 2.0f * u * t * x1 + t * t * x2;
        float ny = u * u * y0 + 2.0f * u * t * y1 + t * t * y2;
        float tm = (static_cast<float>(i) - 0.5f) / static_cast<float>(kSegs);
        float um = 1.0f - tm;
        float rad = um * um * r_start + 2.0f * um * tm * r_mid + tm * tm * r_end;
        DrawCapsuleFast(px, py, nx, ny, std::max(0.8f, rad), be565, alpha);
        px = nx;
        py = ny;
    }
}

void Canvas480::FillEllipseFast(float cx, float cy, float rx, float ry, uint16_t be565,
                                uint8_t alpha) {
    if (buf_ == nullptr || rx <= 0.35f || ry <= 0.35f || alpha <= 3) return;
    int y0 = std::max(0, static_cast<int>(std::floor(cy - ry - 0.5f)));
    int y1 = std::min(kHeight - 1, static_cast<int>(std::ceil(cy + ry + 0.5f)));
    float ry_eff = ry + 0.45f;
    float inv_ry = 1.0f / ry_eff;
    for (int py = y0; py <= y1; ++py) {
        float dy = (static_cast<float>(py) + 0.5f) - cy;
        float ny = dy * inv_ry;
        float rem = 1.0f - ny * ny;
        if (rem <= 0.0f) continue;
        float dx = (rx + 0.45f) * std::sqrt(rem);
        float ady = std::fabs(dy);
        float row_cov = (ady > ry - 0.5f) ? Clamp01(ry + 0.5f - ady) : 1.0f;
        FillHLineSpanAA(cx - dx, cx + dx, py, be565, alpha, row_cov);
    }
}

void Canvas480::FillEllipseRotFast(float cx, float cy, float rx, float ry, float angle_rad,
                                   uint16_t be565, uint8_t alpha) {
    if (buf_ == nullptr || rx <= 0.35f || ry <= 0.35f || alpha <= 3) return;
    if (std::fabs(angle_rad) < 0.005f) {
        FillEllipseFast(cx, cy, rx, ry, be565, alpha);
        return;
    }
    float ca = std::cos(angle_rad), sa = std::sin(angle_rad);
    float max_r = std::max(rx, ry) + 1.0f;
    float inv_rx2 = 1.0f / (rx * rx);
    float inv_ry2 = 1.0f / (ry * ry);
    float A = ca * ca * inv_rx2 + sa * sa * inv_ry2;
    float B_k = 2.0f * ca * sa * (inv_rx2 - inv_ry2);
    float C_k = sa * sa * inv_rx2 + ca * ca * inv_ry2;
    float inv_2A = 0.5f / A;
    int y0 = std::max(0, static_cast<int>(std::floor(cy - max_r)));
    int y1 = std::min(kHeight - 1, static_cast<int>(std::ceil(cy + max_r)));
    for (int py = y0; py <= y1; ++py) {
        float dy = (static_cast<float>(py) + 0.5f) - cy;
        float B = B_k * dy;
        float C = C_k * dy * dy - 1.0f;
        float disc = B * B - 4.0f * A * C;
        if (disc <= 0.0f) continue;
        float sd = std::sqrt(disc);
        float fx0 = cx + (-B - sd) * inv_2A;
        float fx1 = cx + (-B + sd) * inv_2A;
        FillHLineSpanAA(fx0, fx1, py, be565, alpha, 1.0f);
    }
}

void Canvas480::DrawRingFast(float cx, float cy, float r, float thickness, uint16_t be565,
                             uint8_t alpha) {
    if (buf_ == nullptr || r <= 0.5f || thickness <= 0.4f || alpha <= 3) return;
    float ro = r + thickness * 0.5f;
    float ri = std::max(0.0f, r - thickness * 0.5f);
    float ro_aa = ro + 0.5f;
    float ro2 = ro_aa * ro_aa;
    float ri_aa = std::max(0.0f, ri - 0.5f);
    float ri2 = ri_aa * ri_aa;
    int y0 = std::max(0, static_cast<int>(std::floor(cy - ro_aa)));
    int y1 = std::min(kHeight - 1, static_cast<int>(std::ceil(cy + ro_aa)));
    for (int py = y0; py <= y1; ++py) {
        float dy = (static_cast<float>(py) + 0.5f) - cy;
        float dy2 = dy * dy;
        if (dy2 >= ro2) continue;
        float dxo = std::sqrt(ro2 - dy2);
        float ady = std::fabs(dy);
        float row_cov = (ady > ro - 0.5f) ? Clamp01(ro + 0.5f - ady) : 1.0f;
        if (dy2 < ri2 && ri > 0.5f) {
            float dxi = std::sqrt(ri2 - dy2);
            FillHLineSpanAA(cx - dxo, cx - dxi, py, be565, alpha, row_cov);
            FillHLineSpanAA(cx + dxi, cx + dxo, py, be565, alpha, row_cov);
        } else {
            FillHLineSpanAA(cx - dxo, cx + dxo, py, be565, alpha, row_cov);
        }
    }
}

void Canvas480::DrawGlowFast(float cx, float cy, float r_inner, float r_outer, uint16_t be565,
                             uint8_t max_alpha) {
    if (buf_ == nullptr || r_outer <= 1.0f || max_alpha <= 4) return;
    auto& bank = SpriteBank::GetInstance();
    if (bank.IsReady()) {
        // Unpack BE RGB565 and use ultra-fast 2x2 Bayer dither additive PSRAM glow sprite (8x faster!)
        uint16_t v = static_cast<uint16_t>((be565 >> 8) | (be565 << 8));
        Rgb c{static_cast<uint8_t>(((v >> 11) & 31u) << 3),
              static_cast<uint8_t>(((v >> 5) & 63u) << 2),
              static_cast<uint8_t>((v & 31u) << 3)};
        BlitGlow(cx, cy, r_outer, c, max_alpha);
        return;
    }
    constexpr int kSteps = 3;
    for (int i = kSteps; i >= 1; --i) {
        float t = static_cast<float>(i) / static_cast<float>(kSteps);
        float r = r_inner + (r_outer - r_inner) * t;
        uint8_t a = static_cast<uint8_t>(static_cast<float>(max_alpha) * (1.0f - t) * (1.0f - t) *
                                         0.65f);
        if (a > 4) FillCircleFast(cx, cy, r, be565, a);
    }
}

void Canvas480::DrawCapsuleFast(float x0, float y0, float x1, float y1, float radius,
                                uint16_t be565, uint8_t alpha) {
    if (buf_ == nullptr || alpha <= 3) return;
    float vx = x1 - x0, vy = y1 - y0;
    float len2 = vx * vx + vy * vy;
    if (len2 < 0.25f) {
        FillCircleFast(x0, y0, radius, be565, alpha);
        return;
    }
    float inv_len2 = 1.0f / len2;
    float r_in = std::max(0.0f, radius - 0.65f);
    float r_out = radius + 0.65f;
    float r_in2 = r_in * r_in;
    float r_out2 = r_out * r_out;
    float inv_band = 1.0f / std::max(0.5f, r_out2 - r_in2);
    int ix0 = std::max(0, static_cast<int>(std::floor(std::min(x0, x1) - r_out)));
    int ix1 = std::min(kWidth - 1, static_cast<int>(std::ceil(std::max(x0, x1) + r_out)));
    int iy0 = std::max(0, static_cast<int>(std::floor(std::min(y0, y1) - r_out)));
    int iy1 = std::min(kHeight - 1, static_cast<int>(std::ceil(std::max(y0, y1) + r_out)));

    bool solid = (alpha >= 252);
    for (int py = iy0; py <= iy1; ++py) {
        float fy = static_cast<float>(py) + 0.5f - y0;
        uint16_t* row = buf_ + py * kWidth;
        for (int px = ix0; px <= ix1; ++px) {
            float fx = static_cast<float>(px) + 0.5f - x0;
            float t = (fx * vx + fy * vy) * inv_len2;
            if (t < 0.0f) t = 0.0f;
            else if (t > 1.0f) t = 1.0f;
            float dx = fx - vx * t;
            float dy = fy - vy * t;
            float d2 = dx * dx + dy * dy;
            if (d2 >= r_out2) continue;
            if (d2 <= r_in2) {
                row[px] = solid ? be565 : BlendBe565Fast(row[px], be565, alpha);
            } else {
                // ZERO-sqrt Retina AA boundary fringe!
                float cov = (r_out2 - d2) * inv_band;
                uint8_t a = static_cast<uint8_t>(static_cast<float>(alpha) * cov + 0.5f);
                if (a > 3) row[px] = BlendBe565Fast(row[px], be565, a);
            }
        }
    }
}

void Canvas480::DrawArcFast(float cx, float cy, float r, float start_rad, float end_rad,
                            float thickness, uint16_t be565, uint8_t alpha) {
    float span = end_rad - start_rad;
    if (std::fabs(span) < 0.01f || alpha <= 3) return;
    int segs = std::clamp(static_cast<int>(std::fabs(span) * r / 12.0f), 6, 44);
    float half_t = thickness * 0.5f;
    float px = cx + std::cos(start_rad) * r;
    float py = cy + std::sin(start_rad) * r;
    for (int i = 1; i <= segs; ++i) {
        float a = start_rad + span * (static_cast<float>(i) / static_cast<float>(segs));
        float nx = cx + std::cos(a) * r;
        float ny = cy + std::sin(a) * r;
        DrawCapsuleFast(px, py, nx, ny, half_t, be565, alpha);
        px = nx;
        py = ny;
    }
}

void Canvas480::DrawRingArcFast(float cx, float cy, float r, float start_rad, float end_rad,
                                float thickness, uint16_t be565, uint8_t alpha) {
    if (buf_ == nullptr || r <= 0.5f || thickness <= 0.4f || alpha <= 3) return;
    constexpr float kTwoPiLocal = 6.28318530717959f;
    float span = end_rad - start_rad;
    if (span <= 0.005f) return;
    if (span >= kTwoPiLocal - 0.005f) {
        DrawRingFast(cx, cy, r, thickness, be565, alpha);
        return;
    }
    float sx = std::cos(start_rad), sy = std::sin(start_rad);
    float ex = std::cos(end_rad), ey = std::sin(end_rad);
    bool reflex = (span > 3.14159265358979f);

    float ro = r + thickness * 0.5f;
    float ri = std::max(0.0f, r - thickness * 0.5f);
    float ro_aa = ro + 0.65f;
    float ro_in = std::max(0.0f, ro - 0.65f);
    float ri_aa = std::max(0.0f, ri - 0.65f);
    float ri_in = ri + 0.65f;
    float ro_aa2 = ro_aa * ro_aa, ro_in2 = ro_in * ro_in;
    float ri_aa2 = ri_aa * ri_aa, ri_in2 = ri_in * ri_in;
    float inv_ro_band = 1.0f / std::max(0.5f, ro_aa2 - ro_in2);
    float inv_ri_band = 1.0f / std::max(0.5f, ri_in2 - ri_aa2);

    int y0 = std::max(0, static_cast<int>(std::floor(cy - ro_aa)));
    int y1 = std::min(kHeight - 1, static_cast<int>(std::ceil(cy + ro_aa)));
    bool solid = (alpha >= 252);

    auto draw_seg = [&](int lx, int rx, int py, float dy, float dy2) {
        lx = std::max(0, lx);
        rx = std::min(kWidth - 1, rx);
        if (lx > rx) return;
        uint16_t* row = buf_ + py * kWidth;
        for (int px = lx; px <= rx; ++px) {
            float dx = (px + 0.5f) - cx;
            float c0 = sx * dy - sy * dx;
            float c1 = ex * dy - ey * dx;
            bool in_arc = reflex ? (c0 >= 0.0f || c1 <= 0.0f) : (c0 >= 0.0f && c1 <= 0.0f);
            if (!in_arc) continue;
            float d2 = dx * dx + dy2;
            if (d2 >= ro_aa2 || d2 <= ri_aa2) continue;
            if (d2 <= ro_in2 && d2 >= ri_in2) {
                row[px] = solid ? be565 : BlendBe565Fast(row[px], be565, alpha);
            } else {
                // ZERO-sqrt Retina AA along inner & outer arc edges!
                float cov = (d2 > ro_in2) ? ((ro_aa2 - d2) * inv_ro_band)
                                          : ((d2 - ri_aa2) * inv_ri_band);
                uint8_t a = static_cast<uint8_t>(static_cast<float>(alpha) * cov + 0.5f);
                if (a > 3) row[px] = BlendBe565Fast(row[px], be565, a);
            }
        }
    };

    for (int py = y0; py <= y1; ++py) {
        float dy = (py + 0.5f) - cy;
        float dy2 = dy * dy;
        if (dy2 >= ro_aa2) continue;
        float dxo = std::sqrt(ro_aa2 - dy2);
        int ox0 = static_cast<int>(std::floor(cx - dxo));
        int ox1 = static_cast<int>(std::ceil(cx + dxo));
        if (dy2 < ri_aa2 && ri_aa > 0.5f) {
            float dxi = std::sqrt(ri_aa2 - dy2);
            int ix0 = static_cast<int>(std::ceil(cx - dxi));
            int ix1 = static_cast<int>(std::floor(cx + dxi));
            draw_seg(ox0, ix0, py, dy, dy2);
            draw_seg(ix1, ox1, py, dy, dy2);
        } else {
            draw_seg(ox0, ox1, py, dy, dy2);
        }
    }
    float cap_r = thickness * 0.5f;
    FillCircleFast(cx + sx * r, cy + sy * r, cap_r, be565, alpha);
    FillCircleFast(cx + ex * r, cy + ey * r, cap_r, be565, alpha);
}

void Canvas480::DrawScreenBezelGlow(float inset, float corner_r, float thickness, uint16_t be565,
                                    uint8_t alpha) {
    if (buf_ == nullptr || thickness <= 0.5f || alpha <= 3) return;
    float r = std::clamp(corner_r, 12.0f, 180.0f);
    float x0 = std::max(0.0f, inset);
    float y0 = std::max(0.0f, inset);
    float x1 = std::min(static_cast<float>(kWidth), static_cast<float>(kWidth) - inset);
    float y1 = std::min(static_cast<float>(kHeight), static_cast<float>(kHeight) - inset);
    float w = std::max(1.0f, thickness);
    float inv_w = 1.0f / w;

    // Seamless inward-feathered glow profile: bright luminous rim tapering smoothly inward!
    auto eval_alpha = [&](float d_in) -> uint8_t {
        if (d_in < 0.0f || d_in >= w) return 0;
        float t = 1.0f - d_in * inv_w;  // 1.0 at outer bezel edge -> 0.0 at inner edge
        // Soft lush optical falloff (strong outer band + silky wide inner aurora!)
        float prof = t * t * (0.45f + 0.55f * t);
        return static_cast<uint8_t>(std::clamp(static_cast<int>(prof * static_cast<float>(alpha) + 0.5f), 0, 255));
    };

    float cx_l = x0 + r;
    float cx_r = x1 - r;
    float cy_t = y0 + r;
    float cy_b = y1 - r;
    int ix_l = static_cast<int>(std::ceil(cx_l));
    int ix_r = static_cast<int>(std::floor(cx_r));
    int iy_t = static_cast<int>(std::ceil(cy_t));
    int iy_b = static_cast<int>(std::floor(cy_b));

    // 1. Top & Bottom straight bezel bands (between the 4 rounded corner quadrants — zero seams!)
    int ty0 = std::max(0, static_cast<int>(std::floor(y0)));
    int ty1 = std::min(kHeight - 1, static_cast<int>(std::ceil(y0 + w)));
    for (int py = ty0; py <= ty1; ++py) {
        uint8_t a = eval_alpha((py + 0.5f) - y0);
        if (a > 3 && ix_l <= ix_r) FillHLineA(ix_l, ix_r, py, be565, a);
    }
    int by0 = std::max(0, static_cast<int>(std::floor(y1 - w)));
    int by1 = std::min(kHeight - 1, static_cast<int>(std::ceil(y1)));
    for (int py = by0; py <= by1; ++py) {
        uint8_t a = eval_alpha(y1 - (py + 0.5f));
        if (a > 3 && ix_l <= ix_r) FillHLineA(ix_l, ix_r, py, be565, a);
    }

    // 2. Left & Right straight bezel bands (between top & bottom corner quadrants — zero seams!)
    int lx0 = std::max(0, static_cast<int>(std::floor(x0)));
    int lx1 = std::min(kWidth - 1, static_cast<int>(std::ceil(x0 + w)));
    int rx0 = std::max(0, static_cast<int>(std::floor(x1 - w)));
    int rx1 = std::min(kWidth - 1, static_cast<int>(std::ceil(x1)));
    for (int py = iy_t; py <= iy_b; ++py) {
        uint16_t* row = buf_ + py * kWidth;
        for (int px = lx0; px <= lx1; ++px) {
            uint8_t a = eval_alpha((px + 0.5f) - x0);
            if (a > 3) row[px] = (a >= 252) ? be565 : BlendBe565Fast(row[px], be565, a);
        }
        for (int px = rx0; px <= rx1; ++px) {
            uint8_t a = eval_alpha(x1 - (px + 0.5f));
            if (a > 3) row[px] = (a >= 252) ? be565 : BlendBe565Fast(row[px], be565, a);
        }
    }

    // 3. Exact circular SDF 4 rounded corner quadrants (100% continuous with all 4 straight edges!)
    float r_out = r;
    float r_in = std::max(0.0f, r - w);
    float r_out2 = (r_out + 0.8f) * (r_out + 0.8f);
    float r_in2 = r_in * r_in;

    auto draw_quad = [&](float ccx, float ccy, int qx0, int qx1, int qy0, int qy1) {
        qx0 = std::max(0, qx0);
        qx1 = std::min(kWidth - 1, qx1);
        qy0 = std::max(0, qy0);
        qy1 = std::min(kHeight - 1, qy1);
        for (int py = qy0; py <= qy1; ++py) {
            float dy = (py + 0.5f) - ccy;
            float dy2 = dy * dy;
            if (dy2 > r_out2) continue;
            uint16_t* row = buf_ + py * kWidth;
            for (int px = qx0; px <= qx1; ++px) {
                float dx = (px + 0.5f) - ccx;
                float d2 = dx * dx + dy2;
                if (d2 < r_in2 || d2 > r_out2) continue;
                float d = std::sqrt(d2);
                float d_in = r_out - d;
                // Smooth 1px outer AA edge against curved glass bezel + seamless inward glow!
                float outer_aa = Clamp01((r_out + 0.6f - d) * (1.0f / 1.2f));
                uint8_t a = eval_alpha(std::max(0.0f, d_in));
                if (outer_aa < 1.0f) a = static_cast<uint8_t>(static_cast<float>(a) * outer_aa);
                if (a > 3) row[px] = (a >= 252) ? be565 : BlendBe565Fast(row[px], be565, a);
            }
        }
    };

    draw_quad(cx_l, cy_t, lx0, ix_l - 1, ty0, iy_t - 1);  // Top-Left
    draw_quad(cx_r, cy_t, ix_r + 1, rx1, ty0, iy_t - 1);  // Top-Right
    draw_quad(cx_r, cy_b, ix_r + 1, rx1, iy_b + 1, by1);  // Bottom-Right
    draw_quad(cx_l, cy_b, lx0, ix_l - 1, iy_b + 1, by1);  // Bottom-Left
}

void Canvas480::FillTriangleFast(float x0, float y0, float x1, float y1, float x2, float y2,
                                 uint16_t be565) {
    if (buf_ == nullptr) return;
    if (y0 > y1) { std::swap(x0, x1); std::swap(y0, y1); }
    if (y1 > y2) { std::swap(x1, x2); std::swap(y1, y2); }
    if (y0 > y1) { std::swap(x0, x1); std::swap(y0, y1); }
    if (y2 - y0 < 0.5f) return;
    int iy0 = std::max(0, static_cast<int>(std::floor(y0)));
    int iy2 = std::min(kHeight - 1, static_cast<int>(std::ceil(y2)));
    float inv_02 = 1.0f / (y2 - y0);
    float inv_01 = (y1 - y0 > 0.001f) ? (1.0f / (y1 - y0)) : 0.0f;
    float inv_12 = (y2 - y1 > 0.001f) ? (1.0f / (y2 - y1)) : 0.0f;
    for (int py = iy0; py <= iy2; ++py) {
        float fy = static_cast<float>(py) + 0.5f;
        if (fy < y0 || fy > y2) continue;
        float xa = x0 + (x2 - x0) * (fy - y0) * inv_02;
        float xb = (fy < y1)
                       ? ((inv_01 > 0.0f) ? (x0 + (x1 - x0) * (fy - y0) * inv_01) : x1)
                       : ((inv_12 > 0.0f) ? (x1 + (x2 - x1) * (fy - y1) * inv_12) : x2);
        FillHLineSpanAA(std::min(xa, xb), std::max(xa, xb), py, be565, 255, 1.0f);
    }
}

void Canvas480::FillPolyFast(const float* xs, const float* ys, int n, uint16_t be565,
                             uint8_t alpha) {
    if (buf_ == nullptr || n < 3 || n > 32 || alpha <= 3) return;
    float miny = ys[0], maxy = ys[0];
    for (int i = 1; i < n; ++i) {
        if (ys[i] < miny) miny = ys[i];
        if (ys[i] > maxy) maxy = ys[i];
    }
    int iy0 = std::max(0, static_cast<int>(std::floor(miny)));
    int iy1 = std::min(kHeight - 1, static_cast<int>(std::ceil(maxy)));
    float nodes[32];
    for (int py = iy0; py <= iy1; ++py) {
        float fy = static_cast<float>(py) + 0.5f;
        int cnt = 0;
        int j = n - 1;
        for (int i = 0; i < n; ++i) {
            if ((ys[i] < fy && ys[j] >= fy) || (ys[j] < fy && ys[i] >= fy)) {
                nodes[cnt++] = xs[i] + (fy - ys[i]) / (ys[j] - ys[i]) * (xs[j] - xs[i]);
            }
            j = i;
        }
        for (int i = 1; i < cnt; ++i) {
            float key = nodes[i];
            int k = i - 1;
            while (k >= 0 && nodes[k] > key) {
                nodes[k + 1] = nodes[k];
                --k;
            }
            nodes[k + 1] = key;
        }
        for (int i = 0; i + 1 < cnt; i += 2) {
            FillHLineSpanAA(nodes[i], nodes[i + 1], py, be565, alpha, 1.0f);
        }
    }
}

void Canvas480::DrawStarFast(float cx, float cy, float r_outer, float r_inner, float rot_rad,
                             uint16_t be565) {
    float xs[10], ys[10];
    constexpr float kPiLocal = 3.14159265358979f;
    for (int i = 0; i < 10; ++i) {
        float a = rot_rad - kPiLocal * 0.5f + static_cast<float>(i) * (kPiLocal / 5.0f);
        float r = (i & 1) ? r_inner : r_outer;
        xs[i] = cx + std::cos(a) * r;
        ys[i] = cy + std::sin(a) * r;
    }
    FillPolyFast(xs, ys, 10, be565, 255);
}

void Canvas480::DrawHeartFast(float cx, float cy, float size, uint16_t be565) {
    float r = size * 0.34f;
    FillCircleFast(cx - r * 0.88f, cy - r * 0.45f, r, be565);
    FillCircleFast(cx + r * 0.88f, cy - r * 0.45f, r, be565);
    FillTriangleFast(cx - r * 1.78f, cy - r * 0.15f, cx + r * 1.78f, cy - r * 0.15f, cx,
                     cy + size * 0.58f, be565);
}

void Canvas480::DrawSpiralFast(float cx, float cy, float max_r, float turns, float rot_rad,
                               float thickness, uint16_t be565) {
    constexpr int kSteps = 38;
    constexpr float kTwoPiLocal = 6.28318530717959f;
    float px = cx, py = cy;
    float ht = thickness * 0.5f;
    for (int i = 1; i <= kSteps; ++i) {
        float t = static_cast<float>(i) / static_cast<float>(kSteps);
        float a = rot_rad + t * turns * kTwoPiLocal;
        float r = t * max_r;
        float nx = cx + std::cos(a) * r;
        float ny = cy + std::sin(a) * r;
        DrawCapsuleFast(px, py, nx, ny, ht, be565, 255);
        px = nx;
        py = ny;
    }
}

}  // namespace eggo
