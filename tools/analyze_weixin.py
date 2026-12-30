import json
import os
import struct
import sys


class PEFile:
    def __init__(self, path: str):
        with open(path, "rb") as f:
            self.data = f.read()
        e_lfanew = struct.unpack_from("<I", self.data, 0x3C)[0]
        assert self.data[e_lfanew : e_lfanew + 4] == b"PE\x00\x00"
        num_sections = struct.unpack_from("<H", self.data, e_lfanew + 6)[0]
        opt_size = struct.unpack_from("<H", self.data, e_lfanew + 20)[0]
        self.image_base = struct.unpack_from("<Q", self.data, e_lfanew + 24 + 24)[0]
        sec_off = e_lfanew + 24 + opt_size
        self.sections = []
        for i in range(num_sections):
            off = sec_off + i * 40
            name = self.data[off : off + 8].rstrip(b"\x00").decode("ascii", "ignore")
            vsize, vaddr, rsize, rptr, _, _, _, _, chars = struct.unpack_from(
                "<IIIIIIHHI", self.data, off + 8
            )
            self.sections.append(
                {
                    "name": name,
                    "vsize": vsize,
                    "vaddr": vaddr,
                    "rsize": rsize,
                    "rptr": rptr,
                    "chars": chars,
                }
            )

    def file_off_to_rva(self, foff: int):
        for s in self.sections:
            if s["rptr"] <= foff < s["rptr"] + s["rsize"]:
                return s["vaddr"] + (foff - s["rptr"])
        return None

    def rva_to_file_off(self, rva: int):
        for s in self.sections:
            if s["vaddr"] <= rva < s["vaddr"] + max(s["vsize"], s["rsize"]):
                off = rva - s["vaddr"]
                if off < s["rsize"]:
                    return s["rptr"] + off
        return None

    def get_section(self, name: str):
        for s in self.sections:
            if s["name"] == name:
                return s
        return None

    def find_pdata_func(self, rva: int):
        pdata = self.get_section(".pdata")
        start = pdata["rptr"]
        count = pdata["rsize"] // 12
        lo, hi = 0, count - 1
        while lo <= hi:
            mid = (lo + hi) // 2
            b, e, _ = struct.unpack_from("<III", self.data, start + mid * 12)
            if rva < b:
                hi = mid - 1
            elif rva >= e:
                lo = mid + 1
            else:
                return b, e
        return None

    def find_rip_xrefs(self, target_rva: int, text_sec: dict):
        xrefs = []
        start = text_sec["rptr"]
        end = start + text_sec["rsize"]
        base_vaddr = text_sec["vaddr"]
        data = self.data

        for prefix in (b"\x48\x8d", b"\x4c\x8d"):
            pos = start
            while True:
                idx = data.find(prefix, pos, end - 7)
                if idx == -1:
                    break
                modrm = data[idx + 2]
                if (modrm & 0xC7) == 0x05:
                    disp = struct.unpack_from("<i", data, idx + 3)[0]
                    next_rva = base_vaddr + (idx - start) + 7
                    if next_rva + disp == target_rva:
                        xrefs.append(base_vaddr + (idx - start))
                pos = idx + 1
        return xrefs

    def read_bytes_at_rva(self, rva: int, length: int) -> bytes:
        foff = self.rva_to_file_off(rva)
        if foff is None:
            return b""
        return self.data[foff : foff + length]

    def scan_pattern(self, ida_pattern: str):
        toks = ida_pattern.split()
        pb = [0 if t in ("?", "??") else int(t, 16) for t in toks]
        pm = [t not in ("?", "??") for t in toks]
        # Find longest contiguous exact byte run as anchor
        best_start, best_len = 0, 0
        cur_start, cur_len = 0, 0
        for i, exact in enumerate(pm):
            if exact:
                if cur_len == 0:
                    cur_start = i
                cur_len += 1
                if cur_len > best_len:
                    best_start, best_len = cur_start, cur_len
            else:
                cur_len = 0
        anchor = bytes(pb[best_start : best_start + best_len])
        text = self.get_section(".text")
        sec = self.data[text["rptr"] : text["rptr"] + text["rsize"]]
        hits = []
        pos = 0
        while True:
            idx = sec.find(anchor, pos)
            if idx == -1:
                break
            base_idx = idx - best_start
            if base_idx >= 0 and base_idx + len(pb) <= len(sec):
                if all((not pm[j]) or sec[base_idx + j] == pb[j] for j in range(len(pb))):
                    hits.append(text["vaddr"] + base_idx)
            pos = idx + 1
        return hits


def _parse_ver(v: str) -> tuple[int, ...]:
    return tuple(int(x) for x in v.split(".") if x.isdigit())


def _find_latest_weixin_dll() -> str:
    base = r"C:\Program Files\Tencent\Weixin"
    if os.path.isdir(base):
        candidates = []
        for name in os.listdir(base):
            dll = os.path.join(base, name, "Weixin.dll")
            if os.path.isfile(dll) and name[0].isdigit():
                candidates.append((_parse_ver(name), dll))
        if candidates:
            candidates.sort(reverse=True)
            return candidates[0][1]
    return r"C:\Program Files\Tencent\Weixin\4.2.0.13\Weixin.dll"


def _find_cstr_rvas(pe: PEFile, marker: bytes, exact: bool = False) -> list[int]:
    rvas = []
    pos = 0
    while True:
        idx = pe.data.find(marker, pos)
        if idx == -1:
            break
        if exact:
            at_head = idx == 0 or not (32 <= pe.data[idx - 1] < 127)
            at_tail = idx + len(marker) < len(pe.data) and pe.data[idx + len(marker)] == 0
            if at_head and at_tail:
                rva = pe.file_off_to_rva(idx)
                if rva and rva not in rvas:
                    rvas.append(rva)
        else:
            s = idx
            while s > 0 and 32 <= pe.data[s - 1] < 127:
                s -= 1
            rva = pe.file_off_to_rva(s)
            if rva and rva not in rvas:
                rvas.append(rva)
        pos = idx + 1
    return rvas


