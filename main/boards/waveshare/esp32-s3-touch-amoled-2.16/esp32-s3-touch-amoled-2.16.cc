#include "wifi_board.h"
#include "display/lcd_display.h"
#include "esp_lcd_co5300.h"

#include "codecs/box_audio_codec.h"
#include "application.h"
#include "button.h"
#include "led/single_led.h"
#include "mcp_server.h"
#include "config.h"
#include "power_save_timer.h"
#include "axp2101.h"
#include "i2c_device.h"

#include <esp_log.h>
#include <esp_lcd_panel_vendor.h>
#include <driver/i2c_master.h>
#include <driver/spi_master.h>
#include "esp_io_expander_tca9554.h"
#include "settings.h"

#include <esp_lcd_touch_cst9217.h>
#include <esp_lvgl_port.h>
#include <lvgl.h>
#ifdef CONFIG_EGGO_BOX_ENABLE
#include "eggo/eggo_manager.h"
#include "eggo/i2c_lock.h"
#endif

#define TAG "WaveshareEsp32s3TouchAMOLED2inch16"

class Pmic : public Axp2101 {
public:
    Pmic(i2c_master_bus_handle_t i2c_bus, uint8_t addr) : Axp2101(i2c_bus, addr) {
        WriteReg(0x22, 0b110); // PWRON > OFFLEVEL as POWEROFF Source enable
        WriteReg(0x27, 0x10);  // hold 4s to power off

        // Disable All DCs but DC1
        WriteReg(0x80, 0x01);
        // Disable All LDOs
        WriteReg(0x90, 0x00);
        WriteReg(0x91, 0x00);

        // Set DC1 to 3.3V
        WriteReg(0x82, (3300 - 1500) / 100);

        // Set ALDO1 to 3.3V
        WriteReg(0x92, (3300 - 500) / 100);

        // Enable ALDO1(MIC)
        WriteReg(0x90, 0x01);

        WriteReg(0x64, 0x02); // CV charger voltage setting to 4.1V

        WriteReg(0x61, 0x02); // set Main battery precharge current to 50mA
        WriteReg(0x62, 0x08); // set Main battery charger current to 400mA ( 0x08-200mA, 0x09-300mA, 0x0A-400mA )
        WriteReg(0x63, 0x01); // set Main battery term charge current to 25mA

        // Enable AXP2101 PWRON short-press IRQ (IRQEN1 bit 3) and clear pending flags
        WriteReg(0x41, 0x08);
        WriteReg(0x49, 0xFF);
    }

    bool PollPwrShortPress() {
        uint8_t st = ReadReg(0x49);
        if (st & 0x08) {
            WriteReg(0x49, 0x08);
            return true;
        }
        return false;
    }
};

#define LCD_OPCODE_WRITE_CMD (0x02ULL)
#define LCD_OPCODE_READ_CMD (0x03ULL)
#define LCD_OPCODE_WRITE_COLOR (0x32ULL)

static const co5300_lcd_init_cmd_t vendor_specific_init[] = {
    {0x11, (uint8_t[]){0x00}, 0, 600}, // Sleep out

    {0xFE, (uint8_t[]){0x20}, 1, 0},
    {0x19, (uint8_t[]){0x10}, 1, 0},
    {0x1C, (uint8_t[]){0xA0}, 1, 0},

    {0xFE, (uint8_t[]){0x00}, 1, 0},
    {0xC4, (uint8_t[]){0x80}, 1, 0},
    {0x3A, (uint8_t[]){0x55}, 1, 0},
    {0x35, (uint8_t[]){0x00}, 1, 0},
    {0x53, (uint8_t[]){0x20}, 1, 0},
    {0x51, (uint8_t[]){0xFF}, 1, 0},
    {0x63, (uint8_t[]){0xFF}, 1, 0},
    {0x2A, (uint8_t[]){0x00, 0x00, 0x01, 0xDF}, 4, 0},
    {0x2B, (uint8_t[]){0x00, 0x00, 0x01, 0xDF}, 4, 0},
    {0x36, (uint8_t[]){0xA0}, 1, 0},
    {0x29, (uint8_t[]){0x00}, 0, 600},
};

