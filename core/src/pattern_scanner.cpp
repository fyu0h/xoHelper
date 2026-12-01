#include "pattern_scanner.h"

#include <cctype>
#include <sstream>

namespace wpx {

std::optional<ParsedPattern> PatternScanner::Parse(const std::string& ida_pattern) {
    ParsedPattern result;
    std::istringstream iss(ida_pattern);
    std::string token;
    while (iss >> token) {
        if (token == "?" || token == "??") {
            result.bytes.push_back(0);
            result.mask.push_back(false);
        } else {
            if (token.size() != 2 || !std::isxdigit(static_cast<unsigned char>(token[0])) ||
                !std::isxdigit(static_cast<unsigned char>(token[1]))) {
                return std::nullopt;
            }
            uint8_t byte_val = static_cast<uint8_t>(std::stoul(token, nullptr, 16));
            result.bytes.push_back(byte_val);
            result.mask.push_back(true);
        }
    }
    if (result.bytes.empty()) {
        return std::nullopt;
    }
    return result;
}

std::vector<uintptr_t> PatternScanner::ScanModule(HMODULE module, const ParsedPattern& pattern) {
    std::vector<uintptr_t> matches;
    if (!module || pattern.bytes.empty()) {
        return matches;
    }

    auto* base = reinterpret_cast<const uint8_t*>(module);
    auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) {
        return matches;
    }
    auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) {
        return matches;
    }

    const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
    const size_t pat_len = pattern.bytes.size();

    for (WORD s = 0; s < nt->FileHeader.NumberOfSections; ++s, ++section) {
        if ((section->Characteristics & IMAGE_SCN_MEM_EXECUTE) == 0) {
            continue;
        }
        const uint8_t* sec_start = base + section->VirtualAddress;
        const size_t sec_size = section->Misc.VirtualSize;
        if (sec_size < pat_len) {
            continue;
        }

        const size_t limit = sec_size - pat_len;
        for (size_t i = 0; i <= limit; ++i) {
            bool matched = true;
            for (size_t j = 0; j < pat_len; ++j) {
                if (pattern.mask[j] && sec_start[i + j] != pattern.bytes[j]) {
                    matched = false;
                    break;
                }
            }
            if (matched) {
                matches.push_back(reinterpret_cast<uintptr_t>(sec_start + i));
            }
        }
    }

    return matches;
}

std::optional<uintptr_t> PatternScanner::FindUnique(HMODULE module, const std::string& ida_pattern) {
    auto parsed = Parse(ida_pattern);
    if (!parsed) {
        return std::nullopt;
    }
    auto matches = ScanModule(module, *parsed);
    if (matches.size() != 1) {
        return std::nullopt;
    }
    return matches[0];
}

}  // namespace wpx
