/* Host unit tests for Recordilla media demuxer, codecs, blitter, YouTube & updater parsers. */
#include "app/updater.h"
#include "app/yt_innertube.h"
#include "core/core.h"
#include "media/aud_dec.h"
#include "media/aud_mac.h"
#include "media/mp4_demux.h"
#include "media/vid_blit.h"
#include "media/vid_dec.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            fprintf(stderr, "TEST FAILED at %s:%d: %s\n", __FILE__, __LINE__, #cond);    \
            exit(1);                                                                     \
        }                                                                                \
    } while (0)

static void wr16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static size_t begin_box(AuBuf *b, const char typ[4])
{
    size_t pos = b->len;
    uint8_t hdr[8] = {0, 0, 0, 8, (uint8_t)typ[0], (uint8_t)typ[1], (uint8_t)typ[2], (uint8_t)typ[3]};
    au_buf_append(b, hdr, 8);
    return pos;
}

static void end_box(AuBuf *b, size_t pos)
{
    uint32_t sz = (uint32_t)(b->len - pos);
    wr32((uint8_t *)b->data + pos, sz);
}

static void put32(AuBuf *b, uint32_t v)
{
    uint8_t tmp[4];
    wr32(tmp, v);
    au_buf_append(b, tmp, 4);
}

static void put16(AuBuf *b, uint16_t v)
{
    uint8_t tmp[2];
    wr16(tmp, v);
    au_buf_append(b, tmp, 2);
}

static void put_zeros(AuBuf *b, size_t n)
{
    for (size_t i = 0; i < n; i++)
        au_buf_putc(b, 0);
}

