/*
 * ps3recomp - cellAudio HLE implementation
 *
 * Real audio mixing and output. A background mixing thread reads audio data
 * from each active port's buffer in guest memory, mixes them, and outputs
 * to the host audio device.
 *
 * Backend selection:
 *   - Windows default: WASAPI (via mmdeviceapi)
 *   - Everywhere else / if PS3RECOMP_AUDIO_USE_SDL2 defined: SDL2 audio
 *
 * Define PS3RECOMP_AUDIO_USE_SDL2 to force SDL2 backend on Windows.
 */

#include "../../runtime/memory/vm.h"   /* vm_commit */
#include "cellAudio.h"
#include "../../runtime/ppu/ppu_memory.h"   /* vm_base, vm_read64, vm_write32 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include <math.h>
#include "ps3emu/log_first.h"
#include "ps3emu/port_pc_extras.h"   /* master volume / mono */
#include "audio_out.h"
#include "audio_adapt.h"
#include "audio_elastic.h"
#include "audio_decomb.h"
#include "audio_chmap.h"
#include "audio_limit.h"
#include "audio_post.h"
/* PC port: the background mute fades (audio_post.h, PORT_AUDIO_FADE, default on); the device is told
 * "silent" only once the mix has faded out. */
extern volatile long g_ps3_audio_mute_rt;
static volatile int s_audio_fade = -1, s_audio_fade_silent = 0;
static int port_mute_now(void) { return s_audio_fade > 0 ? s_audio_fade_silent : (g_ps3_audio_mute_rt != 0); }

/* PORT_AUDIO_LOG (or R2_RSX_PROF) set and not 0: the periodic audio statistics
 * lines. Off by default. */
static inline int audio_stats_log(void)
{
    static int on = -1;
    if (on < 0) {
        const char* e = getenv("PORT_AUDIO_LOG"); const char* p = getenv("R2_RSX_PROF");
        on = (e && *e) ? (atoi(e) != 0) : (p && *p && atoi(p)) ? 1 : 0;
    }
    return on;
}

/* accumulate an AudioOutStats window into another (the 5 s line and the 10 s underrun window) */
static void ao_stats_merge(AudioOutStats* a, const AudioOutStats* b)
{
    if (!b->ticks) { a->underruns += b->underruns; a->silence_ms += b->silence_ms; a->overflow_frames += b->overflow_frames; return; }
    if (!a->ticks || b->level_min_ms < a->level_min_ms) a->level_min_ms = b->level_min_ms;
    if (!a->ticks || b->tempo_min < a->tempo_min) a->tempo_min = b->tempo_min;
    const double n = (double)a->ticks + (double)b->ticks;
    a->level_avg_ms = (a->level_avg_ms * a->ticks + b->level_avg_ms * b->ticks) / n;
    a->tempo_avg = (a->tempo_avg * a->ticks + b->tempo_avg * b->ticks) / n;
    a->ticks += b->ticks; a->stretch_ticks += b->stretch_ticks;
    a->underruns += b->underruns; a->silence_ms += b->silence_ms; a->overflow_frames += b->overflow_frames;
}

/* Event-queue push/lookup (runtime/syscalls/sys_event.c). Forward-declared
 * rather than including sys_event.h to avoid pulling PPU context/syscall
 * table types into the HLE audio module. */
extern int      sys_event_queue_push_by_id(uint32_t queue_id,
                                            uint64_t source, uint64_t data1,
                                            uint64_t data2,  uint64_t data3);
extern uint32_t sys_event_find_queue_by_key(uint64_t key);
extern uint32_t sys_event_queue_create_direct(uint64_t key, int32_t size);

/* ---------------------------------------------------------------------------
 * Backend selection
 * -----------------------------------------------------------------------*/

#if defined(PS3RECOMP_AUDIO_USE_SDL2)
  #define AUDIO_BACKEND_SDL2    1
  #define AUDIO_BACKEND_WASAPI  0
#elif defined(_WIN32)
  #define AUDIO_BACKEND_SDL2    0
  #define AUDIO_BACKEND_WASAPI  1
#else
  #define AUDIO_BACKEND_SDL2    1
  #define AUDIO_BACKEND_WASAPI  0
#endif

#if AUDIO_BACKEND_WASAPI
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #include <windows.h>
  #include <mmdeviceapi.h>
  #include <audioclient.h>
  #include <spatialaudioclient.h>
  #include <propidl.h>
  #include <process.h>

  /* Define WASAPI COM GUIDs (avoids needing uuid.lib linkage for these) */
  #ifdef __cplusplus
    #define GUID_SECT
  #else
    #define GUID_SECT
  #endif
  #ifndef DEFINE_AUDIO_GUID
    #ifdef INITGUID
      #define DEFINE_AUDIO_GUID(name, l, w1, w2, b1, b2, b3, b4, b5, b6, b7, b8) \
              const GUID name = { l, w1, w2, { b1, b2, b3, b4, b5, b6, b7, b8 } }
    #else
      #define DEFINE_AUDIO_GUID(name, l, w1, w2, b1, b2, b3, b4, b5, b6, b7, b8) \
              const GUID name = { l, w1, w2, { b1, b2, b3, b4, b5, b6, b7, b8 } }
    #endif
  #endif
  DEFINE_AUDIO_GUID(ps3r_CLSID_MMDeviceEnumerator, 0xBCDE0395,0xE52F,0x467C,0x8E,0x3D,0xC4,0x57,0x92,0x91,0x69,0x2E);
  DEFINE_AUDIO_GUID(ps3r_IID_IMMDeviceEnumerator,  0xA95664D2,0x9614,0x4F35,0xA7,0x46,0xDE,0x8D,0xB6,0x36,0x17,0xE6);
  DEFINE_AUDIO_GUID(ps3r_IID_IAudioClient,         0x1CB9AD4C,0xDBFA,0x4c32,0xB1,0x78,0xC2,0xF5,0x68,0xA7,0x03,0xB2);
  DEFINE_AUDIO_GUID(ps3r_IID_IAudioRenderClient,   0xF294ACFC,0x3146,0x4483,0xA7,0xBF,0xAD,0xDC,0xA7,0xC2,0x60,0xE2);

  /* Map to the names used in the code */
  #define IID_IMMDeviceEnumerator  ps3r_IID_IMMDeviceEnumerator
  #define CLSID_MMDeviceEnumerator ps3r_CLSID_MMDeviceEnumerator
  #define IID_IAudioClient         ps3r_IID_IAudioClient
  #define IID_IAudioRenderClient   ps3r_IID_IAudioRenderClient
#endif

#if AUDIO_BACKEND_SDL2
  #include <SDL2/SDL.h>
#endif

/* Portable threading */
#ifdef _WIN32
  #include <windows.h>
  typedef HANDLE thread_t;
  typedef CRITICAL_SECTION mutex_t;
  #define mutex_init(m)    InitializeCriticalSection(m)
  #define mutex_destroy(m) DeleteCriticalSection(m)
  #define mutex_lock(m)    EnterCriticalSection(m)
  #define mutex_unlock(m)  LeaveCriticalSection(m)
#else
  #include <pthread.h>
  #include <unistd.h>
  #include <time.h>
  typedef pthread_t thread_t;
  typedef pthread_mutex_t mutex_t;
  #define mutex_init(m)    pthread_mutex_init(m, NULL)
  #define mutex_destroy(m) pthread_mutex_destroy(m)
  #define mutex_lock(m)    pthread_mutex_lock(m)
  #define mutex_unlock(m)  pthread_mutex_unlock(m)
#endif

/* ---------------------------------------------------------------------------
 * Internal state
 * -----------------------------------------------------------------------*/

/* Per-port audio buffer allocated on the host side.
 * In a full emulator these would be in guest VM memory; here we allocate
 * host buffers and expose their addresses through portAddr/readIndexAddr. */
#define AUDIO_PORT_BUF_MAX  (CELL_AUDIO_BLOCK_32 * CELL_AUDIO_BLOCK_SAMPLES * CELL_AUDIO_PORT_8CH)

typedef struct {
    int                  in_use;
    int                  running;
    CellAudioPortParam   param;
    float*               buffer;        /* host audio buffer (float samples) */
    u32                  buf_size;       /* buffer size in bytes */
    u64                  read_index;     /* current read position (block index) */
    u64                  ts_us;          /* v124: guest system time when read_index last advanced */
    u64                  write_index;    /* where the game is writing */
    /* For address reporting to guest */
    u64                  port_addr;      /* guest-visible buffer address */
    u64                  read_idx_addr;  /* guest-visible read index address */
} AudioPortSlot;

static int            s_audio_initialized = 0;
static AudioPortSlot  s_ports[CELL_AUDIO_PORT_MAX];

/* Event queue notification */
typedef struct {
    int  in_use;
    u64  key;
} AudioNotifySlot;
static AudioNotifySlot s_notify_queues[CELL_AUDIO_MAX_NOTIFY_EVENT_QUEUES];

/* Timestamp anchor for cellAudioGetPortTimestamp (microseconds, set at init) */
static u64            s_audio_start_us = 0;

/* Mixing thread */
static unsigned long long g_audio_dropped;   /* frames the device had no room for */
static volatile int  s_mix_thread_running = 0;
static thread_t      s_mix_thread;
#ifndef _WIN32
/* Is s_mix_thread a thread that exists and has not been joined? The Win32
 * branch asks that of the HANDLE itself, which it nulls after closing;
 * pthread_t has no such value, so carry the flag. */
static int           s_mix_thread_live = 0;
#endif
static mutex_t       s_audio_mutex;
/* Runtime mute, set by the window code (rsx_d3d12_backend.c) while the game
 * window is in the background with RSX_FOCUS_PAUSE on. */
volatile long g_ps3_audio_mute_rt = 0;
extern volatile int g_ps3_host_paused;   /* sys_ppu_thread.c: PC menu / focus pause */
/* PC port: bump on focus regained (WM_ACTIVATEAPP) to restart the output stage, as in R2 / R3.
 * R1's window procedure does not bump it yet: a focus pause (RSX_FOCUS_PAUSE) or the F10 menu
 * restarts it through the long-hold path below instead. */
volatile long g_port_audio_focus_gen = 0;
/* PC port: master volume in percent (-1 = not read yet) and mono downmix (see audio_mix_one_block) */
static volatile int g_port_volume_pct = -1, g_port_audio_mono = 0;
/* PORT_AUDIO_FULL_RANGE (remaster): -1 = not read yet; the F10 extras menu switches it live */
static volatile int s_audio_full_range = -1;
void cellaudio_set_full_range(int on) { s_audio_full_range = on ? 1 : 0; }

void cellaudio_set_pc_mix(int volume_pct, int mono)
{
    if (g_port_volume_pct < 0 && volume_pct < 0) {   /* mono alone: read the start-up volume first (the mixer would overwrite mono) */
        g_port_volume_pct = pcx_parse_pct(getenv("PORT_VOLUME"), 100, 0, 100);
    }
    if (volume_pct >= 0) g_port_volume_pct = volume_pct > 100 ? 100 : volume_pct;
    if (mono >= 0) g_port_audio_mono = mono != 0;
}

/* Host output layout (GitHub R1 #39): 2 = the stereo fold below; more (5.1 /
 * 7.1 device, or PORT_AUDIO_CHANNELS) = every PS3 channel on its own host
 * speaker through s_chmap (audio_chmap.h). Set when the device is opened;
 * only the mixer thread changes it afterwards (device re-open). */
static unsigned   s_out_ch = 2;
static AudioChMap s_chmap;
static int        s_out_known = 0;   /* the backend has opened a device */

/* PORT_AUDIO_CHANNELS = 2 / 6 / 8 (or stereo / 5.1 / 7.1): open that many
 * channels whatever the Windows speaker setup is (the audio engine converts);
 * unset / auto = follow the default device. */
static int audio_force_channels(void)
{
    static int f = -1;
    if (f < 0) {
        const char* e = getenv("PORT_AUDIO_CHANNELS");
        f = 0;
        if (e && *e) {
            if (e[0] == 's' || e[0] == 'S' || !strcmp(e, "2")) f = 2;
            else if (!strcmp(e, "5.1") || !strcmp(e, "6")) f = 6;
            else if (!strcmp(e, "7.1") || !strcmp(e, "8")) f = 8;
        }
    }
    return f;
}

/* PORT_AUDIO_SWAP_SURROUND=1: the PS3 Ls/Rs pair on the host back speakers and
 * Lb/Rb on the sides (default: Ls/Rs -> sides, as a receiver plays 5.1 on 7.1). */
static int audio_swap_surround(void)
{
    static int s = -1;
    if (s < 0) { const char* e = getenv("PORT_AUDIO_SWAP_SURROUND"); s = (e && *e && *e != '0') ? 1 : 0; }
    return s;
}

static void audio_set_layout(unsigned ch, unsigned mask)
{
    if (ch < 3) { ch = 2; mask = AUDIO_MASK_STEREO; }
    audio_chmap_build(&s_chmap, mask, audio_swap_surround());
    s_out_ch = ch;
    s_out_known = 1;
}

/* Output mix buffer (s_out_ch interleaved channels, one block worth) */
static float s_mix_buffer[CELL_AUDIO_BLOCK_SAMPLES * AUDIO_CHMAP_MAX];

/* Per port: did the last block consumed hold guest data (not all the -0.0
 * sentinel)? The SoundTouch stage's late-block wait only waits for a port
 * that was producing. */
static unsigned char s_port_written[CELL_AUDIO_PORT_MAX];

/* PORT_AUDIO_ELASTIC (default 0; audio_elastic.h, after the GoW Ascension recomp): a late block of a port
 * that is feeding sound is waited for while the host buffer holds 90% of the target, then concealed
 * without consuming it; the debt is repaid on silence. Replaces the late-block wait.
 * PORT_AUDIO_ELASTIC_CAP_MS (150): give up on a port after that long; PORT_AUDIO_ELASTIC_DEBT (8). */
static int          s_el_on = -1;
static AudioElastic s_el;
static AudioElPort  s_el_port[CELL_AUDIO_PORT_MAX];
static int audio_elastic_on(void)
{
    if (s_el_on < 0) {
        const char* e = getenv("PORT_AUDIO_ELASTIC");
        int on = e && *e && *e != '0';
        const char* s = getenv("AUDIO_SENTINEL");
        if (on && s && atoi(s) == 0) {
            fprintf(stderr, "[audio] PORT_AUDIO_ELASTIC needs AUDIO_SENTINEL=1: elastic off%c", 10);
            on = 0;
        }
        e = getenv("PORT_AUDIO_ELASTIC_CAP_MS"); int cap = (e && *e) ? atoi(e) : 150;
        if (cap < 20) cap = 20; if (cap > 1000) cap = 1000;
        e = getenv("PORT_AUDIO_ELASTIC_DEBT"); int debt = (e && *e) ? atoi(e) : 8;
        if (debt < 0) debt = 0; if (debt > 64) debt = 64;
        audio_el_init(&s_el, (double)cap, (unsigned)debt);
        s_el_on = on;
    }
    return s_el_on;
}

/* Publish a port's ring slot to the guest after read_index advanced. SurMixer multiplies this value by the
 * block size directly; an unbounded counter walks beyond the audio buffer.
 * Resistance port: AUDIO_LEAD (default 0; v119b: 3 made it worse): the index the guest sees runs that many
 * blocks AHEAD of the block this mixer reads. */
static void audio_publish_read_index(AudioPortSlot* port, u32 nblock)
{
    if (!port->read_idx_addr) return;
    static int lead = -1;
    if (lead < 0) { const char* e = getenv("AUDIO_LEAD"); lead = e ? atoi(e) : 0;
                    if (lead < 0) lead = 0; }
    u32 l = (u32)lead; if (l > nblock - 2) l = nblock > 2 ? nblock - 2 : 0;
    vm_write64((u32)port->read_idx_addr, (port->read_index + l) % nblock);
}

/* Logical CPUs on the host (all processor groups). */
static int audio_host_cpus(void)
{
    static int n = 0;
    if (!n) {
#ifdef _WIN32
        n = (int)GetActiveProcessorCount(0xFFFF /* ALL_PROCESSOR_GROUPS */);
#else
        n = (int)sysconf(_SC_NPROCESSORS_ONLN);
#endif
        if (n <= 0) n = 1;
    }
    return n;
}

/* Target host-side audio buffer in ms for the SoundTouch output stage:
 * PORT_AUDIO_BUFFER_MS, default 100 (RPCS3's "audio buffer duration"), 150
 * with fewer than 12 logical CPUs (every thread, the mixer included, wakes
 * later on a CPU-bound host). */
static unsigned audio_buffer_ms(void)
{
    static int ms = -1;
    if (ms < 0) { const char* e = getenv("PORT_AUDIO_BUFFER_MS");
                  ms = (e && *e) ? atoi(e) : (audio_host_cpus() < 12 ? 150 : 100);
                  if (ms < 20) ms = 20; if (ms > 500) ms = 500; }
    return (unsigned)ms;
}

/* PORT_AUDIO_STRETCH (default 1) with steady pacing (AUDIO_STEADY, default
 * 1): the SoundTouch output stage is used. =0 is the previous output path,
 * unchanged. */
static int audio_stage_wanted(void)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("PORT_AUDIO_STRETCH"); const char* s = getenv("AUDIO_STEADY");
                  on = !(e && *e && atoi(e) == 0) && !(s && atoi(s) == 0); }
    return on;
}

/* ---------------------------------------------------------------------------
 * Host audio output backend
 * -----------------------------------------------------------------------*/

#if AUDIO_BACKEND_SDL2

static SDL_AudioDeviceID s_sdl_audio_dev = 0;

static int audio_backend_init(void)
{
    if (SDL_WasInit(SDL_INIT_AUDIO) == 0) {
        if (SDL_InitSubSystem(SDL_INIT_AUDIO) < 0) {
            printf("[cellAudio] SDL audio init failed: %s\n", SDL_GetError());
            return -1;
        }
    }

    SDL_AudioSpec want, have;
    memset(&want, 0, sizeof(want));
    want.freq     = CELL_AUDIO_SAMPLE_RATE;
    want.format   = AUDIO_F32SYS;
    want.channels = 2;
    want.samples  = CELL_AUDIO_BLOCK_SAMPLES;
    want.callback = NULL; /* We'll use SDL_QueueAudio */

    s_sdl_audio_dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (s_sdl_audio_dev == 0) {
        printf("[cellAudio] SDL_OpenAudioDevice failed: %s\n", SDL_GetError());
        return -1;
    }

    SDL_PauseAudioDevice(s_sdl_audio_dev, 0); /* Start playback */
    audio_set_layout(2, AUDIO_MASK_STEREO);
    return 0;
}

