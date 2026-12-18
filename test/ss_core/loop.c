// idf.py -DSS_LOOP_TEST=ON build. Use only on an isolated USB link.
#include "ss_core.h"
#include "esp_log.h"
#include "bootloader_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdlib.h>

static void run(void *unused)
{
    const ss_cfg_t cfg = {"192.168.88.2", 18388, "usb-bench-only", SS_AES_256_GCM};
    const uint8_t target[] = {1, 192, 168, 88, 2, 0x46, 0xa0}; // port 18080
    uint8_t *buf = malloc(8192);
    ESP_ERROR_CHECK(buf ? ESP_OK : ESP_ERR_NO_MEM);
    bootloader_random_enable();
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(5000));
        ss_stream_t *s;
        if (ss_stream_open(&cfg, &s) != ESP_OK) continue;
        size_t total = 0;
        if (ss_stream_write(s, target, sizeof target) == sizeof target) {
            while (total < 1048576) {
                ssize_t n = ss_stream_read(s, buf, 8192);
                if (n <= 0 || ss_stream_write(s, buf, n) != n) break;
                total += n;
            }
        }
        ss_stream_close(s);
        ESP_LOGI("ss-loop", "aes-256-gcm echoed=%zu", total);
        if (total == 1048576) break;
    }
    bootloader_random_disable();
    free(buf);
    vTaskDelete(NULL);
}

void ss_loop_start(void)
{
    ESP_ERROR_CHECK(xTaskCreate(run, "ss-loop", 8192, NULL, 4, NULL) == pdPASS ?
                    ESP_OK : ESP_ERR_NO_MEM);
}
