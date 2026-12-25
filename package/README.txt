VRoid Avatar mod for Yakuza Kiwami (Steam)
==========================================
Play as your own VRoid character. Your avatar uses the player's animations,
keeps its own proportions, and is scaled to the player character's height.

INSTALL
1. In Steam: right-click Yakuza Kiwami > Manage > Browse local files.
2. Find the folder that contains YakuzaKiwami.exe (YakuzaKiwami_R.exe in the 2025 release; often "media").
3. Copy dinput8.dll and the VRoidAvatar folder there.
4. In VRoid Studio, export your character as .vrm. Put that file in the
   VRoidAvatar folder.
5. Start the game from Steam as usual.

The first time each outfit appears, loading takes a little longer.

THROWING OFF THE TOP
In some scenes the player character throws off his jacket or shirt. To choose
what your avatar takes off:
1. Start the game once with your avatar, then close it.
2. Open VRoidAvatar\Clothing\Stays on. There is one picture per texture; the
   orange area shows where the avatar wears it.
3. Move the pictures that belong to the top into the folder "Thrown off".
4. Start the game again. To undo it, move the pictures back.
Until you choose something, the avatar stays dressed.
VRoid Studio leaves out skin that is hidden under clothes when it exports, so
there can be a hole where the top was. Choosing only the outer layer (a jacket
over a shirt, for example) avoids that.
If the top should also come off in another outfit: log.txt lists the outfits as
"converting ..."; add a part of that name to ShirtlessOutfits in settings.ini,
separated by a comma.

CHANGE AVATAR
Put another .vrm in the VRoidAvatar folder. The newest file is used.

UNINSTALL
Delete dinput8.dll and the VRoidAvatar folder. The game's own files are
never changed.

SHIN RYU MOD MANAGER USERS
If the game folder already has a dinput8.dll, do not replace it. Copy the
"mods" folder from "Only if you use Shin Ryu Mod Manager" instead, plus the
VRoidAvatar folder, and enable "VRoid Avatar" in the manager.

IF THE AVATAR DOES NOT APPEAR, OR HAIR AND CLOTHES DO NOT MOVE
Close the game and send log.txt from the VRoidAvatar folder to the mod author,
together with diagnostic.bin if that file is there.
It lists how the game asked for its character files.

STEAM DECK / LINUX
Set this as the game's launch option:  WINEDLLOVERRIDES="dinput8=n,b" %command%

GOOD TO KNOW
- Hair, skirts and loose clothing swing using the physics set up in VRoid
  Studio. Too wild or too stiff? Change PhysicsStrength in settings.ini.
  Physics=0 switches it off.
- The face does not move (no lip sync or expressions).
- Because the avatar keeps its own proportions, hands may not quite meet
  props or other characters in cutscenes and throws.
- Texture quality: MaxTextureSize in settings.ini.
- If something looks wrong, see log.txt in the VRoidAvatar folder. If other
  characters look distorted, set OwnProportions=0 in settings.ini.

This mod contains no game files. It is not affiliated with SEGA or pixiv.
Follow the usage terms of any avatar you did not make yourself.
