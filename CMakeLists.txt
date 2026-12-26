cmake_minimum_required(VERSION 3.24)

project(GiraffaDesktop
    VERSION 0.1.0
    LANGUAGES C CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(GiraffaHelpers)

# Регистр букв (to_upper и т. п.): Boost.Locale либо своя таблица Unicode.
if(NOMAD)
    option(GIRAFFA_USE_BOOST_LOCALE "Case conversion by Boost.Locale" OFF)
else()
    option(GIRAFFA_USE_BOOST_LOCALE "Case conversion by Boost.Locale" ON)
endif()

# Сторонние библиотеки
add_subdirectory(extern)

# ASan + UBSan для собственного кода (используется tools/ci.sh --full)
option(GIRAFFA_SANITIZE "Build GiraffaDesktop with AddressSanitizer + UBSan" OFF)
if(GIRAFFA_SANITIZE AND NOT MSVC)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer
                        -fno-sanitize-recover=undefined)
    add_link_options(-fsanitize=address,undefined)
endif()

# Модули проекта
add_subdirectory(shared)
add_subdirectory(toolkit)
add_subdirectory(display)
if(NOT NOMAD)  # приложениям нужен транспорт до композитора, на Nomad его пока нет
    add_subdirectory(examples)
endif()

option(GIRAFFA_BUILD_TESTS "Build GiraffaDesktop tests" ON)
if(GIRAFFA_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
