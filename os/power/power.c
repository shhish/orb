#include "power.h"

#include <stdatomic.h>

#include "esp_attr.h"
#include "esp_check.h"
#include "esp_pm.h"

static const char *TAG = "power";
static atomic_uint s_slept_ms;
static bool s_resting, s_moving;
static esp_pm_lock_handle_t s_full;

static esp_err_t IRAM_ATTR on_wake(int64_t slept_us, void *arg)
{
    atomic_fetch_add(&s_slept_ms, (unsigned)(slept_us / 1000));
    return ESP_OK;
}

static esp_err_t configure(bool resting)
{
    const esp_pm_config_t pm = { .max_freq_mhz = 240, .min_freq_mhz = 80,
                                 .light_sleep_enable = resting };
    return esp_pm_configure(&pm);
}

esp_err_t power_init(void)
{
    static esp_pm_sleep_cbs_register_config_t callbacks = { .exit_cb = on_wake };
    ESP_RETURN_ON_ERROR(esp_pm_light_sleep_register_cbs(&callbacks), TAG, "sleep callbacks");
    ESP_RETURN_ON_ERROR(esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "moving", &s_full), TAG, "speed lock");
    power_moving(true);         /* full speed until the first still frame */
    return configure(false);
}

void power_rest(bool resting)
{
    if (resting != s_resting && configure(resting) == ESP_OK) {
        s_resting = resting;
    }
}

void power_moving(bool moving)
{
    if (!s_full || moving == s_moving) {
        return;
    }
    if ((moving ? esp_pm_lock_acquire(s_full) : esp_pm_lock_release(s_full)) == ESP_OK) {
        s_moving = moving;
    }
}

uint32_t power_slept_ms(void)
{
    return atomic_load(&s_slept_ms);
}
