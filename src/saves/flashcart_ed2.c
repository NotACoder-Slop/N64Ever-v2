/* EverDrive-64 2.x backend (2.5 and the ED64P clone).

   Same SD -> SDRAM load as the X-series, through libcart's 2.x path
   (cart_card_rd_cart with cart_type == CART_ED). Only the boot handoff differs:
   the 2.x registers are unlocked, the save-type bits are written, SDRAM is
   switched on, and the registers are locked again before the jump. */

#include "flashcart.h"
#include "launch.h"
#include "rom_boot.h"
#include "rom_load.h"
#include "save_sync.h"
#include "save_io.h"
#include "flashcart_ed2.h"
#include <libdragon.h>
#include "ff.h"
#include "cart.h"
#include <stdio.h>
#include <string.h>

#ifdef __mips__

/* Register map from libcart's 2.x section (src/libcart/cart.c, ED_BASE_REG). */
#define ED2_BASE_REG    0x08040000u
#define ED2_CFG_REG     (ED2_BASE_REG + 0x00u)
#define ED2_KEY_REG     (ED2_BASE_REG + 0x20u)
#define ED2_SAV_CFG_REG (ED2_BASE_REG + 0x24u)
#define ED2_KEY         0x1234u
#define ED2_CFG_SDRAM_ON (1u << 0)
#define ED2_SAV_EEP_ON   (1u << 0)
#define ED2_SAV_SRM_ON   (1u << 1)
#define ED2_SAV_EEP_SIZE (1u << 2)
#define ED2_SAV_SRM_SIZE (1u << 3)

static sm_save_type_t pending_save_type = SM_SAVE_OFF;
static unsigned pending_config = 0;

/* 32-bit PI register access, the same way libcart reaches the 2.x registers. */
static void ed2_reg_write(uint32_t reg, uint32_t value) { io_write(reg, value); }
static uint32_t ed2_reg_read(uint32_t reg) { return io_read(reg); }

/* Bits for ED2_SAV_CFG_REG, per krikzz's evd_setSaveType(). 96K has no 2.x
   encoding, so it is refused rather than guessed. */
static bool ed2_save_bits(sm_save_type_t type, uint32_t *bits) {
    switch (type) {
    case SM_SAVE_OFF:    *bits = 0; return true;
    case SM_SAVE_EEP4K:  *bits = ED2_SAV_EEP_ON; return true;
    case SM_SAVE_EEP16K: *bits = ED2_SAV_EEP_ON | ED2_SAV_EEP_SIZE; return true;
    case SM_SAVE_SRM32K: *bits = ED2_SAV_SRM_ON; return true;
    case SM_SAVE_SRM128K:*bits = ED2_SAV_SRM_ON | ED2_SAV_SRM_SIZE; return true;
    case SM_SAVE_FLASH:  *bits = ED2_SAV_SRM_SIZE; return true;
    default:             return false;
    }
}

static bool ed2_init(char *error, size_t error_size) {
    if (!debug_init_sdfs("sd:/", -1)) {
        if (error && error_size) snprintf(error, error_size, "SD unavailable; library not loaded");
        return false;
    }
    if (cart_type != CART_ED) {
        if (error && error_size) snprintf(error, error_size, "Not an EverDrive 2.x cartridge");
        return false;
    }
    return true;
}

static void ed2_flush(sm_save_sync_report_t *report) {
    /* Same ED64/gamedata writeback as the X-series, through the save hardware
       below. Runs at menu startup, so the cart's save is copied to the card. */
    sm_save_sync_flush(report);
}

/* FatFs is mounted as its default logical volume by debug_init_sdfs. Its
   native f_open API cannot consume the stdio adapter's "sd:/" prefix. */
static const char *fatfs_relative_path(const char *sdfs_path) {
    static const char prefix[] = "sd:/";
    return !strncmp(sdfs_path, prefix, sizeof(prefix) - 1) ? sdfs_path + sizeof(prefix) - 1 : NULL;
}

static sm_flashcart_load_t ed2_load(const char *sd_path, uint32_t bytes, bool byteswap,
    bool verify, sm_flashcart_progress_cb progress, void *context,
    char *status, size_t status_size) {
    FIL file;
    sm_load_report_t report;
    const char *relative = fatfs_relative_path(sd_path);

    if (!relative) {
        if (status && status_size) snprintf(status, status_size, "Could not open the ROM");
        return SM_FLASHCART_LOAD_IO_ERROR;
    }
    if (f_open(&file, relative, FA_READ | FA_OPEN_EXISTING) != FR_OK) {
        if (status && status_size) snprintf(status, status_size, "Could not open the ROM");
        return SM_FLASHCART_LOAD_IO_ERROR;
    }
    if (file.obj.objsize != bytes) {
        f_close(&file);
        if (status && status_size) snprintf(status, status_size, "ROM size changed on the card");
        return SM_FLASHCART_LOAD_MISMATCH;
    }
    sm_cart_image_overwritten();
    sm_load_step_t step = sm_rom_load(&file, bytes, byteswap, verify, progress, context, &report);
    f_close(&file);
    if (step == SM_LOAD_OK) {
        if (status && status_size) snprintf(status, status_size, "Loaded");
        return SM_FLASHCART_LOAD_OK;
    }
    if (status && status_size) sm_load_format(&report, status, status_size);
    return SM_FLASHCART_LOAD_IO_ERROR;
}

