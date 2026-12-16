import argparse
import ctypes
import ctypes.wintypes as wt
import datetime
import hashlib
import os
import struct
import sys

DEBUGGERS = r"C:\Program Files (x86)\Windows Kits\10\Debuggers\x64"
CACHE = os.path.join(os.environ.get("LOCALAPPDATA", "."), "Chromaless", "symbols")
DEFAULT_INI = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "config", "dwm_offsets.ini"))
SERVER = "https://msdl.microsoft.com/download/symbols"

SYMOPT_UNDNAME = 0x2
SYMOPT_DEFERRED_LOADS = 0x4
SYMOPT_FAIL_CRITICAL_ERRORS = 0x200
SYMOPT_EXACT_SYMBOLS = 0x400
SYM_TYPE_PDB = 3
IMAGE_FILE_MACHINE_AMD64 = 0x8664
IMAGE_SCN_MEM_EXECUTE = 0x20000000
IMAGE_REL_BASED_DIR64 = 10
PROLOGUE_LEN = 16

class SYMBOL_INFOW(ctypes.Structure):
    _fields_ = [
        ("SizeOfStruct", wt.ULONG), ("TypeIndex", wt.ULONG), ("Reserved", ctypes.c_uint64 * 2),
        ("Index", wt.ULONG), ("Size", wt.ULONG), ("ModBase", ctypes.c_uint64), ("Flags", wt.ULONG),
        ("Value", ctypes.c_uint64), ("Address", ctypes.c_uint64), ("Register", wt.ULONG), ("Scope", wt.ULONG),
        ("Tag", wt.ULONG), ("NameLen", wt.ULONG), ("MaxNameLen", wt.ULONG), ("Name", wt.WCHAR * 1),
    ]

class GUID(ctypes.Structure):
    _fields_ = [("Data1", wt.DWORD), ("Data2", wt.WORD), ("Data3", wt.WORD), ("Data4", ctypes.c_ubyte * 8)]

    def __str__(self):
        return "%08X%04X%04X%s" % (self.Data1, self.Data2, self.Data3, bytes(self.Data4).hex().upper())

class IMAGEHLP_MODULEW64(ctypes.Structure):
    _fields_ = [
        ("SizeOfStruct", wt.DWORD), ("BaseOfImage", ctypes.c_uint64), ("ImageSize", wt.DWORD),
        ("TimeDateStamp", wt.DWORD), ("CheckSum", wt.DWORD), ("NumSyms", wt.DWORD), ("SymType", wt.DWORD),
        ("ModuleName", wt.WCHAR * 32), ("ImageName", wt.WCHAR * 256), ("LoadedImageName", wt.WCHAR * 256),
        ("LoadedPdbName", wt.WCHAR * 256), ("CVSig", wt.DWORD), ("CVData", wt.WCHAR * (260 * 3)),
        ("PdbSig", wt.DWORD), ("PdbSig70", GUID), ("PdbAge", wt.DWORD), ("PdbUnmatched", wt.BOOL),
        ("DbgUnmatched", wt.BOOL), ("LineNumbers", wt.BOOL), ("GlobalSymbols", wt.BOOL), ("TypeInfo", wt.BOOL),
        ("SourceIndexed", wt.BOOL), ("Publics", wt.BOOL), ("MachineType", wt.DWORD), ("Reserved", wt.DWORD),
    ]

ENUMPROC = ctypes.WINFUNCTYPE(wt.BOOL, ctypes.POINTER(SYMBOL_INFOW), wt.ULONG, ctypes.c_void_p)

def system32(dll_name):
    return os.path.join(os.environ["SystemRoot"], "System32", dll_name)

def load_dbghelp():
    path = os.path.join(DEBUGGERS, "dbghelp.dll")
    if not os.path.exists(path):
        sys.exit("dbghelp.dll not found in %s (install Debugging Tools for Windows)" % DEBUGGERS)
    os.add_dll_directory(DEBUGGERS)
    return ctypes.WinDLL(path, use_last_error=True)

