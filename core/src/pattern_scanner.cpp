#include "pattern_scanner.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <sstream>

namespace wpx {

namespace {

const IMAGE_NT_HEADERS* GetNtHeaders(HMODULE module) {
    if (!module) return nullptr;
    const auto* base = reinterpret_cast<const uint8_t*>(module);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return nullptr;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return nullptr;
    return nt;
}

bool IsPrintableAscii(uint8_t c) {
    return c >= 0x20 && c < 0x7F;
}

}  // namespace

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
    const auto* nt = GetNtHeaders(module);
    if (!nt || pattern.bytes.empty()) {
        return matches;
    }

    // Locate longest contiguous exact-byte run as fast memchr/memcmp anchor.
    size_t best_start = 0;
    size_t best_len = 0;
    size_t cur_start = 0;
    size_t cur_len = 0;
    for (size_t i = 0; i < pattern.mask.size(); ++i) {
        if (pattern.mask[i]) {
            if (cur_len == 0) cur_start = i;
            ++cur_len;
            if (cur_len > best_len) {
                best_start = cur_start;
                best_len = cur_len;
            }
        } else {
            cur_len = 0;
        }
    }

    const auto* base = reinterpret_cast<const uint8_t*>(module);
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

        if (best_len == 0) {
            // All-wildcard pattern: match every position.
            for (size_t i = 0; i <= sec_size - pat_len; ++i) {
                matches.push_back(reinterpret_cast<uintptr_t>(sec_start + i));
            }
            continue;
        }

        const uint8_t* anchor = pattern.bytes.data() + best_start;
        const uint8_t first_anchor_byte = anchor[0];
        const size_t search_begin = best_start;
        const size_t search_end = sec_size - (pat_len - best_start);

        size_t pos = search_begin;
        while (pos <= search_end) {
            const void* hit = std::memchr(sec_start + pos, first_anchor_byte, search_end - pos + 1);
            if (!hit) break;
            const size_t anchor_idx = static_cast<size_t>(static_cast<const uint8_t*>(hit) - sec_start);
            if (best_len == 1 || std::memcmp(sec_start + anchor_idx, anchor, best_len) == 0) {
                const size_t base_idx = anchor_idx - best_start;
                bool matched = true;
                for (size_t j = 0; j < pat_len; ++j) {
                    if (pattern.mask[j] && sec_start[base_idx + j] != pattern.bytes[j]) {
                        matched = false;
                        break;
                    }
                }
                if (matched) {
                    matches.push_back(reinterpret_cast<uintptr_t>(sec_start + base_idx));
                }
            }
            pos = anchor_idx + 1;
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

std::optional<FunctionBounds> PatternScanner::FindEnclosingFunction(HMODULE module, uintptr_t code_addr) {
    const auto* nt = GetNtHeaders(module);
    if (!nt) return std::nullopt;

    const auto base = reinterpret_cast<uintptr_t>(module);
    const size_t image_size = nt->OptionalHeader.SizeOfImage;
    if (code_addr < base || code_addr >= base + image_size) return std::nullopt;

    const auto& exc_dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    if (exc_dir.VirtualAddress == 0 || exc_dir.Size < sizeof(RUNTIME_FUNCTION)) {
        return std::nullopt;
    }
    if (exc_dir.VirtualAddress + exc_dir.Size > image_size) {
        return std::nullopt;
    }

    const auto rva = static_cast<DWORD>(code_addr - base);
    const auto* table = reinterpret_cast<const RUNTIME_FUNCTION*>(base + exc_dir.VirtualAddress);
    const size_t count = exc_dir.Size / sizeof(RUNTIME_FUNCTION);

    size_t lo = 0;
    size_t hi = count;
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        const auto& rf = table[mid];
        if (rva < rf.BeginAddress) {
            hi = mid;
        } else if (rva >= rf.EndAddress) {
            lo = mid + 1;
        } else {
            return FunctionBounds{base + rf.BeginAddress, base + rf.EndAddress};
        }
    }
    return std::nullopt;
}

std::optional<uintptr_t> PatternScanner::FindUniqueFunction(HMODULE module, const std::string& ida_pattern) {
    auto parsed = Parse(ida_pattern);
    if (!parsed) return std::nullopt;
    auto matches = ScanModule(module, *parsed);
    if (matches.empty()) return std::nullopt;

    uintptr_t unique_begin = 0;
    for (uintptr_t hit : matches) {
        auto fn = FindEnclosingFunction(module, hit);
        if (!fn) return std::nullopt;
        if (unique_begin == 0) {
            unique_begin = fn->begin;
        } else if (unique_begin != fn->begin) {
            return std::nullopt;
        }
    }
    return unique_begin != 0 ? std::optional<uintptr_t>(unique_begin) : std::nullopt;
}

std::vector<uintptr_t> PatternScanner::FindStringAddresses(HMODULE module, std::string_view marker,
                                                           bool exact_cstr) {
    std::vector<uintptr_t> results;
    const auto* nt = GetNtHeaders(module);
    if (!nt || marker.empty()) return results;

    const auto* base = reinterpret_cast<const uint8_t*>(module);
    const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);

