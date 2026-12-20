#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <fatfs/ff.h>
#include <libdragon.h>

#include "utils/fs.h"
#include "utils/utils.h"

#include "../flashcart_utils.h"
#include "ed64_vseries_ll.h"
#include "ed64_vseries.h"

typedef enum {
    ED64_V1_0 = 110,
    ED64_V2_0 = 320,
    ED64_V2_5 = 325,
    ED64_V3_0 = 330,
} ed64_vseries_device_variant_t;

/* ED64 save location base address  */
#define SRAM_ADDRESS (0xA8000000)

/* EverDrive 2.x (2.5) save hardware. Register map and key sequence follow the
   working EverDrive 2.5 OS (flashcart_ed2.c): the registers are unlocked with
   ED2_KEY, the save-type bits are written, SDRAM is switched on, and the
   registers are locked again. Battery-backed saves sit at the top of cart SDRAM. */
#define ED2_BASE_REG     (0x08040000u)
#define ED2_CFG_REG      (ED2_BASE_REG + 0x00u)
#define ED2_KEY_REG      (ED2_BASE_REG + 0x20u)
#define ED2_SAV_CFG_REG  (ED2_BASE_REG + 0x24u)
#define ED2_KEY          (0x1234u)
#define ED2_CFG_SDRAM_ON (1u << 0)
#define ED2_SAV_EEP_ON   (1u << 0)
#define ED2_SAV_SRM_ON   (1u << 1)
#define ED2_SAV_EEP_SIZE (1u << 2)
#define ED2_SAV_SRM_SIZE (1u << 3)
#define ED2_CART_PHYS    (0x10000000u)

/* State for this load: set by load_rom and set_save_type. */
static size_t loaded_rom_size = 0;
static flashcart_save_type_t current_save_type = FLASHCART_SAVE_TYPE_NONE;
static bool save_disabled = false;
/* ED64 ROM location base address  */
#define ROM_ADDRESS  (0xB0000000)

static flashcart_firmware_version_t ed64_vseries_get_firmware_version (void) {
    flashcart_firmware_version_t version_info;
    // FIXME: get version from ll
    version_info.major = 1;
    version_info.minor = 1;
    version_info.revision = 0;

    //ed64_ll_get_version(&version_info.major, &version_info.minor, &version_info.revision);

    return version_info;
}

static void ed2_flush_pending_save (void);

static flashcart_err_t ed64_vseries_init (void) {
    ed2_flush_pending_save();
    return FLASHCART_OK;
}

static flashcart_err_t ed64_vseries_deinit (void) {
    return FLASHCART_OK;
}

static ed64_vseries_device_variant_t get_cart_model() {
    ed64_vseries_device_variant_t variant = ED64_V1_0; // FIXME: check cart model from ll for better feature handling.
    return variant;
}

static bool ed64_vseries_has_feature (flashcart_features_t feature) {
    bool is_model_v3 = (get_cart_model() == ED64_V3_0); 
    switch (feature) {
        case FLASHCART_FEATURE_RTC: return is_model_v3 ? true : false;
        case FLASHCART_FEATURE_USB: return is_model_v3 ? true : false;
        case FLASHCART_FEATURE_AUTO_CIC: return is_model_v3 ? true : false;
        default: return false;
    }
}

static flashcart_err_t ed64_vseries_load_rom (char *rom_path, flashcart_progress_callback_t *progress) {
    FIL fil;
    UINT br;

    if (f_open(&fil, strip_fs_prefix(rom_path), FA_READ) != FR_OK) {
        return FLASHCART_ERR_LOAD;
    }

    fatfs_fix_file_size(&fil);

    size_t rom_size = f_size(&fil);
    loaded_rom_size = rom_size;

    if (rom_size > MiB(64)) {
        f_close(&fil);
        return FLASHCART_ERR_LOAD;
    }

    size_t sdram_size = rom_size; // (MiB(64) - KiB(128));

    size_t chunk_size = KiB(128);
    for (unsigned int offset = 0; offset < sdram_size; offset += chunk_size) {
        size_t block_size = MIN(sdram_size - offset, chunk_size);
        if (f_read(&fil, (void *) (ROM_ADDRESS + offset), block_size, &br) != FR_OK) {
            f_close(&fil);
            return FLASHCART_ERR_LOAD;
        }
        if (progress) {
            progress(f_tell(&fil) / (float) (f_size(&fil)));
        }
    }
    if (f_tell(&fil) != sdram_size) {
        f_close(&fil);
        return FLASHCART_ERR_LOAD;
    }

    if (f_close(&fil) != FR_OK) {
        return FLASHCART_ERR_LOAD;
    }

    return FLASHCART_OK;
}