static void audio_backend_shutdown(void)
{
    if (s_sdl_audio_dev) {
        SDL_CloseAudioDevice(s_sdl_audio_dev);
        s_sdl_audio_dev = 0;
    }
}

static void audio_backend_submit(const float* stereo_samples, u32 num_samples)
{
    if (s_sdl_audio_dev) {
        SDL_QueueAudio(s_sdl_audio_dev, stereo_samples,
                       num_samples * 2 * sizeof(float));
    }
}

/* SDL queues without bound: keep about four blocks ahead of the device. */
static int audio_backend_room(void)
{
    if (!s_sdl_audio_dev) return -1;
    return SDL_GetQueuedAudioSize(s_sdl_audio_dev) / (2 * sizeof(float)) <
           CELL_AUDIO_BLOCK_SAMPLES * 4 ? CELL_AUDIO_BLOCK_SAMPLES : 0;
}

static void audio_backend_wait(void) { SDL_Delay(1); }

static u32 audio_backend_queued_samples(void)
{
    if (s_sdl_audio_dev) {
        return SDL_GetQueuedAudioSize(s_sdl_audio_dev) / (2 * sizeof(float));
    }
    return 0;
}

/* PORT_AUDIO_REOPEN: device loss is a WASAPI-only path */
static long audio_backend_health(void) { return 0; }
static int audio_backend_reopen(void) { return -1; }

#endif /* AUDIO_BACKEND_SDL2 */

#if AUDIO_BACKEND_WASAPI

static IAudioClient*        s_wasapi_client = NULL;
static IAudioRenderClient*  s_wasapi_render = NULL;
static HANDLE               s_wasapi_event  = NULL;
static UINT32               s_wasapi_buf_frames = 0;
static long long            s_wasapi_period_100ns = 0;   /* engine period */
/* PORT_AUDIO_REOPEN: set while audio_backend_reopen retries, so a missing
 * device does not print the init failure lines once per attempt. */
static int                  s_wasapi_quiet = 0;

/* PC remaster: headphone 3D audio (PORT_SPATIAL_AUDIO=1, default off). The 7.1 mix goes to a
 * Windows Spatial Sound stream (ISpatialAudioClient, eight static bed objects) instead of the plain
 * WASAPI stream, so Windows Sonic for Headphones / Dolby Atmos / DTS Headphone:X render it with their
 * HRTF. Needs a spatial format chosen in Windows (Sound settings > device > Spatial sound); without one
 * the stream cannot open and the normal WASAPI output is used as before. The mixer fills a ring buffer
 * (submit / room / wait keep their meaning); a pump thread hands each engine period to the objects. */
static const GUID ps3r_IID_ISpatialAudioClient =
    { 0xBBF8E066, 0xAAAA, 0x49BE, { 0x9A, 0x4D, 0xFD, 0x2A, 0x85, 0x8E, 0xA2, 0x7F } };
static const GUID ps3r_IID_ISpatialAudioObjectRenderStream =
    { 0xBAB5F473, 0xB423, 0x477B, { 0x85, 0xF5, 0xB5, 0xA3, 0x32, 0xA0, 0x41, 0x53 } };
#define SP_CH 8
static int s_sp_on = 0;
static ISpatialAudioClient* s_sp_client = NULL;
static ISpatialAudioObjectRenderStream* s_sp_stream = NULL;
static ISpatialAudioObject* s_sp_obj[SP_CH];
static HANDLE s_sp_event = NULL, s_sp_consumed = NULL, s_sp_thread = NULL;
static volatile LONG s_sp_stop = 0, s_sp_err = 0;
static float* s_sp_ring = NULL;
static UINT32 s_sp_cap = 0;
static volatile LONG64 s_sp_r = 0, s_sp_w = 0;   /* frames read / written (monotonic) */
static int audio_spatial_wanted(void)
{
    const char* e = getenv("PORT_SPATIAL_AUDIO");
    return e && *e && *e != '0';
}
static unsigned __stdcall sp_pump(void* arg)
{
    (void)arg;
    /* AUDIO_MASK_7POINT1 interleave order: FL FR FC LFE BL BR SL SR */
    static const AudioObjectType types[SP_CH] = { AudioObjectType_FrontLeft, AudioObjectType_FrontRight,
        AudioObjectType_FrontCenter, AudioObjectType_LowFrequency, AudioObjectType_BackLeft,
        AudioObjectType_BackRight, AudioObjectType_SideLeft, AudioObjectType_SideRight };
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    while (!s_sp_stop) {
        if (WaitForSingleObject(s_sp_event, 100) != WAIT_OBJECT_0) {
            /* No period event for 100 ms: after a device loss the event stops for good. Probe the stream so the
             * error (AUDCLNT_E_DEVICE_INVALIDATED / SPTLAUDCLNT_E_DESTROYED) reaches s_sp_err and the reopen runs. */
            UINT32 pd = 0, pf = 0;
            if (s_sp_stop) break;
            HRESULT ph = s_sp_stream->lpVtbl->BeginUpdatingAudioObjects(s_sp_stream, &pd, &pf);
            if (FAILED(ph)) InterlockedExchange(&s_sp_err, (LONG)ph);
            else s_sp_stream->lpVtbl->EndUpdatingAudioObjects(s_sp_stream);
            continue;
        }
        UINT32 dyn = 0, fc = 0;
        HRESULT hr = s_sp_stream->lpVtbl->BeginUpdatingAudioObjects(s_sp_stream, &dyn, &fc);
        if (FAILED(hr)) { InterlockedExchange(&s_sp_err, (LONG)hr); Sleep(10); continue; }
        const LONG64 r = s_sp_r, avail = s_sp_w - r;
        const UINT32 n = avail < (LONG64)fc ? (UINT32)avail : fc;
        static int mute = -1;
        if (mute < 0) mute = getenv("PS3_MUTE") ? 1 : 0;
        const int silent = mute || port_mute_now();   /* R1's runtime mute (focus lost, quit prompt) */
        for (int k = 0; k < SP_CH; k++) {
            if (!s_sp_obj[k] && FAILED(s_sp_stream->lpVtbl->ActivateSpatialAudioObject(s_sp_stream, types[k], &s_sp_obj[k])))
                s_sp_obj[k] = NULL;
            if (!s_sp_obj[k]) continue;
            BYTE* b = NULL; UINT32 len = 0;
            if (FAILED(s_sp_obj[k]->lpVtbl->GetBuffer(s_sp_obj[k], &b, &len)) || !b) continue;
            float* f = (float*)b;
            const UINT32 m = len / sizeof(float) < fc ? len / sizeof(float) : fc;
            for (UINT32 i = 0; i < m; i++)
                f[i] = (i < n && !silent) ? s_sp_ring[((UINT64)(r + i) % s_sp_cap) * SP_CH + k] : 0.0f;
        }
        InterlockedExchangeAdd64(&s_sp_r, n);
        s_sp_stream->lpVtbl->EndUpdatingAudioObjects(s_sp_stream);
        SetEvent(s_sp_consumed);
    }
    CoUninitialize();
    return 0;
}
static void sp_shutdown(void)
{
    if (s_sp_thread) {
        InterlockedExchange(&s_sp_stop, 1);
        if (s_sp_event) SetEvent(s_sp_event);
        WaitForSingleObject(s_sp_thread, 2000);
        CloseHandle(s_sp_thread); s_sp_thread = NULL;
    }
    if (s_sp_stream) s_sp_stream->lpVtbl->Stop(s_sp_stream);
    for (int k = 0; k < SP_CH; k++) if (s_sp_obj[k]) { s_sp_obj[k]->lpVtbl->Release(s_sp_obj[k]); s_sp_obj[k] = NULL; }
    if (s_sp_stream) { s_sp_stream->lpVtbl->Release(s_sp_stream); s_sp_stream = NULL; }
    if (s_sp_client) { s_sp_client->lpVtbl->Release(s_sp_client); s_sp_client = NULL; }
    if (s_sp_event) { CloseHandle(s_sp_event); s_sp_event = NULL; }
    if (s_sp_consumed) { CloseHandle(s_sp_consumed); s_sp_consumed = NULL; }
    free(s_sp_ring); s_sp_ring = NULL;
    s_sp_on = 0; s_sp_err = 0; s_sp_stop = 0;
}
/* 0 = spatial stream running (caller releases device), -1 = not available (caller opens WASAPI) */
static int sp_init(IMMDevice* device)
{
    HRESULT hr = device->lpVtbl->Activate(device, &ps3r_IID_ISpatialAudioClient, CLSCTX_INPROC_SERVER, NULL, (void**)&s_sp_client);
    const char* why = "no spatial audio client";
    if (SUCCEEDED(hr) && s_sp_client) {
        WAVEFORMATEX fmt; memset(&fmt, 0, sizeof fmt);
        fmt.wFormatTag = WAVE_FORMAT_IEEE_FLOAT; fmt.nChannels = 1; fmt.nSamplesPerSec = CELL_AUDIO_SAMPLE_RATE;
        fmt.wBitsPerSample = 32; fmt.nBlockAlign = 4; fmt.nAvgBytesPerSec = fmt.nSamplesPerSec * 4;
        AudioObjectType native = AudioObjectType_None;
        s_sp_client->lpVtbl->GetNativeStaticObjectTypeMask(s_sp_client, &native);
        const AudioObjectType mask = (AudioObjectType)(AudioObjectType_FrontLeft | AudioObjectType_FrontRight |
            AudioObjectType_FrontCenter | AudioObjectType_LowFrequency | AudioObjectType_SideLeft |
            AudioObjectType_SideRight | AudioObjectType_BackLeft | AudioObjectType_BackRight);
        hr = s_sp_client->lpVtbl->IsAudioObjectFormatSupported(s_sp_client, &fmt);
        why = "48 kHz float objects not supported";
        if (SUCCEEDED(hr) && (native & mask) == mask) {
            s_sp_event = CreateEventW(NULL, FALSE, FALSE, NULL);
            s_sp_consumed = CreateEventW(NULL, FALSE, FALSE, NULL);
            SpatialAudioObjectRenderStreamActivationParams p;
            memset(&p, 0, sizeof p);
            p.ObjectFormat = &fmt; p.StaticObjectTypeMask = mask; p.Category = AudioCategory_GameEffects;
            p.EventHandle = s_sp_event;
            PROPVARIANT pv; PropVariantInit(&pv);
            pv.vt = VT_BLOB; pv.blob.cbSize = sizeof p; pv.blob.pBlobData = (BYTE*)&p;
            hr = s_sp_client->lpVtbl->ActivateSpatialAudioStream(s_sp_client, &pv, &ps3r_IID_ISpatialAudioObjectRenderStream,
                                                                 (void**)&s_sp_stream);
            why = "no spatial format selected in Windows (Windows Sonic / Dolby Atmos / DTS)";
            if (SUCCEEDED(hr) && s_sp_stream) {
                s_sp_cap = (UINT32)((audio_buffer_ms() + 20) * (CELL_AUDIO_SAMPLE_RATE / 1000));
                s_sp_ring = (float*)calloc((size_t)s_sp_cap * SP_CH, sizeof(float));
                s_sp_r = s_sp_w = 0;
                if (s_sp_ring && SUCCEEDED(s_sp_stream->lpVtbl->Start(s_sp_stream))) {
                    s_sp_thread = (HANDLE)_beginthreadex(NULL, 0, sp_pump, NULL, 0, NULL);
                    if (s_sp_thread) {
                        SetThreadPriority(s_sp_thread, THREAD_PRIORITY_TIME_CRITICAL);
                        s_sp_on = 1;
                        const int changed = !s_out_known || s_out_ch != SP_CH || s_chmap.mask != AUDIO_MASK_7POINT1;
                        audio_set_layout(SP_CH, AUDIO_MASK_7POINT1);
                        if (changed)
                            fprintf(stderr, "[audio] host output: Windows Spatial Sound, 7.1 bed (PORT_SPATIAL_AUDIO), %u frames buffered%c",
                                    s_sp_cap, 10);
                        return 0;
                    }
                }
                why = "spatial stream did not start";
            }
        }
    }
    if (!s_wasapi_quiet)
        fprintf(stderr, "[audio] headphone 3D audio unavailable (%s, 0x%08lX) -- normal output%c", why, (unsigned long)hr, 10);
    sp_shutdown();
    return -1;
}
static void sp_submit(const float* samples, u32 num)
{
    const LONG64 room = (LONG64)s_sp_cap - (s_sp_w - s_sp_r);
    if ((LONG64)num > room) { g_audio_dropped += (u32)(num - (room > 0 ? room : 0)); num = room > 0 ? (u32)room : 0; }
    const LONG64 w = s_sp_w;
    for (u32 i = 0; i < num; i++)
        memcpy(&s_sp_ring[((UINT64)(w + i) % s_sp_cap) * SP_CH], &samples[(size_t)i * SP_CH], SP_CH * sizeof(float));
    InterlockedExchangeAdd64(&s_sp_w, num);
}

static int audio_backend_init(void)
{
    HRESULT hr;

    hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (FAILED(hr) && hr != S_FALSE && hr != RPC_E_CHANGED_MODE) {
        if (!s_wasapi_quiet) printf("[cellAudio] CoInitializeEx failed: 0x%08lX\n", hr);
        return -1;
    }

    IMMDeviceEnumerator* enumerator = NULL;
    hr = CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL,
                          &IID_IMMDeviceEnumerator, (void**)&enumerator);
    if (FAILED(hr)) {
        if (!s_wasapi_quiet) printf("[cellAudio] Failed to create device enumerator: 0x%08lX\n", hr);
        return -1;
    }

    IMMDevice* device = NULL;
    hr = enumerator->lpVtbl->GetDefaultAudioEndpoint(enumerator, eRender,
                                                      eConsole, &device);
    enumerator->lpVtbl->Release(enumerator);
    if (FAILED(hr)) {
        if (!s_wasapi_quiet) printf("[cellAudio] Failed to get default audio endpoint: 0x%08lX\n", hr);
        return -1;
    }

    if (audio_spatial_wanted() && sp_init(device) == 0) {
        device->lpVtbl->Release(device);
        return 0;
    }

    hr = device->lpVtbl->Activate(device, &IID_IAudioClient, CLSCTX_ALL,
                                   NULL, (void**)&s_wasapi_client);
    device->lpVtbl->Release(device);
    if (FAILED(hr)) {
        if (!s_wasapi_quiet) printf("[cellAudio] Failed to activate audio client: 0x%08lX\n", hr);
        return -1;
    }

    /* GitHub R1 #39: the stream used to be stereo whatever the device was, so a
     * 5.1 / 7.1 system only ever got the game's surround mix folded into two
     * channels. Open the device's own channel layout (PORT_AUDIO_CHANNELS
     * forces one) and place the PS3 channels on it (audio_chmap.h). */
    unsigned dev_ch = 2, dev_mask = 0, dev_rate = 0;
    { WAVEFORMATEX* mf = NULL;
      if (SUCCEEDED(s_wasapi_client->lpVtbl->GetMixFormat(s_wasapi_client, &mf)) && mf) {
          dev_ch = mf->nChannels; dev_rate = mf->nSamplesPerSec;
          if (mf->wFormatTag == 0xFFFE /* WAVE_FORMAT_EXTENSIBLE */ && mf->cbSize >= 22)
              memcpy(&dev_mask, (const unsigned char*)mf + sizeof(WAVEFORMATEX) + 2, 4);   /* dwChannelMask */
          CoTaskMemFree(mf);
      } }
    unsigned out_mask = AUDIO_MASK_STEREO;
    unsigned out_ch = audio_chmap_pick(dev_ch, dev_mask, audio_force_channels(), &out_mask);

    /* WAVEFORMATEXTENSIBLE, IEEE float (KSDATAFORMAT_SUBTYPE_IEEE_FLOAT) */
    struct { WAVEFORMATEX f; WORD valid_bits; DWORD mask; GUID sub; } wfx;
    typedef char wfx_is_waveformatextensible[sizeof(wfx) == 40 ? 1 : -1];
    (void)sizeof(wfx_is_waveformatextensible);
    static const GUID subtype_float = { 0x00000003, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };

    /* Request event-driven mode with a ~20ms buffer. The SoundTouch stage
     * keeps its own queue in the device (capped well below this) and needs
     * room above it: PORT_AUDIO_BUFFER_MS + 20 ms. */
    REFERENCE_TIME buf_duration = 200000; /* 20ms in 100ns units */
    if (audio_stage_wanted()) buf_duration = (REFERENCE_TIME)(audio_buffer_ms() + 20) * 10000;
    s_wasapi_event = CreateEventW(NULL, FALSE, FALSE, NULL);

    /* Shared mode only takes the device's own mix format unless the stream
     * asks the audio engine to convert: on a device not running 48 kHz stereo
     * float (a 44.1 kHz or 5.1 output) Initialize failed with
     * AUDCLNT_E_UNSUPPORTED_FORMAT and every title ran silent. */
