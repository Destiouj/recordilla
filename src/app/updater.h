/* In-app GitHub HTTPS Releases updater for Recordilla (Mac OS 9). */
#ifndef RECORDILLA_UPDATER_H
#define RECORDILLA_UPDATER_H

#include "net/net.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RECORDILLA_GITHUB_REPO "Destiouj/recordilla"

typedef struct UpRelease {
    bool ok;
    char version[32];
    char url[512];
    uint32_t size;
    char notes[256];
} UpRelease;

int updater_compare_ver(const char *a, const char *b);
bool updater_parse_github_release(const char *json, size_t len, UpRelease *out);
int updater_parse_github_releases(const char *json, size_t len, UpRelease *out, int max_out);
bool updater_parse_redirect_tag(const char *final_url, UpRelease *out);

#ifdef RECORDILLA_MACOS9
#include <Multiverse.h>

void updater_init(AuNet *net, bool *running_flag, bool auto_check, void (*status_cb)(const char *msg));
void updater_shutdown(void);
void updater_check_now(void);
void updater_open_versions(void);
void updater_idle(void);
bool updater_busy(void);
bool updater_handle_event(EventRecord *ev);
void updater_finish_relaunch(void);
#endif

#endif
