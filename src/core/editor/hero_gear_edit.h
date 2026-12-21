#ifndef LSS_HERO_GEAR_EDIT_H
#define LSS_HERO_GEAR_EDIT_H

namespace lss { struct HeroGear; }

namespace lss::ui {

// The detached inventory movie sends 1 + ordinal * 8 + cell (cell 7 means
// automatic placement) or kHeroGearClearCommand + cell. The movie edits only
// this caller-owned value; the native inventory record is never changed.
enum : unsigned {
    kHeroGearCells = 7u,
    kHeroGearAutomaticCell = 7u,
    kHeroGearClearCommand = 0x80000000u,
    kHeroGearEmptyCell = 0xFFFFFFFFu
};

// Movie cell mask for a catalogue ordinal; zero when the ordinal is unknown.
unsigned HeroGearCellMask(unsigned ordinal);

// Borrowed for one edit. `valid` checks the complete candidate loadout, for
// example handedness and the required armour and main weapon.
struct HeroGearEditPorts {
    const void* context;
    bool (*valid)(const void* context, unsigned hero, unsigned level, const lss::HeroGear& candidate);
};

// Place gear by cell. Returns false for an empty, unknown or refused command.
bool HeroGearByCell(const lss::HeroGear& gear, unsigned (&byCell)[kHeroGearCells]);

// Apply one movie command. `starter` holds the level's native starting gear;
// removing a required armour or main weapon puts the starter item back.
// Returns true only when the gear changed and the candidate was accepted.
bool ApplyHeroGearCommand(unsigned hero, unsigned level, const lss::HeroGear& starter, unsigned command,
                          const HeroGearEditPorts& ports, lss::HeroGear* gear);

}  // namespace lss::ui

#endif
