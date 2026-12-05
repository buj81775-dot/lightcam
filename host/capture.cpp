#include "capture.h"

#include <dwmapi.h>
#include <dxgi.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>

#include "../core/bgra.h"

namespace lightcam {

using namespace winrt::Windows::Graphics::Capture;
using winrt::Windows::Graphics::DirectX::DirectXPixelFormat;
using winrt::Windows::Graphics::DirectX::Direct3D11::IDirect3DDevice;

std::vector<Target> ListMonitors() {
    std::vector<Target> out;
    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR monitor, HDC, LPRECT r, LPARAM p) -> BOOL {
            auto& list = *reinterpret_cast<std::vector<Target>*>(p);
            list.push_back({monitor, nullptr,
                            std::to_wstring(r->right - r->left) + L"x" + std::to_wstring(r->bottom - r->top)});
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&out));
    return out;
}

std::vector<Target> ListWindows() {
    std::vector<Target> out;
    EnumWindows(
        [](HWND window, LPARAM p) -> BOOL {
            if (!IsWindowVisible(window) || window == GetConsoleWindow()) return TRUE;
            if (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) return TRUE;
            DWORD cloaked = 0;
            DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
            wchar_t title[256];
            if (cloaked || GetWindowTextW(window, title, 256) == 0) return TRUE;
            reinterpret_cast<std::vector<Target>*>(p)->push_back({nullptr, window, title});
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&out));
    return out;
}

ScreenCapture::ScreenCapture(const Target& target) {
    if (!GraphicsCaptureSession::IsSupported())
        throw winrt::hresult_error(E_NOTIMPL, L"Windows Graphics Capture tidak didukung di perangkat ini");
    winrt::check_hresult(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                           D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                                           device_.put(), nullptr, context_.put()));
    auto dxgi = device_.as<IDXGIDevice>();
    winrt::com_ptr<::IInspectable> inspectable;
    winrt::check_hresult(CreateDirect3D11DeviceFromDXGIDevice(dxgi.get(), inspectable.put()));
    winrtDevice_ = inspectable.as<IDirect3DDevice>();

    auto factory = winrt::get_activation_factory<GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
    const auto iid = winrt::guid_of<IGraphicsCaptureItem>();
    if (target.window)
        winrt::check_hresult(factory->CreateForWindow(target.window, iid, winrt::put_abi(item_)));
    else
        winrt::check_hresult(factory->CreateForMonitor(target.monitor, iid, winrt::put_abi(item_)));

    size_ = item_.Size();
    pool_ = Direct3D11CaptureFramePool::CreateFreeThreaded(winrtDevice_, DirectXPixelFormat::B8G8R8A8UIntNormalized,
                                                           2, size_);
    session_ = pool_.CreateCaptureSession(item_);
    session_.StartCapture();
}

ScreenCapture::~ScreenCapture() {
    if (session_) session_.Close();
    if (pool_) pool_.Close();
}

bool ScreenCapture::Grab(std::vector<uint8_t>& nv12, uint32_t width, uint32_t height) {
    Direct3D11CaptureFrame frame{nullptr};
    while (auto next = pool_.TryGetNextFrame()) frame = next;  // keep only the newest
    if (!frame) return false;

    const auto content = frame.ContentSize();
    auto access = frame.Surface().as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
    winrt::com_ptr<ID3D11Texture2D> texture;
    winrt::check_hresult(access->GetInterface(winrt::guid_of<ID3D11Texture2D>(), texture.put_void()));
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);

    D3D11_TEXTURE2D_DESC have{};
    if (staging_) staging_->GetDesc(&have);
    if (!staging_ || have.Width != desc.Width || have.Height != desc.Height) {
        D3D11_TEXTURE2D_DESC s = desc;
        s.Usage = D3D11_USAGE_STAGING;
        s.BindFlags = 0;
        s.MiscFlags = 0;
        s.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        staging_ = nullptr;
        winrt::check_hresult(device_->CreateTexture2D(&s, nullptr, staging_.put()));
    }
    context_->CopyResource(staging_.get(), texture.get());

    const uint32_t w = content.Width > 0 && static_cast<UINT>(content.Width) < desc.Width ? content.Width : desc.Width;
    const uint32_t h =
        content.Height > 0 && static_cast<UINT>(content.Height) < desc.Height ? content.Height : desc.Height;
    D3D11_MAPPED_SUBRESOURCE map{};
    winrt::check_hresult(context_->Map(staging_.get(), 0, D3D11_MAP_READ, 0, &map));
    BgraToNv12Letterbox(static_cast<const uint8_t*>(map.pData), map.RowPitch, w, h, nv12, width, height);
    context_->Unmap(staging_.get(), 0);

    if (content.Width > 0 && content.Height > 0 && (content.Width != size_.Width || content.Height != size_.Height)) {
        size_ = content;
        frame = nullptr;
        pool_.Recreate(winrtDevice_, DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, size_);
    }
    return true;
}

}  // namespace lightcam