// 在waveshare_amoled_1_75类之前添加新的显示类
class CustomLcdDisplay : public SpiLcdDisplay {
public:
    static void rounder_event_cb(lv_event_t* e) {
        lv_area_t* area = (lv_area_t* )lv_event_get_param(e);
        uint16_t x1 = area->x1;
        uint16_t x2 = area->x2;

        uint16_t y1 = area->y1;
        uint16_t y2 = area->y2;

        // round the start of coordinate down to the nearest 2M number
        area->x1 = (x1 >> 1) << 1;
        area->y1 = (y1 >> 1) << 1;
        // round the end of coordinate up to the nearest 2N+1 number
        area->x2 = ((x2 >> 1) << 1) + 1;
        area->y2 = ((y2 >> 1) << 1) + 1;
    }

    CustomLcdDisplay(esp_lcd_panel_io_handle_t io_handle,
                     esp_lcd_panel_handle_t panel_handle,
                     int width,
                     int height,
                     int offset_x,
                     int offset_y,
                     bool mirror_x,
                     bool mirror_y,
                     bool swap_xy)
        : SpiLcdDisplay(io_handle, panel_handle,
                        width, height, offset_x, offset_y, mirror_x, mirror_y, swap_xy) {
        // Note: UI customization should be done in SetupUI(), not in constructor
        // to ensure lvgl objects are created before accessing them
    }

    virtual void SetupUI() override {
        // Call parent SetupUI() first to create all lvgl objects
        SpiLcdDisplay::SetupUI();

        DisplayLockGuard lock(this);
        if (top_bar_ != nullptr) {
            lv_obj_set_style_pad_left(top_bar_, DISPLAY_CORNER_INSET, 0);
            lv_obj_set_style_pad_right(top_bar_, DISPLAY_CORNER_INSET, 0);
        }
        lv_obj_set_style_pad_left(status_bar_, DISPLAY_CORNER_INSET, 0);
        lv_obj_set_style_pad_right(status_bar_, DISPLAY_CORNER_INSET, 0);

        // Keep the centered labels clear of the side icons inside the inset:
        // the left slot fits the network icon (30 px + gap), the right slot
        // also fits the mute icon next to the battery icon.
        constexpr int kIconSlot = DISPLAY_CORNER_INSET + 38;
        constexpr int kRightSlot = DISPLAY_CORNER_INSET + 72;
        constexpr int kLabelWidth = DISPLAY_WIDTH - kIconSlot - kRightSlot;
        constexpr int kLabelOffset = (kIconSlot - kRightSlot) / 2;
        lv_obj_set_width(status_label_, kLabelWidth);
        lv_obj_set_width(notification_label_, kLabelWidth);
        lv_obj_align(status_label_, LV_ALIGN_CENTER, kLabelOffset, 0);
        lv_obj_align(notification_label_, LV_ALIGN_CENTER, kLabelOffset, 0);
        lv_display_add_event_cb(display_, rounder_event_cb, LV_EVENT_INVALIDATE_AREA, NULL);
    }

#ifdef CONFIG_EGGO_BOX_ENABLE
    virtual void UpdateStatusBar(bool update_all = false) override {
        if (eggo::EggoManager::GetInstance().IsEggoOwningDisplay()) {
            return;
        }
        SpiLcdDisplay::UpdateStatusBar(update_all);
    }

    virtual void SetStatus(const char* status) override {
        if (eggo::EggoManager::GetInstance().IsEggoOwningDisplay()) {
            return;
        }
        SpiLcdDisplay::SetStatus(status);
    }

    virtual void ShowNotification(const char* notification, int duration_ms = 3000) override {
        if (eggo::EggoManager::GetInstance().IsEggoOwningDisplay()) {
            return;
        }
        SpiLcdDisplay::ShowNotification(notification, duration_ms);
    }

    virtual void SetChatMessage(const char* role, const char* content) override {
        if (eggo::EggoManager::GetInstance().IsEggoOwningDisplay()) {
            return;
        }
        SpiLcdDisplay::SetChatMessage(role, content);
    }

    virtual void ClearChatMessages() override {
        if (eggo::EggoManager::GetInstance().IsEggoOwningDisplay()) {
            return;
        }
        SpiLcdDisplay::ClearChatMessages();
    }

    virtual bool SetEmotion(const char* emotion) override {
        if (eggo::EggoManager::GetInstance().IsEggoOwningDisplay()) {
            return true;
        }
        return SpiLcdDisplay::SetEmotion(emotion);
    }
#endif
};

