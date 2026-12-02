cmake_minimum_required(VERSION 3.16)
project(abliterated LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Threads REQUIRED)
find_package(Freetype REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(HarfBuzz REQUIRED IMPORTED_TARGET harfbuzz)
pkg_check_modules(Fribidi REQUIRED IMPORTED_TARGET fribidi)
if(NOT WIN32)
    find_package(SDL2 REQUIRED)
    find_package(OpenGL REQUIRED)
    pkg_check_modules(X11 REQUIRED IMPORTED_TARGET x11)
endif()

set(COMMON_SOURCES
    src/i18n_helper.cpp
    ui/ui.cpp
    chat/session.cpp
    setup/setup.cpp
    backend/text/rtl.cpp
    backend/velo/velo_core.cpp
    backend/velo/velo_controls.cpp
    backend/velo/velo_widgets.cpp
    backend/warp/warp.cpp
    backend/platform/platform.cpp
    backend/imgui/imgui.cpp
    backend/imgui/imgui_draw.cpp
    backend/imgui/imgui_tables.cpp
    backend/imgui/imgui_widgets.cpp
)

if(WIN32)
    enable_language(RC)
    set(WINDOWS_SHARED_SOURCES ${COMMON_SOURCES})
    list(REMOVE_ITEM WINDOWS_SHARED_SOURCES ui/ui.cpp)
    add_library(windows_ui OBJECT ui/ui.cpp)
    add_library(windows_common OBJECT ${WINDOWS_SHARED_SOURCES}
        src/ime_win32.cpp backend/imgui/imgui_impl_win32.cpp backend/imgui/imgui_impl_dx11.cpp)
    add_executable(abliterated WIN32 main.cpp res/abliterated.rc)
    target_link_libraries(abliterated PRIVATE windows_common windows_ui)
else()
    add_executable(abliterated ${COMMON_SOURCES} main_linux.cpp src/ime_sdl.cpp src/native_composer.cpp src/window_sdl.cpp
        backend/imgui/imgui_impl_sdl2.cpp backend/imgui/imgui_impl_opengl3.cpp)
    configure_file(scripts/native_editor.py ${CMAKE_CURRENT_BINARY_DIR}/native_editor.py COPYONLY)
    configure_file(scripts/install_warp_linux.sh ${CMAKE_CURRENT_BINARY_DIR}/install_warp_linux.sh COPYONLY)
endif()

add_library(persian_dependencies INTERFACE)
target_compile_definitions(persian_dependencies INTERFACE ABLITERATED_I18N IMGUI_USE_WCHAR32)

target_include_directories(persian_dependencies INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/ui
    ${CMAKE_CURRENT_SOURCE_DIR}/backend/velo
    ${CMAKE_CURRENT_SOURCE_DIR}/backend/imgui
    ${CMAKE_CURRENT_SOURCE_DIR}/backend/text
    ${CMAKE_CURRENT_SOURCE_DIR}/backend/warp
    ${CMAKE_CURRENT_SOURCE_DIR}/backend/platform
)

target_link_libraries(persian_dependencies INTERFACE
    Freetype::Freetype
    PkgConfig::HarfBuzz
    PkgConfig::Fribidi
)

target_link_libraries(abliterated PRIVATE persian_dependencies)
if(WIN32)
    target_compile_definitions(persian_dependencies INTERFACE
        UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
    target_link_libraries(persian_dependencies INTERFACE
        d3d11 dxgi d3dcompiler user32 gdi32 shell32 dwmapi ole32 uuid
        windowscodecs winhttp imm32 ws2_32 Threads::Threads)
    target_link_libraries(windows_common PUBLIC persian_dependencies)
    target_link_libraries(windows_ui PUBLIC persian_dependencies)
    if(MINGW)
        target_link_options(abliterated PRIVATE -municode)
    endif()
    if(MSVC)
        target_compile_options(persian_dependencies INTERFACE /utf-8)
    endif()
    add_custom_command(TARGET abliterated POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/assets" "$<TARGET_FILE_DIR:abliterated>/assets"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/Vazirmatn-Regular.ttf"
            "$<TARGET_FILE_DIR:abliterated>/Vazirmatn-Regular.ttf")
else()
    target_link_libraries(abliterated PRIVATE PkgConfig::X11 OpenGL::GL Threads::Threads ${CMAKE_DL_LIBS})
    if(TARGET SDL2::SDL2)
        target_link_libraries(abliterated PRIVATE SDL2::SDL2)
    else()
        target_include_directories(abliterated PRIVATE ${SDL2_INCLUDE_DIRS})
        target_link_libraries(abliterated PRIVATE ${SDL2_LIBRARIES})
    endif()
endif()

# Keep the shaping face next to the executable, independent of the working directory.
configure_file(assets/fonts/Vazirmatn-Regular.ttf
               ${CMAKE_CURRENT_BINARY_DIR}/Vazirmatn-Regular.ttf COPYONLY)

include(CTest)
if(BUILD_TESTING)
    add_executable(warp_flow_tests tests/warp_flow_tests.cpp chat/session.cpp backend/platform/platform.cpp)
    target_link_libraries(warp_flow_tests PRIVATE persian_dependencies Threads::Threads)
    add_test(NAME warp_backend COMMAND warp_flow_tests)
    set_tests_properties(warp_backend PROPERTIES TIMEOUT 60)
    add_executable(session_protocol_tests tests/session_protocol_tests.cpp backend/platform/platform.cpp)
    target_link_libraries(session_protocol_tests PRIVATE persian_dependencies Threads::Threads)
    if(WIN32)
        target_sources(session_protocol_tests PRIVATE res/abliterated.rc)
        target_sources(warp_flow_tests PRIVATE res/abliterated.rc)
    endif()
    add_test(NAME agent_protocols COMMAND session_protocol_tests)
    set_tests_properties(agent_protocols PROPERTIES TIMEOUT 90)
endif()
if(BUILD_TESTING AND WIN32)
    add_executable(windows_i18n_tests tests/windows_i18n_tests.cpp res/abliterated.rc)
    target_link_libraries(windows_i18n_tests PRIVATE windows_common windows_ui)
    add_test(NAME windows_persian_input COMMAND windows_i18n_tests
        "${CMAKE_CURRENT_BINARY_DIR}/windows-persian.ppm")
    set_tests_properties(windows_persian_input PROPERTIES TIMEOUT 90)
    add_executable(shared_i18n_tests tests/i18n_tests.cpp)
    target_link_libraries(shared_i18n_tests PRIVATE windows_common)
    add_executable(prose_i18n_tests tests/prose_i18n_tests.cpp res/abliterated.rc)
    target_link_libraries(prose_i18n_tests PRIVATE windows_common)
    add_test(NAME persian_prose COMMAND prose_i18n_tests
        "${CMAKE_CURRENT_BINARY_DIR}/Vazirmatn-Regular.ttf" "${CMAKE_CURRENT_BINARY_DIR}/prose-persian.ppm")
    add_executable(shared_ui_tests tests/ui_i18n_tests.cpp res/abliterated.rc)
    target_link_libraries(shared_ui_tests PRIVATE windows_common)
    add_test(NAME persian_text_and_input COMMAND shared_i18n_tests
        "${CMAKE_CURRENT_BINARY_DIR}/Vazirmatn-Regular.ttf" "${CMAKE_CURRENT_BINARY_DIR}/shared-persian.ppm")
    add_test(NAME persian_real_ui COMMAND shared_ui_tests
        "${CMAKE_CURRENT_BINARY_DIR}/Vazirmatn-Regular.ttf" "${CMAKE_CURRENT_BINARY_DIR}/shared-ui.ppm")
    set_tests_properties(persian_text_and_input persian_real_ui persian_prose PROPERTIES TIMEOUT 90)
elseif(BUILD_TESTING)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(NAME persian_text_and_input
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_i18n_tests.py
                    ${CMAKE_CURRENT_BINARY_DIR} ${CMAKE_CURRENT_BINARY_DIR}/i18n-test.ppm)
        add_test(NAME persian_ui
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_i18n_tests.py
                    ${CMAKE_CURRENT_BINARY_DIR} ${CMAKE_CURRENT_BINARY_DIR}/ui-i18n-test.ppm ui)
        add_test(NAME persian_prose
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_i18n_tests.py
                    ${CMAKE_CURRENT_BINARY_DIR} ${CMAKE_CURRENT_BINARY_DIR}/prose-persian.ppm prose)
        set_tests_properties(persian_text_and_input persian_ui persian_prose PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
    endif()
endif()
