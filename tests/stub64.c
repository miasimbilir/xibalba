/* Dependencies of cpu.c: the real game tables do not exist in the tests. */
#include "../src/runtime/api.h"
#include "../src/runtime/tables.h"
const Chunk CHUNKS[] = {{0, 0, 0}};
const int CHUNK_COUNT = 0;
const Import IMPORTS[] = {{0, 0, 0}};
const int IMPORT_COUNT = 0;
const char EXE_SHA256[] = "";
const uint32_t ENTRY_POINT = 0;
const ApiEntry API_KERNEL32[] = {{0}}, API_USER32[] = {{0}}, API_GDI32[] = {{0}}, API_WINMM[] = {{0}}, API_ADVAPI32[] = {{0}},
               API_COMCTL32[] = {{0}}, API_WAIL32[] = {{0}}, API_DISPDIB[] = {{0}};
char GAME_DIR[1024];
void port_out_compat(uint32_t port, uint32_t v, int sz) { (void)port; (void)v; (void)sz; }
uint32_t port_in_compat(uint32_t port, int sz) { (void)port; (void)sz; return 0; }
void pe_load(const unsigned char *exe, size_t size) { (void)exe; (void)size; }
void fatal_message_box(const char *text) { (void)text; }
