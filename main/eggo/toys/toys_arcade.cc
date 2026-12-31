#include "eggo/audio_sfx.h"
#include "eggo/gfx.h"
#include "eggo/toy_base.h"

#include <esp_random.h>
#include <esp_timer.h>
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
inline float Rand01() { return static_cast<float>(esp_random() & 0xFFFFu) / 65535.0f; }
inline float RandRange(float lo, float hi) { return lo + (hi - lo) * Rand01(); }
}  // namespace

// ============================================================================
// 26. whack_mole（打地鼠）— Apple-Arcade 3D Sculpted Mole + Burrow Clipping + Shake Stun!
// Normal Chestnut Mole (+10), 24K Golden Crown Mole (+30), Titanium Helmet Mole (clangs on
// first tap; SHAKE unleashes shockwave blasting helmets off & stunning all for +25/+40!),
// Glossy Crimson Bomb (-20).
// ============================================================================
class WhackMoleToy : public ToyBase {
public:
    const char* id() const override { return "whack_mole"; }
    const char* name() const override { return "打地鼠"; }
    ToyCategory category() const override { return ToyCategory::GAME; }

    void onEnter(const ToyContext& ctx) override {
        ctx_ = ctx;
        StartRound();
    }

    bool onMcpCommand(const std::string& cmd, const cJSON* /*params*/) override {
        if (cmd == "reset") {
            StartRound();
            AudioSfxService::GetInstance().Play(SfxType::BUBBLE_POP);
            return true;
        }
        if (cmd == "shake_stun") {
            shock_t_ = 1.0f;
            int stunned = 0;
            for (int i = 0; i < 9; ++i) {
                auto& h = holes_[i];
                if (h.state == UP && h.kind == HELMET && !h.stunned) {
                    h.stunned = true;
                    h.timer = std::max(h.timer, 2.5f);
                    stunned++;
                    float cx, cy;
                    HoleCenter(i, cx, cy);
                    SpawnBurst(cx, cy - 16.0f, PackHexBe565(0xFDE047), 10);
                    SpawnRing(cx, cy - 6.0f, PackHexBe565(0xFDE047));
                    SpawnPopup(cx, cy - 34.0f, "破盔!", {253, 224, 71});
                }
            }
            if (stunned > 0) score_ += stunned * 25;
            AudioSfxService::GetInstance().Play(SfxType::SCORE_CHIME);
            return true;
        }
        return false;
    }

    void onUpdate(float dt, const ImuState& imu, float /*mic_rms*/) override {
        dt = std::clamp(dt, 0.004f, 0.040f);
        time_ += dt;
        if (shock_t_ > 0.0f) shock_t_ = std::max(0.0f, shock_t_ - dt * 2.4f);
        if (shake_cd_ > 0.0f) shake_cd_ -= dt;

        // Sparks
        for (auto& sp : sparks_) {
            sp.x += sp.vx * dt;
            sp.y += sp.vy * dt;
            sp.vx *= 0.91f;
            sp.vy *= 0.91f;
            sp.vy += 180.0f * dt;
            sp.life -= dt;
        }
        sparks_.erase(std::remove_if(sparks_.begin(), sparks_.end(),
                                     [](const Spark& s) { return s.life <= 0.0f; }),
                      sparks_.end());

        // Expanding impact rings
        for (auto& rg : rings_) {
            rg.r += 190.0f * dt;
            rg.life -= dt;
        }
        rings_.erase(std::remove_if(rings_.begin(), rings_.end(),
                                    [](const HitRing& r) { return r.life <= 0.0f; }),
                     rings_.end());

        // Floating score popups
        for (auto& fp : popups_) {
            fp.y -= 62.0f * dt;
            fp.life -= dt;
        }
        popups_.erase(std::remove_if(popups_.begin(), popups_.end(),
                                     [](const ScorePopup& p) { return p.life <= 0.0f; }),
                      popups_.end());

        if (game_over_) return;

        int64_t now_us = esp_timer_get_time();
        if (last_clock_us_ == 0) last_clock_us_ = now_us;
        float real_dt = std::clamp(static_cast<float>(now_us - last_clock_us_) * 1e-6f, 0.0f, 1.0f);
        last_clock_us_ = now_us;

        remain_s_ -= real_dt;
        if (remain_s_ <= 0.0f) {
            remain_s_ = 0.0f;
            game_over_ = true;
            if (score_ > best_score_) best_score_ = score_;
            AudioSfxService::GetInstance().Play(SfxType::SINGING_BOWL);
            return;
        }

        // Easter Egg: SHAKE sends shockwave that blasts helmets off & stuns all Helmet Moles!
        if (imu.is_shaking && imu.shake_intensity > 0.34f && shake_cd_ <= 0.0f) {
            shake_cd_ = 0.75f;
            shock_t_ = 1.0f;
            int stunned = 0;
            for (int i = 0; i < 9; ++i) {
                auto& h = holes_[i];
                if (h.state == UP && h.kind == HELMET && !h.stunned) {
                    h.stunned = true;
                    h.timer = std::max(h.timer, 2.3f);
                    stunned++;
                    float cx, cy;
                    HoleCenter(i, cx, cy);
                    SpawnBurst(cx, cy - 16.0f, PackHexBe565(0xFDE047), 10);
                    SpawnRing(cx, cy - 6.0f, PackHexBe565(0xFDE047));
                    SpawnPopup(cx, cy - 34.0f, "破盔!", {253, 224, 71});
                }
            }
            if (stunned > 0) {
                score_ += stunned * 25;
                AudioSfxService::GetInstance().Play(SfxType::SCORE_CHIME);
            } else {
                AudioSfxService::GetInstance().Play(SfxType::WOOD_CLACK, 1);
            }
        }

        // Spawn moles with escalating tempo
        float progress = 1.0f - (remain_s_ / 30.0f);
        float spawn_interval = 0.78f - progress * 0.34f;
        spawn_acc_ += dt;
        if (spawn_acc_ >= spawn_interval) {
            spawn_acc_ = 0.0f;
            int empty_idxs[9];
            int ec = 0;
            for (int i = 0; i < 9; ++i) {
                if (holes_[i].state == EMPTY) empty_idxs[ec++] = i;
            }
            if (ec > 0) {
                int pick = empty_idxs[esp_random() % ec];
                auto& h = holes_[pick];
                h.state = UP;
                h.pop = 0.0f;
                h.stunned = false;
                h.bonk_t = 0.0f;
                uint32_t r = esp_random() % 100;
                if (r < 22) {
                    h.kind = HELMET;
                    h.timer = 2.4f - progress * 0.5f;
                } else if (r < 36) {
                    h.kind = GOLDEN;
                    h.timer = 1.20f - progress * 0.25f;
                } else if (r < 48) {
                    h.kind = BOMB;
                    h.timer = 1.55f;
                } else {
                    h.kind = NORMAL;
                    h.timer = 1.55f - progress * 0.45f;
                }
            }
        }

        // Update burrow animations
        for (auto& h : holes_) {
            if (h.state == UP) {
                h.pop = std::min(1.0f, h.pop + dt * 8.8f);
                h.timer -= dt;
                if (h.timer <= 0.0f) {
                    h.state = HIDING;
                    if (h.kind != BOMB) combo_ = 0;
                }
            } else if (h.state == BONKED) {
                h.bonk_t -= dt;
                if (h.bonk_t <= 0.0f) h.state = HIDING;
            } else if (h.state == HIDING) {
                h.pop = std::max(0.0f, h.pop - dt * 10.5f);
                if (h.pop <= 0.01f) h.state = EMPTY;
            }
        }
    }

    void onTouch(const TouchEvent& ev) override {
        if (ev.type != TouchType::DOWN) return;
        if (game_over_) {
            StartRound();
            AudioSfxService::GetInstance().Play(SfxType::BUBBLE_POP);
            return;
        }
        // Hit-test 3x3 burrows (generous hit box covering rising head + hole)
        for (int i = 0; i < 9; ++i) {
            float cx, cy;
            HoleCenter(i, cx, cy);
            float dx = static_cast<float>(ev.x) - cx;
            float dy = static_cast<float>(ev.y) - (cy - 4.0f);
            if (dx * dx + dy * dy <= 60.0f * 60.0f) {
                auto& h = holes_[i];
                if (h.state != UP || h.pop < 0.22f) return;

                if (h.kind == BOMB) {
                    score_ = std::max(0, score_ - 20);
                    combo_ = 0;
                    h.state = BONKED;
                    h.bonk_t = 0.28f;
                    SpawnBurst(cx, cy - 10.0f, PackHexBe565(0xEF4444), 14);
                    SpawnRing(cx, cy - 8.0f, PackHexBe565(0xEF4444));
                    SpawnPopup(cx, cy - 34.0f, "-20", {251, 113, 133});
                    AudioSfxService::GetInstance().Play(SfxType::DRUM_KICK);
                } else if (h.kind == HELMET && !h.stunned) {
                    // Clangs off titanium helmet! Shake to stun all, or tap twice to crack!
                    h.stunned = true;
                    h.timer = std::max(h.timer, 1.5f);
                    SpawnBurst(cx, cy - 22.0f, PackHexBe565(0xE2E8F0), 9);
                    SpawnRing(cx, cy - 16.0f, PackHexBe565(0xCBD5E1));
                    SpawnPopup(cx, cy - 38.0f, "叮!", {226, 232, 240});
                    AudioSfxService::GetInstance().Play(SfxType::DRUM_COWBELL);
                } else {
                    combo_++;
                    int pts = (h.kind == GOLDEN) ? 30 : ((h.kind == HELMET) ? 40 : 10);
                    if (combo_ >= 4) pts += 5;
                    score_ += pts;
                    h.state = BONKED;
                    h.bonk_t = 0.26f;
                    uint16_t col = (h.kind == GOLDEN) ? PackHexBe565(0xFDE047)
                                                      : PackHexBe565(0xFDBA74);
                    SpawnBurst(cx, cy - 14.0f, col, 11);
                    SpawnRing(cx, cy - 10.0f, col);
                    const char* lbl = (pts >= 40) ? "+40" : ((pts >= 30) ? "+30"
                                                           : ((pts >= 15) ? "+15" : "+10"));
                    Rgb pc = (h.kind == GOLDEN) ? Rgb{253, 224, 71} : Rgb{255, 255, 255};
                    SpawnPopup(cx, cy - 36.0f, lbl, pc);
                    AudioSfxService::GetInstance().Play(
                        (h.kind == GOLDEN || h.kind == HELMET) ? SfxType::SCORE_CHIME
                                                               : SfxType::BUBBLE_POP);
                }
                return;
            }
        }
    }

