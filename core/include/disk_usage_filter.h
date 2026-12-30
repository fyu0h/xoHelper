#pragma once

#include <atomic>
#include <optional>
#include <string>
#include <unordered_set>
#include <utility>

#include "session_layout.h"

namespace wpx {

// Disk usage is built synchronously, sometimes on a worker thread. Use the
// same list for all contributions to a row, including the supplemental ones.
class DiskUsageFilter {
public:
    static constexpr size_t kDefaultConversationIdOffset = 0x50;

    explicit DiskUsageFilter(std::unordered_set<std::string> hidden)
        : hidden_(std::move(hidden)), previous_(current_) {
        current_ = this;
    }
    ~DiskUsageFilter() { current_ = previous_; }
    DiskUsageFilter(const DiskUsageFilter&) = delete;
    DiskUsageFilter& operator=(const DiskUsageFilter&) = delete;

    static void SetConversationIdOffset(size_t offset) {
        if (offset >= 0x20 && offset <= 0x200 && (offset % alignof(void*)) == 0) {
            id_offset_.store(offset, std::memory_order_release);
        }
    }

    static size_t GetConversationIdOffset() {
        return id_offset_.load(std::memory_order_acquire);
    }

    // Extracts conversation_id offset (`total_size_offset + 8`) from
    // `add [rcx + disp8], r9/r14` (4C 01 49/71 <disp8>) in disk_usage_add_extra/attachment.
    static std::optional<size_t> ResolveConversationIdOffset(const uint8_t* code, size_t code_len) {
        if (!code || code_len < 8) return std::nullopt;
        for (size_t i = 0; i + 4 <= code_len; ++i) {
            if (code[i] == 0x4C && code[i + 1] == 0x01 &&
                (code[i + 2] == 0x49 || code[i + 2] == 0x71)) {
                const size_t size_off = code[i + 3];
                const size_t id_off = size_off + sizeof(uint64_t);
                if (id_off >= 0x20 && id_off <= 0x200 && (id_off % alignof(void*)) == 0) {
                    return id_off;
                }
            }
        }
        return std::nullopt;
    }

    static bool ShouldSkip(const void* row) {
        if (!current_ || current_->hidden_.empty()) return false;
        char id[256];
        size_t len = 0;
        return TryReadWxidSafe(row, GetConversationIdOffset(), id, sizeof(id), &len) &&
               current_->hidden_.contains(std::string(id, len));
    }

private:
    const std::unordered_set<std::string> hidden_;
    const DiskUsageFilter* previous_;
    static inline thread_local const DiskUsageFilter* current_ = nullptr;
    static inline std::atomic<size_t> id_offset_{kDefaultConversationIdOffset};
};

}  // namespace wpx
