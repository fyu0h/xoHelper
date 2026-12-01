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
#include <vector>

#include "logger.h"
#include "pattern_scanner.h"
#include "secret_state.h"
#include "wechat_pc_x/protocol.h"

namespace wpx {

namespace {

// Binary layout of MSVC x64 std::shared_ptr<T> (16 bytes).
struct RawSharedPtr {
    void* ptr;
    void* rep;
};
static_assert(sizeof(RawSharedPtr) == 16, "RawSharedPtr must be 16 bytes");

// Binary layout of MSVC x64 std::vector<T> (24 bytes).
struct RawSessionVector {
    RawSharedPtr* first;
    RawSharedPtr* last;
    RawSharedPtr* end_cap;
};
static_assert(sizeof(RawSessionVector) == 24, "RawSessionVector must be 24 bytes");

// Binary layout of MSVC x64 std::string (32 bytes, SSO threshold = 16).
struct MsvcStdString {
    union {
        char buf[16];
        const char* ptr;
    } bx;
    size_t size;
    size_t res;
};
static_assert(sizeof(MsvcStdString) == 32, "MsvcStdString must be 32 bytes");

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
std::vector<std::pair<std::string, std::string>> g_session_snapshot;  // (wxid, display_name)
size_t g_wxid_offset = 0x160;
constexpr size_t kDisplayNameOffset = 0x2C0;

std::mutex g_list_views_mutex;
std::vector<void*> g_session_list_views;
std::atomic<DWORD> g_ui_thread_id{0};
std::atomic<HHOOK> g_ui_msg_hook{nullptr};
std::atomic<bool> g_reload_pending{false};
constexpr UINT kMsgTriggerReload = WM_APP + 0x57;

std::atomic<uint64_t> g_filter_calls{0};
std::atomic<size_t> g_last_total_sessions{0};
std::atomic<size_t> g_last_hidden_sessions{0};
std::atomic<int32_t> g_secret_unread_count{0};

struct ShadowCacheEntry {
    RawSharedPtr* src_first = nullptr;
    RawSharedPtr* src_last = nullptr;
    uint64_t src_hash = 0;
    uint64_t state_rev = 0;
    std::vector<RawSharedPtr> storage;
    std::vector<void*> hidden_ptrs;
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

// Plain SEH helper (no C++ destructors in frame) to safely read wxid from SessionItem.
bool TryReadWxidSafe(const void* item_ptr, size_t wxid_offset, char* out_buf, size_t out_cap, size_t* out_len) {
    if (!item_ptr || !out_buf || out_cap == 0 || !out_len) {
        return false;
    }
    *out_len = 0;
    __try {
        const auto* str = reinterpret_cast<const MsvcStdString*>(
            reinterpret_cast<const uint8_t*>(item_ptr) + wxid_offset);
        size_t len = str->size;
        size_t res = str->res;
        if (len == 0 || len >= out_cap || res < len || res > 4096) {
            return false;
        }
        const char* src = (res >= 16) ? str->bx.ptr : str->bx.buf;
        if (!src) {
            return false;
        }
        std::memcpy(out_buf, src, len);
        out_buf[len] = '\0';
        *out_len = len;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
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

RawSessionVector* FilterSessionVector(RawSessionVector* src) {
    g_filter_calls.fetch_add(1, std::memory_order_relaxed);
    if (!src || !src->first || !src->last || src->last <= src->first) {
        return src;
    }

    const size_t count = static_cast<size_t>(src->last - src->first);
    if (count > 50000) {
        return src;
    }
    g_last_total_sessions.store(count, std::memory_order_relaxed);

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
                if (TryReadWxidSafe(it->ptr, g_wxid_offset, wxid_buf, sizeof(wxid_buf), &wxid_len)) {
                    wxid.assign(wxid_buf, wxid_len);
                }
                size_t disp_len = 0;
                std::string disp;
                if (TryReadWxidSafe(it->ptr, 0x140, disp_buf, sizeof(disp_buf), &disp_len)) {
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

    if (!state.IsHidden() || !state.HasSecretFriends()) {
        g_last_hidden_sessions.store(0, std::memory_order_relaxed);
        g_secret_unread_count.store(0, std::memory_order_relaxed);

        // Still capture/refresh the GUI session snapshot even when secret_friends is empty
        // or currently visible, so first-time users can immediately pick friends in the UI.
        static std::atomic<uint64_t> g_last_passthrough_snap_hash{0};
        if (g_last_passthrough_snap_hash.load(std::memory_order_relaxed) != hash) {
            std::vector<std::pair<std::string, std::string>> snapshot;
            const size_t snap_limit = (std::min)(count, size_t{2000});
            snapshot.reserve(snap_limit);
            size_t private_chat_count = 0;
            char field_buf[256]{};
            char disp_buf[256]{};
            for (const RawSharedPtr* it = src->first; it != src->last && snapshot.size() < snap_limit; ++it) {
                size_t field_len = 0;
                size_t disp_len = 0;
                if (!TryReadWxidSafe(it->ptr, g_wxid_offset, field_buf, sizeof(field_buf), &field_len)) {
                    continue;
                }
                std::string wxid_str(field_buf, field_len);
                std::string disp_str;
                if (TryReadWxidSafe(it->ptr, kDisplayNameOffset, disp_buf, sizeof(disp_buf), &disp_len)) {
                    disp_str.assign(disp_buf, disp_len);
                }
                bool is_secret = state.IsSecretFriend(wxid_str) ||
                                 (!disp_str.empty() && state.IsSecretFriend(disp_str));
                bool is_official = wxid_str.rfind("gh_", 0) == 0 ||
                                   wxid_str == "brandservicesessionholder" ||
                                   wxid_str == "newsapp" ||
                                   wxid_str == "fmessage";
                if (!is_official || is_secret) {
                    if (wxid_str.find("@chatroom") == std::string::npos && !is_official) {
                        ++private_chat_count;
                    }
                    snapshot.emplace_back(wxid_str, disp_str.empty() ? wxid_str : disp_str);
                }
            }
            if (!snapshot.empty() && private_chat_count > 0) {
                std::lock_guard<std::mutex> slk(g_snapshot_mutex);
                if (snapshot.size() >= g_session_snapshot.size() / 2 || g_session_snapshot.empty()) {
                    g_session_snapshot = std::move(snapshot);
                    g_last_passthrough_snap_hash.store(hash, std::memory_order_relaxed);
                }
            }
        }
        return src;
    }

    const uint64_t rev = state.GetRevision();

    std::lock_guard<std::mutex> lock(g_shadow_mutex);
    auto& entry_ptr = g_shadow_cache[src];
    if (!entry_ptr) {
        entry_ptr = std::make_unique<ShadowCacheEntry>();
    }
    ShadowCacheEntry& entry = *entry_ptr;

    if (entry.src_first == src->first &&
        entry.src_last == src->last &&
        entry.src_hash == hash &&
        entry.state_rev == rev) {
        // Fast O(k) refresh of secret friends' unread count (k = hidden secret friends).
        int32_t unread_sum = 0;
        for (void* p : entry.hidden_ptrs) {
            unread_sum += TryReadUnreadCountSafe(p);
        }
        g_secret_unread_count.store(unread_sum, std::memory_order_relaxed);

        // Check top 30 visible (non-secret) sessions for any normal unread messages.
        bool normal_unread = false;
        const size_t check_n = (std::min)(entry.storage.size(), size_t{30});
        for (size_t i = 0; i < check_n; ++i) {
            if (TryReadUnreadCountSafe(entry.storage[i].ptr) > 0) {
                normal_unread = true;
                break;
            }
        }
        g_has_normal_unread.store(normal_unread, std::memory_order_relaxed);
        return &entry.view;
    }

    entry.storage.clear();
    entry.storage.reserve(count);
    entry.hidden_ptrs.clear();

    size_t hidden_count = 0;
    int32_t unread_sum = 0;
    char field_buf[256]{};
    char disp_buf[256]{};
    std::vector<std::pair<std::string, std::string>> snapshot;
    const size_t snap_limit = (std::min)(count, size_t{2000});
    snapshot.reserve(snap_limit);
    size_t private_chat_count = 0;

    for (const RawSharedPtr* it = src->first; it != src->last; ++it) {
        bool is_secret = false;
        size_t field_len = 0;
        size_t disp_len = 0;
        std::string wxid_str;
        std::string disp_str;

        // 1. Check wxid (item + 0x160)
        if (TryReadWxidSafe(it->ptr, g_wxid_offset, field_buf, sizeof(field_buf), &field_len)) {
            wxid_str.assign(field_buf, field_len);
            if (state.IsSecretFriend(wxid_str)) {
                is_secret = true;
            }
        }
        // 2. Check display name / remark (item + 0x2C0)
        if (TryReadWxidSafe(it->ptr, kDisplayNameOffset, disp_buf, sizeof(disp_buf), &disp_len)) {
            disp_str.assign(disp_buf, disp_len);
            if (!is_secret && state.IsSecretFriend(disp_str)) {
                is_secret = true;
            }
        }

        if (snapshot.size() < snap_limit && !wxid_str.empty()) {
            // Exclude official accounts (gh_*) and internal holder items from the friend picker snapshot
            // unless already selected as a secret friend.
            bool is_official = wxid_str.rfind("gh_", 0) == 0 ||
                               wxid_str == "brandservicesessionholder" ||
                               wxid_str == "newsapp" ||
                               wxid_str == "fmessage";
            if (!is_official || is_secret) {
                if (wxid_str.find("@chatroom") == std::string::npos && !is_official) {
                    ++private_chat_count;
                }
                snapshot.emplace_back(wxid_str, disp_str.empty() ? wxid_str : disp_str);
            }
        }

        if (is_secret) {
            ++hidden_count;
            entry.hidden_ptrs.push_back(it->ptr);
            unread_sum += TryReadUnreadCountSafe(it->ptr);
            continue;
        }
        entry.storage.push_back(*it);
    }

    g_secret_unread_count.store(unread_sum, std::memory_order_relaxed);
    bool normal_unread = false;
    const size_t check_n = (std::min)(entry.storage.size(), size_t{30});
    for (size_t i = 0; i < check_n; ++i) {
        if (TryReadUnreadCountSafe(entry.storage[i].ptr) > 0) {
            normal_unread = true;
            break;
        }
    }
    g_has_normal_unread.store(normal_unread, std::memory_order_relaxed);

    // Only update GUI snapshot from the main session list (which has private chats),
    // never let the official-account/service-account sub-list overwrite it.
    if (!snapshot.empty() && private_chat_count > 0) {
        std::lock_guard<std::mutex> slk(g_snapshot_mutex);
        if (snapshot.size() >= g_session_snapshot.size() / 2 || g_session_snapshot.empty()) {
            g_session_snapshot = std::move(snapshot);
        }
    }

    g_last_hidden_sessions.store(hidden_count, std::memory_order_relaxed);
    entry.src_first = src->first;
    entry.src_last = src->last;
    entry.src_hash = hash;
    entry.state_rev = rev;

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

bool IsCurrentSelectedChatSecret(void* vm) {
    if (!vm) return false;
    void* inner = nullptr;
    if (!TryReadPtrSafe(vm, g_vm_inner_offset.load(std::memory_order_acquire), &inner)) return false;
    void* selected_item = nullptr;
    if (!TryReadPtrSafe(inner, 0x58, &selected_item)) return false;

    auto& state = SecretState::Instance();
    char buf[256]{};
    size_t len = 0;
    if (TryReadWxidSafe(selected_item, g_wxid_offset, buf, sizeof(buf), &len)) {
        if (state.IsSecretFriend(std::string(buf, len))) return true;
    }
    if (TryReadWxidSafe(selected_item, kDisplayNameOffset, buf, sizeof(buf), &len)) {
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

void SafeInvokeSingleReload(void* lv) {
    if (!lv || !g_virtual_list_reload) {
        return;
    }
    __try {
        // Clear VirtualListView's cached selected_index_ (+0x2C0/+0x2C4) so shifted rows
        // never leave a ghost green highlight ("selecting two items") after reload.
        auto* base = reinterpret_cast<uint8_t*>(lv);
        *reinterpret_cast<int32_t*>(base + 0x2C0) = -1;
        *reinterpret_cast<int32_t*>(base + 0x2C4) = -1;
        g_virtual_list_reload(lv, -1, 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        // Ignore if a list view was destroyed or transiently invalid.
    }
}

void SafeInvokeReloadOnUiThread() {
    SafeClearRightPaneIfSecret();
    std::vector<void*> views;
    {
        std::lock_guard<std::mutex> lock(g_list_views_mutex);
        views = g_session_list_views;
    }
    for (void* lv : views) {
        SafeInvokeSingleReload(lv);
    }
}

LRESULT CALLBACK UiGetMessageHookProc(int code, WPARAM wparam, LPARAM lparam) {
    if (code >= 0 && wparam == PM_REMOVE && lparam != 0) {
        const auto* msg = reinterpret_cast<const MSG*>(lparam);
        if (msg->message == kMsgTriggerReload || g_reload_pending.load(std::memory_order_acquire)) {
            if (g_reload_pending.exchange(false, std::memory_order_acq_rel)) {
                SafeInvokeReloadOnUiThread();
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

void __fastcall DetourTrayMouseHovered(void* notify_svc) {
    if (ShouldSuppressVisualNotification()) {
        return;  // Suppress tray-hover unread preview popup when only secret friends have unread.
    }
    if (g_orig_tray_mouse_hovered) {
        g_orig_tray_mouse_hovered(notify_svc);
    }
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

bool TryGetSearchSectionRawCountAndEnsureLoaded(void* section, int max_ensure,
                                                int& out_raw_count,
                                                RawSessionVector& out_items) {
    out_raw_count = 0;
    out_items = {nullptr, nullptr, nullptr};
    if (!section) return false;
    __try {
        using VtableCountFn = int(__fastcall*)(void*);
        using VtableEnsureFn = void(__fastcall*)(void*, int);
        auto** vtbl = *reinterpret_cast<void***>(section);
        if (!vtbl || !vtbl[0] || !vtbl[5]) return false;
        int raw_count = reinterpret_cast<VtableCountFn>(vtbl[0])(section);
        if (raw_count <= 0) {
            out_raw_count = raw_count;
            return true;
        }
        auto* vec = reinterpret_cast<RawSessionVector*>(reinterpret_cast<uint8_t*>(section) + 0x48);
        size_t loaded = (vec->first && vec->last && vec->last >= vec->first)
                            ? static_cast<size_t>(vec->last - vec->first)
                            : 0;
        int want = (raw_count < max_ensure) ? raw_count : max_ensure;
        if (loaded < static_cast<size_t>(want) && want > 0) {
            reinterpret_cast<VtableEnsureFn>(vtbl[5])(section, want - 1);
            vec = reinterpret_cast<RawSessionVector*>(reinterpret_cast<uint8_t*>(section) + 0x48);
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
    const uint8_t expanded = base[0x08];
    const uint32_t collapse_limit = *reinterpret_cast<const uint32_t*>(base + 0x0C);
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
    const uint8_t expanded = base[0x08];
    const uint32_t collapse_limit = *reinterpret_cast<const uint32_t*>(base + 0x0C);
    const uint8_t has_header = base[0x38];
    const uint8_t has_more = base[0x39];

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
    const uint8_t expanded = base[0x08];
    const uint32_t collapse_limit = *reinterpret_cast<const uint32_t*>(base + 0x0C);
    const uint8_t has_header = base[0x38];
    const uint8_t has_more = base[0x39];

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
        InvalidateRect(hwnd, nullptr, FALSE);
        PostMessageW(hwnd, WM_PAINT, 0, 0);
    }
    return TRUE;
}

}  // namespace

HookManager& HookManager::Instance() {
    static HookManager inst;
    return inst;
}

uint64_t HookManager::GetFilterCalls() const {
    return g_filter_calls.load(std::memory_order_relaxed);
}

size_t HookManager::GetLastTotalSessions() const {
    return g_last_total_sessions.load(std::memory_order_relaxed);
}

size_t HookManager::GetLastHiddenSessions() const {
    return g_last_hidden_sessions.load(std::memory_order_relaxed);
}

int32_t HookManager::GetSecretUnreadCount() const {
    return g_secret_unread_count.load(std::memory_order_relaxed) +
           g_secret_voip_missed.load(std::memory_order_relaxed);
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

std::vector<SessionSummary> HookManager::ListSessions() const {
    std::vector<SessionSummary> out;
    std::vector<std::pair<std::string, std::string>> snap;
    {
        std::lock_guard<std::mutex> slk(g_snapshot_mutex);
        snap = g_session_snapshot;
    }
    if (snap.empty()) {
        EnumWindows(InvalidateProcessWindowsProc, static_cast<LPARAM>(GetCurrentProcessId()));
    }
    auto& state = SecretState::Instance();
    std::unordered_set<std::string> seen;
    out.reserve(snap.size() + 8);
    for (const auto& [wxid, disp] : snap) {
        bool sec = state.IsSecretFriend(wxid) || state.IsSecretFriend(disp);
        out.push_back({wxid, disp, sec});
        seen.insert(wxid);
    }
    for (const auto& sec_id : state.GetSecretFriends()) {
        if (seen.find(sec_id) == seen.end()) {
            out.push_back({sec_id, sec_id, true});
            seen.insert(sec_id);
        }
    }
    return out;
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

    auto db = PatternDatabase::LoadFromFile(patterns_json_path);
    if (!db) {
        Logger::Instance().Warn("Could not load patterns.json from " + patterns_json_path);
        return true;
    }

    for (const auto& prof : db->versions) {
        FileVersion start_v = FileVersion::Parse(prof.start_version);
        FileVersion end_v = FileVersion::Parse(prof.end_version);
        bool matches_ver = (weixin_version_ >= start_v) &&
                           (prof.end_version.empty() || weixin_version_ <= end_v);
        if (!matches_ver) {
            continue;
        }
        Logger::Instance().Info("Matched pattern profile: " + prof.version);
        for (const auto& [name, entry] : prof.hooks) {
            ResolvedHook rh;
            rh.name = name;
            if (entry.enabled && !entry.pattern.empty()) {
                auto found = PatternScanner::FindUnique(weixin_module_, entry.pattern);
                if (found) {
                    rh.address = static_cast<uintptr_t>(static_cast<int64_t>(*found) + entry.offset);
                    std::ostringstream hoss;
                    hoss << "Resolved hook [" << name << "] at 0x" << std::hex << rh.address
                         << " (RVA 0x" << (rh.address - reinterpret_cast<uintptr_t>(weixin_module_)) << ")";
                    Logger::Instance().Info(hoss.str());

                    void* target = reinterpret_cast<void*>(rh.address);
                    if (name == "session_list_filter") {
                        g_wxid_offset = entry.wxid_offset;
                        if (MH_CreateHook(target, reinterpret_cast<void*>(&DetourGetSessionVector),
                                          reinterpret_cast<void**>(&g_orig_get_session_vector)) == MH_OK &&
                            MH_EnableHook(target) == MH_OK) {
                            rh.active = true;
                            Logger::Instance().Info("Enabled session_list_filter hook successfully.");
                        } else {
                            Logger::Instance().Error("Failed to create/enable session_list_filter hook.");
                        }
                    } else if (name == "session_list_by_key_filter") {
                        g_wxid_offset = entry.wxid_offset;
                        const auto* bytes = reinterpret_cast<const uint8_t*>(target);
                        if (bytes[22] == 0x48 && bytes[23] == 0x8B && bytes[24] == 0x89) {
                            uint32_t disp = 0;
                            std::memcpy(&disp, bytes + 25, sizeof(disp));
                            if (disp >= 0x80 && disp <= 0x400) {
                                g_vm_inner_offset.store(disp, std::memory_order_release);
                            }
                        }
                        if (MH_CreateHook(target, reinterpret_cast<void*>(&DetourGetSessionVectorByKey),
                                          reinterpret_cast<void**>(&g_orig_get_session_vector_by_key)) == MH_OK &&
                            MH_EnableHook(target) == MH_OK) {
                            rh.active = true;
                            Logger::Instance().Info("Enabled session_list_by_key_filter hook successfully.");
                        } else {
                            Logger::Instance().Error("Failed to create/enable session_list_by_key_filter hook.");
                        }
                    } else if (name == "session_list_create_cell") {
                        if (MH_CreateHook(target, reinterpret_cast<void*>(&DetourCreateCell),
                                          reinterpret_cast<void**>(&g_orig_create_cell)) == MH_OK &&
                            MH_EnableHook(target) == MH_OK) {
                            rh.active = true;
                            Logger::Instance().Info("Enabled session_list_create_cell hook successfully.");
                        } else {
                            Logger::Instance().Error("Failed to create/enable session_list_create_cell hook.");
                        }
                    } else if (name == "virtual_list_reload") {
                        g_virtual_list_reload = reinterpret_cast<VirtualListReloadFn>(target);
                        rh.active = true;
                        Logger::Instance().Info("Resolved virtual_list_reload function successfully.");
                    } else if (name == "chat_clear_current") {
                        g_set_current_chat = reinterpret_cast<SetCurrentChatFn>(target);
                        rh.active = true;
                        Logger::Instance().Info("Resolved chat_clear_current function successfully.");
                    } else if (name == "anti_revoke_1" || name == "anti_revoke_2") {
                        MemoryPatchSite site;
                        site.address = rh.address;
                        std::memcpy(site.orig, reinterpret_cast<const void*>(rh.address), 2);
                        if (site.orig[0] == 0x0F && site.orig[1] == 0x84) {
                            std::lock_guard<std::mutex> plk(g_patch_mutex);
                            g_anti_revoke_sites.push_back(site);
                            rh.active = true;
                            Logger::Instance().Info("Registered in-memory anti-revoke site: " + name);
                        } else {
                            Logger::Instance().Warn("Unexpected opcode at anti-revoke site: " + name);
                        }
                    } else if (name == "search_result_filter") {
                        if (MH_CreateHook(target, reinterpret_cast<void*>(&DetourSearchSectionVisibleCount),
                                          reinterpret_cast<void**>(&g_orig_search_visible_count)) == MH_OK &&
                            MH_EnableHook(target) == MH_OK) {
                            rh.active = true;
                            Logger::Instance().Info("Enabled search_result_filter hook successfully.");
                        } else {
                            Logger::Instance().Error("Failed to create/enable search_result_filter hook.");
                        }
                    } else if (name == "search_result_get_item") {
                        if (MH_CreateHook(target, reinterpret_cast<void*>(&DetourSearchSectionGetItemAt),
                                          reinterpret_cast<void**>(&g_orig_search_get_item_at)) == MH_OK &&
                            MH_EnableHook(target) == MH_OK) {
                            rh.active = true;
                            Logger::Instance().Info("Enabled search_result_get_item hook successfully.");
                        } else {
                            Logger::Instance().Error("Failed to create/enable search_result_get_item hook.");
                        }
                    } else if (name == "voip_ui_show_call") {
                        if (MH_CreateHook(target, reinterpret_cast<void*>(&DetourVoipShowCall),
                                          reinterpret_cast<void**>(&g_orig_voip_show_call)) == MH_OK &&
                            MH_EnableHook(target) == MH_OK) {
                            rh.active = true;
                            Logger::Instance().Info("Enabled voip_ui_show_call hook successfully.");
                        } else {
                            Logger::Instance().Error("Failed to create/enable voip_ui_show_call hook.");
                        }
                    } else if (name == "notify_sound_play") {
                        if (MH_CreateHook(target, reinterpret_cast<void*>(&DetourNotifySoundPlay),
                                          reinterpret_cast<void**>(&g_orig_notify_sound_play)) == MH_OK &&
                            MH_EnableHook(target) == MH_OK) {
                            rh.active = true;
                            Logger::Instance().Info("Enabled notify_sound_play hook successfully.");
                        } else {
                            Logger::Instance().Error("Failed to create/enable notify_sound_play hook.");
                        }
                    } else if (name == "notify_new_msg") {
                        if (MH_CreateHook(target, reinterpret_cast<void*>(&DetourNotifyNewMsg),
                                          reinterpret_cast<void**>(&g_orig_notify_new_msg)) == MH_OK &&
                            MH_EnableHook(target) == MH_OK) {
                            rh.active = true;
                            Logger::Instance().Info("Enabled notify_new_msg hook successfully.");
                        } else {
                            Logger::Instance().Error("Failed to create/enable notify_new_msg hook.");
                        }
                    } else if (name == "tray_mouse_hovered") {
                        if (MH_CreateHook(target, reinterpret_cast<void*>(&DetourTrayMouseHovered),
                                          reinterpret_cast<void**>(&g_orig_tray_mouse_hovered)) == MH_OK &&
                            MH_EnableHook(target) == MH_OK) {
                            rh.active = true;
                            Logger::Instance().Info("Enabled tray_mouse_hovered hook successfully.");
                        } else {
                            Logger::Instance().Error("Failed to create/enable tray_mouse_hovered hook.");
                        }
                    } else if (name == "voip_tray_show") {
                        if (MH_CreateHook(target, reinterpret_cast<void*>(&DetourVoipTrayShow),
                                          reinterpret_cast<void**>(&g_orig_voip_tray_show)) == MH_OK &&
                            MH_EnableHook(target) == MH_OK) {
                            rh.active = true;
                            Logger::Instance().Info("Enabled voip_tray_show hook successfully.");
                        } else {
                            Logger::Instance().Error("Failed to create/enable voip_tray_show hook.");
                        }
                    } else if (name == "voip_ringtone_play") {
                        if (MH_CreateHook(target, reinterpret_cast<void*>(&DetourVoipRingtonePlay),
                                          reinterpret_cast<void**>(&g_orig_voip_ringtone_play)) == MH_OK &&
                            MH_EnableHook(target) == MH_OK) {
                            rh.active = true;
                            Logger::Instance().Info("Enabled voip_ringtone_play hook successfully.");
                        } else {
                            Logger::Instance().Error("Failed to create/enable voip_ringtone_play hook.");
                        }
                    }
                } else {
                    Logger::Instance().Warn("Pattern not uniquely matched for hook: " + name);
                }
            }
            hooks_[name] = rh;
        }
        break;
    }

    // Hook user32!FlashWindowEx, user32!FlashWindow, and shell32!Shell_NotifyIconW for notification mute when hidden.
    if (MH_CreateHookApi(L"user32", "FlashWindowEx", reinterpret_cast<void*>(&DetourFlashWindowEx),
                         reinterpret_cast<void**>(&g_orig_flash_window_ex)) == MH_OK) {
        hooks_["notification_flash_mute"] = {"notification_flash_mute", 0, true};
        Logger::Instance().Info("Enabled user32!FlashWindowEx notification mute hook.");
    }
    if (MH_CreateHookApi(L"user32", "FlashWindow", reinterpret_cast<void*>(&DetourFlashWindow),
                         reinterpret_cast<void**>(&g_orig_flash_window)) == MH_OK) {
        Logger::Instance().Info("Enabled user32!FlashWindow notification mute hook.");
    }
    if (MH_CreateHookApi(L"shell32", "Shell_NotifyIconW", reinterpret_cast<void*>(&DetourShellNotifyIconW),
                         reinterpret_cast<void**>(&g_orig_shell_notify_icon_w)) == MH_OK) {
        hooks_["notification_balloon_mute"] = {"notification_balloon_mute", 0, true};
        Logger::Instance().Info("Enabled shell32!Shell_NotifyIconW balloon & tray-blink mute hook.");
    }
    if (MH_CreateHookApi(L"winmm", "PlaySoundW", reinterpret_cast<void*>(&DetourPlaySoundW),
                         reinterpret_cast<void**>(&g_orig_play_sound_w)) == MH_OK) {
        hooks_["notification_sound_mute"] = {"notification_sound_mute", 0, true};
        Logger::Instance().Info("Enabled winmm!PlaySoundW notification sound mute hook.");
    }
    if (MH_CreateHookApi(L"winmm", "PlaySoundA", reinterpret_cast<void*>(&DetourPlaySoundA),
                         reinterpret_cast<void**>(&g_orig_play_sound_a)) == MH_OK) {
        Logger::Instance().Info("Enabled winmm!PlaySoundA notification sound mute hook.");
    }
    if (MH_CreateHookApi(L"user32", "MessageBeep", reinterpret_cast<void*>(&DetourMessageBeep),
                         reinterpret_cast<void**>(&g_orig_message_beep)) == MH_OK) {
        Logger::Instance().Info("Enabled user32!MessageBeep notification sound mute hook.");
    }
    MH_EnableHook(MH_ALL_HOOKS);

    // Apply in-memory anti-revoke if enabled in settings.json.
    if (SecretState::Instance().AntiRevokeEnabled()) {
        SetAntiRevokeEnabled(true);
    }

    return true;
}

void HookManager::Shutdown() {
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
    {
        std::lock_guard<std::mutex> lock(g_shadow_mutex);
        g_shadow_cache.clear();
    }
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
