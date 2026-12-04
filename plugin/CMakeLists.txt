# Claude (2026-11-16): сборка VST3-плагина TS-10 под Linux
#   cmake -S plugin -B build-vst -DCMAKE_BUILD_TYPE=Release [-DVST3_SDK_ROOT=/путь/к/vst3sdk]
#   cmake --build build-vst -j
# ПОЧЕМУ так: тот же способ, что у рабочего плагина ASR-10 (VST3 SDK 3.8 скачивается сам, лицензия MIT),
#   но без SDL: панель рисуем средствами VSTGUI.
# Зависимости Linux (Ubuntu/Debian): libx11-xcb-dev libxcb-util-dev libxcb-cursor-dev libxcb-xkb-dev
#   libxcb-keysyms1-dev libxkbcommon-dev libxkbcommon-x11-dev libcairo2-dev libpango1.0-dev
#   libfontconfig1-dev libfreetype-dev, шрифт DejaVu (fonts-dejavu-core)
cmake_minimum_required(VERSION 3.25)

set(SMTG_ENABLE_VST3_PLUGIN_EXAMPLES OFF CACHE BOOL "" FORCE)
option(SMTG_ENABLE_VST3_HOSTING_EXAMPLES "SDK hosting examples (editorhost для проверки окна)" OFF)
set(SMTG_CREATE_PLUGIN_LINK OFF CACHE BOOL "" FORCE)
set(SMTG_RUN_VST_VALIDATOR OFF CACHE BOOL "" FORCE)
set(VSTGUI_STANDALONE OFF CACHE BOOL "" FORCE)
set(VSTGUI_STANDALONE_EXAMPLES OFF CACHE BOOL "" FORCE)
set(VSTGUI_TOOLS OFF CACHE BOOL "" FORCE)
set(VSTGUI_DISABLE_UNITTESTS ON CACHE BOOL "" FORCE)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

# Арч (23.11.2026): VERSION 1.0.0 — Mike просил версию 1.0 (было 0.1.0); это поле попадает
#   в верхнюю строку "Version" moduleinfo.json, версия класса берётся из version.h
# Арч (27.11.2026): 1.0.0.1 — релиз зума+размера в проекте (Mike согласовал); синхронно с
#   version.h и README. 1.0.1.2 («1012») зарезервирован Майком за финалом проекта.
# Арч (04.12.2026): 1.0.0.2 — клик по щели дисковода = выбор файла; синхронно version.h/README.
project(ts10vst VERSION 1.0.0.2 LANGUAGES C CXX)
# Claude (2026-11-18): кросс-сборка под Windows (после project(): тулчейн читается там): moduleinfotool.exe на Linux не запустить — шаг SDK выключаем,
#   moduleinfo.json делаем отдельно под Wine (см. README, раздел Windows)
if(CMAKE_CROSSCOMPILING)
  set(SMTG_CREATE_MODULE_INFO OFF CACHE BOOL "" FORCE)
endif()
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
include(FetchContent)

# Арч (23.11.2026): MinGW-only. В vstgui4/uidescription-scripting/tiny-js (TinyJS.h) не подключён
#   <cstdint>: MSVC и clang подтягивают его косвенно, MinGW GCC 13 — нет, сборка падает на int64_t.
#   Файлы SDK не правим (конвенция Клода) — форсим include компиляторской опцией для подпроекта SDK.
#   ЧТО ПРОБОВАЛИ: латать TinyJS.h — нельзя, SDK общий с Linux-сборкой.
if(MINGW)
  add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-include> $<$<COMPILE_LANGUAGE:CXX>:cstdint>)
endif()

set(VST3_SDK_ROOT "" CACHE PATH "Local copy of the VST3 SDK (empty = download)")
if(VST3_SDK_ROOT STREQUAL "")
  FetchContent_Declare(vst3sdk
    GIT_REPOSITORY https://github.com/steinbergmedia/vst3sdk.git
    GIT_TAG v3.8.0_build_66
    GIT_SHALLOW TRUE
    GIT_SUBMODULES base cmake pluginterfaces public.sdk vstgui4)
  FetchContent_MakeAvailable(vst3sdk)
else()
  set(vst3sdk_SOURCE_DIR ${VST3_SDK_ROOT})
  add_subdirectory(${vst3sdk_SOURCE_DIR} ${PROJECT_BINARY_DIR}/vst3sdk)
