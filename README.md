# Recordilla

Native H.264 + AAC streaming media player for PowerPC Mac OS 9 — built to replace QuickTime 6 and eliminate its lack of TLS 1.3 and `127.0.0.1` loopback streaming stalls.

## Highlights
- **Zero QuickTime 6 dependency:** Does not link or call `QuickTimeLib`, `URLDataHandler`, or `MovieController`.
- **Zero loopback proxy & zero HDD writes:** Streams HTTPS (TLS 1.3 via Open Transport + mbedTLS + embedded Mozilla roots) and plain HTTP directly into a 2 MB RAM sliding window (`stream_buf.c`).
- **Native MP4/M4A & DASH demuxer:** Parses `moov` (`stsz`/`stsc`/`stco`/`co64`/`stts`/`ctts`/`stss`/`avcC`/`esds`) and DASH `sidx` + `moof` for full-length instant keyframe seeking on a native Platinum scrub bar.
- **Dual native H.264 decoder:** Dynamically binds `AVCDecLib` (AltiVec on G4 + Main/High/Baseline + adaptive G3 skip levels) if installed in `System Folder:Extensions`, with built-in `h264bsd` Baseline H.264 fallback so it runs completely standalone with zero extensions.
- **Built-in fixed-point AAC-LC / HE-AAC decoder:** Powered by `FAAD2` (`FIXED_POINT=1`), outputting directly to Mac OS 9 Sound Manager (`SndNewChannel` / 4-buffer `bufferCmd` + `callBackCmd`) as the master A/V sync clock.
- **Fast integer YUV420 blitter:** Converts directly to 16-bit Mac RGB555 (Thousands) or 32-bit xRGB8888 (Millions) offscreen `GWorld` matching your screen depth, with 1:1 native pixel blitting and true Fullscreen (`Cmd+F`).
- **Multiple sources:** YouTube search, video URLs & playlists, direct `http://`/`https://` `.mp4`/`.m4a` URLs, and local files via `File > Open...`.
- **In-app GitHub Releases updater & version switcher** (`Preferences > Versions...`).

## Build
```sh
./build.sh host   # build & run portable host unit tests
./build.sh ppc    # cross-compile PowerPC Mac OS 9 .app.bin & .hqx via Retro68
```
