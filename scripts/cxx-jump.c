#include <setjmp.h>

static __attribute__((noinline)) void jump(jmp_buf env) {
  longjmp(env, 7);
}

int jump_in_c(void) {
  jmp_buf env;
  switch (setjmp(env)) {
  case 0:
    jump(env);
    return -1;
  case 7:
    return 7;
  default:
    return -1;
  }
}
