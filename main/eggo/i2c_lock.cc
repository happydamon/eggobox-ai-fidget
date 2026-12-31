#include "eggo/i2c_lock.h"

#include <freertos/portmacro.h>

namespace eggo {

namespace {
portMUX_TYPE g_init_spinlock = portMUX_INITIALIZER_UNLOCKED;
SemaphoreHandle_t g_i2c_mutex = nullptr;
}  // namespace

SemaphoreHandle_t I2cBusLock::GetMutex() {
    if (g_i2c_mutex == nullptr) {
        SemaphoreHandle_t created = xSemaphoreCreateRecursiveMutex();
        portENTER_CRITICAL(&g_init_spinlock);
        if (g_i2c_mutex == nullptr) {
            g_i2c_mutex = created;
            created = nullptr;
        }
        portEXIT_CRITICAL(&g_init_spinlock);
        if (created != nullptr) {
            vSemaphoreDelete(created);
        }
    }
    return g_i2c_mutex;
}

bool I2cBusLock::Lock(uint32_t timeout_ms) {
    SemaphoreHandle_t mtx = GetMutex();
    if (mtx == nullptr) {
        return false;
    }
    return xSemaphoreTakeRecursive(mtx, pdMS_TO_TICKS(timeout_ms)) == pdTRUE;
}

void I2cBusLock::Unlock() {
    if (g_i2c_mutex != nullptr) {
        xSemaphoreGiveRecursive(g_i2c_mutex);
    }
}

}  // namespace eggo
