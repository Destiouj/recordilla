/* Recordilla: Standalone Native H.264 + AAC Streaming Media Player for Mac OS 9.
 *
 * Replaces QuickTime 6 and its 127.0.0.1 loopback proxy:
 *   - Direct HTTPS (TLS 1.3 via mbedTLS + Open Transport) & plain HTTP streaming
 *     into an in-memory sliding window (zero loopback, zero HDD writes).
 *   - Native MP4/M4A & DASH sidx/moof demuxer with instant full-length seeking.
 *   - Dual H.264 decoder (dynamic AVCDecLib AltiVec/G3 + built-in h264bsd fallback)
 *     and built-in fixed-point FAAD2 AAC-LC decoder -> Mac OS 9 Sound Manager.
 *   - Plays YouTube searches/URLs/playlists, direct MP4/M4A URLs, and local files. */
#include <Multiverse.h>

#include "core/core.h"
#include "media/vid_dec.h"
#include "net/net.h"
#include "net/roots.h"
#include "platform/macos9/appearance.h"
#include "platform/macos9/clock_mac.h"
#include "platform/macos9/entropy.h"
#include "platform/macos9/net_ot.h"

#include "player.h"
#include "prefs.h"
#include "updater.h"
#include "version.h"
#include "yt_innertube.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const unsigned char kEmbeddedRoots[] = {
#embed "../../assets/aura-roots.bin"
};

enum {
    kWinW = 640,
    kWinH = 540,
    kRowH = 20,
    kVisibleRows = 10,

    kMenuApple = 128,
    kMenuFile = 129,
    kMenuEdit = 130,
    kMenuOptions = 132,

    kFileOpen = 1,
    kFileFocus = 2,
    kFilePlayPause = 4,
    kFileStop = 5,
    kFilePrev = 6,
    kFileNext = 7,
    kFileFullscreen = 8,
    kFilePrefs = 10,
    kFileUpdate = 11,
    kFileQuit = 13,

    kEditCut = 1,
    kEditCopy = 2,
    kEditPaste = 3,
    kEditClear = 4,
    kEditSelectAll = 6,

    kOptAudio = 1,
    kOptVideo = 2,
    kOpt144 = 4,
    kOpt240 = 5,
    kOpt360 = 6,
    kOpt480 = 7,
    kOpt720 = 8,
    kOptFullscreen = 10,
    kOptAutoNext = 11
};

typedef struct App {
    bool running;
    bool active;

    AuMacEntropy *entropy;
    AuOtNet *ot;
    AuNet *net;
    AuRootStore *roots;
    YtClient *yt;

    WindowPtr win;
    ControlHandle root_ctl;
    ControlHandle ctl_edit;
    ControlHandle ctl_go;
    ControlHandle ctl_scroll;

    RecPrefs prefs;

    Rect list_rect;
    Rect list_body_rect;
    Rect player_rect;

    bool want_video;
    YtSearchResult results;
    int selected_idx;
    int playing_idx;
    int scroll_top;
    unsigned long last_click_tick;
    int last_click_idx;
    char pending_play_vid[16];

    char now_title[128];
    char banner_msg[160];

    RecPlayer *player;
} App;

static App g_app;

static void to_pstr(const char *s, Str255 out)
{
    if (!s) {
        out[0] = 0;
        return;
    }
    size_t n = strlen(s);
    if (n > 255)
        n = 255;
    out[0] = (unsigned char)n;
    if (n > 0)
        memcpy(out + 1, s, n);
}

static void on_oom(size_t bytes)
{
    char buf[32];
    Str255 p;
    snprintf(buf, sizeof buf, "%lu", (unsigned long)bytes);
    to_pstr(buf, p);
    ParamText(p, (ConstStringPtr) "\p", (ConstStringPtr) "\p", (ConstStringPtr) "\p");
    InitCursor();
    StopAlert(130, NULL);
    ExitToShell();
}

static void inval_window_rect(const Rect *r)
{
    if (!g_app.win || !r)
        return;
    GrafPtr saved;
    GetPort(&saved);
    SetPort((GrafPtr)g_app.win);
    InvalRect(r);
    SetPort(saved);
}

static void set_banner(const char *msg)
{
    snprintf(g_app.banner_msg, sizeof g_app.banner_msg, "%s", msg ? msg : "");
    Rect r = {250, 12, 270, kWinW - 12};
    inval_window_rect(&r);
}

