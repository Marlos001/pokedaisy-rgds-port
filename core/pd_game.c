#include "pd_game.h"

#include <string.h>

#include "pd_romtables.h"

// NATIVE_FIRERED_REV0 / _REV1 share every RAM address and save offset below,
// and LeafGreen's maps put each RAM global at FireRed's address for the same
// revision (NATIVE_LEAFGREEN_REV0/1).
#define FIRERED_RAM                                                                                     \
    .playerParty = 0x02024284,                                                                          \
    .playerPartyCount = 0x02024029,                                                                     \
    .battleMons = 0x02023BE4,                                                                           \
    .battlerPositions = 0x02023BD6,                                                                     \
    .battlersCount = 0x02023BCC,                                                                        \
    .battleTypeFlags = 0x02022B4C,                                                                      \
    .gMain = 0x030030F0,                                                                                \
    .saveBlock1Ptr = 0x03005008,                                                                        \
    .saveBlock2Ptr = 0x0300500C,                                                                        \
    .mapHeader = 0x02036DFC,                                                                            \
    .encryptionKeyOff = 0xF20,                                                                          \
    .moneyOff = 0x290,                                                                                  \
    /* FireRed's item.c: Items, Key Items, Poke Balls, TM Case, Berry Pouch. */                         \
    .bagPockets = 0x0203988C,                                                                           \
    .bagOrder = { PD_POCKET_ITEMS, PD_POCKET_KEY, PD_POCKET_BALLS, PD_POCKET_TMHM, PD_POCKET_BERRIES }, \
    /* FIRERED_DEX_FLAGS (Pokedex.kt) and GuideTables' SaveBlock1 offsets. */                            \
    .dexSeenCopy1 = 0x5F8,                                                                              \
    .dexSeenCopy2 = 0x3A18,                                                                             \
    .nationalMagicOff = 3,                                                                              \
    .nationalMagic = 0xB9,                                                                              \
    .flagsOff = 0xEE0,                                                                                  \
    .varsOff = 0x1000,                                                                                  \
    .flagBytes = 0x120

// The FOE TEAM, from the rev 1 map (NATIVE_FIRERED_REV1; LeafGreen rev 1's map
// has the same addresses). monToSwitchIntoId sits at 0x5C in struct BattleStruct.
#define FIRERED_REV1_FOES        \
    .enemyParty = 0x0202402C,          \
    .battlerPartyIndexes = 0x02023BCE, \
    .battleStructPtr = 0x02023FE8,     \
    .monToSwitchIntoOff = 0x5C

// TRAINER_CARD_FIRERED: retail FireRed rev 1 and LeafGreen (the app has no
// card for FireRed rev 0).
#define FIRERED_CARD                \
    .cardStyle = PD_CARD_KANTO,      \
    .gameStatsOff = 0x1200,          \
    .badgeFlag = 0x820,              \
    .pokedexFlag = 0x829,            \
    .nationalVar = 0x404E,           \
    .nationalVarValue = 0x6258,      \
    .nationalFlag = 0x840,           \
    .stickerVar = 0x4049

// FireRed rev 1 (sha1 dd5945db..., what pret's firered_rev1 builds): its ROM
// tables too - POKEDEX_FIRERED_REV1 and GUIDE_TABLES_FIRERED_REV1.
static const struct pd_config FIRERED_REV1 = {
    FIRERED_RAM,
    FIRERED_REV1_FOES,
    FIRERED_CARD,
    .monIconTable = 0x083D3810,
    .monIconPaletteIndices = 0x083D3EF0,
    .monIconPaletteTable = 0x083D40A8,
    .dexEntries = 0x0844E8B0,
    .dexEntryStride = 0x24,
    .speciesInfo = 0x082547F4,
    .speciesToNational = 0x0825205E,
    .abilityNames = 0x0824FCB0,
    .frontPics = 0x0823511C,
    .palettes = 0x0823737C,
    .regionalOrder = 0,
    .regionalCount = 151,
    .regionName = "KANTO",
    .trainers = 0x0823EB38,
    .learnsets = 0x0825D824,
    .wildHeaders = 0x083C9D28,
    .probeTrainer = 414,
    .probeName = "BROCK",
};

