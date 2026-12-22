# VRoid Avatar mod for Yakuza Kiwami (Steam)

Play as your own VRoid (`.vrm`) character. **Download: [`dist/VRoidAvatar-YakuzaKiwami.zip`](dist/VRoidAvatar-YakuzaKiwami.zip)** and follow the README inside: copy two items next to `YakuzaKiwami.exe`, drop in your `.vrm`, play.

**Status:** tested against synthetic files in the game's formats, not yet inside the real game.

## How it works
`dinput8.dll` is loaded by the game. When the game opens the player character's `mesh.par`, the DLL builds a converted copy from the player's own installation and the avatar, caches it, and hands that to the game. Nothing on disk is modified and no game content is distributed.

- **Animations:** joints keep the game's bone names and rotations, so motions apply as authored.
- **Proportions:** an extra skeleton with the avatar's bone lengths is added to a cached `bone.par`, and the player's skeleton name is switched to it in memory. Other characters keep the original.
- **Height:** measured from the player model in the installation, matched to the avatar without counting hair.
- **Materials:** textures are packed into one atlas and use the player model's existing shaders.

## Developers
`make` builds the DLL with MinGW-w64. `tests/run.sh` checks converted models with the independent [yk_gmd_io](https://github.com/theturboturnip/yk_gmd_io) reader, `tests/wine_test.sh` runs the DLL under Wine, `tests/fuzz.py` feeds it damaged files.
