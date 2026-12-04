#include "quick_look_media.h"

#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mmsystem.h>
#include <objbase.h>
#include <propidl.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

namespace {

/* 动态加载系统 Media Foundation 与 WinMM，缺失时安全降级且不增加硬性依赖 */
using FnMFStartup = HRESULT (STDAPICALLTYPE *)(ULONG, DWORD);
using FnMFShutdown = HRESULT (STDAPICALLTYPE *)(void);
using FnMFCreateAttributes = HRESULT (STDAPICALLTYPE *)(IMFAttributes **, UINT32);
using FnMFCreateMediaType = HRESULT (STDAPICALLTYPE *)(IMFMediaType **);
using FnMFCreateSourceReaderFromURL = HRESULT (STDAPICALLTYPE *)(LPCWSTR, IMFAttributes *, IMFSourceReader **);

using FnWaveOutOpen = MMRESULT (WINAPI *)(LPHWAVEOUT, UINT, LPCWAVEFORMATEX, DWORD_PTR, DWORD_PTR, DWORD);
using FnWaveOutPrepareHeader = MMRESULT (WINAPI *)(HWAVEOUT, LPWAVEHDR, UINT);
using FnWaveOutUnprepareHeader = MMRESULT (WINAPI *)(HWAVEOUT, LPWAVEHDR, UINT);
using FnWaveOutWrite = MMRESULT (WINAPI *)(HWAVEOUT, LPWAVEHDR, UINT);
using FnWaveOutReset = MMRESULT (WINAPI *)(HWAVEOUT);
using FnWaveOutPause = MMRESULT (WINAPI *)(HWAVEOUT);
using FnWaveOutRestart = MMRESULT (WINAPI *)(HWAVEOUT);
using FnWaveOutClose = MMRESULT (WINAPI *)(HWAVEOUT);
using FnWaveOutSetVolume = MMRESULT (WINAPI *)(HWAVEOUT, DWORD);

template<typename T>
T sym(HMODULE mod, const char *name)
{
    return mod ? reinterpret_cast<T>(reinterpret_cast<void *>(GetProcAddress(mod, name))) : nullptr;
}

/* 避免链接 mfplat.lib / mfuuid.lib，直接定义必要的标准 GUID 常量 */
constexpr GUID kMF_MT_MAJOR_TYPE = { 0x48eba18e, 0xf8c9, 0x4687, { 0xbf, 0x11, 0x0a, 0x74, 0xc9, 0xf9, 0x6a, 0x8f } };
constexpr GUID kMF_MT_SUBTYPE = { 0xf7e34c9a, 0x42e8, 0x4714, { 0xb7, 0x4b, 0xcb, 0x29, 0xd7, 0x2c, 0x35, 0xe5 } };
constexpr GUID kMF_MT_FRAME_SIZE = { 0x1652c33d, 0xd6b2, 0x4012, { 0xb8, 0x34, 0x72, 0x03, 0x08, 0x49, 0xa3, 0x7d } };
constexpr GUID kMF_MT_DEFAULT_STRIDE = { 0x644b4e48, 0x1e02, 0x4516, { 0xb0, 0xeb, 0xc0, 0x1c, 0xa9, 0xd4, 0x9a, 0xc6 } };
constexpr GUID kMF_MT_AUDIO_NUM_CHANNELS = { 0x37e48bf5, 0x645e, 0x4c5b, { 0x89, 0xde, 0xad, 0xa9, 0xe2, 0x9b, 0x69, 0x6a } };
constexpr GUID kMF_MT_AUDIO_SAMPLES_PER_SECOND = { 0x5faeeae7, 0x0290, 0x4c31, { 0x9e, 0x8a, 0xc5, 0x34, 0xf6, 0x8d, 0x9d, 0xba } };
constexpr GUID kMF_MT_AUDIO_BITS_PER_SAMPLE = { 0xf2deb57f, 0x40fa, 0x4764, { 0xaa, 0x33, 0xed, 0x4f, 0x2d, 0x1f, 0xf6, 0x69 } };
constexpr GUID kMF_PD_DURATION = { 0x6c990d33, 0xbb8e, 0x477a, { 0x85, 0x98, 0xd5, 0x5d, 0x96, 0xf3, 0x1c, 0x08 } };
constexpr GUID kMF_SOURCE_READER_ENABLE_VIDEO_PROCESSING = { 0xfb394f3d, 0xccf1, 0x42ee, { 0xbb, 0xb3, 0xf9, 0xb8, 0x45, 0xd5, 0x68, 0x1d } };

constexpr GUID kMFMediaType_Audio = { 0x73647561, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };
constexpr GUID kMFMediaType_Video = { 0x73646976, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };
constexpr GUID kMFAudioFormat_PCM = { 0x00000001, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };
constexpr GUID kMFVideoFormat_RGB32 = { 0x00000016, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };

struct MediaDlls {
    HMODULE mfplat = nullptr;
    HMODULE mfreadwrite = nullptr;
    HMODULE winmm = nullptr;
    FnMFStartup mf_startup = nullptr;
    FnMFShutdown mf_shutdown = nullptr;
    FnMFCreateAttributes mf_create_attributes = nullptr;
    FnMFCreateMediaType mf_create_media_type = nullptr;
    FnMFCreateSourceReaderFromURL mf_create_reader = nullptr;

