#pragma once
#include "audio.h"
#include <semaphore>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>
#include <wrl/client.h>
using Microsoft::WRL::ComPtr;
inline ComPtr<IMMDeviceEnumerator> enumerator() {
    ComPtr<IMMDeviceEnumerator> e;
    CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&e));
    return e;
}
inline string deviceID(IMMDevice *d) {
    LPWSTR p = nullptr;
    if (!d || FAILED(d->GetId(&p)))
        return {};
    char a[512] = {};
    WideCharToMultiByte(CP_UTF8, 0, p, -1, a, sizeof a, nullptr, nullptr);
    CoTaskMemFree(p);
    return a;
}
struct Capture {
    Ring<Block, 128> ring;
    counting_semaphore<128> ready{0};
    atomic<bool> online{}, gap{}, quit{};
    void run() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        while (!quit) {
            session();
            online = false;
            gap = true;
            if (!quit)
                Sleep(500);
        }
        CoUninitialize();
    }
    void session() {
        auto e = enumerator();
        if (!e)
            return;
        ComPtr<IMMDevice> d;
        e->GetDefaultAudioEndpoint(eRender, eConsole, &d);
        if (!d)
            return;
        string actual = deviceID(d.Get());
        ComPtr<IAudioClient> client;
        ComPtr<IAudioCaptureClient> stream;
        WAVEFORMATEX *fmt = nullptr;
        if (FAILED(d->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                               (void **)client.GetAddressOf())) ||
            FAILED(client->GetMixFormat(&fmt)))
            return;
        unique_ptr<WAVEFORMATEX, decltype(&CoTaskMemFree)> holder(fmt, CoTaskMemFree);
        int type = fmt->wFormatTag;
        if (type == WAVE_FORMAT_EXTENSIBLE)
            type = ((WAVEFORMATEXTENSIBLE *)fmt)->SubFormat.Data1;
        int channels = fmt->nChannels, width = fmt->wBitsPerSample / 8;
        double rate = fmt->nSamplesPerSec;
        if (width < 1 || width > 4 || !(type == 1 || (type == 3 && width == 4)))
            return;
        if (FAILED(
                client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                   AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                                   400000, 0, fmt, nullptr)))
            return;
        HANDLE signal = CreateEvent(nullptr, FALSE, FALSE, nullptr);
        unique_ptr<void, decltype(&CloseHandle)> handle(signal, CloseHandle);
        if (!signal || FAILED(client->SetEventHandle(signal)) ||
            FAILED(client->GetService(IID_PPV_ARGS(&stream))) || FAILED(client->Start()))
            return;
        LARGE_INTEGER freq, q;
        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&q);
        double base = clockSec() - double(q.QuadPart) / freq.QuadPart;
        online = true;
        Converter conv;
        double check = 0, expected = 0;
        while (!quit) {
            WaitForSingleObject(signal, 100);
            if (clockSec() > check) {
                check = clockSec() + 1;
                DWORD state = 0;
                d->GetState(&state);
                if (state != DEVICE_STATE_ACTIVE)
                    return;
                {
                    ComPtr<IMMDevice> current;
                    e->GetDefaultAudioEndpoint(eRender, eConsole, &current);
                    if (deviceID(current.Get()) != actual)
                        return;
                }
            }
            for (;;) {
                BYTE *data;
                UINT32 n;
                DWORD flags;
                UINT64 stamp;
                HRESULT hr = stream->GetBuffer(&data, &n, &flags, nullptr, &stamp);
                if (hr == AUDCLNT_S_BUFFER_EMPTY)
                    break;
                if (FAILED(hr))
                    return;
                double t = base + stamp * 1e-7;
                if (flags & AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR) {
                    t = clockSec() - n / rate;
                    gap = true;
                }
                if (expected && (abs(t - expected) > .002 ||
                                 (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY))) {
                    conv = {};
                    gap = true;
                }
                for (unsigned i = 0; i < n; i++) {
                    float sum = 0;
                    if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT))
                        for (int j = 0; j < channels; j++)
                            sum +=
                                decode(data + i * fmt->nBlockAlign + j * width, width, type == 3);
                    conv.sample(sum / channels, t + i / rate, rate, [&](const Block &b) {
                        if (ring.push(b))
                            ready.release();
                        else
                            gap = true;
                    });
                }
                expected = t + n / rate;
                if (FAILED(stream->ReleaseBuffer(n)))
                    return;
            }
        }
    }
};
