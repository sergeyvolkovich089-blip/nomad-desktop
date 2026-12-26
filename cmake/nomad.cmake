# Cross-building for Nomad (native C++ runtime, no libposix):
#   cmake -S . -B build-nomad -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/nomad.cmake \
#         -DNOMAD_SDK=<nomad>/out/common/sdk -DGIRAFFA_HOST_FLATC=<flatc of this machine>
# The compiler is the SDK's nomad-clang, which pins the Clang version.
set(CMAKE_SYSTEM_NAME Nomad)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES NOMAD_SDK)

if(NOT NOMAD_SDK AND DEFINED ENV{NOMAD_SDK})
    set(NOMAD_SDK "$ENV{NOMAD_SDK}")
endif()
if(NOT EXISTS "${NOMAD_SDK}/bin/nomad-clang")
    message(FATAL_ERROR "NOMAD_SDK must name the SDK (scripts/build.py sdk), got \"${NOMAD_SDK}\"")
endif()
set(NOMAD_SDK "${NOMAD_SDK}" CACHE PATH "Nomad SDK")

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}")
set(CMAKE_C_COMPILER "${NOMAD_SDK}/bin/nomad-clang" compile)
set(CMAKE_CXX_COMPILER "${NOMAD_SDK}/bin/nomad-clang" compile --cxx)

# Nothing of this machine: its libraries and headers are for another system.
set(CMAKE_FIND_ROOT_PATH "${NOMAD_SDK}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
set(CMAKE_DISABLE_FIND_PACKAGE_PkgConfig ON)
set(CMAKE_DISABLE_FIND_PACKAGE_Vulkan ON)
set(CMAKE_DISABLE_FIND_PACKAGE_OpenGL ON)
