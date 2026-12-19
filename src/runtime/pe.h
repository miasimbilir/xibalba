/* Loads the PE image into game memory (at its base address). */
#ifndef PIT_PE_H
#define PIT_PE_H
#include <stdint.h>
#include <stddef.h>
void pe_load(const uint8_t *exe, size_t size);
void core_init(const uint8_t *exe, size_t size);
#endif
