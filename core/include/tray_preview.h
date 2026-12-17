#pragma once

#include <string>
#include <unordered_set>
#include <vector>

#include "session_layout.h"

namespace wpx::tray_preview {

// UnreadMessageHoverWindow stores a copy of the rows, separate from the
// notification service's queue. The list-update signature checks this offset.
constexpr size_t kWindowRowsOffset = 0x230;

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

inline bool CanShow(const void* window, const std::unordered_set<std::string>& hidden) {
    if (!window) return false;
    const auto* rows = reinterpret_cast<const RawSessionVector*>(
        static_cast<const uint8_t*>(window) + kWindowRowsOffset);
    const RawSharedPtr* first = nullptr;
    const size_t count = ReadRows(rows, first);
    for (size_t i = 0; i < count; ++i) {
        RawSharedPtr row{};
        if (!IsVisible(first + i, hidden, row)) return false;
    }
    return count != 0;
}

}  // namespace wpx::tray_preview