#ifndef AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
#define AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM      0x80000000
#endif
#ifndef AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY
#define AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY 0x08000000
#endif
    const DWORD convert = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    int evented = 1;
    for (;;) {
        memset(&wfx, 0, sizeof wfx);
        wfx.f.nChannels       = (WORD)out_ch;
        wfx.f.nSamplesPerSec  = CELL_AUDIO_SAMPLE_RATE;
        wfx.f.wBitsPerSample  = 32;
        wfx.f.nBlockAlign     = wfx.f.nChannels * (wfx.f.wBitsPerSample / 8);
        wfx.f.nAvgBytesPerSec = wfx.f.nSamplesPerSec * wfx.f.nBlockAlign;
        if (out_ch == 2) {
            wfx.f.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;   /* the stereo stream exactly as before */
            wfx.f.cbSize     = 0;
        } else {
            wfx.f.wFormatTag = 0xFFFE;                   /* WAVE_FORMAT_EXTENSIBLE */
            wfx.f.cbSize     = 22;
            wfx.valid_bits   = 32;
            wfx.mask         = out_mask;
            wfx.sub          = subtype_float;
        }
        evented = 1;
        HRESULT hr2 = s_wasapi_client->lpVtbl->Initialize(
            s_wasapi_client,
            AUDCLNT_SHAREMODE_SHARED,
            AUDCLNT_STREAMFLAGS_EVENTCALLBACK | convert,
            buf_duration, 0, &wfx.f, NULL);
        if (FAILED(hr2)) {
            /* Fallback: try without event callback */
            evented = 0;
            hr2 = s_wasapi_client->lpVtbl->Initialize(
                s_wasapi_client,
                AUDCLNT_SHAREMODE_SHARED,
                convert, buf_duration, 0, &wfx.f, NULL);
        }
        hr = hr2;
        if (SUCCEEDED(hr) || out_ch == 2) break;
        if (!s_wasapi_quiet) printf("[cellAudio] WASAPI %u-channel stream failed (0x%08lX) -- falling back to stereo\n",
                                    out_ch, (unsigned long)hr);
        out_ch = 2; out_mask = AUDIO_MASK_STEREO;
    }
    if (FAILED(hr)) {
        if (!s_wasapi_quiet) printf("[cellAudio] WASAPI Initialize failed: 0x%08lX\n", hr);
        s_wasapi_client->lpVtbl->Release(s_wasapi_client);
        s_wasapi_client = NULL;
        CloseHandle(s_wasapi_event);
        s_wasapi_event = NULL;
        return -1;
    }
    if (!evented) {
        CloseHandle(s_wasapi_event);
        s_wasapi_event = NULL;
    } else {
        s_wasapi_client->lpVtbl->SetEventHandle(s_wasapi_client, s_wasapi_event);
    }
    { const int changed = !s_out_known || s_out_ch != out_ch || s_chmap.mask != out_mask;
      audio_set_layout(out_ch, out_mask);
      if (changed)
          fprintf(stderr, "[audio] host output: %u ch %s (mask 0x%X) -- Windows device mix format %u ch, mask 0x%X, %u Hz%s%s%c",
                  out_ch, audio_chmap_name(out_mask), out_mask, dev_ch, dev_mask, dev_rate,
                  audio_force_channels() ? " (PORT_AUDIO_CHANNELS)" : "",
                  out_ch > 2 ? (audio_swap_surround() ? "; PS3 Ls/Rs -> back, Lb/Rb -> side (PORT_AUDIO_SWAP_SURROUND)"
                                                      : "; PS3 surround discrete, Ls/Rs -> side speakers")
                             : "; PS3 surround folded to stereo", 10); }

    s_wasapi_client->lpVtbl->GetBufferSize(s_wasapi_client, &s_wasapi_buf_frames);
    { REFERENCE_TIME def = 0, mn = 0;
      if (SUCCEEDED(s_wasapi_client->lpVtbl->GetDevicePeriod(s_wasapi_client, &def, &mn))) s_wasapi_period_100ns = def; }

    hr = s_wasapi_client->lpVtbl->GetService(
        s_wasapi_client, &IID_IAudioRenderClient, (void**)&s_wasapi_render);
    if (FAILED(hr)) {
        if (!s_wasapi_quiet) printf("[cellAudio] Failed to get render client: 0x%08lX\n", hr);
        s_wasapi_client->lpVtbl->Release(s_wasapi_client);
        s_wasapi_client = NULL;
        return -1;
    }

    s_wasapi_client->lpVtbl->Start(s_wasapi_client);
    return 0;
}

static void audio_backend_shutdown(void)
{
    if (s_sp_on || s_sp_client) { sp_shutdown(); return; }
    if (s_wasapi_client) {
        s_wasapi_client->lpVtbl->Stop(s_wasapi_client);
    }
    if (s_wasapi_render) {
        s_wasapi_render->lpVtbl->Release(s_wasapi_render);
        s_wasapi_render = NULL;
    }
    if (s_wasapi_client) {
        s_wasapi_client->lpVtbl->Release(s_wasapi_client);
        s_wasapi_client = NULL;
    }
    if (s_wasapi_event) {
        CloseHandle(s_wasapi_event);
        s_wasapi_event = NULL;
    }
}

static void audio_backend_submit(const float* stereo_samples, u32 num_samples)
{
    if (s_sp_on) { sp_submit(stereo_samples, num_samples); return; }
    if (!s_wasapi_render) return;

    UINT32 padding = 0;
    s_wasapi_client->lpVtbl->GetCurrentPadding(s_wasapi_client, &padding);

    UINT32 available = s_wasapi_buf_frames - padding;
    if (num_samples > available) {
        g_audio_dropped += num_samples - available;
        num_samples = available;
    }
    if (num_samples == 0) return;

    BYTE* buf = NULL;
    HRESULT hr = s_wasapi_render->lpVtbl->GetBuffer(s_wasapi_render, num_samples, &buf);
    if (SUCCEEDED(hr) && buf) {
        /* PS3_MUTE=1: silence at the device, nothing else changes -- the
         * title still gets a working cellAudio and the device still paces
         * it, unlike PS3_NO_AUDIO, which sends the title down its no-audio
         * path. For unattended runs. */
        static int mute = -1;
        if (mute < 0) mute = getenv("PS3_MUTE") ? 1 : 0;
        extern volatile long g_ps3_audio_mute_rt;   /* runtime mute (window focus lost, quit prompt) */
        memcpy(buf, stereo_samples, (size_t)num_samples * s_out_ch * sizeof(float));
        s_wasapi_render->lpVtbl->ReleaseBuffer(s_wasapi_render, num_samples,
                                               (mute || port_mute_now()) ? AUDCLNT_BUFFERFLAGS_SILENT : 0);
    }
}

/* Frames the device can take right now; -1 with no device open. */
static int audio_backend_room(void)
{
    if (s_sp_on) return (int)((LONG64)s_sp_cap - (s_sp_w - s_sp_r));
    if (!s_wasapi_client) return -1;
    UINT32 padding = 0;
    const HRESULT hr = s_wasapi_client->lpVtbl->GetCurrentPadding(s_wasapi_client, &padding);
    if (FAILED(hr)) {
        /* Device gone (AUDCLNT_E_DEVICE_INVALIDATED on a default-device
         * change, sleep, ...): pace on the clock rather than spin. */
        static int _n = 0; if (PS3_LOG_FIRST(_n, 4))
            fprintf(stderr, "[cellAudio] GetCurrentPadding failed 0x%08lX -- clock pacing%c", (unsigned long)hr, 10);
        return -1;
    }
    return (int)(s_wasapi_buf_frames - padding);
}

/* Block until the device has consumed some of its buffer. */
static void audio_backend_wait(void)
{
    if (s_sp_on) { WaitForSingleObject(s_sp_consumed, 10); return; }
    if (s_wasapi_event) WaitForSingleObject(s_wasapi_event, 10);
    else Sleep(1);
}

/* Frames queued in the device, not yet played. */
static u32 audio_backend_queued_samples(void)
{
    if (s_sp_on) return (u32)(s_sp_w - s_sp_r);
    if (!s_wasapi_client) return 0;
    UINT32 padding = 0;
    if (FAILED(s_wasapi_client->lpVtbl->GetCurrentPadding(s_wasapi_client, &padding))) return 0;
    return padding;
}

/* PORT_AUDIO_REOPEN (ported from R2): 0 while the open device works, else the
 * error it gives (AUDCLNT_E_DEVICE_INVALIDATED 0x88890004: default device
 * changed, headset unplugged, HDMI display off, driver reset). */
static long audio_backend_health(void)
{
    if (s_sp_on) return s_sp_err;
    if (!s_wasapi_client) return 0;
    UINT32 padding = 0;
    const HRESULT hr = s_wasapi_client->lpVtbl->GetCurrentPadding(s_wasapi_client, &padding);
    return FAILED(hr) ? (long)hr : 0;
}

/* Close the dead client and open the current default device. 0 = open. */
static int audio_backend_reopen(void)
{
    audio_backend_shutdown();
    s_wasapi_quiet = 1;
    const int r = audio_backend_init();
    s_wasapi_quiet = 0;
    return r;
}


#endif /* AUDIO_BACKEND_WASAPI */

/* Host output channels for cellAudioOut (GitHub R1 #39): the open device's
 * layout, else (cellAudioOut is queried before cellAudioInit) what the default
 * device's mix format / PORT_AUDIO_CHANNELS will give. 2 with the SDL backend. */
int cellAudio_host_channels(void)
{
    if (s_out_known) return (int)s_out_ch;
    static int probed = 0;
    if (probed) return probed;
    unsigned ch = 2, mask = 0, m = 0;
#if AUDIO_BACKEND_WASAPI
    const HRESULT ci = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    IMMDeviceEnumerator* en = NULL;
    if (SUCCEEDED(CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, &IID_IMMDeviceEnumerator, (void**)&en)) && en) {
        IMMDevice* dev = NULL;
        if (SUCCEEDED(en->lpVtbl->GetDefaultAudioEndpoint(en, eRender, eConsole, &dev)) && dev) {
            IAudioClient* ac = NULL;
            if (SUCCEEDED(dev->lpVtbl->Activate(dev, &IID_IAudioClient, CLSCTX_ALL, NULL, (void**)&ac)) && ac) {
                WAVEFORMATEX* mf = NULL;
                if (SUCCEEDED(ac->lpVtbl->GetMixFormat(ac, &mf)) && mf) {
                    ch = mf->nChannels;
                    if (mf->wFormatTag == 0xFFFE && mf->cbSize >= 22)
                        memcpy(&mask, (const unsigned char*)mf + sizeof(WAVEFORMATEX) + 2, 4);
                    CoTaskMemFree(mf);
                }
                ac->lpVtbl->Release(ac);
            }
            dev->lpVtbl->Release(dev);
        }
        en->lpVtbl->Release(en);
    }
    if (SUCCEEDED(ci)) CoUninitialize();
    probed = (int)audio_chmap_pick(ch, mask, audio_force_channels(), &m);
#else
    (void)ch; (void)mask; (void)m;
    probed = 2;
#endif
    return probed;
}

/* ---------------------------------------------------------------------------
 * Mixing
 * -----------------------------------------------------------------------*/

/* Guest PCM is BIG-ENDIAN float32; the port buffer is a raw vm_base view, so
 * every sample must be byte-swapped before use. Reading it as a host float
 * turned the whole mix into denormal noise -- silence after clipping (LBP
 * had a verified end-to-end pipeline with no audible output). */
static inline float ld_be_f32(const float* p)
{
    u32 v;
    memcpy(&v, p, 4);
    v = (v >> 24) | ((v >> 8) & 0xFF00u) | ((v << 8) & 0xFF0000u) | (v << 24);
    float f;
    memcpy(&f, &v, 4);
    return f;
}

static unsigned g_audio_limited = 0;   /* blocks the limiter turned down (5 s report) */
static int g_audio_held_tick = 0;      /* a port waited this tick: no guest notify */
/* Mix one block from all active ports into s_mix_buffer (stereo float) */
/* Resistance port (v138): which speaker layout the game is mixing for. Every
 * 10 s of port-0 audio: each channel's share of the energy, and "surround"
 * when the centre/LFE/surround channels carry sound, "STEREO" when only L/R
 * do (the broken-positions state, which a launch picks at random).
 * PORT_AUDIO_LOG=1 only. */
extern void rfom_snd_mode(int surround, double c_pct, double nan_pct);   /* project/stubs.cpp (v144) */
static void audio_mode_monitor(const float* src, u32 nch)
{
    static double e[8]; static u32 blocks; static int last = -1;
    static unsigned long long nans, samples;
    if (nch != 8) return;
    for (u32 s = 0; s < CELL_AUDIO_BLOCK_SAMPLES; s += 4)
        for (u32 c = 0; c < 8; c++) {
            u32 v; memcpy(&v, &src[s * 8 + c], 4);
            v = (v >> 24) | ((v >> 8) & 0xFF00u) | ((v << 8) & 0xFF0000u) | (v << 24);
            if (v == 0x80000000u) continue;
            float f; memcpy(&f, &v, 4);
            samples++;
            if (f == f) e[c] += (double)f * f; else nans++;
        }
    if (++blocks < 1875u) return;   /* 10 s */
    double t = 0; for (int c = 0; c < 8; c++) t += e[c];
    if (t > 1e-6) {
        const double sur = e[2] + e[3] + e[4] + e[5] + e[6] + e[7];
        const int mode = sur > t * 0.01 ? 1 : 0;
        fprintf(stderr, "[audio-mode] %s | L %.0f%% R %.0f%% C %.0f%% LFE %.0f%% Ls %.0f%% Rs %.0f%% Lb %.0f%% Rb %.0f%%%s%c",
                mode ? "surround" : "STEREO",
                100*e[0]/t, 100*e[1]/t, 100*e[2]/t, 100*e[3]/t, 100*e[4]/t, 100*e[5]/t, 100*e[6]/t, 100*e[7]/t,
                (last >= 0 && last != mode) ? "  <-- changed" : "", 10);
        last = mode;
#ifdef _WIN32
        { FILE* mf = fopen("logs/sndmode.txt", "a");
          if (mf) { fprintf(mf, "pid=%lu t=%llu %s C=%.0f%% LFE=%.0f%% NaN=%llu\n", (unsigned long)GetCurrentProcessId(),
                            (unsigned long long)GetTickCount64(),
                            mode ? "surround" : "STEREO", 100*e[2]/t, 100*e[3]/t, nans); fclose(mf); } }
#endif
        rfom_snd_mode(mode, 100*e[2]/t, samples ? 100.0 * (double)nans / (double)samples : 0.0);
    }
    for (int c = 0; c < 8; c++) e[c] = 0;
    blocks = 0; nans = 0; samples = 0;
}
/* Resistance port (v132): F9 audio recording (see the mix loop). */
volatile long g_audio_rec_blocks = 0;   /* blocks still to record; set by the F9 key */
volatile long g_audio_rec_seq = 0;      /* bumped per request: a new file */
static void audio_rec_block(const float* src, u32 nch)
{
    static FILE* f = NULL; static long seq = 0; static u32 frames = 0, chs = 0;
    if (g_audio_rec_blocks <= 0) {
        if (f) goto finish;
        return;
    }
    if (!f || seq != g_audio_rec_seq) {
        if (f) { /* a new request while one runs: just keep going in this file */ }
        else {
            char fn[64]; seq = g_audio_rec_seq;
            snprintf(fn, sizeof fn, "logs/audiorec_%ld.wav", seq);
            f = fopen(fn, "wb");
            if (!f) { g_audio_rec_blocks = 0; return; }
            chs = nch; frames = 0;
            unsigned char h[44] = {0};
            fwrite(h, 1, 44, f);             /* header patched at the end */
            fprintf(stderr, "[audiorec] recording %s (%u channels)%c", fn, nch, 10);
        }
    }
    if (nch == chs) {
        const uint32_t* w = (const uint32_t*)src;
        uint32_t tmp[CELL_AUDIO_BLOCK_SAMPLES * 8];
        const u32 n = CELL_AUDIO_BLOCK_SAMPLES * nch;
        for (u32 k = 0; k < n && k < CELL_AUDIO_BLOCK_SAMPLES * 8; k++) {
            uint32_t v = w[k];
            v = (v >> 24) | ((v >> 8) & 0xFF00u) | ((v << 8) & 0xFF0000u) | (v << 24);
            if (v == 0x80000000u) v = 0;     /* the consumed-block sentinel (-0.0) */
            tmp[k] = v;
        }
        fwrite(tmp, 4, n, f);
        frames += CELL_AUDIO_BLOCK_SAMPLES;
    }
    if (InterlockedDecrement(&g_audio_rec_blocks) > 0) return;
finish:
    { const uint32_t data = frames * chs * 4, rate = 48000, br = rate * chs * 4;
      unsigned char h[44];
      memcpy(h, "RIFF", 4); uint32_t v = 36 + data; memcpy(h + 4, &v, 4);
      memcpy(h + 8, "WAVEfmt ", 8); v = 16; memcpy(h + 16, &v, 4);
      uint16_t s16 = 3; memcpy(h + 20, &s16, 2);            /* IEEE float */
      s16 = (uint16_t)chs; memcpy(h + 22, &s16, 2);
      memcpy(h + 24, &rate, 4); memcpy(h + 28, &br, 4);
      s16 = (uint16_t)(chs * 4); memcpy(h + 32, &s16, 2);
      s16 = 32; memcpy(h + 34, &s16, 2);
      memcpy(h + 36, "data", 4); memcpy(h + 40, &data, 4);
      fseek(f, 0, SEEK_SET); fwrite(h, 1, 44, f); fclose(f); f = NULL;
      fprintf(stderr, "[audiorec] done: %u frames (%.1f s)%c", frames, frames / 48000.0, 10); }
}