endif()
set(SMTG_VSTGUI_ROOT "${vst3sdk_SOURCE_DIR}")
smtg_enable_vst3_sdk()
# Claude (2026-11-18): SDK всегда добавляет vstgui_standalone, а исходники для него описаны только под MSVC/Linux —
#   под MinGW CMake падает «No SOURCES given». Плагину он не нужен: даём пустой файл, SDK не трогаем.
if(MINGW AND TARGET vstgui_standalone)
  file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/mingw_empty.cpp "// Claude: заглушка для vstgui_standalone под MinGW\n")
  target_sources(vstgui_standalone PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/mingw_empty.cpp)
endif()
# Claude (2026-11-18): ещё три места SDK, которые MinGW не собирает — обходим снаружи, файлы SDK не правим:
#   1) win32taskexecutor.cpp построен на ppltasks.h (только MSVC) → вместо него наш mingw/win32taskexecutor_mingw.cpp;
#   2) свои шрифты VSTGUI (dwrite_3, GetMatchingFonts — другая сигнатура в заголовках MinGW) → выключены, не нужны;
#   3) dataexchange.cpp зовёт std::aligned_alloc (в Windows нет) → не собираем, плагин им не пользуется.
if(MINGW)
  set(vg ${vst3sdk_SOURCE_DIR}/vstgui4/vstgui/lib/platform/win32)
  set_source_files_properties(${vg}/win32taskexecutor.cpp TARGET_DIRECTORY vstgui PROPERTIES HEADER_FILE_ONLY ON)
  target_sources(vstgui PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/mingw/win32taskexecutor_mingw.cpp)
  set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/mingw/win32taskexecutor_mingw.cpp TARGET_DIRECTORY vstgui
    PROPERTIES INCLUDE_DIRECTORIES ${vst3sdk_SOURCE_DIR}/vstgui4)
  target_compile_definitions(vstgui PRIVATE VSTGUI_WIN32_CUSTOMFONT_SUPPORT=0)
  set_source_files_properties(${vst3sdk_SOURCE_DIR}/public.sdk/source/vst/utility/dataexchange.cpp
    TARGET_DIRECTORY sdk PROPERTIES HEADER_FILE_ONLY ON)
  # 6) валидатор SDK под MinGW собирается как оконное приложение (ищет WinMain) — делаем консольным (для проверки под Wine)
  if(TARGET validator)
    set_target_properties(validator PROPERTIES WIN32_EXECUTABLE OFF)
    target_link_options(validator PRIVATE -mconsole -municode -static -static-libgcc -static-libstdc++)   # wmain → -municode
  endif()
  #   4) win32directcomposition.cpp: нет IDCompositionVisual3 → заглушка mingw/vstgui_dcomp_compat.h (см. внутри);
  #   5) win32frame.cpp: std::wstring_convert без #include <codecvt> (MSVC подтягивает сам) → подключаем.
  set_source_files_properties(${vg}/win32directcomposition.cpp TARGET_DIRECTORY vstgui PROPERTIES
    COMPILE_OPTIONS "-include;${CMAKE_CURRENT_SOURCE_DIR}/mingw/vstgui_dcomp_compat.h")
  set_source_files_properties(${vg}/win32frame.cpp TARGET_DIRECTORY vstgui PROPERTIES
    COMPILE_OPTIONS "-include;codecvt;-include;locale")
endif()