def load_symbols(dll_path, mask, undecorate=True):
    dbg = load_dbghelp()
    dbg.SymSetOptions((SYMOPT_UNDNAME if undecorate else 0) | SYMOPT_DEFERRED_LOADS | SYMOPT_FAIL_CRITICAL_ERRORS |
                      SYMOPT_EXACT_SYMBOLS)
    proc = wt.HANDLE(0x1234)
    os.makedirs(CACHE, exist_ok=True)
    search = "srv*%s*%s" % (CACHE, SERVER)
    if not dbg.SymInitializeW(proc, ctypes.c_wchar_p(search), False):
        sys.exit("SymInitialize failed %d" % ctypes.get_last_error())
    dbg.SymLoadModuleExW.restype = ctypes.c_uint64
    dbg.SymLoadModuleExW.argtypes = [wt.HANDLE, wt.HANDLE, wt.LPCWSTR, wt.LPCWSTR, ctypes.c_uint64, wt.DWORD,
                                     ctypes.c_void_p, wt.DWORD]
    base = dbg.SymLoadModuleExW(proc, None, dll_path, None, 0x10000000, 0, None, 0)
    if not base:
        sys.exit("SymLoadModuleEx failed for %s" % dll_path)
    out = []

    def cb(info, size, ctx):
        s = info.contents
        name = ctypes.wstring_at(ctypes.addressof(s) + SYMBOL_INFOW.Name.offset, s.NameLen)
        out.append((s.Address - base, s.Size, name.rstrip("\0 ")))
        return True

    dbg.SymEnumSymbolsW.argtypes = [wt.HANDLE, ctypes.c_uint64, wt.LPCWSTR, ENUMPROC, ctypes.c_void_p]
    if not dbg.SymEnumSymbolsW(proc, base, mask, ENUMPROC(cb), None):
        sys.exit("SymEnumSymbols failed (were symbols downloaded? cache: %s)" % CACHE)
    mod = IMAGEHLP_MODULEW64()
    mod.SizeOfStruct = ctypes.sizeof(mod)
    dbg.SymGetModuleInfoW64.argtypes = [wt.HANDLE, ctypes.c_uint64, ctypes.POINTER(IMAGEHLP_MODULEW64)]
    if not dbg.SymGetModuleInfoW64(proc, base, ctypes.byref(mod)):
        sys.exit("SymGetModuleInfoW64 failed %d" % ctypes.get_last_error())
    dbg.SymCleanup(proc)
    return sorted(out), mod

def symbols(dll_name, mask):
    return load_symbols(system32(dll_name), mask)[0]

