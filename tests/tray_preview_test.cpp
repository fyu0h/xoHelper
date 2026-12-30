#include <array>
#include <cstdio>
#include <cstdlib>
#include <string_view>

#include "tray_preview.h"

using namespace wpx;

namespace {

struct Window {
    uint8_t padding[0x230]{};
    RawSessionVector rows{};
};
static_assert(offsetof(Window, rows) == tray_preview::kWindowRowsOffset);

struct Window422 {
    uint8_t padding[0x218]{};
    RawSessionVector rows{};
};
static_assert(offsetof(Window422, rows) == 0x218);

MsvcStdString MakeId(std::string_view id) {
    MsvcStdString result{};
    result.size = id.size();
    if (id.size() < sizeof(result.bx.buf)) {
        result.res = 15;
        id.copy(result.bx.buf, id.size());
    } else {
        result.res = id.size();
        result.bx.ptr = id.data();
    }
    return result;
}

void Check(bool ok, const char* scenario) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", scenario);
        std::exit(1);
    }
}

}  // namespace

int main() {
    auto secret = MakeId("wxid_hidden_123456789");
    auto normal = MakeId("wxid_hidden");
    auto group = MakeId("1234567890@chatroom");
    auto secret_group = MakeId("4567@chatroom");
    MsvcStdString malformed{};
    const std::unordered_set<std::string> hidden{"wxid_hidden_123456789", "4567@chatroom"};
    RawSharedPtr rows[] = {{&secret, &secret}, {&secret_group, &secret_group},
                           {&group, &group}, {&normal, &normal}, {nullptr, nullptr}, {&malformed, nullptr}};
    Window window;
    window.rows = {rows, rows + 2, rows + 6};
    Check(tray_preview::FilterRows(&window.rows, hidden).empty(), "secret-only private and group");
    Check(!tray_preview::CanShow(&window, hidden), "unfiltered stale card");
    window.rows = {};
    Check(!tray_preview::CanShow(&window, hidden), "no empty card");

    window.rows = {rows, rows + 6, rows + 6};
    auto filtered = tray_preview::FilterRows(&window.rows, hidden);
    Check(filtered.size() == 2, "mixed unread, unknown rows withheld");
    Check(filtered[0].ptr == &group && filtered[0].rep == &group &&
          filtered[1].ptr == &normal && filtered[1].rep == &normal, "order, reference pairs and exact ID");
    Check(rows[0].ptr == &secret && rows[1].ptr == &secret_group && window.rows.last == rows + 6,
          "original queue unchanged");
    window.rows = {filtered.data(), filtered.data() + 2, filtered.data() + 2};
    Check(tray_preview::CanShow(&window, hidden), "ordinary conversations visible");
    Check(!tray_preview::CanShow(&window, {"1234567890@chatroom"}), "list changed before timer fired");
    window.rows = {rows, rows + 4, rows + 6};
    Check(tray_preview::CanShow(&window, {}), "unrestricted list");
    window.rows = {rows, rows + 4, rows + 3};
    Check(!tray_preview::CanShow(&window, {}) &&
          tray_preview::FilterRows(&window.rows, hidden).empty(), "invalid vector bounds");
    Check(!tray_preview::CanShow(nullptr, hidden) &&
          tray_preview::FilterRows(nullptr, hidden).empty(), "missing window or list");

    std::array<uint8_t, 88> code{};
    code[tray_preview::kSetItemsLeaOffset] = 0x48;
    code[tray_preview::kSetItemsLeaOffset + 1] = 0x8D;
    code[tray_preview::kSetItemsLeaOffset + 2] = 0x8E;
    code[tray_preview::kSetItemsLeaOffset + 3] = 0x30;
    code[tray_preview::kSetItemsLeaOffset + 4] = 0x02;
    Check(tray_preview::ResolveRowsOffset(code.data()) == size_t{0x230}, "resolve 4.2.1.11 rows offset");
    code[tray_preview::kSetItemsLeaOffset + 3] = 0x18;
    auto off422 = tray_preview::ResolveRowsOffset(code.data());
    Check(off422 == size_t{0x218}, "resolve 4.2.2.16 rows offset");

    Window422 window422;
    window422.rows = {filtered.data(), filtered.data() + 2, filtered.data() + 2};
    Check(tray_preview::CanShow(&window422, hidden, *off422), "4.2.2.16 dynamic rows offset visible");
    window422.rows = {rows, rows + 2, rows + 6};
    Check(!tray_preview::CanShow(&window422, hidden, *off422), "4.2.2.16 dynamic rows offset blocks secret");

    code[tray_preview::kSetItemsLeaOffset + 3] = 0x1C;
    Check(!tray_preview::ResolveRowsOffset(code.data()).has_value(), "reject unaligned rows offset");
    code[tray_preview::kSetItemsLeaOffset] = 0x90;
    Check(!tray_preview::ResolveRowsOffset(code.data()).has_value() &&
          !tray_preview::ResolveRowsOffset(nullptr).has_value(), "reject missing lea instruction");

    // Prologue-shifted body scan: `lea rcx, [rsi + 0x240]; cmp rcx, rdx` at arbitrary offset 112.
    std::array<uint8_t, 192> shifted{};
    const uint8_t lea_cmp[] = {0x48, 0x8D, 0x8E, 0x40, 0x02, 0x00, 0x00, 0x48, 0x39, 0xD1};
    std::memcpy(shifted.data() + 112, lea_cmp, sizeof(lea_cmp));
    Check(tray_preview::ResolveRowsOffset(shifted.data(), shifted.size()) == size_t{0x240},
          "resolve prologue-shifted lea+cmp rows offset");

    // Secondary vector begin/end pair scan: `mov rbx, [rsi + 0x250]; mov rdi, [rsi + 0x258]`
    std::array<uint8_t, 192> vec_pair{};
    const uint8_t mov_pair[] = {0x48, 0x8B, 0x9E, 0x50, 0x02, 0x00, 0x00,
                                0x48, 0x8B, 0xBE, 0x58, 0x02, 0x00, 0x00};
    std::memcpy(vec_pair.data() + 96, mov_pair, sizeof(mov_pair));
    Check(tray_preview::ResolveRowsOffset(vec_pair.data(), vec_pair.size()) == size_t{0x250},
          "resolve vector begin/end pair rows offset");
}
