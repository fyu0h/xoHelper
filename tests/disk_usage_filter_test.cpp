#include <cstdio>
#include <cstdlib>
#include <thread>

#include "disk_usage_filter.h"

using namespace wpx;

namespace {

struct Row {
    uint8_t padding[0x50]{};
    MsvcStdString id{};
    bool selected = false;
};
static_assert(offsetof(Row, id) == 0x50 && offsetof(Row, selected) == 0x70);

struct ShiftedRow {
    uint8_t padding[0x68]{};
    MsvcStdString id{};
};
static_assert(offsetof(ShiftedRow, id) == 0x68);

void Check(bool ok, const char* scenario) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", scenario);
        std::exit(1);
    }
}

}  // namespace

int main() {
    Row secret, normal;
    auto& id = secret.id;
    id.bx.ptr = "wxid_private_01234567";
    id.size = std::strlen(id.bx.ptr);
    id.res = 31;
    std::memcpy(normal.id.bx.buf, "wxid_private", 12);
    normal.id.size = 12;
    normal.id.res = 15;
    normal.selected = true;
    Check(!DiskUsageFilter::ShouldSkip(&secret), "outside statistics build");
    {
        const DiskUsageFilter filter({id.bx.ptr});
        Check(DiskUsageFilter::ShouldSkip(&secret), "matching conversation");
        Check(!DiskUsageFilter::ShouldSkip(&normal), "shared prefix is not a match");
        Check(!DiskUsageFilter::ShouldSkip(nullptr), "missing row");
        {
            const DiskUsageFilter nested({});
            Check(!DiskUsageFilter::ShouldSkip(&secret), "nested unrestricted build");
        }
        std::thread other([&] {
            Check(!DiskUsageFilter::ShouldSkip(&secret), "independent worker");
        });
        other.join();
        Check(DiskUsageFilter::ShouldSkip(&secret), "outer filter restored");
    }
    Check(!DiskUsageFilter::ShouldSkip(&secret), "filter removed");
    Check(normal.selected && !secret.selected, "checkbox state unchanged");

    // Dynamic conversation_id offset extraction: `add [rcx + 0x60], r9` -> id at 0x68.
    const uint8_t add_extra_code[] = {0x8B, 0x41, 0x58, 0x4C, 0x01, 0x49, 0x60, 0x48, 0x83, 0xC7, 0x90};
    auto resolved_off = DiskUsageFilter::ResolveConversationIdOffset(add_extra_code, sizeof(add_extra_code));
    Check(resolved_off == size_t{0x68}, "resolve shifted disk-usage conversation_id offset");
    DiskUsageFilter::SetConversationIdOffset(*resolved_off);
    ShiftedRow shifted_secret{};
    shifted_secret.id.bx.ptr = id.bx.ptr;
    shifted_secret.id.size = id.size;
    shifted_secret.id.res = id.res;
    {
        const DiskUsageFilter filter({id.bx.ptr});
        Check(DiskUsageFilter::ShouldSkip(&shifted_secret), "shifted conversation_id offset matched");
    }
    DiskUsageFilter::SetConversationIdOffset(DiskUsageFilter::kDefaultConversationIdOffset);
}
