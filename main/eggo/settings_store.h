#pragma once

#include "eggo/eggo_types.h"

#include <cJSON.h>
#include <mutex>
#include <string>
#include <vector>

namespace eggo {

class SettingsStore {
public:
    static SettingsStore& GetInstance();

    void Load();
    void Save();

    EggoConfig GetConfig() const;
    void SetConfig(const EggoConfig& cfg);

    // Focused mutators (thread-safe + persist immediately)
    void SetHatched(bool hatched);
    void SetPalette(const std::string& palette_id, uint32_t custom_hex = 0);
    void SetRunMode(RunMode mode);
    void SetEnabledToys(const std::vector<std::string>& toys);
    void SetWheelGroups(const std::vector<WheelGroup>& groups);
    void UpsertWheelGroup(const WheelGroup& group, bool move_front = true);
    void SetCatchHighScore(int score);
    void SetImuCalibration(bool swap_xy, bool invert_x, bool invert_y, bool invert_z,
                           float sensitivity);
    void SetShowFps(bool show_fps);
    void SetAutoRotate(bool auto_rotate);
    void SetBrightness(int pct);
    void SetSfxVolume(int vol);
    void AddMerit(int delta = 1);
    void ResetMerit();

    // Fast lock-light, ZERO-allocation reads for 100Hz sensor & 60FPS render loops
    ImuAxisConfig GetImuAxisConfig() const;
    bool GetShowFps() const;
    bool GetAutoRotate() const;
    int GetBrightness() const;
    int GetSfxVolume() const;
    int GetMeritCount() const;
    RunMode GetRunMode() const;
    float GetShakeThreshold() const;
    int GetFaceDownDelayMs() const;
    int GetSleepTimeoutS() const;
    void GetPomodoroPresets(int out[3]) const;

    // Resolve active primary / secondary / glow 24-bit RGB colors
    uint32_t GetPrimaryRgb() const;
    uint32_t GetSecondaryRgb() const;
    uint32_t GetGlowRgb() const;

    // JSON helpers for Eggo Studio REST API
    std::string ConfigToJson() const;
    bool UpdateConfigFromJson(const cJSON* root);
    std::string WheelGroupsToJson() const;
    bool UpdateWheelGroupsFromJson(const cJSON* root);

    static std::vector<std::string> DefaultToyIds();
    static std::vector<WheelGroup> DefaultWheelGroups();
    static uint32_t ParseHexColor(const std::string& hex_str);
    static std::string FormatHexColor(uint32_t rgb);

private:
    SettingsStore();
    void EnsureDefaultsLocked();
    void SaveLocked();

    mutable std::mutex mutex_;
    EggoConfig cfg_;
    bool loaded_ = false;
};

}  // namespace eggo
