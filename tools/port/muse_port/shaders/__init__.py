"""Del sombreador compilado para Direct3D 11 al microcódigo de la consola.

    extract     lee los Shader de la copia del juego: propiedades, pases, estados y programas DXBC
    dxbc        lee un programa DXBC
    translate   lo pasa a GLSL
    compile     lo compila con xsdk, en Linux
    check       ejecuta los dos en simuladores y compara lo que sale, en Linux
    interpret   el simulador de DXBC que usa check
    pack        lo junta todo en shaders.bin, la biblioteca que lee engine/xenos/xenos_shader.cpp
"""
