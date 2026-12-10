#include "pov_engine.hpp"
#include "web.hpp"

#include "MUJA_TRES_pov.hpp"
#include "eye_pov.hpp"
#include "map_pov.hpp"
#include "smilie_pov.hpp"
#include "cat_gif_pov.hpp"
#include "rw_pov.hpp"
#include "rb_pov.hpp"

#include "esp_err.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace {

constexpr const char *kTag = "main";

constexpr uint32_t kPovTaskStackSize = 4096;
constexpr UBaseType_t kPovTaskPriority = configMAX_PRIORITIES - 2;
constexpr BaseType_t kPovTaskCore = 1;

// Käyttöliittymässä näkyvät kuvat ja animaatiot (luotu pov_convert.py:llä)
constexpr PovAssetEntry kAssets[] = {
    {"muja_tres", "MUJA TRES", &pov_MUJA_TRES::kFrames},
    {"eye", "Eye", &pov_eye::kFrames},
    {"map", "World Map", &pov_map::kFrames},
    {"smilie", "Smilie", &pov_smilie::kFrames},
    {"cat_gif", "Cat GIF", &pov_cat_gif::kFrames},
    {"rw", "RW", &pov_rw::kFrames},
    {"rb", "RB", &pov_rb::kFrames},
};

// Pyörittää POV-päivitystä jatkuvasti omassa tehtävässään
void pov_task(void *arg) {
    (void)arg;
    while (true) {
        pov_engine_step();
        taskYIELD();
    }
}

// Alustaa NVS:n Wi-Fiä varten
void init_nvs_for_wifi() {
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    } else {
        ESP_ERROR_CHECK(err);
    }
}

} // namespace

extern "C" void app_main(void) {
    init_nvs_for_wifi();

    // Käynnistää POV-moottorin, Wi-Fi-tukiaseman ja näyttötehtävän
    esp_err_t err = pov_engine_init();
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "pov_engine_init failed: %s", esp_err_to_name(err));
        return;
    }

    PovWebApConfig ap_cfg = {
        .ssid = "XIAO-POV-AP",
        .password = "povdisplay123",
        .channel = 1,
        .max_conn = 4,
        .assets = kAssets,
        .asset_count = sizeof(kAssets) / sizeof(kAssets[0]),
        .initial_asset_index = 0,
    };

    err = pov_web_start(&ap_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "pov_web_start failed: %s", esp_err_to_name(err));
        pov_engine_set_frames(kAssets[0].frames);
    }

    xTaskCreatePinnedToCore(
        pov_task,
        "pov_task",
        kPovTaskStackSize,
        nullptr,
        kPovTaskPriority,
        nullptr,
        kPovTaskCore
    );
}
