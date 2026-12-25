/* An object of the core's that belongs to a thread is destroyed once: when its
 * thread ends, when the library is unloaded by the thread that used it, or not
 * at all when the process ends on it. A frontend's main thread is one that
 * goes the last two ways. */
#include <cstdint>
#include <cstdio>

typedef void (*Report)(bool intact);
typedef void (*Use)(Report report);

#ifdef TEST_LIBRARY
#include "xenia/base/thread_object.h"

static Report report;

template <unsigned kIndex>
struct Object {
  uint64_t words[kIndex + 1];
  Object() {
    for (uint64_t& word : words) word = uint64_t(0x1122334455667788);
  }
  ~Object() {
    bool intact = true;
    for (uint64_t word : words) intact &= word == uint64_t(0x1122334455667788);
    report(intact);
  }
};

template <unsigned kIndex>
static bool Touch() {
#ifdef PLAIN_THREAD_LOCAL
  static thread_local Object<kIndex> object;
  return object.words[0] != 0;
#else
  return xe::ThreadObject<Object<kIndex> >().words[0] != 0;
#endif
}

#ifdef _WIN32
#define EXPORT extern "C" __declspec(dllexport)
#else
#define EXPORT extern "C" __attribute__((visibility("default")))
#endif

EXPORT void UseObject(Report to) {
  report = to;
  if (!Touch<0>() || !Touch<1>() || !Touch<2>() || !Touch<3>() || !Touch<4>() ||
      !Touch<5>() || !Touch<6>() || !Touch<7>()) {
    to(false);
  }
}

#else
#include <thread>
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#include <unistd.h>
#endif

static unsigned destroyed, broken, allowed;

static void Count(bool intact) {
  ++destroyed;
  broken += !intact;
  if (destroyed <= allowed && !broken) return;
  /* This may be after main returned, or at the end of a thread. */
  std::printf("FAIL: object destroyed %s\n",
              broken ? "after it was overwritten" : "twice");
  std::fflush(stdout);
#ifdef _WIN32
  TerminateProcess(GetCurrentProcess(), 1);
#else
  _exit(1);
#endif
}

static int Fail(const char* what) {
  std::printf("FAIL: %s, %u destroyed\n", what, destroyed);
  std::fflush(stdout);
  return 1;
}

int main(int argc, char** argv) {
  if (argc < 2) return 2;
#ifdef _WIN32
  HMODULE library = LoadLibraryA(argv[1]);
  Use use =
      library ? (Use)(void*)GetProcAddress(library, "UseObject") : nullptr;
#else
  void* library = dlopen(argv[1], RTLD_NOW);
  Use use = library ? (Use)dlsym(library, "UseObject") : nullptr;
#endif
  if (!use) return Fail("no library");
  allowed = 32;
  for (unsigned i = 0; i < 4; ++i) {
    std::thread([&] {
      use(Count);
      use(Count);
    }).join();
  }
  if (destroyed != 32) return Fail("threads that ended");
  allowed = 40;
  use(Count);
#ifdef _WIN32
  /* Elsewhere the library stays until this thread ends. */
  if (argc > 2) {
    FreeLibrary(library);
    if (destroyed != 40) return Fail("unloaded library");
  }
#endif
  std::puts("thread objects: ok");
  std::fflush(stdout);
  return 0;
}
#endif
