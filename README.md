# Space Destroyers 3D: PC + Nintendo 3DS + Wii U port

A port of the Scratch game *Space Destroyers 3D* by AeEn123, made from the original `.sb3`.
It builds for **PC (SDL2 + OpenGL 2.1)**, the **Nintendo 3DS** (`.3dsx` and `.cia`, with real per-object
stereoscopic 3D) and the **Wii U** (`.wuhb` for Aroma, `.rpx` for the Homebrew Launcher; 1080p on the TV, mirrored
on the GamePad). All builds run the same game code in `src/common`. That code reproduces the Scratch scripts'
timing on a 30 Hz "Scratch frame" grid, while motion is smooth at any frame rate.

## Layout
```
src/common/      game logic (game.c), software audio mixer (audio.c), PNG + mip loader (image.c), font baking (font.c)
src/pc/          SDL2/OpenGL backend
src/3ds/         citro2d/citro3d + ndsp backend (stereo top screen, touch/HUD bottom screen)
src/wiiu/        SDL2-renderer backend (wiiu-sdl2 / GX2, TV + GamePad), meta.xml for the Homebrew Launcher
tools/           build_assets.py (asset pipeline), azahar.sh + shot.py (headless emulator testing), fonts/, bin/ (makerom, bannertool, ctrtool)
cia/app.rsf      makerom spec (title ID 000400000C5D3D00)
third_party/     minimp3, dr_wav, stb_image, stb_image_write, stb_truetype, stb_rect_pack (public domain / MIT)
NOTES.md         the Scratch behaviour this port reproduces (timings, quirks, layouts)
```

