/**
 * HTTP server with MJPEG camera stream
 *
 * Endpoints:
 *   GET /         HTML page with live image
 *   GET /stream   MJPEG stream (multipart/x-mixed-replace)
 */

#include <string.h>
#include <stdio.h>
#include <inttypes.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_http_server.h"
#include "esp_camera.h"

static const char *TAG = "http";

// Simple HTML page that embeds the MJPEG stream
static const char INDEX_HTML[] =
    "<!DOCTYPE html>\n"
    "<html>\n"
    "<head>\n"
    "  <meta charset=\"utf-8\">\n"
    "  <meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">\n"
    "  <title>ESP32 Camera</title>\n"
    "  <style>\n"
    "    body { margin:0; background:#000; text-align:center; }\n"
    "    img { max-width:100vw; height:auto; }\n"
    "  </style>\n"
    "</head>\n"
    "<body>\n"
    "  <img src=\"/stream\">\n"
    "</body>\n"
    "</html>";

// ---- GET / ----
static esp_err_t index_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html");
    httpd_resp_send(req, INDEX_HTML, strlen(INDEX_HTML));
    return ESP_OK;
}

// ---- GET /stream (MJPEG) ----
static esp_err_t stream_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "multipart/x-mixed-replace;boundary=frame");

    char part_buf[128];
    while (1) {
        camera_fb_t *fb = esp_camera_fb_get();
        if (!fb) {
            ESP_LOGE(TAG, "Camera frame grab failed");
            break;
        }

        int hdr_len = snprintf(part_buf, sizeof(part_buf),
            "\r\n--frame\r\n"
            "Content-Type: image/jpeg\r\n"
            "Content-Length: %u\r\n\r\n", fb->len);

        // Send header + JPEG data as chunks
        if (httpd_resp_send_chunk(req, part_buf, hdr_len) != ESP_OK) {
            esp_camera_fb_return(fb);
            break;  // client disconnected
        }
        if (httpd_resp_send_chunk(req, (const char*)fb->buf, fb->len) != ESP_OK) {
            esp_camera_fb_return(fb);
            break;  // client disconnected
        }

        esp_camera_fb_return(fb);
    }
    return ESP_OK;
}

void http_stream_start(void)
{
    httpd_handle_t server = NULL;
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = 80;
    config.max_uri_handlers = 8;

    ESP_ERROR_CHECK(httpd_start(&server, &config));

    httpd_uri_t uri_index = {
        .uri       = "/",
        .method    = HTTP_GET,
        .handler   = index_handler,
    };
    httpd_register_uri_handler(server, &uri_index);

    httpd_uri_t uri_stream = {
        .uri       = "/stream",
        .method    = HTTP_GET,
        .handler   = stream_handler,
    };
    httpd_register_uri_handler(server, &uri_stream);

    ESP_LOGI(TAG, "HTTP server started on port 80");
    ESP_LOGI(TAG, "  Open http://<ESP32_IP>/ in your browser");
}
