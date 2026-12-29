# Programa de mediciones para Xbox 360 (hito M2). Lo incluye ../CMakeLists.txt,
# que define el núcleo (muse_core), el decodificador (muse_dxt) y MUSE_XSDK_COMMIT.
add_executable(muse360_probe
	probe_main.cpp
	probe_util.cpp
	probe_gfx.cpp
	probe_input.cpp
	probe_audio.cpp
	probe_core.cpp
	probe_files.cpp
	probe_pace.cpp
	probe_sync.cpp)
target_compile_features(muse360_probe PRIVATE cxx_std_23)
target_compile_options(muse360_probe PRIVATE -Wall -Wextra -Werror)
target_link_libraries(muse360_probe PRIVATE muse_dxt muse_core Threads::Threads)
# Escribe muse360_probe_shaders.h con rect_vert, rect_frag, tex_vert y tex_frag.
xsdk_add_shaders(muse360_probe ../shaders/rect.vert ../shaders/rect.frag ../shaders/tex.vert ../shaders/tex.frag)
xsdk_add_xex(muse360_probe TITLE_ID 0x54333630 NAME "Muse360 probe" VERSION 0.3.1.0)
target_compile_definitions(muse360_probe PRIVATE PROBE_XSDK_COMMIT="${MUSE_XSDK_COMMIT}")
