cmake_minimum_required(VERSION 3.20)
project(muse360 LANGUAGES CXX)

# El núcleo evita a propósito todo lo posterior a C++03 (ver docs/ARCHITECTURE.md).
# MSVC no tiene un modo C++03, así que esa regla la vigila tests/runtime/test_core_rules.py.
set(CMAKE_CXX_STANDARD 14)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    # Biblioteca de C++ dentro del programa: así corre en un Windows sin el paquete de Visual C++.
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    # El núcleo no usa excepciones: se quita el /EHsc que CMake pone por defecto.
    string(REPLACE "/EHsc" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
    add_compile_options(/W4 /WX /utf-8 /permissive- /EHs-c- /GR-)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS _HAS_EXCEPTIONS=0)
else()
    add_compile_options(-Wall -Wextra -Werror -fno-exceptions -fno-rtti)
endif()

add_library(musecore STATIC
    core/muse_autoplay.cpp
    core/muse_clock.cpp
    core/muse_crc32.cpp
    core/muse_draw.cpp
    core/muse_game.cpp
    core/muse_judge.cpp
    core/muse_pack.cpp
    core/muse_text.cpp
)

add_library(museplat_null STATIC
    plat/common/plat_dxt.cpp
    plat/common/plat_stdio.cpp
    plat/null/plat_null.cpp
)

# Aplicación sin ventana: tiempo simulado, para pruebas y verificación por lotes.
add_executable(muse360_headless app/main.cpp)
target_link_libraries(muse360_headless PRIVATE musecore museplat_null)

if(WIN32)
    add_library(museplat_pc STATIC
        plat/common/plat_dxt.cpp
        plat/common/plat_stdio.cpp
        plat/pc/plat_pc.cpp
    )
    target_link_libraries(museplat_pc PUBLIC d3d11 dxgi d3dcompiler xaudio2 xinput winmm ole32 user32)
    add_executable(muse360 app/main.cpp)
    target_link_libraries(muse360 PRIVATE musecore museplat_pc)
endif()

enable_testing()
add_subdirectory(../tests/runtime tests)