static bool ed2_arm_save(const char *sd_path, const uint8_t *header, sm_save_type_t type,
    unsigned config, sm_save_sync_report_t *report) {
    uint32_t bits;
    if (!ed2_save_bits(type, &bits)) {
        if (report) memset(report, 0, sizeof *report);
        return false;
    }
    pending_save_type = type;
    pending_config = config;
    /* Restores the card's save into the cart before the game starts. */
    return sm_save_sync_arm(sd_path, header, type, report);
}

/* Runs at the point of no return, just before the jump. */
static void ed2_point_of_no_return(void) {
    uint32_t bits = 0;
    ed2_save_bits(pending_save_type, &bits);
    ed2_reg_write(ED2_KEY_REG, ED2_KEY);
    ed2_reg_write(ED2_SAV_CFG_REG, bits);
    ed2_reg_write(ED2_CFG_REG, ED2_CFG_SDRAM_ON);
    ed2_reg_write(ED2_KEY_REG, 0);
    (void)ed2_reg_read(ED2_CFG_REG);
}

static bool ed2_boot(sm_save_type_t type, unsigned config, bool from_disk, const uint32_t *cheats,
    char *status, size_t status_size) {
    uint32_t bits;
    if (from_disk) {
        if (status && status_size) snprintf(status, status_size, "64DD disks need an EverDrive-64 Pro");
        return false;
    }
    if (!ed2_save_bits(type, &bits)) {
        if (status && status_size) snprintf(status, status_size, "This save type is not supported on 2.x");
        return false;
    }
    pending_save_type = type;
    pending_config = config;
    sm_rom_boot(ed2_point_of_no_return, false, cheats);
    return true; /* not reached */
}

static bool ed2_read_rom(uint32_t offset, void *dst, uint32_t bytes) {
    dma_read(dst, SM_LOAD_CART_PHYS + offset, bytes);
    return true;
}

/* Save memory on 2.x. Battery-less EEPROM lives in the FPGA and answers the
   joybus only once SAV_CFG says so; SRAM and FlashRAM sit at the end of cart
   SDRAM (libcart ed_init: 1M/FlashRAM reserves 128 KiB, 256K SRAM 32 KiB). */
#define ED2_SRAM_BASE_128K_RESERVE 0x20000u
#define ED2_SRAM_BASE_32K   (0x4000000u - 0x8000u)
#define ED2_SRAM_BASE_128K  (0x4000000u - 0x20000u)

static uint32_t ed2_sram_offset(sm_save_type_t type) {
    return (type == SM_SAVE_SRM128K || type == SM_SAVE_FLASH) ? ED2_SRAM_BASE_128K : ED2_SRAM_BASE_32K;
}

static bool ed2_eeprom_ready(void) {
    for (int attempt = 0; attempt < 10; attempt++) {
        if (eeprom_present() != EEPROM_NONE) return true;
        wait_ms(2);
    }
    return false;
}

static void ed2_apply_save_type(sm_save_type_t type) {
    uint32_t bits = 0;
    ed2_save_bits(type, &bits);
    ed2_reg_write(ED2_SAV_CFG_REG, bits);
}

sm_save_io_result_t sm_ed2_save_read(sm_save_type_t type, void *dst, size_t size) {
    if (!dst || !size || size != sm_save_bytes(type)) return SM_SAVE_IO_NO_SAVE;
    ed2_apply_save_type(type);
    if (type == SM_SAVE_EEP4K || type == SM_SAVE_EEP16K) {
        if (!ed2_eeprom_ready()) return SM_SAVE_IO_HARDWARE;
        eeprom_read_bytes(dst, 0, size);
        return SM_SAVE_IO_OK;
    }
    data_cache_hit_writeback_invalidate(dst, size);
    dma_read_raw_async(dst, SM_LOAD_CART_PHYS + ed2_sram_offset(type), size);
    dma_wait();
    data_cache_hit_invalidate(dst, size);
    return SM_SAVE_IO_OK;
}

sm_save_io_result_t sm_ed2_save_write(sm_save_type_t type, const void *src, size_t size) {
    if (!src || !size || size != sm_save_bytes(type)) return SM_SAVE_IO_NO_SAVE;
    ed2_apply_save_type(type);
    if (type == SM_SAVE_EEP4K || type == SM_SAVE_EEP16K) {
        if (!ed2_eeprom_ready()) return SM_SAVE_IO_HARDWARE;
        eeprom_write_bytes(src, 0, size);
        return SM_SAVE_IO_OK;
    }
    data_cache_hit_writeback(src, size);
    dma_write_raw_async(src, SM_LOAD_CART_PHYS + ed2_sram_offset(type), size);
    dma_wait();
    return SM_SAVE_IO_OK;
}

/* Keep the top 128 KiB of SDRAM free for SRAM/FlashRAM saves. */
static uint32_t ed2_max_rom(void) { return (uint32_t)cart_size - ED2_SRAM_BASE_128K_RESERVE; }

const sm_flashcart_t sm_flashcart_ed2 = {
    .kind = SM_FLASHCART_ED2,
    .name = "EverDrive-64 2.x",
    .max_rom_bytes = ed2_max_rom,
    .init = ed2_init,
    .save_sync_flush = ed2_flush,
    .load_rom = ed2_load,
    .read_rom = ed2_read_rom,
    .write_rom = NULL,
    .arm_save = ed2_arm_save,
    .attach_disk = NULL,
    .boot = ed2_boot,
    .probe = NULL,
    .describe = NULL,
};

#else
const sm_flashcart_t sm_flashcart_ed2 = { .kind = SM_FLASHCART_ED2, .name = "EverDrive-64 2.x" };
#endif
