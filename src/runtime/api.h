/* Pitfall recomp — Windows compatibility layer interface.
 *
 * Every imported function (KERNEL32!CreateFileA etc.) is backed by an ApiEntry.
 * When the function is called the game stack is: [esp] = return address, [esp+4] = 1st argument ...
 * The handler reads arguments with ARG(i) and returns the result (which becomes eax).
 * arg_bytes: bytes the function pops from the stack under stdcall (0 for cdecl).
 *
 * Rules:
 *  - Game addresses (char*, structs) are uint32_t; convert to a host pointer with G(addr).
 *  - If you need space in game memory use g_alloc()/g_free() (runtime/heap.c).
 *  - Calling back into game code (WindowProc, timers): guest_call(addr, n, argv).
 */
#ifndef PIT_API_H
#define PIT_API_H
#include "cpu.h"
#include <stdio.h>

#define ARG(i) R32(R.esp + 4u + 4u * (uint32_t)(i))
#define G(a)   ((void *)(M + (uint32_t)(a)))
#define GS(a)  ((const char *)(M + (uint32_t)(a)))   /* game string */

typedef uint32_t (*api_fn)(void);
typedef struct { const char *dll, *name; uint32_t arg_bytes; api_fn fn; } ApiEntry;

/* Each compat file exports its own table; the dispatcher in runtime/cpu.c merges them all. */
extern const ApiEntry API_KERNEL32[], API_USER32[], API_GDI32[], API_WINMM[], API_ADVAPI32[], API_COMCTL32[],
                      API_WAIL32[], API_DISPDIB[];

/* Dynamic binding (for GetProcAddress/LoadLibrary): returns the thunk address for a name, or 0 */
uint32_t api_thunk_find(const char *dll, const char *name);

/* Heap in game memory (runtime/heap.c) */
uint32_t g_alloc(uint32_t n);          /* zeroed, 16-byte aligned; 0 = out of space */
void     g_free(uint32_t a);
uint32_t g_size(uint32_t a);
uint32_t g_realloc(uint32_t a, uint32_t n);
uint32_t g_strdup(const char *s);       /* permanent copy in game memory */

/* Common */
extern FILE *LOG_FILE;                   /* xibalba-log.txt */
void log_msg(const char *fmt, ...);
void fatal(const char *fmt, ...);    /* prints the message, exits */
extern char GAME_DIR[1024];        /* ASSETS folder (no trailing /) */
#endif