class CustomBacklight : public Backlight {
public:
    CustomBacklight(esp_lcd_panel_io_handle_t panel_io, Display* display)
        : Backlight(), panel_io_(panel_io), display_(display) {}

protected:
    esp_lcd_panel_io_handle_t panel_io_;
    Display* display_ = nullptr;

    virtual void SetBrightnessImpl(uint8_t brightness) override {
        // Use stored display_ directly (never call Board::GetInstance() which deadlocks during ctor!)
        DisplayLockGuard lock(display_);
        uint8_t data[1] = {static_cast<uint8_t>((255 * brightness) / 100)};
        int lcd_cmd = 0x51;
        lcd_cmd &= 0xff;
        lcd_cmd <<= 8;
        lcd_cmd |= LCD_OPCODE_WRITE_CMD << 24;
        esp_lcd_panel_io_tx_param(panel_io_, lcd_cmd, &data, sizeof(data));
    }
};

class WaveshareEsp32s3TouchAMOLED2inch16 : public WifiBoard {
private:
    i2c_master_bus_handle_t i2c_bus_;
    Pmic* pmic_ = nullptr;
    Button boot_button_;
#ifdef CONFIG_EGGO_BOX_ENABLE
    Button user_button_;
    esp_lcd_panel_handle_t panel_handle_ = nullptr;
    esp_lcd_touch_handle_t touch_handle_ = nullptr;
#endif
    CustomLcdDisplay* display_;
    CustomBacklight* backlight_;
    esp_io_expander_handle_t io_expander = NULL;
    PowerSaveTimer* power_save_timer_;

    void InitializePowerSaveTimer() {
#ifdef CONFIG_EGGO_BOX_ENABLE
        // EggoBox manages its own display sleep/DND via EggoManager (SettingsStore::sleep_timeout_s)
        // and must NEVER hard-power-off the AXP2101 PMIC behind active timers/toys on battery!
        power_save_timer_ = new PowerSaveTimer(-1, -1, -1);
        power_save_timer_->SetEnabled(false);
#else
        power_save_timer_ = new PowerSaveTimer(-1, 60, 300);
        power_save_timer_->OnEnterSleepMode([this]() {
            GetDisplay()->SetPowerSaveMode(true);
            GetBacklight()->SetBrightness(20); });
        power_save_timer_->OnExitSleepMode([this]() {
            GetDisplay()->SetPowerSaveMode(false);
            GetBacklight()->RestoreBrightness(); });
        power_save_timer_->OnShutdownRequest([this](){ 
            pmic_->PowerOff(); });
        power_save_timer_->SetEnabled(true);
#endif
    }

    void InitializeCodecI2c() {
        // Initialize I2C peripheral
        i2c_master_bus_config_t i2c_bus_cfg = {
            .i2c_port = I2C_NUM_0,
            .sda_io_num = AUDIO_CODEC_I2C_SDA_PIN,
            .scl_io_num = AUDIO_CODEC_I2C_SCL_PIN,
            .clk_source = I2C_CLK_SRC_DEFAULT,
            .flags = {
                .enable_internal_pullup = 1,
            },
        };
        ESP_ERROR_CHECK(i2c_new_master_bus(&i2c_bus_cfg, &i2c_bus_));
    }

    void InitializeTca9554(void) {
        esp_err_t ret = esp_io_expander_new_i2c_tca9554(i2c_bus_, I2C_ADDRESS, &io_expander);
        if (ret != ESP_OK)
            ESP_LOGE(TAG, "TCA9554 create returned error");
        ret = esp_io_expander_set_dir(io_expander, IO_EXPANDER_PIN_NUM_4, IO_EXPANDER_INPUT);
        ESP_ERROR_CHECK(ret);
    }

    void InitializeAxp2101() {
        ESP_LOGI(TAG, "Init AXP2101");
        pmic_ = new Pmic(i2c_bus_, 0x34);
    }

