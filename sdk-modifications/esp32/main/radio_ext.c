/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// See radio_ext.h. Parameters arrive as Muse wrote them, so numbers and
// booleans are also taken as strings ("5000", "true"), as in ble_commands.c.

#include "sdkconfig.h"

#if CONFIG_PARATAP_RADIO_EXT

#include "radio_ext.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "host/ble_gap.h"
#include "host/ble_hs.h"
#include "host/ble_hs_adv.h"
#include "noise_control.h"
#include "wifi_mgr.h"

static const char *TAG = "radio_ext";

#define WIFI_SCAN_MAX        25
#define RSSI_PERIOD_S        5
#define RSSI_RING            720   // 5 s x 720 = 1 hour
#define PRESENCE_MAX         64
#define PRESENCE_DEF_ITVL_MS 1000
#define PRESENCE_DEF_WIN_MS  100

static int64_t uptime_s(void) { return esp_timer_get_time() / 1000000; }

// ---- results ------------------------------------------------------------------

static cJSON *error_result(const char *code, const char *message) {
    cJSON *result = cJSON_CreateObject();
    cJSON_AddBoolToObject(result, "ok", false);
    cJSON *error = cJSON_AddObjectToObject(result, "error");
    cJSON_AddStringToObject(error, "code", code);
    cJSON_AddStringToObject(error, "message", message);
    return result;
}

static cJSON *ok_result(cJSON *payload) {
    cJSON *result = cJSON_CreateObject();
    cJSON_AddBoolToObject(result, "ok", true);
    cJSON_AddItemToObject(result, "payload", payload ? payload : cJSON_CreateObject());
    return result;
}

// ---- parameters ---------------------------------------------------------------

// 1: read into *out, 0: absent (left as the default), -1: present but invalid.
static int get_int(const cJSON *params, const char *key, long min, long max, long *out) {
    const cJSON *v = params ? cJSON_GetObjectItem(params, key) : NULL;
    if (!v) return 0;
    long n;
    if (cJSON_IsNumber(v)) {
        n = (long)v->valuedouble;
    } else if (cJSON_IsString(v) && v->valuestring) {
        char *end = NULL;
        n = strtol(v->valuestring, &end, 10);
        if (!end || *end) return -1;
    } else {
        return -1;
    }
    if (n < min || n > max) return -1;
    *out = n;
    return 1;
}

// 1: true, 0: false or absent, -2: present but invalid.
static int get_bool(const cJSON *params, const char *key) {
    const cJSON *v = params ? cJSON_GetObjectItem(params, key) : NULL;
    if (!v) return 0;
    if (cJSON_IsBool(v)) return cJSON_IsTrue(v) ? 1 : 0;
    if (cJSON_IsString(v) && v->valuestring) {
        if (!strcmp(v->valuestring, "true")) return 1;
        if (!strcmp(v->valuestring, "false")) return 0;
    }
    return -2;
}

static const char *get_str(const cJSON *params, const char *key) {
    const cJSON *v = params ? cJSON_GetObjectItem(params, key) : NULL;
    return (v && cJSON_IsString(v)) ? v->valuestring : NULL;
}

static void format_addr(const uint8_t addr[6], char out[18]) {
    snprintf(out, 18, "%02X:%02X:%02X:%02X:%02X:%02X",
             addr[5], addr[4], addr[3], addr[2], addr[1], addr[0]);
}

// ---- radio.wifi_scan ------------------------------------------------------------

static const char *auth_name(uint8_t auth) {
    switch (auth) {
    case WIFI_AUTH_OPEN: return "open";
    case WIFI_AUTH_WEP: return "wep";
    case WIFI_AUTH_WPA_PSK: return "wpa_psk";
    case WIFI_AUTH_WPA2_PSK: return "wpa2_psk";
    case WIFI_AUTH_WPA_WPA2_PSK: return "wpa_wpa2_psk";
    case WIFI_AUTH_WPA2_ENTERPRISE: return "wpa2_enterprise";
    case WIFI_AUTH_WPA3_PSK: return "wpa3_psk";
    case WIFI_AUTH_WPA2_WPA3_PSK: return "wpa2_wpa3_psk";
    case WIFI_AUTH_WAPI_PSK: return "wapi_psk";
    case WIFI_AUTH_OWE: return "owe";
    case WIFI_AUTH_WPA3_ENTERPRISE: return "wpa3_enterprise";
    case WIFI_AUTH_WPA2_WPA3_ENTERPRISE: return "wpa2_wpa3_enterprise";
    case WIFI_AUTH_DPP: return "dpp";
    default: return "unknown";
    }
}

