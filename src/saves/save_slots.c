#include "save_slots.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ENTRIES_MAX 512u
#define NAME_MAX_LEN 256u

typedef struct {
    char name[NAME_MAX_LEN];
    unsigned slot;
    unsigned type;
} entry_t;

static entry_t entries[ENTRIES_MAX];
static unsigned entry_count;
static bool loaded;

static const char *basename_of(const char *path) {
    const char *s = strrchr(path, '/');
    return s ? s + 1 : path;
}

static void load_once(void) {
    FILE *f;
    char line[NAME_MAX_LEN + 32];

    if (loaded) return;
    loaded = true;
    entry_count = 0;
    f = fopen(SM_SLOT_PATH, "rb");
    if (!f) return;
    while (entry_count < ENTRIES_MAX && fgets(line, sizeof(line), f)) {
        char *tab1 = strchr(line, '\t');
        char *tab2;
        unsigned slot, type = 0;
        if (!tab1) continue;
        *tab1 = '\0';
        slot = (unsigned)strtoul(tab1 + 1, &tab2, 10);
        if (tab2 && *tab2 == '\t') type = (unsigned)strtoul(tab2 + 1, NULL, 10);
        if (!line[0] || slot < 1u || slot > SM_SLOT_MAX || type > SM_TYPE_OVERRIDE_CYCLE - 1u) continue;
        if (strlen(line) >= NAME_MAX_LEN) continue;
        memcpy(entries[entry_count].name, line, strlen(line) + 1u);
        entries[entry_count].slot = slot;
        entries[entry_count].type = type;
        entry_count++;
    }
    fclose(f);
}

static entry_t *find_entry(const char *name) {
    unsigned i;
    for (i = 0; i < entry_count; i++)
        if (!strcmp(entries[i].name, name)) return &entries[i];
    return NULL;
}

static entry_t *entry_for(const char *rom_path, bool create) {
    const char *name;
    entry_t *e;
    if (!rom_path || !rom_path[0]) return NULL;
    load_once();
    name = basename_of(rom_path);
    e = find_entry(name);
    if (e || !create) return e;
    if (entry_count >= ENTRIES_MAX || strlen(name) >= NAME_MAX_LEN) return NULL;
    e = &entries[entry_count++];
    memcpy(e->name, name, strlen(name) + 1u);
    e->slot = 1u;
    e->type = 0u;
    return e;
}

static bool write_all(void) {
    FILE *f = fopen(SM_SLOT_PATH, "wb");
    unsigned i;
    bool ok = true;
    if (!f) return false;
    for (i = 0; i < entry_count; i++)
        if (fprintf(f, "%s\t%u\t%u\n", entries[i].name, entries[i].slot, entries[i].type) < 0) ok = false;
    if (fclose(f) != 0) ok = false;
    return ok;
}

unsigned sm_slot_get(const char *rom_path) {
    entry_t *e = entry_for(rom_path, false);
    return e ? e->slot : 1u;
}

bool sm_slot_set(const char *rom_path, unsigned slot) {
    entry_t *e;
    if (slot < 1u || slot > SM_SLOT_MAX) return false;
    e = entry_for(rom_path, true);
    if (!e) return false;
    e->slot = slot;
    return write_all();
}

unsigned sm_type_get(const char *rom_path) {
    entry_t *e = entry_for(rom_path, false);
    return e ? e->type : 0u;
}

bool sm_type_set(const char *rom_path, unsigned value) {
    entry_t *e;
    if (value > SM_TYPE_OVERRIDE_CYCLE - 1u) return false;
    e = entry_for(rom_path, true);
    if (!e) return false;
    e->type = value;
    return write_all();
}
