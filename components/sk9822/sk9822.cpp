#include "sk9822.hpp"

#include <cstdint>
#include <cstring>

#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "driver/spi_master.h"
#include "freertos/FreeRTOS.h"
#include "hal/gpio_types.h"

namespace {

constexpr const char *kTag = "sk9822";

constexpr size_t kLeds = 55;
constexpr size_t kClockSpeed = 20'000'000;

constexpr size_t kFrameBytes = 4;
constexpr size_t kBrightness = 0x03; // Yleiskirkkaus (0..31)
constexpr size_t kEndFrameBytes = 8; // Ylimääräiset kellopulssit nauhan loppuun
// Aloituskehys (4 t) + LEDit + lopetuskehys
constexpr size_t kTotalBytes =
    kFrameBytes + (static_cast<size_t>(kLeds) * kFrameBytes) + kEndFrameBytes;

struct StripRuntime {
    spi_host_device_t host = SPI2_HOST;
    gpio_num_t sclk_pin = GPIO_NUM_NC;
    gpio_num_t mosi_pin = GPIO_NUM_NC;
    spi_device_handle_t dev = nullptr;
    uint8_t *dma_buf = nullptr;
    spi_transaction_t trans{};
    bool configured = false;
    bool in_flight = false;
};

StripRuntime g_strips[2];

// Tyhjentää DMA-puskurin ja lisää SK9822 aloitus-/lopetuskehykset
void reset_strip_buffer_framing(StripRuntime &s) {
    if (s.dma_buf == nullptr) {
        return;
    }

    // Aloituskehys: 32 nollabittiä
    memset(s.dma_buf, 0x00, kFrameBytes);

    // LED-kehykset: kirkkausotsikko + B=0, G=0, R=0
    const uint8_t off_led[kFrameBytes] = {
        static_cast<uint8_t>(0xE0u | kBrightness), 0x00, 0x00, 0x00
    };
    for (size_t led = 0; led < kLeds; ++led) {
        const size_t base = kFrameBytes + (led * kFrameBytes);
        memcpy(s.dma_buf + base, off_led, kFrameBytes);
    }

    // Lopetuskehys / kellohäntä
    const size_t end_offset = kFrameBytes + (kLeds * kFrameBytes);
    memset(s.dma_buf + end_offset, 0xFF, kEndFrameBytes);
}

}  // namespace

esp_err_t sk9822_init(const Sk9822StripConfig *configs) {
    if (configs == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }

    sk9822_deinit();

    for (int i = 0; i < 2; ++i) {
        const Sk9822StripConfig &cfg = configs[i];
        StripRuntime &s = g_strips[i];

        void *raw_buf = heap_caps_malloc(
            kTotalBytes,
            MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT
        );
        if (raw_buf == nullptr) {
            ESP_LOGE(kTag, "DMA buffer allocation failed for strip %d", i);
            sk9822_deinit();
            return ESP_ERR_NO_MEM;
        }

        s.host = cfg.host;
        s.sclk_pin = cfg.sclk_pin;
        s.mosi_pin = cfg.mosi_pin;
        s.dma_buf = static_cast<uint8_t *>(raw_buf);

        reset_strip_buffer_framing(s);

        spi_bus_config_t bus_cfg = {};
        bus_cfg.sclk_io_num = s.sclk_pin;
        bus_cfg.mosi_io_num = s.mosi_pin;
        bus_cfg.miso_io_num = GPIO_NUM_NC;
        bus_cfg.quadwp_io_num = GPIO_NUM_NC;
        bus_cfg.quadhd_io_num = GPIO_NUM_NC;
        bus_cfg.max_transfer_sz = static_cast<int>(kTotalBytes);

        esp_err_t err = spi_bus_initialize(s.host, &bus_cfg, SPI_DMA_CH_AUTO);
        if (err != ESP_OK) {
            ESP_LOGE(kTag, "spi_bus_initialize failed for strip %d: %s", i, esp_err_to_name(err));
            sk9822_deinit();
            return err;
        }

        spi_device_interface_config_t dev_cfg = {};
        dev_cfg.clock_speed_hz = kClockSpeed;
        dev_cfg.mode = 0;
        dev_cfg.spics_io_num = GPIO_NUM_NC;
        dev_cfg.queue_size = 1;

        err = spi_bus_add_device(s.host, &dev_cfg, &s.dev);
        if (err != ESP_OK) {
            ESP_LOGE(kTag, "spi_bus_add_device failed for strip %d: %s", i, esp_err_to_name(err));
            sk9822_deinit();
            return err;
        }

        s.in_flight = false;
        s.configured = true;
    }

    return ESP_OK;
}

void sk9822_set_led_color(int strip, int led, uint8_t r, uint8_t g, uint8_t b) {
    if (strip < 0 || strip >= 2 || led < 0 || led >= static_cast<int>(kLeds)) {
        return;
    }

    StripRuntime &s = g_strips[strip];
    if (s.dma_buf == nullptr) {
        return;
    }

    // SK9822-tavujärjestys: kirkkaus + B + G + R
    const uint8_t color[kFrameBytes] = {static_cast<uint8_t>(0xE0u | kBrightness), b, g, r};
    const size_t base = kFrameBytes + (static_cast<size_t>(led) * kFrameBytes);
    memcpy(s.dma_buf + base, color, kFrameBytes);
}

void sk9822_wait_dma(int strip) {
    if (strip < 0 || strip >= 2) {
        return;
    }

    StripRuntime &s = g_strips[strip];
    if (!s.in_flight || s.dev == nullptr) {
        return;
    }

    spi_transaction_t *done_trans = nullptr;
    esp_err_t err = spi_device_get_trans_result(s.dev, &done_trans, portMAX_DELAY);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "spi_device_get_trans_result failed for strip %d: %s", strip, esp_err_to_name(err));
    }
    s.in_flight = false;
}

// Käynnistää molempien nauhojen DMA-lähetyksen
void sk9822_flush() {
    for (int i = 0; i < 2; ++i) {
        StripRuntime &s = g_strips[i];
        if (!s.configured || s.dev == nullptr || s.dma_buf == nullptr) {
            continue;
        }

        sk9822_wait_dma(i);

        memset(&s.trans, 0, sizeof(s.trans));
        s.trans.length = kTotalBytes * 8;
        s.trans.tx_buffer = s.dma_buf;
        s.trans.rx_buffer = nullptr;

        esp_err_t err = spi_device_queue_trans(s.dev, &s.trans, portMAX_DELAY);
        if (err == ESP_OK) {
            s.in_flight = true;
        } else {
            ESP_LOGE(kTag, "spi_device_queue_trans failed for strip %d: %s", i, esp_err_to_name(err));
        }
    }
}

void sk9822_clear() {
  for (int i = 0; i < 2; ++i) {
    StripRuntime &s = g_strips[i];
    if (!s.configured || s.dma_buf == nullptr) {
        continue;
    }

    sk9822_wait_dma(i);
    reset_strip_buffer_framing(s);
  }
  sk9822_flush();
}

void sk9822_deinit() {
  for (int i = 0; i < 2; ++i) {
    StripRuntime &s = g_strips[i];
    sk9822_wait_dma(i);

    if (s.dev != nullptr) {
      spi_bus_remove_device(s.dev);
      s.dev = nullptr;
    }
    if (s.configured) {
      spi_bus_free(s.host);
    }
    if (s.dma_buf != nullptr) {
      heap_caps_free(s.dma_buf);
      s.dma_buf = nullptr;
    }
    s.configured = false;
    s.in_flight = false;
  }
}