static void audio_mix_one_block(void)
{
    memset(s_mix_buffer, 0, sizeof(s_mix_buffer));
    const unsigned oc = s_out_ch;   /* host channels; > 2 = discrete surround via s_chmap */

    mutex_lock(&s_audio_mutex);

    for (int p = 0; p < CELL_AUDIO_PORT_MAX; p++) {
        AudioPortSlot* port = &s_ports[p];
        /* Diagnostic: a port that HOLDS PCM but was never started is inaudible
         * by design -- flag it once so "no PortStart" vs "no data" is decidable
         * from the log (LBP's Bink movie audio port sat exactly there). */
        if (port->in_use && !port->running && port->buffer) {
            static u8 warned[CELL_AUDIO_PORT_MAX];
            if (!warned[p]) {
                u32 probe = (u32)(port->param.nBlock * CELL_AUDIO_BLOCK_SAMPLES *
                                  port->param.nChannel);
                int nz = 0;
                for (u32 s = 0; s < probe; s += 64) if (port->buffer[s] != 0.0f) { nz = 1; break; }
                if (nz) {
                    warned[p] = 1;
                    fprintf(stderr, "[cellAudio] port %d HAS DATA but never started"
                            " -- game withheld PortStart\n", p);
                }
            }
        }
        if (!port->in_use || !port->running || !port->buffer)
            continue;

        u32 nch    = (u32)port->param.nChannel;
        u32 nblock = (u32)port->param.nBlock;
        float level = port->param.level;
        if (level <= 0.0f) level = 1.0f;
        if (level > 1.0f) level = 1.0f;

        /* Read one block at the current read_index */
        u32 block_idx = (u32)(port->read_index % nblock);
        u32 block_offset = block_idx * CELL_AUDIO_BLOCK_SAMPLES * nch;
        float* src = port->buffer + block_offset;

        /* AUDIO_RINGLOG=1 (with AUDIO_SENTINEL): for 300 ticks out of every
         * 3000, port 0's whole ring at read time -- '#' written since we last
         * consumed it, '.' still the sentinel, '>' marks the block read now --
         * to see where and when the producer writes. */
#ifdef _WIN32
        { static int rl = -1;
          if (rl < 0) { const char* e = getenv("AUDIO_RINGLOG"); rl = e ? atoi(e) : 0; }
          static unsigned tick;
          if (rl && p == 0 && (tick++ % 3000u) < 300u) {
              char map[40]; u32 b;
              for (b = 0; b < nblock && b < 32; b++) {
                  const uint32_t* w = (const uint32_t*)(port->buffer + b * CELL_AUDIO_BLOCK_SAMPLES * nch);
                  u32 nn = 0;
                  for (u32 i = 0; i < CELL_AUDIO_BLOCK_SAMPLES * nch; i += 61) if (w[i] != 0x00000080u) { nn = 1; break; }
                  map[b] = (b == block_idx) ? (nn ? 'R' : 'r') : (nn ? '#' : '.');
              }
              map[b] = 0;
              LARGE_INTEGER qc, qf2; QueryPerformanceCounter(&qc); QueryPerformanceFrequency(&qf2);
              fprintf(stderr, "[ring] t=%.2fms ridx=%llu [%s]%c",
                      (double)qc.QuadPart * 1000.0 / (double)qf2.QuadPart,
                      (unsigned long long)port->read_index, map, 10);
          } }
#endif
        /* AUDIO_PORTWAV=<file>: port 0's raw block as the game wrote it (nch
         * channels, big-endian float), to tell a broken producer from a broken
         * fold. ffmpeg -f f32be -ar 48000 -ac 8 -i <file> */
        { static FILE* _pf = (FILE*)-1;
          if (_pf == (FILE*)-1) { const char* e = getenv("AUDIO_PORTWAV"); _pf = e ? fopen(e, "wb") : NULL; }
          if (_pf && p == 0) fwrite(src, sizeof(float), CELL_AUDIO_BLOCK_SAMPLES * nch, _pf); }
        /* Resistance port (v132): F9 in game = record the next 20 s of port 0
         * (the game's 8-channel mix, before the stereo fold) to
         * logs/audiorec_N.wav, 48 kHz 32-bit float, 8 channels
         * (L R C LFE Ls Rs Lb Rb). For diagnosing wrong 3D sound positions:
         * which output channels a sound lands in. */
        if (p == 0) { audio_rec_block(src, nch); if (audio_stats_log()) audio_mode_monitor(src, nch); }
        /* v123: AUDIO_PORTWAV1=<file> -- the same for port 1 (libmixer: movies). */
        { static FILE* _pf1 = (FILE*)-1;
          if (_pf1 == (FILE*)-1) { const char* e = getenv("AUDIO_PORTWAV1"); _pf1 = e ? fopen(e, "wb") : NULL; }
          if (_pf1 && p == 1) fwrite(src, sizeof(float), CELL_AUDIO_BLOCK_SAMPLES * nch, _pf1); }
        /* Resistance port: underrun hold. A block that is still all zero right
         * after a block with sound is almost always one the game's producer
         * has not written yet (it runs late in a heavy frame) -- consuming it
         * played a 5 ms hole, the crackle. Instead, replay the last block
         * softer and DON'T advance the read index: the producer gets one more
         * block of lead, and the underrun turns into a 5 ms time stretch. At
         * most 2 holds in a row (genuine silence passes after 10 ms).
         * AUDIO_HOLD=0 = old behaviour. Gaps/holds logged every 5 s. */
        { static int hold_on = -1;
          if (hold_on < 0) { const char* e = getenv("AUDIO_HOLD"); hold_on = e ? atoi(e) : 0; }   /* v115: off -- it made the crackle worse and turned movie audio robotic */
          static unsigned char hist[CELL_AUDIO_PORT_MAX], run[CELL_AUDIO_PORT_MAX];
          static float last[CELL_AUDIO_PORT_MAX][CELL_AUDIO_BLOCK_SAMPLES * 8];
          static unsigned gaps, holds, blocks;
          /* raw big-endian words: +0.0 is 0, the -0.0 sentinel reads 0x00000080
           * on this little-endian host (as a host float it is a denormal, not 0) */
          int nz = 0;
          { const uint32_t* w = (const uint32_t*)src;
            for (u32 s2 = 0; s2 < CELL_AUDIO_BLOCK_SAMPLES * nch; s2 += 3)
                if (w[s2] != 0u && w[s2] != 0x00000080u) { nz = 1; break; } }
          { const uint32_t* w = (const uint32_t*)src; int wr = nz;
            for (u32 s2 = 0; !wr && s2 < CELL_AUDIO_BLOCK_SAMPLES * nch; s2 += 13) if (w[s2] != 0x00000080u) wr = 1;
            s_port_written[p] = (unsigned char)wr; }
          blocks++;
          /* v120 wait-hold: with AUDIO_SENTINEL (consumed blocks are -0.0), a
           * block still all sentinel was NEVER WRITTEN -- the producer is late,
           * not silent (libmixer writes its blocks in bursts that land 1-2
           * blocks behind the read position in heavy scenes; consumed, those
           * late writes replayed 43 ms stale = the crackle). Wait for it: play
           * the last block softly, do not consume, do not notify the guest
           * (it writes one block per notify). At most 3 ticks in a row.
           * AUDIO_WAITHOLD=0 off. */
          static int wait_on = -1;
          if (wait_on < 0) { const char* e = getenv("AUDIO_WAITHOLD"); wait_on = e ? atoi(e) : 0; }   /* v121: off -- heavy scenes only get 60-80% of the audio, holding made it unrecognisable */
          int unwritten = 0;
          if (wait_on && !nz) {
              const uint32_t* w = (const uint32_t*)src; unwritten = 1;
              for (u32 i = 0; i < CELL_AUDIO_BLOCK_SAMPLES * nch; i += 13) if (w[i] != 0x00000080u) { unwritten = 0; break; }
          }
          const int hold = ((hold_on && !nz && (hist[p] & 1) && run[p] < 2) ||
                            (unwritten && run[p] < 3)) && nch <= 8;
          if (hold) g_audio_held_tick = 1;
          if (hold) {
              holds++; run[p]++;
              const float* lp = last[p];
              if (oc > 2) {
                  float rows[AUDIO_CHMAP_MAX][AUDIO_CHMAP_MAX];
                  audio_chmap_rows(&s_chmap, nch, rows);
                  for (u32 s = 0; s < CELL_AUDIO_BLOCK_SAMPLES; s++)
                      for (u32 c = 0; c < nch; c++) {
                          const float v = ld_be_f32(&lp[s * nch + c]) * level * 0.6f;
                          for (u32 o = 0; o < oc; o++) s_mix_buffer[s * oc + o] += v * rows[c][o];
                      }
              } else
              for (u32 s = 0; s < CELL_AUDIO_BLOCK_SAMPLES; s++) {
                  float l = 0.0f, r = 0.0f;
                  if (nch >= 2) { l = ld_be_f32(&lp[s * nch]); r = ld_be_f32(&lp[s * nch + 1]); }
                  else l = r = ld_be_f32(&lp[s]);
                  if (nch == 8) {
                      const float c = ld_be_f32(&lp[s * 8 + 2]) * 0.707f + ld_be_f32(&lp[s * 8 + 3]) * 0.5f;
                      l += c + ld_be_f32(&lp[s * 8 + 4]) * 0.5f + ld_be_f32(&lp[s * 8 + 6]) * 0.3f;
                      r += c + ld_be_f32(&lp[s * 8 + 5]) * 0.5f + ld_be_f32(&lp[s * 8 + 7]) * 0.3f;
                  }
                  s_mix_buffer[s * 2 + 0] += l * level * 0.6f;
                  s_mix_buffer[s * 2 + 1] += r * level * 0.6f;
              }
          } else {
              if (nz && (hist[p] & 1) == 0 && (hist[p] & 0x6)) gaps++;
              run[p] = 0;
              hist[p] = (unsigned char)((hist[p] << 1) | (nz ? 1 : 0));
              if (nz && nch <= 8) memcpy(last[p], src, CELL_AUDIO_BLOCK_SAMPLES * nch * sizeof(float));
          }
#ifdef _WIN32
          { static ULONGLONG t0; ULONGLONG now = GetTickCount64(); if (!t0) t0 = now;
            if (now - t0 >= 5000) {
                if ((gaps || holds || g_audio_limited) && audio_stats_log())
                    fprintf(stderr, "[audio] 5 s: %u underrun gap(s), %u hold(s), %u limited, %u blocks%c",
                            gaps, holds, g_audio_limited, blocks, 10);
                gaps = holds = blocks = 0; g_audio_limited = 0; t0 = now;
            } }
#endif
          if (hold) continue;   /* block not consumed: no clear, no read-index advance */
        }

        /* AUDIO_PEAK diag: which blocks of this port's WHOLE ring hold data,
         * vs which block the read cursor is on -- distinguishes "writer never
         * writes" from "writer and reader cycle out of phase". */
        { static int s_pk = -1; if (s_pk < 0) s_pk = getenv("AUDIO_PEAK") ? 1 : 0;
          if (s_pk) { static _Thread_local unsigned _c;
            if ((++_c % 400) == 0) {
                char map[36]; u32 b;
                for (b = 0; b < nblock && b < 32; b++) {
                    const float* bp = port->buffer + b * CELL_AUDIO_BLOCK_SAMPLES * nch;
                    int nz = 0;
                    for (u32 s2 = 0; s2 < CELL_AUDIO_BLOCK_SAMPLES * nch; s2 += 16)
                        if (bp[s2] != 0.0f) { nz = 1; break; }
                    map[b] = nz ? '#' : '.';
                }
                map[b] = 0;
                fprintf(stderr, "[audio-ring] port %d ridx=%llu blk=%u ring=[%s]\n",
                        p, (unsigned long long)port->read_index, block_idx, map);
            } } }

        /* Resistance port (v124): the movie port's LFE is left out of the stereo
         * fold. v123 dumps: libmixer's port-1 output is the decoded AC3 x 0.42,
         * sample-exact on L/R/C/Ls/Rs, but its LFE channel carries the LFE at
         * 12x for the first 43 samples of EVERY 256-sample block -- a
         * 187.5 Hz rasp under every bass line (the movie "static"). That is
         * the title's own movie-audio callback (func_005FA060 scales sample
         * i+5 by 12.0 for i < 256 in steps of nch -- the PS3 does the same),
         * not a lift bug; dropping LFE is also what a standard Dolby stereo
         * downmix does. AUDIO_P1_LFE=<gain> (0.5 = old). */
        float lfe_gain = 0.5f;
        if (p == 1) { static float g1 = -1.0f;
                      if (g1 < 0.0f) { const char* e = getenv("AUDIO_P1_LFE"); g1 = e ? (float)atof(e) : 0.0f; }
                      lfe_gain = g1; }
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#endif
        /* AUDIO_P1_BACK=<gain> / AUDIO_P1_FOLD=dolby (opt-in diagnostics for the
         * movie "reverb" report): port 1's back pair (6/7) and side pair (4/5)
         * fold gains. Default 0.3 / 0.5 = unchanged. dolby = 0.707 sides, 0 backs. */
        float side_gain = 0.5f, back_gain = 0.3f;
        if (p == 1) { static float s1 = -1.0f, b1 = -1.0f;
                      if (s1 < 0.0f) { const char* f = getenv("AUDIO_P1_FOLD"); const char* b = getenv("AUDIO_P1_BACK");
                                       const int dolby = f && !_stricmp(f, "dolby");
                                       const float bv = b ? (float)atof(b) : (dolby ? 0.0f : 0.3f);
                                       b1 = bv < 0.0f ? 0.0f : bv;
                                       s1 = dolby ? 0.707f : 0.5f; }
                      side_gain = s1; back_gain = b1; }
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
        /* Resistance port (R1 #10, "tin can" movie audio): libmixer's TYPE2A
         * strip puts a 222-frame delayed copy of 2-ch movie audio on Ls/Rs;
         * folded back into stereo that is a 216 Hz comb filter. When the side
         * pair is detected to be the delayed fronts it is faded out of the
         * fold (loudness compensated). See audio_decomb.h.
         * AUDIO_P1_DECOMB=0 = old fold; AUDIO_P1_DECOMB_LAG=<frames>. */
        float dc_w0 = 1.0f, dc_w1 = 1.0f, dc_g0 = 1.0f, dc_g1 = 1.0f;
        if (p == 1 && nch == 8 && oc == 2) {
            static int dc_on = -1;
            static AudioDecomb dc;
            if (dc_on < 0) {
                const char* e = getenv("AUDIO_P1_DECOMB");
                const char* lg = getenv("AUDIO_P1_DECOMB_LAG");
                dc_on = e ? atoi(e) != 0 : 1;
                audio_decomb_init(&dc, lg ? (unsigned)atoi(lg) : AUDIO_DECOMB_DEFAULT_LAG);
                fprintf(stderr, "[audio] port 1 de-comb %s (lag %u)%c", dc_on ? "on" : "off (AUDIO_P1_DECOMB=0)", dc.lag, 10);
            }
            if (dc_on) {
                static float hf[CELL_AUDIO_BLOCK_SAMPLES * 8];
                for (u32 i = 0; i < CELL_AUDIO_BLOCK_SAMPLES * 8; i++) hf[i] = ld_be_f32(&src[i]);
                const int ch = audio_decomb_block(&dc, hf, CELL_AUDIO_BLOCK_SAMPLES, 8, side_gain);
                if (ch)
                    fprintf(stderr, "[audio] port 1: side pair %s (delayed-front corr %.2f at lag %u)%s%c",
                            ch > 0 ? "is a delayed front copy -- dropped from stereo fold" : "no longer a delayed copy (or silent ~1 s) -- folded",
                            dc.corr, dc.best_lag, ch > 0 ? " [tin-can fix]" : "", 10);
                dc_w0 = dc.w0; dc_w1 = dc.w1; dc_g0 = dc.g0; dc_g1 = dc.g1;
            }
        }
        /* Surround host output (GitHub R1 #39): every channel on its own speaker
         * (audio_chmap.h), no fold -- so no fold gains and no de-comb (the
         * delayed side copy is on its own speakers, not summed onto the fronts).
         * Port 1 keeps its movie-LFE gain (AUDIO_P1_LFE, default 0): the 12x
         * LFE burst would rasp on a subwoofer too. */
        if (oc > 2) {
            float rows[AUDIO_CHMAP_MAX][AUDIO_CHMAP_MAX];
            audio_chmap_rows(&s_chmap, nch, rows);
            if (p == 1 && nch >= 4)
                for (u32 o = 0; o < AUDIO_CHMAP_MAX; o++) rows[3][o] *= lfe_gain;
            for (u32 s = 0; s < CELL_AUDIO_BLOCK_SAMPLES; s++)
                for (u32 c = 0; c < nch && c < AUDIO_CHMAP_MAX; c++) {
                    const float v = ld_be_f32(&src[s * nch + c]) * level;
                    if (v == 0.0f) continue;
                    for (u32 o = 0; o < oc; o++) s_mix_buffer[s * oc + o] += v * rows[c][o];
                }
        } else
        for (u32 s = 0; s < CELL_AUDIO_BLOCK_SAMPLES; s++) {
            const float dt = (float)s / (float)CELL_AUDIO_BLOCK_SAMPLES;
            const float dc_w = dc_w0 + (dc_w1 - dc_w0) * dt;
            const float dc_g = dc_g0 + (dc_g1 - dc_g0) * dt;
            float left, right;
            if (nch >= 2) {
                left  = ld_be_f32(&src[s * nch + 0]) * level;
                right = ld_be_f32(&src[s * nch + 1]) * level;
            } else {
                /* Mono: duplicate to both channels */
                left = right = ld_be_f32(&src[s]) * level;
            }

            /* If 7.1, mix center and other channels into stereo */
            if (nch == 8) {
                float center = ld_be_f32(&src[s * 8 + 2]) * level * 0.707f;
                float lfe    = ld_be_f32(&src[s * 8 + 3]) * level * lfe_gain;
                float rl     = ld_be_f32(&src[s * 8 + 4]) * level * side_gain * dc_w;
                float rr     = ld_be_f32(&src[s * 8 + 5]) * level * side_gain * dc_w;
                float sl     = ld_be_f32(&src[s * 8 + 6]) * level * back_gain;
                float sr     = ld_be_f32(&src[s * 8 + 7]) * level * back_gain;
                left  += center + lfe + rl + sl;
                right += center + lfe + rr + sr;
            }

            s_mix_buffer[s * 2 + 0] += left * dc_g;
            s_mix_buffer[s * 2 + 1] += right * dc_g;
        }

        /* Firmware clears a ring-buffer block after consuming it. Besides
         * preventing stale PCM from replaying when a producer stalls, the
         * cleared block is an observable consumption signal for producers. */
        /* AUDIO_SENTINEL=1 (diagnostic): clear consumed blocks to -0.0 instead
         * of +0.0 (equal as floats, inaudible), then classify every block at
         * read time: still all -0.0 = the producer never wrote it (late);
         * all +0.0 = the producer wrote silence. Reported every 5 s. */
#ifdef _WIN32
        { static int sen = -1;
          if (sen < 0) { const char* e = getenv("AUDIO_SENTINEL"); sen = e ? atoi(e) : 1; }   /* v120: on (wait-hold needs it) */
          if (sen) {
              static unsigned unwritten, silent, total; static ULONGLONG t0;
              const uint32_t* w = (const uint32_t*)src;
              const u32 nw = CELL_AUDIO_BLOCK_SAMPLES * nch;
              u32 neg = 0, pos = 0;
              for (u32 i = 0; i < nw; i++) { if (w[i] == 0x00000080u) neg++; else if (w[i] == 0) pos++; }
              if (neg == nw) unwritten++; else if (pos == nw) silent++;
              total++;
              ULONGLONG now = GetTickCount64(); if (!t0) t0 = now;
              if (now - t0 >= 5000) {
                  if (audio_stats_log()) fprintf(stderr, "[audio-sentinel] 5 s: %u blocks never written, %u written as silence, %u total%c",
                          unwritten, silent, total, 10);
                  unwritten = silent = total = 0; t0 = now;
              }
              uint32_t* ww = (uint32_t*)src;
              for (u32 i = 0; i < nw; i++) ww[i] = 0x00000080u;   /* -0.0f, big-endian */
          } else
        memset(src, 0, CELL_AUDIO_BLOCK_SAMPLES * nch * sizeof(float)); }
#else
        memset(src, 0, CELL_AUDIO_BLOCK_SAMPLES * nch * sizeof(float));
#endif

        /* Keep the monotonic counter for tags/timestamps, but publish the
         * ring slot to the guest. SurMixer multiplies this value by the block
         * size directly; an unbounded counter walks beyond the audio buffer. */
        port->read_index++;
        { extern uint64_t ps3_guest_system_time_us(void); port->ts_us = ps3_guest_system_time_us(); }
        /* AUDIO_LEAD (audio_publish_read_index): Fall of Man's libmixer writes the block AT the published
         * index -- the one consumed 5.3 ms later -- so any wake-up later than one block left that block
         * unwritten (AUDIO_SENTINEL: up to 27% of blocks "never written" in heavy scenes). A lead gives it
         * slack at the cost of latency. 0 = old behaviour. */
        audio_publish_read_index(port, nblock);
    }

    mutex_unlock(&s_audio_mutex);

    /* PC remaster: full dynamic range (PORT_AUDIO_FULL_RANGE=1, default off). The limiter below pulls the gain
     * down on every block that would clip and lets it recover over ~0.3 s, so loud scenes (most of all with the
     * 7.1 -> stereo fold, whose gains sum to ~3) pump and lose their punch. With this on the whole mix gets a fixed
     * 6 dB of headroom first: quiet and loud parts keep their original distance and the limiter only catches the
     * rare peak that is still too hot. Turn the Windows / amplifier volume up to match. */
    { int fr = s_audio_full_range;
      if (fr < 0) { const char* e = getenv("PORT_AUDIO_FULL_RANGE"); fr = e && *e && *e != '0'; s_audio_full_range = fr;
                    if (fr) fprintf(stderr, "[audio] full dynamic range: fixed -6 dB headroom, limiter as a safety net only%c", 10); }
      if (fr) for (u32 i = 0; i < CELL_AUDIO_BLOCK_SAMPLES * oc; i++) s_mix_buffer[i] *= 0.5f; }

    /* Resistance port: limiter instead of a bare clip. The 7.1 -> stereo fold
     * above adds centre, LFE and four surrounds into each side (gains summing
     * to ~3), so loud passages -- explosions, a movie's bass line -- went far
     * past full scale and the hard clip below turned them into crackle. A
     * block whose peak would clip has its gain pulled down to fit (the block
     * is known in full before output), then recovers over ~0.3 s
     * (audio_limit.h). AUDIO_LIMIT=0 = hard clip only. Peak reductions are
     * counted in the 5 s [audio] line.
     * AUDIO_LIMIT_SMOOTH (default on; 0 = old): the gain stays continuous --
     * the old limiter dropped it at sample 0 of each block it turned down, a
     * step of up to several dB at every 256-sample boundary while it held:
     * a click train in loud passages (GitHub R2 #12 crackle). */
    { static int lim = -1, smooth = -1; static float g = 1.0f;
      if (lim < 0) { const char* e = getenv("AUDIO_LIMIT"); lim = e ? atoi(e) : 1;
                     e = getenv("AUDIO_LIMIT_SMOOTH"); smooth = !(e && e[0] == '0' && !e[1]);
                     if (lim && !smooth) fprintf(stderr, "[audio] limiter: per-block gain steps (AUDIO_LIMIT_SMOOTH=0)%c", 10); }
      if (lim && (smooth ? audio_limit_block_smooth(s_mix_buffer, CELL_AUDIO_BLOCK_SAMPLES, oc, &g)
                         : audio_limit_block_step(s_mix_buffer, CELL_AUDIO_BLOCK_SAMPLES, oc, &g)))
          g_audio_limited++; }
    /* PC port: master volume (PORT_VOLUME=0..100, default 100) and mono downmix (PORT_AUDIO_MONO=1),
     * ps3emu/port_pc_extras.h; the F9 menu changes them live (cellaudio_set_pc_mix). */
    if (g_port_volume_pct < 0) {
        g_port_volume_pct = pcx_parse_pct(getenv("PORT_VOLUME"), 100, 0, 100);
        const char* e = getenv("PORT_AUDIO_MONO"); g_port_audio_mono = e && *e && *e != '0';
        if (g_port_volume_pct != 100 || g_port_audio_mono)
            fprintf(stderr, "[audio] master volume %d%%%s%c", g_port_volume_pct, g_port_audio_mono ? ", mono" : "", 10);
    }
    if (oc > 2) audio_chmap_apply_volume(s_mix_buffer, CELL_AUDIO_BLOCK_SAMPLES, &s_chmap, g_port_volume_pct / 100.0f, g_port_audio_mono);
    else pcx_audio_apply(s_mix_buffer, CELL_AUDIO_BLOCK_SAMPLES, g_port_volume_pct / 100.0f, g_port_audio_mono);
    /* PC remaster: high-frequency cut for tinnitus / sensitive hearing (PORT_AUDIO_HFCUT = cutoff in Hz,
     * e.g. 8000 or 5000; default off), audio_post.h. */
    { static int hz = -1; static unsigned hf_oc = 0; static AudioHfCut hf;
      if (hz < 0) { const char* e = getenv("PORT_AUDIO_HFCUT"); hz = e ? atoi(e) : 0; if (hz < 0) hz = 0;
                    if (hz) fprintf(stderr, "[audio] high-frequency cut above %d Hz (PORT_AUDIO_HFCUT)%c", hz, 10); }
      if (hz) { if (hf_oc != oc) { audio_hfcut_init(&hf, (float)hz, 48000.0f); hf_oc = oc; }
                audio_hfcut_block(&hf, s_mix_buffer, CELL_AUDIO_BLOCK_SAMPLES, oc); } }
    /* PC port: fade the background mute in / out over 150 ms (PORT_AUDIO_FADE=0 = old: cut at the device) */
    { static float fade_g = 1.0f;
      if (s_audio_fade < 0) { const char* e = getenv("PORT_AUDIO_FADE"); s_audio_fade = !(e && e[0] == '0' && !e[1]); }
      if (s_audio_fade) s_audio_fade_silent = audio_fade_block(s_mix_buffer, CELL_AUDIO_BLOCK_SAMPLES, oc, &fade_g, g_ps3_audio_mute_rt != 0);
      { static int was = 0, n = 0;
        if (s_audio_fade_silent != was && n++ < 20) fprintf(stderr, "[audio] background mute: %s%c", s_audio_fade_silent ? "faded out" : "back, fading in", 10);
        was = s_audio_fade_silent; } }
    /* Clip to [-1.0, 1.0] */
    for (u32 i = 0; i < CELL_AUDIO_BLOCK_SAMPLES * oc; i++) {
        if (s_mix_buffer[i] > 1.0f) s_mix_buffer[i] = 1.0f;
        if (s_mix_buffer[i] < -1.0f) s_mix_buffer[i] = -1.0f;
    }
}

