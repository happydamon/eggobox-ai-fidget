#include "eggo/mood_face.h"

#include "eggo/audio_sfx.h"

#include <esp_random.h>
#include <algorithm>
#include <cmath>

namespace eggo {

namespace {
constexpr float kPi = 3.14159265358979f;
constexpr float kTwoPi = 6.28318530717959f;
inline float Rand01() { return static_cast<float>(esp_random() & 0xFFFFu) / 65535.0f; }
inline float RandRange(float lo, float hi) { return lo + (hi - lo) * Rand01(); }
}  // namespace

void MoodFaceView::SetMood(MoodType mood, uint32_t duration_ms) {
    current_mood_ = mood;
    if (mood != MoodType::HAPPY) star_eyes_active_ = false;
    if (duration_ms > 0) {
        mood_override_s_ = static_cast<float>(duration_ms) / 1000.0f;
    } else {
        base_mood_ = mood;
        mood_override_s_ = 0.0f;
    }
}

void MoodFaceView::ApplyImpulse(float sx, float sy, bool spawn_sparkles, uint32_t accent_hex) {
    squash_x_.Snap(sx);
    squash_y_.Snap(sy);
    if (spawn_sparkles) {
        uint16_t acc_be = PackHexBe565(accent_hex);
        uint16_t wht_be = PackHexBe565(0xFFFFFF);
        for (int i = 0; i < 12 && sparks_.size() < 24; ++i) {
            float a = RandRange(0.0f, kTwoPi);
            float spd = RandRange(85.0f, 210.0f);
            float ml = RandRange(0.26f, 0.56f);
            sparks_.push_back({240.0f + std::cos(a) * 76.0f, 240.0f + std::sin(a) * 64.0f,
                               std::cos(a) * spd, std::sin(a) * spd, RandRange(3.2f, 6.5f), ml, ml,
                               (i & 1) ? wht_be : acc_be});
        }
    }
}

void MoodFaceView::Update(float dt, const ImuState& imu, float mic_rms, bool is_listening,
                          bool is_speaking) {
    dt = std::clamp(dt, 0.004f, 0.040f);
    time_ += dt;

    if (!springs_inited_) {
        head_x_.Snap(0.0f);
        head_y_.Snap(0.0f);
        pupil_x_.Snap(0.0f);
        pupil_y_.Snap(0.0f);
        eye_open_l_.Snap(1.0f);
        eye_open_r_.Snap(1.0f);
        eye_scale_.Snap(1.0f);
        brow_y_l_.Snap(-106.0f);
        brow_y_r_.Snap(-106.0f);
        brow_ang_l_.Snap(0.0f);
        brow_ang_r_.Snap(0.0f);
        mouth_curve_.Snap(0.45f);
        mouth_open_.Snap(0.0f);
        mouth_width_.Snap(0.86f);
        mouth_skew_.Snap(0.0f);
        squash_x_.Snap(1.0f);
        squash_y_.Snap(1.0f);
        springs_inited_ = true;
    }

    if (mood_override_s_ > 0.0f) {
        mood_override_s_ -= dt;
        if (mood_override_s_ <= 0.0f) {
            current_mood_ = base_mood_;
            star_eyes_active_ = false;
        }
    }
    if (eye_poke_window_ > 0.0f) {
        eye_poke_window_ -= dt;
        if (eye_poke_window_ <= 0.0f) eye_poke_count_ = 0;
    }

    // Continuous shake triggers dizzy spiral eyes + squash bounce
    if (imu.is_shaking && imu.shake_duration_s > 0.36f &&
        current_mood_ != MoodType::COVERED_SLEEP) {
        if (current_mood_ != MoodType::DIZZY) {
            ApplyImpulse(1.14f, 0.88f, true, last_accent_rgb_);
        }
        SetMood(MoodType::DIZZY, 2200);
    }

    // Natural two-stage Bog blink scheduler (occasional cute double-blink!)
    if (!blink_active_) {
        blink_countdown_ -= dt;
        if (blink_countdown_ <= 0.0f && current_mood_ != MoodType::DIZZY &&
            current_mood_ != MoodType::COVERED_SLEEP) {
            blink_active_ = true;
            blink_phase_ = 0.0f;
            bool is_sleepy = (current_mood_ == MoodType::SLEEPY);
            blink_double_ = (!is_sleepy && Rand01() < 0.20f);
            blink_countdown_ = is_sleepy ? RandRange(3.8f, 6.8f) : RandRange(2.2f, 4.8f);
        }
    } else {
        float dur = (current_mood_ == MoodType::SLEEPY) ? 0.24f : 0.12f;
        blink_phase_ += dt / dur;
        if (blink_phase_ >= 1.0f) {
            if (blink_double_) {
                blink_double_ = false;
                blink_phase_ = -0.32f;
            } else {
                blink_active_ = false;
                blink_phase_ = 0.0f;
            }
        }
    }

    if (current_mood_ == MoodType::NEUTRAL && !is_listening && !is_speaking) {
        idle_yawn_timer_ -= dt;
        if (idle_yawn_timer_ <= 0.0f) {
            idle_yawn_timer_ = RandRange(14.0f, 26.0f);
            static constexpr MoodType kIdleFlavors[6] = {
                MoodType::YAWNING, MoodType::WINK, MoodType::CURIOUS,
                MoodType::PROUD,   MoodType::SHY,  MoodType::THINKING,
            };
            SetMood(kIdleFlavors[esp_random() % 6], 2400);
        }
    }

    // Pupil saccades + touch tracking
    if (touch_gaze_timer_ > 0.0f) {
        touch_gaze_timer_ = std::max(0.0f, touch_gaze_timer_ - dt);
        look_tx_ = touch_gaze_x_ * 17.0f;
        look_ty_ = touch_gaze_y_ * 14.0f;
    } else {
        saccade_timer_ -= dt;
        if (saccade_timer_ <= 0.0f) {
            saccade_timer_ = RandRange(1.0f, 2.5f);
            if (Rand01() < 0.35f) {
                look_tx_ = 0.0f;
                look_ty_ = 0.0f;
            } else {
                look_tx_ = RandRange(-15.0f, 15.0f);
                look_ty_ = RandRange(-11.0f, 11.0f);
            }
        }
    }

    // Responsive IMU head tilt shift (direct, crisp, zero sluggishness!)
    float htx = std::clamp(imu.gravity_x * 42.0f + imu.linear_ax * 14.0f, -48.0f, 48.0f);
    float hty = std::clamp(imu.gravity_y * 36.0f + imu.linear_ay * 14.0f, -44.0f, 44.0f);
    if (current_mood_ == MoodType::DIZZY) {
        htx += std::cos(time_ * 11.0f) * 14.0f;
        hty += std::sin(time_ * 9.5f) * 10.0f;
    }

    // Voice & audio envelope for Xiaozhi talking lip-sync + flowing edge glow
    float target_voice = 0.0f;
    if (is_speaking) {
        target_voice = 0.32f + 0.65f * std::fabs(std::sin(time_ * 13.5f) * std::cos(time_ * 5.7f));
    } else if (is_listening) {
        target_voice = std::clamp(mic_rms * 5.8f, 0.08f, 1.0f);
    }
    voice_energy_ += (target_voice - voice_energy_) * std::min(1.0f, dt * 18.0f);

    float target_border = (is_listening || is_speaking) ? 1.0f : 0.0f;
    border_pulse_ += (target_border - border_pulse_) * std::min(1.0f, dt * 9.0f);

    // Target expression presets (harmonious larger face & bold high-clearance arched brows)
    float t_ol = 1.0f, t_or = 1.0f, t_sc = 1.0f;
    float t_byl = -106.0f, t_byr = -106.0f, t_bal = 0.0f, t_bar = 0.0f;
    float t_mc = 0.48f, t_mo = 0.0f, t_mw = 0.90f, t_ms = 0.0f;

    switch (current_mood_) {
        case MoodType::HAPPY:
            t_ol = 0.86f; t_or = 0.86f; t_sc = 1.04f;
            t_byl = -114.0f; t_byr = -114.0f; t_bal = -0.10f; t_bar = -0.10f;
            t_mc = 1.00f; t_mo = star_eyes_active_ ? 0.68f : 0.42f; t_mw = 1.12f;
            break;
        case MoodType::LOVING:
            t_ol = 1.04f; t_or = 1.04f; t_sc = 1.06f;
            t_byl = -116.0f; t_byr = -116.0f; t_bal = -0.12f; t_bar = -0.12f;
            t_mc = 0.92f; t_mo = 0.25f; t_mw = 1.02f;
            break;
        case MoodType::EXCITED:
            t_ol = 1.08f; t_or = 1.08f; t_sc = 1.08f;
            t_byl = -120.0f; t_byr = -120.0f; t_bal = -0.14f; t_bar = -0.14f;
            t_mc = 1.00f; t_mo = 0.72f; t_mw = 1.18f;
            break;
        case MoodType::SURPRISED:
            t_ol = 1.16f; t_or = 1.16f; t_sc = 1.08f;
            t_byl = -124.0f; t_byr = -124.0f; t_bal = -0.10f; t_bar = -0.10f;
            t_mc = -0.10f; t_mo = 0.72f; t_mw = 0.56f;
            break;
        case MoodType::ANGRY:
            t_ol = 0.82f; t_or = 0.82f; t_sc = 1.02f;
            t_byl = -92.0f; t_byr = -92.0f; t_bal = 0.36f; t_bar = 0.36f;
            t_mc = -0.78f; t_mo = 0.22f; t_mw = 0.94f;
            break;
        case MoodType::CURIOUS:
            t_ol = 1.10f; t_or = 0.86f; t_sc = 1.03f;
            t_byl = -118.0f; t_byr = -96.0f; t_bal = -0.16f; t_bar = 0.18f;
            t_mc = 0.15f; t_mo = 0.24f; t_mw = 0.58f; t_ms = 0.25f;
            break;
        case MoodType::CONFUSED:
            t_ol = 1.12f; t_or = 0.76f; t_sc = 1.00f;
            t_byl = -118.0f; t_byr = -92.0f; t_bal = -0.18f; t_bar = 0.24f;
            t_mc = -0.22f; t_mo = 0.0f; t_mw = 0.76f; t_ms = 0.55f;
            break;
        case MoodType::SAD:
            t_ol = 0.78f; t_or = 0.78f; t_sc = 0.96f;
            t_byl = -96.0f; t_byr = -96.0f; t_bal = -0.30f; t_bar = -0.30f;
            t_mc = -0.80f; t_mo = 0.10f; t_mw = 0.78f;
            break;
        case MoodType::CRYING:
            t_ol = 0.54f; t_or = 0.54f; t_sc = 0.94f;
            t_byl = -94.0f; t_byr = -94.0f; t_bal = -0.34f; t_bar = -0.34f;
            t_mc = -0.88f; t_mo = 0.52f; t_mw = 0.88f;
            break;
        case MoodType::SHY:
            t_ol = 0.88f; t_or = 0.88f; t_sc = 0.98f;
            t_byl = -108.0f; t_byr = -108.0f; t_bal = -0.14f; t_bar = -0.14f;
            t_mc = 0.44f; t_mo = 0.0f; t_mw = 0.62f; t_ms = 0.22f;
            break;
        case MoodType::WINK:
            t_ol = 1.06f; t_or = 0.12f; t_sc = 1.03f;
            t_byl = -116.0f; t_byr = -100.0f; t_bal = -0.12f; t_bar = 0.08f;
            t_mc = 0.86f; t_mo = 0.34f; t_mw = 0.92f; t_ms = -0.22f;
            break;
        case MoodType::COOL:
            t_ol = 0.88f; t_or = 0.88f; t_sc = 1.02f;
            t_byl = -116.0f; t_byr = -106.0f; t_bal = -0.10f; t_bar = 0.10f;
            t_mc = 0.58f; t_mo = 0.0f; t_mw = 0.88f; t_ms = -0.45f;
            break;
        case MoodType::PROUD:
            t_ol = 0.64f; t_or = 0.64f; t_sc = 1.04f;
            t_byl = -114.0f; t_byr = -114.0f; t_bal = -0.12f; t_bar = -0.12f;
            t_mc = 0.82f; t_mo = 0.0f; t_mw = 0.96f; t_ms = -0.20f;
            break;
        case MoodType::SLEEPY:
            t_ol = 0.34f; t_or = 0.34f; t_sc = 0.95f;
            t_byl = -98.0f; t_byr = -98.0f; t_bal = -0.08f; t_bar = -0.08f;
            t_mc = -0.05f; t_mo = 0.10f; t_mw = 0.58f;
            break;
        case MoodType::YAWNING:
            t_ol = 0.44f; t_or = 0.44f; t_sc = 0.96f;
            t_byl = -112.0f; t_byr = -112.0f; t_bal = -0.14f; t_bar = -0.14f;
            t_mc = -0.15f; t_mo = 0.78f; t_mw = 0.55f;
            break;
        case MoodType::THINKING:
            t_ol = 0.94f; t_or = 0.78f; t_sc = 1.00f;
            t_byl = -112.0f; t_byr = -96.0f; t_bal = -0.14f; t_bar = 0.16f;
            t_mc = 0.05f; t_mo = 0.0f; t_mw = 0.66f; t_ms = 0.48f;
            break;
        case MoodType::DIZZY:
            t_ol = 1.04f; t_or = 1.04f; t_sc = 1.03f;
            t_byl = -110.0f; t_byr = -102.0f; t_bal = -0.14f; t_bar = 0.16f;
            t_mc = -0.20f; t_mo = 0.46f; t_mw = 0.54f; t_ms = 0.15f;
            break;
        case MoodType::COVERED_SLEEP:
            t_ol = 0.14f; t_or = 0.14f;
            t_mc = 0.30f; t_mo = 0.0f; t_mw = 0.62f;
            break;
        case MoodType::NEUTRAL:
        default:
            if (is_listening) {
                t_ol = 1.05f; t_or = 1.05f; t_sc = 1.03f;
                t_byl = -112.0f; t_byr = -112.0f; t_bal = -0.08f; t_bar = -0.08f;
                t_mc = 0.52f; t_mo = 0.05f;
            }
            break;
    }

    // Real-time lip-sync when Xiaozhi speaks!
    if (is_speaking) {
        t_mo = std::max(t_mo, 0.18f + voice_energy_ * 0.62f);
        t_mc = std::max(t_mc, 0.55f);
        t_mw = 0.85f + voice_energy_ * 0.22f;
    }

    // Step all bouncy springs (Bog's lively omega & zeta tuning!)
    head_x_.Step(htx, dt, 11.5f, 0.78f);
    head_y_.Step(hty, dt, 11.5f, 0.78f);
    pupil_x_.Step(look_tx_ + imu.gravity_x * 9.0f, dt, 24.0f, 0.78f);
    pupil_y_.Step(look_ty_ + imu.gravity_y * 7.0f, dt, 24.0f, 0.78f);
    eye_open_l_.Step(t_ol, dt, 24.0f, 0.64f);
    eye_open_r_.Step(t_or, dt, 24.0f, 0.64f);
    eye_scale_.Step(t_sc, dt, 16.0f, 0.72f);
    brow_y_l_.Step(t_byl, dt, 16.0f, 0.72f);
    brow_y_r_.Step(t_byr, dt, 16.0f, 0.72f);
    brow_ang_l_.Step(t_bal, dt, 16.0f, 0.72f);
    brow_ang_r_.Step(t_bar, dt, 16.0f, 0.72f);
    mouth_curve_.Step(t_mc, dt, 16.0f, 0.72f);
    mouth_open_.Step(t_mo, dt, 24.0f, 0.72f);
    mouth_width_.Step(t_mw, dt, 16.0f, 0.72f);
    mouth_skew_.Step(t_ms, dt, 16.0f, 0.72f);
    squash_x_.Step(1.0f, dt, 22.0f, 0.48f);
    squash_y_.Step(1.0f, dt, 22.0f, 0.48f);

    for (auto& s : sparks_) {
        s.x += s.vx * dt;
        s.y += s.vy * dt;
        s.vx *= 0.94f;
        s.vy *= 0.94f;
        s.life -= dt;
    }
    sparks_.erase(std::remove_if(sparks_.begin(), sparks_.end(),
                                 [](const Spark& s) { return s.life <= 0.0f; }),
                  sparks_.end());
}

void MoodFaceView::OnTouch(const TouchEvent& ev) {
    if (ev.type == TouchType::DOWN || ev.type == TouchType::MOVE) {
        touch_gaze_x_ = std::clamp((static_cast<float>(ev.x) - 240.0f) / 180.0f, -1.0f, 1.0f);
        touch_gaze_y_ = std::clamp((static_cast<float>(ev.y) - 240.0f) / 180.0f, -1.0f, 1.0f);
        touch_gaze_timer_ = 2.4f;
    }
    if (ev.type == TouchType::TAP) {
        float lx = 146.0f + head_x_.pos, ly = 224.0f + head_y_.pos;
        float rx = 334.0f + head_x_.pos, ry = 224.0f + head_y_.pos;
        float mx = 240.0f + head_x_.pos, my = 358.0f + head_y_.pos;
        float dl = std::hypot(ev.x - lx, ev.y - ly);
        float dr = std::hypot(ev.x - rx, ev.y - ry);
        float dm = std::hypot(ev.x - mx, ev.y - my);

        if (dl < 68.0f || dr < 68.0f) {
            eye_poke_count_++;
            eye_poke_window_ = 4.2f;
            if (eye_poke_count_ >= 4) {
                SetMood(MoodType::CRYING, 2600);
                ApplyImpulse(1.12f, 0.89f, false, last_accent_rgb_);
                AudioSfxService::GetInstance().Play(SfxType::WOOD_CLACK);
                eye_poke_count_ = 0;
            } else if (eye_poke_count_ == 3) {
                SetMood(MoodType::ANGRY, 2400);
                ApplyImpulse(1.14f, 0.87f, false, 0xFF4D6D);
                AudioSfxService::GetInstance().Play(SfxType::WOOD_CLACK, 2);
            } else if (eye_poke_count_ == 2) {
                SetMood(MoodType::SHY, 2200);
                ApplyImpulse(0.95f, 1.06f, false, 0xFF7B9C);
                AudioSfxService::GetInstance().Play(SfxType::BUBBLE_POP);
            } else {
                SetMood(MoodType::WINK, 2000);
                if (dl < dr) eye_open_l_.Snap(0.10f);
                else eye_open_r_.Snap(0.10f);
                ApplyImpulse(1.06f, 0.94f, true, last_accent_rgb_);
                AudioSfxService::GetInstance().Play(SfxType::PENTATONIC_NOTE, 5);
            }
        } else if (dm < 84.0f) {
            static constexpr MoodType kJoySeq[4] = {
                MoodType::LOVING, MoodType::EXCITED, MoodType::COOL, MoodType::PROUD
            };
            MoodType m = kJoySeq[tap_mood_cursor_ % 4];
            tap_mood_cursor_++;
            SetMood(m, 3000);
            ApplyImpulse(1.13f, 0.88f, true, (m == MoodType::LOVING) ? 0xFF5C8A : last_accent_rgb_);
            AudioSfxService::GetInstance().Play(SfxType::PENTATONIC_NOTE, (tap_mood_cursor_ + 2) % 8);
        } else {
            static constexpr MoodType kGallery[10] = {
                MoodType::HAPPY,    MoodType::LOVING,   MoodType::SURPRISED, MoodType::WINK,
                MoodType::SHY,      MoodType::COOL,     MoodType::EXCITED,   MoodType::CONFUSED,
                MoodType::PROUD,    MoodType::SLEEPY,
            };
            MoodType m = kGallery[tap_mood_cursor_ % 10];
            tap_mood_cursor_++;
            SetMood(m, 3000);
            ApplyImpulse(0.92f, 1.10f, true, last_accent_rgb_);
            AudioSfxService::GetInstance().Play(SfxType::BUBBLE_POP);
        }
    }
}

void MoodFaceView::DrawBogEye(Canvas480& fb, float cx, float cy, float open, float scale,
                              float px_off, float py_off, float brow_y, float brow_ang,
                              bool is_right, uint16_t accent_be, bool star_mode) {
    float blink_mul = 1.0f;
    if (blink_active_ && blink_phase_ >= 0.0f) {
        float b = (blink_phase_ < 0.5f) ? (1.0f - blink_phase_ * 2.0f)
                                        : ((blink_phase_ - 0.5f) * 2.0f);
        blink_mul = b * b;
    }
    float eff_open = std::max(0.05f, open * blink_mul);

    float ew = 112.0f * scale * squash_x_.pos;
    float eh = 134.0f * scale * squash_y_.pos * eff_open;
    if (eh < 8.0f) eh = 8.0f;

    // Layer 1: Soft luminous accent aura + Retina-AA 3D porcelain shaded sclera (ZERO double-read!)
    float rad = std::min(ew, eh) * 0.46f;
    fb.FillRRectFast(cx - ew * 0.5f - 4.0f, cy - eh * 0.5f - 4.0f, ew + 8.0f, eh + 8.0f,
                     rad + 3.0f, accent_be, 44);
    fb.FillRRectVGradSmooth(cx - ew * 0.5f, cy - eh * 0.5f, ew, eh, rad, {255, 255, 255},
                            {214, 226, 242}, 255);

    // Subtle upper-sclera specular glass reflection crescent
    if (eh > 42.0f) {
        fb.FillEllipseFast(cx - ew * 0.14f, cy - eh * 0.34f, ew * 0.28f, eh * 0.09f,
                           PackHexBe565(0xFFFFFF), 155);
    }

    // Layer 2: HD Multi-layered Iris, Obsidian Pupil & Dual Catchlights
    if (eff_open > 0.22f) {
        float pcx = cx + px_off;
        float pcy = cy + py_off * eff_open;
        if (current_mood_ == MoodType::DIZZY) {
            float dir = is_right ? -1.0f : 1.0f;
            fb.DrawSpiralFast(pcx, pcy, 33.0f, 2.3f, dir * time_ * 7.8f, 6.0f,
                              PackHexBe565(0x14192B));
        } else if (current_mood_ == MoodType::LOVING) {
            float pulse_h = 1.0f + 0.12f * std::sin(time_ * 9.0f);
            fb.DrawHeartFast(pcx, pcy + 2.0f, 52.0f * pulse_h, PackHexBe565(0xFF4D8D));
            fb.DrawHeartFast(pcx - 4.0f, pcy - 3.0f, 22.0f * pulse_h, PackHexBe565(0xFFD1E3));
        } else if (star_mode || current_mood_ == MoodType::EXCITED) {
            float sr = 36.0f * std::min(1.0f, eff_open);
            fb.DrawStarFast(pcx, pcy, sr, sr * 0.45f, time_ * 2.5f, PackHexBe565(0xFFB703));
            fb.DrawStarFast(pcx, pcy, sr * 0.55f, sr * 0.25f, time_ * 2.5f,
                            PackHexBe565(0xFFF3B0));
        } else {
            float pr = std::min(((current_mood_ == MoodType::SURPRISED) ? 23.0f : 30.5f) * scale,
                                eh * 0.42f);
            uint16_t iris_col = (current_mood_ == MoodType::ANGRY) ? PackHexBe565(0xFF4D4D) : accent_be;
            fb.FillCircleFast(pcx, pcy, pr + 2.5f, PackHexBe565(0x1E293B), 165);
            fb.FillCircleFast(pcx, pcy, pr, PackHexBe565(0x070A12), 255);
            fb.DrawRingFast(pcx, pcy, pr - 2.6f, 3.6f, iris_col, 165);
            if (pr > 12.0f) {
                fb.DrawRingArcFast(pcx, pcy, pr - 5.6f, 0.45f, kPi - 0.45f, 3.0f, iris_col, 175);
            }
            if (pr > 9.0f) {
                fb.FillCircleFast(pcx - pr * 0.34f, pcy - pr * 0.34f, pr * 0.28f,
                                  PackHexBe565(0xFFFFFF), 255);
                fb.FillCircleFast(pcx + pr * 0.28f, pcy + pr * 0.28f, pr * 0.13f,
                                  PackHexBe565(0xD8F8FF), 235);
            }
        }
    }

    if ((current_mood_ == MoodType::HAPPY || current_mood_ == MoodType::PROUD) &&
        !star_mode && eff_open > 0.32f) {
        fb.FillEllipseFast(cx, cy + eh * 0.56f + 18.0f, ew * 0.62f, 32.0f, PackHexBe565(0x000000),
                           255);
    }
    if (current_mood_ == MoodType::SAD || current_mood_ == MoodType::CRYING) {
        uint16_t tear_be = PackHexBe565(0x38BDF8);
        fb.FillEllipseFast(cx + (is_right ? 12.0f : -12.0f), cy + eh * 0.44f, 16.0f, 7.0f,
                           tear_be, 225);
        fb.FillCircleFast(cx + (is_right ? 16.0f : -16.0f), cy + eh * 0.42f, 3.0f,
                          PackHexBe565(0xFFFFFF), 230);
        if (current_mood_ == MoodType::CRYING) {
            float drop_y = std::fmod(time_ * 95.0f + (is_right ? 32.0f : 0.0f), 74.0f);
            float tx = cx + (is_right ? 22.0f : -22.0f);
            float ty = cy + eh * 0.45f + drop_y;
            uint8_t ta = static_cast<uint8_t>(std::clamp((1.0f - drop_y / 74.0f) * 245.0f, 0.0f, 245.0f));
            fb.FillCircleFast(tx, ty, 6.5f, tear_be, ta);
            fb.FillCircleFast(tx - 2.0f, ty - 2.0f, 2.0f, PackHexBe565(0xFFFFFF), ta);
        }
    }

    float by = cy + brow_y * scale;
    float ang = is_right ? -brow_ang : brow_ang;
    float hw = 35.0f * scale;
    float ca = std::cos(ang), sa = std::sin(ang);
    float x0 = cx - ca * hw, y0 = by - sa * hw + 6.0f;
    float x2 = cx + ca * hw, y2 = by + sa * hw + 6.0f;
    float arch = (current_mood_ == MoodType::SAD || current_mood_ == MoodType::CRYING)
                     ? -4.0f
                     : ((current_mood_ == MoodType::ANGRY) ? 5.0f : -14.5f);
    float x1 = cx + sa * arch * 0.4f;
    float y1 = by + arch;
    uint16_t brow_col = (current_mood_ == MoodType::ANGRY) ? PackHexBe565(0xFF4D6D) : accent_be;
    fb.DrawQuadBezierSmooth(x0, y0, x1, y1, x2, y2, 5.2f, 7.8f, 4.8f, brow_col, 252);
}

void MoodFaceView::DrawBogMouth(Canvas480& fb, float cx, float cy, uint16_t accent_be,
                                bool is_speaking) {
    float w = 60.0f * mouth_width_.pos * squash_x_.pos;
    float open = mouth_open_.pos;
    float curve = mouth_curve_.pos;
    float skew = mouth_skew_.pos;
    uint16_t wht = PackHexBe565(0xF6FAFF);

    if (open > 0.14f) {
        bool is_o = (current_mood_ == MoodType::CURIOUS || current_mood_ == MoodType::DIZZY ||
                     current_mood_ == MoodType::YAWNING || curve < 0.2f);
        if (is_o && !is_speaking) {
            float rx = std::max(13.0f, w * (0.45f + open * 0.35f));
            float ry = 10.0f + open * 36.0f * squash_y_.pos;
            fb.FillEllipseFast(cx, cy, rx + 5.0f, ry + 5.0f, accent_be, 255);
            fb.FillEllipseFast(cx, cy, rx, ry, PackHexBe565(0x140D1E), 255);
            if (ry > 18.0f) {
                fb.FillEllipseFast(cx, cy + ry * 0.45f, rx * 0.64f, ry * 0.36f,
                                   PackHexBe565(0xFF6B8B), 255);
            }
        } else {
            // Crisp happy D-shaped grin (and Xiaozhi talking mouth!)
            float rx = w * 0.94f;
            float ry = 15.0f + open * 34.0f * squash_y_.pos;
            float top_y = cy - ry * 0.32f;
            int y0 = static_cast<int>(std::floor(top_y));
            int y1 = static_cast<int>(std::ceil(cy + ry * 0.72f));
            uint16_t dark_in = PackHexBe565(0x161B2E);
            uint16_t tongue = PackHexBe565(0xFF6B8B);
            for (int py = y0; py <= y1; ++py) {
                float t = (static_cast<float>(py) - top_y) / (ry * 1.04f);
                if (t < 0.0f || t > 1.0f) continue;
                float span = rx * std::sqrt(1.0f - t * t);
                fb.FillHLineSpanAA(cx - span, cx + span, py, wht, 255);
                if (t > 0.24f && t < 0.88f) {
                    float ispan = span - 5.0f;
                    if (ispan > 2.0f) {
                        fb.FillHLineSpanAA(cx - ispan, cx + ispan, py,
                                           (t > 0.62f) ? tongue : dark_in, 255);
                    }
                }
            }
            fb.DrawCapsuleFast(cx - rx, top_y, cx + rx, top_y, 4.2f, wht, 255);
        }
    } else {
        // Tapered Retina-AA Quadratic Bezier expressive smile / smirk / frown
        float x0 = cx - w;
        float y0 = cy - curve * 14.0f - skew * 10.0f;
        float x2 = cx + w;
        float y2 = cy - curve * 14.0f + skew * 10.0f;
        float x1 = cx + skew * 14.0f;
        float y1 = cy + curve * 28.0f;
        fb.DrawQuadBezierSmooth(x0, y0, x1, y1, x2, y2, 4.6f, 6.8f, 4.6f, wht, 255);
    }
}

void MoodFaceView::Render(Canvas480& fb, uint32_t primary_rgb, uint32_t secondary_rgb,
                          bool is_listening, bool is_speaking, bool is_silent_mode,
                          int battery_level, bool charging) {
    last_accent_rgb_ = primary_rgb;
    fb.ClearBlack();

    Rgb pri = UnpackRgb(primary_rgb);
    Rgb sec = UnpackRgb(secondary_rgb);
    uint16_t accent_be = PackHexBe565(primary_rgb);
    uint16_t sec_be = PackHexBe565(secondary_rgb);

    // Lush Version-1-width seamless rounded-rect AMOLED bezel glow hugging physical corners (R=104px)!
    float breath = 1.0f + 0.018f * std::sin(time_ * 2.2f);
    if (border_pulse_ > 0.02f) {
        float v_breath = 0.62f + 0.38f * std::sin(time_ * (is_speaking ? 7.2f : 3.6f));
        float level = std::clamp(border_pulse_ * (v_breath + voice_energy_ * 0.40f), 0.0f, 1.0f);
        Rgb edge_c = is_speaking ? LerpRgb(pri, sec, 0.45f) : pri;
        uint16_t ebe = PackBe565(edge_c.r, edge_c.g, edge_c.b);
        uint8_t ea = static_cast<uint8_t>(std::min(255.0f, level * 250.0f));
        fb.DrawScreenBezelGlow(0.0f, 104.0f, 20.0f + level * 10.0f, ebe, ea);
    } else {
        uint8_t ba = (current_mood_ == MoodType::SLEEPY) ? 72 : 122;
        uint16_t bcol = (current_mood_ == MoodType::ANGRY) ? PackHexBe565(0xFF4D6D)
                        : ((current_mood_ == MoodType::LOVING) ? PackHexBe565(0xFF5C8A) : accent_be);
        fb.DrawScreenBezelGlow(0.0f, 104.0f, 16.0f + 2.0f * std::sin(time_ * 2.2f), bcol, ba);
    }

    float hx = head_x_.pos;
    float hy = head_y_.pos + std::sin(time_ * 2.2f) * 3.0f;
    float eye_sep = 94.0f * squash_x_.pos * breath;
    float eye_y = 224.0f + hy;

    if (current_mood_ == MoodType::COVERED_SLEEP) {
        // Cozy closed-eye happy arcs + soft paws covering eyes before DND sleep
        auto draw_closed = [&](float ecx, float ecy) {
            float hw = 42.0f;
            float x0 = ecx - hw, y0 = ecy + 6.0f;
            float x1 = ecx, y1 = ecy - 20.0f;
            float x2 = ecx + hw, y2 = ecy + 6.0f;
            float px = x0, py = y0;
            for (int i = 1; i <= 10; ++i) {
                float t = static_cast<float>(i) / 10.0f, u = 1.0f - t;
                float nx = u * u * x0 + 2.0f * u * t * x1 + t * t * x2;
                float ny = u * u * y0 + 2.0f * u * t * y1 + t * t * y2;
                fb.DrawCapsuleFast(px, py, nx, ny, 6.5f, PackHexBe565(0xF6FAFF), 255);
                px = nx;
                py = ny;
            }
        };
        draw_closed(240.0f - eye_sep + hx, eye_y);
        draw_closed(240.0f + eye_sep + hx, eye_y);
        fb.FillRRectFast(240.0f - eye_sep + hx - 46, eye_y - 10, 92, 54, 24,
                         PackBe565(pri.r / 4, pri.g / 4, pri.b / 4), 220);
        fb.FillRRectFast(240.0f + eye_sep + hx - 46, eye_y - 10, 92, 54, 24,
                         PackBe565(pri.r / 4, pri.g / 4, pri.b / 4), 220);
    } else {
        DrawBogEye(fb, 240.0f - eye_sep + hx, eye_y, eye_open_l_.pos, eye_scale_.pos * breath,
                   pupil_x_.pos, pupil_y_.pos, brow_y_l_.pos, brow_ang_l_.pos, false, accent_be,
                   star_eyes_active_);
        DrawBogEye(fb, 240.0f + eye_sep + hx, eye_y, eye_open_r_.pos, eye_scale_.pos * breath,
                   pupil_x_.pos, pupil_y_.pos, brow_y_r_.pos, brow_ang_r_.pos, true, accent_be,
                   star_eyes_active_);

        uint8_t blush_a = (current_mood_ == MoodType::SHY || current_mood_ == MoodType::LOVING)
                              ? 105
                              : ((current_mood_ == MoodType::HAPPY || current_mood_ == MoodType::EXCITED)
                                     ? 72
                                     : 28);
        uint16_t blush_be = (current_mood_ == MoodType::SHY || current_mood_ == MoodType::LOVING ||
                             current_mood_ == MoodType::HAPPY)
                                ? PackHexBe565(0xFF5C8A)
                                : sec_be;
        fb.DrawGlowFast(240.0f - 144.0f + hx, 308.0f + hy, 6.0f, 38.0f, blush_be,
                        static_cast<uint8_t>(std::min(230, blush_a * 2)));
        fb.DrawGlowFast(240.0f + 144.0f + hx, 308.0f + hy, 6.0f, 38.0f, blush_be,
                        static_cast<uint8_t>(std::min(230, blush_a * 2)));

        if (current_mood_ == MoodType::COOL) {
            float gy = eye_y - 10.0f;
            float gx_l = 240.0f - eye_sep + hx;
            float gx_r = 240.0f + eye_sep + hx;
            fb.DrawCapsuleFast(gx_l + 44.0f, gy - 12.0f, gx_r - 44.0f, gy - 12.0f, 5.5f,
                               PackHexBe565(0x1E293B), 255);
            fb.FillRRectVGradSmooth(gx_l - 64.0f, gy - 44.0f, 128.0f, 82.0f, 24.0f,
                                    {24, 34, 52}, {8, 12, 22}, 240);
            fb.FillRRectVGradSmooth(gx_r - 64.0f, gy - 44.0f, 128.0f, 82.0f, 24.0f,
                                    {24, 34, 52}, {8, 12, 22}, 240);
            fb.DrawCapsuleFast(gx_l - 38.0f, gy + 16.0f, gx_l + 8.0f, gy - 26.0f, 5.5f, accent_be, 175);
            fb.DrawCapsuleFast(gx_r - 38.0f, gy + 16.0f, gx_r + 8.0f, gy - 26.0f, 5.5f, accent_be, 175);
            fb.DrawCapsuleFast(gx_l - 12.0f, gy + 20.0f, gx_l + 24.0f, gy - 14.0f, 2.5f,
                               PackHexBe565(0xFFFFFF), 160);
            fb.DrawCapsuleFast(gx_r - 12.0f, gy + 20.0f, gx_r + 24.0f, gy - 14.0f, 2.5f,
                               PackHexBe565(0xFFFFFF), 160);
        } else if (current_mood_ == MoodType::ANGRY) {
            float vx = 374.0f + hx, vy = 108.0f + hy;
            float vp = 1.0f + 0.14f * std::sin(time_ * 14.0f);
            uint16_t red_be = PackHexBe565(0xFF4D6D);
            fb.DrawCapsuleFast(vx - 11 * vp, vy - 3, vx - 3, vy - 3, 2.5f, red_be, 240);
            fb.DrawCapsuleFast(vx - 3, vy - 3, vx - 3, vy - 11 * vp, 2.5f, red_be, 240);
            fb.DrawCapsuleFast(vx + 11 * vp, vy - 3, vx + 3, vy - 3, 2.5f, red_be, 240);
            fb.DrawCapsuleFast(vx + 3, vy - 3, vx + 3, vy - 11 * vp, 2.5f, red_be, 240);
            fb.DrawCapsuleFast(vx - 11 * vp, vy + 3, vx - 3, vy + 3, 2.5f, red_be, 240);
            fb.DrawCapsuleFast(vx - 3, vy + 3, vx - 3, vy + 11 * vp, 2.5f, red_be, 240);
            fb.DrawCapsuleFast(vx + 11 * vp, vy + 3, vx + 3, vy + 3, 2.5f, red_be, 240);
            fb.DrawCapsuleFast(vx + 3, vy + 3, vx + 3, vy + 11 * vp, 2.5f, red_be, 240);
        } else if (current_mood_ == MoodType::SLEEPY) {
            for (int k = 0; k < 2; ++k) {
                float ph = std::fmod(time_ * 0.45f + k * 0.5f, 1.0f);
                float zx = 358.0f + ph * 26.0f + std::sin(ph * 6.0f) * 6.0f;
                float zy = 148.0f - ph * 64.0f;
                uint8_t za = static_cast<uint8_t>(std::sin(ph * kPi) * 215.0f);
                fb.DrawVectorText(zx, zy, "Z", 2.0f + ph * 1.4f, pri, za, true);
            }
        }

        DrawBogMouth(fb, 240.0f + hx, 358.0f + hy, accent_be, is_speaking);
        if (current_mood_ == MoodType::WINK && !is_speaking) {
            fb.FillCircleFast(262.0f + hx, 376.0f + hy, 15.0f, PackHexBe565(0xFF6B9D), 245);
            fb.DrawCapsuleFast(262.0f + hx, 368.0f + hy, 262.0f + hx, 381.0f + hy, 1.4f,
                               PackHexBe565(0xC81D66), 190);
        }
    }

    // Celebratory / poke sparkles
    for (const auto& sp : sparks_) {
        float a = std::clamp(sp.life / sp.max_life, 0.0f, 1.0f);
        fb.FillCircleFast(sp.x, sp.y, sp.r * a, sp.col, static_cast<uint8_t>(a * 240.0f));
    }

    // Minimalist bottom swipe-up pill hint
    fb.FillRRectFast(216.0f, 456.0f, 48.0f, 4.0f, 2.0f, PackHexBe565(0x334155), 160);

    // Top-right corner: minimal status indicator only when muted or low battery
    if (is_silent_mode) {
        fb.FillCircleFast(438.0f, 34.0f, 5.5f, PackHexBe565(0x64748B), 210);
    }
    if (battery_level <= 20 && !charging) {
        uint16_t red = PackHexBe565(0xFF4D6D);
        fb.FillRRectFast(406.0f, 26.0f, 26.0f, 14.0f, 3.0f, red, 220);
        fb.FillRRectFast(408.0f, 28.0f, 22.0f, 10.0f, 2.0f, PackHexBe565(0x000000), 255);
        int fill_w = std::max(3, battery_level * 18 / 100);
        fb.FillRRectFast(410.0f, 30.0f, static_cast<float>(fill_w), 6.0f, 1.0f, red, 240);
    }
}

}  // namespace eggo
