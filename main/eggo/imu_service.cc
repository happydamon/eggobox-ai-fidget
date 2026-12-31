#include "eggo/imu_service.h"

#include "eggo/i2c_lock.h"

#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <algorithm>
#include <cmath>

namespace eggo {

namespace {
constexpr const char* TAG = "EggoImu";

constexpr uint8_t kRegWhoAmI = 0x00;
constexpr uint8_t kRegCtrl1 = 0x02;
constexpr uint8_t kRegCtrl2 = 0x03;
constexpr uint8_t kRegCtrl3 = 0x04;
constexpr uint8_t kRegCtrl5 = 0x06;
constexpr uint8_t kRegCtrl7 = 0x08;
constexpr uint8_t kRegReset = 0x60;
constexpr uint8_t kRegAxL = 0x35;

constexpr uint8_t kWhoAmIVal = 0x05;
constexpr float kRadToDeg = 57.2957795f;
// Accel ±4g -> 8192 LSB/g; Gyro ±512 dps -> 64 LSB/dps
constexpr float kAccLsbPerG = 8192.0f;
constexpr float kGyrLsbPerDps = 64.0f;

// Natural, continuous, zero-stickiness handheld tilt curve (Bog-style feel):
// - Sub-0.5 deg micro-noise floor (0.008g) keeps flat desk quiet without any deadband feel
// - Smooth proportional response across the full 0..40 deg natural handheld range (0.65g)
//   scaled by user sensitivity (0.5x..2.0x)
inline float ShapeHandheldGravity(float raw_g, float sensitivity) {
    constexpr float kNoiseFloor = 0.008f;
    float s = std::fabs(raw_g);
    if (s <= kNoiseFloor) return 0.0f;
    float full_scale = 0.65f / std::clamp(sensitivity, 0.5f, 2.0f);
    float norm = std::clamp((s - kNoiseFloor) / std::max(0.18f, full_scale - kNoiseFloor), 0.0f, 1.0f);
    return (raw_g >= 0.0f) ? norm : -norm;
}

}  // namespace

ImuService::~ImuService() {
    if (dev_handle_ != nullptr) {
        I2cBusGuard guard(100);
        i2c_master_bus_rm_device(dev_handle_);
        dev_handle_ = nullptr;
    }
}

bool ImuService::WriteReg(uint8_t reg, uint8_t val) {
    if (dev_handle_ == nullptr) return false;
    I2cBusGuard guard(30);
    if (!guard) return false;
    uint8_t buf[2] = {reg, val};
    return i2c_master_transmit(dev_handle_, buf, sizeof(buf), 30) == ESP_OK;
}

bool ImuService::ReadReg(uint8_t reg, uint8_t& val) { return ReadRegs(reg, &val, 1); }

bool ImuService::ReadRegs(uint8_t reg, uint8_t* buf, size_t len) {
    if (dev_handle_ == nullptr) return false;
    I2cBusGuard guard(30);
    if (!guard) return false;
    return i2c_master_transmit_receive(dev_handle_, &reg, 1, buf, len, 30) == ESP_OK;
}

bool ImuService::ProbeAddress(i2c_master_bus_handle_t i2c_bus, uint8_t addr) {
    i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = 400 * 1000,
        .scl_wait_us = 0,
        .flags = {.disable_ack_check = 0},
    };
    i2c_master_dev_handle_t handle = nullptr;
    {
        I2cBusGuard guard(100);
        if (!guard) return false;
        if (i2c_master_bus_add_device(i2c_bus, &cfg, &handle) != ESP_OK || handle == nullptr) {
            return false;
        }
    }
    dev_handle_ = handle;
    i2c_addr_ = addr;

    uint8_t who = 0;
    if (ReadReg(kRegWhoAmI, who) && who == kWhoAmIVal) {
        return true;
    }

    I2cBusGuard guard(100);
    i2c_master_bus_rm_device(dev_handle_);
    dev_handle_ = nullptr;
    return false;
}

