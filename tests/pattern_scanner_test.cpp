#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "pattern_scanner.h"

using namespace wpx;

namespace {

void Check(bool ok, const char* scenario) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", scenario);
        std::exit(1);
    }
}

void EmitLeaRip(uint8_t* dst, uint8_t rex, uint8_t modrm, uint32_t insn_rva, uint32_t target_rva) {
    dst[0] = rex;
    dst[1] = 0x8D;
    dst[2] = modrm;
    const int32_t disp = static_cast<int32_t>(target_rva) - static_cast<int32_t>(insn_rva + 7);
    std::memcpy(dst + 3, &disp, sizeof(disp));
}

void EmitCallRel32(uint8_t* dst, uint32_t insn_rva, uint32_t target_rva) {
    dst[0] = 0xE8;
    const int32_t rel = static_cast<int32_t>(target_rva) - static_cast<int32_t>(insn_rva + 5);
    std::memcpy(dst + 1, &rel, sizeof(rel));
}

}  // namespace

int main() {
    // Build a synthetic 64-bit PE image in memory:
    //   0x0000..0x0FFF: PE headers
    //   0x1000..0x1FFF: .text (executable)
    //   0x2000..0x2FFF: .rdata (readable non-exec: strings + Qt QMetaObject)
    //   0x3000..0x3FFF: .pdata (RUNTIME_FUNCTION table)
    std::vector<uint8_t> image(0x4000, 0);
    auto* base = image.data();
    const auto base_va = reinterpret_cast<uintptr_t>(base);

    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    dos->e_magic = IMAGE_DOS_SIGNATURE;
    dos->e_lfanew = 0x80;

    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    nt->Signature = IMAGE_NT_SIGNATURE;
    nt->FileHeader.Machine = IMAGE_FILE_MACHINE_AMD64;
    nt->FileHeader.NumberOfSections = 3;
    nt->FileHeader.SizeOfOptionalHeader = sizeof(IMAGE_OPTIONAL_HEADER64);
    nt->OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR64_MAGIC;
    nt->OptionalHeader.SizeOfImage = static_cast<DWORD>(image.size());
    nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION].VirtualAddress = 0x3000;
    nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION].Size = 5 * sizeof(RUNTIME_FUNCTION);

    auto* secs = IMAGE_FIRST_SECTION(nt);
    std::memcpy(secs[0].Name, ".text", 5);
    secs[0].VirtualAddress = 0x1000;
    secs[0].Misc.VirtualSize = 0x1000;
    secs[0].Characteristics = IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_READ;

    std::memcpy(secs[1].Name, ".rdata", 6);
    secs[1].VirtualAddress = 0x2000;
    secs[1].Misc.VirtualSize = 0x1000;
    secs[1].Characteristics = IMAGE_SCN_MEM_READ;

    std::memcpy(secs[2].Name, ".pdata", 6);
    secs[2].VirtualAddress = 0x3000;
    secs[2].Misc.VirtualSize = 0x1000;
    secs[2].Characteristics = IMAGE_SCN_MEM_READ;

    auto* pdata = reinterpret_cast<RUNTIME_FUNCTION*>(base + 0x3000);
    // Function 0: 0x1100..0x1160 (sound player)
    pdata[0] = {0x1100, 0x1160, 0};
    // Function 1: 0x1200..0x12A0 (unique caller of Function 0)
    pdata[1] = {0x1200, 0x12A0, 0};
    // Function 2: 0x1300..0x13C0 (string-referenced & anti-revoke site)
    pdata[2] = {0x1300, 0x13C0, 0};
    // Function 3: 0x1400..0x1450 (Qt slot target)
    pdata[3] = {0x1400, 0x1450, 0};
    // Function 4: 0x1500..0x1540 (Qt static_metacall)
    pdata[4] = {0x1500, 0x1540, 0};

    // Place a body signature inside Function 0 at +0x24 (simulating arbitrary prologue growth).
    const uint8_t body_sig[] = {0x41, 0xB0, 0x01, 0x41, 0xB9, 0xF5, 0x01, 0x00, 0x00};
    std::memcpy(base + 0x1124, body_sig, sizeof(body_sig));

    // Function 1 calls Function 0 at 0x1250.
    EmitCallRel32(base + 0x1250, 0x1250, 0x1100);

    // .rdata strings for Function 2:
    const char* marker_full = " <a href=\"weixin://revoke_edit_click\">";
    const char* revoke_tag = "revokemsg";
    std::memcpy(base + 0x2100, marker_full, std::strlen(marker_full) + 1);
    std::memcpy(base + 0x2140, revoke_tag, std::strlen(revoke_tag) + 1);

    // Function 2 references "revokemsg" at 0x1320, followed by `84 C0 0F 84 30 00 00 00`,
    // and references marker_full at 0x1370.
    EmitLeaRip(base + 0x1320, 0x4C, 0x05, 0x1320, 0x2140);
    const uint8_t test_jz[] = {0x84, 0xC0, 0x0F, 0x84, 0x30, 0x00, 0x00, 0x00};
    std::memcpy(base + 0x1338, test_jz, sizeof(test_jz));
    EmitLeaRip(base + 0x1370, 0x48, 0x15, 0x1370, 0x2100);

    // Qt QByteArrayData[2] at 0x2200 + strings at 0x2230 + QMetaObject at 0x2300:
    struct QByteArrayEntry {
        int32_t ref;
        int32_t size;
        uint64_t flags;
        int64_t offset;
    };
    const char* q_cls = "mmui::MessageNotificationUIService";
    const char* q_slot = "TrayMouseHovered";
    auto* qentries = reinterpret_cast<QByteArrayEntry*>(base + 0x2200);
    qentries[0] = {-1, static_cast<int32_t>(std::strlen(q_cls)), 0, 48};
    std::memcpy(base + 0x2200 + 48, q_cls, std::strlen(q_cls) + 1);
    const size_t slot_str_off = 48 + std::strlen(q_cls) + 1;
    qentries[1] = {-1, static_cast<int32_t>(std::strlen(q_slot)), 0,
                   static_cast<int64_t>(slot_str_off - sizeof(QByteArrayEntry))};
    std::memcpy(base + 0x2200 + slot_str_off, q_slot, std::strlen(q_slot) + 1);

    // QMetaObject::d at 0x2300: { superdata=0, stringdata=base+0x2200, data=0, static_metacall=base+0x1500 }
    const uintptr_t stringdata_va = base_va + 0x2200;
    const uintptr_t metacall_va = base_va + 0x1500;
    std::memcpy(base + 0x2308, &stringdata_va, sizeof(stringdata_va));
    std::memcpy(base + 0x2318, &metacall_va, sizeof(metacall_va));

    // static_metacall (0x1500) calls slot Function 3 (0x1400) at 0x1512.
    EmitCallRel32(base + 0x1512, 0x1512, 0x1400);

    auto mod = reinterpret_cast<HMODULE>(base);

    auto fn0 = PatternScanner::FindUniqueFunction(mod, "41 B0 01 41 B9 F5 01 00 00");
    Check(fn0 == base_va + 0x1100, "body pattern resolves to .pdata function start");

    auto fn1 = PatternScanner::FindUniqueCallerFunction(mod, base_va + 0x1100);
    Check(fn1 == base_va + 0x1200, "unique direct caller resolves to caller .pdata function start");

    auto fn2 = PatternScanner::FindUniqueFunctionByString(mod, "weixin://revoke_edit_click");
    Check(fn2 == base_va + 0x1300, "substring marker resolves enclosing function via RIP LEA");

    auto patch_site = PatternScanner::ResolveAntiRevokeByStrings(mod, "weixin://revoke_edit_click", "revokemsg");
    Check(patch_site == base_va + 0x133A, "stack-free anti-revoke string+branch resolver locates exact 0F 84");

    auto qt_slot = PatternScanner::ResolveQtSlotFunction(mod, q_cls, q_slot);
    Check(qt_slot == base_va + 0x1400, "Qt QMetaObject static_metacall slot resolver locates exact slot");
}