class PEImage:

    def __init__(self, path):
        self.path = path
        self.data = data = open(path, "rb").read()
        if data[:2] != b"MZ":
            raise ValueError("not a PE file: " + path)
        pe = struct.unpack_from("<I", data, 0x3c)[0]
        if data[pe:pe + 4] != b"PE\0\0":
            raise ValueError("no PE signature: " + path)
        self.machine, nsec = struct.unpack_from("<HH", data, pe + 4)
        self.timestamp = struct.unpack_from("<I", data, pe + 8)[0]
        opt_size = struct.unpack_from("<H", data, pe + 20)[0]
        opt = pe + 24
        self.magic = struct.unpack_from("<H", data, opt)[0]
        if self.magic != 0x20b:
            raise ValueError("not PE32+ (magic 0x%x): %s" % (self.magic, path))
        self.base = struct.unpack_from("<Q", data, opt + 24)[0]
        self.size_of_image = struct.unpack_from("<I", data, opt + 56)[0]
        self.checksum = struct.unpack_from("<I", data, opt + 64)[0]
        ndirs = struct.unpack_from("<I", data, opt + 108)[0]
        self.dirs = [struct.unpack_from("<II", data, opt + 112 + 8 * i) for i in range(ndirs)]
        self.secs = []
        o = opt + opt_size
        for _ in range(nsec):
            vs, va, rs, ra = struct.unpack_from("<IIII", data, o + 8)
            ch = struct.unpack_from("<I", data, o + 36)[0]
            self.secs.append((va, vs, ra, rs, ch))
            o += 40

    def section(self, rva):
        for sec in self.secs:
            if sec[0] <= rva < sec[0] + sec[1]:
                return sec
        raise ValueError("RVA 0x%x not in any section" % rva)

    def read(self, rva, n):
        va, vs, ra, rs, ch = self.section(rva)
        if rva - va + n > min(vs, rs):
            raise ValueError("RVA 0x%x+%d runs past the section's file data" % (rva, n))
        return self.data[ra + rva - va: ra + rva - va + n]

    def ptr_rva(self, rva):
        return struct.unpack("<Q", self.read(rva, 8))[0] - self.base

    def is_code(self, rva):
        return bool(self.section(rva)[4] & IMAGE_SCN_MEM_EXECUTE)

    def codeview(self):
        if len(self.dirs) <= 6 or not self.dirs[6][0]:
            return None
        rva, size = self.dirs[6]
        for i in range(size // 28):
            typ, raw_size, _, raw_ptr = struct.unpack_from("<IIII", self.read(rva + 28 * i, 28), 12)
            if typ == 2 and self.data[raw_ptr:raw_ptr + 4] == b"RSDS":
                g = GUID.from_buffer_copy(self.data[raw_ptr + 4:raw_ptr + 20])
                return str(g), struct.unpack_from("<I", self.data, raw_ptr + 20)[0]
        return None

    def relocations(self):
        if len(self.dirs) <= 5 or not self.dirs[5][0]:
            return []
        rva, size = self.dirs[5]
        blob, out, o = self.read(rva, size), [], 0
        while o + 8 <= size:
            page, block = struct.unpack_from("<II", blob, o)
            if block < 8:
                break
            for (e,) in struct.iter_unpack("<H", blob[o + 8:o + block]):
                if e >> 12 == IMAGE_REL_BASED_DIR64:
                    out.append(page + (e & 0xfff))
            o += block
        return out

def unique_rva(name, entries):
    rvas = sorted({e[0] for e in entries})
    if len(rvas) != 1:
        raise LookupError("%s: %d distinct addresses %s (need exactly 1)"
                          % (name, len(rvas), ", ".join("0x%x" % r for r in rvas) or "-"))
    return rvas[0]

def relocs_in(relocs, start, length):
    return [r for r in relocs if r < start + length and r + 8 > start]

def file_version(path):
    ver = ctypes.WinDLL("version.dll")
    n = ver.GetFileVersionInfoSizeW(path, None)
    if not n:
        return None
    buf = ctypes.create_string_buffer(n)
    if not ver.GetFileVersionInfoW(path, 0, n, buf):
        return None
    p, ln = ctypes.c_void_p(), wt.UINT()
    if not ver.VerQueryValueW(buf, "\\", ctypes.byref(p), ctypes.byref(ln)) or ln.value < 52:
        return None
    ms, ls = struct.unpack_from("<II", ctypes.string_at(p.value, 52), 8)
    return "%d.%d.%d.%d" % (ms >> 16, ms & 0xffff, ls >> 16, ls & 0xffff)

def loaded_module_warnings(dll_path):
    import winreg
    warn = []
    k32 = ctypes.WinDLL("kernel32")
    k32.GetTickCount64.restype = ctypes.c_uint64
    boot = datetime.datetime.now().timestamp() - k32.GetTickCount64() / 1000.0
    if os.path.getmtime(dll_path) > boot:
        warn.append("file modified after the last boot: DWM may still be running the previous version")
    try:
        with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r"SYSTEM\CurrentControlSet\Control\Session Manager") as k:
            ops, _ = winreg.QueryValueEx(k, "PendingFileRenameOperations")
        if any(os.path.basename(dll_path).lower() in (op or "").lower() for op in ops):
            warn.append("a pending file-rename operation names this file: it changes at the next boot")
    except OSError:
        pass
    for key in (r"SOFTWARE\Microsoft\Windows\CurrentVersion\WindowsUpdate\Auto Update\RebootRequired",
                r"SOFTWARE\Microsoft\Windows\CurrentVersion\Component Based Servicing\RebootPending"):
        try:
            winreg.CloseKey(winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, key))
            warn.append("a reboot is pending (%s)" % key.rsplit("\\", 1)[1])
        except OSError:
            pass
    return warn

