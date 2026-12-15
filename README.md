# Recordilla

Standalone native H.264 + AAC system media player for PowerPC Mac OS 9 — designed to replace QuickTime 6 Player and its lack of TLS 1.3 / `127.0.0.1` loopback streaming.

## Features
- **Zero QuickTime 6, Zero Loopback, Zero HDD writes:** Direct Open Transport + mbedTLS TLS 1.3 and HTTP streaming into a 2 MB RAM sliding window (`stream_buf.c`).
- **Native MP4/M4A, DASH & WebM Demuxers:** Parses `moov`, DASH `sidx` + `moof`, and EBML/WebM Clusters + Cues for live streaming and full-length instant seeking on a native Platinum scrub bar.
- **Dual Native H.264 Decoder:** Dynamically binds `AVCDecLib` from `Extensions` (G4 AltiVec + Main/High + G3 skip levels) with built-in `h264bsd` Baseline fallback.
- **Built-in Fixed-Point AAC-LC / HE-AAC & Opus:** `FAAD2` (`FIXED_POINT=1`) + `libopus 1.5.2` (fixed-point) straight into Mac OS 9 Sound Manager (`SndNewChannel` / 4-buffer `bufferCmd` + `callBackCmd`) as master A/V sync clock.
- **1:1 Native 640×360 Window & Fullscreen (`Cmd+F`):** Fast integer YUV420 -> 16-bit RGB555 or 32-bit xRGB8888 matching screen depth.
- **Open Local Files (`Cmd+O`) & Direct URLs (`Cmd+U`).**

## System Integration (Apple Events IPC)
See [`include/recordilla_ipc.h`](include/recordilla_ipc.h). Creator signature: `'RCDL'`.

| Apple Event | Purpose |
|-------------|---------|
| `'aevt' / 'odoc'` | Open local `.mp4` / `.m4a` / `.mov` files (Finder double-click / drag-drop) |
| `'GURL' / 'GURL'` | Open any `http://` or `https://` media URL (browsers, Internet Config, AppleScript) |
| `'RCDL' / 'PLAY'` | Rich playback from Mac9Tube & other OS 9 apps (`'----'` URL, optional `'AURL'` 2nd track, `'USAG'` User-Agent, `'TITL'` title, `'VLEN'`/`'ALEN'`, `'FLAG'` `'f'`/`'a'`) |
| `'RCDL' / 'STOP'` | Stop current playback |
