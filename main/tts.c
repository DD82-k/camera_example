/**
 * TTS + I2S audio output
 *
 * TTS:   voice_data 分区 mmap → esp_tts_voice_set_init (0 PSRAM)
 * Audio: PCM → I2S → MAX98357 DAC → GSPK2307P 扬声器
 *
 * I2S pinout:
 *   GPIO1 = LRCK  → MAX98357 pin 14
 *   GPIO2 = BCLK  → MAX98357 pin 16
 *   GPIO3 = DIN   → MAX98357 pin 1
 */

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_tts.h"
#include "esp_tts_voice_xiaole.h"
#include "driver/i2s_std.h"
#include "tts.h"

static const char *TAG = "tts";

static esp_tts_handle_t           s_tts      = NULL;
static esp_partition_mmap_handle_t s_mmap     = 0;
static const void                *s_mmap_ptr = NULL;
static i2s_chan_handle_t          s_i2s_tx   = NULL;
static int                        s_sample_rate = 16000;

// ---------------------------------------------------------------
// I2S 初始化
// ---------------------------------------------------------------
static void i2s_init(int sample_rate)
{
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    ESP_ERROR_CHECK(i2s_new_channel(&chan_cfg, &s_i2s_tx, NULL));

    i2s_std_config_t std_cfg = {
        .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(sample_rate),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(
            I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = GPIO_NUM_2,
            .ws   = GPIO_NUM_1,
            .dout = GPIO_NUM_3,
            .din  = I2S_GPIO_UNUSED,
        },
    };
    std_cfg.slot_cfg.slot_mask = I2S_STD_SLOT_LEFT;
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(s_i2s_tx, &std_cfg));
    ESP_ERROR_CHECK(i2s_channel_enable(s_i2s_tx));
    ESP_LOGI(TAG, "I2S ready: sample_rate=%d Hz, BCLK=%d Hz",
             sample_rate, sample_rate * 32);
}

// ---------------------------------------------------------------
// mmap
// ---------------------------------------------------------------
static const void *model_mmap(const char *label, size_t *out_size)
{
    const esp_partition_t *part = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_FAT, label);
    if (!part) { ESP_LOGE(TAG, "Partition '%s' not found", label); return NULL; }
    ESP_LOGI(TAG, "Found '%s': addr=0x%lx, size=%lu KiB",
             label, part->address, part->size / 1024);
    ESP_ERROR_CHECK(esp_partition_mmap(
        part, 0, part->size, ESP_PARTITION_MMAP_DATA, &s_mmap_ptr, &s_mmap));
    if (out_size) *out_size = part->size;
    return s_mmap_ptr;
}

// ---------------------------------------------------------------
// TTS 初始化
// ---------------------------------------------------------------
void tts_init(void)
{
    const void *voice_data = model_mmap("voice_data", NULL);
    if (!voice_data) return;

    esp_tts_voice_t *voice = esp_tts_voice_set_init(
        (esp_tts_voice_t *)&esp_tts_voice_xiaole, (void *)voice_data);
    if (!voice) { ESP_LOGE(TAG, "Voice set init failed"); return; }

    s_sample_rate = voice->sample_rate;
    ESP_LOGI(TAG, "Voice '%s': format=%s, rate=%d Hz, bits=%d, syll=%d",
             voice->voice_name, voice->format,
             voice->sample_rate, voice->bit_width, voice->syll_num);

    s_tts = esp_tts_create(voice);
    if (!s_tts) { ESP_LOGE(TAG, "TTS create failed"); return; }

    i2s_init(16000);
    ESP_LOGI(TAG, "TTS ready!");
}

// ---------------------------------------------------------------
// 合成 + 播放
// ---------------------------------------------------------------
void tts_speak(const char *text)
{
    if (!s_tts) { ESP_LOGE(TAG, "TTS not initialized"); return; }

    ESP_LOGI(TAG, "Speaking: %s", text);

    // 重置流状态，避免残留
    esp_tts_stream_reset(s_tts);

    int ok;
    if (*text >= 'a' && *text <= 'z') {
        // 拼音输入，如 "xi4 tong3"
        ok = esp_tts_parse_pinyin(s_tts, text);
    } else {
        ok = esp_tts_parse_chinese(s_tts, text);
    }
    if (ok == 0) {
        ESP_LOGE(TAG, "Parse failed: %s", text);
        return;
    }
    ESP_LOGI(TAG, "Parse done, streaming...");

    int total = 0;
    int chunk = 0;
    while (1) {
        int len = 0;
        short *pcm = esp_tts_stream_play(s_tts, &len, 5);
        if (len == 0 || pcm == NULL) break;
        total += len;
        size_t written = 0;
        esp_err_t err = i2s_channel_write(s_i2s_tx, pcm, len * sizeof(short),
                          &written, pdMS_TO_TICKS(500));
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "I2S err at chunk %d: %s", chunk, esp_err_to_name(err));
            break;
        }
        if (chunk % 200 == 0) {
            ESP_LOGI(TAG, "  progress: %d chunks, %d samples (%.1f sec)",
                     chunk, total, (float)total / s_sample_rate);
        }
        chunk++;
    }
    ESP_LOGI(TAG, "Done: %d samples (%.1f sec), %d chunks",
             total, (float)total / s_sample_rate, chunk);
}

