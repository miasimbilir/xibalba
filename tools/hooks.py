"""Hook table for tools/recompile.py: guest address -> handwritten C function (src/hooks/*.c).

The generated code calls `uint32_t fn(uint32_t eip)` right before the instruction at that address runs.
Return value: 0 = run the instruction normally, 1 = skip it (continue with the next instruction),
anything else = continue at that guest address (for example R32(R.esp) after emulating a `ret`).
A hook must never return its own address. Keep hooks small: they see and change the emulated CPU (R, M).
After changing this table, regenerate gen/ (py -3 tools/recompile.py <PITFALL.EXE> gen).
"""

HOOKS = {
    # ---- widescreen (src/hooks/widescreen.c) ----
    # per frame, in the render function (sub_443ff0): shift the drawing camera, widen the sprite cull window
    0x444169: 'ws_frame_camera',
    0x444193: 'ws_frame_cull',
    # tile plane renderers (sub_436534 plane B, sub_436fb4 plane A): 41 tile columns -> more
    0x43728b: 'ws_plane_columns',      # mov [0x46b1f0], 0x29 (wrapping plane)
    0x437402: 'ws_plane_columns',      # same, plane with deferred high-priority tiles
    0x437555: 'ws_plane_columns',      # same, clamped plane A
    0x4372e2: 'ws_plane_row_advance',  # add edi, 0xcb8 (next tile row = 8 lines - 41 columns)
    0x437470: 'ws_plane_row_advance',
    0x43758a: 'ws_plane_row_advance',
    0x437664: 'ws_plane_row_advance',  # lea edi, [edi + 0xcb8]
    0x437756: 'ws_plane_row_advance',
    0x43783c: 'ws_plane_row_advance',
    0x437904: 'ws_plane_row_advance',
    0x4379a8: 'ws_plane_row_advance',
    0x437a53: 'ws_plane_row_advance',
    0x437aed: 'ws_plane_row_advance',
    0x437b85: 'ws_plane_row_advance',
    0x4374ba: 'ws_planeA_map_stride',  # map words skipped after a row: width*2 - 0x52
    0x4374c6: 'ws_planeA_clamp',       # camera clamp: map width*8 - 0x140
    0x437546: 'ws_planeA_skip_row',    # add esi, 0x52 (full-screen mode skips the first tile row)
    0x437055: 'ws_planeA_clear',       # no plane A: clear 320x224
    0x43682c: 'ws_bitmap_plane',       # forest parallax bitmap, line scroll (copies 320 pixels a line)
    0x4366ca: 'ws_strip_plane',        # waterfall strips with per-column vertical scroll (table for 320 pixels)
    0x437be3: 'ws_water_ripple',       # sub_437ba0: water ripple rotates 320-pixel lines
    # sprite blitter (sub_438140): clip horizontally to the visible area (the 448-wide buffer wraps)
    0x438397: 'ws_sprite_place',
    0x4384a1: 'ws_sprite_place',
    0x4385ad: 'ws_sprite_place',
    0x4386a8: 'ws_sprite_place',
    0x438406: 'ws_sprite_blit',
    0x43850a: 'ws_sprite_blit',
    0x438616: 'ws_sprite_blit',
    0x438711: 'ws_sprite_blit',
    # HUD (sub_443300): items on the right half move to the new right edge
    0x443300: 'ws_hud_begin',
    0x4436ce: 'ws_hud_end',
    0x438140: 'ws_hud_sprite',
    0x4387c0: 'ws_hud_digit',
    # 0x442960 (text drawer): see 'title_no_text' below, which chains to ws_hud_text
    # tiles drawn after the sprites: a queue with room for the wide view
    0x436fbb: 'ws_queue_reset',
    0x4371a5: 'ws_queue_reset',
    0x43731c: 'ws_queue_reset',
    0x437516: 'ws_queue_reset',
    0x436b0d: 'ws_queue_end',
    # objects are created and put back outside the wide view, not inside it
    0x404714: 'ws_camera_step',
    0x405122: 'ws_objects_start',
    0x405142: 'ws_objects_start_count',
    0x405162: 'ws_objects_start_end',
    0x403fa0: 'ws_objects_column',
    0x404016: 'ws_objects_column',
    0x403fb6: 'ws_objects_left',
    0x40402c: 'ws_objects_right',
    0x40427f: 'ws_objects_left',
    0x404314: 'ws_objects_left',
    0x40438e: 'ws_objects_row',
    0x424ee0: 'ws_object_far',
    0x42511c: 'ws_object_far',
    0x424f5c: 'ws_thrown_far',
    # ---- boss of the Lost City of Copan: both leopards or none ----
    0x41c697: 'boss_leopards_start',
    0x41031c: 'boss_health_none',
    # ---- developer switches (src/hooks/debug.c) ----
    0x446450: 'progress_level_load', # continue save/restore (src/hooks/progress.c), then PIT_START_LEVEL
    # 0x404714: 'ws_camera_step' ends in dbg_camera (PIT_SWEEP: the camera moves over the whole level by itself)
    0x4046f3: 'dbg_no_room',         # PIT_SPRITE_LOG: objects the game had no room for
    0x43578c: 'dbg_no_room',
    0x435911: 'dbg_no_room',
    # ---- title screen (src/hooks/title.c): no attract demo and no "PRESS ANY KEY" while the start menu is open ----
    0x444b43: 'title_no_demo',
    0x444b03: 'title_key',           # a key during the title animation opens the menu instead of starting a game
    0x442960: 'title_no_text',       # then ws_hud_text (widescreen HUD text position)
    # ---- pause also in the Simon rooms (src/hooks/title.c) ----
    0x445274: 'pause_in_simon_rooms',
    # ---- translated in-game texts (src/hooks/text_*.c) ----
    # 0x442960 (shell font): title_no_text -> ws_hud_text -> text_shell_draw
    0x434a44: 'text_letter_begin',   # letter font drawer: swap the string in [0x4601a0]
    0x434a55: 'text_letter_widths',  # its width table 0x46b0d8 -> ours with the extra frames
    0x434d2d: 'text_letter_map',     # char -> frame mapping: private codes
    0x434cfd: 'text_letter_object',  # letter sprite object -> extended set
    0x434d2c: 'text_letter_end',     # ret: [0x4601a0] past the English string
    0x431bfb: 'text_big_draw',       # big font (y, text): swap text
    0x431ad5: 'text_big_card',       # big font level card (ESI): swap text
    0x431b21: 'text_big_card_end',   # its ret: ESI back on the English string
    0x431b73: 'text_big_map',        # char -> frame/width mapping: private codes
    0x431c8b: 'text_big_blit',       # blit descriptor -> extended set
    0x431b46: 'text_big_object',     # level card letter object -> extended set
    0x40109c: 'text_credits_start',  # credits from the title: our copy of the stream (Xibalba lines added)
    0x401240: 'text_credits_start',  # credits at the ending: same
}
