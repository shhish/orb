#include "orb_neighbour_keys.h"
#include "orb_ui.h"
#include "orb_fonts.h"
#include "orb_sound.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

bool orb_neighbour_settings_key(orb_screen_id_t route, const orb_model_snapshot_t *model,
    const orb_shell_snapshot_t *status, uint64_t *out)
{
    uint64_t key = ORB_KEY_INIT;
    switch (route) {
    case ORB_SHELL_SETTINGS: {
        TEXT(status->hub_name); TEXT(status->firmware_version);
        orb_glass_preference_t glass = orb_glass_preference(); KEY(glass);
        orb_sound_preferences_t sound; orb_sound_preferences(&sound);
        bool on = !sound.silent && sound.volume; KEY(on);
        break;
    }
    case ORB_SHELL_ABOUT:
        TEXT(status->device_id); TEXT(status->firmware_version); TEXT(status->hub_name);
        TEXT(status->ssid); KEY(status->net); KEY(status->link);
        break;
    case ORB_SHELL_DISPLAY: KEY(status->brightness); break;
    case ORB_SHELL_ACCESSIBILITY: break; /* global layout prefs below */
    case ORB_SHELL_UNITS:
    case ORB_SHELL_TEMPERATURE:
        KEY(model->prefs.temperature); KEY(model->prefs.temperature_owner);
        KEY(model->prefs_known); KEY(model->prefs_pending); TEXT(model->prefs_error);
        KEY(model->online); KEY(model->synced);
        break;
    case ORB_SHELL_SOUND: {
        orb_sound_preferences_t sound; orb_sound_preferences(&sound);
        KEY(sound.volume); KEY(sound.silent); KEY(sound.quiet_enabled);
        KEY(sound.quiet_start); KEY(sound.quiet_end); KEY(sound.spoken_replies);
        KEY(sound.saving); KEY(sound.save_error); TEXT(model->speech_voice);
        break;
    }
    case ORB_SHELL_BATTERY: {
        const orb_battery_detail_t *battery = &status->battery_detail;
        KEY(battery->present); KEY(battery->usb); KEY(battery->charging); KEY(battery->desk_limit_active);
        KEY(battery->battery_pct); KEY(battery->health_valid); KEY(battery->health_pct);
        KEY(battery->temperature_valid);
        char temperature[32] = "";
        if (battery->temperature_valid && isfinite(battery->temperature_c))
            snprintf(temperature, sizeof(temperature), "%.0f", model->prefs.temperature == ORB_TEMPERATURE_C ?
                (double)battery->temperature_c : (double)(battery->temperature_c * 1.8f + 32));
        TEXT(temperature); KEY(model->prefs.temperature);
        KEY(status->usb); KEY(status->desk_charge_limit); KEY(status->battery_setting_error);
        break;
    }
    case ORB_SHELL_ONBOARDING: break; /* tutorial state uses local structural epoch */
    default: return false;
    }
    *out = key;
    return true;
}
