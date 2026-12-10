#include "tcst2103.hpp"
#include "esp_timer.h"

tcst2103::tcst2103(gpio_num_t pin)
    : pin_(pin),
      interrupted_level_(0),
      mux_(portMUX_INITIALIZER_UNLOCKED),
      state_{0, false} {}

// Alustaa anturin GPIO-pinnin ja keskeytykset
esp_err_t tcst2103::init() {
    gpio_config_t io_cfg = {};
    io_cfg.pin_bit_mask = (1ULL << static_cast<uint32_t>(pin_));
    io_cfg.mode = GPIO_MODE_INPUT;
    io_cfg.pull_up_en = GPIO_PULLUP_ENABLE;
    io_cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
    io_cfg.intr_type = GPIO_INTR_ANYEDGE;

    esp_err_t err = gpio_config(&io_cfg);
    if (err != ESP_OK) {
        return err;
    }

    err = gpio_install_isr_service(0);
    if (err != ESP_OK) {
        return err;
    }

    return gpio_isr_handler_add(pin_, &tcst2103::isr_handler, this);
}

// Lukee anturin tilan
tcst2103_state tcst2103::get_state() {
    tcst2103_state current_state{};
    portENTER_CRITICAL(&mux_);
    current_state = state_;
    portEXIT_CRITICAL(&mux_);
    return current_state;
}

void IRAM_ATTR tcst2103::isr_handler(void *arg) {
    auto *self = static_cast<tcst2103 *>(arg);
    if (self != nullptr) {
        self->on_edge_isr();
    }
}

// Tallentaa ajan, kun anturin säde katkeaa ja palautuu
void IRAM_ATTR tcst2103::on_edge_isr() {
    const int level = gpio_get_level(pin_);
    const int64_t now_us = esp_timer_get_time();

    portENTER_CRITICAL_ISR(&mux_);
    if (level == interrupted_level_) {
        state_.interrupted = true;
    } else if (state_.interrupted) {
        state_.last_index = static_cast<int32_t>(now_us);
        state_.interrupted = false;
    }
    portEXIT_CRITICAL_ISR(&mux_);
}