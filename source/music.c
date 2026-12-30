#include "music.h"
#include "log.h"
#include <3ds.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MUSIC_FILE "romfs:/music.wav"
#define LOADING_FILE "romfs:/loading.wav"  // the loading-screen tune (ours, made by tools/make_loading_music.py)
#define MUSIC_VOLUME 0.12f
#define LOADING_VOLUME 0.14f
#define FADE_SECONDS 0.35f
#define IMA_FORMAT 0x0011

static s16 *samples, *loading_samples;
static ndspWaveBuf wave, loading_wave;
static bool dsp_ready, loading_ok;
static bool loading_wanted;
static float main_level = 1, loading_level = 0;  // 0..1: each tune's share while they cross-fade
// The loading tune stays a moment after a job ends: setup runs several jobs in a row (login check,
// setting up, the proxy check, the Wi-Fi), and switching tunes between each one sounded choppy
// Only when nothing else starts within this time does the main tune come back.
#define LOADING_LINGER_MS 2500
static u64 loading_until;  // 0: no linger; else the time the main tune may come back

static u16 read_le16(const u8 *p) { return p[0] | ((u16)p[1] << 8); }
static u32 read_le32(const u8 *p) { return p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }

static bool read_ima_header(FILE *f, u32 *sample_rate, u16 *block_align,
                            u16 *samples_per_block, u32 *sample_count,
                            long *data_offset, u32 *data_size) {
    u8 riff[12];
    if (fread(riff, 1, sizeof riff, f) != sizeof riff ||
        memcmp(riff, "RIFF", 4) || memcmp(riff + 8, "WAVE", 4)) return false;

    bool have_fmt = false, have_fact = false, have_data = false;
    u16 format = 0, channels = 0, bits = 0;
    while (!have_data) {
        u8 chunk[8];
        if (fread(chunk, 1, sizeof chunk, f) != sizeof chunk) break;
        u32 size = read_le32(chunk + 4);
        long payload = ftell(f);
        if (payload < 0) return false;
        if (!memcmp(chunk, "fmt ", 4)) {
            u8 fmt[20];
            if (size < sizeof fmt || fread(fmt, 1, sizeof fmt, f) != sizeof fmt) return false;
            format = read_le16(fmt);
            channels = read_le16(fmt + 2);
            *sample_rate = read_le32(fmt + 4);
            *block_align = read_le16(fmt + 12);
            bits = read_le16(fmt + 14);
            *samples_per_block = read_le16(fmt + 18);
            have_fmt = true;
        } else if (!memcmp(chunk, "fact", 4) && size >= 4) {
            u8 fact[4];
            if (fread(fact, 1, sizeof fact, f) != sizeof fact) return false;
            *sample_count = read_le32(fact);
            have_fact = true;
        } else if (!memcmp(chunk, "data", 4)) {
            *data_offset = payload;
            *data_size = size;
            have_data = true;
        }
        if (!have_data && fseek(f, payload + size + (size & 1), SEEK_SET) != 0) return false;
    }
    if (!have_fmt || !have_fact || !have_data || format != IMA_FORMAT || channels != 1 || bits != 4 ||
        !*sample_rate || *block_align < 8 ||
        *samples_per_block != ((*block_align - 4) * 2 + 1) ||
        *data_size == 0 || *data_size % *block_align != 0) return false;
    u32 blocks = *data_size / *block_align;
    return *sample_count > 0 && *sample_count <= blocks * (u32)*samples_per_block;
}

static const int step_table[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31,
    34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143,
    157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544,
    598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707,
    1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871,
    5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
};
static const int index_table[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};

static s16 decode_nibble(u8 code, int *predictor, int *index) {
    int step = step_table[*index];
    int delta = step >> 3;
    if (code & 1) delta += step >> 2;
    if (code & 2) delta += step >> 1;
    if (code & 4) delta += step;
    *predictor += code & 8 ? -delta : delta;
    if (*predictor > 32767) *predictor = 32767;
    if (*predictor < -32768) *predictor = -32768;
    *index += index_table[code & 15];
    if (*index < 0) *index = 0;
    if (*index > 88) *index = 88;
    return (s16)*predictor;
}

