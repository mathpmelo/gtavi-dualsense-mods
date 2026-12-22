#include "pad.hpp"
#include <windows.h>
#include <initguid.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstring>
using Microsoft::WRL::ComPtr;
namespace gps {
std::string play(const std::vector<float>& sound) {
    size_t sent = 0;
    return stream([&](float* out, size_t n) { n = std::min(n, sound.size() / 4 - sent); std::memcpy(out, sound.data() + sent * 4, n * 16); sent += n; return n; });
}
std::string stream(const std::function<size_t(float*, size_t)>& source) {
    ComPtr<IMMDeviceEnumerator> all; ComPtr<IMMDeviceCollection> list; UINT count = 0;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&all))) || FAILED(all->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &list)) || FAILED(list->GetCount(&count))) return "no sound devices";
    for (UINT i = 0; i < count; i++) {
        ComPtr<IMMDevice> device; ComPtr<IPropertyStore> store; ComPtr<IAudioClient> client; ComPtr<IAudioRenderClient> out;
        if (FAILED(list->Item(i, &device)) || FAILED(device->OpenPropertyStore(STGM_READ, &store))) continue;
        PROPVARIANT name; PropVariantInit(&name);
        const bool ours = SUCCEEDED(store->GetValue(PKEY_Device_FriendlyName, &name)) && name.vt == VT_LPWSTR && (std::wcsstr(name.pwszVal, L"DualSense") || std::wcsstr(name.pwszVal, L"Wireless Controller"));
        PropVariantClear(&name);
        if (!ours || FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client))) continue;
        WAVEFORMATEX* f = nullptr;
        if (FAILED(client->GetMixFormat(&f)) || !f) continue;
        const bool fits = f->nChannels == 4 && f->nSamplesPerSec == 48000 && f->wBitsPerSample == 32;
        const HRESULT made = fits ? client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 400'000, 0, f, nullptr) : E_FAIL;
        CoTaskMemFree(f);
        UINT32 size = 0;
        if (!fits) continue;
        if (FAILED(made) || FAILED(client->GetBufferSize(&size)) || FAILED(client->GetService(IID_PPV_ARGS(&out)))) return "the controller's sound device did not open";
        bool started = false, done = false;
        for (int idle = 0; idle < 1000;) {
            UINT32 waiting = 0;
            if (FAILED(client->GetCurrentPadding(&waiting))) return "the controller went away";
            if (done && !waiting) break;
            const UINT32 n = done ? 0 : size - waiting;
            BYTE* to = nullptr;
            if (n && SUCCEEDED(out->GetBuffer(n, &to))) { const auto got = source(reinterpret_cast<float*>(to), n); done = got < n; out->ReleaseBuffer(UINT32(got), 0); idle = 0; } else idle++;
            if (!started) { if (FAILED(client->Start())) return "the controller's sound device did not start"; started = true; }
            Sleep(5);
        }
        client->Stop();
        return "played";
    }
    return "no DualSense sound device (it needs the cable)";
}
}
