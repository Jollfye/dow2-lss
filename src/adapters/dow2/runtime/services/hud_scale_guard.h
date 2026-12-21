#ifndef LSS_DOW2_HUD_SCALE_GUARD_H
#define LSS_DOW2_HUD_SCALE_GUARD_H

namespace lss::dow2 {

/// Removes the 1.0x upper clamp in DOW2.exe's HUD panel scale helper so
/// panels scale above 1.0x on displays taller than 1200p.
bool InstallHudScaleGuard(unsigned imageBase);

/// Restores the original DOW2.exe clamp instruction if this module installed it.
void RestoreHudScaleGuard();

} // namespace lss::dow2

#endif // LSS_DOW2_HUD_SCALE_GUARD_H
