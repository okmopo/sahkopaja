#ifndef POV_ENGINE_HPP
#define POV_ENGINE_HPP

#include <stdint.h>
#include "esp_err.h"

// Yhden kuvakehyksen väripaletti, pikselidata ja kesto
struct Frame {
    const uint8_t *palette; // 256 x RGB-väriä
    const uint8_t *data;    // Sarakkeet x 2 nauhaa x 55 LEDiä
    uint32_t duration_us;   // GIF-kehyksen kesto (0 = staattinen kuva)
};

// Kuvan tai animaation kaikki kehykset
struct Frames {
    const Frame *frames;
    int count;
    int num_columns = 124; // Kierroksen sarakemäärä
};

esp_err_t pov_engine_init();                  // Alustaa LED-nauhat ja anturin
void pov_engine_set_frames(const Frames *frames); // Vaihtaa näytettävän kuvan
void pov_engine_step();                       // Päivittää LEDit nykyisen kulman mukaan

#endif // POV_ENGINE_HPP