static void sync_menus(void)
{
    if (!g_app.win)
        return;
    bool busy = yt_client_busy(g_app.yt) || rec_player_is_busy(g_app.player);
    bool playing = rec_player_is_playing(g_app.player);
    bool has_prev = (g_app.playing_idx > 0 && g_app.playing_idx < g_app.results.count);
    bool has_next = (g_app.playing_idx >= 0 && g_app.playing_idx + 1 < g_app.results.count);

    MenuHandle fm = GetMenuHandle(kMenuFile);
    if (fm) {
        if (playing)
            EnableItem(fm, kFilePlayPause);
        else
            DisableItem(fm, kFilePlayPause);
        if (busy)
            EnableItem(fm, kFileStop);
        else
            DisableItem(fm, kFileStop);
        if (has_prev)
            EnableItem(fm, kFilePrev);
        else
            DisableItem(fm, kFilePrev);
        if (has_next)
            EnableItem(fm, kFileNext);
        else
            DisableItem(fm, kFileNext);
        if (rec_player_is_video_active(g_app.player))
            EnableItem(fm, kFileFullscreen);
        else
            DisableItem(fm, kFileFullscreen);
    }

    MenuHandle om = GetMenuHandle(kMenuOptions);
    if (om) {
        CheckItem(om, kOptAudio, !g_app.want_video);
        CheckItem(om, kOptVideo, g_app.want_video);
        CheckItem(om, kOpt144, g_app.prefs.video_res == 144);
        CheckItem(om, kOpt240, g_app.prefs.video_res == 240);
        CheckItem(om, kOpt360, g_app.prefs.video_res == 360);
        CheckItem(om, kOpt480, g_app.prefs.video_res == 480);
        CheckItem(om, kOpt720, g_app.prefs.video_res == 720);
        CheckItem(om, kOptFullscreen, g_app.prefs.play_fullscreen);
        CheckItem(om, kOptAutoNext, g_app.prefs.auto_next);
    }
}

static void update_scrollbar(void)
{
    if (!g_app.ctl_scroll)
        return;
    int max_top = g_app.results.count - kVisibleRows;
    if (max_top < 0)
        max_top = 0;
    if (g_app.scroll_top > max_top)
        g_app.scroll_top = max_top;
    if (g_app.scroll_top < 0)
        g_app.scroll_top = 0;
    SetControlMaximum(g_app.ctl_scroll, (short)max_top);
    SetControlValue(g_app.ctl_scroll, (short)g_app.scroll_top);
}

static void start_resolve_video(const char *vid, const char *hint_title, int idx);

static void play_track_at(int idx)
{
    if (idx < 0 || idx >= g_app.results.count)
        return;
    g_app.selected_idx = idx;
    if (idx < g_app.scroll_top)
        g_app.scroll_top = idx;
    else if (idx >= g_app.scroll_top + kVisibleRows)
        g_app.scroll_top = idx - kVisibleRows + 1;
    update_scrollbar();
    inval_window_rect(&g_app.list_body_rect);
    const YtSearchItem *it = &g_app.results.items[idx];
    start_resolve_video(it->video_id, it->title, idx);
}

static void on_player_resolved(void *ctx, YtMediaInfo *info)
{
    (void)ctx;
    if (!info->ok) {
        set_banner(info->error[0] ? info->error : "Could not load video.");
        yt_media_info_free(info);
        sync_menus();
        return;
    }

    snprintf(g_app.now_title, sizeof g_app.now_title, "%s", info->title);
    const YtVideoFmt *vf = g_app.want_video ? yt_media_pick_video(info, g_app.prefs.video_res) : NULL;
    char msg[160];
    if (g_app.want_video && (vf || info->video_url)) {
        const char *lbl = (vf && vf->label[0]) ? vf->label : (info->video_label[0] ? info->video_label : "MP4");
        snprintf(msg, sizeof msg, "Playing %s - %s", lbl, info->title);
    } else {
        snprintf(msg, sizeof msg, "Playing AAC - %s", info->title);
    }
    set_banner(msg);

    rec_player_play_yt(g_app.player, info, g_app.want_video, g_app.prefs.video_res, g_app.prefs.play_fullscreen,
                       &g_app.player_rect);
    yt_media_info_free(info);
    sync_menus();
}

