# Software Requirements Specification (SRS)
## Duplicate File Detector (C++ CLI Application)

**Version:** 2.0 (adds output formats, parallel hashing, actions on duplicates; hash changed to xxHash64)

---

## 1. Introduction

### 1.1 Purpose
This document defines the functional, non-functional, and technical requirements for the **Duplicate File Detector**, a command-line interface (CLI) application written in C++. The application scans a specified directory tree, identifies files with identical content, and reports grouped duplicates to the user efficiently and safely.

### 1.2 Scope
The application is a standalone command-line utility. It traverses file systems recursively, compares files based strictly on their binary content (ignoring filenames and metadata), and outputs structured results. It is **read-only** unless an action flag (`--delete` or `--move-to`, see FR-11) is given.

### 1.3 Out of Scope (v2)
* Replacing duplicates with hard links.
* Following symbolic links (see FR-5).
* Scanning more than one root directory per invocation.

### 1.4 Target Environment
* **Language:** C++17 or newer, using `<filesystem>`.
* **Dependencies:** C++ standard library only. No third-party libraries (all hashing is implemented within the project).
* **Platforms:** Linux, macOS (10.15+), Windows (10+).
* **Minimum toolchains:** GCC 9, Clang 9 (Apple Clang 11), MSVC 2019 (v16.x).
* **Build system:** CMake 3.15 or newer.
* **Interface:** Command-Line Interface (CLI).

### 1.5 Definitions
| Term | Meaning |
| :--- | :--- |
| **Regular file** | A filesystem entry whose own type (not following symlinks, i.e. `symlink_status()`) is `regular`. |
| **Duplicate group** | A set of two or more distinct regular files with byte-for-byte identical content. |
| **Redundant copy** | Every file in a duplicate group except one. A group of *k* files has *k − 1* redundant copies. |
| **Reclaimable space** | Sum over all groups of `file_size × (k − 1)`, excluding hard links (see FR-7). |
| **Size units** | Binary units: 1 KiB = 1,024 bytes, 1 MiB = 1,024 KiB, 1 GiB = 1,024 MiB. |

---

## 2. Functional Requirements

### FR-1: Recursive Directory Scanning
* **Description:** The application must accept a target root directory path and recursively traverse all subdirectories to discover regular files.
* **Details:**
  * Must validate that the provided root path exists, is a directory, and is readable; otherwise exit with code `1`.
  * The root path is canonicalized (`std::filesystem::canonical`) before scanning and is the basis for all printed paths.
  * Must handle deeply nested directory structures without crashing (iterative traversal via `recursive_directory_iterator`; no application-level recursion).

### FR-2: Content-Based Duplicate Detection
* **Description:** The application must identify duplicate files strictly by their binary content, independent of filename, file extension, or timestamps.
* **Details:**
  * Two files with different names but identical byte sequences must be reported as duplicates.
  * Two files with the same name but different content must **not** be reported as duplicates.
  * Reported duplicates must have zero false positives: every group must be confirmed by full byte-by-byte comparison (see FR-6).
  * **Zero-byte files:** ignored by default (not hashed, not grouped, but counted in "Files scanned"). When `--include-empty` is given, all zero-byte files form a single duplicate group (if there are two or more).

### FR-3: Duplicate Group Display
* **Description:** The application must output all identified duplicate groups in a clear, readable, and deterministic format on `stdout`.
* **Details:**
  * Each group header shows the file size in human-readable binary units (two decimal places) **and** exact bytes with thousands separators.
  * Each group lists the **absolute canonical paths** of all files in the group.
  * Paths are printed as UTF-8 (`path::u8string()`) on all platforms.
  * **Ordering:** groups are sorted by file size, descending; ties are broken by the first path in the group (lexicographic). Paths within a group are sorted lexicographically.
  * If no duplicates are found, print `No duplicate files found.` before the summary.
  * A summary is always printed at the end of the run (see §4.3), containing:
    * **Files scanned:** number of regular files discovered after exclusions (including zero-byte files and files with unique sizes).
    * **Duplicate groups found**
    * **Redundant copies** and **reclaimable space**
    * **Skipped/inaccessible items:** count of entries that could not be read or were dropped (see FR-5, FR-8).

