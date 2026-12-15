/* Recordilla: Standalone Native H.264 + AAC Media Player for PowerPC Mac OS 9.
 *
 * Replaces QuickTime 6 and its HTTP/loopback limitations:
 *   - Direct HTTPS (TLS 1.3 via Open Transport + mbedTLS) & HTTP streaming into
 *     a 2 MB RAM sliding window (zero QuickTime 6, zero 127.0.0.1 loopback,
 *     zero hard drive writes).
 *   - Native MP4/M4A & DASH demuxer with full-length instant keyframe seeking.
 *   - Dual H.264 decoder (dynamic AVCDecLib AltiVec/G3 + built-in h264bsd)
 *     and fixed-point FAAD2 AAC-LC -> Mac OS 9 Sound Manager.
 *   - System integration via Apple Events: 'aevt'/'odoc', 'GURL'/'GURL',
 *     and 'RCDL'/'PLAY' + 'RCDL'/'STOP' (for Mac9Tube and other OS 9 apps). */
#include <Multiverse.h>

#include "../../include/recordilla_ipc.h"
#include "core/core.h"
#include "media/vid_dec.h"
#include "net/net.h"
#include "net/roots.h"
#include "platform/macos9/appearance.h"
#include "platform/macos9/clock_mac.h"
#include "platform/macos9/entropy.h"
#include "platform/macos9/net_ot.h"

#include "player.h"
#include "updater.h"
#include "version.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const unsigned char kEmbeddedRoots[] = {
#embed "../../assets/aura-roots.bin"
};

enum {
    /* 640x360 video + 28px Platinum transport bar = exact 1:1 360p blit with zero scaling! */
    kWinW = 640,
    kWinH = 392,

    kMenuApple = 128,
    kMenuFile = 129,
    kMenuEdit = 130,

    kFileOpen = 1,
    kFileOpenURL = 2,
    kFilePlayPause = 4,
    kFileStop = 5,
    kFileFullscreen = 6,
    kFileUpdate = 8,
    kFileVersions = 9,
    kFileQuit = 11,

    kEditCut = 1,
    kEditCopy = 2,
    kEditPaste = 3,
    kEditClear = 4,
    kEditSelectAll = 6,

    kUrlWinW = 460,
    kUrlWinH = 104
};