    void onRender(Canvas480& fb) override {
        fb.ClearBlack();
        Rgb pri = UnpackRgb(ctx_.primary_rgb);
        uint16_t pri_be = PackHexBe565(ctx_.primary_rgb);
        uint16_t wht_be = PackHexBe565(0xFFFFFF);

        // Shockwave ring when shaken!
        if (shock_t_ > 0.02f) {
            float sr = (1.0f - shock_t_) * 265.0f + 42.0f;
            fb.DrawRingFast(240.0f, 265.0f, sr, 9.0f, PackHexBe565(0xFDE047),
                            static_cast<uint8_t>(shock_t_ * 230.0f));
        }

        // Minimal sleek HUD: TIME | SCORE | COMBO
        char tbuf[16], sbuf[20];
        std::snprintf(tbuf, sizeof(tbuf), "%02ds", static_cast<int>(std::ceil(remain_s_)));
        std::snprintf(sbuf, sizeof(sbuf), "%d", score_);
        fb.DrawUtf8Text(92, 32, tbuf, (remain_s_ <= 5.0f) ? Rgb{251, 113, 133} : Rgb{148, 163, 184},
                        245, true);
        fb.DrawUtf8Text(240, 32, sbuf, {255, 255, 255}, 255, true);
        if (combo_ >= 2) {
            char cbuf[16];
            std::snprintf(cbuf, sizeof(cbuf), "x%d", combo_);
            fb.DrawUtf8Text(388, 32, cbuf, {253, 224, 71}, 250, true);
        }

        // 3x3 Sculpted 3D Burrows & Cute Moles with real front-rim occlusion
        for (int i = 0; i < 9; ++i) {
            float cx, cy;
            HoleCenter(i, cx, cy);
            float hole_y = cy + 20.0f;

            // 1. Back soil mound & deep dark burrow interior
            fb.FillEllipseFast(cx, hole_y + 3.0f, 52.0f, 21.0f, PackHexBe565(0x1E1B18), 255);
            fb.FillEllipseFast(cx, hole_y + 1.0f, 47.0f, 17.0f, PackHexBe565(0x362C25), 255);
            fb.FillEllipseFast(cx, hole_y + 2.0f, 42.0f, 13.5f, PackHexBe565(0x04060B), 255);

            const auto& h = holes_[i];
            if (h.state == EMPTY || h.pop <= 0.02f) continue;

            bool bonked = (h.state == BONKED);
            float ease = 1.0f - (1.0f - h.pop) * (1.0f - h.pop);
            float sx = bonked ? 1.16f : (0.94f + 0.06f * ease);
            float sy = bonked ? 0.68f : 1.0f;
            float rise = ease * 44.0f;
            float head_y = hole_y + 18.0f - rise;
            float hrx = 29.0f * sx;
            float hry = 27.0f * sy;

            if (h.kind == BOMB) {
                // Glossy Obsidian-Crimson Cartoon Bomb
                fb.DrawGlowFast(cx, head_y, 16.0f, 44.0f, PackHexBe565(0xEF4444), 85);
                fb.FillEllipseFast(cx, head_y + 2.0f, hrx * 0.96f, hry * 0.96f,
                                   PackHexBe565(0x14171F), 255);
                fb.FillEllipseFast(cx - 3.0f, head_y - 2.0f, hrx * 0.80f, hry * 0.78f,
                                   PackHexBe565(0x272E3D), 255);
                fb.DrawRingFast(cx, head_y + 2.0f, hrx * 0.92f, 2.2f, PackHexBe565(0xDC2626), 210);
                // Specular glass highlight
                fb.FillEllipseRotFast(cx - 10.0f, head_y - 10.0f, 9.0f, 4.5f, -0.55f,
                                      PackHexBe565(0xE2E8F0), 180);
                // Metallic fuse cap + curved wick + animated crackling spark
                fb.FillRRectFast(cx - 8.0f, head_y - hry - 3.0f, 16.0f, 7.0f, 3.0f,
                                 PackHexBe565(0x94A3B8), 255);
                fb.DrawCapsuleFast(cx, head_y - hry - 3.0f, cx + 11.0f, head_y - hry - 14.0f,
                                   2.2f, PackHexBe565(0xCBD5E1), 255);
                float sp_r = 6.5f + 2.0f * std::sin(time_ * 24.0f);
                fb.DrawStarFast(cx + 12.0f, head_y - hry - 15.0f, sp_r, sp_r * 0.42f, time_ * 7.0f,
                                PackHexBe565(0xFEF08A));
                // Crimson danger X mark
                fb.DrawCapsuleFast(cx - 8.0f, head_y - 4.0f, cx + 8.0f, head_y + 10.0f, 2.5f,
                                   PackHexBe565(0xFB7185), 240);
                fb.DrawCapsuleFast(cx + 8.0f, head_y - 4.0f, cx - 8.0f, head_y + 10.0f, 2.5f,
                                   PackHexBe565(0xFB7185), 240);
            } else {
                // Sculpted 3D Cute Mole Palette (Normal Chestnut / 24K Gold / Slate-Cocoa Helmet)
                uint16_t fur_dark = PackHexBe565(0x5C341A);
                uint16_t fur_mid = PackHexBe565(0x8E542B);
                uint16_t fur_hi = PackHexBe565(0xBC7B48);
                uint16_t belly_c = PackHexBe565(0xEFD7BC);
                uint16_t ear_in = PackHexBe565(0xF49EB2);
                uint16_t whisk_c = PackHexBe565(0x3B200E);
                if (h.kind == GOLDEN) {
                    fur_dark = PackHexBe565(0x92400E);
                    fur_mid = PackHexBe565(0xE08A0B);
                    fur_hi = PackHexBe565(0xFDE047);
                    belly_c = PackHexBe565(0xFEF3C7);
                    ear_in = PackHexBe565(0xFEF08A);
                    whisk_c = PackHexBe565(0x78350F);
                    fb.DrawGlowFast(cx, head_y, 18.0f, 48.0f, PackHexBe565(0xFBBF24), 95);
                } else if (h.kind == HELMET) {
                    fur_dark = PackHexBe565(0x4A382B);
                    fur_mid = PackHexBe565(0x785B47);
                    fur_hi = PackHexBe565(0xA48168);
                    belly_c = PackHexBe565(0xE7D5C4);
                    ear_in = PackHexBe565(0xF49EB2);
                }

                // A. Two round fuzzy ears on top-left & top-right
                float ear_x = 22.0f * sx;
                float ear_y = head_y - 18.0f * sy;
                fb.FillCircleFast(cx - ear_x, ear_y, 10.0f * sx, fur_dark, 255);
                fb.FillCircleFast(cx + ear_x, ear_y, 10.0f * sx, fur_dark, 255);
                fb.FillCircleFast(cx - ear_x, ear_y, 5.5f * sx, ear_in, 255);
                fb.FillCircleFast(cx + ear_x, ear_y, 5.5f * sx, ear_in, 255);

                // B. Plump cylindrical torso extending down into burrow
                float torso_h = std::max(8.0f, (hole_y + 18.0f) - head_y);
                fb.FillRRectFast(cx - hrx, head_y, hrx * 2.0f, torso_h, 14.0f, fur_dark, 255);
                fb.FillRRectFast(cx - hrx * 0.88f, head_y, hrx * 1.76f, torso_h, 12.0f, fur_mid,
                                 255);
                // Soft cream belly patch
                fb.FillEllipseFast(cx, head_y + 24.0f * sy, hrx * 0.56f, 16.0f * sy, belly_c, 225);

                // C. Sculpted 3D dome head with warm crown lighting
                fb.FillEllipseFast(cx, head_y, hrx, hry, fur_dark, 255);
                fb.FillEllipseFast(cx - 1.5f, head_y - 2.0f, hrx * 0.91f, hry * 0.88f, fur_mid,
                                   255);
                fb.FillEllipseFast(cx - 4.0f, head_y - 11.0f * sy, hrx * 0.55f, hry * 0.36f,
                                   fur_hi, 175);

                // D. Signature Mole chubby cream muzzle + twin white buck teeth + shiny pink nose!
                float snout_y = head_y + 7.5f * sy;
                fb.FillEllipseFast(cx, snout_y, 16.5f * sx, 10.5f * sy, PackHexBe565(0xF7E4CE),
                                   255);
                // Twin cute white buck teeth peeking below muzzle!
                if (!bonked) {
                    fb.FillRRectFast(cx - 6.2f * sx, snout_y + 5.5f * sy, 5.5f * sx, 7.2f * sy,
                                     1.8f, wht_be, 255);
                    fb.FillRRectFast(cx + 0.8f * sx, snout_y + 5.5f * sy, 5.5f * sx, 7.2f * sy,
                                     1.8f, wht_be, 255);
                }
                // Glossy rosy button nose
                fb.FillEllipseFast(cx, snout_y - 4.2f * sy, 7.2f * sx, 4.8f * sy,
                                   PackHexBe565(0xF472B6), 255);
                fb.FillCircleFast(cx - 2.2f * sx, snout_y - 5.6f * sy, 1.8f, wht_be, 240);

                // E. Rosy blush cheeks + 2 fine whisker strokes per cheek
                fb.FillEllipseFast(cx - 18.5f * sx, snout_y - 1.0f * sy, 6.0f * sx, 3.6f * sy,
                                   PackHexBe565(0xFB7185), 130);
                fb.FillEllipseFast(cx + 18.5f * sx, snout_y - 1.0f * sy, 6.0f * sx, 3.6f * sy,
                                   PackHexBe565(0xFB7185), 130);
                fb.DrawCapsuleFast(cx - 14.0f * sx, snout_y - 2.5f * sy, cx - 26.0f * sx,
                                   snout_y - 5.0f * sy, 1.0f, whisk_c, 210);
                fb.DrawCapsuleFast(cx - 14.0f * sx, snout_y + 1.5f * sy, cx - 26.0f * sx,
                                   snout_y + 3.0f * sy, 1.0f, whisk_c, 210);
                fb.DrawCapsuleFast(cx + 14.0f * sx, snout_y - 2.5f * sy, cx + 26.0f * sx,
                                   snout_y - 5.0f * sy, 1.0f, whisk_c, 210);
                fb.DrawCapsuleFast(cx + 14.0f * sx, snout_y + 1.5f * sy, cx + 26.0f * sx,
                                   snout_y + 3.0f * sy, 1.0f, whisk_c, 210);

                // F. Expressive glossy eyes (>_< when bonked, X_X when stunned)
                uint16_t eye_c = PackHexBe565(0x0B0F1A);
                float eye_y = head_y - 5.5f * sy;
                float eye_dx = 12.2f * sx;
                if (bonked) {
                    // Cute > < squint!
                    fb.DrawCapsuleFast(cx - eye_dx - 4.5f, eye_y - 4.0f, cx - eye_dx + 3.5f, eye_y,
                                       1.8f, eye_c, 255);
                    fb.DrawCapsuleFast(cx - eye_dx + 3.5f, eye_y, cx - eye_dx - 4.5f, eye_y + 4.0f,
                                       1.8f, eye_c, 255);
                    fb.DrawCapsuleFast(cx + eye_dx + 4.5f, eye_y - 4.0f, cx + eye_dx - 3.5f, eye_y,
                                       1.8f, eye_c, 255);
                    fb.DrawCapsuleFast(cx + eye_dx - 3.5f, eye_y, cx + eye_dx + 4.5f, eye_y + 4.0f,
                                       1.8f, eye_c, 255);
                } else if (h.stunned) {
                    fb.DrawCapsuleFast(cx - eye_dx - 4.0f, eye_y - 4.0f, cx - eye_dx + 4.0f,
                                       eye_y + 4.0f, 1.8f, eye_c, 255);
                    fb.DrawCapsuleFast(cx - eye_dx + 4.0f, eye_y - 4.0f, cx - eye_dx - 4.0f,
                                       eye_y + 4.0f, 1.8f, eye_c, 255);
                    fb.DrawCapsuleFast(cx + eye_dx - 4.0f, eye_y - 4.0f, cx + eye_dx + 4.0f,
                                       eye_y + 4.0f, 1.8f, eye_c, 255);
                    fb.DrawCapsuleFast(cx + eye_dx + 4.0f, eye_y - 4.0f, cx + eye_dx - 4.0f,
                                       eye_y + 4.0f, 1.8f, eye_c, 255);
                } else {
                    fb.FillCircleFast(cx - eye_dx, eye_y, 5.0f, eye_c, 255);
                    fb.FillCircleFast(cx + eye_dx, eye_y, 5.0f, eye_c, 255);
                    fb.FillCircleFast(cx - eye_dx - 1.6f, eye_y - 1.8f, 1.9f, wht_be, 255);
                    fb.FillCircleFast(cx + eye_dx - 1.6f, eye_y - 1.8f, 1.9f, wht_be, 255);
                    fb.FillCircleFast(cx - eye_dx + 1.8f, eye_y + 1.8f, 0.9f, wht_be, 200);
                    fb.FillCircleFast(cx + eye_dx + 1.8f, eye_y + 1.8f, 0.9f, wht_be, 200);
                }

                // G. Royal Crown (Golden Mole) or Glossy Titanium Hard-Hat (Helmet Mole)
                if (h.kind == GOLDEN && !bonked) {
                    float cy_cr = head_y - hry + 1.0f;
                    uint16_t cr_c = PackHexBe565(0xFEF08A);
                    fb.FillTriangleFast(cx - 13.0f, cy_cr, cx - 10.0f, cy_cr - 13.0f, cx - 3.0f,
                                        cy_cr, cr_c);
                    fb.FillTriangleFast(cx - 5.0f, cy_cr, cx, cy_cr - 16.0f, cx + 5.0f, cy_cr,
                                        cr_c);
                    fb.FillTriangleFast(cx + 3.0f, cy_cr, cx + 10.0f, cy_cr - 13.0f, cx + 13.0f,
                                        cy_cr, cr_c);
                    fb.FillRRectFast(cx - 13.5f, cy_cr - 2.0f, 27.0f, 6.0f, 2.5f,
                                     PackHexBe565(0xF59E0B), 255);
                    fb.FillCircleFast(cx, cy_cr + 1.0f, 2.4f, PackHexBe565(0xF43F5E), 255);
                } else if (h.kind == HELMET && !h.stunned) {
                    // Sculpted Titanium Hard-Hat with glossy specular highlight & visor brim
                    fb.FillEllipseFast(cx, head_y - 16.0f * sy, hrx * 1.04f, 18.0f * sy,
                                       PackHexBe565(0x475569), 255);
                    fb.FillEllipseFast(cx - 2.0f, head_y - 18.0f * sy, hrx * 0.90f, 14.0f * sy,
                                       PackHexBe565(0x64748B), 255);
                    fb.FillEllipseRotFast(cx - 10.0f, head_y - 23.0f * sy, 11.0f, 4.2f, -0.35f,
                                          PackHexBe565(0xF1F5F9), 215);
                    // Visor brim + rivets
                    fb.FillRRectFast(cx - hrx * 1.08f, head_y - 11.0f * sy, hrx * 2.16f, 6.5f,
                                     3.2f, PackHexBe565(0xCBD5E1), 255);
                    fb.FillCircleFast(cx - hrx * 0.72f, head_y - 7.8f * sy, 1.8f,
                                      PackHexBe565(0x334155), 255);
                    fb.FillCircleFast(cx + hrx * 0.72f, head_y - 7.8f * sy, 1.8f,
                                      PackHexBe565(0x334155), 255);
                } else if (h.kind == HELMET && h.stunned) {
                    // Orbiting dizzy golden stars above unmasked mole!
                    for (int k = 0; k < 3; ++k) {
                        float a = time_ * 6.5f + k * (kTwoPi / 3.0f);
                        fb.DrawStarFast(cx + std::cos(a) * 24.0f,
                                        head_y - 29.0f + std::sin(a) * 6.5f, 5.8f, 2.5f,
                                        time_ * 5.0f, PackHexBe565(0xFDE047));
                    }
                }
            }

            // 3. Front Burrow Occlusion Lip — clips mole body cleanly inside the burrow opening!
            uint16_t rim_hi = PackHexBe565(0x57483D);
            uint16_t rim_lo = PackHexBe565(0x28211C);
            int y_min_lip = static_cast<int>(hole_y + 2.0f);
            int y_max_lip = static_cast<int>(hole_y + 42.0f);
            for (int py = y_min_lip; py <= y_max_lip; ++py) {
                float dy = static_cast<float>(py) - (hole_y + 2.0f);
                // Clear area strictly below front ellipse arc back to pure AMOLED black
                if (dy < 13.5f) {
                    float t = dy / 13.5f;
                    float hole_hw = 42.0f * std::sqrt(std::max(0.0f, 1.0f - t * t));
                    int lx0 = static_cast<int>(cx - 54.0f);
                    int lx1 = static_cast<int>(cx - hole_hw);
                    int rx0 = static_cast<int>(cx + hole_hw);
                    int rx1 = static_cast<int>(cx + 54.0f);
                    if (lx1 > lx0) fb.FillHLine(lx0, lx1, py, 0x0000);
                    if (rx1 > rx0) fb.FillHLine(rx0, rx1, py, 0x0000);
                } else {
                    fb.FillHLine(static_cast<int>(cx - 54.0f), static_cast<int>(cx + 54.0f), py,
                                 0x0000);
                }
                // Warm curved front rim crescent (3D lip edge)
                if (dy >= 9.0f && dy <= 20.0f) {
                    float t_out = (dy - 1.0f) / 19.5f;
                    float out_hw = (t_out < 1.0f) ? 49.5f * std::sqrt(1.0f - t_out * t_out) : 0.0f;
                    float t_in = dy / 13.5f;
                    float in_hw = (t_in < 1.0f) ? 42.0f * std::sqrt(1.0f - t_in * t_in) : 0.0f;
                    uint16_t rc = (dy < 15.0f) ? rim_hi : rim_lo;
                    if (in_hw > 1.0f && out_hw > in_hw) {
                        fb.FillHLine(static_cast<int>(cx - out_hw), static_cast<int>(cx - in_hw),
                                     py, rc);
                        fb.FillHLine(static_cast<int>(cx + in_hw), static_cast<int>(cx + out_hw),
                                     py, rc);
                    } else if (out_hw > 1.0f) {
                        fb.FillHLine(static_cast<int>(cx - out_hw), static_cast<int>(cx + out_hw),
                                     py, rc);
                    }
                }
            }

            // 4. Two adorable little pink paws gripping the front burrow rim!
            if (h.kind != BOMB && ease > 0.35f) {
                float paw_a = std::clamp((ease - 0.35f) * 2.2f, 0.0f, 1.0f);
                uint8_t pa = static_cast<uint8_t>(paw_a * 255.0f);
                uint16_t paw_c = (h.kind == GOLDEN) ? PackHexBe565(0xFDE68A)
                                                    : PackHexBe565(0xF5B5BF);
                fb.FillEllipseFast(cx - 24.0f * sx, hole_y + 11.0f, 8.2f, 4.8f, paw_c, pa);
                fb.FillEllipseFast(cx + 24.0f * sx, hole_y + 11.0f, 8.2f, 4.8f, paw_c, pa);
            }
        }

        // Expanding hit rings
        for (const auto& rg : rings_) {
            uint8_t a = static_cast<uint8_t>(std::clamp(rg.life * 620.0f, 0.0f, 240.0f));
            fb.DrawRingFast(rg.x, rg.y, rg.r, 3.2f, rg.col, a);
        }

        // Hit sparks
        for (const auto& sp : sparks_) {
            uint8_t a = static_cast<uint8_t>(std::clamp(sp.life * 520.0f, 0.0f, 255.0f));
            fb.FillCircleFast(sp.x, sp.y, 3.2f, sp.col, a);
        }

        // Floating score popups (+10 / +30 / +40 / 破盔! / -20)
        for (const auto& fp : popups_) {
            uint8_t a = static_cast<uint8_t>(std::clamp(fp.life * 380.0f, 0.0f, 255.0f));
            fb.DrawUtf8Text(static_cast<int>(fp.x), static_cast<int>(fp.y), fp.text, fp.col, a,
                            true);
        }

        if (game_over_) {
            fb.FillRRectFast(84.0f, 136.0f, 312.0f, 208.0f, 28.0f, PackHexBe565(0x0B101D), 240);
            fb.DrawRoundedRectAA(84.0f, 136.0f, 312.0f, 208.0f, 28.0f, 3.0f, pri, 245);
            char sb[24], bb[24];
            std::snprintf(sb, sizeof(sb), "SCORE %d", score_);
            std::snprintf(bb, sizeof(bb), "BEST %d", best_score_);
            fb.DrawUtf8Text(240, 204, sb, {255, 255, 255}, 255, true);
            fb.DrawUtf8Text(240, 258, bb, {253, 224, 71}, 240, true);
            fb.FillRRectFast(172.0f, 286.0f, 136.0f, 40.0f, 20.0f, pri_be, 255);
            fb.DrawUtf8Text(240, 306, "再来一局", {8, 12, 20}, 255, true);
        }
    }

private:
    enum HoleState : uint8_t { EMPTY = 0, UP, BONKED, HIDING };
    enum MoleKind : uint8_t { NORMAL = 0, GOLDEN, HELMET, BOMB };
    struct Hole {
        HoleState state = EMPTY;
        MoleKind kind = NORMAL;
        float pop = 0.0f;
        float timer = 0.0f;
        float bonk_t = 0.0f;
        bool stunned = false;
    };
    struct Spark {
        float x, y, vx, vy, life;
        uint16_t col;
    };
    struct HitRing {
        float x, y, r, life;
        uint16_t col;
    };
    struct ScorePopup {
        float x, y, life;
        const char* text;
        Rgb col;
    };