### FR-4: Directory Exclusion
* **Description:** The application must allow users to exclude one or more directories from being scanned.
* **Details:**
  * Exclusions are given via `-e <path>` / `--exclude <path>` and may be repeated.
  * **Resolution:** relative exclusion paths are resolved against the current working directory, then canonicalized (`weakly_canonical`) so that trailing slashes, `.`/`..` segments, and symlinked path components are normalized before comparison.
  * **Matching:** a directory is excluded if its canonical path equals an exclusion path. Comparison is case-insensitive on Windows and case-sensitive elsewhere.
  * **Pruning:** excluded directories must be skipped during traversal, before descending into them (`recursive_directory_iterator::disable_recursion_pending()`), so none of their contents are ever read.
  * An exclusion path that does not exist, is not a directory, or lies outside the target root produces a warning on `stderr` and is otherwise ignored (not an error).
  * If the target root itself is excluded, the application prints an error and exits with code `1`.

### FR-5: Safe Handling of Inaccessible Files & Symbolic Links
* **Description:** The application must handle permission errors, broken paths, special files, and symbolic links without crashing, hanging, or looping.
* **Details:**
  * **Inaccessible files/directories:** if an entry cannot be read (permissions, OS locks, I/O error), the application increments the skipped count and continues. A per-item warning (`warning: <path>: <reason>`) is written to `stderr` only when `--verbose` is set; the skipped count is always shown in the summary.
  * **Symbolic links:** symbolic links are **never** followed, for either files or directories. Every symlink (valid, broken, or cyclic) is skipped silently and not counted as scanned or skipped. Because no symlink is followed, symlink loops cannot occur and no loop detection is required.
  * **Windows reparse points:** directory junctions and other reparse points are treated as symlinks and not followed.
  * **Special files:** FIFOs, sockets, and character/block devices are skipped **without being opened** (opening a FIFO can block indefinitely).
  * **Implementation constraints** (needed to satisfy the above with `<filesystem>`):
    * Entry types must be checked with `symlink_status()` / `directory_entry::is_symlink()` **before** `is_regular_file()`, because `is_regular_file()` follows symlinks.
    * All `<filesystem>` calls that can fail must use the `std::error_code` overloads, including iterator advancement (`increment(ec)`).
    * The iterator must be constructed with `directory_options::skip_permission_denied`.

### FR-6: Memory-Efficient Multi-Stage Detection
* **Description:** The application must find duplicates without loading entire files into memory and with as little disk I/O as possible.
* **Details:**
  * All file reads use a fixed-size buffer of **64 KiB**, allocated once per comparison/hash operation.
  * Detection proceeds in three stages; each stage only processes candidate groups with two or more members.
    1. **Stage 1 – Size grouping:** group files by exact size (`std::uintmax_t`). Groups with a single member are discarded. No file content is read.
    2. **Stage 2 – Partial hash:** for each remaining file, hash the first `N = 4 KiB` and the last `N` bytes (or the whole file if it is ≤ `2N` bytes) with a fast non-cryptographic 64-bit hash (**xxHash64**, seed 0, implemented in-project and verified against the reference test vectors). Regroup by `(size, partial_hash)` and discard single-member groups.
    3. **Stage 3 – Full verification:** within each remaining group, compute a full-content 64-bit hash to sub-group candidates, then confirm each sub-group with chunked **byte-by-byte comparison** against the group's first file. Only confirmed files are reported. Files ≤ `2N` bytes were fully hashed in Stage 2 and go straight to byte-by-byte confirmation.
  * Hashes are used only to reduce comparisons; final duplicate status is decided by byte comparison, so hash collisions cannot cause false positives.

