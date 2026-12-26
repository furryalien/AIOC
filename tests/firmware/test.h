/* Minimal test runner. Each test runs in its own process, so it starts from power-on state and a
 * hang or crash affects only that test. */
#ifndef TEST_H_
#define TEST_H_

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sim/sim.h"
#include "io.h"
#include "led.h"
#include "settings.h"

typedef enum { NORMAL, BUG, MEMORY_BUG } kind_t;
void test_add(const char *file, const char *name, kind_t kind, const char *why, void (*fn)(void));
/* Runs the firmware's real main() for a number of main loop passes, calling on_pass after each.
 * Returns 1 when stopped, 2 when it jumped to the bootloader. */
int run_firmware(uint32_t reset_cause, unsigned passes, void (*on_pass)(unsigned pass));
void boot(void);        /* same start-up order as the firmware's main() */

#define TEST_(name, kind, why) static void name(void); \
    __attribute__((constructor)) static void add_##name(void) { test_add(__FILE__, #name, kind, why, name); } \
    static void name(void)
#define TEST(name)                      TEST_(name, NORMAL, "")
/* Describes correct behaviour the firmware does not have yet. The run stays green while the
 * EXPECT fails, and goes red when it starts to pass, so the marker cannot be left behind. */
#define KNOWN_BUG(name, why)            TEST_(name, BUG, why)
/* Same, for bugs that show up as an invalid memory access */
#define KNOWN_MEMORY_BUG(name, why)     TEST_(name, MEMORY_BUG, why)

enum { EXIT_EXPECT = 1, EXIT_SETUP = 2, EXIT_MEMORY = 42 };
#define CHECK_(cond, code, ...) do { if (!(cond)) { \
    printf("      %s:%d: %s", __FILE__, __LINE__, #cond); printf(" " __VA_ARGS__); printf("\n"); fflush(stdout); _Exit(code); } } while (0)
#define EXPECT(cond, ...)   CHECK_(cond, EXIT_EXPECT, __VA_ARGS__)
/* A precondition. Failing it is always a test failure, also in a KNOWN_BUG */
#define REQUIRE(cond, ...)  CHECK_(cond, EXIT_SETUP, __VA_ARGS__)
#define EXPECT_EQ(a, b) do { long long a_ = (long long) (a), b_ = (long long) (b); \
    EXPECT(a_ == b_, "[%s = %lld, wanted %lld]", #a, a_, b_); } while (0)
#define EXPECT_NEAR(a, b, tol) do { double a_ = (a), b_ = (b); \
    EXPECT(fabs(a_ - b_) <= (tol), "[%s = %g, wanted %g]", #a, a_, b_); } while (0)

#endif
