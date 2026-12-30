#include "hook_manager.h"

#include <MinHook.h>
#include <shellapi.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <memory>
#include <mutex>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "disk_usage_filter.h"
#include "logger.h"
#include "pattern_scanner.h"
#include "secret_state.h"
#include "tray_preview.h"
#include "wechat_pc_x/protocol.h"

namespace wpx {

namespace {

using GetSessionVectorFn = RawSessionVector*(__fastcall*)(void* chat_master_vm);
using GetSessionVectorByKeyFn = RawSessionVector*(__fastcall*)(void* chat_master_vm, const void* key);
using CreateCellFn = void*(__fastcall*)(void* delegate_ptr, void* list_view, int row);
using VirtualListReloadFn = void(__fastcall*)(void* list_view, int anchor_idx, int anchor_offset);
using SetCurrentChatFn = void(__fastcall*)(void* chat_master_vm, void* sp1, void* sp2, int flag);
using SearchSectionVisibleCountFn = int(__fastcall*)(void* section);
using SearchSectionGetItemAtFn = void*(__fastcall*)(void* section, void* out_sp, int index);
using FlashWindowExFn = BOOL(WINAPI*)(PFLASHWINFO pfwi);
using FlashWindowFn = BOOL(WINAPI*)(HWND hWnd, BOOL bInvert);
using ShellNotifyIconWFn = BOOL(WINAPI*)(DWORD dwMessage, PNOTIFYICONDATAW lpData);
using PlaySoundWFn = BOOL(WINAPI*)(LPCWSTR pszSound, HMODULE hmod, DWORD fdwSound);
using PlaySoundAFn = BOOL(WINAPI*)(LPCSTR pszSound, HMODULE hmod, DWORD fdwSound);
using MessageBeepFn = BOOL(WINAPI*)(UINT uType);
using NotifySoundPlayFn = void(__fastcall*)(void* tray_obj);
using NotifyNewMsgFn = void(__fastcall*)(void* notify_svc, void* msg_obj);
using TrayMouseHoveredFn = void(__fastcall*)(void* notify_svc);
using TrayUnreadSetItemsFn = void(__fastcall*)(void* window, const RawSessionVector* rows);
using TrayUnreadShowFn = void(__fastcall*)(void* window, const void* anchor);
using DiskUsageBuildFn = void(__fastcall*)(void* self, void* entries, void* extra, void* model);
using DiskUsageAddAttachmentFn = void(__fastcall*)(void* row, void* item, void* key, uint32_t time, uint64_t size);
using DiskUsageAddExtraFn = void(__fastcall*)(void* row, void* key, uint32_t time, uint64_t size);
using VoipShowCallFn = void(__fastcall*)(void* voip_ui_service);
using VoipTrayShowFn = void(__fastcall*)(void* self, void* arg2, void* arg3, void* arg4);
using VoipRingtonePlayFn = void(__fastcall*)(void* self);

GetSessionVectorFn g_orig_get_session_vector = nullptr;
GetSessionVectorByKeyFn g_orig_get_session_vector_by_key = nullptr;
CreateCellFn g_orig_create_cell = nullptr;
VirtualListReloadFn g_virtual_list_reload = nullptr;
SetCurrentChatFn g_set_current_chat = nullptr;
SearchSectionVisibleCountFn g_orig_search_visible_count = nullptr;
SearchSectionGetItemAtFn g_orig_search_get_item_at = nullptr;
FlashWindowExFn g_orig_flash_window_ex = nullptr;
FlashWindowFn g_orig_flash_window = nullptr;
ShellNotifyIconWFn g_orig_shell_notify_icon_w = nullptr;
PlaySoundWFn g_orig_play_sound_w = nullptr;
PlaySoundAFn g_orig_play_sound_a = nullptr;
MessageBeepFn g_orig_message_beep = nullptr;
NotifySoundPlayFn g_orig_notify_sound_play = nullptr;
NotifyNewMsgFn g_orig_notify_new_msg = nullptr;
TrayMouseHoveredFn g_orig_tray_mouse_hovered = nullptr;
TrayUnreadSetItemsFn g_orig_tray_unread_set_items = nullptr;
TrayUnreadShowFn g_orig_tray_unread_show = nullptr;
std::atomic<size_t> g_tray_rows_offset{tray_preview::kWindowRowsOffset};
std::atomic<bool> g_tray_rows_offset_resolved{false};
std::atomic<bool> g_tray_preview_ready{false};
DiskUsageBuildFn g_orig_disk_usage_build = nullptr;
DiskUsageAddAttachmentFn g_orig_disk_usage_add_attachment = nullptr;
DiskUsageAddExtraFn g_orig_disk_usage_add_extra = nullptr;
std::atomic<bool> g_disk_usage_ready{false};
std::atomic<uint64_t> g_tray_preview_filtered{0};
std::atomic<uint64_t> g_disk_usage_filtered{0};
std::atomic<uint64_t> g_search_filtered{0};
std::atomic<ULONGLONG> g_last_tray_icon_ms{0};
std::atomic<bool> g_has_normal_unread{false};
thread_local bool t_in_secret_notify = false;
VoipShowCallFn g_orig_voip_show_call = nullptr;
VoipTrayShowFn g_orig_voip_tray_show = nullptr;
VoipRingtonePlayFn g_orig_voip_ringtone_play = nullptr;
std::atomic<int32_t> g_secret_voip_missed{0};
std::atomic<ULONGLONG> g_voip_ringtone_mute_until{0};

struct MemoryPatchSite {
    uintptr_t address = 0;
    uint8_t orig[2] = {0x0F, 0x84};
    bool applied = false;
};
std::mutex g_patch_mutex;
std::vector<MemoryPatchSite> g_anti_revoke_sites;

std::atomic<void*> g_chat_master_vm{nullptr};
std::mutex g_snapshot_mutex;
SessionSnapshot g_session_snapshot;
SessionRefresh g_session_refresh;
std::atomic<uint64_t> g_refresh_epoch{0};
constexpr size_t kDefaultWxidOffset = 0x160;
constexpr size_t kDefaultDisplayNameDelta = 0x160;
std::atomic<size_t> g_wxid_offset{kDefaultWxidOffset};
std::atomic<size_t> g_display_name_offset{kDefaultWxidOffset + kDefaultDisplayNameDelta};
std::atomic<bool> g_display_name_calibrated{false};

std::mutex g_list_views_mutex;
std::vector<void*> g_session_list_views;
std::atomic<DWORD> g_ui_thread_id{0};
std::atomic<HHOOK> g_ui_msg_hook{nullptr};
std::atomic<bool> g_reload_pending{false};
std::atomic<bool> g_snapshot_pending{false};
constexpr UINT kMsgTriggerReload = WM_APP + 0x57;

std::atomic<uint64_t> g_filter_calls{0};
std::atomic<int32_t> g_secret_unread_count{0};

struct ShadowCacheEntry {
    RawSharedPtr* src_first = nullptr;
    RawSharedPtr* src_last = nullptr;
    uint64_t src_hash = 0;
    uint64_t state_rev = 0;
    uint64_t refresh_epoch = 0;
    uint64_t rescan_at = 0;
    bool filtering = false;
    std::vector<RawSharedPtr> storage;
    std::vector<void*> hidden_ptrs;
    std::vector<std::string> remark_matched_ids;
    RawSessionVector view{nullptr, nullptr, nullptr};
};

std::mutex g_shadow_mutex;
std::unordered_map<const RawSessionVector*, std::unique_ptr<ShadowCacheEntry>> g_shadow_cache;

// One-shot UI-thread friend lookup state (triggered by IPC find_friend).
std::mutex g_find_mutex;
std::condition_variable g_find_cv;
bool g_find_pending = false;
std::string g_find_keyword;
std::vector<FoundFriend> g_find_results;

// Plain SEH helper to read a raw pointer at base + offset.
bool TryReadPtrSafe(const void* base, size_t offset, void** out_ptr) {
    if (!base || !out_ptr) return false;
    *out_ptr = nullptr;
    __try {
        void* p = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(base) + offset);
        if (!p || reinterpret_cast<uintptr_t>(p) < 0x10000) return false;
        *out_ptr = p;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Plain SEH helper to read a Qt6 QString (24 bytes: d*, char16_t* ptr, int64_t size).
bool TryReadQStringSafe(const void* base, size_t offset, wchar_t* out_buf, size_t out_cap, size_t* out_len) {
    if (!base || !out_buf || out_cap == 0 || !out_len) return false;
    *out_len = 0;
    __try {
        const auto* raw = reinterpret_cast<const uint8_t*>(base) + offset;
        const wchar_t* ptr = *reinterpret_cast<const wchar_t* const*>(raw + 8);
        int64_t len = *reinterpret_cast<const int64_t*>(raw + 16);
        if (!ptr || reinterpret_cast<uintptr_t>(ptr) < 0x10000 || len <= 0 || len >= static_cast<int64_t>(out_cap) || len > 128) {
            return false;
        }
        // Qt QString is always NUL-terminated.
        if (ptr[len] != L'\0') {
            return false;
        }
        std::memcpy(out_buf, ptr, static_cast<size_t>(len) * sizeof(wchar_t));
        out_buf[len] = L'\0';
        *out_len = static_cast<size_t>(len);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Plain SEH helper to read unread_count = *(int32_t*)([item_ptr + 0x50] + 0x60).
int32_t TryReadUnreadCountSafe(const void* item_ptr) {
    if (!item_ptr) return 0;
    __try {
        void* unread_obj = *reinterpret_cast<void* const*>(
            reinterpret_cast<const uint8_t*>(item_ptr) + 0x50);
        if (!unread_obj || reinterpret_cast<uintptr_t>(unread_obj) < 0x10000) return 0;
        int32_t val = *reinterpret_cast<const int32_t*>(
            reinterpret_cast<const uint8_t*>(unread_obj) + 0x60);
        return (val > 0 && val < 100000) ? val : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

uint64_t ComputeVectorPointerHash(const RawSharedPtr* first, const RawSharedPtr* last) {
    uint64_t h = 14695981039346656037ULL;
    for (const RawSharedPtr* it = first; it != last; ++it) {
        h ^= reinterpret_cast<uintptr_t>(it->ptr);
        h *= 1099511628211ULL;
    }
    return h;
}

// Both fields are UTF-8 std::strings. On 4.2.1.11 item+0x140 is a second
// copy of the ID, not the displayed title bound to the chat list row.
std::string ReadSessionField(const void* item, size_t offset) {
    char buf[512];
    size_t len = 0;
    if (!TryReadWxidSafe(item, offset, buf, sizeof(buf), &len) ||
        std::memchr(buf, '\0', len) ||
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, buf, static_cast<int>(len), nullptr, 0) <= 0) {
        return {};
    }
    return std::string(buf, len);
}

bool LooksLikeInternalPathOrUrl(const std::string& s) {
    return s.starts_with("http://") || s.starts_with("https://") ||
           s.starts_with(":/") || (s.size() > 3 && s[1] == ':' && (s[2] == '\\' || s[2] == '/'));
}

void CalibrateDisplayNameOffsetIfNeeded(const RawSessionVector* src, size_t count) {
    if (g_display_name_calibrated.load(std::memory_order_acquire) || count < 6) {
        return;
    }
    const size_t wxid_off = g_wxid_offset.load(std::memory_order_acquire);
    const size_t cur_disp_off = g_display_name_offset.load(std::memory_order_acquire);
    const size_t sample_n = (std::min)(count, size_t{32});

    size_t cur_distinct = 0;
    for (size_t i = 0; i < sample_n; ++i) {
        const void* ptr = src->first[i].ptr;
        if (!ptr) continue;
        const auto id = ReadSessionField(ptr, wxid_off);
        const auto name = ReadSessionField(ptr, cur_disp_off);
        if (!name.empty() && name != id && !LooksLikeInternalPathOrUrl(name)) {
            ++cur_distinct;
        }
    }
    if (cur_distinct > 0) {
        g_display_name_calibrated.store(true, std::memory_order_release);
        return;
    }

    // Fallback runtime calibration if SessionItem's display_name shifted independently of wxid.
    const size_t scan_n = (std::min)(count, size_t{24});
    size_t best_off = 0;
    size_t best_score = 0;
    for (size_t cand = 0x40; cand <= 0x500; cand += alignof(void*)) {
        if (cand == wxid_off) continue;
        size_t valid = 0;
        size_t distinct = 0;
        size_t non_ascii = 0;
        for (size_t i = 0; i < scan_n; ++i) {
            const void* ptr = src->first[i].ptr;
            if (!ptr) continue;
            const auto name = ReadSessionField(ptr, cand);
            if (name.empty() || name.size() > 96 || LooksLikeInternalPathOrUrl(name)) continue;
            ++valid;
            const auto id = ReadSessionField(ptr, wxid_off);
            if (name != id) {
                ++distinct;
                if (std::any_of(name.begin(), name.end(),
                                [](unsigned char c) { return c >= 0x80; })) {
                    ++non_ascii;
                }
            }
        }
        if (valid < scan_n / 3 || distinct < 2) continue;
        const size_t score = distinct * 3 + non_ascii * 2 + valid;
        if (score > best_score) {
            best_score = score;
            best_off = cand;
        }
    }
    if (best_off != 0) {
        g_display_name_offset.store(best_off, std::memory_order_release);
        g_display_name_calibrated.store(true, std::memory_order_release);
        std::ostringstream oss;
        oss << "Auto-calibrated SessionItem display_name offset = 0x" << std::hex << best_off;
        Logger::Instance().Info(oss.str());
    }
}

void UpdateUnreadCounts(const RawSessionVector* src, const ShadowCacheEntry& entry) {
    int64_t unread_sum = 0;
    for (void* item : entry.hidden_ptrs) unread_sum += TryReadUnreadCountSafe(item);
    g_secret_unread_count.store(static_cast<int32_t>((std::min)(unread_sum, int64_t{INT32_MAX})),
                                std::memory_order_relaxed);
    // A filtered subset cannot establish that ordinary conversations are read.
    if (src != g_session_snapshot.source) return;
    const size_t check_n = (std::min)(entry.storage.size(), size_t{30});
    const bool normal_unread = std::any_of(entry.storage.begin(), entry.storage.begin() + check_n,
        [](const RawSharedPtr& row) { return TryReadUnreadCountSafe(row.ptr) > 0; });
    g_has_normal_unread.store(normal_unread, std::memory_order_relaxed);
}

RawSessionVector* FilterSessionVector(RawSessionVector* src) {
    g_filter_calls.fetch_add(1, std::memory_order_relaxed);
    if (src && src->first == src->last) {
        std::lock_guard<std::mutex> slk(g_snapshot_mutex);
        if (g_session_snapshot.Clear(src)) {
            g_secret_unread_count.store(0, std::memory_order_relaxed);
            if (!g_session_snapshot.Ready()) g_has_normal_unread.store(false, std::memory_order_relaxed);
            g_refresh_epoch.fetch_add(1, std::memory_order_release);
        }
        return src;
    }
    if (!src || !src->first || !src->last || src->last <= src->first) {
        return src;
    }

    const size_t count = static_cast<size_t>(src->last - src->first);
    if (count > 50000) {
        return src;
    }
    CalibrateDisplayNameOffsetIfNeeded(src, count);
    const size_t wxid_off = g_wxid_offset.load(std::memory_order_acquire);
    const size_t disp_off = g_display_name_offset.load(std::memory_order_acquire);

    // Handle one-shot find_friend query safely on WeChat's UI thread.
    {
        std::unique_lock<std::mutex> flk(g_find_mutex, std::try_to_lock);
        if (flk.owns_lock() && g_find_pending && !g_find_keyword.empty()) {
            std::string kw = g_find_keyword;
            g_find_results.clear();

            static constexpr size_t kSubPtrOffsets[] = {
                0x80, 0x90, 0xA0, 0xB0, 0xC0, 0xD0, 0xE0, 0xF0, 0x100, 0x110, 0x120, 0x130
            };

            char wxid_buf[256]{};
            char disp_buf[256]{};
            char tmp_buf[256]{};
            wchar_t wtmp_buf[256]{};
            for (const RawSharedPtr* it = src->first; it != src->last; ++it) {
                if (!it->ptr) continue;
                size_t wxid_len = 0;
                std::string wxid;
                if (TryReadWxidSafe(it->ptr, wxid_off, wxid_buf, sizeof(wxid_buf), &wxid_len)) {
                    wxid.assign(wxid_buf, wxid_len);
                }
                size_t disp_len = 0;
                std::string disp;
                if (TryReadWxidSafe(it->ptr, disp_off, disp_buf, sizeof(disp_buf), &disp_len)) {
                    disp.assign(disp_buf, disp_len);
                }

                bool matched = false;
                std::string matched_field;
                std::string matched_val;

                // Scan SessionItem inline std::string & Qt6 QString fields (0x20..0x400 step 8)
                for (size_t off = 0x20; off <= 0x400 && !matched; off += 8) {
                    size_t len = 0;
                    if (TryReadWxidSafe(it->ptr, off, tmp_buf, sizeof(tmp_buf), &len)) {
                        std::string val(tmp_buf, len);
                        if (val.find(kw) != std::string::npos) {
                            matched = true;
                            std::ostringstream fss;
                            fss << "std::string item+0x" << std::hex << off;
                            matched_field = fss.str();
                            matched_val = val;
                            break;
                        }
                    }
                    if (TryReadQStringSafe(it->ptr, off, wtmp_buf, 256, &len)) {
                        std::string val = WideToUtf8(std::wstring(wtmp_buf, len));
                        if (val.find(kw) != std::string::npos) {
                            matched = true;
                            std::ostringstream fss;
                            fss << "QString item+0x" << std::hex << off;
                            matched_field = fss.str();
                            matched_val = val;
                            break;
                        }
                    }
                }

                // Scan 1-level sub-objects (e.g. Contact shared_ptr) for std::string & QString fields
                for (size_t poff : kSubPtrOffsets) {
                    if (matched) break;
                    void* sub = nullptr;
                    if (!TryReadPtrSafe(it->ptr, poff, &sub)) continue;
                    for (size_t soff = 0; soff <= 0x240 && !matched; soff += 8) {
                        size_t len = 0;
                        if (TryReadWxidSafe(sub, soff, tmp_buf, sizeof(tmp_buf), &len)) {
                            std::string val(tmp_buf, len);
                            if (val.find(kw) != std::string::npos) {
                                matched = true;
                                std::ostringstream fss;
                                fss << "std::string [item+0x" << std::hex << poff << "]+0x" << soff;
                                matched_field = fss.str();
                                matched_val = val;
                                break;
                            }
                        }
                        if (TryReadQStringSafe(sub, soff, wtmp_buf, 256, &len)) {
                            std::string val = WideToUtf8(std::wstring(wtmp_buf, len));
                            if (val.find(kw) != std::string::npos) {
                                matched = true;
                                std::ostringstream fss;
                                fss << "QString [item+0x" << std::hex << poff << "]+0x" << soff;
                                matched_field = fss.str();
                                matched_val = val;
                                break;
                            }
                        }
                    }
                }

                if (matched) {
                    g_find_results.push_back({wxid, disp, matched_field, matched_val});
                    if (g_find_results.size() >= 10) break;
                }
            }

            g_find_pending = false;
            flk.unlock();
            g_find_cv.notify_all();
        }
    }

    auto& state = SecretState::Instance();
    const uint64_t hash = ComputeVectorPointerHash(src->first, src->last);
    const uint64_t rev = state.GetRevision();
    const uint64_t epoch = g_refresh_epoch.load(std::memory_order_acquire);
    const uint64_t now = GetTickCount64();

    std::lock_guard<std::mutex> lock(g_shadow_mutex);
    auto& entry_ptr = g_shadow_cache[src];
    if (!entry_ptr) entry_ptr = std::make_unique<ShadowCacheEntry>();
    ShadowCacheEntry& entry = *entry_ptr;

    if (entry.src_first == src->first && entry.src_last == src->last &&
        entry.src_hash == hash && entry.state_rev == rev &&
        entry.refresh_epoch == epoch && now < entry.rescan_at) {
        std::lock_guard<std::mutex> slk(g_snapshot_mutex);
        if (rev == state.GetRevision() && g_session_snapshot.ObserveCounts(src, entry.hidden_ptrs.size())) {
            UpdateUnreadCounts(src, entry);
        }
        return entry.filtering ? &entry.view : src;
    }

    // The client can populate titles or change a remark in place, even when
    // every shared_ptr is unchanged. Recheck on demand and periodically on
    // live list callbacks. Visible and hidden modes publish the same rows.
    const auto& selected = state.GetSettingsSnapshot().secret_friends;
    entry.filtering = state.IsHidden() && !selected.empty();
    entry.storage.clear();
    if (entry.filtering) entry.storage.reserve(count);
    entry.hidden_ptrs.clear();
    entry.remark_matched_ids.clear();

    SessionRows snapshot;
    const size_t limit = (std::min)(count, SessionRows::kLimit);
    snapshot.rows.reserve(limit);
    snapshot.index.reserve(limit);
    bool missing_name = false;
    for (const RawSharedPtr* it = src->first; it != src->last; ++it) {
        const auto id = ReadSessionField(it->ptr, wxid_off);
        const auto name = ReadSessionField(it->ptr, disp_off);
        const bool by_id = selected.contains(id);
        const bool by_name = !name.empty() && selected.contains(name);
        snapshot.Add(id, name, by_id || by_name);
        missing_name |= name.empty() || name == id;

        if (!entry.filtering) {
            if (snapshot.rows.size() == limit) break;
            continue;
        }
        if (by_id || by_name) {
            // Secondary lists and rows beyond the picker limit still supply
            // IDs for the tray and storage views when matching by remark.
            if (!by_id && !id.empty()) entry.remark_matched_ids.push_back(id);
            entry.hidden_ptrs.push_back(it->ptr);
        } else {
            entry.storage.push_back(*it);
        }
    }

    {
        std::lock_guard<std::mutex> slk(g_snapshot_mutex);
        if (rev == state.GetRevision()) {
            g_session_snapshot.SetSelection(selected);
            const size_t filtered = entry.hidden_ptrs.size();
            if (g_session_snapshot.Publish(src, std::move(snapshot), count, filtered) ||
                g_session_snapshot.ObserveCounts(src, filtered)) {
                UpdateUnreadCounts(src, entry);
            }
        }
    }

    entry.refresh_epoch = epoch;
    entry.rescan_at = now + (missing_name ? 2000 : 15000);
    entry.src_first = src->first;
    entry.src_last = src->last;
    entry.src_hash = hash;
    entry.state_rev = rev;

    if (!entry.filtering) return src;
    if (entry.storage.empty()) {
        static RawSharedPtr kEmptySentinel{nullptr, nullptr};
        entry.view.first = &kEmptySentinel;
        entry.view.last = &kEmptySentinel;
        entry.view.end_cap = &kEmptySentinel;
    } else {
        entry.view.first = entry.storage.data();
        entry.view.last = entry.storage.data() + entry.storage.size();
        entry.view.end_cap = entry.storage.data() + entry.storage.capacity();
    }

    return &entry.view;
}

std::atomic<size_t> g_vm_inner_offset{0xF8};
std::atomic<size_t> g_vm_selected_item_offset{0x58};

bool IsCurrentSelectedChatSecret(void* vm) {
    if (!vm) return false;
    void* inner = nullptr;
    if (!TryReadPtrSafe(vm, g_vm_inner_offset.load(std::memory_order_acquire), &inner)) return false;
    void* selected_item = nullptr;
    if (!TryReadPtrSafe(inner, g_vm_selected_item_offset.load(std::memory_order_acquire), &selected_item)) {
        return false;
    }

    auto& state = SecretState::Instance();
    char buf[256]{};
    size_t len = 0;
    const size_t wxid_off = g_wxid_offset.load(std::memory_order_acquire);
    const size_t disp_off = g_display_name_offset.load(std::memory_order_acquire);
    if (TryReadWxidSafe(selected_item, wxid_off, buf, sizeof(buf), &len)) {
        if (state.IsSecretFriend(std::string(buf, len))) return true;
    }
    if (TryReadWxidSafe(selected_item, disp_off, buf, sizeof(buf), &len)) {
        if (state.IsSecretFriend(std::string(buf, len))) return true;
    }
    return false;
}

bool InvokeSetCurrentChatEmptySafe(void* vm) {
    __try {
        RawSharedPtr empty1{nullptr, nullptr};
        RawSharedPtr empty2{nullptr, nullptr};
        g_set_current_chat(vm, &empty1, &empty2, 0);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void SafeClearRightPaneIfSecret() {
    if (!SecretState::Instance().IsHidden() || !SecretState::Instance().ClearRightPaneOnHide()) {
        return;
    }
    void* vm = g_chat_master_vm.load(std::memory_order_acquire);
    if (!vm || !g_set_current_chat) {
        return;
    }
    if (!IsCurrentSelectedChatSecret(vm)) {
        return;
    }
    if (InvokeSetCurrentChatEmptySafe(vm)) {
        Logger::Instance().Info("Cleared right chat pane because active chat belonged to a secret friend.");
    }
}

void SafeInvokeSingleReload(void* lv, bool visibility_changed) {
    if (!lv || !g_virtual_list_reload) {
        return;
    }
    __try {
        if (visibility_changed) {
            // Only a visibility change shifts row indices. Refreshing the
            // picker must leave the current selection and chat pane intact.
            auto* base = reinterpret_cast<uint8_t*>(lv);
            *reinterpret_cast<int32_t*>(base + 0x2C0) = -1;
            *reinterpret_cast<int32_t*>(base + 0x2C4) = -1;
        }
        g_virtual_list_reload(lv, -1, 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        // Ignore if a list view was destroyed or transiently invalid.
    }
}

void SafeInvokeReloadOnUiThread(bool visibility_changed) {
    if (visibility_changed) SafeClearRightPaneIfSecret();
    std::vector<void*> views;
    {
        std::lock_guard<std::mutex> lock(g_list_views_mutex);
        views = g_session_list_views;
    }
    for (void* lv : views) {
        SafeInvokeSingleReload(lv, visibility_changed);
    }
}

LRESULT CALLBACK UiGetMessageHookProc(int code, WPARAM wparam, LPARAM lparam) {
    if (code >= 0 && wparam == PM_REMOVE && lparam != 0) {
        const auto* msg = reinterpret_cast<const MSG*>(lparam);
        if (msg->message == kMsgTriggerReload || g_reload_pending.load(std::memory_order_acquire)) {
            const bool visibility_changed = g_reload_pending.exchange(false, std::memory_order_acq_rel);
            const bool refresh = g_snapshot_pending.exchange(false, std::memory_order_acq_rel);
            if (visibility_changed || refresh) {
                SafeInvokeReloadOnUiThread(visibility_changed);
            }
        }
    }
    return CallNextHookEx(nullptr, code, wparam, lparam);
}

void EnsureUiMessageHookInstalled() {
    DWORD tid = GetCurrentThreadId();
    g_ui_thread_id.store(tid, std::memory_order_release);
    if (g_ui_msg_hook.load(std::memory_order_acquire) == nullptr) {
        HHOOK h = SetWindowsHookExW(WH_GETMESSAGE, UiGetMessageHookProc, nullptr, tid);
        if (h) {
            HHOOK expected = nullptr;
            if (!g_ui_msg_hook.compare_exchange_strong(expected, h, std::memory_order_acq_rel)) {
                UnhookWindowsHookEx(h);
            } else {
                Logger::Instance().Info("Installed UI-thread WH_GETMESSAGE hook for instant list reload.");
            }
        }
    }
}

void* __fastcall DetourCreateCell(void* delegate_ptr, void* list_view, int row) {
    if (list_view) {
        bool is_new = false;
        {
            std::lock_guard<std::mutex> lock(g_list_views_mutex);
            if (std::find(g_session_list_views.begin(), g_session_list_views.end(), list_view) ==
                g_session_list_views.end()) {
                g_session_list_views.push_back(list_view);
                is_new = true;
            }
        }
        if (is_new) {
            std::ostringstream oss;
            oss << "Captured ChatSessionList VirtualListView* = 0x" << std::hex
                << reinterpret_cast<uintptr_t>(list_view);
            Logger::Instance().Info(oss.str());
        }
        EnsureUiMessageHookInstalled();
    }
    return g_orig_create_cell(delegate_ptr, list_view, row);
}

RawSessionVector* __fastcall DetourGetSessionVector(void* chat_master_vm) {
    if (chat_master_vm) g_chat_master_vm.store(chat_master_vm, std::memory_order_release);
    return FilterSessionVector(g_orig_get_session_vector(chat_master_vm));
}

RawSessionVector* __fastcall DetourGetSessionVectorByKey(void* chat_master_vm, const void* key) {
    if (chat_master_vm) g_chat_master_vm.store(chat_master_vm, std::memory_order_release);
    return FilterSessionVector(g_orig_get_session_vector_by_key(chat_master_vm, key));
}

bool IsBlankOrEmptyIcon(HICON hIcon) {
    if (!hIcon) return true;
    ICONINFO ii{};
    if (!GetIconInfo(hIcon, &ii)) return false;
    bool is_blank = false;
    if (ii.hbmColor) {
        BITMAP bm{};
        if (GetObjectW(ii.hbmColor, sizeof(bm), &bm) == sizeof(bm) && bm.bmWidth > 0 && bm.bmHeight > 0) {
            const LONG byte_count = bm.bmWidthBytes * bm.bmHeight;
            if (byte_count > 0 && byte_count <= 262144) {
                std::vector<uint8_t> pixels(static_cast<size_t>(byte_count));
                if (GetBitmapBits(ii.hbmColor, byte_count, pixels.data()) == byte_count) {
                    is_blank = true;
                    for (uint8_t b : pixels) {
                        if (b != 0) {
                            is_blank = false;
                            break;
                        }
                    }
                }
            }
        }
    }
    if (ii.hbmColor) DeleteObject(ii.hbmColor);
    if (ii.hbmMask) DeleteObject(ii.hbmMask);
    return is_blank;
}

bool ShouldSuppressVisualNotification() {
    auto& state = SecretState::Instance();
    if (!state.IsHidden() || !state.MuteNotificationsWhenHidden() || !state.HasSecretFriends()) {
        return false;
    }
    if (t_in_secret_notify) {
        return true;
    }
    // Only suppress ambient tray/taskbar flashing when there are NO normal unread messages
    // and there IS a secret unread/missed call (so non-secret friends always flash normally).
    return !g_has_normal_unread.load(std::memory_order_relaxed) &&
           (g_secret_unread_count.load(std::memory_order_relaxed) > 0 ||
            g_secret_voip_missed.load(std::memory_order_relaxed) > 0);
}

BOOL WINAPI DetourFlashWindowEx(PFLASHWINFO pfwi) {
    if (ShouldSuppressVisualNotification() &&
        pfwi && pfwi->dwFlags != FLASHW_STOP) {
        return TRUE;  // Suppress taskbar button flashing only for secret friends.
    }
    return g_orig_flash_window_ex ? g_orig_flash_window_ex(pfwi) : TRUE;
}

BOOL WINAPI DetourFlashWindow(HWND hWnd, BOOL bInvert) {
    if (ShouldSuppressVisualNotification() && bInvert) {
        return TRUE;  // Suppress legacy FlashWindow only for secret friends.
    }
    return g_orig_flash_window ? g_orig_flash_window(hWnd, bInvert) : TRUE;
}

BOOL WINAPI DetourShellNotifyIconW(DWORD dwMessage, PNOTIFYICONDATAW lpData) {
    if (ShouldSuppressVisualNotification() &&
        dwMessage == NIM_MODIFY && lpData) {
        NOTIFYICONDATAW copy = *lpData;
        bool modified = false;

        if (copy.uFlags & NIF_INFO) {
            copy.uFlags &= ~NIF_INFO;
            modified = true;
        }
        if (copy.uFlags & NIF_ICON) {
            const ULONGLONG now = GetTickCount64();
            const ULONGLONG prev = g_last_tray_icon_ms.exchange(now, std::memory_order_acq_rel);
            const bool rapid_toggle = (prev != 0 && (now - prev) < 2500);
            if (IsBlankOrEmptyIcon(copy.hIcon) || rapid_toggle) {
                // Block tray icon blinking only when unread is from secret friends.
                copy.uFlags &= ~NIF_ICON;
                modified = true;
            }
        }

        if (modified) {
            if (copy.uFlags == 0) {
                return TRUE;
            }
            return g_orig_shell_notify_icon_w ? g_orig_shell_notify_icon_w(dwMessage, &copy) : TRUE;
        }
    }
    return g_orig_shell_notify_icon_w ? g_orig_shell_notify_icon_w(dwMessage, lpData) : TRUE;
}

void __fastcall DetourNotifySoundPlay(void* tray_obj) {
    if (t_in_secret_notify &&
        SecretState::Instance().IsHidden() &&
        SecretState::Instance().MuteSoundWhenHidden()) {
        return;  // Suppress WeChat internal message sound ONLY for secret friends.
    }
    if (g_orig_notify_sound_play) {
        g_orig_notify_sound_play(tray_obj);
    }
}

enum class HiddenSurface { Tray, DiskUsage };

std::unordered_set<std::string> GetHiddenConversationIds(HiddenSurface surface) {
    auto& state = SecretState::Instance();
    if (!state.IsHidden()) return {};
    const uint64_t rev = state.GetRevision();
    auto cfg = state.GetSettingsSnapshot();
    if (cfg.secret_friends.empty() ||
        (surface == HiddenSurface::DiskUsage && !cfg.hide_disk_usage_when_hidden) ||
        (surface == HiddenSurface::Tray && !cfg.mute_notifications_when_hidden)) return {};

    // Keep the picker snapshot as a fallback until the current lists are rebuilt.
    // Match only configured names, never IDs inferred from another remark.
    std::vector<std::string> matched_ids;
    {
        std::lock_guard<std::mutex> lock(g_snapshot_mutex);
        for (const auto& [id, name] : g_session_snapshot.data.rows) {
            if (cfg.secret_friends.contains(name)) matched_ids.push_back(id);
        }
    }
    cfg.secret_friends.insert(matched_ids.begin(), matched_ids.end());
    {
        std::lock_guard<std::mutex> lock(g_shadow_mutex);
        if (rev == state.GetRevision()) {
            for (const auto& [_, entry] : g_shadow_cache) {
                if (!entry || entry->state_rev != rev) continue;
                const auto& ids = entry->remark_matched_ids;
                cfg.secret_friends.insert(ids.begin(), ids.end());
            }
        }
    }
    return std::move(cfg.secret_friends);
}

void __fastcall DetourDiskUsageBuild(void* self, void* entries, void* extra, void* model) {
    if (!g_orig_disk_usage_build) return;
    if (!g_disk_usage_ready.load(std::memory_order_acquire)) {
        g_orig_disk_usage_build(self, entries, extra, model);
        return;
    }
    const DiskUsageFilter filter(GetHiddenConversationIds(HiddenSurface::DiskUsage));
    g_orig_disk_usage_build(self, entries, extra, model);
}

// WeChat only appends rows with a nonzero total to the two conversation lists.
// Omit contributions before it builds the search, sort and selection vectors.
// The underlying records, selection indices and cleanup operations are untouched.
void __fastcall DetourDiskUsageAddAttachment(void* row, void* item, void* key, uint32_t time, uint64_t size) {
    if (DiskUsageFilter::ShouldSkip(row)) {
        g_disk_usage_filtered.fetch_add(1, std::memory_order_relaxed);
    } else if (g_orig_disk_usage_add_attachment) {
        g_orig_disk_usage_add_attachment(row, item, key, time, size);
    }
}

void __fastcall DetourDiskUsageAddExtra(void* row, void* key, uint32_t time, uint64_t size) {
    if (DiskUsageFilter::ShouldSkip(row)) {
        g_disk_usage_filtered.fetch_add(1, std::memory_order_relaxed);
    } else if (g_orig_disk_usage_add_extra) {
        g_orig_disk_usage_add_extra(row, key, time, size);
    }
}

void __fastcall DetourTrayMouseHovered(void* notify_svc) {
    // Never decide whether to show a whole card from the main list's unread
    // counters. With older patterns, deny the preview until both hooks are live.
    if (!g_tray_preview_ready.load(std::memory_order_acquire) &&
        !GetHiddenConversationIds(HiddenSurface::Tray).empty()) {
        return;
    }
    if (g_orig_tray_mouse_hovered) {
        g_orig_tray_mouse_hovered(notify_svc);
    }
}

void __fastcall DetourTrayUnreadSetItems(void* window, const RawSessionVector* rows) {
    if (!g_orig_tray_unread_set_items) return;
    const auto hidden = GetHiddenConversationIds(HiddenSurface::Tray);
    if (hidden.empty()) {
        g_orig_tray_unread_set_items(window, rows);
        return;
    }

    // The native setter copies shared_ptrs synchronously. Keep the borrowed
    // rows alive for this call only, without mutating the notification queue.
    auto visible = tray_preview::FilterRows(rows, hidden);
    const RawSharedPtr* first_row = nullptr;
    const size_t count = tray_preview::ReadRows(rows, first_row);
    if (count > visible.size()) {
        g_tray_preview_filtered.fetch_add(count - visible.size(), std::memory_order_relaxed);
    }
    RawSharedPtr empty{};
    auto* first = visible.empty() ? &empty : visible.data();
    const RawSessionVector view{first, first + visible.size(), first + visible.size()};
    // Passing an empty list also closes the card if it is already on screen.
    g_orig_tray_unread_set_items(window, &view);
}

void __fastcall DetourTrayUnreadShow(void* window, const void* anchor) {
    // The timer fires after hover. Check the actual window rows in case the
    // list is now empty or the user switched to hidden mode in the meantime.
    const auto hidden = GetHiddenConversationIds(HiddenSurface::Tray);
    if (!hidden.empty() &&
        (!g_tray_preview_ready.load(std::memory_order_acquire) ||
         !tray_preview::CanShow(window, hidden, g_tray_rows_offset.load(std::memory_order_acquire)))) {
        return;
    }
    if (g_orig_tray_unread_show) g_orig_tray_unread_show(window, anchor);
}

BOOL WINAPI DetourPlaySoundW(LPCWSTR pszSound, HMODULE hmod, DWORD fdwSound) {
    if (pszSound != nullptr && t_in_secret_notify &&
        SecretState::Instance().IsHidden() &&
        SecretState::Instance().MuteSoundWhenHidden()) {
        return TRUE;
    }
    return g_orig_play_sound_w ? g_orig_play_sound_w(pszSound, hmod, fdwSound) : TRUE;
}

BOOL WINAPI DetourPlaySoundA(LPCSTR pszSound, HMODULE hmod, DWORD fdwSound) {
    if (pszSound != nullptr && t_in_secret_notify &&
        SecretState::Instance().IsHidden() &&
        SecretState::Instance().MuteSoundWhenHidden()) {
        return TRUE;
    }
    return g_orig_play_sound_a ? g_orig_play_sound_a(pszSound, hmod, fdwSound) : TRUE;
}

BOOL WINAPI DetourMessageBeep(UINT uType) {
    if (t_in_secret_notify &&
        SecretState::Instance().IsHidden() &&
        SecretState::Instance().MuteSoundWhenHidden()) {
        return TRUE;
    }
    return g_orig_message_beep ? g_orig_message_beep(uType) : TRUE;
}

bool MatchSecretInString(const std::string& val, const std::vector<std::string>& secrets) {
    if (val.empty()) return false;
    for (const auto& s : secrets) {
        if (s == val) return true;
        if (s.size() >= 6 && val.find(s) != std::string::npos) return true;
    }
    return false;
}

bool ScanObjectForSecret(const void* obj, size_t max_off, const std::vector<std::string>& secrets,
                         char* buf, size_t buf_cap, wchar_t* wbuf, size_t wbuf_cap) {
    if (!obj) return false;
    size_t len = 0;
    for (size_t off = 0x00; off <= max_off; off += 8) {
        if (TryReadWxidSafe(obj, off, buf, buf_cap, &len)) {
            if (MatchSecretInString(std::string(buf, len), secrets)) return true;
        }
        if (TryReadQStringSafe(obj, off, wbuf, wbuf_cap, &len)) {
            if (MatchSecretInString(WideToUtf8(std::wstring(wbuf, len)), secrets)) return true;
        }
    }
    return false;
}

bool DoesVoipContextMatchSecretFriend(const void* voip_ui_service) {
    if (!voip_ui_service) return false;
    const auto secrets = SecretState::Instance().GetSecretFriends();
    if (secrets.empty()) return false;

    char buf[256]{};
    wchar_t wbuf[256]{};

    // Level 0: inline fields in VoipUIService / CallContext (0x00 .. 0x300)
    if (ScanObjectForSecret(voip_ui_service, 0x300, secrets, buf, sizeof(buf), wbuf, 256)) {
        return true;
    }

    // Level 1 & Level 2: dereference pointers inside VoipUIService (0x00 .. 0x300)
    for (size_t off = 0x00; off <= 0x300; off += 8) {
        void* sub = nullptr;
        if (!TryReadPtrSafe(voip_ui_service, off, &sub) || !sub) continue;
        if (ScanObjectForSecret(sub, 0x300, secrets, buf, sizeof(buf), wbuf, 256)) {
            return true;
        }
        for (size_t soff = 0x00; soff <= 0x140; soff += 8) {
            void* sub2 = nullptr;
            if (!TryReadPtrSafe(sub, soff, &sub2) || !sub2) continue;
            if (ScanObjectForSecret(sub2, 0x200, secrets, buf, sizeof(buf), wbuf, 256)) {
                return true;
            }
        }
    }
    return false;
}

void __fastcall DetourNotifyNewMsg(void* notify_svc, void* msg_obj) {
    auto& state = SecretState::Instance();
    if (state.IsHidden() && state.HasSecretFriends() &&
        (state.MuteNotificationsWhenHidden() || state.MuteSoundWhenHidden())) {
        if (DoesVoipContextMatchSecretFriend(msg_obj)) {
            if (state.MuteNotificationsWhenHidden() && state.MuteSoundWhenHidden()) {
                // Both visual and sound mute enabled -> drop secret-friend notification completely
                // so normal friends' tray/taskbar/sound notifications remain 100% unaffected.
                Logger::Instance().Info("Suppressed secret-friend message notification (visual + sound).");
                return;
            }
            bool prev = t_in_secret_notify;
            t_in_secret_notify = true;
            if (g_orig_notify_new_msg) {
                g_orig_notify_new_msg(notify_svc, msg_obj);
            }
            t_in_secret_notify = prev;
            return;
        }
    }
    if (g_orig_notify_new_msg) {
        g_orig_notify_new_msg(notify_svc, msg_obj);
    }
}

void __fastcall DetourVoipShowCall(void* voip_ui_service) {
    auto& state = SecretState::Instance();
    if (state.IsHidden() && state.BlockVoipWhenHidden() && state.HasSecretFriends()) {
        if (DoesVoipContextMatchSecretFriend(voip_ui_service)) {
            g_secret_voip_missed.fetch_add(1, std::memory_order_relaxed);
            g_voip_ringtone_mute_until.store(GetTickCount64() + 60000ULL, std::memory_order_release);
            Logger::Instance().Info("Blocked incoming VoIP/video call UI from secret friend.");
            return;
        }
        Logger::Instance().Info("DetourVoipShowCall invoked (hidden), caller did not match secret_friends.");
    }
    if (g_orig_voip_show_call) {
        g_orig_voip_show_call(voip_ui_service);
    }
}

void __fastcall DetourVoipTrayShow(void* self, void* arg2, void* arg3, void* arg4) {
    auto& state = SecretState::Instance();
    if (state.IsHidden() && state.BlockVoipWhenHidden() && state.HasSecretFriends()) {
        if (DoesVoipContextMatchSecretFriend(self) ||
            DoesVoipContextMatchSecretFriend(arg2) ||
            DoesVoipContextMatchSecretFriend(arg3)) {
            g_secret_voip_missed.fetch_add(1, std::memory_order_relaxed);
            g_voip_ringtone_mute_until.store(GetTickCount64() + 60000ULL, std::memory_order_release);
            Logger::Instance().Info("Blocked incoming VOIPTrayWindow banner from secret friend.");
            return;
        }
        Logger::Instance().Info("DetourVoipTrayShow invoked (hidden), caller did not match secret_friends.");
    }
    if (g_orig_voip_tray_show) {
        g_orig_voip_tray_show(self, arg2, arg3, arg4);
    }
}

void __fastcall DetourVoipRingtonePlay(void* self) {
    auto& state = SecretState::Instance();
    if (state.IsHidden() && state.BlockVoipWhenHidden() && state.HasSecretFriends()) {
        const ULONGLONG now = GetTickCount64();
        if (now < g_voip_ringtone_mute_until.load(std::memory_order_acquire) ||
            DoesVoipContextMatchSecretFriend(self)) {
            Logger::Instance().Info("Muted VoIP incoming ringtone for blocked secret call.");
            return;
        }
    }
    if (g_orig_voip_ringtone_play) {
        g_orig_voip_ringtone_play(self);
    }
}

bool WriteMemoryBytes(uintptr_t addr, const uint8_t* bytes, size_t len) {
    DWORD old_prot = 0;
    if (!VirtualProtect(reinterpret_cast<LPVOID>(addr), len, PAGE_EXECUTE_READWRITE, &old_prot)) {
        return false;
    }
    std::memcpy(reinterpret_cast<void*>(addr), bytes, len);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<LPCVOID>(addr), len);
    DWORD tmp = 0;
    VirtualProtect(reinterpret_cast<LPVOID>(addr), len, old_prot, &tmp);
    return true;
}

// --- SearchSection filtering (covers "最常使用" & Global Search Results) ---
thread_local bool t_in_search_hook = false;

struct SearchSectionCacheEntry {
    RawSharedPtr* vec_first = nullptr;
    RawSharedPtr* vec_last = nullptr;
    int raw_count = 0;
    uint64_t state_rev = 0;
    std::vector<int> filtered_indices;
};

std::mutex g_search_cache_mutex;
std::unordered_map<void*, SearchSectionCacheEntry> g_search_cache;

bool MatchesAnySecret(const char* data, size_t len, const std::vector<std::string>& secrets) {
    for (const auto& s : secrets) {
        if (s.size() == len && std::memcmp(s.data(), data, len) == 0) {
            return true;
        }
    }
    return false;
}

bool IsSearchItemSecret(const void* search_item, const std::vector<std::string>& secrets) {
    if (!search_item || secrets.empty()) return false;
    char buf[256]{};
    size_t len = 0;

    // 1. Check inline std::string fields on SearchItem (e.g. wxid at +0x10..+0xA0)
    for (size_t off = 0x10; off <= 0xA0; off += 8) {
        if (TryReadWxidSafe(search_item, off, buf, sizeof(buf), &len)) {
            if (MatchesAnySecret(buf, len, secrets)) {
                return true;
            }
        }
    }
    // 2. Check 1-level sub-objects (e.g. Contact* at +0x18..+0x38, such as SearchRecentItem+0x20)
    for (size_t poff = 0x18; poff <= 0x38; poff += 8) {
        void* sub = nullptr;
        if (!TryReadPtrSafe(search_item, poff, &sub)) continue;
        for (size_t soff = 0x00; soff <= 0x60; soff += 8) {
            if (TryReadWxidSafe(sub, soff, buf, sizeof(buf), &len)) {
                if (MatchesAnySecret(buf, len, secrets)) {
                    return true;
                }
            }
        }
    }
    return false;
}

std::atomic<size_t> g_search_expanded_off{0x08};
std::atomic<size_t> g_search_collapse_off{0x0C};
std::atomic<size_t> g_search_header_off{0x38};
std::atomic<size_t> g_search_more_off{0x39};
std::atomic<size_t> g_search_vec_off{0x48};
std::atomic<size_t> g_search_ensure_slot{5};

bool TryGetSearchSectionRawCountAndEnsureLoaded(void* section, int max_ensure,
                                                int& out_raw_count,
                                                RawSessionVector& out_items) {
    out_raw_count = 0;
    out_items = {nullptr, nullptr, nullptr};
    if (!section) return false;
    const size_t vec_off = g_search_vec_off.load(std::memory_order_acquire);
    const size_t ensure_slot = g_search_ensure_slot.load(std::memory_order_acquire);
    __try {
        using VtableCountFn = int(__fastcall*)(void*);
        using VtableEnsureFn = void(__fastcall*)(void*, int);
        auto** vtbl = *reinterpret_cast<void***>(section);
        if (!vtbl || !vtbl[0] || !vtbl[ensure_slot]) return false;
        int raw_count = reinterpret_cast<VtableCountFn>(vtbl[0])(section);
        if (raw_count <= 0) {
            out_raw_count = raw_count;
            return true;
        }
        auto* vec = reinterpret_cast<RawSessionVector*>(reinterpret_cast<uint8_t*>(section) + vec_off);
        size_t loaded = (vec->first && vec->last && vec->last >= vec->first)
                            ? static_cast<size_t>(vec->last - vec->first)
                            : 0;
        int want = (raw_count < max_ensure) ? raw_count : max_ensure;
        if (loaded < static_cast<size_t>(want) && want > 0) {
            reinterpret_cast<VtableEnsureFn>(vtbl[ensure_slot])(section, want - 1);
            vec = reinterpret_cast<RawSessionVector*>(reinterpret_cast<uint8_t*>(section) + vec_off);
        }
        out_raw_count = raw_count;
        out_items = *vec;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

std::vector<int> BuildFilteredSearchIndices(void* section) {
    const uint8_t* base = reinterpret_cast<const uint8_t*>(section);
    const uint8_t expanded = base[g_search_expanded_off.load(std::memory_order_acquire)];
    const uint32_t collapse_limit = *reinterpret_cast<const uint32_t*>(
        base + g_search_collapse_off.load(std::memory_order_acquire));
    const auto secrets = SecretState::Instance().GetSecretFriends();
    const uint64_t rev = SecretState::Instance().GetRevision();

    // Only materialize what is needed for display (never force-load 1000 items synchronously).
    int max_ensure = expanded ? 64 : static_cast<int>(collapse_limit + secrets.size() + 4);
    if (max_ensure > 64) max_ensure = 64;

    int raw_count = 0;
    RawSessionVector vec{};
    if (!TryGetSearchSectionRawCountAndEnsureLoaded(section, max_ensure, raw_count, vec) || raw_count <= 0) {
        return {};
    }

    {
        std::lock_guard<std::mutex> lock(g_search_cache_mutex);
        auto it = g_search_cache.find(section);
        if (it != g_search_cache.end() &&
            it->second.vec_first == vec.first &&
            it->second.vec_last == vec.last &&
            it->second.raw_count == raw_count &&
            it->second.state_rev == rev) {
            return it->second.filtered_indices;
        }
    }

    std::vector<int> indices;
    if (!vec.first || !vec.last || vec.last <= vec.first) {
        int cap = (std::min)(raw_count, 2000);
        indices.reserve(static_cast<size_t>(cap));
        for (int i = 0; i < cap; ++i) indices.push_back(i);
    } else {
        size_t loaded = static_cast<size_t>(vec.last - vec.first);
        size_t scan_limit = (std::min)(loaded, static_cast<size_t>(raw_count));
        indices.reserve(static_cast<size_t>((std::min)(raw_count, 2000)));
        for (size_t i = 0; i < scan_limit; ++i) {
            if (!IsSearchItemSecret(vec.first[i].ptr, secrets)) {
                indices.push_back(static_cast<int>(i));
            }
        }
        g_search_filtered.fetch_add(scan_limit - indices.size(), std::memory_order_relaxed);
        // Keep unloaded tail indices intact if section has more items beyond scan_limit.
        for (int i = static_cast<int>(scan_limit); i < raw_count && i < 2000; ++i) {
            indices.push_back(i);
        }
    }

    {
        std::lock_guard<std::mutex> lock(g_search_cache_mutex);
        g_search_cache[section] = {vec.first, vec.last, raw_count, rev, indices};
    }
    return indices;
}

int __fastcall DetourSearchSectionVisibleCount(void* section) {
    auto& state = SecretState::Instance();
    if (t_in_search_hook || !section || !state.IsHidden() || !state.HasSecretFriends()) {
        return g_orig_search_visible_count(section);
    }

    t_in_search_hook = true;
    auto filtered = BuildFilteredSearchIndices(section);
    t_in_search_hook = false;

    const uint8_t* base = reinterpret_cast<const uint8_t*>(section);
    const uint8_t expanded = base[g_search_expanded_off.load(std::memory_order_acquire)];
    const uint32_t collapse_limit = *reinterpret_cast<const uint32_t*>(
        base + g_search_collapse_off.load(std::memory_order_acquire));
    const uint8_t has_header = base[g_search_header_off.load(std::memory_order_acquire)];
    const uint8_t has_more = base[g_search_more_off.load(std::memory_order_acquire)];

    uint32_t count = static_cast<uint32_t>(filtered.size());
    uint32_t shown = count;
    if (!expanded && shown > collapse_limit) {
        shown = collapse_limit;
    }
    uint32_t total = shown + ((shown != 0 && has_header != 0) ? 1u : 0u);
    if (has_more == 1 && count > collapse_limit && !expanded) {
        total += 1u;
    }
    return static_cast<int>(total);
}

void* __fastcall DetourSearchSectionGetItemAt(void* section, void* out_sp, int index) {
    auto& state = SecretState::Instance();
    if (t_in_search_hook || !section || !state.IsHidden() || !state.HasSecretFriends()) {
        return g_orig_search_get_item_at(section, out_sp, index);
    }

    const uint8_t* base = reinterpret_cast<const uint8_t*>(section);
    const uint8_t expanded = base[g_search_expanded_off.load(std::memory_order_acquire)];
    const uint32_t collapse_limit = *reinterpret_cast<const uint32_t*>(
        base + g_search_collapse_off.load(std::memory_order_acquire));
    const uint8_t has_header = base[g_search_header_off.load(std::memory_order_acquire)];
    const uint8_t has_more = base[g_search_more_off.load(std::memory_order_acquire)];

    if (index == 0 && has_header == 1) {
        return g_orig_search_get_item_at(section, out_sp, index);
    }

    t_in_search_hook = true;
    auto filtered = BuildFilteredSearchIndices(section);
    t_in_search_hook = false;

    uint32_t count = static_cast<uint32_t>(filtered.size());
    uint32_t shown = (!expanded && count > collapse_limit) ? collapse_limit : count;
    int item_pos = index - (has_header ? 1 : 0);

    // If requesting the "more" footer row, forward to original footer index.
    if (has_more == 1 && !expanded && count > collapse_limit &&
        item_pos == static_cast<int>(shown)) {
        int orig_vis = g_orig_search_visible_count(section);
        return g_orig_search_get_item_at(section, out_sp, orig_vis - 1);
    }

    if (item_pos >= 0 && static_cast<size_t>(item_pos) < filtered.size()) {
        int orig_index = filtered[static_cast<size_t>(item_pos)] + (has_header ? 1 : 0);
        return g_orig_search_get_item_at(section, out_sp, orig_index);
    }

    return g_orig_search_get_item_at(section, out_sp, index);
}

BOOL CALLBACK InvalidateProcessWindowsProc(HWND hwnd, LPARAM lparam) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == static_cast<DWORD>(lparam) && IsWindowVisible(hwnd)) {
        RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_INTERNALPAINT);
        PostMessageW(hwnd, WM_PAINT, 0, 0);
    }
    return TRUE;
}

void RequestSessionRefresh() {
    // Never wait for a UI response or call client code on the pipe thread.
    // Before a list view exists only the window repaint can be scheduled.
    g_refresh_epoch.fetch_add(1, std::memory_order_release);
    const DWORD tid = g_ui_thread_id.load(std::memory_order_acquire);
    if (tid && g_ui_msg_hook.load(std::memory_order_acquire) &&
        !g_snapshot_pending.exchange(true, std::memory_order_acq_rel)) {
        if (!PostThreadMessageW(tid, kMsgTriggerReload, 0, 0)) {
            g_snapshot_pending.store(false, std::memory_order_release);
        }
    }
    EnumWindows(InvalidateProcessWindowsProc, static_cast<LPARAM>(GetCurrentProcessId()));
}

}  // namespace

HookManager& HookManager::Instance() {
    static HookManager inst;
    return inst;
}

RuntimeStats HookManager::GetRuntimeStats() const {
    RuntimeStats stats;
    stats.filter_calls = g_filter_calls.load(std::memory_order_relaxed);
    const auto& state = SecretState::Instance();
    const auto& selected = state.GetSettingsSnapshot().secret_friends;
    bool refresh = false;
    {
        std::lock_guard<std::mutex> lock(g_snapshot_mutex);
        g_session_snapshot.SetSelection(selected);
        stats.session_ready = g_session_snapshot.Ready();
        stats.session_revision = g_session_snapshot.revision;
        stats.snapshot_count = g_session_snapshot.data.rows.size();
        stats.last_total_sessions = g_session_snapshot.total;
        const bool hiding = state.IsHidden();
        if (hiding && !selected.empty()) {
            stats.last_hidden_sessions = g_session_snapshot.hidden;
            const int64_t unread = stats.last_hidden_sessions ?
                g_secret_unread_count.load(std::memory_order_relaxed) : 0;
            stats.secret_unread_count = static_cast<int32_t>((std::min)(int64_t{INT32_MAX},
                unread + g_secret_voip_missed.load(std::memory_order_relaxed)));
        }
        refresh = g_session_refresh.Request(GetTickCount64(), g_session_snapshot.RefreshComplete(hiding), false);
    }
    if (refresh) RequestSessionRefresh();
    stats.tray_preview_ready = g_tray_preview_ready.load(std::memory_order_acquire);
    stats.disk_usage_ready = g_disk_usage_ready.load(std::memory_order_acquire);
    stats.tray_preview_filtered = g_tray_preview_filtered.load(std::memory_order_relaxed);
    stats.disk_usage_filtered = g_disk_usage_filtered.load(std::memory_order_relaxed);
    stats.search_filtered = g_search_filtered.load(std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(g_patch_mutex);
        stats.anti_revoke_active = g_anti_revoke_sites.size() == 2 &&
            std::all_of(g_anti_revoke_sites.begin(), g_anti_revoke_sites.end(),
                        [](const MemoryPatchSite& site) { return site.applied; });
    }
    return stats;
}

std::vector<FoundFriend> HookManager::FindFriendsByKeyword(const std::string& keyword, uint32_t timeout_ms) {
    if (keyword.empty()) {
        return {};
    }
    {
        std::lock_guard<std::mutex> lock(g_find_mutex);
        g_find_keyword = keyword;
        g_find_results.clear();
        g_find_pending = true;
    }
    // Nudge visible windows to trigger a UI callback if possible.
    EnumWindows(InvalidateProcessWindowsProc, static_cast<LPARAM>(GetCurrentProcessId()));

    std::unique_lock<std::mutex> lock(g_find_mutex);
    g_find_cv.wait_for(lock, std::chrono::milliseconds(timeout_ms), [] { return !g_find_pending; });
    g_find_pending = false;
    return g_find_results;
}

SessionList HookManager::ListSessions(bool force_refresh) const {
    const auto& selected = SecretState::Instance().GetSettingsSnapshot().secret_friends;
    SessionList list;
    bool refresh = false;
    {
        std::lock_guard<std::mutex> lock(g_snapshot_mutex);
        g_session_snapshot.SetSelection(selected);
        list = g_session_snapshot.List();
        refresh = g_session_refresh.Request(GetTickCount64(),
            g_session_snapshot.RefreshComplete(SecretState::Instance().IsHidden()), force_refresh);
    }
    if (refresh) RequestSessionRefresh();
    return list;
}

void HookManager::SetAntiRevokeEnabled(bool enabled) {
    static constexpr uint8_t kPatchJmp[2] = {0x90, 0xE9};  // nop; jmp rel32
    std::lock_guard<std::mutex> lock(g_patch_mutex);
    for (auto& site : g_anti_revoke_sites) {
        if (site.address == 0) continue;
        if (enabled && !site.applied) {
            if (WriteMemoryBytes(site.address, kPatchJmp, 2)) {
                site.applied = true;
            }
        } else if (!enabled && site.applied) {
            if (WriteMemoryBytes(site.address, site.orig, 2)) {
                site.applied = false;
            }
        }
    }
    Logger::Instance().Info(std::string("In-memory anti-revoke -> ") + (enabled ? "ENABLED" : "DISABLED"));
}

void ExtractVmInnerOffsetFromByKey(const uint8_t* code, size_t len) {
    for (size_t i = 0; i + 7 <= len; ++i) {
        if (code[i] == 0x48 && code[i + 1] == 0x8B && code[i + 2] == 0x89) {
            uint32_t disp = 0;
            std::memcpy(&disp, code + i + 3, sizeof(disp));
            if (disp >= 0x80 && disp <= 0x400 && (disp % alignof(void*)) == 0) {
                g_vm_inner_offset.store(disp, std::memory_order_release);
                return;
            }
        }
    }
}

void ExtractOffsetsFromSetCurrentChat(HMODULE module, uintptr_t func_addr, size_t func_len) {
    const auto* code = reinterpret_cast<const uint8_t*>(func_addr);
    const size_t scan_len = (std::min)(func_len, size_t{0x180});

    const auto* base = reinterpret_cast<const uint8_t*>(module);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    const uintptr_t mod_begin = reinterpret_cast<uintptr_t>(base);
    const uintptr_t mod_end = mod_begin + nt->OptionalHeader.SizeOfImage;

    bool got_vm = false;
    bool got_wxid = false;
    for (size_t i = 0; i + 11 <= scan_len; ++i) {
        if (!got_vm && code[i] == 0x48 && code[i + 1] == 0x8B && code[i + 2] == 0x81) {
            uint32_t inner = 0;
            std::memcpy(&inner, code + i + 3, sizeof(inner));
            if (inner >= 0x80 && inner <= 0x400 && (inner % alignof(void*)) == 0) {
                if (code[i + 7] == 0x48 && code[i + 8] == 0x8B && code[i + 9] == 0x40) {
                    const uint8_t sel = code[i + 10];
                    if (sel >= 0x10 && (sel % alignof(void*)) == 0) {
                        g_vm_inner_offset.store(inner, std::memory_order_release);
                        g_vm_selected_item_offset.store(sel, std::memory_order_release);
                        got_vm = true;
                    }
                } else if (i + 14 <= scan_len &&
                           code[i + 7] == 0x48 && code[i + 8] == 0x8B && code[i + 9] == 0x80) {
                    uint32_t sel32 = 0;
                    std::memcpy(&sel32, code + i + 10, sizeof(sel32));
                    if (sel32 >= 0x10 && sel32 <= 0x400 && (sel32 % alignof(void*)) == 0) {
                        g_vm_inner_offset.store(inner, std::memory_order_release);
                        g_vm_selected_item_offset.store(sel32, std::memory_order_release);
                        got_vm = true;
                    }
                }
            }
        }
        if (!got_wxid && code[i] == 0x48 && code[i + 1] == 0x89 &&
            code[i + 2] == 0xF9 && code[i + 3] == 0xE8) {
            int32_t rel = 0;
            std::memcpy(&rel, code + i + 4, sizeof(rel));
            const uintptr_t callee = static_cast<uintptr_t>(
                static_cast<intptr_t>(func_addr + i + 8) + rel);
            if (callee >= mod_begin && callee + 16 < mod_end) {
                const auto* cb = reinterpret_cast<const uint8_t*>(callee);
                uint32_t wxid_off = 0;
                if (cb[0] == 0x48 && cb[1] == 0x8D && cb[2] == 0x81 && cb[7] == 0xC3) {
                    std::memcpy(&wxid_off, cb + 3, sizeof(wxid_off));
                } else if (cb[0] == 0x48 && cb[1] == 0x83 && cb[2] == 0xEC &&
                           cb[4] == 0x48 && cb[5] == 0x81 && cb[6] == 0xC1) {
                    std::memcpy(&wxid_off, cb + 7, sizeof(wxid_off));
                }
                if (wxid_off >= 0x40 && wxid_off <= 0x600 && (wxid_off % alignof(void*)) == 0) {
                    g_wxid_offset.store(wxid_off, std::memory_order_release);
                    g_display_name_offset.store(wxid_off + kDefaultDisplayNameDelta,
                                                std::memory_order_release);
                    g_display_name_calibrated.store(false, std::memory_order_release);
                    got_wxid = true;
                }
            }
        }
    }
    if (got_vm || got_wxid) {
        std::ostringstream oss;
        oss << "Auto-resolved VM/Session offsets: vm_inner=0x" << std::hex
            << g_vm_inner_offset.load(std::memory_order_acquire)
            << " selected_item=0x" << g_vm_selected_item_offset.load(std::memory_order_acquire)
            << " wxid=0x" << g_wxid_offset.load(std::memory_order_acquire)
            << " display_name=0x" << g_display_name_offset.load(std::memory_order_acquire);
        Logger::Instance().Info(oss.str());
    }
}

void ExtractSearchVisibleCountOffsets(const uint8_t* code, size_t len) {
    for (size_t i = 0; i + 4 <= len; ++i) {
        if (code[i] == 0x0F && code[i + 1] == 0xB6 && code[i + 2] == 0x59 &&
            code[i + 3] >= 4 && code[i + 3] <= 0x40) {
            g_search_expanded_off.store(code[i + 3], std::memory_order_release);
        } else if (code[i] == 0x8B && code[i + 1] == 0x4E &&
                   code[i + 2] >= 8 && code[i + 2] <= 0x48 && (code[i + 2] % 4) == 0) {
            g_search_collapse_off.store(code[i + 2], std::memory_order_release);
        } else if (code[i] == 0x22 && code[i + 1] == 0x4E &&
                   code[i + 2] >= 0x10 && code[i + 2] <= 0x80) {
            g_search_header_off.store(code[i + 2], std::memory_order_release);
        } else if (code[i] == 0x80 && code[i + 1] == 0x7E && code[i + 3] == 0x01 &&
                   code[i + 2] >= 0x10 && code[i + 2] <= 0x80) {
            g_search_more_off.store(code[i + 2], std::memory_order_release);
        }
    }
}

void ExtractSearchGetItemOffsets(const uint8_t* code, size_t len) {
    for (size_t i = 0; i + 8 <= len; ++i) {
        if (code[i] == 0x48 && code[i + 1] == 0x8B && code[i + 2] == 0x47 &&
            code[i + 4] == 0x48 && code[i + 5] == 0x8B && code[i + 6] == 0x4F &&
            code[i + 7] == code[i + 3] + 8 &&
            code[i + 3] >= 0x20 && code[i + 3] <= 0xC0 && (code[i + 3] % 8) == 0) {
            g_search_vec_off.store(code[i + 3], std::memory_order_release);
        } else if (code[i] == 0xFF && code[i + 1] == 0x50 &&
                   code[i + 2] >= 8 && code[i + 2] <= 0x80 && (code[i + 2] % 8) == 0) {
            g_search_ensure_slot.store(code[i + 2] / 8, std::memory_order_release);
        }
    }
}

std::optional<uintptr_t> ResolveTrayUnreadShowFromSetItems(HMODULE module, uintptr_t set_items_addr) {
    uintptr_t unique_show = 0;
    for (const auto& cs : PatternScanner::FindDirectCallers(module, set_items_addr)) {
        auto caller_fn = PatternScanner::FindEnclosingFunction(module, cs.call_addr);
        if (!caller_fn) continue;
        const uintptr_t scan_start = cs.call_addr + 5;
        const size_t window = (std::min)(size_t{48}, static_cast<size_t>(caller_fn->end - scan_start));
        const auto* code = reinterpret_cast<const uint8_t*>(scan_start);
        for (size_t i = 0; i + 5 <= window; ++i) {
            if (code[i] != 0xE8) continue;
            int32_t rel = 0;
            std::memcpy(&rel, code + i + 1, sizeof(rel));
            const uintptr_t dest = static_cast<uintptr_t>(
                static_cast<intptr_t>(scan_start + i + 5) + rel);
            if (dest == set_items_addr) continue;
            auto dest_fn = PatternScanner::FindEnclosingFunction(module, dest);
            if (!dest_fn || dest_fn->begin != dest) continue;
            const uintptr_t dist = (dest > set_items_addr) ? (dest - set_items_addr) : (set_items_addr - dest);
            if (dist <= 0x10000) {
                if (unique_show == 0) {
                    unique_show = dest;
                } else if (unique_show != dest) {
                    return std::nullopt;
                }
                break;
            }
        }
    }
    return unique_show != 0 ? std::optional<uintptr_t>(unique_show) : std::nullopt;
}

bool HookManager::Initialize(const std::string& patterns_json_path) {
    weixin_module_ = GetModuleHandleW(kTargetModuleName);
    if (!weixin_module_) {
        Logger::Instance().Error("Weixin.dll is not loaded in this process.");
        return false;
    }

    wchar_t mod_path[MAX_PATH]{};
    if (GetModuleFileNameW(weixin_module_, mod_path, MAX_PATH) > 0) {
        GetBinaryFileVersion(mod_path, weixin_version_);
    }

    std::ostringstream oss;
    oss << "Attached to Weixin.dll base=0x" << std::hex << reinterpret_cast<uintptr_t>(weixin_module_)
        << " version=" << weixin_version_.ToString();
    Logger::Instance().Info(oss.str());

    if (MH_Initialize() != MH_OK) {
        Logger::Instance().Error("MH_Initialize failed.");
        return false;
    }
    mh_initialized_ = true;

    const auto install_hook = [this](const std::string& name, uintptr_t address,
                                     size_t cfg_wxid_off, const char* via) {
        auto existing = hooks_.find(name);
        if (existing != hooks_.end() && existing->second.active) return true;

        ResolvedHook rh;
        rh.name = name;
        rh.address = address;
        std::ostringstream hoss;
        hoss << "Resolved hook [" << name << "] via " << via << " at 0x" << std::hex << rh.address
             << " (RVA 0x" << (rh.address - reinterpret_cast<uintptr_t>(weixin_module_)) << ")";
        Logger::Instance().Info(hoss.str());

        void* target = reinterpret_cast<void*>(rh.address);
        const auto fn_bounds = PatternScanner::FindEnclosingFunction(weixin_module_, rh.address);
        const size_t fn_len = (fn_bounds && fn_bounds->begin == rh.address) ? fn_bounds->size() : 128;

        auto install = [target]<typename Fn>(Fn detour, Fn* original) {
            return MH_CreateHook(target, reinterpret_cast<void*>(detour),
                                 reinterpret_cast<void**>(original)) == MH_OK &&
                   MH_EnableHook(target) == MH_OK;
        };

        if (name == "session_list_filter") {
            if (cfg_wxid_off != kDefaultWxidOffset) {
                g_wxid_offset.store(cfg_wxid_off, std::memory_order_release);
            }
            rh.active = install(&DetourGetSessionVector, &g_orig_get_session_vector);
        } else if (name == "session_list_by_key_filter") {
            if (cfg_wxid_off != kDefaultWxidOffset) {
                g_wxid_offset.store(cfg_wxid_off, std::memory_order_release);
            }
            ExtractVmInnerOffsetFromByKey(reinterpret_cast<const uint8_t*>(target), fn_len);
            rh.active = install(&DetourGetSessionVectorByKey, &g_orig_get_session_vector_by_key);
        } else if (name == "session_list_create_cell") {
            rh.active = install(&DetourCreateCell, &g_orig_create_cell);
        } else if (name == "virtual_list_reload") {
            g_virtual_list_reload = reinterpret_cast<VirtualListReloadFn>(target);
            rh.active = true;
        } else if (name == "chat_clear_current") {
            ExtractOffsetsFromSetCurrentChat(weixin_module_, rh.address, fn_len);
            g_set_current_chat = reinterpret_cast<SetCurrentChatFn>(target);
            rh.active = true;
        } else if (name == "anti_revoke_1" || name == "anti_revoke_2") {
            MemoryPatchSite site;
            site.address = rh.address;
            std::memcpy(site.orig, reinterpret_cast<const void*>(rh.address), 2);
            if (site.orig[0] == 0x0F && site.orig[1] == 0x84) {
                std::lock_guard<std::mutex> plk(g_patch_mutex);
                const bool dup = std::any_of(g_anti_revoke_sites.begin(), g_anti_revoke_sites.end(),
                    [&](const MemoryPatchSite& s) { return s.address == site.address; });
                if (!dup) g_anti_revoke_sites.push_back(site);
                rh.active = true;
            } else {
                Logger::Instance().Warn("Unexpected opcode at anti-revoke site: " + name);
            }
        } else if (name == "search_result_filter") {
            ExtractSearchVisibleCountOffsets(reinterpret_cast<const uint8_t*>(target), fn_len);
            rh.active = install(&DetourSearchSectionVisibleCount, &g_orig_search_visible_count);
        } else if (name == "search_result_get_item") {
            ExtractSearchGetItemOffsets(reinterpret_cast<const uint8_t*>(target), fn_len);
            rh.active = install(&DetourSearchSectionGetItemAt, &g_orig_search_get_item_at);
        } else if (name == "voip_ui_show_call") {
            rh.active = install(&DetourVoipShowCall, &g_orig_voip_show_call);
        } else if (name == "notify_sound_play") {
            rh.active = install(&DetourNotifySoundPlay, &g_orig_notify_sound_play);
        } else if (name == "notify_new_msg") {
            rh.active = install(&DetourNotifyNewMsg, &g_orig_notify_new_msg);
        } else if (name == "tray_mouse_hovered") {
            rh.active = install(&DetourTrayMouseHovered, &g_orig_tray_mouse_hovered);
        } else if (name == "tray_unread_set_items") {
            auto rows_off = tray_preview::ResolveRowsOffset(
                reinterpret_cast<const uint8_t*>(target), fn_len);
            if (rows_off) {
                g_tray_rows_offset.store(*rows_off, std::memory_order_release);
                g_tray_rows_offset_resolved.store(true, std::memory_order_release);
                std::ostringstream ross;
                ross << "Resolved UnreadMessageHoverWindow rows offset = 0x"
                     << std::hex << *rows_off;
                Logger::Instance().Info(ross.str());
                rh.active = install(&DetourTrayUnreadSetItems, &g_orig_tray_unread_set_items);
            } else {
                Logger::Instance().Warn("Could not resolve UnreadMessageHoverWindow rows offset.");
            }
        } else if (name == "tray_unread_show") {
            rh.active = install(&DetourTrayUnreadShow, &g_orig_tray_unread_show);
        } else if (name == "disk_usage_build") {
            rh.active = install(&DetourDiskUsageBuild, &g_orig_disk_usage_build);
        } else if (name == "disk_usage_add_attachment") {
            if (auto off = DiskUsageFilter::ResolveConversationIdOffset(
                    reinterpret_cast<const uint8_t*>(target), fn_len)) {
                DiskUsageFilter::SetConversationIdOffset(*off);
            }
            rh.active = install(&DetourDiskUsageAddAttachment, &g_orig_disk_usage_add_attachment);
        } else if (name == "disk_usage_add_extra") {
            if (auto off = DiskUsageFilter::ResolveConversationIdOffset(
                    reinterpret_cast<const uint8_t*>(target), fn_len)) {
                DiskUsageFilter::SetConversationIdOffset(*off);
            }
            rh.active = install(&DetourDiskUsageAddExtra, &g_orig_disk_usage_add_extra);
        } else if (name == "voip_tray_show") {
            rh.active = install(&DetourVoipTrayShow, &g_orig_voip_tray_show);
        } else if (name == "voip_ringtone_play") {
            rh.active = install(&DetourVoipRingtonePlay, &g_orig_voip_ringtone_play);
        }

        hooks_[name] = rh;
        return rh.active;
    };

    auto db = PatternDatabase::LoadFromFile(patterns_json_path);
    if (!db) {
        Logger::Instance().Warn("Could not load patterns.json from " + patterns_json_path +
                                "; falling back to structural auto-discovery.");
    } else {
        // Evaluate newest matching profile(s) first so open-ended adaptive profiles cover new versions.
        for (auto it = db->versions.rbegin(); it != db->versions.rend(); ++it) {
            const auto& prof = *it;
            const FileVersion start_v = FileVersion::Parse(prof.start_version);
            const FileVersion end_v = FileVersion::Parse(prof.end_version);
            const bool matches_ver = (prof.start_version.empty() || weixin_version_ >= start_v) &&
                                     (prof.end_version.empty() || weixin_version_ <= end_v);
            if (!matches_ver) continue;

            Logger::Instance().Info("Matched pattern profile: " + prof.version);
            for (const auto& [name, entry] : prof.hooks) {
                if (!entry.enabled) {
                    if (!hooks_.contains(name)) hooks_[name] = {name, 0, false};
                    continue;
                }
                if (auto cur = hooks_.find(name); cur != hooks_.end() && cur->second.active) {
                    continue;
                }

                std::optional<uintptr_t> resolved;
                const char* method = "pattern";
                if (!entry.pattern.empty()) {
                    auto found = entry.resolve_func_start
                        ? PatternScanner::FindUniqueFunction(weixin_module_, entry.pattern)
                        : PatternScanner::FindUnique(weixin_module_, entry.pattern);
                    if (found) {
                        resolved = static_cast<uintptr_t>(static_cast<int64_t>(*found) + entry.offset);
                        method = entry.resolve_func_start ? "body+.pdata" : "pattern";
                    }
                }
                if (!resolved && !entry.xref_string.empty()) {
                    if (!entry.xref_tag.empty()) {
                        resolved = PatternScanner::ResolveAntiRevokeByStrings(
                            weixin_module_, entry.xref_string, entry.xref_tag);
                        method = "string-xref+branch";
                    } else {
                        resolved = PatternScanner::FindUniqueFunctionByString(
                            weixin_module_, entry.xref_string);
                        method = "string-xref+.pdata";
                    }
                }

                if (resolved) {
                    install_hook(name, *resolved, entry.wxid_offset, method);
                } else if (!hooks_.contains(name)) {
                    hooks_[name] = {name, 0, false};
                }
            }
        }
    }

    const auto active = [this](const char* name) {
        auto it = hooks_.find(name);
        return it != hooks_.end() && it->second.active;
    };

    // Structural / call-graph / Qt MetaObject auto-discovery fallbacks for zero-maintenance upgrades.
    const auto try_fallback = [&](const char* name, std::optional<uintptr_t> addr, const char* via) {
        if (!active(name) && addr) {
            install_hook(name, *addr, kDefaultWxidOffset, via);
        }
    };
    try_fallback("session_list_create_cell",
                 PatternScanner::FindUniqueFunctionByString(weixin_module_, "kStickyFolder"),
                 "fallback:string(kStickyFolder)");
    try_fallback("disk_usage_build",
                 PatternScanner::FindUniqueFunctionByString(weixin_module_, "DiskUsage-GenData"),
                 "fallback:string(DiskUsage-GenData)");
    try_fallback("anti_revoke_1",
                 PatternScanner::ResolveAntiRevokeByStrings(weixin_module_, "weixin://revoke_edit_click", "revokemsg"),
                 "fallback:string-xref(revoke_edit_click)");
    try_fallback("anti_revoke_2",
                 PatternScanner::ResolveAntiRevokeByStrings(weixin_module_, "revoke_climsgid", "revokemsg"),
                 "fallback:string-xref(revoke_climsgid)");
    if (active("notify_sound_play") && !active("notify_new_msg")) {
        try_fallback("notify_new_msg",
                     PatternScanner::FindUniqueCallerFunction(weixin_module_, hooks_["notify_sound_play"].address),
                     "fallback:caller(notify_sound_play)");
    }
    try_fallback("tray_mouse_hovered",
                 PatternScanner::ResolveQtSlotFunction(weixin_module_, "mmui::MessageNotificationUIService", "TrayMouseHovered"),
                 "fallback:qt-metacall(TrayMouseHovered)");
    if (active("tray_unread_set_items") && !active("tray_unread_show")) {
        try_fallback("tray_unread_show",
                     ResolveTrayUnreadShowFromSetItems(weixin_module_, hooks_["tray_unread_set_items"].address),
                     "fallback:call-pair(tray_unread_set_items)");
    }

    for (const auto& [name, rh] : hooks_) {
        if (!rh.active) {
            Logger::Instance().Warn("Hook unavailable after all adaptive strategies: " + name);
        }
    }
    if (active("disk_usage_build") && active("disk_usage_add_attachment") && active("disk_usage_add_extra")) {
        g_disk_usage_ready.store(true, std::memory_order_release);
        Logger::Instance().Info("Enabled disk-usage conversation filtering.");
    } else {
        Logger::Instance().Warn("Disk-usage conversation filtering unavailable for this version.");
    }
    if (active("tray_unread_set_items") && active("tray_unread_show") &&
        g_tray_rows_offset_resolved.load(std::memory_order_acquire)) {
        g_tray_preview_ready.store(true, std::memory_order_release);
        Logger::Instance().Info("Enabled per-conversation tray preview filtering.");
    } else if (active("tray_mouse_hovered") || active("tray_unread_show")) {
        Logger::Instance().Warn("Tray row filtering unavailable; hidden mode will suppress the entire preview.");
    } else {
        Logger::Instance().Warn("Tray preview protection unavailable for this version.");
    }

    // Report the result of enabling each notification API independently.
    // A successful creation by itself does not mean an API is active.
    auto install_api = [this]<typename Fn>(const char* key, const wchar_t* module,
                                           const char* api, Fn detour, Fn* original) {
        void* target = nullptr;
        const bool enabled = MH_CreateHookApiEx(module, api, reinterpret_cast<void*>(detour),
            reinterpret_cast<void**>(original), &target) == MH_OK && target &&
            MH_EnableHook(target) == MH_OK;
        hooks_[key] = {key, 0, enabled};
        if (!enabled) Logger::Instance().Warn(std::string("Notification API unavailable: ") + api);
    };
    install_api("notification_flash_mute", L"user32", "FlashWindowEx",
                &DetourFlashWindowEx, &g_orig_flash_window_ex);
    install_api("notification_flash_legacy_mute", L"user32", "FlashWindow",
                &DetourFlashWindow, &g_orig_flash_window);
    install_api("notification_balloon_mute", L"shell32", "Shell_NotifyIconW",
                &DetourShellNotifyIconW, &g_orig_shell_notify_icon_w);
    install_api("notification_sound_mute", L"winmm", "PlaySoundW",
                &DetourPlaySoundW, &g_orig_play_sound_w);
    install_api("notification_sound_ansi_mute", L"winmm", "PlaySoundA",
                &DetourPlaySoundA, &g_orig_play_sound_a);
    install_api("notification_beep_mute", L"user32", "MessageBeep",
                &DetourMessageBeep, &g_orig_message_beep);

    // Apply in-memory anti-revoke if enabled in settings.json.
    if (SecretState::Instance().AntiRevokeEnabled()) {
        SetAntiRevokeEnabled(true);
    }

    return true;
}

void HookManager::Shutdown() {
    g_tray_preview_ready.store(false, std::memory_order_release);
    g_tray_rows_offset_resolved.store(false, std::memory_order_release);
    g_tray_rows_offset.store(tray_preview::kWindowRowsOffset, std::memory_order_release);
    g_disk_usage_ready.store(false, std::memory_order_release);
    DiskUsageFilter::SetConversationIdOffset(DiskUsageFilter::kDefaultConversationIdOffset);
    g_wxid_offset.store(kDefaultWxidOffset, std::memory_order_release);
    g_display_name_offset.store(kDefaultWxidOffset + kDefaultDisplayNameDelta, std::memory_order_release);
    g_display_name_calibrated.store(false, std::memory_order_release);
    g_vm_inner_offset.store(0xF8, std::memory_order_release);
    g_vm_selected_item_offset.store(0x58, std::memory_order_release);
    g_search_expanded_off.store(0x08, std::memory_order_release);
    g_search_collapse_off.store(0x0C, std::memory_order_release);
    g_search_header_off.store(0x38, std::memory_order_release);
    g_search_more_off.store(0x39, std::memory_order_release);
    g_search_vec_off.store(0x48, std::memory_order_release);
    g_search_ensure_slot.store(5, std::memory_order_release);
    g_set_current_chat = nullptr;
    SetAntiRevokeEnabled(false);
    {
        std::lock_guard<std::mutex> plk(g_patch_mutex);
        g_anti_revoke_sites.clear();
    }
    HHOOK h = g_ui_msg_hook.exchange(nullptr, std::memory_order_acq_rel);
    if (h) {
        UnhookWindowsHookEx(h);
    }
    {
        std::lock_guard<std::mutex> lock(g_list_views_mutex);
        g_session_list_views.clear();
    }
    g_ui_thread_id.store(0, std::memory_order_release);
    g_reload_pending.store(false, std::memory_order_release);
    g_snapshot_pending.store(false, std::memory_order_release);

    if (mh_initialized_) {
        MH_DisableHook(MH_ALL_HOOKS);
        MH_Uninitialize();
        mh_initialized_ = false;
    }
    g_orig_get_session_vector = nullptr;
    g_orig_get_session_vector_by_key = nullptr;
    g_orig_create_cell = nullptr;
    g_virtual_list_reload = nullptr;
    g_orig_search_visible_count = nullptr;
    g_orig_search_get_item_at = nullptr;
    g_orig_tray_mouse_hovered = nullptr;
    g_orig_tray_unread_set_items = nullptr;
    g_orig_tray_unread_show = nullptr;
    g_orig_disk_usage_build = nullptr;
    g_orig_disk_usage_add_attachment = nullptr;
    g_orig_disk_usage_add_extra = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_shadow_mutex);
        g_shadow_cache.clear();
    }
    {
        std::lock_guard<std::mutex> lock(g_snapshot_mutex);
        g_session_snapshot = {};
        g_session_refresh = {};
    }
    g_chat_master_vm.store(nullptr, std::memory_order_release);
    g_filter_calls.store(0, std::memory_order_relaxed);
    g_secret_unread_count.store(0, std::memory_order_relaxed);
    g_secret_voip_missed.store(0, std::memory_order_relaxed);
    g_has_normal_unread.store(false, std::memory_order_relaxed);
    g_tray_preview_filtered.store(0, std::memory_order_relaxed);
    g_disk_usage_filtered.store(0, std::memory_order_relaxed);
    g_search_filtered.store(0, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(g_search_cache_mutex);
        g_search_cache.clear();
    }
    hooks_.clear();
    Logger::Instance().Info("HookManager shut down cleanly.");
}

void HookManager::NotifyVisibilityChanged(bool is_hidden) {
    Logger::Instance().Info(std::string("HookManager notified visibility -> ") +
                            (is_hidden ? "HIDDEN" : "VISIBLE"));
    if (!is_hidden) {
        g_secret_voip_missed.store(0, std::memory_order_relaxed);
        g_secret_unread_count.store(0, std::memory_order_relaxed);
        std::lock_guard<std::mutex> lock(g_snapshot_mutex);
        g_session_snapshot.ResetCounts();
    }
    g_reload_pending.store(true, std::memory_order_release);
    DWORD ui_tid = g_ui_thread_id.load(std::memory_order_acquire);
    if (ui_tid != 0) {
        PostThreadMessageW(ui_tid, kMsgTriggerReload, 0, 0);
    }
    EnumWindows(InvalidateProcessWindowsProc, static_cast<LPARAM>(GetCurrentProcessId()));
}

bool HookManager::IsActiveChatSecret() const {
    void* vm = g_chat_master_vm.load(std::memory_order_acquire);
    return vm ? IsCurrentSelectedChatSecret(vm) : false;
}

}  // namespace wpx
