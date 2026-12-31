#pragma once

#include "eggo/eggo_types.h"

#include <cJSON.h>
#include <functional>
#include <string>

namespace eggo {

class Canvas480;

struct ToyContext {
    uint32_t primary_rgb = 0xFFB088;
    uint32_t secondary_rgb = 0xFF7B9C;
    uint32_t glow_rgb = 0xFF9466;
    std::function<void(const std::string& event_tag, const std::string& prompt_text, bool active_only)>
        emit_ai_event;
    std::function<void(const std::string& toast_text)> show_toast;
    std::function<void()> request_sleep;
};

class ToyBase {
public:
    virtual ~ToyBase() = default;

    virtual const char* id() const = 0;
    virtual const char* name() const = 0;
    virtual ToyCategory category() const = 0;

    virtual void onEnter(const ToyContext& ctx) = 0;
    virtual void onUpdate(float dt, const ImuState& imu, float mic_rms) = 0;
    virtual void onTouch(const TouchEvent& ev) = 0;
    virtual void onRender(Canvas480& fb) = 0;
    virtual void onExit() {}
    virtual bool onMcpCommand(const std::string& cmd, const cJSON* params) {
        (void)cmd;
        (void)params;
        return false;
    }
};

}  // namespace eggo
