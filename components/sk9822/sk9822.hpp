#ifndef SK9822_HPP
#define SK9822_HPP

#include <stddef.h>
#include <stdint.h>
#include "driver/spi_master.h"
#include "esp_err.h"
#include "hal/gpio_types.h"

// Yhden SK9822-LED-nauhan SPI-pinnit
struct Sk9822StripConfig {
    spi_host_device_t host;
    gpio_num_t sclk_pin;
    gpio_num_t mosi_pin;
};

esp_err_t sk9822_init(const Sk9822StripConfig *configs); // Alustaa SPI-väylät ja DMA-puskurit
void sk9822_deinit();                                    // Vapauttaa SPI- ja DMA-resurssit

void sk9822_wait_dma(int strip);                         // Odottaa edellisen DMA-siirron valmistumista
void sk9822_set_led_color(int strip, int led, uint8_t r, uint8_t g, uint8_t b); // Asettaa LEDin värin
void sk9822_flush();                                     // Lähettää puskurin nauhoille DMA:lla
void sk9822_clear();                                     // Sammuttaa kaikki LEDit

#endif // SK9822_HPP