bool ImuService::Initialize(i2c_master_bus_handle_t i2c_bus) {
    if (i2c_bus == nullptr) return false;

    if (!ProbeAddress(i2c_bus, 0x6B) && !ProbeAddress(i2c_bus, 0x6A)) {
        ESP_LOGW(TAG, "QMI8658 not found on 0x6B or 0x6A; IMU disabled");
        initialized_ = false;
        return false;
    }

    ESP_LOGI(TAG, "Found QMI8658 at I2C addr 0x%02X", i2c_addr_);

    WriteReg(kRegReset, 0xB0);
    vTaskDelay(pdMS_TO_TICKS(20));

    // CTRL1: ADDR_AI=1 (0x40), BE=0 (little-endian), SensorDisable=0
    WriteReg(kRegCtrl1, 0x40);
    // CTRL2: Accel +/-4g (0x10) | ODR 500Hz (0x04) -> ultra-low latency!
    WriteReg(kRegCtrl2, 0x14);
    // CTRL3: Gyro +/-512dps (0x50) | ODR 500Hz (0x04)
    WriteReg(kRegCtrl3, 0x54);
    // CTRL5: Disable heavy hardware LPF (0x00) to eliminate 50ms phase lag!
    WriteReg(kRegCtrl5, 0x00);
    // CTRL7: Enable Accel & Gyro (aEN=1, gEN=1)
    WriteReg(kRegCtrl7, 0x03);

    // Wait full QMI8658 startup turn-on time (~160ms per datasheet) before first sample
    vTaskDelay(pdMS_TO_TICKS(160));

    // Read status & initial sample for boot diagnostics
    uint8_t status0 = 0, ctrl1 = 0, ctrl7 = 0;
    ReadReg(0x2E, status0);
    ReadReg(kRegCtrl1, ctrl1);
    ReadReg(kRegCtrl7, ctrl7);
    uint8_t b[6] = {};
    if (ReadRegs(kRegAxL, b, sizeof(b))) {
        auto i16 = [](uint8_t lo, uint8_t hi) -> int16_t {
            return static_cast<int16_t>(static_cast<uint16_t>(lo) | (static_cast<uint16_t>(hi) << 8));
        };
        ESP_LOGI(TAG, "QMI8658 init: CTRL1=0x%02X CTRL7=0x%02X ST0=0x%02X raw=[%02X %02X %02X %02X %02X %02X] ax=%.3fg ay=%.3fg az=%.3fg",
                 ctrl1, ctrl7, status0, b[0], b[1], b[2], b[3], b[4], b[5],
                 i16(b[0], b[1]) / kAccLsbPerG, i16(b[2], b[3]) / kAccLsbPerG,
                 i16(b[4], b[5]) / kAccLsbPerG);
    }

    initialized_ = true;
    first_sample_ = true;
    snap_[0].sensor_ok = true;
    snap_[1].sensor_ok = true;
    ESP_LOGI(TAG, "QMI8658 ready (500Hz ODR, zero-lag 100Hz poll, +/-4g)");
    return true;
}

void ImuService::SetGravityScale(float scale) {
    gravity_scale_.store(std::clamp(scale, 0.0f, 2.0f), std::memory_order_relaxed);
}

void ImuService::ResetFilters() {
    first_sample_ = true;
    shake_hold_s_ = 0.0f;
    face_down_timer_s_ = 0.0f;
}

ImuState ImuService::PeekSnapshot() const {
    uint8_t idx = snap_idx_.load(std::memory_order_acquire);
    return snap_[idx];
}

ImuState ImuService::ReadSnapshotAndConsumePulses() {
    uint8_t idx = snap_idx_.load(std::memory_order_acquire);
    ImuState st = snap_[idx];
    st.tap_detected = pending_tap_.exchange(false, std::memory_order_acq_rel);
    st.double_tap_detected = pending_double_tap_.exchange(false, std::memory_order_acq_rel);
    return st;
}

