#pragma once

#include <Windows.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace wpx {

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

// Plain SEH helper (no C++ destructors in frame) to safely read wxid from a client string field.
inline bool TryReadWxidSafe(const void* item_ptr, size_t wxid_offset, char* out_buf, size_t out_cap, size_t* out_len) {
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

}  // namespace wpx
