#include "pd_dex.h"

#include <stdio.h>
#include <string.h>

#include "pd_lazarus.h"
#include "pd_map.h"
#include "pd_romtables.h"
#include "pd_snapshot.h"
#include "pd_tables.h"

#define SPECIES_COUNT 412
#define EXT_SPECIES 2048

static uint16_t u16(const uint8_t* p) {
    return (uint16_t) (p[0] | p[1] << 8);
}

static uint32_t u32(const uint8_t* p) {
    return (uint32_t) p[0] | (uint32_t) p[1] << 8 | (uint32_t) p[2] << 16 | (uint32_t) p[3] << 24;
}

// species -> national and back, built once per ROM.
static unsigned tablesRom;
static uint16_t toNational[SPECIES_COUNT];
static uint16_t toSpecies[PD_NATIONAL_COUNT + 1];
static bool available;
static bool laz;
static uint16_t extToNational[EXT_SPECIES];
static uint16_t extToSpecies[PD_NATIONAL_COUNT + 1];
static bool extOn;
static uint32_t extNames;

static void build_ext(const struct pd_game* g) {
    extOn = false;
    extNames = 0;
    memset(extToNational, 0, sizeof(extToNational));
    memset(extToSpecies, 0, sizeof(extToSpecies));
    const uint8_t* hdr = pd_rom_at(g, 0x08000100, 0x48);
    if (!hdr || !g->rom || g->romSize < 0x100000) return;
    uint32_t ver = u32(hdr);
    if (ver < 1 || ver > 5) return;
    // GF header: monSpeciesNames. A retail table ends well before species 500;
    // a CFRU hack's does not.
    uint32_t names = u32(hdr + 0x44);
    const uint8_t* probe = pd_rom_at(g, names + 500 * 11, 11);
    if (!probe) return;
    char name[16];
    pd_gen3_text(probe, 11, name, sizeof(name));
    if (!name[0] || !name[1]) return;
    const uint8_t* rom = g->rom;
    size_t size = g->romSize;
    int bestScore = 0;
    size_t best = 0;
    for (size_t off = 0; off + 40 < size; off += 2) {
        if (rom[off] != 1 || rom[off + 1] != 0) continue;
        bool seq = true;
        for (int i = 1; i < 20; i++) {
            int v = rom[off + i * 2] | (rom[off + i * 2 + 1] << 8);
            if (v != i + 1) {
                seq = false;
                break;
            }
        }
        if (!seq) continue;
        int score = 0, gap = 0;
        for (int n = 0; n < EXT_SPECIES - 1 && off + (size_t) (n + 1) * 2 <= size; n++) {
            int v = rom[off + n * 2] | (rom[off + n * 2 + 1] << 8);
            if (v >= 1 && v <= PD_NATIONAL_COUNT) {
                score++;
                gap = 0;
            } else if (++gap >= 32) {
                break;
            }
        }
        if (score > bestScore) {
            bestScore = score;
            best = off;
        }
    }
    if (bestScore < 800) return;
    for (int n = 0; n < EXT_SPECIES - 1 && best + (size_t) (n + 1) * 2 <= size; n++) {
        int v = rom[best + n * 2] | (rom[best + n * 2 + 1] << 8);
        if (v < 1 || v > PD_NATIONAL_COUNT) continue;
        extToNational[n + 1] = (uint16_t) v;
        if (!extToSpecies[v]) extToSpecies[v] = (uint16_t) (n + 1);
    }
    extNames = names;
    extOn = extToSpecies[1] != 0;
}

static void category_name(const struct pd_game* g, const uint8_t* entry, char* out, size_t size) {
    const uint8_t* name = entry;
    if (g->cfg->dexCategoryNames)
        name = pd_rom_at(g, g->cfg->dexCategoryNames + u16(entry) * 20u, 12);
    if (name) pd_gen3_text(name, 12, out, size);
    else if (size) out[0] = 0;
}

