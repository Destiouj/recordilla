/* Recordilla native Mac OS 9 A/V player engine (Zero QuickTime 6, Zero Loopback).
 *
 * Drives StreamBuf -> Mp4Demux -> AudDec/AudMac (master clock) + VidDec/VidBlit
 * directly to a native QuickDraw GWorld with full-length instant seeking and
 * interactive Platinum transport/scrub controls. */
#ifndef RECORDILLA_PLAYER_H
#define RECORDILLA_PLAYER_H

#include <Multiverse.h>

#include "net/net.h"
#include "yt_innertube.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct RecPlayer RecPlayer;

void rec_player_global_init(void);
RecPlayer *rec_player_new(WindowPtr win, AuNet *net);
void rec_player_free(RecPlayer *p);

/* Starts playback of a resolved YouTube item (audio-only, muxed 360p, or 2-track DASH). */
bool rec_player_play_yt(RecPlayer *p, const YtMediaInfo *info, bool want_video, int target_res, bool fullscreen,
                        const Rect *player_rect);

/* Starts playback of a direct HTTP/HTTPS .mp4/.m4a URL. */
bool rec_player_play_url(RecPlayer *p, const char *url, bool want_video, bool fullscreen, const Rect *player_rect);

/* Starts playback of a local Mac OS 9 .mp4/.m4a/.mov file. */
bool rec_player_play_file(RecPlayer *p, const FSSpec *spec, bool fullscreen, const Rect *player_rect);

void rec_player_stop(RecPlayer *p);
void rec_player_toggle_pause(RecPlayer *p);
void rec_player_seek_ms(RecPlayer *p, uint32_t target_ms);
void rec_player_set_volume(RecPlayer *p, uint16_t vol_0_256);
uint16_t rec_player_volume(const RecPlayer *p);

void rec_player_set_fullscreen(RecPlayer *p, bool on);
bool rec_player_is_fullscreen(const RecPlayer *p);
void rec_player_set_rect(RecPlayer *p, const Rect *player_rect);

void rec_player_idle(RecPlayer *p);
void rec_player_draw(RecPlayer *p);
bool rec_player_event(RecPlayer *p, const EventRecord *ev);

bool rec_player_is_busy(const RecPlayer *p);
bool rec_player_is_playing(const RecPlayer *p);
bool rec_player_is_video_active(const RecPlayer *p);
bool rec_player_needs_net(const RecPlayer *p);
bool rec_player_consume_finished(RecPlayer *p);
const char *rec_player_status(const RecPlayer *p);
uint32_t rec_player_position_ms(RecPlayer *p);
uint32_t rec_player_duration_ms(const RecPlayer *p);

#endif
