#include "eggo/settings_store.h"

#include "settings.h"

#include <esp_log.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace eggo {

namespace {
constexpr const char* TAG = "EggoSettings";
constexpr const char* kNvsNs = "eggo_cfg";

uint32_t ComplementaryRgb(uint32_t rgb) {
    int r = (rgb >> 16) & 0xFF;
    int g = (rgb >> 8) & 0xFF;
    int b = rgb & 0xFF;
    int nr = std::clamp((r * 2 + b * 3) / 5 + 30, 80, 255);
    int ng = std::clamp((g * 2 + r * 3) / 5 + 20, 80, 255);
    int nb = std::clamp((b * 2 + g * 3) / 5 + 35, 80, 255);
    return (static_cast<uint32_t>(nr) << 16) | (static_cast<uint32_t>(ng) << 8) |
           static_cast<uint32_t>(nb);
}
}  // namespace

SettingsStore& SettingsStore::GetInstance() {
    static SettingsStore instance;
    return instance;
}

SettingsStore::SettingsStore() { EnsureDefaultsLocked(); }

// Full 32-toy Apple Watch Honeycomb lineup
std::vector<std::string> SettingsStore::DefaultToyIds() {
    return {
        // Ring 1: 6 signature apps immediately surrounding center mood_face
        "soft_jelly",
        "marble_maze",
        "liquid_pomodoro",
        "fluid_aurora",
        "wooden_fish",
        "pool",
        // Ring 2: Arcade & Puzzle Suite + Creative & Control Center
        "whack_mole",
        "game_2048",
        "dungeon_9",
        "lock_pick",
        "lights_out",
        "simon_says",
        "bop_it",
        "beat_pad",
        "control_center",
        "water_ring",
        "candle",
        "stopwatch",
        "timer",
        "counter",
        "hourglass",
        "imu_cal",
        "zen_sand",
        "dice_box",
        "bubble_wrap",
        "mech_key",
        "ratchet_dial",
        "box_breathing",
        "rain_window",
        "decision_wheel",
        "bubble_level",
        "gravity_catch",
    };
}

std::vector<WheelGroup> SettingsStore::DefaultWheelGroups() {
    return {
        {"今天吃什么", {"火锅", "日料拉面", "轻食沙拉", "麻辣烫", "烤肉", "意面披萨"}},
        {"周末玩什么", {"看场电影", "城市漫步", "咖啡馆发呆", "桌游密室", "公园骑行", "宅家追剧"}},
        {"灵感小任务", {"深呼吸1分钟", "喝一杯温水", "伸个大懒腰", "写三件开心事", "远眺窗外", "听一首轻音乐"}},
    };
}

uint32_t SettingsStore::ParseHexColor(const std::string& hex_str) {
    if (hex_str.empty()) return 0;
    const char* p = hex_str.c_str();
    if (*p == '#') ++p;
    if (*p == '0' && (*(p + 1) == 'x' || *(p + 1) == 'X')) p += 2;
    char* end = nullptr;
    unsigned long val = std::strtoul(p, &end, 16);
    if (end == p) return 0;
    return static_cast<uint32_t>(val & 0xFFFFFFu);
}

std::string SettingsStore::FormatHexColor(uint32_t rgb) {
    char buf[10];
    std::snprintf(buf, sizeof(buf), "#%06lX", static_cast<unsigned long>(rgb & 0xFFFFFFu));
    return std::string(buf);
}

