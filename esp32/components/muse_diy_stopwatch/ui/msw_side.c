/*
 * museStopWatch: side chats (msw_side.h). Called from the LVGL task, the Web
 * server, and the Hatch session task; NVS namespace "msw", keys side_list
 * (blob), side_cur, side_seq.
 */
#include "msw_side.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"

#include "muse_chat.h"

static const char *TAG = "msw_side";

#define NS "msw"
#define SYNC_BUF_MAX (16 * 1024)

/* Legacy v1 entry layout (MSW_SIDE_NAME_MAX was 23, total 61 bytes; coprime
 * with sizeof(msw_side_t) == 85 so old blobs of 1..8 items are unambiguous). */
typedef struct {
    char id[MSW_SIDE_ID_LEN + 1];
    char name[24];
} msw_side_v1_t;

static const char SYNC_PROMPT[] =
    "サイドチャットのID一覧をJSON形式 "
    "[{\"name\":\"サイドチャット名\",\"id\":\"サイドチャットID\"},...] "
    "で出力して。説明文なしでJSONだけ返して";

static SemaphoreHandle_t s_lock;
static EXT_RAM_BSS_ATTR msw_side_t s_list[MSW_SIDE_MAX];
static int s_n;
static int s_cur = -1;
static uint16_t s_seq;
static bool s_loaded;

static msw_side_sync_t s_sync;
static char *s_sync_buf;
static size_t s_sync_len;
static size_t s_sync_msg_start;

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

static void load_locked(void)
{
    if (s_loaded) {
        return;
    }
    s_loaded = true;
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    size_t len = 0;
    if (nvs_get_blob(h, "side_list", NULL, &len) == ESP_OK && len > 0) {
        if (len <= sizeof(s_list) && len % sizeof(msw_side_t) == 0) {
            if (nvs_get_blob(h, "side_list", s_list, &len) == ESP_OK) {
                s_n = (int)(len / sizeof(msw_side_t));
            }
        } else if (len <= 8 * sizeof(msw_side_v1_t) && len % sizeof(msw_side_v1_t) == 0) {
            msw_side_v1_t old[8];
            if (nvs_get_blob(h, "side_list", old, &len) == ESP_OK) {
                int n = (int)(len / sizeof(msw_side_v1_t));
                for (int i = 0; i < n; i++) {
                    old[i].id[MSW_SIDE_ID_LEN] = '\0';
                    old[i].name[sizeof(old[i].name) - 1] = '\0';
                    strlcpy(s_list[i].id, old[i].id, sizeof(s_list[i].id));
                    strlcpy(s_list[i].name, old[i].name, sizeof(s_list[i].name));
                }
                s_n = n;
                ESP_LOGI(TAG, "migrated %d legacy side chats", s_n);
            }
        }
    }
    int8_t cur = -1;
    if (nvs_get_i8(h, "side_cur", &cur) == ESP_OK && cur >= 0 && cur < s_n) {
        s_cur = cur;
    }
    nvs_get_u16(h, "side_seq", &s_seq);
    nvs_close(h);
    for (int i = 0; i < s_n; i++) {
        s_list[i].id[MSW_SIDE_ID_LEN] = '\0';
        s_list[i].name[MSW_SIDE_NAME_MAX] = '\0';
    }
}

static bool save_locked(void)
{
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) {
        return false;
    }
    esp_err_t err = s_n ? nvs_set_blob(h, "side_list", s_list, s_n * sizeof(msw_side_t)) : nvs_erase_key(h, "side_list");
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        err = ESP_OK;
    }
    if (err == ESP_OK) {
        err = nvs_set_i8(h, "side_cur", (int8_t)s_cur);
    }
    if (err == ESP_OK) {
        err = nvs_set_u16(h, "side_seq", s_seq);
    }
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "couldn't save the side chats: %s", esp_err_to_name(err));
    }
    return err == ESP_OK;
}

