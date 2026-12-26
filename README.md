# VRoid Avatar mod for Yakuza Kiwami (Steam)

Play as your own VRoid (`.vrm`) character. **Download: [`dist/VRoidAvatar-YakuzaKiwami.zip`](dist/VRoidAvatar-YakuzaKiwami.zip)** and follow the README inside: copy two items next to `YakuzaKiwami.exe`, drop in your `.vrm`, play.

**Status:** works in the 2025 release (`YakuzaKiwami_R.exe`, Direct3D 12). Every bone list starts with six marker bones and four repeats that spell the part's number, so no list can be taken for another part's or be recognised at a wrong offset (`tests/match_test.cpp`; up to 1.8 this went wrong once an avatar had about 30 parts). The renderer reads which registers a vertex shader uses and follows the root signature to exactly those descriptors, also for pipelines loaded from a pipeline library. If the shader is unknown, it checks the bound tables as they were at the draw call and at submission; a list that was corrected before does not count as proof that it is the one in use. Hair and cloth move on once per new pose, at a smoothed pace, and every pass that draws the same pose gets the same result, wherever the game announces the end of a frame (`EARLY=1` in `d3d12game.exe` does so in the middle of one; `sim_test` has wavering frame times). Searching upload memory is a last resort with a time limit, and can miss lists of avatars with many parts. Tested with test renderers only: `d3d12game.exe 0 busyx|busyw orig`, with `build/noshader.dll`, `build/nolayout.dll` and `build/search.dll` hiding more and more from the mod; `VROID_LIST_MAX=26` splits the avatar into more parts.

## How it works
`dinput8.dll` is loaded by the game. When the game opens the player character's `mesh.par`, the DLL builds a converted copy from the player's own installation and the avatar, caches it, and hands that to the game. Nothing on disk is modified and no game content is distributed.

- **Finding files:** the DLL hooks both Windows file functions and the game's own file lookup (code patterns from [YakuzaParless](https://github.com/SRMM-Studio/YakuzaParless)), so characters can be loose files or packed in a large archive such as `chara.par`.
- **Animations:** joints keep the game's bone names and rotations, so motions apply as authored.
- **Proportions:** an extra skeleton with the avatar's bone lengths is added to a cached `bone.par`, and the player's skeleton name is switched to it in memory. Other characters keep the original. If the game still animates the player with the original skeleton, the joints are moved to the avatar's bone lengths while drawing (`Sim::solve`).
- **Height:** measured from the player model in the installation, matched to the avatar without counting hair.
- **Textures:** solid and see-through surfaces get an atlas each (`src/atlas.cpp`), at full resolution where `MaxTextureSize` allows. Cut-outs are cut into the mesh along the outline in the texture, so nothing invisible is left to draw; only truly translucent areas use the see-through material.
- **Graphics hooks:** `src/render.cpp` (Direct3D 11) and `src/render12.cpp` (Direct3D 12).
- **Hair and cloth:** the VRM's spring bones and colliders are simulated in the DLL (`src/physics.cpp`). Each swinging joint has its own slot in a part's bone list, naming the body bone it hangs from. While the game draws those parts through Direct3D 11, `src/render.cpp` finds the bone matrices in the shader constants and applies the simulated motion to a private copy. If they are not found, hair stays rigid and `log.txt` says so.
- **Materials:** textures are packed into one atlas and use the player model's existing shaders.

## Developers
`make` builds the DLL with MinGW-w64. `tests/run.sh` checks converted models with the independent [yk_gmd_io](https://github.com/theturboturnip/yk_gmd_io) reader, `tests/wine_test.sh` runs the DLL under Wine, `tests/fuzz.py` feeds it damaged files, `tests/sim_test.cpp` checks the simulation, and `tests/d3dgame.cpp` is a small Direct3D 11 renderer for trying the whole mod under Wine.