void SettingsStore::EnsureDefaultsLocked() {
    if (cfg_.enabled_toys.empty()) {
        cfg_.enabled_toys = DefaultToyIds();
    }
    if (cfg_.wheel_groups.empty()) {
        cfg_.wheel_groups = DefaultWheelGroups();
    }
    if (cfg_.pet_name.empty()) {
        cfg_.pet_name = "蛋宝";
    }
    if (cfg_.palette_id.empty()) {
        cfg_.palette_id = "peach";
    }
    if (cfg_.personality.empty()) {
        cfg_.personality = "温柔治愈";
    }
    for (int i = 0; i < 3; ++i) {
        if (cfg_.pomodoro_presets[i] < 1) cfg_.pomodoro_presets[i] = (i == 0 ? 5 : (i == 1 ? 15 : 25));
        if (cfg_.pomodoro_presets[i] > 180) cfg_.pomodoro_presets[i] = 180;
    }
    cfg_.shake_threshold = std::clamp(cfg_.shake_threshold, 0.8f, 4.0f);
    cfg_.face_down_delay_ms = std::clamp(cfg_.face_down_delay_ms, 300, 10000);
    cfg_.sleep_timeout_s = std::clamp(cfg_.sleep_timeout_s, 0, 3600);
    cfg_.sfx_volume = std::clamp(cfg_.sfx_volume, 0, 100);
    cfg_.brightness = std::clamp(cfg_.brightness, 10, 100);
    cfg_.merit_count = std::max(0, cfg_.merit_count);
    cfg_.imu_sensitivity = std::clamp(cfg_.imu_sensitivity, 0.5f, 2.0f);
}

