#include "report.hpp"

#include <cstdio>
#include <ostream>

namespace dupfinder {
namespace {

struct Totals {
  std::uintmax_t copies = 0, reclaim = 0;
};

Totals totals(const Result& r) {
  Totals t;
  for (const Group& g : r.groups) {
    t.copies += g.redundant;
    t.reclaim += g.size * g.redundant;
  }
  return t;
}

}  // namespace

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

std::string jsonString(const std::string& s) {
  std::string o = "\"";
  for (unsigned char c : s) {
    if (c == '"') o += "\\\"";
    else if (c == '\\') o += "\\\\";
    else if (c < 0x20) {
      char b[8];
      std::snprintf(b, sizeof b, "\\u%04x", c);
      o += b;
    } else o += static_cast<char>(c);  // UTF-8 bytes pass through
  }
  return o + "\"";
}

std::string csvField(const std::string& s) {
  if (s.find_first_of(",\"\r\n") == std::string::npos) return s;
  std::string o = "\"";
  for (char c : s) o += c == '"' ? std::string("\"\"") : std::string(1, c);
  return o + "\"";
}

void printReport(std::ostream& out, const Result& r) {
  out << "Scanning: " << r.root << "\n";
  if (!r.excluded.empty()) {
    out << "Excluded: ";
    for (std::size_t i = 0; i < r.excluded.size(); ++i) out << (i ? ", " : "") << r.excluded[i];
    out << "\n";
  }
  out << "\n";

  int n = 0;
  for (const Group& g : r.groups) {
    out << "Duplicate Group #" << ++n << " (Size: " << humanSize(g.size) << " / " << withCommas(g.size) << " bytes):\n";
    for (const Member& m : g.members) out << "  - " << m.path << (m.hardLink ? " (hard link)" : "") << "\n";
    out << "\n";
  }
  if (r.groups.empty()) out << "No duplicate files found.\n\n";

  Totals t = totals(r);
  out << "Summary:\n"
      << "  Files scanned: " << withCommas(r.filesScanned) << "\n"
      << "  Duplicate groups found: " << withCommas(r.groups.size()) << "\n"
      << "  Redundant copies: " << withCommas(t.copies) << " (reclaimable space: " << humanSize(t.reclaim) << " / "
      << withCommas(t.reclaim) << " bytes)\n"
      << "  Skipped/inaccessible items: " << withCommas(r.skipped) << "\n";
}

void printJson(std::ostream& out, const Result& r) {
  out << "{\n  \"root\": " << jsonString(r.root) << ",\n  \"excluded\": [";
  for (std::size_t i = 0; i < r.excluded.size(); ++i) out << (i ? ", " : "") << jsonString(r.excluded[i]);
  out << "],\n  \"groups\": [";
  for (std::size_t gi = 0; gi < r.groups.size(); ++gi) {
    const Group& g = r.groups[gi];
    out << (gi ? "," : "") << "\n    {\"size\": " << g.size << ", \"files\": [";
    for (std::size_t i = 0; i < g.members.size(); ++i)
      out << (i ? ", " : "") << "{\"path\": " << jsonString(g.members[i].path)
          << ", \"hard_link\": " << (g.members[i].hardLink ? "true" : "false") << "}";
    out << "]}";
  }
  Totals t = totals(r);
  out << (r.groups.empty() ? "" : "\n  ") << "],\n  \"summary\": {\"files_scanned\": " << r.filesScanned
      << ", \"groups\": " << r.groups.size() << ", \"redundant_copies\": " << t.copies
      << ", \"reclaimable_bytes\": " << t.reclaim << ", \"skipped\": " << r.skipped << "}\n}\n";
}

void printCsv(std::ostream& out, const Result& r) {
  out << "group,size,path,hard_link\n";
  for (std::size_t gi = 0; gi < r.groups.size(); ++gi)
    for (const Member& m : r.groups[gi].members)
      out << gi + 1 << "," << r.groups[gi].size << "," << csvField(m.path) << "," << (m.hardLink ? "true" : "false")
          << "\n";
}

}  // namespace dupfinder
