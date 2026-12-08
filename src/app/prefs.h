/* Preferences storage and native Mac OS 9 Preferences window for Recordilla. */
#ifndef RECORDILLA_PREFS_H
#define RECORDILLA_PREFS_H

#include <Multiverse.h>
#include <stdbool.h>

typedef struct RecPrefs {
    bool default_video;
    int video_res; /* 144, 240, 360, 480, 720 */
    bool play_fullscreen;
    bool auto_next;
    bool check_updates;
} RecPrefs;

void prefs_defaults(RecPrefs *p);
void prefs_load(RecPrefs *p);
void prefs_save(const RecPrefs *p);

void prefs_win_open(RecPrefs *prefs, void (*on_changed)(void));
void prefs_win_close(void);
bool prefs_win_is_open(void);
bool prefs_win_handle_event(const EventRecord *ev);

#endif