// FireRed rev 0: same RAM as rev 1. gTrainers / learnsets / gWildMonHeaders are
// retail rev 0's (the app's GUIDE_TABLES for Rocket Edition, which kept them).
// The FOE TEAM's addresses are known for rev 1 only.
static const struct pd_config FIRERED_REV0_RAM_ONLY = {
    FIRERED_RAM,
    .monIconTable = 0x083D37A0,
    .monIconPaletteIndices = 0x083D3E80,
    .monIconPaletteTable = 0x083D4038,
    .trainers = 0x0823EAC8,
    .learnsets = 0x0825D7B4,
    .wildHeaders = 0x083C9CB8,
    .probeTrainer = 414,
    .probeName = "BROCK",
    // Same layout as rev 1, shifted to where this revision keeps the tables.
    // Bulbasaur's entry is "Seed", 0.7 m, 6.9 kg.
    .dexEntries = 0x0844E850,
    .dexEntryStride = 0x24,
    .speciesInfo = 0x08254784,
    .speciesToNational = 0x08251FEE,
    .abilityNames = 0x0824FC40,
    .frontPics = 0x082350AC,
    .palettes = 0x0823730C,
    .regionalOrder = 0,
    .regionalCount = 151,
    .regionName = "KANTO",
};

static const struct pd_config LEAFGREEN_REV0_RAM_ONLY = {
    FIRERED_RAM,
    FIRERED_CARD,
    .monIconTable = 0x083D35DC,
    .monIconPaletteIndices = 0x083D3CBC,
    .monIconPaletteTable = 0x083D3E74,
    .trainers = 0x0823EAA4,
    .learnsets = 0x0825D794,
    .wildHeaders = 0x083C9AF4,
    .probeTrainer = 414,
    .probeName = "BROCK",
};

static const struct pd_config LEAFGREEN_REV1 = {
    FIRERED_RAM,
    FIRERED_REV1_FOES,
    FIRERED_CARD,
    .monIconTable = 0x083D364C,
    .monIconPaletteIndices = 0x083D3D2C,
    .monIconPaletteTable = 0x083D3EE4,
    .dexEntries = 0x0844E2E0,
    .dexEntryStride = 0x24,
    .speciesInfo = 0x082547D0,
    .speciesToNational = 0x0825203A,
    .abilityNames = 0x0824FC8C,
    .frontPics = 0x082350F8,
    .palettes = 0x08237358,
    .regionalCount = 151,
    .regionName = "KANTO",
    .trainers = 0x0823EB14,
    .learnsets = 0x0825D804,
    .wildHeaders = 0x083C9B64,
    .probeTrainer = 414,
    .probeName = "BROCK",
};

// NATIVE_EMERALD_RETAIL (English, BPEE; sha1 f3ae0881..., what pret's
// pokeemerald builds), with POKEDEX_EMERALD and GUIDE_TABLES_EMERALD.
static const struct pd_config EMERALD = {
    .playerParty = 0x020244EC,
    .playerPartyCount = 0x020244E9,
    .battleMons = 0x02024084,
    .battlerPositions = 0x02024076,
    .battlersCount = 0x0202406C,
    .battleTypeFlags = 0x02022FEC,
    .gMain = 0x030022C0,
    .saveBlock1Ptr = 0x03005D8C,
    .saveBlock2Ptr = 0x03005D90,
    .mapHeader = 0x02037318,
    .encryptionKeyOff = 0xAC,
    .moneyOff = 0x490,
    .enemyParty = 0x02024744,
    .battlerPartyIndexes = 0x0202406E,
    .battleStructPtr = 0x0202449C,
    .monToSwitchIntoOff = 0x5C,
    .monIconTable = 0x0857BCA8,
    .monIconPaletteIndices = 0x0857C388,
    .monIconPaletteTable = 0x0857C540,
    // Emerald's item.c: Items, Poke Balls, TMs & HMs, Berries, Key Items.
    .bagPockets = 0x02039DD8,
    .bagOrder = { PD_POCKET_ITEMS, PD_POCKET_BALLS, PD_POCKET_TMHM, PD_POCKET_BERRIES, PD_POCKET_KEY },
    .dexEntries = 0x0856B5B0,
    .dexEntryStride = 0x20,
    .speciesInfo = 0x083203CC,
    .speciesToNational = 0x0831DC82,
    .abilityNames = 0x0831B6DB,
    .frontPics = 0x0830A18C,
    .palettes = 0x08303678,
    .regionalOrder = 0x0831DFB8,
    .regionalCount = 202,
    .regionName = "HOENN",
    .dexSeenCopy1 = 0x988,
    .dexSeenCopy2 = 0x3B24,
    .nationalMagicOff = 2,
    .nationalMagic = 0xDA,
    .trainers = 0x08310030,
    .learnsets = 0x0832937C,
    .wildHeaders = 0x08552D48,
    .flagsOff = 0x1270,
    .varsOff = 0x139C,
    .flagBytes = 0x12C,
    .probeTrainer = 265,
    .probeName = "ROXANNE",
    // TRAINER_CARD_EMERALD.
    .cardStyle = PD_CARD_HOENN,
    .gameStatsOff = 0x159C,
    .badgeFlag = 0x867,
    .pokedexFlag = 0x861,
    .nationalVar = 0x4046,
    .nationalVarValue = 0x302,
    .nationalFlag = 0x896,
    .frontierSymbolFlag = 0x8C4,
    .museumWinnersOff = 0x2E90 + 8 * 32,
    .frontierBpOff = 0xEBA,
};

