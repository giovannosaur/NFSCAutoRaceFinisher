# NFSC Auto Race Finisher

An ASI mod for **Need for Speed Carbon** (`NFSC.exe` v1.4) that finishes races for you, and wins them.

There are two methods, and you can switch between them in game:

| Method | What it does | Typical time |
|---|---|---|
| **TELEPORT** (default) | Jumps the car from checkpoint to checkpoint, then across the finish line | under 1 s (2-lap circuit with 9 checkpoints: 0.67 s) |
| **RAILS** | Drives the car along the route at ~2000 km/h, steered by the game's own race AI | a few seconds to ~25 s |

The mod only works during a race. It waits for NIS cutscenes to end and for the green light before it takes over. The race AI holds the car through the countdown, so there is no jump start.

## Requirements

- Need for Speed Carbon PC, **`NFSC.exe` v1.4**. Other versions are detected, and the mod stays idle on them.
- An ASI loader, e.g. [Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader) (`dinput8.dll`).

## Installation

Copy the contents of the release zip into your game folder:

```
<NFS Carbon>\scripts\NFSCAutoRaceFinisher.asi
<NFS Carbon>\scripts\NFSCAutoRaceFinisher.ini
```

## Usage

| Key | Action |
|---|---|
| **P** | Autopilot on / off (during a race) |
| **Home** | Switch TELEPORT ↔ RAILS (during a race, also mid-race) |

With `Mode=1` (the default) the autopilot is on in every race, so you just start a race. Set `Mode=0` to use it only when you press P during a race. Keys and everything else are configurable in `NFSCAutoRaceFinisher.ini`. Every setting is commented there.

## How it works

### Method 1: RAILS

- The game's own race AI steers the player car (`Game_ForceAIControl`).
- The car is switched to the game's **emulated "simple physics" mode**. The game normally uses that mode for AI cars far away from the player (`AIVehicle::UpdateSimplePhysics`). For a car near the camera the game turns simple physics off every frame, so the mod runs its own copy of the algorithm.
- Every frame, the car is **moved directly** towards the AI's steering target, kept inside the road lane limits and snapped to the road surface, at a constant speed (default 2000 km/h).
- When the game marks the car as finished, normal physics comes back at 200 km/h and the game drives the car as usual.

This is the same technique as the Bullet Bill in CarbonKart.

### Method 2: TELEPORT

- The game doesn't count race progress by distance. The race's **Lua script** does it. When a car enters a checkpoint trigger, the script calls `Game_NotifyCheckpointReached`, then `Game_NotifyLapFinished` / `Game_NotifyRaceFinished`.
- `GRacerInfo::StartCheckpoint` only accepts the **next** checkpoint in order. The racer keeps two counters: checkpoints done this lap, and laps done.
- The mod reads those counters and teleports the car to the next checkpoint. Frame 1 lands it 8 m *before* the checkpoint, frame 2 puts it *on* the checkpoint, so the trigger sees the car crossing and inside.
- As soon as the game's counter goes up, the car jumps to the next checkpoint, then to the finish line. On circuits, the lap counter goes up and it starts again from checkpoint 1.
- Because the real trigger → script → race logic path runs, the game counts the race as a normal finish.
- Safety nets:
  - A checkpoint that isn't confirmed within 0.3 s is skipped.
  - The finish line is swept again up to 3 times.
  - If that still fails, the race is finished with RAILS.

### Shared logic

- It waits for the green light: the car moves faster than 5 km/h, or 8 s pass after the NIS ends.
- A NIS cutscene at any point drops control, and the mod takes over again afterwards.
- RAILS stuck detection: if race progress doesn't increase for 5 s, the car is teleported to the next checkpoint ahead of it.
- Hook: `GManager::Update` (vtable slot `0x9D8A44`). That's the caller of `GRaceStatus::Update`, so mods that hook the `GRaceStatus::Update` call (e.g. CarbonKart) keep working in any load order.

All addresses and findings are in [RESEARCH_NOTES.md](RESEARCH_NOTES.md).

## Known limitations

- **Score-based events** (e.g. drift) finish, but you get no score and won't win. Add their race type number to `DisabledRaceTypes`. A Debug build writes each race's type to `NFSCAutoRaceFinisher.log` (`RACE START type=...`).
- Tested race types so far: `0` (sprint), `1` (circuit), `5`, `13` (canyon duel, both legs). Other types should work, but haven't been checked.
- RAILS at very high speed can cut sharp corners. Lower `SpeedKmh` or raise `TurnRate` if the car keeps hitting walls.

## Building

**Visual Studio 2022** (v143 toolset): open `NFSCAutoRaceFinisher.sln` and build **Release | x86**. The output is `bin\Release\NFSCAutoRaceFinisher.asi`.

- **Release** has no logging at all.
- **Debug** writes `NFSCAutoRaceFinisher.log` next to the `.asi`. It logs every state change, every checkpoint the game confirms in TELEPORT mode, and each race's type number.

To copy every build straight into the game, create `NFSCAutoRaceFinisher\NFSCAutoRaceFinisher.vcxproj.user`:

```xml
<?xml version="1.0" encoding="utf-8"?>
<Project ToolsVersion="Current" xmlns="http://schemas.microsoft.com/developer/msbuild/2003">
  <PropertyGroup>
    <NFSCDir>C:\Path\To\NFS Carbon</NFSCDir>
  </PropertyGroup>
</Project>
```

**MinGW-w64** (32-bit): run `tools/build_mingw.sh` from the repository root (`DEBUG=1 sh tools/build_mingw.sh` for the logging build). The output is `bin/NFSCAutoRaceFinisher.asi`.

The whole mod is a single source file with no dependencies besides the Windows SDK.