static cJSON *cmd_wifi_scan(const cJSON *params) {
    long limit = WIFI_SCAN_MAX, channel = 0;
    if (get_int(params, "limit", 1, WIFI_SCAN_MAX, &limit) < 0)
        return error_result("invalid_params", "limit must be 1-25");
    if (get_int(params, "channel", 0, 14, &channel) < 0)
        return error_result("invalid_params", "channel must be 0-14 (0 = all)");
    wifi_scan_record_t *recs = heap_caps_calloc(
        WIFI_SCAN_MAX, sizeof(*recs), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!recs) return error_result("out_of_memory", "out of memory");
    int total = 0;
    ESP_LOGI(TAG, "wifi_scan start (ch=%ld, limit=%ld)", channel, limit);
    int64_t t0 = esp_timer_get_time();
    int n = wifi_mgr_scan_records(recs, WIFI_SCAN_MAX, (uint8_t)channel, &total);
    int64_t duration_ms = (esp_timer_get_time() - t0) / 1000;
    if (n < 0) {
        heap_caps_free(recs);
        return error_result("busy", "Wi-Fi radio busy (scan or connect in progress); try again");
    }
    ESP_LOGI(TAG, "wifi_scan ch=%ld: %d of %d APs in %lld ms",
             channel, n, total, (long long)duration_ms);
    cJSON *p = cJSON_CreateObject();
    cJSON_AddNumberToObject(p, "duration_ms", (double)duration_ms);
    cJSON_AddNumberToObject(p, "count", n);
    cJSON_AddNumberToObject(p, "total", total);
    cJSON *aps = cJSON_AddArrayToObject(p, "aps");
    // Per-channel summary over the returned records.
    struct { int count; int max_rssi; } by_ch[15] = {0};
    for (int i = 0; i < n && i < limit; i++) {
        const wifi_scan_record_t *r = &recs[i];
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "ssid", r->ssid);
        char bssid[18];
        snprintf(bssid, sizeof(bssid), "%02X:%02X:%02X:%02X:%02X:%02X",
                 r->bssid[0], r->bssid[1], r->bssid[2],
                 r->bssid[3], r->bssid[4], r->bssid[5]);
        cJSON_AddStringToObject(o, "bssid", bssid);
        cJSON_AddNumberToObject(o, "ch", r->channel);
        cJSON_AddNumberToObject(o, "rssi", r->rssi);
        cJSON_AddStringToObject(o, "auth", auth_name(r->auth_mode));
        cJSON_AddBoolToObject(o, "ftm_responder", r->ftm_responder);
        cJSON_AddBoolToObject(o, "ftm_initiator", r->ftm_initiator);
        char phy[16] = "";
        if (r->phy & 1) strcat(phy, "b");
        if (r->phy & 2) strcat(phy, phy[0] ? "/g" : "g");
        if (r->phy & 4) strcat(phy, phy[0] ? "/n" : "n");
        if (r->phy & 8) strcat(phy, phy[0] ? "/ax" : "ax");
        cJSON_AddStringToObject(o, "phy", phy[0] ? phy : "unknown");
        cJSON_AddItemToArray(aps, o);
        if (r->channel < 15) {
            if (by_ch[r->channel].count == 0 || r->rssi > by_ch[r->channel].max_rssi)
                by_ch[r->channel].max_rssi = r->rssi;
            by_ch[r->channel].count++;
        }
    }
    cJSON *summary = cJSON_AddArrayToObject(p, "channel_summary");
    for (int ch = 1; ch < 15; ch++) {
        if (!by_ch[ch].count) continue;
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "ch", ch);
        cJSON_AddNumberToObject(o, "count", by_ch[ch].count);
        cJSON_AddNumberToObject(o, "max_rssi", by_ch[ch].max_rssi);
        cJSON_AddItemToArray(summary, o);
    }
    heap_caps_free(recs);
    return ok_result(p);
}

// ---- radio.rssi -----------------------------------------------------------------

typedef struct {
    int32_t uptime_s;
    int8_t rssi;      // valid only when present
    bool present;
} rssi_sample_t;

static rssi_sample_t *s_rssi_ring;   // PSRAM, RSSI_RING entries
static int s_rssi_head;              // next write index
static int s_rssi_count;             // samples written, capped at RSSI_RING
static SemaphoreHandle_t s_rssi_mutex;