static flashcart_err_t ed64_vseries_load_file (char *file_path, uint32_t rom_offset, uint32_t file_offset) {
    FIL fil;
    UINT br;

    if (f_open(&fil, strip_fs_prefix(file_path), FA_READ) != FR_OK) {
        return FLASHCART_ERR_LOAD;
    }

    fatfs_fix_file_size(&fil);

    size_t file_size = f_size(&fil) - file_offset;

    if (file_size > (MiB(64) - rom_offset)) {
        f_close(&fil);
        return FLASHCART_ERR_ARGS;
    }

    if (f_lseek(&fil, file_offset) != FR_OK) {
        f_close(&fil);
        return FLASHCART_ERR_LOAD;
    }

    if (f_read(&fil, (void *) (ROM_ADDRESS + rom_offset), file_size, &br) != FR_OK) {
        f_close(&fil);
        return FLASHCART_ERR_LOAD;
    }
    if (br != file_size) {
        f_close(&fil);
        return FLASHCART_ERR_LOAD;
    }

    if (f_close(&fil) != FR_OK) {
        return FLASHCART_ERR_LOAD;
    }

    return FLASHCART_OK;
}

/* Bits for ED2_SAV_CFG_REG, per the working 2.5 OS. 96 KiB SRAM and
   FlashRAM PKST2 have no 2.x encoding, so those boot with save hardware off. */
static bool ed2_save_bits (flashcart_save_type_t type, uint32_t *bits) {
    switch (type) {
        case FLASHCART_SAVE_TYPE_NONE:
            *bits = 0;
            return true;
        case FLASHCART_SAVE_TYPE_EEPROM_4KBIT:
            *bits = ED2_SAV_EEP_ON;
            return true;
        case FLASHCART_SAVE_TYPE_EEPROM_16KBIT:
            *bits = ED2_SAV_EEP_ON | ED2_SAV_EEP_SIZE;
            return true;
        case FLASHCART_SAVE_TYPE_SRAM_256KBIT:
            *bits = ED2_SAV_SRM_ON;
            return true;
        case FLASHCART_SAVE_TYPE_SRAM_1MBIT:
            *bits = ED2_SAV_SRM_ON | ED2_SAV_SRM_SIZE;
            return true;
        case FLASHCART_SAVE_TYPE_FLASHRAM_1MBIT:
            *bits = ED2_SAV_SRM_SIZE;
            return true;
        default:
            return false;
    }
}

/* Bytes of save memory, matching SAVE_SIZE above. */
static size_t ed2_save_bytes (flashcart_save_type_t type) {
    switch (type) {
        case FLASHCART_SAVE_TYPE_EEPROM_4KBIT:   return 512;
        case FLASHCART_SAVE_TYPE_EEPROM_16KBIT:  return KiB(2);
        case FLASHCART_SAVE_TYPE_SRAM_256KBIT:   return KiB(32);
        case FLASHCART_SAVE_TYPE_SRAM_1MBIT:     return KiB(128);
        case FLASHCART_SAVE_TYPE_FLASHRAM_1MBIT: return KiB(128);
        default:                                 return 0;
    }
}

static bool ed2_is_eeprom (flashcart_save_type_t type) {
    return (type == FLASHCART_SAVE_TYPE_EEPROM_4KBIT) || (type == FLASHCART_SAVE_TYPE_EEPROM_16KBIT);
}

/* Top of cart SDRAM that the save uses; the ROM must stay below it. 0 for EEPROM. */
static size_t ed2_save_reserve (flashcart_save_type_t type) {
    switch (type) {
        case FLASHCART_SAVE_TYPE_SRAM_256KBIT:   return KiB(32);
        case FLASHCART_SAVE_TYPE_SRAM_1MBIT:     return KiB(128);
        case FLASHCART_SAVE_TYPE_FLASHRAM_1MBIT: return KiB(128);
        default:                                 return 0;
    }
}

static uint32_t ed2_save_phys (flashcart_save_type_t type) {
    return ED2_CART_PHYS + (uint32_t) (MiB(64) - ed2_save_reserve(type));
}

static void ed2_reg_write (uint32_t reg, uint32_t value) {
    io_write(reg, value);
}