void SettingsStore::Load() {
    std::lock_guard<std::mutex> lock(mutex_);
    Settings nvs(kNvsNs, false);

    cfg_.hatched = nvs.GetBool("hatched", false);
    cfg_.pet_name = nvs.GetString("pet_name", "蛋宝");
    cfg_.palette_id = nvs.GetString("palette_id", "peach");
    cfg_.custom_hex = static_cast<uint32_t>(nvs.GetInt("custom_hex", 0));
    cfg_.personality = nvs.GetString("personality", "温柔治愈");
    cfg_.run_mode = static_cast<RunMode>(std::clamp(static_cast<int>(nvs.GetInt("run_mode", 0)), 0, 1));
    cfg_.talkativeness = static_cast<Talkativeness>(
        std::clamp(static_cast<int>(nvs.GetInt("talk", 0)), 0, 2));
    cfg_.pomodoro_presets[0] = nvs.GetInt("pomo_0", 5);
    cfg_.pomodoro_presets[1] = nvs.GetInt("pomo_1", 15);
    cfg_.pomodoro_presets[2] = nvs.GetInt("pomo_2", 25);
    cfg_.shake_threshold = static_cast<float>(nvs.GetInt("shake_th", 155)) / 100.0f;
    cfg_.face_down_delay_ms = nvs.GetInt("fd_delay", 1000);
    cfg_.sleep_timeout_s = nvs.GetInt("sleep_s", 120);
    cfg_.sfx_volume = nvs.GetInt("sfx_vol", 75);
    cfg_.brightness = std::clamp(static_cast<int>(nvs.GetInt("bright", 85)), 10, 100);
    cfg_.merit_count = std::max(0, static_cast<int>(nvs.GetInt("merit", 0)));
    cfg_.catch_high_score = nvs.GetInt("catch_hi", 0);

    // Runtime IMU calibration & debug FPS
    cfg_.imu_swap_xy = nvs.GetBool("imu_swxy", EGGO_IMU_SWAP_XY != 0);
    cfg_.imu_invert_x = nvs.GetBool("imu_invx", EGGO_IMU_INVERT_X != 0);
    cfg_.imu_invert_y = nvs.GetBool("imu_invy", EGGO_IMU_INVERT_Y != 0);
    cfg_.imu_invert_z = nvs.GetBool("imu_invz", EGGO_IMU_INVERT_Z != 0);
    cfg_.imu_sensitivity = static_cast<float>(nvs.GetInt("imu_sens", 100)) / 100.0f;
    cfg_.show_fps = nvs.GetBool("show_fps", false);
    cfg_.auto_rotate = nvs.GetBool("auto_rot", true);

    // Migrate v1..v4 -> v5: ensure beat_pad is included & auto_rotate defaults ON!
    int cfg_ver = nvs.GetInt("cfg_ver", 1);
    std::string toys_csv = nvs.GetString("toys_csv", "");
    cfg_.enabled_toys.clear();
    if (cfg_ver >= 4 && !toys_csv.empty()) {
        size_t pos = 0;
        while (pos < toys_csv.size()) {
            size_t comma = toys_csv.find(',', pos);
            std::string item = (comma == std::string::npos) ? toys_csv.substr(pos)
                                                            : toys_csv.substr(pos, comma - pos);
            if (!item.empty()) {
                cfg_.enabled_toys.push_back(item);
            }
            if (comma == std::string::npos) break;
            pos = comma + 1;
        }
    }
    if (cfg_ver < 4) {
        cfg_.imu_swap_xy = false;
        cfg_.imu_invert_x = false;
        cfg_.imu_invert_y = false;
        cfg_.imu_invert_z = false;
        cfg_.talkativeness = Talkativeness::OFF;
    }
    if (cfg_ver < 6 && !cfg_.enabled_toys.empty()) {
        static constexpr const char* kNewV6[4] = {
            "beat_pad", "control_center", "fluid_aurora", "wooden_fish"
        };
        for (const char* nid : kNewV6) {
            if (std::find(cfg_.enabled_toys.begin(), cfg_.enabled_toys.end(), nid) ==
                cfg_.enabled_toys.end()) {
                size_t ins = std::min<size_t>(6, cfg_.enabled_toys.size());
                cfg_.enabled_toys.insert(cfg_.enabled_toys.begin() + static_cast<ptrdiff_t>(ins),
                                         nid);
            }
        }
    }
    // Always strip retired pixel_box from saved lists (v7 cleanup)
    cfg_.enabled_toys.erase(
        std::remove(cfg_.enabled_toys.begin(), cfg_.enabled_toys.end(), "pixel_box"),
        cfg_.enabled_toys.end());
    // Migrate v1..v7 -> v8: auto-append all 7 new arcade & puzzle games!
    if (cfg_ver < 8 && !cfg_.enabled_toys.empty()) {
        static constexpr const char* kNewV8[7] = {
            "whack_mole", "game_2048", "dungeon_9", "lock_pick",
            "lights_out", "simon_says", "bop_it"
        };
        for (const char* nid : kNewV8) {
            if (std::find(cfg_.enabled_toys.begin(), cfg_.enabled_toys.end(), nid) ==
                cfg_.enabled_toys.end()) {
                size_t ins = std::min<size_t>(6, cfg_.enabled_toys.size());
                cfg_.enabled_toys.insert(cfg_.enabled_toys.begin() + static_cast<ptrdiff_t>(ins),
                                         nid);
            }
        }
    }

    // Wheel groups JSON
    std::string wheel_json = nvs.GetString("wheel_json", "");
    cfg_.wheel_groups.clear();
    if (!wheel_json.empty()) {
        cJSON* root = cJSON_Parse(wheel_json.c_str());
        if (root && cJSON_IsArray(root)) {
            cJSON* grp = nullptr;
            cJSON_ArrayForEach(grp, root) {
                cJSON* title = cJSON_GetObjectItem(grp, "title");
                cJSON* opts = cJSON_GetObjectItem(grp, "options");
                if (cJSON_IsString(title) && cJSON_IsArray(opts)) {
                    WheelGroup wg;
                    wg.title = title->valuestring;
                    cJSON* opt = nullptr;
                    cJSON_ArrayForEach(opt, opts) {
                        if (cJSON_IsString(opt) && opt->valuestring[0] != '\0') {
                            wg.options.emplace_back(opt->valuestring);
                        }
                    }
                    if (!wg.title.empty() && wg.options.size() >= 2) {
                        cfg_.wheel_groups.push_back(std::move(wg));
                    }
                }
            }
        }
        if (root) cJSON_Delete(root);
    }

    EnsureDefaultsLocked();
    loaded_ = true;
    if (cfg_ver < 8) {
        SaveLocked();
    }
    ESP_LOGI(TAG, "Loaded Eggo v8 config: hatched=%d pet=%s palette=%s toys=%u bright=%d auto_rot=%d",
             cfg_.hatched ? 1 : 0, cfg_.pet_name.c_str(), cfg_.palette_id.c_str(),
             static_cast<unsigned>(cfg_.enabled_toys.size()), cfg_.brightness,
             cfg_.auto_rotate ? 1 : 0);
}

