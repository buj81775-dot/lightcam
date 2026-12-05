cmake_minimum_required(VERSION 3.21)
cmake_policy(SET CMP0091 NEW)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")  # no VC++ redistributable needed
project(LightCamStudio VERSION 0.4.0 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

enable_testing()
find_package(Threads REQUIRED)
add_executable(core_tests tests/core_tests.cpp)
target_link_libraries(core_tests Threads::Threads)
add_test(NAME core COMMAND core_tests)

if(WIN32)
  add_compile_definitions(UNICODE _UNICODE NOMINMAX _WIN32_WINNT=0x0A00)
  set(DS_LIBS strmiids ole32 oleaut32 advapi32)

  add_library(lightcam_vcam SHARED vcam/filter.cpp vcam/lightcam_vcam.def)
  target_link_libraries(lightcam_vcam PRIVATE ${DS_LIBS})

  add_executable(lightcam_host host/main.cpp host/capture.cpp host/webcam.cpp)
  target_compile_definitions(lightcam_host PRIVATE _SILENCE_EXPERIMENTAL_COROUTINE_DEPRECATION_WARNINGS)
  target_link_libraries(lightcam_host PRIVATE ${DS_LIBS} d3d11 dxgi dwmapi runtimeobject mfplat mf mfreadwrite mfuuid)

  if(MSVC)
    target_compile_options(lightcam_vcam PRIVATE /W4 /utf-8)
    target_compile_options(lightcam_host PRIVATE /W4 /utf-8 /permissive- /EHsc)
  endif()
endif()
