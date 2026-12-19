#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <iosfwd>
#include <stdexcept>
#include <string>
#include <vector>

namespace dupfinder {
namespace fs = std::filesystem;

struct Options {
  fs::path root;
  std::vector<fs::path> excludes;
  bool verbose = false;
  bool includeEmpty = false;
  unsigned jobs = 0;                // worker threads for hashing; 0 = hardware concurrency
  std::function<void()> afterWalk;  // test hook: runs after discovery, before any file is read
};

struct Member {
  std::string path;     // absolute, UTF-8, forward slashes
  bool hardLink;        // extra path to an object already listed in this group
  std::size_t object;   // index of the distinct filesystem object within the group
};

struct Group {
  std::uintmax_t size;
  std::vector<Member> members;  // sorted by path
  std::uintmax_t redundant;     // distinct objects - 1
};

struct Result {
  std::string root;
  std::vector<std::string> excluded;  // accepted exclusions, sorted
  std::vector<Group> groups;          // sorted: size desc, then first path
  std::uint64_t filesScanned = 0;
  std::uint64_t skipped = 0;
};

// Bad root or excluded root: the CLI maps this to exit code 1.
struct UsageError : std::runtime_error {
  using std::runtime_error::runtime_error;
};

// Warnings go to `err`; per-item ones only when opts.verbose.
Result scan(const Options& opts, std::ostream& err);

// UTF-8, forward slashes, no Windows `\\?\` prefix: the form used in all output.
std::string toU8(const fs::path& p);
// toU8, case-folded on Windows: for comparing paths.
std::string pathKey(const fs::path& p);

}  // namespace dupfinder
