// DirectShow virtual camera: a live source filter with one capture pin. Works on Windows 10 and 11.
#include <windows.h>
#include <dshow.h>
#include <wrl/client.h>
#include <wrl/implements.h>

#include <atomic>
#include <chrono>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "shared.h"
#include "../core/present.h"

using Microsoft::WRL::ChainInterfaces;
using Microsoft::WRL::ClassicCom;
using Microsoft::WRL::ComPtr;
using Microsoft::WRL::RuntimeClass;
using Microsoft::WRL::RuntimeClassFlags;

namespace lightcam {
namespace {

constexpr DWORD kNv12 = 0x3231564E;
constexpr DWORD kYuy2 = 0x32595559;
constexpr REFERENCE_TIME kDefaultInterval = 333333;  // 30 fps
constexpr REFERENCE_TIME kMinInterval = 166666;      // 60 fps
constexpr REFERENCE_TIME kMaxInterval = 666666;      // 15 fps

struct Format {
    uint32_t width;
    uint32_t height;
    bool yuy2;
    DWORD Bytes() const { return yuy2 ? width * height * 2 : width * height * 3 / 2; }
};

std::vector<Format> Formats(bool portrait) {
    const uint32_t landscape[][2] = {{1920, 1080}, {1280, 720}, {1080, 1920}, {720, 1280}};
    const uint32_t vertical[][2] = {{1080, 1920}, {720, 1280}, {1920, 1080}, {1280, 720}};
    std::vector<Format> out;
    for (const auto& s : portrait ? vertical : landscape) {
        out.push_back({s[0], s[1], false});
        out.push_back({s[0], s[1], true});
    }
    return out;
}

void ClearType(AM_MEDIA_TYPE& type) {
    if (type.pbFormat) CoTaskMemFree(type.pbFormat);
    if (type.pUnk) type.pUnk->Release();
    type = {};
}

void DeleteType(AM_MEDIA_TYPE* type) {
    if (!type) return;
    ClearType(*type);
    CoTaskMemFree(type);
}

bool FillType(const Format& f, REFERENCE_TIME interval, AM_MEDIA_TYPE& type) {
    auto* info = static_cast<VIDEOINFOHEADER*>(CoTaskMemAlloc(sizeof(VIDEOINFOHEADER)));
    if (!info) return false;
    *info = {};
    info->rcSource = {0, 0, static_cast<LONG>(f.width), static_cast<LONG>(f.height)};
    info->rcTarget = info->rcSource;
    info->AvgTimePerFrame = interval;
    info->dwBitRate = static_cast<DWORD>(static_cast<uint64_t>(f.Bytes()) * 8 * 10000000 / interval);
    info->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info->bmiHeader.biWidth = f.width;
    info->bmiHeader.biHeight = f.height;
    info->bmiHeader.biPlanes = 1;
    info->bmiHeader.biBitCount = f.yuy2 ? 16 : 12;
    info->bmiHeader.biCompression = f.yuy2 ? kYuy2 : kNv12;
    info->bmiHeader.biSizeImage = f.Bytes();
    type = {};
    type.majortype = MEDIATYPE_Video;
    type.subtype = f.yuy2 ? MEDIASUBTYPE_YUY2 : MEDIASUBTYPE_NV12;
    type.bFixedSizeSamples = TRUE;
    type.lSampleSize = f.Bytes();
    type.formattype = FORMAT_VideoInfo;
    type.cbFormat = sizeof(VIDEOINFOHEADER);
    type.pbFormat = reinterpret_cast<BYTE*>(info);
    return true;
}

AM_MEDIA_TYPE* NewType(const Format& f, REFERENCE_TIME interval) {
    auto* type = static_cast<AM_MEDIA_TYPE*>(CoTaskMemAlloc(sizeof(AM_MEDIA_TYPE)));
    if (type && !FillType(f, interval, *type)) {
        CoTaskMemFree(type);
        type = nullptr;
    }
    return type;
}

// Accepts only exactly the formats we advertise.
bool ParseType(const AM_MEDIA_TYPE& type, Format& f, REFERENCE_TIME& interval) {
    if (type.majortype != MEDIATYPE_Video || type.formattype != FORMAT_VideoInfo || !type.pbFormat ||
        type.cbFormat < sizeof(VIDEOINFOHEADER))
        return false;
    if (type.subtype != MEDIASUBTYPE_NV12 && type.subtype != MEDIASUBTYPE_YUY2) return false;
    const auto* info = reinterpret_cast<const VIDEOINFOHEADER*>(type.pbFormat);
    const bool yuy2 = type.subtype == MEDIASUBTYPE_YUY2;
    for (const Format& candidate : Formats(false)) {
        if (candidate.yuy2 == yuy2 && static_cast<LONG>(candidate.width) == info->bmiHeader.biWidth &&
            static_cast<LONG>(candidate.height) == info->bmiHeader.biHeight) {
            f = candidate;
            interval = info->AvgTimePerFrame ? info->AvgTimePerFrame : kDefaultInterval;
            if (interval < kMinInterval) interval = kMinInterval;
            if (interval > kMaxInterval) interval = kMaxInterval;
            return true;
        }
    }
    return false;
}

class EnumTypes : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IEnumMediaTypes> {
public:
    EnumTypes(std::vector<Format> formats, REFERENCE_TIME interval, size_t at)
        : formats_(std::move(formats)), interval_(interval), at_(at) {}
    STDMETHODIMP Next(ULONG count, AM_MEDIA_TYPE** types, ULONG* fetched) override {
        if (!types || (!fetched && count != 1)) return E_POINTER;
        ULONG n = 0;
        while (n < count && at_ < formats_.size()) {
            types[n] = NewType(formats_[at_], interval_);
            if (!types[n]) break;
            ++n;
            ++at_;
        }
        if (fetched) *fetched = n;
        return n == count ? S_OK : S_FALSE;
    }
    STDMETHODIMP Skip(ULONG count) override {
        if (count > formats_.size() - at_) {
            at_ = formats_.size();
            return S_FALSE;
        }
        at_ += count;
        return S_OK;
    }
    STDMETHODIMP Reset() override {
        at_ = 0;
        return S_OK;
    }
    STDMETHODIMP Clone(IEnumMediaTypes** out) override {
        if (!out) return E_POINTER;
        auto copy = Microsoft::WRL::Make<EnumTypes>(formats_, interval_, at_);
        *out = copy.Detach();
        return *out ? S_OK : E_OUTOFMEMORY;
    }

private:
    std::vector<Format> formats_;
    REFERENCE_TIME interval_;
    size_t at_;
};

class EnumOnePin : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IEnumPins> {
public:
    EnumOnePin(IPin* pin, bool done) : pin_(pin), done_(done) {}
    STDMETHODIMP Next(ULONG count, IPin** pins, ULONG* fetched) override {
        if (!pins || (!fetched && count != 1)) return E_POINTER;
        ULONG n = 0;
        if (count > 0 && !done_) {
            pin_.CopyTo(&pins[0]);
            done_ = true;
            n = 1;
        }
        if (fetched) *fetched = n;
        return n == count ? S_OK : S_FALSE;
    }
    STDMETHODIMP Skip(ULONG count) override {
        if (count == 0) return S_OK;
        const bool ok = !done_ && count == 1;
        done_ = true;
        return ok ? S_OK : S_FALSE;
    }
    STDMETHODIMP Reset() override {
        done_ = false;
        return S_OK;
    }
    STDMETHODIMP Clone(IEnumPins** out) override {
        if (!out) return E_POINTER;
        auto copy = Microsoft::WRL::Make<EnumOnePin>(pin_.Get(), done_);
        *out = copy.Detach();
        return *out ? S_OK : E_OUTOFMEMORY;
    }

private:
    ComPtr<IPin> pin_;
    bool done_;
};

class Filter;

// Shares the filter's reference count and lock.
class OutputPin : public IPin, public IAMStreamConfig, public IKsPropertySet {
public:
    explicit OutputPin(Filter* owner);
    ~OutputPin() { StopStreaming(); }

