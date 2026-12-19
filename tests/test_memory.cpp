// NFR-2: peak memory must not grow with file size. Scans two identical 1 GiB files and
// checks peak memory grows by less than 32 MiB. Slow, and needs ~2 GiB of disk on filesystems without sparse files.
#include <cstdint>
#include <fstream>
#include <iostream>
#include <sstream>

#include "../src/dupfinder.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>
static std::uint64_t peakBytes() {
  PROCESS_MEMORY_COUNTERS pmc{};
  K32GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof pmc);
  return pmc.PeakWorkingSetSize;
}
#else
#include <sys/resource.h>
static std::uint64_t peakBytes() {
  rusage u{};
  getrusage(RUSAGE_SELF, &u);
#ifdef __APPLE__
  return static_cast<std::uint64_t>(u.ru_maxrss);  // bytes on macOS
#else
  return static_cast<std::uint64_t>(u.ru_maxrss) * 1024;  // KiB on Linux
#endif
}
#endif

namespace fs = std::filesystem;

int main() {
  const std::uintmax_t size = 1ull << 30;
  fs::path t = fs::temp_directory_path() / "dupfinder_test_memory";
  fs::remove_all(t);
  fs::create_directories(t);
  for (const char* n : {"a.bin", "b.bin"}) {
    std::ofstream(t / n, std::ios::binary).put('x');  // same first byte, rest zeros
    fs::resize_file(t / n, size);
  }

  const std::uint64_t before = peakBytes();
  dupfinder::Options o;
  o.root = t;
  o.jobs = 1;
  std::ostringstream err;
  dupfinder::Result r = dupfinder::scan(o, err);
  const std::uint64_t growth = peakBytes() - before;
  fs::remove_all(t);

  bool ok = r.groups.size() == 1 && r.groups[0].size == size && growth < (32ull << 20);
  std::cout << "peak memory growth: " << (growth >> 10) << " KiB\n" << (ok ? "memory test passed\n" : "FAILED\n");
  return ok ? 0 : 1;
}