static void on_search_done(void *ctx, const YtSearchResult *res)
{
    (void)ctx;
    if (!res->ok) {
        g_app.results.count = 0;
        g_app.selected_idx = -1;
        g_app.playing_idx = -1;
        g_app.scroll_top = 0;
        g_app.pending_play_vid[0] = 0;
        update_scrollbar();
        inval_window_rect(&g_app.list_rect);
        set_banner(res->error[0] ? res->error : "Search failed.");
        sync_menus();
        return;
    }

    g_app.results = *res;
    g_app.selected_idx = res->count > 0 ? 0 : -1;
    g_app.playing_idx = -1;
    g_app.scroll_top = 0;
    update_scrollbar();
    inval_window_rect(&g_app.list_rect);

    if (res->is_playlist && res->count > 0) {
        int start_idx = 0;
        if (g_app.pending_play_vid[0]) {
            for (int i = 0; i < res->count; i++) {
                if (strcmp(res->items[i].video_id, g_app.pending_play_vid) == 0) {
                    start_idx = i;
                    break;
                }
            }
        }
        g_app.pending_play_vid[0] = 0;
        play_track_at(start_idx);
        return;
    }
    g_app.pending_play_vid[0] = 0;

    char msg[128];
    snprintf(msg, sizeof msg, "%d results.", res->count);
    set_banner(msg);
    sync_menus();
}

static void start_resolve_video(const char *vid, const char *hint_title, int idx)
{
    if (!g_app.yt) {
        set_banner("Network unavailable.");
        return;
    }
    rec_player_stop(g_app.player);
    g_app.playing_idx = idx;
    snprintf(g_app.now_title, sizeof g_app.now_title, "%s", (hint_title && hint_title[0]) ? hint_title : vid);
    char msg[128];
    snprintf(msg, sizeof msg, "Loading %s...", g_app.now_title);
    set_banner(msg);

    bool prefer_muxed_360 = (g_app.want_video && g_app.prefs.video_res == 360);
    if (!yt_client_resolve(g_app.yt, vid, prefer_muxed_360, on_player_resolved, NULL))
        set_banner("Could not start request.");
    sync_menus();
}

static void get_edit_text(char *out, size_t cap)
{
    if (!out || cap == 0)
        return;
    out[0] = 0;
    if (!g_app.ctl_edit)
        return;
    Size actual = 0;
    if (GetControlData(g_app.ctl_edit, kAuControlEditTextPart, kAuControlEditTextTextTag, (Size)(cap - 1), out,
                       &actual) == noErr) {
        if (actual < 0)
            actual = 0;
        if ((size_t)actual >= cap)
            actual = (Size)(cap - 1);
        out[actual] = 0;
    }
}

static void trigger_go(void)
{
    char q[512];
    get_edit_text(q, sizeof q);
    char *s = q;
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')
        s++;
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' || s[len - 1] == '\n'))
        s[--len] = 0;
    if (len == 0)
        return;

    /* 1. Direct non-YouTube HTTP/HTTPS media URL -> play natively! */
    if ((strncmp(s, "http://", 7) == 0 || strncmp(s, "https://", 8) == 0) && strstr(s, "youtube.com") == NULL &&
        strstr(s, "youtu.be") == NULL) {
        rec_player_stop(g_app.player);
        g_app.playing_idx = -1;
        snprintf(g_app.now_title, sizeof g_app.now_title, "%s", s);
        set_banner(s);
        rec_player_play_url(g_app.player, s, g_app.want_video, g_app.prefs.play_fullscreen, &g_app.player_rect);
        sync_menus();
        return;
    }

    /* 2. YouTube playlist URL / ID */
    char list_id[64] = {0};
    char vid[16] = {0};
    if (yt_extract_playlist_id(s, list_id)) {
        if (yt_extract_video_id(s, vid))
            snprintf(g_app.pending_play_vid, sizeof g_app.pending_play_vid, "%s", vid);
        else
            g_app.pending_play_vid[0] = 0;
        set_banner("Loading playlist...");
        yt_client_playlist(g_app.yt, list_id, on_search_done, NULL);
        sync_menus();
        return;
    }

    /* 3. YouTube video URL / ID */
    if (yt_extract_video_id(s, vid)) {
        start_resolve_video(vid, vid, -1);
        return;
    }

    /* 4. YouTube search query */
    set_banner("Searching YouTube...");
    yt_client_search(g_app.yt, s, on_search_done, NULL);
    sync_menus();
}

