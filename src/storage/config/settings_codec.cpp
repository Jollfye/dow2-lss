#include "settings_codec.h"
#include "../../core/model/rules/session_rules.h"
#include "../../core/model/wargear/gear_catalog.h"
#include "ini_reader.h"
#include "lobby_invite_base_url.h"
#include "paint_scheme_ini.h"
#include "../../core/model/rules/settings_values.h"
#include <type_traits>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

namespace lss {
namespace {

const unsigned char kEmpty[] = "";
struct HostModeDescriptor { LssGlobalModeV1 mode; const char* prefix; };
const HostModeDescriptor kHostModes[]={
    { LSS_MODE_SOLO, "solo" },
    { LSS_MODE_AI, "ai" }
};

void SkipBom(const unsigned char** p, unsigned* n) {
    if (*n >= 3u && (*p)[0] == 0xEFu && (*p)[1] == 0xBBu && (*p)[2] == 0xBFu) {
        *p += 3; *n -= 3u;
    }
}
ini::ValueResult Lookup(const unsigned char* p, unsigned n, const char* section,
                        const char* key, char* out, unsigned cap) {
    return ini::Lookup(p ? p : kEmpty, n, section, key, out, cap, true);
}
int HeroIndex(const char* token) {
    for (unsigned i=0u; i<kHeroCount; ++i) if (ini::TokenEqual(token, HeroToken(i))) return static_cast<int>(i);
    return -1;
}
bool Mode(const char* text, LssGlobalModeV1* mode) {
    if (ini::TokenEqual(text, "VANILLA")) *mode=LSS_MODE_VANILLA;
    else if (ini::TokenEqual(text, "SOLO")) *mode=LSS_MODE_SOLO;
    else if (ini::TokenEqual(text, "AI")) *mode=LSS_MODE_AI;
    else return false;
    return true;
}
bool Kind(const char* text, LssSlotKindV1* kind) {
    if (ini::TokenEqual(text,"EMPTY")) *kind=LSS_SLOT_EMPTY;
    else if (ini::TokenEqual(text,"AI_RANDOM")) *kind=LSS_SLOT_AI_RANDOM;
    else if (ini::TokenEqual(text,"AI_CUSTOM")) *kind=LSS_SLOT_AI_CUSTOM;
    else if (ini::TokenEqual(text,"OPEN")) *kind=LSS_SLOT_OPEN;
    else return false;
    return true;
}
SettingsValidation CheckGear(const NativeSettingsValidation* n, unsigned hero,
                             unsigned level, const HeroGear& gear, bool localHost = false) {
    if (gear.count > kHeroGearMax) return CONFIG_REJECTED;
    if (!localHost && lss::ui::RequiredStandalonePrestige(gear.ordinal, gear.count)) return CONFIG_REJECTED;
    if (!n || !n->gear) return CONFIG_PENDING;
    const SettingsValidation v=n->gear(n->context, hero, level, gear);
    return v == CONFIG_VALID || v == CONFIG_REJECTED ? v : CONFIG_PENDING;
}
SettingsValidation CheckPaint(const NativeSettingsValidation* n, unsigned hero,
                              const HeroPaint& paint) {
    if (!n || !n->paint) return CONFIG_PENDING;
    const SettingsValidation v=n->paint(n->context, hero, paint);
    return v == CONFIG_VALID || v == CONFIG_REJECTED ? v : CONFIG_PENDING;
}
bool GearStructureValid(const HeroGear& gear, unsigned hero) {
    if (!gear.present || hero >= kHeroCount || gear.count > kHeroGearMax) return false;
    for (unsigned i=0u; i<gear.count; ++i) {
        if (gear.ordinal[i] > 271u) return false;
        for (unsigned j=0u; j<i; ++j) if (gear.ordinal[i] == gear.ordinal[j]) return false;
    }
    return !gear.has_cells || lss::ui::NativeAiGearCellsMatchRules(hero,gear.ordinal,gear.count,gear.cells);
}
void DefaultField(SettingsReport* report) { if (report) ++report->defaulted_fields; }
void DefaultGroup(SettingsReport* report) { if (report) ++report->defaulted_groups; }
void Pending(SettingsReport* report) { if (report) ++report->pending_groups; }
SettingsOrigin OriginForValidation(SettingsValidation validation) {
    return validation==CONFIG_VALID ? CONFIG_ORIGIN_VALID :
           validation==CONFIG_PENDING ? CONFIG_ORIGIN_PENDING : CONFIG_ORIGIN_INVALID;
}
void SetAbsentOrigins(LastStandSettingsOrigins* origins) {
    for (unsigned s=0u;s<kCompanionCount;++s) {
        CompanionSettingsOrigins& slot=origins->companions[s];
        slot.active_level=CONFIG_ORIGIN_ABSENT; slot.hero_identity=CONFIG_ORIGIN_ABSENT;
        slot.selected_gear=CONFIG_ORIGIN_ABSENT;
        for (unsigned h=0u;h<kHeroCount;++h) {
            slot.hero_profiles[h].loadout=CONFIG_ORIGIN_ABSENT;
            slot.hero_profiles[h].paint=CONFIG_ORIGIN_ABSENT;
        }
    }
    for (unsigned h=0u;h<kHeroCount;++h) {
        origins->host_profiles.solo[h]=CONFIG_ORIGIN_ABSENT;
        origins->host_profiles.ai[h]=CONFIG_ORIGIN_ABSENT;
    }
}
// Markers only quarantine; no text in this section can assert validity.
bool Quarantined(const unsigned char* data, unsigned size, const char* key, bool enabled) {
    if (!enabled) return false;
    char value[16];
    // A repeated marker section need not poison unrelated groups: any present
    // marker for this exact key quarantines it, including duplicates/bad values.
    return ini::Lookup(data ? data : kEmpty,size,"lss-invalid-v1",key,value,sizeof(value),false,true)!=ini::VALUE_ABSENT;
}

template <typename Profile>
void ReadProfileLoadout(const unsigned char* data, unsigned size, const char* section,
                        const char* prefix, unsigned hero, const NativeSettingsValidation* native,
                        Profile* profile, SettingsOrigin* origin, bool markers, SettingsReport* report) {
    char key[96], value[80], gear_value[80], cells_value[80];
    snprintf(key,sizeof(key),"%s.level",prefix);
    const ini::ValueResult lr=Lookup(data,size,section,key,value,sizeof(value));
    snprintf(key,sizeof(key),"%s.wargear",prefix);
    const ini::ValueResult gr=Lookup(data,size,section,key,gear_value,sizeof(gear_value));
    snprintf(key,sizeof(key),"%s.gear_cells",prefix);
    const ini::ValueResult cr=Lookup(data,size,section,key,cells_value,sizeof(cells_value));
    snprintf(key,sizeof(key),"%s.loadout",prefix);
    if (Quarantined(data,size,key,markers)) {
        *origin=CONFIG_ORIGIN_INVALID; DefaultGroup(report);
    } else if (lr != ini::VALUE_ABSENT || gr != ini::VALUE_ABSENT || cr != ini::VALUE_ABSENT) {
        HeroGear parsed={}; unsigned level=0u, cells=0u;
        bool ok=lr == ini::VALUE_UNIQUE && gr == ini::VALUE_UNIQUE &&
            ini::Unsigned(value,1u,20u,&level) && ini::Gear(gear_value,parsed.ordinal,&parsed.count);
        if (ok && cr != ini::VALUE_ABSENT) {
            ok=cr == ini::VALUE_UNIQUE && ini::Gear(cells_value,parsed.cells,&cells) &&
                cells == parsed.count && lss::ui::NativeAiGearCellsMatchRules(hero,parsed.ordinal,
                                                                         parsed.count,parsed.cells);
            parsed.has_cells=ok;
        }
        if (ok) {
            parsed.present=true;
            parsed.validation=GearStructureValid(parsed,hero)
                ? CheckGear(native,hero,level,parsed,std::is_same_v<Profile, HostHeroProfile>) : CONFIG_REJECTED;
            if (parsed.validation == CONFIG_REJECTED) ok=false;
            else {
                profile->has_loadout=true; profile->level=level; profile->gear=parsed;
                *origin=OriginForValidation(parsed.validation);
                if (parsed.validation == CONFIG_PENDING) Pending(report);
            }
        }
        if (!ok) { *origin=CONFIG_ORIGIN_INVALID; DefaultGroup(report); }
    }
}

void ReadCompanions(const unsigned char* data, unsigned size, const NativeSettingsValidation* native,
                    LastStandSettings* out, LastStandSettingsOrigins* origins,
                    bool markers, SettingsReport* report) {
    for (unsigned s=0u; s<kCompanionCount; ++s) {
        CompanionSettings& slot=out->companions[s];
        CompanionSettingsOrigins& origin=origins->companions[s];
        char key[80], value[80], v2[80], v3[80];
        snprintf(key,sizeof(key),"ai%u.kind",s+1u);
        ini::ValueResult r=Lookup(data,size,"ai",key,value,sizeof(value));
        if (r != ini::VALUE_UNIQUE || !Kind(value,&slot.kind)) DefaultField(report);
        snprintf(key,sizeof(key),"ai%u.level",s+1u);
        r=Lookup(data,size,"ai",key,value,sizeof(value));
        const bool active_level_absent=r == ini::VALUE_ABSENT;
        const bool level_valid=r == ini::VALUE_UNIQUE && ini::Unsigned(value,1u,20u,&slot.level);
        origin.active_level=active_level_absent ? CONFIG_ORIGIN_ABSENT :
                            level_valid ? CONFIG_ORIGIN_VALID : CONFIG_ORIGIN_INVALID;
        if (!level_valid) DefaultField(report);
        snprintf(key,sizeof(key),"ai%u.random.level",s+1u);
        r=Lookup(data,size,"ai",key,value,sizeof(value));
        if (r != ini::VALUE_ABSENT &&
            (r != ini::VALUE_UNIQUE || !ini::Unsigned(value,1u,20u,&slot.random_level))) {
            slot.random_level=0u;
            DefaultField(report);
        }

        snprintf(key,sizeof(key),"ai%u.hero",s+1u);
        const ini::ValueResult roster=Lookup(data,size,"ai",key,value,sizeof(value));
        snprintf(key,sizeof(key),"ai%u.custom.hero",s+1u);
        const ini::ValueResult custom=Lookup(data,size,"ai",key,v2,sizeof(v2));
        unsigned hero=0u; const int custom_hero=HeroIndex(v2);
        snprintf(key,sizeof(key),"ai%u.hero_identity",s+1u);
        const bool identity_quarantined=Quarantined(data,size,key,markers);
        if (!identity_quarantined && roster == ini::VALUE_UNIQUE && custom == ini::VALUE_UNIQUE &&
            ini::Unsigned(value,0u,7u,&hero) && custom_hero >= 0 && hero == static_cast<unsigned>(custom_hero)) {
            slot.has_hero=true; slot.hero=hero; origin.hero_identity=CONFIG_ORIGIN_VALID;
        } else if (identity_quarantined || roster != ini::VALUE_ABSENT || custom != ini::VALUE_ABSENT) {
            origin.hero_identity=CONFIG_ORIGIN_INVALID; DefaultGroup(report);
        }

        snprintf(key,sizeof(key),"ai%u.custom.wargear",s+1u);
        r=Lookup(data,size,"ai",key,value,sizeof(value));
        snprintf(key,sizeof(key),"ai%u.selected_gear",s+1u);
        const bool gear_quarantined=Quarantined(data,size,key,markers);
        if (!gear_quarantined && r == ini::VALUE_UNIQUE && slot.has_hero &&
            ini::Gear(value,slot.selected_gear.ordinal,&slot.selected_gear.count)) {
            slot.selected_gear.present=true;
            // The saved hero profile may supply a missing active level below.
            // Defer native validation until that effective level is known.
            slot.selected_gear.validation=GearStructureValid(slot.selected_gear,slot.hero)
                ? CONFIG_PENDING : CONFIG_REJECTED;
            if (slot.selected_gear.validation == CONFIG_REJECTED) {
                slot.selected_gear=HeroGear(); origin.selected_gear=CONFIG_ORIGIN_INVALID; DefaultGroup(report);
            }
        } else if (gear_quarantined || r != ini::VALUE_ABSENT) {
            origin.selected_gear=CONFIG_ORIGIN_INVALID; DefaultGroup(report);
        }

        for (unsigned h=0u; h<kHeroCount; ++h) {
            HeroLoadout& profile=slot.hero_loadouts[h];
            char prefix[80]; snprintf(prefix,sizeof(prefix),"ai%u.profile.%s",s+1u,HeroToken(h));
            ReadProfileLoadout(data,size,"ai",prefix,h,native,&profile,
                               &origin.hero_profiles[h].loadout,markers,report);
            snprintf(key,sizeof(key),"ai%u.profile.%s.paint_race",s+1u,HeroToken(h));
            const ini::ValueResult pr=Lookup(data,size,"ai",key,value,sizeof(value));
            snprintf(key,sizeof(key),"ai%u.profile.%s.paint_ordinal",s+1u,HeroToken(h));
            const ini::ValueResult po=Lookup(data,size,"ai",key,v2,sizeof(v2));
            snprintf(key,sizeof(key),"ai%u.profile.%s.paint_def",s+1u,HeroToken(h));
            const ini::ValueResult pd=Lookup(data,size,"ai",key,v3,sizeof(v3));
            snprintf(key,sizeof(key),"ai%u.profile.%s.paint",s+1u,HeroToken(h));
            const bool paint_quarantined=Quarantined(data,size,key,markers);
            if (paint_quarantined) {
                origin.hero_profiles[h].paint=CONFIG_ORIGIN_INVALID; DefaultGroup(report);
            } else if (pr != ini::VALUE_ABSENT || po != ini::VALUE_ABSENT || pd != ini::VALUE_ABSENT) {
                HeroPaint paint={};
                bool ok=pr == ini::VALUE_UNIQUE && po == ini::VALUE_UNIQUE && pd == ini::VALUE_UNIQUE &&
                    ini::Unsigned(value,0u,255u,&paint.race) &&
                    ini::Unsigned(v2,0u,65536u,&paint.ordinal) &&
                    ini::Unsigned(v3,0u,65536u,&paint.definition);
                snprintf(key,sizeof(key),"%s.paint_scheme",prefix);
                ok=ok && ini::ReadPaintScheme(data,size,"ai",key,&paint.scheme);
                if (ok) {
                    paint.present=true; paint.validation=CheckPaint(native,h,paint);
                    if (paint.validation == CONFIG_REJECTED) ok=false;
                    else {
                        profile.paint=paint; origin.hero_profiles[h].paint=OriginForValidation(paint.validation);
                        if (paint.validation == CONFIG_PENDING) Pending(report);
                    }
                }
                if (!ok) { origin.hero_profiles[h].paint=CONFIG_ORIGIN_INVALID; DefaultGroup(report); }
            }
        }
        if (slot.has_hero) {
            const HeroLoadout& profile=slot.hero_loadouts[slot.hero];
            // Use the profile's level when the active level key is absent.
            // An explicitly present active level remains a coherence check.
            if (profile.has_loadout && active_level_absent) {
                slot.level=profile.level;
                if (report && report->defaulted_fields) --report->defaulted_fields;
            }
            if (slot.selected_gear.present && profile.has_loadout && (profile.level != slot.level ||
                profile.gear.count != slot.selected_gear.count ||
                memcmp(profile.gear.ordinal,slot.selected_gear.ordinal,
                       profile.gear.count * sizeof(unsigned)) != 0)) {
                slot.selected_gear=HeroGear(); origin.selected_gear=CONFIG_ORIGIN_INVALID; DefaultGroup(report);
            }
        }
        if (slot.selected_gear.present) {
            slot.selected_gear.validation=CheckGear(native,slot.hero,slot.level,slot.selected_gear);
            origin.selected_gear=OriginForValidation(slot.selected_gear.validation);
            if (slot.selected_gear.validation == CONFIG_PENDING) Pending(report);
            if (slot.selected_gear.validation == CONFIG_REJECTED) {
                slot.selected_gear=HeroGear(); DefaultGroup(report);
            }
        }
    }
    if (out->companions[0].kind == LSS_SLOT_EMPTY && out->companions[1].kind == LSS_SLOT_EMPTY) {
        out->companions[1].kind=LSS_SLOT_AI_RANDOM;
        DefaultField(report);
    }
}

void ReadHostProfiles(const unsigned char* data, unsigned size, const NativeSettingsValidation* native,
                      LastStandSettings* out, LastStandSettingsOrigins* origins,
                      bool markers, SettingsReport* report) {
    for (const HostModeDescriptor& host_mode : kHostModes) for (unsigned h=0u;h<kHeroCount;++h) {
        char prefix[80]; snprintf(prefix,sizeof(prefix),"%s.profile.%s",host_mode.prefix,HeroToken(h));
        ReadProfileLoadout(data,size,"host",prefix,h,native,HostProfileForMode(*out,host_mode.mode,h),
                           HostProfileOriginForMode(*origins,host_mode.mode,h),markers,report);
    }
}

} // namespace

namespace settings_detail {

SettingsStatus ReadV1(const unsigned char* bytes, unsigned size,
                      const NativeSettingsValidation* native,
                      LastStandSettings* out, SettingsReport* report) {
    return ReadV1WithOrigins(bytes,size,native,out,0,report);
}
SettingsStatus ReadV1WithOrigins(const unsigned char* bytes, unsigned size,
                                 const NativeSettingsValidation* native,
                                 LastStandSettings* out, LastStandSettingsOrigins* origins,
                                 SettingsReport* report) {
    if (!bytes || !out || size > kSettingsReadMax || !ini::ValidUtf8(bytes,size)) return CONFIG_MALFORMED;
    SkipBom(&bytes,&size); *out=DefaultLastStandSettings(); if (report) *report=SettingsReport();
    char value[80]; unsigned version=0u;
    if (Lookup(bytes,size,"lss","version",value,sizeof(value)) != ini::VALUE_UNIQUE ||
        !ini::Unsigned(value,1u,0xFFFFFFFFu,&version)) return CONFIG_MALFORMED;
    if (version > kSettingsVersion) return CONFIG_FUTURE_VERSION;
    if (version != kSettingsVersion) return CONFIG_MALFORMED;
    LastStandSettingsOrigins scratch={}; if (!origins) origins=&scratch;
    SetAbsentOrigins(origins);
    ini::ValueResult r=Lookup(bytes,size,"lobby","global_mode",value,sizeof(value));
    if (r != ini::VALUE_UNIQUE || !Mode(value,&out->game_mode)) DefaultField(report);
    unsigned stage=1u;
    r=Lookup(bytes,size,"lobby","native_ai_hero_stage",value,sizeof(value));
    if (r == ini::VALUE_UNIQUE && ini::Unsigned(value,0u,1u,&stage)) out->native_hero_editor_enabled=stage != 0u;
    else DefaultField(report);
    const char* diagnostic_keys[]={"logs","tracing","developer_probes"};
    bool* diagnostic_values[]={&out->diagnostics.logs,&out->diagnostics.tracing,
                               &out->diagnostics.developer_probes};
    for (unsigned i=0u; i<3u; ++i) {
        unsigned setting=0u;
        r=Lookup(bytes,size,"diagnostics",diagnostic_keys[i],value,sizeof(value));
        if (r == ini::VALUE_UNIQUE && ini::Unsigned(value,0u,1u,&setting)) *diagnostic_values[i]=setting!=0u;
        else DefaultField(report);
    }
    char invite_url[kLobbyInviteBaseUrlCapacity]={};
    r=Lookup(bytes,size,"diagnostics","LobbyInviteBaseUrl",invite_url,sizeof(invite_url));
    if (r == ini::VALUE_UNIQUE) {
        if (invite_url[0] != '\0') {
            if (IsValidLobbyInviteBaseUrlOverride(invite_url)) {
                memcpy(out->diagnostics.lobby_invite_base_url,invite_url,sizeof(out->diagnostics.lobby_invite_base_url));
            } else {
                DefaultField(report);
            }
        }
    } else if (r != ini::VALUE_ABSENT) {
        DefaultField(report);
    }
    ReadCompanions(bytes,size,native,out,origins,true,report);
    ReadHostProfiles(bytes,size,native,out,origins,true,report);
    return CONFIG_OK;
}

namespace {
bool GearSame(const HeroGear& a, const HeroGear& b) {
    if (a.present != b.present || a.count != b.count || a.has_cells != b.has_cells || a.count > kHeroGearMax)
        return false;
    for (unsigned i=0u; i<a.count; ++i)
        if (a.ordinal[i] != b.ordinal[i] || (a.has_cells && a.cells[i] != b.cells[i])) return false;
    return true;
}
bool BasicGear(const HeroGear& g, unsigned hero) {
    return GearStructureValid(g,hero);
}
bool PendingSelectedAllowed(const CompanionSettings& slot, const LastStandSettings* old,
                            unsigned index) {
    if (!old) return false;
    const CompanionSettings& previous=old->companions[index];
    return previous.has_hero && previous.hero == slot.hero && previous.level == slot.level &&
           GearSame(previous.selected_gear,slot.selected_gear);
}
bool PendingPaintAllowed(const HeroPaint& paint, const LastStandSettings* old,
                         unsigned slot, unsigned hero) {
    return old && SamePaintValues(paint,old->companions[slot].hero_loadouts[hero].paint);
}
template <typename Profile>
SettingsStatus ValidateProfileLoadout(Profile* profile, const Profile* previous, unsigned hero,
                                      const NativeSettingsValidation* native, SettingsReport* report) {
    if (!profile->has_loadout && profile->gear.present) return CONFIG_INVALID_UPDATE;
    if (!profile->has_loadout) return CONFIG_OK;
    if (profile->level < 1u || profile->level > 20u || !BasicGear(profile->gear,hero))
        return CONFIG_INVALID_UPDATE;
    profile->gear.validation=CheckGear(native,hero,profile->level,profile->gear,std::is_same_v<Profile, HostHeroProfile>);
    if (profile->gear.validation == CONFIG_REJECTED) return CONFIG_INVALID_UPDATE;
    if (profile->gear.validation == CONFIG_PENDING) {
        if (!previous || !previous->has_loadout || previous->level != profile->level ||
            !GearSame(previous->gear,profile->gear)) return CONFIG_VALIDATION_REQUIRED;
        Pending(report);
    }
    return CONFIG_OK;
}
template <typename Profile>
bool RefreshProfileLoadout(Profile* profile, unsigned hero, const NativeSettingsValidation* native,
                           SettingsReport* report) {
    if (!profile->has_loadout || profile->gear.validation!=CONFIG_PENDING) return false;
    const SettingsValidation v=CheckGear(native,hero,profile->level,profile->gear,std::is_same_v<Profile, HostHeroProfile>);
    if (v==CONFIG_REJECTED) {
        profile->has_loadout=false; profile->level=0u; profile->gear=HeroGear();
        DefaultGroup(report); return true;
    }
    if (v==CONFIG_VALID) { profile->gear.validation=v; return true; }
    Pending(report); return false;
}
template <typename Profile>
void UpdateProfileOrigin(const Profile& profile, SettingsOrigin* origin) {
    if (profile.has_loadout) *origin=OriginForValidation(profile.gear.validation);
    else if (*origin!=CONFIG_ORIGIN_INVALID) *origin=CONFIG_ORIGIN_ABSENT;
}
template <typename Profile>
bool RefreshProfileOrigin(const Profile& profile, SettingsOrigin* origin) {
    if (*origin!=CONFIG_ORIGIN_PENDING) return false;
    const SettingsOrigin next=profile.has_loadout ? OriginForValidation(profile.gear.validation)
                                                   : CONFIG_ORIGIN_INVALID;
    if (next==*origin) return false;
    *origin=next; return true;
}
} // namespace

SettingsStatus ValidateUpdate(LastStandSettings* value, const LastStandSettings* baseline,
                              const NativeSettingsValidation* native, SettingsReport* report) {
    if (!value) return CONFIG_INVALID_UPDATE;
    if (report) *report=SettingsReport();
    if (value->game_mode < LSS_MODE_VANILLA || value->game_mode > LSS_MODE_AI)
        return CONFIG_INVALID_UPDATE;
    {
        const auto* end = static_cast<const char*>(
            memchr(value->diagnostics.lobby_invite_base_url, '\0',
                   sizeof(value->diagnostics.lobby_invite_base_url)));
        if (!end) return CONFIG_INVALID_UPDATE;
        if (end != value->diagnostics.lobby_invite_base_url &&
            !IsValidLobbyInviteBaseUrlOverride(
                std::string_view(value->diagnostics.lobby_invite_base_url,
                                 static_cast<size_t>(end - value->diagnostics.lobby_invite_base_url)))) {
            return CONFIG_INVALID_UPDATE;
        }
    }
    for (unsigned s=0u; s<kCompanionCount; ++s) {
        CompanionSettings& slot=value->companions[s];
        if (!IsAiLobbySlotKind(slot.kind) || slot.level < 1u || slot.level > 20u || slot.random_level > 20u ||
            (slot.has_hero && slot.hero >= kHeroCount) ||
            (slot.selected_gear.present && (!slot.has_hero || slot.selected_gear.has_cells)))
            return CONFIG_INVALID_UPDATE;
        if (slot.selected_gear.present) {
            if (!BasicGear(slot.selected_gear,slot.hero)) return CONFIG_INVALID_UPDATE;
            slot.selected_gear.validation=CheckGear(native,slot.hero,slot.level,slot.selected_gear);
            if (slot.selected_gear.validation == CONFIG_REJECTED) return CONFIG_INVALID_UPDATE;
            if (slot.selected_gear.validation == CONFIG_PENDING) {
                if (!PendingSelectedAllowed(slot,baseline,s))
                    return CONFIG_VALIDATION_REQUIRED;
                Pending(report);
            }
        }
        for (unsigned h=0u; h<kHeroCount; ++h) {
            HeroLoadout& p=slot.hero_loadouts[h];
            const HeroLoadout* previous=baseline ? &baseline->companions[s].hero_loadouts[h] : 0;
            const SettingsStatus profile_status=ValidateProfileLoadout(&p,previous,h,native,report);
            if (profile_status!=CONFIG_OK) return profile_status;
            if (p.paint.present) {
                if (p.paint.race > 255u || p.paint.ordinal > 65536u || p.paint.definition > 65536u ||
                    !ValidHeroPaintScheme(p.paint.scheme))
                    return CONFIG_INVALID_UPDATE;
                p.paint.validation=CheckPaint(native,h,p.paint);
                if (p.paint.validation == CONFIG_REJECTED) return CONFIG_INVALID_UPDATE;
                if (p.paint.validation == CONFIG_PENDING) {
                    if (!PendingPaintAllowed(p.paint,baseline,s,h))
                        return CONFIG_VALIDATION_REQUIRED;
                    Pending(report);
                }
            }
        }
        if (slot.has_hero && slot.selected_gear.present) {
            const HeroLoadout& p=slot.hero_loadouts[slot.hero];
            if (p.has_loadout && (p.level != slot.level || p.gear.count != slot.selected_gear.count ||
                memcmp(p.gear.ordinal,slot.selected_gear.ordinal,p.gear.count * sizeof(unsigned)) != 0))
                return CONFIG_INVALID_UPDATE;
        }
    }
    if (value->companions[0].kind == LSS_SLOT_EMPTY && value->companions[1].kind == LSS_SLOT_EMPTY)
        return CONFIG_INVALID_UPDATE;
    for (const HostModeDescriptor& host_mode : kHostModes) for (unsigned h=0u;h<kHeroCount;++h) {
        HostHeroProfile* profile=HostProfileForMode(*value,host_mode.mode,h);
        const HostHeroProfile* previous=baseline ? HostProfileForMode(*baseline,host_mode.mode,h) : 0;
        const SettingsStatus profile_status=ValidateProfileLoadout(profile,previous,h,native,report);
        if (profile_status!=CONFIG_OK) return profile_status;
    }
    return CONFIG_OK;
}

SettingsStatus ValidateUpdateWithOrigins(LastStandSettings* value, LastStandSettingsOrigins* origins,
                                         const LastStandSettings* baseline,
                                         const LastStandSettingsOrigins* baseline_origins,
                                         const NativeSettingsValidation* native, SettingsReport* report) {
    if (!value || !origins) return CONFIG_INVALID_UPDATE;
    const SettingsStatus result=ValidateUpdate(value,baseline,native,report);
    if (result!=CONFIG_OK) return result;
    const LastStandSettingsOrigins* prior=baseline && baseline_origins ? baseline_origins : 0;
    if (prior) *origins=*prior; else SetAbsentOrigins(origins);
    for (unsigned s=0u;s<kCompanionCount;++s) {
        const CompanionSettings& slot=value->companions[s];
        CompanionSettingsOrigins& origin=origins->companions[s];
        // The canonical writer always emits a validated/defaulted numeric level.
        origin.active_level=CONFIG_ORIGIN_VALID;
        if (slot.has_hero) {
            if (origin.hero_identity==CONFIG_ORIGIN_INVALID) {
                const HeroLoadout& profile=slot.hero_loadouts[slot.hero];
                const bool native_valid=(slot.selected_gear.present &&
                                         slot.selected_gear.validation==CONFIG_VALID) ||
                                        (profile.has_loadout && profile.gear.validation==CONFIG_VALID);
                if (!native_valid) return CONFIG_VALIDATION_REQUIRED;
            }
            origin.hero_identity=CONFIG_ORIGIN_VALID;
        } else if (origin.hero_identity!=CONFIG_ORIGIN_INVALID) origin.hero_identity=CONFIG_ORIGIN_ABSENT;
        if (slot.selected_gear.present)
            origin.selected_gear=OriginForValidation(slot.selected_gear.validation);
        else if (origin.selected_gear!=CONFIG_ORIGIN_INVALID) origin.selected_gear=CONFIG_ORIGIN_ABSENT;
        for (unsigned h=0u;h<kHeroCount;++h) {
            const HeroLoadout& profile=slot.hero_loadouts[h];
            HeroProfileOrigins& profile_origin=origin.hero_profiles[h];
            UpdateProfileOrigin(profile,&profile_origin.loadout);
            if (profile.paint.present) profile_origin.paint=OriginForValidation(profile.paint.validation);
            else if (profile_origin.paint!=CONFIG_ORIGIN_INVALID) profile_origin.paint=CONFIG_ORIGIN_ABSENT;
        }
    }
    for (const HostModeDescriptor& host_mode : kHostModes) for (unsigned h=0u;h<kHeroCount;++h)
        UpdateProfileOrigin(*HostProfileForMode(*value,host_mode.mode,h),
                            HostProfileOriginForMode(*origins,host_mode.mode,h));
    return CONFIG_OK;
}

bool RefreshPending(LastStandSettings* value, const NativeSettingsValidation* native,
                    SettingsReport* report) {
    if (report) *report=SettingsReport();
    if (!value) return false;
    bool changed=false;
    for (unsigned s=0u; s<kCompanionCount; ++s) {
        CompanionSettings& slot=value->companions[s];
        if (slot.selected_gear.present && slot.selected_gear.validation==CONFIG_PENDING) {
            const SettingsValidation v=CheckGear(native,slot.hero,slot.level,slot.selected_gear);
            if (v==CONFIG_REJECTED) { slot.selected_gear=HeroGear(); DefaultGroup(report); changed=true; }
            else if (v==CONFIG_VALID) { slot.selected_gear.validation=v; changed=true; }
            else Pending(report);
        }
        for (unsigned h=0u; h<kHeroCount; ++h) {
            HeroLoadout& p=slot.hero_loadouts[h];
            if (RefreshProfileLoadout(&p,h,native,report)) changed=true;
            if (p.paint.present && p.paint.validation==CONFIG_PENDING) {
                const SettingsValidation v=CheckPaint(native,h,p.paint);
                if (v==CONFIG_REJECTED) { p.paint=HeroPaint(); DefaultGroup(report); changed=true; }
                else if (v==CONFIG_VALID) { p.paint.validation=v; changed=true; }
                else Pending(report);
            }
        }
    }
    for (const HostModeDescriptor& host_mode : kHostModes) for (unsigned h=0u;h<kHeroCount;++h)
        if (RefreshProfileLoadout(HostProfileForMode(*value,host_mode.mode,h),h,native,report)) changed=true;
    return changed;
}
bool RefreshPendingWithOrigins(LastStandSettings* value, LastStandSettingsOrigins* origins,
                               const NativeSettingsValidation* native, SettingsReport* report) {
    if (!value || !origins) return false;
    bool changed=RefreshPending(value,native,report);
    for (unsigned s=0u;s<kCompanionCount;++s) {
        const CompanionSettings& slot=value->companions[s];
        CompanionSettingsOrigins& origin=origins->companions[s];
        if (origin.selected_gear==CONFIG_ORIGIN_PENDING) {
            const SettingsOrigin next=slot.selected_gear.present ? OriginForValidation(slot.selected_gear.validation)
                                                                  : CONFIG_ORIGIN_INVALID;
            if (next!=origin.selected_gear) { origin.selected_gear=next; changed=true; }
        }
        for (unsigned h=0u;h<kHeroCount;++h) {
            const HeroLoadout& profile=slot.hero_loadouts[h];
            HeroProfileOrigins& profile_origin=origin.hero_profiles[h];
            if (RefreshProfileOrigin(profile,&profile_origin.loadout)) changed=true;
            if (profile_origin.paint==CONFIG_ORIGIN_PENDING) {
                const SettingsOrigin next=profile.paint.present ? OriginForValidation(profile.paint.validation)
                                                                 : CONFIG_ORIGIN_INVALID;
                if (next!=profile_origin.paint) { profile_origin.paint=next; changed=true; }
            }
        }
    }
    for (const HostModeDescriptor& host_mode : kHostModes) for (unsigned h=0u;h<kHeroCount;++h)
        if (RefreshProfileOrigin(*HostProfileForMode(*value,host_mode.mode,h),
                                 HostProfileOriginForMode(*origins,host_mode.mode,h))) changed=true;
    return changed;
}

namespace {
struct Writer { unsigned char* data; unsigned cap, size; bool ok; };
void Print(Writer* w, const char* format, ...) {
    if (!w->ok || w->size >= w->cap) { w->ok=false; return; }
    va_list args; va_start(args,format);
    const int n=vsnprintf(reinterpret_cast<char*>(w->data+w->size),w->cap-w->size,format,args);
    va_end(args);
    if (n < 0 || static_cast<unsigned>(n) >= w->cap-w->size) { w->ok=false; return; }
    w->size+=static_cast<unsigned>(n);
}
void PrintGear(Writer* w, const char* key, const unsigned* gear, unsigned count) {
    Print(w,"%s=",key);
    if (!count) Print(w,"none");
    for (unsigned i=0u; i<count; ++i) Print(w,i ? ",%u" : "%u",gear[i]);
    Print(w,"\n");
}
template <typename Profile>
void PrintProfileLoadout(Writer* w, const char* prefix, const Profile& profile) {
    if (!profile.has_loadout) return;
    char key[96];
    Print(w,"%s.level=%u\n",prefix,profile.level);
    snprintf(key,sizeof(key),"%s.wargear",prefix);
    PrintGear(w,key,profile.gear.ordinal,profile.gear.count);
    if (profile.gear.has_cells) {
        snprintf(key,sizeof(key),"%s.gear_cells",prefix);
        PrintGear(w,key,profile.gear.cells,profile.gear.count);
    }
}
const char* KindName(LssSlotKindV1 kind) {
    switch (kind) {
    case LSS_SLOT_EMPTY: return "EMPTY";
    case LSS_SLOT_AI_RANDOM: return "AI_RANDOM"; case LSS_SLOT_AI_CUSTOM: return "AI_CUSTOM";
    case LSS_SLOT_OPEN: return "OPEN"; default: return 0;
    }
}
} // namespace

bool WriteV1(const LastStandSettings& value, unsigned char* out, unsigned capacity,
             unsigned* written) {
    return WriteV1WithOrigins(value,0,out,capacity,written);
}
bool WriteV1WithOrigins(const LastStandSettings& value, const LastStandSettingsOrigins* origins,
                        unsigned char* out, unsigned capacity, unsigned* written) {
    if (!out || !written) return false;
    Writer w={out,capacity,0u,true};
    const char* mode=value.game_mode == LSS_MODE_VANILLA ? "VANILLA" :
        value.game_mode == LSS_MODE_SOLO ? "SOLO" : "AI";
    Print(&w,"[lss]\nversion=1\n\n[lobby]\nglobal_mode=%s\nnative_ai_hero_stage=%u\n"
             "\n[diagnostics]\nlogs=%u\ntracing=%u\ndeveloper_probes=%u\n",mode,
          value.native_hero_editor_enabled ? 1u : 0u, value.diagnostics.logs ? 1u : 0u,
          value.diagnostics.tracing ? 1u : 0u, value.diagnostics.developer_probes ? 1u : 0u);
    if (value.diagnostics.lobby_invite_base_url[0] != '\0') {
        Print(&w,"LobbyInviteBaseUrl=%s\n",value.diagnostics.lobby_invite_base_url);
    }
    Print(&w,"\n[ai]\n");
    for (unsigned s=0u; s<kCompanionCount; ++s) {
        const CompanionSettings& slot=value.companions[s]; const char* kind=KindName(slot.kind);
        const CompanionSettingsOrigins* origin=origins ? &origins->companions[s] : 0;
        if (!kind) return false;
        if (origin && ((origin->hero_identity==CONFIG_ORIGIN_INVALID && slot.has_hero) ||
                       (origin->selected_gear==CONFIG_ORIGIN_INVALID && slot.selected_gear.present))) return false;
        Print(&w,"ai%u.kind=%s\nai%u.level=%u\n",s+1u,kind,s+1u,slot.level);
        if (slot.random_level) Print(&w,"ai%u.random.level=%u\n",s+1u,slot.random_level);
        if (slot.has_hero) Print(&w,"ai%u.hero=%u\nai%u.custom.hero=%s\n",s+1u,slot.hero,s+1u,HeroToken(slot.hero));
        char key[80];
        if (slot.selected_gear.present) {
            snprintf(key,sizeof(key),"ai%u.custom.wargear",s+1u);
            PrintGear(&w,key,slot.selected_gear.ordinal,slot.selected_gear.count);
        }
        for (unsigned h=0u; h<kHeroCount; ++h) {
            const HeroLoadout& p=slot.hero_loadouts[h];
            if (origin && ((origin->hero_profiles[h].loadout==CONFIG_ORIGIN_INVALID && p.has_loadout) ||
                           (origin->hero_profiles[h].paint==CONFIG_ORIGIN_INVALID && p.paint.present))) return false;
            char prefix[80]; snprintf(prefix,sizeof(prefix),"ai%u.profile.%s",s+1u,HeroToken(h));
            PrintProfileLoadout(&w,prefix,p);
            if (p.paint.present) {
                Print(&w,"ai%u.profile.%s.paint_race=%u\nai%u.profile.%s.paint_ordinal=%u\n"
                         "ai%u.profile.%s.paint_def=%u\n",s+1u,HeroToken(h),p.paint.race,
                      s+1u,HeroToken(h),p.paint.ordinal,s+1u,HeroToken(h),p.paint.definition);
                char scheme[ini::kPaintSchemeTextCapacity];
                if (!ini::FormatPaintScheme(p.paint.scheme,scheme)) return false;
                if (*scheme) Print(&w,"%s.paint_scheme=%s\n",prefix,scheme);
            }
        }
    }
    bool wrote_host=false;
    for (const HostModeDescriptor& host_mode : kHostModes) for (unsigned h=0u;h<kHeroCount;++h) {
        const HostHeroProfile& profile=*HostProfileForMode(value,host_mode.mode,h);
        const SettingsOrigin* origin=origins ? HostProfileOriginForMode(*origins,host_mode.mode,h) : 0;
        if (origin && *origin==CONFIG_ORIGIN_INVALID && profile.has_loadout) return false;
        if (profile.has_loadout) {
            if (!wrote_host) { Print(&w,"\n[host]\n"); wrote_host=true; }
            char prefix[80]; snprintf(prefix,sizeof(prefix),"%s.profile.%s",host_mode.prefix,HeroToken(h));
            PrintProfileLoadout(&w,prefix,profile);
        }
    }
    bool wrote_markers=false;
    if (origins) for (unsigned s=0u;s<kCompanionCount;++s) {
        const CompanionSettingsOrigins& origin=origins->companions[s];
        if (origin.hero_identity==CONFIG_ORIGIN_INVALID) {
            if (!wrote_markers) { Print(&w,"\n[lss-invalid-v1]\n"); wrote_markers=true; }
            Print(&w,"ai%u.hero_identity=invalid\n",s+1u);
        }
        if (origin.selected_gear==CONFIG_ORIGIN_INVALID) {
            if (!wrote_markers) { Print(&w,"\n[lss-invalid-v1]\n"); wrote_markers=true; }
            Print(&w,"ai%u.selected_gear=invalid\n",s+1u);
        }
        for (unsigned h=0u;h<kHeroCount;++h) {
            if (origin.hero_profiles[h].loadout==CONFIG_ORIGIN_INVALID) {
                if (!wrote_markers) { Print(&w,"\n[lss-invalid-v1]\n"); wrote_markers=true; }
                Print(&w,"ai%u.profile.%s.loadout=invalid\n",s+1u,HeroToken(h));
            }
            if (origin.hero_profiles[h].paint==CONFIG_ORIGIN_INVALID) {
                if (!wrote_markers) { Print(&w,"\n[lss-invalid-v1]\n"); wrote_markers=true; }
                Print(&w,"ai%u.profile.%s.paint=invalid\n",s+1u,HeroToken(h));
            }
        }
    }
    if (origins) for (const HostModeDescriptor& host_mode : kHostModes) for (unsigned h=0u;h<kHeroCount;++h) {
        if (*HostProfileOriginForMode(*origins,host_mode.mode,h)==CONFIG_ORIGIN_INVALID) {
            if (!wrote_markers) { Print(&w,"\n[lss-invalid-v1]\n"); wrote_markers=true; }
            Print(&w,"%s.profile.%s.loadout=invalid\n",host_mode.prefix,HeroToken(h));
        }
    }
    if (!w.ok) return false;
    *written=w.size; return true;
}

} // namespace settings_detail
} // namespace lss
