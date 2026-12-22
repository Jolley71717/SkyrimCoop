# ShootCam

A test helper for taking pictures of a session. It is a small SKSE plugin of its own: not part of SkyrimCoop's build, and in
no release. The head of `ShootCam.cpp` says all it does and the whole list of its commands (the free camera, the HUD, the
character menu's sliders).

- It listens on 127.0.0.1:7795 only and wants a token, made new at each start, in `ShootCam.token` beside SKSE's logs.
- It hooks nothing, passes nothing to the console, and loads or makes no save.
- It writes its log (`ShootCam.log`) and the token file. The game's own screenshot is refused unless the game was started with
  `SHOOTCAM_PICTURES=1`.
- Put it into `Data\SKSE\Plugins` with the game closed, and take it out the same way.

Build, from committed source only:

    powershell -File tools\shootcam\build.ps1 -Tree <built SkyrimCoop checkout> -Out <folder>

`players.sh` drives two games with it (the one on this PC and the VM's, reached as `tools/rig` reaches them): a new character in
each, its face by `face.sh`, then its place and pose for each picture. Its head has the commands. It reads its lists from
`faces/` and `out/` beside it, which are made for each session and are not kept here. It loads and makes no save, and stops at a
message box, a loaded save, autosaves left on or a taken port. `ids.txt` names every form, place and race the lists may use, all of the
game's own five files; `players.sh lists` checks them without a game, and every other command checks them first.
