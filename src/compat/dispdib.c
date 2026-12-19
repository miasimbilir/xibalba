/* DISPDIB compatibility layer.
 * Disassembly (sub_4421e0, sub_4423b0, sub_4425f0, sub_437c94): the game loads DISPDIB.DLL with
 * LoadModule(SYSTEM\DISPDIB.DLL) rather than GetProcAddress, then opens a window of the "DisplayDibWindow" CLASS
 * registered by the DLL; it enters the mode with WM_COPYDATA(0x4A, dwData=0x400 DDM_SETFMT, 320x200 8 bpp BITMAPINFO),
 * 0x403 DDM_BEGIN and 0x404 DDM_END, and in full screen writes the frame DIRECTLY to VGA memory (0xA0000, mode 13h
 * or mode X via ports 3c4/3d4); the palette goes through ports 3c8/3c9.
 * Decision: this class is not registered -> CreateWindowExA returns 0 and the game takes its "no DISPDIB" path
 * ([0x46e018]=0), always running in windowed (GDI) mode. Full screen uses the same drawing path in SDL (Alt+Enter).
 * No exported functions; the VGA ports are in gdi32.c (port_out_compat/port_in_compat). */
#include "common.h"

const ApiEntry API_DISPDIB[] = {
    {0}
};
