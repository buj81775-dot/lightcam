// Windows Graphics Capture of one monitor or window.
#pragma once
#include <windows.h>
#include <d3d11.h>
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <string>
#include <vector>

namespace lightcam {

struct Target {
    HMONITOR monitor = nullptr;
    HWND window = nullptr;
    std::wstring name;
};

std::vector<Target> ListMonitors();
std::vector<Target> ListWindows();

// Throws winrt::hresult_error on failure.
class ScreenCapture {
public:
    explicit ScreenCapture(const Target& target);
    ~ScreenCapture();
    // Converts the newest captured frame into `nv12`. Returns false if nothing new arrived.
    bool Grab(std::vector<uint8_t>& nv12, uint32_t width, uint32_t height);

private:
    winrt::com_ptr<ID3D11Device> device_;
    winrt::com_ptr<ID3D11DeviceContext> context_;
    winrt::com_ptr<ID3D11Texture2D> staging_;
    winrt::Windows::Graphics::DirectX::Direct3D11::IDirect3DDevice winrtDevice_{nullptr};
    winrt::Windows::Graphics::Capture::GraphicsCaptureItem item_{nullptr};
    winrt::Windows::Graphics::Capture::Direct3D11CaptureFramePool pool_{nullptr};
    winrt::Windows::Graphics::Capture::GraphicsCaptureSession session_{nullptr};
    winrt::Windows::Graphics::SizeInt32 size_{};
};

}  // namespace lightcam