    FnWaveOutOpen wave_open = nullptr;
    FnWaveOutPrepareHeader wave_prepare = nullptr;
    FnWaveOutUnprepareHeader wave_unprepare = nullptr;
    FnWaveOutWrite wave_write = nullptr;
    FnWaveOutReset wave_reset = nullptr;
    FnWaveOutPause wave_pause = nullptr;
    FnWaveOutRestart wave_restart = nullptr;
    FnWaveOutClose wave_close = nullptr;
    FnWaveOutSetVolume wave_set_volume = nullptr;

    bool load()
    {
        mfplat = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        mfreadwrite = LoadLibraryExW(L"mfreadwrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        winmm = LoadLibraryExW(L"winmm.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        mf_startup = sym<FnMFStartup>(mfplat, "MFStartup");
        mf_shutdown = sym<FnMFShutdown>(mfplat, "MFShutdown");
        mf_create_attributes = sym<FnMFCreateAttributes>(mfplat, "MFCreateAttributes");
        mf_create_media_type = sym<FnMFCreateMediaType>(mfplat, "MFCreateMediaType");
        mf_create_reader = sym<FnMFCreateSourceReaderFromURL>(mfreadwrite, "MFCreateSourceReaderFromURL");

        wave_open = sym<FnWaveOutOpen>(winmm, "waveOutOpen");
        wave_prepare = sym<FnWaveOutPrepareHeader>(winmm, "waveOutPrepareHeader");
        wave_unprepare = sym<FnWaveOutUnprepareHeader>(winmm, "waveOutUnprepareHeader");
        wave_write = sym<FnWaveOutWrite>(winmm, "waveOutWrite");
        wave_reset = sym<FnWaveOutReset>(winmm, "waveOutReset");
        wave_pause = sym<FnWaveOutPause>(winmm, "waveOutPause");
        wave_restart = sym<FnWaveOutRestart>(winmm, "waveOutRestart");
        wave_close = sym<FnWaveOutClose>(winmm, "waveOutClose");
        wave_set_volume = sym<FnWaveOutSetVolume>(winmm, "waveOutSetVolume");

        return mf_startup && mf_shutdown && mf_create_attributes && mf_create_media_type && mf_create_reader;
    }

    bool has_wave() const
    {
        return wave_open && wave_prepare && wave_unprepare && wave_write &&
            wave_reset && wave_pause && wave_restart && wave_close && wave_set_volume;
    }

    ~MediaDlls()
    {
        if (mfreadwrite) FreeLibrary(mfreadwrite);
        if (mfplat) FreeLibrary(mfplat);
        if (winmm) FreeLibrary(winmm);
    }
};

constexpr int kWaveSlots = 8;

struct WaveSlot {
    WAVEHDR header = {};
    BYTE *data = nullptr;
    size_t cap = 0;
    bool prepared = false;
    bool in_flight = false;
};

struct WaveOutput {
    const MediaDlls *dlls = nullptr;
    HWAVEOUT handle = nullptr;
    WaveSlot slots[kWaveSlots];
    bool paused = false;

    bool open(const MediaDlls *d, UINT sample_rate, UINT channels)
    {
        dlls = d;
        if (!dlls || !dlls->has_wave() || !sample_rate || !channels) return false;
        WAVEFORMATEX fmt = {};
        fmt.wFormatTag = WAVE_FORMAT_PCM;
        fmt.nChannels = static_cast<WORD>(channels > 2 ? 2 : channels);
        fmt.nSamplesPerSec = sample_rate;
        fmt.wBitsPerSample = 16;
        fmt.nBlockAlign = static_cast<WORD>(fmt.nChannels * 2);
        fmt.nAvgBytesPerSec = fmt.nSamplesPerSec * fmt.nBlockAlign;
        return dlls->wave_open(&handle, WAVE_MAPPER, &fmt, 0, 0, CALLBACK_NULL) == MMSYSERR_NOERROR;
    }

