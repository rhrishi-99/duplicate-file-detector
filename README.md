# dupfinder

[![CI](https://github.com/rhrishi-99/duplicate-file-detector/actions/workflows/ci.yml/badge.svg)](https://github.com/rhrishi-99/duplicate-file-detector/actions/workflows/ci.yml)

A command-line tool that scans a directory tree and reports groups of files with identical content. It compares bytes, not names or timestamps. It is **read-only** unless you ask it to delete or move duplicates, and even then it asks before each group.

- C++17, standard library only (hashing is implemented in the project).
- Builds with CMake 3.15+ on Linux, macOS and Windows.
- The full requirements are in [duplicate_file_detector_requirements_document.md](duplicate_file_detector_requirements_document.md) (v2.0). FR/NFR ids below refer to it.

## Build

```bash
cmake -S . -B build
cmake --build build --config Release
ctest --test-dir build -C Release -LE slow   # fast tests
ctest --test-dir build -C Release -L slow    # 1 GiB memory test (needs ~2 GiB free disk on some filesystems)
```

On Windows with Visual Studio 2019 Build Tools, add `-G "Visual Studio 16 2019" -A x64` to the first command. Add `-DDUPFINDER_WERROR=ON` to treat warnings as errors, as CI does.

Without CMake, any GCC 9+ or Clang 9+ works:

```bash
g++ -std=c++17 -Wall -Wextra -O2 -pthread src/dupfinder.cpp src/content.cpp src/report.cpp src/actions.cpp src/main.cpp -o dupfinder
```

The compiler must provide `<filesystem>`. Old MinGW releases (GCC 6) do not.

## Usage

```
dupfinder [OPTIONS] <target_directory>
```

| Option | Meaning |
| :--- | :--- |
| `-h`, `--help` | Show usage and exit 0. Wins over any other argument error. |
| `-e <dir>`, `--exclude <dir>` | Skip a directory and its whole subtree. Repeatable. |
| `-v`, `--verbose` | Print a `warning: <path>: <reason>` line on stderr for each skipped item. |
| `--include-empty` | Treat zero-byte files as duplicates of each other. Ignored by default. |
| `--format text\|json\|csv` | Output format. Default `text`. |
| `-j <N>`, `--jobs <N>` | Hashing threads. Default: number of CPU cores. |
| `--delete` | Delete redundant copies, asking per group. |
| `--move-to <dir>` | Move redundant copies into `<dir>`, asking per group. |
| `--keep first\|oldest\|newest\|shortest` | Which file each group keeps. Default `first` (first path in sorted order). |
| `--yes` | Act without asking. |
| `--` | End of options. |

Options that take a value also accept `--opt=value`. Short flags can't be bundled (`-ve` is an error). Exactly one target directory is required.

```bash
dupfinder ~/photos
dupfinder -e ~/photos/.git -v ~/photos > report.txt
dupfinder --format json ~/photos > dupes.json
dupfinder --move-to ~/dupes --keep oldest ~/photos
```

### Output

Results go to **stdout**. Warnings, errors and prompts go to **stderr**, so redirecting stdout gives clean output.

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
- Groups are sorted by size (largest first), then by first path. Paths inside a group are sorted byte-wise. The same tree always produces byte-identical output, whatever the `-j` value.
- Sizes use binary units (1 KiB = 1,024 bytes).
- With no duplicates, `No duplicate files found.` is printed before the summary.
- Hard-linked paths are listed with `(hard link)` and add nothing to redundant copies or reclaimable space.

**JSON** (`--format json`) is one object:

```json
{
  "root": "/path/to/target",
  "excluded": [],
  "groups": [
    {"size": 14336, "files": [{"path": "/path/to/target/a.png", "hard_link": false}, {"path": "/path/to/target/b.png", "hard_link": false}]}
  ],
  "summary": {"files_scanned": 1240, "groups": 1, "redundant_copies": 1, "reclaimable_bytes": 14336, "skipped": 0}
}
```

**CSV** (`--format csv`) has one row per file and no summary:

```csv
group,size,path,hard_link
1,14336,/path/to/target/a.png,false
1,14336,/path/to/target/b.png,false
```

### Deleting or moving duplicates

`--delete` and `--move-to` only work with the text format. After the report, each group is shown with the file it keeps and the files it would act on:

```text
Group #1 (2.45 MiB):
  keep    /path/to/target/docs/report_v1.pdf
  delete  /path/to/target/backup/report_final.pdf
[y]es / [n]o / [a]ll remaining / [q]uit?
```

The rules:
- **Kept file:** one per group, chosen by `--keep`. Ties fall back to sorted order.
- **Hard links:** the kept file's hard links are never touched. Every path of a removed file is acted on, since removing only one name frees no space.
- **Re-checked first:** each file is compared byte by byte with the kept file right before it is touched. If it changed since the scan, it is left alone and counted as failed.
- **Moves** keep each file's path relative to the target, under `<dir>`. `<dir>` must be outside the target. An existing file is never overwritten. Across filesystems, the file is copied, verified, then removed.
- **No silent runs:** without `--yes`, if stdin isn't a terminal (a pipe or a script), it refuses with exit code 1 before scanning.

The summary then adds `Deleted: N files (X freed)` or `Moved: N files (X)`, plus `Failed actions: N` if any failed.

### Exit codes

| Code | Meaning |
| :--- | :--- |
| 0 | Finished, whether or not duplicates were found and even if some items were skipped. |
| 1 | Bad arguments, or the target is missing, not a directory, unreadable, or itself excluded. Also an action with no terminal and no `--yes`. |
| 2 | Fatal runtime error (unexpected exception, out of memory). |
| 3 | Scan finished, but at least one delete or move failed or was skipped by the re-check. |

## How it works

Duplicates are found in three stages. Each stage only looks at groups of two or more candidates, so most files are never read.

1. **Size.** Group files by exact size. A file with a unique size is dropped without reading it.
2. **Partial hash.** Hash the first 4 KiB and last 4 KiB with xxHash64. Files of 8 KiB or less are hashed whole. Group by hash.
3. **Full check.** Hash the full content, then confirm by comparing bytes against the first file of each candidate group. Files that differ go back into the pool and are compared again, so nothing is missed.

Hashes only narrow the candidates. The final answer comes from the byte comparison, so a hash collision can't produce a false positive. All reads use a 64 KiB buffer per thread, so memory use doesn't grow with file size.

Stages 2 and 3 run on a thread pool, one task per size group. Results are merged in size order, so output doesn't depend on thread timing.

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
dupfinder --format csv test-data
```

## Project layout

| Path | Contents |
| :--- | :--- |
| [src/dupfinder.hpp](src/dupfinder.hpp), [src/dupfinder.cpp](src/dupfinder.cpp) | The scan: traversal, exclusions, the per-size-group stages, the thread pool, the FR-8 re-scan. |
| [src/content.hpp](src/content.hpp), [src/content.cpp](src/content.cpp) | Reading file content: xxHash64, partial and full hashes, byte comparison. |
| [src/report.hpp](src/report.hpp), [src/report.cpp](src/report.cpp) | Text, JSON and CSV output. |
| [src/actions.hpp](src/actions.hpp), [src/actions.cpp](src/actions.cpp) | `--keep` rules, prompts, delete and move. |
| [src/main.cpp](src/main.cpp) | Argument parsing and exit codes only. |
| [tests/test_main.cpp](tests/test_main.cpp) | Fixture tests (see below). |
| [tests/test_memory.cpp](tests/test_memory.cpp) | Peak-memory test on two 1 GiB files (label `slow`). |
| [CMakeLists.txt](CMakeLists.txt) | Library, executable, tests. Warnings: `-Wall -Wextra`, or `/W4` on MSVC. |
| [.github/workflows/ci.yml](.github/workflows/ci.yml) | CI: build and test on Linux, macOS and Windows with warnings as errors. |
| [test-data/](test-data) | Small sample tree to try the tool by hand. |
| [GLOSSARY.md](GLOSSARY.md) | Definitions of the project's terms. |

## Testing

`dupfinder_tests` creates temporary trees and checks:

- xxHash64 against reference vectors, including streaming in uneven pieces;
- duplicates across subfolders, regardless of name, and same-name files with different content;
- files with identical first and last 4 KiB but a different middle;
- zero-byte files, hard links, exclusions, and a file that grows after discovery (the FR-8 re-scan);
- identical output across runs and across thread counts (1 and 8);
- JSON and CSV escaping, and that every file appears in both formats;
- delete and move with each `--keep` rule, hard-linked removals, no overwrite on move, the pre-action re-check, and the prompt answers;
- on Linux and macOS: a FIFO (doesn't block), unreadable file and directory (skipped and counted), and symlinks to a file, broken and cyclic (not followed);
- CLI exit codes, including refused action combinations.

`dupfinder_memtest` (label `slow`) scans two identical 1 GiB files and checks that peak memory grows by less than 32 MiB.

CI runs the fast tests on Ubuntu, macOS and Windows, and the memory test on Ubuntu.

### Not covered by automated tests

- The prompts against a real terminal. The prompt logic is tested through streams.
- Moving across filesystems (the copy, verify, remove fallback).
- Separation of stdout and stderr.

## Known limitations

- Case-insensitive exclusion matching on Windows folds ASCII letters only.
- An error while walking the tree stops the walk and counts as one skipped item, so the result may be partial.
- If a file changes size mid-scan, the whole scan is repeated once, so a scan on a tree that keeps changing can take up to twice as long.
- One very large size group is a single thread task, so it doesn't benefit from `-j`.
- Hard links are collapsed after the partial-hash stage, not before it as the spec words it. This avoids slow pairwise checks across big groups of same-size files, and the output is the same.
- Out of scope: replacing duplicates with hard links, following symlinks, and scanning more than one root.
