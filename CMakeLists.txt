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

add_executable(abliterated
    main_linux.cpp
    ui/ui.cpp
    chat/session.cpp
    setup/setup.cpp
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

target_include_directories(abliterated PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/ui
    ${CMAKE_CURRENT_SOURCE_DIR}/backend/velo
    ${CMAKE_CURRENT_SOURCE_DIR}/backend/imgui
    ${CMAKE_CURRENT_SOURCE_DIR}/backend/warp
    ${CMAKE_CURRENT_SOURCE_DIR}/backend/platform
)

if(TARGET SDL2::SDL2)
    target_link_libraries(abliterated PRIVATE SDL2::SDL2 OpenGL::GL Threads::Threads)
else()
    target_link_libraries(abliterated PRIVATE ${SDL2_LIBRARIES} OpenGL::GL Threads::Threads)
endif()