/* ---------------------------------------------------------------------------
 * Mixing thread
 * -----------------------------------------------------------------------*/

static void audio_notify_event_queues(void)
{
    /* Push the audio-period event (data1 = CELL_AUDIO_EVENT_MIX = 0) to each
     * registered notify queue, so the game's audio loop (blocked on
     * sys_event_queue_receive) wakes once per block and writes the next one.
     * Resolve the queue by its ipc_key (set via cellAudioSetNotifyEventQueue). */
    for (int i = 0; i < CELL_AUDIO_MAX_NOTIFY_EVENT_QUEUES; i++) {
        if (!s_notify_queues[i].in_use) continue;
        uint32_t qid = sys_event_find_queue_by_key(s_notify_queues[i].key);
        if (qid)
            sys_event_queue_push_by_id(qid, s_notify_queues[i].key,
                                       0 /*CELL_AUDIO_EVENT_MIX*/, 0, 0);
    }
}

#ifdef _WIN32
/* Is a port that was producing (its last block held data) now about to be
 * read with its next block still the -0.0 sentinel, i.e. the guest producer
 * is late? Used by the SoundTouch stage's late-block wait. */
static int audio_pending_ports(void)
{
    int np = 0;
    mutex_lock(&s_audio_mutex);
    for (int p = 0; p < CELL_AUDIO_PORT_MAX; p++) {
        AudioPortSlot* port = &s_ports[p];
        if (!port->in_use || !port->running || !port->buffer || !s_port_written[p]) continue;
        const u32 nch = (u32)port->param.nChannel, nblock = (u32)port->param.nBlock;
        if (nch > 8 || nblock == 0 || nblock > 32) continue;
        const u32 nw = CELL_AUDIO_BLOCK_SAMPLES * nch;
        const uint32_t* w = (const uint32_t*)(port->buffer + (u32)(port->read_index % nblock) * nw);
        int miss = 1;
        for (u32 i = 0; i < nw; i += 5) if (w[i] != 0x00000080u) { miss = 0; break; }
        np += miss;
    }
    mutex_unlock(&s_audio_mutex);
    return np;
}

/* PORT_AUDIO_ELASTIC (audio_elastic.h). */
static double audio_el_now_ms(void)
{
    LARGE_INTEGER q, f; QueryPerformanceCounter(&q); QueryPerformanceFrequency(&f);
    return (double)q.QuadPart * 1000.0 / (double)f.QuadPart;
}

static int audio_el_port_ok(const AudioPortSlot* port)
{
    if (!port->in_use || !port->running || !port->buffer) return 0;
    const u32 nch = (u32)port->param.nChannel, nblock = (u32)port->param.nBlock;
    return nch >= 1 && nch <= 8 && nblock >= 2 && nblock <= 32;
}

/* 1 = a port that is feeding sound has no block at its cursor yet (the caller waits while the host buffer
 * holds the floor, else conceals). */
static int audio_el_gate(void)
{
    const double now = audio_el_now_ms();
    int late = 0;
    mutex_lock(&s_audio_mutex);
    for (int p = 0; p < CELL_AUDIO_PORT_MAX; p++) {
        AudioPortSlot* port = &s_ports[p];
        AudioElPort* e = &s_el_port[p];
        if (!audio_el_port_ok(port)) { e->wait_t0 = 0.0; continue; }
        const u32 nch = (u32)port->param.nChannel, nblock = (u32)port->param.nBlock;
        if (port->read_index < nblock) continue;   /* first lap: PortOpen's zeros */
        const u32 nw = CELL_AUDIO_BLOCK_SAMPLES * nch, bi = (u32)(port->read_index % nblock);
        const uint32_t* base = (const uint32_t*)port->buffer;
        const int st = audio_el_block_state(base + bi * nw, nw, nch);
        int ahead = 0;
        if (st == 0 && audio_el_active(e, now))
            for (u32 k = 1; k < nblock && !ahead; k++) ahead = audio_el_block_written(base + ((bi + k) % nblock) * nw, nw);
        const unsigned gu = s_el.giveup, owed = s_el.debt;
        if (audio_el_port_gate(&s_el, e, st, ahead, port->read_index, now)) late = 1;
        else if (s_el.giveup != gu) {
            static int n = 0;
            if (n < 50) { n++;
                fprintf(stderr, "[audio] port %d: no block for %.0f ms: elastic gives up, port quiet until the game "
                        "writes again (%u block(s) owed, forgiven)%c", p, s_el.cap_ms, owed, 10); }
        }
    }
    mutex_unlock(&s_audio_mutex);
    return late;
}

/* Consume one block on every running port without playing it when that loses nothing (each is digital
 * silence the game wrote, or the unwritten block of a port that is not feeding): repays one concealed
 * block. 1 = consumed (the game is notified: a period passed for it). */
static int audio_el_repay(void)
{
    const double now = audio_el_now_ms();
    int any = 0, ok = 1;
    mutex_lock(&s_audio_mutex);
    for (int p = 0; p < CELL_AUDIO_PORT_MAX && ok; p++) {
        AudioPortSlot* port = &s_ports[p];
        if (!audio_el_port_ok(port)) continue;
        const u32 nch = (u32)port->param.nChannel, nblock = (u32)port->param.nBlock;
        if (port->read_index < nblock) { ok = 0; break; }
        const u32 nw = CELL_AUDIO_BLOCK_SAMPLES * nch;
        const uint32_t* w = (const uint32_t*)port->buffer + (u32)(port->read_index % nblock) * nw;
        const int st = audio_el_block_state(w, nw, nch);
        if (!audio_el_port_repayable(&s_el_port[p], st, st == 1 ? audio_el_block_nonzero(w, nw) : 0, now)) ok = 0;
        any = 1;
    }
    if (ok && any) {
        extern uint64_t ps3_guest_system_time_us(void);
        const uint64_t ts = ps3_guest_system_time_us();
        for (int p = 0; p < CELL_AUDIO_PORT_MAX; p++) {
            AudioPortSlot* port = &s_ports[p];
            if (!audio_el_port_ok(port)) continue;
            const u32 nch = (u32)port->param.nChannel, nblock = (u32)port->param.nBlock;
            const u32 nw = CELL_AUDIO_BLOCK_SAMPLES * nch, bi = (u32)(port->read_index % nblock);
            uint32_t* w = (uint32_t*)port->buffer + bi * nw;
            for (u32 i = 0; i < nw; i++) w[i] = AUDIO_EL_SENTINEL_BE;
            port->read_index++;
            port->ts_us = ts;
            audio_publish_read_index(port, nblock);
        }
        audio_el_on_repaid(&s_el);
    }
    mutex_unlock(&s_audio_mutex);
    if (ok && any) audio_notify_event_queues();
    return ok && any;
}

/* Affinity of the mixer thread: off the cores main_core_keeper
 * (project/debugtools.inc) reserves for the main guest thread
 * (RFOM_MAIN_CPU, default 2) and the RSX FIFO thread (RFOM_FIFO_CPU,
 * default 4) -- both ~100% busy; a mixer sharing their core waits for its
 * time slice. Same conditions as the keeper (>= 12 logical CPUs or
 * RFOM_MAIN_CORE=1; RFOM_MAIN_CORE=0 off), set from the start instead of
 * when the keeper first runs. PORT_AUDIO_CPU=<n> pins to logical CPU n,
 * -1 leaves the affinity alone. `def_on` = the default applies. */
static void audio_thread_affinity(int def_on, char* desc, size_t dn)
{
    snprintf(desc, dn, "any CPU");
    const char* e = getenv("PORT_AUDIO_CPU");
    DWORD_PTR proc = 0, sys = 0;
    if (!GetProcessAffinityMask(GetCurrentProcess(), &proc, &sys) || !proc) return;
    if (e && *e) {
        const int c = atoi(e);
        if (c < 0 || c >= 64 || !(proc >> c & 1)) return;
        if (SetThreadAffinityMask(GetCurrentThread(), (DWORD_PTR)1 << c)) snprintf(desc, dn, "CPU %d (PORT_AUDIO_CPU)", c);
        return;
    }
    if (!def_on) return;
    const char* k = getenv("RFOM_MAIN_CORE");
    if (k && *k && atoi(k) == 0) return;
    int n = 0; for (DWORD_PTR m = proc; m; m &= m - 1) n++;
    if (n < 12 && !(k && atoi(k) > 0)) return;
    SYSTEM_LOGICAL_PROCESSOR_INFORMATION buf[256];
    DWORD len = sizeof buf;
    const int topo = GetLogicalProcessorInformation(buf, &len) != 0;
    DWORD_PTR mask = proc;
    const char* names[2] = { "RFOM_MAIN_CPU", "RFOM_FIFO_CPU" };
    const int defs[2] = { 2, 4 };
    for (int i = 0; i < 2; i++) {
        const char* v = getenv(names[i]);
        const int c = (v && *v) ? atoi(v) : defs[i];
        if (c < 0 || c >= 64) continue;
        DWORD_PTR core = ((DWORD_PTR)1 << c) | ((DWORD_PTR)1 << (c ^ 1));
        if (topo)
            for (DWORD j = 0; j < len / sizeof buf[0]; j++)
                if (buf[j].Relationship == RelationProcessorCore && (buf[j].ProcessorMask >> c & 1)) { core = buf[j].ProcessorMask; break; }
        if ((mask & ~core) != 0) mask &= ~core;
    }
    if (mask != proc && SetThreadAffinityMask(GetCurrentThread(), mask))
        snprintf(desc, dn, "mask 0x%llX (off the main/FIFO cores)", (unsigned long long)mask);
}

/* Host thread id of the mixer (project/debugtools.inc: P-core placement). */
static volatile unsigned long s_audio_mix_tid = 0;
unsigned long cellAudio_mix_host_tid(void) { return s_audio_mix_tid; }

