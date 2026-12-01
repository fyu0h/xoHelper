#pragma once

#include <Windows.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace wpx {

struct ParsedPattern {
    std::vector<uint8_t> bytes;
    std::vector<bool> mask;  // true = exact match, false = wildcard
};

class PatternScanner {
public:
    static std::optional<ParsedPattern> Parse(const std::string& ida_pattern);

    // Scans all executable sections of the given module for the pattern.
    // Returns all matching virtual addresses.
    static std::vector<uintptr_t> ScanModule(HMODULE module, const ParsedPattern& pattern);

    // Convenience helper: returns the address only if there is a unique match.
    static std::optional<uintptr_t> FindUnique(HMODULE module, const std::string& ida_pattern);
};

}  // namespace wpx