    HRESULT StartStreaming();
    void StopStreaming();
    void SetRunning(bool running, IReferenceClock* clock, REFERENCE_TIME start);
    bool Connected() const { return peer_ != nullptr; }

    STDMETHODIMP QueryInterface(REFIID riid, void** object) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    STDMETHODIMP Connect(IPin* receiver, const AM_MEDIA_TYPE* wanted) override;
    STDMETHODIMP ReceiveConnection(IPin*, const AM_MEDIA_TYPE*) override { return E_UNEXPECTED; }
    STDMETHODIMP Disconnect() override;
    STDMETHODIMP ConnectedTo(IPin** pin) override;
    STDMETHODIMP ConnectionMediaType(AM_MEDIA_TYPE* type) override;
    STDMETHODIMP QueryPinInfo(PIN_INFO* info) override;
    STDMETHODIMP QueryDirection(PIN_DIRECTION* direction) override;
    STDMETHODIMP QueryId(LPWSTR* id) override;
    STDMETHODIMP QueryAccept(const AM_MEDIA_TYPE* type) override;
    STDMETHODIMP EnumMediaTypes(IEnumMediaTypes** out) override;
    STDMETHODIMP QueryInternalConnections(IPin**, ULONG*) override { return E_NOTIMPL; }
    STDMETHODIMP EndOfStream() override { return E_UNEXPECTED; }
    STDMETHODIMP BeginFlush() override { return E_UNEXPECTED; }
    STDMETHODIMP EndFlush() override { return E_UNEXPECTED; }
    STDMETHODIMP NewSegment(REFERENCE_TIME, REFERENCE_TIME, double) override { return E_UNEXPECTED; }

