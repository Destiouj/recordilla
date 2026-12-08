/* Recordilla Mac OS 9 System Integration / Apple Event IPC Protocol.
 *
 * Any Mac OS 9 application (Mac9Tube, Aura, MacSurf, AppleScript, etc.) can
 * send media streams or local files directly to Recordilla ('RCDL') with zero
 * QuickTime 6 and zero 127.0.0.1 loopback proxy.
 *
 * Supported Apple Events:
 *   1. 'aevt' / 'odoc'  - Standard Mac OS Open Documents (FSSpec list)
 *   2. 'GURL' / 'GURL'  - Standard Mac OS Open URL (keyDirectObject = URL text)
 *   3. 'RCDL' / 'PLAY'  - Rich stream playback request:
 *        '----' (keyDirectObject, typeChar): Primary URL (muxed MP4, video, or audio)
 *        'AURL' (optional, typeChar):        Secondary audio URL (2-track DASH)
 *        'USAG' (optional, typeChar):        Custom HTTP User-Agent header
 *        'TITL' (optional, typeChar):        Window title
 *        'VLEN' (optional, typeChar):        Primary stream total byte length (decimal)
 *        'ALEN' (optional, typeChar):        Secondary audio total byte length (decimal)
 *        'FLAG' (optional, typeChar):        Flags string ('f'=fullscreen, 'a'=audio-only)
 *   4. 'RCDL' / 'STOP'  - Stop current playback cleanly. */
#ifndef RECORDILLA_IPC_H
#define RECORDILLA_IPC_H

#define kRecordillaCreator  'RCDL'
#define kRecordillaAEClass  'RCDL'
#define kRecordillaAEPlay   'PLAY'
#define kRecordillaAEStop   'STOP'

#define kRecKeyAudioURL     'AURL'
#define kRecKeyUserAgent    'USAG'
#define kRecKeyTitle        'TITL'
#define kRecKeyVideoLen     'VLEN'
#define kRecKeyAudioLen     'ALEN'
#define kRecKeyFlags        'FLAG'

#endif
