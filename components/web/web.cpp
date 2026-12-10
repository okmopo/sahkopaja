#include "web.hpp"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_wifi.h"

namespace {

constexpr const char *kTag = "pov_web";

constexpr size_t kMaxAssets = 32;

PovAssetEntry g_assets[kMaxAssets]{};
size_t g_asset_count = 0;
size_t g_active_index = 0;

httpd_handle_t g_server = nullptr;
esp_netif_t *g_ap_netif = nullptr;
bool g_wifi_started = false;
bool g_netif_init_done = false;
bool g_event_loop_init_done = false;

// Vaihtaa aktiivisen kuvan indeksin perusteella
esp_err_t select_asset_by_index(size_t idx) {
    if (idx >= g_asset_count) {
        return ESP_ERR_INVALID_ARG;
    }
    const PovAssetEntry &entry = g_assets[idx];
    if (entry.frames == nullptr || entry.frames->frames == nullptr || entry.frames->count <= 0) {
        return ESP_ERR_INVALID_STATE;
    }

    pov_engine_set_frames(entry.frames);
    g_active_index = idx;
    ESP_LOGI(kTag, "Switched POV asset to [%u] %s (%d frame(s))",
             static_cast<unsigned>(idx),
             entry.label ? entry.label : "",
             entry.frames->count);
    return ESP_OK;
}

esp_err_t root_get_handler(httpd_req_t *req) {
    // Luo kevyen HTML-sivun kuvien ja GIFien vaihtamiseen
    constexpr size_t kHtmlBufSize = 4096;
    char *html = static_cast<char *>(malloc(kHtmlBufSize));
    if (html == nullptr) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }

    int pos = snprintf(
        html,
        kHtmlBufSize,
        "<!DOCTYPE html><html><head><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
        "<title>POV Controller</title>"
        "<style>"
        "body{font-family:sans-serif;background:#111;color:#eee;margin:20px;}"
        "h1{font-size:1.3rem;margin-bottom:12px;}"
        ".item{display:flex;justify-content:space-between;align-items:center;background:#1e1e1e;"
        "padding:12px 14px;border-radius:8px;margin-bottom:10px;}"
        ".meta{font-size:0.85rem;color:#aaa;}"
        "button{background:#2d7ff9;color:#fff;border:none;padding:10px 16px;border-radius:6px;"
        "font-size:0.95rem;cursor:pointer;}"
        "button.active{background:#1f9d55;}"
        "</style></head><body><h1>POV Image / GIF Switcher</h1><div id=\"list\">"
    );

    for (size_t i = 0; i < g_asset_count && pos < static_cast<int>(kHtmlBufSize) - 256; ++i) {
        const char *label = (g_assets[i].label != nullptr) ? g_assets[i].label : "Asset";
        const int frames = (g_assets[i].frames != nullptr) ? g_assets[i].frames->count : 0;
        const bool is_active = (i == g_active_index);

        pos += snprintf(
            html + pos,
            kHtmlBufSize - static_cast<size_t>(pos),
            "<div class=\"item\"><div><div><strong>%s</strong></div>"
            "<div class=\"meta\">%s</div></div>"
            "<button class=\"%s\" onclick=\"pick(%u)\">%s</button></div>",
            label,
            (frames > 1) ? "Animated GIF / Sequence" : "Static Image",
            is_active ? "active" : "",
            static_cast<unsigned>(i),
            is_active ? "Active" : "Show"
        );
    }

    snprintf(
        html + pos,
        kHtmlBufSize - static_cast<size_t>(pos),
        "</div><script>"
        "async function pick(i){"
        "const r=await fetch('/api/select?index='+i,{method:'POST'});"
        "if(r.ok){location.reload();}"
        "}"
        "</script></body></html>"
    );

    httpd_resp_set_type(req, "text/html");
    esp_err_t err = httpd_resp_send(req, html, HTTPD_RESP_USE_STRLEN);
    free(html);
    return err;
}

// Käsittelee kuvanvaihtopyynnön (/api/select?index=N)
esp_err_t select_post_handler(httpd_req_t *req) {
    char query[64] = {0};
    char idx_str[16] = {0};

    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
        httpd_query_key_value(query, "index", idx_str, sizeof(idx_str)) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing index query parameter");
        return ESP_FAIL;
    }

    char *endptr = nullptr;
    unsigned long parsed = strtoul(idx_str, &endptr, 10);
    if (endptr == idx_str || *endptr != '\0' || parsed >= g_asset_count) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid asset index");
        return ESP_FAIL;
    }

    esp_err_t err = select_asset_by_index(static_cast<size_t>(parsed));
    if (err != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to switch asset");
        return ESP_FAIL;
    }

    char resp[128];
    snprintf(resp, sizeof(resp), "{\"ok\":true,\"active_index\":%lu}", parsed);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, resp, HTTPD_RESP_USE_STRLEN);
}

