#pragma once

#include "eggo/drawer_view.h"
#include "eggo/eggo_types.h"
#include "eggo/gfx.h"
#include "eggo/hatching_view.h"
#include "eggo/imu_service.h"
#include "eggo/mood_face.h"
#include "eggo/toy_base.h"

#include <driver/i2c_master.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_touch.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <atomic>
#include <cJSON.h>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

class Backlight;

namespace eggo {

class EggoWebServer;

struct ToyMeta {
    std::string id;
    std::string name;
    std::string category;
};

class EggoManager {
public:
    static EggoManager& GetInstance();

    void Initialize(i2c_master_bus_handle_t i2c_bus,
                    esp_lcd_panel_handle_t panel,
                    esp_lcd_touch_handle_t touch,
                    Backlight* backlight);
    void ShowBootLogo();
    void Start();

    // Register the 6 local EggoBox MCP tools
    void RegisterMcpTools();

    // Physical button hooks (GPIO18 KEY, GPIO0 BOOT, AXP2101 PWR)
    void OnPhysicalButtonShortPress();
    void OnPhysicalButtonDoublePress();
    void OnPhysicalButtonLongPress();
    void OnBootButtonShortPress();
    void OnBootButtonDoublePress();
    void OnPowerButtonShortPress();
    void SetPwrButtonPoller(std::function<bool()> poller);

    // Xiaozhi application lifecycle notifications
    void OnNetworkConnected(const std::string& ip_addr);
    void OnNetworkDisconnected();
    void OnLlmEmotion(const std::string& emotion_str);

    // Control APIs (used by MCP tools & Eggo Studio HTTP API — thread-safe)
    bool SwitchToToy(const std::string& toy_id);
    std::string ResolveToyId(const std::string& query) const;
    std::string GetAppsStatusJson() const;
    bool InteractWithToy(const std::string& action, int value, std::string& out_reply);
    void SetTheme(const std::string& palette_id, const std::string& custom_hex);
    bool SetWheelAndOpen(const std::string& title, const std::vector<std::string>& options);
    bool StartPomodoro(double minutes, const std::string& label);
    bool SetGravityPreset(const std::string& preset);
    bool SetPetMood(const std::string& mood_str, int duration_ms);
    void SetBrightness(int pct, bool show_toast = false);
    void CycleBrightness();
    void RequestSleep();
    void TriggerRehatch();
    void PreviewHatching();
    void ShowToast(const std::string& msg, float duration_s = 1.6f);

    // Status queries for Eggo Studio
    bool CaptureScreenshot(uint16_t* dst_rgb565, uint32_t timeout_ms = 800);
    std::vector<ToyMeta> GetAllToyMetas() const;
    std::string GetActiveToyId() const;
    std::string GetGravityPreset() const;
    std::string GetLanIp() const;
    float GetCurrentFps() const { return current_fps_.load(std::memory_order_relaxed); }
    float GetRenderMs() const { return last_render_ms_.load(std::memory_order_relaxed); }
    float GetBlitMs() const { return last_blit_ms_.load(std::memory_order_relaxed); }
    ImuState GetImuSnapshot() const { return imu_.PeekSnapshot(); }
    bool IsDndSleeping() const { return dnd_asleep_.load(std::memory_order_relaxed); }
    bool IsEggoOwningDisplay() const;

private:
    EggoManager();
    ~EggoManager();

    // Dedicated Core 0 100Hz I2C sensor task (QMI8658 + CST9220 + AXP2101)
    static void SensorTaskEntry(void* arg);
    void SensorLoop();

    // Dedicated Core 1 high-priority 80MHz QSPI DMA presenter (Bog-style zero-stall pipeline!)
    static void PresentTaskEntry(void* arg);
    void PresentLoop();

    // Dedicated Core 1 60FPS lock-free physics + fast scanline render task (ZERO I2C!)
    static void Core1TaskEntry(void* arg);
    void Core1Loop();

    RawTouchSample ReadTouchSnapshot() const;
    void ProcessTouchSample(const RawTouchSample& sample, int64_t now_us);
    void DispatchTouch(const TouchEvent& ev);
    void FlushFrameToLcd(const uint16_t* frame_buf, uint8_t rot);
    void RenderBootLogoFrame(Canvas480& fb, float anim_t);
    void RenderToastOverlay(Canvas480& fb);
    void RenderFpsOverlay(Canvas480& fb);
    void UpdatePowerAndDnd(float dt, const ImuState& imu);
    bool ShouldAutoRotateCurrentView() const;
    void UpdateAutoRotation(float dt, const ImuState& imu);
    RawTouchSample MapTouchToLogical(RawTouchSample sample, uint8_t rot) const;
    ImuState RotateImuForLogicalView(const ImuState& imu, uint8_t rot) const;
    void EnterSleep(bool from_face_down);
    void WakeFromSleep();
    void ApplyRunModeEffects(RunMode mode);

    void EmitAiEvent(const std::string& tag, const std::string& prompt_text, bool active_only);
    ToyBase* FindToyLocked(const std::string& toy_id);
    ToyContext MakeToyContextLocked();
    void PostAction(std::function<void()> fn);

