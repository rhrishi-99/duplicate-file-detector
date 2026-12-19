#include "dupfinder.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <optional>
#include <ostream>
#include <sstream>
#include <unordered_set>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace dupfinder {
namespace {

constexpr std::size_t kBuf = 64 * 1024;
constexpr std::uintmax_t kN = 4096;  // partial-hash window (head and tail)

struct Entry {
  fs::path p;
  std::string s;  // u8(p)
};
using Rep = std::vector<Entry>;  // hard links of one object; [0] is the representative

std::string u8(const fs::path& p) {
  std::string s = p.generic_u8string();
  if (s.rfind("//?/", 0) == 0) s.erase(0, 4);  // Windows extended-length prefix
  return s;
}

// shortcut: ASCII-only case folding, non-ASCII Windows paths compare case-sensitively; upgrade if that bites.
std::string key(const fs::path& p) {
  std::string s = u8(p);
#ifdef _WIN32
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
#endif
  return s;
}

bool isReparsePoint(const fs::path& p) {
#ifdef _WIN32
  DWORD a = GetFileAttributesW(p.c_str());
  return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT);
#else
  (void)p;
  return false;
#endif
}

// FNV-1a, 64-bit. Only narrows candidates; byte comparison decides.
struct Fnv {
  std::uint64_t h = 14695981039346656037ull;
  void add(const char* d, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) {
      h ^= static_cast<unsigned char>(d[i]);
      h *= 1099511628211ull;
    }
  }
};

bool hashRange(std::ifstream& f, std::uintmax_t off, std::uintmax_t len, std::vector<char>& buf, Fnv& h) {
  f.clear();
  f.seekg(static_cast<std::streamoff>(off));
  if (!f) return false;
  while (len) {
    auto n = static_cast<std::size_t>(std::min<std::uintmax_t>(len, buf.size()));
    f.read(buf.data(), static_cast<std::streamsize>(n));
    if (static_cast<std::size_t>(f.gcount()) != n) return false;
    h.add(buf.data(), n);
    len -= n;
  }
  return true;
}

bool atEof(std::ifstream& f) { return f.peek() == std::char_traits<char>::eof(); }

// Head+tail hash, or the whole file when size <= 2N. nullopt: unreadable or size changed.
std::optional<std::uint64_t> partialHash(const fs::path& p, std::uintmax_t size, std::vector<char>& buf) {
  std::ifstream f(p, std::ios::binary);
  if (!f) return std::nullopt;
  Fnv h;
  if (size <= 2 * kN) {
    if (!hashRange(f, 0, size, buf, h) || !atEof(f)) return std::nullopt;
  } else if (!hashRange(f, 0, kN, buf, h) || !hashRange(f, size - kN, kN, buf, h)) {
    return std::nullopt;
  }
  return h.h;
}

std::optional<std::uint64_t> fullHash(const fs::path& p, std::uintmax_t size, std::vector<char>& buf) {
  std::ifstream f(p, std::ios::binary);
  if (!f) return std::nullopt;
  Fnv h;
  if (!hashRange(f, 0, size, buf, h) || !atEof(f)) return std::nullopt;
  return h.h;
}

enum class Cmp { Equal, Different, BadA, BadB };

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

}  // namespace

