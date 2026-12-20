/* Per-game choices made on the card screen, kept in one file on the card:
     up / down   -> save slot 1..9 (slot 1 = stock file name)
     C left/right -> save type override (0 = use the game's own type)
   Stored as ED64/SLOTS.TXT, one game per line: <rom file name> TAB <slot> TAB <type>.
   Lines written by the earlier version (no type column) still load. */
#ifndef SM_SAVE_SLOTS_H
#define SM_SAVE_SLOTS_H

#include <stdbool.h>

#define SM_SLOT_MAX 9u
#define SM_SLOT_PATH "sd:/ED64/SLOTS.TXT"
/* Override values: 0 = no override, 1..7 = save type 0..6 plus one. */
#define SM_TYPE_OVERRIDE_CYCLE 8u

unsigned sm_slot_get(const char *rom_path);
bool sm_slot_set(const char *rom_path, unsigned slot);
unsigned sm_type_get(const char *rom_path);
bool sm_type_set(const char *rom_path, unsigned value);

#endif
