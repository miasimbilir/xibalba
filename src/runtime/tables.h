/* Interface of the tables produced by the translator (gen/tables.c). */
#ifndef PIT_TABLES_H
#define PIT_TABLES_H
#include "cpu.h"
typedef struct { uint32_t start, end; chunk_fn fn; } Chunk;
typedef struct { uint32_t iat; const char *dll, *name; } Import;
extern const Chunk CHUNKS[];
extern const int CHUNK_COUNT;
extern const Import IMPORTS[];
extern const int IMPORT_COUNT;
extern const char EXE_SHA256[];
extern const uint32_t ENTRY_POINT;
#endif
