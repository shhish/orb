#include "net.h"

#include <stdatomic.h>
#include <string.h>

#include "esp_check.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include <sys/time.h>
#include "esp_timer.h"
#include "esp_wifi.h"
#include "nvs_flash.h"

static const char *TAG = "net";

static atomic_bool s_configured, s_connected, s_time_set, s_resting;
static atomic_uint s_reconnects;
static esp_timer_handle_t s_retry;
static unsigned s_failures;

static void connect(void *arg)
{
    esp_err_t err = esp_wifi_connect();
    if (err == ESP_ERR_WIFI_NOT_STARTED && !atomic_load(&s_resting) && esp_wifi_start() != ESP_OK) {
        esp_timer_start_once(s_retry, 1000000);     /* no memory for it just now: STA_START connects once it takes */
        return;
    }
    if (err != ESP_OK && err != ESP_ERR_WIFI_CONN) {
        ESP_LOGW(TAG, "connect: %s", esp_err_to_name(err));
    }
}

/* Every disconnect schedules the next attempt: 0.5 s doubling to 8 s. There
 * is no state that can stop it retrying. */
static void retry_later(void)
{
    if (atomic_load(&s_resting)) {
        return;
    }
    uint64_t ms = 500ull << (s_failures < 4 ? s_failures : 4);    /* to 8 s */
    s_failures++;
    esp_timer_stop(s_retry);
    esp_timer_start_once(s_retry, ms * 1000);
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        connect(NULL);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        if (atomic_exchange(&s_connected, false) && !atomic_load(&s_resting)) {
            atomic_fetch_add(&s_reconnects, 1);
        }
        retry_later();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        s_failures = 0;
        atomic_store(&s_connected, true);
    }
}

static void on_time(struct timeval *tv)
{
    atomic_store(&s_time_set, true);
}

void net_set_time(int64_t unix_ms)
{
    struct timeval tv = { .tv_sec = (time_t)(unix_ms / 1000), .tv_usec = (suseconds_t)(unix_ms % 1000) * 1000 };
    settimeofday(&tv, NULL);
    atomic_store(&s_time_set, true);
}

esp_err_t net_start(void)
{
    /* Never erase: NVS also holds the pairing with the hub. */
    ESP_RETURN_ON_ERROR(nvs_flash_init(), TAG, "nvs");
    ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "netif");
    ESP_RETURN_ON_ERROR(esp_event_loop_create_default(), TAG, "events");
    esp_netif_create_default_wifi_sta();

    const wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&init), TAG, "wifi");
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "mode");
    wifi_config_t cfg;
    ESP_RETURN_ON_ERROR(esp_wifi_get_config(WIFI_IF_STA, &cfg), TAG, "stored network");
    atomic_store(&s_configured, cfg.sta.ssid[0] != 0);
    if (!cfg.sta.ssid[0]) {
        ESP_LOGW(TAG, "no stored network");
        return ESP_ERR_NOT_FOUND;
    }

    const esp_timer_create_args_t timer = { .callback = connect, .name = "wifi_retry" };
    ESP_RETURN_ON_ERROR(esp_timer_create(&timer, &s_retry), TAG, "timer");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL), TAG, "wifi events");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL), TAG, "ip events");

    esp_sntp_config_t sntp = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    sntp.sync_cb = on_time;
    ESP_RETURN_ON_ERROR(esp_netif_sntp_init(&sntp), TAG, "sntp");

    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "start");
    return esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
}

void net_rest(bool resting)
{
    if (!atomic_load(&s_configured) || atomic_exchange(&s_resting, resting) == resting) {
        return;
    }
    if (resting) {
        /* Look on the same channel first next time. In RAM only: the stored network is not ours to write. */
        wifi_ap_record_t ap;
        wifi_config_t cfg;
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK && esp_wifi_set_storage(WIFI_STORAGE_RAM) == ESP_OK &&
            esp_wifi_get_config(WIFI_IF_STA, &cfg) == ESP_OK && cfg.sta.ssid[0]) {
            cfg.sta.channel = ap.primary;
            esp_wifi_set_config(WIFI_IF_STA, &cfg);
        }
        esp_timer_stop(s_retry);
        esp_wifi_stop();
        atomic_store(&s_connected, false);
    } else {
        s_failures = 0;
        esp_err_t err = esp_wifi_start();       /* STA_START connects */
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "wake: %s", esp_err_to_name(err));
            esp_timer_start_once(s_retry, 500000);
        }
    }
}

void net_drop(void)
{
    esp_wifi_disconnect();
}

void net_status(net_status_t *out)
{
    wifi_ap_record_t ap;
    *out = (net_status_t){
        .configured = atomic_load(&s_configured),
        .connected = atomic_load(&s_connected),
        .time_set = atomic_load(&s_time_set),
        .reconnects = atomic_load(&s_reconnects),
    };
    if (out->connected && esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        out->rssi = ap.rssi;
    }
}