    STDMETHODIMP SetFormat(AM_MEDIA_TYPE* type) override;
    STDMETHODIMP GetFormat(AM_MEDIA_TYPE** type) override;
    STDMETHODIMP GetNumberOfCapabilities(int* count, int* size) override;
    STDMETHODIMP GetStreamCaps(int index, AM_MEDIA_TYPE** type, BYTE* caps) override;

    STDMETHODIMP Set(REFGUID, DWORD, LPVOID, DWORD, LPVOID, DWORD) override { return E_NOTIMPL; }
    STDMETHODIMP Get(REFGUID set, DWORD id, LPVOID, DWORD, LPVOID data, DWORD size, DWORD* returned) override;
    STDMETHODIMP QuerySupported(REFGUID set, DWORD id, DWORD* support) override;

private:
    HRESULT TryConnect(IPin* receiver, const Format& format, REFERENCE_TIME interval);
    void Stream(ComPtr<IMemInputPin> input, ComPtr<IMemAllocator> allocator, Format format, REFERENCE_TIME interval);

    Filter* owner_;
    std::vector<Format> formats_;
    Format selected_{1920, 1080, false};
    bool chosen_ = false;  // set through IAMStreamConfig
    REFERENCE_TIME interval_ = kDefaultInterval;
    ComPtr<IPin> peer_;
    ComPtr<IMemInputPin> input_;
    ComPtr<IMemAllocator> allocator_;
    Format connected_{1920, 1080, false};

