// Arnés mínimo de pruebas: registro de casos y comprobaciones que no abortan.
#ifndef MUSE_TEST_H
#define MUSE_TEST_H

#include <stdio.h>

struct MuseTestCase {
    const char* name;
    void (*run)();
    MuseTestCase* next;
};

MuseTestCase*& muse_test_list();
int& muse_test_failures();

struct MuseTestRegistrar {
    MuseTestCase test;
    MuseTestRegistrar(const char* name, void (*run)())
    {
        test.name = name;
        test.run = run;
        test.next = muse_test_list();
        muse_test_list() = &test;
    }
};

#define MUSE_TEST(name)                                        \
    static void name();                                      \
    static MuseTestRegistrar registrar_##name(#name, name);    \
    static void name()

#define CHECK(condition)                                                              \
    do {                                                                              \
        if (!(condition)) {                                                           \
            printf("  FALLO %s:%d: %s\n", __FILE__, __LINE__, #condition);            \
            muse_test_failures() += 1;                                                  \
        }                                                                             \
    } while (0)

#define CHECK_EQ(actual, expected)                                                    \
    do {                                                                              \
        long long muse_a = (long long)(actual);                                         \
        long long muse_e = (long long)(expected);                                       \
        if (muse_a != muse_e) {                                                           \
            printf("  FALLO %s:%d: %s = %lld, se esperaba %lld\n", __FILE__, __LINE__, \
                   #actual, muse_a, muse_e);                                              \
            muse_test_failures() += 1;                                                  \
        }                                                                             \
    } while (0)

#endif
