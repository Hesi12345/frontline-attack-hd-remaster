#pragma once
/**
 * vfs_filter.h — Reguly filtrowania sciezek dla rekurencyjnego VFS_MountPattern (0x0071DB20)
 * przy wlaczonej izolacji UseLocalDataPath=1.
 *
 * Z analizy 0x0071DD70 wynika, ze rekurencyjne wywolania VFS_MountPattern(baseDir, subPattern)
 * zachowuja staly katalog bazowy w `baseDir`, a podkatalog dopisuja na poczatku `pattern`
 * (np. "WDFiles>", "tmp_test>", "Scripts\\Units>").
 */

#include <ctype.h>
#include <stddef.h>
#include <string.h>

namespace fa_vfs {

inline const char* const kWorkspaceBlockedDirs[] = {
    "analysis",
    "bin",
    "docs",
    "ghidra_proj",
    "hd_textures",
    "scripts",
    "src",
    "tmp_test",
    "tools"
};

inline bool EqualsIgnoreCaseN(const char* a, const char* b, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        if (a[i] == '\0' || b[i] == '\0') {
            return false;
        }
        if (tolower(static_cast<unsigned char>(a[i])) !=
            tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

inline bool IsPathSegmentDelimiter(char ch) {
    return ch == '\0' || ch == '\\' || ch == '/' || ch == '>' || ch == '*' || ch == '?';
}

/**
 * Sprawdza, czy pierwszy segment podanej sciezki (pomijajac poczatkowe ukośniki)
 * odpowiada jednemu z katalogow roboczych projektu.
 */
inline bool MatchesBlockedPrefix(const char* pathPart) {
    if (!pathPart) {
        return false;
    }
    while (*pathPart == '\\' || *pathPart == '/') {
        ++pathPart;
    }
    for (const char* blocked : kWorkspaceBlockedDirs) {
        const size_t len = strlen(blocked);
        if (EqualsIgnoreCaseN(pathPart, blocked, len) && IsPathSegmentDelimiter(pathPart[len])) {
            return true;
        }
    }
    return false;
}

/**
 * Zwraca true, jesli rekurencyjne wywolanie VFS_MountPattern(baseDir, pattern)
 * wskazuje na jeden z katalogow roboczych projektu (wzgl. `localRoot` lub w `pattern`).
 */
inline bool ShouldSkipWorkspaceSubdir(const char* localRoot, const char* baseDir, const char* pattern) {
    if (!localRoot || localRoot[0] == '\0' || !baseDir) {
        return false;
    }
    const size_t rootLen = strlen(localRoot);
    if (!EqualsIgnoreCaseN(baseDir, localRoot, rootLen)) {
        return false;
    }
    const char nextCh = baseDir[rootLen];
    if (nextCh == '\0') {
        return MatchesBlockedPrefix(pattern);
    }
    if (nextCh == '\\' || nextCh == '/') {
        if (MatchesBlockedPrefix(baseDir + rootLen + 1)) {
            return true;
        }
        return MatchesBlockedPrefix(pattern);
    }
    return false;
}

} // namespace fa_vfs