    void reclaim_done()
    {
        if (!handle || !dlls) return;
        for (int i = 0; i < kWaveSlots; ++i) {
            if (slots[i].in_flight && (slots[i].header.dwFlags & WHDR_DONE)) {
                if (slots[i].prepared) {
                    dlls->wave_unprepare(handle, &slots[i].header, sizeof(WAVEHDR));
                    slots[i].prepared = false;
                }
                slots[i].in_flight = false;
            }
        }
    }

    int inflight_count()
    {
        reclaim_done();
        int n = 0;
        for (int i = 0; i < kWaveSlots; ++i) {
            if (slots[i].in_flight) ++n;
        }
        return n;
    }

    bool submit(const BYTE *pcm, DWORD bytes)
    {
        if (!handle || !dlls || !pcm || !bytes) return false;
        reclaim_done();
        int free_idx = -1;
        for (int i = 0; i < kWaveSlots; ++i) {
            if (!slots[i].in_flight) {
                free_idx = i;
                break;
            }
        }
        if (free_idx < 0) return false;

        WaveSlot &s = slots[free_idx];
        if (s.cap < bytes) {
            BYTE *grown = static_cast<BYTE *>(realloc(s.data, bytes));
            if (!grown) return false;
            s.data = grown;
            s.cap = bytes;
        }
        memcpy(s.data, pcm, bytes);
        memset(&s.header, 0, sizeof(s.header));
        s.header.lpData = reinterpret_cast<LPSTR>(s.data);
        s.header.dwBufferLength = bytes;
        if (dlls->wave_prepare(handle, &s.header, sizeof(WAVEHDR)) != MMSYSERR_NOERROR) return false;
        s.prepared = true;
        if (dlls->wave_write(handle, &s.header, sizeof(WAVEHDR)) != MMSYSERR_NOERROR) {
            dlls->wave_unprepare(handle, &s.header, sizeof(WAVEHDR));
            s.prepared = false;
            return false;
        }
        s.in_flight = true;
        return true;
    }

    void reset()
    {
        if (!handle || !dlls) return;
        dlls->wave_reset(handle);
        for (int i = 0; i < kWaveSlots; ++i) {
            if (slots[i].prepared) {
                dlls->wave_unprepare(handle, &slots[i].header, sizeof(WAVEHDR));
                slots[i].prepared = false;
            }
            slots[i].in_flight = false;
        }
        paused = false;
    }

    void set_paused(bool p)
    {
        if (!handle || !dlls || paused == p) return;
        if (p) dlls->wave_pause(handle);
        else dlls->wave_restart(handle);
        paused = p;
    }

    void set_muted(bool muted)
    {
        if (!handle || !dlls) return;
        dlls->wave_set_volume(handle, muted ? 0u : 0xFFFFFFFFu);
    }

    void close()
    {
        if (handle && dlls) {
            reset();
            dlls->wave_close(handle);
            handle = nullptr;
        }
        for (int i = 0; i < kWaveSlots; ++i) {
            free(slots[i].data);
            slots[i].data = nullptr;
            slots[i].cap = 0;
        }
    }

    ~WaveOutput() { close(); }
};

void compute_audio_levels(const int16_t *samples, size_t sample_count, float out_levels[12])
{
    if (!samples || !sample_count) {
        for (int i = 0; i < 12; ++i) out_levels[i] *= 0.72f;
        return;
    }
    const size_t chunk = sample_count / 12;
    if (!chunk) return;
    for (int band = 0; band < 12; ++band) {
        double sum_sq = 0.0;
        const size_t base = static_cast<size_t>(band) * chunk;
        for (size_t k = 0; k < chunk; ++k) {
            double v = static_cast<double>(samples[base + k]) / 32768.0;
            sum_sq += v * v;
        }
        float rms = static_cast<float>(sqrt(sum_sq / static_cast<double>(chunk)));
        float norm = rms * 3.4f;
        if (norm > 1.0f) norm = 1.0f;
        out_levels[band] = out_levels[band] * 0.45f + norm * 0.55f;
    }
}

double qpc_now_ms()
{
    LARGE_INTEGER freq = {}, now = {};
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    return freq.QuadPart ? (static_cast<double>(now.QuadPart) * 1000.0 / static_cast<double>(freq.QuadPart)) : 0.0;
}

} // namespace

struct AsQlMediaPlayer {
    wchar_t path[4096];
    HWND notify_hwnd;
    UINT notify_msg;
    BOOL autoplay;