/* Points the chat at the one in use. */
static void apply_locked(void)
{
    muse_hatch_set_session_id(s_cur >= 0 ? s_list[s_cur].id : "");
}

void msw_side_init(void)
{
    lock();
    load_locked();
    apply_locked();
    unlock();
}

int msw_side_count(void)
{
    lock();
    load_locked();
    int n = s_n;
    unlock();
    return n;
}

bool msw_side_get(int i, msw_side_t *out)
{
    lock();
    load_locked();
    bool ok = i >= 0 && i < s_n;
    if (ok) {
        *out = s_list[i];
    }
    unlock();
    return ok;
}

int msw_side_current(void)
{
    lock();
    load_locked();
    int cur = s_cur;
    unlock();
    return cur;
}

int msw_side_find(const char *id)
{
    lock();
    load_locked();
    int found = -1;
    for (int i = 0; id && i < s_n; i++) {
        if (!strcmp(s_list[i].id, id)) {
            found = i;
            break;
        }
    }
    unlock();
    return found;
}

bool msw_side_select(int i)
{
    lock();
    load_locked();
    bool ok = i >= -1 && i < s_n;
    if (ok && i != s_cur) {
        int was = s_cur;
        s_cur = i;
        if (save_locked()) {
            apply_locked();
        } else {
            s_cur = was;   /* not saved: stay where it was, as after a restart */
            ok = false;
        }
    }
    unlock();
    return ok;
}