static void rssi_sample(void *arg) {
    (void)arg;
    if (!s_rssi_ring) return;
    wifi_ap_record_t ap;
    bool present = wifi_mgr_is_connected() &&
                   esp_wifi_sta_get_ap_info(&ap) == ESP_OK;
    if (xSemaphoreTake(s_rssi_mutex, pdMS_TO_TICKS(100)) != pdTRUE) return;
    s_rssi_ring[s_rssi_head].uptime_s = (int32_t)uptime_s();
    s_rssi_ring[s_rssi_head].present = present;
    s_rssi_ring[s_rssi_head].rssi = present ? ap.rssi : 0;
    s_rssi_head = (s_rssi_head + 1) % RSSI_RING;
    if (s_rssi_count < RSSI_RING) s_rssi_count++;
    xSemaphoreGive(s_rssi_mutex);
}

static cJSON *cmd_rssi(const cJSON *params) {
    long window_min = 10;
    if (get_int(params, "window_min", 1, 60, &window_min) < 0)
        return error_result("invalid_params", "window_min must be 1-60");
    int64_t now = uptime_s();
    int64_t from = now - window_min * 60;
    int samples = 0, missing = 0, min = 0, max = 0;
    long sum = 0;
    int rssi_now = 0;
    bool have_now = false;
    uint8_t channel = 0;
    wifi_mgr_get_connected_channel(&channel);
    if (s_rssi_ring && s_rssi_mutex &&
        xSemaphoreTake(s_rssi_mutex, pdMS_TO_TICKS(1000)) == pdTRUE) {
        for (int i = 0; i < s_rssi_count; i++) {
            const rssi_sample_t *s = &s_rssi_ring[i];
            if (s->uptime_s < from) continue;
            if (!s->present) { missing++; continue; }
            if (samples == 0 || s->rssi < min) min = s->rssi;
            if (samples == 0 || s->rssi > max) max = s->rssi;
            sum += s->rssi;
            samples++;
        }
        if (s_rssi_count > 0) {
            const rssi_sample_t *last =
                &s_rssi_ring[(s_rssi_head + RSSI_RING - 1) % RSSI_RING];
            if (last->present) { rssi_now = last->rssi; have_now = true; }
        }
        xSemaphoreGive(s_rssi_mutex);
    }
    cJSON *p = cJSON_CreateObject();
    if (have_now) cJSON_AddNumberToObject(p, "rssi_now", rssi_now);
    else cJSON_AddNullToObject(p, "rssi_now");
    cJSON_AddNumberToObject(p, "channel", channel);
    cJSON_AddNumberToObject(p, "window_min", (double)window_min);
    cJSON_AddNumberToObject(p, "samples", samples);
    cJSON_AddNumberToObject(p, "missing", missing);
    if (samples > 0) {
        cJSON_AddNumberToObject(p, "rssi_min", min);
        cJSON_AddNumberToObject(p, "rssi_avg", (double)sum / samples);
        cJSON_AddNumberToObject(p, "rssi_max", max);
    }
    cJSON_AddNumberToObject(p, "uptime_s", (double)now);
    return ok_result(p);
}

// ---- radio.ble_presence -----------------------------------------------------------

typedef struct {
    bool used;
    uint8_t addr[6];        // little-endian, as NimBLE keeps it
    uint8_t addr_type;
    char name[32];
    uint16_t company_id;    // 0xFFFF when none seen
    // Beacon parse (latest seen).
    uint8_t beacon_type;    // 0 none, 1 iBeacon, 2 Eddystone-UID, 3 Eddystone-TLM, 4 Eddystone-URL
    uint8_t beacon_uuid[16];
    uint16_t beacon_major, beacon_minor;
    int8_t beacon_measured_power;
    uint8_t beacon_namespace[10];
    uint8_t beacon_instance[6];
    uint16_t beacon_vbatt_mv;
    int32_t first_seen_s, last_seen_s;
    uint32_t count;
    int8_t rssi_last, rssi_min, rssi_max;
    int16_t rssi_ema_x16;
} presence_dev_t;

static presence_dev_t *s_presence;   // PSRAM, PRESENCE_MAX entries
static SemaphoreHandle_t s_presence_mutex;
static volatile bool s_presence_running;
static int64_t s_presence_started_s;
static uint32_t s_presence_reports, s_presence_evictions, s_presence_dropped;
static long s_presence_itvl_ms = PRESENCE_DEF_ITVL_MS;
static long s_presence_win_ms = PRESENCE_DEF_WIN_MS;
static bool s_presence_active;
static esp_timer_handle_t s_presence_watchdog;

bool radio_ext_ble_presence_running(void) { return s_presence_running; }