static void build(const struct pd_game* g) {
    if (tablesRom == pd_rom_id(g)) return;
    tablesRom = pd_rom_id(g);
    available = false;
    laz = false;
    memset(toNational, 0, sizeof(toNational));
    memset(toSpecies, 0, sizeof(toSpecies));
    if (g->cfg && g->cfg->recordkeepers) {
        memset(extToNational, 0, sizeof(extToNational));
        memset(extToSpecies, 0, sizeof(extToSpecies));
        for (int i = 1; i < g->rt->species_max && i < EXT_SPECIES; i++) {
            const uint8_t* e = pd_rom_at(g, g->cfg->speciesInfo + i * 296, 296);
            if (!e) break;
            int n = u16(e + 66);
            if (n < 1 || n > PD_NATIONAL_COUNT) continue;
            extToNational[i] = n;
            if (!extToSpecies[n]) extToSpecies[n] = i;
        }
        extOn = extToSpecies[1] != 0;
        extNames = 0;
        return;
    }
    build_ext(g);
    if (pd_is_lazarus(g) && pd_laz_species_named(g, 25)) {
        laz = true;
        available = true;
        return;
    }
    const struct pd_config* cfg = g->cfg;
    if (!cfg || !cfg->dexEntries || !g->rom) return;
    const uint8_t* nat = pd_rom_at(g, cfg->speciesToNational, (SPECIES_COUNT - 1) * 2);
    const uint8_t* e1 = pd_rom_at(g, cfg->dexEntries + cfg->dexEntryStride, cfg->dexEntryStride);
    if (!nat || !e1) return;
    char category[24];
    category_name(g, e1, category, sizeof(category));
    // Retail entries say "SEED"; this FireRed says "Seed".
    if ((strcmp(category, "SEED") && strcmp(category, "Seed")) || u16(e1 + 0x0C) != 7 || u16(e1 + 0x0E) != 69 ||
        u16(nat) != 1) {
        return;
    }
    for (int s = 1; s < SPECIES_COUNT; s++) {
        int n = u16(nat + (s - 1) * 2);
        toNational[s] = (uint16_t) n;
        // The lowest species id wins (the app's inverse).
        if (n >= 1 && n <= PD_NATIONAL_COUNT && !toSpecies[n]) toSpecies[n] = (uint16_t) s;
    }
    available = true;
}

bool pd_dex_available(const struct pd_game* g) {
    build(g);
    return available || extOn;
}

int pd_dex_species(const struct pd_game* g, int national) {
    build(g);
    if (laz) return national >= 1 && national <= PD_NATIONAL_COUNT && pd_laz_species_named(g, national) ? national : 0;
    if (extOn && national >= 1 && national <= PD_NATIONAL_COUNT && extToSpecies[national]) {
        return extToSpecies[national];
    }
    return available && national >= 1 && national <= PD_NATIONAL_COUNT ? toSpecies[national] : 0;
}

int pd_dex_national(const struct pd_game* g, int species) {
    build(g);
    if (laz) return species >= 1 && species <= PD_NATIONAL_COUNT && pd_laz_species_named(g, species) ? species : 0;
    if (extOn && species >= 1 && species < EXT_SPECIES && extToNational[species]) return extToNational[species];
    return available && species >= 1 && species < SPECIES_COUNT ? toNational[species] : 0;
}

int pd_dex_regional(const struct pd_game* g, int i) {
    const struct pd_config* cfg = g->cfg;
    if (!cfg || i < 1 || i > cfg->regionalCount) return 0;
    if (!cfg->regionalOrder) return i; // Kanto: national 1..151
    const uint8_t* p = pd_rom_at(g, cfg->regionalOrder + (uint32_t) (i - 1) * 2, 2);
    if (!p) return 0;
    int id = u16(p);
    return cfg->regionalOrderIsSpecies ? pd_dex_national(g, id) : id;
}

