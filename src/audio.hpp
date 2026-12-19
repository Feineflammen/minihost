#pragma once
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <avrt.h>
#include <functiondiscoverykeys_devpkey.h>
#include <mmsystem.h>
#include "engine.hpp"
#include "samples.hpp"

namespace sound {
using std::wstring;
template <class T> struct Com {
    T *p = nullptr;
    ~Com() { reset(); }
    void reset() {
        if (p)
            p->Release();
        p = nullptr;
    }
    T *operator->() { return p; }
    void **dst() { return reinterpret_cast<void **>(&p); }
};
struct Device {
    wstring title, id;
    bool asio;
};
inline std::vector<Device> devices() {
    std::vector<Device> list{{L"WASAPI  ·  Windows-Standard", L"", false}};
    Com<IMMDeviceEnumerator> en;
    Com<IMMDeviceCollection> all;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                   __uuidof(IMMDeviceEnumerator), en.dst())) &&
        SUCCEEDED(en->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &all.p))) {
        UINT n = 0;
        all->GetCount(&n);
        for (UINT i = 0; i < n; ++i) {
            Com<IMMDevice> dev;
            Com<IPropertyStore> props;
            LPWSTR id = nullptr;
            if (FAILED(all->Item(i, &dev.p)) || FAILED(dev->OpenPropertyStore(STGM_READ, &props.p)) ||
                FAILED(dev->GetId(&id)))
                continue;
            PROPVARIANT v{};
            if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &v)) && v.vt == VT_LPWSTR)
                list.push_back({wstring(L"WASAPI  ·  ") + v.pwszVal, id, false});
            PropVariantClear(&v);
            CoTaskMemFree(id);
        }
    }
    HKEY root;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\ASIO", 0, KEY_READ, &root) == ERROR_SUCCESS) {
        wchar_t key[256], id[128];
        DWORD size;
        for (DWORD i = 0; RegEnumKeyW(root, i, key, 256) == ERROR_SUCCESS; ++i) {
            size = sizeof id;
            if (RegGetValueW(root, key, L"CLSID", RRF_RT_REG_SZ, nullptr, id, &size) == ERROR_SUCCESS)
                list.push_back({wstring(L"ASIO  ·  ") + key, id, true});
        }
        RegCloseKey(root);
    }
    return list;
}

