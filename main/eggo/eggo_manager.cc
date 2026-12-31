#include "eggo/eggo_manager.h"

#include "application.h"
#include "backlight.h"
#include "board.h"
#include "display.h"
#include "eggo/audio_sfx.h"
#include "eggo/i2c_lock.h"
#include "eggo/settings_store.h"
#include "eggo/toys/toy_registry.h"
#include "eggo/web_server.h"
#include "mcp_server.h"

#include <driver/gpio.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_lvgl_port.h>
#include <esp_timer.h>
#include <lvgl.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace eggo {

namespace {
constexpr const char* TAG = "EggoManager";

// Ping-Pong Internal DMA SRAM strip rotator & QSPI flusher!
// Uses TWO alternating internal DMA SRAM buffers so CPU rotates strip N+1 while SPI2 DMA
// transmits strip N — ZERO buffer-overwrite black bars, ZERO PSRAM writeback, ZERO bounce copies!
[[gnu::optimize("O3")]] void FlushRotatedStripsToLcd(esp_lcd_panel_handle_t panel,
                                                     const uint16_t* __restrict src,
                                                     uint16_t* const strip_sram[2],
                                                     int strip_rows,
                                                     uint8_t& ping,
                                                     uint8_t rot) {
    constexpr int W = 480;
    constexpr int H = 480;

    if (rot == 0 || strip_sram[0] == nullptr || strip_sram[1] == nullptr || strip_rows <= 0) {
        esp_lcd_panel_draw_bitmap(panel, 0, 0, W, H, src);
        return;
    }

    const int S = strip_rows;  // 16 (preferred, 1 exact DCache line) or 8 (even/odd CO5300 aligned!)

    if (rot == 1) {
        // dst(px, py) = src(lx = 479 - py, ly = px)
        for (int dy0 = 0; dy0 < H; dy0 += S) {
            ping ^= 1u;
            uint16_t* __restrict dst = strip_sram[ping];
            const int sx0 = W - S - dy0;
            if (S == 16) {
                for (int ly = 0; ly < H; ++ly) {
                    const uint16_t* s = src + static_cast<size_t>(ly) * W + sx0;
                    uint16_t* d = dst + ly;
                    d[15 * W] = s[0];
                    d[14 * W] = s[1];
                    d[13 * W] = s[2];
                    d[12 * W] = s[3];
                    d[11 * W] = s[4];
                    d[10 * W] = s[5];
                    d[9 * W] = s[6];
                    d[8 * W] = s[7];
                    d[7 * W] = s[8];
                    d[6 * W] = s[9];
                    d[5 * W] = s[10];
                    d[4 * W] = s[11];
                    d[3 * W] = s[12];
                    d[2 * W] = s[13];
                    d[1 * W] = s[14];
                    d[0 * W] = s[15];
                }
            } else {
                for (int ly = 0; ly < H; ++ly) {
                    const uint16_t* s = src + static_cast<size_t>(ly) * W + sx0;
                    uint16_t* d = dst + ly;
                    for (int k = 0; k < S; ++k) {
                        d[static_cast<size_t>(S - 1 - k) * W] = s[k];
                    }
                }
            }
            esp_lcd_panel_draw_bitmap(panel, 0, dy0, W, dy0 + S, dst);
        }
    } else if (rot == 3) {
        // dst(px, py) = src(lx = py, ly = 479 - px)
        for (int dy0 = 0; dy0 < H; dy0 += S) {
            ping ^= 1u;
            uint16_t* __restrict dst = strip_sram[ping];
            const int sx0 = dy0;
            if (S == 16) {
                for (int px = 0; px < W; ++px) {
                    const uint16_t* s = src + static_cast<size_t>(H - 1 - px) * W + sx0;
                    uint16_t* d = dst + px;
                    d[0 * W] = s[0];
                    d[1 * W] = s[1];
                    d[2 * W] = s[2];
                    d[3 * W] = s[3];
                    d[4 * W] = s[4];
                    d[5 * W] = s[5];
                    d[6 * W] = s[6];
                    d[7 * W] = s[7];
                    d[8 * W] = s[8];
                    d[9 * W] = s[9];
                    d[10 * W] = s[10];
                    d[11 * W] = s[11];
                    d[12 * W] = s[12];
                    d[13 * W] = s[13];
                    d[14 * W] = s[14];
                    d[15 * W] = s[15];
                }
            } else {
                for (int px = 0; px < W; ++px) {
                    const uint16_t* s = src + static_cast<size_t>(H - 1 - px) * W + sx0;
                    uint16_t* d = dst + px;
                    for (int k = 0; k < S; ++k) {
                        d[static_cast<size_t>(k) * W] = s[k];
                    }
                }
            }
            esp_lcd_panel_draw_bitmap(panel, 0, dy0, W, dy0 + S, dst);
        }
    } else if (rot == 2) {
        // dst(px, py) = src(lx = 479 - px, ly = 479 - py)
        constexpr int kPairs = W / 2;
        for (int dy0 = 0; dy0 < H; dy0 += S) {
            ping ^= 1u;
            uint16_t* __restrict dst = strip_sram[ping];
            for (int r = 0; r < S; ++r) {
                const uint32_t* s32 = reinterpret_cast<const uint32_t*>(
                    src + static_cast<size_t>(H - 1 - (dy0 + r)) * W);
                uint32_t* d32 = reinterpret_cast<uint32_t*>(dst + static_cast<size_t>(r) * W);
                for (int i = 0; i < kPairs; ++i) {
                    uint32_t v = s32[kPairs - 1 - i];
                    d32[i] = (v >> 16) | (v << 16);
                }
            }
            esp_lcd_panel_draw_bitmap(panel, 0, dy0, W, dy0 + S, dst);
        }
    }
}
}  // namespace

EggoManager& EggoManager::GetInstance() {
    static EggoManager instance;
    return instance;
}

EggoManager::EggoManager() = default;
EggoManager::~EggoManager() = default;

