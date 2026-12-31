#pragma once

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

namespace eggo {

// Global recursive mutex protecting all shared I2C0 peripherals
// (CST9217/CST9220 touch, QMI8658 IMU, AXP2101 PMIC, ES8311/ES7210 codecs, PCF85063 RTC).
class I2cBusLock {
public:
    static SemaphoreHandle_t GetMutex();
    static bool Lock(uint32_t timeout_ms = 100);
    static void Unlock();
};

class I2cBusGuard {
public:
    explicit I2cBusGuard(uint32_t timeout_ms = 100)
        : locked_(I2cBusLock::Lock(timeout_ms)) {}
    ~I2cBusGuard() {
        if (locked_) {
            I2cBusLock::Unlock();
        }
    }
    I2cBusGuard(const I2cBusGuard&) = delete;
    I2cBusGuard& operator=(const I2cBusGuard&) = delete;
    explicit operator bool() const { return locked_; }

private:
    bool locked_;
};

}  // namespace eggo