    static void HoleCenter(int idx, float& cx, float& cy) {
        int r = idx / 3, c = idx % 3;
        cx = 104.0f + static_cast<float>(c) * 136.0f;
        cy = 144.0f + static_cast<float>(r) * 124.0f;
    }

    void StartRound() {
        for (auto& h : holes_) h = Hole{};
        sparks_.clear();
        rings_.clear();
        popups_.clear();
        score_ = 0;
        combo_ = 0;
        remain_s_ = 30.0f;
        last_clock_us_ = esp_timer_get_time();
        spawn_acc_ = 0.4f;
        shock_t_ = 0.0f;
        game_over_ = false;
    }

    void SpawnBurst(float x, float y, uint16_t col, int count) {
        for (int i = 0; i < count && sparks_.size() < 48; ++i) {
            float a = kTwoPi * static_cast<float>(i) / static_cast<float>(count) +
                      RandRange(-0.2f, 0.2f);
            float sp = RandRange(85.0f, 195.0f);
            sparks_.push_back({x, y, std::cos(a) * sp, std::sin(a) * sp - 45.0f, 0.38f, col});
        }
    }

    void SpawnRing(float x, float y, uint16_t col) {
        if (rings_.size() < 8) rings_.push_back({x, y, 18.0f, 0.34f, col});
    }

    void SpawnPopup(float x, float y, const char* text, Rgb col) {
        if (popups_.size() >= 8) popups_.erase(popups_.begin());
        popups_.push_back({x, y, 0.65f, text, col});
    }

    ToyContext ctx_{};
    int64_t last_clock_us_ = 0;
    std::array<Hole, 9> holes_{};
    std::vector<Spark> sparks_;
    std::vector<HitRing> rings_;
    std::vector<ScorePopup> popups_;
    int score_ = 0;
    int best_score_ = 0;
    int combo_ = 0;
    float remain_s_ = 30.0f;
    float spawn_acc_ = 0.0f;
    float time_ = 0.0f;
    float shock_t_ = 0.0f;
    float shake_cd_ = 0.0f;
    bool game_over_ = false;
};

// ============================================================================
// 27. game_2048（2048）— Full-Screen 4x4 Jewel Tile 2048
// Adaptive Handheld Relative Wrist-Tilt + Swipe! Works effortlessly at ANY holding angle
// (flat, 35-deg handheld, or 70-deg upright) — never requires laying the device flat!
// ============================================================================
class Game2048Toy : public ToyBase {
public:
    const char* id() const override { return "game_2048"; }
    const char* name() const override { return "2048"; }
    ToyCategory category() const override { return ToyCategory::GAME; }

    void onEnter(const ToyContext& ctx) override {
        ctx_ = ctx;
        if (score_ == 0 && IsBoardEmpty()) ResetGame();
        tilt_latched_ = false;
        base_ready_ = false;
        latch_hold_s_ = 0.0f;
        tilt_cd_ = 0.28f;
        hint_dir_ = -1;
        hint_amt_ = 0.0f;
    }