### FR-7: Hard Links
* **Description:** Multiple directory entries that refer to the same underlying file (hard links) must not be presented as reclaimable duplicates.
* **Details:**
  * Before Stage 2, files within a size group that are the same filesystem object (`std::filesystem::equivalent()`) are collapsed: one representative is used for comparison.
  * Hard-linked paths are still listed in the output, marked with `(hard link)`, and do **not** count toward redundant copies or reclaimable space.

### FR-8: Files Changed During the Scan
* **Description:** The application must tolerate files that are deleted, truncated, or modified between discovery and reading.
* **Details:**
  * If a file cannot be opened, or the number of bytes read differs from the size recorded in Stage 1, the file is removed from its group, counted as skipped, and (with `--verbose`) a warning is written to `stderr`.
  * If removing a file leaves a group with fewer than two members, the group is discarded.
  * **Re-scan on size change:** if any dropped file's current size differs from the recorded size, the whole scan is repeated once, so that file is judged by its new size and content. Warnings and results come from the repeated scan only. Changes detected during the repeated scan are treated as above (dropped and counted as skipped); there is no third pass.

### FR-9: Output Formats
* **Description:** Results can be written as text (default), JSON, or CSV, selected with `--format text|json|csv`.
* **Details:**
  * **JSON:** one object: `{"root", "excluded": [...], "groups": [{"size", "files": [{"path", "hard_link"}]}], "summary": {"files_scanned", "groups", "redundant_copies", "reclaimable_bytes", "skipped"}}`. Strings are escaped per RFC 8259 (quote, backslash, control characters as `\u00XX`); UTF-8 passes through.
  * **CSV:** header `group,size,path,hard_link`, one row per file, `group` numbered from 1. Fields containing a comma, quote, CR or LF are quoted per RFC 4180. No summary.
  * Ordering and determinism are the same as text (FR-3). Warnings and errors stay on `stderr`.

### FR-10: Parallel Hashing
* **Description:** Stages 2 and 3 run on multiple threads.
* **Details:**
  * `-j N` / `--jobs N` sets the number of worker threads; the default is the hardware concurrency (minimum 1). `N` must be a positive integer.
  * Output (stdout and stderr) must be byte-identical for every `N`.
  * Each worker allocates its own 64 KiB buffers; peak memory remains independent of file size (NFR-2).

### FR-11: Acting on Duplicates
* **Description:** Optionally delete redundant copies, or move them to a folder.
* **Details:**
  * `--delete` and `--move-to <dir>` are mutually exclusive, and are only allowed with `--format text`. Otherwise exit `1`.
  * **Kept file:** one distinct object per group is kept, chosen by `--keep first|oldest|newest|shortest` (default `first`: first path in sorted order; `oldest`/`newest` by last write time; `shortest` by path length). Ties fall back to sorted order.
  * **Hard links:** paths of the kept object are never touched. For every other object in the group, the action applies to **all** of its paths, since removing only one name frees no space.
  * **Confirmation:** after the report, each group is shown on `stderr` with its kept file and the files to act on, followed by the prompt `[y]es / [n]o / [a]ll remaining / [q]uit`, read from `stdin`. End of input counts as quit. `--yes` skips all prompts.
  * Without `--yes`, if `stdin` is not a terminal, the program exits `1` before scanning, so a script can never hang or act unattended.
  * **Re-verification:** immediately before acting on a file, it is compared byte-by-byte with the kept file. If they now differ, or either cannot be read, that file is skipped with a warning and counted as failed.
  * **Move:** `<dir>` must be outside the target root (otherwise exit `1`); it is created if missing. Each file keeps its path relative to the root. An existing destination is never overwritten (that file fails). If a rename fails because the destination is on another filesystem, the file is copied, verified byte-by-byte, then removed.
  * A summary line is added: `Deleted: N files (X freed)` or `Moved: N files (X)`, plus `Failed actions: N` when any failed.

---

## 3. Non-Functional Requirements

### NFR-1: Performance
* No file content is read for files with a unique size.
* Full-file reads happen only for files that pass Stage 2.
* Directory pruning for excluded paths happens during traversal, not after collecting all file paths.