static uint32_t ed2_reg_read (uint32_t reg) {
    return io_read(reg);
}

/* Unlock, set the save-type bits, SDRAM on, lock again. Same as the working 2.5 OS. */
static void ed2_apply_save_bits (uint32_t bits) {
    ed2_reg_write(ED2_KEY_REG, ED2_KEY);
    ed2_reg_write(ED2_SAV_CFG_REG, bits);
    ed2_reg_write(ED2_CFG_REG, ED2_CFG_SDRAM_ON);
    ed2_reg_write(ED2_KEY_REG, 0);
    (void) ed2_reg_read(ED2_CFG_REG);
}

static bool ed2_eeprom_ready (void) {
    for (int attempt = 0; attempt < 10; attempt++) {
        if (eeprom_present() != EEPROM_NONE) {
            return true;
        }
        wait_ms(2);
    }
    return false;
}

static flashcart_err_t ed2_write_save_to_cart (flashcart_save_type_t type, const uint8_t *buf, size_t size) {
    if (ed2_is_eeprom(type)) {
        if (!ed2_eeprom_ready()) {
            return FLASHCART_ERR_LOAD;
        }
        eeprom_write_bytes(buf, 0, size);
        return FLASHCART_OK;
    }
    data_cache_hit_writeback(buf, size);
    dma_write_raw_async(buf, ed2_save_phys(type), size);
    dma_wait();
    return FLASHCART_OK;
}

/* ---- Write-back: the game's save goes back to the SD card -------------------
   Arming (load_save): record which save is on the cart in
   ED64/sysdata/pending_save.dat, as "<type>" then "<save path>".
   Flushing (init, at menu startup, before anything else touches the card):
   if that record exists, read the cart's save memory and write it to the save
   path. A blank cart (all 0xFF or all 0x00, e.g. after a power cycle) is never
   written over a save. The record is removed only after a successful write. */
#define ED2_PENDING_DIR   "sd:/ED64/sysdata"
#define ED2_PENDING_FILE  "sd:/ED64/sysdata/pending_save.dat"

static void ed2_arm_writeback (char *save_path) {
    FIL fil;
    UINT bw = 0;
    char line[16];

    f_mkdir("sd:/ED64");
    f_mkdir(ED2_PENDING_DIR);
    if (f_open(&fil, strip_fs_prefix(ED2_PENDING_FILE), FA_WRITE | FA_CREATE_ALWAYS) != FR_OK) {
        debugf("[SAVE] could not record pending save; in-game saves will not write back\n");
        return;
    }
    int n = snprintf(line, sizeof(line), "%d\n", (int) current_save_type);
    f_write(&fil, line, (UINT) n, &bw);
    f_write(&fil, save_path, (UINT) strlen(save_path), &bw);
    f_write(&fil, "\n", 1, &bw);
    f_close(&fil);
}

static bool ed2_buffer_is_blank (const uint8_t *buf, size_t size) {
    bool all_ff = true;
    bool all_00 = true;
    for (size_t i = 0; i < size; i++) {
        if (buf[i] != 0xFF) all_ff = false;
        if (buf[i] != 0x00) all_00 = false;
        if (!all_ff && !all_00) return false;
    }
    return true;
}

