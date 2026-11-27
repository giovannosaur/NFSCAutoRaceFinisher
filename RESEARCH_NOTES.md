# Research notes (NFSC.exe v1.4)

Addresses are absolute (image base `0x400000`). names that look like `Foo__3BarFv` come from symbols. everything else is described by what it does

## Hook

| What | Address | Notes |
|---|---|---|
| `GManager::Update(float dt)` | `0x648000` | thiscall, `ret 4`; prologue `53 8B 5C 24 08` (checked) |
| its vtable slot | `0x9D8A44` | patched; the original (or another mod's hook) is chained |
| `GRaceStatus::Update(float)` | `0x646B00` | called from `0x64802A` inside `GManager::Update`; prologue `83 EC 4C 53 55 56` (version check) |

## Race status / racers

| What | Address / offset |
|---|---|
| `GRaceStatus::fObj` | `[0xA98284]` |
| racer info array | `rs + 0x18 + i * 0x384` (`GRacerInfo`) |
| racer count / race state (1 = racing) / race parameters | `rs + 0x6A08` / `+0x6A14` / `+0x6A1C` |
| `GRacerInfo` → `ISimable` | `0x422730` (thiscall) |
| `GRacerInfo` race % complete (float) | `0x644730` (thiscall) |
| rank / finished | `ri + 0x34` / `ri + 0x46` (byte) |
| **laps done** | `ri + 0x4C` |
| **checkpoints done this lap** | `ri + 0x50` |
| player `ISimable` | `0x42B490(1)` → `IPlayer`, `vtbl[1]` |
| game flow state (6 = in game) | `[0xA99BBC]` |
| NIS playing | `[0xB4D964] != 0` |

## Race parameters

| What | Address |
|---|---|
| vtables (`GRaceParameters` / `GRaceCustom`) | `0x9D8688` / `0x9D8694` |
| `GetCheckpointPosition(i, Vector3&)` / `GetCheckpointDirection` | `vtbl[0]` / `vtbl[1]` (`0x63CD60` / `0x63CE40`), `ret 8` |
| checkpoint count | `0x60E5F0` (ecx = `[params+8]`, attribute `0x34AAE3FC` length), after `0x63C320` on `[params+0x0C]` / `[params+0x10]` |
| race type / laps / start / finish position | `0x6136A0` / `0x63F450` / `0x63C690` / `0x63CBA0` |

`GetCheckpointPosition` resolves the attribute collection entry `0x34AAE3FC[i]` to the referenced gameplay object
and returns that object's position. So checkpoint positions are the positions of the checkpoint triggers.

## How the game counts progress (TELEPORT)

- Checkpoints, laps and the finish are reported by the race's **Lua script** when a racer enters a trigger. The
  bindings are registered as `push func; push "name"; call register`:
  - `NotifyCheckpointReached` → `Game_NotifyCheckpointReached(ISimable*, int)` `0x65B9E0`
  - `NotifyLapFinished` → `0x65E010`
  - `NotifyRaceFinished` → `Game_NotifyRaceFinished(ISimable*)` `0x660D20`
  - `WarpPlayerToTrigger`, `AllowFinishLine`, `NotifyCountdownDone`, ...

  None of these are called from C++: the only references are the registration table.
- `Game_NotifyCheckpointReached` records the split time (`GRaceStatus::SetCheckpointTime` `0x612910`) and calls
  `GRacerInfo::StartCheckpoint(cp)` `0x644900`:
  ```
  if (cp == ri[+0x50] + 1) ri[+0x50] = cp;      // in order only
  ```
- `Game_NotifyLapFinished` → `0x647B80`: `ri[+0x4C] = laps done`, `ri[+0x50] = 0`.
- Script checkpoint `k` (1-based) = parameter checkpoint `k - 1`. This is confirmed in game: every teleport target
  was confirmed on the first try, in sprints, circuits (lap counter included) and canyon duels.
- Trigger messages: `MTriggerEnter` `0x459EABF5`, `MTriggerExit` `0xA72E4B1B`, `MTriggerInside` `0xB8AA9733`. A
  teleported car is picked up by the triggers.

## Vehicle / physics (RAILS)

| What | Address |
|---|---|
| `Game_ForceAIControl(int player)` / `Game_ClearAIControl` | `0x65C2C0` / `0x65C330` (0 = first player; idempotent) |
| `UTL::COM::Object::_IList::Find` | `0x60CB50` (ecx = `[simable+4]`) |
| `IVehicleAI` / `IVehicle` handles | `0x4036A0` / `0x403D30` |
| `IVehicleAI` simple physics on / is / off | `vtbl+0xA4` `0x40A150` / `+0xA8` `0x40A180` / `+0xAC` `0x418740` |
| AI steering target | `IVehicleAI + 0x54` (= `AIVehicle + 0x98`) |
| lane nav | `[IVehicleAI + 0x38]`: `+0x40/+0x48` pos, `+0x20/+0x24` 2D dir, `+0x30/+0x34` lateral limits, `+0x5D` valid |
| `PVehicle::SetPhysicsMode(int)` (1 simulated, 2 emulated) | `0x6D6950`, found in the `IVehicle` vtable; current mode at `+0xA8` |
| `WCollisionMgr::GetWorldHeightAtPointRigorous` | `0x816DF0`, `WCollisionMgr {0, 3}`; world loaded = `[0xB77EB8] != 0` |
| `IRigidBody` slots | 8 GetPosition, 9 GetLinearVelocity, 11 GetSpeed, 13/14/15 forward/right/up, 23 SetPosition, 24 SetLinearVelocity, 25 SetAngularVelocity, 28 SetOrientation (rows right/up/forward) |

`AIVehicle::UpdateSimplePhysics` (`0x427C70`) is the kinematic mode for far-away AI cars. The AI LOD turns it off
every frame for a car near the camera, so the mod runs its own copy in emulated physics mode (the CarbonKart
Bullet Bill technique).
