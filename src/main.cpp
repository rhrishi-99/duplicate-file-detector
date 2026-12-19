#include <iostream>

#include "actions.hpp"
#include "dupfinder.hpp"
#include "report.hpp"

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
// _isatty is also true for the NUL device; only a real console has a console mode.
static bool stdinIsConsole() {
  DWORD mode;
  return GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), &mode) != 0;
}
#define STDIN_IS_TTY stdinIsConsole()
#else
#include <unistd.h>
#define STDIN_IS_TTY (isatty(STDIN_FILENO) != 0)
#endif

namespace {
const char* kUsage =
    "Usage: dupfinder [OPTIONS] <target_directory>\n"
    "\n"
    "Find files with identical content under a directory tree.\n"
    "Read-only unless --delete or --move-to is given.\n"
    "\n"
    "Options:\n"
    "  -h, --help            Show this help and exit.\n"
    "  -e, --exclude <dir>   Skip a directory and its subtree. May be repeated.\n"
    "  -v, --verbose         Warn on stderr for each skipped/inaccessible item.\n"
    "      --include-empty   Treat zero-byte files as duplicates of each other.\n"
    "      --format <fmt>    Output format: text (default), json or csv.\n"
    "  -j, --jobs <N>        Hashing threads (default: number of CPU cores).\n"
    "\n"
    "Acting on duplicates (text format only; asks before each group):\n"
    "      --delete          Delete redundant copies.\n"
    "      --move-to <dir>   Move redundant copies into <dir>, keeping relative paths.\n"
    "      --keep <rule>     File to keep per group: first (default), oldest, newest, shortest.\n"
    "      --yes             Act without asking.\n"
    "\n"
    "Exit codes: 0 ok, 1 usage error, 2 fatal error, 3 some actions failed.\n"
    "\n"
    "Examples:\n"
    "  dupfinder -e ~/photos/.git -v ~/photos\n"
    "  dupfinder --format json ~/photos > dupes.json\n"
    "  dupfinder --move-to ~/dupes --keep oldest ~/photos\n";

int usageError(const std::string& msg) {
  std::cerr << "error: " << msg << "\nTry 'dupfinder --help'.\n";
  return 1;
}
}  // namespace

int main(int argc, char** argv) {
  using dupfinder::fs::u8path;
  try {
    dupfinder::Options opt;
    dupfinder::ActionOptions act;
    std::string format = "text";
    bool haveRoot = false, optionsDone = false, help = false;
    std::string bad;  // first argument error; reported unless -h is present
    auto fail = [&](const std::string& m) { if (bad.empty()) bad = m; };

    for (int i = 1; i < argc; ++i) {
      std::string a = argv[i];
      // Options that take a value accept "--opt value" and "--opt=value".
      std::string name = a, value;
      bool inlineValue = false;
      if (a.rfind("--", 0) == 0 && a.find('=') != std::string::npos) {
        name = a.substr(0, a.find('='));
        value = a.substr(a.find('=') + 1);
        inlineValue = true;
      }
      auto takeValue = [&]() -> bool {
        if (inlineValue) return true;
        if (i + 1 < argc) return value = argv[++i], true;
        fail("option '" + name + "' needs an argument");
        return false;
      };

      if (optionsDone || a.empty() || a[0] != '-') {
        if (haveRoot) fail("unexpected extra argument '" + a + "'");
        else opt.root = u8path(a), haveRoot = true;
      } else if (a == "--") optionsDone = true;
      else if (a == "-h" || a == "--help") help = true;
      else if (a == "-v" || a == "--verbose") opt.verbose = true;
      else if (a == "--include-empty") opt.includeEmpty = true;
      else if (a == "--delete") act.del = true;
      else if (a == "--yes") act.yes = true;
      else if (name == "-e" || name == "--exclude") {
        if (takeValue()) opt.excludes.push_back(u8path(value));
      } else if (name == "--format") {
        if (takeValue()) {
          if (value == "text" || value == "json" || value == "csv") format = value;
          else fail("--format must be text, json or csv");
        }
      } else if (name == "-j" || name == "--jobs") {
        if (takeValue()) {
          if (value.empty() || value.size() > 4 || value.find_first_not_of("0123456789") != std::string::npos ||
              std::stoi(value) < 1)
            fail("--jobs must be a positive integer");
          else opt.jobs = static_cast<unsigned>(std::stoi(value));
        }
      } else if (name == "--move-to") {
        if (takeValue()) {
          if (value.empty()) fail("--move-to needs a directory");
          else act.moveTo = u8path(value);
        }
      } else if (name == "--keep") {
        if (takeValue()) {
          if (value == "first") act.keep = dupfinder::Keep::First;
          else if (value == "oldest") act.keep = dupfinder::Keep::Oldest;
          else if (value == "newest") act.keep = dupfinder::Keep::Newest;
          else if (value == "shortest") act.keep = dupfinder::Keep::Shortest;
          else fail("--keep must be first, oldest, newest or shortest");
        }
      } else fail("unknown option '" + a + "'");
    }
    if (help) { std::cout << kUsage; return 0; }
    if (!haveRoot) fail("missing <target_directory>");
    const bool acting = act.del || !act.moveTo.empty();
    if (act.del && !act.moveTo.empty()) fail("--delete and --move-to cannot be combined");
    if (acting && format != "text") fail("--delete and --move-to require --format text");
    if (!acting && (act.yes || act.keep != dupfinder::Keep::First)) fail("--yes and --keep need --delete or --move-to");
    if (acting && !act.yes && !STDIN_IS_TTY) fail("refusing to act without a terminal to ask on; add --yes");
    if (!act.moveTo.empty() && haveRoot) {
      std::error_code ec;
      auto root = dupfinder::fs::canonical(opt.root, ec);
      if (!ec && dupfinder::isInside(act.moveTo, dupfinder::toU8(root)))
        fail("--move-to directory must be outside the target directory");
    }
    if (!bad.empty()) return usageError(bad);

#ifdef _WIN32
    _setmode(_fileno(stdout), _O_BINARY);  // emit \n, not \r\n, so output matches other platforms
#endif
    dupfinder::Result r;
    try {
      r = dupfinder::scan(opt, std::cerr);
    } catch (const dupfinder::UsageError& e) {
      return usageError(e.what());
    }

    if (format == "json") dupfinder::printJson(std::cout, r);
    else if (format == "csv") dupfinder::printCsv(std::cout, r);
    else dupfinder::printReport(std::cout, r);
    std::cout.flush();
    if (!acting) return 0;

    dupfinder::ActionSummary s = dupfinder::act(r, act, std::cin, std::cerr);
    dupfinder::printActionSummary(std::cout, act, s);
    std::cout.flush();
    return s.failed ? 3 : 0;
  } catch (const std::exception& e) {
    std::cerr << "fatal: " << e.what() << "\n";
    return 2;
  } catch (...) {
    std::cerr << "fatal: unknown error\n";
    return 2;
  }
}
