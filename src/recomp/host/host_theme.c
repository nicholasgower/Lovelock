/* host_theme.c - see host_theme.h. */
#include "host_theme.h"

#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#ifdef _MSC_VER
#pragma comment(lib, "user32.lib")
#endif

#define LARGE_PERCENT 150       /* the overlays only have twice the size */

static unsigned read_system(void)
{
    typedef LONG (WINAPI *GetValue)(HKEY, LPCWSTR, LPCWSTR, DWORD, LPDWORD, PVOID,
                                    LPDWORD);
    unsigned look = 0;
    HIGHCONTRASTW hc;
    memset(&hc, 0, sizeof hc);
    hc.cbSize = sizeof hc;
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof hc, &hc, 0) &&
        (hc.dwFlags & HCF_HIGHCONTRASTON)) look |= HOST_SYSTEM_CONTRAST;
    /* Loaded here so that no build needs another library. */
    HMODULE lib = LoadLibraryW(L"advapi32.dll");
    GetValue get = lib ? (GetValue)(void *)GetProcAddress(lib, "RegGetValueW") : NULL;
    DWORD percent = 0, size = sizeof percent;
    if (get && get(HKEY_CURRENT_USER, L"Software\\Microsoft\\Accessibility",
                   L"TextScaleFactor", 0x00000010 /* RRF_RT_REG_DWORD */, NULL,
                   &percent, &size) == ERROR_SUCCESS && percent >= LARGE_PERCENT)
        look |= HOST_SYSTEM_LARGE;
    if (lib) FreeLibrary(lib);
    return look;
}
#else
static unsigned read_system(void) { return 0; }
#endif

unsigned host_theme_system(void)
{
    const char *test = getenv("SIMEARTH_SYSTEM_LOOK");
    const char *headless = getenv("SIMEARTH_HEADLESS");
    if (test && *test)
        return (strstr(test, "contrast") ? HOST_SYSTEM_CONTRAST : 0) |
               (strstr(test, "large") ? HOST_SYSTEM_LARGE : 0);
    if (headless && *headless && strcmp(headless, "0")) return 0;
    return read_system();
}

const HwTheme *host_theme_for(HostLook contrast, HostLook text_size, unsigned system)
{
    return hw_theme(contrast == HOST_LOOK_STRONG ||
                    (contrast == HOST_LOOK_AUTO && (system & HOST_SYSTEM_CONTRAST)),
                    text_size == HOST_LOOK_STRONG ||
                    (text_size == HOST_LOOK_AUTO && (system & HOST_SYSTEM_LARGE)));
}