void EggoManager::Initialize(i2c_master_bus_handle_t i2c_bus,
                             esp_lcd_panel_handle_t panel,
                             esp_lcd_touch_handle_t touch,
                             Backlight* backlight) {
    i2c_bus_ = i2c_bus;
    panel_ = panel;
    touch_ = touch;
    backlight_ = backlight;

    SettingsStore::GetInstance().Load();
    // Bake pre-rendered PSRAM glow/orb/bubble/star/spark sprite bank once at boot!
    SpriteBank::GetInstance().Initialize();

    imu_.Initialize(i2c_bus_);
    toys_ = CreateAllToys();

    // Allocate double 480x480 RGB565 framebuffers in OPI PSRAM + 15KB internal DMA SRAM strip
    constexpr size_t kFrameBytes = kScreenWidth * kScreenHeight * sizeof(uint16_t);
    for (int i = 0; i < 2; ++i) {
        fb_[i] = static_cast<uint16_t*>(
            heap_caps_aligned_alloc(64, kFrameBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (fb_[i] != nullptr) {
            std::memset(fb_[i], 0, kFrameBytes);
        } else {
            ESP_LOGE(TAG, "Failed to allocate PSRAM framebuffer %d (%u bytes)", i,
                     static_cast<unsigned>(kFrameBytes));
        }
    }
    // Allocate ping-pong internal DMA SRAM strips (2 x 16 rows = 30.72KB, fallback 2 x 8 rows = 15.36KB)
    // so CPU rotation and QSPI DMA never touch the same buffer -> ZERO black-bar tearing!
    dma_strip_rows_ = 16;
    for (int try_rows : {16, 8}) {
        size_t bytes = static_cast<size_t>(kScreenWidth) * try_rows * sizeof(uint16_t);
        uint16_t* s0 = static_cast<uint16_t*>(
            heap_caps_aligned_alloc(32, bytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
        uint16_t* s1 = static_cast<uint16_t*>(
            heap_caps_aligned_alloc(32, bytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
        if (s0 != nullptr && s1 != nullptr) {
            dma_strip_[0] = s0;
            dma_strip_[1] = s1;
            dma_strip_rows_ = try_rows;
            std::memset(s0, 0, bytes);
            std::memset(s1, 0, bytes);
            break;
        }
        if (s0 != nullptr) heap_caps_free(s0);
        if (s1 != nullptr) heap_caps_free(s1);
    }
    if (dma_strip_[0] == nullptr || dma_strip_[1] == nullptr) {
        ESP_LOGW(TAG, "Failed to allocate ping-pong internal DMA strips for fast rotation");
    }

    // Semaphores synchronizing double-buffered Core 1 Render <-> Core 1 QSPI Present
    blit_ready_sem_ = xSemaphoreCreateBinary();
    blit_done_sem_ = xSemaphoreCreateBinary();
    shot_done_sem_ = xSemaphoreCreateBinary();
    xSemaphoreGive(blit_done_sem_);

    auto cfg = SettingsStore::GetInstance().GetConfig();
    if (!cfg.hatched) {
        screen_state_ = EggoScreenState::STATE_HATCHING;
        hatching_view_.Reset();
    } else {
        screen_state_ = EggoScreenState::STATE_MOOD_FACE;
        mood_face_.SetMood(MoodType::NEUTRAL, 0);
    }

    web_server_ = std::make_unique<EggoWebServer>();

    ESP_LOGI(TAG, "EggoManager initialized: %u toys, hatched=%d, IMU=%s, SpriteBank=%s",
             static_cast<unsigned>(toys_.size()), cfg.hatched ? 1 : 0,
             imu_.IsAvailable() ? "OK" : "NONE",
             SpriteBank::GetInstance().IsReady() ? "OK" : "FAIL");
}

void EggoManager::RenderBootLogoFrame(Canvas480& fb, float anim_t) {
    fb.ClearBlack();
    uint32_t pri_rgb = SettingsStore::GetInstance().GetPrimaryRgb();
    Rgb pri = UnpackRgb(pri_rgb);
    uint16_t acc_be = PackHexBe565(pri_rgb);
    uint16_t wht_be = PackHexBe565(0xFFFFFF);

    float pulse = 0.86f + 0.14f * std::sin(anim_t * 3.2f);
    // Lush full-bleed AMOLED rim glow
    fb.DrawScreenBezelGlow(0.0f, 104.0f, 14.0f, acc_be, static_cast<uint8_t>(68.0f * pulse));

    // Bog-style minimalist sculpted glowing Eggo emblem centered slightly above wordmark
    constexpr float ecx = 240.0f, ecy = 180.0f;
    fb.DrawGlowFast(ecx, ecy, 38.0f, 126.0f, acc_be, static_cast<uint8_t>(92.0f * pulse));

    // Smooth vertical-shaded egg silhouette (Retina-AA scanlines)
    constexpr float kRx = 48.0f, kRy = 60.0f;
    for (int py = static_cast<int>(ecy - kRy); py <= static_cast<int>(ecy + kRy); ++py) {
        float ny = (static_cast<float>(py) + 0.5f - ecy) / kRy;
        if (ny <= -1.0f || ny >= 1.0f) continue;
        float base = std::sqrt(std::max(0.0f, 1.0f - ny * ny));
        float taper = 1.0f + 0.20f * ny - 0.06f * ny * ny;
        float hw = kRx * base * taper;
        if (hw < 0.8f) continue;
        float vt = (ny + 1.0f) * 0.5f;
        Rgb c = LerpRgb(LerpRgb(pri, {255, 255, 255}, 0.55f), ScaleRgb(pri, 0.72f), vt);
        fb.FillHLineSpanAA(ecx - hw, ecx + hw, py, PackBe565(c.r, c.g, c.b), 255);
    }
    // Glossy specular sheen + cute Bog twin-eye gleam on the egg emblem
    fb.FillEllipseRotFast(ecx - 16.0f, ecy - 22.0f, 14.0f, 6.2f, -0.55f, wht_be, 195);
    fb.FillRRectFast(ecx - 18.0f, ecy - 5.0f, 11.0f, 17.0f, 5.5f, PackHexBe565(0x0B0F1A), 245);
    fb.FillRRectFast(ecx + 7.0f, ecy - 5.0f, 11.0f, 17.0f, 5.5f, PackHexBe565(0x0B0F1A), 245);
    fb.FillCircleFast(ecx - 14.5f, ecy + 0.5f, 2.5f, wht_be, 255);
    fb.FillCircleFast(ecx + 10.5f, ecy + 0.5f, 2.5f, wht_be, 255);

    // Bold, crisp modern geometric "EGGO BOX" wordmark (Bog style, zero font/Board dependency!)
    fb.DrawVectorText(240.0f, 300.0f, "EGGO BOX", 4.6f, {248, 250, 255}, 255, true);
    // Animated subtle loading shimmer bar beneath logo while silent boot runs!
    fb.FillRRectFast(184.0f, 338.0f, 112.0f, 4.0f, 2.0f, PackHexBe565(0x1E293B), 220);
    float prog = std::clamp(anim_t / 2.4f, 0.14f, 1.0f);
    float bw = 112.0f * prog;
    fb.FillRRectFast(240.0f - bw * 0.5f, 338.0f, bw, 4.0f, 2.0f, acc_be, 245);

    // Minimalist version tag near bottom (Bog style)
    fb.DrawVectorText(240.0f, 408.0f, "V1.2", 2.0f, {100, 116, 139}, 215, true);
}

void EggoManager::ShowBootLogo() {
    if (panel_ == nullptr || fb_[0] == nullptr) return;
    Canvas480 canvas(fb_[0]);
    RenderBootLogoFrame(canvas, 0.0f);

    // Called during Board constructor — MUST NOT call Board::GetInstance() (would deadlock!).
    // Lock LVGL directly, pause its refresh timer so no white "initializing" screen ever paints,
    // and blit our sleek pure-black "Eggo Box" boot logo straight to the CO5300 panel!
    if (lvgl_port_lock(0)) {
        if (!lvgl_hidden_) {
            if (lv_display_t* lv_disp = lv_display_get_default()) {
                lv_display_enable_invalidation(lv_disp, false);
                if (lv_timer_t* refr = lv_display_get_refr_timer(lv_disp)) {
                    lv_timer_pause(refr);
                }
            }
            lvgl_hidden_ = true;
        }
        FlushRotatedStripsToLcd(panel_, fb_[0], dma_strip_, dma_strip_rows_, dma_strip_ping_,
                                kDefaultBootRot);
        lvgl_port_unlock();
    }
    boot_splash_elapsed_s_ = 0.0f;
    boot_splash_active_ = true;

    // Smooth Bog-style eased brightness ramp from 0% -> saved brightness (~270ms)
    if (backlight_ != nullptr) {
        constexpr int kSteps = 18;
        int target = SettingsStore::GetInstance().GetBrightness();
        for (int i = 1; i <= kSteps; ++i) {
            float t = static_cast<float>(i) / static_cast<float>(kSteps);
            float e = t * t * (3.0f - 2.0f * t);
            uint8_t b = static_cast<uint8_t>(std::clamp(static_cast<int>(e * target + 0.5f), 1, 100));
            backlight_->SetBrightness(b, false);
            vTaskDelay(pdMS_TO_TICKS(15));
        }
    }
}

void EggoManager::Start() {
    if (started_) return;
    started_ = true;

    ApplyRunModeEffects(SettingsStore::GetInstance().GetConfig().run_mode);

    // Core 0 (prio 2, below audio_output/opus_codec/AFE): Decoupled 100Hz I2C sensor task
    xTaskCreatePinnedToCore(SensorTaskEntry, "eggo_sensor", 4096, this, 2, &sensor_task_handle_, 0);
    // Core 1 (prio 7): Bog-style pipelined 80MHz QSPI full-frame presenter (~12ms/frame!)
    xTaskCreatePinnedToCore(PresentTaskEntry, "eggo_present", 4096, this, 7, &present_task_handle_, 1);
    // Core 1 (prio 5): Lock-free 60FPS physics + fast scanline render (overlaps QSPI DMA!)
    xTaskCreatePinnedToCore(Core1TaskEntry, "eggo_core1", 8192, this, 5, &task_handle_, 1);
    ESP_LOGI(TAG, "Eggo 60FPS pipeline started (Core0=Sensors, Core1=Present[7]+Render[5])");
}

bool EggoManager::IsEggoOwningDisplay() const {
    auto& app = Application::GetInstance();
    auto st = app.GetDeviceState();
    // Only yield screen to LVGL for Wi-Fi provisioning, OTA upgrade, audio test,
    // or when an actual 6-digit activation code must be read by the user!
    // Never flash white LVGL screen during silent background OTA version checks!
    if (st == kDeviceStateWifiConfiguring || st == kDeviceStateUpgrading ||
        st == kDeviceStateAudioTesting) {
        return false;
    }
    if (st == kDeviceStateActivating && app.HasActivationCodeToShow()) {
        return false;
    }
    return true;
}

void EggoManager::PostAction(std::function<void()> fn) {
    std::lock_guard<std::mutex> lock(state_mutex_);
    pending_actions_.push_back(std::move(fn));
}

ToyBase* EggoManager::FindToyLocked(const std::string& toy_id) {
    for (auto& t : toys_) {
        if (toy_id == t->id()) return t.get();
    }
    return nullptr;
}

ToyContext EggoManager::MakeToyContextLocked() {
    ToyContext ctx;
    auto& store = SettingsStore::GetInstance();
    ctx.primary_rgb = store.GetPrimaryRgb();
    ctx.secondary_rgb = store.GetSecondaryRgb();
    ctx.glow_rgb = store.GetGlowRgb();
    ctx.emit_ai_event = [this](const std::string& tag, const std::string& prompt, bool active_only) {
        EmitAiEvent(tag, prompt, active_only);
    };
    ctx.show_toast = [this](const std::string& msg) { ShowToast(msg, 1.5f); };
    ctx.request_sleep = [this]() { PostAction([this]() { EnterSleep(false); }); };
    return ctx;
}

void EggoManager::ShowToast(const std::string& msg, float duration_s) {
    std::lock_guard<std::mutex> lock(state_mutex_);
    toast_msg_ = msg;
    toast_timer_s_ = duration_s;
}

std::string EggoManager::ResolveToyId(const std::string& query) const {
    if (query.empty()) return "";
    if (query == "mood_face" || query.find("情绪") != std::string::npos ||
        query.find("待机") != std::string::npos || query.find("主页") != std::string::npos) {
        return "mood_face";
    }
    if (query == "drawer" || query.find("抽屉") != std::string::npos ||
        query.find("菜单") != std::string::npos || query.find("列表") != std::string::npos) {
        return "drawer";
    }
    for (const auto& t : toys_) {
        if (query == t->id() || query == t->name()) return t->id();
    }
    // Common Chinese aliases & substring matches so LLM voice commands always succeed
    static constexpr struct {
        const char* alias;
        const char* id;
    } kAliases[] = {
        {"地鼠", "whack_mole"},   {"2048", "game_2048"},      {"地牢", "dungeon_9"},
        {"肉鸽", "dungeon_9"},    {"开锁", "lock_pick"},      {"熄灯", "lights_out"},
        {"音律", "simon_says"},   {"记忆", "simon_says"},     {"体感", "bop_it"},
        {"指令", "bop_it"},       {"木鱼", "wooden_fish"},    {"功德", "wooden_fish"},
        {"果冻", "soft_jelly"},   {"迷宫", "marble_maze"},    {"番茄", "liquid_pomodoro"},
        {"极光", "fluid_aurora"}, {"流体", "fluid_aurora"},   {"桌球", "pool"},
        {"台球", "pool"},         {"套圈", "water_ring"},     {"烛火", "candle"},
        {"蜡烛", "candle"},       {"乐坊", "beat_pad"},       {"鼓垫", "beat_pad"},
        {"手碟", "beat_pad"},     {"打鼓", "beat_pad"},       {"沙漏", "hourglass"},
        {"秒表", "stopwatch"},    {"倒计时", "timer"},        {"计时", "timer"},
        {"计数", "counter"},      {"流沙", "zen_sand"},       {"骰子", "dice_box"},
        {"色子", "dice_box"},     {"泡泡", "bubble_wrap"},    {"机械", "mech_key"},
        {"键帽", "mech_key"},     {"按键", "mech_key"},       {"棘轮", "ratchet_dial"},
        {"旋钮", "ratchet_dial"}, {"呼吸", "box_breathing"},  {"雨滴", "rain_window"},
        {"下雨", "rain_window"},  {"转盘", "decision_wheel"}, {"吃什么", "decision_wheel"},
        {"水平", "bubble_level"}, {"接接乐", "gravity_catch"}, {"控制", "control_center"},
        {"亮度", "control_center"},{"校准", "imu_cal"},
    };
    for (const auto& a : kAliases) {
        if (query.find(a.alias) != std::string::npos) return a.id;
    }
    for (const auto& t : toys_) {
        std::string nm = t->name();
        if (query.find(nm) != std::string::npos || nm.find(query) != std::string::npos) {
            return t->id();
        }
    }
    return "";
}

std::string EggoManager::GetAppsStatusJson() const {
    auto& store = SettingsStore::GetInstance();
    auto cfg = store.GetConfig();
    std::string cur_id = GetActiveToyId();
    std::string cur_name = (cur_id == "mood_face") ? "情绪脸" : ((cur_id == "drawer") ? "应用抽屉" : cur_id);
    for (const auto& t : toys_) {
        if (cur_id == t->id()) {
            cur_name = t->name();
            break;
        }
    }
    cJSON* root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "device", "EggoBox 微趣匣（2.16寸方屏重力解压与AI游戏伴侣）");
    cJSON_AddStringToObject(root, "active_app_id", cur_id.c_str());
    cJSON_AddStringToObject(root, "active_app_name", cur_name.c_str());
    cJSON_AddNumberToObject(root, "merit_count", store.GetMeritCount());
    cJSON_AddStringToObject(root, "gravity_preset", GetGravityPreset().c_str());
    cJSON_AddStringToObject(root, "palette", cfg.palette_id.c_str());
    cJSON_AddNumberToObject(root, "brightness", cfg.brightness);
    std::string ip = GetLanIp();
    if (!ip.empty()) {
        cJSON_AddStringToObject(root, "studio_url", ("http://" + ip).c_str());
    }
    cJSON_AddStringToObject(
        root, "games",
        "打地鼠(whack_mole)、2048(game_2048)、地牢九宫格(dungeon_9)、极简开锁(lock_pick)、"
        "熄灯矩阵(lights_out)、音律记忆(simon_says)、体感指令机(bop_it)、重力迷宫(marble_maze)、"
        "发光桌球(pool)、水压套圈机(water_ring)、重力接接乐(gravity_catch)");
    cJSON_AddStringToObject(
        root, "fidget_and_calm",
        "软体果冻怪(soft_jelly)、电子木鱼(wooden_fish)、极光流体(fluid_aurora)、节奏乐坊(beat_pad)、"
        "机械大键(mech_key)、无限泡泡纸(bubble_wrap)、棘轮旋钮(ratchet_dial)、禅意流沙(zen_sand)、"
        "物理色子(dice_box)、四边呼吸(box_breathing)、电子烛火(candle)、雨滴玻璃窗(rain_window)");
    cJSON_AddStringToObject(
        root, "tools",
        "液面番茄钟(liquid_pomodoro)、重力沙漏(hourglass)、决策转盘(decision_wheel)、秒表(stopwatch)、"
        "倒计时(timer)、计数器(counter)、气泡水平仪(bubble_level)、控制中心(control_center)、重力校准(imu_cal)");
    char* raw = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    std::string out = raw ? raw : "{}";
    if (raw) cJSON_free(raw);
    return out;
}

bool EggoManager::InteractWithToy(const std::string& action, int value, std::string& out_reply) {
    if (action == "reset_merit") {
        SettingsStore::GetInstance().ResetMerit();
        PostAction([this]() {
            if (active_toy_ != nullptr && active_toy_id_ == "wooden_fish") {
                active_toy_->onMcpCommand("reset_merit", nullptr);
            }
            ShowToast("功德已清零", 1.3f);
        });
        out_reply = "已将电子木鱼功德清零（当前功德 0）";
        return true;
    }
    if (action == "tap_fish") {
        int cnt = std::clamp(value > 0 ? value : 1, 1, 10);
        PostAction([this, cnt]() {
            if (dnd_asleep_.load()) WakeFromSleep();
            if (active_toy_id_ != "wooden_fish") {
                if (active_toy_ != nullptr) active_toy_->onExit();
                active_toy_ = FindToyLocked("wooden_fish");
                if (active_toy_ != nullptr) {
                    screen_state_ = EggoScreenState::STATE_TOY;
                    active_toy_id_ = "wooden_fish";
                    ToyContext ctx = MakeToyContextLocked();
                    active_toy_->onEnter(ctx);
                }
            }
            if (active_toy_ != nullptr) {
                cJSON* p = cJSON_CreateObject();
                cJSON_AddNumberToObject(p, "value", cnt);
                active_toy_->onMcpCommand("tap_fish", p);
                cJSON_Delete(p);
            }
        });
        out_reply = "已帮你敲击电子木鱼 +" + std::to_string(cnt) +
                    "，预计功德累计 " +
                    std::to_string(SettingsStore::GetInstance().GetMeritCount() + cnt);
        return true;
    }
    if (action == "spin_wheel" || action == "roll_dice" || action == "set_hourglass") {
        std::string target_id = (action == "spin_wheel")
                                    ? "decision_wheel"
                                    : ((action == "roll_dice") ? "dice_box" : "hourglass");
        PostAction([this, target_id, action, value]() {
            if (dnd_asleep_.load()) WakeFromSleep();
            if (active_toy_id_ != target_id) {
                if (active_toy_ != nullptr) active_toy_->onExit();
                active_toy_ = FindToyLocked(target_id);
                if (active_toy_ != nullptr) {
                    screen_state_ = EggoScreenState::STATE_TOY;
                    active_toy_id_ = target_id;
                    ToyContext ctx = MakeToyContextLocked();
                    active_toy_->onEnter(ctx);
                }
            }
            if (active_toy_ != nullptr) {
                cJSON* p = cJSON_CreateObject();
                cJSON_AddNumberToObject(p, "value", value);
                active_toy_->onMcpCommand(action, p);
                cJSON_Delete(p);
            }
        });
        out_reply = "已执行互动指令：" + action;
        return true;
    }
    if (action == "reset" || action == "toggle_pause" || action == "shake_stun" ||
        action == "move") {
        PostAction([this, action, value]() {
            if (active_toy_ != nullptr) {
                cJSON* p = cJSON_CreateObject();
                cJSON_AddNumberToObject(p, "value", value);
                active_toy_->onMcpCommand(action, p);
                cJSON_Delete(p);
            }
        });
        out_reply = "已向当前应用发送动作：" + action;
        return true;
    }
    return false;
}

bool EggoManager::SwitchToToy(const std::string& raw_id) {
    std::string toy_id = ResolveToyId(raw_id);
    if (toy_id.empty()) return false;

    PostAction([this, toy_id]() {
        if (dnd_asleep_.load()) WakeFromSleep();
        idle_s_ = 0.0f;
        if (active_toy_ != nullptr) {
            active_toy_->onExit();
            active_toy_ = nullptr;
        }
        if (toy_id == "mood_face") {
            screen_state_ = EggoScreenState::STATE_MOOD_FACE;
            active_toy_id_ = "mood_face";
            Application::GetInstance().GetAudioService().EnableMicMonitor(false);
        } else if (toy_id == "drawer") {
            screen_state_ = EggoScreenState::STATE_DRAWER;
            active_toy_id_ = "drawer";
            drawer_view_.Reset();
            Application::GetInstance().GetAudioService().EnableMicMonitor(false);
        } else if (auto* t = FindToyLocked(toy_id)) {
            screen_state_ = EggoScreenState::STATE_TOY;
            active_toy_ = t;
            active_toy_id_ = toy_id;
            ToyContext ctx = MakeToyContextLocked();
            active_toy_->onEnter(ctx);
            bool need_mic = (toy_id == "candle");
            Application::GetInstance().GetAudioService().EnableMicMonitor(need_mic);
        }
    });
    return true;
}

void EggoManager::SetTheme(const std::string& palette_id, const std::string& custom_hex) {
    uint32_t hex = custom_hex.empty() ? 0 : SettingsStore::ParseHexColor(custom_hex);
    SettingsStore::GetInstance().SetPalette(palette_id, hex);
    PostAction([this]() {
        if (active_toy_ != nullptr) {
            ToyContext ctx = MakeToyContextLocked();
            active_toy_->onEnter(ctx);
        }
        ShowToast("主题配色已更新", 1.4f);
    });
}

bool EggoManager::SetWheelAndOpen(const std::string& title,
                                  const std::vector<std::string>& options) {
    if (title.empty() || options.size() < 2) return false;
    WheelGroup wg{title, options};
    SettingsStore::GetInstance().UpsertWheelGroup(wg, true);
    PostAction([this]() {
        if (dnd_asleep_.load()) WakeFromSleep();
        if (active_toy_ != nullptr) active_toy_->onExit();
        active_toy_ = FindToyLocked("decision_wheel");
        if (active_toy_ != nullptr) {
            screen_state_ = EggoScreenState::STATE_TOY;
            active_toy_id_ = "decision_wheel";
            ToyContext ctx = MakeToyContextLocked();
            active_toy_->onEnter(ctx);
            active_toy_->onMcpCommand("set_wheel", nullptr);
        }
    });
    return true;
}

bool EggoManager::StartPomodoro(double minutes, const std::string& label) {
    if (minutes <= 0.0 || minutes > 180.0) return false;
    PostAction([this, minutes, label]() {
        if (dnd_asleep_.load()) WakeFromSleep();
        if (active_toy_ != nullptr) active_toy_->onExit();
        active_toy_ = FindToyLocked("liquid_pomodoro");
        if (active_toy_ != nullptr) {
            screen_state_ = EggoScreenState::STATE_TOY;
            active_toy_id_ = "liquid_pomodoro";
            cJSON* p = cJSON_CreateObject();
            cJSON_AddNumberToObject(p, "minutes", minutes);
            if (!label.empty()) cJSON_AddStringToObject(p, "label", label.c_str());
            active_toy_->onMcpCommand("start_pomodoro", p);
            cJSON_Delete(p);
            ToyContext ctx = MakeToyContextLocked();
            active_toy_->onEnter(ctx);
        }
    });
    return true;
}

bool EggoManager::SetGravityPreset(const std::string& preset) {
    float scale = 1.0f;
    std::string toast = "重力：地球 (1.0G)";
    if (preset == "earth") {
        scale = 1.0f;
        toast = "重力：地球 (1.0G)";
    } else if (preset == "moon") {
        scale = 0.25f;
        toast = "重力：月球 (0.25G)";
    } else if (preset == "zero_g") {
        scale = 0.0f;
        toast = "重力：失重太空 (0G)";
    } else {
        return false;
    }
    imu_.SetGravityScale(scale);
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        gravity_preset_ = preset;
    }
    ShowToast(toast, 1.5f);
    return true;
}

bool EggoManager::SetPetMood(const std::string& mood_str, int duration_ms) {
    MoodType m = MoodType::NEUTRAL;
    if (mood_str == "happy" || mood_str == "laughing") m = MoodType::HAPPY;
    else if (mood_str == "loving" || mood_str == "kissy" || mood_str == "love") m = MoodType::LOVING;
    else if (mood_str == "excited" || mood_str == "funny" || mood_str == "delicious") m = MoodType::EXCITED;
    else if (mood_str == "surprised" || mood_str == "shocked") m = MoodType::SURPRISED;
    else if (mood_str == "angry") m = MoodType::ANGRY;
    else if (mood_str == "curious") m = MoodType::CURIOUS;
    else if (mood_str == "confused") m = MoodType::CONFUSED;
    else if (mood_str == "dizzy") m = MoodType::DIZZY;
    else if (mood_str == "sad") m = MoodType::SAD;
    else if (mood_str == "crying") m = MoodType::CRYING;
    else if (mood_str == "shy" || mood_str == "embarrassed") m = MoodType::SHY;
    else if (mood_str == "wink" || mood_str == "winking" || mood_str == "silly") m = MoodType::WINK;
    else if (mood_str == "cool") m = MoodType::COOL;
    else if (mood_str == "proud" || mood_str == "confident" || mood_str == "relaxed") m = MoodType::PROUD;
    else if (mood_str == "sleepy") m = MoodType::SLEEPY;
    else if (mood_str == "thinking") m = MoodType::THINKING;
    else if (mood_str == "yawning") m = MoodType::YAWNING;
    else if (mood_str == "neutral") m = MoodType::NEUTRAL;
    else return false;

    uint32_t dur = duration_ms > 0 ? static_cast<uint32_t>(duration_ms) : 4500u;
    PostAction([this, m, dur]() { mood_face_.SetMood(m, dur); });
    return true;
}

void EggoManager::SetBrightness(int pct, bool show_toast) {
    int clamped = std::clamp(pct, 10, 100);
    SettingsStore::GetInstance().SetBrightness(clamped);
    if (!dnd_asleep_.load() && backlight_ != nullptr) {
        backlight_->SetBrightness(static_cast<uint8_t>(clamped), false);
    }
    if (show_toast) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "屏幕亮度 · %d%%", clamped);
        ShowToast(buf, 1.3f);
    }
}

void EggoManager::CycleBrightness() {
    static constexpr int kLevels[4] = {25, 55, 80, 100};
    int cur = SettingsStore::GetInstance().GetBrightness();
    int next = kLevels[0];
    for (int i = 0; i < 4; ++i) {
        if (cur < kLevels[i] - 4) {
            next = kLevels[i];
            break;
        }
    }
    SetBrightness(next, true);
    AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, next >= 80 ? 2 : 0);
}

void EggoManager::RequestSleep() {
    PostAction([this]() { EnterSleep(false); });
}

void EggoManager::TriggerRehatch() {
    SettingsStore::GetInstance().SetHatched(false);
    PostAction([this]() {
        if (dnd_asleep_.load()) WakeFromSleep();
        if (active_toy_ != nullptr) {
            active_toy_->onExit();
            active_toy_ = nullptr;
        }
        screen_state_ = EggoScreenState::STATE_HATCHING;
        active_toy_id_ = "hatching";
        hatching_view_.Reset();
        ShowToast("已重置孵蛋仪式", 1.5f);
    });
}

void EggoManager::PreviewHatching() {
    PostAction([this]() {
        if (dnd_asleep_.load()) WakeFromSleep();
        if (active_toy_ != nullptr) {
            active_toy_->onExit();
            active_toy_ = nullptr;
        }
        screen_state_ = EggoScreenState::STATE_HATCHING;
        active_toy_id_ = "hatching";
        hatching_view_.Reset();
    });
}

void EggoManager::OnPhysicalButtonShortPress() {
    PostAction([this]() {
        if (dnd_asleep_.load()) {
            WakeFromSleep();
            return;
        }
        idle_s_ = 0.0f;
        if (screen_state_ == EggoScreenState::STATE_HATCHING) {
            TouchEvent ev{};
            ev.type = TouchType::TAP;
            ev.x = 240;
            ev.y = 240;
            hatching_view_.OnTouch(ev);
        } else if (screen_state_ == EggoScreenState::STATE_MOOD_FACE) {
            screen_state_ = EggoScreenState::STATE_DRAWER;
            active_toy_id_ = "drawer";
            drawer_view_.Reset();
            AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, 1);
        } else {
            if (active_toy_ != nullptr) {
                active_toy_->onExit();
                active_toy_ = nullptr;
            }
            screen_state_ = EggoScreenState::STATE_MOOD_FACE;
            active_toy_id_ = "mood_face";
            Application::GetInstance().GetAudioService().EnableMicMonitor(false);
            AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, 0);
        }
    });
}

