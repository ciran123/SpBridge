-- Generic AI-generated Lua runtime template for SpBridge.
-- Contains no game-specific APIs; demonstrates the cfg/tick/effect contract.
local M = {}

M._ver = 1
M._tickCount = 0
M._lastError = nil
M._effSummary = ""

M.cfg = {
    oneHitKill = false,
    oneHitAutoMaintain = false,
    oneHitTier = 2,
    invincible = false,
    superArmor = false,
    infiniteStamina = false,
    infiniteEnergy = false,
    infiniteUltimate = false,
    infiniteWeaponEnergy = false,
    unlimitedExec = false,
    autoLifeSave = false,
    autoDefenseAssist = false,
    autoOffenseAssist = false,
    atkSpeedOn = false,
    atkSpeedVal = 1.8,
    moveSpeedAttrOn = false,
    moveSpeedAttrVal = 1.45,
    ignoreDefOn = false,
    bulletMagnetism = false,
    hideDamagePop = false,
    ultRecoverMult = 1.0,
    killAura = false,
    killAuraMode = 0,
    killAuraInterval = 0.5,
    vacuumMobs = false,
    vacuumDist = 260,
    freezeMobs = false,
    selfSpeed = false,
    selfSpeedVal = 2.0,
    flyMode = false,
    moveSpeedVal = 2000,
    superJump = false,
    jumpVelocityVal = 1200,
    noFallStagger = false,
    noClip = false,
    infiniteHorseFly = false,
    horseRaceSpeedOn = false,
    horseRaceSpeedVal = 1.5,
    charScaleOn = false,
    charScaleVal = 1.0,
    blockRandomEncounter = false,
    disableMapFog = false,
    skipInteractCheck = false,
    bigMapCtrlTp = false,
    radarRangeBoost = false,
    radarRangeMult = 3.0,
    collectFilter = 0,
    autoRemoteCollect = false,
    remoteCollectRange = 22,
    autoBoxTp = false,
    autoBoxInterval = 1.8,
    autoFarmTrackedMob = false,
    autoUnlockTpPoints = false,
    autoLockpick = false,
    autoDialogue = false,
    autoSkipStory = false,
    autoQte = false,
    autoExpose = false,
    fovBoostOn = false,
    fovDelta = 18.0,
    hideAllHud = false,
    hideUidBar = false,
    hideNpcCrowd = false,
    forcePerfectDodge = false,
}

function M.NoteEffect(key, ok, detail)
  local text = key .. (ok and " ok" or (" fail: " .. tostring(detail)))
  M._effSummary = text
  xprint("[eff] " .. text)
end

function M.OnTickInner()
  M._tickCount = M._tickCount + 1
  local c = M.cfg
  local active = 0
  if c.oneHitKill then active = active + 1 end
  if c.invincible then active = active + 1 end
  if c.selfSpeed then active = active + 1 end
  if c.fovBoostOn then active = active + 1 end
  if c.hideAllHud then active = active + 1 end
  if active > 0 and M._tickCount % 60 == 0 then
    xprint(string.format("[rt] tick=%d active_switches=%d", M._tickCount, active))
  end
end

function M.OnTick()
  local ok, err = pcall(M.OnTickInner)
  if not ok then
    M._lastError = tostring(err)
    xprint("[rt] OnTick error: " .. tostring(err))
  end
end

function M.EnsureTick()
  xprint("[rt] SPBridge Lua runtime v" .. tostring(M._ver) .. " ready")
  return true
end

xprint("[rt] SPBridge Lua runtime v" .. tostring(M._ver) .. " loaded")
return M