    std::thread worker_;
    std::atomic<bool> exit_{false};
    std::mutex runMutex_;
    bool running_ = false;
    ComPtr<IReferenceClock> clock_;
    REFERENCE_TIME start_ = 0;
};

class Filter : public RuntimeClass<RuntimeClassFlags<ClassicCom>,
                   ChainInterfaces<IBaseFilter, IMediaFilter, IPersist>, IAMFilterMiscFlags> {
public:
    Filter() : pin_(this) {}

    std::recursive_mutex mutex;
    IFilterGraph* graph = nullptr;  // not referenced, as DirectShow requires
    FILTER_STATE state = State_Stopped;

    IPin* Pin() { return &pin_; }

    STDMETHODIMP GetClassID(CLSID* clsid) override {
        if (!clsid) return E_POINTER;
        *clsid = CLSID_LightCamSource;
        return S_OK;
    }
    STDMETHODIMP Stop() override {
        {
            std::lock_guard<std::recursive_mutex> lock(mutex);
            state = State_Stopped;
        }
        pin_.StopStreaming();  // joined without the filter lock
        return S_OK;
    }
    STDMETHODIMP Pause() override {
        std::lock_guard<std::recursive_mutex> lock(mutex);
        if (state == State_Stopped) {
            const HRESULT hr = pin_.StartStreaming();
            if (FAILED(hr)) return hr;
        }
        pin_.SetRunning(false, nullptr, 0);
        state = State_Paused;
        return S_OK;
    }
    STDMETHODIMP Run(REFERENCE_TIME start) override {
        std::lock_guard<std::recursive_mutex> lock(mutex);
        if (state == State_Stopped) {
            const HRESULT hr = pin_.StartStreaming();
            if (FAILED(hr)) return hr;
        }
        pin_.SetRunning(true, clock_.Get(), start);
        state = State_Running;
        return S_OK;
    }
    STDMETHODIMP GetState(DWORD, FILTER_STATE* out) override {
        if (!out) return E_POINTER;
        std::lock_guard<std::recursive_mutex> lock(mutex);
        *out = state;
        return state == State_Paused ? VFW_S_CANT_CUE : S_OK;  // live source
    }
    STDMETHODIMP SetSyncSource(IReferenceClock* clock) override {
        std::lock_guard<std::recursive_mutex> lock(mutex);
        clock_ = clock;
        return S_OK;
    }
    STDMETHODIMP GetSyncSource(IReferenceClock** clock) override {
        if (!clock) return E_POINTER;
        std::lock_guard<std::recursive_mutex> lock(mutex);
        return clock_.CopyTo(clock);
    }
    STDMETHODIMP EnumPins(IEnumPins** out) override {
        if (!out) return E_POINTER;
        auto e = Microsoft::WRL::Make<EnumOnePin>(Pin(), false);
        *out = e.Detach();
        return *out ? S_OK : E_OUTOFMEMORY;
    }
    STDMETHODIMP FindPin(LPCWSTR id, IPin** pin) override {
        if (!id || !pin) return E_POINTER;
        *pin = nullptr;
        if (wcscmp(id, L"Capture") != 0) return VFW_E_NOT_FOUND;
        *pin = Pin();
        (*pin)->AddRef();
        return S_OK;
    }
    STDMETHODIMP QueryFilterInfo(FILTER_INFO* info) override {
        if (!info) return E_POINTER;
        std::lock_guard<std::recursive_mutex> lock(mutex);
        wcsncpy_s(info->achName, name_.c_str(), _TRUNCATE);
        info->pGraph = graph;
        if (graph) graph->AddRef();
        return S_OK;
    }
    STDMETHODIMP JoinFilterGraph(IFilterGraph* newGraph, LPCWSTR name) override {
        std::lock_guard<std::recursive_mutex> lock(mutex);
        graph = newGraph;
        name_ = name ? name : L"";
        return S_OK;
    }
    STDMETHODIMP QueryVendorInfo(LPWSTR*) override { return E_NOTIMPL; }
    STDMETHODIMP_(ULONG) GetMiscFlags() override { return AM_FILTER_MISC_FLAGS_IS_SOURCE; }

private:
    std::wstring name_;
    ComPtr<IReferenceClock> clock_;
    OutputPin pin_;
};

OutputPin::OutputPin(Filter* owner) : owner_(owner) {
    // If the app is already sending portrait video, offer portrait formats first.
    SharedChannel channel;
    Frame frame;
    const bool portrait = channel.Open() && ReadFrame(channel.data(), frame) && frame.height > frame.width &&
                          GetTickCount64() < frame.timestampMs + kStaleAfterMs;
    formats_ = Formats(portrait);
    selected_ = formats_.front();
}

STDMETHODIMP OutputPin::QueryInterface(REFIID riid, void** object) {
    if (!object) return E_POINTER;
    if (riid == IID_IUnknown || riid == IID_IPin)
        *object = static_cast<IPin*>(this);
    else if (riid == IID_IAMStreamConfig)
        *object = static_cast<IAMStreamConfig*>(this);
    else if (riid == IID_IKsPropertySet)
        *object = static_cast<IKsPropertySet*>(this);
    else {
        *object = nullptr;
        return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
}
STDMETHODIMP_(ULONG) OutputPin::AddRef() { return owner_->AddRef(); }
STDMETHODIMP_(ULONG) OutputPin::Release() { return owner_->Release(); }

HRESULT OutputPin::TryConnect(IPin* receiver, const Format& format, REFERENCE_TIME interval) {
    AM_MEDIA_TYPE type{};
    if (!FillType(format, interval, type)) return E_OUTOFMEMORY;
    peer_ = receiver;
    connected_ = format;
    HRESULT hr = receiver->ReceiveConnection(static_cast<IPin*>(this), &type);
    ClearType(type);
    if (FAILED(hr)) {
        peer_.Reset();
        return hr;
    }
    ComPtr<IMemInputPin> input;
    ComPtr<IMemAllocator> allocator;
    hr = receiver->QueryInterface(IID_PPV_ARGS(&input));
    if (SUCCEEDED(hr)) {
        if (FAILED(input->GetAllocator(&allocator)))
            hr = CoCreateInstance(CLSID_MemoryAllocator, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&allocator));
    }
    if (SUCCEEDED(hr)) {
        ALLOCATOR_PROPERTIES request{}, actual{};
        input->GetAllocatorRequirements(&request);  // optional
        if (request.cBuffers < 4) request.cBuffers = 4;
        if (request.cbBuffer < static_cast<long>(format.Bytes())) request.cbBuffer = format.Bytes();
        if (request.cbAlign < 1) request.cbAlign = 1;
        hr = allocator->SetProperties(&request, &actual);
        if (SUCCEEDED(hr) && actual.cbBuffer < static_cast<long>(format.Bytes())) hr = E_FAIL;
        if (SUCCEEDED(hr)) hr = input->NotifyAllocator(allocator.Get(), FALSE);
    }
    if (FAILED(hr)) {
        receiver->Disconnect();
        peer_.Reset();
        return hr;
    }
    input_ = input;
    allocator_ = allocator;
    interval_ = interval;
    return S_OK;
}

STDMETHODIMP OutputPin::Connect(IPin* receiver, const AM_MEDIA_TYPE* wanted) {
    if (!receiver) return E_POINTER;
    std::lock_guard<std::recursive_mutex> lock(owner_->mutex);
    if (peer_) return VFW_E_ALREADY_CONNECTED;
    if (owner_->state != State_Stopped) return VFW_E_NOT_STOPPED;

    Format exact{};
    REFERENCE_TIME interval = interval_;
    if (wanted && ParseType(*wanted, exact, interval))
        return SUCCEEDED(TryConnect(receiver, exact, interval)) ? S_OK : VFW_E_NO_ACCEPTABLE_TYPES;

    std::vector<Format> candidates;
    if (chosen_) candidates.push_back(selected_);
    else candidates = formats_;
    for (const Format& f : candidates) {
        if (wanted) {  // partial type: GUID_NULL is a wildcard
            if (wanted->majortype != GUID_NULL && wanted->majortype != MEDIATYPE_Video) break;
            const GUID subtype = f.yuy2 ? MEDIASUBTYPE_YUY2 : MEDIASUBTYPE_NV12;
            if (wanted->subtype != GUID_NULL && wanted->subtype != subtype) continue;
            if (wanted->formattype != GUID_NULL && wanted->cbFormat) break;  // full type we do not offer
        }
        if (SUCCEEDED(TryConnect(receiver, f, interval_))) return S_OK;
    }
    return VFW_E_NO_ACCEPTABLE_TYPES;
}

STDMETHODIMP OutputPin::Disconnect() {
    std::lock_guard<std::recursive_mutex> lock(owner_->mutex);
    if (owner_->state != State_Stopped) return VFW_E_NOT_STOPPED;
    if (!peer_) return S_FALSE;
    peer_.Reset();
    input_.Reset();
    allocator_.Reset();
    return S_OK;
}

STDMETHODIMP OutputPin::ConnectedTo(IPin** pin) {
    if (!pin) return E_POINTER;
    std::lock_guard<std::recursive_mutex> lock(owner_->mutex);
    if (!peer_) {
        *pin = nullptr;
        return VFW_E_NOT_CONNECTED;
    }
    return peer_.CopyTo(pin);
}

STDMETHODIMP OutputPin::ConnectionMediaType(AM_MEDIA_TYPE* type) {
    if (!type) return E_POINTER;
    std::lock_guard<std::recursive_mutex> lock(owner_->mutex);
    if (!peer_) {
        *type = {};
        return VFW_E_NOT_CONNECTED;
    }
    return FillType(connected_, interval_, *type) ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP OutputPin::QueryPinInfo(PIN_INFO* info) {
    if (!info) return E_POINTER;
    info->pFilter = owner_;
    owner_->AddRef();
    info->dir = PINDIR_OUTPUT;
    wcsncpy_s(info->achName, L"Capture", _TRUNCATE);
    return S_OK;
}

STDMETHODIMP OutputPin::QueryDirection(PIN_DIRECTION* direction) {
    if (!direction) return E_POINTER;
    *direction = PINDIR_OUTPUT;
    return S_OK;
}

STDMETHODIMP OutputPin::QueryId(LPWSTR* id) {
    if (!id) return E_POINTER;
    *id = static_cast<LPWSTR>(CoTaskMemAlloc(sizeof(L"Capture")));
    if (!*id) return E_OUTOFMEMORY;
    memcpy(*id, L"Capture", sizeof(L"Capture"));
    return S_OK;
}

STDMETHODIMP OutputPin::QueryAccept(const AM_MEDIA_TYPE* type) {
    Format f{};
    REFERENCE_TIME interval = 0;
    return type && ParseType(*type, f, interval) ? S_OK : S_FALSE;
}

STDMETHODIMP OutputPin::EnumMediaTypes(IEnumMediaTypes** out) {
    if (!out) return E_POINTER;
    std::lock_guard<std::recursive_mutex> lock(owner_->mutex);
    std::vector<Format> list;
    if (chosen_) list.push_back(selected_);
    for (const Format& f : formats_)
        if (!chosen_ || f.width != selected_.width || f.height != selected_.height || f.yuy2 != selected_.yuy2)
            list.push_back(f);
    auto e = Microsoft::WRL::Make<EnumTypes>(list, interval_, 0);
    *out = e.Detach();
    return *out ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP OutputPin::SetFormat(AM_MEDIA_TYPE* type) {
    std::lock_guard<std::recursive_mutex> lock(owner_->mutex);
    if (owner_->state != State_Stopped) return VFW_E_NOT_STOPPED;
    if (!type) {
        chosen_ = false;
        selected_ = formats_.front();
        interval_ = kDefaultInterval;
        return S_OK;
    }
    Format f{};
    REFERENCE_TIME interval = 0;
    if (!ParseType(*type, f, interval)) return VFW_E_INVALIDMEDIATYPE;
    if (peer_ && peer_->QueryAccept(type) != S_OK) return VFW_E_INVALIDMEDIATYPE;
    selected_ = f;
    interval_ = interval;
    chosen_ = true;
    if (peer_ && owner_->graph) return owner_->graph->Reconnect(static_cast<IPin*>(this));
    return S_OK;
}

STDMETHODIMP OutputPin::GetFormat(AM_MEDIA_TYPE** type) {
    if (!type) return E_POINTER;
    std::lock_guard<std::recursive_mutex> lock(owner_->mutex);
    *type = NewType(peer_ && !chosen_ ? connected_ : selected_, interval_);
    return *type ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP OutputPin::GetNumberOfCapabilities(int* count, int* size) {
    if (!count || !size) return E_POINTER;
    *count = static_cast<int>(formats_.size());
    *size = sizeof(VIDEO_STREAM_CONFIG_CAPS);
    return S_OK;
}

STDMETHODIMP OutputPin::GetStreamCaps(int index, AM_MEDIA_TYPE** type, BYTE* caps) {
    if (!type || !caps) return E_POINTER;
    if (index < 0) return E_INVALIDARG;
    if (index >= static_cast<int>(formats_.size())) return S_FALSE;
    const Format f = formats_[index];
    *type = NewType(f, kDefaultInterval);
    if (!*type) return E_OUTOFMEMORY;
    auto* c = reinterpret_cast<VIDEO_STREAM_CONFIG_CAPS*>(caps);
    *c = {};
    c->guid = FORMAT_VideoInfo;
    const SIZE size{static_cast<LONG>(f.width), static_cast<LONG>(f.height)};
    c->InputSize = c->MinCroppingSize = c->MaxCroppingSize = c->MinOutputSize = c->MaxOutputSize = size;
    c->CropGranularityX = c->CropGranularityY = c->OutputGranularityX = c->OutputGranularityY = 1;
    c->MinFrameInterval = kMinInterval;
    c->MaxFrameInterval = kMaxInterval;
    c->MinBitsPerSecond = static_cast<LONG>(static_cast<uint64_t>(f.Bytes()) * 8 * 15);
    c->MaxBitsPerSecond = static_cast<LONG>(static_cast<uint64_t>(f.Bytes()) * 8 * 60 > 0x7FFFFFFF
                                                ? 0x7FFFFFFF
                                                : static_cast<uint64_t>(f.Bytes()) * 8 * 60);
    return S_OK;
}

STDMETHODIMP OutputPin::Get(REFGUID set, DWORD id, LPVOID, DWORD, LPVOID data, DWORD size, DWORD* returned) {
    if (set != AMPROPSETID_Pin) return E_PROP_SET_UNSUPPORTED;
    if (id != AMPROPERTY_PIN_CATEGORY) return E_PROP_ID_UNSUPPORTED;
    if (!data && !returned) return E_POINTER;
    if (returned) *returned = sizeof(GUID);
    if (!data) return S_OK;
    if (size < sizeof(GUID)) return E_UNEXPECTED;
    *static_cast<GUID*>(data) = PIN_CATEGORY_CAPTURE;
    return S_OK;
}

STDMETHODIMP OutputPin::QuerySupported(REFGUID set, DWORD id, DWORD* support) {
    if (set != AMPROPSETID_Pin) return E_PROP_SET_UNSUPPORTED;
    if (id != AMPROPERTY_PIN_CATEGORY) return E_PROP_ID_UNSUPPORTED;
    if (support) *support = 1;  // KSPROPERTY_SUPPORT_GET
    return S_OK;
}

HRESULT OutputPin::StartStreaming() {
    if (!peer_ || worker_.joinable()) return S_OK;
    const HRESULT hr = allocator_->Commit();
    if (FAILED(hr)) return hr;
    exit_ = false;
    worker_ = std::thread(&OutputPin::Stream, this, input_, allocator_, connected_, interval_);
    return S_OK;
}

void OutputPin::StopStreaming() {
    SetRunning(false, nullptr, 0);
    if (!worker_.joinable()) return;
    exit_ = true;
    if (allocator_) allocator_->Decommit();  // releases a blocked GetBuffer
    worker_.join();
}

void OutputPin::SetRunning(bool running, IReferenceClock* clock, REFERENCE_TIME start) {
    std::lock_guard<std::mutex> lock(runMutex_);
    running_ = running;
    clock_ = clock;
    start_ = start;
}

void OutputPin::Stream(ComPtr<IMemInputPin> input, ComPtr<IMemAllocator> allocator, Format format,
                       REFERENCE_TIME interval) {
    using steady = std::chrono::steady_clock;
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    {
        SharedChannel channel;
        Presenter presenter;
        uint32_t pitch = format.width;
        const auto period = std::chrono::nanoseconds(interval * 100);
        auto next = steady::now();
        REFERENCE_TIME counted = 0;
        bool first = true;
        while (!exit_) {
            ComPtr<IReferenceClock> clock;
            REFERENCE_TIME start = 0;
            bool running = false;
            {
                std::lock_guard<std::mutex> lock(runMutex_);
                running = running_;
                clock = clock_;
                start = start_;
            }
            if (!running) {
                Sleep(5);
                next = steady::now();
                continue;
            }
            std::this_thread::sleep_until(next);
            next += period;
            if (next < steady::now()) next = steady::now();  // slow consumer: do not burst

            ComPtr<IMediaSample> sample;
            if (FAILED(allocator->GetBuffer(&sample, nullptr, nullptr, 0))) {
                Sleep(5);
                continue;
            }
            // A renderer may ask for padded rows by attaching a new media type.
            AM_MEDIA_TYPE* changed = nullptr;
            if (sample->GetMediaType(&changed) == S_OK && changed) {
                if (changed->formattype == FORMAT_VideoInfo && changed->cbFormat >= sizeof(VIDEOINFOHEADER)) {
                    const LONG width = reinterpret_cast<VIDEOINFOHEADER*>(changed->pbFormat)->bmiHeader.biWidth;
                    if (width >= static_cast<LONG>(format.width) && width <= 8192) pitch = width;
                }
                DeleteType(changed);
            }
            BYTE* data = nullptr;
            const size_t needed = static_cast<size_t>(pitch) * format.height * (format.yuy2 ? 4 : 3) / 2;
            if (FAILED(sample->GetPointer(&data)) || static_cast<size_t>(sample->GetSize()) < needed) continue;
            channel.Open();
            presenter.Render(channel.data(), GetTickCount64(), data, pitch, format.width, format.height, format.yuy2);

            REFERENCE_TIME begin = counted;
            REFERENCE_TIME now = 0;
            if (clock && SUCCEEDED(clock->GetTime(&now))) begin = now - start;
            REFERENCE_TIME end = begin + interval;
            counted = end;
            sample->SetTime(&begin, &end);
            sample->SetSyncPoint(TRUE);
            sample->SetDiscontinuity(first);
            sample->SetPreroll(FALSE);
            sample->SetActualDataLength(static_cast<long>(needed));
            first = false;
            input->Receive(sample.Get());
        }
    }
    if (SUCCEEDED(com)) CoUninitialize();
}

class Factory : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IClassFactory> {
public:
    STDMETHODIMP CreateInstance(IUnknown* outer, REFIID riid, void** object) override {
        if (!object) return E_POINTER;
        *object = nullptr;
        if (outer) return CLASS_E_NOAGGREGATION;
        auto filter = Microsoft::WRL::Make<Filter>();
        return filter ? filter->QueryInterface(riid, object) : E_OUTOFMEMORY;
    }
    STDMETHODIMP LockServer(BOOL) override { return S_OK; }
};

HMODULE g_module = nullptr;

LSTATUS SetValue(const std::wstring& key, const wchar_t* name, const wchar_t* value) {
    return RegSetKeyValueW(HKEY_LOCAL_MACHINE, key.c_str(), name, REG_SZ, value,
                           static_cast<DWORD>((wcslen(value) + 1) * sizeof(wchar_t)));
}

std::wstring ClassKey() { return std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + kClsidString; }

// Adds or removes the filter in the "video capture devices" category.
HRESULT Category(bool add) {
    const HRESULT com = CoInitialize(nullptr);
    HRESULT hr;
    {
        ComPtr<IFilterMapper2> mapper;
        hr = CoCreateInstance(CLSID_FilterMapper2, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&mapper));
        if (SUCCEEDED(hr) && add) {
            const REGPINTYPES types[] = {{&MEDIATYPE_Video, &MEDIASUBTYPE_NV12},
                                         {&MEDIATYPE_Video, &MEDIASUBTYPE_YUY2}};
            REGFILTERPINS pin{};
            pin.bOutput = TRUE;
            pin.nMediaTypes = 2;
            pin.lpMediaType = types;
            REGFILTER2 info{};
            info.dwVersion = 1;
            info.dwMerit = MERIT_DO_NOT_USE;
            info.cPins = 1;
            info.rgPins = &pin;
            hr = mapper->RegisterFilter(CLSID_LightCamSource, kCameraName, nullptr, &CLSID_VideoInputDeviceCategory,
                                        nullptr, &info);
        } else if (SUCCEEDED(hr)) {
            hr = mapper->UnregisterFilter(&CLSID_VideoInputDeviceCategory, nullptr, CLSID_LightCamSource);
        }
    }
    if (SUCCEEDED(com)) CoUninitialize();
    return hr;
}

}  // namespace
}  // namespace lightcam

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        lightcam::g_module = module;
        DisableThreadLibraryCalls(module);
    }
    return TRUE;
}