static void test_mp4_probe_and_demux(void)
{
    /* 1. Probe: ftyp (24B) + mdat (10 MB) -> returns 2 (jump past mdat) */
    uint8_t probe[32];
    memset(probe, 0, sizeof probe);
    wr32(probe + 0, 24);
    memcpy(probe + 4, "ftyp", 4);
    wr32(probe + 24, 10u * 1024u * 1024u);
    memcpy(probe + 28, "mdat", 4);
    uint64_t moff = 0, msz = 0, next = 0;
    int rc = mp4_probe_find_moov(probe, sizeof probe, 0, &moff, &msz, &next);
    CHECK(rc == 2);
    CHECK(next == 24u + 10u * 1024u * 1024u);

    /* 2. Build a synthetic valid 2-track progressive moov (avc1 + mp4a) */
    AuBuf moov;
    au_buf_init(&moov);
    size_t p_moov = begin_box(&moov, "moov");

    /* mvhd v0: timescale=1000, duration=5000 */
    size_t p_mvhd = begin_box(&moov, "mvhd");
    put_zeros(&moov, 12); /* ver+flags+creation+mod */
    put32(&moov, 1000);
    put32(&moov, 5000);
    put_zeros(&moov, 80);
    end_box(&moov, p_mvhd);

    /* Video trak (avc1 640x360, 5 samples, keyframes at 1 and 4) */
    size_t p_vt = begin_box(&moov, "trak");
    size_t p_tkhd = begin_box(&moov, "tkhd");
    put_zeros(&moov, 12);
    put32(&moov, 1); /* track_id */
    put_zeros(&moov, 68);
    end_box(&moov, p_tkhd);

    size_t p_mdia = begin_box(&moov, "mdia");
    size_t p_mdhd = begin_box(&moov, "mdhd");
    put_zeros(&moov, 12);
    put32(&moov, 1000);
    put32(&moov, 5000);
    put_zeros(&moov, 4);
    end_box(&moov, p_mdhd);

    size_t p_hdlr = begin_box(&moov, "hdlr");
    put_zeros(&moov, 8);
    au_buf_append(&moov, "vide", 4);
    put_zeros(&moov, 12);
    end_box(&moov, p_hdlr);

    size_t p_minf = begin_box(&moov, "minf");
    size_t p_stbl = begin_box(&moov, "stbl");

    size_t p_stsd = begin_box(&moov, "stsd");
    put32(&moov, 0);
    put32(&moov, 1);
    size_t p_avc1 = begin_box(&moov, "avc1");
    put_zeros(&moov, 24);
    put16(&moov, 640);
    put16(&moov, 360);
    put_zeros(&moov, 50);
    size_t p_avcc = begin_box(&moov, "avcC");
    static const uint8_t kDummyAvcC[] = {0x01, 0x42, 0xC0, 0x1E, 0xFF, 0xE1, 0x00, 0x04, 0x67, 0x42, 0xC0, 0x1E,
                                         0x01, 0x00, 0x02, 0x68, 0xCE};
    au_buf_append(&moov, kDummyAvcC, sizeof kDummyAvcC);
    end_box(&moov, p_avcc);
    end_box(&moov, p_avc1);
    end_box(&moov, p_stsd);

    size_t p_stts = begin_box(&moov, "stts");
    put32(&moov, 0);
    put32(&moov, 1);
    put32(&moov, 5);
    put32(&moov, 1000);
    end_box(&moov, p_stts);

    size_t p_stss = begin_box(&moov, "stss");
    put32(&moov, 0);
    put32(&moov, 2);
    put32(&moov, 1);
    put32(&moov, 4);
    end_box(&moov, p_stss);

    size_t p_stsc = begin_box(&moov, "stsc");
    put32(&moov, 0);
    put32(&moov, 1);
    put32(&moov, 1);
    put32(&moov, 5);
    put32(&moov, 1);
    end_box(&moov, p_stsc);

    size_t p_stsz = begin_box(&moov, "stsz");
    put32(&moov, 0);
    put32(&moov, 1000); /* constant 1000 bytes each */
    put32(&moov, 5);
    end_box(&moov, p_stsz);

    size_t p_stco = begin_box(&moov, "stco");
    put32(&moov, 0);
    put32(&moov, 1);
    put32(&moov, 4096);
    end_box(&moov, p_stco);

    end_box(&moov, p_stbl);
    end_box(&moov, p_minf);
    end_box(&moov, p_mdia);
    end_box(&moov, p_vt);

    /* Audio trak (mp4a 44100 Hz stereo with esds ASC 0x12 0x10) */
    size_t p_at = begin_box(&moov, "trak");
    size_t p_atkhd = begin_box(&moov, "tkhd");
    put_zeros(&moov, 12);
    put32(&moov, 2);
    put_zeros(&moov, 68);
    end_box(&moov, p_atkhd);

    size_t p_amdia = begin_box(&moov, "mdia");
    size_t p_amdhd = begin_box(&moov, "mdhd");
    put_zeros(&moov, 12);
    put32(&moov, 44100);
    put32(&moov, 44100 * 5);
    put_zeros(&moov, 4);
    end_box(&moov, p_amdhd);

    size_t p_ahdlr = begin_box(&moov, "hdlr");
    put_zeros(&moov, 8);
    au_buf_append(&moov, "soun", 4);
    put_zeros(&moov, 12);
    end_box(&moov, p_ahdlr);

    size_t p_aminf = begin_box(&moov, "minf");
    size_t p_astbl = begin_box(&moov, "stbl");

    size_t p_astsd = begin_box(&moov, "stsd");
    put32(&moov, 0);
    put32(&moov, 1);
    size_t p_mp4a = begin_box(&moov, "mp4a");
    put_zeros(&moov, 16);
    put16(&moov, 2); /* channels */
    put16(&moov, 16);
    put32(&moov, 0);
    put32(&moov, 44100u << 16);
    size_t p_esds = begin_box(&moov, "esds");
    static const uint8_t kEsds[] = {0x00, 0x00, 0x00, 0x00, /* FullBox */
                                    0x03, 0x19, 0x00, 0x02, 0x00,
                                    0x04, 0x11, 0x40, 0x15, 0x00, 0x00, 0x00, 0x00, 0x01, 0xF4, 0x00, 0x00, 0x01, 0xF4,
                                    0x00,
                                    0x05, 0x02, 0x12, 0x10};
    au_buf_append(&moov, kEsds, sizeof kEsds);
    end_box(&moov, p_esds);
    end_box(&moov, p_mp4a);
    end_box(&moov, p_astsd);

    size_t p_astts = begin_box(&moov, "stts");
    put32(&moov, 0);
    put32(&moov, 1);
    put32(&moov, 2);
    put32(&moov, 1024);
    end_box(&moov, p_astts);

    size_t p_astsc = begin_box(&moov, "stsc");
    put32(&moov, 0);
    put32(&moov, 1);
    put32(&moov, 1);
    put32(&moov, 2);
    put32(&moov, 1);
    end_box(&moov, p_astsc);

    size_t p_astsz = begin_box(&moov, "stsz");
    put32(&moov, 0);
    put32(&moov, 256);
    put32(&moov, 2);
    end_box(&moov, p_astsz);

    size_t p_astco = begin_box(&moov, "stco");
    put32(&moov, 0);
    put32(&moov, 1);
    put32(&moov, 9096);
    end_box(&moov, p_astco);

    end_box(&moov, p_astbl);
    end_box(&moov, p_aminf);
    end_box(&moov, p_amdia);
    end_box(&moov, p_at);
    end_box(&moov, p_moov);

    Mp4Demux d;
    mp4_demux_init(&d);
    CHECK(mp4_demux_parse_moov(&d, (const uint8_t *)moov.data, moov.len));
    CHECK(d.ok && !d.fragmented);
    CHECK(d.duration_ms == 5000);
    CHECK(d.video.present && d.video.width == 640 && d.video.height == 360);
    CHECK(d.video.sample_count == 5);
    CHECK(d.video.samples[0].offset == 4096 && d.video.samples[0].is_key == 1);
    CHECK(d.video.samples[2].offset == 6096 && d.video.samples[2].is_key == 0);
    CHECK(d.video.samples[3].offset == 7096 && d.video.samples[3].is_key == 1);
    CHECK(mp4_track_find_keyframe(&d.video, 2500) == 0);
    CHECK(mp4_track_find_keyframe(&d.video, 3500) == 3);
    CHECK(d.audio.present && d.audio.sample_rate == 44100 && d.audio.channels == 2);
    CHECK(d.audio.asc_len == 2 && d.audio.asc[0] == 0x12 && d.audio.asc[1] == 0x10);
    CHECK(d.audio.sample_count == 2 && d.audio.samples[1].offset == 9352);

    /* Verify FAAD2 fixed-point AAC decoder opens with the parsed AudioSpecificConfig */
    AudDec *ad = aud_dec_open(d.audio.asc, d.audio.asc_len);
    CHECK(ad != NULL);
    CHECK(aud_dec_sample_rate(ad) == 44100);
    CHECK(aud_dec_channels(ad) == 2);
    aud_dec_reset(ad);
    aud_dec_close(ad);

    mp4_demux_free(&d);
    au_buf_free(&moov);
}