### NFR-2: Memory Efficiency
* Peak memory usage is O(number of files discovered) for paths and metadata, and **independent of the size of any individual file**.
* Scanning multi-gigabyte files must not cause out-of-memory errors.

### NFR-3: Reliability & Fault Tolerance
* The application must never terminate unexpectedly because of a single unreadable file, special file, or symlink.
* No exception may escape `main`; any unexpected exception is caught at top level, reported on `stderr`, and results in exit code `2`.
* All file streams are managed with RAII (`std::ifstream` scoped objects; no manual `close()` paths).

### NFR-4: Usability
* `--help` / `-h` prints usage, all options, and at least one example, then exits with code `0`.
* Duplicate reports and the summary go to `stdout`; warnings and errors go to `stderr`, so `stdout` can be redirected cleanly.

### NFR-5: Portability & Build Quality
* Builds with CMake on all three target platforms with no warnings at `-Wall -Wextra` (GCC/Clang) and `/W4` (MSVC).
* File sizes and byte counts use `std::uintmax_t` / `std::uint64_t` throughout.

---

## 4. Command-Line Interface (CLI) Specification

### 4.1 Usage Syntax
```bash
dupfinder [OPTIONS] <target_directory>
```

### 4.2 Options
| Flag | Long Flag | Argument | Description |
| :--- | :--- | :--- | :--- |
| `-h` | `--help` | None | Display usage instructions and exit. |
| `-e` | `--exclude` | `<dir_path>` | Exclude a directory and its subtree from scanning. May be repeated. |
| `-v` | `--verbose` | None | Print a warning to `stderr` for each skipped/inaccessible item. |
|      | `--format` | `text\|json\|csv` | Output format (FR-9). Default `text`. |
| `-j` | `--jobs` | `<N>` | Worker threads for hashing (FR-10). Default: hardware concurrency. |
|      | `--delete` | None | Delete redundant copies after confirmation (FR-11). |
|      | `--move-to` | `<dir_path>` | Move redundant copies into `<dir_path>` after confirmation (FR-11). |
|      | `--keep` | `first\|oldest\|newest\|shortest` | Which file to keep in each group (FR-11). Default `first`. |
|      | `--yes` | None | Act without prompting (FR-11). |
|      | `--include-empty` | None | Treat zero-byte files as duplicates of each other (ignored by default). |

Exactly one `<target_directory>` is required. Unknown options, a missing option argument, or a missing/extra positional argument are errors (exit code `1`).

### 4.3 Example Output Format
```text
Scanning: /path/to/target
Excluded: /path/to/target/.git, /path/to/target/node_modules

Duplicate Group #1 (Size: 2.45 MiB / 2,569,011 bytes):
  - /path/to/target/backup/report_final.pdf
  - /path/to/target/docs/report_v1.pdf

Duplicate Group #2 (Size: 14.00 KiB / 14,336 bytes):
  - /path/to/target/archive/old_logo.png
  - /path/to/target/assets/brand/logo_copy.png
  - /path/to/target/images/logo.png

Summary:
  Files scanned: 1,240
  Duplicate groups found: 2
  Redundant copies: 3 (reclaimable space: 2.48 MiB / 2,597,683 bytes)
  Skipped/inaccessible items: 2
```

### 4.4 Exit Codes
* `0`: Completed successfully, whether or not duplicates were found and even if some items were skipped.
* `1`: Invalid command-line arguments, or the target directory does not exist, is not a directory, is not readable, or is itself excluded.
* `2`: Fatal runtime error (unexpected exception, out of memory, etc.).
* `3`: Scan completed, but at least one requested action (FR-11) failed or was skipped by re-verification.

---

## 5. Edge Cases & Constraints

