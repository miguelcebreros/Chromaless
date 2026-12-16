#pragma once
#include <windows.h>
#include <psapi.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

namespace chr {

static const int kPrologueLen = 16;

static const char kPresentSignature[] =
    "?Present@COverlayContext@@QEAAJPEAVIOverlaySwapChain@@IAEBV?$vector@UtagRECT@@V?$allocator@UtagRECT@@@std@@@std@@IPEA_N_N@Z";

struct Offsets {
    uint32_t timeDateStamp = 0;
    uint32_t sizeOfImage = 0;
    uint8_t  prologue[kPrologueLen] = {};
    int      prologueLen = 0;

    uint32_t rvaPresent = 0;
    uint32_t rvaOverlaysEnabled = 0;
    uint8_t  oePrologue[kPrologueLen] = {};
    int      oePrologueLen = 0;
    bool     oeVerified = false;
    uint32_t rvaIsCandidateDirectFlip = 0;
    uint32_t rvaLegacySwapChainVt = 0;
    uint32_t rvaDDisplaySwapChainVt = 0;
    uint32_t rvaLegacySwapChainBufferVt = 0;
    uint32_t rvaDDisplaySwapChainBufferVt = 0;
    uint32_t rvaGetTexture2D = 0;
    int      slotGetBackBuffer = 13;
    int      slotGetD3D11Resource = 19;

    uint8_t* base = nullptr;
    uint32_t loadedSize = 0;
    bool     verified = false;

    void* fn(uint32_t rva) const { return rva ? (void*)(base + rva) : nullptr; }
};

inline bool readIniStr(const wchar_t* path, const char* section, const char* key, char* out, DWORD n) {
    wchar_t wsec[64], wkey[64];
    MultiByteToWideChar(CP_ACP, 0, section, -1, wsec, 64);
    MultiByteToWideChar(CP_ACP, 0, key, -1, wkey, 64);
    wchar_t wbuf[256];
    DWORD got = GetPrivateProfileStringW(wsec, wkey, L"", wbuf, 256, path);

    if (!got) return false;
    WideCharToMultiByte(CP_ACP, 0, wbuf, -1, out, n, nullptr, nullptr);
    return true;
}

inline uint32_t readIniHex(const wchar_t* path, const char* section, const char* key, bool* ok) {
    char buf[256];
    if (!readIniStr(path, section, key, buf, sizeof buf)) { if (ok) *ok = false; return 0; }
    if (ok) *ok = true;
    return (uint32_t)strtoul(buf, nullptr, 0);
}

inline int parsePrologue(const wchar_t* path, uint8_t* out, int cap, const char* key = "PresentPrologue") {
    char buf[512];
    if (!readIniStr(path, "dwmcore", key, buf, sizeof buf)) return 0;
    int n = 0;
    for (char* p = buf; *p && n < cap; ) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        out[n++] = (uint8_t)strtoul(p, &p, 16);
    }
    return n;
}

class Loader {
public:
    static bool LoadIni(const wchar_t* path, Offsets& o, char* err, size_t errn) {
        bool a = true, b = true;
        o.timeDateStamp = readIniHex(path, "dwmcore", "TimeDateStamp", &a);
        o.sizeOfImage   = readIniHex(path, "dwmcore", "SizeOfImage", &b);
        if (!a || !b) { snprintf(err, errn, "offsets file missing TimeDateStamp/SizeOfImage"); return false; }
        o.rvaPresent                 = readIniHex(path, "dwmcore", "Present", &a);
        o.rvaOverlaysEnabled         = readIniHex(path, "dwmcore", "OverlaysEnabled", &b);
        o.rvaIsCandidateDirectFlip   = readIniHex(path, "dwmcore", "IsCandidateDirectFlipCompatible", &b);
        o.rvaLegacySwapChainVt       = readIniHex(path, "dwmcore", "LegacySwapChain", &b);
        o.rvaDDisplaySwapChainVt     = readIniHex(path, "dwmcore", "DDisplaySwapChain", &b);
        o.rvaLegacySwapChainBufferVt = readIniHex(path, "dwmcore", "LegacySwapChainBuffer", &b);
        o.rvaDDisplaySwapChainBufferVt = readIniHex(path, "dwmcore", "DDisplaySwapChainBuffer", &b);
        o.rvaGetTexture2D      = readIniHex(path, "dwmcore", "GetTexture2D", &b);
        o.slotGetBackBuffer    = (int)readIniHex(path, "dwmcore", "SlotGetBackBuffer", &b);
        o.slotGetD3D11Resource = (int)readIniHex(path, "dwmcore", "SlotGetD3D11Resource", &b);
        if (!o.rvaPresent) { snprintf(err, errn, "INI has no COverlayContext::Present RVA"); return false; }
        {
            char sig[256] = "";
            if (!readIniStr(path, "dwmcore", "PresentSignature", sig, sizeof sig) || strcmp(sig, kPresentSignature) != 0) {
                snprintf(err, errn, sig[0] ? "COverlayContext::Present has a different signature in this Windows build "
                                             "than the runtime was written for: refusing to hook"
                                           : "offsets file has no PresentSignature (regenerate it with tools\\dwm_symbols.py)");
                return false;
            }
        }
        o.prologueLen = parsePrologue(path, o.prologue, kPrologueLen);
        if (o.prologueLen != kPrologueLen) { snprintf(err, errn, "INI PresentPrologue is %d bytes, expected %d", o.prologueLen, kPrologueLen); return false; }
        o.oePrologueLen = parsePrologue(path, o.oePrologue, kPrologueLen, "OverlaysEnabledPrologue");
        return true;
    }

    static bool VerifyLoaded(Offsets& o, char* err, size_t errn) {
        HMODULE h = GetModuleHandleW(L"dwmcore.dll");
        if (!h) { snprintf(err, errn, "dwmcore.dll is not loaded in this process"); return false; }
        o.base = (uint8_t*)h;

        auto* dos = (IMAGE_DOS_HEADER*)o.base;
        if (dos->e_magic != IMAGE_DOS_SIGNATURE) { snprintf(err, errn, "dwmcore has no MZ header"); return false; }
        auto* nt = (IMAGE_NT_HEADERS*)(o.base + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE) { snprintf(err, errn, "dwmcore has no PE header"); return false; }
        uint32_t ts = nt->FileHeader.TimeDateStamp;
        uint32_t si = nt->OptionalHeader.SizeOfImage;
        o.loadedSize = si;
        if (ts != o.timeDateStamp || si != o.sizeOfImage) {
            snprintf(err, errn, "loaded dwmcore TimeDateStamp/SizeOfImage %08X/%08X != INI %08X/%08X "
                     "(DWM running an older image, or wrong INI)", ts, si, o.timeDateStamp, o.sizeOfImage);
            return false;
        }
        if (memcmp(o.base + o.rvaPresent, o.prologue, o.prologueLen) != 0) {
            snprintf(err, errn, "COverlayContext::Present prologue bytes differ from the INI");
            return false;
        }
        o.verified = true;
        o.oeVerified = o.rvaOverlaysEnabled && o.oePrologueLen == kPrologueLen && o.rvaOverlaysEnabled + kPrologueLen <= si &&
                       memcmp(o.base + o.rvaOverlaysEnabled, o.oePrologue, kPrologueLen) == 0;
        return true;
    }
};

}