    for (WORD s = 0; s < nt->FileHeader.NumberOfSections; ++s, ++section) {
        if ((section->Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0 ||
            (section->Characteristics & IMAGE_SCN_MEM_READ) == 0) {
            continue;
        }
        const uint8_t* sec_start = base + section->VirtualAddress;
        const size_t sec_size = section->Misc.VirtualSize;
        if (sec_size <= marker.size()) continue;

        const size_t limit = sec_size - marker.size();
        size_t pos = 0;
        while (pos < limit) {
            const void* hit = std::memchr(sec_start + pos, static_cast<unsigned char>(marker[0]),
                                          limit - pos);
            if (!hit) break;
            const size_t idx = static_cast<size_t>(static_cast<const uint8_t*>(hit) - sec_start);
            if (std::memcmp(sec_start + idx, marker.data(), marker.size()) == 0) {
                if (exact_cstr) {
                    const bool at_head = (idx == 0 || !IsPrintableAscii(sec_start[idx - 1]));
                    const bool at_tail = (idx + marker.size() < sec_size &&
                                          sec_start[idx + marker.size()] == 0);
                    if (at_head && at_tail) {
                        const uintptr_t addr = reinterpret_cast<uintptr_t>(sec_start + idx);
                        if (std::find(results.begin(), results.end(), addr) == results.end()) {
                            results.push_back(addr);
                        }
                    }
                } else {
                    size_t head = idx;
                    while (head > 0 && IsPrintableAscii(sec_start[head - 1])) {
                        --head;
                    }
                    const uintptr_t addr = reinterpret_cast<uintptr_t>(sec_start + head);
                    if (std::find(results.begin(), results.end(), addr) == results.end()) {
                        results.push_back(addr);
                    }
                }
            }
            pos = idx + 1;
        }
    }
    return results;
}

std::vector<uintptr_t> PatternScanner::FindRipXrefs(HMODULE module, uintptr_t target_addr) {
    std::vector<uintptr_t> xrefs;
    const auto* nt = GetNtHeaders(module);
    if (!nt || target_addr == 0) return xrefs;

    const auto* base = reinterpret_cast<const uint8_t*>(module);
    const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);

    for (WORD s = 0; s < nt->FileHeader.NumberOfSections; ++s, ++section) {
        if ((section->Characteristics & IMAGE_SCN_MEM_EXECUTE) == 0) continue;
        const uint8_t* sec_start = base + section->VirtualAddress;
        const size_t sec_size = section->Misc.VirtualSize;
        if (sec_size < 7) continue;

        const size_t limit = sec_size - 7;
        for (size_t i = 0; i <= limit; ++i) {
            if (sec_start[i + 1] != 0x8D) continue;
            const uint8_t rex = sec_start[i];
            if (rex != 0x48 && rex != 0x4C) continue;
            const uint8_t modrm = sec_start[i + 2];
            if ((modrm & 0xC7) != 0x05) continue;
            int32_t disp = 0;
            std::memcpy(&disp, sec_start + i + 3, sizeof(disp));
            const uintptr_t insn_addr = reinterpret_cast<uintptr_t>(sec_start + i);
            if (static_cast<uintptr_t>(static_cast<intptr_t>(insn_addr + 7) + disp) == target_addr) {
                xrefs.push_back(insn_addr);
            }
        }
    }
    return xrefs;
}

std::optional<uintptr_t> PatternScanner::FindUniqueFunctionByString(HMODULE module, std::string_view marker) {
    auto str_addrs = FindStringAddresses(module, marker, false);
    if (str_addrs.empty()) return std::nullopt;

    uintptr_t unique_begin = 0;
    for (uintptr_t sa : str_addrs) {
        for (uintptr_t xr : FindRipXrefs(module, sa)) {
            auto fn = FindEnclosingFunction(module, xr);
            if (!fn) continue;
            if (unique_begin == 0) {
                unique_begin = fn->begin;
            } else if (unique_begin != fn->begin) {
                return std::nullopt;
            }
        }
    }
    return unique_begin != 0 ? std::optional<uintptr_t>(unique_begin) : std::nullopt;
}

