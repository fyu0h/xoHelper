#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace wpx {

struct SessionSummary {
    std::string wxid;
    std::string display_name;
    bool is_secret = false;
    bool is_placeholder = false;
};

struct SessionList {
    std::vector<SessionSummary> sessions;
    bool session_ready = false;
    uint64_t session_revision = 0;
};

// Only store owned strings. No client pointers are dereferenced by IPC readers.
struct SessionRows {
    static constexpr size_t kLimit = 2000;
    std::vector<std::pair<std::string, std::string>> rows;
    std::unordered_map<std::string, size_t> index;
    bool has_private = false;
    bool has_chats = false;

    void Add(const std::string& id, const std::string& name, bool selected) {
        if (id.empty()) return;
        const bool official = id.starts_with("gh_") || id == "brandservicesessionholder" ||
                              id == "newsapp" || id == "fmessage";
        if (official && !selected) return;
        if (!official) {
            has_chats = true;
            if (!id.ends_with("@chatroom")) has_private = true;
        }
        if (rows.size() >= kLimit) return;
        const auto [it, inserted] = index.emplace(id, rows.size());
        if (inserted) {
            rows.emplace_back(id, name.empty() ? id : name);
        } else if (!name.empty() && rows[it->second].second == id) {
            rows[it->second].second = name;
        }
    }

    // A new message can reorder the entire list without changing picker data.
    bool SameNames(const SessionRows& other) const {
        if (rows.size() != other.rows.size()) return false;
        for (const auto& [id, name] : rows) {
            const auto it = other.index.find(id);
            if (it == other.index.end() || name != other.rows[it->second].second) return false;
        }
        return true;
    }

    bool SameIds(const SessionRows& other) const {
        return index.size() == other.index.size() &&
            std::all_of(rows.begin(), rows.end(), [&](const auto& row) { return other.index.contains(row.first); });
    }
};

// All access is serialized by the caller. Source is a comparison token only.
struct SessionSnapshot {
    SessionRows data;
    const void* source = nullptr;
    const void* counts_source = nullptr;
    size_t total = 0;
    size_t hidden = 0;
    bool waiting_for_names = false;
    uint64_t revision = 0;
    std::unordered_set<std::string> selected;

    bool Ready() const { return !data.rows.empty(); }

    bool RefreshComplete(bool hiding) const {
        if (!Ready() || waiting_for_names) return false;
        if (!hiding || hidden != 0 || selected.empty()) return true;
        // A roster carried over from visible mode can be ready before any
        // filtered counts arrive. Only retry if there is an actual match.
        return std::none_of(data.rows.begin(), data.rows.end(), [&](const auto& row) {
            return selected.contains(row.first) || selected.contains(row.second);
        });
    }

    void ResetCounts() {
        counts_source = nullptr;
        hidden = 0;
    }

    // The roster can be larger than the list receiving unread updates. Allow
    // an observed match to supply counts without replacing or summing rosters.
    // An unrelated empty or partial list must not erase a better observation.
    bool ObserveCounts(const void* candidate, size_t filtered) {
        if (candidate != source && candidate != counts_source &&
            (filtered == 0 || filtered < hidden)) return false;
        counts_source = candidate;
        hidden = filtered;
        return true;
    }

    bool Clear(const void* candidate) {
        if (!source || source != candidate) {
            if (!counts_source || counts_source != candidate) return false;
            ResetCounts();
            return true;
        }
        data = {};
        source = nullptr;
        total = 0;
        ResetCounts();
        waiting_for_names = false;
        ++revision;
        return true;
    }

    bool Publish(const void* candidate, SessionRows rows, size_t count, size_t hidden_count) {
        if (!rows.has_chats) return false;
        if (source && source != candidate) {
            // Prefer the mixed chat list over group-only and smaller secondary
            // lists. A known main list can still shrink after deletions.
            if (data.has_private && !rows.has_private) return false;
            if (data.has_private == rows.has_private) {
                if (rows.rows.size() < data.rows.size()) return false;
                // A recreated main list can have exactly the same IDs. The
                // source and counts still change without a roster revision.
                if (rows.rows.size() == data.rows.size() && !rows.SameIds(data)) return false;
            }
        }
        if (!rows.SameNames(data)) ++revision;
        waiting_for_names = std::any_of(rows.rows.begin(), rows.rows.end(), [](const auto& row) {
            return row.first.starts_with("wxid_") && row.first == row.second;
        });
        data = std::move(rows);
        source = candidate;
        total = count;
        ObserveCounts(candidate, hidden_count);
        return true;
    }

    void SetSelection(const std::unordered_set<std::string>& ids) {
        if (ids != selected) {
            selected = ids;
            // A new selection has not necessarily reached the UI thread yet.
            ResetCounts();
            ++revision;
        }
    }

    SessionList List() const {
        SessionList out;
        out.session_ready = Ready();
        out.session_revision = revision;
        out.sessions.reserve(data.rows.size() + selected.size());
        auto unmatched = selected;
        for (const auto& [id, name] : data.rows) {
            const bool secret = selected.contains(id) || selected.contains(name);
            out.sessions.push_back({id, name, secret, false});
            if (secret) {
                unmatched.erase(id);
                unmatched.erase(name);
            }
        }
        std::vector<std::string> placeholders(unmatched.begin(), unmatched.end());
        std::sort(placeholders.begin(), placeholders.end());
        for (const auto& id : placeholders) {
            if (!id.empty()) out.sessions.push_back({id, id, true, true});
        }
        return out;
    }
};

// Use the existing status poll to retry a limited number of redraws during
// startup. An explicit user refresh starts a new series without waiting for IPC.
struct SessionRefresh {
    uint64_t next_ms = 0;
    unsigned attempts = 0;

    bool Request(uint64_t now, bool complete, bool force) {
        if (complete || force) attempts = 0;
        if (!force && (complete || attempts >= 5 || now < next_ms)) return false;
        next_ms = now + (1000ULL << (std::min)(attempts, 3U));
        ++attempts;
        return true;
    }
};

}  // namespace wpx
