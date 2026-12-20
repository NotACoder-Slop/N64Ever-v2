/**
 * @file cart_load.c
 * @brief Cart loading functions, on the reference launch API (launch.h).
 * @ingroup menu
 */

#include <string.h>
#include <libdragon.h>
#include "cart_load.h"
#include "path.h"
#include "bgm.h"

/* Card-relative path ("ROMS/x.z64") from a browser path ("sd:/ROMS/x.z64"). */
static const char *card_relative (const char *path) {
    if (strncmp(path, "sd:/", 4) == 0) return path + 4;
    while (*path == '/') path++;
    return path;
}

/* Adapt the reference progress (KiB) to the menu's 0.0-1.0 callback. */
typedef struct {
    cart_load_progress_t progress;
} cart_load_bridge_t;

static void launch_progress (uint32_t loaded_kib, uint32_t total_kib, void *context) {
    cart_load_bridge_t *bridge = context;
    if (bridge->progress == NULL) return;
    float fraction = (total_kib > 0) ? ((float) loaded_kib / (float) total_kib) : 1.0f;
    bridge->progress(fraction);
}

static cart_load_err_t run_launch (menu_t *menu, const char *relative_path, cart_load_progress_t progress) {
    /* Stop background music before the game loads, as the reference does in ui.c launch_from_card. */
    bgm_stop();
    menu->flashcart_err = launch_prepare(relative_path);
    if (menu->flashcart_err != SM_LAUNCH_OK) {
        return CART_LOAD_ERR_ROM_LOAD_FAIL;
    }

    cart_load_bridge_t bridge = { progress };
    /* launch_rom() boots the game and only returns if the cartridge refused the hand-off. */
    menu->flashcart_err = launch_rom(launch_progress, &bridge);
    if (menu->flashcart_err == SM_LAUNCH_OK) {
        return CART_LOAD_OK;
    }
    return CART_LOAD_ERR_ROM_LOAD_FAIL;
}

/**
 * @brief Convert the cart load error code to a human-readable message.
 */
char *cart_load_convert_error_message (cart_load_err_t err) {
    switch (err) {
        case CART_LOAD_OK: return "Cart load OK";
        case CART_LOAD_ERR_ROM_LOAD_FAIL: return "Error occured during ROM loading";
        case CART_LOAD_ERR_SAVE_LOAD_FAIL: return "Error occured during save loading";
        case CART_LOAD_ERR_BOOT_MODE_FAIL: return "Error occured during boot mode setting";
        case CART_LOAD_ERR_64DD_PRESENT: return "64DD accessory is connected to the N64";
        case CART_LOAD_ERR_64DD_IPL_NOT_FOUND: return "Required 64DD IPL file was not found";
        case CART_LOAD_ERR_64DD_IPL_LOAD_FAIL: return "Error occurred during 64DD IPL loading";
        case CART_LOAD_ERR_64DD_DISK_LOAD_FAIL: return "Error occurred during 64DD disk loading";
        case CART_LOAD_ERR_EMU_NOT_FOUND: return "Required emulator file was not found";
        case CART_LOAD_ERR_EMU_LOAD_FAIL: return "Error occurred during emulator ROM loading";
        case CART_LOAD_ERR_EMU_ROM_LOAD_FAIL: return "Error occurred during emulated ROM loading";
        case CART_LOAD_ERR_CREATE_SAVES_SUBDIR_FAIL: return "Couldn't create ED64 SAVE folder";
        case CART_LOAD_ERR_EXP_PAK_NOT_FOUND: return "Mandatory Expansion Pak accessory was not found";
        case CART_LOAD_ERR_FUNCTION_NOT_SUPPORTED: return "Your flashcart doesn't support required functionality";
        default: return "Unknown error [CART_LOAD]";
    }
}

/**
 * @brief Load an N64 ROM and its save (the reference launch does the save step).
 */
cart_load_err_t cart_load_n64_rom_and_save (menu_t *menu, cart_load_progress_t progress) {
    return run_launch(menu, card_relative(path_get(menu->load.rom_path)), progress);
}

/**
 * @brief Load the 64DD disk. The reference launch attaches the disk and its IPL.
 */
cart_load_err_t cart_load_64dd_ipl_and_disks (menu_t *menu, cart_load_progress_t progress) {
    return run_launch(menu, card_relative(path_get(menu->load.disk_slots.primary.disk_path)), progress);
}

/**
 * @brief Load an emulator and its ROM through the reference launch (emu cores on the card).
 */
cart_load_err_t cart_load_emulator (menu_t *menu, cart_load_emu_type_t emu_type, cart_load_progress_t progress) {
    (void) emu_type;
    path_t *path = path_clone_push(menu->browser.directory, menu->browser.entry->name);
    cart_load_err_t err = run_launch(menu, card_relative(path_get(path)), progress);
    path_free(path);
    return err;
}
