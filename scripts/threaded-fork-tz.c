// Hold the timezone lock inside localtime_r until the forking thread tries to
// take it. The scripted host resumes the parent so the sibling can be joined.
#include <pthread.h>
#include <semaphore.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>

extern volatile int __waffle_tz_lock;
void __real___lock(volatile int *);

static sem_t held, release;
static _Thread_local int converting;
static int fork_locked;
enum { CHILD_PID = 17 };

static void require(int ok) {
  if (!ok) __builtin_trap();
}

void __wrap___lock(volatile int *word) {
  if (word != &__waffle_tz_lock) {
    __real___lock(word);
    return;
  }
  if (converting) {
    __real___lock(word);
    require(!sem_post(&held));
    require(!sem_wait(&release));
    return;
  }
  require(!sem_post(&release));
  __real___lock(word);
  fork_locked = 1;
}

static void *convert(void *arg) {
  struct tm local;
  time_t epoch = 0;
  converting = 1;
  require(localtime_r(&epoch, &local) == &local);
  converting = 0;
  require(local.tm_hour == 5 && local.tm_min == 30);
  return arg;
}

int32_t __waffle_rp_signal(int32_t sig, int32_t mode) {
  (void)sig;
  (void)mode;
  return 0;
}
int32_t __waffle_rp_fork_reserve(void) {
  require(fork_locked);
  return 0;
}
int32_t __wafflify_suspend(int32_t arena, int32_t len) {
  (void)arena;
  (void)len;
  return 1;
}
int32_t __waffle_rp_fork_resume(void) { return CHILD_PID; }

int main(void) {
  pthread_t worker;
  require(!sem_init(&held, 0, 0));
  require(!sem_init(&release, 0, 0));
  require(!pthread_create(&worker, NULL, convert, NULL));
  require(!sem_wait(&held));
  require(fork() == CHILD_PID);
  require(!pthread_join(worker, NULL));
  require(!sem_destroy(&held));
  require(!sem_destroy(&release));
  return 0;
}
