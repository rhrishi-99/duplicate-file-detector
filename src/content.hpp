#pragma once
// Reading file content: hashing and byte comparison. All reads go through a caller-owned buffer.
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <vector>

namespace dupfinder {
namespace fs = std::filesystem;

constexpr std::size_t kBuf = 64 * 1024;  // read buffer size
constexpr std::uintmax_t kN = 4096;      // partial-hash window (head and tail)

// xxHash64 (seed 0 by default), streaming.
class Xxh64 {
 public:
  explicit Xxh64(std::uint64_t seed = 0);
  void update(const void* data, std::size_t len);
  std::uint64_t digest() const;

 private:
  std::uint64_t v_[4];
  std::uint64_t seed_;
  std::uint64_t total_ = 0;
  unsigned char mem_[32];
  std::size_t memSize_ = 0;
};

std::uint64_t xxh64(const void* data, std::size_t len, std::uint64_t seed = 0);

// Head+tail hash, or the whole file when size <= 2N. nullopt: unreadable or size changed.
std::optional<std::uint64_t> partialHash(const fs::path& p, std::uintmax_t size, std::vector<char>& buf);
std::optional<std::uint64_t> fullHash(const fs::path& p, std::uintmax_t size, std::vector<char>& buf);

enum class Cmp { Equal, Different, BadA, BadB };  // BadX: X unreadable or not `size` bytes
Cmp compare(const fs::path& a, const fs::path& b, std::uintmax_t size, std::vector<char>& ba, std::vector<char>& bb);

}  // namespace dupfinder
