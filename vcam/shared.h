// Definitions shared by the camera filter DLL and the host program (Windows only).
#pragma once
#include <windows.h>
#include <sddl.h>
#include "../core/frame_channel.h"

namespace lightcam {

// {F3C6E5FB-BBBA-436E-AF41-EDC4C37BBFBC}
inline constexpr GUID CLSID_LightCamSource = {0xf3c6e5fb, 0xbbba, 0x436e, {0xaf, 0x41, 0xed, 0xc4, 0xc3, 0x7b, 0xbf, 0xbc}};
inline constexpr wchar_t kClsidString[] = L"{F3C6E5FB-BBBA-436E-AF41-EDC4C37BBFBC}";
inline constexpr wchar_t kCameraName[] = L"LightCam Studio Camera";
inline constexpr wchar_t kMappingName[] = L"Local\\LightCamStudio.Frames.v1";

// Whichever side starts first creates the mapping. The filter runs inside the consumer
// application, which may be elevated, so the label lets a normal-integrity host write to it.
class SharedChannel {
public:
    SharedChannel() = default;
    SharedChannel(const SharedChannel&) = delete;
    SharedChannel& operator=(const SharedChannel&) = delete;
    ~SharedChannel() {
        if (view_) UnmapViewOfFile(view_);
        if (handle_) CloseHandle(handle_);
    }

    bool Open() {
        if (view_) return true;
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, FALSE};
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
                L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;IU)S:(ML;;NW;;;ME)", SDDL_REVISION_1,
                &sa.lpSecurityDescriptor, nullptr))
            return false;
        handle_ = CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0,
                                     static_cast<DWORD>(kChannelBytes), kMappingName);
        LocalFree(sa.lpSecurityDescriptor);
        if (!handle_) return false;
        view_ = MapViewOfFile(handle_, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, kChannelBytes);
        if (!view_) {
            CloseHandle(handle_);
            handle_ = nullptr;
            return false;
        }
        InitChannel(view_);
        return true;
    }

    void* data() const { return view_; }

private:
    HANDLE handle_ = nullptr;
    void* view_ = nullptr;
};

}  // namespace lightcam
