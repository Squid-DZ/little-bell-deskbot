#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *const TAG = "deskbot";

void app_main(void)
{
    ESP_LOGI(TAG, "Little Bell Deskbot started");

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        ESP_LOGI(TAG, "Heartbeat");
    }
}