void EggoManager::OnPhysicalButtonLongPress() {
    PostAction([this]() {
        if (dnd_asleep_.load()) WakeFromSleep();
        idle_s_ = 0.0f;
        auto cfg = SettingsStore::GetInstance().GetConfig();
        RunMode next = (cfg.run_mode == RunMode::LINKED) ? RunMode::SILENT : RunMode::LINKED;
        SettingsStore::GetInstance().SetRunMode(next);
        ApplyRunModeEffects(next);
        AudioSfxService::GetInstance().Play(SfxType::WIND_CHIME, next == RunMode::SILENT ? 0 : 3);
        ShowToast(next == RunMode::SILENT ? "静默纯盘模式 · 离线无打扰" : "小智联动模式 · 语音陪伴开启",
                  1.5f);
    });
}

void EggoManager::OnPhysicalButtonDoublePress() {
    PostAction([this]() {
        if (dnd_asleep_.load()) WakeFromSleep();
        idle_s_ = 0.0f;
        auto cfg = SettingsStore::GetInstance().GetConfig();
        int cur = 0;
        for (int i = 0; i < 5; ++i) {
            if (cfg.palette_id == kBuiltInPalettes[i].id) {
                cur = i;
                break;
            }
        }
        int next = (cur + 1) % 5;
        const auto& pal = kBuiltInPalettes[next];
        SettingsStore::GetInstance().SetPalette(pal.id, 0);
        if (active_toy_ != nullptr) {
            ToyContext ctx = MakeToyContextLocked();
            active_toy_->onEnter(ctx);
        }
        AudioSfxService::GetInstance().Play(SfxType::WIND_CHIME, next);
        ShowToast(std::string("主题色 · ") + pal.name_zh, 1.4f);
    });
}

