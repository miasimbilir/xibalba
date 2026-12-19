/* Preparation: builds {data}/game from the player's CD copy (prepare.c). */
#ifndef PIT_PREPARE_H
#define PIT_PREPARE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
int  prepare_command(int argc, char **argv);          /* -1 if no --prepare/--identify; otherwise the exit code */
int  prepare_run(const char *game, char *reason, size_t reason_size);   /* 0 ok, 3 wrong input, 4 write error */
bool game_is_ready(void);
const char *data_dir(void);              /* {data}: RECOMPLAUNCHER_DATA or recompdata next to the exe */
extern void (*prepare_progress_cb)(double fraction, const char *message);   /* NULL: prints "progress" to stdout */
void sha256_hex(const uint8_t *d, size_t n, char out[65]);
#endif
