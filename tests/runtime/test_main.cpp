#include "muse_test.h"

#include <string.h>

MuseTestCase*& muse_test_list()
{
    static MuseTestCase* list = 0;
    return list;
}

int& muse_test_failures()
{
    static int failures = 0;
    return failures;
}

// Sin argumentos corre todo; con un argumento, solo los casos cuyo nombre lo contiene.
int main(int argc, char** argv)
{
    const char* filter = argc > 1 ? argv[1] : "";
    int ran = 0;
    int failed_cases = 0;
    for (MuseTestCase* test = muse_test_list(); test != 0; test = test->next) {
        if (strstr(test->name, filter) == 0) {
            continue;
        }
        int before = muse_test_failures();
        test->run();
        ran += 1;
        if (muse_test_failures() != before) {
            printf("FALLA %s\n", test->name);
            failed_cases += 1;
        }
    }
    printf("%d casos, %d con fallos\n", ran, failed_cases);
    return failed_cases == 0 && ran != 0 ? 0 : 1;
}
