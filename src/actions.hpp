#pragma once
// Deleting or moving redundant copies after a scan (FR-11).
#include <cstdint>
#include <iosfwd>
#include <string>

#include "dupfinder.hpp"

namespace dupfinder {

enum class Keep { First, Oldest, Newest, Shortest };

struct ActionOptions {
  bool del = false;
  fs::path moveTo;  // non-empty: move instead of delete
  Keep keep = Keep::First;
  bool yes = false;  // act without prompting
};

struct ActionSummary {
  std::uint64_t files = 0;   // paths deleted or moved
  std::uintmax_t bytes = 0;  // freed (delete) or moved, counting each object once
  std::uint64_t failed = 0;  // paths not acted on because of an error or failed re-verification
};

// Object index (Member::object) to keep in a group.
std::size_t chooseKeep(const Group& g, Keep rule);

// Prompts go to `err` and answers come from `in` unless opts.yes. Warnings go to `err`.
ActionSummary act(const Result& r, const ActionOptions& opts, std::istream& in, std::ostream& err);

void printActionSummary(std::ostream& out, const ActionOptions& opts, const ActionSummary& s);

// True if `dir` is `root` or inside it (compared as canonical path keys).
bool isInside(const fs::path& dir, const std::string& root);

}  // namespace dupfinder
