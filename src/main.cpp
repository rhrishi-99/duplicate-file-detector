#include <iostream>

#include "dupfinder.hpp"

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace {
const char* kUsage =
    "Usage: dupfinder [OPTIONS] <target_directory>\n"
    "\n"
    "Find files with identical content under a directory tree. Read-only.\n"
    "\n"
    "Options:\n"
    "  -h, --help            Show this help and exit.\n"
    "  -e, --exclude <dir>   Skip a directory and its subtree. May be repeated.\n"
    "  -v, --verbose         Warn on stderr for each skipped/inaccessible item.\n"
    "      --include-empty   Treat zero-byte files as duplicates of each other.\n"
    "\n"
    "Example:\n"
    "  dupfinder -e ~/photos/.git -v ~/photos\n";

int usageError(const std::string& msg) {
  std::cerr << "error: " << msg << "\nTry 'dupfinder --help'.\n";
  return 1;
}
}  // namespace

int main(int argc, char** argv) {
  try {
    dupfinder::Options opt;
    bool haveRoot = false, optionsDone = false, help = false;
    std::string bad;  // first argument error; reported unless -h is present

    for (int i = 1; i < argc; ++i) {
      std::string a = argv[i];
      if (optionsDone || a.empty() || a[0] != '-') {
        if (haveRoot) { if (bad.empty()) bad = "unexpected extra argument '" + a + "'"; }
        else { opt.root = dupfinder::fs::u8path(a); haveRoot = true; }
      } else if (a == "--") optionsDone = true;
      else if (a == "-h" || a == "--help") help = true;
      else if (a == "-v" || a == "--verbose") opt.verbose = true;
      else if (a == "--include-empty") opt.includeEmpty = true;
      else if (a == "-e" || a == "--exclude") {
        if (i + 1 < argc) opt.excludes.push_back(dupfinder::fs::u8path(argv[++i]));
        else if (bad.empty()) bad = "option '" + a + "' needs an argument";
      } else if (a.rfind("--exclude=", 0) == 0) opt.excludes.push_back(dupfinder::fs::u8path(a.substr(10)));
      else if (bad.empty()) bad = "unknown option '" + a + "'";
    }
    if (help) { std::cout << kUsage; return 0; }
    if (bad.empty() && !haveRoot) bad = "missing <target_directory>";
    if (!bad.empty()) return usageError(bad);

#ifdef _WIN32
    _setmode(_fileno(stdout), _O_BINARY);  // emit \n, not \r\n, so output matches other platforms
#endif
    try {
      dupfinder::printReport(std::cout, dupfinder::scan(opt, std::cerr));
    } catch (const dupfinder::UsageError& e) {
      return usageError(e.what());
    }
    std::cout.flush();
    return 0;
  } catch (const std::exception& e) {
    std::cerr << "fatal: " << e.what() << "\n";
    return 2;
  } catch (...) {
    std::cerr << "fatal: unknown error\n";
    return 2;
  }
}
