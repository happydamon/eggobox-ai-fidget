#pragma once

#include "eggo/eggo_types.h"
#include "eggo/gfx.h"
#include "eggo/toy_base.h"

#include <memory>
#include <string>
#include <vector>

namespace eggo {

// Apple Watch Honeycomb Fisheye Bubble Grid Launcher (inspired by Bog's bubble_grid!)
class DrawerView {
public:
    struct Action {
        bool selected = false;
        bool close_drawer = false;
        std::string toy_id;
    };

    DrawerView() = default;
    ~DrawerView();

    void Reset();
    void Update(float dt);
    Action OnTouch(const TouchEvent& ev, const std::vector<std::string>& ordered_ids);
    void Render(Canvas480& fb, const std::vector<std::string>& ordered_ids,
                const std::vector<std::unique_ptr<ToyBase>>& all_toys,
                uint32_t primary_rgb, uint32_t secondary_rgb,
                const std::string& ip_addr, RunMode mode);

private:
    static constexpr int kSpriteSz = 128;
    static constexpr int kSpriteHalf = 64;
    static constexpr int kSpriteR = 60;
    static constexpr float kHexSpacing = 138.0f;
    static constexpr float kFisheyeR = 255.0f;
    static constexpr float kCullR = 340.0f;

    struct GridItem {
        std::string id;    // "mood_face" for center bubble, else toy_id
        std::string name;
        uint32_t accent_hex = 0x38BDF8;
        float wx = 0.0f;
        float wy = 0.0f;
    };

    void RebuildLayoutIfNeeded(const std::vector<std::string>& ordered_ids,
                               const std::vector<std::unique_ptr<ToyBase>>& all_toys,
                               uint32_t primary_rgb);
    int HitTestBubble(float tx, float ty) const;
    int FindNearestBubble(float cx, float cy, float* out_dist) const;
    void BlitBubbleScaled(Canvas480& fb, const uint16_t* spr, int sx, int sy, float scale,
                          uint8_t alpha) const;

    std::vector<GridItem> items_;
    std::string layout_sig_;
    uint16_t* sprites_ = nullptr;
    int sprite_cap_ = 0;

    float max_cam_r_ = 0.0f;
    float cam_x_ = 0.0f;
    float cam_y_ = 0.0f;
    float vel_x_ = 0.0f;
    float vel_y_ = 0.0f;
    bool dragging_ = false;
    bool drag_moved_ = false;
    float open_fade_ = 0.0f;
    int centred_idx_ = 0;

    // Smooth snap animation
    bool snap_active_ = false;
    float snap_x0_ = 0.0f, snap_y0_ = 0.0f;
    float snap_x1_ = 0.0f, snap_y1_ = 0.0f;
    float snap_t_ = 0.0f;
};

}  // namespace eggo
