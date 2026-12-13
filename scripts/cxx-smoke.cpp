#include <cassert>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <typeinfo>

namespace fs = std::filesystem;

static bool constructed;
static bool tls_destroyed;

struct Lifetime {
  Lifetime() { constructed = true; }
  ~Lifetime() {
    assert(tls_destroyed);
    std::cout << "static destructor" << std::endl;
  }
} lifetime;

struct Local {
  int value = 42;
  ~Local() { tls_destroyed = true; }
};
thread_local Local local;

struct Base {
  virtual ~Base() = default;
};
struct Derived : Base {};

[[gnu::noinline]] static void check_rtti(Base &b) {
  assert(dynamic_cast<Derived *>(&b));
  assert(typeid(b) == typeid(Derived));
}

#ifdef __cpp_exceptions
extern "C" int jump_in_c();

static void rethrow() {
  try {
    throw std::runtime_error("C++20");
  } catch (const std::exception &) {
    assert(jump_in_c() == 7);
    throw;
  }
}

static void check_exceptions() {
  try {
    rethrow();
    assert(false);
  } catch (const std::runtime_error &error) {
    assert(std::string_view(error.what()) == "C++20");
  }
}
#endif

int main() {
  static_assert(__cplusplus >= 202002L);
  assert(constructed && local.value == 42 && !tls_destroyed);
  Derived derived;
  check_rtti(derived);
  fs::path dir("/work/example");
  assert(fs::create_directories(dir / "child"));
  assert(fs::directory_iterator(dir)->path() == dir / "child");
  assert(fs::remove_all(dir) == 2);
#ifdef __cpp_exceptions
  check_exceptions();
#endif
  std::cout << "main" << std::endl;
}