void EggoManager::OnBootButtonShortPress() {
    if (dnd_asleep_.load()) {
        PostAction([this]() { WakeFromSleep(); });
        return;
    }
    idle_s_ = 0.0f;
    Application::GetInstance().ToggleChatState();
}

void EggoManager::OnBootButtonDoublePress() {
    PostAction([this]() {
        if (dnd_asleep_.load()) WakeFromSleep();
        idle_s_ = 0.0f;
        CycleBrightness();
    });
}

void EggoManager::OnPowerButtonShortPress() {
    PostAction([this]() {
        if (dnd_asleep_.load()) {
            WakeFromSleep();
            AudioSfxService::GetInstance().Play(SfxType::WIND_CHIME, 2);
        } else {
            EnterSleep(false);
        }
    });
}

void EggoManager::SetPwrButtonPoller(std::function<bool()> poller) {
    std::lock_guard<std::mutex> lock(state_mutex_);
    pwr_button_poller_ = std::move(poller);
}

void EggoManager::ApplyRunModeEffects(RunMode mode) {
    bool mute_ai = (mode == RunMode::SILENT) || dnd_asleep_.load();
    Application::GetInstance().SetEggoDndMuted(mute_ai);
}

void EggoManager::OnNetworkConnected(const std::string& ip_addr) {
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        lan_ip_ = ip_addr;
    }
    if (web_server_) {
        web_server_->Start();
    }
    ESP_LOGI(TAG, "LAN connected (%s), Eggo Studio ready at http://%s & http://eggobox.local",
             ip_addr.c_str(), ip_addr.c_str());
}

void EggoManager::OnNetworkDisconnected() {
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        lan_ip_.clear();
    }
    if (web_server_) {
        web_server_->Stop();
    }
}

void EggoManager::OnLlmEmotion(const std::string& emotion_str) {
    SetPetMood(emotion_str, 5000);
}

void EggoManager::RegisterMcpTools() {
    auto& mcp = McpServer::GetInstance();

    // 1. eggobox.list_apps — Primary self-awareness tool so Xiaozhi ALWAYS knows & introduces EggoBox apps!
    mcp.AddTool(
        "eggobox.list_apps",
        "你是「EggoBox 微趣匣」桌面智能解压与游戏伴侣，屏幕内置 32 款原创游戏、解压玩具、音乐盒与实用工具。"
        "当用户问「你会什么」「你有什么功能」「有什么好玩的」「能玩什么游戏」「现在开着什么应用」或「功德多少」时，"
        "必须调用此工具并主动介绍微趣匣里的应用（如打地鼠、2048、地牢九宫格、极简开锁、熄灯矩阵、音律记忆、体感指令机、"
        "软体果冻怪、重力迷宫、发光桌球、电子木鱼、极光流体、节奏乐坊、液面番茄钟、重力沙漏、决策转盘等），并询问想打开哪一款。",
        PropertyList(), [this](const PropertyList& /*props*/) -> ToolResult {
            return GetAppsStatusJson();
        });

    // 2. toy.switch — Open any of the 32 apps by ID or Chinese name!
    mcp.AddTool(
        "toy.switch",
        "切换微趣匣屏幕打开指定游戏或应用（支持传入英文ID或中文名）："
        "打地鼠=whack_mole, 2048=game_2048, 地牢九宫格=dungeon_9, 极简开锁=lock_pick, "
        "熄灯矩阵=lights_out, 音律记忆=simon_says, 体感指令机=bop_it, 软体果冻怪=soft_jelly, "
        "重力迷宫=marble_maze, 发光桌球=pool, 水压套圈机=water_ring, 重力接接乐=gravity_catch, "
        "电子木鱼=wooden_fish, 极光流体=fluid_aurora, 节奏乐坊=beat_pad, 机械大键=mech_key, "
        "无限泡泡纸=bubble_wrap, 棘轮旋钮=ratchet_dial, 禅意流沙=zen_sand, 物理色子=dice_box, "
        "四边呼吸=box_breathing, 电子烛火=candle, 雨滴玻璃窗=rain_window, 液面番茄钟=liquid_pomodoro, "
        "重力沙漏=hourglass, 决策转盘=decision_wheel, 秒表=stopwatch, 倒计时=timer, 计数器=counter, "
        "气泡水平仪=bubble_level, 控制中心=control_center, 重力校准=imu_cal, 情绪脸=mood_face, 抽屉=drawer。",
        PropertyList({Property("toy_id", kPropertyTypeString)}),
        [this](const PropertyList& props) -> ToolResult {
            auto raw = props["toy_id"].value<std::string>();
            std::string resolved = ResolveToyId(raw);
            if (resolved.empty() || !SwitchToToy(resolved)) {
                return std::unexpected("未找到对应微趣匣应用: " + raw);
            }
            std::string label = resolved;
            for (const auto& t : toys_) {
                if (resolved == t->id()) {
                    label = std::string(t->name()) + "(" + resolved + ")";
                    break;
                }
            }
            return std::string("已打开微趣匣应用：") + label;
        });

    // 3. toy.interact — Voice interaction with games & toys!
    mcp.AddTool(
        "toy.interact",
        "直接与微趣匣当前游戏或应用语音互动！参数 action 支持："
        "'tap_fish'（帮用户敲电子木鱼，value=1~10次）、'reset_merit'（木鱼功德清零）、"
        "'spin_wheel'（转动决策转盘）、'roll_dice'（摇物理色子）、"
        "'set_hourglass'（设置重力沙漏分钟数 value=1/3/5/10/15/30）、"
        "'shake_stun'（在打地鼠里释放震荡波破掉所有头盔怪的钢盔）、"
        "'reset'（重开当前游戏/重置计时器或沙漏）、'toggle_pause'（开始或暂停秒表/番茄钟）。",
        PropertyList({Property("action", kPropertyTypeString),
                      Property("value", kPropertyTypeInteger, 1, 0, 180)}),
        [this](const PropertyList& props) -> ToolResult {
            auto action = props["action"].value<std::string>();
            int value = props["value"].value<int>();
            std::string reply;
            if (!InteractWithToy(action, value, reply)) {
                return std::unexpected("不支持的互动动作: " + action);
            }
            return reply;
        });

    // 4. toy.set_theme
    mcp.AddTool(
        "toy.set_theme",
        "切换微趣匣发光主题配色（peach 蜜桃杏, butter 奶油黄, sage 鼠尾草绿, sky 晴空蓝, aurora 极光青）及可选自定义色 custom_hex (#RRGGBB)。",
        PropertyList({Property("palette_id", kPropertyTypeString, std::string("peach")),
                      Property("custom_hex", kPropertyTypeString, std::string(""))}),
        [this](const PropertyList& props) -> ToolResult {
            auto pid = props["palette_id"].value<std::string>();
            auto hex = props["custom_hex"].value<std::string>();
            SetTheme(pid, hex);
            return true;
        });

    // 5. toy.set_wheel
    mcp.AddTool(
        "toy.set_wheel",
        "自定义灵感决策转盘的标题和选项列表（如今天吃什么、周末玩什么），并立刻打开 decision_wheel 转动抽取结果。",
        PropertyList({Property("title", kPropertyTypeString),
                      Property("options", kPropertyTypeStringArray)}),
        [this](const PropertyList& props) -> ToolResult {
            auto title = props["title"].value<std::string>();
            auto options = props["options"].value<std::vector<std::string>>();
            if (options.size() < 2) {
                return std::unexpected("决策转盘至少需要 2 个选项");
            }
            if (!SetWheelAndOpen(title, options)) {
                return std::unexpected("更新转盘失败");
            }
            return std::string("已更新并转动决策转盘：") + title;
        });

    // 6. toy.start_pomodoro
    mcp.AddTool(
        "toy.start_pomodoro",
        "立刻打开液面番茄钟（liquid_pomodoro）并开始指定分钟数的专注倒计时。",
        PropertyList({Property("minutes", kPropertyTypeNumber, 1.0, 180.0),
                      Property("label", kPropertyTypeString, std::string("专注时刻"))}),
        [this](const PropertyList& props) -> ToolResult {
            double minutes = props["minutes"].value<double>();
            auto label = props["label"].value<std::string>();
            if (!StartPomodoro(minutes, label)) {
                return std::unexpected("无效的番茄钟时长");
            }
            return true;
        });

    // 7. toy.set_gravity_preset
    mcp.AddTool(
        "toy.set_gravity_preset",
        "切换微趣匣全局物理重力预设：'earth'（地球1.0G）、'moon'（月球低重力0.25G）或 'zero_g'（太空失重0G），立刻作用于物理玩具。",
        PropertyList({Property("preset", kPropertyTypeString)}),
        [this](const PropertyList& props) -> ToolResult {
            auto preset = props["preset"].value<std::string>();
            if (!SetGravityPreset(preset)) {
                return std::unexpected("preset 必须为 earth / moon / zero_g");
            }
            return true;
        });

    // 8. pet.set_mood
    mcp.AddTool(
        "pet.set_mood",
        "设置微趣匣情绪脸表情（happy, loving, excited, surprised, angry, curious, confused, dizzy, sad, crying, shy, wink, cool, proud, sleepy, thinking, yawning, neutral）。",
        PropertyList({Property("mood", kPropertyTypeString),
                      Property("duration_ms", kPropertyTypeInteger, 4500, 500, 60000)}),
        [this](const PropertyList& props) -> ToolResult {
            auto mood = props["mood"].value<std::string>();
            int dur = props["duration_ms"].value<int>();
            if (!SetPetMood(mood, dur)) {
                return std::unexpected("不支持的表情: " + mood);
            }
            return true;
        });

    ESP_LOGI(TAG, "Registered 8 EggoBox interactive MCP tools");
}