static void presence_parse_beacon(presence_dev_t *d, const struct ble_hs_adv_fields *f) {
    if (f->mfg_data && f->mfg_data_len >= 2) {
        d->company_id = (uint16_t)(f->mfg_data[0] | (f->mfg_data[1] << 8));
        // iBeacon: Apple company id, type 0x02, length 0x15, then UUID,
        // major, minor (big-endian) and measured power.
        if (d->company_id == 0x004C && f->mfg_data_len >= 25 &&
            f->mfg_data[2] == 0x02 && f->mfg_data[3] == 0x15) {
            d->beacon_type = 1;
            memcpy(d->beacon_uuid, &f->mfg_data[4], 16);
            d->beacon_major = (uint16_t)((f->mfg_data[20] << 8) | f->mfg_data[21]);
            d->beacon_minor = (uint16_t)((f->mfg_data[22] << 8) | f->mfg_data[23]);
            d->beacon_measured_power = (int8_t)f->mfg_data[24];
        }
    }
    // Eddystone: service data for UUID 0xFEAA, frame type in the next byte.
    if (f->svc_data_uuid16 && f->svc_data_uuid16_len >= 3 &&
        f->svc_data_uuid16[0] == 0xAA && f->svc_data_uuid16[1] == 0xFE) {
        const uint8_t *sd = f->svc_data_uuid16;
        int len = f->svc_data_uuid16_len;
        switch (sd[2] & 0xF0) {
        case 0x00:  // UID: tx power, namespace(10), instance(6)
            if (len >= 20) {
                d->beacon_type = 2;
                d->beacon_measured_power = (int8_t)sd[3];
                memcpy(d->beacon_namespace, &sd[4], 10);
                memcpy(d->beacon_instance, &sd[14], 6);
            }
            break;
        case 0x10:  // URL
            if (len >= 4) {
                d->beacon_type = 4;
                d->beacon_measured_power = (int8_t)sd[3];
            }
            break;
        case 0x20:  // TLM: version, vbatt mV (big-endian), ...
            if (len >= 6) {
                d->beacon_type = 3;
                d->beacon_vbatt_mv = (uint16_t)((sd[4] << 8) | sd[5]);
            }
            break;
        default:
            break;
        }
    }
}

// NimBLE host task. Keep it short: one table update per report.
static int presence_event(struct ble_gap_event *event, void *arg) {
    (void)arg;
    if (event->type != BLE_GAP_EVENT_DISC) return 0;
    if (!s_presence || !s_presence_mutex || !s_presence_running) return 0;
    if (xSemaphoreTake(s_presence_mutex, pdMS_TO_TICKS(10)) != pdTRUE) {
        s_presence_dropped++;
        return 0;
    }
    s_presence_reports++;
    int64_t now = uptime_s();
    presence_dev_t *d = NULL;
    for (int i = 0; i < PRESENCE_MAX; i++) {
        if (s_presence[i].used &&
            memcmp(s_presence[i].addr, event->disc.addr.val, 6) == 0) {
            d = &s_presence[i];
            break;
        }
    }
    if (!d) {
        for (int i = 0; i < PRESENCE_MAX; i++) {
            if (!s_presence[i].used) { d = &s_presence[i]; break; }
        }
        if (!d) {   // full: evict the least recently seen
            d = &s_presence[0];
            for (int i = 1; i < PRESENCE_MAX; i++)
                if (s_presence[i].last_seen_s < d->last_seen_s) d = &s_presence[i];
            s_presence_evictions++;
        }
        memset(d, 0, sizeof(*d));
        d->used = true;
        memcpy(d->addr, event->disc.addr.val, 6);
        d->addr_type = event->disc.addr.type;
        d->company_id = 0xFFFF;
        d->first_seen_s = (int32_t)now;
        d->rssi_min = d->rssi_max = event->disc.rssi;
        d->rssi_ema_x16 = (int16_t)(event->disc.rssi * 16);
    }
    d->last_seen_s = (int32_t)now;
    d->count++;
    d->rssi_last = event->disc.rssi;
    if (event->disc.rssi < d->rssi_min) d->rssi_min = event->disc.rssi;
    if (event->disc.rssi > d->rssi_max) d->rssi_max = event->disc.rssi;
    d->rssi_ema_x16 = (int16_t)(d->rssi_ema_x16 +
        ((event->disc.rssi * 16 - d->rssi_ema_x16) / 8));
    struct ble_hs_adv_fields f;
    if (ble_hs_adv_parse_fields(&f, event->disc.data, event->disc.length_data) == 0) {
        if (f.name && f.name_len) {
            size_t n = f.name_len < sizeof(d->name) - 1 ? f.name_len : sizeof(d->name) - 1;
            memcpy(d->name, f.name, n);
            d->name[n] = '\0';
        }
        presence_parse_beacon(d, &f);
    }
    xSemaphoreGive(s_presence_mutex);
    return 0;
}