// Windows x64 ASIO driver ABI. Only the two first playback channels are opened.
struct Channel {
    long index, input, active, group, type;
    char name[32];
};
struct Buffer {
    long input, index;
    void *data[2];
};
struct Hooks {
    void (*block)(long, long);
    void (*rate)(double);
    long (*message)(long, long, void *, double *);
    void *(*timed)(void *, long, long);
};
struct Driver : IUnknown {
    virtual long init(void *) = 0;
    virtual void name(char *) = 0;
    virtual long version() = 0;
    virtual void error(char *) = 0;
    virtual long start() = 0;
    virtual long stop() = 0;
    virtual long channels(long *, long *) = 0;
    virtual long latency(long *, long *) = 0;
    virtual long sizes(long *, long *, long *, long *) = 0;
    virtual long supports(double) = 0;
    virtual long rate(double *) = 0;
    virtual long setRate(double) = 0;
    virtual long clocks(void *, long *) = 0;
    virtual long clock(long) = 0;
    virtual long position(void *, void *) = 0;
    virtual long channel(Channel *) = 0;
    virtual long allocate(Buffer *, long, long, Hooks *) = 0;
    virtual long dispose() = 0;
    virtual long panel() = 0;
    virtual long future(long, void *) = 0;
    virtual long ready() = 0;
};
static_assert(sizeof(Buffer) == 24 && sizeof(Channel) == 52 && sizeof(void *) == 8);
struct Audio {
    mini::Engine &e;
    explicit Audio(mini::Engine &eng) : e(eng) {}
    inline static Audio *current = nullptr;
    Com<Driver> asio;
    Buffer buffers[2]{};
    Hooks hooks{};
    int types[2]{}, frames = 0;
    double rate = 0;
    bool allocated = false, running = false, notifyReady = false;
    std::atomic<bool> disconnected{false};
    HANDLE thread = nullptr, quit = nullptr, prepared = nullptr, go = nullptr, started = nullptr;
    wstring device;
    int requested = 0;
    std::atomic<HRESULT> result{E_FAIL};
    UINT32 period = 0;
    static void swap(long slot, long) {
        auto a = current;
        if (!a || !a->running || slot < 0 || slot > 1)
            return;
        a->e.render(a->frames);
        for (int i = 0; i < 2; ++i)
            convert(a->buffers[i].data[slot], a->types[i], a->e.channel(i), a->frames);
        if (a->notifyReady)
            a->asio->ready();
    }
    static void sampleRate(double r) {
        if (current && r != current->rate)
            current->disconnected = true;
    }
    static long message(long what, long v, void *, double *) {
        if (what == 1)
            return v == 2 || v == 3 || v == 4 || v == 5;
        if (what == 2)
            return 2;
        if (what >= 3 && what <= 5) {
            if (current)
                current->disconnected = true;
            return 1;
        }
        return 0;
    }
    static void *timed(void *, long idx, long direct) {
        swap(idx, direct);
        return nullptr;
    }
    const wchar_t *startAsio(HWND wnd) {
        CLSID id;
        if (FAILED(CLSIDFromString(device.data(), &id)) ||
            FAILED(CoCreateInstance(id, nullptr, CLSCTX_INPROC_SERVER, id, asio.dst())) || !asio->init(wnd))
            return L"ASIO-Treiber nicht verfügbar oder belegt.";
        long inputs = 0, outputs = 0, low = 0, high = 0, pref = 0, step = 0;
        if (asio->channels(&inputs, &outputs) || outputs < 2 || asio->sizes(&low, &high, &pref, &step) ||
            asio->rate(&rate) || rate < 8000)
            return L"ASIO meldet keine gültige Stereo-Konfiguration.";
        frames = pref;
        if (requested >= low && requested <= high &&
            ((step == -1 && !(requested & (requested - 1))) || (step > 0 && (requested - low) % step == 0)))
            frames = requested;
        if (frames < 1 || frames > 16384)
            return L"Ungültige ASIO-Puffergröße.";
        for (int i = 0; i < 2; ++i) {
            Channel c{};
            c.index = i;
            if (asio->channel(&c) || !((c.type >= 16 && c.type <= 20) || (c.type >= 24 && c.type <= 27)))
                return L"Dieses ASIO-Sampleformat wird nicht unterstützt.";
            types[i] = c.type;
            buffers[i] = {0, i, {}};
        }
        current = this;
        hooks = {swap, sampleRate, message, timed};
        if (asio->allocate(buffers, 2, frames, &hooks)) {
            if (frames == pref || pref < 1 || pref > 16384 || asio->allocate(buffers, 2, pref, &hooks))
                return L"ASIO-Puffer nicht verfügbar. Treiber-Einstellungen prüfen.";
            frames = pref;
        }
        allocated = true;
        for (int i = 0; i < 2; ++i)
            for (auto p : buffers[i].data) {
                if (!p)
                    return L"Leerer ASIO-Puffer.";
                memset(p, 0, frames * (types[i] == 16 ? 2 : types[i] == 17 ? 3 : types[i] == 20 ? 8 : 4));
            }
        notifyReady = asio->ready() == 0;
        if (!e.start(rate, frames))
            return L"Das Instrument akzeptiert diese Audioeinstellungen nicht.";
        running = true;
        if (asio->start()) {
            running = false;
            return L"ASIO konnte nicht starten.";
        }
        return nullptr;
    }
    // WASAPI interfaces stay on the worker that created them. Plug-in activation stays on the UI thread.
    HRESULT wasapi(HANDLE tick) {
        Com<IMMDeviceEnumerator> en;
        Com<IMMDevice> dev;
        Com<IAudioClient> client;
        Com<IAudioRenderClient> sink;
#define CHECKHR(expr)                                                                                        \
    do {                                                                                                     \
        HRESULT hr_ = (expr);                                                                                \
        if (FAILED(hr_))                                                                                     \
            return hr_;                                                                                      \
    } while (false)
        CHECKHR(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                 __uuidof(IMMDeviceEnumerator), en.dst()));
        CHECKHR(device.empty() ? en->GetDefaultAudioEndpoint(eRender, eMultimedia, &dev.p)
                               : en->GetDevice(device.c_str(), &dev.p));
        CHECKHR(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, client.dst()));
        WAVEFORMATEX *mix = nullptr;
        CHECKHR(client->GetMixFormat(&mix));
        WAVEFORMATEXTENSIBLE format{};
        format.Format = *mix;
        if (mix->wFormatTag == WAVE_FORMAT_EXTENSIBLE && mix->cbSize >= 22)
            memcpy(&format, mix, sizeof format);
        CoTaskMemFree(mix);
        auto &f = format.Format;
        if (!f.nChannels || f.nChannels > 128 || !f.nSamplesPerSec)
            return E_INVALIDARG;
        rate = f.nSamplesPerSec;
        bool nativeFloat =
            f.wBitsPerSample == 32 &&
            (f.wFormatTag == WAVE_FORMAT_IEEE_FLOAT ||
             (f.wFormatTag == WAVE_FORMAT_EXTENSIBLE && format.SubFormat.Data1 == WAVE_FORMAT_IEEE_FLOAT));
        DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK;
        HRESULT init = E_FAIL;
        period = 0;
        if (nativeFloat && requested) {
            Com<IAudioClient3> c3;
            if (SUCCEEDED(client->QueryInterface(__uuidof(IAudioClient3), c3.dst()))) {
                UINT32 def, step, min, max;
                if (SUCCEEDED(c3->GetSharedModeEnginePeriod(&f, &def, &step, &min, &max)) && step) {
                    UINT32 target = std::clamp<UINT32>(((requested + step - 1) / step) * step, min, max);
                    init = c3->InitializeSharedAudioStream(flags, target, &f, nullptr);
                    if (SUCCEEDED(init))
                        period = target;
                }
            }
        }
        if (FAILED(init)) {
            client.reset();
            CHECKHR(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, client.dst()));
            if (!nativeFloat) {
                f = {WAVE_FORMAT_IEEE_FLOAT, 2, (DWORD)rate, (DWORD)rate * 8, 8, 32, 0};
                flags |= AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
            }
            REFERENCE_TIME duration = 0;
            if (SUCCEEDED(client->GetDevicePeriod(&duration, nullptr)))
                period = (UINT32)std::round(duration * rate / 1e7);
            CHECKHR(client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 0, 0, &f, nullptr));
        }
        CHECKHR(client->SetEventHandle(tick));
        UINT32 cap = 0;
        CHECKHR(client->GetBufferSize(&cap));
        if (!cap)
            return E_FAIL;
        frames = requested ? requested : (int)std::min<UINT32>(period ? period : cap, 4096);
        CHECKHR(client->GetService(__uuidof(IAudioRenderClient), sink.dst()));
        BYTE *buf = nullptr;
        CHECKHR(sink->GetBuffer(cap, &buf));
        CHECKHR(sink->ReleaseBuffer(cap, AUDCLNT_BUFFERFLAGS_SILENT));
        result = S_OK;
        SetEvent(prepared);
        HANDLE wait[] = {quit, go};
        if (WaitForMultipleObjects(2, wait, FALSE, INFINITE) != WAIT_OBJECT_0 + 1)
            return S_FALSE;
        CHECKHR(client->Start());
        SetEvent(started);
        wait[1] = tick;
        for (;;) {
            DWORD w = WaitForMultipleObjects(2, wait, FALSE, 3000);
            if (w == WAIT_OBJECT_0)
                break;
            if (w != WAIT_OBJECT_0 + 1)
                return E_FAIL;
            UINT32 pad = 0;
            CHECKHR(client->GetCurrentPadding(&pad));
            if (pad >= cap)
                continue;
            unsigned n = cap - pad;
            CHECKHR(sink->GetBuffer(n, &buf));
            auto dst = reinterpret_cast<float *>(buf);
            for (unsigned pos = 0; pos < n;) {
                int len = std::min<int>(frames, n - pos);
                e.render(len);
                auto l = e.channel(0), r = e.channel(1);
                for (int j = 0; j < len; ++j) {
                    if (f.nChannels == 1)
                        *dst++ = (l[j] + r[j]) * .5f;
                    else {
                        *dst++ = l[j];
                        *dst++ = r[j];
                        for (int c = 2; c < f.nChannels; ++c)
                            *dst++ = 0;
                    }
                }
                pos += len;
            }
            CHECKHR(sink->ReleaseBuffer(n, 0));
        }
        client->Stop();
        return S_OK;
