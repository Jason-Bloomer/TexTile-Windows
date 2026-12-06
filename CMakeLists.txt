# Tiling Seam Inspector - Windows build (Visual Studio 2019+ or MinGW-w64).
#   cmake -S . -B build -A x64 && cmake --build build --config Release
cmake_minimum_required(VERSION 3.16)
project(TilingSeamInspector LANGUAGES C CXX)
if(NOT WIN32)
  message(FATAL_ERROR "The application is Windows-only. For the portable core, build tests/tsi_cli.cpp (see README).")
endif()
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(IMGUI third_party/imgui)
add_executable(TilingSeamInspector WIN32
  src/app/main.cpp src/app/gl.cpp src/app/viewport.cpp src/app/platform.cpp src/app/wic_io.cpp
  src/core/image_io.cpp src/core/seamfix.cpp
  third_party/jabmenu/jabmenu.c
  ${IMGUI}/imgui.cpp ${IMGUI}/imgui_draw.cpp ${IMGUI}/imgui_tables.cpp ${IMGUI}/imgui_widgets.cpp
  ${IMGUI}/backends/imgui_impl_win32.cpp ${IMGUI}/backends/imgui_impl_opengl3.cpp
  res/app.rc)
target_include_directories(TilingSeamInspector PRIVATE src ${IMGUI} third_party/stb third_party/jabmenu)
target_compile_definitions(TilingSeamInspector PRIVATE UNICODE _UNICODE NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_link_libraries(TilingSeamInspector PRIVATE opengl32 gdi32 user32 shell32 advapi32 comdlg32 ole32 oleaut32
                      windowscodecs dwmapi imm32 uuid)
if(MSVC)
  target_compile_options(TilingSeamInspector PRIVATE /utf-8 /MP)
  set_property(TARGET TilingSeamInspector PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  # app.rc embeds its own manifest
  target_link_options(TilingSeamInspector PRIVATE /MANIFEST:NO)
else()
  target_compile_options(TilingSeamInspector PRIVATE -municode)
  target_link_options(TilingSeamInspector PRIVATE -municode -static -static-libgcc -static-libstdc++)
endif()
