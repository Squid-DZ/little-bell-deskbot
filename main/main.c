#include "driver/gpio.h"
#include "driver/i2s_std.h"
#include "driver/spi_master.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_lcd_io_spi.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include <unistd.h>
#include <fcntl.h>
#include <math.h>
#include <stdlib.h>
#include <stdio.h>

static const char *const TAG = "deskbot";
enum { WIDTH = 240, HEIGHT = 320, STRIPE_ROWS = 16, BACKLIGHT = 7 };
static DMA_ATTR uint16_t stripe[WIDTH * STRIPE_ROWS];
static TaskHandle_t speaker;
static QueueHandle_t playback;
enum { RECORD_SAMPLES = 16000 * 5, LINE_SAMPLES = 64 };

// Two high-pass stages (~120 Hz each), then bounded gain and 10 ms fades.
static void prepare_voice(int16_t *pcm, int target, bool tone_test)
{
    float low1 = pcm[0], low2 = 0;
    int peak = 0;
    for (int i = 0; i < RECORD_SAMPLES; ++i) {
        low1 += 0.046f * (pcm[i] - low1);
        float high = pcm[i] - low1;
        low2 += 0.046f * (high - low2);
        float value = high - low2;
        if (i < 160) value *= i / 160.0f;
        if (i >= RECORD_SAMPLES - 160) value *= (RECORD_SAMPLES - 1 - i) / 160.0f;
        pcm[i] = (int16_t)fmaxf(-32768, fminf(32767, value));
        if (abs(pcm[i]) > peak) peak = abs(pcm[i]);
    }
    if (tone_test) {
        float gain = fminf(4.0f, 2400.0f / (peak ? peak : 1));
        for (int i = 0; i < RECORD_SAMPLES; ++i) {
            pcm[i] = (int16_t)(pcm[i] * gain);
        }
        return;
    }

    // Estimate speech level over 10 ms. Reduce gain in gaps and smooth block transitions.
    float gain = 1;
    int output_peak = 0;
    for (int i = 0; i < RECORD_SAMPLES; i += 160) {
        float sum = 0, energy = 0;
        for (int j = 0; j < 160; ++j) {
            float x = pcm[i + j];
            sum += x;
            energy += x * x;
        }
        float mean = sum / 160;
        float level = sqrtf(fmaxf(0, energy / 160 - mean * mean));
        float gate = fminf(1, fmaxf(0.12f, (level - 24) / 60));
        float desired = gate * fminf(10, 1250 / fmaxf(1, level));
        for (int j = 0; j < 160; ++j) {
            gain += (desired - gain) * (desired > gain ? 0.012f : 0.003f);
            float x = pcm[i + j] * gain;
            if (fabsf(x) > 1800) {
                x = copysignf(1800 + 1100 * tanhf((fabsf(x) - 1800) / 1100), x);
            }
            int value = (int)(x * (target / 2900.0f));
            pcm[i + j] = (int16_t)value;
            if (abs(value) > output_peak) output_peak = abs(value);
        }
    }
    ESP_LOGI(TAG, "Filtered peak=%d output peak=%d", peak, output_peak);
}

// Three one-second slots, each with 0.6 s of tone and 0.4 s of silence.
static int16_t test_sample(unsigned frame)
{
    static const unsigned hz[] = {500, 1000, 750};
    if (frame < 8000 || frame >= 56000) {
        return 0;
    }
    unsigned t = (frame - 8000) % 16000;
    if (t >= 9600) {
        return 0;
    }
    unsigned ramp = t < 160 ? t : (t >= 9440 ? 9599 - t : 160);
    return (int16_t)(5.0f * ramp * sinf(6.2831853f * hz[(frame - 8000) / 16000] * t / 16000.0f));
}

static void audio_task(void *arg)
{
    i2s_chan_handle_t tx;
    i2s_chan_config_t channel = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    ESP_ERROR_CHECK(i2s_new_channel(&channel, &tx, NULL));
    i2s_std_config_t config = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(16000),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = 4,
            .ws = 5,
            .dout = 6,
            .din = I2S_GPIO_UNUSED,
        },
    };
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(tx, &config));
    ESP_ERROR_CHECK(i2s_channel_enable(tx));
    ESP_LOGI(TAG, "Audio output initialized");

    int16_t samples[256 * 2];
    unsigned frame = 56000;
    int16_t *voice = NULL;
    size_t pos = 0;
    for (;;) {
        if (!voice && xQueueReceive(playback, &voice, 0) == pdTRUE) {
            pos = 0;
            ESP_LOGI(TAG, "Playback started");
        }
        if (ulTaskNotifyTake(pdTRUE, 0)) {
            frame = 0;
        }
        for (size_t i = 0; i < 256; i++) {
            int16_t value = frame < 56000 ? test_sample(frame++) : 0;
            if (voice && pos < RECORD_SAMPLES) value = voice[pos++];
            samples[2 * i] = samples[2 * i + 1] = value;
        }
        size_t written = 0;
        ESP_ERROR_CHECK(i2s_channel_write(tx, samples, sizeof(samples), &written, 1000));
        if (voice && pos == RECORD_SAMPLES) {
            free(voice);
            voice = NULL;
            ESP_LOGI(TAG, "Playback submitted");
        }
        if (written != sizeof(samples)) {
            ESP_LOGE(TAG, "Incomplete audio write: %u bytes", (unsigned)written);
            abort();
        }
    }
}