// Palauttaa aktiivisen kuvan tiedot JSON-muodossa (/api/status)
esp_err_t status_get_handler(httpd_req_t *req) {
    const char *label = (g_asset_count > 0 && g_assets[g_active_index].label != nullptr)
                            ? g_assets[g_active_index].label
                            : "";
    const int frame_count = (g_asset_count > 0 && g_assets[g_active_index].frames != nullptr)
                                ? g_assets[g_active_index].frames->count
                                : 0;
    char resp[192];
    snprintf(
        resp,
        sizeof(resp),
        "{\"active_index\":%u,\"label\":\"%s\",\"frames\":%d}",
        static_cast<unsigned>(g_active_index),
        label,
        frame_count
    );
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, resp, HTTPD_RESP_USE_STRLEN);
}

esp_err_t start_http_server() {
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    // Ajetaan HTTP-palvelinta ytimellä 0, jotta ydin 1 jää POV-ajoitukselle
    config.core_id = 0;
    config.task_priority = 4;
    config.stack_size = 6144;

    esp_err_t err = httpd_start(&g_server, &config);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "httpd_start failed: %s", esp_err_to_name(err));
        return err;
    }

    httpd_uri_t root_uri = {
        .uri = "/",
        .method = HTTP_GET,
        .handler = root_get_handler,
        .user_ctx = nullptr,
    };
    httpd_uri_t select_uri = {
        .uri = "/api/select",
        .method = HTTP_POST,
        .handler = select_post_handler,
        .user_ctx = nullptr,
    };
    httpd_uri_t status_uri = {
        .uri = "/api/status",
        .method = HTTP_GET,
        .handler = status_get_handler,
        .user_ctx = nullptr,
    };

    httpd_register_uri_handler(g_server, &root_uri);
    httpd_register_uri_handler(g_server, &select_uri);
    httpd_register_uri_handler(g_server, &status_uri);

    ESP_LOGI(kTag, "HTTP server started on AP IP 192.168.4.1");
    return ESP_OK;
}

// Käynnistää ESP32:n oman Wi-Fi-tukiaseman
esp_err_t start_wifi_ap(const PovWebApConfig &cfg) {
    if (!g_netif_init_done) {
        esp_err_t err = esp_netif_init();
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
            return err;
        }
        g_netif_init_done = true;
    }

    if (!g_event_loop_init_done) {
        esp_err_t err = esp_event_loop_create_default();
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
            return err;
        }
        g_event_loop_init_done = true;
    }

    if (g_ap_netif == nullptr) {
        g_ap_netif = esp_netif_create_default_wifi_ap();
        if (g_ap_netif == nullptr) {
            return ESP_FAIL;
        }
    }

    wifi_init_config_t wifi_init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t err = esp_wifi_init(&wifi_init_cfg);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(kTag, "esp_wifi_init failed: %s", esp_err_to_name(err));
        return err;
    }

    wifi_config_t wifi_cfg = {};
    const char *ssid = (cfg.ssid != nullptr && cfg.ssid[0] != '\0') ? cfg.ssid : "XIAO-POV-AP";
    strlcpy(reinterpret_cast<char *>(wifi_cfg.ap.ssid), ssid, sizeof(wifi_cfg.ap.ssid));
    wifi_cfg.ap.ssid_len = static_cast<uint8_t>(strlen(reinterpret_cast<const char *>(wifi_cfg.ap.ssid)));
    wifi_cfg.ap.channel = (cfg.channel > 0) ? cfg.channel : 1;
    wifi_cfg.ap.max_connection = (cfg.max_conn > 0) ? cfg.max_conn : 4;

    if (cfg.password != nullptr && strlen(cfg.password) >= 8) {
        strlcpy(reinterpret_cast<char *>(wifi_cfg.ap.password), cfg.password, sizeof(wifi_cfg.ap.password));
        wifi_cfg.ap.authmode = WIFI_AUTH_WPA2_PSK;
    } else {
        wifi_cfg.ap.authmode = WIFI_AUTH_OPEN;
    }

    err = esp_wifi_set_mode(WIFI_MODE_AP);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_wifi_set_config(WIFI_IF_AP, &wifi_cfg);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_wifi_start();
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "esp_wifi_start failed: %s", esp_err_to_name(err));
        return err;
    }

    g_wifi_started = true;
    ESP_LOGI(kTag, "Wi-Fi AP started: SSID=\"%s\" channel=%u",
             reinterpret_cast<const char *>(wifi_cfg.ap.ssid),
             wifi_cfg.ap.channel);
    return ESP_OK;
}

} // namespace

esp_err_t pov_web_start(const PovWebApConfig *cfg) {
    if (cfg == nullptr || cfg->assets == nullptr || cfg->asset_count == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    g_asset_count = (cfg->asset_count > kMaxAssets) ? kMaxAssets : cfg->asset_count;
    for (size_t i = 0; i < g_asset_count; ++i) {
        g_assets[i] = cfg->assets[i];
    }

    g_active_index = (cfg->initial_asset_index < g_asset_count) ? cfg->initial_asset_index : 0;
    esp_err_t err = select_asset_by_index(g_active_index);
    if (err != ESP_OK) {
        return err;
    }

    err = start_wifi_ap(*cfg);
    if (err != ESP_OK) {
        return err;
    }

    return start_http_server();
}

void pov_web_stop() {
    if (g_server != nullptr) {
        httpd_stop(g_server);
        g_server = nullptr;
    }
    if (g_wifi_started) {
        esp_wifi_stop();
        esp_wifi_deinit();
        g_wifi_started = false;
    }
}