static bool load_track(const char *path, s16 **out, u32 *sample_rate, u32 *sample_count) {
    s16 *samples = NULL;
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    u16 block_align = 0, samples_per_block = 0;
    u32 data_size = 0;
    long data_offset = 0;
    if (!read_ima_header(f, sample_rate, &block_align, &samples_per_block, sample_count,
                         &data_offset, &data_size) ||
        (u64)*sample_count * sizeof(s16) > UINT32_MAX) {
        fclose(f);
        return false;
    }

    samples = linearAlloc(*sample_count * sizeof(s16));
    u8 *block = malloc(block_align);
    if (!samples || !block || fseek(f, data_offset, SEEK_SET) != 0) {
        if (samples) linearFree(samples);
        free(block);
        fclose(f);
        return false;
    }

    u32 written = 0, blocks = data_size / block_align;
    bool ok = true;
    for (u32 b = 0; b < blocks && written < *sample_count; b++) {
        if (fread(block, 1, block_align, f) != block_align) { ok = false; break; }
        int predictor = (s16)read_le16(block);
        int index = block[2];
        if (index > 88) { ok = false; break; }
        samples[written++] = (s16)predictor;
        for (u32 i = 4; i < block_align && written < *sample_count; i++) {
            samples[written++] = decode_nibble(block[i] & 15, &predictor, &index);
            if (written < *sample_count)
                samples[written++] = decode_nibble(block[i] >> 4, &predictor, &index);
        }
    }
    free(block);
    fclose(f);
    if (!ok || written != *sample_count) {
        linearFree(samples);
        return false;
    }
    *out = samples;
    return true;
}

// the app opens silent and black: the music fades in when the first screen to use comes up
static float master = 1, master_target = 1;

static void set_volume(int channel, float volume) {
    float mix[12] = {0};
    mix[0] = mix[1] = volume * master;
    ndspChnSetMix(channel, mix);
}

void music_init(void) {
    Result r = ndspInit();
    if (R_FAILED(r)) {
        log_line("music: DSP init failed %08lX", r);
        return;
    }
    dsp_ready = true;

    u32 sample_rate = 0, sample_count = 0;
    if (!load_track(MUSIC_FILE, &samples, &sample_rate, &sample_count)) {
        log_line("music: couldn't decode the bundled track");
        music_exit();
        return;
    }

    ndspSetOutputMode(NDSP_OUTPUT_STEREO);
    ndspChnReset(0);
    ndspChnSetInterp(0, NDSP_INTERP_LINEAR);
    ndspChnSetRate(0, (float)sample_rate);
    ndspChnSetFormat(0, NDSP_FORMAT_MONO_PCM16);
    set_volume(0, MUSIC_VOLUME);

    wave = (ndspWaveBuf){0};
    wave.data_pcm16 = samples;
    wave.nsamples = sample_count;
    wave.looping = true;
    DSP_FlushDataCache(samples, sample_count * sizeof(s16));
    ndspChnWaveBufAdd(0, &wave);
    log_line("music: looping quiet background track (%lu samples)", (unsigned long)sample_count);

    // the loading tune waits on channel 1, silent, until a loading screen asks for it
    u32 loading_rate = 0, loading_count = 0;
    if (load_track(LOADING_FILE, &loading_samples, &loading_rate, &loading_count)) {
        ndspChnReset(1);
        ndspChnSetInterp(1, NDSP_INTERP_LINEAR);
        ndspChnSetRate(1, (float)loading_rate);
        ndspChnSetFormat(1, NDSP_FORMAT_MONO_PCM16);
        set_volume(1, 0);
        loading_wave = (ndspWaveBuf){0};
        loading_wave.data_pcm16 = loading_samples;
        loading_wave.nsamples = loading_count;
        loading_wave.looping = true;
        DSP_FlushDataCache(loading_samples, loading_count * sizeof(s16));
        loading_ok = true;
        // the app opens on the loading tune (its start-up check); main.c brings the main tune in after it
        ndspChnSetPaused(0, true);
        set_volume(0, 0);
        main_level = 0;
        set_volume(1, LOADING_VOLUME);
        loading_level = 1;
        loading_wanted = true;
        ndspChnWaveBufAdd(1, &loading_wave);
    } else {
        log_line("music: no loading tune");
    }
}

void music_loading(bool on) {
    if (!dsp_ready || !loading_ok) return;
    if (on) loading_until = 0;  // a job started: no switching back meanwhile
    else if (loading_wanted) {  // a job ended: the loading tune lingers, music_tick switches back later
        if (!loading_until) loading_until = osGetTime() + LOADING_LINGER_MS;
        return;
    }
    if (on == loading_wanted) return;
    loading_wanted = on;
    log_line("music: %s", on ? "loading tune" : "back to the main tune");
    if (on && !ndspChnIsPlaying(1)) {  // the loading tune starts from its beginning each time
        ndspChnWaveBufClear(1);
        loading_wave.status = NDSP_WBUF_FREE;
        ndspChnWaveBufAdd(1, &loading_wave);
    }
    if (!on) ndspChnSetPaused(0, false);
}

