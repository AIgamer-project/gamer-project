cmake_minimum_required(VERSION 3.21)

project(MaaMcp VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(MAA_FRAMEWORK_INCLUDE_DIR
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/MaaFramework/include"
    CACHE PATH "Directory containing MaaFramework/MaaAPI.h")

option(MAA_MCP_BUILD_MOCK "Build the mock MaaFramework library used by tests" ON)

add_executable(
    maa_mcp_server
    src/main.cpp
    src/maa_api.cpp
    src/mcp_server.cpp
    src/mcp_tools.cpp
    src/emulator.cpp
    src/asset_pipeline.cpp
    src/asset_registry.cpp
    src/progressive.cpp)

target_include_directories(
    maa_mcp_server
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include" "${MAA_FRAMEWORK_INCLUDE_DIR}")

target_compile_features(maa_mcp_server PRIVATE cxx_std_20)

find_package(Threads REQUIRED)
target_link_libraries(maa_mcp_server PRIVATE Threads::Threads)

if(WIN32)
    target_link_libraries(maa_mcp_server PRIVATE kernel32)
endif()

if(MSVC)
    target_compile_options(maa_mcp_server PRIVATE /W4 /utf-8)
else()
    target_compile_options(maa_mcp_server PRIVATE -Wall -Wextra)
endif()

if(MAA_MCP_BUILD_MOCK)
    add_library(maa_mcp_mock_framework SHARED tests/mock_maa.cpp)
    target_include_directories(
        maa_mcp_mock_framework PRIVATE "${MAA_FRAMEWORK_INCLUDE_DIR}")
    set_target_properties(
        maa_mcp_mock_framework PROPERTIES OUTPUT_NAME MaaFramework)
endif()

install(TARGETS maa_mcp_server RUNTIME DESTINATION bin)
install(DIRECTORY config/ DESTINATION config)
