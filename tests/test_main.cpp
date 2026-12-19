// Builds fixture trees and checks the SRS section 5/6 cases. argv[1] = path to the dupfinder executable.
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

#include "../src/actions.hpp"
#include "../src/content.hpp"
#include "../src/dupfinder.hpp"
#include "../src/report.hpp"

#ifndef _WIN32
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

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

// Runs the CLI with stdin, stdout and stderr redirected (so stdin is never a terminal).
static int run(const std::string& exe, const std::string& args) {
  std::string cmd = "\"" + exe + "\" " + args;
#ifdef _WIN32
  return std::system(("\"" + cmd + " <NUL >NUL 2>NUL\"").c_str());
#else
  int rc = std::system((cmd + " </dev/null >/dev/null 2>&1").c_str());
  return WEXITSTATUS(rc);
#endif
}

static fs::path fresh(const std::string& name) {
  fs::path p = fs::temp_directory_path() / name;
  fs::remove_all(p);
  return p;
}

static Result quietScan(const fs::path& root) {
  Options o;
  o.root = root;
  std::ostringstream err;
  return scan(o, err);
}

static std::string keptPath(const Group& g, std::size_t obj) {
  for (const Member& m : g.members)
    if (m.object == obj) return m.path;
  return "";
}

static std::string name(const std::string& path) { return fs::u8path(path).filename().u8string(); }

static void testHash() {
  CHECK(xxh64("", 0) == 0xef46db3751d8e999ull);
  CHECK(xxh64("a", 1) == 0xd24ec4f1a98c6e5bull);
  CHECK(xxh64("abc", 3) == 0x44bc2cf5ad770999ull);
  CHECK(xxh64("Nobody inspects the spammish repetition", 39) == 0xfbcea83c8a378bf1ull);
  std::string k(1000, '\0');
  for (int i = 0; i < 1000; ++i) k[i] = static_cast<char>(i % 251);
  CHECK(xxh64(k.data(), k.size()) == 0xf306f04aa88b54d3ull);
  Xxh64 h;  // streaming in uneven pieces must match one-shot
  for (std::size_t off = 0, step = 1; off < k.size(); off += step, step = step * 3 % 97 + 1)
    h.update(k.data() + off, std::min(step, k.size() - off));
  CHECK(h.digest() == 0xf306f04aa88b54d3ull);
}

static void testFormats(const Result& r) {
  CHECK(jsonString("a\"b\\c\n\x01") == "\"a\\\"b\\\\c\\u000a\\u0001\"");
  CHECK(jsonString("caf\xc3\xa9") == "\"caf\xc3\xa9\"");  // UTF-8 passes through
  CHECK(csvField("plain") == "plain");
  CHECK(csvField("a,b") == "\"a,b\"");
  CHECK(csvField("say \"hi\"") == "\"say \"\"hi\"\"\"");

  std::size_t members = 0;
  for (const Group& g : r.groups) members += g.members.size();
  std::ostringstream js, cs;
  printJson(js, r);
  printCsv(cs, r);
  CHECK(js.str().find("\"groups\": [") != std::string::npos);
  CHECK(js.str().find("\"redundant_copies\": ") != std::string::npos);
  std::size_t rows = 0;
  for (char c : cs.str()) rows += c == '\n';
  CHECK(rows == members + 1);  // header + one row per file
  for (const Group& g : r.groups)
    for (const Member& m : g.members) CHECK(js.str().find(jsonString(m.path)) != std::string::npos);
}

static void testActions() {
  std::ostringstream err;
  std::istringstream none;

  // Delete, keep first; hard-linked redundant object loses all of its paths.
  fs::path d = fresh("dupfinder_test_delete");
  put(d / "a", "dup data 1234");
  put(d / "b", "dup data 1234");
  put(d / "c", "dup data 1234");
  put(d / "h/k", "hard data");
  put(d / "h/z1", "hard data");
  fs::create_hard_link(d / "h/z1", d / "h/z2");
  ActionOptions ao;
  ao.del = true;
  ao.yes = true;
  ActionSummary s = act(quietScan(d), ao, none, err);
  CHECK(fs::exists(d / "a") && !fs::exists(d / "b") && !fs::exists(d / "c"));
  CHECK(fs::exists(d / "h/k") && !fs::exists(d / "h/z1") && !fs::exists(d / "h/z2"));
  CHECK(s.files == 4 && s.failed == 0 && s.bytes == 2 * 13 + 9);
  CHECK(quietScan(d).groups.empty());
  fs::remove_all(d);

  // Keep rules.
  fs::path k = fresh("dupfinder_test_keep");
  for (const char* n : {"a_long", "bb", "c"}) put(k / n, "keep me");
  auto now = fs::file_time_type::clock::now();
  fs::last_write_time(k / "a_long", now);
  fs::last_write_time(k / "bb", now - std::chrono::hours(100));
  fs::last_write_time(k / "c", now - std::chrono::hours(50));
  Group g = quietScan(k).groups.at(0);
  CHECK(name(keptPath(g, chooseKeep(g, Keep::First))) == "a_long");
  CHECK(name(keptPath(g, chooseKeep(g, Keep::Shortest))) == "c");
  CHECK(name(keptPath(g, chooseKeep(g, Keep::Oldest))) == "bb");
  CHECK(name(keptPath(g, chooseKeep(g, Keep::Newest))) == "a_long");
  fs::remove_all(k);

  // Move keeps relative paths and never overwrites.
  fs::path v = fresh("dupfinder_test_move"), dest = fresh("dupfinder_test_move_dest");
  put(v / "p/a", "move me");
  put(v / "q/b", "move me");
  put(v / "r/c", "move me");
  put(dest / "r/c", "already here");
  ActionOptions mo;
  mo.moveTo = dest;
  mo.yes = true;
  s = act(quietScan(v), mo, none, err);
  CHECK(fs::exists(v / "p/a") && !fs::exists(v / "q/b") && fs::exists(dest / "q/b"));
  CHECK(fs::exists(v / "r/c"));  // destination existed
  CHECK(s.files == 1 && s.failed == 1);
  CHECK(isInside(v / "p", toU8(fs::canonical(v))) && !isInside(dest, toU8(fs::canonical(v))));
  fs::remove_all(v);
  fs::remove_all(dest);

  // Re-verification: a file changed after the scan is not deleted.
  fs::path e = fresh("dupfinder_test_reverify");
  put(e / "a", "same same");
  put(e / "b", "same same");
  Result re = quietScan(e);
  put(e / "b", "diff diff");
  s = act(re, ao, none, err);
  CHECK(fs::exists(e / "b") && s.files == 0 && s.failed == 1);
  fs::remove_all(e);

  // Prompts: an invalid answer re-asks, "n" skips, end of input quits.
  fs::path p = fresh("dupfinder_test_prompt");
  put(p / "a", "group one!");
  put(p / "b", "group one!");
  put(p / "c", "two");
  put(p / "d", "two");
  ActionOptions po;
  po.del = true;
  std::istringstream answers("x\nn\n");
  std::ostringstream perr;
  s = act(quietScan(p), po, answers, perr);
  CHECK(s.files == 0 && fs::exists(p / "b") && fs::exists(p / "d"));
  CHECK(perr.str().find("keep") != std::string::npos);
  std::istringstream yesThenEnd("y\n");
  s = act(quietScan(p), po, yesThenEnd, perr);
  CHECK(s.files == 1 && !fs::exists(p / "b") && fs::exists(p / "d"));  // larger group first
  fs::remove_all(p);
}