typedef HANDLE (WINAPI* audio_avset_fn)(LPCWSTR, LPDWORD);
typedef BOOL   (WINAPI* audio_avrevert_fn)(HANDLE);
static unsigned __stdcall audio_mix_thread_func(void* arg)
{
    (void)arg;
    s_audio_mix_tid = GetCurrentThreadId();
    printf("[cellAudio] Mixing thread started\n");

    /* This thread is the audio clock. Priority is set here, by the thread
     * itself, before MMCSS (a SetThreadPriority from the creating thread
     * could land after the MMCSS registration and undo it). AUDIO_MIX_PRIO=0
     * leaves it normal. With the SoundTouch stage on, MMCSS "Pro Audio" too
     * (what WASAPI clients and RPCS3's backends get): the real-time priority
     * band, above every TIME_CRITICAL game/SPU thread. PORT_AUDIO_MMCSS=0
     * off. */
    const int ao_want = audio_stage_wanted();
    const char* prio_s = "normal";
    { const char* e = getenv("AUDIO_MIX_PRIO");
      if (!e || atoi(e)) { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL); prio_s = "TIME_CRITICAL"; } }
    HANDLE mmcss = NULL; audio_avrevert_fn av_revert = NULL; DWORD mm_err = 0; int mm_want;
    { const char* e = getenv("PORT_AUDIO_MMCSS"); mm_want = (e && *e) ? atoi(e) != 0 : ao_want; }
    if (mm_want) {
        HMODULE av = LoadLibraryW(L"avrt.dll");
        audio_avset_fn av_set = av ? (audio_avset_fn)(void*)GetProcAddress(av, "AvSetMmThreadCharacteristicsW") : NULL;
        av_revert = av ? (audio_avrevert_fn)(void*)GetProcAddress(av, "AvRevertMmThreadCharacteristics") : NULL;
        DWORD idx = 0;
        if (av_set) mmcss = av_set(L"Pro Audio", &idx);
        if (!mmcss) mm_err = av_set ? GetLastError() : (DWORD)-1;
    }
    char aff[96];
    audio_thread_affinity(ao_want, aff, sizeof aff);

    /* Pace to the device clock. The PS3 consumes one block every 5.33 ms;
     * the old Sleep(2)/Sleep(5) loop keyed on a queue depth the 1056-frame
     * WASAPI buffer can never reach, so it mixed ~225 blocks/s and the device
     * dropped the surplus: 20% of the audio thrown away, and a guest mixer
     * (GH3's FMOD) that could not keep ahead of the read index played gaps.
     * With no device, pace on the performance counter instead. */
    LARGE_INTEGER qf, q0; QueryPerformanceFrequency(&qf); QueryPerformanceCounter(&q0);
    unsigned long long blocks = 0;
    /* Resistance port (v115): mix on a steady 5.33 ms clock, like the PS3,
     * and feed the device from a small FIFO. Pacing on device room mixed in
     * bursts -- the WASAPI event fires every ~10 ms, and each wake took two
     * or more blocks back to back -- so the guest's read index jumped ahead
     * of a producer that keeps only a block or two of lead: "underrun gaps"
     * even at full frame rate, more under load. AUDIO_STEADY=0 = old pacing. */
    static int steady = -1;
    if (steady < 0) { const char* e = getenv("AUDIO_STEADY"); steady = e ? atoi(e) : 1; }
    enum { FIFO_N = 24 };
    static float fifo[FIFO_N][CELL_AUDIO_BLOCK_SAMPLES * AUDIO_CHMAP_MAX];
    unsigned fhead = 0, fcount = 0;
    HANDLE tmr = CreateWaitableTimerExW(NULL, NULL, 0x00000002 /* HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
    if (!tmr) tmr = CreateWaitableTimerW(NULL, FALSE, NULL);
    /* PORT_AUDIO_STRETCH (default 1): the SoundTouch output stage
     * (audio_out.h), following RPCS3's "audio buffering" + "time stretching".
     * Mixed blocks go to a ring buffer of PORT_AUDIO_BUFFER_MS; the device is
     * kept topped up from it through SoundTouch, which plays slower (pitch
     * kept) while the buffer is below PORT_AUDIO_STRETCH_THRESHOLD % of the
     * target and recovers to tempo 1 as it refills; if it still runs dry the
     * tail is faded out to silence. When a producing port's next block is
     * still unwritten at its read, the mixer waits up to
     * PORT_AUDIO_LATE_WAIT_MS (default 20) for it -- the guest clock slips
     * and the stretcher absorbs the slip -- and while the buffer is below
     * target the guest clock runs AUDIO_CATCHUP_PCT (default 3) % fast to
     * rebuild it. PORT_AUDIO_STRETCH=0: the FIFO path below, unchanged. */
    AudioOut* ao = NULL;
    /* audio_adapt.h: PORT_AUDIO_DRIFT (default 1) smooth clock-drift steering of the guest block clock;
     * PORT_AUDIO_ADAPTIVE (default 1) raises the target after a bad 10 s window, up to
     * PORT_AUDIO_BUFFER_MAX_MS (default 300); PORT_AUDIO_UNDERRUN_LOG=1 the 10 s underrun line (default: on only
     * with PORT_AUDIO_LOG) */
    int drift_on, adapt_on, ulog_on; unsigned adapt_max_ms;
    { const char* e = getenv("PORT_AUDIO_DRIFT"); drift_on = !(e && *e == '0');
      e = getenv("PORT_AUDIO_ADAPTIVE"); adapt_on = !(e && *e == '0');
      e = getenv("PORT_AUDIO_UNDERRUN_LOG"); ulog_on = e ? (*e != '0') : audio_stats_log();
      e = getenv("PORT_AUDIO_BUFFER_MAX_MS"); adapt_max_ms = (e && *e) ? (unsigned)atoi(e) : 300;
      if (adapt_max_ms > 500) adapt_max_ms = 500;
      if (adapt_max_ms < audio_buffer_ms()) adapt_max_ms = audio_buffer_ms(); }
    AudioDrift drift; memset(&drift, 0, sizeof drift);
    AudioAdapt adapt; audio_adapt_init(&adapt, audio_buffer_ms(), adapt_on ? adapt_max_ms : audio_buffer_ms());
    if (ao_want && audio_backend_room() >= 0) {
        AudioOutConfig cfg;
        audio_out_default_config(&cfg, CELL_AUDIO_SAMPLE_RATE, audio_buffer_ms());
        cfg.channels = s_out_ch;
        unsigned period = 0;
#if AUDIO_BACKEND_WASAPI
        period = (unsigned)(s_wasapi_period_100ns * CELL_AUDIO_SAMPLE_RATE / 10000000);
#endif
        audio_out_env_config(&cfg, period);
        { const int room = audio_backend_room() + (int)audio_backend_queued_samples();
          if (room > 0 && cfg.device_frames > (unsigned)room) cfg.device_frames = (unsigned)room; }
        /* room for the largest adaptive target (audio_out_set_target keeps it <= half the ring) */
        if (cfg.ring_frames < 2 * adapt.max_ms * (CELL_AUDIO_SAMPLE_RATE / 1000)) cfg.ring_frames = 2 * adapt.max_ms * (CELL_AUDIO_SAMPLE_RATE / 1000);
        ao = audio_out_create(&cfg);
    }
    AudioOutStats acc_log, acc_win;
    memset(&acc_log, 0, sizeof acc_log); memset(&acc_win, 0, sizeof acc_win);
    ULONGLONG aw_t0 = GetTickCount64();
    unsigned sess_underruns = 0, dev_dry_total = 0, win_dry0 = 0;
    static float ao_buf[4096 * AUDIO_CHMAP_MAX];
    const long long period_q = (long long)CELL_AUDIO_BLOCK_SAMPLES * qf.QuadPart / CELL_AUDIO_SAMPLE_RATE;
    unsigned target_frames = audio_buffer_ms() * CELL_AUDIO_SAMPLE_RATE / 1000;
    int ao_log_ms = 0, late_ms = 20, catchup = 3, pause_freeze = 1;
    { const char* e = getenv("PORT_AUDIO_LOG"); const char* p = getenv("R2_RSX_PROF");
      if (e && *e) ao_log_ms = atoi(e) == 0 ? 0 : (atoi(e) == 1 ? 1000 : atoi(e) < 100 ? 1000 : atoi(e));
      else if (p && *p && atoi(p)) ao_log_ms = 1000;
      e = getenv("PORT_AUDIO_LATE_WAIT_MS"); if (e && *e) late_ms = atoi(e);
      if (late_ms < 0) late_ms = 0; if (late_ms > 40) late_ms = 40;
      e = getenv("AUDIO_CATCHUP_PCT"); if (e && *e) catchup = atoi(e);
      if (catchup < 0) catchup = 0; if (catchup > 20) catchup = 20;
      e = getenv("PORT_AUDIO_PAUSE_FREEZE"); if (e && *e) pause_freeze = atoi(e) != 0; }
    ULONGLONG ao_t0 = GetTickCount64();
    /* PORT_AUDIO_REOPEN (default 1; 0 = the old behaviour, silent for the rest
     * of the session): when the open device goes away, re-open the default
     * device, checked once a second; after 10 failed re-opens, every 5 s. */
    int reopen_on; long dev_lost = 0; unsigned reopen_tries = 0; ULONGLONG reopen_t0 = ao_t0;
    { const char* e = getenv("PORT_AUDIO_REOPEN"); reopen_on = !(e && *e && atoi(e) == 0); }
    /* PORT_AUDIO_FOCUS_REPRIME (default 1; 0 = off), as in R2 / R3: after the guest audio clock was
     * held >= PORT_AUDIO_REPRIME_HOLD_MS (default 500: the F10 PC menu, a focus pause) or the window
     * regained focus, drop what the output stage still holds -- ring, SoundTouch state and tempo --
     * and re-prime to the target with fresh audio. Costs one buffer (~100 ms) of silence. */
    int focus_reprime, reprime_hold_ms; long focus_seen = g_port_audio_focus_gen; int want_restart = 0, was_held = 0;
    { const char* e = getenv("PORT_AUDIO_FOCUS_REPRIME"); focus_reprime = !(e && *e && (atoi(e) == 0 && *e == '0' || !_stricmp(e, "off") || !_stricmp(e, "false") || !_stricmp(e, "no")));
      e = getenv("PORT_AUDIO_REPRIME_HOLD_MS"); reprime_hold_ms = (e && *e) ? atoi(e) : 500;
      if (reprime_hold_ms < 0) reprime_hold_ms = 0; }
    ULONGLONG hold_t0 = 0;
    int primed = 0, dev_dry_flag = 0;
    unsigned dev_dry = 0, waits = 0, caught = 0, gave_up = 0, resyncs = 0;
    long long slip_q = 0, wait_q0 = 0, late_max_q = 0;
    float el_last[AUDIO_CHMAP_MAX] = { 0 };   /* PORT_AUDIO_ELASTIC: last output frame */
    { char dev[160], mm[48], outs[256];
#if AUDIO_BACKEND_WASAPI
      if (s_wasapi_client)
          snprintf(dev, sizeof dev, "WASAPI shared %s (engine period %.1f ms), buffer %u frames (%.0f ms)",
                   s_wasapi_event ? "event" : "polled", s_wasapi_period_100ns / 10000.0,
                   (unsigned)s_wasapi_buf_frames, s_wasapi_buf_frames * 1000.0 / CELL_AUDIO_SAMPLE_RATE);
      else
#endif
          snprintf(dev, sizeof dev, "NO DEVICE (clock pacing, silent)");
      if (mmcss) snprintf(mm, sizeof mm, "Pro Audio");
      else if (!mm_want) snprintf(mm, sizeof mm, "off");
      else snprintf(mm, sizeof mm, "FAILED (%ld)", (long)mm_err);
      if (ao) { const AudioOutConfig* c = audio_out_config(ao);
                snprintf(outs, sizeof outs, "SoundTouch stretch (below %.0f%% of the target, min tempo %.2f, device queue %u ms, fade %u ms), "
                         "late-block wait %d ms, catch-up %d%% (clock drift steer %s), target %s",
                         c->threshold * 100.0, c->min_tempo, c->device_frames * 1000 / c->rate, c->fade_frames * 1000 / c->rate,
                         late_ms, catchup, drift_on ? "smooth" : "bang-bang", adapt.max_ms > adapt.base_ms ? "adaptive" : "fixed"); }
      else snprintf(outs, sizeof outs, "legacy FIFO%s", ao_want ? " (no device)" : " [PORT_AUDIO_STRETCH=0]");
      fprintf(stderr, "[audio] output: %s; target buffer %u ms, %s, mixer %s, MMCSS %s, affinity %s, %s pacing, %d logical CPUs, elastic %s%c",
              dev, ao ? audio_buffer_ms() : 0u, outs, prio_s, mm, aff, steady ? "steady" : "device", audio_host_cpus(),
              audio_elastic_on() ? "on (PORT_AUDIO_ELASTIC)" : "off", 10); }
    while (s_mix_thread_running) {
        if (g_port_audio_focus_gen != focus_seen) {
            focus_seen = g_port_audio_focus_gen;
            reopen_t0 = 0;                        /* device health check on this pass */
            if (focus_reprime) want_restart = 1;
        }
        if (want_restart && !g_ps3_host_paused) {
            want_restart = 0;
            if (ao) {
                AudioOutConfig c = *audio_out_config(ao);
                c.channels = s_out_ch;
                const int room = audio_backend_room() + (int)audio_backend_queued_samples();
                if (room > 0 && c.device_frames > (unsigned)room) c.device_frames = (unsigned)room;
                AudioOut* n = audio_out_create(&c);
                if (n) { audio_out_destroy(ao); ao = n; }
            }
            fhead = fcount = 0; primed = 0; dev_dry_flag = 0; wait_q0 = 0;
            audio_drift_reset(&drift);
            { LARGE_INTEGER t; QueryPerformanceCounter(&t);
              q0.QuadPart = t.QuadPart - (long long)(blocks * CELL_AUDIO_BLOCK_SAMPLES * qf.QuadPart / CELL_AUDIO_SAMPLE_RATE); }
            fprintf(stderr, "[audio] output restarted (focus regained / long hold): re-priming to the target "
                            "(PORT_AUDIO_FOCUS_REPRIME=0 off)%c", 10);
        }
        if (reopen_on) {
            const ULONGLONG tn = GetTickCount64();
            if (tn - reopen_t0 >= (dev_lost && reopen_tries >= 10 ? 5000u : 1000u)) {
                reopen_t0 = tn;
                const long h = audio_backend_health();
                if (h && !dev_lost) {
                    dev_lost = h; reopen_tries = 0;
                    fprintf(stderr, "[audio] output device lost (0x%08lX): re-opening the default device "
                                    "(PORT_AUDIO_REOPEN=0 keeps it closed)%c", (unsigned long)h, 10);
                }
                if (dev_lost) {
                    reopen_tries++;
                    if (audio_backend_reopen() == 0) {
#if AUDIO_BACKEND_WASAPI
                        fprintf(stderr, "[audio] output device re-opened after %u attempt(s): buffer %u frames%c",
                                reopen_tries, (unsigned)s_wasapi_buf_frames, 10);
#endif
                        if (ao) {   /* drop the audio queued while the device was gone */
                            AudioOutConfig c = *audio_out_config(ao);
                            c.channels = s_out_ch;   /* the new default device may have another layout */
                            const int room = audio_backend_room() + (int)audio_backend_queued_samples();
                            if (room > 0 && c.device_frames > (unsigned)room) c.device_frames = (unsigned)room;
                            AudioOut* n = audio_out_create(&c);
                            if (n) { audio_out_destroy(ao); ao = n; }
                        }
                        fhead = fcount = 0; primed = 0; dev_dry_flag = 0;
                        audio_drift_reset(&drift);
                        dev_lost = 0;
                    } else if (reopen_tries == 1 || reopen_tries % 30 == 0) {
                        fprintf(stderr, "[audio] output device re-open failed (attempt %u), retrying every %s%c",
                                reopen_tries, reopen_tries >= 10 ? "5 s" : "second", 10);
                    }
                }
            }
        }
        if (steady) {
            if (ao) {
                /* the device itself ran dry since the last pass (it played a hole) */
                if (primed) {
                    if (audio_backend_room() >= 0 && audio_backend_queued_samples() == 0) { if (!dev_dry_flag) { dev_dry++; dev_dry_total++; dev_dry_flag = 1; } }
                    else dev_dry_flag = 0;
                }
                /* 1. keep the device topped up to its queue cap from the ring
                 * (the rest of the buffer stays in the ring, where the tempo
                 * still applies to it) */
                if (audio_backend_room() >= 0) {
                    const unsigned cap = audio_out_config(ao)->device_frames;
                    for (;;) {
                        const int room = audio_backend_room();
                        if (room <= 0) break;
                        const unsigned dq = audio_backend_queued_samples();
                        if (dq >= cap) break;
                        unsigned n = cap - dq;
                        if (n > (unsigned)room) n = (unsigned)room;
                        if (n > 4096) n = 4096;
                        const unsigned got = audio_out_render(ao, ao_buf, n, dq);
                        if (!got) break;
                        audio_backend_submit(ao_buf, got);
                    }
                    if (!audio_out_is_dry(ao)) primed = 1;
                }
            } else
            /* 1. drain the FIFO into the device as far as it has room */
            while (fcount) {
                const int room = audio_backend_room();
                if (room >= 0 && room < CELL_AUDIO_BLOCK_SAMPLES) break;
                const unsigned tail = (fhead + FIFO_N - fcount) % FIFO_N;
                if (room >= 0) audio_backend_submit(fifo[tail], CELL_AUDIO_BLOCK_SAMPLES);
                fcount--;
            }
            /* 2. next block due on the guest clock? */
            LARGE_INTEGER now; QueryPerformanceCounter(&now);
            const long long due = q0.QuadPart +
                (long long)(blocks * CELL_AUDIO_BLOCK_SAMPLES * qf.QuadPart / CELL_AUDIO_SAMPLE_RATE);
            if (now.QuadPart < due) {
                long long wait100ns = (due - now.QuadPart) * 10000000LL / qf.QuadPart;
                if (wait100ns > 20000) wait100ns = 20000;          /* <= 2 ms, then re-check the device */
                if (tmr) { LARGE_INTEGER d; d.QuadPart = -wait100ns;
                           SetWaitableTimer(tmr, &d, 0, NULL, NULL, FALSE);
                           WaitForSingleObject(tmr, 5); }
                else Sleep(1);
                continue;
            }
            /* PC menu / focus pause (g_ps3_host_paused): the game's threads are parked, so its
             * blocks never arrive and every tick used to wait late_ms -- the buffer drained into
             * the 0.5x stretch zone and resume crunched (GitHub issue #6). Hold the guest clock
             * (no block consumed, no event) and keep the device fed with silence, so resume
             * continues at the same buffer level. PORT_AUDIO_PAUSE_FREEZE=0: old behaviour. */
            if (ao && pause_freeze && g_ps3_host_paused) {
                if (!was_held) { was_held = 1; hold_t0 = GetTickCount64(); }
                const unsigned qdev = audio_backend_queued_samples();
                q0.QuadPart += period_q;
                wait_q0 = 0;
                memset(s_mix_buffer, 0, sizeof(s_mix_buffer));
                audio_out_push(ao, s_mix_buffer, CELL_AUDIO_BLOCK_SAMPLES);
                audio_out_tick(ao, qdev);
                continue;
            }
            if (was_held) {
                was_held = 0;
                if (focus_reprime && GetTickCount64() - hold_t0 >= (ULONGLONG)reprime_hold_ms) { want_restart = 1; continue; }
            }
            int el_conceal = 0;
            if (ao) {
                /* PORT_AUDIO_ELASTIC: repay concealment on silence; wait for a late block while the
                 * host buffer holds 90% of the target (the stretcher stays out), conceal below */
                if (audio_elastic_on() && blocks > 200 && audio_backend_room() >= 0) {
                    if (s_el.debt && s_el.repay_ok && audio_el_repay()) continue;
                    if (audio_el_gate()) {
                        double kp = audio_out_config(ao)->threshold + 0.15; if (kp > 1.0) kp = 1.0;
                        if (audio_out_level(ao, audio_backend_queued_samples()) >= (unsigned)(target_frames * kp)) {
                            if (!wait_q0) { wait_q0 = now.QuadPart; waits++; }
                            if (tmr) { LARGE_INTEGER d; d.QuadPart = -5000;
                                       SetWaitableTimer(tmr, &d, 0, NULL, NULL, FALSE);
                                       WaitForSingleObject(tmr, 5); }
                            else Sleep(1);
                            continue;
                        }
                        el_conceal = 1;
                        if (wait_q0) gave_up++;
                    } else if (wait_q0) caught++;
                } else
                /* late-block wait: a producing port's block is still
                 * unwritten -- give the producer up to late_ms, polling
                 * every 0.5 ms (the device keeps being fed above) */
                if (late_ms && audio_pending_ports()) {
                    if (!wait_q0) { wait_q0 = now.QuadPart; waits++; }
                    if (now.QuadPart - wait_q0 < (long long)late_ms * qf.QuadPart / 1000) {
                        if (tmr) { LARGE_INTEGER d; d.QuadPart = -5000;
                                   SetWaitableTimer(tmr, &d, 0, NULL, NULL, FALSE);
                                   WaitForSingleObject(tmr, 5); }
                        else Sleep(1);
                        continue;
                    }
                    gave_up++;
                } else if (wait_q0) caught++;
                if (wait_q0) {   /* the guest clock slips by the wait */
                    const long long w = now.QuadPart - wait_q0;
                    slip_q += w; q0.QuadPart += w; wait_q0 = 0;
                }
                const long long late = now.QuadPart - (q0.QuadPart +
                    (long long)(blocks * CELL_AUDIO_BLOCK_SAMPLES * qf.QuadPart / CELL_AUDIO_SAMPLE_RATE));
                if (late > late_max_q) late_max_q = late;
                if (late > qf.QuadPart / 20) resyncs++;
            }
            if (now.QuadPart - (q0.QuadPart + (long long)(blocks * CELL_AUDIO_BLOCK_SAMPLES * qf.QuadPart / CELL_AUDIO_SAMPLE_RATE))
                > qf.QuadPart / 20)                                  /* >50 ms behind: resync */
                q0.QuadPart = now.QuadPart -
                    (long long)(blocks * CELL_AUDIO_BLOCK_SAMPLES * qf.QuadPart / CELL_AUDIO_SAMPLE_RATE);
            blocks++;
            if (el_conceal) {
                /* PORT_AUDIO_ELASTIC: the game's block is not consumed (it plays when it lands); the last
                 * output frame fades to 0 over 128 frames, then silence; no guest notify */
                for (u32 s = 0; s < CELL_AUDIO_BLOCK_SAMPLES; s++) {
                    const float g = s < 128 ? (float)(127 - s) / 128.0f : 0.0f;
                    for (u32 o = 0; o < s_out_ch; o++) s_mix_buffer[s * s_out_ch + o] = el_last[o] * g;
                }
                memset(el_last, 0, sizeof el_last);
                audio_el_on_conceal(&s_el);
                g_audio_held_tick = 1;
            } else {
                audio_mix_one_block();
                if (audio_elastic_on()) {
                    if (s_el.run) {   /* back from concealment: fade in */
                        for (u32 s = 0; s < 128; s++) {
                            const float g = (float)(s + 1) / 129.0f;
                            for (u32 o = 0; o < s_out_ch; o++) s_mix_buffer[s * s_out_ch + o] *= g;
                        }
                        s_el.run = 0;
                    }
                    audio_el_on_mixed(&s_el);
                    for (u32 o = 0; o < s_out_ch; o++) el_last[o] = s_mix_buffer[(CELL_AUDIO_BLOCK_SAMPLES - 1) * s_out_ch + o];
                }
            }
            { static FILE* _wf = (FILE*)-1;   /* AUDIO_WAV=<file>: raw f32le 48 kHz of the final mix, host channels ([audio] host output) */
              if (_wf == (FILE*)-1) { const char* e = getenv("AUDIO_WAV"); _wf = e ? fopen(e, "wb") : NULL; }
              if (_wf) fwrite(s_mix_buffer, sizeof(float), CELL_AUDIO_BLOCK_SAMPLES * s_out_ch, _wf); }
            if (ao) {
                const unsigned qdev = audio_backend_queued_samples();
                audio_out_push(ao, s_mix_buffer, CELL_AUDIO_BLOCK_SAMPLES);
                audio_out_tick(ao, qdev);
                /* catch-up: the guest clock runs catchup % fast while the
                 * buffer is below target, as much slow when it is far above
                 * (QPC vs device clock drift) */
                const unsigned lvl = audio_out_level(ao, qdev);
                if (drift_on && catchup) {
                    /* audio_adapt.h: smooth steer, converges on the device-vs-QPC clock drift */
                    const double s = audio_drift_step(&drift, (double)lvl / (double)target_frames, catchup / 100.0);
                    q0.QuadPart -= (long long)((double)period_q * s);
                } else if (lvl < target_frames) q0.QuadPart -= period_q * catchup / 100;
                else if (lvl > target_frames * 3 / 2) q0.QuadPart += period_q * catchup / 100;
                /* [audio] every 1 s with PORT_AUDIO_LOG=1 or R2_RSX_PROF=1,
                 * PORT_AUDIO_LOG=<ms> any period; off by default.
                 * Good: buffer min well above 0, tempo avg ~1.00, underruns 0,
                 * device dry 0. */
                const ULONGLONG tn = GetTickCount64();
                const int log_due = ao_log_ms && tn - ao_t0 >= (ULONGLONG)ao_log_ms;
                const int win_due = tn - aw_t0 >= 10000;
                if (log_due || win_due) {
                    AudioOutStats st; audio_out_take_stats(ao, &st);
                    ao_stats_merge(&acc_log, &st); ao_stats_merge(&acc_win, &st);
                }
                if (log_due) {
                    const AudioOutStats st = acc_log;
                    fprintf(stderr, "[audio] %.1f s: buffer min %.0f avg %.0f ms (target %u) | tempo min %.2f avg %.3f "
                            "(stretched %.0f%%) | underruns %u (silence %.0f ms, device dry %u) | guest blocks late: "
                            "waits %u (caught %u, gave up %u, slip %.0f ms) | mixer wake late max %.1f ms, resyncs %u%s%c",
                            (tn - ao_t0) / 1000.0, st.level_min_ms, st.level_avg_ms, adapt.cur_ms,
                            st.ticks ? st.tempo_min : 1.0, st.ticks ? st.tempo_avg : 1.0, st.ticks ? 100.0 * st.stretch_ticks / st.ticks : 0.0,
                            st.underruns, st.silence_ms, dev_dry, waits, caught, gave_up,
                            slip_q * 1000.0 / qf.QuadPart, late_max_q * 1000.0 / qf.QuadPart, resyncs,
                            st.overflow_frames ? " | ring overflow" : "", 10);
                    dev_dry = waits = caught = gave_up = resyncs = 0; slip_q = late_max_q = 0; ao_t0 = tn;
                    memset(&acc_log, 0, sizeof acc_log);
                }
                if (win_due) {
                    /* PORT_AUDIO_UNDERRUN_LOG=1: underruns every 10 s with session totals;
                     * PORT_AUDIO_ADAPTIVE: a bad window raises the target (audio_adapt.h) */
                    const AudioOutStats w = acc_win;
                    const double spct = w.ticks ? 100.0 * w.stretch_ticks / w.ticks : 0.0;
                    const unsigned dry_win = dev_dry_total - win_dry0;
                    const unsigned ur = w.underruns + dry_win;
                    sess_underruns += ur;
                    const unsigned old_ms = adapt.cur_ms;
                    const unsigned nt = g_ps3_host_paused ? 0u : audio_adapt_window(&adapt, ur, spct);
                    if (ulog_on)
                        fprintf(stderr, "[audio] underruns %u in last 10 s (stage %u, device dry %u, silence %.0f ms) | stretched %.0f%% "
                                "(min tempo %.2f) | buffer min %.0f ms (target %u) | session: %u underruns | clock drift %+.0f ppm%c",
                                ur, w.underruns, dry_win, w.silence_ms, spct, w.ticks ? w.tempo_min : 1.0,
                                w.level_min_ms, adapt.cur_ms, sess_underruns, drift_on ? audio_drift_ppm(&drift) : 0.0, 10);
                    if (nt) {
                        target_frames = audio_out_set_target(ao, nt * (CELL_AUDIO_SAMPLE_RATE / 1000));
                        fprintf(stderr, "[audio] target buffer %s to %u ms (%s; PORT_AUDIO_ADAPTIVE=0 keeps it fixed)%c",
                                nt > old_ms ? "raised" : "lowered", nt,
                                nt > old_ms ? "underruns / stretching in the last 10 s" : "5 clean minutes", 10);
                    }
                    memset(&acc_win, 0, sizeof acc_win);
                    win_dry0 = dev_dry_total; aw_t0 = tn;
                    if (audio_elastic_on() && ao_log_ms) {
                        fprintf(stderr, "[audio] elastic 10 s: %u wait(s), %u saved (avg %.1f ms, max %.1f ms), %u concealed, "
                                "%u skipped, %u gave up, %u repaid, debt %u, %u forgiven%c",
                                s_el.waits, s_el.saved, s_el.saved ? s_el.wait_ms / s_el.saved : 0.0, s_el.wait_max_ms,
                                s_el.conceal, s_el.skip, s_el.giveup, s_el.repaid, s_el.debt, s_el.forgiven, 10);
                        s_el.waits = s_el.saved = s_el.conceal = s_el.skip = s_el.giveup = s_el.repaid = s_el.forgiven = 0;
                        s_el.wait_ms = s_el.wait_max_ms = 0.0;
                    }
                }
            } else {
                if (fcount == FIFO_N) fcount--;                       /* device stalled: drop the oldest */
                memcpy(fifo[fhead], s_mix_buffer, sizeof(fifo[0]));
                fhead = (fhead + 1) % FIFO_N; fcount++;
            }
            if (!g_audio_held_tick) audio_notify_event_queues();
            g_audio_held_tick = 0;
            continue;
        }
        const int room = audio_backend_room();
        if (room >= 0 && room < CELL_AUDIO_BLOCK_SAMPLES) { audio_backend_wait(); continue; }
        if (room < 0) {
            LARGE_INTEGER now; QueryPerformanceCounter(&now);
            const long long due = q0.QuadPart +
                (long long)(blocks * CELL_AUDIO_BLOCK_SAMPLES * qf.QuadPart / CELL_AUDIO_SAMPLE_RATE);
            if (now.QuadPart < due) { Sleep(1); continue; }
            /* More than 50 ms behind (device just went away, a debugger
             * stop): drop the backlog instead of mixing it in a burst. */
            if (now.QuadPart - due > qf.QuadPart / 20)
                q0.QuadPart = now.QuadPart -
                    (long long)(blocks * CELL_AUDIO_BLOCK_SAMPLES * qf.QuadPart / CELL_AUDIO_SAMPLE_RATE);
        }
        blocks++;
        /* Mix and submit one block */
        audio_mix_one_block();
        /* AUDIO_PEAK=1: report the mixed block's peak amplitude periodically so
         * "is any port producing sound" is answerable (LBP Bink movie audio). */
        { static int _ap = -1; if (_ap < 0) _ap = getenv("AUDIO_PEAK") ? 1 : 0;
          if (_ap) { static unsigned _n = 0; float pk = 0.0f;
            for (u32 i = 0; i < CELL_AUDIO_BLOCK_SAMPLES * s_out_ch; i++) {
                float a = s_mix_buffer[i]; if (a < 0) a = -a; if (a > pk) pk = a; }
            if ((++_n % 200) == 0 || (pk > 0.001f && _n < 40))
                fprintf(stderr, "[audio-peak] block#%u peak=%.4f\n", _n, pk); } }
        /* AUDIO_WAV=<file>: append the final mix as raw f32le 48 kHz, host channels
         * (ffmpeg -f f32le -ar 48000 -ac <2|6|8> -i <file>). */
        { static FILE* _wf = (FILE*)-1;
          if (_wf == (FILE*)-1) { const char* e = getenv("AUDIO_WAV"); _wf = e ? fopen(e, "wb") : NULL; }
          if (_wf) fwrite(s_mix_buffer, sizeof(float), CELL_AUDIO_BLOCK_SAMPLES * s_out_ch, _wf); }
        audio_backend_submit(s_mix_buffer, CELL_AUDIO_BLOCK_SAMPLES);
        /* AUDIO_RATE=1: blocks mixed vs real time, and frames dropped. */
        { static int on = -1; if (on < 0) on = getenv("AUDIO_RATE") ? 1 : 0;
          if (on) { static ULONGLONG t0; static unsigned n, z; static unsigned long long d0;
            ULONGLONG now = GetTickCount64(); if (!t0) t0 = now; n++;
            { int nz = 0; for (u32 i = 0; i < CELL_AUDIO_BLOCK_SAMPLES * s_out_ch; i++) if (s_mix_buffer[i] != 0.0f) { nz = 1; break; }
              if (!nz) z++; }
            if (now - t0 >= 5000) {
                fprintf(stderr, "[audio-rate] %.1f blocks/s (real time 187.5), silent %.1f%%, dropped %.0f frames/s, device buf %u%c",
                        n * 1000.0 / (now - t0), n ? 100.0 * z / n : 0.0, (g_audio_dropped - d0) * 1000.0 / (now - t0),
                #if AUDIO_BACKEND_WASAPI
                        (unsigned)s_wasapi_buf_frames, 10);
#else
                        0u, 10);
#endif
                n = z = 0; d0 = g_audio_dropped; t0 = now; } } }

        /* Notify event queues */
        audio_notify_event_queues();
    }

    if (ao) audio_out_destroy(ao);
    if (mmcss && av_revert) av_revert(mmcss);
    printf("[cellAudio] Mixing thread stopped\n");
    return 0;
}
#else
static void* audio_mix_thread_func(void* arg)
{
    (void)arg;
    printf("[cellAudio] Mixing thread started\n");

    while (s_mix_thread_running) {
        audio_mix_one_block();
        audio_backend_submit(s_mix_buffer, CELL_AUDIO_BLOCK_SAMPLES);
        audio_notify_event_queues();

        u32 queued = audio_backend_queued_samples();
        if (queued > CELL_AUDIO_BLOCK_SAMPLES * 4) {
            usleep(5000);
        } else {
            usleep(2000);
        }
    }

    printf("[cellAudio] Mixing thread stopped\n");
    return NULL;
}
#endif