static void open_local_file(void)
{
    StandardFileReply reply;
    memset(&reply, 0, sizeof reply);
    StandardGetFile(NULL, -1, NULL, &reply);
    if (!reply.sfGood)
        return;

    char cname[64];
    size_t n = reply.sfFile.name[0];
    if (n >= sizeof cname)
        n = sizeof(cname) - 1;
    memcpy(cname, reply.sfFile.name + 1, n);
    cname[n] = 0;

    g_app.playing_idx = -1;
    snprintf(g_app.now_title, sizeof g_app.now_title, "%s", cname);
    set_banner(cname);
    rec_player_play_file(g_app.player, &reply.sfFile, g_app.prefs.play_fullscreen, &g_app.player_rect);
    sync_menus();
}

static void on_prefs_changed(void)
{
    g_app.want_video = g_app.prefs.default_video;
    sync_menus();
}

static void do_edit_cmd(short item)
{
    if (!g_app.ctl_edit)
        return;
    TEHandle te = NULL;
    Size actual = 0;
    if (GetControlData(g_app.ctl_edit, kAuControlEditTextPart, kAuControlEditTextTEHandleTag, sizeof te, (Ptr)&te,
                       &actual) != noErr ||
        !te)
        return;
    GrafPtr saved;
    GetPort(&saved);
    SetPort((GrafPtr)g_app.win);
    switch (item) {
    case kEditCut:
        TECut(te);
        ZeroScrap();
        TEToScrap();
        break;
    case kEditCopy:
        TECopy(te);
        ZeroScrap();
        TEToScrap();
        break;
    case kEditPaste:
        TEFromScrap();
        TEPaste(te);
        break;
    case kEditClear:
        TEDelete(te);
        break;
    case kEditSelectAll:
        TESetSelect(0, 32767, te);
        break;
    default:
        break;
    }
    Draw1Control(g_app.ctl_edit);
    SetPort(saved);
}

static void handle_menu(long choice)
{
    short menu_id = (short)((choice >> 16) & 0xFFFF);
    short item = (short)(choice & 0xFFFF);
    if (menu_id == 0)
        return;

    if (menu_id == kMenuApple) {
        if (item == 1) {
            Str255 pv, pd;
            to_pstr(RECORDILLA_VERSION, pv);
            to_pstr(vid_dec_has_avcdeclib()
                        ? (vid_dec_has_altivec() ? "AVCDecLib (AltiVec) + FAAD2" : "AVCDecLib (G3) + FAAD2")
                        : "Built-in h264bsd + FAAD2",
                    pd);
            ParamText(pv, pd, (ConstStringPtr) "\p", (ConstStringPtr) "\p");
            Alert(138, NULL);
        } else {
            Str255 da;
            GetMenuItemText(GetMenuHandle(kMenuApple), item, da);
            OpenDeskAcc(da);
        }
    } else if (menu_id == kMenuFile) {
        switch (item) {
        case kFileOpen:
            open_local_file();
            break;
        case kFileFocus:
            if (g_app.ctl_edit) {
                SetKeyboardFocus(g_app.win, g_app.ctl_edit, kAuControlEditTextPart);
                do_edit_cmd(kEditSelectAll);
            }
            break;
        case kFilePlayPause:
            rec_player_toggle_pause(g_app.player);
            break;
        case kFileStop:
            yt_client_cancel(g_app.yt);
            rec_player_stop(g_app.player);
            set_banner("Stopped.");
            sync_menus();
            break;
        case kFilePrev:
            if (g_app.playing_idx > 0)
                play_track_at(g_app.playing_idx - 1);
            break;
        case kFileNext:
            if (g_app.playing_idx >= 0 && g_app.playing_idx + 1 < g_app.results.count)
                play_track_at(g_app.playing_idx + 1);
            break;
        case kFileFullscreen:
            rec_player_set_fullscreen(g_app.player, !rec_player_is_fullscreen(g_app.player));
            break;
        case kFilePrefs:
            prefs_win_open(&g_app.prefs, on_prefs_changed);
            break;
        case kFileUpdate:
            updater_check_now();
            break;
        case kFileQuit:
            g_app.running = false;
            break;
        default:
            break;
        }
    } else if (menu_id == kMenuEdit) {
        do_edit_cmd(item);
    } else if (menu_id == kMenuOptions) {
        switch (item) {
        case kOptAudio:
            g_app.want_video = false;
            g_app.prefs.default_video = false;
            prefs_save(&g_app.prefs);
            break;
        case kOptVideo:
            g_app.want_video = true;
            g_app.prefs.default_video = true;
            prefs_save(&g_app.prefs);
            break;
        case kOpt144:
            g_app.prefs.video_res = 144;
            prefs_save(&g_app.prefs);
            break;
        case kOpt240:
            g_app.prefs.video_res = 240;
            prefs_save(&g_app.prefs);
            break;
        case kOpt360:
            g_app.prefs.video_res = 360;
            prefs_save(&g_app.prefs);
            break;
        case kOpt480:
            g_app.prefs.video_res = 480;
            prefs_save(&g_app.prefs);
            break;
        case kOpt720:
            g_app.prefs.video_res = 720;
            prefs_save(&g_app.prefs);
            break;
        case kOptFullscreen:
            g_app.prefs.play_fullscreen = !g_app.prefs.play_fullscreen;
            prefs_save(&g_app.prefs);
            break;
        case kOptAutoNext:
            g_app.prefs.auto_next = !g_app.prefs.auto_next;
            prefs_save(&g_app.prefs);
            break;
        default:
            break;
        }
        sync_menus();
    }
    HiliteMenu(0);
}

