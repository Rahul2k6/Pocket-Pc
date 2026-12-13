/*
 * Android AAudio backend implementing Wine's mmdevapi unixlib (wineoss.so)
 *
 * Uses Android NDK AAudio (API 26+/28+) with LOW_LATENCY + USAGE_GAME so
 * any ARM64 Android phone gets clean, zero-permission Windows WASAPI,
 * DirectSound, XAudio2, and WaveOut playback for both 64-bit and 32-bit games.
 */

#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <pthread.h>
#include <aaudio/AAudio.h>

#include "ntstatus.h"
#include "winternl.h"
#include "initguid.h"
#include "audioclient.h"
#include "mmddk.h"

#include "wine/debug.h"
#include "wine/unixlib.h"
#include "unixlib.h"

WINE_DEFAULT_DEBUG_CHANNEL(aaudio);

static const REFERENCE_TIME def_period = 100000; /* 10 ms */
static const REFERENCE_TIME min_period = 50000;  /* 5 ms */

static ULONG_PTR zero_bits = 0;

enum sample_encoding {
    ENC_U8 = 0,
    ENC_S16,
    ENC_S24,
    ENC_S32,
    ENC_F32
};

struct aaudio_stream {
    WAVEFORMATEXTENSIBLE *fmt;
    enum sample_encoding enc;
    UINT32 in_channels;
    UINT32 out_channels;
    aaudio_format_t hw_format;

    EDataFlow flow;
    UINT flags;
    AUDCLNT_SHAREMODE share;
    HANDLE event;
    HANDLE timer_thread;

    AAudioStream *aaudio;
    pthread_mutex_t aaudio_lock;
    int disconnected;

    BOOL playing;
    BOOL mute;
    BOOL please_quit;
    float volumes[8];

    UINT64 written_frames;
    UINT64 last_pos_frames;
    UINT32 period_frames;
    UINT32 bufsize_frames;
    UINT32 held_frames;
    UINT32 tmp_buffer_frames;
    UINT32 lcl_offs_frames;
    REFERENCE_TIME period;

    BYTE *local_buffer;
    BYTE *tmp_buffer;
    INT32 getbuf_last; /* <0 when using tmp_buffer */

    pthread_mutex_t lock;
};

static NTSTATUS aaudio_not_implemented(void *args)
{
    return STATUS_SUCCESS;
}

static int muldiv(int a, int b, int c)
{
    LONGLONG ret;
    if (!c) return -1;
    if (c < 0) {
        a = -a;
        c = -c;
    }
    if ((a < 0 && b < 0) || (a >= 0 && b >= 0))
        ret = (((LONGLONG)a * b) + (c / 2)) / c;
    else
        ret = (((LONGLONG)a * b) - (c / 2)) / c;
    if (ret > 2147483647 || ret < -2147483647) return -1;
    return (int)ret;
}

static void stream_lock(struct aaudio_stream *stream)
{
    pthread_mutex_lock(&stream->lock);
}

static void stream_unlock(struct aaudio_stream *stream)
{
    pthread_mutex_unlock(&stream->lock);
}

static NTSTATUS unlock_result(struct aaudio_stream *stream, HRESULT *result, HRESULT value)
{
    *result = value;
    stream_unlock(stream);
    return STATUS_SUCCESS;
}

static struct aaudio_stream *handle_get_stream(stream_handle h)
{
    return (struct aaudio_stream *)(UINT_PTR)h;
}

static void silence_buffer(struct aaudio_stream *stream, BYTE *buffer, UINT32 frames)
{
    size_t bytes = (size_t)frames * stream->fmt->Format.nBlockAlign;
    if (stream->enc == ENC_U8)
        memset(buffer, 128, bytes);
    else
        memset(buffer, 0, bytes);
}

static UINT get_channel_mask(unsigned int channels)
{
    switch (channels) {
    case 0: return 0;
    case 1: return KSAUDIO_SPEAKER_MONO;
    case 2: return KSAUDIO_SPEAKER_STEREO;
    case 3: return KSAUDIO_SPEAKER_STEREO | SPEAKER_LOW_FREQUENCY;
    case 4: return KSAUDIO_SPEAKER_QUAD;
    case 5: return KSAUDIO_SPEAKER_QUAD | SPEAKER_LOW_FREQUENCY;
    case 6: return KSAUDIO_SPEAKER_5POINT1;
    case 7: return KSAUDIO_SPEAKER_5POINT1 | SPEAKER_BACK_CENTER;
    case 8: return KSAUDIO_SPEAKER_7POINT1_SURROUND;
    }
    return 0;
}

static BOOL parse_wave_format(const WAVEFORMATEX *fmt, enum sample_encoding *enc_out)
{
    const WAVEFORMATEXTENSIBLE *fmtex = (const WAVEFORMATEXTENSIBLE *)fmt;
    BOOL is_float = FALSE;

    if (!fmt || fmt->nChannels == 0 || fmt->nChannels > 8)
        return FALSE;
    if (fmt->nSamplesPerSec < 8000 || fmt->nSamplesPerSec > 192000)
        return FALSE;
    if (fmt->nBlockAlign != fmt->nChannels * fmt->wBitsPerSample / 8 || fmt->nBlockAlign == 0)
        return FALSE;
    if (fmt->nAvgBytesPerSec != fmt->nBlockAlign * fmt->nSamplesPerSec)
        return FALSE;

    if (fmt->wFormatTag == WAVE_FORMAT_PCM) {
        is_float = FALSE;
    } else if (fmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) {
        is_float = TRUE;
    } else if (fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE) {
        if (fmt->cbSize < sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX))
            return FALSE;
        if (fmtex->Samples.wValidBitsPerSample > fmt->wBitsPerSample)
            return FALSE;
        if (IsEqualGUID(&fmtex->SubFormat, &KSDATAFORMAT_SUBTYPE_PCM))
            is_float = FALSE;
        else if (IsEqualGUID(&fmtex->SubFormat, &KSDATAFORMAT_SUBTYPE_IEEE_FLOAT))
            is_float = TRUE;
        else
            return FALSE;
    } else {
        return FALSE;
    }

    if (is_float) {
        if (fmt->wBitsPerSample != 32)
            return FALSE;
        if (enc_out) *enc_out = ENC_F32;
        return TRUE;
    }

    switch (fmt->wBitsPerSample) {
    case 8:  if (enc_out) *enc_out = ENC_U8;  return TRUE;
    case 16: if (enc_out) *enc_out = ENC_S16; return TRUE;
    case 24: if (enc_out) *enc_out = ENC_S24; return TRUE;
    case 32: if (enc_out) *enc_out = ENC_S32; return TRUE;
    default: return FALSE;
    }
}

static WAVEFORMATEXTENSIBLE *clone_format(const WAVEFORMATEX *fmt)
{
    size_t size = (fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE)
                  ? sizeof(WAVEFORMATEXTENSIBLE)
                  : sizeof(WAVEFORMATEX);
    WAVEFORMATEXTENSIBLE *ret = calloc(1, max(size, sizeof(WAVEFORMATEXTENSIBLE)));
    if (!ret) return NULL;
    memcpy(ret, fmt, size);
    ret->Format.cbSize = (WORD)(size - sizeof(WAVEFORMATEX));
    return ret;
}