STDAPI DllGetClassObject(REFCLSID clsid, REFIID riid, LPVOID* object) {
    if (!object) return E_POINTER;
    *object = nullptr;
    if (clsid != lightcam::CLSID_LightCamSource) return CLASS_E_CLASSNOTAVAILABLE;
    auto factory = Microsoft::WRL::Make<lightcam::Factory>();
    return factory ? factory->QueryInterface(riid, object) : E_OUTOFMEMORY;
}

STDAPI DllCanUnloadNow() { return S_FALSE; }

STDAPI DllRegisterServer() {
    wchar_t path[MAX_PATH];
    const DWORD n = GetModuleFileNameW(lightcam::g_module, path, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return E_FAIL;
    const std::wstring key = lightcam::ClassKey();
    LSTATUS s = lightcam::SetValue(key, nullptr, lightcam::kCameraName);
    if (s == ERROR_SUCCESS) s = lightcam::SetValue(key + L"\\InprocServer32", nullptr, path);
    if (s == ERROR_SUCCESS) s = lightcam::SetValue(key + L"\\InprocServer32", L"ThreadingModel", L"Both");
    return s == ERROR_SUCCESS ? lightcam::Category(true) : HRESULT_FROM_WIN32(s);
}

STDAPI DllUnregisterServer() {
    const HRESULT hr = lightcam::Category(false);
    const LSTATUS s = RegDeleteTreeW(HKEY_LOCAL_MACHINE, lightcam::ClassKey().c_str());
    if (s != ERROR_SUCCESS && s != ERROR_FILE_NOT_FOUND) return HRESULT_FROM_WIN32(s);
    return hr;
}