static int presence_start_disc(void) {
    uint8_t own;
    int rc = ble_hs_id_infer_auto(0, &own);
    if (rc != 0) return rc;
    struct ble_gap_disc_params p = {
        .itvl = BLE_GAP_SCAN_ITVL_MS((int)s_presence_itvl_ms),
        .window = BLE_GAP_SCAN_WIN_MS((int)s_presence_win_ms),
        .filter_duplicates = 0,
        .passive = s_presence_active ? 0 : 1,
    };
    return ble_gap_disc(own, BLE_HS_FOREVER, &p, presence_event, NULL);
}

// ble.connect and friends can stop discovery under us; restart it while the
// aggregation is meant to be running.
static void presence_watchdog(void *arg) {
    (void)arg;
    if (!s_presence_running) return;
    if (ble_hs_synced() && !ble_gap_disc_active()) {
        int rc = presence_start_disc();
        // A stop may have raced the restart; do not leave discovery
        // running under a stopped aggregation.
        if (!s_presence_running) ble_gap_disc_cancel();
        ESP_LOGI(TAG, "ble_presence discovery restarted (rc=%d, reports=%lu)",
                 rc, (unsigned long)s_presence_reports);
    }
}

static const char *addr_kind(const presence_dev_t *d) {
    if (d->addr_type == 0) return "public";
    switch ((d->addr[5] >> 6) & 0x3) {
    case 0x3: return "static_random";
    case 0x1: return "rpa";
    case 0x0: return "nrpa";
    default: return "random";
    }
}

static int by_last_seen(const void *a, const void *b) {
    const presence_dev_t *da = a, *db = b;
    if (da->last_seen_s != db->last_seen_s)
        return da->last_seen_s < db->last_seen_s ? 1 : -1;
    return db->rssi_last - da->rssi_last;
}