bool pd_dex_entry(const struct pd_game* g, int national, struct pd_dex_entry* out) {
    memset(out, 0, sizeof(*out));
    const struct pd_config* cfg = g->cfg;
    if (!pd_dex_available(g) || !cfg) return false;
    if (cfg->recordkeepers) {
        out->national = national;
        out->species = pd_dex_species(g, national);
        const uint8_t* e = pd_rom_at(g, cfg->speciesInfo + out->species * 296, 296);
        if (!out->species || !e) return false;
        pd_gen3_text(e + 38, 13, out->category, sizeof(out->category));
        out->heightDm = u16(e + 68);
        out->weightHg = u16(e + 70);
        const uint8_t* desc = pd_rom_at(g, u32(e + 80), 200);
        if (desc) pd_gen3_text(desc, 200, out->description, sizeof(out->description));
        static const int order[] = {0, 1, 2, 4, 5, 3};
        for (int i = 0; i < 6; ++i) out->stats[i] = e[order[i]];
        out->type1 = e[6];
        out->type2 = e[7];
        return true;
    }
    if (laz) {
        out->national = national;
        out->species = pd_dex_species(g, national);
        const uint8_t* e = pd_laz_species(g, out->species);
        if (!e) return out->species != 0;
        pd_gen3_text(e + 0x1F, 13, out->category, sizeof(out->category));
        out->heightDm = u16(e + 0x3E);
        out->weightHg = u16(e + 0x40);
        const uint8_t* d = pd_rom_at(g, u32(e + 0x4C), 200);
        if (d) pd_gen3_text(d, 200, out->description, sizeof(out->description));
        static const int ORDER[6] = { 0, 1, 2, 4, 5, 3 };
        for (int i = 0; i < 6; i++) out->stats[i] = e[ORDER[i]];
        out->type1 = e[6];
        out->type2 = e[7];
        int a1 = u16(e + 0x18), a2 = u16(e + 0x1A);
        pd_laz_ability(g, a1, out->ability1, sizeof(out->ability1));
        if (a2 != a1) pd_laz_ability(g, a2, out->ability2, sizeof(out->ability2));
        return true;
    }
    out->national = national;
    out->species = pd_dex_species(g, national);
    // Past the retail tables the entry bytes belong to something else.
    if (out->species > SPECIES_COUNT - 1) return out->species != 0;
    const uint8_t* e = pd_rom_at(g, cfg->dexEntries + (uint32_t) national * cfg->dexEntryStride, cfg->dexEntryStride);
    if (!e) return out->species != 0;
    category_name(g, e, out->category, sizeof(out->category));
    out->heightDm = u16(e + 0x0C);
    out->weightHg = u16(e + 0x0E);
    const uint8_t* d = pd_rom_at(g, u32(e + 0x10), 200);
    if (d) pd_gen3_text(d, 200, out->description, sizeof(out->description));

    const uint8_t* b = pd_rom_at(g, cfg->speciesInfo + (uint32_t) out->species * 28, 28);
    if (b) {
        // gBaseStats: HP ATK DEF SPEED SP.ATK SP.DEF; shown with SPEED last.
        static const int ORDER[6] = { 0, 1, 2, 4, 5, 3 };
        for (int i = 0; i < 6; i++) out->stats[i] = b[ORDER[i]];
        out->type1 = b[6];
        out->type2 = b[7];
        int a1 = b[0x16], a2 = b[0x17];
        uint32_t stride = cfg->abilityNameStride ? cfg->abilityNameStride : 13;
        const uint8_t* n1 = a1 ? pd_rom_at(g, cfg->abilityNames + (uint32_t) a1 * stride, stride) : NULL;
        const uint8_t* n2 = a2 && a2 != a1 ? pd_rom_at(g, cfg->abilityNames + (uint32_t) a2 * stride, stride) : NULL;
        if (n1) pd_gen3_text(n1, stride, out->ability1, sizeof(out->ability1));
        if (n2) pd_gen3_text(n2, stride, out->ability2, sizeof(out->ability2));
    }
    return true;
}

