/*
 * museStopWatch: runtime dispatcher for muse_pixel.h across the official
 * Pixel Muse and any local custom avatars (components/muse/avatar/).
 */
#include "msw_avatar.h"
#include "muse_pixel.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"

static const char *TAG = "msw_avatar";

#define MSW_AVATAR_NS  "msw"
#define MSW_AVATAR_KEY "avatar"

typedef struct {
    const char *id;
    const char *name;
    uint32_t (*accent)(muse_mode_t mode);
    uint32_t (*working_accent)(void);
    void (*render)(const muse_pose_t *pose);
    uint16_t (*cell_rgb565)(int x, int y);
    void (*set_size)(int px);
    void (*scale)(uint16_t *dst, int stride_px, int x0, int x1, int y0, int y1);
    void (*set_background)(uint32_t rgb);
} msw_avatar_ops_t;

/* Generated at CMake configure time in ${CMAKE_CURRENT_BINARY_DIR}. */
#include "msw_avatar_reg.inc"

#define AVATAR_COUNT ((int)(sizeof(MSW_AVATARS) / sizeof(MSW_AVATARS[0])))

static SemaphoreHandle_t s_lock;
static bool s_loaded;
static volatile int s_want;   /* desired index, written under s_lock */
static int s_active;          /* index in use on the LVGL render task */
static bool s_active_synced;  /* true once s_active has received s_size/s_bg */
static int s_size;
static uint32_t s_bg;
static bool s_bg_set;

static void lock(void)
{
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
}

static void unlock(void)
{
    xSemaphoreGive(s_lock);
}

static int find_locked(const char *key)
{
    if (!key || !key[0]) {
        return -1;
    }
    for (int i = 0; i < AVATAR_COUNT; i++) {
        if (strcasecmp(MSW_AVATARS[i].id, key) == 0 || strcasecmp(MSW_AVATARS[i].name, key) == 0) {
            return i;
        }
    }
    return -1;
}

static void load_locked(void)
{
    if (s_loaded) {
        return;
    }
    s_loaded = true;
    s_want = 0;

    if (AVATAR_COUNT <= 1) {
        return;
    }
    nvs_handle_t h;
    if (nvs_open(MSW_AVATAR_NS, NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    char saved[32] = { 0 };
    size_t len = sizeof(saved);
    if (nvs_get_str(h, MSW_AVATAR_KEY, saved, &len) == ESP_OK) {
        int idx = find_locked(saved);
        if (idx >= 0) {
            s_want = idx;
        }
    }
    nvs_close(h);
    s_active = s_want;
    ESP_LOGI(TAG, "loaded avatar: %s (%d/%d)", MSW_AVATARS[s_want].id, s_want + 1, AVATAR_COUNT);
}

static void ensure_loaded(void)
{
    if (!s_loaded) {
        lock();
        load_locked();
        unlock();
    }
}

static void sync_active(void)
{
    ensure_loaded();
    int want = s_want;
    if (!s_active_synced || want != s_active) {
        s_active = want;
        s_active_synced = true;
        const msw_avatar_ops_t *av = &MSW_AVATARS[s_active];
        if (s_size > 0) {
            av->set_size(s_size);
        }
        if (s_bg_set && av->set_background) {
            av->set_background(s_bg);
        }
    }
}

/* ---------- public msw_avatar API ---------- */

int msw_avatar_count(void)
{
    return AVATAR_COUNT;
}

const char *msw_avatar_id(int i)
{
    return (i >= 0 && i < AVATAR_COUNT) ? MSW_AVATARS[i].id : NULL;
}

const char *msw_avatar_name(int i)
{
    return (i >= 0 && i < AVATAR_COUNT) ? MSW_AVATARS[i].name : NULL;
}

int msw_avatar_current(void)
{
    ensure_loaded();
    return s_want;
}

int msw_avatar_find(const char *id_or_name)
{
    return find_locked(id_or_name);
}

bool msw_avatar_select(int i)
{
    if (i < 0 || i >= AVATAR_COUNT) {
        return false;
    }
    lock();
    load_locked();
    s_want = i;
    nvs_handle_t h;
    esp_err_t err = nvs_open(MSW_AVATAR_NS, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_str(h, MSW_AVATAR_KEY, MSW_AVATARS[i].id);
        if (err == ESP_OK) {
            err = nvs_commit(h);
        }
        nvs_close(h);
    }
    unlock();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "couldn't save avatar '%s': %s", MSW_AVATARS[i].id, esp_err_to_name(err));
    } else {
        ESP_LOGI(TAG, "selected avatar: %s (%s)", MSW_AVATARS[i].id, MSW_AVATARS[i].name);
    }
    return true;
}