    void InitializeSpi() {
#ifdef CONFIG_EGGO_BOX_ENABLE
        // Pin SPI2 QSPI DMA ISR to Core 1 so Wi-Fi/Opus/HTTP interrupts on Core 0
        // never stall our 80MHz pipelined 60FPS AMOLED stream!
        struct SpiInitCtx {
            SemaphoreHandle_t done;
            esp_err_t err;
        };
        SpiInitCtx ctx = {xSemaphoreCreateBinary(), ESP_FAIL};
        xTaskCreatePinnedToCore(
            [](void* arg) {
                auto* c = static_cast<SpiInitCtx*>(arg);
                spi_bus_config_t buscfg = {};
                buscfg.sclk_io_num = EXAMPLE_PIN_NUM_LCD_PCLK;
                buscfg.data0_io_num = EXAMPLE_PIN_NUM_LCD_DATA0;
                buscfg.data1_io_num = EXAMPLE_PIN_NUM_LCD_DATA1;
                buscfg.data2_io_num = EXAMPLE_PIN_NUM_LCD_DATA2;
                buscfg.data3_io_num = EXAMPLE_PIN_NUM_LCD_DATA3;
                // 16-row strip = 15,360 bytes (30 exact chunks/frame); with queue_depth=2
                // spi_master ping-pongs 2 x 15.36KB internal DMA bounce buffers with CS held!
                // NOTE: Do NOT set ESP_INTR_FLAG_IRAM here — esp_lcd_panel_io_spi's post-transfer
                // callback resides in Flash, so an IRAM SPI ISR panics during nvs_commit()!
                buscfg.max_transfer_sz = DISPLAY_WIDTH * 16 * sizeof(uint16_t);
                buscfg.flags = SPICOMMON_BUSFLAG_QUAD;
                c->err = spi_bus_initialize(SPI2_HOST, &buscfg, SPI_DMA_CH_AUTO);
                xSemaphoreGive(c->done);
                vTaskDelete(nullptr);
            },
            "eggo_spi_init", 3072, &ctx, 5, nullptr, 1);
        xSemaphoreTake(ctx.done, portMAX_DELAY);
        vSemaphoreDelete(ctx.done);
        ESP_ERROR_CHECK(ctx.err);
#else
        spi_bus_config_t buscfg = {};
        buscfg.sclk_io_num = EXAMPLE_PIN_NUM_LCD_PCLK;
        buscfg.data0_io_num = EXAMPLE_PIN_NUM_LCD_DATA0;
        buscfg.data1_io_num = EXAMPLE_PIN_NUM_LCD_DATA1;
        buscfg.data2_io_num = EXAMPLE_PIN_NUM_LCD_DATA2;
        buscfg.data3_io_num = EXAMPLE_PIN_NUM_LCD_DATA3;
        buscfg.max_transfer_sz = DISPLAY_WIDTH*  DISPLAY_HEIGHT*  sizeof(uint16_t);
        buscfg.flags = SPICOMMON_BUSFLAG_QUAD;
        ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &buscfg, SPI_DMA_CH_AUTO));
