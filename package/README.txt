VRoid Avatar mod for Yakuza Kiwami (Steam)
==========================================
Play as your own VRoid character. Your avatar uses the player's animations,
keeps its own proportions, and is scaled to the player character's height.

INSTALL
1. In Steam: right-click Yakuza Kiwami > Manage > Browse local files.
2. Find the folder that contains YakuzaKiwami.exe (usually "media").
3. Copy dinput8.dll and the VRoidAvatar folder there.
4. In VRoid Studio, export your character as .vrm. Put that file in the
   VRoidAvatar folder.
5. Start the game from Steam as usual.

The first time each outfit appears, loading takes a little longer.

CHANGE AVATAR
Put another .vrm in the VRoidAvatar folder. The newest file is used.

UNINSTALL
Delete dinput8.dll and the VRoidAvatar folder. The game's own files are
never changed.

SHIN RYU MOD MANAGER USERS
If the game folder already has a dinput8.dll, do not replace it. Copy the
"mods" folder from "Only if you use Shin Ryu Mod Manager" instead, plus the
VRoidAvatar folder, and enable "VRoid Avatar" in the manager.

STEAM DECK / LINUX
Set this as the game's launch option:  WINEDLLOVERRIDES="dinput8=n,b" %command%

GOOD TO KNOW
- Hair, skirts and loose clothing swing using the physics set up in VRoid
  Studio. Too wild or too stiff? Change PhysicsStrength in settings.ini.
  Physics=0 switches it off.
- The face does not move (no lip sync or expressions).
- In cutscenes, joints may sit where the original character's do, because the
  game shares that skeleton between characters.
- If something looks wrong, see log.txt in the VRoidAvatar folder. If other
  characters look distorted, set OwnProportions=0 in settings.ini.

This mod contains no game files. It is not affiliated with SEGA or pixiv.
Follow the usage terms of any avatar you did not make yourself.
