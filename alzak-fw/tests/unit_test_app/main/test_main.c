#include <stdio.h>
#include "unity.h"

/* Every test_*.c registers its cases with TEST_CASE("component: what", "[component]"). */
void app_main(void)
{
    UNITY_BEGIN();
    unity_run_all_tests();
    int failures = UNITY_END();
    /* scripts/qemu_unit_tests.sh waits for this line */
    printf("ALZAK_TESTS_DONE failures=%d\n", failures);
}
