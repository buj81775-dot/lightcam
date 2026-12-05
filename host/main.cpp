// Console host: sends a test pattern or a captured screen to the virtual camera, and can verify it end to end.
#include <windows.h>
#include <dshow.h>
#include <wrl/client.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "../vcam/shared.h"
#include "../core/bgra.h"
#include "../core/compose.h"
#include "../core/nv12.h"
#include "capture.h"
#include "webcam.h"

using Microsoft::WRL::ComPtr;
using namespace lightcam;

namespace {
std::atomic<bool> g_stop{false};

BOOL WINAPI OnConsole(DWORD) {
    g_stop = true;
    Sleep(3000);  // give main() time to shut down when the window is closed
    return TRUE;
}

bool Fail(const char* what, HRESULT hr) {
    if (SUCCEEDED(hr)) return false;
    std::printf("Camera Error: %s gagal (HRESULT 0x%08lX)\n", what, static_cast<unsigned long>(hr));
    return true;
}

bool Registered() {
    const std::wstring key = std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + kClsidString + L"\\InprocServer32";
    return RegGetValueW(HKEY_LOCAL_MACHINE, key.c_str(), nullptr, RRF_RT_REG_SZ, nullptr, nullptr, nullptr) ==
           ERROR_SUCCESS;
}

std::string Utf8(const std::wstring& text) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, out.data(), n, nullptr, nullptr);
    out.resize(n - 1);
    return out;
}

struct CameraOptions {
    int number = 0;  // 1-based, 0 = off
    Corner corner = Corner::BottomRight;
    uint32_t percent = 28;
};

// Sends a test pattern, or the captured monitor/window when `target` is set, with the webcam on top.
void Feed(uint32_t w, uint32_t h, const Target* target, CameraOptions options) {
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        std::unique_ptr<ScreenCapture> capture;
        if (target) capture = std::make_unique<ScreenCapture>(*target);
        std::unique_ptr<Webcam> webcam;
        if (options.number > 0) webcam = std::make_unique<Webcam>(static_cast<size_t>(options.number - 1));
        WebcamFrame face;
        std::vector<uint8_t> tile, output;
        Rect place{};
        SharedChannel channel;
        std::vector<uint8_t> frame;
        auto next = std::chrono::steady_clock::now();
        bool connected = false, closed = false;
        ULONGLONG reportAt = GetTickCount64() + 5000;
        int captured = 0;
        for (uint64_t n = 0; !g_stop; ++n) {
            if (capture) {
                if (capture->Grab(frame, w, h)) ++captured;
                if (target->window && !closed && !IsWindow(target->window)) {
                    closed = true;
                    std::printf("Jendela yang ditangkap sudah ditutup. Tekan Ctrl+C lalu pilih lagi.\n");
                }
                if (GetTickCount64() >= reportAt) {
                    std::printf("Capture: %.1f frame baru per detik\n", captured / 5.0);
                    captured = 0;
                    reportAt += 5000;
                }
            } else {
                TestPattern(frame, w, h, n);
            }
            if (!closed && !frame.empty() && channel.Open()) {
                if (!connected) std::printf("Frame bus tersambung: mengirim %ux%u @ 30 fps\n", w, h);
                connected = true;
                if (webcam && webcam->Latest(face)) {
                    place = PipRect(w, h, face.width, face.height, options.percent, options.corner);
                    BgraToNv12Letterbox(face.bgra.data(), static_cast<size_t>(face.width) * 4, face.width,
                                        face.height, tile, place.w, place.h);
                }
                output = frame;  // `frame` stays clean for the next composition
                if (!tile.empty() && GetTickCount64() - face.timestampMs < 2000)  // hide a stalled webcam
                    BlitNv12(output.data(), w, h, tile.data(), place);
                WriteFrame(channel.data(), output.data(), w, h, GetTickCount64());
            }
            next += std::chrono::microseconds(33333);
            const auto now = std::chrono::steady_clock::now();
            if (next < now) next = now;  // slow conversion: skip, do not burst
            std::this_thread::sleep_until(next);
        }
    } catch (const winrt::hresult_error& e) {
        std::printf("Capture gagal (0x%08lX): %s\nCoba mode borderless/windowed, atau tangkap monitor.\n",
                    static_cast<unsigned long>(e.code().value), Utf8(e.message().c_str()).c_str());
        g_stop = true;
    }
}

