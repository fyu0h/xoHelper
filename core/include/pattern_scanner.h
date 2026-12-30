#pragma once

#include <Windows.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace wpx {

struct ParsedPattern {
    std::vector<uint8_t> bytes;
    std::vector<bool> mask;  // true = exact match, false = wildcard
};

struct FunctionBounds {
    uintptr_t begin = 0;
    uintptr_t end = 0;
    size_t size() const { return end > begin ? static_cast<size_t>(end - begin) : 0; }
};

struct CallSiteInfo {
    uintptr_t call_addr = 0;
    uintptr_t caller_func = 0;
};

class PatternScanner {
public:
    static std::optional<ParsedPattern> Parse(const std::string& ida_pattern);

    // Scans all executable sections of the given module for the pattern.
    // Returns all matching virtual addresses.
    static std::vector<uintptr_t> ScanModule(HMODULE module, const ParsedPattern& pattern);

    // Convenience helper: returns the address only if there is a unique match.
    static std::optional<uintptr_t> FindUnique(HMODULE module, const std::string& ida_pattern);

    // Binary-searches PE .pdata (IMAGE_DIRECTORY_ENTRY_EXCEPTION) for the function
    // enclosing code_addr. Works on both live modules and synthetic PE buffers.
    static std::optional<FunctionBounds> FindEnclosingFunction(HMODULE module, uintptr_t code_addr);

    // Scans for a body/anchor pattern and maps all hits to their enclosing .pdata
    // function starts. Succeeds iff all hits belong to one unique function.
    static std::optional<uintptr_t> FindUniqueFunction(HMODULE module, const std::string& ida_pattern);

    // Finds C-string heads in non-executable readable sections containing marker
    // (or matching exact_cstr), then resolves RIP-relative LEA xrefs in code.
    static std::vector<uintptr_t> FindStringAddresses(HMODULE module, std::string_view marker,
                                                      bool exact_cstr = false);
    static std::vector<uintptr_t> FindRipXrefs(HMODULE module, uintptr_t target_addr);
    static std::optional<uintptr_t> FindUniqueFunctionByString(HMODULE module, std::string_view marker);

    // Finds direct `E8 rel32` call sites targeting target_func across executable sections.
    static std::vector<CallSiteInfo> FindDirectCallers(HMODULE module, uintptr_t target_func);
    static std::optional<uintptr_t> FindUniqueCallerFunction(HMODULE module, uintptr_t target_func);

    // Stack-independent anti-revoke conditional jump resolver: finds .pdata function(s)
    // referencing func_marker, locates RIP xrefs to exact tag_str (e.g. "revokemsg"),
    // and returns the unique following `84 C0 0F 84` (`jz rel32`) patch address.
    static std::optional<uintptr_t> ResolveAntiRevokeByStrings(HMODULE module,
                                                               std::string_view func_marker,
                                                               std::string_view tag_str = "revokemsg");

    // Resolves a QObject slot function via Qt's QByteArrayData string table + QMetaObject::static_metacall.
    static std::optional<uintptr_t> ResolveQtSlotFunction(HMODULE module,
                                                          std::string_view class_name,
                                                          std::string_view slot_name);
};

}  // namespace wpx
