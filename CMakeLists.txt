cmake_minimum_required(VERSION 3.20)

project(Sandbox_Environment LANGUAGES CXX)

add_library(sandbox_lib
    src/cli.cpp
)
target_include_directories(sandbox_lib PUBLIC include)

add_executable(sandbox
    src/main.cpp
)
target_link_libraries(sandbox PRIVATE sandbox_lib)

# Runs inside the new terminal window. start_terminal() looks for it next
# to the sandbox executable, so build it whenever sandbox is built.
add_executable(start_sandbox
    src/start_sandbox.cpp
)
add_dependencies(sandbox start_sandbox)