// Pokémon Lazarus v2.0 (sha1 7dcdc7e2…), pokeemerald-expansion. RAM from
// NATIVE_LAZARUS: the party is still a retail 100-byte Pokémon, the battle
// record is the expansion's 0x60-byte one, and the icons sit inside
// gSpeciesInfo. Retail Emerald's addresses read an empty party.
static const struct pd_config LAZARUS = {
    .playerParty = 0x0201B960,
    .playerPartyCount = 0x0201B95D,
    .battleMons = 0x02000360,
    .battlerPositions = 0x02000350,
    .battlersCount = 0x02000344,
    .battleTypeFlags = 0x020002C0,
    .gMain = 0x030014B8,
    .saveBlock1Ptr = 0x03003664,
    .saveBlock2Ptr = 0x03003668,
    .mapHeader = 0x0200B06C,
    .encryptionKeyOff = 0xB0,
    .moneyOff = 0x490,
    .enemyParty = 0x0201BBB8,
    .battlerPartyIndexes = 0x02000348,
    .battleStructPtr = 0x0200082C,
    .monToSwitchIntoOff = 0x3C,
    .monIconTable = 0x08C7A3B0,
    .monIconPaletteIndices = 0x08C7A3BE,
    .monIconPaletteTable = 0x08CCC360,
    .monIconStride = 0xD4,
    .monPalIdxStride = 0xD4,
    .monPalIdxMask = 0x07,
    .bagPockets = 0x0200B0D8,
    .bagOrder = { PD_POCKET_ITEMS, PD_POCKET_BALLS, PD_POCKET_TMHM, PD_POCKET_BERRIES, PD_POCKET_KEY },
    // ILIOS dex (430) and gWildMonHeaders. Names, the region map and the dex
    // entry bytes are read from the ROM in pd_lazarus.c.
    .regionalOrder = 0x088DFC5C,
    .regionalCount = 430,
    .regionName = "ILIOS",
    .wildHeaders = 0x08E67010,
    .battleMonSize = 0x60,
    .battleMoveOff = 0x0C,
    .battleType1 = 0x22,
    .battleType2 = 0x23,
    .battlePp = 0x25,
    .battleHp = 0x2A,
    .battleLevel = 0x2C,
    .battleMaxHp = 0x2E,
    .battleStatus = 0x50,
};

const uint8_t* pd_rom_at(const struct pd_game* g, uint32_t addr, size_t len) {
    if (!g->rom || addr < 0x08000000) return NULL;
    size_t off = addr - 0x08000000;
    if (off > g->romSize || len > g->romSize - off) return NULL;
    return g->rom + off;
}

unsigned pd_rom_id(const struct pd_game* g) {
    return g->rom ? g->loadId : 0;
}

bool pd_rom_read(const struct pd_game* g, uint32_t addr, void* out, size_t len) {
    const uint8_t* p = pd_rom_at(g, addr, len);
    if (!p) return false;
    memcpy(out, p, len);
    return true;
}

// Other-language carts: English's layout, with the tables (and, for FireRed
// and LeafGreen, a few RAM pointers) moved. From the app's retail ports.
struct locale_fix {
    const char* code;
    uint32_t trainers, learnsets, wildHeaders;
    const char* probe;
    uint32_t icon, palIdx, pal;
    uint32_t gMain, sb1, sb2;
};

