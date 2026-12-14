/*
 * museStopWatch: side chats. A side chat is a conversation of its own on
 * Muse, apart from the main chat: the device makes a UUID and sends it as
 * session_id with each message (muse_chat_session.cpp); Muse makes the
 * conversation on its first message. The device keeps the list (up to
 * MSW_SIDE_MAX, in NVS) and which one is in use, and can refresh the list
 * by asking Muse to return [{name, id}, ...] as JSON over a silent text turn.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MSW_SIDE_MAX 32
#define MSW_SIDE_ID_LEN 36
#define MSW_SIDE_NAME_MAX 47

typedef struct {
    char id[MSW_SIDE_ID_LEN + 1];       /* lowercase UUID */
    char name[MSW_SIDE_NAME_MAX + 1];   /* UTF-8 display name */
} msw_side_t;

typedef enum {
    MSW_SIDE_SYNC_IDLE = 0,
    MSW_SIDE_SYNC_BUSY,
    MSW_SIDE_SYNC_OK,
    MSW_SIDE_SYNC_ERROR,
} msw_side_sync_state_t;

typedef struct {
    msw_side_sync_state_t state;
    uint32_t seq;         /* increments on every state/message change */
    int count;            /* entries imported on OK */
    char message[96];     /* Japanese status/result text */
} msw_side_sync_t;

/* Loads the list and points the chat at the one in use. Call once at boot. */
void msw_side_init(void);

int msw_side_count(void);
bool msw_side_get(int i, msw_side_t *out);
/* The side chat in use, or -1 for the main chat. */
int msw_side_current(void);
/* The index of the side chat with this ID, or -1. */
int msw_side_find(const char *id);
/* i = -1 goes back to the main chat. */
bool msw_side_select(int i);
#define MSW_SIDE_FULL (-1)
#define MSW_SIDE_BAD_ID (-2)
#define MSW_SIDE_NOT_SAVED (-3)   /* msw_side_put only: NVS refused */
/* Adds a side chat and switches to it. id is one Muse already has, any case;
 * NULL or "" makes a new one, whose conversation starts with the next message.
 * An ID already listed is just chosen. Returns its index, MSW_SIDE_FULL or MSW_SIDE_BAD_ID. */
int msw_side_add(const char *id);
/* For Muse's side.add: adds the side chat with this ID if it isn't listed,
 * without switching to it. name (may be NULL or "") renames it, cut to
 * MSW_SIDE_NAME_MAX bytes on a UTF-8 boundary. *added tells whether it was
 * new. Returns its index, MSW_SIDE_FULL or MSW_SIDE_BAD_ID. */
int msw_side_put(const char *id, const char *name, bool *added);
/* Forgets the ID here (the conversation stays on Muse). Deleting the one in
 * use goes back to the main chat. */
bool msw_side_delete(int i);

/* Asks Muse for the side-chat list as JSON over a silent text turn and
 * replaces the stored list with the parsed result. False if already busy or
 * Muse is not configured/connected. */
bool msw_side_sync_start(void);
/* Current sync state and message. */
void msw_side_sync_status(msw_side_sync_t *out);
/* Serial/bench console hook ("side", "side.sync"). Returns true if handled. */
bool msw_side_console(const char *line);

/* muse_chat_session.cpp: "" for the main chat. */
bool muse_hatch_set_session_id(const char *id);

#ifdef __cplusplus
}
#endif
