/* Runs tests/host/test_bridge.c. */
#include <stdio.h>

int test_main(void);

void app_main(void) {
    const int rc = test_main();
    printf("framework_test: %s\n", rc == 0 ? "passed" : "FAILED");
}
