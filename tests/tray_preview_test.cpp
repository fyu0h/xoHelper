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
}
