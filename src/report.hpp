#pragma once
// Writing a scan Result as text, JSON or CSV (FR-3, FR-9).
#include <cstdint>
#include <iosfwd>
#include <string>

#include "dupfinder.hpp"

namespace dupfinder {

void printReport(std::ostream& out, const Result& r);  // text; includes the summary
void printJson(std::ostream& out, const Result& r);
void printCsv(std::ostream& out, const Result& r);

std::string humanSize(std::uintmax_t bytes);
std::string withCommas(std::uintmax_t n);
std::string jsonString(const std::string& s);  // quoted and escaped per RFC 8259
std::string csvField(const std::string& s);    // quoted per RFC 4180 when needed

}  // namespace dupfinder
