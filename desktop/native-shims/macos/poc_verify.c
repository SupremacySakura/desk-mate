#include "deskmate_host_ffi.h"

#include <CoreFoundation/CoreFoundation.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

_Static_assert(sizeof(DmDisplayInfo) == 48 + DM_HOST_DISPLAY_NAME_CAP, "DmDisplayInfo size mismatch");
_Static_assert(offsetof(DmDisplayInfo, x) == 8, "DmDisplayInfo.x offset mismatch");
_Static_assert(offsetof(DmDisplayInfo, name) == 48, "DmDisplayInfo.name offset mismatch");
_Static_assert(sizeof(DmDisplayPlacement) == 20, "DmDisplayPlacement size mismatch");
_Static_assert(offsetof(DmDisplayPlacement, origin_x) == 4, "origin_x offset mismatch");
_Static_assert(offsetof(DmDisplayPlacement, origin_y) == 8, "origin_y offset mismatch");
_Static_assert(offsetof(DmDisplayPlacement, is_primary) == 12, "is_primary offset mismatch");
_Static_assert(sizeof(DmPerfSample) == 32, "DmPerfSample size mismatch");
_Static_assert(sizeof(DmHostEvent) == 48 + DM_HOST_MESSAGE_CAP, "DmHostEvent size mismatch");

static int g_events_seen = 0;
static int g_state_dirty_seen = 0;

static void pump_main_loop(double seconds) {
    int steps = (int)(seconds / 0.02);
    if (steps < 1) {
        steps = 1;
    }
    for (int i = 0; i < steps; ++i) {
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.02, false);
    }
}

static void on_host_event(const DmHostEvent* event, void* user_data) {
    int* counter = (int*)user_data;
    if (counter != NULL) {
        (*counter)++;
    }
    if (event != NULL) {
        if (event->kind == DM_HOST_EVENT_STATE_DIRTY) {
            g_state_dirty_seen++;
        }
        printf("[c-verify] event kind=%u code=%u msg=%s\n",
               event->kind, event->code, event->message);
    }
}

