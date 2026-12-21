#ifndef LSS_FINAL_STAND_GEAR_PRESENTATION_H
#define LSS_FINAL_STAND_GEAR_PRESENTATION_H

namespace lss::final_stand {

struct FinalStandGearPresentation {
    unsigned nameUcs;
    unsigned type;
    unsigned slot;
    unsigned quality;
    const char* iconPath;
    unsigned descriptionUcs[7]; // Unused and empty authored entries are zero.
};

const FinalStandGearPresentation* FindFinalStandGearPresentation(unsigned blueprintIndex);

// A native entity hardpoint appears in the editor even with no inventory override.
struct FinalStandEntityOffhand {
    unsigned hero;
    const char* blueprint;
    FinalStandGearPresentation display;
};

const FinalStandEntityOffhand* FindFinalStandEntityOffhand(unsigned hero);

} // namespace lss::final_stand

#endif