bool pd_dex_sprite(const struct pd_game* g, int species, uint32_t* out) {
    const struct pd_config* cfg = g->cfg;
    if (!pd_dex_available(g)) return false;
    const uint8_t* picLz = NULL;
    const uint8_t* palSrc = NULL;
    bool palRaw = false;
    if (cfg->recordkeepers) {
        if (species < 1 || species >= g->rt->species_max) return false;
        const uint8_t* e = pd_rom_at(g, cfg->speciesInfo + species * 296, 296);
        if (!e) return false;
        picLz = pd_rom_at(g, u32(e + 92), 4);
        palSrc = pd_rom_at(g, u32(e + 100), 4);
        palRaw = palSrc && palSrc[0] != 0x10;
    } else if (laz) {
        const uint8_t* e = pd_laz_species(g, species);
        if (!e) return false;
        picLz = pd_rom_at(g, u32(e + 0x58), 4);
        palSrc = pd_rom_at(g, u32(e + 0x68), 4);
        if (!picLz || !palSrc) return false;
        palRaw = palSrc[0] != 0x10;
    } else if (species < 1 || species >= (cfg->frontPicCount ? cfg->frontPicCount : SPECIES_COUNT)) {
        return false;
    } else {
        const uint8_t* pic = pd_rom_at(g, cfg->frontPics + (uint32_t) species * 8, 8);
        const uint8_t* pal = pd_rom_at(g, cfg->palettes + (uint32_t) species * 8, 8);
        if (!pic || !pal) return false;
        picLz = pd_rom_at(g, u32(pic), 4);
        palSrc = pd_rom_at(g, u32(pal), 4);
        if (!picLz || !palSrc) return false;
    }
    if (!picLz || !palSrc) return false;
    // The decoded sizes come from the LZ77 headers: one 64x64 frame is 2048
    // bytes (Emerald's pics hold two frames; the first is used).
    size_t picSize = picLz[1] | (size_t) picLz[2] << 8 | (size_t) picLz[3] << 16;
    size_t palSize = palRaw ? 32 : palSrc[1] | (size_t) palSrc[2] << 8 | (size_t) palSrc[3] << 16;
    if (picLz[0] != 0x10 || picSize < 2048 || picSize > 8192 || palSize < 32 || palSize > 64) return false;
    static uint8_t tiles[8192], colours[64];
    size_t picAvail = g->romSize - (size_t) (picLz - g->rom);
    size_t palAvail = g->romSize - (size_t) (palSrc - g->rom);
    if (pd_lz77(picLz, picAvail, tiles, picSize) != picSize) return false;
    if (palRaw) {
        if (palAvail < 32) return false;
        memcpy(colours, palSrc, 32);
    } else if (pd_lz77(palSrc, palAvail, colours, palSize) != palSize) {
        return false;
    }
    uint32_t rgb[16];
    for (int i = 0; i < 16; i++) {
        uint16_t c = (uint16_t) (colours[i * 2] | colours[i * 2 + 1] << 8);
        uint32_t r = c & 0x1F, gg = (c >> 5) & 0x1F, bb = (c >> 10) & 0x1F;
        rgb[i] = (r << 3 | r >> 2) << 16 | (gg << 3 | gg >> 2) << 8 | (bb << 3 | bb >> 2);
    }
    for (int y = 0; y < PD_SPRITE; y++) {
        for (int x = 0; x < PD_SPRITE; x++) {
            int tile = (y / 8) * 8 + x / 8;
            uint8_t v = tiles[tile * 32 + (y % 8) * 4 + (x % 8) / 2];
            int c = x & 1 ? v >> 4 : v & 0xF;
            out[y * PD_SPRITE + x] = c ? rgb[c] : 0xFF000000u;
        }
    }
    return true;
}

void pd_dex_height(int dm, char* buf, int len) {
    long inches = 10000L * dm / 254;
    if (inches % 10 >= 5) inches += 10;
    long feet = inches / 120, rest = (inches - feet * 120) / 10;
    snprintf(buf, (size_t) len, "%ld'%02ld\"", feet, rest);
}

void pd_dex_weight(int hg, char* buf, int len) {
    long lbs = 100000L * hg / 4536;
    if (lbs % 10 >= 5) lbs += 10;
    snprintf(buf, (size_t) len, "%ld.%ld lbs.", lbs / 100, (lbs % 100) / 10);
}

const char* pd_dex_name(const struct pd_game* g, int species, char* buf, size_t len) {
    build(g);
    if (laz) return pd_species_name(species, buf, len);
    if (species > SPECIES_COUNT - 1 && extNames) {
        const uint8_t* n = pd_rom_at(g, extNames + (uint32_t) species * 11, 11);
        if (n) {
            pd_gen3_text(n, 11, buf, len);
            if (buf[0]) return buf;
        }
    }
    return pd_species_name(species, buf, len);
}
