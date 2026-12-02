cmake_minimum_required(VERSION 3.16)
project(abliterated LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

find_package(SDL2 REQUIRED)
find_package(OpenGL REQUIRED)
find_package(Threads REQUIRED)
find_package(Freetype REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(HarfBuzz REQUIRED IMPORTED_TARGET harfbuzz)
pkg_check_modules(Fribidi REQUIRED IMPORTED_TARGET fribidi)
pkg_check_modules(X11 REQUIRED IMPORTED_TARGET x11)

add_executable(abliterated
    main_linux.cpp
    src/i18n_helper.cpp
    src/ime_sdl.cpp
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
    backend/imgui/imgui_impl_sdl2.cpp
    backend/imgui/imgui_impl_opengl3.cpp
)

target_compile_definitions(abliterated PRIVATE ABLITERATED_I18N IMGUI_USE_WCHAR32)

target_include_directories(abliterated PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/ui
    ${CMAKE_CURRENT_SOURCE_DIR}/backend/velo
    ${CMAKE_CURRENT_SOURCE_DIR}/backend/imgui
    ${CMAKE_CURRENT_SOURCE_DIR}/backend/text
    ${CMAKE_CURRENT_SOURCE_DIR}/backend/warp
    ${CMAKE_CURRENT_SOURCE_DIR}/backend/platform
)

target_link_libraries(abliterated PRIVATE
    Freetype::Freetype
    PkgConfig::HarfBuzz
    PkgConfig::Fribidi
    PkgConfig::X11
)

if(TARGET SDL2::SDL2)
    target_link_libraries(abliterated PRIVATE SDL2::SDL2 OpenGL::GL Threads::Threads ${CMAKE_DL_LIBS})
else()
    target_link_libraries(abliterated PRIVATE ${SDL2_LIBRARIES} OpenGL::GL Threads::Threads ${CMAKE_DL_LIBS})
endif()

# Keep the shaping face next to the executable, independent of the working directory.
configure_file(assets/fonts/Vazirmatn-Regular.ttf
               ${CMAKE_CURRENT_BINARY_DIR}/Vazirmatn-Regular.ttf COPYONLY)

include(CTest)
if(BUILD_TESTING)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(NAME persian_text_and_input
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_i18n_tests.py
                    ${CMAKE_CURRENT_BINARY_DIR} ${CMAKE_CURRENT_BINARY_DIR}/i18n-test.ppm)
        add_test(NAME persian_ui
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_i18n_tests.py
                    ${CMAKE_CURRENT_BINARY_DIR} ${CMAKE_CURRENT_BINARY_DIR}/ui-i18n-test.ppm ui)
        set_tests_properties(persian_text_and_input persian_ui PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
    endif()
endif()