static cJSON *presence_read(const cJSON *params) {
    long limit = 20, seen_within = -1, min_rssi = -127;
    if (get_int(params, "limit", 1, PRESENCE_MAX, &limit) < 0)
        return error_result("invalid_params", "limit must be 1-64");
    if (get_int(params, "seen_within_s", 0, 86400, &seen_within) < 0)
        return error_result("invalid_params", "seen_within_s must be 0-86400");
    if (get_int(params, "min_rssi", -127, 0, &min_rssi) < 0)
        return error_result("invalid_params", "min_rssi must be -127-0");
    presence_dev_t *copy = heap_caps_calloc(
        PRESENCE_MAX, sizeof(*copy), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!copy) return error_result("out_of_memory", "out of memory");
    int n = 0;
    if (s_presence && s_presence_mutex &&
        xSemaphoreTake(s_presence_mutex, pdMS_TO_TICKS(1000)) == pdTRUE) {
        for (int i = 0; i < PRESENCE_MAX; i++)
            if (s_presence[i].used) copy[n++] = s_presence[i];
        xSemaphoreGive(s_presence_mutex);
    }
    qsort(copy, (size_t)n, sizeof(*copy), by_last_seen);
    int64_t now = uptime_s();
    cJSON *p = cJSON_CreateObject();
    cJSON_AddBoolToObject(p, "running", s_presence_running);
    cJSON_AddNumberToObject(p, "duty_pct",
        s_presence_itvl_ms ? 100.0 * (double)s_presence_win_ms / (double)s_presence_itvl_ms : 0);
    cJSON_AddNumberToObject(p, "started_uptime_s", (double)s_presence_started_s);
    cJSON_AddNumberToObject(p, "total_reports", s_presence_reports);
    cJSON_AddNumberToObject(p, "evictions", s_presence_evictions);
    cJSON_AddNumberToObject(p, "dropped", s_presence_dropped);
    cJSON_AddNumberToObject(p, "tracked", n);
    cJSON *arr = cJSON_AddArrayToObject(p, "devices");
    int shown = 0;
    for (int i = 0; i < n && shown < limit; i++) {
        const presence_dev_t *d = &copy[i];
        int64_t ago = now - d->last_seen_s;
        if (seen_within >= 0 && ago > seen_within) continue;
        if (d->rssi_last < min_rssi) continue;
        cJSON *o = cJSON_CreateObject();
        char s[37];
        format_addr(d->addr, s);
        cJSON_AddStringToObject(o, "address", s);
        cJSON_AddStringToObject(o, "addr_kind", addr_kind(d));
        if (d->name[0]) cJSON_AddStringToObject(o, "name", d->name);
        if (d->company_id != 0xFFFF)
            cJSON_AddNumberToObject(o, "company_id", d->company_id);
        if (d->beacon_type) {
            cJSON *b = cJSON_AddObjectToObject(o, "beacon");
            if (d->beacon_type == 1) {
                cJSON_AddStringToObject(b, "type", "ibeacon");
                snprintf(s, sizeof(s),
                    "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                    d->beacon_uuid[0], d->beacon_uuid[1], d->beacon_uuid[2], d->beacon_uuid[3],
                    d->beacon_uuid[4], d->beacon_uuid[5], d->beacon_uuid[6], d->beacon_uuid[7],
                    d->beacon_uuid[8], d->beacon_uuid[9], d->beacon_uuid[10], d->beacon_uuid[11],
                    d->beacon_uuid[12], d->beacon_uuid[13], d->beacon_uuid[14], d->beacon_uuid[15]);
                cJSON_AddStringToObject(b, "uuid", s);
                cJSON_AddNumberToObject(b, "major", d->beacon_major);
                cJSON_AddNumberToObject(b, "minor", d->beacon_minor);
                cJSON_AddNumberToObject(b, "measured_power", d->beacon_measured_power);
            } else if (d->beacon_type == 2) {
                cJSON_AddStringToObject(b, "type", "eddystone_uid");
                char hex[21];
                for (int k = 0; k < 10; k++) snprintf(hex + k * 2, 3, "%02x", d->beacon_namespace[k]);
                cJSON_AddStringToObject(b, "namespace", hex);
                for (int k = 0; k < 6; k++) snprintf(hex + k * 2, 3, "%02x", d->beacon_instance[k]);
                hex[12] = '\0';
                cJSON_AddStringToObject(b, "instance", hex);
                cJSON_AddNumberToObject(b, "tx_power", d->beacon_measured_power);
            } else if (d->beacon_type == 3) {
                cJSON_AddStringToObject(b, "type", "eddystone_tlm");
                cJSON_AddNumberToObject(b, "vbatt_mv", d->beacon_vbatt_mv);
            } else {
                cJSON_AddStringToObject(b, "type", "eddystone_url");
                cJSON_AddNumberToObject(b, "tx_power", d->beacon_measured_power);
            }
        }
        cJSON_AddNumberToObject(o, "first_seen_s_ago", (double)(now - d->first_seen_s));
        cJSON_AddNumberToObject(o, "last_seen_s_ago", (double)ago);
        cJSON_AddNumberToObject(o, "count", d->count);
        cJSON_AddNumberToObject(o, "rssi_last", d->rssi_last);
        cJSON_AddNumberToObject(o, "rssi_min", d->rssi_min);
        cJSON_AddNumberToObject(o, "rssi_max", d->rssi_max);
        cJSON_AddNumberToObject(o, "rssi_ema", d->rssi_ema_x16 / 16.0);
        cJSON_AddItemToArray(arr, o);
        shown++;
    }
    heap_caps_free(copy);
    return ok_result(p);
}