static void ed2_flush_pending_save (void) {
    FIL fil;
    UINT br = 0;
    char text[256];
    char save_path[200];
    int type_num = -1;
    flashcart_save_type_t type;
    size_t size;
    uint8_t *buf;
    uint32_t bits = 0;

    if (f_open(&fil, strip_fs_prefix(ED2_PENDING_FILE), FA_READ) != FR_OK) {
        return; /* nothing pending */
    }
    if (f_read(&fil, text, sizeof(text) - 1, &br) != FR_OK) {
        f_close(&fil);
        return;
    }
    f_close(&fil);
    text[br] = '\0';

    if (sscanf(text, "%d\n%199[^\n]", &type_num, save_path) != 2) {
        f_unlink(strip_fs_prefix(ED2_PENDING_FILE));
        return;
    }
    type = (flashcart_save_type_t) type_num;
    size = ed2_save_bytes(type);
    if ((size == 0) || !ed2_save_bits(type, &bits)) {
        f_unlink(strip_fs_prefix(ED2_PENDING_FILE));
        return;
    }

    buf = malloc(size);
    if (buf == NULL) {
        return; /* keep the record; try again next menu start */
    }

    /* FlashRAM is read back with the SRM128K bits, as the working 2.5 OS does. */
    uint32_t transfer_bits = bits;
    if (type == FLASHCART_SAVE_TYPE_FLASHRAM_1MBIT) {
        transfer_bits = ED2_SAV_SRM_ON | ED2_SAV_SRM_SIZE;
    }
    ed2_apply_save_bits(transfer_bits);

    if (ed2_is_eeprom(type)) {
        if (!ed2_eeprom_ready()) {
            free(buf);
            return;
        }
        eeprom_read_bytes(buf, 0, size);
    } else {
        dma_read_raw_async(buf, ed2_save_phys(type), size);
        dma_wait();
        data_cache_hit_invalidate(buf, size);
    }

    if (!ed2_buffer_is_blank(buf, size)) {
        FIL out;
        UINT bw = 0;
        if (f_open(&out, strip_fs_prefix(save_path), FA_WRITE | FA_CREATE_ALWAYS) == FR_OK) {
            if ((f_write(&out, buf, size, &bw) == FR_OK) && (bw == size)) {
                f_close(&out);
                f_unlink(strip_fs_prefix(ED2_PENDING_FILE));
            } else {
                f_close(&out);
            }
        }
    } else {
        f_unlink(strip_fs_prefix(ED2_PENDING_FILE));
    }
    free(buf);
}

static flashcart_err_t ed64_vseries_load_save (char *save_path) {
    FIL fil;
    UINT br = 0;
    size_t size = ed2_save_bytes(current_save_type);
    uint8_t *buf;
    flashcart_err_t err = FLASHCART_OK;

    if (save_disabled || (size == 0)) {
        return FLASHCART_OK;
    }

    /* A failed restore must not stop the game from starting. The game still runs
       without its save, and nothing is armed for write-back. */
    buf = malloc(size);
    if (buf == NULL) {
        debugf("[SAVE] restore skipped: out of memory\n");
        return FLASHCART_OK;
    }

    if (f_open(&fil, strip_fs_prefix(save_path), FA_READ) != FR_OK) {
        free(buf);
        debugf("[SAVE] restore skipped: cannot open %s\n", save_path);
        return FLASHCART_OK;
    }
    if (((size_t) f_size(&fil) != size) || (f_read(&fil, buf, size, &br) != FR_OK) || (br != size)) {
        err = FLASHCART_ERR_LOAD;
    }
    f_close(&fil);

    if (err == FLASHCART_OK) {
        err = ed2_write_save_to_cart(current_save_type, buf, size);
    }
    free(buf);
    if (err != FLASHCART_OK) {
        debugf("[SAVE] restore skipped: save could not be put on the cart\n");
        return FLASHCART_OK;
    }
    ed2_arm_writeback(save_path);
    return FLASHCART_OK;
}

static flashcart_err_t ed64_vseries_set_save_type (flashcart_save_type_t save_type) {
    uint32_t bits = 0;

    current_save_type = save_type;
    save_disabled = false;

    if (!ed2_save_bits(save_type, &bits)) {
        debugf("[SAVE] save type %d has no 2.x setting; save disabled\n", (int) save_type);
        save_disabled = true;
        bits = 0;
    } else if ((ed2_save_reserve(save_type) != 0) && (loaded_rom_size > (MiB(64) - ed2_save_reserve(save_type)))) {
        /* The ROM fills the space this save lives in; boot without save hardware rather than overlap it. */
        debugf("[SAVE] ROM too large to leave room for its save; save disabled\n");
        save_disabled = true;
        bits = 0;
    }

    ed2_apply_save_bits(bits);
    return FLASHCART_OK;
}

static flashcart_t flashcart_ed64_vseries = {
    .init = ed64_vseries_init,
    .deinit = ed64_vseries_deinit,
    .has_feature = ed64_vseries_has_feature,
    .get_firmware_version = ed64_vseries_get_firmware_version,
    .load_rom = ed64_vseries_load_rom,
    .load_file = ed64_vseries_load_file,
    .load_save = ed64_vseries_load_save,
    .load_64dd_ipl = NULL,
    .load_64dd_disk = NULL,
    .load_64dd_disks = NULL,
    .set_save_type = ed64_vseries_set_save_type,
    .set_save_writeback = NULL,
    .set_next_boot_mode = NULL,
};


flashcart_t *ed64_vseries_get_flashcart (void) {
    return &flashcart_ed64_vseries;
}
