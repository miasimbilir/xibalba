/* x86 (32-bit) runner: executes every "form" on the real CPU. Prologue/epilogue are in MASM (forms32.asm). */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "common.h"
extern uint32_t ftab[];   /* {entry, core start, core end} * n */
extern uint32_t fcount;

static void *alloc_window(void) {
    void *p = VirtualAlloc((void *)0x08000000, 0x10000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (p != (void *)0x08000000) { fprintf(stderr, "0x08000000 could not be allocated\n"); exit(2); }
    return p;
}
static LONG CALLBACK on_first_chance(EXCEPTION_POINTERS *e);
static LONG WINAPI on_unhandled(EXCEPTION_POINTERS *e) {
    fprintf(stderr, "EXCEPTION %08lx address %p\n", e->ExceptionRecord->ExceptionCode, e->ExceptionRecord->ExceptionAddress); return EXCEPTION_EXECUTE_HANDLER;
}
static LONG CALLBACK on_first_chance(EXCEPTION_POINTERS *e) {
    fprintf(stderr, "FIRST-CHANCE EXCEPTION %08lx address %p eax=%08lx ecx=%08lx esp=%08lx\n", e->ExceptionRecord->ExceptionCode, e->ExceptionRecord->ExceptionAddress, e->ContextRecord->Eax, e->ContextRecord->Ecx, e->ContextRecord->Esp); return EXCEPTION_CONTINUE_SEARCH;
}
int main(int argc, char **argv) {
    SetUnhandledExceptionFilter(on_unhandled);
    AddVectoredExceptionHandler(1, (PVECTORED_EXCEPTION_HANDLER)on_first_chance);
    if (argc < 4) return 2;
    alloc_window();
    if (!strcmp(argv[1], "dump")) {
        FILE *f = fopen(argv[2], "wb");
        fwrite(&fcount, 4, 1, f);
        for (uint32_t i = 0; i < fcount; i++) {
            uint32_t b = ftab[3 * i + 1], e = ftab[3 * i + 2], n = e - b;
            fwrite(&b, 4, 1, f); fwrite(&n, 4, 1, f); fwrite((void *)b, 1, n, f);
        }
        fclose(f); return 0;
    }
    FILE *fi = fopen(argv[2], "rb"), *fo = fopen(argv[3], "wb");
    if (!fi || !fo) return 2;
    setvbuf(fo, NULL, _IONBF, 0);
    Case v; uint8_t *B = (uint8_t *)0x08000000;
    while (fread(&v, sizeof v, 1, fi) == 1) {
        Result s; memset(&s, 0, sizeof s);
        memset(B, 0, 0x4000);
        memcpy(B + 0x00, v.reg, 32); memcpy(B + 0x20, &v.efl, 4); memcpy(B + 0x24, &v.fcw, 4); memcpy(B + 0x28, v.st, 32);
        memcpy(B + 0x1000, v.m1, 64); memcpy(B + 0x2f80, v.m2, 192);
        void (*fn)(void) = (void (*)(void))ftab[3 * v.form];
        s.ok = 1;
        __try { fn(); } __except (EXCEPTION_EXECUTE_HANDLER) { s.ok = 0; }
        memcpy(s.reg, B + 0x100, 32); memcpy(&s.efl, B + 0x120, 4); memcpy(&s.fsw, B + 0x124, 4); memcpy(&s.fcw, B + 0x128, 4);
        memcpy(s.st, B + 0x130, 32); memcpy(s.m1, B + 0x1000, 64); memcpy(s.m2, B + 0x2f80, 192); memcpy(s.cc, B + 0xf00, 16);
        fwrite(&s, sizeof s, 1, fo);
    }
    fclose(fo); return 0;
}