static cJSON *cmd_ble_presence(const cJSON *params) {
    const char *action = get_str(params, "action");
    if (!action)
        return error_result("invalid_params", "action is required (start, stop or read)");
    if (!strcmp(action, "read")) return presence_read(params);
    if (!strcmp(action, "stop")) {
        bool was = s_presence_running;
        s_presence_running = false;
        ble_gap_disc_cancel();   // always: a watchdog restart may have raced us
        ESP_LOGI(TAG, "ble_presence stopped (reports=%lu, evictions=%lu)",
                 (unsigned long)s_presence_reports, (unsigned long)s_presence_evictions);
        cJSON *p = cJSON_CreateObject();
        cJSON_AddBoolToObject(p, "running", false);
        cJSON_AddBoolToObject(p, "was_running", was);
        return ok_result(p);
    }
    if (strcmp(action, "start") != 0)
        return error_result("invalid_params", "action must be start, stop or read");
    long itvl = PRESENCE_DEF_ITVL_MS, win = PRESENCE_DEF_WIN_MS;
    if (get_int(params, "interval_ms", 100, 10000, &itvl) < 0)
        return error_result("invalid_params", "interval_ms must be 100-10000");
    if (get_int(params, "window_ms", 10, 5000, &win) < 0)
        return error_result("invalid_params", "window_ms must be 10-5000");
    if (win > itvl || win * 2 > itvl)
        return error_result("invalid_params", "window_ms must be at most half of interval_ms (duty <= 50%)");
    int active = get_bool(params, "active");
    if (active == -2) return error_result("invalid_params", "active must be true or false");
    if (!s_presence_mutex)
        return error_result("out_of_memory", "radio extension init failed");
    if (!s_presence) {
        s_presence = heap_caps_calloc(PRESENCE_MAX, sizeof(*s_presence),
                                      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_presence) return error_result("out_of_memory", "out of memory");
    }
    if (!ble_hs_synced())
        return error_result("ble_off", "Bluetooth is off; turn it on with ble.power");
    if (s_presence_running) {
        // Restart with the new parameters.
        s_presence_running = false;
        ble_gap_disc_cancel();
    }
    s_presence_itvl_ms = itvl;
    s_presence_win_ms = win;
    s_presence_active = active != 0;
    s_presence_running = true;
    int rc = presence_start_disc();
    if (rc != 0) {
        s_presence_running = false;
        char msg[64];
        snprintf(msg, sizeof(msg), "could not start discovery (rc=%d)", rc);
        return error_result("ble_error", msg);
    }
    s_presence_started_s = uptime_s();
    if (!s_presence_watchdog) {
        const esp_timer_create_args_t args = {
            .callback = presence_watchdog, .name = "radio_presence_wd",
        };
        if (esp_timer_create(&args, &s_presence_watchdog) == ESP_OK)
            esp_timer_start_periodic(s_presence_watchdog, 5000000);
    }
    ESP_LOGI(TAG, "ble_presence started (interval=%ld ms, window=%ld ms, active=%d)",
             itvl, win, active != 0);
    cJSON *p = cJSON_CreateObject();
    cJSON_AddBoolToObject(p, "running", true);
    cJSON_AddNumberToObject(p, "duty_pct", 100.0 * (double)win / (double)itvl);
    return ok_result(p);
}

// ---- registration and dispatch ----------------------------------------------------

static const struct { const char *name; int timeout_ms; } k_cmds[] = {
    {"radio.wifi_scan", 15000},
    {"radio.rssi", 5000},
    {"radio.ble_presence", 5000},
};

bool radio_ext_handles(const char *command) {
    if (!command || strncmp(command, "radio.", 6) != 0) return false;
    for (size_t i = 0; i < sizeof(k_cmds) / sizeof(k_cmds[0]); i++)
        if (!strcmp(command, k_cmds[i].name)) return true;
    return false;
}

static cJSON *radio_ext_run(const char *command, const cJSON *params) {
    if (!strcmp(command, "radio.wifi_scan")) return cmd_wifi_scan(params);
    if (!strcmp(command, "radio.rssi")) return cmd_rssi(params);
    if (!strcmp(command, "radio.ble_presence")) return cmd_ble_presence(params);
    return error_result("unsupported", "unknown radio command");
}

static cJSON *typed(const char *type, const char *description) {
    cJSON *p = cJSON_CreateObject();
    cJSON_AddStringToObject(p, "type", type);
    cJSON_AddStringToObject(p, "description", description);
    return p;
}

static void add(cJSON *commands, const char *name, const char *description,
                cJSON *required, cJSON *optional) {
    cJSON *c = cJSON_CreateObject();
    cJSON_AddStringToObject(c, "description", description);
    cJSON_AddItemToObject(c, "required", required ? required : cJSON_CreateObject());
    cJSON_AddItemToObject(c, "optional", optional ? optional : cJSON_CreateObject());
    for (size_t i = 0; i < sizeof(k_cmds) / sizeof(k_cmds[0]); i++)
        if (!strcmp(k_cmds[i].name, name))
            cJSON_AddNumberToObject(c, "timeout_ms", k_cmds[i].timeout_ms);
    cJSON_AddItemToObject(commands, name, c);
}

