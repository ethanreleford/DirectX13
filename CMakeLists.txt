cmake_minimum_required(VERSION 3.15)
project(DirectX13Project LANGUAGES CXX)

# Set C++20 globally for the project
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Define the executable
add_executable(DirectX13 "DirectX13.cpp" "DirectX13.h" "d3dx12.h")

# Find Windows-specific libraries
# 'd3d12', 'dxgi', and 'd3dcompiler' are standard in the Windows SDK
find_library(D3D12_LIB d3d12 REQUIRED)
find_library(DXGI_LIB dxgi REQUIRED)
find_library(D3DCOMPILER_LIB d3dcompiler REQUIRED)

# Link the libraries to the target
target_link_libraries(DirectX13 PRIVATE 
    ${D3D12_LIB} 
    ${DXGI_LIB} 
    ${D3DCOMPILER_LIB}
)

# Copy shader.hlsl to the output directory so the .exe can find it
configure_file(shader.hlsl ${CMAKE_CURRENT_BINARY_DIR}/shader.hlsl COPYONLY)

# Optional: Ensure the Windows SDK headers are easily accessible
target_include_directories(DirectX13 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})