| # | Case | Required behavior |
| :--- | :--- | :--- |
| 1 | Symlink to a parent directory | Not followed (FR-5); no recursion possible. |
| 2 | Broken symlink | Skipped silently (FR-5). |
| 3 | Symlink to a regular file | Skipped; not treated as a duplicate of its target. |
| 4 | FIFO, socket, character/block device | Skipped without opening (FR-5). |
| 5 | Unreadable file or directory | Skipped, counted, warned with `-v`; scan continues. |
| 6 | Zero-byte files | Ignored by default; grouped with `--include-empty` (FR-2). |
| 7 | Files > 4 GiB | Sizes stored as `std::uintmax_t`; streamed in 64 KiB chunks. |
| 8 | Hard links to the same file | Collapsed and marked; not counted as reclaimable (FR-7). |
| 9 | File deleted or resized during the scan | Deleted: dropped and counted as skipped. Resized: the scan is repeated once and the file is judged by its new size (FR-8). |
| 10 | Same name, different content | Not reported. |
| 11 | Identical headers, different tails | Separated in Stage 2 (tail hash) or Stage 3. |
| 12 | Non-ASCII / Unicode paths | Handled and printed as UTF-8 (FR-3). |
| 13 | Exclusion path missing or outside root | Warning; scan continues (FR-4). |
| 14 | Target root itself excluded | Error, exit code `1` (FR-4). |
| 15 | Path containing a comma, quote or non-ASCII characters | Correctly escaped in JSON and quoted in CSV (FR-9). |
| 16 | File changed between the scan and its action | Re-verified; skipped and counted as failed (FR-11). |
| 17 | `--move-to` destination already exists | That file is not moved and counts as failed (FR-11). |
| 18 | Action requested with `stdin` not a terminal and no `--yes` | Exit `1` before scanning (FR-11). |
| 19 | Redundant object with several hard-linked paths | All of its paths are acted on (FR-11). |

---

## 6. Acceptance Criteria

A test-fixture script (shell or CMake/CTest) must create a directory tree that reproduces each case below, so that every criterion can be verified repeatably.

**Build**
- [ ] Builds with CMake on Linux, macOS, and Windows with no warnings at `-Wall -Wextra` / `/W4`.

**Detection**
- [ ] Detects duplicates across nested subdirectories regardless of filename.
- [ ] Does not report files with the same name but different content.
- [ ] Does not report files with identical first/last 4 KiB but different middles.
- [ ] Zero-byte files are ignored by default and grouped with `--include-empty`.
- [ ] Hard links are collapsed and not counted as reclaimable.

**Output**
- [ ] Each group shows the correct size (human-readable and bytes) and every member path.
- [ ] Output order is deterministic across runs (byte-identical `stdout` for the same tree).
- [ ] Summary counts and reclaimable space are correct for the fixture tree.
- [ ] `No duplicate files found.` is printed when there are none.
- [ ] `stdout` contains no warnings (verified with `2>/dev/null`) and `stderr` contains no report lines.

**Exclusions**
- [ ] Every directory passed via `--exclude` (absolute, relative, and with trailing slash) is skipped, and no file beneath it is opened.

**Robustness**
- [ ] Unreadable files/directories, broken symlinks, cyclic symlinks, and symlinks to files are handled without crashing.
- [ ] A FIFO in the tree does not block the scan.
- [ ] Scanning a directory containing a file > 1 GiB keeps peak memory independent of that file's size.

**CLI**
- [ ] `--help` prints usage and exits `0`.
- [ ] Unknown option, missing argument, or nonexistent target exits `1`.

**v2**
- [ ] xxHash64 matches the reference test vectors.
- [ ] `--format json` output parses as JSON; `--format csv` parses as CSV; both contain every group member.
- [ ] `-j 1` and `-j 8` produce byte-identical output.
- [ ] `--delete --yes` and `--move-to <dir> --yes` leave exactly one object per group; moved files keep their relative paths.
- [ ] Each `--keep` rule keeps the expected file.
- [ ] A file modified between scan and action is not acted on, and the exit code is `3`.
- [ ] CI builds and tests on Linux, macOS and Windows with warnings treated as errors, including POSIX-only cases (FIFO, unreadable entries, symlinks).
- [ ] Peak memory while scanning two identical 1 GiB files grows by less than 32 MiB.
