// Chinese labels, categories and widget hints for the 64 active M.cfg entries.
// Order matches src/cfg_table.h (grouped by category, with appended entries at the end).
#pragma once

namespace spbridge {

enum class CfgGroup : int { Combat = 0, Movement, World, Automation, Display, Count };

struct CfgUiEntry {
    const char* key;
    const char* label;
    CfgGroup group;
    float min_value;   // Float entries only (slider range)
    float max_value;
    double step;       // Int entries only (input_double step)
    double fast_step;
};

inline constexpr const char* kCfgGroupLabels[] = {"战斗", "移动", "世界", "自动", "显示"};

inline constexpr CfgUiEntry kCfgUiTable[] = {
    // Combat (27)
    {"oneHitKill", "一击必杀", CfgGroup::Combat, 0.0f, 0.0f, 1.0, 1.0},
    {"oneHitAutoMaintain", "维持一击", CfgGroup::Combat, 0.0f, 0.0f, 1.0, 1.0},
    {"oneHitTier", "一击档位（0/1/2）", CfgGroup::Combat, 0.0f, 0.0f, 1.0, 1.0},
    {"invincible", "无敌", CfgGroup::Combat, 0.0f, 0.0f, 1.0, 1.0},
    {"superArmor", "霸体", CfgGroup::Combat, 0.0f, 0.0f, 1.0, 1.0},
    {"infiniteStamina", "无限体力", CfgGroup::Combat, 0.0f, 0.0f, 1.0, 1.0},
    {"infiniteEnergy", "无限能量", CfgGroup::Combat, 0.0f, 0.0f, 1.0, 1.0},
    {"infiniteUltimate", "无限大招", CfgGroup::Combat, 0.0f, 0.0f, 1.0, 1.0},
    {"infiniteWeaponEnergy", "无限武器能量", CfgGroup::Combat, 0.0f, 0.0f, 1.0, 1.0},
    {"unlimitedExec", "无限处决", CfgGroup::Combat, 0.0f, 0.0f, 1.0, 1.0},
    {"autoLifeSave", "自动保命", CfgGroup::Combat, 0.0f, 0.0f, 1.0, 1.0},
    {"autoDefenseAssist", "自动防御", CfgGroup::Combat, 0.0f, 0.0f, 1.0, 1.0},
    {"autoOffenseAssist", "自动攻击", CfgGroup::Combat, 0.0f, 0.0f, 1.0, 1.0},
    {"atkSpeedOn", "攻速加成", CfgGroup::Combat, 0.0f, 0.0f, 1.0, 1.0},
    {"atkSpeedVal", "攻速倍率", CfgGroup::Combat, 1.0f, 2.0f, 1.0, 1.0},
    {"moveSpeedAttrOn", "移速属性加成", CfgGroup::Combat, 0.0f, 0.0f, 1.0, 1.0},
    {"moveSpeedAttrVal", "移速属性倍率", CfgGroup::Combat, 1.0f, 2.0f, 1.0, 1.0},
    {"ignoreDefOn", "无视防御", CfgGroup::Combat, 0.0f, 0.0f, 1.0, 1.0},
    {"bulletMagnetism", "子弹磁吸", CfgGroup::Combat, 0.0f, 0.0f, 1.0, 1.0},
    {"hideDamagePop", "隐藏伤害数字", CfgGroup::Combat, 0.0f, 0.0f, 1.0, 1.0},
    {"ultRecoverMult", "大招回能倍率", CfgGroup::Combat, 1.0f, 10.0f, 1.0, 1.0},
    {"killAura", "击杀光环", CfgGroup::Combat, 0.0f, 0.0f, 1.0, 1.0},
    {"killAuraMode", "光环模式（0/1）", CfgGroup::Combat, 0.0f, 0.0f, 1.0, 1.0},
    {"killAuraInterval", "光环间隔（秒）", CfgGroup::Combat, 0.1f, 3.0f, 1.0, 1.0},
    {"vacuumMobs", "聚怪", CfgGroup::Combat, 0.0f, 0.0f, 1.0, 1.0},
    {"vacuumDist", "聚怪距离", CfgGroup::Combat, 0.0f, 0.0f, 10.0, 50.0},
    {"freezeMobs", "冻结怪物", CfgGroup::Combat, 0.0f, 0.0f, 1.0, 1.0},

    // Movement (13)
    {"selfSpeed", "自身加速", CfgGroup::Movement, 0.0f, 0.0f, 1.0, 1.0},
    {"selfSpeedVal", "自身速度", CfgGroup::Movement, 0.5f, 2.0f, 1.0, 1.0},
    {"flyMode", "飞行", CfgGroup::Movement, 0.0f, 0.0f, 1.0, 1.0},
    {"moveSpeedVal", "飞行/步行速度", CfgGroup::Movement, 0.0f, 0.0f, 100.0, 500.0},
    {"superJump", "超级跳跃", CfgGroup::Movement, 0.0f, 0.0f, 1.0, 1.0},
    {"jumpVelocityVal", "跳跃速度", CfgGroup::Movement, 600.0f, 2500.0f, 50.0, 200.0},
    {"noFallStagger", "落地无硬直", CfgGroup::Movement, 0.0f, 0.0f, 1.0, 1.0},
    {"noClip", "穿墙", CfgGroup::Movement, 0.0f, 0.0f, 1.0, 1.0},
    {"infiniteHorseFly", "坐骑飞行", CfgGroup::Movement, 0.0f, 0.0f, 1.0, 1.0},
    {"horseRaceSpeedOn", "坐骑竞速", CfgGroup::Movement, 0.0f, 0.0f, 1.0, 1.0},
    {"horseRaceSpeedVal", "竞速倍率", CfgGroup::Movement, 1.0f, 2.2f, 1.0, 1.0},
    {"charScaleOn", "角色缩放", CfgGroup::Movement, 0.0f, 0.0f, 1.0, 1.0},
    {"charScaleVal", "缩放比例", CfgGroup::Movement, 0.3f, 3.0f, 1.0, 1.0},

    // World (7)
    {"blockRandomEncounter", "屏蔽遭遇", CfgGroup::World, 0.0f, 0.0f, 1.0, 1.0},
    {"disableMapFog", "关闭迷雾", CfgGroup::World, 0.0f, 0.0f, 1.0, 1.0},
    {"skipInteractCheck", "跳过交互", CfgGroup::World, 0.0f, 0.0f, 1.0, 1.0},
    {"bigMapCtrlTp", "地图传送", CfgGroup::World, 0.0f, 0.0f, 1.0, 1.0},
    {"radarRangeBoost", "雷达增强", CfgGroup::World, 0.0f, 0.0f, 1.0, 1.0},
    {"radarRangeMult", "雷达倍率", CfgGroup::World, 1.0f, 5.0f, 1.0, 1.0},
    {"collectFilter", "收集挡位", CfgGroup::Automation, 0.0f, 0.0f, 1.0, 1.0},

    // Automation (10)
    {"autoRemoteCollect", "远程收集", CfgGroup::Automation, 0.0f, 0.0f, 1.0, 1.0},
    {"autoBoxTp", "传送开箱", CfgGroup::Automation, 0.0f, 0.0f, 1.0, 1.0},
    {"autoBoxInterval", "开箱间隔（秒）", CfgGroup::Automation, 0.9f, 5.0f, 1.0, 1.0},
    {"autoFarmTrackedMob", "刷追踪怪", CfgGroup::Automation, 0.0f, 0.0f, 1.0, 1.0},
    {"autoUnlockTpPoints", "解锁传送点", CfgGroup::Automation, 0.0f, 0.0f, 1.0, 1.0},
    {"autoLockpick", "自动开锁", CfgGroup::Automation, 0.0f, 0.0f, 1.0, 1.0},
    {"autoDialogue", "自动对话", CfgGroup::Automation, 0.0f, 0.0f, 1.0, 1.0},
    {"autoSkipStory", "跳过剧情", CfgGroup::Automation, 0.0f, 0.0f, 1.0, 1.0},
    {"autoQte", "自动 QTE", CfgGroup::Automation, 0.0f, 0.0f, 1.0, 1.0},
    {"autoExpose", "自动识破", CfgGroup::Automation, 0.0f, 0.0f, 1.0, 1.0},

    // Display (5)
    {"fovBoostOn", "视野增强", CfgGroup::Display, 0.0f, 0.0f, 1.0, 1.0},
    {"fovDelta", "视野增量", CfgGroup::Display, 0.0f, 25.0f, 1.0, 1.0},
    {"hideAllHud", "隐藏 HUD", CfgGroup::Display, 0.0f, 0.0f, 1.0, 1.0},
    {"hideUidBar", "隐藏底栏", CfgGroup::Display, 0.0f, 0.0f, 1.0, 1.0},
    {"hideNpcCrowd", "隐藏人群", CfgGroup::Display, 0.0f, 0.0f, 1.0, 1.0},

    // Appended entries (same order as cfg_table.h).
    {"forcePerfectDodge", "完美闪避", CfgGroup::Combat, 0.0f, 0.0f, 1.0, 1.0},
    {"remoteCollectRange", "远程收集范围（米）", CfgGroup::Automation, 10.0f, 30.0f, 1.0, 1.0},
};

static_assert(sizeof(kCfgUiTable) / sizeof(kCfgUiTable[0]) == 64);

}  // namespace spbridge
