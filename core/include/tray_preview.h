#pragma once

#include <cstring>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

#include "session_layout.h"

namespace wpx::tray_preview {

// UnreadMessageHoverWindow stores a copy of the rows, separate from the
// notification service's queue (0x230 on 4.2.1.11, 0x218 on 4.2.2.16).
constexpr size_t kWindowRowsOffset = 0x230;
constexpr size_t kSetItemsLeaOffset = 78;

inline bool IsValidRowsOffset(uint32_t disp) {
    return disp >= 0x100 && disp <= 0x600 && (disp % alignof(void*)) == 0;
}

// Extracts the destination member offset from UnreadMessageHoverWindow's
// list-update body regardless of prologue length changes:
// 1. Primary: `lea rcx, [this_reg + disp32]; cmp rcx, rdx` (48 8D 88..8F <disp32> 48 39 D1)
// 2. Secondary: `mov reg1, [this_reg + disp32]; mov reg2, [this_reg + disp32 + 8]`
// 3. Fallback: legacy fixed prologue offset kSetItemsLeaOffset (`48 8D 8E <disp32>`).
inline std::optional<size_t> ResolveRowsOffset(const uint8_t* set_items_code, size_t code_len = 128) {
    if (!set_items_code || code_len < 16) return std::nullopt;

    for (size_t i = 0; i + 10 <= code_len; ++i) {
        if (set_items_code[i] == 0x48 && set_items_code[i + 1] == 0x8D &&
            (set_items_code[i + 2] & 0xF8) == 0x88 && set_items_code[i + 2] != 0x8C &&
            set_items_code[i + 7] == 0x48 && set_items_code[i + 8] == 0x39 &&
            set_items_code[i + 9] == 0xD1) {
            uint32_t disp = 0;
            std::memcpy(&disp, set_items_code + i + 3, sizeof(disp));
            if (IsValidRowsOffset(disp)) return static_cast<size_t>(disp);
        }
    }

    for (size_t i = 0; i + 14 <= code_len; ++i) {
        if ((set_items_code[i] == 0x48 || set_items_code[i] == 0x4C) &&
            set_items_code[i + 1] == 0x8B &&
            (set_items_code[i + 2] & 0xC0) == 0x80 && (set_items_code[i + 2] & 0x07) != 0x04 &&
            (set_items_code[i + 7] == 0x48 || set_items_code[i + 7] == 0x4C) &&
            set_items_code[i + 8] == 0x8B &&
            (set_items_code[i + 9] & 0x07) == (set_items_code[i + 2] & 0x07)) {
            uint32_t d1 = 0;
            uint32_t d2 = 0;
            std::memcpy(&d1, set_items_code + i + 3, sizeof(d1));
            std::memcpy(&d2, set_items_code + i + 10, sizeof(d2));
            if (IsValidRowsOffset(d1) && d2 == d1 + 8) return static_cast<size_t>(d1);
        }
    }

    if (code_len >= kSetItemsLeaOffset + 7 &&
        set_items_code[kSetItemsLeaOffset] == 0x48 &&
        set_items_code[kSetItemsLeaOffset + 1] == 0x8D &&
        set_items_code[kSetItemsLeaOffset + 2] == 0x8E) {
        uint32_t disp = 0;
        std::memcpy(&disp, set_items_code + kSetItemsLeaOffset + 3, sizeof(disp));
        if (IsValidRowsOffset(disp)) return static_cast<size_t>(disp);
    }
    return std::nullopt;
}

inline size_t ReadRows(const RawSessionVector* rows, const RawSharedPtr*& first) {
    __try {
        if (!rows || !rows->first) return 0;
        const auto begin = reinterpret_cast<uintptr_t>(rows->first);
        const auto end = reinterpret_cast<uintptr_t>(rows->last);
        if (end <= begin || end > reinterpret_cast<uintptr_t>(rows->end_cap) ||
            (end - begin) % sizeof(RawSharedPtr) != 0 ||
            (end - begin) / sizeof(RawSharedPtr) > 50000) {
            return 0;
        }
        first = rows->first;
        return (end - begin) / sizeof(RawSharedPtr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

inline bool ReadRow(const RawSharedPtr* src, RawSharedPtr& row) {
    __try {
        row = *src;
        return row.ptr != nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// A tray row starts with its conversation ID, unlike a main-list SessionItem.
// Unidentified rows must never pass through while privacy filtering is active.
inline bool IsVisible(const RawSharedPtr* src, const std::unordered_set<std::string>& hidden,
                      RawSharedPtr& row) {
    char id[256];
    size_t len = 0;
    return ReadRow(src, row) && TryReadWxidSafe(row.ptr, 0, id, sizeof(id), &len) &&
           !hidden.contains(std::string(id, len));
}

inline std::vector<RawSharedPtr> FilterRows(const RawSessionVector* rows,
                                            const std::unordered_set<std::string>& hidden) {
    const RawSharedPtr* first = nullptr;
    const size_t count = ReadRows(rows, first);
    std::vector<RawSharedPtr> visible;
    visible.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        RawSharedPtr row{};
        if (IsVisible(first + i, hidden, row)) visible.push_back(row);
    }
    return visible;
}

inline bool CanShow(const void* window, const std::unordered_set<std::string>& hidden,
                    size_t rows_offset = kWindowRowsOffset) {
    if (!window) return false;
    const auto* rows = reinterpret_cast<const RawSessionVector*>(
        static_cast<const uint8_t*>(window) + rows_offset);
    const RawSharedPtr* first = nullptr;
    const size_t count = ReadRows(rows, first);
    for (size_t i = 0; i < count; ++i) {
        RawSharedPtr row{};
        if (!IsVisible(first + i, hidden, row)) return false;
    }
    return count != 0;
}

}  // namespace wpx::tray_preview