void SettingsStore::SaveLocked() {
    EnsureDefaultsLocked();
    Settings nvs(kNvsNs, true);
    nvs.SetInt("cfg_ver", 8);
    nvs.SetBool("hatched", cfg_.hatched);
    nvs.SetString("pet_name", cfg_.pet_name);
    nvs.SetString("palette_id", cfg_.palette_id);
    nvs.SetInt("custom_hex", static_cast<int32_t>(cfg_.custom_hex));
    nvs.SetString("personality", cfg_.personality);
    nvs.SetInt("run_mode", static_cast<int32_t>(cfg_.run_mode));
    nvs.SetInt("talk", static_cast<int32_t>(cfg_.talkativeness));
    nvs.SetInt("pomo_0", cfg_.pomodoro_presets[0]);
    nvs.SetInt("pomo_1", cfg_.pomodoro_presets[1]);
    nvs.SetInt("pomo_2", cfg_.pomodoro_presets[2]);
    nvs.SetInt("shake_th", static_cast<int32_t>(cfg_.shake_threshold * 100.0f));
    nvs.SetInt("fd_delay", cfg_.face_down_delay_ms);
    nvs.SetInt("sleep_s", cfg_.sleep_timeout_s);
    nvs.SetInt("sfx_vol", cfg_.sfx_volume);
    nvs.SetInt("bright", cfg_.brightness);
    nvs.SetInt("merit", cfg_.merit_count);
    nvs.SetInt("catch_hi", cfg_.catch_high_score);
    nvs.SetBool("imu_swxy", cfg_.imu_swap_xy);
    nvs.SetBool("imu_invx", cfg_.imu_invert_x);
    nvs.SetBool("imu_invy", cfg_.imu_invert_y);
    nvs.SetBool("imu_invz", cfg_.imu_invert_z);
    nvs.SetInt("imu_sens", static_cast<int32_t>(cfg_.imu_sensitivity * 100.0f));
    nvs.SetBool("show_fps", cfg_.show_fps);
    nvs.SetBool("auto_rot", cfg_.auto_rotate);

    std::string toys_csv;
    for (size_t i = 0; i < cfg_.enabled_toys.size(); ++i) {
        if (i > 0) toys_csv += ',';
        toys_csv += cfg_.enabled_toys[i];
    }
    nvs.SetString("toys_csv", toys_csv);

    cJSON* arr = cJSON_CreateArray();
    for (const auto& wg : cfg_.wheel_groups) {
        cJSON* obj = cJSON_CreateObject();
        cJSON_AddStringToObject(obj, "title", wg.title.c_str());
        cJSON* opts = cJSON_CreateArray();
        for (const auto& o : wg.options) {
            cJSON_AddItemToArray(opts, cJSON_CreateString(o.c_str()));
        }
        cJSON_AddItemToObject(obj, "options", opts);
        cJSON_AddItemToArray(arr, obj);
    }
    char* printed = cJSON_PrintUnformatted(arr);
    if (printed) {
        nvs.SetString("wheel_json", printed);
        cJSON_free(printed);
    }
    cJSON_Delete(arr);
}

void SettingsStore::Save() {
    std::lock_guard<std::mutex> lock(mutex_);
    SaveLocked();
}

EggoConfig SettingsStore::GetConfig() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return cfg_;
}

void SettingsStore::SetConfig(const EggoConfig& cfg) {
    std::lock_guard<std::mutex> lock(mutex_);
    cfg_ = cfg;
    SaveLocked();
}

void SettingsStore::SetHatched(bool hatched) {
    std::lock_guard<std::mutex> lock(mutex_);
    cfg_.hatched = hatched;
    SaveLocked();
}

void SettingsStore::SetPalette(const std::string& palette_id, uint32_t custom_hex) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!palette_id.empty()) cfg_.palette_id = palette_id;
    cfg_.custom_hex = custom_hex & 0xFFFFFFu;
    SaveLocked();
}

