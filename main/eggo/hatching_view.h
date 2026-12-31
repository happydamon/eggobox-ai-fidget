#pragma once

#include "eggo/eggo_types.h"
#include "eggo/gfx.h"

#include <vector>

namespace eggo {

class HatchingView {
public:
    void Reset();

    // Returns true on the exact frame hatching finishes!
    bool Update(float dt, const ImuState& imu);
    void OnTouch(const TouchEvent& ev);
    void Render(Canvas480& fb);

    int SelectedPaletteIndex() const { return palette_idx_; }

private:
    struct Particle {
        float x, y, vx, vy, r, life, max_life;
        uint16_t col;
        bool is_star;
    };

    void TriggerShakeColor();
    void TriggerCrack();
    void SpawnBurst(float x, float y, int count, uint32_t hex_a, uint32_t hex_b,
                    float spd_min, float spd_max, bool stars);
    void DrawEggBody(Canvas480& fb, float cx, float cy, float rx, float ry,
                     uint32_t hi_hex, uint32_t mid_hex, uint32_t lo_hex,
                     int half_mode, uint8_t alpha) const;
    void DrawCracks(Canvas480& fb, float cx, float cy, float rx, float ry,
                    uint32_t accent_hex) const;

    float ex_ = 240.0f, ey_ = 226.0f;
    float vx_ = 0.0f, vy_ = 0.0f;
    float hop_y_ = 0.0f, hop_vy_ = 0.0f;
    float wobble_amp_ = 0.0f, wobble_phase_ = 0.0f;
    float ripple_t_ = 1.0f;
    Spring1D squash_x_;
    Spring1D squash_y_;
    float time_ = 0.0f;
    int palette_idx_ = 0;
    int shake_count_ = 0;
    int cracks_ = 0;
    bool bursting_ = false;
    float burst_timer_ = 0.0f;
    float shake_cd_ = 0.0f;
    float tap_cd_ = 0.0f;
    float hit_cd_ = 0.0f;
    std::vector<Particle> particles_;
};

}  // namespace eggo
