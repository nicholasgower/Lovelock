/* Read-only look at the game's own windows; see guest_windows.h. */
#include "guest_windows.h"

#include "recomp_symbols.h"

#define MIN_MEM 0xA0000u
#define STRIDE 0x1Du
#define STACK_END 0x8000u
#define STACK_MAX (SIMEARTH_SYM_UI_WINDOW_STACK_SIZE / 2)
#define FRAME_FLAGS 2u          /* word in an object record */
#define FRAME_MODAL 0x0100u

static uint16_t rd16(const uint8_t *m, uint32_t at)
{
    return (uint16_t)(m[at] | (m[at + 1] << 8));
}

uint64_t guest_windows_open(const uint8_t *mem, size_t mem_size)
{
    uint64_t open = 0;
    if (!mem || mem_size < MIN_MEM) return 0;
    for (unsigned i = 0; i < STACK_MAX; i++) {
        uint16_t w = rd16(mem, SIMEARTH_SYM_UI_WINDOW_STACK_LINEAR + 2 * i);
        if (w == STACK_END) return open;
        if (w < GUEST_WINDOWS) open |= (uint64_t)1 << w;
    }
    return 0;                   /* no terminator: not set up yet */
}

int guest_windows_front(const uint8_t *mem, size_t mem_size)
{
    if (!guest_windows_open(mem, mem_size)) return -1;
    uint16_t w = rd16(mem, SIMEARTH_SYM_UI_WINDOW_STACK_LINEAR);
    return w < GUEST_WINDOWS ? w : -1;
}

int guest_windows_dialog(const uint8_t *mem, size_t mem_size)
{
    int w = guest_windows_front(mem, mem_size);
    if (w < 0) return 0;
    if (rd16(mem, SIMEARTH_SYM_UI_OPEN_MENU_INDEX_LINEAR) != 0xFFFF) return 1;
    if (w == GUEST_WIN_QUESTION) return 1;      /* modal without the flag */
    uint32_t rec = SIMEARTH_SYM_UI_WINDOW_TABLE_LINEAR + STRIDE * (uint32_t)w;
    uint32_t block = (uint32_t)rd16(mem, rec + 2) * 16u + rd16(mem, rec);
    if (block < 0x500 || block + 4 > MIN_MEM || !rd16(mem, block)) return 0;
    uint32_t frame = block + rd16(mem, block + 2);
    if (frame + FRAME_FLAGS + 2 > MIN_MEM) return 0;
    return (rd16(mem, frame + FRAME_FLAGS) & FRAME_MODAL) != 0;
}
