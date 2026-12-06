#!/bin/sh
# Cross-compiles TilingSeamInspector.exe with MinGW-w64 (Linux/WSL/MSYS2). On Windows with
# Visual Studio, use CMakeLists.txt instead.
set -e
cd "$(dirname "$0")"
CXX=${CXX:-x86_64-w64-mingw32-g++-posix}
CC=${CC:-x86_64-w64-mingw32-gcc-posix}
WINDRES=${WINDRES:-x86_64-w64-mingw32-windres}
OUT=build/win
mkdir -p $OUT/obj
INC="-Isrc -Ithird_party/imgui -Ithird_party/stb -Ithird_party/jabmenu"
CXXFLAGS="-O2 -std=c++17 -municode -DUNICODE -D_UNICODE -DNOMINMAX $INC"

objs=""
build() { # src obj compiler flags
  if [ ! -f "$2" ] || [ "$1" -nt "$2" ]; then echo "  $1"; $3 $4 -c "$1" -o "$2"; fi
  objs="$objs $2"
}
for f in imgui imgui_draw imgui_tables imgui_widgets; do build third_party/imgui/$f.cpp $OUT/obj/$f.o "$CXX" "$CXXFLAGS"; done
build third_party/imgui/backends/imgui_impl_win32.cpp $OUT/obj/imgui_impl_win32.o "$CXX" "$CXXFLAGS"
build third_party/imgui/backends/imgui_impl_opengl3.cpp $OUT/obj/imgui_impl_opengl3.o "$CXX" "$CXXFLAGS"
build third_party/jabmenu/jabmenu.c $OUT/obj/jabmenu.o "$CC" "-O2 -municode -DUNICODE -D_UNICODE"
build src/core/image_io.cpp $OUT/obj/image_io.o "$CXX" "$CXXFLAGS -Wall"
build src/core/seamfix.cpp $OUT/obj/seamfix.o "$CXX" "$CXXFLAGS -Wall -Wextra"
for f in main gl viewport platform wic_io; do build src/app/$f.cpp $OUT/obj/$f.o "$CXX" "$CXXFLAGS -Wall"; done
(cd res && $WINDRES -O coff app.rc -o ../$OUT/obj/app_res.o)
objs="$objs $OUT/obj/app_res.o"
$CXX -O2 -municode -mwindows -static -static-libgcc -static-libstdc++ -o $OUT/TilingSeamInspector.exe $objs \
    -lopengl32 -lgdi32 -luser32 -lshell32 -ladvapi32 -lcomdlg32 -lole32 -loleaut32 -lwindowscodecs -ldwmapi -limm32 -luuid
x86_64-w64-mingw32-strip $OUT/TilingSeamInspector.exe 2>/dev/null || true
echo "built $OUT/TilingSeamInspector.exe"
