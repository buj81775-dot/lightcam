// Webcam capture through the Media Foundation source reader, on its own thread.
#pragma once
#include <windows.h>
#include <mfidl.h>
#include <wrl/client.h>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace lightcam {

std::vector<std::wstring> ListWebcams();

struct WebcamFrame {
    uint32_t width = 0;
    uint32_t height = 0;
    uint64_t timestampMs = 0;
    std::vector<uint8_t> bgra;  // top-down, tightly packed
};

class Webcam {
public:
    explicit Webcam(size_t index);  // index into ListWebcams()
    ~Webcam();
    // Copies the newest frame if it is newer than `frame`. Returns true if `frame` changed.
    bool Latest(WebcamFrame& frame);

private:
    void Run(size_t index);
    std::atomic<bool> exit_{false};
    std::mutex mutex_;
    WebcamFrame latest_;
    Microsoft::WRL::ComPtr<IMFMediaSource> source_;  // guarded by mutex_
    std::thread thread_;
};

}  // namespace lightcam