    bool onMcpCommand(const std::string& cmd, const cJSON* params) override {
        if (cmd == "reset") {
            ResetGame();
            recenter_req_ = true;
            AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, 1);
            return true;
        }
        if (cmd == "move") {
            int dir = 0;
            if (params != nullptr) {
                auto* v = cJSON_GetObjectItem(params, "value");
                if (cJSON_IsNumber(v)) dir = v->valueint;
            }
            if (dir >= 0 && dir <= 3) {
                TryMove(dir);
                return true;
            }
        }
        return false;
    }

    void onUpdate(float dt, const ImuState& imu, float /*mic_rms*/) override {
        dt = std::clamp(dt, 0.004f, 0.040f);
        if (tilt_cd_ > 0.0f) tilt_cd_ -= dt;
        for (int r = 0; r < 4; ++r) {
            for (int c = 0; c < 4; ++c) {
                if (pop_[r][c] > 0.0f) pop_[r][c] = std::max(0.0f, pop_[r][c] - dt * 5.2f);
            }
        }
        if (game_over_) {
            hint_amt_ = 0.0f;
            return;
        }

        // Capture comfortable natural holding posture as neutral zero-point!
        if (!base_ready_ || recenter_req_) {
            base_gx_ = imu.raw_gx;
            base_gy_ = imu.raw_gy;
            base_ready_ = true;
            recenter_req_ = false;
            tilt_latched_ = false;
            latch_hold_s_ = 0.0f;
            hint_amt_ = 0.0f;
            return;
        }

        // Relative tilt delta from user's natural holding angle (works at 0..80 deg!)
        float dgx = imu.raw_gx - base_gx_;
        float dgy = imu.raw_gy - base_gy_;
        float adx = std::fabs(dgx);
        float ady = std::fabs(dgy);

        // Combine relative wrist tilt + gentle flick impulse assist
        float sx = dgx + std::clamp(imu.linear_ax, -0.45f, 0.45f) * 0.26f;
        float sy = dgy + std::clamp(imu.linear_ay, -0.45f, 0.45f) * 0.26f;
        float asx = std::fabs(sx);
        float asy = std::fabs(sy);

        // Visual edge feedback showing directional tilt build-up before trigger
        constexpr float kTrig = 0.23f;  // ~13-15 deg crisp wrist tilt from current hold!
        if (!tilt_latched_ && tilt_cd_ <= 0.0f && std::max(adx, ady) > 0.07f) {
            if (adx >= ady * 1.15f) {
                hint_dir_ = (dgx > 0.0f) ? 1 : 3;
                hint_amt_ = std::clamp(adx / kTrig, 0.0f, 1.0f);
            } else if (ady >= adx * 1.15f) {
                hint_dir_ = (dgy > 0.0f) ? 2 : 0;
                hint_amt_ = std::clamp(ady / kTrig, 0.0f, 1.0f);
            } else {
                hint_amt_ *= 0.7f;
            }
        } else {
            hint_amt_ = std::max(0.0f, hint_amt_ - dt * 5.0f);
        }

        if (tilt_latched_) {
            // Fast unlatch as soon as wrist relaxes partway back toward neutral!
            if (adx < 0.11f && ady < 0.11f) {
                tilt_latched_ = false;
                latch_hold_s_ = 0.0f;
            } else {
                // If user changed sitting/holding posture and holds steady > 0.65s, auto-recenter!
                float lin = std::fabs(imu.linear_ax) + std::fabs(imu.linear_ay);
                if (lin < 0.12f) {
                    latch_hold_s_ += dt;
                    if (latch_hold_s_ >= 0.65f) {
                        base_gx_ = imu.raw_gx;
                        base_gy_ = imu.raw_gy;
                        tilt_latched_ = false;
                        latch_hold_s_ = 0.0f;
                    }
                } else {
                    latch_hold_s_ = 0.0f;
                }
            }
        } else {
            // Slowly adapt neutral posture baseline when hand is near-steady (never drifts mid-tilt!)
            if (adx < 0.14f && ady < 0.14f && !swiping_) {
                float adapt = std::min(1.0f, dt * 1.5f);
                base_gx_ += (imu.raw_gx - base_gx_) * adapt;
                base_gy_ += (imu.raw_gy - base_gy_) * adapt;
            }

            if (tilt_cd_ <= 0.0f && !swiping_ && (asx >= kTrig || asy >= kTrig)) {
                int dir = -1;
                if (asx > asy * 1.28f) dir = (sx > 0.0f) ? 1 : 3;  // Right : Left
                else if (asy > asx * 1.28f) dir = (sy > 0.0f) ? 2 : 0;  // Down : Up
                if (dir >= 0) {
                    tilt_latched_ = true;
                    latch_hold_s_ = 0.0f;
                    tilt_cd_ = 0.22f;
                    hint_dir_ = dir;
                    hint_amt_ = 1.0f;
                    TryMove(dir);
                }
            }
        }
    }

    void onTouch(const TouchEvent& ev) override {
        if (ev.type == TouchType::DOWN) {
            // Top-right reset pill (x: 360..448, y: 12..60)
            if (ev.x >= 360 && ev.x <= 448 && ev.y >= 12 && ev.y <= 60) {
                ResetGame();
                recenter_req_ = true;
                AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, 1);
                return;
            }
            if (game_over_) {
                ResetGame();
                recenter_req_ = true;
                AudioSfxService::GetInstance().Play(SfxType::BUBBLE_POP);
                return;
            }
            swiping_ = true;
            sx_ = ev.x;
            sy_ = ev.y;
        } else if (ev.type == TouchType::UP && swiping_) {
            swiping_ = false;
            int dx = ev.x - sx_;
            int dy = ev.y - sy_;
            if (std::max(std::abs(dx), std::abs(dy)) >= 34) {
                // Pause tilt briefly & refresh neutral baseline after thumb swipe
                tilt_cd_ = 0.42f;
                recenter_req_ = true;
                if (std::abs(dx) > std::abs(dy)) {
                    TryMove(dx > 0 ? 1 : 3);
                } else {
                    TryMove(dy > 0 ? 2 : 0);
                }
            }
        }
    }

    void onRender(Canvas480& fb) override {
        fb.ClearBlack();
        Rgb pri = UnpackRgb(ctx_.primary_rgb);
        uint16_t pri_be = PackHexBe565(ctx_.primary_rgb);

        // Top sleek HUD: SCORE | BEST | [重开]
        char sb[24], bb[24];
        std::snprintf(sb, sizeof(sb), "%d", score_);
        std::snprintf(bb, sizeof(bb), "HI %d", best_);
        fb.DrawUtf8Text(104, 36, sb, {255, 255, 255}, 255, true);
        fb.DrawUtf8Text(246, 36, bb, {148, 163, 184}, 225, true);
        fb.FillRRectFast(368.0f, 18.0f, 76.0f, 36.0f, 18.0f, PackHexBe565(0x1E293B), 255);
        fb.DrawUtf8Text(406, 36, "重开", {226, 232, 240}, 240, true);

        // Square board container (392 x 392 centered cleanly inside rounded corners!)
        constexpr float kOrgX = 44.0f, kOrgY = 66.0f, kStep = 98.0f, kTile = 88.0f;
        fb.FillRRectFast(kOrgX - 8.0f, kOrgY - 8.0f, 408.0f, 408.0f, 22.0f, PackHexBe565(0x0D1320),
                         255);

        // Subtle glowing edge indicator showing live wrist-tilt direction!
        if (hint_amt_ > 0.12f && hint_dir_ >= 0) {
            uint8_t ha = static_cast<uint8_t>(std::clamp(hint_amt_ * 230.0f, 0.0f, 230.0f));
            float len = 110.0f + hint_amt_ * 170.0f;
            if (hint_dir_ == 0) {
                fb.FillRRectFast(240.0f - len * 0.5f, kOrgY - 12.0f, len, 4.5f, 2.2f, pri_be, ha);
            } else if (hint_dir_ == 2) {
                fb.FillRRectFast(240.0f - len * 0.5f, kOrgY + 400.0f, len, 4.5f, 2.2f, pri_be, ha);
            } else if (hint_dir_ == 3) {
                fb.FillRRectFast(kOrgX - 12.0f, kOrgY + 196.0f - len * 0.5f, 4.5f, len, 2.2f,
                                 pri_be, ha);
            } else if (hint_dir_ == 1) {
                fb.FillRRectFast(kOrgX + 400.0f, kOrgY + 196.0f - len * 0.5f, 4.5f, len, 2.2f,
                                 pri_be, ha);
            }
        }

        for (int r = 0; r < 4; ++r) {
            for (int c = 0; c < 4; ++c) {
                int v = board_[r][c];
                float bx = kOrgX + static_cast<float>(c) * kStep + 5.0f;
                float by = kOrgY + static_cast<float>(r) * kStep + 5.0f;
                if (v == 0) {
                    fb.FillRRectFast(bx, by, kTile, kTile, 15.0f, PackHexBe565(0x161E2E), 255);
                    continue;
                }
                float grow = pop_[r][c] * 6.0f;
                uint32_t bg_hex = TileColorHex(v);
                fb.FillRRectFast(bx - grow, by - grow, kTile + grow * 2.0f, kTile + grow * 2.0f,
                                 15.0f, PackHexBe565(bg_hex), 255);
                char nbuf[12];
                std::snprintf(nbuf, sizeof(nbuf), "%d", v);
                Rgb tc = (v <= 4) ? Rgb{15, 23, 42} : Rgb{255, 255, 255};
                fb.DrawUtf8Text(static_cast<int>(bx + kTile * 0.5f),
                                static_cast<int>(by + kTile * 0.5f), nbuf, tc, 255, true);
            }
        }

        if (game_over_) {
            fb.FillRRectFast(96.0f, 166.0f, 288.0f, 156.0f, 26.0f, PackHexBe565(0x0A0F1C), 240);
            fb.DrawRoundedRectAA(96.0f, 166.0f, 288.0f, 156.0f, 26.0f, 3.0f, pri, 250);
            fb.DrawUtf8Text(240, 218, won_ ? "2048 达成!" : "游戏结束", {255, 255, 255}, 255, true);
            fb.FillRRectFast(172.0f, 252.0f, 136.0f, 42.0f, 21.0f, PackHexBe565(ctx_.primary_rgb),
                             255);
            fb.DrawUtf8Text(240, 273, "再来一局", {8, 12, 20}, 255, true);
        }
    }

private:
    static uint32_t TileColorHex(int v) {
        switch (v) {
            case 2:    return 0xE2E8F0;
            case 4:    return 0xFDE68A;
            case 8:    return 0xFDBA74;
            case 16:   return 0xFB923C;
            case 32:   return 0xF87171;
            case 64:   return 0xEF4444;
            case 128:  return 0xFACC15;
            case 256:  return 0x34D399;
            case 512:  return 0x22D3EE;
            case 1024: return 0x818CF8;
            default:   return 0xEC4899;
        }
    }

    bool IsBoardEmpty() const {
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c)
                if (board_[r][c] != 0) return false;
        return true;
    }

    void ResetGame() {
        std::memset(board_, 0, sizeof(board_));
        std::memset(pop_, 0, sizeof(pop_));
        score_ = 0;
        game_over_ = false;
        won_ = false;
        SpawnTile();
        SpawnTile();
    }

    void SpawnTile() {
        int empties[16];
        int n = 0;
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c)
                if (board_[r][c] == 0) empties[n++] = r * 4 + c;
        if (n == 0) return;
        int idx = empties[esp_random() % n];
        board_[idx / 4][idx % 4] = ((esp_random() % 10) == 0) ? 4 : 2;
        pop_[idx / 4][idx % 4] = 1.0f;
    }

    bool CanMove() const {
        for (int r = 0; r < 4; ++r) {
            for (int c = 0; c < 4; ++c) {
                if (board_[r][c] == 0) return true;
                if (r < 3 && board_[r][c] == board_[r + 1][c]) return true;
                if (c < 3 && board_[r][c] == board_[r][c + 1]) return true;
            }
        }
        return false;
    }

    // dir: 0=Up, 1=Right, 2=Down, 3=Left
    void TryMove(int dir) {
        bool moved = false;
        int max_merged = 0;
        auto slide_line = [&](int* line[4], float* pline[4]) {
            int vals[4]{};
            int n = 0;
            for (int i = 0; i < 4; ++i) {
                if (*line[i] != 0) vals[n++] = *line[i];
            }
            int out[4]{};
            bool merged[4]{};
            int o = 0;
            for (int i = 0; i < n; ++i) {
                if (i + 1 < n && vals[i] == vals[i + 1]) {
                    out[o] = vals[i] * 2;
                    merged[o] = true;
                    score_ += out[o];
                    if (out[o] > max_merged) max_merged = out[o];
                    if (out[o] >= 2048) won_ = true;
                    o++;
                    i++;
                } else {
                    out[o++] = vals[i];
                }
            }
            for (int i = 0; i < 4; ++i) {
                if (*line[i] != out[i]) moved = true;
                *line[i] = out[i];
                if (merged[i]) *pline[i] = 1.0f;
            }
        };

        for (int k = 0; k < 4; ++k) {
            int* ln[4];
            float* pn[4];
            for (int i = 0; i < 4; ++i) {
                int r = (dir == 0) ? i : ((dir == 2) ? (3 - i) : k);
                int c = (dir == 3) ? i : ((dir == 1) ? (3 - i) : k);
                ln[i] = &board_[r][c];
                pn[i] = &pop_[r][c];
            }
            slide_line(ln, pn);
        }

        if (moved) {
            if (score_ > best_) best_ = score_;
            SpawnTile();
            if (max_merged > 0) {
                int note = 0;
                int t = max_merged;
                while (t > 4 && note < 8) { t >>= 1; note++; }
                AudioSfxService::GetInstance().Play(SfxType::HANDPAN_NOTE, note);
            } else {
                AudioSfxService::GetInstance().Play(SfxType::KEY_THOCK_MAHJONG, 0);
            }
            if (!CanMove()) {
                game_over_ = true;
                AudioSfxService::GetInstance().Play(SfxType::WOOD_CLACK, 0);
            }
        }
    }

    ToyContext ctx_{};
    int board_[4][4]{};
    float pop_[4][4]{};
    int score_ = 0;
    int best_ = 0;
    bool game_over_ = false;
    bool won_ = false;
    bool swiping_ = false;
    int sx_ = 0, sy_ = 0;
    bool base_ready_ = false;
    bool recenter_req_ = false;
    float base_gx_ = 0.0f;
    float base_gy_ = 0.0f;
    bool tilt_latched_ = false;
    float latch_hold_s_ = 0.0f;
    float tilt_cd_ = 0.0f;
    int hint_dir_ = -1;
    float hint_amt_ = 0.0f;
};

