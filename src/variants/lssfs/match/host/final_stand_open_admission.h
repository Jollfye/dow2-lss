#ifndef LSS_FINAL_STAND_OPEN_ADMISSION_H
#define LSS_FINAL_STAND_OPEN_ADMISSION_H

namespace lss::final_stand {

struct FinalStandOpenAdmissionContext {
    bool isHost;
    bool hasAiSlot;
    unsigned expectedHumans; // 2 or 3
    unsigned hostUidLo;
    unsigned hostUidHi;
    unsigned hostHeroIndex;  // 0..11
    unsigned guestCount;     // 1 or 2
    unsigned guestUidLo[2];
    unsigned guestUidHi[2];
    unsigned guestHeroIndex[2];
    unsigned freezeGeneration;
    unsigned origAiSlot = 1u;
};

bool InstallFinalStandOpenAdmission(unsigned imageBase);
bool FinalStandOpenAdmissionReady();
bool ArmFinalStandOpenAdmission(const FinalStandOpenAdmissionContext& ctx);
void DisarmFinalStandOpenAdmission(unsigned imageBase, bool rollbackHostAsync);
bool ApplyFinalStandOpenMapName(unsigned imageBase, const char* scenarioKey);

} // namespace lss::final_stand

#endif