## Quick build guide
1. **Get the game file.** Open *Space Destroyers 3D* on Scratch, click "See inside", then File > Save to your computer.
   Put the `.sb3` in this folder and name it exactly `Space Destroyers 3D.sb3`. (It isn't included here because the
   music is Sega's.)
2. **Install the tools.**
   - Arch / CachyOS: `sudo pacman -S base-devel sdl2 python-numpy python-pillow librsvg ffmpeg`
   - Debian / Ubuntu: `sudo apt install build-essential libsdl2-dev libgl-dev python3-numpy python3-pil librsvg2-bin ffmpeg`
3. **PC build:** run `make pc`, then start `./build/pc/space-destroyers-3d`.
4. **3DS build (optional):** install [devkitPro](https://devkitpro.org/wiki/Getting_Started), then
   `sudo dkp-pacman -S 3ds-dev` and run:
   ```sh
   export DEVKITPRO=/opt/devkitpro DEVKITARM=/opt/devkitpro/devkitARM
   make cia    # space-destroyers-3d.cia, install with FBI
   make 3ds    # space-destroyers-3d.3dsx, for the Homebrew Launcher
   ```
5. **Wii U build (optional):** with devkitPro, `sudo dkp-pacman -S wiiu-dev wiiu-sdl2`, then `make wiiu`
   (`build/wiiu/space_destroyer.wuhb` + `.rpx`) or `make dist-wiiu` (also the Homebrew Launcher zip, into `dist/`).

## Building in detail
**The game's assets are not included in this repo.** The music is Sega's (SMS BIOS / Space Harrier), so it can't be
redistributed here. To build, download the original project from Scratch (open the project in the Scratch editor,
then File > Save to your computer) and put it in the repo root as `Space Destroyers 3D.sb3`. The asset pipeline below
extracts everything from it.

Requirements: Python 3 with numpy + Pillow, `rsvg-convert` (librsvg2-bin), `ffmpeg`, a C compiler, SDL2 dev files and
OpenGL. The 3DS build also needs devkitPro (devkitARM, libctru, citro2d, citro3d), the Wii U build devkitPPC + wut +
wiiu-sdl2 (`wuhbtool` and `elf2rpl` come with wut-tools).

```sh
make assets          # sb3 -> build/assets/{pc,3ds,cia,wiiu} + src/common/costumes_gen.h  (SVGs rendered with rsvg)
make pc              # build/pc/space-destroyers-3d + build/pc/assets/
export DEVKITPRO=/opt/devkitpro DEVKITARM=/opt/devkitpro/devkitARM
make 3ds             # space-destroyers-3d.3dsx
make cia             # space-destroyers-3d.cia (uses tools/bin/makerom + bannertool)
make wiiu            # build/wiiu/space_destroyer.rpx + .wuhb (DEVKITPRO defaults to /opt/devkitpro)
make wiiu-sdl        # build/wiiu-sdl/space_destroyer: the Wii U backend on desktop SDL2, for testing
make dist-wiiu       # dist/: space_destroyer.wuhb, space_destroyer.rpx, space_destroyer_hbl.zip
make dist            # dist/: .cia, .3dsx, space-destroyers-3d-linux.zip + the Wii U files
```
The asset pipeline regenerates everything from `Space Destroyers 3D.sb3`:
- The SVG costumes are rendered at high resolution for PC (enough for 4K at the largest sizes Scratch allows), at
  the exact size needed for the 3DS top screen (power-of-two, RGBA8) and for a 1080p Wii U TV picture.
- Transparent pixels get colour bled into them (push-pull), so there are no dark fringes. Mipmaps are built at load
  time with an alpha-weighted box filter.
- The music and sound files are copied **unmodified** (44.1 kHz / 22.05 kHz MP3s and the original WAVs) and decoded
  at runtime.
- It also makes the 3DS Home Menu banner (from the Thumbnail art), the 48×48 icon, and the banner jingle (the first
  2.9 s of the Intro, faded out).

Windows: the code is plain C99 + SDL2 + OpenGL loaded through `SDL_GL_GetProcAddress`. A MinGW build should only
need `-lmingw32 -lSDL2main -lSDL2 -lopengl32` in place of `-lGL`. It has not been tested.

## Controls
| Action | PC keyboard / mouse | PC gamepad | 3DS | Wii U (GamePad / Pro Controller) |
|---|---|---|---|---|
| Move | WASD / arrow keys | left stick / D-pad | Circle Pad / D-Pad | left stick / D-pad (Wii Remote sideways: D-pad) |
| Steer like Scratch's mobile mode | click-drag (tap = shoot) | | drag on the touch screen (tap = shoot) | drag on the GamePad screen (tap = shoot) |
| Shoot | Space | A | A | A (Wii Remote: 2) |
| Speed up / down | E / Q | RB, RT / LB, LT | R, ZR / L, ZL | R, ZR / L, ZL |
| Pause | Enter or P, or click Pause | Start | START or touch Pause | + or touch Pause |
| Back to title | Esc | Back (not during a game) | the pause screen's "Quit to title" | none: a run ends at game over, as in Scratch |
| Exit | close the window | | SELECT on the title, or HOME | HOME, then Close |
| Title menu | mouse hover + click, arrows + Enter, Space = Play | D-pad + A, B = back | D-Pad + A, B = back, START = play, or touch | D-pad + A, B = back, + = play, or touch; L/R = number of stars |
| Toggle music | 1 or the Toggle Music button | Y | X or the Toggle Music button | X / Y or the button |
| 3D colour shimmer (off by default) | | | touch the switch on the title or pause screen | |
| Fullscreen | F11 | | | |

SELECT (3DS), MINUS (Wii U) and the gamepad Back button (PC) do nothing during a game, paused or not, so a missed
START / + can't throw a run away. On touch screens a tap is generous: a touch released within 40 stage units of where
it started, or any touch shorter than 0.35 s, shoots (Scratch's own rule, under 10 units, almost never fired on a
resistive screen).

3D colour shimmer is a 3DS-only option. With the 3D slider up, your bullets and the ammo pellets are drawn in
opposite colours for each eye (they keep their normal colour cycling), which makes them shimmer. With the slider
down they look normal. The setting is saved with the records.

The original's secrets are still there: Up, Down, Left, Right, B, A (on the 3DS that's the D-Pad, then B, A) and
Q W E R T Y.

## Notes on faithfulness
- The objects and spawners run as Scratch threads would, in the same order on a 30 Hz tick. That keeps the
  original's shared-costume quirk: the star spawner picks up the costume that the power-up, planet or bullet thread
  last switched to. In the original this is why power-ups and planets come in bunches.
- One deliberate difference: Scratch keeps sprites fenced inside the stage and caps their size, so the original's
  planets stuck to the screen edges. The port doesn't copy that. Stars and planets fly off the edges and keep growing
  as they get close.
- The two music mixes (Intro→Main and Options intro→Options select) are decoded in lockstep and crossfaded like the
  original's two sprite volumes, so they can never drift apart.
- The world records start at the project's cloud values (687.19 s / 1348). Local bests are saved:
  - PC: `~/.local/share/AeEn123/Space Destroyers 3D/records.txt`
  - 3DS: `sdmc:/3ds/space-destroyers-3d/records.txt`
- Multiplayer relied on Scratch cloud variables, so the Toggle Multiplayer button is left out.
- Wii U: the `.wuhb` loads its assets from `fs:/vol/content/`, the `.rpx` from `sd:/wiiu/apps/space_destroyer/content/`.
- On real 3DS hardware, audio needs `sdmc:/3ds/dspfirm.cdc` (dump it with DSP1). Without it the game runs silently.

## Installing
- **3DS:** install `space-destroyers-3d.cia` with FBI (it appears on the Home Menu), or put
  `space-destroyers-3d.3dsx` in `sdmc:/3ds/` for the Homebrew Launcher.
- **Wii U, Aroma:** copy `space_destroyer.wuhb` to `sd:/wiiu/apps/`. It shows up on the Wii U Menu; everything is
  built in.
- **Wii U, old Homebrew Launcher (Haxchi / CBHC):** unzip `space_destroyer_hbl.zip` to the root of the SD card. That
  gives `sd:/wiiu/apps/space_destroyer/` with `space_destroyer.rpx`, `meta.xml`, `icon.png` and a `content/` folder
  (art, music, fonts). The `content/` folder must stay next to the `.rpx`.
- Wii U records and the music setting are saved to `sd:/wiiu/apps/space_destroyer/records.txt` (both versions).

## Headless testing
- PC: set `SD3D_SEED`, `SD3D_FIXED_DT` and `SD3D_SCRIPT`, for example:
  `"0:move=60,-10;4:shot=title.png;4.5:down=space;4.7:up=space;10:shot=game.png;11:quit"`.
  Actions are `down`/`up`=<SDL key name>, `move`=x,y (stage coords), `mdown`, `mup`, `shot`=file, `size`=WxH and
  `quit`. `SD3D_ASSETS` overrides the asset directory.
- 3DS: `tools/azahar.sh start|stop|key|shot` drives Azahar on an Xvfb display.
- Wii U: `make wiiu-sdl` runs the same backend on desktop SDL2 with `SD3D_SEED`, `SD3D_FIXED_DT`, `SD3D_WINDOW`,
  `SD3D_ASSETS`, `SD3D_SAVE` and `SD3D_SCRIPT` (acts: `down`/`up`=key or `pad:<n>`, `touch=x,y`, `untouch`, `shot`,
  `quit`; see `src/wiiu/main_wiiu.c`). The `.wuhb` and `.rpx` run in Cemu 2.6 under Xvfb + a window manager (OpenGL
  backend; with no audio device set `<TVDevice></TVDevice>` in settings.xml or the game never starts). Cemu has no
  HOME Menu overlay, so the HOME path is only testable on hardware.

## Credits and licences
The game and art are by AeEn123. The music is Sega's (Sega Master System BIOS music / Space Harrier), credited in the game,
and is not included here.
Fonts: Grand9K Pixel (see `tools/fonts/Grand9K-Pixel-LICENSE.txt`), Liberation Sans (SIL OFL) and DejaVu Sans
(Bitstream Vera licence). Their licence files are in `tools/fonts/` and in the Linux zip.

## Screenshots
See [`screenshots/`](screenshots). There are no prebuilt downloads, since builds would contain the music.

There's also a separate Nintendo DS / DS Lite port: [space-destroyers-3d-ds](https://github.com/AeEn123AI/space-destroyers-3d-ds).