// ============================================================================
// 28. dungeon_9（地牢九宫格）— 3x3 Single-Player Roguelike Card Crawler!
// Tap adjacent card or swipe to move Hero; fight Monsters, equip Swords, drink Potions,
// detonate Rune Bombs, collect Gold & survive escalating dungeon waves!
// ============================================================================
class Dungeon9Toy : public ToyBase {
public:
    const char* id() const override { return "dungeon_9"; }
    const char* name() const override { return "地牢九宫格"; }
    ToyCategory category() const override { return ToyCategory::GAME; }

    void onEnter(const ToyContext& ctx) override {
        ctx_ = ctx;
        if (hero_hp_ <= 0 || turn_ == 0) StartRun();
    }

    void onUpdate(float dt, const ImuState& /*imu*/, float /*mic_rms*/) override {
        dt = std::clamp(dt, 0.004f, 0.040f);
        if (flash_t_ > 0.0f) flash_t_ = std::max(0.0f, flash_t_ - dt * 4.0f);
        for (int i = 0; i < 9; ++i) {
            if (card_pop_[i] > 0.0f) card_pop_[i] = std::max(0.0f, card_pop_[i] - dt * 5.0f);
        }
    }

    void onTouch(const TouchEvent& ev) override {
        if (ev.type == TouchType::DOWN) {
            if (game_over_) {
                StartRun();
                AudioSfxService::GetInstance().Play(SfxType::SCORE_CHIME);
                return;
            }
            if (ev.x >= 360 && ev.y <= 58) {
                StartRun();
                AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, 0);
                return;
            }
            swiping_ = true;
            sx_ = ev.x;
            sy_ = ev.y;
        } else if (ev.type == TouchType::UP && swiping_) {
            swiping_ = false;
            int dx = ev.x - sx_;
            int dy = ev.y - sy_;
            if (std::max(std::abs(dx), std::abs(dy)) >= 42) {
                int nr = hero_r_, nc = hero_c_;
                if (std::abs(dx) > std::abs(dy)) nc += (dx > 0 ? 1 : -1);
                else nr += (dy > 0 ? 1 : -1);
                TryStepTo(nr, nc);
            } else {
                // Direct tap on an adjacent card!
                int c = (ev.x - 45) / 130;
                int r = (ev.y - 72) / 130;
                if (r >= 0 && r < 3 && c >= 0 && c < 3) {
                    TryStepTo(r, c);
                }
            }
        }
    }

    void onRender(Canvas480& fb) override {
        fb.ClearBlack();

        // Compact top HUD: GOLD | TURN | [重开]
        char gbuf[24], tbuf[20];
        std::snprintf(gbuf, sizeof(gbuf), "G %d", gold_);
        std::snprintf(tbuf, sizeof(tbuf), "T%d", turn_);
        fb.DrawUtf8Text(98, 36, gbuf, {253, 224, 71}, 255, true);
        fb.DrawUtf8Text(240, 36, tbuf, {148, 163, 184}, 230, true);
        fb.FillRRectFast(368.0f, 18.0f, 76.0f, 36.0f, 18.0f, PackHexBe565(0x1E293B), 255);
        fb.DrawUtf8Text(406, 36, "重开", {226, 232, 240}, 240, true);

        constexpr float kOrgX = 45.0f, kOrgY = 72.0f, kStep = 130.0f, kSz = 118.0f;
        for (int r = 0; r < 3; ++r) {
            for (int c = 0; c < 3; ++c) {
                int idx = r * 3 + c;
                const Card& cd = grid_[idx];
                float pop = card_pop_[idx] * 6.0f;
                float x = kOrgX + static_cast<float>(c) * kStep + 6.0f - pop;
                float y = kOrgY + static_cast<float>(r) * kStep + 6.0f - pop;
                float sz = kSz + pop * 2.0f;
                float cx = x + sz * 0.5f, cy = y + sz * 0.5f;

                bool adj = (std::abs(r - hero_r_) + std::abs(c - hero_c_) == 1);
                uint32_t bg = 0x151D2E;
                uint32_t rim = 0x263248;
                if (cd.type == HERO) { bg = 0x0E3A54; rim = 0x38BDF8; }
                else if (cd.type == MONSTER) { bg = 0x3B111B; rim = 0xFB7185; }
                else if (cd.type == WEAPON) { bg = 0x1E293B; rim = 0x60A5FA; }
                else if (cd.type == POTION) { bg = 0x083326; rim = 0x34D399; }
                else if (cd.type == GOLD) { bg = 0x362408; rim = 0xFBBF24; }
                else if (cd.type == RUNE_BOMB) { bg = 0x3A1E08; rim = 0xFB923C; }

                fb.FillRRectFast(x, y, sz, sz, 20.0f, PackHexBe565(bg), 255);
                if (adj || cd.type == HERO) {
                    fb.DrawRoundedRectAA(x, y, sz, sz, 20.0f, cd.type == HERO ? 3.2f : 2.0f,
                                         UnpackRgb(rim), cd.type == HERO ? 255 : 195);
                }

                // Crisp minimalist icon per card type
                if (cd.type == HERO) {
                    // Glowing Knight shield/visor icon
                    fb.FillCircleFast(cx, cy - 8.0f, 22.0f, PackHexBe565(0x38BDF8), 255);
                    fb.FillRRectFast(cx - 14.0f, cy - 15.0f, 28.0f, 10.0f, 4.0f,
                                     PackHexBe565(0x0B0F1A), 255);
                    fb.FillCircleFast(cx - 6.0f, cy - 10.0f, 2.5f, PackHexBe565(0xFFFFFF), 255);
                    fb.FillCircleFast(cx + 6.0f, cy - 10.0f, 2.5f, PackHexBe565(0xFFFFFF), 255);
                    char hp_s[16];
                    std::snprintf(hp_s, sizeof(hp_s), "HP %d", hero_hp_);
                    fb.DrawUtf8Text(static_cast<int>(cx), static_cast<int>(y + sz - 20.0f), hp_s,
                                    {125, 255, 210}, 255, true);
                    if (weapon_ > 0) {
                        char ws[24];
                        std::snprintf(ws, sizeof(ws), "剑%d", weapon_);
                        fb.DrawUtf8Text(static_cast<int>(x + sz - 26.0f), static_cast<int>(y + 20.0f),
                                        ws, {147, 197, 253}, 255, true);
                    }
                } else if (cd.type == MONSTER) {
                    // Fierce glowing monster silhouette
                    fb.FillCircleFast(cx, cy - 6.0f, 22.0f, PackHexBe565(0xFB7185), 255);
                    fb.DrawCapsuleFast(cx - 14.0f, cy - 26.0f, cx - 8.0f, cy - 16.0f, 3.0f,
                                       PackHexBe565(0xFDA4AF), 255);
                    fb.DrawCapsuleFast(cx + 14.0f, cy - 26.0f, cx + 8.0f, cy - 16.0f, 3.0f,
                                       PackHexBe565(0xFDA4AF), 255);
                    fb.FillCircleFast(cx - 8.0f, cy - 9.0f, 3.8f, PackHexBe565(0x14080E), 255);
                    fb.FillCircleFast(cx + 8.0f, cy - 9.0f, 3.8f, PackHexBe565(0x14080E), 255);
                    char vs[24];
                    std::snprintf(vs, sizeof(vs), "%d", cd.val);
                    fb.DrawUtf8Text(static_cast<int>(cx), static_cast<int>(y + sz - 20.0f), vs,
                                    {254, 205, 211}, 255, true);
                } else if (cd.type == WEAPON) {
                    // Diagonal luminous blade
                    fb.DrawCapsuleFast(cx - 16.0f, cy + 10.0f, cx + 16.0f, cy - 22.0f, 4.5f,
                                       PackHexBe565(0x93C5FD), 255);
                    fb.DrawCapsuleFast(cx - 14.0f, cy - 4.0f, cx + 2.0f, cy + 12.0f, 3.5f,
                                       PackHexBe565(0xFBBF24), 255);
                    char vs[24];
                    std::snprintf(vs, sizeof(vs), "剑 %d", cd.val);
                    fb.DrawUtf8Text(static_cast<int>(cx), static_cast<int>(y + sz - 20.0f), vs,
                                    {147, 197, 253}, 255, true);
                } else if (cd.type == POTION) {
                    // Emerald healing flask
                    fb.FillCircleFast(cx, cy - 2.0f, 18.0f, PackHexBe565(0x34D399), 255);
                    fb.FillRRectFast(cx - 6.0f, cy - 28.0f, 12.0f, 12.0f, 3.0f,
                                     PackHexBe565(0xA7F3D0), 255);
                    fb.FillCircleFast(cx - 6.0f, cy - 6.0f, 4.0f, PackHexBe565(0xFFFFFF), 190);
                    char vs[24];
                    std::snprintf(vs, sizeof(vs), "+%d", cd.val);
                    fb.DrawUtf8Text(static_cast<int>(cx), static_cast<int>(y + sz - 20.0f), vs,
                                    {110, 231, 183}, 255, true);
                } else if (cd.type == GOLD) {
                    // Gleaming gold coin medallion
                    fb.FillCircleFast(cx, cy - 6.0f, 20.0f, PackHexBe565(0xFBBF24), 255);
                    fb.DrawRingFast(cx, cy - 6.0f, 14.0f, 2.2f, PackHexBe565(0xFEF08A), 235);
                    char vs[24];
                    std::snprintf(vs, sizeof(vs), "+%d", cd.val);
                    fb.DrawUtf8Text(static_cast<int>(cx), static_cast<int>(y + sz - 20.0f), vs,
                                    {254, 240, 138}, 255, true);
                } else if (cd.type == RUNE_BOMB) {
                    // Tactical Rune Bomb (blasts adjacent monsters!)
                    fb.FillCircleFast(cx, cy - 4.0f, 18.0f, PackHexBe565(0xF97316), 255);
                    fb.DrawStarFast(cx, cy - 4.0f, 12.0f, 5.0f, 0.0f, PackHexBe565(0xFEF08A));
                    char vs[24];
                    std::snprintf(vs, sizeof(vs), "爆 %d", cd.val);
                    fb.DrawUtf8Text(static_cast<int>(cx), static_cast<int>(y + sz - 20.0f), vs,
                                    {253, 186, 116}, 255, true);
                }
            }
        }

        if (flash_t_ > 0.05f) {
            fb.DrawScreenBezelGlow(0.0f, 104.0f, 14.0f, flash_col_,
                                   static_cast<uint8_t>(flash_t_ * 200.0f));
        }

        if (game_over_) {
            fb.FillRRectFast(86.0f, 150.0f, 308.0f, 182.0f, 26.0f, PackHexBe565(0x0A0E1B), 245);
            fb.DrawRoundedRectAA(86.0f, 150.0f, 308.0f, 182.0f, 26.0f, 3.0f, {251, 113, 133}, 250);
            char sb[48], bb[32];
            std::snprintf(sb, sizeof(sb), "金币 %d · %d回合", gold_, turn_);
            std::snprintf(bb, sizeof(bb), "最高 %d", best_gold_);
            fb.DrawUtf8Text(240, 200, sb, {255, 255, 255}, 255, true);
            fb.DrawUtf8Text(240, 240, bb, {253, 224, 71}, 240, true);
            fb.FillRRectFast(172.0f, 270.0f, 136.0f, 40.0f, 20.0f, PackHexBe565(0x38BDF8), 255);
            fb.DrawUtf8Text(240, 290, "重新探索", {8, 12, 20}, 255, true);
        }
    }

