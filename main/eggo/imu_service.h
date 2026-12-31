#pragma once

#include "eggo/eggo_types.h"

#include <driver/i2c_master.h>
#include <atomic>

namespace eggo {

// High-responsiveness 100Hz QMI8658 IMU service with runtime axis calibration
// and lock-free double-buffered snapshot read for Core 1 render thread.
class ImuService {
public:
    ImuService() = default;
    ~ImuService();

    bool Initialize(i2c_master_bus_handle_t i2c_bus);

    // Called from dedicated Core 0 sensor task at 100Hz (never from render thread!)
    void Update(float dt_s, const ImuAxisConfig& axis_cfg, float shake_threshold,
                int face_down_delay_ms);

    // Lock-free snapshot read (consumes edge pulses like tap_detected safely)
    ImuState ReadSnapshotAndConsumePulses();
    ImuState PeekSnapshot() const;

    void SetGravityScale(float scale);
    float GetGravityScale() const { return gravity_scale_.load(std::memory_order_relaxed); }
    bool IsAvailable() const { return initialized_; }

    void ResetFilters();

private:
    bool WriteReg(uint8_t reg, uint8_t val);
    bool ReadReg(uint8_t reg, uint8_t& val);
    bool ReadRegs(uint8_t reg, uint8_t* buf, size_t len);
    bool ProbeAddress(i2c_master_bus_handle_t i2c_bus, uint8_t addr);

    i2c_master_dev_handle_t dev_handle_ = nullptr;
    uint8_t i2c_addr_ = 0x6B;
    bool initialized_ = false;

    // Double-buffered lock-free snapshot (Core 0 writes !active, flips index; Core 1 reads active)
    ImuState snap_[2]{};
    std::atomic<uint8_t> snap_idx_{0};
    std::atomic<bool> pending_tap_{false};
    std::atomic<bool> pending_double_tap_{false};
    std::atomic<float> gravity_scale_{1.0f};

    // High-speed 100Hz complementary + gyro-assisted gravity filter
    bool first_sample_ = true;
    float filt_pitch_ = 0.0f;
    float filt_roll_ = 0.0f;
    float grav_x_ = 0.0f;
    float grav_y_ = 0.0f;
    float grav_z_ = 1.0f;
    float prev_ax_ = 0.0f;
    float prev_ay_ = 0.0f;
    float prev_az_ = 1.0f;

    float shake_hold_s_ = 0.0f;
    float shake_cooldown_s_ = 0.0f;
    float tap_cooldown_s_ = 0.0f;
    float last_tap_age_s_ = 10.0f;
    float face_down_timer_s_ = 0.0f;
};

}  // namespace eggo