// Check the sound picked up during replay, independently of the source buffer.
static void measure_replay(unsigned index, float sample)
{
    static const float coef[] = {1.96157056f, 1.84775907f, 1.91388067f};
    static float a[3], b[3];
    unsigned t = index % 16000;
    if (index >= 48000 || t < 13600) return;
    for (int j = 0; j < 3; ++j) {
        float next = sample + coef[j] * a[j] - b[j];
        b[j] = a[j];
        a[j] = next;
    }
    if (t == 15999) {
        int levels[3];
        for (int j = 0; j < 3; ++j) {
            levels[j] = (int)(sqrtf(a[j]*a[j] + b[j]*b[j] - coef[j]*a[j]*b[j]) / 1200);
            a[j] = b[j] = 0;
        }
        ESP_LOGI(TAG, "Replay band amplitudes 500/1000/750 Hz: %d %d %d",
                 levels[0], levels[1], levels[2]);
    }
}

static void send_recording(const int16_t *pcm)
{
    static const char hex[] = "0123456789abcdef";
    char line[LINE_SAMPLES * 4 + 1];
    printf("RECORD_DATA\n");
    for (size_t i = 0; i < RECORD_SAMPLES; i += LINE_SAMPLES) {
        for (size_t j = 0; j < LINE_SAMPLES; j++) {
            uint16_t value = (uint16_t)pcm[i + j];
            for (int k = 0; k < 4; k++) {
                line[4 * j + k] = hex[(value >> (12 - 4 * k)) & 15];
            }
        }
        line[sizeof(line) - 1] = 0;
        printf("PCM:%s\n", line);
        vTaskDelay(1);  // Let the display and idle tasks run between UART writes.
    }
    printf("RECORD_END\n");
    fflush(stdout);
}

static void microphone_task(void *arg)
{
    i2s_chan_handle_t rx;
    i2s_chan_config_t channel = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1, I2S_ROLE_MASTER);
    ESP_ERROR_CHECK(i2s_new_channel(&channel, NULL, &rx));
    i2s_std_config_t config = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(16000),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = 15,
            .ws = 16,
            .dout = I2S_GPIO_UNUSED,
            .din = 17,
        },
    };
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(rx, &config));
    ESP_ERROR_CHECK(i2s_channel_enable(rx));
    ESP_LOGI(TAG, "Microphone started: left channel, 16 kHz");
    int16_t *recording = NULL;
    size_t recorded = 0;
    int32_t samples[256];
    uint64_t sum = 0;
    uint32_t peak = 0;
    unsigned count = 0;
    char mode = 0;
    unsigned remaining = 0;
    unsigned pressed = 0;
    int voice_target = 2900;
    ESP_ERROR_CHECK(gpio_set_direction(GPIO_NUM_0, GPIO_MODE_INPUT));
    ESP_ERROR_CHECK(gpio_set_pull_mode(GPIO_NUM_0, GPIO_PULLUP_ONLY));
    int usb = open("/dev/usbserjtag", O_RDONLY | O_NONBLOCK);
    if (usb < 0) {
        ESP_LOGW(TAG, "USB commands unavailable, use UART");
    }
    for (;;) {
        char cmd;
        bool received = read(STDIN_FILENO, &cmd, 1) == 1 ||
                        (usb >= 0 && read(usb, &cmd, 1) == 1);
        if (gpio_get_level(GPIO_NUM_0)) {
            pressed = 0;
        } else if (pressed < 4 && ++pressed == 4) {
            cmd = 'P';
            received = true;
        }
        if (received && (cmd == '+' || cmd == '-')) {
            if (cmd == '+' && voice_target < 4900) voice_target += 500;
            if (cmd == '-' && voice_target > 900) voice_target -= 500;
            ESP_LOGI(TAG, "Voice target=%d", voice_target);
        }
        if (received && (cmd == 'R' || cmd == 'T' || cmd == 'P' || cmd == 'L') &&
            !recording && !remaining) {
            recording = malloc(RECORD_SAMPLES * sizeof(*recording));
            if (!recording) {
                printf("RECORD_ERROR no memory\n");
            } else {
                recorded = 0;
                mode = cmd;
                if (cmd == 'T' || cmd == 'L') {
                    xTaskNotifyGive(speaker);
                }
                printf("RECORD_START\n");
            }
            fflush(stdout);
        }
        size_t bytes_read = 0;
        ESP_ERROR_CHECK(i2s_channel_read(rx, samples, sizeof(samples), &bytes_read, 1000));
        if (bytes_read % (2 * sizeof(int32_t)) != 0) {
            ESP_LOGE(TAG, "Incomplete microphone frame");
            abort();
        }
        for (size_t i = 0; i < bytes_read / sizeof(int32_t); i += 2) {
            if (remaining) {
                if (mode == 'L') measure_replay(RECORD_SAMPLES + 4000 - remaining, samples[i] / 65536);
                if (--remaining == 0) ESP_LOGI(TAG, "Playback complete");
                continue;
            }
            if (recording) {
                recording[recorded++] = (int16_t)(samples[i] / 65536);
                if (recorded == RECORD_SAMPLES) {
                    if (mode == 'P' || mode == 'L') {
                        prepare_voice(recording, voice_target, mode == 'L');
                        // Transfer ownership to the speaker. Drain RX during playback and DMA tail.
                        if (xQueueSend(playback, &recording, 0) == pdTRUE) {
                            remaining = RECORD_SAMPLES + 4000;
                        } else {
                            ESP_LOGE(TAG, "Playback queue full");
                            free(recording);
                        }
                    } else {
                        send_recording(recording);
                        free(recording);
                    }
                    recording = NULL;
                    break;
                }
                continue;
            }
            int64_t value = samples[i] / 256;
            uint32_t magnitude = (uint32_t)(value < 0 ? -value : value);
            sum += magnitude;
            if (magnitude > peak) {
                peak = magnitude;
            }
            count++;
        }
        if (count >= 16000) {
            ESP_LOGI(TAG, "Microphone level: average=%lu peak=%lu", (unsigned long)(sum / count), (unsigned long)peak);
            sum = 0;
            peak = 0;
            count = 0;
        }
    }
}

