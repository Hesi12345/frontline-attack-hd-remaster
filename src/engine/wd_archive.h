#pragma once
/*
 * Struktury binarnego formatu archiwów .wd gry Frontline Attack: War Over Europe
 * (rodzina silnika Earth 2150 / Reality Pump).
 *
 * Zweryfikowano empirycznie na wszystkich 21 archiwach z WDFiles\ oraz w kodzie
 * funkcji FA.ex2:
 *   - 0071e120 (VFS_MountArchiveOrDirectory)
 *   - 0071d2d0 (VFS_LookupEntry)
 *   - 00719850 (VFS_ReadStream)
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Pierwsze 3 bajty zdekompresowanego nagłówka zasobu Reality Pump (little-endian 24-bit). */
#define WD_RESOURCE_MAGIC24   0x00D0A1FFu /* bajty: FF A1 D0 */

/* Pole u32 obecne w nagłówku archiwów .wd (gdy bit WD_FLAG_HAS_U32 jest ustawiony). */
#define WD_ARCHIVE_TAG_V2     0x02004457u /* bajty: 'W', 'D', 0x00, 0x02 */

/* Domyślny bajt flag nagłówka archiwum .wd: zlib | u32 | guid. */
#define WD_HEADER_FLAGS_V2    0x31u

/* Bity pola flags (w nagłówku zasobu oraz przy każdym wpisie katalogu .wd). */
#define WD_FLAG_ZLIB          0x01u /* strumień skompresowany algorytmem zlib deflate (0x78 0x9C) */
#define WD_FLAG_WRITABLE_HINT 0x02u /* flaga robocza VFS (m.in. pliki tekstowe/skrypty/poziomy) */
#define WD_FLAG_TEXT_HINT     0x04u /* flaga robocza VFS (widoczna m.in. przy .con/.txt/.sha) */
#define WD_FLAG_HAS_DESC      0x08u /* obecny prefiksowany 1-bajtową długością string opisu (cp1250) */
#define WD_FLAG_HAS_U32       0x10u /* obecne 4-bajtowe pole uint32_t (typ/wersja/kategoria) */
#define WD_FLAG_HAS_GUID      0x20u /* obecny 16-bajtowy identyfikator GUID (UUID little-endian) */
#define WD_FLAG_REDIRECT      0x40u /* obecny prefiksowany 1-bajtową długością cel przekierowania */

#pragma pack(push, 1)

typedef struct WdGuid {
    uint32_t data1;
    uint16_t data2;
    uint16_t data3;
    uint8_t  data4[8];
} WdGuid;

/*
 * Zdekompresowany (24-bajtowy) nagłówek archiwum .wd znajdujący się pod offsetem 0.
 * Na dysku jest spakowany pojedynczym strumieniem zlib (zwykle 32 lub 33 bajty).
 */
typedef struct WdRawHeaderV2 {
    uint8_t  magic[3];     /* { 0xFF, 0xA1, 0xD0 } */
    uint8_t  flags;        /* zwykle WD_HEADER_FLAGS_V2 (0x31) */
    uint8_t  tag[2];       /* { 'W', 'D' } */
    uint8_t  version[2];   /* { 0x00, 0x02 } */
    WdGuid   archive_guid; /* unikalny GUID archiwum */
} WdRawHeaderV2;

/*
 * Nagłówek zdekompresowanego katalogu plików (znajdującego się pod offsetem
 * file_size - WdFooter.dir_packed_size_plus_4).
 */
typedef struct WdDirectoryHeader {
    uint64_t filetime;     /* Windows FILETIME (interwały 100 ns od 1601-01-01 UTC) */
    uint16_t entry_count;  /* liczba rekordów wpisów następujących bezpośrednio po nagłówku */
} WdDirectoryHeader;

/*
 * Stała część pojedynczego rekordu katalogu, bezpośrednio po nazwie:
 *   uint8_t name_len;
 *   char    name[name_len]; // kodowanie cp1250, separator ścieżki '\'
 *   WdDirEntryCore core;
 *   [opcjonalnie: jeśli flags & WD_FLAG_HAS_DESC -> uint8_t desc_len + char desc[desc_len]]
 *   [opcjonalnie: jeśli flags & WD_FLAG_HAS_U32  -> uint32_t u32_value]
 *   [opcjonalnie: jeśli flags & WD_FLAG_HAS_GUID -> WdGuid entry_guid]
 *   [opcjonalnie: jeśli flags & WD_FLAG_REDIRECT -> uint8_t target_len + char target[target_len]]
 */
typedef struct WdDirEntryCore {
    uint8_t  flags;         /* maska WD_FLAG_* */
    uint32_t offset;        /* offset w pliku archiwum .wd (od początku pliku) */
    uint32_t packed_size;   /* rozmiar danych w archiwum (dla !WD_FLAG_ZLIB == unpacked_size) */
    uint32_t unpacked_size; /* rozmiar danych po dekompresji */
} WdDirEntryCore;

/* Ostatnie 4 bajty pliku .wd. */
typedef struct WdFooter {
    uint32_t dir_packed_size_plus_4; /* rozmiar spakowanego katalogu + sizeof(WdFooter) */
} WdFooter;

#pragma pack(pop)

#ifdef __cplusplus
}
#endif
