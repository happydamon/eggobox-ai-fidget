#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace eggo {

// ============================================================================
// 默认 IMU 轴向用户微调（硬件安装轴向已在 ImuService 内自动对齐，默认全 0 即为正确重力方向）
// ============================================================================
#ifndef EGGO_IMU_SWAP_XY
#define EGGO_IMU_SWAP_XY 0
#endif
#ifndef EGGO_IMU_INVERT_X
#define EGGO_IMU_INVERT_X 0
#endif
#ifndef EGGO_IMU_INVERT_Y
#define EGGO_IMU_INVERT_Y 0
#endif
#ifndef EGGO_IMU_INVERT_Z
#define EGGO_IMU_INVERT_Z 0
#endif

constexpr int kScreenWidth = 480;
constexpr int kScreenHeight = 480;

enum class DeviceOrientation : uint8_t {
    UP_0 = 0,
    RIGHT_90,
    DOWN_180,
    LEFT_270,
    FACE_UP,
    FACE_DOWN,
};

struct ImuAxisConfig {
    bool swap_xy = (EGGO_IMU_SWAP_XY != 0);
    bool invert_x = (EGGO_IMU_INVERT_X != 0);
    bool invert_y = (EGGO_IMU_INVERT_Y != 0);
    bool invert_z = (EGGO_IMU_INVERT_Z != 0);
    float sensitivity = 1.0f;  // 0.5 ~ 2.0 (1.0 => +-0.45g full handheld response)
};

struct ImuState {
    float ax = 0.0f;              // calibrated raw accel g
    float ay = 0.0f;
    float az = 1.0f;
    float gx = 0.0f;              // calibrated gyro dps
    float gy = 0.0f;
    float gz = 0.0f;
    float pitch = 0.0f;           // filtered degrees
    float roll = 0.0f;            // filtered degrees
    float gravity_x = 0.0f;       // high-sensitivity handheld tilt (-1.0 ~ 1.0)
    float gravity_y = 0.0f;       // high-sensitivity handheld tilt (-1.0 ~ 1.0)
    float raw_gx = 0.0f;          // unboosted gravity component (-1.0 ~ 1.0)
    float raw_gy = 0.0f;
    float linear_ax = 0.0f;       // instant flick / jolt acceleration (g)
    float linear_ay = 0.0f;
    float gravity_scale = 1.0f;   // 1.0=earth, 0.25=moon, 0.0=zero_g
    DeviceOrientation orientation = DeviceOrientation::FACE_UP;
    bool is_shaking = false;
    float shake_intensity = 0.0f; // 0.0 ~ 1.0
    float shake_duration_s = 0.0f;
    bool tap_detected = false;
    bool double_tap_detected = false;
    bool face_down_hold = false;
    bool sensor_ok = false;
};

enum class TouchType : uint8_t {
    NONE = 0,
    DOWN,
    MOVE,
    UP,
    TAP,
    LONG_PRESS,
};

struct TouchEvent {
    TouchType type = TouchType::NONE;
    int16_t x = 0;
    int16_t y = 0;
    int16_t start_x = 0;
    int16_t start_y = 0;
    int16_t dx = 0;
    int16_t dy = 0;
    uint32_t hold_ms = 0;
};

struct RawTouchSample {
    bool pressed = false;
    int16_t x = 0;
    int16_t y = 0;
};

struct ThemePalette {
    const char* id;
    const char* name_zh;
    uint32_t primary_rgb;     // 0xRRGGBB
    uint32_t secondary_rgb;   // accent / complement
    uint32_t glow_rgb;        // soft halo tint
};

enum class RunMode : uint8_t {
    LINKED = 0,  // 小智联动（默认）
    SILENT = 1,  // 静默纯盘（离线无打扰）
};

enum class Talkativeness : uint8_t {
    OFF = 0,
    RESULT_ONLY = 1,
    ACTIVE = 2,
};

enum class ToyCategory : uint8_t {
    PHYSICS = 0,
    FIDGET,
    CALM,
    UTILITY,
    GAME,
};

inline const char* ToyCategoryName(ToyCategory cat) {
    switch (cat) {
        case ToyCategory::PHYSICS: return "physics";
        case ToyCategory::FIDGET: return "fidget";
        case ToyCategory::CALM: return "calm";
        case ToyCategory::UTILITY: return "utility";
        case ToyCategory::GAME: return "game";
    }
    return "physics";
}

enum class MoodType : uint8_t {
    NEUTRAL = 0,
    HAPPY,
    LOVING,
    EXCITED,
    SURPRISED,
    ANGRY,
    CURIOUS,
    CONFUSED,
    DIZZY,
    SAD,
    CRYING,
    SHY,
    WINK,
    COOL,
    PROUD,
    SLEEPY,
    THINKING,
    YAWNING,
    COVERED_SLEEP,
};

enum class EggoScreenState : uint8_t {
    STATE_HATCHING = 0,
    STATE_MOOD_FACE,
    STATE_DRAWER,
    STATE_TOY,
};

struct WheelGroup {
    std::string title;
    std::vector<std::string> options;
};

struct EggoConfig {
    bool hatched = false;
    std::string pet_name = "蛋宝";
    std::string palette_id = "peach";
    uint32_t custom_hex = 0x000000;
    std::string personality = "温柔治愈";
    RunMode run_mode = RunMode::LINKED;
    Talkativeness talkativeness = Talkativeness::OFF;
    std::vector<std::string> enabled_toys;
    std::vector<WheelGroup> wheel_groups;
    int pomodoro_presets[3] = {5, 15, 25};
    float shake_threshold = 1.55f;
    int face_down_delay_ms = 1000;
    int sleep_timeout_s = 120;
    int sfx_volume = 75;
    int brightness = 85;       // 10 ~ 100 AMOLED screen brightness
    int merit_count = 0;       // Persistent Wooden Fish merit tally
    int catch_high_score = 0;

    // Runtime IMU axis calibration + FPS overlay + auto-rotate
    bool imu_swap_xy = (EGGO_IMU_SWAP_XY != 0);
    bool imu_invert_x = (EGGO_IMU_INVERT_X != 0);
    bool imu_invert_y = (EGGO_IMU_INVERT_Y != 0);
    bool imu_invert_z = (EGGO_IMU_INVERT_Z != 0);
    float imu_sensitivity = 1.0f;  // 0.5 ~ 2.0
    bool show_fps = false;
    bool auto_rotate = true;
};

// 5 Built-in Palettes
inline constexpr ThemePalette kBuiltInPalettes[5] = {
    {"peach",  "晨曦蜜桃杏", 0xFFB088, 0xFF7B9C, 0xFF9466},
    {"butter", "奶油暖阳黄", 0xFFE08A, 0xFFAE6B, 0xFFD25A},
    {"sage",   "鼠尾草浅绿", 0x9ED8B5, 0x67C7C0, 0x7ED19E},
    {"sky",    "柔雾晴空蓝", 0x8EC8F6, 0xA6A1FF, 0x6BB6F5},
    {"aurora", "暗夜极光青", 0x66F0E0, 0x9D8CFF, 0x4CE6D4},
};

}  // namespace eggo