void PrintTargets() {
    const auto monitors = ListMonitors();
    std::printf("Monitor:\n");
    for (size_t i = 0; i < monitors.size(); ++i)
        std::printf("  %zu. %s\n", i + 1, Utf8(monitors[i].name).c_str());
    std::printf("Jendela:\n");
    for (const auto& window : ListWindows()) std::printf("  - %s\n", Utf8(window.name).c_str());
    const auto cameras = ListWebcams();
    std::printf("Webcam:\n");
    for (size_t i = 0; i < cameras.size(); ++i) std::printf("  %zu. %s\n", i + 1, Utf8(cameras[i]).c_str());
    if (cameras.empty()) std::printf("  (tidak ada)\n");
}

// qedit.h is no longer in the Windows SDK, but its filters still ship with Windows.
const GUID kSampleGrabber = {0xc1f400a0, 0x3f08, 0x11d3, {0x9f, 0x0b, 0x00, 0x60, 0x08, 0x03, 0x9e, 0x37}};
const GUID kNullRenderer = {0xc1f400a4, 0x3f08, 0x11d3, {0x9f, 0x0b, 0x00, 0x60, 0x08, 0x03, 0x9e, 0x37}};

struct __declspec(uuid("0579154A-2B53-4994-B0D0-E773148EFF85")) ISampleGrabberCB : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE SampleCB(double time, IMediaSample* sample) = 0;
    virtual HRESULT STDMETHODCALLTYPE BufferCB(double time, BYTE* data, long length) = 0;
};
struct __declspec(uuid("6B652FFF-11FE-4FCE-92AD-0266B5D7C78F")) ISampleGrabber : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE SetOneShot(BOOL oneShot) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetMediaType(const AM_MEDIA_TYPE* type) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetConnectedMediaType(AM_MEDIA_TYPE* type) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetBufferSamples(BOOL buffer) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCurrentBuffer(long* size, long* buffer) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCurrentSample(IMediaSample** sample) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetCallback(ISampleGrabberCB* callback, long method) = 0;
};

// Lives on the stack for longer than the graph, so reference counting is a no-op.
struct Counter : ISampleGrabberCB {
    std::atomic<int> total{0}, live{0};
    STDMETHODIMP QueryInterface(REFIID riid, void** object) override {
        if (riid != IID_IUnknown && riid != __uuidof(ISampleGrabberCB)) {
            *object = nullptr;
            return E_NOINTERFACE;
        }
        *object = this;
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return 2; }
    STDMETHODIMP_(ULONG) Release() override { return 1; }
    STDMETHODIMP SampleCB(double, IMediaSample*) override { return S_OK; }
    STDMETHODIMP BufferCB(double, BYTE* data, long length) override {
        ++total;
        if (length > 0 && data[0] > 170 && data[0] < 190) ++live;  // first colour bar of the test pattern
        return S_OK;
    }
};

// Finds our camera the way a consumer application would.
ComPtr<IBaseFilter> FindCamera() {
    ComPtr<ICreateDevEnum> devices;
    ComPtr<IEnumMoniker> monikers;
    ComPtr<IBaseFilter> found;
    if (Fail("SystemDeviceEnum",
             CoCreateInstance(CLSID_SystemDeviceEnum, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&devices))))
        return found;
    if (devices->CreateClassEnumerator(CLSID_VideoInputDeviceCategory, &monikers, 0) != S_OK) return found;
    ComPtr<IMoniker> moniker;
    while (monikers->Next(1, moniker.ReleaseAndGetAddressOf(), nullptr) == S_OK) {
        ComPtr<IPropertyBag> bag;
        if (FAILED(moniker->BindToStorage(nullptr, nullptr, IID_PPV_ARGS(&bag)))) continue;
        VARIANT name;
        VariantInit(&name);
        if (SUCCEEDED(bag->Read(L"FriendlyName", &name, nullptr)) && name.vt == VT_BSTR) {
            std::printf("  Kamera: %s\n", Utf8(name.bstrVal).c_str());
            if (wcscmp(name.bstrVal, kCameraName) == 0)
                Fail("BindToObject", moniker->BindToObject(nullptr, nullptr, IID_PPV_ARGS(&found)));
        }
        VariantClear(&name);
    }
    return found;
}

