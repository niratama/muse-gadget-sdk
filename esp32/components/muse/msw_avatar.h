/*
 * museStopWatch: built-in + local custom pixel-art avatar switcher.
 *
 * The default Pixel Muse (esp32/avatar/muse_pixel.c) is always index 0 ("muse").
 * Any local custom avatars placed in esp32/components/muse/avatar/ (gitignored)
 * are discovered at build time and registered right after it.
 *
 * Selection is persisted in NVS ("msw" / "avatar") by avatar id.
 */
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Number of compiled-in avatars (always >= 1; index 0 is official "muse"). */
int msw_avatar_count(void);

/* Stable ASCII identifier of avatar i (e.g. "muse", "goma"), or NULL. */
const char *msw_avatar_id(int i);

/* Human-readable display name of avatar i (UTF-8, e.g. "Muse", "ごま"), or NULL. */
const char *msw_avatar_name(int i);

/* Index of the currently selected avatar (0 .. count - 1). */
int msw_avatar_current(void);

/* Finds an avatar by id or display name (ASCII case-insensitive), or -1. */
int msw_avatar_find(const char *id_or_name);

/* Selects avatar i and persists the choice in NVS. Applies on the next frame. */
bool msw_avatar_select(int i);

/* Convenience wrapper around msw_avatar_find + msw_avatar_select. */
bool msw_avatar_select_id(const char *id_or_name);

/* Serial/bench console hook ("avatar", "avatar=<id>"). Returns true if handled. */
bool msw_avatar_console(const char *line);

#ifdef __cplusplus
}
#endif
