#include "core/td3_version.h"

#include "td3_version_gen.h"

const char *td3_version_full(void) {
    return TD3_VERSION_FULL;
}

const char *td3_version_short(void) {
    return TD3_VERSION_STR;
}

int td3_build_number(void) {
    return TD3_BUILD_NUMBER;
}
