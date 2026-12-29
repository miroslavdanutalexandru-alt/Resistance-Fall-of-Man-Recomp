/* Fake the device only. Never open WASAPI or start the mixer thread. */
#include "device.inc"

uint32_t g_rsx_engine_frame;
uint64_t ps3_guest_system_time_us(void) { return 42; }
static float samples[CELL_AUDIO_BLOCK_SAMPLES * AUDIO_CHMAP_MAX + 1];
static DWORD flags;
static unsigned device_channels, device_mask, reject_surround, attempts, invalid;

static HRESULT STDMETHODCALLTYPE mix_format(IAudioClient *self, WAVEFORMATEX **out)
{
    WAVEFORMATEXTENSIBLE *fmt = CoTaskMemAlloc(sizeof *fmt);
    if (!fmt) return E_OUTOFMEMORY;
    memset(fmt, 0, sizeof *fmt);
    fmt->Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    fmt->Format.cbSize = 22;
    fmt->Format.nChannels = (WORD)device_channels;
    fmt->Format.nSamplesPerSec = 44100;
    fmt->dwChannelMask = device_mask;
    *out = &fmt->Format;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE initialize(IAudioClient *self, AUDCLNT_SHAREMODE mode,
    DWORD options, REFERENCE_TIME duration, REFERENCE_TIME period, const WAVEFORMATEX *fmt,
    LPCGUID session)
{
    ++attempts;
    if (mode != AUDCLNT_SHAREMODE_SHARED || !(options & AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM)
        || fmt->nSamplesPerSec != 48000 || fmt->wBitsPerSample != 32
        || fmt->nBlockAlign != fmt->nChannels * 4) invalid = 1;
    if (fmt->nChannels == 2) {
        if (fmt->wFormatTag != WAVE_FORMAT_IEEE_FLOAT || fmt->cbSize) invalid = 1;
        return S_OK;
    }
    const WAVEFORMATEXTENSIBLE *ext = (const WAVEFORMATEXTENSIBLE *)fmt;
    if (fmt->wFormatTag != WAVE_FORMAT_EXTENSIBLE || fmt->cbSize != 22 ||
        ext->Samples.wValidBitsPerSample != 32 || ext->SubFormat.Data1 != WAVE_FORMAT_IEEE_FLOAT ||
        ext->dwChannelMask != (fmt->nChannels == 8 ? AUDIO_MASK_7POINT1 : device_mask)) invalid = 1;
    return reject_surround ? AUDCLNT_E_UNSUPPORTED_FORMAT : S_OK;
}

static HRESULT STDMETHODCALLTYPE set_event(IAudioClient *self, HANDLE event) { return S_OK; }

static int layout(unsigned channels, unsigned mask, unsigned expected)
{
    device_channels = channels;
    device_mask = mask;
    attempts = 0;
    if (open_stream()) return 0;
    if (s_wasapi_event) CloseHandle(s_wasapi_event);
    return !invalid && cellAudio_host_channels() == (int)expected &&
           s_chmap.out_ch == expected && attempts == (reject_surround ? 3 : 1);
}

static HRESULT STDMETHODCALLTYPE padding(IAudioClient *self, UINT32 *n)
{
    *n = 0;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE acquire(IAudioRenderClient *self, UINT32 n, BYTE **data)
{
    *data = (BYTE *)samples;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE release(IAudioRenderClient *self, UINT32 n, DWORD state)
{
    flags = state;
    return S_OK;
}

static int submit(DWORD expected)
{
    const float input[] = {0.25f, -0.5f};
    flags = ~0u;
    audio_backend_submit(input, 1);
    return flags == expected && memcmp(input, samples, sizeof input) == 0;
}

static int mix(unsigned port, const float *expected)
{
    static float ring[2 * CELL_AUDIO_BLOCK_SAMPLES * 8];
    AudioPortSlot *slot = &s_ports[port];
    slot->in_use = slot->running = 1;
    slot->param.nChannel = 8;
    slot->param.nBlock = 2;
    slot->param.level = 0.5f;
    slot->read_index = 0;
    slot->buffer = ring;
    for (unsigned i = 0; i < CELL_AUDIO_BLOCK_SAMPLES * 8; ++i) {
        float v = (i % 8 + 1) / 16.0f;
        uint32_t bits;
        memcpy(&bits, &v, 4);
        bits = _byteswap_ulong(bits);
        memcpy(&ring[i], &bits, 4);
    }
    audio_mix_one_block();
    slot->in_use = slot->running = 0;
    if (slot->read_index != 1 || slot->ts_us != 42 || ring[0] != 0) return 0;
    const unsigned count = CELL_AUDIO_BLOCK_SAMPLES * s_out_ch;
    samples[count] = 99;
    flags = ~0u;
    audio_backend_submit(s_mix_buffer, CELL_AUDIO_BLOCK_SAMPLES);
    if (flags || samples[count] != 99) return 0;
    for (unsigned i = 0; i < count; ++i) {
        float want = expected[i % s_out_ch] / 64.0f;
        if (s_out_ch == 2 && i < AUDIO_LIMIT_AHEAD * 2) want = 0;
        if (!(fabsf(samples[i] - want) < 1e-6f)) return 0;
    }
    return 1;
}

static int surround(const char *mode)
{
    const int swap = !strcmp(mode, "swap"), forced = !strcmp(mode, "forced");
    if (swap) _putenv_s("PORT_AUDIO_SWAP_SURROUND", "1");
    if (forced) _putenv_s("PORT_AUDIO_CHANNELS", "7.1");
    _putenv_s("AUDIO_PORT_RAW", "");
    s_wasapi_buf_frames = CELL_AUDIO_BLOCK_SAMPLES;
    s_audio_fade = 0;
    cellaudio_set_pc_mix(50, 0);
    cellaudio_set_full_range(0);
    if (!layout(forced ? 2 : 8, forced ? AUDIO_MASK_STEREO : AUDIO_MASK_7POINT1, 8)) return 5;
    if (swap) return mix(0, (float[]){1,2,3,4,5,6,7,8}) ? 0 : 6;
    if (!mix(0, (float[]){1,2,3,4,7,8,5,6})) return 7;
    if (forced) return 0;
    if (!mix(1, (float[]){1,2,3,0,7,8,5,6})) return 8;
    cellaudio_set_pc_mix(50, 1);
    if (!mix(0, (float[]){16,16,0,4,0,0,0,0})) return 9;
    cellaudio_set_pc_mix(50, 0);
    if (!layout(6, AUDIO_MASK_5POINT1S, 6)) return 10;
    g_audio_rec_seq = 1;
    g_audio_rec_blocks = 1;
    if (!mix(0, (float[]){1,2,3,4,12,14})) return 11;
    FILE *rec = fopen("logs/audiorec_1.wav", "rb");
    unsigned char header[44];
    float frame[8];
    if (!rec || fread(header, 1, 44, rec) != 44 || header[22] != 8 ||
        fread(frame, sizeof(float), 8, rec) != 8 || frame[7] != 0.5f) return 12;
    fclose(rec);
    remove("logs/audiorec_1.wav");
    reject_surround = 1;
    if (!layout(8, AUDIO_MASK_7POINT1, 2)) return 13;
    float stereo[2];
    audio_downmix_8ch((float[]){1,2,3,4,5,6,7,8}, stereo, stereo + 1);
    return mix(0, stereo) ? 0 : 14;
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "shutdown")) {
        HANDLE done = CreateEventW(NULL, TRUE, FALSE, NULL);
        if (!done) return 1;
        s_mix_thread = done;
        s_mix_thread_running = 1;
        if (audio_stop_mix_thread() || s_mix_thread_running || s_mix_thread != done) return 2;
        if (!SetEvent(done) || !audio_stop_mix_thread() || s_mix_thread) return 3;
        return 0;
    }
    IAudioClientVtbl client_ops = {.GetCurrentPadding = padding, .GetMixFormat = mix_format,
        .Initialize = initialize, .SetEventHandle = set_event};
    IAudioRenderClientVtbl render_ops = {.GetBuffer = acquire, .ReleaseBuffer = release};
    IAudioClient client = {&client_ops};
    IAudioRenderClient render = {&render_ops};
    s_wasapi_client = &client;
    s_wasapi_render = &render;
    s_wasapi_buf_frames = 1;
    if (_putenv_s("PS3_MUTE", argc == 1 ? "1" : "")) return 1;
    if (argc > 1 && strcmp(argv[1], "unmuted")) {
        mutex_init(&s_audio_mutex);
        int result = surround(argv[1]);
        mutex_destroy(&s_audio_mutex);
        return result;
    }
    if (!submit(argc == 1 ? AUDCLNT_BUFFERFLAGS_SILENT : 0)) return 2;
    g_ps3_audio_mute_rt = 1;
    if (!submit(AUDCLNT_BUFFERFLAGS_SILENT)) return 3;
    g_ps3_audio_mute_rt = 0;
    cellAudio_host_silence();
    return submit(AUDCLNT_BUFFERFLAGS_SILENT) ? 0 : 4;
}