void SettingsStore::SetRunMode(RunMode mode) {
    std::lock_guard<std::mutex> lock(mutex_);
    cfg_.run_mode = mode;
    SaveLocked();
}

void SettingsStore::SetEnabledToys(const std::vector<std::string>& toys) {
    std::lock_guard<std::mutex> lock(mutex_);
    cfg_.enabled_toys = toys;
    SaveLocked();
}

void SettingsStore::SetWheelGroups(const std::vector<WheelGroup>& groups) {
    std::lock_guard<std::mutex> lock(mutex_);
    cfg_.wheel_groups = groups;
    SaveLocked();
}

void SettingsStore::UpsertWheelGroup(const WheelGroup& group, bool move_front) {
    if (group.title.empty() || group.options.size() < 2) return;
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = std::find_if(cfg_.wheel_groups.begin(), cfg_.wheel_groups.end(),
                           [&](const WheelGroup& g) { return g.title == group.title; });
    if (it != cfg_.wheel_groups.end()) {
        *it = group;
        if (move_front && it != cfg_.wheel_groups.begin()) {
            WheelGroup copy = std::move(*it);
            cfg_.wheel_groups.erase(it);
            cfg_.wheel_groups.insert(cfg_.wheel_groups.begin(), std::move(copy));
        }
    } else if (move_front) {
        cfg_.wheel_groups.insert(cfg_.wheel_groups.begin(), group);
    } else {
        cfg_.wheel_groups.push_back(group);
    }
    if (cfg_.wheel_groups.size() > 8) cfg_.wheel_groups.resize(8);
    SaveLocked();
}

void SettingsStore::SetCatchHighScore(int score) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (score > cfg_.catch_high_score) {
        cfg_.catch_high_score = score;
        SaveLocked();
    }
}

void SettingsStore::SetImuCalibration(bool swap_xy, bool invert_x, bool invert_y, bool invert_z,
                                      float sensitivity) {
    std::lock_guard<std::mutex> lock(mutex_);
    cfg_.imu_swap_xy = swap_xy;
    cfg_.imu_invert_x = invert_x;
    cfg_.imu_invert_y = invert_y;
    cfg_.imu_invert_z = invert_z;
    cfg_.imu_sensitivity = std::clamp(sensitivity, 0.5f, 2.0f);
    SaveLocked();
}

void SettingsStore::SetShowFps(bool show_fps) {
    std::lock_guard<std::mutex> lock(mutex_);
    cfg_.show_fps = show_fps;
    SaveLocked();
}

void SettingsStore::SetAutoRotate(bool auto_rotate) {
    std::lock_guard<std::mutex> lock(mutex_);
    cfg_.auto_rotate = auto_rotate;
    SaveLocked();
}

void SettingsStore::SetBrightness(int pct) {
    std::lock_guard<std::mutex> lock(mutex_);
    cfg_.brightness = std::clamp(pct, 10, 100);
    Settings nvs(kNvsNs, true);
    nvs.SetInt("bright", cfg_.brightness);
}

void SettingsStore::SetSfxVolume(int vol) {
    std::lock_guard<std::mutex> lock(mutex_);
    cfg_.sfx_volume = std::clamp(vol, 0, 100);
    Settings nvs(kNvsNs, true);
    nvs.SetInt("sfx_vol", cfg_.sfx_volume);
}

void SettingsStore::AddMerit(int delta) {
    std::lock_guard<std::mutex> lock(mutex_);
    cfg_.merit_count = std::max(0, cfg_.merit_count + delta);
    if ((cfg_.merit_count % 5) == 0 || delta > 1) {
        Settings nvs(kNvsNs, true);
        nvs.SetInt("merit", cfg_.merit_count);
    }
}

void SettingsStore::ResetMerit() {
    std::lock_guard<std::mutex> lock(mutex_);
    cfg_.merit_count = 0;
    Settings nvs(kNvsNs, true);
    nvs.SetInt("merit", 0);
}