static const struct pd_config* apply_locale(const struct pd_config* base, const char* code) {
    static const struct locale_fix FIX[] = {
        { "BPRI", 0x08237B6C, 0x08256894, 0x083C2CC0, "BROCK", 0x083CC270, 0x083CC950, 0x083CCB08, 0x03003040, 0x03004F58,
          0x03004F5C },
        { "BPGI", 0x08237B48, 0x08256874, 0x083C2AFC, "BROCK", 0x083CC0AC, 0x083CC78C, 0x083CC944, 0x03003040, 0x03004F58,
          0x03004F5C },
        { "BPES", 0x08316294, 0x0832F638, 0x085563A4, "PETRA", 0x0857E784, 0x0857EE64, 0x0857F01C, 0, 0, 0 },
        { "BPED", 0x083249A0, 0x0833DD3C, 0x08564A78, "FELIZIA", 0x0858CAA8, 0x0858D188, 0x0858D340, 0, 0, 0 },
        { "BPEF", 0x08317B60, 0x08330EEC, 0x08557C34, "ROXANNE", 0x08580020, 0x08580700, 0x085808B8, 0, 0, 0 },
        { "BPEI", 0x0830F9F4, 0x08328D7C, 0x0854FA8C, "PETRA", 0x0857838C, 0x08578A6C, 0x08578C24, 0, 0, 0 },
    };
    static struct pd_config live;
    for (size_t i = 0; i < sizeof(FIX) / sizeof(FIX[0]); i++) {
        if (strcmp(code, FIX[i].code)) continue;
        live = *base;
        live.trainers = FIX[i].trainers;
        live.learnsets = FIX[i].learnsets;
        live.wildHeaders = FIX[i].wildHeaders;
        live.probeName = FIX[i].probe;
        live.monIconTable = FIX[i].icon;
        live.monIconPaletteIndices = FIX[i].palIdx;
        live.monIconPaletteTable = FIX[i].pal;
        if (FIX[i].gMain) {
            live.gMain = FIX[i].gMain;
            live.saveBlock1Ptr = FIX[i].sb1;
            live.saveBlock2Ptr = FIX[i].sb2;
        }
        // The dex probe looks for the English word "SEED". These carts say
        // something else, and the English table addresses are not theirs.
        live.dexEntries = 0;
        live.speciesInfo = 0;
        live.speciesToNational = 0;
        live.abilityNames = 0;
        live.frontPics = 0;
        live.palettes = 0;
        return &live;
    }
    return base;
}

static int kanto_code(const char* code) {
    return !strcmp(code, "BPRE") || !strcmp(code, "BPRI") || !strcmp(code, "BPGE") || !strcmp(code, "BPGI");
}

static int hoenn_code(const char* code) {
    return !strcmp(code, "BPEE") || !strcmp(code, "BPEI") || !strcmp(code, "BPES") || !strcmp(code, "BPED") ||
        !strcmp(code, "BPEF");
}

void pd_game_detect(struct pd_game* g, const uint8_t* header, size_t romSize) {
    static unsigned loads;
    memset(g, 0, sizeof(*g));
    g->loadId = ++loads ? loads : ++loads;
    memcpy(g->code, header + 0xAC, 4);
    g->code[4] = 0;
    g->revision = header[0xBC];

    if (kanto_code(g->code)) {
        g->kind = PD_GAME_FIRERED;
        g->title = g->code[2] == 'R' ? "Pokémon FireRed" : "Pokémon LeafGreen";
        // The Italian carts are the rev 0 release. Rev 1 tables are English only.
        bool rev1 = g->revision == 1 && g->code[3] == 'E';
        const struct pd_config* base = g->code[2] == 'R' ? (rev1 ? &FIRERED_REV1 : &FIRERED_REV0_RAM_ONLY)
                                                         : (rev1 ? &LEAFGREEN_REV1 : &LEAFGREEN_REV0_RAM_ONLY);
        g->cfg = apply_locale(base, g->code);
    } else if (hoenn_code(g->code)) {
        g->kind = PD_GAME_EMERALD;
        g->title = "Pokémon Emerald";
        g->cfg = apply_locale(&EMERALD, g->code);
    } else {
        g->title = "Unknown game";
        g->unsupported = "Not a game the companion knows yet";
        return;
    }
    if (g->revision > 1) {
        g->cfg = NULL;
        g->unsupported = "This revision isn't supported yet";
    }
    (void) romSize;
}

bool pd_game_apply_sha1(struct pd_game* g, const char* hex) {
    if (!g || !hex) return false;
    if (!strcmp(hex, "7dcdc7e280bc4631487e13dd37e6e0cea04adea6")) {
        g->kind = PD_GAME_EMERALD;
        g->title = "Pokémon Lazarus";
        g->cfg = &LAZARUS;
        g->unsupported = NULL;
        g->rt = &pd_rt_lazarus;
        return true;
    }
    return pd_hack_apply(g, hex, &FIRERED_REV0_RAM_ONLY, &EMERALD);
}
