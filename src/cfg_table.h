// Active M.cfg entries exposed by the plugin UI (64 total: the original 62 plus two appended
// entries; the remaining archived keys stay out of the UI).
// Entries are ordered by category: Combat, Movement, World, Automation, Display.
// Do not edit by hand without keeping src/cfg_ui.h in the same order.
#pragma once

namespace spbridge {

enum class CfgType : int { Bool = 0, Int = 1, Float = 2 };

struct CfgEntry {
    const char* key;
    CfgType type;
    double default_value;
};

inline constexpr CfgEntry kCfgTable[] = {
    // Combat (27)
    {"oneHitKill", CfgType::Bool, false},
    {"oneHitAutoMaintain", CfgType::Bool, false},
    {"oneHitTier", CfgType::Int, 2},
    {"invincible", CfgType::Bool, false},
    {"superArmor", CfgType::Bool, false},
    {"infiniteStamina", CfgType::Bool, false},
    {"infiniteEnergy", CfgType::Bool, false},
    {"infiniteUltimate", CfgType::Bool, false},
    {"infiniteWeaponEnergy", CfgType::Bool, false},
    {"unlimitedExec", CfgType::Bool, false},
    {"autoLifeSave", CfgType::Bool, false},
    {"autoDefenseAssist", CfgType::Bool, false},
    {"autoOffenseAssist", CfgType::Bool, false},
    {"atkSpeedOn", CfgType::Bool, false},
    {"atkSpeedVal", CfgType::Float, 1.8},
    {"moveSpeedAttrOn", CfgType::Bool, false},
    {"moveSpeedAttrVal", CfgType::Float, 1.45},
    {"ignoreDefOn", CfgType::Bool, false},
    {"bulletMagnetism", CfgType::Bool, false},
    {"hideDamagePop", CfgType::Bool, false},
    {"ultRecoverMult", CfgType::Float, 1.0},
    {"killAura", CfgType::Bool, false},
    {"killAuraMode", CfgType::Int, 0},
    {"killAuraInterval", CfgType::Float, 0.5},
    {"vacuumMobs", CfgType::Bool, false},
    {"vacuumDist", CfgType::Int, 260},
    {"freezeMobs", CfgType::Bool, false},

    // Movement (13)
    {"selfSpeed", CfgType::Bool, false},
    {"selfSpeedVal", CfgType::Float, 2.0},
    {"flyMode", CfgType::Bool, false},
    {"moveSpeedVal", CfgType::Int, 2000},
    {"superJump", CfgType::Bool, false},
    {"jumpVelocityVal", CfgType::Int, 1200},
    {"noFallStagger", CfgType::Bool, false},
    {"noClip", CfgType::Bool, false},
    {"infiniteHorseFly", CfgType::Bool, false},
    {"horseRaceSpeedOn", CfgType::Bool, false},
    {"horseRaceSpeedVal", CfgType::Float, 1.5},
    {"charScaleOn", CfgType::Bool, false},
    {"charScaleVal", CfgType::Float, 1.0},

    // World (7)
    {"blockRandomEncounter", CfgType::Bool, false},
    {"disableMapFog", CfgType::Bool, false},
    {"skipInteractCheck", CfgType::Bool, false},
    {"bigMapCtrlTp", CfgType::Bool, false},
    {"radarRangeBoost", CfgType::Bool, false},
    {"radarRangeMult", CfgType::Float, 3.0},
    {"collectFilter", CfgType::Int, 0},

    // Automation (10)
    {"autoRemoteCollect", CfgType::Bool, false},
    {"autoBoxTp", CfgType::Bool, false},
    {"autoBoxInterval", CfgType::Float, 1.8},
    {"autoFarmTrackedMob", CfgType::Bool, false},
    {"autoUnlockTpPoints", CfgType::Bool, false},
    {"autoLockpick", CfgType::Bool, false},
    {"autoDialogue", CfgType::Bool, false},
    {"autoSkipStory", CfgType::Bool, false},
    {"autoQte", CfgType::Bool, false},
    {"autoExpose", CfgType::Bool, false},

    // Display (5)
    {"fovBoostOn", CfgType::Bool, false},
    {"fovDelta", CfgType::Float, 18.0},
    {"hideAllHud", CfgType::Bool, false},
    {"hideUidBar", CfgType::Bool, false},
    {"hideNpcCrowd", CfgType::Bool, false},

    // Appended entries (kept at the end so existing hotkey slots 0..61 stay stable).
    {"forcePerfectDodge", CfgType::Bool, false},  // Combat
    {"remoteCollectRange", CfgType::Int, 22},     // Automation (meters, clamped 10..30)
};

inline constexpr int kCfgCount = 64;

}  // namespace spbridge