static void draw_results_list(void)
{
    RGBColor white = {0xFFFF, 0xFFFF, 0xFFFF};
    RGBColor alt = {0xF3F3, 0xF5F5, 0xF9F9};
    RGBColor sel = {0x3333, 0x6666, 0xCCCC};
    RGBColor border = {0x8888, 0x8888, 0x8888};
    RGBColor black = {0, 0, 0};
    RGBColor dim = {0x6666, 0x6666, 0x6666};

    RGBBackColor(&white);
    EraseRect(&g_app.list_body_rect);
    RGBForeColor(&border);
    FrameRect(&g_app.list_rect);

    TextFont(3);
    TextSize(10);
    TextFace(0);

    for (int row = 0; row < kVisibleRows; row++) {
        int idx = g_app.scroll_top + row;
        if (idx >= g_app.results.count)
            break;
        const YtSearchItem *it = &g_app.results.items[idx];
        Rect rr = {(short)(g_app.list_body_rect.top + 1 + row * kRowH), (short)(g_app.list_body_rect.left + 1),
                   (short)(g_app.list_body_rect.top + 1 + (row + 1) * kRowH), (short)(g_app.list_body_rect.right - 1)};
        bool is_sel = (idx == g_app.selected_idx);
        if (is_sel) {
            RGBForeColor(&sel);
            PaintRect(&rr);
            RGBForeColor(&white);
        } else if (row & 1) {
            RGBForeColor(&alt);
            PaintRect(&rr);
            RGBForeColor(&black);
        } else {
            RGBForeColor(&black);
        }

        char line[160];
        if (idx == g_app.playing_idx)
            snprintf(line, sizeof line, "> %s", it->title);
        else
            snprintf(line, sizeof line, "%s", it->title);

        Str255 ps;
        to_pstr(line, ps);
        while (ps[0] > 3 && StringWidth(ps) > (short)(rr.right - rr.left - 62))
            ps[0]--;
        MoveTo((short)(rr.left + 6), (short)(rr.bottom - 5));
        DrawString(ps);

        if (it->duration[0]) {
            if (!is_sel)
                RGBForeColor(&dim);
            Str255 dp;
            to_pstr(it->duration, dp);
            short dw = StringWidth(dp);
            MoveTo((short)(rr.right - dw - 6), (short)(rr.bottom - 5));
            DrawString(dp);
        }
    }
    ForeColor(blackColor);
    BackColor(whiteColor);
}

static void draw_window(void)
{
    Rect bounds;
    GetWindowPortBounds(g_app.win, &bounds);
    SetThemeWindowBackground(g_app.win, kAuThemeBrushDialogBackgroundActive, false);
    EraseRect(&bounds);
    DrawControls(g_app.win);
    draw_results_list();

    TextFont(3);
    TextSize(10);
    TextFace(0);
    ForeColor(blackColor);
    Str255 bp;
    to_pstr(g_app.banner_msg[0] ? g_app.banner_msg : "Ready.", bp);
    MoveTo(14, 264);
    DrawString(bp);

    rec_player_draw(g_app.player);
}