static int audio_start_mix_thread(void)
{
    s_mix_thread_running = 1;

#ifdef _WIN32
    s_mix_thread = (HANDLE)_beginthreadex(NULL, 0, audio_mix_thread_func,
                                           NULL, 0, NULL);
    if (!s_mix_thread) {
        s_mix_thread_running = 0;
        return -1;
    }
    /* Resistance port: this thread is the audio clock. It sleeps on the device
     * event between blocks, so a top priority costs nothing -- and at normal
     * priority a busy frame (9 polling SPU lanes, a spinning FIFO thread)
     * woke it late, and every late block is a crackle. AUDIO_MIX_PRIO=0 off.
     * Set by the thread itself (audio_mix_thread_func), before MMCSS. */
#else
    if (pthread_create(&s_mix_thread, NULL, audio_mix_thread_func, NULL) != 0) {
        s_mix_thread_running = 0;
        return -1;
    }
    s_mix_thread_live = 1;
#endif
    return 0;
}

static void audio_stop_mix_thread(void)
{
    s_mix_thread_running = 0;
#ifdef _WIN32
    if (s_mix_thread) {
        WaitForSingleObject(s_mix_thread, 2000);
        CloseHandle(s_mix_thread);
        s_mix_thread = NULL;
    }
#else
    /* Same guard. Init leaves s_audio_initialized set even when the mixing
     * thread failed to start ("continuing silently" -- a title without audio
     * still runs), so Quit reaches here with s_mix_thread never assigned.
     * pthread_t has no null value to test, and joining an unset one, or
     * joining the same one twice, is undefined rather than an error the way
     * WaitForSingleObject on a null HANDLE is. */
    if (s_mix_thread_live) {
        pthread_join(s_mix_thread, NULL);
        s_mix_thread_live = 0;
    }
#endif
}

/* ---------------------------------------------------------------------------
 * API implementations
 * -----------------------------------------------------------------------*/

s32 cellAudioInit(void)
{
    /* PS3_NO_AUDIO=1: report that the audio library is unavailable. Middleware
     * that drives its mixer through SPU jobs will otherwise block the whole boot
     * waiting on work we cannot yet complete; failing here lets a title take its
     * silent path and keep going. Diagnostic first, workaround second. */
    if (getenv("PS3_NO_AUDIO")) {
        printf("[cellAudio] PS3_NO_AUDIO -- reporting audio unavailable\n");
        return (s32)CELL_AUDIO_ERROR_NOT_INIT;
    }
    printf("[cellAudio] Init()\n");

    if (s_audio_initialized)
        return CELL_AUDIO_ERROR_ALREADY_INIT;

    memset(s_ports, 0, sizeof(s_ports));
    memset(s_notify_queues, 0, sizeof(s_notify_queues));
    mutex_init(&s_audio_mutex);

    if (audio_backend_init() < 0) {
        printf("[cellAudio] WARNING: Audio backend init failed, continuing silently\n");
        /* Don't fail -- games should still run without audio */
    }


#ifdef _WIN32
    { LARGE_INTEGER f, c;
      QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c);
      s_audio_start_us = (u64)(c.QuadPart / f.QuadPart) * 1000000ULL +
          (u64)(c.QuadPart % f.QuadPart) * 1000000ULL / (u64)f.QuadPart; }
