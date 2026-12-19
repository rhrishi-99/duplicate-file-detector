# dupfinder

A read-only command-line tool that scans a directory tree and reports groups of files with identical content. It compares bytes, not names or timestamps, and it never deletes, moves or modifies anything.

- C++17, standard library only (hashing is implemented in the project).
- Builds with CMake 3.15+ on Linux, macOS and Windows.
- The full requirements are in [duplicate_file_detector_requirements_document.md](duplicate_file_detector_requirements_document.md). FR/NFR ids below refer to it.

## Build

```bash
cmake -S . -B build
cmake --build build --config Release
ctest --test-dir build -C Release      # runs the fixture tests
```

On Windows with Visual Studio 2019 Build Tools:

```bash
cmake -S . -B build-msvc -G "Visual Studio 16 2019" -A x64
cmake --build build-msvc --config Release
ctest --test-dir build-msvc -C Release
```

Without CMake, any GCC 9+ or Clang 9+ works:

```bash
g++ -std=c++17 -Wall -Wextra -O2 src/dupfinder.cpp src/main.cpp -o dupfinder
```

The compiler must provide `<filesystem>`. Old MinGW releases (GCC 6) do not.

## Usage

```
dupfinder [OPTIONS] <target_directory>
```

| Option | Meaning |
| :--- | :--- |
| `-h`, `--help` | Show usage and exit 0. Wins over any other argument error. |
| `-e <dir>`, `--exclude <dir>`, `--exclude=<dir>` | Skip a directory and its whole subtree. Repeatable. |
| `-v`, `--verbose` | Print a `warning: <path>: <reason>` line on stderr for each skipped item. |
| `--include-empty` | Treat zero-byte files as duplicates of each other. Ignored by default. |
| `--` | End of options. |

Short flags can't be bundled (`-ve` is an error). Exactly one target directory is required.

```bash
dupfinder ~/photos
dupfinder -e ~/photos/.git -e node_modules -v ~/photos > report.txt
```

### Output

The report and summary go to **stdout**. Warnings and errors go to **stderr**, so redirecting stdout gives a clean report.

```text
Scanning: /path/to/target
Excluded: /path/to/target/.git

Duplicate Group #1 (Size: 2.45 MiB / 2,569,011 bytes):
  - /path/to/target/backup/report_final.pdf
  - /path/to/target/docs/report_v1.pdf

Summary:
  Files scanned: 1,240
  Duplicate groups found: 1
  Redundant copies: 1 (reclaimable space: 2.45 MiB / 2,569,011 bytes)
  Skipped/inaccessible items: 2
```

- Paths are absolute, UTF-8, with forward slashes on every platform, and lines end in `\n`.
- Groups are sorted by size (largest first), then by first path. Paths inside a group are sorted byte-wise. The same tree always produces byte-identical output.
- Sizes use binary units (1 KiB = 1,024 bytes).
- With no duplicates, `No duplicate files found.` is printed before the summary.
- Hard-linked paths are listed with `(hard link)` and add nothing to redundant copies or reclaimable space.

### Exit codes

| Code | Meaning |
| :--- | :--- |
| 0 | Finished, whether or not duplicates were found and even if some items were skipped. |
| 1 | Bad arguments, or the target is missing, not a directory, unreadable, or itself excluded. |
| 2 | Fatal runtime error (unexpected exception, out of memory). |

## How it works

Duplicates are found in three stages. Each stage only looks at groups of two or more candidates, so most files are never read.

1. **Size.** Group files by exact size. A file with a unique size is dropped without reading it.
2. **Partial hash.** Hash the first 4 KiB and last 4 KiB with FNV-1a (64-bit). Files of 8 KiB or less are hashed whole. Group by hash.
3. **Full check.** Hash the full content, then confirm by comparing bytes against the first file of each candidate group. Files that differ go back into the pool and are compared again, so nothing is missed.

Hashes only narrow the candidates. The final answer comes from the byte comparison, so a hash collision can't produce a false positive. All reads use a 64 KiB buffer, so memory use doesn't grow with file size (multi-gigabyte files are fine).

### Safety rules

- **Symlinks are never followed**, whether valid, broken or cyclic. They're skipped silently. Windows junctions and other reparse points are treated the same way.
- **FIFOs, sockets and devices** are skipped without being opened, so they can't block the scan.
- **Unreadable files and directories** are counted as skipped and the scan continues.
- **Files that change mid-scan:** a deleted file is dropped and counted as skipped. If a file's size changed, the whole scan is repeated once so the file is judged by its new size and content. A change during that second pass is dropped and counted as skipped, so there are never more than two passes.
- **Hard links** are detected with `std::filesystem::equivalent()` and collapsed. A set of paths that all point at one file is never reported as a group.
- **Exclusions** are canonicalized and pruned during traversal, so nothing inside them is opened. A missing exclusion, or one outside the target, is a warning. Excluding the target itself is an error. Matching is case-insensitive on Windows only.

## Try it

```bash
dupfinder test-data
dupfinder --include-empty test-data
dupfinder -e test-data/photos/backup test-data
```

## Project layout

| Path | Contents |
| :--- | :--- |
| [src/dupfinder.hpp](src/dupfinder.hpp), [src/dupfinder.cpp](src/dupfinder.cpp) | Scanning, the three stages, report formatting. No `main`. |
| [src/main.cpp](src/main.cpp) | Argument parsing and exit codes only. |
| [tests/test_main.cpp](tests/test_main.cpp) | Builds a fixture tree and checks detection, exclusions, determinism and CLI exit codes. |
| [CMakeLists.txt](CMakeLists.txt) | Library, executable and CTest target. Warnings: `-Wall -Wextra`, or `/W4` on MSVC. |
| [test-data/](test-data) | Small sample tree to try the tool by hand: nested folders, copies, same-name files with different content, empty files. |
| [GLOSSARY.md](GLOSSARY.md) | Definitions of the project's terms (duplicate group, scanned, skipped, and so on). |

## Testing

`ctest` runs one program, `dupfinder_tests`, which creates a temporary tree and checks:

- duplicates across subfolders, regardless of name;
- same name with different content;
- files with identical first and last 4 KiB but a different middle;
- zero-byte files, with and without `--include-empty`;
- hard links;
- exclusions, including a missing one and an excluded target;
- a file that grows after discovery being re-scanned and matched under its new size;
- identical output across two runs;
- the exit codes 0 and 1.

### Not covered by automated tests

- FIFOs, unreadable files and broken or cyclic symlinks. The symlink fixture is created if the OS allows it, but nothing asserts that the link was left out.
- Peak memory with a file over 1 GiB.
- Separation of stdout and stderr.
- Linux and macOS. Development and testing so far were on Windows.

## Known limitations

- Case-insensitive exclusion matching on Windows folds ASCII letters only.
- An error while walking the tree stops the walk and counts as one skipped item, so the result may be partial.
- If a file changes size mid-scan, the whole scan is repeated once, so a scan on a tree that keeps changing can take up to twice as long. A change during the second pass is skipped.
- Hard links are collapsed after the partial-hash stage, not before it as the spec words it. This avoids slow pairwise checks across big groups of same-size files, and the output is the same.
- Out of scope in v1: deleting duplicates, parallel hashing, JSON/CSV output, following symlinks, and scanning more than one root.