static void make_uuid(char out[MSW_SIDE_ID_LEN + 1])
{
    uint8_t b[16];
    esp_fill_random(b, sizeof(b));
    b[6] = (b[6] & 0x0F) | 0x40;   /* version 4 */
    b[8] = (b[8] & 0x3F) | 0x80;   /* RFC 4122 variant */
    snprintf(out, MSW_SIDE_ID_LEN + 1,
             "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
}

/* A UUID in any case, with whitespace around it, to lowercase: false if it isn't one. */
static bool clean_id(const char *in, char out[MSW_SIDE_ID_LEN + 1])
{
    while (*in == ' ' || *in == '\t' || *in == '\r' || *in == '\n') {
        in++;
    }
    size_t n = 0;
    for (; in[n] && in[n] != ' ' && in[n] != '\t' && in[n] != '\r' && in[n] != '\n'; n++) {
        if (n >= MSW_SIDE_ID_LEN) {
            return false;
        }
        char c = in[n];
        bool dash = n == 8 || n == 13 || n == 18 || n == 23;
        if (c >= 'A' && c <= 'F') {
            c = (char)(c - 'A' + 'a');
        }
        if (dash ? c != '-' : !((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
            return false;
        }
        out[n] = c;
    }
    for (const char *t = in + n; *t; t++) {
        if (*t != ' ' && *t != '\t' && *t != '\r' && *t != '\n') {
            return false;
        }
    }
    out[n] = '\0';
    return n == MSW_SIDE_ID_LEN;
}

int msw_side_add(const char *id)
{
    char want[MSW_SIDE_ID_LEN + 1] = "";
    if (id && id[0] && !clean_id(id, want)) {
        return MSW_SIDE_BAD_ID;
    }
    if (want[0]) {
        int at = msw_side_find(want);
        if (at >= 0) {
            return msw_side_select(at) ? at : MSW_SIDE_FULL;
        }
    }
    lock();
    load_locked();
    int i = MSW_SIDE_FULL;
    if (s_n < MSW_SIDE_MAX) {
        i = s_n;
        if (want[0]) {
            memcpy(s_list[i].id, want, sizeof(want));
        } else {
            make_uuid(s_list[i].id);
        }
        s_seq++;
        snprintf(s_list[i].name, sizeof(s_list[i].name), "Side %u", (unsigned)s_seq);
        int was = s_cur;
        s_n++;
        s_cur = i;
        if (save_locked()) {
            apply_locked();
        } else {
            s_n--;
            s_seq--;
            s_cur = was;
            i = MSW_SIDE_FULL;
        }
    }
    unlock();
    return i;
}

/* Copies trimmed single-line name, cut to fit on a UTF-8 character boundary. */
static void copy_name(char out[MSW_SIDE_NAME_MAX + 1], const char *name)
{
    while (*name && (unsigned char)*name <= ' ') {
        name++;
    }
    char clean[MSW_SIDE_NAME_MAX + 16];
    size_t c = 0;
    for (const unsigned char *p = (const unsigned char *)name; *p && c + 1 < sizeof(clean); p++) {
        if (*p < 0x20 || *p == 0x7F) {
            if (c > 0 && clean[c - 1] != ' ') {
                clean[c++] = ' ';
            }
        } else {
            clean[c++] = (char)*p;
        }
    }
    while (c > 0 && (unsigned char)clean[c - 1] <= ' ') {
        c--;
    }
    clean[c] = '\0';

    size_t n = c;
    if (n > MSW_SIDE_NAME_MAX) {
        n = MSW_SIDE_NAME_MAX;
        while (n > 0 && ((unsigned char)clean[n] & 0xC0) == 0x80) {
            n--;   /* clean[n] continues a character: cut before that character */
        }
    }
    memcpy(out, clean, n);
    out[n] = '\0';
}

int msw_side_put(const char *id, const char *name, bool *added)
{
    char want[MSW_SIDE_ID_LEN + 1];
    *added = false;
    if (!id || !clean_id(id, want)) {
        return MSW_SIDE_BAD_ID;
    }
    bool rename = name && name[0];
    lock();
    load_locked();
    int i = -1;
    for (int k = 0; k < s_n; k++) {
        if (!strcmp(s_list[k].id, want)) {
            i = k;
            break;
        }
    }
    if (i >= 0 && !rename) {
        unlock();
        return i;
    }
    if (i < 0 && s_n >= MSW_SIDE_MAX) {
        unlock();
        return MSW_SIDE_FULL;
    }
    msw_side_t was_entry = i >= 0 ? s_list[i] : (msw_side_t){0};
    uint16_t was_seq = s_seq;
    bool fresh = i < 0;
    if (fresh) {
        i = s_n++;
        memcpy(s_list[i].id, want, sizeof(want));
        s_seq++;
        snprintf(s_list[i].name, sizeof(s_list[i].name), "Side %u", (unsigned)s_seq);
    }
    if (rename) {
        copy_name(s_list[i].name, name);
    }
    if (save_locked()) {
        *added = fresh;
    } else if (fresh) {
        s_n--;
        s_seq = was_seq;
        i = MSW_SIDE_NOT_SAVED;
    } else {
        s_list[i] = was_entry;
        i = MSW_SIDE_NOT_SAVED;
    }
    unlock();
    return i;
}

bool msw_side_delete(int i)
{
    lock();
    load_locked();
    bool ok = i >= 0 && i < s_n;
    if (ok) {
        msw_side_t gone = s_list[i];
        int was = s_cur;
        memmove(&s_list[i], &s_list[i + 1], (s_n - i - 1) * sizeof(msw_side_t));
        s_n--;
        s_cur = s_cur == i ? -1 : s_cur > i ? s_cur - 1 : s_cur;
        if (save_locked()) {
            apply_locked();
        } else {
            memmove(&s_list[i + 1], &s_list[i], (s_n - i) * sizeof(msw_side_t));
            s_list[i] = gone;
            s_n++;
            s_cur = was;
            ok = false;
        }
    }
    unlock();
    return ok;
}

/* ---------- JSON list sync from Muse ---------- */

/* Finds the ']' balancing the '[' at text[start], respecting JSON strings, or -1. */
static int balanced_array_end(const char *text, size_t len, size_t start)
{
    int depth = 0;
    bool in_str = false;
    bool esc = false;
    for (size_t i = start; i < len; i++) {
        char c = text[i];
        if (in_str) {
            if (esc) {
                esc = false;
            } else if (c == '\\') {
                esc = true;
            } else if (c == '"') {
                in_str = false;
            }
        } else if (c == '"') {
            in_str = true;
        } else if (c == '[' || c == '{') {
            depth++;
        } else if (c == ']' || c == '}') {
            depth--;
            if (depth == 0) {
                return c == ']' ? (int)i : -1;
            }
            if (depth < 0) {
                return -1;
            }
        }
    }
    return -1;
}

/* Extracts valid {name, id} entries from a parsed cJSON array.
 * Returns number of entries (>= 0), or -1 if arr is not an array. */
static int extract_entries(const cJSON *arr, msw_side_t *out, int cap)
{
    if (!cJSON_IsArray(arr)) {
        return -1;
    }
    int n = 0;
    const cJSON *item = NULL;
    cJSON_ArrayForEach(item, arr) {
        if (!cJSON_IsObject(item)) {
            continue;
        }
        const cJSON *id_j = cJSON_GetObjectItemCaseSensitive(item, "id");
        if (!cJSON_IsString(id_j)) {
            id_j = cJSON_GetObjectItemCaseSensitive(item, "session_id");
        }
        if (!cJSON_IsString(id_j) || !id_j->valuestring) {
            continue;
        }
        char id[MSW_SIDE_ID_LEN + 1];
        if (!clean_id(id_j->valuestring, id)) {
            continue;
        }
        bool dup = false;
        for (int k = 0; k < n; k++) {
            if (!strcmp(out[k].id, id)) {
                dup = true;
                break;
            }
        }
        if (dup) {
            continue;
        }
        const cJSON *name_j = cJSON_GetObjectItemCaseSensitive(item, "name");
        if (!cJSON_IsString(name_j)) {
            name_j = cJSON_GetObjectItemCaseSensitive(item, "title");
        }
        memcpy(out[n].id, id, sizeof(id));
        out[n].name[0] = '\0';
        if (cJSON_IsString(name_j) && name_j->valuestring) {
            copy_name(out[n].name, name_j->valuestring);
        }
        if (!out[n].name[0]) {
            snprintf(out[n].name, sizeof(out[n].name), "%.8s", id);
        }
        n++;
        if (n >= cap) {
            break;
        }
    }
    return n;
}

/* Scans reply text for the first JSON array containing valid side-chat entries
 * (accepting an empty JSON array [] only if no non-empty array parses).
 * Returns entry count (>= 0) on parse success, or -1 if no valid array found. */
static int parse_sync_reply(const char *text, size_t len, msw_side_t *out, int cap)
{
    bool saw_empty = false;
    for (size_t from = 0; from < len; from++) {
        if (text[from] != '[') {
            continue;
        }
        int end = balanced_array_end(text, len, from);
        if (end <= (int)from) {
            continue;
        }
        cJSON *root = cJSON_ParseWithLength(text + from, (size_t)end - from + 1);
        if (!root) {
            continue;
        }
        int n = extract_entries(root, out, cap);
        int raw_size = cJSON_IsArray(root) ? cJSON_GetArraySize(root) : -1;
        cJSON_Delete(root);
        if (n > 0) {
            return n;
        }
        if (raw_size == 0) {
            saw_empty = true;
        }
    }
    return saw_empty ? 0 : -1;
}

static void sync_set_locked(msw_side_sync_state_t st, int count, const char *msg)
{
    s_sync.state = st;
    s_sync.count = count;
    s_sync.seq++;
    strlcpy(s_sync.message, msg ? msg : "", sizeof(s_sync.message));
}

static bool replace_list_locked(const msw_side_t *items, int n)
{
    int old_n = s_n;
    int old_cur = s_cur;
    msw_side_t *old_list = NULL;
    if (old_n > 0) {
        old_list = heap_caps_malloc(old_n * sizeof(msw_side_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!old_list) {
            old_list = malloc(old_n * sizeof(msw_side_t));
        }
        if (!old_list) {
            return false;
        }
        memcpy(old_list, s_list, old_n * sizeof(msw_side_t));
    }
    bool had_cur = old_cur >= 0 && old_cur < old_n;
    msw_side_t cur_entry = had_cur ? old_list[old_cur] : (msw_side_t){0};

    int out_n = n < MSW_SIDE_MAX ? n : MSW_SIDE_MAX;
    if (out_n > 0) {
        memcpy(s_list, items, out_n * sizeof(msw_side_t));
    }
    int new_cur = -1;
    if (had_cur) {
        for (int i = 0; i < out_n; i++) {
            if (!strcmp(s_list[i].id, cur_entry.id)) {
                new_cur = i;
                break;
            }
        }
        /* Keep the currently active local side chat if Muse hasn't listed it yet. */
        if (new_cur < 0 && out_n < MSW_SIDE_MAX) {
            s_list[out_n] = cur_entry;
            new_cur = out_n++;
        }
    }
    s_n = out_n;
    s_cur = new_cur;
    if (save_locked()) {
        free(old_list);
        apply_locked();
        return true;
    }
    if (old_n > 0) {
        memcpy(s_list, old_list, old_n * sizeof(msw_side_t));
    }
    free(old_list);
    s_n = old_n;
    s_cur = old_cur;
    return false;
}

static void sync_append_locked(const char *text)
{
    if (!s_sync_buf || !text || !text[0]) {
        return;
    }
    size_t add = strlen(text);
    size_t room = SYNC_BUF_MAX - 1 - s_sync_len;
    if (add > room) {
        add = room;
    }
    if (add > 0) {
        memcpy(s_sync_buf + s_sync_len, text, add);
        s_sync_len += add;
        s_sync_buf[s_sync_len] = '\0';
    }
}

static void on_sync_reply(const char *type, const char *text, void *arg)
{
    (void)arg;
    lock();
    if (s_sync.state != MSW_SIDE_SYNC_BUSY) {
        unlock();
        return;
    }
    if (!strcmp(type, "text")) {
        sync_append_locked(text);
        unlock();
        return;
    }
    if (!strcmp(type, "final")) {
        if (s_sync_buf && text && text[0]) {
            s_sync_len = s_sync_msg_start;
            s_sync_buf[s_sync_len] = '\0';
            sync_append_locked(text);
        }
        unlock();
        return;
    }
    if (!strcmp(type, "message_done")) {
        if (s_sync_buf) {
            if (text && text[0] && s_sync_len == s_sync_msg_start) {
                sync_append_locked(text);
            }
            sync_append_locked("\n");
            s_sync_msg_start = s_sync_len;
        }
        unlock();
        return;
    }
    if (!strcmp(type, "done")) {
        char *buf = s_sync_buf;
        size_t len = s_sync_len;
        s_sync_buf = NULL;
        s_sync_len = s_sync_msg_start = 0;
        if (!buf || len == 0) {
            sync_set_locked(MSW_SIDE_SYNC_ERROR, 0, "Muse から返答がありませんでした。");
            free(buf);
            unlock();
            return;
        }
        msw_side_t *parsed = heap_caps_calloc(MSW_SIDE_MAX, sizeof(msw_side_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!parsed) {
            parsed = calloc(MSW_SIDE_MAX, sizeof(msw_side_t));
        }
        int n = parsed ? parse_sync_reply(buf, len, parsed, MSW_SIDE_MAX) : -1;
        free(buf);
        if (n < 0) {
            free(parsed);
            sync_set_locked(MSW_SIDE_SYNC_ERROR, 0, "一覧の JSON を読み取れませんでした。");
            ESP_LOGW(TAG, "side-chat sync reply had no valid JSON array");
            unlock();
            return;
        }
        load_locked();
        bool saved = replace_list_locked(parsed, n);
        free(parsed);
        if (!saved) {
            sync_set_locked(MSW_SIDE_SYNC_ERROR, 0, "一覧を保存できませんでした。");
        } else if (n == 0) {
            sync_set_locked(MSW_SIDE_SYNC_OK, 0, "サイドチャットはありませんでした（0 件）。");
            ESP_LOGI(TAG, "side-chat sync: 0 entries");
        } else {
            char msg[96];
            snprintf(msg, sizeof(msg), "一覧を更新しました（%d 件）。", n);
            sync_set_locked(MSW_SIDE_SYNC_OK, n, msg);
            ESP_LOGI(TAG, "side-chat sync: imported %d entries", n);
        }
        unlock();
        return;
    }
    /* error */
    free(s_sync_buf);
    s_sync_buf = NULL;
    s_sync_len = s_sync_msg_start = 0;
    const char *msg = "一覧の取得に失敗しました。";
    if (text && strstr(text, "VOICE")) {
        msg = "会話中です。終わってからもう一度押してください。";
    } else if (text && strstr(text, "NOT CONNECTED")) {
        msg = "Muse に接続されていません。";
    } else if (text && (strstr(text, "CANCELLED") || strstr(text, "INTERRUPTED"))) {
        msg = "一覧の取得を中断しました。";
    }
    sync_set_locked(MSW_SIDE_SYNC_ERROR, 0, msg);
    ESP_LOGW(TAG, "side-chat sync failed: %s", text ? text : "?");
    unlock();
}

bool msw_side_sync_start(void)
{
    lock();
    load_locked();
    if (s_sync.state == MSW_SIDE_SYNC_BUSY) {
        unlock();
        return false;
    }
    char *prompt = strdup(SYNC_PROMPT);
    char *buf = heap_caps_malloc(SYNC_BUF_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) {
        buf = malloc(SYNC_BUF_MAX);
    }
    if (!prompt || !buf) {
        free(prompt);
        free(buf);
        sync_set_locked(MSW_SIDE_SYNC_ERROR, 0, "メモリ不足で取得できませんでした。");
        unlock();
        return false;
    }
    buf[0] = '\0';
    free(s_sync_buf);
    s_sync_buf = buf;
    s_sync_len = 0;
    s_sync_msg_start = 0;
    sync_set_locked(MSW_SIDE_SYNC_BUSY, 0, "Muse から一覧を取得中…");
    unlock();

    if (!muse_hatch_text_turn_to(prompt, on_sync_reply, NULL)) {
        lock();
        free(s_sync_buf);
        s_sync_buf = NULL;
        s_sync_len = s_sync_msg_start = 0;
        sync_set_locked(MSW_SIDE_SYNC_ERROR, 0, "Muse に接続されていません。");
        unlock();
        return false;
    }
    ESP_LOGI(TAG, "requested side-chat list from Muse");
    return true;
}

void msw_side_sync_status(msw_side_sync_t *out)
{
    if (!out) {
        return;
    }
    lock();
    *out = s_sync;
    unlock();
}

bool msw_side_console(const char *line)
{
    if (!strcmp(line, "side")) {
        int cur = msw_side_current();
        int n = msw_side_count();
        msw_side_sync_t st;
        msw_side_sync_status(&st);
        printf("@side {\"cur\":%d,\"count\":%d,\"max\":%d,\"sync\":%d,\"list\":[",
               cur, n, MSW_SIDE_MAX, (int)st.state);
        for (int i = 0; i < n; i++) {
            msw_side_t sc;
            if (msw_side_get(i, &sc)) {
                printf("%s{\"name\":\"%s\",\"id\":\"%s\"}", i ? "," : "", sc.name, sc.id);
            }
        }
        printf("]}\n");
        return true;
    }
    if (!strcmp(line, "side.sync")) {
        bool ok = msw_side_sync_start();
        printf("@side.sync %s\n", ok ? "started" : "refused");
        return true;
    }
    return false;
}