private:
    enum CardType : uint8_t { HERO = 0, MONSTER, WEAPON, POTION, GOLD, RUNE_BOMB };
    struct Card {
        CardType type = GOLD;
        int val = 1;
    };

    Card RollCard() const {
        int tier = std::min(8, turn_ / 7);
        uint32_t r = esp_random() % 100;
        if (r < 42) {
            return {MONSTER, 2 + tier + static_cast<int>(esp_random() % (3 + tier / 2))};
        } else if (r < 62) {
            return {GOLD, 2 + tier + static_cast<int>(esp_random() % 4)};
        } else if (r < 78) {
            return {WEAPON, 3 + tier + static_cast<int>(esp_random() % 4)};
        } else if (r < 92) {
            return {POTION, 3 + static_cast<int>(esp_random() % 4)};
        } else {
            return {RUNE_BOMB, 4 + tier};
        }
    }

    void StartRun() {
        hero_r_ = 1;
        hero_c_ = 1;
        hero_hp_ = kMaxHp;
        weapon_ = 4;
        gold_ = 0;
        turn_ = 1;
        game_over_ = false;
        flash_t_ = 0.0f;
        for (int i = 0; i < 9; ++i) {
            grid_[i] = (i == 4) ? Card{HERO, hero_hp_} : RollCard();
            card_pop_[i] = 0.8f;
        }
    }

    void TryStepTo(int nr, int nc) {
        if (nr < 0 || nr >= 3 || nc < 0 || nc >= 3) return;
        if (std::abs(nr - hero_r_) + std::abs(nc - hero_c_) != 1) return;

        int old_idx = hero_r_ * 3 + hero_c_;
        int new_idx = nr * 3 + nc;
        Card target = grid_[new_idx];

        if (target.type == MONSTER) {
            int dmg = target.val;
            if (weapon_ > 0) {
                int absorbed = std::min(weapon_, dmg);
                weapon_ -= absorbed;
                dmg -= absorbed;
            }
            if (dmg > 0) {
                hero_hp_ -= dmg;
                flash_col_ = PackHexBe565(0xFB7185);
                flash_t_ = 1.0f;
                AudioSfxService::GetInstance().Play(SfxType::DRUM_KICK);
            } else {
                flash_col_ = PackHexBe565(0x38BDF8);
                flash_t_ = 0.7f;
                AudioSfxService::GetInstance().Play(SfxType::KEY_CLICK_BLUE, 0);
            }
            if (hero_hp_ <= 0) {
                hero_hp_ = 0;
                game_over_ = true;
                if (gold_ > best_gold_) best_gold_ = gold_;
                AudioSfxService::GetInstance().Play(SfxType::SINGING_BOWL);
                return;
            }
            // Slaying a monster grants gold bonus!
            gold_ += std::max(1, target.val / 2);
        } else if (target.type == WEAPON) {
            weapon_ = std::max(weapon_, target.val);
            AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, 2);
        } else if (target.type == POTION) {
            hero_hp_ = std::min(kMaxHp, hero_hp_ + target.val);
            flash_col_ = PackHexBe565(0x34D399);
            flash_t_ = 0.7f;
            AudioSfxService::GetInstance().Play(SfxType::WATER_BUBBLE);
        } else if (target.type == GOLD) {
            gold_ += target.val;
            AudioSfxService::GetInstance().Play(SfxType::SCORE_CHIME);
        } else if (target.type == RUNE_BOMB) {
            // Blasts all orthogonal neighbors! Monsters killed turn into Gold!
            static constexpr int kDr[4] = {-1, 1, 0, 0};
            static constexpr int kDc[4] = {0, 0, -1, 1};
            for (int d = 0; d < 4; ++d) {
                int ar = nr + kDr[d], ac = nc + kDc[d];
                if (ar < 0 || ar >= 3 || ac < 0 || ac >= 3) continue;
                int aidx = ar * 3 + ac;
                if (grid_[aidx].type == MONSTER) {
                    grid_[aidx].val -= target.val;
                    card_pop_[aidx] = 1.0f;
                    if (grid_[aidx].val <= 0) {
                        grid_[aidx] = {GOLD, 3};
                    }
                }
            }
            flash_col_ = PackHexBe565(0xF97316);
            flash_t_ = 1.0f;
            AudioSfxService::GetInstance().Play(SfxType::DRUM_SNARE);
        }

        // Move Hero into new cell & deal fresh dungeon card behind Hero
        hero_r_ = nr;
        hero_c_ = nc;
        grid_[new_idx] = {HERO, hero_hp_};
        grid_[old_idx] = RollCard();
        card_pop_[new_idx] = 1.0f;
        card_pop_[old_idx] = 0.9f;
        turn_++;
        if (gold_ > best_gold_) best_gold_ = gold_;
    }

    static constexpr int kMaxHp = 12;
    ToyContext ctx_{};
    std::array<Card, 9> grid_{};
    std::array<float, 9> card_pop_{};
    int hero_r_ = 1, hero_c_ = 1;
    int hero_hp_ = kMaxHp;
    int weapon_ = 4;
    int gold_ = 0, best_gold_ = 0;
    int turn_ = 0;
    bool game_over_ = false;
    bool swiping_ = false;
    int sx_ = 0, sy_ = 0;
    float flash_t_ = 0.0f;
    uint16_t flash_col_ = 0;
};

// ============================================================================
// 29. lock_pick（极简开锁）— Pop-the-Lock Precision Timing Chronograph!
// Minimalist Apple Watch circular lock ring, razor-sharp sweeping needle, glowing target dot,
// instant direction reversal on hit, escalating levels & satisfying unlock burst!
// ============================================================================
class LockPickToy : public ToyBase {
public:
    const char* id() const override { return "lock_pick"; }
    const char* name() const override { return "极简开锁"; }
    ToyCategory category() const override { return ToyCategory::GAME; }

    void onEnter(const ToyContext& ctx) override {
        ctx_ = ctx;
        StartLevel(level_);
    }

    void onUpdate(float dt, const ImuState& /*imu*/, float /*mic_rms*/) override {
        dt = std::clamp(dt, 0.004f, 0.033f);
        if (flash_t_ > 0.0f) flash_t_ = std::max(0.0f, flash_t_ - dt * 3.2f);
        if (win_pause_ > 0.0f) {
            win_pause_ -= dt;
            if (win_pause_ <= 0.0f) {
                level_++;
                if (level_ > best_level_) best_level_ = level_;
                StartLevel(level_);
            }
            return;
        }
        if (miss_pause_ > 0.0f) {
            miss_pause_ -= dt;
            if (miss_pause_ <= 0.0f) StartLevel(level_);
            return;
        }

        // Smooth sweeping needle (speed scales cleanly with level)
        float speed = (2.15f + std::min(level_, 18) * 0.14f) * static_cast<float>(dir_);
        needle_a_ += speed * dt;
        while (needle_a_ >= kTwoPi) needle_a_ -= kTwoPi;
        while (needle_a_ < 0.0f) needle_a_ += kTwoPi;

        // Detect if player completely passed the target without tapping -> auto-miss!
        float diff = AngleDiff(needle_a_, target_a_);
        if (armed_ && std::fabs(diff) < 0.18f) {
            entered_zone_ = true;
        } else if (entered_zone_ && std::fabs(diff) > hit_tol_ + 0.16f) {
            TriggerMiss();
        }
    }

    void onTouch(const TouchEvent& ev) override {
        if (ev.type != TouchType::DOWN) return;
        if (win_pause_ > 0.0f || miss_pause_ > 0.0f) return;

        float diff = std::fabs(AngleDiff(needle_a_, target_a_));
        if (diff <= hit_tol_) {
            // Precision HIT!
            remaining_--;
            flash_col_ = PackHexBe565(0x34D399);
            flash_t_ = 1.0f;
            if (remaining_ <= 0) {
                win_pause_ = 0.72f;
                AudioSfxService::GetInstance().Play(SfxType::SCORE_CHIME);
            } else {
                dir_ = -dir_;
                SpawnNextTarget();
                AudioSfxService::GetInstance().Play(SfxType::HANDPAN_NOTE,
                                                    std::min(8, (level_ + remaining_) % 9));
            }
        } else {
            TriggerMiss();
        }
    }

    void onRender(Canvas480& fb) override {
        fb.ClearBlack();
        Rgb pri = UnpackRgb(ctx_.primary_rgb);
        uint16_t pri_be = PackHexBe565(ctx_.primary_rgb);

        float cx = 240.0f, cy = 250.0f, R = 154.0f;
        if (miss_pause_ > 0.0f) {
            cx += std::sin(miss_pause_ * 55.0f) * 8.0f;
        }

        // Minimalist padlock shackle arch above dial (pops upward when unlocked!)
        float shackle_lift = (win_pause_ > 0.0f) ? 24.0f : 0.0f;
        uint16_t shackle_c = (win_pause_ > 0.0f) ? PackHexBe565(0x34D399) : PackHexBe565(0x475569);
        fb.DrawRingArcFast(cx, 102.0f - shackle_lift, 48.0f, kPi, kTwoPi, 12.0f, shackle_c, 255);

        // Main circular lock track
        fb.FillCircleFast(cx, cy, R - 18.0f, PackHexBe565(0x070B12), 255);
        fb.DrawRingFast(cx, cy, R, 26.0f, PackHexBe565(0x182132), 255);
        if (flash_t_ > 0.05f) {
            fb.DrawRingFast(cx, cy, R + 16.0f, 4.0f, flash_col_,
                            static_cast<uint8_t>(flash_t_ * 220.0f));
        }

        // Glowing golden-emerald target dot on ring
        if (win_pause_ <= 0.0f) {
            float tx = cx + std::cos(target_a_) * R;
            float ty = cy + std::sin(target_a_) * R;
            fb.FillCircleFast(tx, ty, 13.5f, PackHexBe565(0xFBBF24), 255);
            fb.FillCircleFast(tx, ty, 6.5f, PackHexBe565(0xFEF9C3), 255);
        }

        // Razor-sharp sweeping needle bar across ring thickness
        float nx0 = cx + std::cos(needle_a_) * (R - 20.0f);
        float ny0 = cy + std::sin(needle_a_) * (R - 20.0f);
        float nx1 = cx + std::cos(needle_a_) * (R + 20.0f);
        float ny1 = cy + std::sin(needle_a_) * (R + 20.0f);
        uint16_t ncol = (miss_pause_ > 0.0f) ? PackHexBe565(0xFB7185) : pri_be;
        fb.DrawCapsuleFast(nx0, ny0, nx1, ny1, 6.0f, ncol, 255);
        fb.DrawCapsuleFast(nx0, ny0, nx1, ny1, 2.4f, PackHexBe565(0xFFFFFF), 240);

        // Giant remaining hits count centered inside dial + subtle LV badge
        char rbuf[16], lbuf[20];
        std::snprintf(rbuf, sizeof(rbuf), "%d", std::max(0, remaining_));
        std::snprintf(lbuf, sizeof(lbuf), "LV %d", level_);
        fb.DrawWatchDigits(cx, cy - 4.0f, rbuf, 76.0f, 9.0f,
                           (win_pause_ > 0.0f) ? Rgb{52, 211, 153} : Rgb{255, 255, 255}, pri, 255);
        fb.DrawUtf8Text(static_cast<int>(cx), static_cast<int>(cy + 64.0f), lbuf,
                        {148, 163, 184}, 235, true);
    }

private:
    static float AngleDiff(float a, float b) {
        float d = a - b;
        while (d > kPi) d -= kTwoPi;
        while (d < -kPi) d += kTwoPi;
        return d;
    }

