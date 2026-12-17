#pragma once
/**
 * inline_hook.h — Minimalny, bezpieczny modul inline hookow (x86 32-bit)
 * z weryfikacja naglowka PE FA.ex2 oraz sygnatury bajtow prologu przed patchem.
 */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>

static_assert(sizeof(void*) == 4, "inline_hook.h wymaga architektury 32-bit x86");

namespace fa_hook {

// Dane referencyjne binarki FA.ex2 (Frontline Attack: War Over Europe)
// Zweryfikowane bezposrednio z naglowka PE bin/FA.ex2:
//   Machine=0x014C, TimeDateStamp=0x3D6A3BC5 (2002-08-26 14:31:33 UTC),
//   AddressOfEntryPoint=0x003F7413, ImageBase=0x00400000, SizeOfImage=0x00D16000
constexpr uint32_t FA_EX2_TIMESTAMP     = 0x3D6A3BC5u;
constexpr uint32_t FA_EX2_ENTRY_RVA     = 0x003F7413u; // ImageBase 0x00400000 -> VA 0x007F7413
constexpr uint32_t FA_EX2_IMAGE_BASE    = 0x00400000u;
constexpr uint32_t FA_EX2_SIZE_OF_IMAGE = 0x00D16000u;

struct HostPeInfo {
    uint16_t machine       = 0;
    uint32_t timeDateStamp = 0;
    uint32_t entryRva      = 0;
    uint32_t imageBase     = 0;
    uint32_t sizeOfImage   = 0;
    bool     valid         = false;
};

/**
 * Odczytuje pola naglowka PE z zadanego obrazu w pamieci (lub bufora pliku PE / HMODULE).
 */
inline bool ReadPeInfoFromBase(const void* imageBasePtr, HostPeInfo& out) {
    out = HostPeInfo{};
    if (!imageBasePtr) {
        return false;
    }
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(imageBasePtr);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) {
        return false;
    }
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(
        reinterpret_cast<const uint8_t*>(imageBasePtr) + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) {
        return false;
    }
    out.machine       = nt->FileHeader.Machine;
    out.timeDateStamp = nt->FileHeader.TimeDateStamp;
    out.entryRva      = nt->OptionalHeader.AddressOfEntryPoint;
    out.imageBase     = nt->OptionalHeader.ImageBase;
    out.sizeOfImage   = nt->OptionalHeader.SizeOfImage;
    out.valid         = true;
    return true;
}

inline bool ReadHostPeInfo(HostPeInfo& out) {
    return ReadPeInfoFromBase(GetModuleHandleA(nullptr), out);
}

inline bool IsFAEx2PeInfo(const HostPeInfo& pe) {
    return pe.valid &&
           pe.machine == IMAGE_FILE_MACHINE_I386 &&
           pe.timeDateStamp == FA_EX2_TIMESTAMP &&
           pe.entryRva == FA_EX2_ENTRY_RVA &&
           pe.sizeOfImage == FA_EX2_SIZE_OF_IMAGE;
}

/**
 * Weryfikuje, czy aktualny proces hosta (GetModuleHandleA(NULL)) to na pewno
 * docelowy plik binarny FA.ex2 (32-bit x86, zgadzajacy sie EntryPoint, TimeDateStamp i SizeOfImage).
 * Chroni przed przypadkowym zalozeniem hookow na FA.exe, FA.ex1 lub narzedzia testowe.
 */
inline bool VerifyFAEx2Image() {
    HostPeInfo pe;
    if (!ReadHostPeInfo(pe)) {
        return false;
    }
    return IsFAEx2PeInfo(pe);
}

/**
 * Prosty 32-bitowy inline hook z trampolina (rel32 JMP).
 *
 * UWAGA dot. bezpieczenstwa:
 *   `stealLen` (>= 5) musi lezec dokladnie na granicy instrukcji oraz obejmowac
 *   wylacznie instrukcje niezalezne od EIP (np. standardowy prolog:
 *   `push ebp; mov ebp, esp; sub esp, imm`).
 */
struct InlineHook {
    uintptr_t targetAddr = 0;
    size_t    stealLen   = 0;
    uint8_t*  trampoline = nullptr;
    bool      installed  = false;

    bool Install(uintptr_t addr,
                 const uint8_t* expectedBytes,
                 size_t expectedLen,
                 size_t steal,
                 void* detourFn) {
        if (installed || !addr || !expectedBytes || expectedLen < steal || steal < 5 || !detourFn) {
            return false;
        }
        if (steal > 64) {
            return false;
        }

        const auto* dst = reinterpret_cast<const uint8_t*>(addr);
        if (memcmp(dst, expectedBytes, expectedLen) != 0) {
            return false;
        }

        auto* tramp = static_cast<uint8_t*>(
            VirtualAlloc(nullptr, steal + 5, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        if (!tramp) {
            return false;
        }

        // Kopiuj skradzione bajty prologu do trampoliny + skok powrotny E9 rel32
        memcpy(tramp, dst, steal);
        const uintptr_t resumeAddr = addr + steal;
        const uintptr_t trampJmpFrom = reinterpret_cast<uintptr_t>(tramp) + steal;
        const int32_t trampRel = static_cast<int32_t>(resumeAddr - (trampJmpFrom + 5));
        tramp[steal] = 0xE9;
        memcpy(tramp + steal + 1, &trampRel, sizeof(trampRel));
        FlushInstructionCache(GetCurrentProcess(), tramp, steal + 5);

        // Podmien poczatek funkcji docelowej na JMP rel32 -> detourFn + NOPy
        DWORD oldProt = 0;
        if (!VirtualProtect(reinterpret_cast<void*>(addr), steal, PAGE_EXECUTE_READWRITE, &oldProt)) {
            VirtualFree(tramp, 0, MEM_RELEASE);
            return false;
        }

        auto* patchDst = reinterpret_cast<uint8_t*>(addr);
        const int32_t detourRel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(detourFn) - (addr + 5));
        patchDst[0] = 0xE9;
        memcpy(patchDst + 1, &detourRel, sizeof(detourRel));
        for (size_t i = 5; i < steal; ++i) {
            patchDst[i] = 0x90;
        }

        DWORD dummyProt = 0;
        VirtualProtect(reinterpret_cast<void*>(addr), steal, oldProt, &dummyProt);
        FlushInstructionCache(GetCurrentProcess(), patchDst, steal);

        targetAddr = addr;
        stealLen   = steal;
        trampoline = tramp;
        installed  = true;
        return true;
    }

    void Uninstall() {
        if (!installed || !targetAddr || !trampoline || stealLen < 5) {
            return;
        }
        DWORD oldProt = 0;
        if (VirtualProtect(reinterpret_cast<void*>(targetAddr), stealLen, PAGE_EXECUTE_READWRITE, &oldProt)) {
            memcpy(reinterpret_cast<void*>(targetAddr), trampoline, stealLen);
            DWORD dummyProt = 0;
            VirtualProtect(reinterpret_cast<void*>(targetAddr), stealLen, oldProt, &dummyProt);
            FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(targetAddr), stealLen);
        }
        VirtualFree(trampoline, 0, MEM_RELEASE);
        targetAddr = 0;
        stealLen   = 0;
        trampoline = nullptr;
        installed  = false;
    }

    template <typename Fn>
    Fn Trampoline() const {
        return reinterpret_cast<Fn>(trampoline);
    }
};

} // namespace fa_hook
