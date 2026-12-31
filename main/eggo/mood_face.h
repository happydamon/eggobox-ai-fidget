#pragma once

#include "eggo/eggo_types.h"
#include "eggo/gfx.h"

#include <vector>

namespace eggo {

class MoodFaceView {
public:
    void SetMood(MoodType mood, uint32_t duration_ms = 0);
    MoodType GetMood() const { return current_mood_; }

    void Update(float dt, const ImuState& imu, float mic_rms, bool is_listening, bool is_speaking);
    void OnTouch(const TouchEvent& ev);
    void Render(Canvas480& fb, uint32_t primary_rgb, uint32_t secondary_rgb,
                bool is_listening, bool is_speaking, bool is_silent_mode,
                int battery_level, bool charging);

private:
    struct Spark {
        float x, y, vx, vy, r, life, max_life;
        uint16_t col;
    };

    void ApplyImpulse(float sx, float sy, bool spawn_sparkles, uint32_t accent_hex);
    void DrawBogEye(Canvas480& fb, float cx, float cy, float open, float scale,
                    float px_off, float py_off, float brow_y, float brow_ang,
                    bool is_right, uint16_t accent_be, bool star_mode);
    void DrawBogMouth(Canvas480& fb, float cx, float cy, uint16_t accent_be, bool is_speaking);

    MoodType base_mood_ = MoodType::NEUTRAL;
    MoodType current_mood_ = MoodType::NEUTRAL;
    float mood_override_s_ = 0.0f;

    float time_ = 0.0f;
    float blink_countdown_ = 2.6f;
    float blink_phase_ = 0.0f;
    bool blink_active_ = false;
    bool blink_double_ = false;

    float saccade_timer_ = 1.4f;
    float look_tx_ = 0.0f;
    float look_ty_ = 0.0f;
    float idle_yawn_timer_ = 24.0f;
    bool star_eyes_active_ = false;
    int eye_poke_count_ = 0;
    float eye_poke_window_ = 0.0f;
    int tap_mood_cursor_ = 0;
    uint32_t last_accent_rgb_ = 0xFFB088;

    // Bog-style bouncy springs for expressive living motion
    Spring1D head_x_;
    Spring1D head_y_;
    Spring1D pupil_x_;
    Spring1D pupil_y_;
    Spring1D eye_open_l_;
    Spring1D eye_open_r_;
    Spring1D eye_scale_;
    Spring1D brow_y_l_;
    Spring1D brow_y_r_;
    Spring1D brow_ang_l_;
    Spring1D brow_ang_r_;
    Spring1D mouth_curve_;
    Spring1D mouth_open_;
    Spring1D mouth_width_;
    Spring1D mouth_skew_;
    Spring1D squash_x_;
    Spring1D squash_y_;
    bool springs_inited_ = false;

    // Touch gaze tracking
    float touch_gaze_x_ = 0.0f;
    float touch_gaze_y_ = 0.0f;
    float touch_gaze_timer_ = 0.0f;

    float voice_energy_ = 0.0f;
    float border_pulse_ = 0.0f;
    std::vector<Spark> sparks_;
};

}  // namespace eggo
