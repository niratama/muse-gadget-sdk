/*
 * museStopWatch: Settings > Wake word (3-mode battery-safe policy).
 * Included by msw_settings_qr.inc so it shares muse_settings_ui.c's page/row
 * helpers and msw_jp_note with minimal diff in muse_settings_ui.c.
 */
#if CONFIG_MUSE_WAKEWORD_ENABLE

#define MSW_WAKE_CHOICES 3
static const char *const MSW_WAKE_NAMES[MSW_WAKE_CHOICES] = { "Off", "Screen on", "Screen on + USB" };
static const char *const MSW_WAKE_SHORT[MSW_WAKE_CHOICES] = { "Off", "Screen", "Screen+USB" };

static lv_obj_t *s_msw_wake, *s_home_wake;
static lv_obj_t *s_msw_wake_checks[MSW_WAKE_CHOICES];
static lv_obj_t *s_msw_wake_phrase, *s_msw_wake_desc;
static bool s_wake_from_sound;

static const char *msw_wake_short_name(int m)
{
    return (m >= 0 && m < MSW_WAKE_CHOICES) ? MSW_WAKE_SHORT[m] : "Off";
}

static const char *msw_wake_phrase_label(int model)
{
    return model == MUSE_WAKE_MODEL_NEE_GOMA ? "ねぇ、ごま" : "Hey Muse";
}

static void msw_tick_wake(void)
{
    if (s_current != s_msw_wake || !s_msw_wake) {
        return;
    }
    int cur = muse_wakeword_mode();
    for (int i = 0; i < MSW_WAKE_CHOICES; i++) {
        if (!s_msw_wake_checks[i]) {
            continue;
        }
        set_text(s_msw_wake_checks[i], i == cur ? LV_SYMBOL_OK : "");
        lv_obj_set_style_text_color(s_msw_wake_checks[i], lv_color_hex(COLOR_ACCENT), 0);
    }
    int model = muse_wakeword_model();
    if (s_msw_wake_phrase) {
        set_text(s_msw_wake_phrase, msw_wake_phrase_label(model));
    }
    if (s_msw_wake_desc) {
        set_text(s_msw_wake_desc,
                 model == MUSE_WAKE_MODEL_NEE_GOMA
                     ? "「ねぇ、ごま」と言うと、ボタンを押さずにボイスノートで話し始めます。"
                     : "「Hey Muse」と言うと、ボタンを押さずにボイスノートで話し始めます。");
    }
}

static void msw_on_wake_choice(lv_event_t *e)
{
    muse_wakeword_set_mode((int)(intptr_t)lv_event_get_user_data(e));
    msw_tick_wake();
}

static void msw_on_wake_phrase(lv_event_t *e)
{
    (void)e;
    int next = muse_wakeword_model() == MUSE_WAKE_MODEL_NEE_GOMA
                   ? MUSE_WAKE_MODEL_HEY_MUSE
                   : MUSE_WAKE_MODEL_NEE_GOMA;
    muse_wakeword_set_model(next);
    msw_tick_wake();
}

static void msw_build_wake_page(lv_obj_t *tile)
{
    lv_obj_t *list;
    s_msw_wake = page(tile, "Wake word", true, &list);
    s_msw_wake_desc = msw_jp_note(list, COLOR_DIM, "");
#if CONFIG_MUSE_WAKEWORD_MODEL_NEE_GOMA
    row(list, NULL, "Wake phrase", &s_msw_wake_phrase, msw_on_wake_phrase, NULL);
#endif
    for (int i = 0; i < MSW_WAKE_CHOICES; i++) {
        row(list, NULL, MSW_WAKE_NAMES[i], &s_msw_wake_checks[i],
            msw_on_wake_choice, (void *)(intptr_t)i);
        lv_obj_set_style_text_color(s_msw_wake_checks[i], lv_color_hex(COLOR_ACCENT), 0);
    }
    msw_jp_note(list, COLOR_DIM,
                "画面点灯中のみ: 画面がついている間だけ聞きます。\n"
                "点灯中 + USB: USB 給電中は画面が消えていても聞きます。\n"
                "電池で画面が消えている間は聞きません（節電優先）。");
    msw_tick_wake();
}

static const page_t MSW_WAKE = { &s_msw_wake, msw_build_wake_page, NULL };

static void msw_on_wake_from_home(lv_event_t *e)
{
    s_wake_from_sound = false;
    on_nav(e);
}

static void msw_on_wake_from_sound(lv_event_t *e)
{
    (void)e;
    s_wake_from_sound = true;
    if (!s_msw_wake) {
        msw_build_wake_page(s_tile);
    }
    show(s_msw_wake);
    msw_tick_wake();
}

static void msw_tick_home_wake(void)
{
    if (s_home_wake) {
        set_text(s_home_wake, T(msw_wake_short_name(muse_wakeword_mode())));
    }
}

static void msw_tick_sound_wake(void)
{
    if (s_sound_wake) {
        set_text(s_sound_wake, T(msw_wake_short_name(muse_wakeword_mode())));
    }
}

static bool msw_wake_back(void)
{
    if (s_current == s_msw_wake && s_msw_wake && s_wake_from_sound) {
        s_wake_from_sound = false;
        if (!s_sound) {
            build_sound_page(s_tile);
        }
        show(s_sound);
        tick_sound();
        return true;
    }
    return false;
}

static void msw_forget_wake(lv_obj_t *p)
{
    if (p == s_msw_wake) {
        s_msw_wake = NULL;
        s_msw_wake_phrase = NULL;
        s_msw_wake_desc = NULL;
        memset(s_msw_wake_checks, 0, sizeof(s_msw_wake_checks));
    }
    if (p == s_sound) {
        s_sound_wake = NULL;
    }
    if (p == s_home) {
        s_home_wake = NULL;
    }
}

#else

static inline void msw_tick_wake(void) {}
static inline void msw_tick_home_wake(void) {}
static inline void msw_tick_sound_wake(void) {}
static inline bool msw_wake_back(void) { return false; }
static inline void msw_forget_wake(lv_obj_t *p) { (void)p; }

#endif
