# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Status

Implemented per the SRS: [duplicate_file_detector_requirements_document.md](duplicate_file_detector_requirements_document.md) is the source of truth, and the FR/NFR ids below refer to it. Code is split into `src/dupfinder.{hpp,cpp}` (scan, detect, report; no `main`), `src/main.cpp` (CLI only) and `tests/test_main.cpp` (one fixture-tree test program).

## Build and test

CMake 4.4 is installed at `C:\Program Files\CMake\bin` (not on the bash PATH). The `g++` on PATH is MinGW 6.3, which has no `<filesystem>`. Use MSYS2's GCC 15 instead:

```bash
export PATH="/c/msys64/mingw64/bin:$PATH"
g++ -std=c++17 -Wall -Wextra -O2 src/dupfinder.cpp src/main.cpp -o build/dupfinder.exe
g++ -std=c++17 -Wall -Wextra -O2 src/dupfinder.cpp tests/test_main.cpp -o build/tests.exe
./build/tests.exe "$(pwd)/build/dupfinder.exe"   # all tests in one program; no single-test runner
```

With CMake (verified with MSVC 2019, `/W4`, no warnings): `cmake -S . -B build-msvc -G "Visual Studio 16 2019" -A x64 && cmake --build build-msvc --config Release && ctest --test-dir build-msvc -C Release`. Run one test with `ctest -R fixtures`.

## Project

`dupfinder`: a read-only C++17 CLI that scans one directory tree and reports groups of files with identical content. Usage: `dupfinder [-h] [-e <dir>]... [-v] [--include-empty] <target_directory>`.

- Standard library only: no third-party libraries, and hashing is written in-project.
- Build with CMake 3.15+.
- Must build warning-free on GCC 9, Clang 9 and MSVC 2019 (`-Wall -Wextra` or `/W4`) on Linux, macOS and Windows.
- Never deletes, moves or modifies files.

## Design constraints that span files

- **Three-stage pipeline (FR-6).** Each stage only processes groups of two or more files.
  1. Group by size (no I/O).
  2. Group by FNV-1a 64 hash of the first and last 4 KiB (the whole file if it is 8 KiB or smaller).
  3. Compute a full-content hash, then confirm with a chunked byte-by-byte compare against the group's first file.
  - Hashes only narrow candidates. Byte comparison decides, so there are no false positives.
  - All reads use one 64 KiB buffer, and memory use must not depend on file size (NFR-2).
- **Symlinks are never followed (FR-5).**
  - Check `symlink_status()` or `is_symlink()` before `is_regular_file()`, because `is_regular_file()` follows symlinks.
  - Skip symlinks silently, without counting them as scanned or skipped.
  - Treat Windows junctions and reparse points as symlinks.
  - Skip FIFOs, sockets and devices without opening them.
- **Error handling (FR-5, NFR-3).**
  - Use only the `std::error_code` overloads of `<filesystem>`, including `increment(ec)`.
  - Construct the iterator with `skip_permission_denied`.
  - No exception may escape `main`; catch at top level and exit 2.
  - Unreadable items increment the skipped count. They print a warning to stderr only with `-v`.
- **Exclusions (FR-4).**
  - Canonicalize with `weakly_canonical` after resolving against the cwd.
  - Compare case-insensitively on Windows only.
  - Prune during traversal with `disable_recursion_pending()`.
  - A missing exclusion or one outside the root is a warning, not an error. Excluding the root itself exits 1.
- **Hard links (FR-7).**
  - Collapse files that are `equivalent()`. The code does this after Stage 2, inside each partial-hash group, instead of before it, to avoid O(n²) calls across large size groups. A set that is all hard links to one object is not a group.
  - Still list them, marked `(hard link)`.
  - They add nothing to redundant copies or reclaimable space.
- **Changed during scan (FR-8).** If a file can't be opened or its size differs from the Stage 1 size, drop it, count it as skipped, and discard any group left with fewer than two files. If a dropped file's size changed, `scan()` repeats the whole pass once (first-pass warnings are buffered and thrown away); changes in the second pass are just skipped.
- **Zero-byte files (FR-2).** Counted in "Files scanned" but not grouped, unless `--include-empty` is given. Then they form one group.
- **Deterministic output (FR-3).**
  - Sort groups by size descending, with ties broken by the first path.
  - Sort paths within a group lexicographically.
  - Print absolute canonical paths as UTF-8 (`u8string()`).
  - Binary units (KiB = 1024) with two decimals, plus exact bytes with thousands separators.
- **Streams (NFR-4).** The report and summary go to stdout. Warnings and errors go to stderr. The summary is always printed.
- **Exit codes.** 0 is success, even if items were skipped. 1 is bad arguments or an invalid, unreadable or excluded root. 2 is a fatal runtime error.
- **Sizes.** Use `std::uintmax_t` or `std::uint64_t` throughout. Files over 4 GiB must work.

## Testing

SRS §6 requires a fixture script (shell or CMake/CTest) that builds a tree covering each §5 edge case. Cases include symlinks, a FIFO, unreadable entries, hard links, same-name files with different content, and files with identical head and tail but different middles. The tests must assert byte-identical stdout across runs and that stdout and stderr stay separate.