void EggoManager::EmitAiEvent(const std::string& tag, const std::string& prompt_text,
                              bool active_only) {
    auto cfg = SettingsStore::GetInstance().GetConfig();
    if (cfg.run_mode != RunMode::LINKED || dnd_asleep_.load()) return;
    if (cfg.talkativeness == Talkativeness::OFF) return;
    if (active_only && cfg.talkativeness != Talkativeness::ACTIVE) return;

    int64_t now = esp_timer_get_time();
    if (now - last_ai_event_us_ < 5000000LL) return;
    last_ai_event_us_ = now;

    std::string full_prompt = "[微趣匣事件:" + tag + "][宠物名:" + cfg.pet_name +
                              "][性格:" + cfg.personality + "] " + prompt_text;
    Application::GetInstance().SendEventPrompt(full_prompt);
}

std::vector<ToyMeta> EggoManager::GetAllToyMetas() const {
    std::vector<ToyMeta> metas;
    metas.reserve(toys_.size());
    for (const auto& t : toys_) {
        metas.push_back({t->id(), t->name(), ToyCategoryName(t->category())});
    }
    return metas;
}

std::string EggoManager::GetActiveToyId() const {
    std::lock_guard<std::mutex> lock(state_mutex_);
    return active_toy_id_;
}

std::string EggoManager::GetGravityPreset() const {
    std::lock_guard<std::mutex> lock(state_mutex_);
    return gravity_preset_;
}

std::string EggoManager::GetLanIp() const {
    std::lock_guard<std::mutex> lock(state_mutex_);
    return lan_ip_;
}

bool EggoManager::CaptureScreenshot(uint16_t* dst_rgb565, uint32_t timeout_ms) {
    if (dst_rgb565 == nullptr || shot_done_sem_ == nullptr) return false;
    std::lock_guard<std::mutex> lock(shot_mutex_);
    xSemaphoreTake(shot_done_sem_, 0);
    shot_dst_.store(dst_rgb565, std::memory_order_release);
    bool ok = (xSemaphoreTake(shot_done_sem_, pdMS_TO_TICKS(timeout_ms)) == pdTRUE);
    if (!ok) {
        shot_dst_.store(nullptr, std::memory_order_release);
    }
    return ok;
}

void EggoManager::EnterSleep(bool from_face_down) {
    if (dnd_asleep_.load()) return;
    dnd_asleep_.store(true);
    asleep_by_face_down_ = from_face_down;
    face_down_transition_ = false;
    Application::GetInstance().SetEggoDndMuted(true);
    Application::GetInstance().GetAudioService().EnableMicMonitor(false);
    if (backlight_ != nullptr) {
        backlight_->SetBrightness(0, false);
    }
    ESP_LOGI(TAG, "EggoBox entered sleep/DND (face_down=%d)", from_face_down ? 1 : 0);
}

void EggoManager::WakeFromSleep() {
    if (!dnd_asleep_.load()) return;
    dnd_asleep_.store(false);
    asleep_by_face_down_ = false;
    face_down_transition_ = false;
    idle_s_ = 0.0f;
    mood_face_.SetMood(MoodType::NEUTRAL, 0);
    if (backlight_ != nullptr) {
        int b = SettingsStore::GetInstance().GetBrightness();
        backlight_->SetBrightness(static_cast<uint8_t>(b), false);
    }
    ApplyRunModeEffects(SettingsStore::GetInstance().GetConfig().run_mode);
    if (screen_state_ == EggoScreenState::STATE_TOY && active_toy_id_ == "candle") {
        Application::GetInstance().GetAudioService().EnableMicMonitor(true);
    }
    ESP_LOGI(TAG, "EggoBox woke up from sleep/DND");
}

void EggoManager::UpdatePowerAndDnd(float dt, const ImuState& imu) {
    if (dnd_asleep_.load()) {
        bool picked_up = asleep_by_face_down_ && !imu.face_down_hold && (imu.az > -0.35f);
        bool woken_by_tap = imu.tap_detected || (imu.is_shaking && imu.shake_intensity > 0.35f);
        if (picked_up || woken_by_tap) {
            WakeFromSleep();
        }
        return;
    }

    if (imu.face_down_hold) {
        if (!face_down_transition_) {
            face_down_transition_ = true;
            face_down_anim_s_ = 0.65f;
            mood_face_.SetMood(MoodType::COVERED_SLEEP, 1500);
            Application::GetInstance().SetEggoDndMuted(true);
            AudioSfxService::GetInstance().Play(SfxType::WIND_CHIME, 0);
        } else {
            face_down_anim_s_ -= dt;
            if (face_down_anim_s_ <= 0.0f) {
                EnterSleep(true);
                return;
            }
        }
    } else {
        face_down_transition_ = false;
    }

    if (imu.shake_duration_s >= 2.0f && screen_state_ != EggoScreenState::STATE_HATCHING) {
        int64_t now = esp_timer_get_time();
        if (now - last_shake_dizzy_us_ >= 20000000LL) {
            last_shake_dizzy_us_ = now;
            mood_face_.SetMood(MoodType::DIZZY, 3200);
            EmitAiEvent("shake_dizzy",
                        "用户刚才把你连续猛摇了超过2秒，你现在头晕眼花转圈圈，请用你的人设简短吐槽一句话！",
                        true);
        }
    }

    float tilt_delta = std::fabs(imu.gravity_x - prev_gx_) + std::fabs(imu.gravity_y - prev_gy_);
    prev_gx_ = imu.gravity_x;
    prev_gy_ = imu.gravity_y;

    auto dev_st = Application::GetInstance().GetDeviceState();
    bool active_voice = (dev_st == kDeviceStateSpeaking || dev_st == kDeviceStateListening);
    if (tilt_delta > 0.05f || imu.is_shaking || imu.tap_detected || touch_active_ || active_voice ||
        screen_state_ == EggoScreenState::STATE_TOY) {
        idle_s_ = 0.0f;
    } else {
        idle_s_ += dt;
        int sleep_s = SettingsStore::GetInstance().GetSleepTimeoutS();
        if (sleep_s > 0 && idle_s_ >= static_cast<float>(sleep_s)) {
            EnterSleep(false);
        }
    }
}

// ============================================================================
// Core 0 Dedicated 100Hz I2C Sensor Task — Completely Decouples I2C from Render!
// ============================================================================
void EggoManager::SensorTaskEntry(void* arg) {
    static_cast<EggoManager*>(arg)->SensorLoop();
    vTaskDelete(nullptr);
}