def _resolve_xref_entry(pe: PEFile, xref_str: str, xref_tag: str) -> list[int]:
    text = pe.get_section(".text")
    marker_funcs = set()
    for srva in _find_cstr_rvas(pe, xref_str.encode("utf-8"), exact=False):
        for xr in pe.find_rip_xrefs(srva, text):
            fn = pe.find_pdata_func(xr)
            if fn:
                marker_funcs.add(fn)
    if not xref_tag:
        return sorted(f[0] for f in marker_funcs)
    sites = set()
    for trva in _find_cstr_rvas(pe, xref_tag.encode("utf-8"), exact=True):
        for xr in pe.find_rip_xrefs(trva, text):
            fn = pe.find_pdata_func(xr)
            if fn in marker_funcs:
                win = pe.read_bytes_at_rva(xr, min(96, fn[1] - xr))
                j = win.find(b"\x84\xC0\x0F\x84")
                if j != -1:
                    sites.add(xr + j + 2)
    return sorted(sites)


def check_patterns(dll_path: str, patterns_json: str) -> int:
    pe = PEFile(dll_path)
    with open(patterns_json, "r", encoding="utf-8") as f:
        db = json.load(f)
    versions = db["apps"]["Weixin"]["versions"]
    dll_ver_dir = os.path.basename(os.path.dirname(dll_path))
    dll_ver = _parse_ver(dll_ver_dir) if dll_ver_dir and dll_ver_dir[0].isdigit() else None
    all_ok = True
    matched_any_profile = False
    print(f"Auditing {patterns_json} against {dll_path}\n")
    for prof in versions:
        sv = _parse_ver(prof["start_version"]) if prof.get("start_version") else None
        ev = _parse_ver(prof["end_version"]) if prof.get("end_version") else None
        end_disp = prof["end_version"] or "*"
        if dll_ver is not None and ((sv and dll_ver < sv) or (ev and dll_ver > ev)):
            print(f"=== Profile {prof['version']} ({prof['start_version']} .. {end_disp}) [SKIP: version mismatch] ===")
            continue
        matched_any_profile = True
        print(f"=== Profile {prof['version']} ({prof['start_version']} .. {end_disp}) ===")
        for name, entry in prof["hooks"].items():
            if not entry.get("enabled"):
                print(f"  [SKIP] {name}")
                continue
            offset = entry.get("offset", 0)
            pat = entry.get("pattern", "")
            use_pdata = entry.get("resolve_func_start", False)
            xref_str = entry.get("xref_string", "")
            xref_tag = entry.get("xref_tag", "")
            resolved = []
            via = "pattern"
            if pat:
                raw_hits = pe.scan_pattern(pat)
                if use_pdata:
                    via = "body+.pdata"
                    funcs = {pe.find_pdata_func(h)[0] for h in raw_hits if pe.find_pdata_func(h)}
                    resolved = sorted(f + offset for f in funcs)
                else:
                    resolved = [h + offset for h in raw_hits]
            if len(resolved) != 1 and xref_str:
                via = "string-xref+branch" if xref_tag else "string-xref+.pdata"
                resolved = _resolve_xref_entry(pe, xref_str, xref_tag)
            if len(resolved) == 1:
                print(f"  [PASS] {name:28s} -> RVA 0x{resolved[0]:X} ({via})")
            else:
                all_ok = False
                print(f"  [FAIL] {name:28s} -> {len(resolved)} matches ({via}): {[hex(h) for h in resolved[:5]]}")
    return 0 if (all_ok and matched_any_profile) else 1


def main():
    dll_path = _find_latest_weixin_dll()
    if len(sys.argv) >= 2 and sys.argv[1] == "--check-patterns":
        pat_path = sys.argv[2] if len(sys.argv) >= 3 else r"e:\CODE\WeChat_PC_x\config\patterns.json"
        if len(sys.argv) >= 4:
            dll_path = sys.argv[3]
        sys.exit(check_patterns(dll_path, pat_path))

    pe = PEFile(dll_path)
    text_sec = pe.get_section(".text")
    targets = [arg.encode("utf-8") for arg in sys.argv[1:]] if len(sys.argv) > 1 else [
        b"BuildMessageSessionList return session size:",
        b"GetMessageSessionList ret size:",
        b"mmui::ChatMasterViewModel",
    ]
    for t in targets:
        pos = 0
        print(f"=== {t.decode('utf-8', 'ignore')} ===")
        while True:
            idx = pe.data.find(t, pos)
            if idx == -1:
                break
            s = idx
            while s > 0 and pe.data[s - 1] != 0:
                s -= 1
            e = pe.data.find(b"\x00", idx)
            rva = pe.file_off_to_rva(s)
            xrefs = pe.find_rip_xrefs(rva, text_sec) if rva else []
            print(f"  str=\"{pe.data[s:e].decode('ascii', 'ignore')[:90]}\" RVA=0x{rva:X} xrefs={len(xrefs)}")
            for xr in xrefs[:5]:
                fn = pe.find_pdata_func(xr)
                if fn:
                    print(f"    xref=0x{xr:X} func=0x{fn[0]:X}..0x{fn[1]:X} (size={fn[1]-fn[0]})")
            pos = idx + 1


if __name__ == "__main__":
    main()
