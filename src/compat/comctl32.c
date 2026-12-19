/* COMCTL32 compatibility layer (owner: window group). Ordinals: #5 = DrawStatusText, #6 = CreateStatusWindowA, #17 = InitCommonControls. */
#include "window.h"

static uint32_t c_InitCommonControls(void) { return 0; }
/* DrawStatusText(hdc, rect, text, flags): the status bar is not drawn */
static uint32_t c_DrawStatusText(void) { return 0; }
/* CreateStatusWindowA(style, text, parent, id): returns 0 as if the window could not be created; the game copes with that (code at 440507) */
static uint32_t c_CreateStatusWindowA(void) { log_msg("CreateStatusWindowA -> 0 (no status bar)"); return 0; }
/* PropertySheetA(PROPSHEETHEADERA*): tabbed modal dialog (window_dialog.c); OK = 1, Cancel = 0 */
static uint32_t c_PropertySheetA(void) { return dlg_property_sheet(ARG(0)); }

const ApiEntry API_COMCTL32[] = {
    {"COMCTL32", "#5", 16, c_DrawStatusText},
    {"COMCTL32", "#6", 16, c_CreateStatusWindowA},
    {"COMCTL32", "#17", 0, c_InitCommonControls},
    {"COMCTL32", "PropertySheetA", 4, c_PropertySheetA},
    {0}
};
