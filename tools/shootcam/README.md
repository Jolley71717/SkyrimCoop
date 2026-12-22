# ShootCam

A test helper for taking pictures of a session. It is a small SKSE plugin of its own: not part of SkyrimCoop's build, and in
no release. The head of `ShootCam.cpp` says all it does and the whole list of its commands (the free camera, the HUD, the
character menu's sliders).

- It listens on 127.0.0.1:7792 only and wants a token, made new at each start, in `ShootCam.token` beside SKSE's logs.
- It hooks nothing, passes nothing to the console, and loads or makes no save.
- It writes its log (`ShootCam.log`) and the token file. The game's own screenshot is refused unless the game was started with
  `SHOOTCAM_PICTURES=1`.
- Put it into `Data\SKSE\Plugins` with the game closed, and take it out the same way.

Build, from committed source only:

    powershell -File tools\shootcam\build.ps1 -Tree <built SkyrimCoop checkout> -Out <folder>
