# Pruebas del runtime. Todo el contenido es sintético y se genera en memoria.
add_executable(muse_tests
    packgen.cpp
    test_autoplay.cpp
    test_core.cpp
    test_game.cpp
    test_judge.cpp
    test_main.cpp
    test_pack.cpp
)
target_link_libraries(muse_tests PRIVATE musecore museplat_null)
add_test(NAME muse_tests COMMAND muse_tests)