bool msw_avatar_select_id(const char *id_or_name)
{
    int idx = msw_avatar_find(id_or_name);
    return idx >= 0 && msw_avatar_select(idx);
}

bool msw_avatar_console(const char *line)
{
    if (!strcmp(line, "avatar")) {
        int cur = msw_avatar_current();
        printf("@avatar {\"current\":\"%s\",\"name\":\"%s\",\"count\":%d,\"list\":[",
               MSW_AVATARS[cur].id, MSW_AVATARS[cur].name, AVATAR_COUNT);
        for (int i = 0; i < AVATAR_COUNT; i++) {
            printf("%s{\"id\":\"%s\",\"name\":\"%s\"}", i ? "," : "", MSW_AVATARS[i].id, MSW_AVATARS[i].name);
        }
        printf("]}\n");
        return true;
    }
    if (!strncmp(line, "avatar=", 7)) {
        const char *want = line + 7;
        if (msw_avatar_select_id(want)) {
            int cur = msw_avatar_current();
            printf("@avatar ok %s (%s)\n", MSW_AVATARS[cur].id, MSW_AVATARS[cur].name);
        } else {
            printf("@avatar error unknown '%s'\n", want);
        }
        return true;
    }
    return false;
}

/* ---------- muse_pixel.h dispatcher ---------- */

uint32_t muse_pixel_accent(muse_mode_t mode)
{
    ensure_loaded();
    int idx = s_active_synced ? s_active : s_want;
    return MSW_AVATARS[idx].accent(mode);
}

uint32_t muse_pixel_working_accent(void)
{
    ensure_loaded();
    int idx = s_active_synced ? s_active : s_want;
    return MSW_AVATARS[idx].working_accent ? MSW_AVATARS[idx].working_accent() : 0;
}

void muse_pixel_render(const muse_pose_t *pose)
{
    sync_active();
    MSW_AVATARS[s_active].render(pose);
}

uint16_t muse_pixel_cell_rgb565(int x, int y)
{
    const msw_avatar_ops_t *av = &MSW_AVATARS[s_active];
    if (av->cell_rgb565) {
        return av->cell_rgb565(x, y);
    }
    if (x < 0 || x >= MUSE_PX_W || y < 0 || y >= MUSE_PX_H || s_size < MUSE_PX_W) {
        return 0;
    }
    int sx = (x * s_size + MUSE_PX_W - 1) / MUSE_PX_W;
    int sy = (y * s_size + MUSE_PX_H - 1) / MUSE_PX_H;
    uint16_t c = 0;
    av->scale(&c, 1, sx, sx, sy, sy);
    return c;
}

void muse_pixel_set_size(int px)
{
    ensure_loaded();
    s_size = px;
    if (!s_active_synced) {
        s_active = s_want;
    }
    MSW_AVATARS[s_active].set_size(px);
}

void muse_pixel_scale(uint16_t *dst, int stride_px, int x0, int x1, int y0, int y1)
{
    MSW_AVATARS[s_active].scale(dst, stride_px, x0, x1, y0, y1);
}

void muse_pixel_set_background(uint32_t rgb)
{
    ensure_loaded();
    s_bg = rgb;
    s_bg_set = true;
    if (!s_active_synced) {
        s_active = s_want;
    }
    if (MSW_AVATARS[s_active].set_background) {
        MSW_AVATARS[s_active].set_background(rgb);
    }
}