    HANDLE thread;
    HANDLE wake_event;
    volatile LONG stop_flag;

    SRWLOCK lock;
    AsQlMediaState state;

    /* 受 lock 保护的控制指令 */
    BOOL want_playing;
    BOOL want_muted;
    BOOL seek_pending;
    uint64_t seek_target_ms;

    /* 受 lock 保护的最新视频帧（PBGRA） */
    BYTE *frame_buf;
    size_t frame_cap;
    UINT frame_w;
    UINT frame_h;
    UINT frame_stride;
};

static void notify_ui(AsQlMediaPlayer *p)
{
    if (p->notify_hwnd && !InterlockedCompareExchange(&p->stop_flag, 0, 0)) {
        PostMessageW(p->notify_hwnd, p->notify_msg, 0, 0);
    }
}

static bool extract_video_frame(IMFSample *sample, UINT src_w, UINT src_h, LONG src_stride, AsQlMediaPlayer *p)
{
    if (!sample || !src_w || !src_h) return false;
    IMFMediaBuffer *buffer = nullptr;
    if (FAILED(sample->ConvertToContiguousBuffer(&buffer)) || !buffer) return false;

    BYTE *data = nullptr;
    DWORD max_len = 0, cur_len = 0;
    bool ok = false;
    if (SUCCEEDED(buffer->Lock(&data, &max_len, &cur_len)) && data) {
        const bool bottom_up = src_stride < 0;
        const UINT abs_stride = static_cast<UINT>(src_stride < 0 ? -src_stride : (src_stride > 0 ? src_stride : static_cast<LONG>(src_w * 4)));
        /* 超高清视频做 2x 下采样，保证流畅低内存预览 */
        const UINT step = (src_w > 1920 || src_h > 1080) ? 2u : 1u;
        const UINT dst_w = src_w / step;
        const UINT dst_h = src_h / step;
        const UINT dst_stride = dst_w * 4;
        const size_t needed = static_cast<size_t>(dst_stride) * dst_h;
        if (dst_w && dst_h && static_cast<size_t>(abs_stride) * src_h <= cur_len) {
            AcquireSRWLockExclusive(&p->lock);
            if (p->frame_cap < needed) {
                BYTE *grown = static_cast<BYTE *>(realloc(p->frame_buf, needed));
                if (grown) {
                    p->frame_buf = grown;
                    p->frame_cap = needed;
                }
            }
            if (p->frame_buf && p->frame_cap >= needed) {
                for (UINT y = 0; y < dst_h; ++y) {
                    const UINT sy = bottom_up ? (src_h - 1 - y * step) : (y * step);
                    const BYTE *src_row = data + static_cast<size_t>(sy) * abs_stride;
                    BYTE *dst_row = p->frame_buf + static_cast<size_t>(y) * dst_stride;
                    if (step == 1) {
                        memcpy(dst_row, src_row, dst_stride);
                        for (UINT x = 3; x < dst_stride; x += 4) dst_row[x] = 255;
                    } else {
                        for (UINT x = 0; x < dst_w; ++x) {
                            const BYTE *sp = src_row + static_cast<size_t>(x * step) * 4;
                            dst_row[x * 4 + 0] = sp[0];
                            dst_row[x * 4 + 1] = sp[1];
                            dst_row[x * 4 + 2] = sp[2];
                            dst_row[x * 4 + 3] = 255;
                        }
                    }
                }
                p->frame_w = dst_w;
                p->frame_h = dst_h;
                p->frame_stride = dst_stride;
                p->state.frame_seq++;
                ok = true;
            }
            ReleaseSRWLockExclusive(&p->lock);
        }
        buffer->Unlock();
    }
    buffer->Release();
    return ok;
}

static DWORD WINAPI media_worker(void *arg)
{
    auto *p = static_cast<AsQlMediaPlayer *>(arg);
    MediaDlls dlls;
    if (!dlls.load()) {
        AcquireSRWLockExclusive(&p->lock);
        p->state.failed = TRUE;
        ReleaseSRWLockExclusive(&p->lock);
        notify_ui(p);
        return 0;
    }

    const HRESULT com_hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool com_ok = (com_hr == S_OK || com_hr == S_FALSE);
    const bool mf_ok = SUCCEEDED(dlls.mf_startup(MF_VERSION, MFSTARTUP_LITE));
    if (!mf_ok) {
        AcquireSRWLockExclusive(&p->lock);
        p->state.failed = TRUE;
        ReleaseSRWLockExclusive(&p->lock);
        notify_ui(p);
        if (com_ok) CoUninitialize();
        return 0;
    }

    IMFAttributes *attrs = nullptr;
    IMFSourceReader *reader = nullptr;
    bool has_video = false, has_audio = false;
    UINT video_w = 0, video_h = 0;
    LONG video_stride = 0;
    UINT sample_rate = 0, channels = 0;
    uint64_t duration_ms = 0;
    WaveOutput wave;

    if (SUCCEEDED(dlls.mf_create_attributes(&attrs, 1)) && attrs) {
        attrs->SetUINT32(kMF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    }
    HRESULT hr = dlls.mf_create_reader(p->path, attrs, &reader);
    if (attrs) attrs->Release();

    if (SUCCEEDED(hr) && reader) {
        /* 获取媒体总时长 */
        PROPVARIANT prop = {};
        if (SUCCEEDED(reader->GetPresentationAttribute(static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE), kMF_PD_DURATION, &prop))) {
            if (prop.vt == VT_UI8) duration_ms = prop.uhVal.QuadPart / 10000ull;
            else if (prop.vt == VT_I8 && prop.hVal.QuadPart > 0) duration_ms = static_cast<uint64_t>(prop.hVal.QuadPart) / 10000ull;
            PropVariantClear(&prop);
        }

        /* 探测并配置视频流 -> RGB32 */
        IMFMediaType *v_native = nullptr;
        if (SUCCEEDED(reader->GetNativeMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0, &v_native)) && v_native) {
            v_native->Release();
            IMFMediaType *v_out = nullptr;
            if (SUCCEEDED(dlls.mf_create_media_type(&v_out)) && v_out) {
                v_out->SetGUID(kMF_MT_MAJOR_TYPE, kMFMediaType_Video);
                v_out->SetGUID(kMF_MT_SUBTYPE, kMFVideoFormat_RGB32);
                if (SUCCEEDED(reader->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, v_out))) {
                    IMFMediaType *v_cur = nullptr;
                    if (SUCCEEDED(reader->GetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), &v_cur)) && v_cur) {
                        UINT64 frame_size = 0;
                        if (SUCCEEDED(v_cur->GetUINT64(kMF_MT_FRAME_SIZE, &frame_size))) {
                            video_w = static_cast<UINT>(frame_size >> 32);
                            video_h = static_cast<UINT>(frame_size & 0xFFFFFFFFu);
                        }
                        UINT32 stride_u32 = 0;
                        if (SUCCEEDED(v_cur->GetUINT32(kMF_MT_DEFAULT_STRIDE, &stride_u32))) {
                            video_stride = static_cast<LONG>(stride_u32);
                        } else {
                            video_stride = static_cast<LONG>(video_w * 4);
                        }
                        v_cur->Release();
                        if (video_w > 0 && video_h > 0 && video_w <= 7680 && video_h <= 4320) {
                            has_video = true;
                        }
                    }
                }
                v_out->Release();
            }
        }

        /* 探测并配置音频流 -> 16bit PCM */
        IMFMediaType *a_native = nullptr;
        if (SUCCEEDED(reader->GetNativeMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), 0, &a_native)) && a_native) {
            a_native->Release();
            IMFMediaType *a_out = nullptr;
            if (SUCCEEDED(dlls.mf_create_media_type(&a_out)) && a_out) {
                a_out->SetGUID(kMF_MT_MAJOR_TYPE, kMFMediaType_Audio);
                a_out->SetGUID(kMF_MT_SUBTYPE, kMFAudioFormat_PCM);
                a_out->SetUINT32(kMF_MT_AUDIO_BITS_PER_SAMPLE, 16);
                if (SUCCEEDED(reader->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), nullptr, a_out))) {
                    IMFMediaType *a_cur = nullptr;
                    if (SUCCEEDED(reader->GetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), &a_cur)) && a_cur) {
                        UINT32 sr = 0, ch = 0;
                        a_cur->GetUINT32(kMF_MT_AUDIO_SAMPLES_PER_SECOND, &sr);
                        a_cur->GetUINT32(kMF_MT_AUDIO_NUM_CHANNELS, &ch);
                        a_cur->Release();
                        if (sr > 0 && ch > 0) {
                            /* 若多声道超过立体声，重新协商 2 声道以便 waveOut 播放 */
                            if (ch > 2) {
                                a_out->SetUINT32(kMF_MT_AUDIO_NUM_CHANNELS, 2);
                                if (SUCCEEDED(reader->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), nullptr, a_out))) {
                                    ch = 2;
                                }
                            }
                            sample_rate = sr;
                            channels = ch;
                            has_audio = wave.open(&dlls, sample_rate, channels);
                        }
                    }
                }
                a_out->Release();
            }
        }
    }

    if (!reader || (!has_video && !has_audio)) {
        if (reader) reader->Release();
        AcquireSRWLockExclusive(&p->lock);
        p->state.failed = TRUE;
        ReleaseSRWLockExclusive(&p->lock);
        notify_ui(p);
        dlls.mf_shutdown();
        if (com_ok) CoUninitialize();
        return 0;
    }

    AcquireSRWLockExclusive(&p->lock);
    p->state.ready = TRUE;
    p->state.has_video = has_video ? TRUE : FALSE;
    p->state.has_audio = has_audio ? TRUE : FALSE;
    p->state.video_width = video_w;
    p->state.video_height = video_h;
    p->state.sample_rate = sample_rate;
    p->state.channels = channels;
    p->state.duration_ms = duration_ms;
    p->state.playing = p->want_playing;
    p->state.muted = p->want_muted;
    ReleaseSRWLockExclusive(&p->lock);
    wave.set_muted(p->want_muted != FALSE);

    /* 先抽取并展示视频首帧（如有），确保预览窗口立即呈现画面 */
    bool video_eof = !has_video;
    bool audio_eof = !has_audio;
    uint64_t next_video_ts_ms = 0;
    bool has_pending_video = false;
    IMFSample *pending_video = nullptr;

    if (has_video && !InterlockedCompareExchange(&p->stop_flag, 0, 0)) {
        DWORD flags = 0;
        LONGLONG ts = 0;
        IMFSample *first = nullptr;
        if (SUCCEEDED(reader->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0, nullptr, &flags, &ts, &first))) {
            if (first) {
                extract_video_frame(first, video_w, video_h, video_stride, p);
                first->Release();
            }
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) video_eof = true;
        }
    }
    notify_ui(p);

    double clock_origin_wall_ms = qpc_now_ms();
    uint64_t clock_origin_media_ms = 0;
    double last_ui_tick_ms = qpc_now_ms();
    bool was_playing = false;

    while (!InterlockedCompareExchange(&p->stop_flag, 0, 0)) {
        BOOL want_play = FALSE, want_mute = FALSE, do_seek = FALSE;
        uint64_t seek_ms = 0;
        AcquireSRWLockExclusive(&p->lock);
        want_play = p->want_playing;
        want_mute = p->want_muted;
        do_seek = p->seek_pending;
        seek_ms = p->seek_target_ms;
        p->seek_pending = FALSE;
        p->state.muted = want_mute;
        if (want_play && p->state.ended && !do_seek) {
            do_seek = TRUE;
            seek_ms = 0;
        }
        ReleaseSRWLockExclusive(&p->lock);

        wave.set_muted(want_mute != FALSE);

        if (do_seek) {
            if (pending_video) {
                pending_video->Release();
                pending_video = nullptr;
                has_pending_video = false;
            }
            wave.reset();
            PROPVARIANT pos = {};
            pos.vt = VT_I8;
            pos.hVal.QuadPart = static_cast<LONGLONG>(seek_ms) * 10000ll;
            reader->SetCurrentPosition(GUID_NULL, pos);
            video_eof = !has_video;
            audio_eof = !has_audio;
            clock_origin_media_ms = seek_ms;
            clock_origin_wall_ms = qpc_now_ms();

            if (has_video) {
                DWORD flags = 0;
                LONGLONG ts = 0;
                IMFSample *seek_frame = nullptr;
                if (SUCCEEDED(reader->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0, nullptr, &flags, &ts, &seek_frame))) {
                    if (seek_frame) {
                        extract_video_frame(seek_frame, video_w, video_h, video_stride, p);
                        seek_frame->Release();
                    }
                    if (flags & MF_SOURCE_READERF_ENDOFSTREAM) video_eof = true;
                }
            }
            AcquireSRWLockExclusive(&p->lock);
            p->state.position_ms = seek_ms;
            p->state.ended = FALSE;
            p->state.playing = want_play;
            ReleaseSRWLockExclusive(&p->lock);
            notify_ui(p);
        }

        if (!want_play) {
            if (was_playing) {
                double elapsed = qpc_now_ms() - clock_origin_wall_ms;
                if (elapsed > 0) clock_origin_media_ms += static_cast<uint64_t>(elapsed);
                wave.set_paused(true);
                was_playing = false;
                AcquireSRWLockExclusive(&p->lock);
                p->state.playing = FALSE;
                for (int i = 0; i < 12; ++i) p->state.levels[i] = 0.0f;
                ReleaseSRWLockExclusive(&p->lock);
                notify_ui(p);
            }
            WaitForSingleObject(p->wake_event, 40);
            continue;
        }

        if (!was_playing) {
            clock_origin_wall_ms = qpc_now_ms();
            wave.set_paused(false);
            was_playing = true;
            AcquireSRWLockExclusive(&p->lock);
            p->state.playing = TRUE;
            p->state.ended = FALSE;
            ReleaseSRWLockExclusive(&p->lock);
            notify_ui(p);
        }

        const double now_ms = qpc_now_ms();
        uint64_t cur_media_ms = clock_origin_media_ms +
            (now_ms > clock_origin_wall_ms ? static_cast<uint64_t>(now_ms - clock_origin_wall_ms) : 0ull);
        if (duration_ms && cur_media_ms > duration_ms) cur_media_ms = duration_ms;

        /* 推送音频 PCM 到 waveOut 队列（保持 3~6 个缓冲在飞，低延迟不卡顿） */
        if (has_audio && !audio_eof && wave.inflight_count() < 5) {
            DWORD flags = 0;
            LONGLONG ts = 0;
            IMFSample *asample = nullptr;
            HRESULT ahr = reader->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), 0, nullptr, &flags, &ts, &asample);
            if (FAILED(ahr) || (flags & MF_SOURCE_READERF_ENDOFSTREAM)) {
                audio_eof = true;
            }
            if (asample) {
                IMFMediaBuffer *abuf = nullptr;
                if (SUCCEEDED(asample->ConvertToContiguousBuffer(&abuf)) && abuf) {
                    BYTE *pcm = nullptr;
                    DWORD max_len = 0, cur_len = 0;
                    if (SUCCEEDED(abuf->Lock(&pcm, &max_len, &cur_len)) && pcm && cur_len >= 2) {
                        wave.submit(pcm, cur_len);
                        float lv[12];
                        AcquireSRWLockExclusive(&p->lock);
                        memcpy(lv, p->state.levels, sizeof(lv));
                        compute_audio_levels(reinterpret_cast<const int16_t *>(pcm), cur_len / 2, lv);
                        memcpy(p->state.levels, lv, sizeof(lv));
                        ReleaseSRWLockExclusive(&p->lock);
                        abuf->Unlock();
                    }
                    abuf->Release();
                }
                asample->Release();
            }
        }

        /* 按时间戳步进视频帧 */
        bool pushed_video = false;
        if (has_video && !video_eof) {
            if (!has_pending_video) {
                DWORD flags = 0;
                LONGLONG ts = 0;
                IMFSample *vsample = nullptr;
                HRESULT vhr = reader->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0, nullptr, &flags, &ts, &vsample);
                if (FAILED(vhr) || (flags & MF_SOURCE_READERF_ENDOFSTREAM)) {
                    video_eof = true;
                }
                if (vsample) {
                    pending_video = vsample;
                    next_video_ts_ms = ts > 0 ? static_cast<uint64_t>(ts) / 10000ull : cur_media_ms;
                    has_pending_video = true;
                }
            }
            if (has_pending_video && cur_media_ms + 8 >= next_video_ts_ms) {
                extract_video_frame(pending_video, video_w, video_h, video_stride, p);
                pending_video->Release();
                pending_video = nullptr;
                has_pending_video = false;
                pushed_video = true;
            }
        }

        /* 检测播放结束 */
        const bool audio_drained = !has_audio || (audio_eof && wave.inflight_count() == 0);
        const bool video_drained = !has_video || (video_eof && !has_pending_video);
        if (audio_drained && video_drained) {
            was_playing = false;
            AcquireSRWLockExclusive(&p->lock);
            p->want_playing = FALSE;
            p->state.playing = FALSE;
            p->state.ended = TRUE;
            p->state.position_ms = duration_ms ? duration_ms : cur_media_ms;
            for (int i = 0; i < 12; ++i) p->state.levels[i] = 0.0f;
            ReleaseSRWLockExclusive(&p->lock);
            notify_ui(p);
            continue;
        }

        AcquireSRWLockExclusive(&p->lock);
        p->state.position_ms = cur_media_ms;
        ReleaseSRWLockExclusive(&p->lock);

        if (pushed_video || now_ms - last_ui_tick_ms >= 50.0) {
            last_ui_tick_ms = now_ms;
            notify_ui(p);
        }

        WaitForSingleObject(p->wake_event, 8);
    }

    if (pending_video) pending_video->Release();
    wave.close();
    reader->Release();
    dlls.mf_shutdown();
    if (com_ok) CoUninitialize();
    return 0;
}