#endif
    }

    void InitializeButtons() {
        boot_button_.OnClick([this]() {
            auto& app = Application::GetInstance();
            if (app.GetDeviceState() == kDeviceStateStarting) {
                EnterWifiConfigMode();
                return;
            }
#ifdef CONFIG_EGGO_BOX_ENABLE
            eggo::EggoManager::GetInstance().OnBootButtonShortPress();
#else
            app.ToggleChatState();
#endif
        });

#ifdef CONFIG_EGGO_BOX_ENABLE
        boot_button_.OnDoubleClick([]() {
            eggo::EggoManager::GetInstance().OnBootButtonDoublePress();
        });
        boot_button_.OnLongPress([]() {
            eggo::EggoManager::GetInstance().OnPowerButtonShortPress();
        });
        user_button_.OnClick([]() {
            eggo::EggoManager::GetInstance().OnPhysicalButtonShortPress();
        });
        user_button_.OnDoubleClick([]() {
            eggo::EggoManager::GetInstance().OnPhysicalButtonDoublePress();
        });
        user_button_.OnLongPress([]() {
            eggo::EggoManager::GetInstance().OnPhysicalButtonLongPress();
        });
#elif CONFIG_USE_DEVICE_AEC
        boot_button_.OnDoubleClick([this]() {
            auto& app = Application::GetInstance();
            if (app.GetDeviceState() == kDeviceStateIdle) {
                app.SetAecMode(app.GetAecMode() == kAecOff ? kAecOnDeviceSide : kAecOff);
            }
        });
#endif
    }

    void InitializeDisplay() {
        esp_lcd_panel_io_handle_t panel_io = nullptr;
        esp_lcd_panel_handle_t panel = nullptr;

        // 液晶屏控制IO初始化
        ESP_LOGD(TAG, "Install panel IO");
        esp_lcd_panel_io_spi_config_t io_config = {};
        io_config.cs_gpio_num = EXAMPLE_PIN_NUM_LCD_CS;
        io_config.dc_gpio_num = GPIO_NUM_NC;
        io_config.spi_mode = 0;
#ifdef CONFIG_EGGO_BOX_ENABLE
        io_config.pclk_hz = 80 * 1000 * 1000;
        io_config.trans_queue_depth = 2;
#else
        io_config.pclk_hz = 40 * 1000 * 1000;
        io_config.trans_queue_depth = 10;
#endif
        io_config.lcd_cmd_bits = 32;
        io_config.lcd_param_bits = 8;
        io_config.flags.quad_mode = true;
        ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(SPI2_HOST, &io_config, &panel_io));

        // 初始化液晶屏驱动芯片
        ESP_LOGD(TAG, "Install LCD driver");
        const co5300_vendor_config_t vendor_config = {
            .init_cmds = &vendor_specific_init[0],
            .init_cmds_size = sizeof(vendor_specific_init) / sizeof(co5300_lcd_init_cmd_t),
            .flags = {
                .use_qspi_interface = 1,
            }};

        esp_lcd_panel_dev_config_t panel_config = {};
        panel_config.reset_gpio_num = EXAMPLE_PIN_NUM_LCD_RST;
        panel_config.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB;
        panel_config.bits_per_pixel = 16;
        panel_config.vendor_config = (void* )&vendor_config;
        ESP_ERROR_CHECK(esp_lcd_new_panel_co5300(panel_io, &panel_config, &panel));
        esp_lcd_panel_reset(panel);
        esp_lcd_panel_init(panel);
        esp_lcd_panel_invert_color(panel, false);
        esp_lcd_panel_mirror(panel, DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y);
        esp_lcd_panel_disp_on_off(panel, true);
#ifdef CONFIG_EGGO_BOX_ENABLE
        // Blank AMOLED brightness to 0 BEFORE SpiLcdDisplay constructor fills white!
        {
            uint8_t zero = 0;
            int lcd_cmd = (LCD_OPCODE_WRITE_CMD << 24) | (0x51 << 8);
            esp_lcd_panel_io_tx_param(panel_io, lcd_cmd, &zero, 1);
        }
        panel_handle_ = panel;
#endif
        display_ = new CustomLcdDisplay(panel_io, panel,
                                        DISPLAY_WIDTH, DISPLAY_HEIGHT, DISPLAY_OFFSET_X, DISPLAY_OFFSET_Y, DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y, DISPLAY_SWAP_XY);
        backlight_ = new CustomBacklight(panel_io, display_);
#ifdef CONFIG_EGGO_BOX_ENABLE
        // Keep AMOLED dark until EggoManager draws the sleek black "Eggo Box" boot logo!
        backlight_->SetBrightness(0, false);
#else
        backlight_->RestoreBrightness();
#endif
    }

    void InitializeTouch() {
        esp_lcd_touch_handle_t tp;
        esp_lcd_touch_config_t tp_cfg = {
            .x_max = DISPLAY_WIDTH - 1,
            .y_max = DISPLAY_HEIGHT - 1,
            .rst_gpio_num = PIN_NUM_TOUCH_RST,
            .int_gpio_num = PIN_NUM_TOUCH_INT,
            .levels = {
                .reset = 0,
                .interrupt = 0,
            },
            .flags = {
                .swap_xy = 0,
                .mirror_x = 0,
                .mirror_y = 0,
            },
        };
        esp_lcd_panel_io_handle_t tp_io_handle = NULL;
        esp_lcd_panel_io_i2c_config_t tp_io_config = ESP_LCD_TOUCH_IO_I2C_CST9217_CONFIG();
        tp_io_config.scl_speed_hz = 400*  1000;
        ESP_ERROR_CHECK(esp_lcd_new_panel_io_i2c(i2c_bus_, &tp_io_config, &tp_io_handle));
        ESP_LOGI(TAG, "Initialize touch controller");
        ESP_ERROR_CHECK(esp_lcd_touch_new_i2c_cst9217(tp_io_handle, &tp_cfg, &tp));
#ifdef CONFIG_EGGO_BOX_ENABLE
        // EggoManager polls CST9217/CST9220 on Core 1 under the shared I2cBusGuard
        touch_handle_ = tp;
#else
        const lvgl_port_touch_cfg_t touch_cfg = {
            .disp = lv_display_get_default(),
            .handle = tp,
        };
        lvgl_port_add_touch(&touch_cfg);
#endif
        ESP_LOGI(TAG, "Touch panel initialized successfully");
    }

    // 初始化工具
    void InitializeTools() {
        auto &mcp_server = McpServer::GetInstance();
        mcp_server.AddTool("self.system.reconfigure_wifi",
            "End this conversation and enter WiFi configuration mode.\n"
            "**CAUTION** You must ask the user to confirm this action.",
            PropertyList(), [this](const PropertyList& properties) {
                EnterWifiConfigMode();
                return true;
            });
#ifdef CONFIG_EGGO_BOX_ENABLE
        eggo::EggoManager::GetInstance().RegisterMcpTools();
#endif
    }