static inline float read_sample_norm(const BYTE *p, enum sample_encoding enc)
{
    switch (enc) {
    case ENC_U8:
        return ((int)p[0] - 128) * (1.0f / 128.0f);
    case ENC_S16: {
        int16_t s;
        memcpy(&s, p, sizeof(s));
        return (float)s * (1.0f / 32768.0f);
    }
    case ENC_S24: {
        int32_t s = (int32_t)(p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)(int8_t)p[2] << 16));
        return (float)s * (1.0f / 8388608.0f);
    }
    case ENC_S32: {
        int32_t s;
        memcpy(&s, p, sizeof(s));
        return (float)((double)s * (1.0 / 2147483648.0));
    }
    case ENC_F32: {
        float s;
        memcpy(&s, p, sizeof(s));
        return s;
    }
    }
    return 0.0f;
}

static inline float clampf_sample(float v)
{
    if (v > 1.0f) return 1.0f;
    if (v < -1.0f) return -1.0f;
    return v;
}

static void convert_frames_chunk(const struct aaudio_stream *stream,
                                 const BYTE *src,
                                 void *dst,
                                 UINT32 dst_frame_offset,
                                 UINT32 frames)
{
    UINT32 in_ch = stream->in_channels;
    UINT32 out_ch = stream->out_channels;
    UINT32 bps = stream->fmt->Format.wBitsPerSample / 8;
    UINT32 stride = stream->fmt->Format.nBlockAlign;
    float *out_f = (float *)dst + (size_t)dst_frame_offset * out_ch;
    int16_t *out_i16 = (int16_t *)dst + (size_t)dst_frame_offset * out_ch;
    UINT32 f;

    for (f = 0; f < frames; f++) {
        const BYTE *frame = src + (size_t)f * stride;
        float ch_s[8];
        UINT32 c;
        float l = 0.0f, r = 0.0f;

        for (c = 0; c < in_ch; c++)
            ch_s[c] = read_sample_norm(frame + (size_t)c * bps, stream->enc) * stream->volumes[c];

        if (out_ch == 1) {
            l = ch_s[0];
            if (stream->hw_format == AAUDIO_FORMAT_PCM_FLOAT) {
                out_f[f] = l;
            } else {
                out_i16[f] = (int16_t)(clampf_sample(l) * 32767.0f);
            }
        } else {
            if (in_ch == 1) {
                l = r = ch_s[0];
            } else if (in_ch == 2) {
                l = ch_s[0];
                r = ch_s[1];
            } else {
                /* Fold surround (FL, FR, FC, LFE, RL, RR, ...) cleanly to stereo */
                l = ch_s[0];
                r = ch_s[1];
                if (in_ch >= 3) {
                    float fc = ch_s[2] * 0.7071f;
                    l += fc;
                    r += fc;
                }
                if (in_ch >= 6) {
                    l += ch_s[4] * 0.7071f;
                    r += ch_s[5] * 0.7071f;
                }
                if (in_ch >= 8) {
                    l += ch_s[6] * 0.7071f;
                    r += ch_s[7] * 0.7071f;
                }
            }
            if (stream->hw_format == AAUDIO_FORMAT_PCM_FLOAT) {
                out_f[(size_t)f * 2]     = clampf_sample(l);
                out_f[(size_t)f * 2 + 1] = clampf_sample(r);
            } else {
                out_i16[(size_t)f * 2]     = (int16_t)(clampf_sample(l) * 32767.0f);
                out_i16[(size_t)f * 2 + 1] = (int16_t)(clampf_sample(r) * 32767.0f);
            }
        }
    }
}

