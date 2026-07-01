#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// STA - always on, connect to phone/router for internet
#define WIFI_STA_SSID   "ESP32-Watch"
#define WIFI_STA_PASS   "12345678"

// AP - ESP32 hotspot (0=STA only, 1=AP+STA)
#define WIFI_AP_ENABLE   0
#define WIFI_AP_SSID    "ESP32-Camera"
#define WIFI_AP_PASS    "12345678"

// API
void wifi_init(void);
bool wifi_is_ap_ready(void);
bool wifi_is_sta_connected(void);
const char* wifi_get_ap_ip(void);

#ifdef __cplusplus
}
#endif