    void StartLevel(int lv) {
        remaining_ = lv + 2;
        hit_tol_ = std::max(0.16f, 0.27f - lv * 0.008f);
        needle_a_ = -kPi * 0.5f;
        dir_ = 1;
        win_pause_ = 0.0f;
        miss_pause_ = 0.0f;
        SpawnNextTarget();
    }

    void SpawnNextTarget() {
        float delta = RandRange(1.05f, 3.60f) * static_cast<float>(dir_);
        target_a_ = needle_a_ + delta;
        while (target_a_ >= kTwoPi) target_a_ -= kTwoPi;
        while (target_a_ < 0.0f) target_a_ += kTwoPi;
        entered_zone_ = false;
        armed_ = true;
    }

    void TriggerMiss() {
        miss_pause_ = 0.55f;
        flash_col_ = PackHexBe565(0xFB7185);
        flash_t_ = 1.0f;
        AudioSfxService::GetInstance().Play(SfxType::WOOD_CLACK, 0);
    }

    ToyContext ctx_{};
    int level_ = 1;
    int best_level_ = 1;
    int remaining_ = 3;
    int dir_ = 1;
    float needle_a_ = -kPi * 0.5f;
    float target_a_ = 1.2f;
    float hit_tol_ = 0.26f;
    bool armed_ = true;
    bool entered_zone_ = false;
    float win_pause_ = 0.0f;
    float miss_pause_ = 0.0f;
    float flash_t_ = 0.0f;
    uint16_t flash_col_ = 0;
};

// ============================================================================
// 30. lights_out（熄灯矩阵）— 5x5 Pure Logic Neon-Crystal XOR Puzzle!
// Guaranteed-solvable level generator, crisp flip pop animations, move counter & reset!
// ============================================================================
class LightsOutToy : public ToyBase {
public:
    const char* id() const override { return "lights_out"; }
    const char* name() const override { return "熄灯矩阵"; }
    ToyCategory category() const override { return ToyCategory::GAME; }

    void onEnter(const ToyContext& ctx) override {
        ctx_ = ctx;
        if (!inited_) {
            inited_ = true;
            GenerateLevel(level_);
        }
    }

    void onUpdate(float dt, const ImuState& /*imu*/, float /*mic_rms*/) override {
        dt = std::clamp(dt, 0.004f, 0.040f);
        for (int i = 0; i < 25; ++i) {
            if (pop_[i] > 0.0f) pop_[i] = std::max(0.0f, pop_[i] - dt * 5.5f);
        }
        if (win_t_ > 0.0f) {
            win_t_ -= dt;
            if (win_t_ <= 0.0f) {
                level_++;
                GenerateLevel(level_);
            }
        }
    }

    void onTouch(const TouchEvent& ev) override {
        if (ev.type != TouchType::DOWN || win_t_ > 0.0f) return;
        // Top-right reset pill
        if (ev.x >= 358 && ev.y <= 58) {
            std::memcpy(cells_, initial_, sizeof(cells_));
            moves_ = 0;
            AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, 0);
            return;
        }
        // 5x5 Grid (org = (55, 76), step = 74)
        int c = (ev.x - 55) / 74;
        int r = (ev.y - 76) / 74;
        if (r >= 0 && r < 5 && c >= 0 && c < 5) {
            ToggleCross(cells_, r, c, true);
            moves_++;
            AudioSfxService::GetInstance().Play(SfxType::KEY_THOCK_MAHJONG, (r + c) & 1);
            if (IsAllOff()) {
                win_t_ = 0.85f;
                AudioSfxService::GetInstance().Play(SfxType::SCORE_CHIME);
            }
        }
    }

    void onRender(Canvas480& fb) override {
        fb.ClearBlack();
        Rgb pri = UnpackRgb(ctx_.primary_rgb);
        uint16_t on_be = PackHexBe565(ctx_.primary_rgb);
        Rgb core = LerpRgb(pri, {255, 255, 255}, 0.55f);
        uint16_t core_be = PackBe565(core.r, core.g, core.b);

        // Top minimal HUD: LV | MOVES | [重来]
        char lb[16], mb[20];
        std::snprintf(lb, sizeof(lb), "LV %02d", level_);
        std::snprintf(mb, sizeof(mb), "%d 步", moves_);
        fb.DrawUtf8Text(104, 38, lb, {255, 255, 255}, 255, true);
        fb.DrawUtf8Text(240, 38, mb, {148, 163, 184}, 235, true);
        fb.FillRRectFast(364.0f, 20.0f, 76.0f, 36.0f, 18.0f, PackHexBe565(0x1E293B), 255);
        fb.DrawUtf8Text(402, 38, "重来", {226, 232, 240}, 240, true);

        constexpr float kOrgX = 55.0f, kOrgY = 76.0f, kStep = 74.0f, kSz = 64.0f;
        for (int r = 0; r < 5; ++r) {
            for (int c = 0; c < 5; ++c) {
                int idx = r * 5 + c;
                float p = pop_[idx] * 4.5f;
                float x = kOrgX + static_cast<float>(c) * kStep + 5.0f - p;
                float y = kOrgY + static_cast<float>(r) * kStep + 5.0f - p;
                float sz = kSz + p * 2.0f;
                if (cells_[idx]) {
                    fb.FillRRectFast(x, y, sz, sz, 15.0f, on_be, 255);
                    fb.FillRRectFast(x + 12.0f, y + 12.0f, sz - 24.0f, sz - 24.0f, 8.0f, core_be,
                                     215);
                } else {
                    fb.FillRRectFast(x, y, sz, sz, 15.0f, PackHexBe565(0x141B2A), 255);
                }
            }
        }

        if (win_t_ > 0.0f) {
            float rad = (1.0f - win_t_ / 0.85f) * 240.0f + 30.0f;
            fb.DrawRingFast(240.0f, 260.0f, rad, 8.0f, PackHexBe565(0x34D399),
                            static_cast<uint8_t>((win_t_ / 0.85f) * 240.0f));
        }
    }

private:
    void ToggleCross(bool* grid, int r, int c, bool anim) {
        static constexpr int kDr[5] = {0, -1, 1, 0, 0};
        static constexpr int kDc[5] = {0, 0, 0, -1, 1};
        for (int i = 0; i < 5; ++i) {
            int nr = r + kDr[i], nc = c + kDc[i];
            if (nr >= 0 && nr < 5 && nc >= 0 && nc < 5) {
                grid[nr * 5 + nc] = !grid[nr * 5 + nc];
                if (anim) pop_[nr * 5 + nc] = 1.0f;
            }
        }
    }

    bool IsAllOff() const {
        for (int i = 0; i < 25; ++i)
            if (cells_[i]) return false;
        return true;
    }

    void GenerateLevel(int lv) {
        std::memset(cells_, 0, sizeof(cells_));
        std::memset(pop_, 0, sizeof(pop_));
        int clicks = std::min(12, 2 + lv);
        bool used[25]{};
        for (int k = 0; k < clicks; ++k) {
            int idx = static_cast<int>(esp_random() % 25);
            for (int tries = 0; tries < 25 && used[idx]; ++tries) idx = (idx + 1) % 25;
            used[idx] = true;
            ToggleCross(cells_, idx / 5, idx % 5, false);
        }
        if (IsAllOff()) ToggleCross(cells_, 2, 2, false);
        std::memcpy(initial_, cells_, sizeof(cells_));
        moves_ = 0;
        win_t_ = 0.0f;
    }

    ToyContext ctx_{};
    bool inited_ = false;
    bool cells_[25]{};
    bool initial_[25]{};
    float pop_[25]{};
    int level_ = 1;
    int moves_ = 0;
    float win_t_ = 0.0f;
};

// ============================================================================
// 31. simon_says（音律记忆）— 4-Quadrant Illuminated Acoustic Ring Memory Game!
// Watch & listen to the escalating Handpan melody sequence, then repeat it back!
// ============================================================================
class SimonSaysToy : public ToyBase {
public:
    const char* id() const override { return "simon_says"; }
    const char* name() const override { return "音律记忆"; }
    ToyCategory category() const override { return ToyCategory::GAME; }

    void onEnter(const ToyContext& ctx) override {
        ctx_ = ctx;
        StartNewGame();
    }

    void onUpdate(float dt, const ImuState& /*imu*/, float /*mic_rms*/) override {
        dt = std::clamp(dt, 0.004f, 0.040f);
        for (float& g : quad_glow_) g = std::max(0.0f, g - dt * 3.4f);

        if (phase_ == SHOWING) {
            step_t_ -= dt;
            if (step_t_ <= 0.0f) {
                if (show_idx_ < static_cast<int>(seq_.size())) {
                    int q = seq_[show_idx_++];
                    quad_glow_[q] = 1.0f;
                    AudioSfxService::GetInstance().Play(SfxType::HANDPAN_NOTE, kNotes[q]);
                    step_t_ = std::max(0.32f, 0.62f - static_cast<float>(seq_.size()) * 0.022f);
                } else {
                    phase_ = INPUT;
                    input_idx_ = 0;
                }
            }
        } else if (phase_ == NEXT_ROUND_PAUSE) {
            step_t_ -= dt;
            if (step_t_ <= 0.0f) {
                seq_.push_back(static_cast<uint8_t>(esp_random() % 4));
                phase_ = SHOWING;
                show_idx_ = 0;
                step_t_ = 0.25f;
            }
        }
    }

    void onTouch(const TouchEvent& ev) override {
        if (ev.type != TouchType::DOWN) return;
        if (phase_ == GAME_OVER) {
            StartNewGame();
            return;
        }
        if (phase_ != INPUT) return;

        float dx = static_cast<float>(ev.x) - 240.0f;
        float dy = static_cast<float>(ev.y) - 240.0f;
        float dist = std::hypot(dx, dy);
        if (dist < 62.0f) return;

        // 0: Top-Left, 1: Top-Right, 2: Bottom-Right, 3: Bottom-Left
        int q = 0;
        if (dx < 0.0f && dy < 0.0f) q = 0;
        else if (dx >= 0.0f && dy < 0.0f) q = 1;
        else if (dx >= 0.0f && dy >= 0.0f) q = 2;
        else q = 3;

        quad_glow_[q] = 1.0f;
        if (q == seq_[input_idx_]) {
            AudioSfxService::GetInstance().Play(SfxType::HANDPAN_NOTE, kNotes[q]);
            input_idx_++;
            if (input_idx_ >= static_cast<int>(seq_.size())) {
                int cleared = static_cast<int>(seq_.size());
                if (cleared > best_round_) best_round_ = cleared;
                phase_ = NEXT_ROUND_PAUSE;
                step_t_ = 0.58f;
            }
        } else {
            phase_ = GAME_OVER;
            AudioSfxService::GetInstance().Play(SfxType::DRUM_KICK);
        }
    }

