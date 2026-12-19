#include "dupfinder.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <exception>
#include <map>
#include <ostream>
#include <sstream>
#include <thread>
#include <unordered_set>

#include "content.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace dupfinder {

std::string toU8(const fs::path& p) {
  std::string s = p.generic_u8string();
  if (s.rfind("//?/", 0) == 0) s.erase(0, 4);  // Windows extended-length prefix
  return s;
}

// shortcut: ASCII-only case folding, non-ASCII Windows paths compare case-sensitively; upgrade if that bites.
std::string pathKey(const fs::path& p) {
  std::string s = toU8(p);
#ifdef _WIN32
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
#endif
  return s;
}

namespace {

struct Entry {
  fs::path p;
  std::string s;  // toU8(p)
};
using Rep = std::vector<Entry>;  // hard links of one object; [0] is the representative

bool isReparsePoint(const fs::path& p) {
#ifdef _WIN32
  DWORD a = GetFileAttributesW(p.c_str());
  return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT);
#else
  (void)p;
  return false;
#endif
}

// Everything one size group produces. Kept per group so parallel runs merge in a fixed order.
struct SizeGroupResult {
  std::vector<Group> groups;
  std::uint64_t skipped = 0;
  std::string warnings;
  bool changed = false;  // a file's size differs from the walk's record (FR-8)
};

// Stages 2 and 3 for files that share one size.
SizeGroupResult processSizeGroup(std::uintmax_t size, std::vector<Entry>& files, bool verbose,
                                 std::vector<char>& buf, std::vector<char>& buf2) {
  SizeGroupResult out;
  auto drop = [&](const Rep& rep) {
    std::error_code e1;
    if (fs::file_size(rep[0].p, e1) != size && !e1) out.changed = true;
    ++out.skipped;
    if (verbose) out.warnings += "warning: " + rep[0].s + ": unreadable or changed during scan\n";
  };
  auto emit = [&](const std::vector<Rep>& reps) {
    Group g{size, {}, reps.size() - 1};
    for (std::size_t o = 0; o < reps.size(); ++o)
      for (std::size_t i = 0; i < reps[o].size(); ++i) g.members.push_back({reps[o][i].s, i > 0, o});
    std::sort(g.members.begin(), g.members.end(), [](const Member& a, const Member& b) { return a.path < b.path; });
    out.groups.push_back(std::move(g));
  };

  std::sort(files.begin(), files.end(), [](const Entry& a, const Entry& b) { return a.s < b.s; });

  // Stage 2: head+tail hash.
  std::map<std::uint64_t, std::vector<Entry>> byPartial;
  for (const Entry& f : files) {
    auto h = partialHash(f.p, size, buf);
    if (!h) drop({f});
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
        if (!h) drop(rp);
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
            case Cmp::BadB: drop(pool[i]); break;
            case Cmp::BadA: firstBad = true; break;
          }
        }
        if (firstBad) {
          drop(pool[0]);
          pool.erase(pool.begin());  // retry the rest without it
          continue;
        }
        if (matched.size() >= 2) emit(matched);
        pool = std::move(rest);
      }
    }
  }
  return out;
}

