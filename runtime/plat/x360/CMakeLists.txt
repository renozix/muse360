# Muse360 para Xbox 360: el juego y el programa de mediciones de M2. Se compila
# en Linux con el toolchain de xsdk; tools/build_x360.ps1 lo hace desde Windows a
# través de WSL:
#   cmake -S runtime/plat/x360 -B <carpeta> -G Ninja \
#     -DCMAKE_TOOLCHAIN_FILE=<xsdk>/cmake/xsdk.cmake -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake_minimum_required(VERSION 3.25)
project(muse360_x360 CXX)

find_package(Threads REQUIRED)

set(MUSE_RUNTIME "${CMAKE_CURRENT_SOURCE_DIR}/../..")
set(MUSE_SHADERS shaders/rect.vert shaders/rect.frag shaders/tex.vert shaders/tex.frag)

# El núcleo y la aplicación van aparte y como C++98: así el compilador de la
# consola comprueba la regla de «C++ conservador» en vez de darla por buena.
add_library(muse_core STATIC
	"${MUSE_RUNTIME}/core/muse_autoplay.cpp"
	"${MUSE_RUNTIME}/core/muse_clock.cpp"
	"${MUSE_RUNTIME}/core/muse_crc32.cpp"
	"${MUSE_RUNTIME}/core/muse_draw.cpp"
	"${MUSE_RUNTIME}/core/muse_game.cpp"
	"${MUSE_RUNTIME}/core/muse_judge.cpp"
	"${MUSE_RUNTIME}/core/muse_pack.cpp"
	"${MUSE_RUNTIME}/core/muse_text.cpp")
add_library(muse_app STATIC "${MUSE_RUNTIME}/app/main.cpp")
# Decodificador de DXT en la CPU: el programa de mediciones compara con él lo que dibuja la GPU.
add_library(muse_dxt STATIC "${MUSE_RUNTIME}/plat/common/plat_dxt.cpp")
foreach(library muse_core muse_app muse_dxt)
	set_target_properties(${library} PROPERTIES CXX_STANDARD 98 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS ON)
	target_compile_options(${library} PRIVATE -Wall -Wextra -Werror -fno-exceptions -fno-rtti)
endforeach()

# El registro dice con qué revisión de xsdk se compiló.
execute_process(COMMAND git -C "${XSDK_ROOT}" rev-parse --short HEAD
	OUTPUT_VARIABLE MUSE_XSDK_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT MUSE_XSDK_COMMIT)
	set(MUSE_XSDK_COMMIT "?")
endif()

# El juego: la aplicación común a todos los backends más el de la consola.
add_executable(muse360 plat_x360.cpp)
target_compile_features(muse360 PRIVATE cxx_std_23)
target_compile_options(muse360 PRIVATE -Wall -Wextra -Werror)
target_link_libraries(muse360 PRIVATE muse_app muse_core Threads::Threads)
# La consola no pasa argumentos: plat_x360.cpp los lee de un archivo antes de llamar al main común.
target_link_options(muse360 PRIVATE -Wl,--wrap=main)
# Escribe muse360_shaders.h con rect_vert, rect_frag, tex_vert y tex_frag.
xsdk_add_shaders(muse360 ${MUSE_SHADERS})
# La versión es la del proyecto; el XEX pide cuatro cifras.
file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/../../../VERSION" MUSE_VERSION LIMIT_COUNT 1)
xsdk_add_xex(muse360 TITLE_ID 0x54453336 NAME "Muse360" VERSION ${MUSE_VERSION}.0)

add_subdirectory(probe)