ComPtr<IPin> FirstPin(IBaseFilter* filter, PIN_DIRECTION wanted) {
    ComPtr<IEnumPins> pins;
    ComPtr<IPin> pin;
    if (FAILED(filter->EnumPins(&pins))) return nullptr;
    while (pins->Next(1, pin.ReleaseAndGetAddressOf(), nullptr) == S_OK) {
        PIN_DIRECTION direction;
        if (SUCCEEDED(pin->QueryDirection(&direction)) && direction == wanted) return pin;
    }
    return nullptr;
}

bool ReadBack() {
    ComPtr<IBaseFilter> camera = FindCamera();
    if (!camera) {
        std::printf("GAGAL: kamera tidak muncul di daftar perangkat.\n");
        return false;
    }
    Counter counter;
    ComPtr<IGraphBuilder> graph;
    ComPtr<IBaseFilter> grabberFilter, sink;
    ComPtr<ISampleGrabber> grabber;
    ComPtr<IMediaControl> control;
    if (Fail("FilterGraph", CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&graph))) ||
        Fail("SampleGrabber", CoCreateInstance(kSampleGrabber, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&grabberFilter))) ||
        Fail("NullRenderer", CoCreateInstance(kNullRenderer, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&sink))) ||
        Fail("ISampleGrabber", grabberFilter.As(&grabber)))
        return false;
    AM_MEDIA_TYPE wanted{};
    wanted.majortype = MEDIATYPE_Video;
    wanted.subtype = MEDIASUBTYPE_NV12;
    if (Fail("SetMediaType", grabber->SetMediaType(&wanted)) || Fail("SetCallback", grabber->SetCallback(&counter, 1)) ||
        Fail("AddFilter camera", graph->AddFilter(camera.Get(), L"Camera")) ||
        Fail("AddFilter grabber", graph->AddFilter(grabberFilter.Get(), L"Grabber")) ||
        Fail("AddFilter sink", graph->AddFilter(sink.Get(), L"Sink")))
        return false;
    auto out = FirstPin(camera.Get(), PINDIR_OUTPUT);
    auto in = FirstPin(grabberFilter.Get(), PINDIR_INPUT);
    if (!out || !in || Fail("Connect camera", graph->ConnectDirect(out.Get(), in.Get(), nullptr))) return false;
    out = FirstPin(grabberFilter.Get(), PINDIR_OUTPUT);
    in = FirstPin(sink.Get(), PINDIR_INPUT);
    if (!out || !in || Fail("Connect sink", graph->ConnectDirect(out.Get(), in.Get(), nullptr))) return false;
    if (Fail("IMediaControl", graph.As(&control)) || Fail("Run", control->Run())) return false;
    for (int i = 0; i < 60 && !g_stop; ++i) Sleep(100);
    control->Stop();
    // Stop and start again without recreating anything.
    const int before = counter.total;
    if (Fail("Run (kedua)", control->Run())) return false;
    Sleep(1000);
    control->Stop();
    const int restarted = counter.total - before;
    std::printf("Frame diterima: %d, berisi pola uji: %d, setelah stop/start: %d\n", counter.total.load(),
                counter.live.load(), restarted);
    return before >= 100 && counter.live >= 90 && restarted >= 10;
}