void radio_ext_register(cJSON *commands) {
    cJSON *o = cJSON_CreateObject();
    cJSON_AddItemToObject(o, "limit", typed("integer", "1-25 (default 25)."));
    cJSON_AddItemToObject(o, "channel", typed("integer", "0 = all channels (default), or 1-14."));
    add(commands, "radio.wifi_scan",
        "Scan for Wi-Fi access points (2.4 GHz) while staying connected. Returns "
        "strongest first: ssid, bssid, ch, rssi, auth, ftm_responder, ftm_initiator, "
        "phy, plus a per-channel summary. Takes a few seconds.",
        NULL, o);

    o = cJSON_CreateObject();
    cJSON_AddItemToObject(o, "window_min", typed("integer", "1-60 (default 10)."));
    add(commands, "radio.rssi",
        "Signal strength of the connected access point: current RSSI and "
        "min/avg/max over the last window_min minutes (sampled every 5 s since boot).",
        NULL, o);

    cJSON *r = cJSON_CreateObject();
    o = cJSON_CreateObject();
    cJSON_AddItemToObject(r, "action", typed("string", "start, stop or read."));
    cJSON_AddItemToObject(o, "interval_ms", typed("integer",
        "start: scan interval 100-10000 (default 1000)."));
    cJSON_AddItemToObject(o, "window_ms", typed("integer",
        "start: scan window 10-5000, at most half the interval (default 100, duty 10%)."));
    cJSON_AddItemToObject(o, "active", typed("boolean",
        "start: request scan responses (default false, passive)."));
    cJSON_AddItemToObject(o, "limit", typed("integer", "read: 1-64 (default 20)."));
    cJSON_AddItemToObject(o, "seen_within_s", typed("integer",
        "read: only devices seen within this many seconds."));
    cJSON_AddItemToObject(o, "min_rssi", typed("integer",
        "read: only devices whose last RSSI is at least this."));
    add(commands, "radio.ble_presence",
        "Continuous low-duty BLE presence aggregation. start/stop the background "
        "scan; read returns tracked devices (most recently seen first) with "
        "first/last seen ages, observation count, RSSI last/min/max/EMA, address "
        "kind (public/static_random/rpa/nrpa) and parsed iBeacon/Eddystone data. "
        "While it runs, ble.scan refuses with busy.",
        r, o);
}

typedef struct {
    char command[24];
    char request_id[64];
    uint64_t session_generation;
    cJSON *params;
} job_t;

static QueueHandle_t s_jobs;

static void worker(void *arg) {
    (void)arg;
    job_t *job;
    for (;;) {
        if (xQueueReceive(s_jobs, &job, portMAX_DELAY) != pdTRUE) continue;
        cJSON *result = radio_ext_run(job->command, job->params);
        noise_ctrl_send_command_result(job->session_generation, job->request_id, result);
        cJSON_Delete(job->params);
        free(job);
    }
}

cJSON *radio_ext_handle(const char *command, const cJSON *params,
                        const char *request_id, uint64_t session_generation) {
    if (!radio_ext_handles(command))
        return error_result("unsupported", "unknown radio command");
    if (!request_id || strlen(request_id) >= sizeof(((job_t *)0)->request_id))
        return error_result("invalid_params", "request_id is invalid");
    if (!s_jobs) {
        s_jobs = xQueueCreate(2, sizeof(job_t *));
        if (!s_jobs || xTaskCreate(worker, "radio_ext", 6144, NULL, 4, NULL) != pdPASS) {
            if (s_jobs) vQueueDelete(s_jobs);
            s_jobs = NULL;
            return error_result("out_of_memory", "failed to start the radio command task");
        }
    }
    job_t *job = calloc(1, sizeof(*job));
    if (!job) return error_result("out_of_memory", "out of memory");
    strncpy(job->command, command, sizeof(job->command) - 1);
    strncpy(job->request_id, request_id, sizeof(job->request_id) - 1);
    job->session_generation = session_generation;
    job->params = params ? cJSON_Duplicate(params, 1) : NULL;
    if ((params && !job->params) || xQueueSend(s_jobs, &job, 0) != pdTRUE) {
        cJSON_Delete(job->params);
        free(job);
        return error_result("busy", "too many radio commands queued; try again");
    }
    cJSON *async = cJSON_CreateObject();
    cJSON_AddBoolToObject(async, "_async", true);
    return async;
}

void radio_ext_init(void) {
    s_rssi_mutex = xSemaphoreCreateMutex();
    s_presence_mutex = xSemaphoreCreateMutex();
    s_rssi_ring = heap_caps_calloc(RSSI_RING, sizeof(*s_rssi_ring),
                                   MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_rssi_mutex || !s_presence_mutex || !s_rssi_ring) {
        ESP_LOGW(TAG, "init allocation failed; radio commands degraded");
        return;
    }
    const esp_timer_create_args_t args = {
        .callback = rssi_sample, .name = "radio_rssi",
    };
    esp_timer_handle_t timer;
    if (esp_timer_create(&args, &timer) == ESP_OK)
        esp_timer_start_periodic(timer, (uint64_t)RSSI_PERIOD_S * 1000000);
    ESP_LOGI(TAG, "ready (rssi sampling every %d s)", RSSI_PERIOD_S);
}

#endif  // CONFIG_PARATAP_RADIO_EXT