int main(int argc, char** argv) {
    const int abi_only = argc == 2 && strcmp(argv[1], "--abi-only") == 0;
    if (argc != 1 && !abi_only) {
        fprintf(stderr, "Usage: %s [--abi-only]\n", argv[0]);
        return 64;
    }

    uint32_t abi = dm_host_abi_version();
    printf("[c-verify] abi_version=%u\n", abi);
    if (abi != DM_HOST_FFI_ABI_VERSION) {
        fprintf(stderr, "ABI mismatch: got %u expected %u\n", abi, DM_HOST_FFI_ABI_VERSION);
        return 1;
    }
    if (abi_only) {
        return 0;
    }

    DmHostHandle* handle = NULL;
    DmHostStatus st = dm_host_create(&handle);
    if (st != DM_HOST_OK || handle == NULL) {
        fprintf(stderr, "dm_host_create failed: %d\n", st);
        return 2;
    }
    pump_main_loop(0.12);

    size_t total = 0;
    st = dm_host_enumerate_displays(handle, NULL, 0, &total);
    if (st != DM_HOST_OK) {
        fprintf(stderr, "display count query failed: %d\n", st);
        dm_host_destroy(handle);
        return 3;
    }
    printf("[c-verify] online_display_count=%zu\n", total);

    if (total > 0) {
        DmDisplayInfo* items = (DmDisplayInfo*)calloc(total, sizeof(DmDisplayInfo));
        size_t actual = 0;
        st = dm_host_enumerate_displays(handle, items, total, &actual);
        if (st != DM_HOST_OK) {
            fprintf(stderr, "display enumeration failed: %d\n", st);
            free(items);
            dm_host_destroy(handle);
            return 4;
        }
        for (size_t i = 0; i < actual; ++i) {
            const DmDisplayInfo* d = &items[i];
            printf("[c-verify] display[%zu]: id=%u name=\"%s\" bounds=(%.0f,%.0f %.0fx%.0f) scale=%.2f primary=%u\n",
                   i, d->id, d->name, d->x, d->y, d->width, d->height, d->scale,
                   (unsigned)d->is_primary);
        }
        free(items);
    }

    st = dm_host_set_event_callback(handle, on_host_event, &g_events_seen);
    if (st != DM_HOST_OK) {
        dm_host_destroy(handle);
        return 5;
    }

    /* Two-phase dm_host_get_state_json */
    size_t json_len = 0;
    uint64_t rev = 0;
    st = dm_host_get_state_json(handle, NULL, 0, &json_len, &rev);
    if (st != DM_HOST_OK || json_len < 16) {
        fprintf(stderr, "dm_host_get_state_json probe failed: st=%d len=%zu\n", st, json_len);
        dm_host_destroy(handle);
        return 6;
    }
    char* json_buf = (char*)calloc(json_len, 1);
    st = dm_host_get_state_json(handle, json_buf, json_len, &json_len, &rev);
    if (st != DM_HOST_OK || strstr(json_buf, "\"schema_version\":2") == NULL) {
        fprintf(stderr, "dm_host_get_state_json read failed: st=%d buf=%s\n", st, json_buf);
        free(json_buf);
        dm_host_destroy(handle);
        return 7;
    }
    printf("[c-verify] state_json_len=%zu rev=%llu\n", json_len, (unsigned long long)rev);
    printf("[c-verify] state_json_preview=%.280s...\n", json_buf);
    free(json_buf);

    /* dm_host_exec_command */
    st = dm_host_exec_command(handle, "service.set_running", "{\"enabled\":false}");
    if (st != DM_HOST_OK) {
        fprintf(stderr, "exec service.set_running failed: %d\n", st);
        dm_host_destroy(handle);
        return 8;
    }
    pump_main_loop(0.08);

    st = dm_host_exec_command(handle, "displays.refresh", "{}");
    if (st != DM_HOST_OK) {
        fprintf(stderr, "exec displays.refresh failed: %d\n", st);
        dm_host_destroy(handle);
        return 9;
    }
    pump_main_loop(0.08);

    st = dm_host_exec_command(handle, "lan.refresh_pairing", "{}");
    if (st != DM_HOST_OK) {
        fprintf(stderr, "exec lan.refresh_pairing failed: %d\n", st);
        dm_host_destroy(handle);
        return 10;
    }
    pump_main_loop(0.08);

    /* dm_host_apply_display_layout */
    DmDisplayPlacement placement;
    memset(&placement, 0, sizeof(placement));
    placement.display_id = 1;
    placement.origin_x = 0;
    placement.origin_y = 0;
    placement.is_primary = 1;
    st = dm_host_apply_display_layout(handle, &placement, 1);
    if (st != DM_HOST_OK) {
        fprintf(stderr, "dm_host_apply_display_layout failed: %d\n", st);
        dm_host_destroy(handle);
        return 11;
    }
    pump_main_loop(0.08);

    st = dm_host_request_refresh(handle);
    pump_main_loop(0.10);
    if (st != DM_HOST_OK || g_state_dirty_seen < 2) {
        fprintf(stderr, "expected >=2 STATE_DIRTY events, got %d\n", g_state_dirty_seen);
        dm_host_destroy(handle);
        return 12;
    }

    const int seen_before_shutdown = g_events_seen;
    for (int i = 0; i < 2; ++i) {
        st = dm_host_exec_command(handle, "host.shutdown", "{}");
        if (st != DM_HOST_OK) {
            fprintf(stderr, "host.shutdown call %d failed: %d\n", i + 1, st);
            dm_host_destroy(handle);
            return 13;
        }
    }
    dm_host_request_refresh(handle);
    pump_main_loop(0.05);
    if (g_events_seen != seen_before_shutdown) {
        fprintf(stderr, "host.shutdown left event delivery active\n");
        dm_host_destroy(handle);
        return 14;
    }

    dm_host_destroy(handle);
    pump_main_loop(0.05);
    printf("[c-verify] events_seen=%d state_dirty_seen=%d OK\n", g_events_seen, g_state_dirty_seen);
    return 0;
}