// called every frame: the two tunes cross-fade; the main one pauses where it was and carries on from there
void music_mute(bool on) {
    master_target = on ? 0 : 1;
    if (on) master = 0;
    if (dsp_ready) {
        set_volume(0, MUSIC_VOLUME * main_level);
        if (loading_ok) set_volume(1, LOADING_VOLUME * loading_level);
    }
}

void music_tick(float seconds) {
    if (dsp_ready && master != master_target) {
        master += master < master_target ? seconds / FADE_SECONDS : -seconds / FADE_SECONDS;
        if (master > 1) master = 1;
        if (master < 0) master = 0;
        set_volume(0, MUSIC_VOLUME * main_level);
        if (loading_ok) set_volume(1, LOADING_VOLUME * loading_level);
    }
    if (!dsp_ready || !loading_ok) return;
    if (loading_wanted && loading_until && osGetTime() >= loading_until) {  // nothing else came: back to the main tune
        loading_until = 0;
        loading_wanted = false;
        log_line("music: back to the main tune");
        ndspChnSetPaused(0, false);
    }
    float step = seconds / FADE_SECONDS;
    float main_target = loading_wanted ? 0 : 1, loading_target = loading_wanted ? 1 : 0;
    if (main_level == main_target && loading_level == loading_target) return;
    main_level += main_level < main_target ? step : -step;
    loading_level += loading_level < loading_target ? step : -step;
    if ((main_target == 1 && main_level > 1) || (main_target == 0 && main_level < 0)) main_level = main_target;
    if ((loading_target == 1 && loading_level > 1) || (loading_target == 0 && loading_level < 0)) loading_level = loading_target;
    set_volume(0, MUSIC_VOLUME * main_level);
    set_volume(1, LOADING_VOLUME * loading_level);
    if (main_level == 0) ndspChnSetPaused(0, true);
    if (loading_level == 0) ndspChnWaveBufClear(1);
}

void music_exit(void) {
    if (dsp_ready) {
        ndspChnWaveBufClear(0);
        ndspChnReset(0);
        ndspChnWaveBufClear(1);
        ndspChnReset(1);
        ndspExit();
        dsp_ready = false;
    }
    if (samples) {
        linearFree(samples);
        samples = NULL;
    }
    if (loading_samples) {
        linearFree(loading_samples);
        loading_samples = NULL;
    }
    loading_ok = loading_wanted = false;
}

// ---- the click when something is tapped or pressed: a short, soft tick made here (no file),
// on its own channel so it sounds over the music
#define CLICK_RATE 32000
#define CLICK_SAMPLES 2240  // ~70 ms
static s16 *click_samples;
static ndspWaveBuf click_wave;

void music_click(void) {
    if (!dsp_ready) return;
    if (!click_samples) {
        click_samples = linearAlloc(CLICK_SAMPLES * sizeof(s16));
        if (!click_samples) return;
        // a low, padded "thock", like a soft button going down: a 210 Hz thump and a
        // muffled burst of noise on top, both dying away fast
        u32 noise = 0x2468ace;
        float soft = 0;
        for (int i = 0; i < CLICK_SAMPLES; i++) {
            float t = (float)i / CLICK_RATE;
            noise = noise * 1664525u + 1013904223u;
            soft = soft * 0.85f + ((float)(noise >> 16) / 32768.0f - 1.0f) * 0.15f;  // the noise, muffled
            float v = sinf(2.0f * 3.14159265f * 210.0f * t) * expf(-t * 60.0f) + 0.8f * soft * expf(-t * 200.0f);
            v *= (t < 0.001f ? t / 0.001f : 1.0f) * 0.4f;
            click_samples[i] = (s16)(v * 32767.0f);
        }
        DSP_FlushDataCache(click_samples, CLICK_SAMPLES * sizeof(s16));
        ndspChnReset(2);
        ndspChnSetInterp(2, NDSP_INTERP_LINEAR);
        ndspChnSetRate(2, (float)CLICK_RATE);
        ndspChnSetFormat(2, NDSP_FORMAT_MONO_PCM16);
        float mix[12] = {0.8f, 0.8f};
        ndspChnSetMix(2, mix);
    }
    ndspChnWaveBufClear(2);
    click_wave = (ndspWaveBuf){0};
    click_wave.data_vaddr = click_samples;
    click_wave.nsamples = CLICK_SAMPLES;
    ndspChnWaveBufAdd(2, &click_wave);
}