typedef struct App {
    bool running;
    bool active;

    AuMacEntropy *entropy;
    AuOtNet *ot;
    AuNet *net;
    AuRootStore *roots;

    WindowPtr win;
    Rect player_rect;
    RecPlayer *player;

    /* Native "Open URL..." modal-like Platinum window */
    WindowPtr url_win;
    ControlHandle url_root;
    ControlHandle url_edit;
    ControlHandle url_ok;
    ControlHandle url_cancel;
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

static void set_win_title(const char *title)
{
    if (!g_app.win)
        return;
    char buf[192];
    if (title && title[0])
        snprintf(buf, sizeof buf, "Recordilla - %s", title);
    else
        snprintf(buf, sizeof buf, "Recordilla");
    Str255 ps;
    to_pstr(buf, ps);
    SetWTitle(g_app.win, ps);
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

static void on_updater_status(const char *msg)
{
    if (msg && msg[0])
        set_win_title(msg);
}

static void sync_menus(void)
{
    MenuHandle fm = GetMenuHandle(kMenuFile);
    if (!fm)
        return;
    bool playing = rec_player_is_playing(g_app.player);
    bool busy = rec_player_is_busy(g_app.player);
    if (playing)
        EnableItem(fm, kFilePlayPause);
    else
        DisableItem(fm, kFilePlayPause);
    if (busy)
        EnableItem(fm, kFileStop);
    else
        DisableItem(fm, kFileStop);
    if (rec_player_is_video_active(g_app.player))
        EnableItem(fm, kFileFullscreen);
    else
        DisableItem(fm, kFileFullscreen);
}

/* ---- Open URL... Platinum Window ---- */

static void url_win_close(void)
{
    if (!g_app.url_win)
        return;
    DisposeWindow(g_app.url_win);
    g_app.url_win = NULL;
    g_app.url_root = NULL;
    g_app.url_edit = NULL;
    g_app.url_ok = NULL;
    g_app.url_cancel = NULL;
}

static void url_win_submit(void)
{
    if (!g_app.url_edit)
        return;
    char buf[1024];
    Size actual = 0;
    buf[0] = 0;
    if (GetControlData(g_app.url_edit, kAuControlEditTextPart, kAuControlEditTextTextTag, (Size)(sizeof(buf) - 1), buf,
                       &actual) == noErr) {
        if (actual < 0)
            actual = 0;
        if ((size_t)actual >= sizeof(buf))
            actual = (Size)(sizeof(buf) - 1);
        buf[actual] = 0;
    }
    url_win_close();

    char *s = buf;
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')
        s++;
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n'))
        s[--n] = 0;
    if (n == 0)
        return;

    RecStreamSpec spec;
    memset(&spec, 0, sizeof spec);
    spec.primary_url = s;
    spec.title = s;
    spec.want_video = true;
    set_win_title(s);
    rec_player_play_stream(g_app.player, &spec, &g_app.player_rect);
    sync_menus();
}

static void url_win_open(void)
{
    if (g_app.url_win) {
        SelectWindow(g_app.url_win);
        return;
    }
    Rect sr = qd.screenBits.bounds;
    short left = (short)((sr.left + sr.right - kUrlWinW) / 2);
    short top = (short)((sr.top + sr.bottom - kUrlWinH) / 2);
    if (top < 44)
        top = 44;
    Rect wr = {top, left, (short)(top + kUrlWinH), (short)(left + kUrlWinW)};
    g_app.url_win =
        NewCWindow(NULL, &wr, (ConstStr255Param) "\pOpen Media URL", true, noGrowDocProc, (WindowPtr)-1, true, 0);
    if (!g_app.url_win)
        return;

    GrafPtr saved;
    GetPort(&saved);
    SetPort((GrafPtr)g_app.url_win);
    SetThemeWindowBackground(g_app.url_win, kAuThemeBrushDialogBackgroundActive, true);
    CreateRootControl(g_app.url_win, &g_app.url_root);

    Rect r_lbl = {12, 16, 28, kUrlWinW - 16};
    ControlHandle lbl = NewControl(g_app.url_win, &r_lbl, (ConstStr255Param) "\pEnter HTTP or HTTPS MP4/M4A/WebM URL:", true,
                                   0, 0, 0, kAuControlStaticTextProc, 0);
    EmbedControl(lbl, g_app.url_root);

    Rect r_ed = {32, 16, 52, kUrlWinW - 16};
    g_app.url_edit =
        NewControl(g_app.url_win, &r_ed, (ConstStr255Param) "\p", true, 0, 0, 0, kAuControlEditTextProc, 0);
    EmbedControl(g_app.url_edit, g_app.url_root);

    Rect r_can = {68, kUrlWinW - 178, 88, kUrlWinW - 98};
    g_app.url_cancel =
        NewControl(g_app.url_win, &r_can, (ConstStr255Param) "\pCancel", true, 0, 0, 0, kAuControlPushButtonProc, 0);
    EmbedControl(g_app.url_cancel, g_app.url_root);

    Rect r_ok = {68, kUrlWinW - 88, 88, kUrlWinW - 16};
    g_app.url_ok =
        NewControl(g_app.url_win, &r_ok, (ConstStr255Param) "\pPlay", true, 0, 0, 0, kAuControlPushButtonProc, 0);
    EmbedControl(g_app.url_ok, g_app.url_root);
    Boolean yes = true;
    SetControlData(g_app.url_ok, 0, kAuControlPushButtonDefaultTag, sizeof yes, (Ptr)&yes);

    SetKeyboardFocus(g_app.url_win, g_app.url_edit, kAuControlEditTextPart);
    DrawControls(g_app.url_win);
    SetPort(saved);
}

static bool url_win_handle_event(const EventRecord *ev)
{
    if (!g_app.url_win || !ev)
        return false;

    if (ev->what == updateEvt && (WindowPtr)ev->message == g_app.url_win) {
        GrafPtr saved;
        GetPort(&saved);
        SetPort((GrafPtr)g_app.url_win);
        BeginUpdate(g_app.url_win);
        Rect r;
        GetWindowPortBounds(g_app.url_win, &r);
        EraseRect(&r);
        DrawControls(g_app.url_win);
        EndUpdate(g_app.url_win);
        SetPort(saved);
        return true;
    }
    if (ev->what == activateEvt && (WindowPtr)ev->message == g_app.url_win) {
        GrafPtr saved;
        GetPort(&saved);
        SetPort((GrafPtr)g_app.url_win);
        if (g_app.url_root) {
            if (ev->modifiers & activeFlag)
                ActivateControl(g_app.url_root);
            else
                DeactivateControl(g_app.url_root);
        }
        SetPort(saved);
        return true;
    }
    if ((ev->what == keyDown || ev->what == autoKey) && FrontWindow() == g_app.url_win) {
        unsigned char ch = (unsigned char)(ev->message & charCodeMask);
        SInt16 kc = (SInt16)((ev->message >> 8) & 0xFF);
        if (ev->modifiers & cmdKey)
            return false; /* Let Cmd+V/C/X/A reach Edit menu */
        if (ch == '\r' || ch == 0x03) {
            url_win_submit();
            return true;
        }
        if (ch == 0x1B) {
            url_win_close();
            return true;
        }
        GrafPtr saved;
        GetPort(&saved);
        SetPort((GrafPtr)g_app.url_win);
        HandleControlKey(g_app.url_edit, kc, (SInt16)ch, ev->modifiers);
        SetPort(saved);
        return true;
    }
    if (ev->what == mouseDown) {
        WindowPtr hw = NULL;
        short part = FindWindow(ev->where, &hw);
        if (hw != g_app.url_win)
            return false;
        if (FrontWindow() != g_app.url_win) {
            SelectWindow(g_app.url_win);
            return true;
        }
        if (part == inDrag) {
            Rect lim = qd.screenBits.bounds;
            InsetRect(&lim, 4, 4);
            DragWindow(g_app.url_win, ev->where, &lim);
            return true;
        }
        if (part == inGoAway) {
            if (TrackGoAway(g_app.url_win, ev->where))
                url_win_close();
            return true;
        }
        if (part == inContent) {
            GrafPtr saved;
            GetPort(&saved);
            SetPort((GrafPtr)g_app.url_win);
            Point pt = ev->where;
            GlobalToLocal(&pt);
            SInt16 cp = 0;
            ControlHandle c = FindControlUnderMouse(pt, g_app.url_win, &cp);
            if (c && c != g_app.url_root) {
                if (c == g_app.url_edit) {
                    SetKeyboardFocus(g_app.url_win, g_app.url_edit, kAuControlEditTextPart);
                    HandleControlClick(c, pt, ev->modifiers, NULL);
                } else if (HandleControlClick(c, pt, ev->modifiers, (ControlActionUPP)-1)) {
                    if (c == g_app.url_ok) {
                        SetPort(saved);
                        url_win_submit();
                        return true;
                    }
                    if (c == g_app.url_cancel) {
                        SetPort(saved);
                        url_win_close();
                        return true;
                    }
                }
            }
            SetPort(saved);
            return true;
        }
    }
    return false;
}

/* ---- Apple Event System Integration Handlers ---- */

static char *ae_get_str_param(const AppleEvent *e, AEKeyword kw)
{
    DescType type;
    Size size = 0;
    if (AESizeOfParam((AppleEvent *)e, kw, &type, &size) != noErr || size <= 0 || size > 16384)
        return NULL;
    char *buf = au_alloc((size_t)size + 1);
    Size actual = 0;
    if (AEGetParamPtr((AppleEvent *)e, kw, typeChar, &type, buf, size, &actual) != noErr || actual <= 0) {
        au_free(buf);
        return NULL;
    }
    if (actual > size)
        actual = size;
    buf[actual] = 0;
    return buf;
}

static uint64_t parse_u64_str(const char *s)
{
    if (!s || !s[0])
        return 0;
    uint64_t v = 0;
    while (*s >= '0' && *s <= '9') {
        v = v * 10u + (uint64_t)(*s - '0');
        s++;
    }
    return v;
}

static pascal OSErr ae_open_app(const AppleEvent *e, AppleEvent *reply, long refcon)
{
    (void)e;
    (void)reply;
    (void)refcon;
    return noErr;
}

static pascal OSErr ae_open_docs(const AppleEvent *e, AppleEvent *reply, long refcon)
{
    (void)reply;
    (void)refcon;
    AEDescList docs;
    if (AEGetParamDesc((AppleEvent *)e, keyDirectObject, typeAEList, &docs) != noErr)
        return errAEEventNotHandled;
    long n = 0;
    if (AECountItems(&docs, &n) == noErr && n >= 1) {
        FSSpec spec;
        AEKeyword kw;
        DescType type;
        Size size;
        if (AEGetNthPtr(&docs, 1, typeFSS, &kw, &type, &spec, sizeof spec, &size) == noErr) {
            char cname[64];
            size_t nl = spec.name[0];
            if (nl >= sizeof cname)
                nl = sizeof(cname) - 1;
            memcpy(cname, spec.name + 1, nl);
            cname[nl] = 0;
            set_win_title(cname);
            rec_player_play_file(g_app.player, &spec, false, &g_app.player_rect);
            if (g_app.win)
                SelectWindow(g_app.win);
            sync_menus();
        }
    }
    AEDisposeDesc(&docs);
    return noErr;
}

static pascal OSErr ae_get_url(const AppleEvent *e, AppleEvent *reply, long refcon)
{
    (void)reply;
    (void)refcon;
    char *url = ae_get_str_param(e, keyDirectObject);
    if (!url)
        return errAEEventNotHandled;
    char *s = url;
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')
        s++;
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n'))
        s[--n] = 0;
    if (n > 0) {
        RecStreamSpec spec;
        memset(&spec, 0, sizeof spec);
        spec.primary_url = s;
        spec.title = s;
        spec.want_video = true;
        set_win_title(s);
        rec_player_play_stream(g_app.player, &spec, &g_app.player_rect);
        if (g_app.win)
            SelectWindow(g_app.win);
        sync_menus();
    }
    au_free(url);
    return noErr;
}

static pascal OSErr ae_rcdl_play(const AppleEvent *e, AppleEvent *reply, long refcon)
{
    (void)reply;
    (void)refcon;
    char *url = ae_get_str_param(e, keyDirectObject);
    if (!url || !url[0]) {
        au_free(url);
        return errAEEventNotHandled;
    }
    char *aurl = ae_get_str_param(e, kRecKeyAudioURL);
    char *ua = ae_get_str_param(e, kRecKeyUserAgent);
    char *title = ae_get_str_param(e, kRecKeyTitle);
    char *vlen_s = ae_get_str_param(e, kRecKeyVideoLen);
    char *alen_s = ae_get_str_param(e, kRecKeyAudioLen);
    char *flags = ae_get_str_param(e, kRecKeyFlags);

    RecStreamSpec spec;
    memset(&spec, 0, sizeof spec);
    spec.primary_url = url;
    spec.audio_url = aurl;
    spec.user_agent = ua;
    spec.title = (title && title[0]) ? title : url;
    spec.primary_len = parse_u64_str(vlen_s);
    spec.audio_len = parse_u64_str(alen_s);
    spec.want_video = !(flags && strchr(flags, 'a') != NULL);
    spec.fullscreen = (flags && strchr(flags, 'f') != NULL);

    set_win_title(spec.title);
    rec_player_play_stream(g_app.player, &spec, &g_app.player_rect);
    if (g_app.win && !spec.fullscreen)
        SelectWindow(g_app.win);
    sync_menus();

    au_free(url);
    au_free(aurl);
    au_free(ua);
    au_free(title);
    au_free(vlen_s);
    au_free(alen_s);
    au_free(flags);
    return noErr;
}

static pascal OSErr ae_rcdl_stop(const AppleEvent *e, AppleEvent *reply, long refcon)
{
    (void)e;
    (void)reply;
    (void)refcon;
    rec_player_stop(g_app.player);
    set_win_title(NULL);
    sync_menus();
    return noErr;
}

static pascal OSErr ae_quit(const AppleEvent *e, AppleEvent *reply, long refcon)
{
    (void)e;
    (void)reply;
    (void)refcon;
    g_app.running = false;
    return noErr;
}

/* ---- Menus & Actions ---- */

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

    set_win_title(cname);
    rec_player_play_file(g_app.player, &reply.sfFile, false, &g_app.player_rect);
    sync_menus();
}

static void do_edit_cmd(short item)
{
    if (!g_app.url_win || !g_app.url_edit)
        return;
    TEHandle te = NULL;
    Size actual = 0;
    if (GetControlData(g_app.url_edit, kAuControlEditTextPart, kAuControlEditTextTEHandleTag, sizeof te, (Ptr)&te,
                       &actual) != noErr ||
        !te)
        return;
    GrafPtr saved;
    GetPort(&saved);
    SetPort((GrafPtr)g_app.url_win);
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
    Draw1Control(g_app.url_edit);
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
        case kFileOpenURL:
            url_win_open();
            break;
        case kFilePlayPause:
            rec_player_toggle_pause(g_app.player);
            break;
        case kFileStop:
            rec_player_stop(g_app.player);
            set_win_title(NULL);
            sync_menus();
            break;
        case kFileFullscreen:
            rec_player_set_fullscreen(g_app.player, !rec_player_is_fullscreen(g_app.player));
            break;
        case kFileUpdate:
            updater_check_now();
            break;
        case kFileVersions:
            updater_open_versions();
            break;
        case kFileQuit:
            g_app.running = false;
            break;
        default:
            break;
        }
    } else if (menu_id == kMenuEdit) {
        do_edit_cmd(item);
    }
    HiliteMenu(0);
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
    if (part == inContent)
        (void)rec_player_event(g_app.player, ev);
}

