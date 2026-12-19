// Builds a fixture tree and checks the SRS section 5/6 cases. argv[1] = path to the dupfinder executable.
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

#include "../src/dupfinder.hpp"

namespace fs = std::filesystem;
using namespace dupfinder;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { ++failures; std::cerr << "FAIL line " << __LINE__ << ": " #c "\n"; } } while (0)

static void put(const fs::path& p, const std::string& data) {
  fs::create_directories(p.parent_path());
  std::ofstream(p, std::ios::binary) << data;
}

static std::string big(char mid) {  // 20000 bytes: identical 4 KiB head and tail, one middle byte varies
  std::string s(20000, 'x');
  s.replace(0, 4096, std::string(4096, 'h'));
  s.replace(20000 - 4096, 4096, std::string(4096, 't'));
  s[10000] = mid;
  return s;
}

static int run(const std::string& exe, const std::string& args) {
  std::string cmd = "\"" + exe + "\" " + args;
#ifdef _WIN32
  cmd = "\"" + cmd + "\"";
  int rc = std::system((cmd + " >NUL 2>NUL").c_str());
  return rc;
#else
  int rc = std::system((cmd + " >/dev/null 2>&1").c_str());
  return WEXITSTATUS(rc);
#endif
}

int main(int, char** argv) {
  const std::string exe = argv[1];
  fs::path t = fs::temp_directory_path() / "dupfinder_test_tree";
  fs::remove_all(t);

  put(t / "a/one.txt", "same content");
  put(t / "b/two.txt", "same content");
  put(t / "skip/three.txt", "same content");
  put(t / "a/n.txt", "AAAA");
  put(t / "b/n.txt", "BBBB");
  put(t / "l/L1.bin", big('1'));
  put(t / "l/L2.bin", big('1'));
  put(t / "l/L3.bin", big('2'));  // same head/tail/size, different middle
  put(t / "s/A", "aaaaaaaaaa");
  put(t / "s/B", "bbbbbbbbbb");
  put(t / "s/C", "bbbbbbbbbb");
  put(t / "z/z1", "");
  put(t / "z/z2", "");
  put(t / "h/h1", "hardlink content!!");
  put(t / "h/h3", "hardlink content!!");
  std::error_code ec;
  fs::create_hard_link(t / "h/h1", t / "h/h2", ec);
  CHECK(!ec);
  fs::create_symlink(t / "a/one.txt", t / "a/link.txt", ec);  // may be unavailable on Windows; fine

  Options o;
  o.root = t;
  std::ostringstream err;
  Result r = scan(o, err);
  // groups by size desc: 20000, 18 (hard link test), 12, 10
  CHECK(r.groups.size() == 4);
  CHECK(r.groups[0].size == 20000 && r.groups[0].members.size() == 2);
  CHECK(r.groups[1].size == 18 && r.groups[1].members.size() == 3 && r.groups[1].redundant == 1);
  int links = 0;
  for (auto& m : r.groups[1].members) links += m.hardLink;
  CHECK(links == 1);
  CHECK(r.groups[2].size == 12 && r.groups[2].members.size() == 3);
  CHECK(r.groups[3].size == 10 && r.groups[3].members.size() == 2);  // A is not grouped with B/C
  CHECK(err.str().empty());

  o.includeEmpty = true;
  Result re = scan(o, err);
  CHECK(re.groups.size() == 5 && re.groups.back().size == 0 && re.groups.back().members.size() == 2);

  o.includeEmpty = false;
  o.excludes = {t / "skip/", t / "nope"};
  std::ostringstream err2;
  Result rx = scan(o, err2);
  CHECK(rx.excluded.size() == 1);
  CHECK(rx.groups[2].members.size() == 2);  // skip/three.txt pruned
  CHECK(err2.str().find("nope") != std::string::npos);

  o.excludes = {t};
  bool threw = false;
  try { scan(o, err); } catch (const UsageError&) { threw = true; }
  CHECK(threw);

  // a file that changes size after discovery is retried under its new size
  fs::path c = fs::temp_directory_path() / "dupfinder_test_change";
  fs::remove_all(c);
  put(c / "a", std::string(100, 'q'));
  put(c / "b", std::string(200, 'q'));
  put(c / "keep", std::string(100, 'z'));
  Options oc;
  oc.root = c;
  oc.afterWalk = [&] { put(c / "a", std::string(200, 'q')); };
  Result rc = scan(oc, err);
  CHECK(rc.groups.size() == 1 && rc.groups[0].size == 200 && rc.groups[0].members.size() == 2);
  CHECK(rc.skipped == 0);
  fs::remove_all(c);

  // determinism
  o.excludes.clear();
  std::ostringstream o1, o2;
  printReport(o1, scan(o, err));
  printReport(o2, scan(o, err));
  CHECK(o1.str() == o2.str());
  CHECK(o1.str().find("No duplicate") == std::string::npos);

  // formatting
  CHECK(withCommas(2569011) == "2,569,011" && withCommas(999) == "999");
  CHECK(humanSize(14336) == "14.00 KiB");

  // CLI exit codes
  const std::string q = "\"" + t.string() + "\"";
  CHECK(run(exe, "--help") == 0);
  CHECK(run(exe, q) == 0);
  CHECK(run(exe, "--bogus " + q) == 1);
  CHECK(run(exe, "-e") == 1);
  CHECK(run(exe, "\"" + (t / "missing").string() + "\"") == 1);
  CHECK(run(exe, "-e " + q + " " + q) == 1);

  fs::remove_all(t);
  std::cout << (failures ? "FAILED\n" : "all tests passed\n");
  return failures ? 1 : 0;
}
