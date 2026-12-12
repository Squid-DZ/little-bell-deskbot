#include "driver/gpio.h"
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

static const char *const TAG = "deskbot";
enum { WIDTH = 240, HEIGHT = 320, STRIPE_ROWS = 16, BACKLIGHT = 7 };
static DMA_ATTR uint16_t stripe[WIDTH * STRIPE_ROWS];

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