void EggoManager::SensorLoop() {
    int64_t last_us = esp_timer_get_time();
    int64_t last_batt_us = 0;
    uint32_t tick = 0;
    bool prev_pressed = false;
    int16_t prev_tx = -1, prev_ty = -1;

    while (true) {
        int64_t now_us = esp_timer_get_time();
        float dt = static_cast<float>(now_us - last_us) * 1e-6f;
        last_us = now_us;
        if (dt <= 0.001f || dt > 0.25f) dt = 0.01f;
        tick++;

        bool sleeping = dnd_asleep_.load(std::memory_order_relaxed);
        auto& store = SettingsStore::GetInstance();
        ImuAxisConfig axis_cfg = store.GetImuAxisConfig();

        // 1. 100Hz QMI8658 IMU sampling (zero heap allocations!)
        imu_.Update(dt, axis_cfg, store.GetShakeThreshold(), store.GetFaceDownDelayMs());

        // 2. CST9220 touch polling (fast INT pin path + periodic safety poll)
        if (touch_ != nullptr && (!sleeping || (tick % 4 == 0))) {
            bool int_low = (gpio_get_level(GPIO_NUM_11) == 0);
            if (prev_pressed || int_low || ((tick % 3u) == 0)) {
                bool pressed = false;
                int16_t sx = 0, sy = 0;
                {
                    I2cBusGuard guard(15);
                    if (guard) {
                        esp_lcd_touch_point_data_t pt{};
                        uint8_t cnt = 0;
                        if (esp_lcd_touch_read_data(touch_) == ESP_OK &&
                            esp_lcd_touch_get_data(touch_, &pt, &cnt, 1) == ESP_OK && cnt > 0) {
                            pressed = true;
                            sx = std::clamp<int16_t>(static_cast<int16_t>(pt.x), 0, kScreenWidth - 1);
                            sy = std::clamp<int16_t>(static_cast<int16_t>(pt.y), 0, kScreenHeight - 1);
                        }
                    }
                }
                // Enqueue every press/release/move transition into lock-free 100Hz SPSC ring buffer
                // so ultra-fast taps (even <25ms) on MechKey / BeatPad are NEVER dropped!
                if (pressed != prev_pressed ||
                    (pressed && (sx != prev_tx || sy != prev_ty))) {
                    uint32_t head = touch_ring_head_.load(std::memory_order_relaxed);
                    uint32_t tail = touch_ring_tail_.load(std::memory_order_acquire);
                    if (head - tail < kTouchRingSize) {
                        touch_ring_[head & (kTouchRingSize - 1)] = {RawTouchSample{pressed, sx, sy},
                                                                    now_us};
                        touch_ring_head_.store(head + 1u, std::memory_order_release);
                    }
                    prev_tx = sx;
                    prev_ty = sy;
                }
                prev_pressed = pressed;
                uint8_t widx = touch_snap_idx_.load(std::memory_order_relaxed) ^ 1u;
                touch_snap_[widx] = RawTouchSample{pressed, sx, sy};
                touch_snap_idx_.store(widx, std::memory_order_release);
            }
        }

        // 2b. Poll AXP2101 PWR button short-press every ~80ms (under shared I2cBusGuard!)
        if ((tick % 8u) == 0 && pwr_button_poller_) {
            bool pwr_pressed = false;
            {
                I2cBusGuard guard(15);
                if (guard) pwr_pressed = pwr_button_poller_();
            }
            if (pwr_pressed) {
                OnPowerButtonShortPress();
            }
        }

        // 3. AXP2101 battery poll every 3 seconds
        if (!sleeping && (now_us - last_batt_us > 3000000LL)) {
            last_batt_us = now_us;
            int lvl = 100;
            bool chg = false, dis = false;
            if (Board::GetInstance().GetBatteryLevel(lvl, chg, dis)) {
                battery_level_.store(lvl, std::memory_order_relaxed);
                battery_charging_.store(chg, std::memory_order_relaxed);
            }
        }

        // 100Hz (10ms) when awake, 10Hz (100ms) when sleeping
        vTaskDelay(pdMS_TO_TICKS(sleeping ? 100 : 10));
    }
}

RawTouchSample EggoManager::ReadTouchSnapshot() const {
    uint8_t ridx = touch_snap_idx_.load(std::memory_order_acquire);
    return touch_snap_[ridx];
}

void EggoManager::ProcessTouchSample(const RawTouchSample& sample, int64_t now_us) {
    if (sample.pressed) {
        int16_t x = sample.x;
        int16_t y = sample.y;
        if (dnd_asleep_.load()) {
            WakeFromSleep();
            touch_active_ = true;
            touch_start_x_ = touch_last_x_ = x;
            touch_start_y_ = touch_last_y_ = y;
            touch_down_us_ = now_us;
            long_press_fired_ = true;
            return;
        }
        idle_s_ = 0.0f;
        if (!touch_active_) {
            touch_active_ = true;
            long_press_fired_ = false;
            touch_start_x_ = touch_last_x_ = x;
            touch_start_y_ = touch_last_y_ = y;
            touch_down_us_ = now_us;
            TouchEvent ev{TouchType::DOWN, x, y, x, y, 0, 0, 0};
            DispatchTouch(ev);
        } else {
            int16_t dx = x - touch_last_x_;
            int16_t dy = y - touch_last_y_;
            uint32_t hold_ms = static_cast<uint32_t>((now_us - touch_down_us_) / 1000);
            if (dx != 0 || dy != 0) {
                TouchEvent ev{TouchType::MOVE, x, y, touch_start_x_, touch_start_y_, dx, dy, hold_ms};
                DispatchTouch(ev);
                touch_last_x_ = x;
                touch_last_y_ = y;
            }
            if (!long_press_fired_ && hold_ms >= 900 &&
                std::abs(x - touch_start_x_) < 24 && std::abs(y - touch_start_y_) < 24) {
                long_press_fired_ = true;
                TouchEvent ev{TouchType::LONG_PRESS, x, y, touch_start_x_, touch_start_y_, 0, 0,
                              hold_ms};
                DispatchTouch(ev);
            }
        }
    } else if (touch_active_) {
        touch_active_ = false;
        uint32_t hold_ms = static_cast<uint32_t>((now_us - touch_down_us_) / 1000);
        TouchEvent up_ev{TouchType::UP, touch_last_x_, touch_last_y_, touch_start_x_, touch_start_y_,
                         0, 0, hold_ms};
        DispatchTouch(up_ev);

        if (!long_press_fired_ && hold_ms < 360 &&
            std::abs(touch_last_x_ - touch_start_x_) < 26 &&
            std::abs(touch_last_y_ - touch_start_y_) < 26) {
            TouchEvent tap_ev{TouchType::TAP, touch_last_x_, touch_last_y_, touch_start_x_,
                              touch_start_y_, 0, 0, hold_ms};
            DispatchTouch(tap_ev);
        }
    }
}

void EggoManager::DispatchTouch(const TouchEvent& ev) {
    if (ev.type == TouchType::UP) {
        int dx = ev.x - ev.start_x;
        int dy = ev.y - ev.start_y;
        if (screen_state_ == EggoScreenState::STATE_MOOD_FACE && ev.start_y > 405 && dy < -60 &&
            std::abs(dy) > std::abs(dx)) {
            screen_state_ = EggoScreenState::STATE_DRAWER;
            active_toy_id_ = "drawer";
            drawer_view_.Reset();
            AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, 1);
            return;
        }
        // Top swipe-down on MoodFace instantly opens WatchOS Control Center (Brightness / Volume)!
        if (screen_state_ == EggoScreenState::STATE_MOOD_FACE && ev.start_y < 85 && dy > 55 &&
            std::abs(dy) > std::abs(dx)) {
            if (auto* t = FindToyLocked("control_center")) {
                screen_state_ = EggoScreenState::STATE_TOY;
                active_toy_ = t;
                active_toy_id_ = "control_center";
                ToyContext ctx = MakeToyContextLocked();
                active_toy_->onEnter(ctx);
                AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, 2);
                return;
            }
        }
        if (screen_state_ == EggoScreenState::STATE_TOY && ev.start_y < 46 && dy > 95 &&
            std::abs(dy) > std::abs(dx) * 2.0f) {
            if (active_toy_ != nullptr) {
                active_toy_->onExit();
                active_toy_ = nullptr;
            }
            screen_state_ = EggoScreenState::STATE_MOOD_FACE;
            active_toy_id_ = "mood_face";
            Application::GetInstance().GetAudioService().EnableMicMonitor(false);
            AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, 0);
            return;
        }
        // Responsive horizontal swipe to cycle apps without conflicting with swipe-based games:
        // - Inward swipe from generous 72px left/right edge zone works in EVERY app!
        // - Full-screen crisp horizontal swipe also works in tap/tilt apps!
        if (screen_state_ == EggoScreenState::STATE_TOY) {
            bool from_left_edge = (ev.start_x < 72 && dx > 85);
            bool from_right_edge = (ev.start_x > 408 && dx < -85);
            bool edge_swipe = (from_left_edge || from_right_edge) &&
                              std::abs(dx) > std::abs(dy) * 1.45f && ev.hold_ms < 700;

            const std::string& aid = active_toy_id_;
            bool uses_drag_play = (aid == "game_2048" || aid == "dungeon_9" || aid == "pool" ||
                                   aid == "fluid_aurora" || aid == "zen_sand" ||
                                   aid == "rain_window" || aid == "soft_jelly" ||
                                   aid == "ratchet_dial" || aid == "control_center" ||
                                   aid == "beat_pad" || aid == "bubble_wrap");
            bool full_swipe = !uses_drag_play && std::abs(dx) > 105 &&
                              std::abs(dx) > std::abs(dy) * 1.70f && ev.hold_ms < 650;

            if (edge_swipe || full_swipe) {
                auto list = SettingsStore::GetInstance().GetConfig().enabled_toys;
                if (list.size() > 1) {
                    int cur_idx = 0;
                    for (size_t i = 0; i < list.size(); ++i) {
                        if (list[i] == active_toy_id_) {
                            cur_idx = static_cast<int>(i);
                            break;
                        }
                    }
                    // Swipe left (dx < 0) -> next app; swipe right (dx > 0) -> previous app
                    int dir = (dx < 0) ? 1 : -1;
                    int next_idx = (cur_idx + dir + static_cast<int>(list.size())) %
                                   static_cast<int>(list.size());
                    std::string next_id = list[next_idx];
                    if (auto* t = FindToyLocked(next_id)) {
                        if (active_toy_ != nullptr) active_toy_->onExit();
                        active_toy_ = t;
                        active_toy_id_ = next_id;
                        // Preserve current displayed orientation strictly across left/right app swipes!
                        preserve_rot_on_next_switch_ = true;
                        ToyContext ctx = MakeToyContextLocked();
                        active_toy_->onEnter(ctx);
                        Application::GetInstance().GetAudioService().EnableMicMonitor(
                            next_id == "candle");
                        AudioSfxService::GetInstance().Play(SfxType::RATCHET_TICK, dir > 0 ? 1 : 0);
                        ShowToast(std::string("‹ ") + t->name() + " ›", 1.1f);
                        return;
                    }
                }
            }
        }
    }

    switch (screen_state_) {
        case EggoScreenState::STATE_HATCHING:
            hatching_view_.OnTouch(ev);
            break;
        case EggoScreenState::STATE_MOOD_FACE:
            mood_face_.OnTouch(ev);
            break;
        case EggoScreenState::STATE_DRAWER: {
            auto ordered = SettingsStore::GetInstance().GetConfig().enabled_toys;
            auto act = drawer_view_.OnTouch(ev, ordered);
            if (act.close_drawer) {
                screen_state_ = EggoScreenState::STATE_MOOD_FACE;
                active_toy_id_ = "mood_face";
            } else if (act.selected) {
                SwitchToToy(act.toy_id);
            }
            break;
        }
        case EggoScreenState::STATE_TOY:
            if (active_toy_ != nullptr) {
                active_toy_->onTouch(ev);
            }
            break;
    }
}