static pascal void scroll_action(ControlHandle ctl, SInt16 part)
{
    int delta = 0;
    if (part == inUpButton)
        delta = -1;
    else if (part == inDownButton)
        delta = 1;
    else if (part == inPageUp)
        delta = -(kVisibleRows - 1);
    else if (part == inPageDown)
        delta = kVisibleRows - 1;
    if (delta == 0)
        return;
    int max_top = g_app.results.count - kVisibleRows;
    if (max_top < 0)
        max_top = 0;
    int nt = g_app.scroll_top + delta;
    if (nt < 0)
        nt = 0;
    if (nt > max_top)
        nt = max_top;
    if (nt != g_app.scroll_top) {
        g_app.scroll_top = nt;
        SetControlValue(ctl, (short)nt);
        GrafPtr saved;
        GetPort(&saved);
        SetPort((GrafPtr)g_app.win);
        draw_results_list();
        SetPort(saved);
    }
}

static void handle_mouse_down(const EventRecord *ev)
{
    WindowPtr win = NULL;
    short part = FindWindow(ev->where, &win);
    if (part == inMenuBar) {
        sync_menus();
        handle_menu(MenuSelect(ev->where));
        return;
    }
    if (part == inSysWindow) {
        SystemClick((EventRecord *)ev, win);
        return;
    }
    if (win != g_app.win)
        return;
    if (FrontWindow() != g_app.win) {
        SelectWindow(g_app.win);
        return;
    }
    if (part == inDrag) {
        Rect lim = qd.screenBits.bounds;
        InsetRect(&lim, 4, 4);
        DragWindow(g_app.win, ev->where, &lim);
        return;
    }
    if (part == inGoAway) {
        if (TrackGoAway(g_app.win, ev->where))
            g_app.running = false;
        return;
    }
    if (part != inContent)
        return;

    if (rec_player_event(g_app.player, ev))
        return;

    GrafPtr saved;
    GetPort(&saved);
    SetPort((GrafPtr)g_app.win);
    Point pt = ev->where;
    GlobalToLocal(&pt);

    SInt16 cpart = 0;
    ControlHandle ctl = FindControlUnderMouse(pt, g_app.win, &cpart);
    if (ctl && ctl != g_app.root_ctl) {
        if (ctl == g_app.ctl_edit) {
            SetKeyboardFocus(g_app.win, g_app.ctl_edit, kAuControlEditTextPart);
            HandleControlClick(ctl, pt, ev->modifiers, NULL);
        } else if (ctl == g_app.ctl_scroll) {
            ControlActionUPP upp = NewControlActionUPP(scroll_action);
            if (cpart == inThumb) {
                HandleControlClick(ctl, pt, ev->modifiers, NULL);
                g_app.scroll_top = GetControlValue(ctl);
                inval_window_rect(&g_app.list_body_rect);
            } else {
                TrackControl(ctl, pt, upp);
            }
            DisposeControlActionUPP(upp);
        } else {
            if (HandleControlClick(ctl, pt, ev->modifiers, (ControlActionUPP)-1)) {
                if (ctl == g_app.ctl_go)
                    trigger_go();
            }
        }
        SetPort(saved);
        return;
    }

    if (PtInRect(pt, &g_app.list_body_rect) && g_app.results.count > 0) {
        int row = (pt.v - (g_app.list_body_rect.top + 1)) / kRowH;
        int idx = g_app.scroll_top + row;
        if (row >= 0 && row < kVisibleRows && idx >= 0 && idx < g_app.results.count) {
            unsigned long now = TickCount();
            bool dbl = (idx == g_app.last_click_idx && (now - g_app.last_click_tick) <= (unsigned long)GetDblTime());
            g_app.selected_idx = idx;
            g_app.last_click_idx = idx;
            g_app.last_click_tick = now;
            inval_window_rect(&g_app.list_body_rect);
            if (dbl)
                play_track_at(idx);
        }
    }
    SetPort(saved);
}