extern "C" AsQlMediaPlayer *as_ql_media_create(const wchar_t *path, HWND notify_hwnd, UINT notify_msg, BOOL autoplay)
{
    if (!path || !*path) return nullptr;
    auto *p = static_cast<AsQlMediaPlayer *>(calloc(1, sizeof(AsQlMediaPlayer)));
    if (!p) return nullptr;
    lstrcpynW(p->path, path, ARRAYSIZE(p->path));
    p->notify_hwnd = notify_hwnd;
    p->notify_msg = notify_msg;
    p->autoplay = autoplay;
    p->want_playing = autoplay;
    InitializeSRWLock(&p->lock);
    p->wake_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!p->wake_event) {
        free(p);
        return nullptr;
    }
    p->thread = CreateThread(nullptr, 0, media_worker, p, 0, nullptr);
    if (!p->thread) {
        CloseHandle(p->wake_event);
        free(p);
        return nullptr;
    }
    return p;
}

extern "C" void as_ql_media_destroy(AsQlMediaPlayer *player)
{
    if (!player) return;
    InterlockedExchange(&player->stop_flag, 1);
    if (player->wake_event) SetEvent(player->wake_event);
    if (player->thread) {
        WaitForSingleObject(player->thread, 4000);
        CloseHandle(player->thread);
    }
    if (player->wake_event) CloseHandle(player->wake_event);
    free(player->frame_buf);
    free(player);
}

