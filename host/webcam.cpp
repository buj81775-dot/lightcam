#include "webcam.h"

#include <mfapi.h>
#include <mferror.h>
#include <mfobjects.h>
#include <mfreadwrite.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

using Microsoft::WRL::ComPtr;

namespace lightcam {
namespace {

// COM and Media Foundation for the current thread.
struct Runtime {
    HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    HRESULT mf = MFStartup(MF_VERSION);
    ~Runtime() {
        if (SUCCEEDED(mf)) MFShutdown();
        if (SUCCEEDED(com)) CoUninitialize();
    }
};

struct Devices {
    IMFActivate** list = nullptr;
    UINT32 count = 0;
    Devices() {
        ComPtr<IMFAttributes> query;
        if (FAILED(MFCreateAttributes(&query, 1))) return;
        query->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
        if (FAILED(MFEnumDeviceSources(query.Get(), &list, &count))) count = 0;
    }
    ~Devices() {
        for (UINT32 i = 0; i < count; ++i) list[i]->Release();
        CoTaskMemFree(list);
    }
};

bool Check(const char* what, HRESULT hr) {
    if (SUCCEEDED(hr)) return true;
    std::printf("Webcam error: %s gagal (0x%08lX). Game tetap dikirim tanpa webcam.\n", what,
                static_cast<unsigned long>(hr));
    return false;
}

// Picks the largest native mode up to 1280 wide that reaches about 30 fps.
void SelectNativeMode(IMFSourceReader* reader) {
    const DWORD stream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
    ComPtr<IMFMediaType> best;
    uint64_t bestScore = 0;
    for (DWORD i = 0;; ++i) {
        ComPtr<IMFMediaType> type;
        if (FAILED(reader->GetNativeMediaType(stream, i, &type))) break;
        UINT32 w = 0, h = 0, num = 0, den = 0;
        if (FAILED(MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &w, &h)) ||
            FAILED(MFGetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, &num, &den)) || !den)
            continue;
        if (w > 1280 || num / den < 25) continue;
        const uint64_t score = static_cast<uint64_t>(w) * h;
        if (score > bestScore) {
            bestScore = score;
            best = type;
        }
    }
    if (best) reader->SetCurrentMediaType(stream, nullptr, best.Get());
}

}  // namespace

std::vector<std::wstring> ListWebcams() {
    Runtime runtime;
    Devices devices;
    std::vector<std::wstring> names;
    for (UINT32 i = 0; i < devices.count; ++i) {
        wchar_t* name = nullptr;
        UINT32 length = 0;
        if (SUCCEEDED(devices.list[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &name, &length))) {
            names.emplace_back(name);
            CoTaskMemFree(name);
        } else {
            names.emplace_back(L"(tanpa nama)");
        }
    }
    return names;
}

Webcam::Webcam(size_t index) : thread_(&Webcam::Run, this, index) {}

Webcam::~Webcam() {
    exit_ = true;
    ComPtr<IMFMediaSource> source;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        source = source_;
    }
    if (source) source->Shutdown();  // unblocks a pending ReadSample
    thread_.join();
}

bool Webcam::Latest(WebcamFrame& frame) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (latest_.bgra.empty() || latest_.timestampMs == frame.timestampMs) return false;
    frame = latest_;
    return true;
}

void Webcam::Run(size_t index) {
    Runtime runtime;
    const DWORD stream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
    ComPtr<IMFMediaSource> source;
    {
        Devices devices;
        if (index >= devices.count) {
            std::printf("Webcam tidak ditemukan.\n");
            return;
        }
        if (!Check("membuka webcam", devices.list[index]->ActivateObject(IID_PPV_ARGS(&source)))) return;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        source_ = source;
    }
    ComPtr<IMFAttributes> options;
    ComPtr<IMFSourceReader> reader;
    ComPtr<IMFMediaType> rgb, actual;
    UINT32 w = 0, h = 0;
    bool ready = Check("MFCreateAttributes", MFCreateAttributes(&options, 1)) &&
                 Check("opsi video", options->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE)) &&
                 Check("source reader", MFCreateSourceReaderFromMediaSource(source.Get(), options.Get(), &reader));
    if (ready) {
        SelectNativeMode(reader.Get());
        ready = Check("MFCreateMediaType", MFCreateMediaType(&rgb)) &&
                SUCCEEDED(rgb->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video)) &&
                SUCCEEDED(rgb->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32)) &&
                Check("format RGB32", reader->SetCurrentMediaType(stream, nullptr, rgb.Get())) &&
                Check("membaca format", reader->GetCurrentMediaType(stream, &actual)) &&
                Check("ukuran frame", MFGetAttributeSize(actual.Get(), MF_MT_FRAME_SIZE, &w, &h)) && w && h;
    }
    if (ready) std::printf("Webcam aktif: %ux%u\n", w, h);

    WebcamFrame next;
    while (ready && !exit_) {
        DWORD actualStream = 0, flags = 0;
        LONGLONG time = 0;
        ComPtr<IMFSample> sample;
        const HRESULT hr = reader->ReadSample(stream, 0, &actualStream, &flags, &time, &sample);
        if (exit_) break;
        if (!Check("membaca frame", hr) || (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM))) break;
        if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
            if (FAILED(reader->GetCurrentMediaType(stream, &actual)) ||
                FAILED(MFGetAttributeSize(actual.Get(), MF_MT_FRAME_SIZE, &w, &h)))
                break;
        }
        if (!sample) continue;
        ComPtr<IMFMediaBuffer> buffer;
        if (FAILED(sample->ConvertToContiguousBuffer(&buffer))) continue;
        const size_t row = static_cast<size_t>(w) * 4;
        next.width = w;
        next.height = h;
        next.bgra.resize(row * h);

        ComPtr<IMF2DBuffer> surface;
        BYTE* data = nullptr;
        LONG pitch = 0;
        if (SUCCEEDED(buffer.As(&surface)) && SUCCEEDED(surface->Lock2D(&data, &pitch))) {
            // data is the top row; pitch is negative for bottom-up images.
            for (uint32_t y = 0; y < h; ++y)
                std::memcpy(&next.bgra[row * y], data + static_cast<ptrdiff_t>(pitch) * y, row);
            surface->Unlock2D();
        } else {
            DWORD length = 0;
            if (FAILED(buffer->Lock(&data, nullptr, &length))) continue;
            const LONG stride = static_cast<LONG>(MFGetAttributeUINT32(actual.Get(), MF_MT_DEFAULT_STRIDE,
                                                                       static_cast<UINT32>(row)));
            const size_t step = static_cast<size_t>(std::labs(stride));
            const bool fits = step >= row && step * h <= length;
            for (uint32_t y = 0; fits && y < h; ++y)
                std::memcpy(&next.bgra[row * y], data + step * (stride < 0 ? h - 1 - y : y), row);
            buffer->Unlock();
            if (!fits) continue;
        }
        next.timestampMs = GetTickCount64();
        std::lock_guard<std::mutex> lock(mutex_);
        latest_ = next;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    source_.Reset();
    source->Shutdown();
}

}  // namespace lightcam
