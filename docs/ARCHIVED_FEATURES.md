# 归档功能盘点与复用建议

当前 UI 保留 62 项配置（战斗 27 / 移动 13 / 世界 7 / 自动 10 / 显示 5）。`main_runtime.lua` 的 `M.cfg` 仍保留原始 79 个键，其中 17 个未在 UI 暴露，属于“归档但代码可能仍在”的状态。

本文盘点这 17 项在当前实际运行时中的代码状态，判断哪些可以低成本复用，哪些只是死开关。

> 结论仅针对当前本地运行时的静态审计；任何重新启用的功能都必须先在测试账号短时验证，并评估封号风险。

## 1. 归档项状态

| key | 中文含义 | 当前代码状态 | 复用判断 | 建议 |
| --- | --- | --- | --- | --- |
| `forceStealth` | 强制潜行 | `ApplyCombatFlags()` 内调用 `ForceAllCharacterStealth`，在 `forceStealth` 为真时进入 tick 条件 | **可直接复用** | 加回 cfg/UI 即可；建议 B 级，短时使用 |
| `forcePerfectDodge` | 强制完美闪避 | 战斗类（生存/辅助）。`ApplyCombatFlags()` 调用 `K2_Debug_ToggleForcePerfectDodge`，无原生入口时回退到 `ApplyAdaptiveAssist()` 的防御辅助；tick 条件已包含 | **可直接复用** | 归入战斗插件；B 级，优先候选 |
| `constellationAffix` | 星宿词条 | `ApplyConstellationAffix()` 存在，`OnTick` 每 0.45s 调用 | **代码在，但风险/稳定性未知** | 不建议直接恢复；若恢复先单账号短时验证，按 C 级对待 |
| `aimAssistOutFight` | 战斗外瞄准辅助 | `ApplyCombatCVars()` 通过 `ExecCmd('SP.DebugAimAssistOutFight ...')` 下发，已纳入 `cmdSig` | **可直接复用** | 加回 cfg/UI 即可；B 级 |
| `noHitStop` | 无受击停顿 | `ApplyCombatCVars()` 通过 `Dilation.Enable.PauseFrame` 下发，已纳入 `cmdSig` | **可直接复用** | 加回 cfg/UI 即可；A/B 级 |
| `disableAffix` | 关闭词缀系统 | `ApplyCombatCVars()` 通过 `SP.Affix.bDisableAffixSystem` 下发，已纳入 `cmdSig` | **可直接复用** | 加回 cfg/UI 即可；B 级 |
| `targetAtk` | 目标攻击力 | 战斗类（属性修改）。`ApplyAtk(val)` 通过 `ExecuteChangePlayerAttribute(ATK, v)` 与 `RoleManager.UpdateCharacterAttribute(Mod_Additive=v)` 直接改写玩家攻击力，默认 999999；全文件只有定义、无调用，且没有恢复函数 | **需补动作入口** | 一次性动作/按钮，不可只加开关；高封号风险，C 级 |
| `globalSpeed` | 全局变速 | `ApplyMovement()` / `TickMovement()` 有完整逻辑，tick 条件已包含 | **可直接复用** | 风险高，建议 C 级；若恢复必须保留自动关闭与数值钳制 |
| `globalSpeedVal` | 全局变速倍率 | 与 `globalSpeed` 绑定，Lua 有 0.1–10 钳制 | **可直接复用** | 建议限制在 1.0–2.0，短时 |
| `cheatMoveSpeed` | 作弊移动速度 | `ToggleCheatMove()` 存在，但全文件只有定义、无调用 | **需补动作入口** | 需要按钮/动作；C 级 |
| `noAirWall` | 无视空气墙 | `ApplyAirWall()` 存在，但 `noAirWall` 在 Lua 中 0 次读取，函数无调用 | **死开关，需接线** | 不建议；若需要单独验证 `ApplyAirWall` 后再接 |
| `wideCollectRange` | 扩大收集范围 | 世界类。`ApplyCollectRange(wide)` 修改 `SMC_BW_CollectionObject` 的 `AutoOperateFlyRange`（800→6000）与 `AutoOperateFlyNum`（10→60），这是游戏自动飞行/自动操作的范围；但 `wideCollectRange` 0 次读取，函数无调用 | **死开关，需接线** | 不影响「远程收集」；远程收集半径在 `RemoteCollectNearby()` 中硬编码为 2200（约 22m），可改为配置项但超出服务器交互范围可能被拒绝 |
| `horseCruiseOn` | 坐骑巡航 | 逻辑只在 `ApplyHorseFly()` 内读取；当前 `ApplyHorseFly` 仅由 `infiniteHorseFly` 离散开关触发 | **可复用但需补接线** | 若恢复，需要纳入 `cmdSig`/tick 条件；C 级 |
| `horseCruiseHeight` | 坐骑巡航高度 | 与 `horseCruiseOn` 绑定，Lua 有 5000–40000 钳制 | **可复用但需补接线** | 同上；C 级 |
| `forceStreamBoxes` | 强制加载流送区域 | `ApplyWorldQoL()` 调用 `SetForceStreamCollectionObj`，tick 条件已包含 | **可直接复用** | 加回 cfg/UI 即可；B 级 |
| `farSpecialMove` | 远距离特殊移动 | `ApplyWorldQoL()` 把最大距离从 1200 调到 8000，tick 条件已包含 | **可直接复用** | 加回 cfg/UI 即可；B 级 |
| `showAttackShapes` | 显示攻击范围 | Lua 中 0 次读取，未找到对应实现函数 | **不可直接复用** | 需要新实现；优先级低 |

