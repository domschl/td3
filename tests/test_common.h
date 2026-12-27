#ifndef TD3_TEST_COMMON_H
#define TD3_TEST_COMMON_H

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static int g_td3_test_failures = 0;

#define TD3_ASSERT(cond)                                                               \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);            \
            g_td3_test_failures++;                                                     \
        }                                                                              \
    } while (0)

#define TD3_ASSERT_EQ(a, b)                                                            \
    do {                                                                               \
        long long _a = (long long)(a);                                                 \
        long long _b = (long long)(b);                                                 \
        if (_a != _b) {                                                                \
            fprintf(stderr, "FAIL %s:%d: %s (%lld) != %s (%lld)\n",                    \
                    __FILE__, __LINE__, #a, _a, #b, _b);                               \
            g_td3_test_failures++;                                                     \
        }                                                                              \
    } while (0)

#define TD3_ASSERT_NEAR(a, b, eps)                                                     \
    do {                                                                               \
        double _a = (double)(a);                                                       \
        double _b = (double)(b);                                                       \
        if (fabs(_a - _b) > (double)(eps)) {                                           \
            fprintf(stderr, "FAIL %s:%d: %s (%.6f) != %s (%.6f) [eps=%.6f]\n",         \
                    __FILE__, __LINE__, #a, _a, #b, _b, (double)(eps));                \
            g_td3_test_failures++;                                                     \
        }                                                                              \
    } while (0)

#endif /* TD3_TEST_COMMON_H */