#undef CHECKHR
    }
    static DWORD WINAPI run(void *context) {
        Audio *self = (Audio *)context;
        HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        HANDLE tick = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        DWORD index = 0;
        HANDLE task = AvSetMmThreadCharacteristicsW(L"Pro Audio", &index);
        auto hr = tick && SUCCEEDED(co) ? self->wasapi(tick) : E_FAIL;
        if (FAILED(hr)) {
            self->result = hr;
            self->disconnected = true;
            SetEvent(self->prepared);
            SetEvent(self->started);
        }
        if (task)
            AvRevertMmThreadCharacteristics(task);
        if (tick)
            CloseHandle(tick);
        if (SUCCEEDED(co))
            CoUninitialize();
        return 0;
    }
    const wchar_t *startWasapi() {
        result = E_FAIL;
        quit = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        prepared = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        go = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        started = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!quit || !prepared || !go || !started ||
            !(thread = CreateThread(nullptr, 0, run, this, 0, nullptr)))
            return L"Windows-Audiothread konnte nicht starten.";
        if (WaitForSingleObject(prepared, 8000) != WAIT_OBJECT_0 || FAILED(result.load()))
            return L"WASAPI-Ausgang nicht verfügbar.";
        if (!e.start(rate, frames))
            return L"Das Instrument akzeptiert diese Audioeinstellungen nicht.";
        SetEvent(go);
        if (WaitForSingleObject(started, 8000) != WAIT_OBJECT_0 || FAILED(result.load()))
            return L"WASAPI konnte nicht starten.";
        running = true;
        return nullptr;
    }
    const wchar_t *start(HWND wnd, const Device &d, int size) {
        stop();
        disconnected = false;
        device = d.id;
        requested = size;
        auto error = d.asio ? startAsio(wnd) : startWasapi();
        if (error)
            stop();
        return error;
    }
    void stop() {
        if (thread) {
            SetEvent(quit);
            WaitForSingleObject(thread, INFINITE);
        }
        for (auto p : {&thread, &quit, &prepared, &go, &started})
            if (*p) {
                CloseHandle(*p);
                *p = nullptr;
            }
        if (asio.p) {
            if (running)
                asio->stop();
            if (allocated)
                asio->dispose();
            current = nullptr;
            asio.reset();
        }
        allocated = running = false;
        e.stop();
        disconnected = false;
    }
};
} // namespace sound