void ImuService::Update(float dt_s, const ImuAxisConfig& axis_cfg, float shake_threshold,
                        int face_down_delay_ms) {
    if (dt_s <= 0.0005f || dt_s > 0.1f) {
        dt_s = 0.01f;
    }

    float raw_ax = 0.0f, raw_ay = 0.0f, raw_az = 1.0f;
    float raw_gx = 0.0f, raw_gy = 0.0f, raw_gz = 0.0f;

    if (initialized_) {
        uint8_t buf[12] = {};
        if (!ReadRegs(kRegAxL, buf, sizeof(buf))) {
            return;
        }
        auto to_i16 = [](uint8_t lo, uint8_t hi) -> int16_t {
            return static_cast<int16_t>(static_cast<uint16_t>(lo) |
                                        (static_cast<uint16_t>(hi) << 8));
        };
        raw_ax = static_cast<float>(to_i16(buf[0], buf[1])) / kAccLsbPerG;
        raw_ay = static_cast<float>(to_i16(buf[2], buf[3])) / kAccLsbPerG;
        raw_az = static_cast<float>(to_i16(buf[4], buf[5])) / kAccLsbPerG;
        raw_gx = static_cast<float>(to_i16(buf[6], buf[7])) / kGyrLsbPerDps;
        raw_gy = static_cast<float>(to_i16(buf[8], buf[9])) / kGyrLsbPerDps;
        raw_gz = static_cast<float>(to_i16(buf[10], buf[11])) / kGyrLsbPerDps;
    }

    // Waveshare ESP32-S3-Touch-AMOLED-2.16 hardware mounting alignment (MADCTL=0xA0):
    // QMI8658 X/Y axes are swapped on the PCB relative to screen X/Y, so bake the hardware
    // swap here first -> with user calibration all OFF (0,0,0), gravity is 100% aligned!
    float ax = raw_ay, ay = raw_ax, az = raw_az;
    float gx = raw_gy, gy = raw_gx, gz = raw_gz;
    if (axis_cfg.swap_xy) {
        std::swap(ax, ay);
        std::swap(gx, gy);
    }
    if (axis_cfg.invert_x) {
        ax = -ax;
        gx = -gx;
    }
    if (axis_cfg.invert_y) {
        ay = -ay;
        gy = -gy;
    }
    if (axis_cfg.invert_z) {
        az = -az;
        gz = -gz;
    }

    // Fast, zero-conflict adaptive 1-pole gravity filter directly on 500Hz-ODR accelerometer:
    // - Eliminates gyro-sign fight & drift completely!
    // - At normal tilt (|a| near 1g), alpha=0.45 @ 100Hz gives tau ~ 16ms (<1 frame latency!)
    // - During sudden flick/shake spikes, slows gravity tracking slightly so linear_ax captures the flick!
    float a_mag = std::sqrt(ax * ax + ay * ay + az * az);
    float mag_err = std::fabs(a_mag - 1.0f);

    if (first_sample_) {
        grav_x_ = ax;
        grav_y_ = ay;
        grav_z_ = az;
        prev_ax_ = ax;
        prev_ay_ = ay;
        prev_az_ = az;
        filt_roll_ = std::atan2(ax, std::sqrt(ay * ay + az * az)) * kRadToDeg;
        filt_pitch_ = std::atan2(ay, std::sqrt(ax * ax + az * az)) * kRadToDeg;
        first_sample_ = false;
    } else {
        // Bog-style smooth, crisp 100Hz EMA (tau ~ 28ms = butter-smooth & ultra-responsive!)
        float alpha = (mag_err < 0.45f) ? 0.30f : 0.12f;
        float a_dt = 1.0f - std::pow(1.0f - alpha, dt_s * 100.0f);
        grav_x_ += (ax - grav_x_) * a_dt;
        grav_y_ += (ay - grav_y_) * a_dt;
        grav_z_ += (az - grav_z_) * a_dt;
    }

    // Normalize true 3D gravity vector so 360-degree liquid/horizon angles are physically exact!
    float g_norm = std::sqrt(grav_x_ * grav_x_ + grav_y_ * grav_y_ + grav_z_ * grav_z_);
    float ugx = (g_norm > 0.15f) ? (grav_x_ / g_norm) : 0.0f;
    float ugy = (g_norm > 0.15f) ? (grav_y_ / g_norm) : 0.0f;
    float ugz = (g_norm > 0.15f) ? (grav_z_ / g_norm) : 1.0f;

    filt_roll_ = std::atan2(ugx, std::sqrt(ugy * ugy + ugz * ugz)) * kRadToDeg;
    filt_pitch_ = std::atan2(ugy, std::sqrt(ugx * ugx + ugz * ugz)) * kRadToDeg;

    // Instant linear flick acceleration (total accel minus steady gravity)
    float lin_ax = ax - grav_x_;
    float lin_ay = ay - grav_y_;
    float lin_az = az - grav_z_;
    float lin_mag = std::sqrt(lin_ax * lin_ax + lin_ay * lin_ay + lin_az * lin_az);

    // High-sensitivity handheld screen-plane gravity (-1.0 .. 1.0)
    float shaped_x = ShapeHandheldGravity(ugx, axis_cfg.sensitivity);
    float shaped_y = ShapeHandheldGravity(ugy, axis_cfg.sensitivity);

    // Orientation classification
    DeviceOrientation orient = DeviceOrientation::FACE_UP;
    float abs_x = std::fabs(ugx);
    float abs_y = std::fabs(ugy);
    float abs_z = std::fabs(ugz);
    if (abs_z > 0.72f && abs_z >= abs_x && abs_z >= abs_y) {
        orient = (ugz >= 0.0f) ? DeviceOrientation::FACE_UP : DeviceOrientation::FACE_DOWN;
    } else if (abs_y >= abs_x) {
        orient = (ugy >= 0.0f) ? DeviceOrientation::UP_0 : DeviceOrientation::DOWN_180;
    } else {
        orient = (ugx >= 0.0f) ? DeviceOrientation::RIGHT_90 : DeviceOrientation::LEFT_270;
    }

    // Jerk for body tap detection
    float jx = ax - prev_ax_, jy = ay - prev_ay_, jz = az - prev_az_;
    float jerk_mag = std::sqrt(jx * jx + jy * jy + jz * jz);
    prev_ax_ = ax;
    prev_ay_ = ay;
    prev_az_ = az;

    // Shake detection
    float th = std::clamp(shake_threshold, 0.8f, 4.0f);
    bool shaking_now = lin_mag > (th * 0.50f);
    if (shaking_now) {
        shake_hold_s_ += dt_s;
        shake_cooldown_s_ = 0.22f;
    } else if (shake_cooldown_s_ > 0.0f) {
        shake_cooldown_s_ -= dt_s;
    } else {
        shake_hold_s_ = 0.0f;
    }
    bool is_shaking = (shake_hold_s_ > 0.06f) && (shaking_now || shake_cooldown_s_ > 0.0f);
    float shake_intensity = std::clamp((lin_mag - 0.28f) / std::max(0.45f, th), 0.0f, 1.0f);

    // Body tap / double-tap detection
    if (tap_cooldown_s_ > 0.0f) tap_cooldown_s_ -= dt_s;
    last_tap_age_s_ += dt_s;
    if (tap_cooldown_s_ <= 0.0f && shake_hold_s_ < 0.22f &&
        (jerk_mag > 1.05f || std::fabs(lin_az) > 0.90f)) {
        pending_tap_.store(true, std::memory_order_release);
        tap_cooldown_s_ = 0.20f;
        if (last_tap_age_s_ > 0.14f && last_tap_age_s_ < 0.55f) {
            pending_double_tap_.store(true, std::memory_order_release);
            last_tap_age_s_ = 10.0f;
        } else {
            last_tap_age_s_ = 0.0f;
        }
    }

    // Face-down DND timer
    if (ugz < -0.78f && abs_x < 0.45f && abs_y < 0.45f) {
        face_down_timer_s_ += dt_s;
    } else {
        face_down_timer_s_ = 0.0f;
    }
    float delay_s = static_cast<float>(std::max(300, face_down_delay_ms)) / 1000.0f;
    bool face_down_hold = (face_down_timer_s_ >= delay_s);

    // Publish lock-free snapshot
    uint8_t next_idx = snap_idx_.load(std::memory_order_relaxed) ^ 1u;
    ImuState& dst = snap_[next_idx];
    dst.ax = ax;
    dst.ay = ay;
    dst.az = az;
    dst.gx = gx;
    dst.gy = gy;
    dst.gz = gz;
    dst.pitch = filt_pitch_;
    dst.roll = filt_roll_;
    dst.gravity_x = shaped_x;
    dst.gravity_y = shaped_y;
    dst.raw_gx = ugx;
    dst.raw_gy = ugy;
    dst.linear_ax = lin_ax;
    dst.linear_ay = lin_ay;
    dst.gravity_scale = gravity_scale_.load(std::memory_order_relaxed);
    dst.orientation = orient;
    dst.is_shaking = is_shaking;
    dst.shake_intensity = shake_intensity;
    dst.shake_duration_s = shake_hold_s_;
    dst.tap_detected = false;
    dst.double_tap_detected = false;
    dst.face_down_hold = face_down_hold;
    dst.sensor_ok = initialized_;
    snap_idx_.store(next_idx, std::memory_order_release);
}

}  // namespace eggo