static void draw_face(esp_lcd_panel_handle_t panel, esp_lcd_panel_io_handle_t io, bool blinking)
{
    for (int y = 0; y < HEIGHT; y += STRIPE_ROWS) {
        for (int row = 0; row < STRIPE_ROWS; row++) {
            for (int x = 0; x < WIDTH; x++) {
                int eye_x = x < WIDTH / 2 ? x - 67 : x - 173;
                int eye_y = y + row - 145;
                int eye_height = blinking ? 5 : 38;
                bool eye = eye_x * eye_x * eye_height * eye_height +
                           eye_y * eye_y * 25 * 25 <= 25 * 25 * eye_height * eye_height;
                stripe[row * WIDTH + x] = eye ? 0x7fff : 0x0863;
            }
        }
        ESP_ERROR_CHECK(esp_lcd_panel_draw_bitmap(panel, 0, y, WIDTH, y + STRIPE_ROWS, stripe));
        // The SPI driver uses the buffer asynchronously.
        ESP_ERROR_CHECK(esp_lcd_panel_io_tx_param(io, -1, NULL, 0));
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "Little Bell Deskbot started");
    playback = xQueueCreate(1, sizeof(int16_t *));
    ESP_ERROR_CHECK(playback ? ESP_OK : ESP_ERR_NO_MEM);
    if (xTaskCreate(audio_task, "audio", 4096, NULL, 5, &speaker) != pdPASS) {
        ESP_LOGE(TAG, "Could not start audio task");
        abort();
    }
    if (xTaskCreate(microphone_task, "microphone", 6144, NULL, 5, NULL) != pdPASS) {
        ESP_LOGE(TAG, "Could not start microphone task");
        abort();
    }

    const spi_bus_config_t bus = {
        .sclk_io_num = 12, .mosi_io_num = 11, .miso_io_num = -1,
        .quadwp_io_num = -1, .quadhd_io_num = -1,
        .max_transfer_sz = sizeof(stripe),
    };
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO));
    const esp_lcd_panel_io_spi_config_t spi = {
        .dc_gpio_num = 9, .cs_gpio_num = 10, .pclk_hz = 10000000,
        .spi_mode = 0, .trans_queue_depth = 1, .lcd_cmd_bits = 8, .lcd_param_bits = 8,
    };
    esp_lcd_panel_io_handle_t io;
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(SPI2_HOST, &spi, &io));
    const esp_lcd_panel_dev_config_t config = {
        .reset_gpio_num = 8, .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .data_endian = LCD_RGB_DATA_ENDIAN_LITTLE, .bits_per_pixel = 16,
    };
    esp_lcd_panel_handle_t panel;
    ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(io, &config, &panel));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(panel, true));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel, true));
    ESP_ERROR_CHECK(gpio_set_direction(BACKLIGHT, GPIO_MODE_OUTPUT));
    draw_face(panel, io, false);
    ESP_ERROR_CHECK(gpio_set_level(BACKLIGHT, 1));
    ESP_LOGI(TAG, "Face: eyes open");
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(3500));
        draw_face(panel, io, true);
        ESP_LOGI(TAG, "Face: eyes closed");
        vTaskDelay(pdMS_TO_TICKS(180));
        draw_face(panel, io, false);
        ESP_LOGI(TAG, "Face: eyes open");
    }
}