// One full pass. `changed` is set when a file's size differs from what the walk recorded.
static Result scanPass(const Options& o, std::ostream& err, bool& changed) {
  Result r;
  std::error_code ec;

  fs::path root = fs::canonical(o.root, ec);
  if (ec) throw UsageError("cannot access '" + u8(o.root) + "': " + ec.message());
  if (!fs::is_directory(root, ec)) throw UsageError("'" + u8(root) + "' is not a directory");
  fs::directory_iterator(root, ec);
  if (ec) throw UsageError("cannot read '" + u8(root) + "': " + ec.message());
  r.root = u8(root);

  auto skip = [&](const std::string& path, const std::string& why) {
    ++r.skipped;
    if (o.verbose) err << "warning: " << path << ": " << why << "\n";
  };

  // Exclusions: canonicalize, validate, then prune during traversal.
  std::unordered_set<std::string> excl;
  const std::string rk = key(root);
  const std::string prefix = (!rk.empty() && rk.back() == '/') ? rk : rk + "/";
  for (const auto& e : o.excludes) {
    std::error_code e1, e2;
    fs::path abs = fs::absolute(e, e1);
    fs::path p = fs::weakly_canonical(abs, e2);
    if (e1 || e2 || !fs::is_directory(p, e1)) {
      err << "warning: exclude '" << u8(e) << "' is not an existing directory; ignored\n";
      continue;
    }
    std::string k = key(p);
    if (k == rk) throw UsageError("the target directory itself is excluded");
    if (k.rfind(prefix, 0) != 0) {
      err << "warning: exclude '" << u8(e) << "' is outside the target directory; ignored\n";
      continue;
    }
    if (excl.insert(k).second) r.excluded.push_back(u8(p));
  }
  std::sort(r.excluded.begin(), r.excluded.end());

  // Traversal. Entry types come from symlink_status so symlinks are never followed.
  std::map<std::uintmax_t, std::vector<Entry>> bySize;
  fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
  if (ec) throw UsageError("cannot read '" + r.root + "': " + ec.message());

  auto visit = [&](const fs::directory_entry& de) {
    const fs::path& p = de.path();
    std::error_code e;
    fs::file_status st = de.symlink_status(e);
    if (e) {
      it.disable_recursion_pending();
      return skip(u8(p), e.message());
    }
    if (fs::is_symlink(st) || isReparsePoint(p)) {
      it.disable_recursion_pending();
      return;
    }
    if (fs::is_directory(st)) {
      if (excl.count(key(p))) {
        it.disable_recursion_pending();
      } else {
        // skip_permission_denied hides unreadable directories, so probe to count them.
        fs::directory_iterator probe(p, e);
        if (e) {
          it.disable_recursion_pending();
          skip(u8(p), e.message());
        }
      }
      return;
    }
    if (!fs::is_regular_file(st)) return;  // FIFO, socket, device: never opened
    ++r.filesScanned;
    std::uintmax_t size = de.file_size(e);
    if (e) return skip(u8(p), e.message());
    if (size == 0 && !o.includeEmpty) return;
    bySize[size].push_back({p, u8(p)});
  };

  while (it != end) {
    visit(*it);
    it.increment(ec);
    if (ec) {  // shortcut: an iterator error ends the walk, upgrade if partial scans matter
      skip(r.root, ec.message());
      break;
    }
  }

  std::vector<char> buf(kBuf), buf2(kBuf);
  auto byPath = [](const Entry& a, const Entry& b) { return a.s < b.s; };

  auto emit = [&](std::uintmax_t size, const std::vector<Rep>& reps) {
    Group g{size, {}, reps.size() - 1};
    for (const Rep& rep : reps)
      for (std::size_t i = 0; i < rep.size(); ++i) g.members.push_back({rep[i].s, i > 0});
    std::sort(g.members.begin(), g.members.end(), [](const Member& a, const Member& b) { return a.path < b.path; });
    r.groups.push_back(std::move(g));
  };

  auto drop = [&](const Rep& rep, std::uintmax_t size) {
    std::error_code e1;
    if (fs::file_size(rep[0].p, e1) != size && !e1) changed = true;
    skip(rep[0].s, "unreadable or changed during scan");
  };

  if (o.afterWalk) o.afterWalk();

  for (auto& [size, files] : bySize) {
    if (files.size() < 2) continue;  // stage 1: unique size, no I/O
    std::sort(files.begin(), files.end(), byPath);

    // Stage 2: head+tail hash.
    std::map<std::uint64_t, std::vector<Entry>> byPartial;
    for (const Entry& f : files) {
      auto h = partialHash(f.p, size, buf);
      if (!h) drop({f}, size);
      else byPartial[*h].push_back(f);
    }

    for (auto& [ph, cand] : byPartial) {
      if (cand.size() < 2) continue;

      // Collapse hard links. shortcut: done after stage 2 (not before) so the O(n^2)
      // equivalent() calls only run inside small hash groups; output is the same.
      std::vector<Rep> reps;
      for (const Entry& e : cand) {
        auto same = std::find_if(reps.begin(), reps.end(), [&](const Rep& rp) {
          std::error_code e1;
          return fs::equivalent(e.p, rp[0].p, e1) && !e1;
        });
        if (same != reps.end()) same->push_back(e);
        else reps.push_back({e});
      }
      if (reps.size() < 2) continue;

      // Stage 3: full hash (not needed when stage 2 already hashed the whole file).
      std::map<std::uint64_t, std::vector<Rep>> buckets;
      if (size <= 2 * kN) {
        buckets[0] = std::move(reps);
      } else {
        for (Rep& rp : reps) {
          auto h = fullHash(rp[0].p, size, buf);
          if (!h) drop(rp, size);
          else buckets[*h].push_back(std::move(rp));
        }
      }

      // Confirm by byte comparison; non-matches go back in the pool until all are placed.
      for (auto& [fh, pool] : buckets) {
        while (pool.size() >= 2) {
          std::vector<Rep> matched{pool[0]}, rest;
          bool firstBad = false;
          for (std::size_t i = 1; i < pool.size() && !firstBad; ++i) {
            switch (compare(pool[0][0].p, pool[i][0].p, size, buf, buf2)) {
              case Cmp::Equal: matched.push_back(pool[i]); break;
              case Cmp::Different: rest.push_back(pool[i]); break;
              case Cmp::BadB: drop(pool[i], size); break;
              case Cmp::BadA: firstBad = true; break;
            }
          }
          if (firstBad) {
            drop(pool[0], size);
            pool.erase(pool.begin());  // retry the rest without it
            continue;
          }
          if (matched.size() >= 2) emit(size, matched);
          pool = std::move(rest);
        }
      }
    }
  }

  std::sort(r.groups.begin(), r.groups.end(), [](const Group& a, const Group& b) {
    return a.size != b.size ? a.size > b.size : a.members[0].path < b.members[0].path;
  });
  return r;
}

