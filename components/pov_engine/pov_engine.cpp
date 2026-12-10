#include "pov_engine.hpp"
#include "sk9822.hpp"
#include "tcst2103.hpp"

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"

namespace {

constexpr const char *kTag = "pov_engine";

constexpr gpio_num_t kTcst2103Pin = GPIO_NUM_4;
constexpr int kDefaultNumColumns = 124;
constexpr int kNumStrips  = 2;
constexpr int kNumLeds    = 55;
constexpr uint32_t kStopTimeoutMinUs = 250'000; // 250 ms

// Molempien LED-nauhojen SPI-pinnit
constexpr Sk9822StripConfig kStripConfigs[kNumStrips] = {
    {SPI2_HOST, GPIO_NUM_2, GPIO_NUM_1},
    {SPI3_HOST, GPIO_NUM_8, GPIO_NUM_9},
};

tcst2103 g_sensor(kTcst2103Pin);

portMUX_TYPE g_frames_mux = portMUX_INITIALIZER_UNLOCKED;
const Frames *g_active_frames = nullptr;
const Frames *g_rendered_frames = nullptr;

// Kierrosajan seuranta
bool g_has_index = false;
bool g_has_rotation = false;
uint32_t g_prev_index_us = 0;
uint32_t g_rotation_us = 0;

// Animaation kehysseuranta
int g_frame_idx = 0;
int64_t g_last_frame_switch_us = 0;

// Laskee yhden kierroksen keston valoanturin pulssien välistä
void update_rotation_timing(const tcst2103_state &state) {
    const uint32_t index_us = static_cast<uint32_t>(state.last_index);
    if (!g_has_index) {
        if (state.last_index != 0) {
            g_prev_index_us = index_us;
            g_has_index = true;
        }
        return;
    }

    if (index_us != g_prev_index_us) {
        const uint32_t delta_us = index_us - g_prev_index_us;
        if (delta_us > 0) {
            g_rotation_us = delta_us;
            g_has_rotation = true;
        }
        g_prev_index_us = index_us;
    }
}

// Vaihtaa GIF-animaation seuraavaan kehykseen ajastimen avulla
void update_active_frame(const Frames *frames_set, int64_t now_us) {
    if (frames_set != g_rendered_frames) {
        g_rendered_frames = frames_set;
        g_frame_idx = 0;
        g_last_frame_switch_us = now_us;
        return;
    }

    if (frames_set->count <= 1) {
        g_frame_idx = 0;
        return;
    }

    const uint32_t hold_us = frames_set->frames[g_frame_idx].duration_us;
    if (hold_us > 0 && (now_us - g_last_frame_switch_us) >= static_cast<int64_t>(hold_us)) {
        g_frame_idx = (g_frame_idx + 1) % frames_set->count;
        g_last_frame_switch_us = now_us;
    }
}

} // namespace

esp_err_t pov_engine_init() {
    g_has_index = false;
    g_has_rotation = false;
    g_prev_index_us = 0;
    g_rotation_us = 0;
    g_rendered_frames = nullptr;
    g_frame_idx = 0;
    g_last_frame_switch_us = 0;

    esp_err_t err = sk9822_init(kStripConfigs);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "sk9822_init failed: %s", esp_err_to_name(err));
        return err;
    }

    return g_sensor.init();
}

void pov_engine_set_frames(const Frames *frames) {
    if (frames == nullptr || frames->frames == nullptr || frames->count <= 0) {
        return;
    }

    portENTER_CRITICAL(&g_frames_mux);
    g_active_frames = frames;
    portEXIT_CRITICAL(&g_frames_mux);
}

void pov_engine_step() {
    portENTER_CRITICAL(&g_frames_mux);
    const Frames *frames_set = g_active_frames;
    portEXIT_CRITICAL(&g_frames_mux);

    if (frames_set == nullptr || frames_set->frames == nullptr || frames_set->count <= 0) {
        return;
    }

    const tcst2103_state state = g_sensor.get_state();
    update_rotation_timing(state);

// Sammuttaa LEDit jos pyöriminen ei ole alkanut tai on pysähtynyt
    if (!g_has_rotation || g_rotation_us == 0) {
        sk9822_clear();
        return;
    }

    const int64_t now_us = esp_timer_get_time();
    const uint32_t elapsed_us = static_cast<uint32_t>(now_us) - g_prev_index_us;
    if (elapsed_us > g_rotation_us * 2 && elapsed_us > kStopTimeoutMinUs) {
        sk9822_clear();
        return;
    }

    update_active_frame(frames_set, now_us);

    const Frame &frame = frames_set->frames[g_frame_idx];
    if (frame.palette == nullptr || frame.data == nullptr) {
        return;
    }

    // Laskee nykyisen kulmasarakkeen kuluneen kierrosajan perusteella
    const int num_columns = (frames_set->num_columns > 0) ? frames_set->num_columns : kDefaultNumColumns;
    int col = static_cast<int>((static_cast<uint64_t>(elapsed_us) * num_columns) / g_rotation_us);
    if (col >= num_columns) {
        col = num_columns - 1;
    }

    // Syöttää molempien nauhojen pikselit DMA-puskuriin
    for (int strip = 0; strip < kNumStrips; ++strip) {
        sk9822_wait_dma(strip);
        for (int led = 0; led < kNumLeds; ++led) {
            const int offset = ((col * kNumStrips) + strip) * kNumLeds + led;
            const uint8_t idx = frame.data[offset];
            sk9822_set_led_color(
                strip,
                led,
                frame.palette[idx * 3 + 0],
                frame.palette[idx * 3 + 1],
                frame.palette[idx * 3 + 2]
            );
        }
    }

    sk9822_flush();
}