HOOK_FUNCS = ["COverlayContext::Present", "COverlayContext::OverlaysEnabled",
              "COverlayContext::IsCandidateDirectFlipCompatible"]
PROLOGUE_FUNC = "COverlayContext::Present"
HOOK_VTABLES = {
    "LegacySwapChain": ("CLegacySwapChain::`vftable'", {13: "::GetBackBuffer", 46: "::Present"}),
    "DDisplaySwapChain": ("CDDisplaySwapChain::`vftable'", {13: "::GetBackBuffer", 48: "::PresentMPO"}),
    "LegacySwapChainBuffer": ("CLegacySwapChainBuffer::`vftable'", {19: "::GetD3D11Resource"}),
    "DDisplaySwapChainBuffer": ("CDDisplaySwapChainBuffer::`vftable'", {19: "::GetD3D11Resource"}),
}

def write_offsets(path):
    dll_path = system32("dwmcore.dll")
    img = PEImage(dll_path)
    if img.machine != IMAGE_FILE_MACHINE_AMD64:
        sys.exit("%s is machine 0x%x, not x64 (32-bit Python reads SysWOW64?)" % (dll_path, img.machine))
    cv = img.codeview()
    if not cv:
        sys.exit("%s has no RSDS CodeView record: cannot tie it to a PDB" % dll_path)
    syms, mod = load_symbols(dll_path, "*")
    if mod.SymType != SYM_TYPE_PDB:
        sys.exit("dbghelp loaded symbol type %d, not a PDB (export-only symbols are not trustworthy)" % mod.SymType)
    if mod.PdbUnmatched or (str(mod.PdbSig70), mod.PdbAge) != cv:
        sys.exit("PDB %s/%d does not match the DLL's CodeView %s/%d" % (mod.PdbSig70, mod.PdbAge, cv[0], cv[1]))
    if (mod.TimeDateStamp, mod.ImageSize) != (img.timestamp, img.size_of_image):
        sys.exit("dbghelp's module header differs from the file read directly")

    by_name, by_rva = {}, {}
    for rva, size, name in syms:
        by_name.setdefault(name, []).append((rva, size))
        by_rva.setdefault(rva, []).append(name)

    func_rva = {}
    for fn in HOOK_FUNCS:
        try:
            func_rva[fn] = unique_rva(fn, by_name.get(fn, []))
        except LookupError as e:
            sys.exit(str(e))
        if not img.is_code(func_rva[fn]):
            sys.exit("%s at 0x%x is not in an executable section" % (fn, func_rva[fn]))

    p_rva = func_rva[PROLOGUE_FUNC]
    prologue = img.read(p_rva, PROLOGUE_LEN)
    relocs = relocs_in(img.relocations(), p_rva, PROLOGUE_LEN)
    if relocs:
        sys.exit("%s prologue overlaps base relocation(s) at %s" % (PROLOGUE_FUNC, ", ".join(hex(r) for r in relocs)))
    oe_rva = func_rva["COverlayContext::OverlaysEnabled"]
    oe_prologue = img.read(oe_rva, PROLOGUE_LEN)
    if relocs_in(img.relocations(), oe_rva, PROLOGUE_LEN):
        oe_prologue = None

    vtables = {}
    for key, (sym, slots) in HOOK_VTABLES.items():
        def matches(vt):
            for slot, suffix in slots.items():
                try:
                    names = by_rva.get(img.ptr_rva(vt + 8 * slot), [])
                except ValueError:
                    return False
                if not any(n.endswith(suffix) for n in names):
                    return False
            return True
        found = sorted({vt for vt, _ in by_name.get(sym, []) if matches(vt)})
        if len(found) != 1:
            sys.exit("%s: %d vtables match slots %s (need exactly 1)" % (sym, len(found), slots))
        vtables[key] = found[0]

    def real_body(name):
        reals = []
        for rva in sorted({r for r, _ in by_name.get(name, [])}):
            try:
                b = img.read(rva, 3)
            except ValueError:
                continue
            if b[0] == 0xE9:
                continue
            if b[0] == 0x48 and b[1] == 0x81 and b[2] == 0xE9:
                continue
            if b[0] == 0xFF and b[1] == 0x25:
                continue
            reals.append(rva)
        if len(reals) != 1:
            sys.exit("%s: %d non-thunk definitions %s (need exactly 1)" % (name, len(reals), [hex(r) for r in reals]))
        if not img.is_code(reals[0]):
            sys.exit("%s at 0x%x is not in an executable section" % (name, reals[0]))
        return reals[0]
    get_texture2d = real_body("CDeviceTextureTarget::GetTexture2D")

    decorated = [(rva, name) for rva, _, name in load_symbols(dll_path, "?Present@COverlayContext@@*", False)[0]
                 if rva == func_rva[PROLOGUE_FUNC]]
    if len(set(n for _, n in decorated)) != 1:
        sys.exit("COverlayContext::Present: %d decorated names at 0x%x (need exactly 1): %s"
                 % (len(decorated), func_rva[PROLOGUE_FUNC], [n for _, n in decorated]))
    present_signature = decorated[0][1]

    warnings = loaded_module_warnings(dll_path)
    lines = [
        "; Generated by tools/dwm_symbols.py from the dwmcore.dll FILE ON DISK and its public PDB.",
        "; It describes that file only. It does NOT prove the module loaded in dwm.exe is identical",
        "; LoadedModuleVerified is always 0.",
        "[dwmcore]",
        "TimeDateStamp=0x%08x" % img.timestamp,
        "SizeOfImage=0x%08x" % img.size_of_image,
    ]
    lines += ["%s=0x%08x" % (fn.split("::")[1], func_rva[fn]) for fn in HOOK_FUNCS]
    lines += ["%s=0x%08x" % (k, v) for k, v in vtables.items()]
    lines += [
        "SlotGetBackBuffer=13", "SlotGetD3D11Resource=19",
        "GetTexture2D=0x%08x" % get_texture2d,
        "PresentPrologue=" + prologue.hex(" ").upper(),
        "PresentSignature=" + present_signature,
    ] + (["OverlaysEnabledPrologue=" + oe_prologue.hex(" ").upper()] if oe_prologue else []) + [
        "",
        "[identity]",
        "Path=" + dll_path,
        "FileVersion=%s" % (file_version(dll_path) or "unknown"),
        "FileSize=%d" % len(img.data),
        "FileModifiedUtc=" + datetime.datetime.fromtimestamp(os.path.getmtime(dll_path), datetime.timezone.utc)
        .strftime("%Y-%m-%dT%H:%M:%SZ"),
        "SHA256=" + hashlib.sha256(img.data).hexdigest().upper(),
        "Machine=0x%04x" % img.machine,
        "CheckSum=0x%08x" % img.checksum,
        "PreferredImageBase=0x%016x" % img.base,
        "PdbGuid=" + cv[0],
        "PdbAge=%d" % cv[1],
        "PdbSymbolsPublicOnly=%d" % (0 if mod.GlobalSymbols or mod.TypeInfo else 1),
        "",
        "[provenance]",
        "Source=on-disk file",
        "GeneratedUtc=" + datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "LoadedModuleVerified=0",
        "LoadedModuleWarnings=%d" % len(warnings),
    ]
    lines += ["Warning%d=%s" % (i + 1, w) for i, w in enumerate(warnings)]
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    with open(path, "w") as f:
        f.write("\n".join(lines) + "\n")
    print("\n".join(lines))
    for w in warnings:
        print("WARNING: " + w, file=sys.stderr)
    print("written: " + path)

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("mask", nargs="?", default="*Present*")
    ap.add_argument("--dll", default="dwmcore.dll")
    ap.add_argument("--write-offsets", metavar="INI", nargs="?", const=DEFAULT_INI,
                    help="resolve the offsets and write them (default: config/dwm_offsets.ini in the Chromaless project)")
    a = ap.parse_args()
    if a.write_offsets:
        write_offsets(a.write_offsets)
        return
    for rva, size, name in symbols(a.dll, a.mask):
        print("0x%08x %6d %s" % (rva, size, name))

if __name__ == "__main__":
    main()