static aaudio_data_callback_result_t aaudio_data_cb(AAudioStream *aas,
                                                    void *user_data,
                                                    void *audio_data,
                                                    int32_t num_frames)
{
    struct aaudio_stream *stream = user_data;
    size_t hw_frame_bytes;
    UINT32 avail, first, second;

    (void)aas;
    if (num_frames <= 0)
        return AAUDIO_CALLBACK_RESULT_CONTINUE;

    hw_frame_bytes = (size_t)stream->out_channels *
                     (stream->hw_format == AAUDIO_FORMAT_PCM_FLOAT ? sizeof(float) : sizeof(int16_t));

    stream_lock(stream);

    if (!stream->playing || stream->please_quit || !stream->local_buffer || stream->held_frames == 0) {
        stream_unlock(stream);
        memset(audio_data, 0, (size_t)num_frames * hw_frame_bytes);
        return AAUDIO_CALLBACK_RESULT_CONTINUE;
    }

    avail = stream->held_frames;
    if (avail > (UINT32)num_frames)
        avail = (UINT32)num_frames;

    if (stream->mute) {
        memset(audio_data, 0, (size_t)num_frames * hw_frame_bytes);
    } else {
        first = stream->bufsize_frames - stream->lcl_offs_frames;
        if (first > avail)
            first = avail;
        convert_frames_chunk(stream,
                             stream->local_buffer + (size_t)stream->lcl_offs_frames * stream->fmt->Format.nBlockAlign,
                             audio_data, 0, first);
        second = avail - first;
        if (second > 0) {
            convert_frames_chunk(stream, stream->local_buffer, audio_data, first, second);
        }
        if (avail < (UINT32)num_frames) {
            memset((BYTE *)audio_data + (size_t)avail * hw_frame_bytes, 0,
                   (size_t)((UINT32)num_frames - avail) * hw_frame_bytes);
        }
    }

    stream->lcl_offs_frames = (stream->lcl_offs_frames + avail) % stream->bufsize_frames;
    stream->held_frames -= avail;

    stream_unlock(stream);
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

static void aaudio_error_cb(AAudioStream *aas, void *user_data, aaudio_result_t error)
{
    struct aaudio_stream *stream = user_data;
    (void)aas;
    WARN("AAudio error callback: %d (%s)\n", error, AAudio_convertResultToText(error));
    __atomic_store_n(&stream->disconnected, 1, __ATOMIC_RELEASE);
}

static aaudio_result_t try_open_aaudio(struct aaudio_stream *stream,
                                       aaudio_format_t fmt,
                                       aaudio_performance_mode_t perf,
                                       AAudioStream **out_stream)
{
    AAudioStreamBuilder *builder = NULL;
    aaudio_result_t rc;

    rc = AAudio_createStreamBuilder(&builder);
    if (rc != AAUDIO_OK || !builder)
        return rc != AAUDIO_OK ? rc : AAUDIO_ERROR_INTERNAL;

    AAudioStreamBuilder_setDirection(builder, AAUDIO_DIRECTION_OUTPUT);
    AAudioStreamBuilder_setSampleRate(builder, (int32_t)stream->fmt->Format.nSamplesPerSec);
    AAudioStreamBuilder_setChannelCount(builder, (int32_t)stream->out_channels);
    AAudioStreamBuilder_setFormat(builder, fmt);
    AAudioStreamBuilder_setSharingMode(builder, AAUDIO_SHARING_MODE_SHARED);
    AAudioStreamBuilder_setPerformanceMode(builder, perf);
    AAudioStreamBuilder_setUsage(builder, AAUDIO_USAGE_GAME);
    AAudioStreamBuilder_setContentType(builder, AAUDIO_CONTENT_TYPE_MUSIC);
    AAudioStreamBuilder_setDataCallback(builder, aaudio_data_cb, stream);
    AAudioStreamBuilder_setErrorCallback(builder, aaudio_error_cb, stream);

    stream->hw_format = fmt;
    rc = AAudioStreamBuilder_openStream(builder, out_stream);
    AAudioStreamBuilder_delete(builder);
    return rc;
}

static HRESULT open_aaudio_device(struct aaudio_stream *stream)
{
    AAudioStream *aas = NULL;
    aaudio_result_t rc;

    rc = try_open_aaudio(stream, AAUDIO_FORMAT_PCM_FLOAT, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY, &aas);
    if (rc != AAUDIO_OK)
        rc = try_open_aaudio(stream, AAUDIO_FORMAT_PCM_FLOAT, AAUDIO_PERFORMANCE_MODE_NONE, &aas);
    if (rc != AAUDIO_OK)
        rc = try_open_aaudio(stream, AAUDIO_FORMAT_PCM_I16, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY, &aas);
    if (rc != AAUDIO_OK)
        rc = try_open_aaudio(stream, AAUDIO_FORMAT_PCM_I16, AAUDIO_PERFORMANCE_MODE_NONE, &aas);

    if (rc != AAUDIO_OK || !aas) {
        ERR("AAudio open failed: %d (%s)\n", rc, AAudio_convertResultToText(rc));
        return E_FAIL;
    }

    stream->aaudio = aas;
    TRACE("Opened AAudio stream: rate=%d ch=%d fmt=%d perf=%d\n",
          AAudioStream_getSampleRate(aas), AAudioStream_getChannelCount(aas),
          AAudioStream_getFormat(aas), AAudioStream_getPerformanceMode(aas));
    return S_OK;
}

static void aaudio_timer_loop(void *args)
{
    struct aaudio_stream *stream = args;
    LARGE_INTEGER delay, now, next;
    LONGLONG adjust;

    stream_lock(stream);

    delay.QuadPart = -stream->period;
    NtQueryPerformanceCounter(&now, NULL);
    next.QuadPart = now.QuadPart + stream->period;

    while (!stream->please_quit) {
        HANDLE ev = stream->event;
        int need_reopen = __atomic_exchange_n(&stream->disconnected, 0, __ATOMIC_ACQ_REL);
        BOOL should_play = stream->playing;

        if (need_reopen) {
            stream_unlock(stream);
            pthread_mutex_lock(&stream->aaudio_lock);
            if (stream->aaudio) {
                AAudioStream_requestStop(stream->aaudio);
                AAudioStream_close(stream->aaudio);
                stream->aaudio = NULL;
            }
            if (SUCCEEDED(open_aaudio_device(stream)) && should_play && stream->aaudio) {
                AAudioStream_requestStart(stream->aaudio);
            }
            pthread_mutex_unlock(&stream->aaudio_lock);
            stream_lock(stream);
            ev = stream->event;
        }

        if (ev && !stream->please_quit)
            NtSetEvent(ev, NULL);

        stream_unlock(stream);

        NtDelayExecution(FALSE, &delay);

        stream_lock(stream);
        NtQueryPerformanceCounter(&now, NULL);
        adjust = next.QuadPart - now.QuadPart;
        if (adjust > stream->period / 2)
            adjust = stream->period / 2;
        else if (adjust < -stream->period / 2)
            adjust = -stream->period / 2;
        delay.QuadPart = -(stream->period + adjust);
        next.QuadPart += stream->period;
    }

    stream_unlock(stream);
}

static NTSTATUS aaudio_test_connect(void *args)
{
    struct test_connect_params *params = args;
    AAudioStreamBuilder *builder = NULL;

    if (AAudio_createStreamBuilder(&builder) == AAUDIO_OK && builder) {
        AAudioStreamBuilder_delete(builder);
        TRACE("Priority_Preferred: AAudio available\n");
        params->priority = Priority_Preferred;
    } else {
        WARN("Priority_Unavailable: AAudio_createStreamBuilder failed\n");
        params->priority = Priority_Unavailable;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS aaudio_get_endpoint_ids(void *args)
{
    struct get_endpoint_ids_params *params = args;
    static const WCHAR dev_label[] = {
        'O','u','t',':',' ','A','n','d','r','o','i','d',' ','A','A','u','d','i','o',0
    };
    static const char dev_id[] = "aaudio:default";
    unsigned int name_bytes, dev_bytes, needed;

    if (params->flow != eRender) {
        /* Avoid requiring RECORD_AUDIO permission by reporting 0 capture devices. */
        params->num = 0;
        params->default_idx = 0;
        params->size = 0;
        params->result = S_OK;
        return STATUS_SUCCESS;
    }

    name_bytes = sizeof(dev_label);
    dev_bytes = (sizeof(dev_id) + 1) & ~1u;
    needed = (unsigned int)sizeof(*params->endpoints) + name_bytes + dev_bytes;

    params->num = 1;
    params->default_idx = 0;

    if (needed > params->size) {
        params->size = needed;
        params->result = HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
        return STATUS_SUCCESS;
    }

    params->endpoints[0].name = (unsigned int)sizeof(*params->endpoints);
    memcpy((char *)params->endpoints + params->endpoints[0].name, dev_label, name_bytes);
    params->endpoints[0].device = params->endpoints[0].name + name_bytes;
    memcpy((char *)params->endpoints + params->endpoints[0].device, dev_id, sizeof(dev_id));

    params->result = S_OK;
    return STATUS_SUCCESS;
}

static NTSTATUS aaudio_get_mix_format(void *args)
{
    struct get_mix_format_params *params = args;
    WAVEFORMATEXTENSIBLE *fmt = params->fmt;

    if (params->flow != eRender) {
        params->result = (params->flow == eCapture) ? AUDCLNT_E_DEVICE_INVALIDATED : E_UNEXPECTED;
        return STATUS_SUCCESS;
    }

    fmt->Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    fmt->Format.nChannels = 2;
    fmt->Format.nSamplesPerSec = 48000;
    fmt->Format.wBitsPerSample = 32;
    fmt->Format.nBlockAlign = (fmt->Format.wBitsPerSample * fmt->Format.nChannels) / 8;
    fmt->Format.nAvgBytesPerSec = fmt->Format.nSamplesPerSec * fmt->Format.nBlockAlign;
    fmt->Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
    fmt->Samples.wValidBitsPerSample = 32;
    fmt->dwChannelMask = get_channel_mask(2);
    fmt->SubFormat = KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;

    params->result = S_OK;
    return STATUS_SUCCESS;
}

static NTSTATUS aaudio_is_format_supported(void *args)
{
    struct is_format_supported_params *params = args;
    const WAVEFORMATEXTENSIBLE *fmtex = (const WAVEFORMATEXTENSIBLE *)params->fmt_in;

    if (params->flow != eRender) {
        params->result = AUDCLNT_E_DEVICE_INVALIDATED;
        return STATUS_SUCCESS;
    }

    if (!parse_wave_format(params->fmt_in, NULL)) {
        params->result = AUDCLNT_E_UNSUPPORTED_FORMAT;
        return STATUS_SUCCESS;
    }

    if (params->fmt_in->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
        fmtex->Samples.wValidBitsPerSample < params->fmt_in->wBitsPerSample) {
        params->result = S_FALSE;
        return STATUS_SUCCESS;
    }

    if (params->share == AUDCLNT_SHAREMODE_EXCLUSIVE &&
        params->fmt_in->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
        (fmtex->dwChannelMask == 0 || (fmtex->dwChannelMask & SPEAKER_RESERVED))) {
        params->result = S_FALSE;
        return STATUS_SUCCESS;
    }

    params->result = S_OK;
    return STATUS_SUCCESS;
}

static NTSTATUS aaudio_create_stream(void *args)
{
    struct create_stream_params *params = args;
    struct aaudio_stream *stream;
    enum sample_encoding enc;
    REFERENCE_TIME duration, period;
    SIZE_T size;
    int i;

    if (params->flow != eRender) {
        params->result = AUDCLNT_E_DEVICE_INVALIDATED;
        return STATUS_SUCCESS;
    }

    if (!parse_wave_format(params->fmt, &enc)) {
        params->result = AUDCLNT_E_UNSUPPORTED_FORMAT;
        return STATUS_SUCCESS;
    }

    stream = calloc(1, sizeof(*stream));
    if (!stream) {
        params->result = E_OUTOFMEMORY;
        return STATUS_SUCCESS;
    }

    pthread_mutex_init(&stream->lock, NULL);
    pthread_mutex_init(&stream->aaudio_lock, NULL);
    stream->flow = params->flow;
    stream->share = params->share;
    stream->flags = params->flags;
    stream->enc = enc;
    stream->in_channels = params->fmt->nChannels;
    stream->out_channels = (params->fmt->nChannels == 1) ? 1 : 2;
    for (i = 0; i < 8; i++)
        stream->volumes[i] = 1.0f;

    stream->fmt = clone_format(params->fmt);
    if (!stream->fmt) {
        params->result = E_OUTOFMEMORY;
        goto fail;
    }

    period = params->period ? params->period : def_period;
    if (period < min_period)
        period = min_period;
    stream->period = period;
    stream->period_frames = (UINT32)muldiv((int)params->fmt->nSamplesPerSec, (int)period, 10000000);
    if (stream->period_frames == 0)
        stream->period_frames = 1;

    duration = params->duration ? params->duration : period * 4;
    if (duration < period * 2)
        duration = period * 2;
    stream->bufsize_frames = (UINT32)muldiv((int)duration, (int)params->fmt->nSamplesPerSec, 10000000);
    if (params->share == AUDCLNT_SHAREMODE_EXCLUSIVE && stream->bufsize_frames > stream->period_frames)
        stream->bufsize_frames -= stream->bufsize_frames % stream->period_frames;
    if (stream->bufsize_frames < stream->period_frames * 2)
        stream->bufsize_frames = stream->period_frames * 2;

    size = (SIZE_T)stream->bufsize_frames * params->fmt->nBlockAlign;
    if (NtAllocateVirtualMemory(GetCurrentProcess(), (void **)&stream->local_buffer, zero_bits,
                                &size, MEM_COMMIT, PAGE_READWRITE)) {
        params->result = E_OUTOFMEMORY;
        goto fail;
    }

    params->result = open_aaudio_device(stream);
    if (FAILED(params->result))
        goto fail;

    *params->channel_count = params->fmt->nChannels;
    *params->stream = (stream_handle)(UINT_PTR)stream;
    params->result = S_OK;
    return STATUS_SUCCESS;

fail:
    if (stream->aaudio)
        AAudioStream_close(stream->aaudio);
    if (stream->local_buffer) {
        size = 0;
        NtFreeVirtualMemory(GetCurrentProcess(), (void **)&stream->local_buffer, &size, MEM_RELEASE);
    }
    pthread_mutex_destroy(&stream->aaudio_lock);
    pthread_mutex_destroy(&stream->lock);
    free(stream->fmt);
    free(stream);
    return STATUS_SUCCESS;
}

static NTSTATUS aaudio_release_stream(void *args)
{
    struct release_stream_params *params = args;
    struct aaudio_stream *stream = handle_get_stream(params->stream);
    HANDLE timer_thread;
    SIZE_T size;

    stream_lock(stream);
    stream->playing = FALSE;
    stream->please_quit = TRUE;
    timer_thread = stream->timer_thread;
    stream->timer_thread = NULL;
    stream_unlock(stream);

    /* Never hold stream->lock while stopping/closing AAudio (dataCallback uses stream->lock). */
    pthread_mutex_lock(&stream->aaudio_lock);
    if (stream->aaudio) {
        AAudioStream_requestStop(stream->aaudio);
        AAudioStream_close(stream->aaudio);
        stream->aaudio = NULL;
    }
    pthread_mutex_unlock(&stream->aaudio_lock);

    if (timer_thread) {
        NtWaitForSingleObject(timer_thread, FALSE, NULL);
        NtClose(timer_thread);
    }

    if (stream->local_buffer) {
        size = 0;
        NtFreeVirtualMemory(GetCurrentProcess(), (void **)&stream->local_buffer, &size, MEM_RELEASE);
    }
    if (stream->tmp_buffer) {
        size = 0;
        NtFreeVirtualMemory(GetCurrentProcess(), (void **)&stream->tmp_buffer, &size, MEM_RELEASE);
    }
    free(stream->fmt);
    pthread_mutex_destroy(&stream->aaudio_lock);
    pthread_mutex_destroy(&stream->lock);
    free(stream);

    params->result = S_OK;
    return STATUS_SUCCESS;
}

static NTSTATUS aaudio_start(void *args)
{
    struct start_params *params = args;
    struct aaudio_stream *stream = handle_get_stream(params->stream);
    static const WCHAR name[] = {'a','u','d','i','o','_','c','l','i','e','n','t','_','t','i','m','e','r',0};

    stream_lock(stream);
    if ((stream->flags & AUDCLNT_STREAMFLAGS_EVENTCALLBACK) && !stream->event)
        return unlock_result(stream, &params->result, AUDCLNT_E_EVENTHANDLE_NOT_SET);

    if (stream->playing)
        return unlock_result(stream, &params->result, AUDCLNT_E_NOT_STOPPED);

    stream->playing = TRUE;
    if (!stream->timer_thread)
        create_unix_thread(&stream->timer_thread, name, aaudio_timer_loop, stream);
    stream_unlock(stream);

    pthread_mutex_lock(&stream->aaudio_lock);
    if (__atomic_load_n(&stream->disconnected, __ATOMIC_ACQUIRE) && stream->aaudio) {
        AAudioStream_requestStop(stream->aaudio);
        AAudioStream_close(stream->aaudio);
        stream->aaudio = NULL;
        __atomic_store_n(&stream->disconnected, 0, __ATOMIC_RELEASE);
    }
    if (!stream->aaudio)
        open_aaudio_device(stream);
    if (stream->aaudio) {
        aaudio_result_t rc = AAudioStream_requestStart(stream->aaudio);
        if (rc != AAUDIO_OK)
            WARN("AAudioStream_requestStart failed: %d (%s)\n", rc, AAudio_convertResultToText(rc));
    }
    pthread_mutex_unlock(&stream->aaudio_lock);

    params->result = S_OK;
    return STATUS_SUCCESS;
}

static NTSTATUS aaudio_stop(void *args)
{
    struct stop_params *params = args;
    struct aaudio_stream *stream = handle_get_stream(params->stream);

    stream_lock(stream);
    if (!stream->playing)
        return unlock_result(stream, &params->result, S_FALSE);
    stream->playing = FALSE;
    stream_unlock(stream);

    pthread_mutex_lock(&stream->aaudio_lock);
    if (stream->aaudio)
        AAudioStream_requestStop(stream->aaudio);
    pthread_mutex_unlock(&stream->aaudio_lock);

    params->result = S_OK;
    return STATUS_SUCCESS;
}

static NTSTATUS aaudio_reset(void *args)
{
    struct reset_params *params = args;
    struct aaudio_stream *stream = handle_get_stream(params->stream);

    stream_lock(stream);
    if (stream->playing)
        return unlock_result(stream, &params->result, AUDCLNT_E_NOT_STOPPED);
    if (stream->getbuf_last)
        return unlock_result(stream, &params->result, AUDCLNT_E_BUFFER_OPERATION_PENDING);

    stream->written_frames = 0;
    stream->last_pos_frames = 0;
    stream->held_frames = 0;
    stream->lcl_offs_frames = 0;

    return unlock_result(stream, &params->result, S_OK);
}

static NTSTATUS aaudio_get_render_buffer(void *args)
{
    struct get_render_buffer_params *params = args;
    struct aaudio_stream *stream = handle_get_stream(params->stream);
    UINT32 write_pos, frames = params->frames;
    BYTE **data = params->data;
    SIZE_T size;

    stream_lock(stream);

    if (stream->getbuf_last)
        return unlock_result(stream, &params->result, AUDCLNT_E_OUT_OF_ORDER);
    if (!frames)
        return unlock_result(stream, &params->result, S_OK);
    if (stream->held_frames + frames > stream->bufsize_frames)
        return unlock_result(stream, &params->result, AUDCLNT_E_BUFFER_TOO_LARGE);

    write_pos = (stream->lcl_offs_frames + stream->held_frames) % stream->bufsize_frames;
    if (write_pos + frames > stream->bufsize_frames) {
        if (stream->tmp_buffer_frames < frames) {
            if (stream->tmp_buffer) {
                size = 0;
                NtFreeVirtualMemory(GetCurrentProcess(), (void **)&stream->tmp_buffer, &size, MEM_RELEASE);
                stream->tmp_buffer = NULL;
            }
            size = (SIZE_T)frames * stream->fmt->Format.nBlockAlign;
            if (NtAllocateVirtualMemory(GetCurrentProcess(), (void **)&stream->tmp_buffer, zero_bits,
                                        &size, MEM_COMMIT, PAGE_READWRITE)) {
                stream->tmp_buffer_frames = 0;
                return unlock_result(stream, &params->result, E_OUTOFMEMORY);
            }
            stream->tmp_buffer_frames = frames;
        }
        *data = stream->tmp_buffer;
        stream->getbuf_last = -(INT32)frames;
    } else {
        *data = stream->local_buffer + (size_t)write_pos * stream->fmt->Format.nBlockAlign;
        stream->getbuf_last = (INT32)frames;
    }

    silence_buffer(stream, *data, frames);
    return unlock_result(stream, &params->result, S_OK);
}

static void wrap_buffer(struct aaudio_stream *stream, BYTE *buffer, UINT32 written_frames)
{
    UINT32 write_offs = (stream->lcl_offs_frames + stream->held_frames) % stream->bufsize_frames;
    UINT32 chunk_frames = stream->bufsize_frames - write_offs;
    size_t align = stream->fmt->Format.nBlockAlign;
    size_t chunk_bytes = (size_t)chunk_frames * align;
    size_t written_bytes = (size_t)written_frames * align;

    if (written_bytes <= chunk_bytes) {
        memcpy(stream->local_buffer + (size_t)write_offs * align, buffer, written_bytes);
    } else {
        memcpy(stream->local_buffer + (size_t)write_offs * align, buffer, chunk_bytes);
        memcpy(stream->local_buffer, buffer + chunk_bytes, written_bytes - chunk_bytes);
    }
}

static NTSTATUS aaudio_release_render_buffer(void *args)
{
    struct release_render_buffer_params *params = args;
    struct aaudio_stream *stream = handle_get_stream(params->stream);
    UINT32 written_frames = params->written_frames;
    UINT32 allowed;
    BYTE *buffer;

    stream_lock(stream);

    if (!written_frames) {
        stream->getbuf_last = 0;
        return unlock_result(stream, &params->result, S_OK);
    }
    if (!stream->getbuf_last)
        return unlock_result(stream, &params->result, AUDCLNT_E_OUT_OF_ORDER);

    allowed = (UINT32)(stream->getbuf_last >= 0 ? stream->getbuf_last : -stream->getbuf_last);
    if (written_frames > allowed)
        return unlock_result(stream, &params->result, AUDCLNT_E_INVALID_SIZE);

    if (stream->getbuf_last >= 0) {
        buffer = stream->local_buffer + (size_t)stream->fmt->Format.nBlockAlign *
                 ((stream->lcl_offs_frames + stream->held_frames) % stream->bufsize_frames);
    } else {
        buffer = stream->tmp_buffer;
    }

    if (params->flags & AUDCLNT_BUFFERFLAGS_SILENT)
        silence_buffer(stream, buffer, written_frames);

    if (stream->getbuf_last < 0)
        wrap_buffer(stream, buffer, written_frames);

    stream->held_frames += written_frames;
    stream->written_frames += written_frames;
    stream->getbuf_last = 0;

    return unlock_result(stream, &params->result, S_OK);
}

static NTSTATUS aaudio_get_capture_buffer(void *args)
{
    struct get_capture_buffer_params *params = args;
    params->result = AUDCLNT_E_DEVICE_INVALIDATED;
    return STATUS_SUCCESS;
}

static NTSTATUS aaudio_release_capture_buffer(void *args)
{
    struct release_capture_buffer_params *params = args;
    params->result = AUDCLNT_E_DEVICE_INVALIDATED;
    return STATUS_SUCCESS;
}

static NTSTATUS aaudio_get_device_period(void *args)
{
    struct get_device_period_params *params = args;
    if (params->def_period) *params->def_period = def_period;
    if (params->min_period) *params->min_period = min_period;
    params->result = S_OK;
    return STATUS_SUCCESS;
}

static NTSTATUS aaudio_get_buffer_size(void *args)
{
    struct get_buffer_size_params *params = args;
    struct aaudio_stream *stream = handle_get_stream(params->stream);
    stream_lock(stream);
    *params->frames = stream->bufsize_frames;
    return unlock_result(stream, &params->result, S_OK);
}

static NTSTATUS aaudio_get_latency(void *args)
{
    struct get_latency_params *params = args;
    struct aaudio_stream *stream = handle_get_stream(params->stream);
    stream_lock(stream);
    *params->latency = stream->period + 6666;
    return unlock_result(stream, &params->result, S_OK);
}

static NTSTATUS aaudio_get_current_padding(void *args)
{
    struct get_current_padding_params *params = args;
    struct aaudio_stream *stream = handle_get_stream(params->stream);
    stream_lock(stream);
    *params->padding = stream->held_frames;
    return unlock_result(stream, &params->result, S_OK);
}

static NTSTATUS aaudio_get_next_packet_size(void *args)
{
    struct get_next_packet_size_params *params = args;
    struct aaudio_stream *stream = handle_get_stream(params->stream);
    stream_lock(stream);
    *params->frames = stream->held_frames < stream->period_frames ? 0 : stream->period_frames;
    return unlock_result(stream, &params->result, S_OK);
}

static NTSTATUS aaudio_get_frequency(void *args)
{
    struct get_frequency_params *params = args;
    struct aaudio_stream *stream = handle_get_stream(params->stream);
    stream_lock(stream);
    if (stream->share == AUDCLNT_SHAREMODE_SHARED)
        *params->freq = (UINT64)stream->fmt->Format.nSamplesPerSec * stream->fmt->Format.nBlockAlign;
    else
        *params->freq = stream->fmt->Format.nSamplesPerSec;
    return unlock_result(stream, &params->result, S_OK);
}

static NTSTATUS aaudio_get_position(void *args)
{
    struct get_position_params *params = args;
    struct aaudio_stream *stream = handle_get_stream(params->stream);
    UINT64 pos;

    if (params->device) {
        params->result = E_NOTIMPL;
        return STATUS_SUCCESS;
    }

    stream_lock(stream);
    pos = stream->written_frames - stream->held_frames;
    if (pos < stream->last_pos_frames)
        pos = stream->last_pos_frames;
    stream->last_pos_frames = pos;

    if (stream->share == AUDCLNT_SHAREMODE_SHARED)
        pos *= stream->fmt->Format.nBlockAlign;
    *params->pos = pos;

    if (params->qpctime) {
        LARGE_INTEGER stamp;
        NtQueryPerformanceCounter(&stamp, NULL);
        *params->qpctime = stamp.QuadPart;
    }
    return unlock_result(stream, &params->result, S_OK);
}

static NTSTATUS aaudio_set_volumes(void *args)
{
    struct set_volumes_params *params = args;
    struct aaudio_stream *stream = handle_get_stream(params->stream);
    UINT32 i;

    stream_lock(stream);
    stream->mute = (params->master_volume == 0.0f);
    for (i = 0; i < stream->in_channels && i < 8; i++) {
        float cv = params->volumes ? params->volumes[i] : 1.0f;
        float sv = params->session_volumes ? params->session_volumes[i] : 1.0f;
        stream->volumes[i] = params->master_volume * cv * sv;
    }
    stream_unlock(stream);
    return STATUS_SUCCESS;
}

static NTSTATUS aaudio_set_event_handle(void *args)
{
    struct set_event_handle_params *params = args;
    struct aaudio_stream *stream = handle_get_stream(params->stream);

    stream_lock(stream);
    if (!(stream->flags & AUDCLNT_STREAMFLAGS_EVENTCALLBACK))
        return unlock_result(stream, &params->result, AUDCLNT_E_EVENTHANDLE_NOT_EXPECTED);
    if (stream->event)
        return unlock_result(stream, &params->result, HRESULT_FROM_WIN32(ERROR_INVALID_NAME));
    stream->event = params->event;
    return unlock_result(stream, &params->result, S_OK);
}

static NTSTATUS aaudio_is_started(void *args)
{
    struct is_started_params *params = args;
    struct aaudio_stream *stream = handle_get_stream(params->stream);
    stream_lock(stream);
    return unlock_result(stream, &params->result, stream->playing ? S_OK : S_FALSE);
}

static NTSTATUS aaudio_get_prop_value(void *args)
{
    struct get_prop_value_params *params = args;
    params->result = E_NOTIMPL;
    return STATUS_SUCCESS;
}

static NTSTATUS aaudio_midi_out_message(void *args)
{
    struct midi_out_message_params *params = args;
    params->notify->send_notify = FALSE;
    switch (params->msg) {
    case DRVM_INIT:
    case DRVM_EXIT:
    case DRVM_ENABLE:
    case DRVM_DISABLE:
    case MODM_GETNUMDEVS:
        *params->err = 0;
        break;
    default:
        *params->err = MMSYSERR_NOTSUPPORTED;
        break;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS aaudio_midi_in_message(void *args)
{
    struct midi_in_message_params *params = args;
    params->notify->send_notify = FALSE;
    switch (params->msg) {
    case DRVM_INIT:
    case DRVM_EXIT:
    case DRVM_ENABLE:
    case DRVM_DISABLE:
    case MIDM_GETNUMDEVS:
        *params->err = 0;
        break;
    default:
        *params->err = MMSYSERR_NOTSUPPORTED;
        break;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS aaudio_midi_notify_wait(void *args)
{
    struct midi_notify_wait_params *params = args;
    *params->quit = TRUE;
    return STATUS_SUCCESS;
}

static NTSTATUS aaudio_aux_message(void *args)
{
    struct aux_message_params *params = args;
    switch (params->msg) {
    case DRVM_INIT:
    case DRVM_EXIT:
    case DRVM_ENABLE:
    case DRVM_DISABLE:
    case AUXDM_GETNUMDEVS:
        *params->err = 0;
        break;
    default:
        *params->err = MMSYSERR_NOTSUPPORTED;
        break;
    }
    return STATUS_SUCCESS;
}

DECLSPEC_EXPORT const unixlib_entry_t __wine_unix_call_funcs[] = {
    aaudio_not_implemented,        /* process_attach */
    aaudio_not_implemented,        /* process_detach */
    aaudio_not_implemented,        /* main_loop_start */
    aaudio_not_implemented,        /* main_loop_stop */
    aaudio_get_endpoint_ids,       /* get_endpoint_ids */
    aaudio_create_stream,          /* create_stream */
    aaudio_release_stream,         /* release_stream */
    aaudio_start,                  /* start */
    aaudio_stop,                   /* stop */
    aaudio_reset,                  /* reset */
    aaudio_get_render_buffer,      /* get_render_buffer */
    aaudio_release_render_buffer,  /* release_render_buffer */
    aaudio_get_capture_buffer,     /* get_capture_buffer */
    aaudio_release_capture_buffer, /* release_capture_buffer */
    aaudio_is_format_supported,    /* is_format_supported */
    aaudio_not_implemented,        /* get_loopback_capture_device */
    aaudio_get_mix_format,         /* get_mix_format */
    aaudio_get_device_period,      /* get_device_period */
    aaudio_get_buffer_size,        /* get_buffer_size */
    aaudio_get_latency,            /* get_latency */
    aaudio_get_current_padding,    /* get_current_padding */
    aaudio_get_next_packet_size,   /* get_next_packet_size */
    aaudio_get_frequency,          /* get_frequency */
    aaudio_get_position,           /* get_position */
    aaudio_set_volumes,            /* set_volumes */
    aaudio_set_event_handle,       /* set_event_handle */
    aaudio_not_implemented,        /* set_sample_rate */
    aaudio_test_connect,           /* test_connect */
    aaudio_is_started,             /* is_started */
    aaudio_get_prop_value,         /* get_prop_value */
    aaudio_not_implemented,        /* midi_get_driver */
    aaudio_not_implemented,        /* midi_init */
    aaudio_not_implemented,        /* midi_release */
    aaudio_midi_out_message,       /* midi_out_message */
    aaudio_midi_in_message,        /* midi_in_message */
    aaudio_midi_notify_wait,       /* midi_notify_wait */
    aaudio_aux_message,            /* aux_message */
};

C_ASSERT(ARRAYSIZE(__wine_unix_call_funcs) == funcs_count);

#ifdef _WIN64

typedef UINT PTR32;

static NTSTATUS aaudio_wow64_process_attach(void *args)
{
    SYSTEM_BASIC_INFORMATION info;
    (void)args;
    NtQuerySystemInformation(SystemEmulationBasicInformation, &info, sizeof(info), NULL);
    zero_bits = (ULONG_PTR)info.HighestUserAddress | 0x7fffffff;
    return STATUS_SUCCESS;
}

static NTSTATUS aaudio_wow64_test_connect(void *args)
{
    struct {
        PTR32 name;
        enum driver_priority priority;
    } *params32 = args;
    struct test_connect_params params = {
        .name = ULongToPtr(params32->name),
    };
    aaudio_test_connect(&params);
    params32->priority = params.priority;
    return STATUS_SUCCESS;
}

static NTSTATUS aaudio_wow64_get_endpoint_ids(void *args)
{
    struct {
        EDataFlow flow;
        PTR32 endpoints;
        unsigned int size;
        HRESULT result;
        unsigned int num;
        unsigned int default_idx;
    } *params32 = args;
    struct get_endpoint_ids_params params = {
        .flow = params32->flow,
        .endpoints = ULongToPtr(params32->endpoints),
        .size = params32->size,
    };
    aaudio_get_endpoint_ids(&params);
    params32->size = params.size;
    params32->result = params.result;
    params32->num = params.num;
    params32->default_idx = params.default_idx;
    return STATUS_SUCCESS;
}

static NTSTATUS aaudio_wow64_create_stream(void *args)
{
    struct {
        PTR32 name;
        PTR32 device;
        EDataFlow flow;
        AUDCLNT_SHAREMODE share;
        UINT flags;
        REFERENCE_TIME duration;
        REFERENCE_TIME period;
        PTR32 fmt;
        HRESULT result;
        PTR32 channel_count;
        PTR32 stream;
    } *params32 = args;
    struct create_stream_params params = {
        .name = ULongToPtr(params32->name),
        .device = ULongToPtr(params32->device),
        .flow = params32->flow,
        .share = params32->share,
        .flags = params32->flags,
        .duration = params32->duration,
        .period = params32->period,
        .fmt = ULongToPtr(params32->fmt),
        .channel_count = ULongToPtr(params32->channel_count),
        .stream = ULongToPtr(params32->stream),
    };
    aaudio_create_stream(&params);
    params32->result = params.result;
    return STATUS_SUCCESS;
}

static NTSTATUS aaudio_wow64_release_stream(void *args)
{
    struct {
        stream_handle stream;
        HRESULT result;
    } *params32 = args;
    struct release_stream_params params = {
        .stream = params32->stream,
    };
    aaudio_release_stream(&params);
    params32->result = params.result;
    return STATUS_SUCCESS;
}

static NTSTATUS aaudio_wow64_get_render_buffer(void *args)
{
    struct {
        stream_handle stream;
        UINT32 frames;
        HRESULT result;
        PTR32 data;
    } *params32 = args;
    BYTE *data = NULL;
    struct get_render_buffer_params params = {
        .stream = params32->stream,
        .frames = params32->frames,
        .data = &data,
    };
    aaudio_get_render_buffer(&params);
    params32->result = params.result;
    *(unsigned int *)ULongToPtr(params32->data) = PtrToUlong(data);
    return STATUS_SUCCESS;
}

static NTSTATUS aaudio_wow64_get_capture_buffer(void *args)
{
    struct {
        stream_handle stream;
        HRESULT result;
        PTR32 data;
        PTR32 frames;
        PTR32 flags;
        PTR32 devpos;
        PTR32 qpcpos;
    } *params32 = args;
    BYTE *data = NULL;
    struct get_capture_buffer_params params = {
        .stream = params32->stream,
        .data = &data,
        .frames = ULongToPtr(params32->frames),
        .flags = ULongToPtr(params32->flags),
        .devpos = ULongToPtr(params32->devpos),
        .qpcpos = ULongToPtr(params32->qpcpos),
    };
    aaudio_get_capture_buffer(&params);
    params32->result = params.result;
    if (params32->data)
        *(unsigned int *)ULongToPtr(params32->data) = PtrToUlong(data);
    return STATUS_SUCCESS;
}

static NTSTATUS aaudio_wow64_is_format_supported(void *args)
{
    struct {
        PTR32 device;
        EDataFlow flow;
        AUDCLNT_SHAREMODE share;
        PTR32 fmt_in;
        HRESULT result;
    } *params32 = args;
    struct is_format_supported_params params = {
        .device = ULongToPtr(params32->device),
        .flow = params32->flow,
        .share = params32->share,
        .fmt_in = ULongToPtr(params32->fmt_in),
    };
    aaudio_is_format_supported(&params);
    params32->result = params.result;
    return STATUS_SUCCESS;
}

static NTSTATUS aaudio_wow64_get_mix_format(void *args)
{
    struct {
        PTR32 device;
        EDataFlow flow;
        PTR32 fmt;
        HRESULT result;
    } *params32 = args;
    struct get_mix_format_params params = {
        .device = ULongToPtr(params32->device),
        .flow = params32->flow,
        .fmt = ULongToPtr(params32->fmt),
    };
    aaudio_get_mix_format(&params);
    params32->result = params.result;
    return STATUS_SUCCESS;
}

static NTSTATUS aaudio_wow64_get_device_period(void *args)
{
    struct {
        PTR32 device;
        EDataFlow flow;
        HRESULT result;
        PTR32 def_period;
        PTR32 min_period;
    } *params32 = args;
    struct get_device_period_params params = {
        .device = ULongToPtr(params32->device),
        .flow = params32->flow,
        .def_period = ULongToPtr(params32->def_period),
        .min_period = ULongToPtr(params32->min_period),
    };
    aaudio_get_device_period(&params);
    params32->result = params.result;
    return STATUS_SUCCESS;
}

static NTSTATUS aaudio_wow64_get_buffer_size(void *args)
{
    struct {
        stream_handle stream;
        HRESULT result;
        PTR32 frames;
    } *params32 = args;
    struct get_buffer_size_params params = {
        .stream = params32->stream,
        .frames = ULongToPtr(params32->frames),
    };
    aaudio_get_buffer_size(&params);
    params32->result = params.result;
    return STATUS_SUCCESS;
}

static NTSTATUS aaudio_wow64_get_latency(void *args)
{
    struct {
        stream_handle stream;
        HRESULT result;
        PTR32 latency;
    } *params32 = args;
    struct get_latency_params params = {
        .stream = params32->stream,
        .latency = ULongToPtr(params32->latency),
    };
    aaudio_get_latency(&params);
    params32->result = params.result;
    return STATUS_SUCCESS;
}

static NTSTATUS aaudio_wow64_get_current_padding(void *args)
{
    struct {
        stream_handle stream;
        HRESULT result;
        PTR32 padding;
    } *params32 = args;
    struct get_current_padding_params params = {
        .stream = params32->stream,
        .padding = ULongToPtr(params32->padding),
    };
    aaudio_get_current_padding(&params);
    params32->result = params.result;
    return STATUS_SUCCESS;
}

static NTSTATUS aaudio_wow64_get_next_packet_size(void *args)
{
    struct {
        stream_handle stream;
        HRESULT result;
        PTR32 frames;
    } *params32 = args;
    struct get_next_packet_size_params params = {
        .stream = params32->stream,
        .frames = ULongToPtr(params32->frames),
    };
    aaudio_get_next_packet_size(&params);
    params32->result = params.result;
    return STATUS_SUCCESS;
}

static NTSTATUS aaudio_wow64_get_frequency(void *args)
{
    struct {
        stream_handle stream;
        HRESULT result;
        PTR32 freq;
    } *params32 = args;
    struct get_frequency_params params = {
        .stream = params32->stream,
        .freq = ULongToPtr(params32->freq),
    };
    aaudio_get_frequency(&params);
    params32->result = params.result;
    return STATUS_SUCCESS;
}

static NTSTATUS aaudio_wow64_get_position(void *args)
{
    struct {
        stream_handle stream;
        BOOL device;
        HRESULT result;
        PTR32 pos;
        PTR32 qpctime;
    } *params32 = args;
    struct get_position_params params = {
        .stream = params32->stream,
        .device = params32->device,
        .pos = ULongToPtr(params32->pos),
        .qpctime = ULongToPtr(params32->qpctime),
    };
    aaudio_get_position(&params);
    params32->result = params.result;
    return STATUS_SUCCESS;
}

static NTSTATUS aaudio_wow64_set_volumes(void *args)
{
    struct {
        stream_handle stream;
        float master_volume;
        PTR32 volumes;
        PTR32 session_volumes;
    } *params32 = args;
    struct set_volumes_params params = {
        .stream = params32->stream,
        .master_volume = params32->master_volume,
        .volumes = ULongToPtr(params32->volumes),
        .session_volumes = ULongToPtr(params32->session_volumes),
    };
    return aaudio_set_volumes(&params);
}

static NTSTATUS aaudio_wow64_set_event_handle(void *args)
{
    struct {
        stream_handle stream;
        PTR32 event;
        HRESULT result;
    } *params32 = args;
    struct set_event_handle_params params = {
        .stream = params32->stream,
        .event = ULongToHandle(params32->event),
    };
    aaudio_set_event_handle(&params);
    params32->result = params.result;
    return STATUS_SUCCESS;
}

static NTSTATUS aaudio_wow64_get_prop_value(void *args)
{
    struct get_prop_value_params params;
    struct {
        PTR32 device;
        EDataFlow flow;
        PTR32 guid;
        PTR32 prop;
        HRESULT result;
        PTR32 value;
        PTR32 buffer;
        PTR32 buffer_size;
    } *params32 = args;
    (void)params;
    params32->result = E_NOTIMPL;
    return STATUS_SUCCESS;
}

static NTSTATUS aaudio_wow64_midi_out_message(void *args)
{
    struct {
        UINT dev_id;
        UINT msg;
        UINT user;
        UINT param_1;
        UINT param_2;
        PTR32 err;
        PTR32 notify;
    } *params32 = args;
    struct notify_context notify;
    struct midi_out_message_params params = {
        .dev_id = params32->dev_id,
        .msg = params32->msg,
        .user = params32->user,
        .param_1 = params32->param_1,
        .param_2 = params32->param_2,
        .err = ULongToPtr(params32->err),
        .notify = &notify,
    };
    if (params32->notify)
        *(BOOL *)ULongToPtr(params32->notify) = FALSE;
    return aaudio_midi_out_message(&params);
}

static NTSTATUS aaudio_wow64_midi_in_message(void *args)
{
    struct {
        UINT dev_id;
        UINT msg;
        UINT user;
        UINT param_1;
        UINT param_2;
        PTR32 err;
        PTR32 notify;
    } *params32 = args;
    struct notify_context notify;
    struct midi_in_message_params params = {
        .dev_id = params32->dev_id,
        .msg = params32->msg,
        .user = params32->user,
        .param_1 = params32->param_1,
        .param_2 = params32->param_2,
        .err = ULongToPtr(params32->err),
        .notify = &notify,
    };
    if (params32->notify)
        *(BOOL *)ULongToPtr(params32->notify) = FALSE;
    return aaudio_midi_in_message(&params);
}

static NTSTATUS aaudio_wow64_midi_notify_wait(void *args)
{
    struct {
        PTR32 quit;
        PTR32 notify;
    } *params32 = args;
    if (params32->quit)
        *(BOOL *)ULongToPtr(params32->quit) = TRUE;
    return STATUS_SUCCESS;
}

static NTSTATUS aaudio_wow64_aux_message(void *args)
{
    struct {
        UINT dev_id;
        UINT msg;
        UINT user;
        UINT param_1;
        UINT param_2;
        PTR32 err;
    } *params32 = args;
    struct aux_message_params params = {
        .dev_id = params32->dev_id,
        .msg = params32->msg,
        .user = params32->user,
        .param_1 = params32->param_1,
        .param_2 = params32->param_2,
        .err = ULongToPtr(params32->err),
    };
    return aaudio_aux_message(&params);
}

DECLSPEC_EXPORT const unixlib_entry_t __wine_unix_call_wow64_funcs[] = {
    aaudio_wow64_process_attach,
    aaudio_not_implemented,
    aaudio_not_implemented,
    aaudio_not_implemented,
    aaudio_wow64_get_endpoint_ids,
    aaudio_wow64_create_stream,
    aaudio_wow64_release_stream,
    aaudio_start,
    aaudio_stop,
    aaudio_reset,
    aaudio_wow64_get_render_buffer,
    aaudio_release_render_buffer,
    aaudio_wow64_get_capture_buffer,
    aaudio_release_capture_buffer,
    aaudio_wow64_is_format_supported,
    aaudio_not_implemented,
    aaudio_wow64_get_mix_format,
    aaudio_wow64_get_device_period,
    aaudio_wow64_get_buffer_size,
    aaudio_wow64_get_latency,
    aaudio_wow64_get_current_padding,
    aaudio_wow64_get_next_packet_size,
    aaudio_wow64_get_frequency,
    aaudio_wow64_get_position,
    aaudio_wow64_set_volumes,
    aaudio_wow64_set_event_handle,
    aaudio_not_implemented,
    aaudio_wow64_test_connect,
    aaudio_is_started,
    aaudio_wow64_get_prop_value,
    aaudio_not_implemented,
    aaudio_not_implemented,
    aaudio_not_implemented,
    aaudio_wow64_midi_out_message,
    aaudio_wow64_midi_in_message,
    aaudio_wow64_midi_notify_wait,
    aaudio_wow64_aux_message,
};

C_ASSERT(ARRAYSIZE(__wine_unix_call_wow64_funcs) == funcs_count);

#endif /* _WIN64 */
