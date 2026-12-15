// Keep the optional threads import out of ordinary Preview 1 calls even
// when the linker retains all sections of each extracted archive member.
#include <wasi/api.h>

int32_t __imported_wasi_thread_spawn(int32_t arg0)
    __attribute__((__import_module__("wasi"), __import_name__("thread-spawn")));

int32_t __wasi_thread_spawn(void *start_arg) {
  return __imported_wasi_thread_spawn((int32_t)start_arg);
}
