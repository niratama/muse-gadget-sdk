/*
 * museStopWatch: maps the msw_font partition (MSWF v2 multi-size container)
 * for muse_font_part.h and selects the best-matching Noto Sans JP size.
 */
#include "muse_font_part.h"

#include <stdio.h>
#include <string.h>
#include "esp_partition.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#define HEADER_SIZE 16u
#define ENTRY_SIZE  16u
#define MAX_ENTRIES 8u

typedef struct {
    const uint8_t *base;
    uint32_t part_size;
    TaskHandle_t caller;
} map_job_t;

typedef struct {
    uint32_t id;
    uint32_t offset;
    uint32_t size;
    uint32_t hash;
} mswf_entry_t;

static uint32_t fnv1a(const uint8_t *p, size_t n)
{
    uint32_t h = 0x811C9DC5u;
    for (size_t i = 0; i < n; i++) {
        h = (h ^ p[i]) * 0x01000193u;
    }
    return h;
}

const lv_font_t *muse_font_cjk_jp_for(const lv_font_t *base)
{
    int lh = base ? base->line_height : 0;
    if (lh >= 27) {
        return &muse_font_cjk_noto_jp_24;
    }
    if (lh >= 21) {
        return &muse_font_cjk_noto_jp_20;
    }
    return &muse_font_cjk_noto_jp_16;
}

/* esp_partition_mmap() freezes the cache, and IDF asserts that the caller's
 * stack is in internal RAM then. LVGL's tasks may have theirs in PSRAM, so a
 * short task with an internal stack maps it (as sanotts/msw_tts.c does). */
static void map_task(void *arg)
{
    map_job_t *job = arg;
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "msw_font");
    if (!p) {
        printf("@msw.font error no msw_font partition: Japanese shows as boxes (write it over USB)\n");
    } else if (p->size < HEADER_SIZE) {
        printf("@msw.font error msw_font too small (%u B)\n", (unsigned)p->size);
    } else {
        const void *ptr = NULL;
        esp_partition_mmap_handle_t h;
        esp_err_t e = esp_partition_mmap(p, 0, p->size, ESP_PARTITION_MMAP_DATA, &ptr, &h);
        if (e != ESP_OK) {
            printf("@msw.font error mmap: %s\n", esp_err_to_name(e));
        } else {
            const uint8_t *b = ptr;
            uint32_t hdr[4];
            memcpy(hdr, b, sizeof(hdr));
            if (memcmp(b, "MSWF", 4) != 0 || hdr[1] != 2 || hdr[2] == 0 || hdr[2] > MAX_ENTRIES ||
                HEADER_SIZE + hdr[2] * ENTRY_SIZE > p->size) {
                printf("@msw.font error msw_font header invalid (ver %u, count %u; want MSWF v2):"
                       " Japanese shows as boxes (write it over USB)\n",
                       (unsigned)hdr[1], (unsigned)hdr[2]);
                esp_partition_munmap(h);
            } else {
                job->base = b;
                job->part_size = p->size;
                printf("@msw.font mapped %u B partition (%u sizes)\n",
                       (unsigned)p->size, (unsigned)hdr[2]);
            }
        }
    }
    xTaskNotifyGive(job->caller);
    vTaskDelete(NULL);
}

const uint8_t *muse_font_part_map(uint32_t id, uint32_t size, uint32_t hash)
{
    static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
    static StaticSemaphore_t lock_buf;
    static SemaphoreHandle_t lock;
    static bool mapped;
    static const uint8_t *part_base;
    static uint32_t part_size;
    static struct {
        uint32_t id;
        bool checked;
        const uint8_t *ptr;
    } cache[MAX_ENTRIES];
    static size_t cache_n;

    taskENTER_CRITICAL(&mux);
    if (!lock) {
        lock = xSemaphoreCreateMutexStatic(&lock_buf);
    }
    taskEXIT_CRITICAL(&mux);

    xSemaphoreTake(lock, portMAX_DELAY);

    for (size_t i = 0; i < cache_n; i++) {
        if (cache[i].id == id && cache[i].checked) {
            const uint8_t *r = cache[i].ptr;
            xSemaphoreGive(lock);
            return r;
        }
    }

    if (!mapped) {
        map_job_t job = { .caller = xTaskGetCurrentTaskHandle() };
        if (xTaskCreate(map_task, "msw_font_map", 3072, &job, 5, NULL) == pdPASS) {
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        } else {
            printf("@msw.font error map task\n");
        }
        part_base = job.base;
        part_size = job.part_size;
        mapped = true;
    }

    const uint8_t *found = NULL;
    if (part_base) {
        uint32_t hdr[4];
        memcpy(hdr, part_base, sizeof(hdr));
        uint32_t count = hdr[2];
        for (uint32_t i = 0; i < count; i++) {
            mswf_entry_t e;
            memcpy(&e, part_base + HEADER_SIZE + i * ENTRY_SIZE, sizeof(e));
            if (e.id != id) {
                continue;
            }
            if (e.size != size || e.hash != hash || e.offset > part_size || size > part_size - e.offset) {
                printf("@msw.font error id %u mismatch (size %u hash %08x; want %u %08x)\n",
                       (unsigned)id, (unsigned)e.size, (unsigned)e.hash, (unsigned)size, (unsigned)hash);
            } else {
                uint32_t actual = fnv1a(part_base + e.offset, size);
                if (actual != hash) {
                    printf("@msw.font error id %u corrupt (hash %08x; want %08x)\n",
                           (unsigned)id, (unsigned)actual, (unsigned)hash);
                } else {
                    found = part_base + e.offset;
                    printf("@msw.font verified %upx (%u B)\n", (unsigned)id, (unsigned)size);
                }
            }
            break;
        }
        if (!found) {
            printf("@msw.font error id %u not usable in msw_font (write it over USB)\n", (unsigned)id);
        }
    }

    if (cache_n < MAX_ENTRIES) {
        cache[cache_n].id = id;
        cache[cache_n].checked = true;
        cache[cache_n].ptr = found;
        cache_n++;
    }

    xSemaphoreGive(lock);
    return found;
}
