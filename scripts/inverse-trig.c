// acos, asin, atan and atan2 where the result is a fraction of pi, in float,
// double and long double. Each must be the representable value nearest to it,
// as on glibc. The same program passes natively: cc scripts/inverse-trig.c -lm
#include <math.h>
#include <stdio.h>

#define PI_L 3.14159265358979323846264338327950288L

static int failures;

#define CHECK(type, call, expected)                                            \
  do {                                                                         \
    type got = (call), want = (type)(expected);                                \
    if (got != want) {                                                         \
      printf("%s is %La, not %La\n", #call, (long double)got,                  \
             (long double)want);                                               \
      failures++;                                                              \
    }                                                                          \
  } while (0)

// The arguments are volatile so that the compiler cannot compute the results.
#define CHECK_TYPE(type, acos, asin, atan, atan2)                              \
  do {                                                                         \
    volatile type zero = 0, one = 1, infinite = INFINITY;                      \
    volatile type tiny = 0x1p-120f, huge = 0x1p120f;                           \
    CHECK(type, acos(zero), PI_L / 2);                                         \
    CHECK(type, acos(-zero), PI_L / 2);                                        \
    CHECK(type, acos(tiny), PI_L / 2);                                         \
    CHECK(type, acos(-tiny), PI_L / 2);                                        \
    CHECK(type, acos(one), 0);                                                 \
    CHECK(type, acos(-one), PI_L);                                             \
    CHECK(type, asin(one), PI_L / 2);                                          \
    CHECK(type, asin(-one), -PI_L / 2);                                        \
    CHECK(type, atan(one), PI_L / 4);                                          \
    CHECK(type, atan(huge), PI_L / 2);                                         \
    CHECK(type, atan(-huge), -PI_L / 2);                                       \
    CHECK(type, atan(infinite), PI_L / 2);                                     \
    CHECK(type, atan(-infinite), -PI_L / 2);                                   \
    CHECK(type, atan2(zero, -one), PI_L);                                      \
    CHECK(type, atan2(-zero, -one), -PI_L);                                    \
    CHECK(type, atan2(one, zero), PI_L / 2);                                   \
    CHECK(type, atan2(-one, zero), -PI_L / 2);                                 \
    CHECK(type, atan2(one, one), PI_L / 4);                                    \
    CHECK(type, atan2(huge, one), PI_L / 2);                                   \
    CHECK(type, atan2(-huge, one), -PI_L / 2);                                 \
    CHECK(type, atan2(huge, -one), PI_L / 2);                                  \
    CHECK(type, atan2(tiny, -one), PI_L);                                      \
    CHECK(type, atan2(infinite, one), PI_L / 2);                               \
    CHECK(type, atan2(one, -infinite), PI_L);                                  \
    CHECK(type, atan2(infinite, infinite), PI_L / 4);                          \
    CHECK(type, atan2(infinite, -infinite), 3 * PI_L / 4);                     \
  } while (0)

int main(void) {
  CHECK_TYPE(float, acosf, asinf, atanf, atan2f);
  CHECK_TYPE(double, acos, asin, atan, atan2);
  CHECK_TYPE(long double, acosl, asinl, atanl, atan2l);
  if (failures)
    return 1;
  return puts("inverse trig ok") < 0;
}
