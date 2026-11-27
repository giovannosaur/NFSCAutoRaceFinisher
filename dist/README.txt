NFSC Auto Race Finisher v1.0 (initial release)
==============================================

An ASI mod for Need for Speed Carbon that finishes races for you, and wins them.
It either teleports your car from checkpoint to checkpoint to the finish line (most
races are done in under a second), or drives it along the route at ~2000 km/h.
It only works during a race, and it waits for cutscenes and the green light.


Requirements
------------
- Need for Speed Carbon PC, NFSC.exe version 1.4
- An ASI loader, e.g. Ultimate ASI Loader (dinput8.dll in the game folder)


Installation
------------
1. Install an ASI loader if you don't have one yet.
2. Copy the "scripts" folder from this zip into your NFS Carbon folder, so you get:
     <NFS Carbon>\scripts\NFSCAutoRaceFinisher.asi
     <NFS Carbon>\scripts\NFSCAutoRaceFinisher.ini
3. Start the game and start a race.


Controls (during a race)
------------------------
  P     autopilot on / off
  Home  switch between TELEPORT and RAILS

By default the autopilot turns on by itself in every race (Mode=1). For P-only, set
Mode=0 in NFSCAutoRaceFinisher.ini. Keys, speed and everything else can be changed in
the .ini, and every setting is explained there.


Uninstall
---------
Delete both NFSCAutoRaceFinisher files from the scripts folder.