int Run(bool selftest, bool portrait, const Target* target, const CameraOptions& options) {
    if (!Registered()) {
        std::printf("Komponen kamera belum terdaftar. Jalankan INSTALL.bat terlebih dahulu.\n");
        return 2;
    }
    std::printf("Camera Starting\n");
    std::thread feeder(Feed, portrait ? 1080u : 1920u, portrait ? 1920u : 1080u, target, options);
    int result = 0;
    if (selftest) {
        const bool ok = ReadBack();
        std::printf(ok ? "SELFTEST LULUS\n" : "SELFTEST GAGAL\n");
        result = ok ? 0 : 1;
    } else {
        std::printf("Pilih kamera \"%s\" di TikTok LIVE Studio. Tekan Ctrl+C untuk berhenti.\n",
                    Utf8(kCameraName).c_str());
        while (!g_stop) Sleep(100);
    }
    g_stop = true;
    feeder.join();
    std::printf("Camera Stopped\n");
    return result;
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    SetConsoleOutputCP(CP_UTF8);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const std::wstring command = argc > 1 ? argv[1] : L"";
    if (command == L"list") {
        PrintTargets();
        return 0;
    }
    bool portrait = false, usage = command != L"start" && command != L"selftest";
    Target target;
    bool hasTarget = false;
    CameraOptions camera;
    for (int i = 2; i < argc && !usage; ++i) {
        const std::wstring option = argv[i];
        if (option == L"--portrait") {
            portrait = true;
        } else if (option == L"--monitor" && i + 1 < argc) {
            const auto monitors = ListMonitors();
            const int number = _wtoi(argv[++i]);
            if (number < 1 || number > static_cast<int>(monitors.size())) {
                std::printf("Nomor monitor tidak ada. Lihat: lightcam_host list\n");
                return 64;
            }
            target = monitors[number - 1];
            hasTarget = true;
        } else if (option == L"--window" && i + 1 < argc) {
            const wchar_t* wanted = argv[++i];
            for (const auto& window : ListWindows()) {
                if (FindStringOrdinal(FIND_FROMSTART, window.name.c_str(), -1, wanted, -1, TRUE) >= 0) {
                    target = window;
                    hasTarget = true;
                    break;
                }
            }
            if (!hasTarget) {
                std::printf("Jendela tidak ditemukan. Lihat: lightcam_host list\n");
                return 64;
            }
        } else if (option == L"--webcam" && i + 1 < argc) {
            camera.number = _wtoi(argv[++i]);
            if (camera.number < 1 || camera.number > static_cast<int>(ListWebcams().size())) {
                std::printf("Nomor webcam tidak ada. Lihat: lightcam_host list\n");
                return 64;
            }
        } else if (option == L"--cam-pos" && i + 1 < argc) {
            const std::wstring where = argv[++i];
            if (where == L"tl") camera.corner = Corner::TopLeft;
            else if (where == L"tr") camera.corner = Corner::TopRight;
            else if (where == L"bl") camera.corner = Corner::BottomLeft;
            else if (where == L"br") camera.corner = Corner::BottomRight;
            else usage = true;
        } else if (option == L"--cam-size" && i + 1 < argc) {
            const int percent = _wtoi(argv[++i]);
            if (percent < 10 || percent > 60) usage = true;
            else camera.percent = static_cast<uint32_t>(percent);
        } else {
            usage = true;
        }
    }
    if (usage || (command == L"selftest" && argc > 2)) {
        std::printf("Pemakaian:\n  lightcam_host list\n  lightcam_host selftest\n"
                    "  lightcam_host start [--portrait] [--monitor N | --window \"judul\"]\n"
                    "                      [--webcam N] [--cam-pos br|bl|tr|tl] [--cam-size 10..60]\n");
        return 64;
    }
    HANDLE single = CreateMutexW(nullptr, TRUE, L"Local\\LightCamStudio.Host");
    if (!single || GetLastError() == ERROR_ALREADY_EXISTS) {
        std::printf("LightCam sudah berjalan.\n");
        return 1;
    }
    if (Fail("CoInitializeEx", CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 1;
    SetConsoleCtrlHandler(OnConsole, TRUE);
    const int result = Run(command == L"selftest", portrait, hasTarget ? &target : nullptr, camera);
    CoUninitialize();
    CloseHandle(single);
    return result;
}
