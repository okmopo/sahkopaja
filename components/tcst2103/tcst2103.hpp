#ifndef TCST2103_H
#define TCST2103_H

#include <stdint.h>
#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"

// Optoanturin tila: viimeisimmän kierrosmerkin aikaleima
struct tcst2103_state {
    int32_t last_index;
    bool interrupted;
};

// TCST2103-optoanturin ajuri kierrosajastukseen
class tcst2103 {
public:
    explicit tcst2103(gpio_num_t pin);

    esp_err_t init();           // Määrittää GPIO-keskeytyksen anturille
    tcst2103_state get_state(); // Palauttaa nykyisen anturitilan turvallisesti

private:
    static void isr_handler(void *arg);
    void on_edge_isr();

    gpio_num_t pin_;
    int interrupted_level_;
    portMUX_TYPE mux_;
    tcst2103_state state_;
};

#endif // TCST2103_H