std::vector<CallSiteInfo> PatternScanner::FindDirectCallers(HMODULE module, uintptr_t target_func) {
    std::vector<CallSiteInfo> callers;
    const auto* nt = GetNtHeaders(module);
    if (!nt || target_func == 0) return callers;

    const auto* base = reinterpret_cast<const uint8_t*>(module);
    const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);

    for (WORD s = 0; s < nt->FileHeader.NumberOfSections; ++s, ++section) {
        if ((section->Characteristics & IMAGE_SCN_MEM_EXECUTE) == 0) continue;
        const uint8_t* sec_start = base + section->VirtualAddress;
        const size_t sec_size = section->Misc.VirtualSize;
        if (sec_size < 5) continue;

        const size_t limit = sec_size - 5;
        size_t pos = 0;
        while (pos <= limit) {
            const void* hit = std::memchr(sec_start + pos, 0xE8, limit - pos + 1);
            if (!hit) break;
            const size_t idx = static_cast<size_t>(static_cast<const uint8_t*>(hit) - sec_start);
            int32_t rel = 0;
            std::memcpy(&rel, sec_start + idx + 1, sizeof(rel));
            const uintptr_t call_addr = reinterpret_cast<uintptr_t>(sec_start + idx);
            if (static_cast<uintptr_t>(static_cast<intptr_t>(call_addr + 5) + rel) == target_func) {
                auto fn = FindEnclosingFunction(module, call_addr);
                callers.push_back({call_addr, fn ? fn->begin : 0});
            }
            pos = idx + 1;
        }
    }
    return callers;
}

std::optional<uintptr_t> PatternScanner::FindUniqueCallerFunction(HMODULE module, uintptr_t target_func) {
    auto callers = FindDirectCallers(module, target_func);
    uintptr_t unique_caller = 0;
    for (const auto& c : callers) {
        if (c.caller_func == 0) continue;
        if (unique_caller == 0) {
            unique_caller = c.caller_func;
        } else if (unique_caller != c.caller_func) {
            return std::nullopt;
        }
    }
    return unique_caller != 0 ? std::optional<uintptr_t>(unique_caller) : std::nullopt;
}

std::optional<uintptr_t> PatternScanner::ResolveAntiRevokeByStrings(HMODULE module,
                                                                    std::string_view func_marker,
                                                                    std::string_view tag_str) {
    std::vector<FunctionBounds> candidate_funcs;
    for (uintptr_t sa : FindStringAddresses(module, func_marker, false)) {
        for (uintptr_t xr : FindRipXrefs(module, sa)) {
            if (auto fn = FindEnclosingFunction(module, xr)) {
                const bool exists = std::any_of(candidate_funcs.begin(), candidate_funcs.end(),
                    [&](const FunctionBounds& f) { return f.begin == fn->begin; });
                if (!exists) candidate_funcs.push_back(*fn);
            }
        }
    }
    if (candidate_funcs.empty()) return std::nullopt;

    uintptr_t unique_site = 0;
    for (uintptr_t ta : FindStringAddresses(module, tag_str, true)) {
        for (uintptr_t xr : FindRipXrefs(module, ta)) {
            auto fn = FindEnclosingFunction(module, xr);
            if (!fn) continue;
            const bool in_candidate = std::any_of(candidate_funcs.begin(), candidate_funcs.end(),
                [&](const FunctionBounds& f) { return f.begin == fn->begin; });
            if (!in_candidate) continue;

            const size_t max_window = (std::min)(size_t{96}, static_cast<size_t>(fn->end - xr));
            const auto* code = reinterpret_cast<const uint8_t*>(xr);
            for (size_t i = 0; i + 8 <= max_window; ++i) {
                // `test al, al; jz rel32` -> 84 C0 0F 84 <disp32>
                if (code[i] == 0x84 && code[i + 1] == 0xC0 &&
                    code[i + 2] == 0x0F && code[i + 3] == 0x84) {
                    const uintptr_t patch_addr = xr + i + 2;
                    if (unique_site == 0) {
                        unique_site = patch_addr;
                    } else if (unique_site != patch_addr) {
                        return std::nullopt;
                    }
                    break;
                }
            }
        }
    }
    return unique_site != 0 ? std::optional<uintptr_t>(unique_site) : std::nullopt;
}