    void onRender(Canvas480& fb) override {
        fb.ClearBlack();
        constexpr float cx = 240.0f, cy = 240.0f, R = 152.0f;
        // 4 jewel quadrants with clean angular gaps
        static constexpr float kStarts[4] = {kPi + 0.07f, 1.5f * kPi + 0.07f, 0.07f,
                                             0.5f * kPi + 0.07f};
        static constexpr float kEnds[4] = {1.5f * kPi - 0.07f, kTwoPi - 0.07f,
                                           0.5f * kPi - 0.07f, kPi - 0.07f};

        for (int q = 0; q < 4; ++q) {
            float g = quad_glow_[q];
            Rgb base = UnpackRgb(kCols[q]);
            Rgb lit = LerpRgb(ScaleRgb(base, 0.28f), LerpRgb(base, {255, 255, 255}, 0.35f), g);
            fb.DrawRingArcFast(cx, cy, R, kStarts[q], kEnds[q], 64.0f + g * 8.0f,
                               PackBe565(lit.r, lit.g, lit.b), 255);
        }

        // Center dark sapphire medallion
        fb.FillCircleFast(cx, cy, 82.0f, PackHexBe565(0x0B101D), 255);
        uint16_t ring_c = (phase_ == GAME_OVER)
                              ? PackHexBe565(0xFB7185)
                              : ((phase_ == INPUT) ? PackHexBe565(0x34D399) : PackHexBe565(0x475569));
        fb.DrawRingFast(cx, cy, 82.0f, 4.0f, ring_c, 255);

        char rbuf[16];
        if (phase_ == GAME_OVER) {
            std::snprintf(rbuf, sizeof(rbuf), "BEST %d", best_round_);
            fb.DrawUtf8Text(240, 224, rbuf, {253, 224, 71}, 250, true);
            fb.DrawUtf8Text(240, 260, "重来", {255, 255, 255}, 255, true);
        } else {
            std::snprintf(rbuf, sizeof(rbuf), "%u", static_cast<unsigned>(seq_.size()));
            fb.DrawWatchDigits(cx, cy - 2.0f, rbuf, 54.0f, 7.5f, {255, 255, 255},
                               UnpackRgb(ctx_.primary_rgb), 255);
        }
    }

private:
    enum Phase : uint8_t { SHOWING = 0, INPUT, NEXT_ROUND_PAUSE, GAME_OVER };
    static constexpr uint32_t kCols[4] = {0x34D399, 0x38BDF8, 0xFBBF24, 0xFB7185};
    static constexpr int kNotes[4] = {2, 4, 6, 8};

    void StartNewGame() {
        seq_.clear();
        seq_.push_back(static_cast<uint8_t>(esp_random() % 4));
        quad_glow_.fill(0.0f);
        phase_ = SHOWING;
        show_idx_ = 0;
        input_idx_ = 0;
        step_t_ = 0.45f;
    }

    ToyContext ctx_{};
    Phase phase_ = SHOWING;
    std::vector<uint8_t> seq_;
    std::array<float, 4> quad_glow_{};
    int show_idx_ = 0;
    int input_idx_ = 0;
    int best_round_ = 0;
    float step_t_ = 0.0f;
};

// ============================================================================
// 32. bop_it（体感指令机）— EggoBox Signature Full-Sensor Arcade Show!
// Chains 4 instant actions (戳一下 / 左歪 / 右歪 / 摇一摇) with escalating tempo ring!
// ============================================================================
class BopItToy : public ToyBase {
public:
    const char* id() const override { return "bop_it"; }
    const char* name() const override { return "体感指令机"; }
    ToyCategory category() const override { return ToyCategory::GAME; }

    void onEnter(const ToyContext& ctx) override {
        ctx_ = ctx;
        StartGame();
    }

    void onUpdate(float dt, const ImuState& imu, float /*mic_rms*/) override {
        dt = std::clamp(dt, 0.004f, 0.040f);
        if (flash_t_ > 0.0f) flash_t_ = std::max(0.0f, flash_t_ - dt * 3.8f);
        if (game_over_) return;

        if (inter_t_ > 0.0f) {
            inter_t_ -= dt;
            if (inter_t_ <= 0.0f) PickNextCmd();
            return;
        }

        // Wait for brief arming settle after previous command
        if (arm_t_ > 0.0f) {
            arm_t_ -= dt;
            return;
        }

        remain_s_ -= dt;
        if (remain_s_ <= 0.0f) {
            TriggerFail();
            return;
        }

        // Evaluate motion commands cleanly
        if (cmd_ == CMD_LEFT && imu.gravity_x < -0.56f) {
            TriggerPass();
        } else if (cmd_ == CMD_RIGHT && imu.gravity_x > 0.56f) {
            TriggerPass();
        } else if (cmd_ == CMD_SHAKE && imu.is_shaking && imu.shake_intensity > 0.28f) {
            TriggerPass();
        } else if (cmd_ == CMD_LEFT && imu.gravity_x > 0.65f) {
            TriggerFail();
        } else if (cmd_ == CMD_RIGHT && imu.gravity_x < -0.65f) {
            TriggerFail();
        }
    }

    void onTouch(const TouchEvent& ev) override {
        if (ev.type != TouchType::DOWN) return;
        if (game_over_) {
            StartGame();
            return;
        }
        if (inter_t_ > 0.0f || arm_t_ > 0.0f) return;

        if (cmd_ == CMD_TAP) {
            TriggerPass();
        } else {
            TriggerFail();
        }
    }

    void onRender(Canvas480& fb) override {
        fb.ClearBlack();
        uint32_t hex = kCmdHex[cmd_];
        Rgb acc = UnpackRgb(hex);
        uint16_t acc_be = PackHexBe565(hex);

        if (flash_t_ > 0.04f) {
            fb.DrawScreenBezelGlow(0.0f, 104.0f, 16.0f, flash_col_,
                                   static_cast<uint8_t>(flash_t_ * 225.0f));
        }

        // Outer circular countdown ring
        constexpr float cx = 240.0f, cy = 240.0f, R = 176.0f;
        fb.DrawRingFast(cx, cy, R, 12.0f, PackHexBe565(0x161E2E), 255);
        if (!game_over_ && inter_t_ <= 0.0f) {
            float prog = std::clamp(remain_s_ / std::max(0.1f, limit_s_), 0.0f, 1.0f);
            if (prog > 0.01f) {
                fb.DrawRingArcFast(cx, cy, R, -kPi * 0.5f, -kPi * 0.5f + kTwoPi * prog, 12.0f,
                                   acc_be, 255);
            }
        }

        // Top score counter
        char sbuf[16];
        std::snprintf(sbuf, sizeof(sbuf), "%d", score_);
        fb.DrawUtf8Text(240, 114, sbuf, {226, 232, 240}, 240, true);

        if (game_over_) {
            char bbuf[24];
            std::snprintf(bbuf, sizeof(bbuf), "BEST %d", best_);
            fb.DrawUtf8Text(240, 214, "节奏中断", {251, 113, 133}, 255, true);
            fb.DrawUtf8Text(240, 258, bbuf, {253, 224, 71}, 245, true);
            fb.FillRRectFast(172.0f, 294.0f, 136.0f, 44.0f, 22.0f, PackHexBe565(ctx_.primary_rgb),
                             255);
            fb.DrawUtf8Text(240, 316, "再来一局", {8, 12, 20}, 255, true);
            return;
        }

        // Bold unmistakable minimalist command glyph + 1-word label!
        if (inter_t_ <= 0.0f) {
            if (cmd_ == CMD_TAP) {
                fb.DrawRingFast(cx, cy - 16.0f, 46.0f, 5.0f, acc_be, 220);
                fb.FillCircleFast(cx, cy - 16.0f, 24.0f, acc_be, 255);
            } else if (cmd_ == CMD_LEFT) {
                fb.DrawCapsuleFast(cx + 38.0f, cy - 16.0f, cx - 34.0f, cy - 16.0f, 7.0f, acc_be,
                                   255);
                fb.DrawCapsuleFast(cx - 34.0f, cy - 16.0f, cx - 4.0f, cy - 46.0f, 7.0f, acc_be,
                                   255);
                fb.DrawCapsuleFast(cx - 34.0f, cy - 16.0f, cx - 4.0f, cy + 14.0f, 7.0f, acc_be,
                                   255);
            } else if (cmd_ == CMD_RIGHT) {
                fb.DrawCapsuleFast(cx - 38.0f, cy - 16.0f, cx + 34.0f, cy - 16.0f, 7.0f, acc_be,
                                   255);
                fb.DrawCapsuleFast(cx + 34.0f, cy - 16.0f, cx + 4.0f, cy - 46.0f, 7.0f, acc_be,
                                   255);
                fb.DrawCapsuleFast(cx + 34.0f, cy - 16.0f, cx + 4.0f, cy + 14.0f, 7.0f, acc_be,
                                   255);
            } else if (cmd_ == CMD_SHAKE) {
                // Bold dynamic zig-zag shake wave
                fb.DrawCapsuleFast(cx - 46.0f, cy - 16.0f, cx - 22.0f, cy - 42.0f, 6.5f, acc_be,
                                   255);
                fb.DrawCapsuleFast(cx - 22.0f, cy - 42.0f, cx + 2.0f, cy + 10.0f, 6.5f, acc_be,
                                   255);
                fb.DrawCapsuleFast(cx + 2.0f, cy + 10.0f, cx + 26.0f, cy - 42.0f, 6.5f, acc_be,
                                   255);
                fb.DrawCapsuleFast(cx + 26.0f, cy - 42.0f, cx + 46.0f, cy - 16.0f, 6.5f, acc_be,
                                   255);
            }
            fb.DrawUtf8Text(240, 326, kCmdNames[cmd_], LerpRgb(acc, {255, 255, 255}, 0.45f), 255,
                            true);
        } else {
            fb.DrawUtf8Text(240, 240, "OK!", {52, 211, 153}, 255, true);
        }
    }

private:
    enum Cmd : uint8_t { CMD_TAP = 0, CMD_LEFT, CMD_RIGHT, CMD_SHAKE };
    static constexpr const char* kCmdNames[4] = {"戳一下", "向左歪", "向右歪", "摇一摇"};
    static constexpr uint32_t kCmdHex[4] = {0x34D399, 0x38BDF8, 0xA78BFA, 0xFBBF24};

    void StartGame() {
        score_ = 0;
        game_over_ = false;
        flash_t_ = 0.0f;
        inter_t_ = 0.0f;
        PickNextCmd();
    }

    void PickNextCmd() {
        cmd_ = static_cast<Cmd>(esp_random() % 4);
        limit_s_ = std::max(0.95f, 2.55f - static_cast<float>(score_) * 0.075f);
        remain_s_ = limit_s_;
        arm_t_ = 0.14f;
        AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, static_cast<int>(cmd_));
    }

    void TriggerPass() {
        score_++;
        if (score_ > best_) best_ = score_;
        flash_col_ = PackHexBe565(0x34D399);
        flash_t_ = 1.0f;
        inter_t_ = 0.24f;
        AudioSfxService::GetInstance().Play(SfxType::HANDPAN_NOTE, score_ % 9);
    }

    void TriggerFail() {
        game_over_ = true;
        flash_col_ = PackHexBe565(0xFB7185);
        flash_t_ = 1.0f;
        AudioSfxService::GetInstance().Play(SfxType::DRUM_KICK);
    }

    ToyContext ctx_{};
    Cmd cmd_ = CMD_TAP;
    int score_ = 0;
    int best_ = 0;
    float limit_s_ = 2.5f;
    float remain_s_ = 2.5f;
    float inter_t_ = 0.0f;
    float arm_t_ = 0.0f;
    float flash_t_ = 0.0f;
    uint16_t flash_col_ = 0;
    bool game_over_ = false;
};

std::unique_ptr<ToyBase> CreateWhackMoleToy() { return std::make_unique<WhackMoleToy>(); }
std::unique_ptr<ToyBase> CreateGame2048Toy() { return std::make_unique<Game2048Toy>(); }
std::unique_ptr<ToyBase> CreateDungeon9Toy() { return std::make_unique<Dungeon9Toy>(); }
std::unique_ptr<ToyBase> CreateLockPickToy() { return std::make_unique<LockPickToy>(); }
std::unique_ptr<ToyBase> CreateLightsOutToy() { return std::make_unique<LightsOutToy>(); }
std::unique_ptr<ToyBase> CreateSimonSaysToy() { return std::make_unique<SimonSaysToy>(); }
std::unique_ptr<ToyBase> CreateBopItToy() { return std::make_unique<BopItToy>(); }

}  // namespace eggo