#else
    { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
      s_audio_start_us = (u64)ts.tv_sec * 1000000ULL + (u64)ts.tv_nsec / 1000ULL; }
#endif
    if (audio_start_mix_thread() < 0) {
        printf("[cellAudio] WARNING: Could not start mixing thread\n");
    }

    s_audio_initialized = 1;
    return CELL_OK;
}

s32 cellAudioQuit(void)
{
    printf("[cellAudio] Quit()\n");

    if (!s_audio_initialized)
        return CELL_AUDIO_ERROR_NOT_INIT;

    audio_stop_mix_thread();
    audio_backend_shutdown();

    /* Port buffers live in the guest vm_base arena (bump-allocated, not host
     * malloc) -- just drop the references; never free() them. */
    for (int i = 0; i < CELL_AUDIO_PORT_MAX; i++) {
        s_ports[i].buffer = NULL;
        s_ports[i].in_use = 0;
        s_ports[i].running = 0;
    }

    mutex_destroy(&s_audio_mutex);
    s_audio_initialized = 0;
    return CELL_OK;
}

s32 cellAudioPortOpen(const CellAudioPortParam* param, u32* portNum)
{
    if (!s_audio_initialized)
        return CELL_AUDIO_ERROR_NOT_INIT;

    /* param / portNum are GUEST addresses; translate, and read the BE u64 param
     * fields via vm_read64 (a raw param->nChannel faults / is host-endian). */
    uint32_t param_ea   = (uint32_t)(uintptr_t)param;
    uint32_t portNum_ea = (uint32_t)(uintptr_t)portNum;
    if (!param_ea || !portNum_ea)
        return CELL_AUDIO_ERROR_PARAM;

    u64 nch  = vm_read64(param_ea + 0);   /* nChannel */
    u64 nblk = vm_read64(param_ea + 8);   /* nBlock   */
    printf("[cellAudio] PortOpen(nChannel=%llu, nBlock=%llu)\n",
           (unsigned long long)nch, (unsigned long long)nblk);

    if (nch != CELL_AUDIO_PORT_2CH && nch != CELL_AUDIO_PORT_8CH)
        return CELL_AUDIO_ERROR_PARAM;
    if (nblk != CELL_AUDIO_BLOCK_8 && nblk != CELL_AUDIO_BLOCK_16 && nblk != CELL_AUDIO_BLOCK_32)
        return CELL_AUDIO_ERROR_PARAM;

    mutex_lock(&s_audio_mutex);

    /* Find a free port slot */
    s32 found = -1;
    for (u32 i = 0; i < CELL_AUDIO_PORT_MAX; i++) {
        if (!s_ports[i].in_use) {
            found = (s32)i;
            break;
        }
    }

    if (found < 0) {
        mutex_unlock(&s_audio_mutex);
        return CELL_AUDIO_ERROR_PORT_FULL;
    }

    AudioPortSlot* port = &s_ports[found];
    port->in_use  = 1;
    port->running = 0;
    /* Store the decoded (host-endian) param values, not the raw BE guest bytes. */
    memset(&port->param, 0, sizeof(port->param));
    port->param.nChannel = nch;
    port->param.nBlock   = nblk;
    port->read_index  = 0;
    port->write_index = 0;
    memset(&s_el_port[found], 0, sizeof(s_el_port[found]));   /* PORT_AUDIO_ELASTIC state */

    /* Allocate the audio buffer in GUEST memory so portAddr/readIndexAddr are
     * real guest addresses (the game's mixer -- FMOD here -- writes PCM there
     * and validates them as 1 MB-aligned guest pointers; a host pointer trips
     * its "invalid parameter" check). Bump from a free main-memory window; the
     * host-side `buffer` is just the vm_base view of the same bytes. */
    u32 buf_samples = (u32)(nblk * CELL_AUDIO_BLOCK_SAMPLES * nch);
    port->buf_size = buf_samples * (u32)sizeof(float);

    /* Each port reuses its own two pages in the runtime-owned audio window. */
    _Static_assert(CELL_AUDIO_PORT_MAX * VM_AUDIO_PORT_SIZE <= VM_AUDIO_SIZE,
                   "Audio port storage exceeds its reserved VM window");
    u32 guest_buf = VM_AUDIO_BASE + (u32)found * VM_AUDIO_PORT_SIZE;
    u32 guest_ridx = guest_buf + 0x100000u;
    if (vm_commit(guest_buf, VM_AUDIO_PORT_SIZE) != CELL_OK) {
        port->in_use = 0;
        mutex_unlock(&s_audio_mutex);
        return CELL_AUDIO_ERROR_AUDIOSYSTEM;
    }

    port->buffer = (float*)(vm_base + guest_buf);     /* host view of guest buffer */
    memset(port->buffer, 0, port->buf_size);
    vm_write64(guest_ridx, 0);                        /* read index counter (u64, see below) */

    port->port_addr     = guest_buf;
    port->read_idx_addr = guest_ridx;

    vm_write32(portNum_ea, (u32)found);   /* guest out-param */

    mutex_unlock(&s_audio_mutex);
    return CELL_OK;
}

s32 cellAudioPortClose(u32 portNum)
{
    printf("[cellAudio] PortClose(port=%u)\n", portNum);

    if (!s_audio_initialized)
        return CELL_AUDIO_ERROR_NOT_INIT;

    if (portNum >= CELL_AUDIO_PORT_MAX)
        return CELL_AUDIO_ERROR_PORT_NOT_OPEN;

    mutex_lock(&s_audio_mutex);

    if (!s_ports[portNum].in_use) {
        mutex_unlock(&s_audio_mutex);
        return CELL_AUDIO_ERROR_PORT_NOT_OPEN;
    }

    /* buffer points INTO the guest vm_base arena (reserved per port in PortOpen),
     * not a host malloc -- do NOT free() it (that corrupts the host heap).
     * The guest window is reclaimed wholesale when vm_base is released. */
    s_ports[portNum].buffer = NULL;

    s_ports[portNum].in_use  = 0;
    s_ports[portNum].running = 0;

    mutex_unlock(&s_audio_mutex);
    return CELL_OK;
}

s32 cellAudioPortStart(u32 portNum)
{
    printf("[cellAudio] PortStart(port=%u)\n", portNum);

    if (!s_audio_initialized)
        return CELL_AUDIO_ERROR_NOT_INIT;

    if (portNum >= CELL_AUDIO_PORT_MAX || !s_ports[portNum].in_use)
        return CELL_AUDIO_ERROR_PORT_NOT_OPEN;

    if (s_ports[portNum].running)
        return CELL_AUDIO_ERROR_PORT_ALREADY_RUN;

    mutex_lock(&s_audio_mutex);
    s_ports[portNum].running = 1;
    mutex_unlock(&s_audio_mutex);

    return CELL_OK;
}

s32 cellAudioPortStop(u32 portNum)
{
    printf("[cellAudio] PortStop(port=%u)\n", portNum);

    if (!s_audio_initialized)
        return CELL_AUDIO_ERROR_NOT_INIT;

    if (portNum >= CELL_AUDIO_PORT_MAX || !s_ports[portNum].in_use)
        return CELL_AUDIO_ERROR_PORT_NOT_OPEN;

    if (!s_ports[portNum].running)
        return CELL_AUDIO_ERROR_PORT_NOT_RUN;

    mutex_lock(&s_audio_mutex);
    s_ports[portNum].running = 0;
    mutex_unlock(&s_audio_mutex);

    return CELL_OK;
}

s32 cellAudioGetPortBlockTag(u32 portNum, u64 blockNo, u64* tag)
{
    uint32_t tag_ea = (uint32_t)(uintptr_t)tag;
    if (!s_audio_initialized)
        return CELL_AUDIO_ERROR_NOT_INIT;
    if (portNum >= CELL_AUDIO_PORT_MAX)
        return CELL_AUDIO_ERROR_PARAM;
    if (!s_ports[portNum].in_use)
        return CELL_AUDIO_ERROR_PORT_NOT_OPEN;
    if (!tag_ea)
        return CELL_AUDIO_ERROR_PARAM;

    mutex_lock(&s_audio_mutex);
    AudioPortSlot* port = &s_ports[portNum];
    u64 nblk = port->param.nBlock ? port->param.nBlock : 1;
    if (blockNo >= nblk) {
        mutex_unlock(&s_audio_mutex);
        return CELL_AUDIO_ERROR_PARAM;
    }
    u64 t = port->read_index + blockNo - (port->read_index % nblk);
    if (blockNo < port->read_index % nblk) t += nblk;
    mutex_unlock(&s_audio_mutex);

    vm_write64(tag_ea, t);
    return CELL_OK;
}

s32 cellAudioGetPortTimestamp(u32 portNum, u64 tag, u64* stamp)
{
    uint32_t stamp_ea = (uint32_t)(uintptr_t)stamp;
    if (!s_audio_initialized)
        return CELL_AUDIO_ERROR_NOT_INIT;
    if (portNum >= CELL_AUDIO_PORT_MAX)
        return CELL_AUDIO_ERROR_PARAM;
    if (!s_ports[portNum].in_use)
        return CELL_AUDIO_ERROR_PORT_NOT_OPEN;
    if (!stamp_ea)
        return CELL_AUDIO_ERROR_PARAM;

    mutex_lock(&s_audio_mutex);
    u64 global_counter = s_ports[portNum].read_index;
    u64 ts = s_ports[portNum].ts_us;
    mutex_unlock(&s_audio_mutex);
    if (tag > global_counter)
        return CELL_AUDIO_ERROR_TAG_NOT_FOUND;

    /* Resistance port (v124): as RPCS3 -- the time the port's newest block
     * was consumed, minus one block period per block back to the tag, in the
     * guest's own clock (sys_time_get_system_time). It was the HOST's absolute
     * QPC time at cellAudioInit plus tag * period: hours ahead of the guest
     * clock, and blind to when this port actually started (movies open port 1
     * long after init). AUDIO_OLD_STAMP=1 = old value. */
    static int old = -1;
    if (old < 0) { const char* e = getenv("AUDIO_OLD_STAMP"); old = e ? atoi(e) : 0; }
    u64 t;
    if (old || !ts) t = s_audio_start_us + tag * 256000000ULL / 48000ULL;
    else {
        const u64 back = (global_counter - tag) * 256000000ULL / 48000ULL;
        t = ts > back ? ts - back : 0;
    }
    vm_write64(stamp_ea, t);
    return CELL_OK;
}

/* cellAudioCreateNotifyEventQueue(sys_event_queue_t* id, u64* key)
 *
 * Creates the queue the game will block on for audio-period events, and
 * registers it for notification in one step -- the game never calls
 * SetNotifyEventQueue for this one.
 *
 * This was missing entirely. YDKJ imports it, got the unimplemented-NID path,
 * and then blocked on an id nothing had created: sys_event_queue_receive
 * answered CELL_ESRCH every time and the title logged 1.7 MILLION
 * "ERROR - LIBAUDIO DROPOUT" lines in a 60 s run.
 *
 * Both params are GUEST addresses and both are big-endian out-values; the id
 * is 32-bit and the key 64-bit, so they cannot be written with a plain store. */
s32 cellAudioCreateNotifyEventQueue(u32* id, u64* key)
{
    uint32_t id_ea  = (uint32_t)(uintptr_t)id;
    uint32_t key_ea = (uint32_t)(uintptr_t)key;

    printf("[cellAudio] CreateNotifyEventQueue(id_ea=0x%08X key_ea=0x%08X)\n",
           id_ea, key_ea);

    if (!s_audio_initialized)
        return CELL_AUDIO_ERROR_NOT_INIT;
    if (!id_ea || !key_ea)
        return CELL_AUDIO_ERROR_PARAM;

    /* A distinct key per queue: the notify path resolves queues BY KEY, and the
     * game creates its other queues with key 0, so reusing 0 here would make
     * find_queue_by_key ambiguous and post audio events to whichever matched. */
    static uint64_t s_next_key = 0x8000000000000001ull;
    uint64_t k = s_next_key++;

    uint32_t qid = sys_event_queue_create_direct(k, 8);
    if (!qid)
        return CELL_AUDIO_ERROR_EVENT_QUEUE;

    mutex_lock(&s_audio_mutex);
    int slot = -1;
    for (int i = 0; i < CELL_AUDIO_MAX_NOTIFY_EVENT_QUEUES; i++) {
        if (!s_notify_queues[i].in_use) { slot = i; break; }
    }
    if (slot < 0) { mutex_unlock(&s_audio_mutex); return CELL_AUDIO_ERROR_PARAM; }
    s_notify_queues[slot].in_use = 1;
    s_notify_queues[slot].key    = k;
    mutex_unlock(&s_audio_mutex);

    vm_write32(id_ea, qid);
    vm_write64(key_ea, k);
    printf("[cellAudio] CreateNotifyEventQueue -> id=%u key=0x%llX\n",
           qid, (unsigned long long)k);
    return CELL_OK;
}

s32 cellAudioSetNotifyEventQueue(u64 key)
{
    printf("[cellAudio] SetNotifyEventQueue(key=0x%llX)\n",
           (unsigned long long)key);

    if (!s_audio_initialized)
        return CELL_AUDIO_ERROR_NOT_INIT;

    mutex_lock(&s_audio_mutex);

    for (int i = 0; i < CELL_AUDIO_MAX_NOTIFY_EVENT_QUEUES; i++) {
        if (!s_notify_queues[i].in_use) {
            s_notify_queues[i].in_use = 1;
            s_notify_queues[i].key = key;
            mutex_unlock(&s_audio_mutex);
            return CELL_OK;
        }
    }

    mutex_unlock(&s_audio_mutex);
    return CELL_AUDIO_ERROR_PARAM; /* no free slots */
}

s32 cellAudioRemoveNotifyEventQueue(u64 key)
{
    printf("[cellAudio] RemoveNotifyEventQueue(key=0x%llX)\n",
           (unsigned long long)key);

    if (!s_audio_initialized)
        return CELL_AUDIO_ERROR_NOT_INIT;

    mutex_lock(&s_audio_mutex);

    for (int i = 0; i < CELL_AUDIO_MAX_NOTIFY_EVENT_QUEUES; i++) {
        if (s_notify_queues[i].in_use && s_notify_queues[i].key == key) {
            s_notify_queues[i].in_use = 0;
            mutex_unlock(&s_audio_mutex);
            return CELL_OK;
        }
    }

    mutex_unlock(&s_audio_mutex);
    return CELL_AUDIO_ERROR_PARAM;
}

s32 cellAudioGetPortConfig(u32 portNum, CellAudioPortConfig* config)
{
    if (!s_audio_initialized)
        return CELL_AUDIO_ERROR_NOT_INIT;

    if (portNum >= CELL_AUDIO_PORT_MAX || !s_ports[portNum].in_use)
        return CELL_AUDIO_ERROR_PORT_NOT_OPEN;

    if (!config)
        return CELL_AUDIO_ERROR_PARAM;

    /* `config` is a GUEST address; write the BE struct field-by-field at its
     * guest offsets (8-byte aligned u64s). */
    uint32_t cfg = (uint32_t)(uintptr_t)config;
    if (!cfg)
        return CELL_AUDIO_ERROR_PARAM;

    mutex_lock(&s_audio_mutex);
    AudioPortSlot* port = &s_ports[portNum];

    /* CellAudioPortConfig (cell/audio.h). sys_addr_t is uintptr_t, which on the
     * 32-bit PPU ABI is FOUR bytes -- not eight. Writing the two sys_addr_t
     * fields as u64 shifted every field past it and left the game reading the
     * high (zero) half of readIndexAddr as its pointer:
     *   sys_addr_t readIndexAddr;  u32 @  0
     *   uint32_t   status;         u32 @  4
     *   uint64_t   nChannel;       u64 @  8
     *   uint64_t   nBlock;         u64 @ 16
     *   uint32_t   portSize;       u32 @ 24
     *   sys_addr_t portAddr;       u32 @ 28      -> 32 bytes */
    vm_write32(cfg +  0, (u32)port->read_idx_addr);                          /* readIndexAddr */
    vm_write32(cfg +  4, port->running ? CELL_AUDIO_STATUS_RUN
                                       : CELL_AUDIO_STATUS_READY);           /* status */
    vm_write64(cfg +  8, port->param.nChannel);                             /* nChannel */
    vm_write64(cfg + 16, port->param.nBlock);                               /* nBlock */
    vm_write32(cfg + 24, port->buf_size);                                   /* portSize */
    vm_write32(cfg + 28, (u32)port->port_addr);                             /* portAddr */

    { static int _n = 0; if (PS3_LOG_FIRST(_n, 24))
        fprintf(stderr, "[cellAudio] GetPortConfig(port=%u) status=%s bufEA=0x%08X ridxEA=0x%08X\n",
                portNum, port->running ? "RUN" : "READY",
                (u32)port->port_addr, (u32)port->read_idx_addr); }

    mutex_unlock(&s_audio_mutex);
    return CELL_OK;
}

s32 cellAudioPortGetStatus(u32 portNum, u32* status)
{
    if (!s_audio_initialized)
        return CELL_AUDIO_ERROR_NOT_INIT;

    if (portNum >= CELL_AUDIO_PORT_MAX || !status)
        return CELL_AUDIO_ERROR_PARAM;

    if (!s_ports[portNum].in_use) {
        vm_write32((u32)(uintptr_t)status, CELL_AUDIO_STATUS_CLOSE);
    } else if (s_ports[portNum].running) {
        vm_write32((u32)(uintptr_t)status, CELL_AUDIO_STATUS_RUN);
    } else {
        vm_write32((u32)(uintptr_t)status, CELL_AUDIO_STATUS_READY);
    }

    return CELL_OK;
}

s32 cellAudioSetPersonalDevice(s32 iPersonalStream, s32 iDevice)
{
    (void)iPersonalStream;
    (void)iDevice;
    printf("[cellAudio] SetPersonalDevice(stream=%d, device=%d) - stub\n",
           iPersonalStream, iDevice);
    return CELL_OK;
}

s32 cellAudioUnsetPersonalDevice(s32 iPersonalStream)
{
    (void)iPersonalStream;
    printf("[cellAudio] UnsetPersonalDevice(stream=%d) - stub\n", iPersonalStream);
    return CELL_OK;
}
