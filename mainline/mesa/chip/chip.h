/* SPDX-License-Identifier: MIT */
/* The graphics chip SUGILITE as a program. It does what docs/graphics-chip.md says, and calls everything an error that Sony's libraries were not seen doing. */
#ifndef CHIP_H
#define CHIP_H
#include <stdbool.h>
#include <stdint.h>

struct chip;
/* Gives the memory at an address of the chip, or NULL if there is none */
typedef void *(*chip_memory)(void *data, uint32_t address, uint32_t size);

struct chip *chip_new(chip_memory memory, void *data);
/* All return the number of errors. The first ones are printed. */
int chip_fill(struct chip *c, uint32_t start, uint32_t end, uint32_t value, uint32_t control);
int chip_copy(struct chip *c, uint32_t from, uint32_t to, uint32_t size_to, uint32_t size_from, uint32_t config, uint32_t length, uint32_t gap_from, uint32_t gap_to);
int chip_draw(struct chip *c, uint32_t address, uint32_t entries);
/* What a register holds after the last job */
uint32_t chip_register(const struct chip *c, unsigned number);

#endif