# ядро эмулятора (то же, что у консольной версии)
set(EMU ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_library(ts10core_pic STATIC
  ${EMU}/musashi/m68kcpu.c ${EMU}/musashi/m68kops.c ${EMU}/musashi/m68kdasm.c ${EMU}/musashi/softfloat/softfloat.c
  ${EMU}/src/ts10.cpp ${EMU}/src/fdc.cpp ${EMU}/src/duart.cpp ${EMU}/src/es5506.cpp ${EMU}/src/es5510.cpp)
target_include_directories(ts10core_pic PUBLIC ${EMU}/src ${EMU}/musashi ${EMU}/musashi/softfloat)
set_target_properties(ts10core_pic PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Claude (2026-11-18): при кросс-сборке с Linux не ставим иконку на папку бандла: SDK зовёт Windows-команду
#   attrib, которой тут нет (на работу плагина иконка папки не влияет). Функцию SDK переопределяем пустой —
#   в CMake действует последнее определение. ОТКЛОНЕНО: SMTG_PACKAGE_ICON_PATH "" — SDK подставляет свою иконку.
if(WIN32 AND CMAKE_CROSSCOMPILING)
  function(smtg_target_add_folder_icon target icon)
  endfunction()
endif()
set(target TS10)
smtg_add_vst3plugin(${target}
  source/ts_plugin.cpp source/ts_plugin.h
  source/ts_engine.cpp source/ts_engine.h
  source/ts_editor.cpp source/ts_editor.h
  source/version.h
  ${vst3sdk_SOURCE_DIR}/public.sdk/source/vst/vstsinglecomponenteffect.cpp
  ${vst3sdk_SOURCE_DIR}/public.sdk/source/vst/vstguieditor.cpp)
target_include_directories(${target} PRIVATE source ${EMU}/src)
target_link_libraries(${target} PRIVATE sdk vstgui_support ts10core_pic ${CMAKE_DL_LIBS})
# Claude (2026-11-18): Windows (кросс-сборка MinGW-w64, см. cmake/mingw-w64.cmake):
#   shell32/ole32 — папка %APPDATA% (SHGetKnownFolderPath, CoTaskMemFree);
#   -static — libgcc/libstdc++/winpthread внутрь DLL, чтобы у Mike не просило лишних DLL рядом с плагином.
if(WIN32)
  target_link_libraries(${target} PRIVATE shell32 ole32)
  # Claude (2026-11-18): системные библиотеки VSTGUI; MSVC берёт их по #pragma comment(lib), MinGW её не понимает.
  #   Привязаны к самой цели vstgui, чтобы в командной строке компоновщика стояли ПОСЛЕ libvstgui.a
  #   (MinGW ищет символы слева направо; на ${target} они оказывались раньше и не находились).
  if(MINGW)
    target_link_libraries(vstgui PUBLIC d2d1 dwrite windowscodecs shlwapi imm32 opengl32 d3d11 dxgi dcomp
      dwmapi comdlg32 oleaut32 ole32 shell32 uuid user32 gdi32 winmm version)
  endif()
  if(MINGW)
    target_link_options(${target} PRIVATE -static -static-libgcc -static-libstdc++)
  endif()
endif()

# ROM внутрь бандла, если лежат в roms/ (TS10.vst3/Contents/Resources/roms); иначе плагин ищет их в ~/.local/share/TS10emu/roms
file(GLOB rom_files ${EMU}/roms/*.bin)
if(rom_files)
  smtg_target_add_plugin_resources(${target} RESOURCES ${rom_files} OUTPUT_SUBDIRECTORY roms)
endif()

# Claude: офлайн-хост для проверки (cmake -DTS10_VST_TESTHOST=ON), рендерит плагин в WAV
option(TS10_VST_TESTHOST "Build the minimal offline test host" OFF)
# Claude (2026-11-18): minihost — и под Windows (module_win32; проверка звука под Wine), x11host — только Linux
if(TS10_VST_TESTHOST)
  if(WIN32)
    add_executable(minihost test/minihost.cpp ${vst3sdk_SOURCE_DIR}/public.sdk/source/vst/hosting/module_win32.cpp)
    target_link_libraries(minihost PRIVATE sdk_hosting)
    if(MINGW)
      target_link_options(minihost PRIVATE -static -static-libgcc -static-libstdc++)
    endif()
    # Claude (2026-11-18): winhost — открыть окно плагина под Windows/Wine и снять BMP
    add_executable(winhost test/winhost.cpp ${vst3sdk_SOURCE_DIR}/public.sdk/source/vst/hosting/module_win32.cpp)
    target_link_libraries(winhost PRIVATE sdk_hosting gdi32 user32)
    if(MINGW)
      target_link_options(winhost PRIVATE -static -static-libgcc -static-libstdc++)
    endif()
  else()
    add_executable(minihost test/minihost.cpp ${vst3sdk_SOURCE_DIR}/public.sdk/source/vst/hosting/module_linux.cpp)
    target_link_libraries(minihost PRIVATE sdk_hosting ${CMAKE_DL_LIBS})
  endif()
endif()
if(TS10_VST_TESTHOST AND UNIX)
  # Claude: x11host — открыть окно плагина без DAW (для скриншотов и проверки GUI)
  add_executable(x11host test/x11host.cpp ${vst3sdk_SOURCE_DIR}/public.sdk/source/vst/hosting/module_linux.cpp)
  target_link_libraries(x11host PRIVATE sdk_hosting X11 ${CMAKE_DL_LIBS})
endif()