static void handle_key_down(const EventRecord *ev)
{
    unsigned char ch = (unsigned char)(ev->message & charCodeMask);
    SInt16 keycode = (SInt16)((ev->message >> 8) & 0xFF);
    if (ev->modifiers & cmdKey) {
        sync_menus();
        handle_menu(MenuKey((short)ch));
        return;
    }
    if (ch == '\r' || ch == 0x03) {
        trigger_go();
        return;
    }
    if (g_app.ctl_edit) {
        GrafPtr saved;
        GetPort(&saved);
        SetPort((GrafPtr)g_app.win);
        HandleControlKey(g_app.ctl_edit, keycode, (SInt16)ch, ev->modifiers);
        SetPort(saved);
    }
}

static bool init_window(void)
{
    Rect screen = qd.screenBits.bounds;
    short left = (short)((screen.left + screen.right - kWinW) / 2);
    short top = (short)((screen.top + screen.bottom - kWinH) / 2);
    if (top < 44)
        top = 44;
    if (left < 8)
        left = 8;
    Rect wr = {top, left, (short)(top + kWinH), (short)(left + kWinW)};

    g_app.win = NewCWindow(NULL, &wr, (ConstStr255Param) "\pRecordilla", true, documentProc, (WindowPtr)-1, true, 0);
    if (!g_app.win)
        return false;

    SetPort((GrafPtr)g_app.win);
    SetThemeWindowBackground(g_app.win, kAuThemeBrushDialogBackgroundActive, false);
    CreateRootControl(g_app.win, &g_app.root_ctl);

    Rect r_edit = {14, 14, 34, 552};
    g_app.ctl_edit = NewControl(g_app.win, &r_edit, (ConstStr255Param) "\p", true, 0, 0, 0, kAuControlEditTextProc, 0);

    Rect r_go = {13, 560, 35, kWinW - 14};
    g_app.ctl_go = NewControl(g_app.win, &r_go, (ConstStr255Param) "\pGo", true, 0, 0, 0, kAuControlPushButtonProc, 0);
    Boolean is_def = true;
    SetControlData(g_app.ctl_go, 0, kAuControlPushButtonDefaultTag, sizeof is_def, (Ptr)&is_def);

    SetRect(&g_app.list_rect, 14, 44, kWinW - 14, 44 + kVisibleRows * kRowH + 2);
    SetRect(&g_app.list_body_rect, g_app.list_rect.left, g_app.list_rect.top, (short)(g_app.list_rect.right - 16),
            g_app.list_rect.bottom);
    Rect r_sb = {g_app.list_rect.top, (short)(g_app.list_rect.right - 16), g_app.list_rect.bottom,
                 g_app.list_rect.right};
    g_app.ctl_scroll = NewControl(g_app.win, &r_sb, (ConstStr255Param) "\p", true, 0, 0, 0, scrollBarProc, 0);

    /* Taller native player area (612 x 254) for embedded video + Platinum scrub bar */
    SetRect(&g_app.player_rect, 14, 272, kWinW - 14, kWinH - 14);

    g_app.selected_idx = -1;
    g_app.playing_idx = -1;
    g_app.last_click_idx = -1;
    SetKeyboardFocus(g_app.win, g_app.ctl_edit, kAuControlEditTextPart);
    return true;
}

static void init_network(void)
{
    g_app.entropy = au_mac_entropy_new();
    long err = 0;
    g_app.ot = au_ot_net_new(g_app.entropy, &err);
    if (!g_app.ot) {
        snprintf(g_app.banner_msg, sizeof g_app.banner_msg,
                 "Open Transport unavailable (err %ld) - local files still work.", err);
        return;
    }
    g_app.net = au_net_new(au_ot_net_ops(g_app.ot));
    char rerr[128] = {0};
    g_app.roots = au_roots_load(kEmbeddedRoots, sizeof kEmbeddedRoots, rerr, sizeof rerr);
    if (g_app.roots)
        au_net_set_roots(g_app.net, g_app.roots);
    g_app.yt = yt_client_new(g_app.net);
}