// FR-8: if any file changed size mid-scan, repeat the whole scan once so it is judged on its new content.
// The first pass buffers its warnings, so a scan with no changes runs once. Changes during the second pass are skipped.
Result scan(const Options& o, std::ostream& err) {
  bool changed = false;
  std::ostringstream warnings;
  Result r = scanPass(o, warnings, changed);
  if (!changed) {
    err << warnings.str();
    return r;
  }
  Options again = o;
  again.afterWalk = nullptr;
  return scanPass(again, err, changed);
}

std::string withCommas(std::uintmax_t n) {
  std::string s = std::to_string(n);
  for (int i = static_cast<int>(s.size()) - 3; i > 0; i -= 3) s.insert(static_cast<std::size_t>(i), ",");
  return s;
}

std::string humanSize(std::uintmax_t bytes) {
  static const char* units[] = {"B", "KiB", "MiB", "GiB", "TiB"};
  if (bytes < 1024) return std::to_string(bytes) + " B";
  double v = static_cast<double>(bytes);
  int u = 0;
  while (v >= 1024 && u < 4) v /= 1024, ++u;
  char b[32];
  std::snprintf(b, sizeof b, "%.2f %s", v, units[u]);
  return b;
}

void printReport(std::ostream& out, const Result& r) {
  out << "Scanning: " << r.root << "\n";
  if (!r.excluded.empty()) {
    out << "Excluded: ";
    for (std::size_t i = 0; i < r.excluded.size(); ++i) out << (i ? ", " : "") << r.excluded[i];
    out << "\n";
  }
  out << "\n";

  std::uintmax_t copies = 0, reclaim = 0;
  int n = 0;
  for (const Group& g : r.groups) {
    out << "Duplicate Group #" << ++n << " (Size: " << humanSize(g.size) << " / " << withCommas(g.size) << " bytes):\n";
    for (const Member& m : g.members) out << "  - " << m.path << (m.hardLink ? " (hard link)" : "") << "\n";
    out << "\n";
    copies += g.redundant;
    reclaim += g.size * g.redundant;
  }
  if (r.groups.empty()) out << "No duplicate files found.\n\n";

  out << "Summary:\n"
      << "  Files scanned: " << withCommas(r.filesScanned) << "\n"
      << "  Duplicate groups found: " << withCommas(r.groups.size()) << "\n"
      << "  Redundant copies: " << withCommas(copies) << " (reclaimable space: " << humanSize(reclaim) << " / "
      << withCommas(reclaim) << " bytes)\n"
      << "  Skipped/inaccessible items: " << withCommas(r.skipped) << "\n";
}

}  // namespace dupfinder