ImuAxisConfig SettingsStore::GetImuAxisConfig() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return {cfg_.imu_swap_xy, cfg_.imu_invert_x, cfg_.imu_invert_y, cfg_.imu_invert_z,
            cfg_.imu_sensitivity};
}

bool SettingsStore::GetShowFps() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return cfg_.show_fps;
}

bool SettingsStore::GetAutoRotate() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return cfg_.auto_rotate;
}

int SettingsStore::GetBrightness() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return cfg_.brightness;
}

int SettingsStore::GetSfxVolume() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return cfg_.sfx_volume;
}

int SettingsStore::GetMeritCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return cfg_.merit_count;
}

RunMode SettingsStore::GetRunMode() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return cfg_.run_mode;
}

float SettingsStore::GetShakeThreshold() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return cfg_.shake_threshold;
}

int SettingsStore::GetFaceDownDelayMs() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return cfg_.face_down_delay_ms;
}

int SettingsStore::GetSleepTimeoutS() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return cfg_.sleep_timeout_s;
}

void SettingsStore::GetPomodoroPresets(int out[3]) const {
    std::lock_guard<std::mutex> lock(mutex_);
    out[0] = cfg_.pomodoro_presets[0];
    out[1] = cfg_.pomodoro_presets[1];
    out[2] = cfg_.pomodoro_presets[2];
}

uint32_t SettingsStore::GetPrimaryRgb() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (cfg_.custom_hex != 0) return cfg_.custom_hex;
    for (const auto& p : kBuiltInPalettes) {
        if (cfg_.palette_id == p.id) return p.primary_rgb;
    }
    return kBuiltInPalettes[0].primary_rgb;
}

uint32_t SettingsStore::GetSecondaryRgb() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (cfg_.custom_hex != 0) return ComplementaryRgb(cfg_.custom_hex);
    for (const auto& p : kBuiltInPalettes) {
        if (cfg_.palette_id == p.id) return p.secondary_rgb;
    }
    return kBuiltInPalettes[0].secondary_rgb;
}

uint32_t SettingsStore::GetGlowRgb() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (cfg_.custom_hex != 0) return cfg_.custom_hex;
    for (const auto& p : kBuiltInPalettes) {
        if (cfg_.palette_id == p.id) return p.glow_rgb;
    }
    return kBuiltInPalettes[0].glow_rgb;
}

std::string SettingsStore::ConfigToJson() const {
    std::lock_guard<std::mutex> lock(mutex_);
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "hatched", cfg_.hatched);
    cJSON_AddStringToObject(root, "pet_name", cfg_.pet_name.c_str());
    cJSON_AddStringToObject(root, "palette_id", cfg_.palette_id.c_str());
    cJSON_AddStringToObject(root, "custom_hex",
                            cfg_.custom_hex ? FormatHexColor(cfg_.custom_hex).c_str() : "");
    cJSON_AddStringToObject(root, "personality", cfg_.personality.c_str());
    cJSON_AddStringToObject(root, "run_mode", cfg_.run_mode == RunMode::SILENT ? "SILENT" : "LINKED");
    const char* talk_str = "RESULT_ONLY";
    if (cfg_.talkativeness == Talkativeness::OFF) talk_str = "OFF";
    else if (cfg_.talkativeness == Talkativeness::ACTIVE) talk_str = "ACTIVE";
    cJSON_AddStringToObject(root, "talkativeness", talk_str);

    cJSON* pomo = cJSON_CreateArray();
    for (int i = 0; i < 3; ++i) cJSON_AddItemToArray(pomo, cJSON_CreateNumber(cfg_.pomodoro_presets[i]));
    cJSON_AddItemToObject(root, "pomodoro_presets", pomo);

    cJSON_AddNumberToObject(root, "shake_threshold", cfg_.shake_threshold);
    cJSON_AddNumberToObject(root, "face_down_delay_ms", cfg_.face_down_delay_ms);
    cJSON_AddNumberToObject(root, "sleep_timeout_s", cfg_.sleep_timeout_s);
    cJSON_AddNumberToObject(root, "sfx_volume", cfg_.sfx_volume);
    cJSON_AddNumberToObject(root, "brightness", cfg_.brightness);
    cJSON_AddNumberToObject(root, "merit_count", cfg_.merit_count);
    cJSON_AddNumberToObject(root, "catch_high_score", cfg_.catch_high_score);

    // Online IMU calibration + FPS debug
    cJSON_AddBoolToObject(root, "imu_swap_xy", cfg_.imu_swap_xy);
    cJSON_AddBoolToObject(root, "imu_invert_x", cfg_.imu_invert_x);
    cJSON_AddBoolToObject(root, "imu_invert_y", cfg_.imu_invert_y);
    cJSON_AddBoolToObject(root, "imu_invert_z", cfg_.imu_invert_z);
    cJSON_AddNumberToObject(root, "imu_sensitivity", cfg_.imu_sensitivity);
    cJSON_AddBoolToObject(root, "show_fps", cfg_.show_fps);
    cJSON_AddBoolToObject(root, "auto_rotate", cfg_.auto_rotate);

    char* str = cJSON_PrintUnformatted(root);
    std::string out = str ? str : "{}";
    if (str) cJSON_free(str);
    cJSON_Delete(root);
    return out;
}