    i2c_master_bus_handle_t i2c_bus_ = nullptr;
    esp_lcd_panel_handle_t panel_ = nullptr;
    esp_lcd_touch_handle_t touch_ = nullptr;
    Backlight* backlight_ = nullptr;

    ImuService imu_;
    HatchingView hatching_view_;
    MoodFaceView mood_face_;
    DrawerView drawer_view_;
    std::vector<std::unique_ptr<ToyBase>> toys_;
    ToyBase* active_toy_ = nullptr;

    EggoScreenState screen_state_ = EggoScreenState::STATE_HATCHING;
    std::string active_toy_id_ = "mood_face";
    std::string gravity_preset_ = "earth";
    std::string lan_ip_;

    // Default boot & fixed-view orientation:
    // 0 = native MADCTL (buttons on LEFT), 1 = 90° CW (buttons on TOP — default!),
    // 2 = 180° (buttons on RIGHT), 3 = 270° CW (buttons on BOTTOM)
    static constexpr uint8_t kDefaultBootRot = 1;

    // PSRAM double framebuffers + ping-pong internal DMA SRAM strips for tear-free zero-PSRAM-write rotation!
    uint16_t* fb_[2] = {nullptr, nullptr};
    uint16_t* dma_strip_[2] = {nullptr, nullptr};
    int dma_strip_rows_ = 16;
    uint8_t dma_strip_ping_ = 0;
    int back_fb_idx_ = 0;
    std::atomic<int> front_fb_idx_{0};
    std::atomic<uint8_t> front_rot_{kDefaultBootRot};
    SemaphoreHandle_t blit_ready_sem_ = nullptr;
    SemaphoreHandle_t blit_done_sem_ = nullptr;
    SemaphoreHandle_t shot_done_sem_ = nullptr;
    std::mutex shot_mutex_;
    std::atomic<uint16_t*> shot_dst_{nullptr};
    bool lvgl_hidden_ = false;
    float boot_splash_elapsed_s_ = 0.0f;
    bool boot_splash_active_ = true;

    // Auto-rotation state (0=UP_0, 1=RIGHT_90[buttons TOP], 2=DOWN_180, 3=LEFT_270)
    // latest_grav_rot_ tracks physical gravity continuously so app switches NEVER flash wrong orientation!
    uint8_t active_rot_ = kDefaultBootRot;
    uint8_t latest_grav_rot_ = kDefaultBootRot;
    uint8_t cand_rot_ = kDefaultBootRot;
    float cand_rot_hold_s_ = 0.0f;
    bool was_rot_eligible_ = false;
    bool preserve_rot_on_next_switch_ = false;
    std::string prev_rot_view_id_;

    // Lock-free 16-entry SPSC touch event ring buffer (100Hz Core 0 -> Core 1, ZERO dropped taps!)
    struct QueuedTouch {
        RawTouchSample sample;
        int64_t ts_us;
    };
    static constexpr uint32_t kTouchRingSize = 16;
    QueuedTouch touch_ring_[kTouchRingSize]{};
    std::atomic<uint32_t> touch_ring_head_{0};
    std::atomic<uint32_t> touch_ring_tail_{0};
    RawTouchSample touch_snap_[2]{};
    std::atomic<uint8_t> touch_snap_idx_{0};

    // Touch gesture state tracker (Core 1 only)
    bool touch_active_ = false;
    bool long_press_fired_ = false;
    int16_t touch_start_x_ = 0, touch_start_y_ = 0;
    int16_t touch_last_x_ = 0, touch_last_y_ = 0;
    int64_t touch_down_us_ = 0;

    // Power / DND / Sleep state
    std::atomic<bool> dnd_asleep_{false};
    bool face_down_transition_ = false;
    float face_down_anim_s_ = 0.0f;
    bool asleep_by_face_down_ = false;
    float idle_s_ = 0.0f;
    float prev_gx_ = 0.0f, prev_gy_ = 0.0f;

    // Toast overlay
    std::string toast_msg_;
    float toast_timer_s_ = 0.0f;

    // AI reverse event cooldowns & auto-exit idle listening
    int64_t last_ai_event_us_ = 0;
    int64_t last_shake_dizzy_us_ = 0;
    float listening_silent_s_ = 0.0f;
    bool listening_exit_sent_ = false;
    std::function<bool()> pwr_button_poller_;

    // Atomic battery cache (updated by Core 0 sensor task every 3s)
    std::atomic<int> battery_level_{100};
    std::atomic<bool> battery_charging_{false};

    // Live FPS & frame-timing telemetry (updated on Core 1, readable from Eggo Studio)
    std::atomic<float> current_fps_{0.0f};
    std::atomic<float> last_render_ms_{0.0f};
    std::atomic<float> last_blit_ms_{0.0f};
    int64_t fps_window_start_us_ = 0;
    int fps_frame_count_ = 0;

    // Thread synchronization for Core 0 -> Core 1 commands
    mutable std::mutex state_mutex_;
    std::vector<std::function<void()>> pending_actions_;

    TaskHandle_t sensor_task_handle_ = nullptr;
    TaskHandle_t present_task_handle_ = nullptr;
    TaskHandle_t task_handle_ = nullptr;
    bool started_ = false;
    std::unique_ptr<EggoWebServer> web_server_;
};

}  // namespace eggo