int main(void)
{
    InitGraf(&qd.thePort);
    InitFonts();
    InitWindows();
    InitMenus();
    TEInit();
    InitDialogs(NULL);
    InitCursor();
    RegisterAppearanceClient();

    au_set_oom_handler(on_oom);

    Handle mbar = GetNewMBar(128);
    if (mbar) {
        SetMenuBar(mbar);
        AppendResMenu(GetMenuHandle(kMenuApple), 'DRVR');
        DrawMenuBar();
    }

    prefs_load(&g_app.prefs);
    rec_player_global_init();
    init_network();
    if (!init_window())
        return 1;

    g_app.player = rec_player_new(g_app.win, g_app.net);
    rec_player_set_rect(g_app.player, &g_app.player_rect);
    g_app.want_video = g_app.prefs.default_video;

    if (g_app.net)
        updater_init(g_app.net, &g_app.running, g_app.prefs.check_updates, set_banner);

    if (!g_app.banner_msg[0]) {
        snprintf(g_app.banner_msg, sizeof g_app.banner_msg, "Ready (%s + FAAD2, Zero QuickTime).",
                 vid_dec_has_avcdeclib() ? (vid_dec_has_altivec() ? "AVCDecLib AltiVec" : "AVCDecLib G3")
                                         : "Built-in h264bsd");
    }
    sync_menus();

    g_app.running = true;
    g_app.active = true;
    unsigned long last_ctrl_tick = 0;

    while (g_app.running) {
        bool playing = rec_player_is_playing(g_app.player);
        bool vid_active = rec_player_is_video_active(g_app.player);
        bool urgent_net = rec_player_needs_net(g_app.player) || yt_client_busy(g_app.yt) || updater_busy();
        bool hot = urgent_net || playing || (g_app.net && au_net_active(g_app.net) > 0);

        EventRecord ev;
        if (WaitNextEvent(everyEvent, &ev, (urgent_net || playing) ? 0L : (hot ? 1L : 8L), NULL)) {
            if (g_app.entropy)
                au_mac_entropy_event(g_app.entropy, &ev);
            if (!updater_handle_event(&ev) && !prefs_win_handle_event(&ev) &&
                !(rec_player_is_fullscreen(g_app.player) && rec_player_event(g_app.player, &ev))) {
                switch (ev.what) {
                case mouseDown:
                    handle_mouse_down(&ev);
                    break;
                case keyDown:
                case autoKey:
                    handle_key_down(&ev);
                    break;
                case updateEvt:
                    if ((WindowPtr)ev.message == g_app.win) {
                        BeginUpdate(g_app.win);
                        draw_window();
                        EndUpdate(g_app.win);
                    }
                    break;
                case activateEvt:
                    if ((WindowPtr)ev.message == g_app.win)
                        g_app.active = (ev.modifiers & activeFlag) != 0;
                    break;
                case osEvt:
                    if (((ev.message >> 24) & 0xFF) == 0x01)
                        g_app.active = (ev.message & 1) != 0;
                    break;
                default:
                    break;
                }
            }
        }

        if (g_app.player) {
            rec_player_idle(g_app.player);
            if (rec_player_consume_finished(g_app.player) && g_app.prefs.auto_next && g_app.playing_idx >= 0 &&
                g_app.playing_idx + 1 < g_app.results.count) {
                play_track_at(g_app.playing_idx + 1);
            }
        }

        if (g_app.entropy)
            au_mac_entropy_idle(g_app.entropy);
        if (g_app.net) {
            if (vid_active && !urgent_net)
                au_net_pump_budget(g_app.net, 1, 2);
            else if (vid_active)
                au_net_pump_budget(g_app.net, 4, 4);
            else
                au_net_pump(g_app.net);
        }
        if (g_app.ot)
            au_ot_net_idle(g_app.ot);

        if (g_app.yt)
            yt_client_idle(g_app.yt);
        updater_idle();

        unsigned long now = TickCount();
        if (g_app.win && g_app.active && !playing && !prefs_win_is_open() &&
            !rec_player_is_fullscreen(g_app.player) && (now - last_ctrl_tick) >= 15UL) {
            last_ctrl_tick = now;
            IdleControls(g_app.win);
        }
    }

    prefs_win_close();
    updater_shutdown();
    rec_player_free(g_app.player);
    yt_client_free(g_app.yt);
    if (g_app.net)
        au_net_free(g_app.net);
    if (g_app.roots)
        au_roots_free(g_app.roots);
    if (g_app.ot)
        au_ot_net_free(g_app.ot);
    if (g_app.entropy)
        au_mac_entropy_free(g_app.entropy);
    if (g_app.win)
        DisposeWindow(g_app.win);
    UnregisterAppearanceClient();
    updater_finish_relaunch();
    return 0;
}