## 2. 建议的复用顺序

如果后续要“从归档里挑几个重新做更新”，建议按以下顺序：

1. **低风险、代码完整**：`forcePerfectDodge`、`noHitStop`、`aimAssistOutFight`、`disableAffix`。
2. **中风险、代码完整**：`forceStealth`、`forceStreamBoxes`、`farSpecialMove`。
3. **需要补动作入口**：`targetAtk`、`cheatMoveSpeed`。
4. **高风险/需额外验证**：`globalSpeed` + `globalSpeedVal`、`horseCruiseOn` + `horseCruiseHeight`、`constellationAffix`。
5. **暂不建议**：`noAirWall`、`wideCollectRange`、`showAttackShapes`（死开关或缺少实现）。

## 3. 本次已做的相关修复

- `infiniteHorseFly`（“坐骑飞行”）此前只设置了 `HorseStaminaCostModifier=0`，`ApplyHorseFly()` 从未被调用；本次已在 `OnTick` 的离散开关块接入 `M.ApplyHorseFly(c.infiniteHorseFly)`，并增加 `[eff] horseFly ok` 日志。
- 该修复同时让 `ApplyHorseFly()` 内的 `horseCruiseOn` / `horseCruiseHeight` 分支具备被调用的前提；若以后恢复这两个归档键，还需要把它们纳入 `cmdSig` 和 tick 条件。

## 4. AF 新功能核对

- 本地基线：AF 加载器 0.1.2 对应 `main_af_v18.lua`（约 4634 行、96 个 `M.*` 函数、79 个 `M.cfg` 键）。
- 公开渠道核对（2026-12-18）：WebSearch 与 GitHub 仓库搜索未找到 AF 加载器的公开更新日志、新版本发布页或新功能清单；AF 没有公开仓库/Release 可对比。
- 本机工作区未发现新的 AF 加载器或新版 Lua 文件，只有旧 `version.dll`、dump 与既有文档。
- 如果后续拿到新版 AF：优先对比新版 `main_af_vXX.lua` 的 `M.cfg` 键和 `M.*` 函数列表，与本文件 79 项/96 函数做 diff；新增键先做依赖与风险审计，再决定是否接入 UI。

## 5. 复用前检查清单

- 新增键必须同时更新：`src/cfg_table.h`、`src/cfg_ui.h`、`M.cfg`、必要的 `src/core.cpp` 钳制/安全阀。
- 确认 Lua 中确实有 tick 调用链，而不是只有孤立函数。
- 确认关闭时能恢复原状态（尤其是 `ExecCmd`、属性、时间膨胀、坐骑状态）。
- 首次验证只开单个功能，短时使用，观察 `[eff]`/`[rt]` 日志与游戏表现。