public:
    WaveshareEsp32s3TouchAMOLED2inch16()
        : boot_button_(BOOT_BUTTON_GPIO)
#ifdef CONFIG_EGGO_BOX_ENABLE
        , user_button_(EGGO_USER_BUTTON_GPIO, false, 1500, 0, false)
#endif
    {
        InitializePowerSaveTimer();
        InitializeCodecI2c();
#if CONFIG_BOARD_TYPE_WAVESHARE_ESP32_S3_TOUCH_AMOLED_1_75
        InitializeTca9554();
#endif
        InitializeAxp2101();
        InitializeSpi();
        InitializeDisplay();
        InitializeTouch();
        InitializeButtons();
#ifdef CONFIG_EGGO_BOX_ENABLE
        eggo::EggoManager::GetInstance().Initialize(i2c_bus_, panel_handle_, touch_handle_,
                                                    backlight_);
        eggo::EggoManager::GetInstance().ShowBootLogo();
        eggo::EggoManager::GetInstance().SetPwrButtonPoller([this]() {
            return pmic_ != nullptr && pmic_->PollPwrShortPress();
        });
#endif
        InitializeTools();
    }

    virtual AudioCodec* GetAudioCodec() override {
        static BoxAudioCodec audio_codec(
            i2c_bus_, 
            AUDIO_INPUT_SAMPLE_RATE, 
            AUDIO_OUTPUT_SAMPLE_RATE,
            AUDIO_I2S_GPIO_MCLK, 
            AUDIO_I2S_GPIO_BCLK, 
            AUDIO_I2S_GPIO_WS, 
            AUDIO_I2S_GPIO_DOUT, 
            AUDIO_I2S_GPIO_DIN,
            AUDIO_CODEC_PA_PIN, 
            AUDIO_CODEC_ES8311_ADDR, 
            AUDIO_CODEC_ES7210_ADDR, 
            AUDIO_INPUT_REFERENCE,
            30.0f, -1, 0.0f, AUDIO_CODEC_PA_VOLTAGE);
        return &audio_codec;
    }

    virtual Display* GetDisplay() override {
        return display_;
    }

    virtual Backlight* GetBacklight() override {
        return backlight_;
    }

    virtual bool GetBatteryLevel(int &level, bool &charging, bool &discharging) override {
#ifdef CONFIG_EGGO_BOX_ENABLE
        static int cached_level = 100;
        static bool cached_chg = false;
        static bool cached_dis = false;
        eggo::I2cBusGuard guard(30);
        if (guard && pmic_ != nullptr) {
            cached_chg = pmic_->IsCharging();
            cached_dis = pmic_->IsDischarging();
            cached_level = pmic_->GetBatteryLevel();
        }
        level = cached_level;
        charging = cached_chg;
        discharging = cached_dis;
        return true;
#else
        static bool last_discharging = false;
        charging = pmic_->IsCharging();
        discharging = pmic_->IsDischarging();
        if (discharging != last_discharging)
        {
            power_save_timer_->SetEnabled(discharging);
            last_discharging = discharging;
        }

        level = pmic_->GetBatteryLevel();
        return true;
#endif
    }

    virtual void SetPowerSaveLevel(PowerSaveLevel level) override {
        if (level != PowerSaveLevel::LOW_POWER) {
            power_save_timer_->WakeUp();
        }
        WifiBoard::SetPowerSaveLevel(level);
    }
};

DECLARE_BOARD(WaveshareEsp32s3TouchAMOLED2inch16);
