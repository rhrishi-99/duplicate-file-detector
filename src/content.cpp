#include "content.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>

namespace dupfinder {
namespace {

constexpr std::uint64_t P1 = 0x9E3779B185EBCA87ull;
constexpr std::uint64_t P2 = 0xC2B2AE3D27D4EB4Full;
constexpr std::uint64_t P3 = 0x165667B19E3779F9ull;
constexpr std::uint64_t P4 = 0x85EBCA77C2B2AE63ull;
constexpr std::uint64_t P5 = 0x27D4EB2F165667C5ull;

std::uint64_t rotl(std::uint64_t x, int r) { return (x << r) | (x >> (64 - r)); }

// Little-endian loads, byte by byte so the result is the same on any host.
std::uint64_t read64(const unsigned char* p) {
  std::uint64_t v = 0;
  for (int i = 7; i >= 0; --i) v = (v << 8) | p[i];
  return v;
}
std::uint32_t read32(const unsigned char* p) {
  return static_cast<std::uint32_t>(p[0]) | static_cast<std::uint32_t>(p[1]) << 8 |
         static_cast<std::uint32_t>(p[2]) << 16 | static_cast<std::uint32_t>(p[3]) << 24;
}

std::uint64_t xround(std::uint64_t acc, std::uint64_t input) {
  acc += input * P2;
  return rotl(acc, 31) * P1;
}
std::uint64_t mergeRound(std::uint64_t acc, std::uint64_t val) {
  acc ^= xround(0, val);
  return acc * P1 + P4;
}

bool hashRange(std::ifstream& f, std::uintmax_t off, std::uintmax_t len, std::vector<char>& buf, Xxh64& h) {
  f.clear();
  f.seekg(static_cast<std::streamoff>(off));
  if (!f) return false;
  while (len) {
    auto n = static_cast<std::size_t>(std::min<std::uintmax_t>(len, buf.size()));
    f.read(buf.data(), static_cast<std::streamsize>(n));
    if (static_cast<std::size_t>(f.gcount()) != n) return false;
    h.update(buf.data(), n);
    len -= n;
  }
  return true;
}

bool atEof(std::ifstream& f) { return f.peek() == std::char_traits<char>::eof(); }

}  // namespace

Xxh64::Xxh64(std::uint64_t seed) : v_{seed + P1 + P2, seed + P2, seed, seed - P1}, seed_(seed), mem_{} {}

void Xxh64::update(const void* data, std::size_t len) {
  auto p = static_cast<const unsigned char*>(data);
  const unsigned char* const end = p + len;
  total_ += len;
  if (memSize_ + len < 32) {
    std::memcpy(mem_ + memSize_, p, len);
    memSize_ += len;
    return;
  }
  if (memSize_) {  // finish the partial stripe from the previous call
    std::memcpy(mem_ + memSize_, p, 32 - memSize_);
    p += 32 - memSize_;
    for (int i = 0; i < 4; ++i) v_[i] = xround(v_[i], read64(mem_ + 8 * i));
    memSize_ = 0;
  }
  for (; end - p >= 32; p += 32)
    for (int i = 0; i < 4; ++i) v_[i] = xround(v_[i], read64(p + 8 * i));
  memSize_ = static_cast<std::size_t>(end - p);
  std::memcpy(mem_, p, memSize_);
}

std::uint64_t Xxh64::digest() const {
  std::uint64_t h;
  if (total_ >= 32) {
    h = rotl(v_[0], 1) + rotl(v_[1], 7) + rotl(v_[2], 12) + rotl(v_[3], 18);
    for (int i = 0; i < 4; ++i) h = mergeRound(h, v_[i]);
  } else {
    h = seed_ + P5;
  }
  h += total_;
  const unsigned char* p = mem_;
  const unsigned char* const end = mem_ + memSize_;
  for (; end - p >= 8; p += 8) h = rotl(h ^ xround(0, read64(p)), 27) * P1 + P4;
  if (end - p >= 4) {
    h = rotl(h ^ (static_cast<std::uint64_t>(read32(p)) * P1), 23) * P2 + P3;
    p += 4;
  }
  for (; p < end; ++p) h = rotl(h ^ (*p * P5), 11) * P1;
  h ^= h >> 33;
  h *= P2;
  h ^= h >> 29;
  h *= P3;
  h ^= h >> 32;
  return h;
}

std::uint64_t xxh64(const void* data, std::size_t len, std::uint64_t seed) {
  Xxh64 h(seed);
  h.update(data, len);
  return h.digest();
}

std::optional<std::uint64_t> partialHash(const fs::path& p, std::uintmax_t size, std::vector<char>& buf) {
  std::ifstream f(p, std::ios::binary);
  if (!f) return std::nullopt;
  Xxh64 h;
  if (size <= 2 * kN) {
    if (!hashRange(f, 0, size, buf, h) || !atEof(f)) return std::nullopt;
  } else if (!hashRange(f, 0, kN, buf, h) || !hashRange(f, size - kN, kN, buf, h)) {
    return std::nullopt;
  }
  return h.digest();
}

std::optional<std::uint64_t> fullHash(const fs::path& p, std::uintmax_t size, std::vector<char>& buf) {
  std::ifstream f(p, std::ios::binary);
  if (!f) return std::nullopt;
  Xxh64 h;
  if (!hashRange(f, 0, size, buf, h) || !atEof(f)) return std::nullopt;
  return h.digest();
}

Cmp compare(const fs::path& a, const fs::path& b, std::uintmax_t size, std::vector<char>& ba, std::vector<char>& bb) {
  std::ifstream fa(a, std::ios::binary), fb(b, std::ios::binary);
  if (!fa) return Cmp::BadA;
  if (!fb) return Cmp::BadB;
  for (std::uintmax_t left = size; left;) {
    auto n = static_cast<std::size_t>(std::min<std::uintmax_t>(left, ba.size()));
    fa.read(ba.data(), static_cast<std::streamsize>(n));
    if (static_cast<std::size_t>(fa.gcount()) != n) return Cmp::BadA;
    fb.read(bb.data(), static_cast<std::streamsize>(n));
    if (static_cast<std::size_t>(fb.gcount()) != n) return Cmp::BadB;
    if (std::memcmp(ba.data(), bb.data(), n) != 0) return Cmp::Different;
    left -= n;
  }
  if (!atEof(fa)) return Cmp::BadA;
  if (!atEof(fb)) return Cmp::BadB;
  return Cmp::Equal;
}

}  // namespace dupfinder