std::optional<uintptr_t> PatternScanner::ResolveQtSlotFunction(HMODULE module,
                                                               std::string_view class_name,
                                                               std::string_view slot_name) {
    const auto* nt = GetNtHeaders(module);
    if (!nt || class_name.empty() || slot_name.empty()) return std::nullopt;

    const auto base = reinterpret_cast<uintptr_t>(module);
    const size_t image_size = nt->OptionalHeader.SizeOfImage;

    // Qt QByteArrayData entry: { int32_t ref=-1; int32_t size; uint64_t flags=0; int64_t offset; } (24 bytes)
    struct QByteArrayDataEntry {
        int32_t ref;
        int32_t size;
        uint64_t flags;
        int64_t offset;
    };
    static_assert(sizeof(QByteArrayDataEntry) == 24);

    for (uintptr_t cls_addr : FindStringAddresses(module, class_name, true)) {
        for (size_t pad : {size_t{0}, size_t{8}, size_t{16}}) {
            for (size_t n = 2; n <= 160; ++n) {
                const size_t back = pad + n * sizeof(QByteArrayDataEntry);
                if (cls_addr < base + back) break;
                const uintptr_t table_addr = cls_addr - back;
                const auto* entries = reinterpret_cast<const QByteArrayDataEntry*>(table_addr);
                if (entries[0].ref != -1 ||
                    entries[0].size != static_cast<int32_t>(class_name.size()) ||
                    entries[0].offset <= 0 ||
                    table_addr + static_cast<size_t>(entries[0].offset) != cls_addr) {
                    continue;
                }

                // Locate slot_name index among non-empty method entries (skipping index 0 = class_name
                // and index 2 = "" tag). Qt slots/signals in QByteArrayData list methods in declaration order;
                // for slot index 0 (e.g. TrayMouseHovered at entries[1]), it is the 1st target in static_metacall.
                int method_ord = -1;
                if (entries[1].ref == -1 && entries[1].size == static_cast<int32_t>(slot_name.size())) {
                    const uintptr_t s_addr = table_addr + sizeof(QByteArrayDataEntry) +
                                             static_cast<size_t>(entries[1].offset);
                    if (s_addr >= base && s_addr + slot_name.size() < base + image_size &&
                        std::memcmp(reinterpret_cast<const void*>(s_addr),
                                    slot_name.data(), slot_name.size()) == 0) {
                        method_ord = 0;
                    }
                }
                if (method_ord != 0) continue;

                // Scan non-exec readable sections for QMetaObject::d.stringdata == table_addr,
                // where static_metacall is at +16 bytes from stringdata pointer (+24 in QMetaObject::d).
                const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);
                for (WORD s = 0; s < nt->FileHeader.NumberOfSections; ++s, ++section) {
                    if ((section->Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0 ||
                        (section->Characteristics & IMAGE_SCN_MEM_READ) == 0) {
                        continue;
                    }
                    const auto* sec_start = reinterpret_cast<const uint8_t*>(base + section->VirtualAddress);
                    const size_t sec_size = section->Misc.VirtualSize;
                    for (size_t off = 8; off + 24 <= sec_size; off += 8) {
                        uintptr_t ptr_val = 0;
                        std::memcpy(&ptr_val, sec_start + off, sizeof(ptr_val));
                        if (ptr_val != table_addr) continue;
                        uintptr_t metacall_addr = 0;
                        std::memcpy(&metacall_addr, sec_start + off + 16, sizeof(metacall_addr));
                        auto mc_fn = FindEnclosingFunction(module, metacall_addr);
                        if (!mc_fn || mc_fn->begin != metacall_addr) continue;

                        const auto* code = reinterpret_cast<const uint8_t*>(mc_fn->begin);
                        const size_t len = (std::min)(mc_fn->size(), size_t{256});
                        for (size_t i = 0; i + 5 <= len; ++i) {
                            if (code[i] == 0xE8 || code[i] == 0xE9) {
                                int32_t rel = 0;
                                std::memcpy(&rel, code + i + 1, sizeof(rel));
                                const uintptr_t dest = static_cast<uintptr_t>(
                                    static_cast<intptr_t>(mc_fn->begin + i + 5) + rel);
                                if (auto slot_fn = FindEnclosingFunction(module, dest);
                                    slot_fn && slot_fn->begin == dest) {
                                    return dest;
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    return std::nullopt;
}

}  // namespace wpx
