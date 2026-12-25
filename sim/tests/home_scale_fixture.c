#include "home_scale_fixture.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

void home_scale_fixture(orb_home_snapshot_t *out)
{
    static const char *const names[] = {"Living Room", "Bedroom Bathroom", "Kitchen",
        "Office", "Bedroom", "Dining Room", "Entry and Hallway", "Admin", "Server Room"};
    static const orb_home_kind_t kinds[] = {ORB_HOME_LIGHT, ORB_HOME_SWITCH, ORB_HOME_OUTLET,
        ORB_HOME_THERMOSTAT, ORB_HOME_TEMPERATURE, ORB_HOME_HUMIDITY, ORB_HOME_MOTION,
        ORB_HOME_CONTACT, ORB_HOME_LOCK, ORB_HOME_FAN, ORB_HOME_COVER};
    *out = (orb_home_snapshot_t){.online = true, .synced = true, .available = true,
        .revision = 1, .generation = 1};
    for (unsigned r = 0; r < 9; r++) {
        if (r >= 7) continue; /* hub excludes unpinned Admin / Server Room */
        orb_home_room_t *room = &out->rooms[out->room_count++];
        snprintf(room->id, sizeof(room->id), "r%u", r);
        snprintf(room->name, sizeof(room->name), "%s", names[r]);
    }
    for (unsigned i = 0; i < 70; i++) {
        unsigned r = i % 9;
        if (r >= 7 || i == 0 || i == 9) continue; /* two bridge services */
        assert(out->accessory_count < ORB_HOME_MAX_ACCESSORIES);
        orb_home_accessory_t *a = &out->accessories[out->accessory_count++];
        snprintf(a->id, sizeof(a->id), "a%u", i);
        snprintf(a->room, sizeof(a->room), "r%u", r);
        snprintf(a->name, sizeof(a->name), "Accessory %u long name", i);
        a->kind = kinds[i % (sizeof(kinds) / sizeof(*kinds))];
        a->reachable = i % 13 != 0;
        a->favourite = i % 3 == 0;
        a->state = (orb_home_state_t){.present = ORB_HOME_BATTERY, .battery = 80};
        if (a->kind <= ORB_HOME_OUTLET || a->kind == ORB_HOME_FAN) {
            a->state.present |= ORB_HOME_ON; a->state.on = i % 2;
            a->writable = ORB_HOME_ON;
            if (a->kind == ORB_HOME_LIGHT) {
                a->state.present |= ORB_HOME_BRIGHTNESS; a->state.brightness = 62;
                a->writable |= ORB_HOME_BRIGHTNESS;
            }
        } else if (a->kind == ORB_HOME_THERMOSTAT || a->kind == ORB_HOME_TEMPERATURE) {
            a->state.present |= ORB_HOME_TEMP; a->state.temp = 21 + i % 3;
            if (a->kind == ORB_HOME_THERMOSTAT) {
                a->state.present |= ORB_HOME_TARGET | ORB_HOME_MODE;
                a->state.target = 23; a->state.mode = ORB_HOME_MODE_HEAT;
                a->writable = ORB_HOME_TARGET | ORB_HOME_MODE;
            }
        } else if (a->kind == ORB_HOME_HUMIDITY) {
            a->state.present |= ORB_HOME_HUMIDITY_VALUE; a->state.humidity = 45;
        } else if (a->kind == ORB_HOME_LOCK) {
            a->state.present |= ORB_HOME_LOCKED; a->state.locked = true; a->writable = ORB_HOME_LOCKED;
        } else if (a->kind == ORB_HOME_COVER) {
            a->state.present |= ORB_HOME_POSITION; a->state.position = 50; /* read-only window */
        } else if (a->kind == ORB_HOME_CONTACT) a->state.present |= ORB_HOME_CONTACT_VALUE;
        else if (a->kind == ORB_HOME_MOTION) a->state.present |= ORB_HOME_MOTION_VALUE;
    }
    for (unsigned i = 0; i < 12; i++) {
        char name[33];
        snprintf(name, sizeof(name), i >= 9 ? "Trigger%u" : "Evening scene %u", i);
        if (!strncmp(name, "Trigger", 7)) continue; /* hub drops Trigger<digits> */
        orb_home_scene_t *scene = &out->scenes[out->scene_count++];
        snprintf(scene->id, sizeof(scene->id), "s%u", i);
        snprintf(scene->name, sizeof(scene->name), "%s", name);
        scene->contains_unlock = i == 8; /* retained but never offered */
    }
}

void home_scale_publish(void)
{
    static orb_home_snapshot_t data;
    home_scale_fixture(&data);
    assert(orb_home_snapshot_chunk(data.rooms, data.room_count, data.accessories,
        data.accessory_count, data.scenes, data.scene_count, true, false));
    orb_home_set_connection(true, true);
}
