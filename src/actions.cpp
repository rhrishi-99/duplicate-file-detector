#include "actions.hpp"

#include <istream>
#include <optional>
#include <ostream>
#include <vector>

#include "content.hpp"
#include "report.hpp"

namespace dupfinder {

std::size_t chooseKeep(const Group& g, Keep rule) {
  // One candidate per object: its first path in sorted order. Members are sorted, so ties keep sorted order.
  std::optional<std::size_t> best;
  std::string bestPath;
  fs::file_time_type bestTime{};
  std::vector<bool> seen;
  for (const Member& m : g.members) {
    if (m.object >= seen.size()) seen.resize(m.object + 1);
    if (seen[m.object]) continue;
    seen[m.object] = true;
    std::error_code ec;
    fs::file_time_type t{};
    if (rule == Keep::Oldest || rule == Keep::Newest) {
      t = fs::last_write_time(fs::u8path(m.path), ec);
      if (ec) continue;  // unreadable time: never chosen by a time rule
    }
    bool better = !best || (rule == Keep::Oldest && t < bestTime) || (rule == Keep::Newest && t > bestTime) ||
                  (rule == Keep::Shortest && m.path.size() < bestPath.size());
    if (better) best = m.object, bestPath = m.path, bestTime = t;
  }
  return best ? *best : g.members[0].object;
}

bool isInside(const fs::path& dir, const std::string& root) {
  std::error_code e1, e2;
  std::string k = pathKey(fs::weakly_canonical(fs::absolute(dir, e1), e2));
  std::string rk = pathKey(fs::u8path(root));
  std::string prefix = (!rk.empty() && rk.back() == '/') ? rk : rk + "/";
  return k == rk || k.rfind(prefix, 0) == 0;
}

ActionSummary act(const Result& r, const ActionOptions& o, std::istream& in, std::ostream& err) {
  ActionSummary s;
  std::vector<char> ba(kBuf), bb(kBuf);
  const bool moving = !o.moveTo.empty();
  const char* verb = moving ? "move" : "delete";
  bool all = o.yes;
  const std::string rootPrefix = r.root.back() == '/' ? r.root : r.root + "/";

  auto fail = [&](const std::string& path, const std::string& why) {
    ++s.failed;
    err << "warning: " << path << ": " << why << "\n";
  };

  // Moves one file; never overwrites. Falls back to copy+verify+remove when rename fails (e.g. across filesystems).
  auto moveFile = [&](const fs::path& src, const std::string& path, std::uintmax_t size) -> bool {
    fs::path dest = o.moveTo / fs::u8path(path.substr(rootPrefix.size()));
    std::error_code ec;
    if (fs::exists(fs::symlink_status(dest, ec))) return fail(path, "destination already exists"), false;
    fs::create_directories(dest.parent_path(), ec);
    if (ec) return fail(path, ec.message()), false;
    fs::rename(src, dest, ec);
    if (!ec) return true;
    if (!fs::copy_file(src, dest, fs::copy_options::none, ec) || compare(src, dest, size, ba, bb) != Cmp::Equal) {
      std::error_code ignore;
      if (!ec) fs::remove(dest, ignore);  // don't leave a bad copy behind
      return fail(path, ec ? ec.message() : "copy did not verify"), false;
    }
    if (!fs::remove(src, ec)) return fail(path, "copied but could not remove original: " + ec.message()), false;
    return true;
  };

  for (std::size_t gi = 0; gi < r.groups.size(); ++gi) {
    const Group& g = r.groups[gi];
    const std::size_t keepObj = chooseKeep(g, o.keep);
    std::string keepPath;
    for (const Member& m : g.members)
      if (m.object == keepObj) { keepPath = m.path; break; }

    if (!all) {
      err << "\nGroup #" << gi + 1 << " (" << humanSize(g.size) << "):\n  keep    " << keepPath << "\n";
      for (const Member& m : g.members)
        if (m.object != keepObj) err << "  " << verb << (moving ? "    " : "  ") << m.path << "\n";
      std::string answer;
      for (;;) {
        err << "[y]es / [n]o / [a]ll remaining / [q]uit? " << std::flush;
        if (!std::getline(in, answer)) answer = "q";  // end of input counts as quit
        if (answer == "y" || answer == "n" || answer == "a" || answer == "q") break;
      }
      if (answer == "q") break;
      if (answer == "n") continue;
      if (answer == "a") all = true;
    }

    // Act on every path of every object except the kept one; an object counts once its paths are all done.
    for (std::size_t obj = 0; obj <= g.redundant; ++obj) {
      if (obj == keepObj) continue;
      bool objectDone = true;
      for (const Member& m : g.members) {
        if (m.object != obj) continue;
        fs::path p = fs::u8path(m.path);
        // Re-verify right before acting: the file may have changed since the scan.
        if (compare(fs::u8path(keepPath), p, g.size, ba, bb) != Cmp::Equal) {
          fail(m.path, "no longer identical to " + keepPath + "; not " + (moving ? "moved" : "deleted"));
          objectDone = false;
          continue;
        }
        std::error_code ec;
        bool ok = moving ? moveFile(p, m.path, g.size) : fs::remove(p, ec);
        if (!moving && !ok) fail(m.path, ec ? ec.message() : "could not delete");
        if (ok) ++s.files;
        else objectDone = false;
      }
      if (objectDone) s.bytes += g.size;
    }
  }
  return s;
}

void printActionSummary(std::ostream& out, const ActionOptions& o, const ActionSummary& s) {
  if (o.moveTo.empty()) out << "  Deleted: " << withCommas(s.files) << " files (" << humanSize(s.bytes) << " freed)\n";
  else out << "  Moved: " << withCommas(s.files) << " files (" << humanSize(s.bytes) << ")\n";
  if (s.failed) out << "  Failed actions: " << withCommas(s.failed) << "\n";
}

}  // namespace dupfinder