extern "C" void as_ql_media_toggle_play(AsQlMediaPlayer *player)
{
    if (!player) return;
    AcquireSRWLockExclusive(&player->lock);
    player->want_playing = !player->want_playing;
    ReleaseSRWLockExclusive(&player->lock);
    SetEvent(player->wake_event);
}

extern "C" void as_ql_media_set_playing(AsQlMediaPlayer *player, BOOL playing)
{
    if (!player) return;
    AcquireSRWLockExclusive(&player->lock);
    player->want_playing = playing ? TRUE : FALSE;
    ReleaseSRWLockExclusive(&player->lock);
    SetEvent(player->wake_event);
}

extern "C" void as_ql_media_seek(AsQlMediaPlayer *player, uint64_t position_ms)
{
    if (!player) return;
    AcquireSRWLockExclusive(&player->lock);
    if (player->state.duration_ms && position_ms > player->state.duration_ms) {
        position_ms = player->state.duration_ms;
    }
    player->seek_pending = TRUE;
    player->seek_target_ms = position_ms;
    ReleaseSRWLockExclusive(&player->lock);
    SetEvent(player->wake_event);
}

extern "C" void as_ql_media_set_muted(AsQlMediaPlayer *player, BOOL muted)
{
    if (!player) return;
    AcquireSRWLockExclusive(&player->lock);
    player->want_muted = muted ? TRUE : FALSE;
    ReleaseSRWLockExclusive(&player->lock);
    SetEvent(player->wake_event);
}

