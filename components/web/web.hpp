#ifndef WEB_HPP
#define WEB_HPP

#include <stddef.h>
#include "esp_err.h"
#include "pov_engine.hpp"

// Yksi käyttöliittymässä valittava kuva tai animaatio
struct PovAssetEntry {
    const char *id;
    const char *label;
    const Frames *frames;
};

// Wi-Fi-tukiaseman ja verkkosivun asetukset
struct PovWebApConfig {
    const char *ssid;
    const char *password; // Tyhjä ("") = avoin verkko; >= 8 merkkiä = WPA2-PSK
    uint8_t channel;
    uint8_t max_conn;
    const PovAssetEntry *assets;
    size_t asset_count;
    size_t initial_asset_index;
};

esp_err_t pov_web_start(const PovWebApConfig *cfg); // Käynnistää Wi-Fi AP:n ja HTTP-palvelimen
void pov_web_stop();                                // Pysäyttää HTTP-palvelimen ja Wi-Fin

#endif // WEB_HPP