#ifndef _WIN32
static void testPosix() {
  fs::path t = fresh("dupfinder_test_posix");
  put(t / "real.txt", "posix content");
  put(t / "locked.txt", "posix content");          // would be a duplicate if readable
  put(t / "lockdir/inside.txt", "posix content");  // likewise
  CHECK(mkfifo((t / "pipe").c_str(), 0644) == 0);  // opening it would block the scan
  fs::create_symlink(t / "real.txt", t / "link.txt");
  fs::create_symlink(t / "nowhere", t / "broken");
  fs::create_directory_symlink(t, t / "loop");
  const bool root = geteuid() == 0;  // root ignores permission bits
  chmod((t / "locked.txt").c_str(), 0);
  chmod((t / "lockdir").c_str(), 0);

  Options o;
  o.root = t;
  std::ostringstream err;
  Result r = scan(o, err);
  if (!root) {
    CHECK(r.filesScanned == 2);  // real.txt, locked.txt; links, FIFO and the unreadable dir's file excluded
    CHECK(r.skipped == 2);       // locked.txt and lockdir
    CHECK(r.groups.empty());
  }
  for (const Group& g : r.groups)
    for (const Member& m : g.members) CHECK(m.path.find("link") == std::string::npos);

  chmod((t / "lockdir").c_str(), 0755);
  chmod((t / "locked.txt").c_str(), 0644);
  fs::remove_all(t);
}
#endif

int main(int, char** argv) {
  const std::string exe = argv[1];
  testHash();

  fs::path t = fresh("dupfinder_test_tree");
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
  for (const Group& g : r.groups)
    for (const Member& m : g.members) CHECK(m.path.find("link.txt") == std::string::npos);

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
  fs::path c = fresh("dupfinder_test_change");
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

  // determinism, across runs and thread counts
  o.excludes.clear();
  std::ostringstream o1, o2, o8;
  o.jobs = 1;
  printReport(o1, scan(o, err));
  printReport(o2, scan(o, err));
  o.jobs = 8;
  printReport(o8, scan(o, err));
  CHECK(o1.str() == o2.str());
  CHECK(o1.str() == o8.str());
  CHECK(o1.str().find("No duplicate") == std::string::npos);

  // formatting
  CHECK(withCommas(2569011) == "2,569,011" && withCommas(999) == "999");
  CHECK(humanSize(14336) == "14.00 KiB");
  testFormats(r);

  // CLI exit codes
  const std::string q = "\"" + t.string() + "\"";
  CHECK(run(exe, "--help") == 0);
  CHECK(run(exe, q) == 0);
  CHECK(run(exe, "--format json " + q) == 0);
  CHECK(run(exe, "--format=csv -j 2 " + q) == 0);
  CHECK(run(exe, "--bogus " + q) == 1);
  CHECK(run(exe, "-e") == 1);
  CHECK(run(exe, "\"" + (t / "missing").string() + "\"") == 1);
  CHECK(run(exe, "-e " + q + " " + q) == 1);
  CHECK(run(exe, "--format xml " + q) == 1);
  CHECK(run(exe, "-j 0 " + q) == 1);
  CHECK(run(exe, "--delete " + q) == 1);                    // no terminal and no --yes
  CHECK(run(exe, "--delete --yes --format json " + q) == 1);
  CHECK(run(exe, "--delete --move-to x --yes " + q) == 1);
  CHECK(run(exe, "--yes " + q) == 1);                       // --yes without an action
  CHECK(run(exe, "--move-to \"" + (t / "a").string() + "\" --yes " + q) == 1);  // inside the root
  CHECK(fs::exists(t / "b/two.txt"));                       // none of the refused runs touched files

  testActions();
#ifndef _WIN32
  testPosix();
#endif

  fs::remove_all(t);
  std::cout << (failures ? "FAILED\n" : "all tests passed\n");
  return failures ? 1 : 0;
}