void EggoManager::RenderToastOverlay(Canvas480& fb) {
    std::string msg;
    float t = 0.0f;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        if (toast_timer_s_ <= 0.0f || toast_msg_.empty()) return;
        msg = toast_msg_;
        t = toast_timer_s_;
    }
    uint8_t a = static_cast<uint8_t>(std::clamp(t * 420.0f, 0.0f, 240.0f));
    Rgb pri = UnpackRgb(SettingsStore::GetInstance().GetPrimaryRgb());
    fb.FillRoundedRectAA(56, 16, 368, 42, 21, {12, 14, 20}, a);
    fb.DrawRoundedRectAA(56, 16, 368, 42, 21, 1.4f, pri, a);
    fb.DrawUtf8Text(240, 37, msg, {255, 255, 255}, a, true);
}

void EggoManager::RenderFpsOverlay(Canvas480& fb) {
    if (!SettingsStore::GetInstance().GetShowFps()) return;
    int fps_i = static_cast<int>(current_fps_.load(std::memory_order_relaxed) + 0.5f);
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%02d FPS", std::clamp(fps_i, 0, 99));
    fb.FillRoundedRectAA(14, 14, 82, 24, 10, {10, 12, 16}, 195);
    Rgb col = (fps_i >= 45) ? Rgb{108, 245, 165}
                            : ((fps_i >= 30) ? Rgb{255, 215, 110} : Rgb{255, 105, 105});
    fb.DrawVectorText(55.0f, 26.0f, buf, 1.6f, col, 235, true);
}

void EggoManager::FlushFrameToLcd(const uint16_t* frame_buf, uint8_t rot) {
    if (panel_ == nullptr || frame_buf == nullptr) {
        return;
    }
    auto* display = Board::GetInstance().GetDisplay();
    if (display == nullptr) return;

    DisplayLockGuard lock(display);
    if (!lock) return;

    if (!lvgl_hidden_) {
        if (lv_display_t* lv_disp = lv_display_get_default()) {
            lv_display_enable_invalidation(lv_disp, false);
            if (lv_timer_t* refr = lv_display_get_refr_timer(lv_disp)) {
                lv_timer_pause(refr);
            }
        }
        lvgl_hidden_ = true;
    }

    FlushRotatedStripsToLcd(panel_, frame_buf, dma_strip_, dma_strip_rows_, dma_strip_ping_, rot);
}

void EggoManager::PresentTaskEntry(void* arg) {
    static_cast<EggoManager*>(arg)->PresentLoop();
    vTaskDelete(nullptr);
}

void EggoManager::PresentLoop() {
    while (true) {
        if (xSemaphoreTake(blit_ready_sem_, pdMS_TO_TICKS(50)) == pdTRUE) {
            int idx = front_fb_idx_.load(std::memory_order_acquire);
            uint8_t rot = front_rot_.load(std::memory_order_acquire);
            int64_t b0 = esp_timer_get_time();
            const uint16_t* src = fb_[idx];
            if (src != nullptr) {
                FlushFrameToLcd(src, rot);
            }
            float bms = static_cast<float>(esp_timer_get_time() - b0) * 0.001f;
            last_blit_ms_.store(bms, std::memory_order_relaxed);
            xSemaphoreGive(blit_done_sem_);
        }
    }
}

bool EggoManager::ShouldAutoRotateCurrentView() const {
    // Hourglass ALWAYS supports 4-way gravity rotation & auto-reset in all 4 directions!
    if (screen_state_ == EggoScreenState::STATE_TOY && active_toy_id_ == "hourglass") {
        return true;
    }
    if (!SettingsStore::GetInstance().GetAutoRotate()) return false;
    if (screen_state_ == EggoScreenState::STATE_MOOD_FACE ||
        screen_state_ == EggoScreenState::STATE_DRAWER) {
        return true;
    }
    if (screen_state_ == EggoScreenState::STATE_TOY && active_toy_ != nullptr) {
        // Fixed-orientation UI/fidget/tool/music apps follow gravity orientation cleanly;
        // 360-degree physics apps (jelly, maze, pomodoro, pool, etc.) stay 1:1 physical!
        const std::string& id = active_toy_id_;
        return (id == "stopwatch" || id == "timer" || id == "counter" || id == "mech_key" ||
                id == "box_breathing" || id == "decision_wheel" || id == "ratchet_dial" ||
                id == "bubble_wrap" || id == "beat_pad" || id == "control_center" ||
                id == "wooden_fish" || id == "whack_mole" || id == "dungeon_9" ||
                id == "lock_pick" || id == "lights_out" || id == "simon_says");
    }
    return false;
}

void EggoManager::UpdateAutoRotation(float dt, const ImuState& imu) {
    // 1. ALWAYS track physical 4-way gravity orientation continuously (even inside non-rotating
    //    apps!) so switching into ANY app immediately renders in the right direction with ZERO flash!
    float abs_x = std::fabs(imu.raw_gx);
    float abs_y = std::fabs(imu.raw_gy);
    float planar = std::max(abs_x, abs_y);

    bool is_hourglass =
        (screen_state_ == EggoScreenState::STATE_TOY && active_toy_id_ == "hourglass");
    float min_planar = is_hourglass ? 0.44f : 0.52f;
    float max_az = is_hourglass ? 0.86f : 0.80f;
    float hold_need = is_hourglass ? 0.22f : 0.28f;

    auto classify_instant = [&](uint8_t fallback) -> uint8_t {
        if (planar < 0.40f || std::fabs(imu.az) > 0.88f) return fallback;
        if (abs_y >= abs_x * 1.08f) return (imu.raw_gy >= 0.0f) ? 0u : 2u;
        if (abs_x >= abs_y * 1.08f) return (imu.raw_gx >= 0.0f) ? 1u : 3u;
        return fallback;
    };

    if (planar >= min_planar && std::fabs(imu.az) <= max_az) {
        uint8_t desired = latest_grav_rot_;
        if (abs_y >= abs_x * 1.12f) {
            desired = (imu.raw_gy >= 0.0f) ? 0u : 2u;
        } else if (abs_x >= abs_y * 1.12f) {
            desired = (imu.raw_gx >= 0.0f) ? 1u : 3u;
        }
        if (desired == latest_grav_rot_) {
            cand_rot_ = latest_grav_rot_;
            cand_rot_hold_s_ = 0.0f;
        } else if (desired == cand_rot_) {
            cand_rot_hold_s_ += dt;
            if (cand_rot_hold_s_ >= hold_need) {
                latest_grav_rot_ = desired;
                cand_rot_hold_s_ = 0.0f;
            }
        } else {
            cand_rot_ = desired;
            cand_rot_hold_s_ = 0.0f;
        }
    } else {
        cand_rot_ = latest_grav_rot_;
        cand_rot_hold_s_ = 0.0f;
    }

    // 2. Apply orientation immediately on Frame 0 whenever entering or switching views!
    bool auto_en = SettingsStore::GetInstance().GetAutoRotate();
    bool rot_ok = ShouldAutoRotateCurrentView();
    std::string cur_view = (screen_state_ == EggoScreenState::STATE_TOY)
                               ? active_toy_id_
                               : ((screen_state_ == EggoScreenState::STATE_DRAWER)
                                      ? "drawer"
                                      : ((screen_state_ == EggoScreenState::STATE_HATCHING)
                                             ? "hatching"
                                             : "mood_face"));
    bool view_changed = (cur_view != prev_rot_view_id_);

    if (!rot_ok) {
        if (!auto_en || screen_state_ == EggoScreenState::STATE_HATCHING) {
            active_rot_ = kDefaultBootRot;
            preserve_rot_on_next_switch_ = false;
        } else if (view_changed) {
            if (preserve_rot_on_next_switch_) {
                // Left/right swipe: stay strictly in current displayed orientation & lock there!
                latest_grav_rot_ = active_rot_;
                cand_rot_ = active_rot_;
                cand_rot_hold_s_ = 0.0f;
                preserve_rot_on_next_switch_ = false;
            } else if (!was_rot_eligible_) {
                // Direct switch between non-rotating views: respect current held orientation if clear,
                // otherwise keep current/default (kDefaultBootRot = buttons on TOP).
                active_rot_ = classify_instant(active_rot_);
            }
            // If coming from an auto-rotating view (MoodFace/Drawer), active_rot_ is already aligned!
        }
        // While staying inside a tilt/physics app, keep active_rot_ locked so tilting won't spin UI.
        was_rot_eligible_ = false;
        prev_rot_view_id_ = cur_view;
        return;
    }

    if (!was_rot_eligible_ || view_changed) {
        if (preserve_rot_on_next_switch_) {
            // Left/right swipe into an auto-rotating app: enter strictly in current orientation!
            latest_grav_rot_ = active_rot_;
            cand_rot_ = active_rot_;
            cand_rot_hold_s_ = 0.0f;
            preserve_rot_on_next_switch_ = false;
        } else {
            // Instant Frame-0 gravity snap on app open — defaults to kDefaultBootRot when flat!
            latest_grav_rot_ = classify_instant(latest_grav_rot_);
            active_rot_ = latest_grav_rot_;
            cand_rot_ = latest_grav_rot_;
            cand_rot_hold_s_ = 0.0f;
        }
        was_rot_eligible_ = true;
        prev_rot_view_id_ = cur_view;
    } else {
        active_rot_ = latest_grav_rot_;
    }
}

RawTouchSample EggoManager::MapTouchToLogical(RawTouchSample s, uint8_t rot) const {
    if (!s.pressed || rot == 0) return s;
    int16_t px = s.x, py = s.y;
    if (rot == 1) {
        s.x = static_cast<int16_t>((kScreenWidth - 1) - py);
        s.y = px;
    } else if (rot == 2) {
        s.x = static_cast<int16_t>((kScreenWidth - 1) - px);
        s.y = static_cast<int16_t>((kScreenHeight - 1) - py);
    } else if (rot == 3) {
        s.x = py;
        s.y = static_cast<int16_t>((kScreenHeight - 1) - px);
    }
    return s;
}

ImuState EggoManager::RotateImuForLogicalView(const ImuState& imu, uint8_t rot) const {
    if (rot == 0) return imu;
    ImuState r = imu;
    if (rot == 1) {
        r.ax = -imu.ay;
        r.ay = imu.ax;
        r.roll = -imu.pitch;
        r.pitch = imu.roll;
        r.gravity_x = -imu.gravity_y;
        r.gravity_y = imu.gravity_x;
        r.raw_gx = -imu.raw_gy;
        r.raw_gy = imu.raw_gx;
        r.linear_ax = -imu.linear_ay;
        r.linear_ay = imu.linear_ax;
    } else if (rot == 2) {
        r.ax = -imu.ax;
        r.ay = -imu.ay;
        r.roll = -imu.roll;
        r.pitch = -imu.pitch;
        r.gravity_x = -imu.gravity_x;
        r.gravity_y = -imu.gravity_y;
        r.raw_gx = -imu.raw_gx;
        r.raw_gy = -imu.raw_gy;
        r.linear_ax = -imu.linear_ax;
        r.linear_ay = -imu.linear_ay;
    } else if (rot == 3) {
        r.ax = imu.ay;
        r.ay = -imu.ax;
        r.roll = imu.pitch;
        r.pitch = -imu.roll;
        r.gravity_x = imu.gravity_y;
        r.gravity_y = -imu.gravity_x;
        r.raw_gx = imu.raw_gy;
        r.raw_gy = -imu.raw_gx;
        r.linear_ax = imu.linear_ay;
        r.linear_ay = -imu.linear_ax;
    }
    return r;
}