extern "C" void as_ql_media_get_state(AsQlMediaPlayer *player, AsQlMediaState *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!player) return;
    AcquireSRWLockShared(&player->lock);
    *out = player->state;
    ReleaseSRWLockShared(&player->lock);
}

extern "C" BOOL as_ql_media_copy_frame(AsQlMediaPlayer *player, BYTE **io_buf, size_t *io_cap,
    UINT *out_w, UINT *out_h, UINT *out_stride, uint64_t *io_frame_seq)
{
    if (!player || !io_buf || !io_cap || !out_w || !out_h || !out_stride || !io_frame_seq) return FALSE;
    AcquireSRWLockShared(&player->lock);
    if (!player->frame_buf || !player->frame_w || !player->frame_h || player->state.frame_seq == *io_frame_seq) {
        ReleaseSRWLockShared(&player->lock);
        return FALSE;
    }
    const size_t bytes = static_cast<size_t>(player->frame_stride) * player->frame_h;
    if (*io_cap < bytes) {
        BYTE *grown = static_cast<BYTE *>(realloc(*io_buf, bytes));
        if (!grown) {
            ReleaseSRWLockShared(&player->lock);
            return FALSE;
        }
        *io_buf = grown;
        *io_cap = bytes;
    }
    memcpy(*io_buf, player->frame_buf, bytes);
    *out_w = player->frame_w;
    *out_h = player->frame_h;
    *out_stride = player->frame_stride;
    *io_frame_seq = player->state.frame_seq;
    ReleaseSRWLockShared(&player->lock);
    return TRUE;
}