static void test_yuv_blit(void)
{
    vid_blit_init();
    uint8_t y[16], u[4], v[4];
    /* Pure white in studio-swing YCbCr: Y=235, Cb=128, Cr=128 */
    memset(y, 235, sizeof y);
    memset(u, 128, sizeof u);
    memset(v, 128, sizeof v);

    VidFrame f = {y, u, v, 4, 2, 4, 4};
    uint16_t rgb16[16];
    uint32_t rgb32[16];
    vid_blit_rgb16(&f, rgb16, 4 * 2, 4, 4);
    vid_blit_rgb32(&f, rgb32, 4 * 4, 4, 4);
    CHECK(rgb16[0] == 0x7FFF);
    CHECK(rgb32[0] == 0x00FFFFFFu);

    /* Scaled blit test (4x4 -> 8x6) */
    uint16_t scaled16[8 * 6];
    vid_blit_rgb16(&f, scaled16, 8 * 2, 8, 6);
    CHECK(scaled16[0] == 0x7FFF && scaled16[8 * 6 - 1] == 0x7FFF);
}

static void test_aud_mac_ring(void)
{
    AudMac *am = aud_mac_open(44100);
    CHECK(am != NULL);
    int16_t pcm[2048];
    memset(pcm, 0, sizeof pcm);
    int pushed = aud_mac_push_pcm(am, pcm, 1024);
    CHECK(pushed == 1024);
    aud_mac_idle(am);
    CHECK(aud_mac_is_drained(am));
    CHECK(aud_mac_clock_ms(am) >= 22 && aud_mac_clock_ms(am) <= 24);
    aud_mac_flush(am, 5000);
    CHECK(aud_mac_clock_ms(am) == 5000);
    aud_mac_close(am);
}

static void test_yt_and_updater(void)
{
    char vid[16] = {0};
    CHECK(yt_extract_video_id("https://www.youtube.com/watch?v=dQw4w9WgXcQ", vid));
    CHECK(strcmp(vid, "dQw4w9WgXcQ") == 0);

    char list[64] = {0};
    CHECK(yt_extract_playlist_id("https://www.youtube.com/playlist?list=PL1234567890abcdef", list));
    CHECK(strcmp(list, "PL1234567890abcdef") == 0);

    CHECK(updater_compare_ver("0.1.2", "0.1.1") > 0);
    CHECK(updater_compare_ver("0.1.1", "0.1.1") == 0);

    UpRelease rel;
    CHECK(updater_parse_redirect_tag("https://github.com/Destiouj/recordilla/releases/tag/v0.1.5", &rel));
    CHECK(strcmp(rel.version, "0.1.5") == 0);
    CHECK(strstr(rel.url, "Destiouj/recordilla/releases/download/v0.1.5/Recordilla-0.1.5.app.bin") != NULL);
}

int main(void)
{
    test_mp4_probe_and_demux();
    test_yuv_blit();
    test_aud_mac_ring();
    test_yt_and_updater();
    printf("All Recordilla host tests passed!\n");
    return 0;
}
