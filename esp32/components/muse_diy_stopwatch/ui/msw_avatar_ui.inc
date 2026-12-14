/*
 * museStopWatch: Settings > Avatar page (msw_avatar.h).
 * Included by msw_settings_qr.inc so it shares muse_settings_ui.c's page/row
 * helpers with minimal diff in muse_settings_ui.c.
 */
#include "msw_avatar.h"

#define MSW_AVATAR_UI_MAX 16

static lv_obj_t *s_msw_avatar;
static lv_obj_t *s_home_msw_avatar;
static lv_obj_t *s_msw_avatar_vals[MSW_AVATAR_UI_MAX];
static int s_msw_avatar_shown_n;

static void msw_tick_avatar(void);

static void msw_on_avatar_pick(lv_event_t *e)
{
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (msw_avatar_select(idx)) {
        msw_tick_avatar();
    }
}

static void msw_build_avatar_page(lv_obj_t *tile)
{
    lv_obj_t *list;
    s_msw_avatar = page(tile, "Avatar", true, &list);
    int n = msw_avatar_count();
    if (n > MSW_AVATAR_UI_MAX) {
        n = MSW_AVATAR_UI_MAX;
    }
    s_msw_avatar_shown_n = n;
    for (int i = 0; i < n; i++) {
        row(list, LV_SYMBOL_IMAGE, msw_avatar_name(i), &s_msw_avatar_vals[i],
            msw_on_avatar_pick, (void *)(intptr_t)i);
    }
    msw_jp_note(list, COLOR_DIM,
                "タップするとアバターを切り替えます。再起動後も選ばれたアバターを覚えています。");
    msw_tick_avatar();
}

static const page_t MSW_AVATAR = { &s_msw_avatar, msw_build_avatar_page, NULL };

static void msw_tick_avatar(void)
{
    if (s_current != s_msw_avatar || !s_msw_avatar) {
        return;
    }
    int cur = msw_avatar_current();
    for (int i = 0; i < s_msw_avatar_shown_n; i++) {
        if (!s_msw_avatar_vals[i]) {
            continue;
        }
        bool on = i == cur;
        set_text(s_msw_avatar_vals[i], on ? LV_SYMBOL_OK : "");
        lv_obj_set_style_text_color(s_msw_avatar_vals[i], lv_color_hex(COLOR_ACCENT), 0);
    }
}

static void msw_tick_home_avatar(void)
{
    if (!s_home_msw_avatar) {
        return;
    }
    const char *name = msw_avatar_name(msw_avatar_current());
    if (name) {
        set_text(s_home_msw_avatar, name);
    }
}

static void msw_forget_avatar(lv_obj_t *p)
{
    if (p == s_msw_avatar) {
        s_msw_avatar = NULL;
        s_msw_avatar_shown_n = 0;
        memset(s_msw_avatar_vals, 0, sizeof(s_msw_avatar_vals));
    }
}
