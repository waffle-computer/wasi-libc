#include <atomic>
#include <cassert>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <thread>

static std::mutex mutex;
static std::condition_variable ready;
static int caught;
static std::atomic<int> destroyed;

struct Local {
  int id;
  ~Local() { destroyed.fetch_add(id); }
};
thread_local Local local;

// Both threads must hold a live exception before either one rethrows.
static void rendezvous() {
  std::unique_lock lock(mutex);
  ++caught;
  ready.notify_all();
  ready.wait(lock, [] { return caught == 2; });
}

static void throw_and_wait(int id) {
  try {
    throw id;
  } catch (...) {
    rendezvous();
    throw;
  }
}

static void worker(int id) {
  assert(local.id == 0);
  local.id = id;
  try {
    throw_and_wait(id);
  } catch (int value) {
    assert(value == id && local.id == id);
  }
}

int main() {
  std::thread first(worker, 1);
  std::thread second(worker, 2);
  first.join();
  second.join();
  assert(caught == 2 && destroyed.load() == 3);
  std::cout << "threads joined" << std::endl;
}
