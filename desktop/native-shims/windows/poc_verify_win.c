#include "../../ffi/include/deskmate_host_ffi.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t g_display_events = 0;
static uint32_t g_dirty_events = 0;

static void on_host_event(const DmHostEvent* event, void* user_data) {
    (void)user_data;
    if (event == NULL) {
        return;
    }
    if (event->kind == DM_HOST_EVENT_DISPLAYS_CHANGED) {
        g_display_events++;
    } else if (event->kind == DM_HOST_EVENT_STATE_DIRTY) {
        g_dirty_events++;
    }
    printf("[win-shim] event kind=%u code=%u msg=%s\n",
           event->kind, event->code, event->message);
}

int main(void) {
    uint32_t abi = dm_host_abi_version();
    printf("[win-shim] abi_version=%u\n", abi);
    if (abi != DM_HOST_FFI_ABI_VERSION || abi != 2u) {
        fprintf(stderr, "ABI mismatch: got %u expected %u\n", abi, DM_HOST_FFI_ABI_VERSION);
        return 1;
    }

    DmHostHandle* handle = NULL;
    DmHostStatus st = dm_host_create(&handle);
    if (st != DM_HOST_OK || handle == NULL) {
        fprintf(stderr, "dm_host_create failed: %d\n", st);
        return 2;
    }

    st = dm_host_set_event_callback(handle, on_host_event, NULL);
    if (st != DM_HOST_OK) {
        fprintf(stderr, "dm_host_set_event_callback failed: %d\n", st);
        dm_host_destroy(handle);
        return 3;
    }

    size_t total = 0;
    st = dm_host_enumerate_displays(handle, NULL, 0, &total);
    if (st != DM_HOST_OK) {
        fprintf(stderr, "display count query failed: %d\n", st);
        dm_host_destroy(handle);
        return 4;
    }
    printf("[win-shim] online_display_count=%zu\n", total);

    DmDisplayInfo* items = NULL;
    if (total > 0) {
        items = (DmDisplayInfo*)calloc(total, sizeof(DmDisplayInfo));
        if (items == NULL) {
            dm_host_destroy(handle);
            return 5;
        }
        size_t actual = 0;
        st = dm_host_enumerate_displays(handle, items, total, &actual);
        if (st != DM_HOST_OK && st != DM_HOST_ERR_BUFFER_TOO_SMALL) {
            free(items);
            dm_host_destroy(handle);
            return 6;
        }
        for (size_t i = 0; i < actual && i < total; ++i) {
            const DmDisplayInfo* d = &items[i];
            printf("[win-shim] display[%zu]: id=%u name=\"%s\" bounds=(%.1f,%.1f %.1fx%.1f) scale=%.2f primary=%u virtual=%u deskmate=%u\n",
                   i, d->id, d->name, d->x, d->y, d->width, d->height, d->scale,
                   (unsigned)d->is_primary, (unsigned)d->is_virtual, (unsigned)d->is_deskmate_virtual);
        }
    }

    size_t json_len = 0;
    uint64_t rev1 = 0;
    st = dm_host_get_state_json(handle, NULL, 0, &json_len, &rev1);
    if (st != DM_HOST_OK || json_len == 0) {
        fprintf(stderr, "dm_host_get_state_json probe failed: %d\n", st);
        free(items);
        dm_host_destroy(handle);
        return 7;
    }
    char* json_buf = (char*)malloc(json_len);
    if (json_buf == NULL) {
        free(items);
        dm_host_destroy(handle);
        return 8;
    }
    st = dm_host_get_state_json(handle, json_buf, json_len, &json_len, &rev1);
    if (st != DM_HOST_OK || strstr(json_buf, "\"schema_version\":2") == NULL) {
        fprintf(stderr, "invalid v2 JSON snapshot (st=%d): %s\n", st, json_buf);
        free(json_buf);
        free(items);
        dm_host_destroy(handle);
        return 9;
    }
    printf("[win-shim] init_rev=%llu json_bytes=%zu\n",
           (unsigned long long)rev1, json_len);
    printf("[win-shim] json_preview=%.600s\n", json_buf);
    free(json_buf);

    if (dm_host_exec_command(handle, "displays.refresh", "{}") != DM_HOST_OK ||
        dm_host_exec_command(handle, "service.set_running", "{\"enabled\":false}") != DM_HOST_OK ||
        dm_host_exec_command(handle, "lan.set_enabled", "{\"enabled\":true}") != DM_HOST_OK ||
        dm_host_exec_command(handle, "lan.refresh_pairing", "{}") != DM_HOST_OK) {
        fprintf(stderr, "dm_host_exec_command failed\n");
        free(items);
        dm_host_destroy(handle);
        return 10;
    }

    if (total > 0) {
        DmDisplayPlacement p;
        memset(&p, 0, sizeof(p));
        p.display_id = items[0].id;
        p.origin_x = 0;
        p.origin_y = 0;
        p.is_primary = 1u;
        if (dm_host_apply_display_layout(handle, &p, 1) != DM_HOST_OK) {
            fprintf(stderr, "dm_host_apply_display_layout failed\n");
            free(items);
            dm_host_destroy(handle);
            return 11;
        }
    }
    free(items);

    size_t json_len2 = 0;
    uint64_t rev2 = 0;
    st = dm_host_get_state_json(handle, NULL, 0, &json_len2, &rev2);
    if (st == DM_HOST_OK && json_len2 > 0) {
        char* json_buf2 = (char*)malloc(json_len2);
        if (json_buf2 != NULL) {
            if (dm_host_get_state_json(handle, json_buf2, json_len2, &json_len2, &rev2) == DM_HOST_OK) {
                const char* lan = strstr(json_buf2, "\"lan\":");
                if (lan != NULL) {
                    printf("[win-shim] after_lan=%.320s\n", lan);
                }
            }
            free(json_buf2);
        }
    }
    printf("[win-shim] after_rev=%llu display_events=%u dirty_events=%u\n",
           (unsigned long long)rev2, g_display_events, g_dirty_events);
    if (rev2 <= rev1 || g_display_events == 0 || g_dirty_events == 0) {
        fprintf(stderr, "expected revision bump and events\n");
        dm_host_destroy(handle);
        return 12;
    }

    dm_host_set_event_callback(handle, NULL, NULL);
    dm_host_destroy(handle);
    printf("[win-shim] ABI_V2_OK\n");
    return 0;
}