void EggoManager::Core1TaskEntry(void* arg) {
    static_cast<EggoManager*>(arg)->Core1Loop();
    vTaskDelete(nullptr);
}

void EggoManager::Core1Loop() {
    int64_t last_us = esp_timer_get_time();
    int64_t last_wdt_yield_us = last_us;
    fps_window_start_us_ = last_us;
    fps_frame_count_ = 0;

    while (true) {
        int64_t now_us = esp_timer_get_time();
        float dt = static_cast<float>(now_us - last_us) * 1e-6f;
        last_us = now_us;
        if (dt <= 0.001f || dt > 0.25f) dt = 0.0167f;

        // Drain pending cross-core actions
        std::vector<std::function<void()>> actions;
        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            if (!pending_actions_.empty()) {
                actions.swap(pending_actions_);
            }
            if (toast_timer_s_ > 0.0f) {
                toast_timer_s_ = std::max(0.0f, toast_timer_s_ - dt);
            }
        }
        for (auto& fn : actions) {
            fn();
        }

        // ZERO I2C on Core 1: Read lock-free IMU & drain 100Hz Touch event ring buffer!
        ImuState imu_state = imu_.ReadSnapshotAndConsumePulses();
        UpdateAutoRotation(dt, imu_state);
        uint8_t cur_rot = active_rot_;
        if (!boot_splash_active_) {
            bool drained = false;
            uint32_t tail = touch_ring_tail_.load(std::memory_order_relaxed);
            uint32_t head = touch_ring_head_.load(std::memory_order_acquire);
            while (tail != head) {
                QueuedTouch qt = touch_ring_[tail & (kTouchRingSize - 1)];
                tail++;
                touch_ring_tail_.store(tail, std::memory_order_release);
                ProcessTouchSample(MapTouchToLogical(qt.sample, cur_rot), qt.ts_us);
                drained = true;
            }
            if (!drained) {
                // Keep long-press timer advancing while finger is held stationary
                RawTouchSample touch_sample = MapTouchToLogical(ReadTouchSnapshot(), cur_rot);
                if (touch_sample.pressed || touch_active_) {
                    ProcessTouchSample(touch_sample, now_us);
                }
            }
            // Re-sync orientation immediately if touch switched views -> ZERO 1-frame orientation flash!
            UpdateAutoRotation(0.0f, imu_state);
            cur_rot = active_rot_;
        } else {
            // Discard any touch events during boot splash
            touch_ring_tail_.store(touch_ring_head_.load(std::memory_order_acquire),
                                   std::memory_order_release);
        }

        // Power / DND / Auto-sleep management
        UpdatePowerAndDnd(dt, imu_state);

        if (dnd_asleep_.load()) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }

        // Yield screen cleanly to Xiaozhi LVGL during Wi-Fi setup / OTA / Activation
        if (!IsEggoOwningDisplay()) {
            if (lvgl_hidden_) {
                if (auto* disp = Board::GetInstance().GetDisplay()) {
                    DisplayLockGuard lock(disp);
                    if (lock) {
                        if (lv_display_t* lv_disp = lv_display_get_default()) {
                            lv_display_enable_invalidation(lv_disp, true);
                            if (lv_timer_t* refr = lv_display_get_refr_timer(lv_disp)) {
                                lv_timer_resume(refr);
                            }
                        }
                        if (lv_obj_t* scr = lv_screen_active()) {
                            lv_obj_invalidate(scr);
                        }
                        lvgl_hidden_ = false;
                    }
                }
            }
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }

        auto& app = Application::GetInstance();
        DeviceState dev_st = app.GetDeviceState();
        bool is_listening = (dev_st == kDeviceStateListening);
        bool is_speaking = (dev_st == kDeviceStateSpeaking || dev_st == kDeviceStateNotifying);
        float mic_rms = app.GetAudioService().GetMicRms();

        // Auto-exit idle Listening after 4.0s of silence so Xiaozhi doesn't hang waiting!
        if (is_listening) {
            bool voiced = app.GetAudioService().IsVoiceDetected() || (mic_rms > 0.04f);
            if (voiced) {
                listening_silent_s_ = 0.0f;
                listening_exit_sent_ = false;
            } else {
                listening_silent_s_ += dt;
                if (listening_silent_s_ >= 4.0f && !listening_exit_sent_) {
                    listening_exit_sent_ = true;
                    app.ExitListeningNow();
                }
            }
        } else {
            listening_silent_s_ = 0.0f;
            listening_exit_sent_ = false;
        }

        // Hold sleek breathing "EGGO BOX" boot logo silently while Wi-Fi / Audio / OTA finish
        // initializing in the background (min 2.2s, max 4.6s cap -> ZERO white flash!)
        if (boot_splash_active_) {
            boot_splash_elapsed_s_ += dt;
            bool init_done = (dev_st != kDeviceStateStarting && dev_st != kDeviceStateActivating);
            if ((boot_splash_elapsed_s_ >= 2.2f && init_done) || boot_splash_elapsed_s_ >= 4.6f) {
                boot_splash_active_ = false;
            } else {
                uint16_t* target_buf = fb_[back_fb_idx_];
                if (target_buf != nullptr) {
                    Canvas480 canvas(target_buf);
                    RenderBootLogoFrame(canvas, boot_splash_elapsed_s_);
                    xSemaphoreTake(blit_done_sem_, portMAX_DELAY);
                    front_rot_.store(kDefaultBootRot, std::memory_order_release);
                    front_fb_idx_.store(back_fb_idx_, std::memory_order_release);
                    back_fb_idx_ ^= 1;
                    xSemaphoreGive(blit_ready_sem_);
                }
                vTaskDelay(pdMS_TO_TICKS(16));
                continue;
            }
        }

        // Step active view / toy
        ImuState view_imu = RotateImuForLogicalView(imu_state, cur_rot);
        switch (screen_state_) {
            case EggoScreenState::STATE_HATCHING: {
                if (hatching_view_.Update(dt, view_imu)) {
                    screen_state_ = EggoScreenState::STATE_MOOD_FACE;
                    active_toy_id_ = "mood_face";
                    mood_face_.SetMood(MoodType::HAPPY, 4500);
                    EmitAiEvent("hatched_greeting",
                                "你刚刚破壳孵化出来第一次见到主人！请用温暖可爱的一句话向主人打招呼做自我介绍。",
                                false);
                }
                break;
            }
            case EggoScreenState::STATE_MOOD_FACE:
                mood_face_.Update(dt, view_imu, mic_rms, is_listening, is_speaking);
                break;
            case EggoScreenState::STATE_DRAWER:
                drawer_view_.Update(dt);
                break;
            case EggoScreenState::STATE_TOY:
                if (active_toy_ != nullptr) {
                    active_toy_->onUpdate(dt, view_imu, mic_rms);
                }
                break;
        }

        // Render into PSRAM backbuffer while eggo_present DMAs the previous frame in parallel!
        uint16_t* target_buf = fb_[back_fb_idx_];
        int64_t wait_us = 0;
        if (target_buf != nullptr) {
            int64_t r0 = esp_timer_get_time();
            Canvas480 canvas(target_buf);
            auto& store = SettingsStore::GetInstance();
            uint32_t pri_rgb = store.GetPrimaryRgb();
            uint32_t sec_rgb = store.GetSecondaryRgb();
            RunMode run_mode = store.GetRunMode();
            int batt = battery_level_.load(std::memory_order_relaxed);
            bool chg = battery_charging_.load(std::memory_order_relaxed);

            if (face_down_transition_) {
                mood_face_.Render(canvas, pri_rgb, sec_rgb, false, false,
                                  run_mode == RunMode::SILENT, batt, chg);
            } else {
                switch (screen_state_) {
                    case EggoScreenState::STATE_HATCHING:
                        hatching_view_.Render(canvas);
                        break;
                    case EggoScreenState::STATE_MOOD_FACE:
                        mood_face_.Render(canvas, pri_rgb, sec_rgb, is_listening, is_speaking,
                                          run_mode == RunMode::SILENT, batt, chg);
                        break;
                    case EggoScreenState::STATE_DRAWER: {
                        auto enabled_toys = store.GetConfig().enabled_toys;
                        drawer_view_.Render(canvas, enabled_toys, toys_, pri_rgb, sec_rgb,
                                            GetLanIp(), run_mode);
                        break;
                    }
                    case EggoScreenState::STATE_TOY:
                        if (active_toy_ != nullptr) {
                            active_toy_->onRender(canvas);
                        }
                        break;
                }
            }

            RenderToastOverlay(canvas);
            RenderFpsOverlay(canvas);
            if (uint16_t* shot = shot_dst_.exchange(nullptr, std::memory_order_acq_rel);
                shot != nullptr) {
                std::memcpy(shot, target_buf, kScreenWidth * kScreenHeight * sizeof(uint16_t));
                if (shot_done_sem_ != nullptr) {
                    xSemaphoreGive(shot_done_sem_);
                }
            }
            int64_t r1 = esp_timer_get_time();
            last_render_ms_.store(static_cast<float>(r1 - r0) * 0.001f, std::memory_order_relaxed);

            // Wait for previous QSPI DMA frame to complete, then immediately hand off new frame!
            xSemaphoreTake(blit_done_sem_, portMAX_DELAY);
            wait_us = esp_timer_get_time() - r1;
            front_rot_.store(cur_rot, std::memory_order_release);
            front_fb_idx_.store(back_fb_idx_, std::memory_order_release);
            back_fb_idx_ ^= 1;
            xSemaphoreGive(blit_ready_sem_);
        }

        // Update 0.5-second rolling FPS readout
        fps_frame_count_++;
        int64_t end_us = esp_timer_get_time();
        int64_t win_us = end_us - fps_window_start_us_;
        if (win_us >= 500000LL) {
            float fps = static_cast<float>(fps_frame_count_) * 1e6f / static_cast<float>(win_us);
            current_fps_.store(fps, std::memory_order_relaxed);
            fps_window_start_us_ = end_us;
            fps_frame_count_ = 0;
        }

        // During active Xiaozhi TTS speech, keep gameplay silky (~24-26 FPS) with a tiny
        // adaptive breathing yield so Core 0 Opus decoding stays 100% stutter-free!
        if (is_speaking) {
            int64_t frame_ms = (end_us - now_us) / 1000;
            int pad_ms = std::clamp<int>(38 - static_cast<int>(frame_ms), 4, 12);
            vTaskDelay(pdMS_TO_TICKS(pad_ms));
            last_wdt_yield_us = end_us;
        } else if (wait_us < 1500 && (end_us - last_wdt_yield_us) > 250000LL) {
            // Keep IDLE1 watchdog fed even if a heavy frame exceeds blit time (zero penalty at 60FPS)
            last_wdt_yield_us = end_us;
            vTaskDelay(1);
        } else if (wait_us >= 1500) {
            last_wdt_yield_us = end_us;
        }
    }
}

}  // namespace eggo