// One full pass. `changed` is set when a file's size differs from what the walk recorded.
Result scanPass(const Options& o, std::ostream& err, bool& changed) {
  Result r;
  std::error_code ec;

  fs::path root = fs::canonical(o.root, ec);
  if (ec) throw UsageError("cannot access '" + toU8(o.root) + "': " + ec.message());
  if (!fs::is_directory(root, ec)) throw UsageError("'" + toU8(root) + "' is not a directory");
  fs::directory_iterator(root, ec);
  if (ec) throw UsageError("cannot read '" + toU8(root) + "': " + ec.message());
  r.root = toU8(root);

  auto skip = [&](const std::string& path, const std::string& why) {
    ++r.skipped;
    if (o.verbose) err << "warning: " << path << ": " << why << "\n";
  };

  // Exclusions: canonicalize, validate, then prune during traversal.
  std::unordered_set<std::string> excl;
  const std::string rk = pathKey(root);
  const std::string prefix = (!rk.empty() && rk.back() == '/') ? rk : rk + "/";
  for (const auto& e : o.excludes) {
    std::error_code e1, e2;
    fs::path abs = fs::absolute(e, e1);
    fs::path p = fs::weakly_canonical(abs, e2);
    if (e1 || e2 || !fs::is_directory(p, e1)) {
      err << "warning: exclude '" << toU8(e) << "' is not an existing directory; ignored\n";
      continue;
    }
    std::string k = pathKey(p);
    if (k == rk) throw UsageError("the target directory itself is excluded");
    if (k.rfind(prefix, 0) != 0) {
      err << "warning: exclude '" << toU8(e) << "' is outside the target directory; ignored\n";
      continue;
    }
    if (excl.insert(k).second) r.excluded.push_back(toU8(p));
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
      return skip(toU8(p), e.message());
    }
    if (fs::is_symlink(st) || isReparsePoint(p)) {
      it.disable_recursion_pending();
      return;
    }
    if (fs::is_directory(st)) {
      if (excl.count(pathKey(p))) {
        it.disable_recursion_pending();
      } else {
        // skip_permission_denied hides unreadable directories, so probe to count them.
        fs::directory_iterator probe(p, e);
        if (e) {
          it.disable_recursion_pending();
          skip(toU8(p), e.message());
        }
      }
      return;
    }
    if (!fs::is_regular_file(st)) return;  // FIFO, socket, device: never opened
    ++r.filesScanned;
    std::uintmax_t size = de.file_size(e);
    if (e) return skip(toU8(p), e.message());
    if (size == 0 && !o.includeEmpty) return;
    bySize[size].push_back({p, toU8(p)});
  };

  while (it != end) {
    visit(*it);
    it.increment(ec);
    if (ec) {  // shortcut: an iterator error ends the walk, upgrade if partial scans matter
      skip(r.root, ec.message());
      break;
    }
  }

  if (o.afterWalk) o.afterWalk();

  // Stages 2-3, one task per size group with 2+ files (stage 1 drops the rest unread).
  // shortcut: one huge size group is one task and won't parallelize; split stage 3 per bucket if profiling shows it.
  std::vector<std::pair<std::uintmax_t, std::vector<Entry>*>> tasks;
  for (auto& [size, files] : bySize)
    if (files.size() >= 2) tasks.push_back({size, &files});
  std::vector<SizeGroupResult> slots(tasks.size());

  unsigned jobs = o.jobs ? o.jobs : std::max(1u, std::thread::hardware_concurrency());
  jobs = static_cast<unsigned>(std::min<std::size_t>(jobs, tasks.size()));
  std::atomic<std::size_t> next{0};
  std::exception_ptr failure;
  std::atomic<bool> failed{false};
  auto worker = [&] {
    std::vector<char> buf(kBuf), buf2(kBuf);
    try {
      while (!failed) {
        std::size_t i = next++;
        if (i >= tasks.size()) break;
        slots[i] = processSizeGroup(tasks[i].first, *tasks[i].second, o.verbose, buf, buf2);
      }
    } catch (...) {
      if (!failed.exchange(true)) failure = std::current_exception();
    }
  };
  if (jobs <= 1) {
    worker();
  } else {
    std::vector<std::thread> pool;
    for (unsigned t = 0; t < jobs; ++t) pool.emplace_back(worker);
    for (auto& t : pool) t.join();
  }
  if (failure) std::rethrow_exception(failure);

  for (SizeGroupResult& s : slots) {  // size order, so output doesn't depend on thread timing
    for (Group& g : s.groups) r.groups.push_back(std::move(g));
    r.skipped += s.skipped;
    err << s.warnings;
    changed = changed || s.changed;
  }

  std::sort(r.groups.begin(), r.groups.end(), [](const Group& a, const Group& b) {
    return a.size != b.size ? a.size > b.size : a.members[0].path < b.members[0].path;
  });
  return r;
}

}  // namespace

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

}  // namespace dupfinder
