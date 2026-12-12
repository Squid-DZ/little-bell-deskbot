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
    static const struct {
        const char *name;
        uint16_t rgb565;
    } colors[] = {{"red", 0xf800}, {"green", 0x07e0}, {"blue", 0x001f}};
    for (;;) {
        for (size_t c = 0; c < sizeof(colors) / sizeof(colors[0]); ++c) {
            for (size_t i = 0; i < WIDTH * STRIPE_ROWS; ++i) {
                stripe[i] = colors[c].rgb565;
            }
            for (int y = 0; y < HEIGHT; y += STRIPE_ROWS) {
                ESP_ERROR_CHECK(esp_lcd_panel_draw_bitmap(panel, 0, y, WIDTH, y + STRIPE_ROWS, stripe));
            }
            // Drain queued pixel transfers before reusing the stripe buffer.
            ESP_ERROR_CHECK(esp_lcd_panel_io_tx_param(io, -1, NULL, 0));
            ESP_ERROR_CHECK(gpio_set_level(BACKLIGHT, 1));
            ESP_LOGI(TAG, "LCD frame sent: %s", colors[c].name);
            vTaskDelay(pdMS_TO_TICKS(2000));
        }
    }
}
