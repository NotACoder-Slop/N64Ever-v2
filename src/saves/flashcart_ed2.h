/* SPDX-License-Identifier: AGPL-3.0-only */
#ifndef SLEEKMENU_FLASHCART_ED2_H
#define SLEEKMENU_FLASHCART_ED2_H
#include "save_io.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __mips__
/* Save memory on the 2.x cart, used by save_io when the 2.x backend is active.
   Returns SM_SAVE_IO_OK or SM_SAVE_IO_HARDWARE (EEPROM did not answer). */
sm_save_io_result_t sm_ed2_save_read(sm_save_type_t type, void *dst, size_t size);
sm_save_io_result_t sm_ed2_save_write(sm_save_type_t type, const void *src, size_t size);
#endif
#endif
