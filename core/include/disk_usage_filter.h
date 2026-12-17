#pragma once

#include <string>
#include <unordered_set>
#include <utility>

#include "session_layout.h"

namespace wpx {

// Disk usage is built synchronously, sometimes on a worker thread. Use the
// same list for all contributions to a row, including the supplemental ones.
class DiskUsageFilter {
public:
    explicit DiskUsageFilter(std::unordered_set<std::string> hidden)
        : hidden_(std::move(hidden)), previous_(current_) {
        current_ = this;
    }
    ~DiskUsageFilter() { current_ = previous_; }
    DiskUsageFilter(const DiskUsageFilter&) = delete;
    DiskUsageFilter& operator=(const DiskUsageFilter&) = delete;

    static bool ShouldSkip(const void* row) {
        if (!current_ || current_->hidden_.empty()) return false;
        // Both conversation row types use this ID for their avatar and selection.
        constexpr size_t kConversationId = 0x50;
        char id[256];
        size_t len = 0;
        return TryReadWxidSafe(row, kConversationId, id, sizeof(id), &len) &&
               current_->hidden_.contains(std::string(id, len));
    }

private:
    const std::unordered_set<std::string> hidden_;
    const DiskUsageFilter* previous_;
    static inline thread_local const DiskUsageFilter* current_ = nullptr;
};

}  // namespace wpx