bool SettingsStore::UpdateConfigFromJson(const cJSON* root) {
    if (!cJSON_IsObject(root)) return false;
    std::lock_guard<std::mutex> lock(mutex_);

    if (auto* v = cJSON_GetObjectItem(root, "pet_name"); cJSON_IsString(v) && v->valuestring[0]) {
        cfg_.pet_name = std::string(v->valuestring).substr(0, 24);
    }
    if (auto* v = cJSON_GetObjectItem(root, "palette_id"); cJSON_IsString(v)) {
        cfg_.palette_id = v->valuestring;
    }
    if (auto* v = cJSON_GetObjectItem(root, "custom_hex"); cJSON_IsString(v)) {
        cfg_.custom_hex = v->valuestring[0] ? ParseHexColor(v->valuestring) : 0;
    }
    if (auto* v = cJSON_GetObjectItem(root, "personality"); cJSON_IsString(v) && v->valuestring[0]) {
        cfg_.personality = v->valuestring;
    }
    if (auto* v = cJSON_GetObjectItem(root, "run_mode"); cJSON_IsString(v)) {
        std::string m = v->valuestring;
        cfg_.run_mode = (m == "SILENT" || m == "silent") ? RunMode::SILENT : RunMode::LINKED;
    }
    if (auto* v = cJSON_GetObjectItem(root, "talkativeness"); cJSON_IsString(v)) {
        std::string t = v->valuestring;
        if (t == "OFF" || t == "off") cfg_.talkativeness = Talkativeness::OFF;
        else if (t == "ACTIVE" || t == "active") cfg_.talkativeness = Talkativeness::ACTIVE;
        else cfg_.talkativeness = Talkativeness::RESULT_ONLY;
    }
    if (auto* arr = cJSON_GetObjectItem(root, "pomodoro_presets"); cJSON_IsArray(arr)) {
        int idx = 0;
        cJSON* item = nullptr;
        cJSON_ArrayForEach(item, arr) {
            if (idx < 3 && cJSON_IsNumber(item)) {
                cfg_.pomodoro_presets[idx++] = std::clamp(item->valueint, 1, 180);
            }
        }
    }
    if (auto* v = cJSON_GetObjectItem(root, "shake_threshold"); cJSON_IsNumber(v)) {
        cfg_.shake_threshold = static_cast<float>(v->valuedouble);
    }
    if (auto* v = cJSON_GetObjectItem(root, "face_down_delay_ms"); cJSON_IsNumber(v)) {
        cfg_.face_down_delay_ms = v->valueint;
    }
    if (auto* v = cJSON_GetObjectItem(root, "sleep_timeout_s"); cJSON_IsNumber(v)) {
        cfg_.sleep_timeout_s = v->valueint;
    }
    if (auto* v = cJSON_GetObjectItem(root, "sfx_volume"); cJSON_IsNumber(v)) {
        cfg_.sfx_volume = v->valueint;
    }
    if (auto* v = cJSON_GetObjectItem(root, "brightness"); cJSON_IsNumber(v)) {
        cfg_.brightness = std::clamp(v->valueint, 10, 100);
    }
    if (auto* v = cJSON_GetObjectItem(root, "imu_swap_xy"); cJSON_IsBool(v)) {
        cfg_.imu_swap_xy = cJSON_IsTrue(v);
    }
    if (auto* v = cJSON_GetObjectItem(root, "imu_invert_x"); cJSON_IsBool(v)) {
        cfg_.imu_invert_x = cJSON_IsTrue(v);
    }
    if (auto* v = cJSON_GetObjectItem(root, "imu_invert_y"); cJSON_IsBool(v)) {
        cfg_.imu_invert_y = cJSON_IsTrue(v);
    }
    if (auto* v = cJSON_GetObjectItem(root, "imu_invert_z"); cJSON_IsBool(v)) {
        cfg_.imu_invert_z = cJSON_IsTrue(v);
    }
    if (auto* v = cJSON_GetObjectItem(root, "imu_sensitivity"); cJSON_IsNumber(v)) {
        cfg_.imu_sensitivity = static_cast<float>(v->valuedouble);
    }
    if (auto* v = cJSON_GetObjectItem(root, "show_fps"); cJSON_IsBool(v)) {
        cfg_.show_fps = cJSON_IsTrue(v);
    }
    if (auto* v = cJSON_GetObjectItem(root, "auto_rotate"); cJSON_IsBool(v)) {
        cfg_.auto_rotate = cJSON_IsTrue(v);
    }

    SaveLocked();
    return true;
}

