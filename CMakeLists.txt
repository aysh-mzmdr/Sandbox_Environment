cmake_minimum_required(VERSION 3.20)

project(Sandbox_Environment LANGUAGES CXX)

add_library(sandbox_lib
    src/hello.cpp
)
target_include_directories(sandbox_lib PUBLIC include)

add_executable(sandbox
    src/main.cpp
)
target_link_libraries(sandbox PRIVATE sandbox_lib)
