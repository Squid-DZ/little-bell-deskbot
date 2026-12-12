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
#include <math.h>
#include <stdlib.h>

static const char *const TAG = "deskbot";
enum { WIDTH = 240, HEIGHT = 320, STRIPE_ROWS = 16, BACKLIGHT = 7 };
static DMA_ATTR uint16_t stripe[WIDTH * STRIPE_ROWS];

static void audio_task(void *arg)
{
    i2s_chan_handle_t tx;
    i2s_chan_config_t channel = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_AUTO, I2S_ROLE_MASTER);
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
    ESP_LOGI(TAG, "Audio test started: 500 Hz tone, then silence");

    int16_t samples[256 * 2];
    unsigned position = 0;
    for (;;) {
        for (size_t i = 0; i < 256; i++) {
            unsigned phase = position % 80000;
            int amplitude = 0;
            if (phase < 8000) {
                unsigned ramp = phase < 160 ? phase : (phase >= 7840 ? 7999 - phase : 160);
                amplitude = (int)(800.0f * ramp / 160.0f * sinf(2.0f * 3.14159265f * 500.0f * phase / 16000.0f));
            }
            samples[i * 2] = (int16_t)amplitude;
            samples[i * 2 + 1] = (int16_t)amplitude;
            position = (position + 1) % 80000;
        }
        size_t written = 0;
        ESP_ERROR_CHECK(i2s_channel_write(tx, samples, sizeof(samples), &written, 1000));
        if (written != sizeof(samples)) {
            ESP_LOGE(TAG, "Incomplete audio write: %u bytes", (unsigned)written);
            abort();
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
    if (xTaskCreate(audio_task, "audio", 4096, NULL, 5, NULL) != pdPASS) {
        ESP_LOGE(TAG, "Could not start audio task");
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
