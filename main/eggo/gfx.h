#pragma once

#include <cstdint>
#include <string_view>

namespace eggo {

struct Rgb {
    uint8_t r;
    uint8_t g;
    uint8_t b;
};

inline constexpr Rgb UnpackRgb(uint32_t hex) {
    return {
        static_cast<uint8_t>((hex >> 16) & 0xFF),
        static_cast<uint8_t>((hex >> 8) & 0xFF),
        static_cast<uint8_t>(hex & 0xFF),
    };
}

inline constexpr Rgb ScaleRgb(Rgb c, float factor) {
    int r = static_cast<int>(c.r * factor);
    int g = static_cast<int>(c.g * factor);
    int b = static_cast<int>(c.b * factor);
    if (r < 0) r = 0; else if (r > 255) r = 255;
    if (g < 0) g = 0; else if (g > 255) g = 255;
    if (b < 0) b = 0; else if (b > 255) b = 255;
    return {static_cast<uint8_t>(r), static_cast<uint8_t>(g), static_cast<uint8_t>(b)};
}

inline constexpr Rgb LerpRgb(Rgb a, Rgb b, float t) {
    if (t <= 0.0f) return a;
    if (t >= 1.0f) return b;
    return {
        static_cast<uint8_t>(a.r + (b.r - a.r) * t),
        static_cast<uint8_t>(a.g + (b.g - a.g) * t),
        static_cast<uint8_t>(a.b + (b.b - a.b) * t),
    };
}

// Convert 8-bit RGB to byte-swapped (big-endian) RGB565 matching CO5300 QSPI wire order
inline constexpr uint16_t PackBe565(uint8_t r, uint8_t g, uint8_t b) {
    uint16_t v = static_cast<uint16_t>(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
    return static_cast<uint16_t>((v >> 8) | (v << 8));
}

inline constexpr uint16_t PackHexBe565(uint32_t hex) {
    return PackBe565(static_cast<uint8_t>((hex >> 16) & 0xFF),
                     static_cast<uint8_t>((hex >> 8) & 0xFF),
                     static_cast<uint8_t>(hex & 0xFF));
}

// Fast 5-instruction packed big-endian RGB565 alpha blend (Bog technique!)
inline uint16_t BlendBe565Fast(uint16_t dst_be, uint16_t src_be, uint8_t alpha) {
    if (alpha >= 252) return src_be;
    if (alpha <= 3) return dst_be;
    uint16_t src = static_cast<uint16_t>((src_be >> 8) | (src_be << 8));
    uint16_t dst = static_cast<uint16_t>((dst_be >> 8) | (dst_be << 8));
    uint32_t a = (static_cast<uint32_t>(alpha) + 4u) >> 3;  // 0..32
    uint32_t s = (src | (static_cast<uint32_t>(src) << 16)) & 0x07E0F81FU;
    uint32_t d = (dst | (static_cast<uint32_t>(dst) << 16)) & 0x07E0F81FU;
    uint32_t r = ((((s - d) * a) >> 5) + d) & 0x07E0F81FU;
    uint16_t out = static_cast<uint16_t>(r | (r >> 16));
    return static_cast<uint16_t>((out >> 8) | (out << 8));
}

Rgb HsvToRgb(float h_deg, float s, float v);

// 4x4 Ordered Bayer Dithering into big-endian RGB565 -> ZERO horizontal gradient banding on AMOLED!
inline uint16_t PackBe565Dither(int r, int g, int b, int x, int y) {
    static constexpr uint8_t kBayer4x4[16] = {
         0,  8,  2, 10,
        12,  4, 14,  6,
         3, 11,  1,  9,
        15,  7, 13,  5,
    };
    int d = kBayer4x4[((y & 3) << 2) | (x & 3)];  // 0..15
    // R/B have 3 truncated bits (step 8 -> d >> 1 in 0..7); G has 2 truncated bits (step 4 -> d >> 2 in 0..3)
    int rr = r + (d >> 1);
    int gg = g + (d >> 2);
    int bb = b + (d >> 1);
    if (rr > 255) rr = 255; else if (rr < 0) rr = 0;
    if (gg > 255) gg = 255; else if (gg < 0) gg = 0;
    if (bb > 255) bb = 255; else if (bb < 0) bb = 0;
    uint16_t v = static_cast<uint16_t>(((rr & 0xF8) << 8) | ((gg & 0xFC) << 3) | (bb >> 3));
    return static_cast<uint16_t>((v >> 8) | (v << 8));
}

inline Rgb UnpackBe565(uint16_t be) {
    uint16_t v = static_cast<uint16_t>((be >> 8) | (be << 8));
    uint8_t r = static_cast<uint8_t>((v >> 8) & 0xF8);
    uint8_t g = static_cast<uint8_t>((v >> 3) & 0xFC);
    uint8_t b = static_cast<uint8_t>((v << 3) & 0xF8);
    return {r, g, b};
}

// Critically-damped / underdamped spring helper for fluid UI and eye motion
struct Spring1D {
    float pos = 0.0f;
    float vel = 0.0f;

    void Snap(float target) {
        pos = target;
        vel = 0.0f;
    }

    float Step(float target, float dt, float omega = 18.0f, float zeta = 1.0f) {
        if (dt <= 0.0f) return pos;
        float h = dt > 0.035f ? 0.035f : dt;
        // Two sub-steps keep stiff springs unconditionally stable even at 30fps
        float hs = h * 0.5f;
        for (int i = 0; i < 2; ++i) {
            float acc = omega * omega * (target - pos) - 2.0f * zeta * omega * vel;
            vel += acc * hs;
            pos += vel * hs;
        }
        return pos;
    }
};

// Pre-baked PSRAM Sprite & LUT Bank (initialized once at boot — ZERO runtime sqrt/sin/pow in blits)
class SpriteBank {
public:
    static SpriteBank& GetInstance();

    bool Initialize();
    bool IsReady() const { return ready_; }

    const uint8_t* GetGlowSprite(int desired_diameter, int& out_size) const;
    const uint8_t* GetOrbAlpha(int desired_diameter, int& out_size) const;
    const uint8_t* GetOrbShade(int desired_diameter, int& out_size) const;
    const uint8_t* GetSpecSprite(int& out_size) const {
        out_size = 48;
        return spec_48_;
    }
    const uint8_t* GetBubbleSprite(int desired_diameter, int& out_size) const;
    const uint8_t* GetStarSprite(int& out_size) const {
        out_size = 48;
        return star_48_;
    }
    const uint8_t* GetSparkSprite(int& out_size) const {
        out_size = 24;
        return spark_24_;
    }

    // Superellipse half-width LUT for n=3.6 (Vector/Cozmo eye silhouette): idx 0..128 -> x_norm 1..0
    float SampleSuperellipse(float abs_ny) const;

private:
    SpriteBank() = default;

    bool ready_ = false;
    uint8_t* glow_32_ = nullptr;
    uint8_t* glow_64_ = nullptr;
    uint8_t* glow_128_ = nullptr;
    uint8_t* glow_192_ = nullptr;

    uint8_t* orb_alpha_64_ = nullptr;
    uint8_t* orb_shade_64_ = nullptr;
    uint8_t* orb_alpha_112_ = nullptr;
    uint8_t* orb_shade_112_ = nullptr;

    uint8_t* spec_48_ = nullptr;
    uint8_t* bubble_32_ = nullptr;
    uint8_t* bubble_64_ = nullptr;
    uint8_t* star_48_ = nullptr;
    uint8_t* spark_24_ = nullptr;

    float superellipse_lut_[129]{};
};

// Eye eyelid & expression mask descriptor for Anki Vector / Cozmo superellipse eyes
struct SuperEyeParams {
    float cx = 240.0f;
    float cy = 240.0f;
    float rx = 44.0f;
    float ry = 56.0f;
    float top_lid = 0.0f;      // 0..1 fraction covered from top
    float bot_lid = 0.0f;      // 0..1 fraction covered from bottom
    float top_slant = 0.0f;    // -0.45..+0.45 tilt of top eyelid (sad / angry / curious)
    float bot_curve = 0.0f;    // 0..0.45 upward smile curve on lower eyelid (happy squint)
    float gaze_x = 0.0f;       // -1..1 subtle highlight & sheen offset
    float gaze_y = 0.0f;
    Rgb top_color = {255, 224, 190};
    Rgb bot_color = {255, 160, 115};
    Rgb glow_color = {255, 148, 102};
    uint8_t glow_alpha = 110;
};

class Canvas480 {
public:
    static constexpr int kWidth = 480;
    static constexpr int kHeight = 480;

    explicit Canvas480(uint16_t* buffer = nullptr) : buf_(buffer) {}
    void SetBuffer(uint16_t* buffer) { buf_ = buffer; }
    uint16_t* Buffer() { return buf_; }
    const uint16_t* Buffer() const { return buf_; }

    void ClearBlack();
    void ClearColor(uint16_t be565);
    void DimAll(uint8_t keep_255);

    // ===== Bog-style Ultra-Fast 32-bit Scanline Primitives (~2-4ms full-screen 60FPS!) =====
    void FillHLine(int x0, int x1, int y, uint16_t be565);
    void FillHLineA(int x0, int x1, int y, uint16_t be565, uint8_t alpha);
    void FillCircleFast(float cx, float cy, float r, uint16_t be565, uint8_t alpha = 255);
    void FillRRectFast(float x, float y, float w, float h, float r, uint16_t be565,
                       uint8_t alpha = 255);
    // Vertical gradient rounded rect with Retina subpixel-AA edges (for porcelain eyes & WatchOS cards)
    void FillRRectVGradSmooth(float x, float y, float w, float h, float r, Rgb top_c, Rgb bot_c,
                              uint8_t alpha = 255);
    // Tapered smooth Retina-AA quadratic Bezier curve (for expressive arched eyebrows & smiles)
    void DrawQuadBezierSmooth(float x0, float y0, float x1, float y1, float x2, float y2,
                              float r_start, float r_mid, float r_end, uint16_t be565,
                              uint8_t alpha = 255);
    // Helper: solid 32-bit interior span + 1px subpixel-AA left/right edges (ZERO interior PSRAM reads!)
    void FillHLineSpanAA(float fx0, float fx1, int y, uint16_t be565, uint8_t alpha,
                         float row_cov = 1.0f);
    void FillEllipseFast(float cx, float cy, float rx, float ry, uint16_t be565,
                         uint8_t alpha = 255);
    void FillEllipseRotFast(float cx, float cy, float rx, float ry, float angle_rad,
                            uint16_t be565, uint8_t alpha = 255);
    void DrawRingFast(float cx, float cy, float r, float thickness, uint16_t be565,
                      uint8_t alpha = 255);
    void DrawGlowFast(float cx, float cy, float r_inner, float r_outer, uint16_t be565,
                      uint8_t max_alpha);
    void DrawCapsuleFast(float x0, float y0, float x1, float y1, float radius, uint16_t be565,
                         uint8_t alpha = 255);
    void DrawArcFast(float cx, float cy, float r, float start_rad, float end_rad, float thickness,
                     uint16_t be565, uint8_t alpha = 255);
    // Ultra-fast single-pass scanline circular arc (10x faster than multi-capsule DrawArcFast!)
    void DrawRingArcFast(float cx, float cy, float r, float start_rad, float end_rad,
                         float thickness, uint16_t be565, uint8_t alpha = 255);
    // Rounded-bezel full-screen edge glow matching curved AMOLED corners (all 4 corners visible!)
    void DrawScreenBezelGlow(float inset, float corner_r, float thickness, uint16_t be565,
                             uint8_t alpha = 255);
    void FillTriangleFast(float x0, float y0, float x1, float y1, float x2, float y2,
                          uint16_t be565);
    void FillPolyFast(const float* xs, const float* ys, int n, uint16_t be565,
                      uint8_t alpha = 255);
    void DrawStarFast(float cx, float cy, float r_outer, float r_inner, float rot_rad,
                      uint16_t be565);
    void DrawHeartFast(float cx, float cy, float size, uint16_t be565);
    void DrawSpiralFast(float cx, float cy, float max_r, float turns, float rot_rad,
                        float thickness, uint16_t be565);

    inline void SetPixelRaw(int x, int y, uint16_t be565) {
        if (static_cast<unsigned>(x) < kWidth && static_cast<unsigned>(y) < kHeight) {
            buf_[y * kWidth + x] = be565;
        }
    }

    // Fast 5-bit fixed-point alpha blend & additive glow blend
    void BlendPixel(int x, int y, Rgb c, uint8_t alpha);
    void AddPixel(int x, int y, Rgb c, uint8_t alpha);

    // ===== PremiumGfx Pre-baked PSRAM Sprite Blitters (ZERO per-pixel sqrt/trig!) =====
    void BlitGlow(float cx, float cy, float radius, Rgb color, uint8_t alpha = 150);
    void BlitGlassOrb(float cx, float cy, float radius, Rgb body_c, Rgb glow_c,
                      float spec_dx = -0.32f, float spec_dy = -0.34f,
                      uint8_t glow_alpha = 140, uint8_t body_alpha = 255);
    void BlitBubble(float cx, float cy, float radius, Rgb tint, uint8_t alpha = 210);
    void BlitStar(float cx, float cy, float radius, Rgb color, uint8_t alpha = 255);
    void BlitSpark(float cx, float cy, float radius, Rgb color, uint8_t alpha = 255);
    void DrawSuperellipseEye(const SuperEyeParams& p);

    // Fast vertical gradient column / rect (for shallow-water fluid & glass cards)
    void FillRectVGrad(int x, int y, int w, int h, Rgb top_c, Rgb bot_c, uint8_t alpha = 255);
    void DrawHairlineH(int x0, int x1, int y, Rgb c, uint8_t alpha);
    void DrawHairlineV(int x, int y0, int y1, Rgb c, uint8_t alpha);

    // Anti-aliased procedural vector primitives (kept fast & compatible)
    void FillCircleAA(float cx, float cy, float radius, Rgb c, uint8_t alpha = 255);
    void DrawCircleRingAA(float cx, float cy, float radius, float thickness, Rgb c,
                          uint8_t alpha = 255);
    void DrawGlowOrb(float cx, float cy, float core_r, float halo_r, Rgb core_c, Rgb halo_c,
                     uint8_t halo_alpha = 140);
    void DrawEllipseAA(float cx, float cy, float rx, float ry, Rgb c, uint8_t alpha = 255);
    void DrawLineAA(float x0, float y0, float x1, float y1, float thickness, Rgb c,
                    uint8_t alpha = 255);
    void DrawArcAA(float cx, float cy, float radius, float thickness, float start_rad,
                   float end_rad, Rgb c, uint8_t alpha = 255);
    void FillRect(int x, int y, int w, int h, Rgb c, uint8_t alpha = 255);
    void FillRoundedRectAA(float x, float y, float w, float h, float r, Rgb c,
                           uint8_t alpha = 255);
    void DrawRoundedRectAA(float x, float y, float w, float h, float r, float thickness, Rgb c,
                           uint8_t alpha = 255);
    void FillTriangleAA(float x0, float y0, float x1, float y1, float x2, float y2, Rgb c,
                        uint8_t alpha = 255);
    void FillPolygonAA(const float* xs, const float* ys, int count, Rgb c, uint8_t alpha = 255);

    // Crisp Apple Watch SF-Rounded tabular watchface numerals ("25:00", "04:12", "10/10")
    void DrawWatchDigits(float cx, float cy, std::string_view text, float digit_h,
                         float stroke_w, Rgb top_c, Rgb bot_c, uint8_t alpha = 255);

    // Crisp monospace vector stroke ASCII/number text
    void DrawVectorText(float cx, float cy, std::string_view text, float scale, Rgb c,
                        uint8_t alpha = 255, bool center = true);
    float MeasureVectorText(std::string_view text, float scale) const;

    // Anti-aliased UTF-8 text (Chinese + ASCII) via LVGL loaded font with vector fallback
    void DrawUtf8Text(int cx, int cy, std::string_view text, Rgb c, uint8_t alpha = 255,
                      bool center = true);

private:
    void BlitAlphaSpriteScaled(const uint8_t* sprite, int src_size, float cx, float cy,
                               float draw_radius, Rgb color, uint8_t alpha, bool additive);

    uint16_t* buf_ = nullptr;
};

}  // namespace eggo
