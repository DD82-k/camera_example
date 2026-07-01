/**
 * WiFi: STA always on. AP optional (WIFI_AP_ENABLE).
 *
 * Phase 1: STA-only → find phone channel
 * Phase 2: STA-only or AP+STA, depending on WIFI_AP_ENABLE
 */
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "wifi.h"

static const char *TAG = "wifi";

static EventGroupHandle_t s_events;
#define BIT_AP_STARTED     BIT0
#define BIT_STA_GOT_IP     BIT1

static char s_ap_ip[16] = "192.168.5.1";
static uint8_t s_sta_channel = 0;

// ===== Phase 1: STA-only, get channel =====
static bool s_p1_got_channel = false;

static void p1_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT) {
        if (id == WIFI_EVENT_STA_START) {
            esp_wifi_connect();
        } else if (id == WIFI_EVENT_STA_CONNECTED) {
            wifi_event_sta_connected_t *ev = data;
            s_sta_channel = ev->channel;
            s_p1_got_channel = true;
            ESP_LOGI(TAG, "[Phase1] STA connected, channel=%d", s_sta_channel);
        } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
            ESP_LOGW(TAG, "[Phase1] disconnected, retry...");
            vTaskDelay(1000 / portTICK_PERIOD_MS);
            esp_wifi_connect();
        }
    }
}

// ===== Phase 2: event handler (handles AP + STA events) =====
static void p2_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT) {
        if (id == WIFI_EVENT_AP_START) {
            ESP_LOGI(TAG, "AP started! %s -> http://%s", WIFI_AP_SSID, s_ap_ip);
            xEventGroupSetBits(s_events, BIT_AP_STARTED);
        } else if (id == WIFI_EVENT_AP_STACONNECTED) {
            wifi_event_ap_staconnected_t *ev = data;
            ESP_LOGI(TAG, "Device connected, MAC=%02x:%02x:%02x:%02x:%02x:%02x",
                     ev->mac[0],ev->mac[1],ev->mac[2],ev->mac[3],ev->mac[4],ev->mac[5]);
        } else if (id == WIFI_EVENT_AP_STADISCONNECTED) {
            wifi_event_ap_stadisconnected_t *ev = data;
            ESP_LOGI(TAG, "Device disconnected, MAC=%02x:%02x:%02x:%02x:%02x:%02x",
                     ev->mac[0],ev->mac[1],ev->mac[2],ev->mac[3],ev->mac[4],ev->mac[5]);
        } else if (id == WIFI_EVENT_STA_START) {
            esp_wifi_connect();
        } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
            wifi_event_sta_disconnected_t *ev = data;
            ESP_LOGW(TAG, "STA disconnected (reason:%d), reconnecting...", ev->reason);
            xEventGroupClearBits(s_events, BIT_STA_GOT_IP);
            vTaskDelay(2000 / portTICK_PERIOD_MS);
            esp_wifi_connect();
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *ev = data;
        ESP_LOGI(TAG, "STA got IP: " IPSTR, IP2STR(&ev->ip_info.ip));
        xEventGroupSetBits(s_events, BIT_STA_GOT_IP);
    }
}

void wifi_init(void)
{
    s_events = xEventGroupCreate();

    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES ||
        ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    // ===== Phase 1: STA-only, get phone channel =====
    ESP_LOGI(TAG, "=== Phase 1: connecting STA to %s ===", WIFI_STA_SSID);

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_t *p1_sta = esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, p1_handler, NULL));

    wifi_config_t sta_cfg = {
        .sta = {
            .ssid = WIFI_STA_SSID,
            .password = WIFI_STA_PASS,
            .pmf_cfg = { .capable = false, .required = false },
        },
    };
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta_cfg));
    ESP_ERROR_CHECK(esp_wifi_start());

    while (!s_p1_got_channel) {
        vTaskDelay(200 / portTICK_PERIOD_MS);
    }
    ESP_LOGI(TAG, "=== Phase 1 done: phone on channel %d ===", s_sta_channel);

    // Unregister Phase 1, deinit WiFi, destroy Phase 1 netif
    ESP_ERROR_CHECK(esp_event_handler_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, p1_handler));
    ESP_ERROR_CHECK(esp_wifi_stop());
    ESP_ERROR_CHECK(esp_wifi_deinit());
    esp_netif_destroy(p1_sta);

    // ===== Phase 2: STA-only or AP+STA =====
#if WIFI_AP_ENABLE
    ESP_LOGI(TAG, "=== Phase 2: AP+STA on channel %d ===", s_sta_channel);

    esp_netif_t *ap_netif = esp_netif_create_default_wifi_ap();
    esp_netif_create_default_wifi_sta();

    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, p2_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, p2_handler, NULL));

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));

    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta_cfg));

    wifi_config_t ap_cfg = {
        .ap = {
            .ssid = WIFI_AP_SSID, .password = WIFI_AP_PASS,
            .ssid_len = strlen(WIFI_AP_SSID), .channel = s_sta_channel,
            .authmode = WIFI_AUTH_WPA2_PSK, .max_connection = 4,
        },
    };
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_cfg));

    esp_netif_napt_enable(ap_netif);
    esp_netif_dns_info_t dns = {
        .ip = { .u_addr = { .ip4 = { .addr = ESP_IP4TOADDR(8, 8, 8, 8) } } }
    };
    ESP_ERROR_CHECK(esp_netif_set_dns_info(ap_netif, ESP_NETIF_DNS_MAIN, &dns));

    ESP_ERROR_CHECK(esp_wifi_start());

    ESP_LOGI(TAG, "=== AP+STA ready ===");
    ESP_LOGI(TAG, "  AP:  %s  ->  http://%s", WIFI_AP_SSID, s_ap_ip);
    ESP_LOGI(TAG, "  STA: %s  (channel %d)", WIFI_STA_SSID, s_sta_channel);

#else  // WIFI_AP_ENABLE=0: STA-only
    ESP_LOGI(TAG, "=== Phase 2: STA-only on channel %d ===", s_sta_channel);

    esp_netif_create_default_wifi_sta();

    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, p2_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, p2_handler, NULL));

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));

    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta_cfg));
    ESP_ERROR_CHECK(esp_wifi_start());

    ESP_LOGI(TAG, "=== STA-only ready ===");
    ESP_LOGI(TAG, "  STA: %s  (channel %d)", WIFI_STA_SSID, s_sta_channel);
#endif
}

bool wifi_is_ap_ready(void)
{
    return (xEventGroupGetBits(s_events) & BIT_AP_STARTED) != 0;
}

bool wifi_is_sta_connected(void)
{
    return (xEventGroupGetBits(s_events) & BIT_STA_GOT_IP) != 0;
}

const char* wifi_get_ap_ip(void)
{
    return s_ap_ip;
}