std::string SettingsStore::WheelGroupsToJson() const {
    std::lock_guard<std::mutex> lock(mutex_);
    cJSON* root = cJSON_CreateObject();
    cJSON* groups = cJSON_CreateArray();
    for (const auto& wg : cfg_.wheel_groups) {
        cJSON* obj = cJSON_CreateObject();
        cJSON_AddStringToObject(obj, "title", wg.title.c_str());
        cJSON* opts = cJSON_CreateArray();
        for (const auto& o : wg.options) {
            cJSON_AddItemToArray(opts, cJSON_CreateString(o.c_str()));
        }
        cJSON_AddItemToObject(obj, "options", opts);
        cJSON_AddItemToArray(groups, obj);
    }
    cJSON_AddItemToObject(root, "groups", groups);
    char* str = cJSON_PrintUnformatted(root);
    std::string out = str ? str : "{\"groups\":[]}";
    if (str) cJSON_free(str);
    cJSON_Delete(root);
    return out;
}

bool SettingsStore::UpdateWheelGroupsFromJson(const cJSON* root) {
    const cJSON* arr = cJSON_IsArray(root) ? root : cJSON_GetObjectItem(root, "groups");
    if (!cJSON_IsArray(arr)) return false;

    std::vector<WheelGroup> parsed;
    cJSON* item = nullptr;
    cJSON_ArrayForEach(item, arr) {
        cJSON* title = cJSON_GetObjectItem(item, "title");
        cJSON* opts = cJSON_GetObjectItem(item, "options");
        if (!cJSON_IsString(title) || !cJSON_IsArray(opts)) continue;
        WheelGroup wg;
        wg.title = title->valuestring;
        cJSON* opt = nullptr;
        cJSON_ArrayForEach(opt, opts) {
            if (cJSON_IsString(opt) && opt->valuestring[0] != '\0') {
                wg.options.emplace_back(opt->valuestring);
            }
        }
        if (!wg.title.empty() && wg.options.size() >= 2) {
            parsed.push_back(std::move(wg));
        }
    }
    if (parsed.empty()) return false;

    std::lock_guard<std::mutex> lock(mutex_);
    cfg_.wheel_groups = std::move(parsed);
    SaveLocked();
    return true;
}

}  // namespace eggo
