# 替换你的 CMakeLists.txt 内容
cmake_minimum_required(VERSION 3.15)
project(OrbitCopy CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 补丁：解决 GCC 9 缺少头文件的问题
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    add_compile_options(-include tuple)
endif()

include_directories(external/ftxui/include external/clip)
add_subdirectory(external/ftxui)

# 编译 clip 静态库
add_library(clip_lib STATIC 
    external/clip/clip.cpp
    external/clip/clip_x11.cpp
)

add_executable(OrbitCopy src/main.cpp)

# 关键：添加 xcb-xfixes 链接
target_link_libraries(OrbitCopy PRIVATE 
    ftxui::screen 
    ftxui::dom 
    ftxui::component
    clip_lib
    pthread
    X11
    xcb
    xcb-xfixes
)