static void handle_key_down(const EventRecord *ev)
{
    unsigned char ch = (unsigned char)(ev->message & charCodeMask);
    if (ev->modifiers & cmdKey) {
        sync_menus();
        handle_menu(MenuKey((short)ch));
        return;
    }
    if (ch == ' ') {
        rec_player_toggle_pause(g_app.player);
    } else if (ch == 0x1C) {
        uint32_t cur = rec_player_position_ms(g_app.player);
        rec_player_seek_ms(g_app.player, cur > 10000u ? cur - 10000u : 0);
    } else if (ch == 0x1D) {
        rec_player_seek_ms(g_app.player, rec_player_position_ms(g_app.player) + 10000u);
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

    g_app.win = NewCWindow(NULL, &wr, (ConstStr255Param) "\pRecordilla", true, noGrowDocProc, (WindowPtr)-1, true, 0);
    if (!g_app.win)
        return false;

    SetPort((GrafPtr)g_app.win);
    SetRect(&g_app.player_rect, 0, 0, kWinW, kWinH);
    return true;
}

static void init_network(void)
{
    g_app.entropy = au_mac_entropy_new();
    long err = 0;
    g_app.ot = au_ot_net_new(g_app.entropy, &err);
    if (!g_app.ot)
        return;
    g_app.net = au_net_new(au_ot_net_ops(g_app.ot));
    char rerr[128] = {0};
    g_app.roots = au_roots_load(kEmbeddedRoots, sizeof kEmbeddedRoots, rerr, sizeof rerr);
    if (g_app.roots)
        au_net_set_roots(g_app.net, g_app.roots);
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

    /* Register Classic Mac OS 9 Apple Events for system & Mac9Tube integration */
    AEInstallEventHandler(kCoreEventClass, kAEOpenApplication, NewAEEventHandlerUPP(ae_open_app), 0, false);
    AEInstallEventHandler(kCoreEventClass, kAEOpenDocuments, NewAEEventHandlerUPP(ae_open_docs), 0, false);
    AEInstallEventHandler(kCoreEventClass, kAEQuitApplication, NewAEEventHandlerUPP(ae_quit), 0, false);
    AEInstallEventHandler('GURL', 'GURL', NewAEEventHandlerUPP(ae_get_url), 0, false);
    AEInstallEventHandler(kRecordillaAEClass, kRecordillaAEPlay, NewAEEventHandlerUPP(ae_rcdl_play), 0, false);
    AEInstallEventHandler(kRecordillaAEClass, kRecordillaAEStop, NewAEEventHandlerUPP(ae_rcdl_stop), 0, false);

    Handle mbar = GetNewMBar(128);
    if (mbar) {
        SetMenuBar(mbar);
        AppendResMenu(GetMenuHandle(kMenuApple), 'DRVR');
        DrawMenuBar();
    }

    rec_player_global_init();
    init_network();
    if (!init_window())
        return 1;

    g_app.player = rec_player_new(g_app.win, g_app.net);
    rec_player_set_rect(g_app.player, &g_app.player_rect);

    if (g_app.net)
        updater_init(g_app.net, &g_app.running, true, on_updater_status);

    sync_menus();
    g_app.running = true;
    g_app.active = true;

    while (g_app.running) {
        bool playing = rec_player_is_playing(g_app.player);
        bool vid_active = rec_player_is_video_active(g_app.player);
        bool urgent_net = rec_player_needs_net(g_app.player) || updater_busy();
        bool hot = urgent_net || playing || (g_app.net && au_net_active(g_app.net) > 0);

        EventRecord ev;
        if (WaitNextEvent(everyEvent, &ev, (urgent_net || playing) ? 0L : (hot ? 1L : 8L), NULL)) {
            if (g_app.entropy)
                au_mac_entropy_event(g_app.entropy, &ev);
            if (ev.what == kHighLevelEvent) {
                AEProcessAppleEvent(&ev);
            } else if (!updater_handle_event(&ev) && !url_win_handle_event(&ev) &&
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
                        rec_player_draw(g_app.player);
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
            if (rec_player_consume_finished(g_app.player))
                sync_menus();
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

        updater_idle();
    }

    url_win_close();
    updater_shutdown();
    rec_player_free(g_app.player);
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
