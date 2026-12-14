<p align="center">
  <img src="docs/images/hero.png" alt="Disruptor Recompiled and its launcher" width="100%">
</p>

<p align="center">
  A native PC recompilation of <b>Disruptor</b> (PlayStation, 1996)
</p>

<p align="center">
  <a href="docs/STATUS.md"><img src="https://img.shields.io/badge/status-alpha-orange?style=for-the-badge" alt="Status: alpha"></a>
  <a href="docs/STATUS.md"><img src="https://img.shields.io/badge/campaign-playable%20start%20to%20finish-2ea043?style=for-the-badge" alt="Campaign: playable start to finish"></a>
</p>

<p align="center">
  <a href="https://github.com/RecompTeam/DisruptorRecomp"><img src="docs/images/star-project.svg" alt="Star us on GitHub. Every star means a lot to us" width="340"></a>
</p>

<p align="center">
  <a href="https://github.com/RecompTeam/DisruptorRecomp/actions/workflows/build.yml"><img src="https://img.shields.io/github/actions/workflow/status/RecompTeam/DisruptorRecomp/build.yml?label=build" alt="Build"></a>
  <a href="https://github.com/RecompTeam/DisruptorRecomp/releases"><img src="https://img.shields.io/github/v/release/RecompTeam/DisruptorRecomp?include_prereleases&amp;filter=v%2A&amp;label=release" alt="Release"></a>
  <a href="https://github.com/RecompTeam/DisruptorRecomp/releases"><img src="https://img.shields.io/github/downloads/RecompTeam/DisruptorRecomp/total" alt="Downloads"></a>
  <a href="https://github.com/RecompTeam/DisruptorRecomp/releases"><img src="https://img.shields.io/badge/platform-Windows%20%7C%20Linux%20x64-1a231b" alt="Windows and Linux x64"></a>
  <a href="docs/PLAYING.md#other-languages"><img src="https://img.shields.io/badge/i18n-EN%20%7C%20FR%20%7C%20DE%20%7C%20JA-1a231b" alt="i18n: EN | FR | DE | JA"></a>
  <a href="https://scorecard.dev/viewer/?uri=github.com/RecompTeam/DisruptorRecomp"><img src="https://img.shields.io/ossf-scorecard/github.com/RecompTeam/DisruptorRecomp?label=OpenSSF" alt="OpenSSF Scorecard"></a>
  <a href="https://discord.gg/hWbFatkXpU"><img src="https://img.shields.io/badge/Discord-join-5865F2" alt="Discord"></a>
</p>

## Quick start

1. Download from [Releases](https://github.com/RecompTeam/DisruptorRecomp/releases):
    - **Windows:** run [**DisruptorRecomp-win-Setup.exe**](https://github.com/RecompTeam/DisruptorRecomp/releases/latest/download/DisruptorRecomp-win-Setup.exe)
    - **Windows, without installing:** unpack [**DisruptorRecomp-win-Portable.zip**](https://github.com/RecompTeam/DisruptorRecomp/releases/latest/download/DisruptorRecomp-win-Portable.zip) and run `current/DisruptorLauncher.exe`
    - **Linux x64, AppImage:** download [**DisruptorRecomp.AppImage**](https://github.com/RecompTeam/DisruptorRecomp/releases/latest/download/DisruptorRecomp.AppImage), then run `chmod +x DisruptorRecomp.AppImage` and open it
    - **Linux x64, portable archive:** unpack [**DisruptorRecomp-linux-x64.tar.gz**](https://github.com/RecompTeam/DisruptorRecomp/releases/latest/download/DisruptorRecomp-linux-x64.tar.gz) and run `DisruptorRecomp/DisruptorLauncher`
2. Drop your **Disruptor (USA, SLUS-00224)** disc image on the launcher it opens
3. Press **Play**

For Steam and other game managers, see [launch options and data folders](docs/PLAYING.md#launch-from-steam-or-another-game-manager)

Bring your own disc image, with French, German and Japanese discs supported under **Disc & language**

## Launcher

- Open **Disc & language** to change the game disc or add a language
- **Disc details** shows the installed copy
- Use the arrow beside **Play** to add the game to Steam, change the close-on-start option or open the activity log
- With a controller, start from **Play** and close the launcher with **Exit** below **About**
- Both Windows downloads and the Linux AppImage include the updater
- To [update the Linux tar.gz manually](docs/PLAYING.md#install), unpack the new archive and move your `data/` folder across
- Sign in to [RetroAchievements](docs/PLAYING.md#retroachievements) and the game counts its 52 achievements

<table>
  <tr>
    <td width="50%" valign="top">
      <a href="docs/images/display.png"><img src="docs/images/display.png" alt="The Display page" width="400"></a><br>
      <b>Display</b><br>
      How the game fills your screen
    </td>
    <td width="50%" valign="top">
      <a href="docs/images/enhancements.png"><img src="docs/images/enhancements.png" alt="The Enhancements page" width="400"></a><br>
      <b>Enhancements</b><br>
      Smoother motion and a steadier picture
    </td>
  </tr>
  <tr>
    <td valign="top">
      <a href="docs/images/controls.png"><img src="docs/images/controls.png" alt="Mouse settings in the Controls page" width="400"></a><br>
      <b>Mouse</b><br>
      Turning, vertical look and the crosshair
    </td>
    <td valign="top">
      <a href="docs/images/keys.png"><img src="docs/images/keys.png" alt="The Keybindings tab" width="400"></a><br>
      <b>Keybindings</b><br>
      Click an action, press the new key
    </td>
  </tr>
  <tr>
    <td valign="top">
      <a href="docs/images/movies.png"><img src="docs/images/movies.png" alt="The Movies page" width="400"></a><br>
      <b>Movies</b><br>
      Movie filter, screen size and HD movies
    </td>
    <td valign="top">
      <a href="docs/images/audio.png"><img src="docs/images/audio.png" alt="The Audio page" width="400"></a><br>
      <b>Audio</b><br>
      Music and sound volume, bass and muting
    </td>
  </tr>
  <tr>
    <td valign="top">
      <a href="docs/images/experimental.png"><img src="docs/images/experimental.png" alt="The Experimental page" width="400"></a><br>
      <b>Experimental</b><br>
      Field of view, lighting and selection wheels
    </td>
    <td valign="top">
      <a href="docs/images/achievements.png"><img src="docs/images/achievements.png" alt="The Achievements page" width="400"></a><br>
      <b>Achievements</b><br>
      RetroAchievements sign-in and notifications
    </td>
  </tr>
</table>

## Settings

| Launcher page | Setting | Default | What it changes |
| --- | --- | --- | --- |
| **Display** | VSync | Synchronised (On) | Controls when frames are sent to the display |
| | Internal resolution scale | 4x | Renders at up to 8x the original resolution |
| | Aspect ratio | 4:3 | 16:9, 21:9, 32:9 or the window's shape |
| | Dynamic resolution | Off | Adjusts internal resolution to match the frame budget |
| **Enhancements** | 60 FPS gameplay | On | Runs gameplay at up to 60 FPS |
| | In-between frames | On (60 FPS) | Sets a target of up to 320 FPS for gameplay and menus |
| | Draw distance | Original | 1.25x draws the world a quarter farther |
| | Camera sway | Light | Choose Original, Light or Off for movement while walking |
| | Anti-aliasing (MSAA / SSAA) | Off | Smoother edges |
| | Texture filtering | Nearest (original) | Bilinear, Trilinear, Anisotropic or xBR filtering for the world and sprites |
| | Skyboxes | Enhanced | Original disc skies or enhanced skies |
| | Sprites face the camera | Off | Enemies, pickups and shots stand in the world like cut-outs and face you |
| | Ambient occlusion | On | Shades corners and the floor beneath objects |
| | Skip the logos and the title movie | Off | Skips the boot intro, also available from the arrow beside Play |
| **Controls** | Control scheme | Modern | WASD and the mouse, or the original keys |
| | Auto-switch to new weapons | On | Turn off to keep your current weapon when you find a new one |
| | Mouse turning | On | Turns the view smoothly with the mouse |
| | Mouse cursor | Automatic | Choose Always hidden to hide the pointer in the game and menus |
| | Weapon and psionic keys | Off | Bind up to two keys per weapon or power |
| | Psionic keys use the power | Off | Equips a power faster and uses it from the same key |
| | Vertical mouse look | On | Looks up and down with the 3D camera |
| | Auto-aim | Off | Uses the game's original target selection with Vertical mouse look |
| | Crosshair | On | Adds a dot, plus or ring with Vertical mouse look |
| | Crosshair size | 70% | Changes the size of the aiming mark |
| | Impact indicator | Off | Adds a separate marker showing the expected hit point |
| | Mouse wheel switching | On | Scroll for weapons, hold Shift for psionics |
| | Stick layout | Dual analog | On a gamepad the left stick moves and strafes, the right stick turns |
| | Analog movement | On | A small tilt of the movement stick lets you walk slowly |
| | Controller vibration | Off | Feel shots and hits on a controller that supports vibration |
| **Movies** | Movie filter | Smooth | Reduces compression blocks and grain |
| | Fill the screen | On | Fills the window, keeping movie proportions and cropping where needed |
| | HD movies | Off | Optional 1080p movies and upgraded opening logos |
| **Audio** | Music volume and Sound volume | 5 each | Adjusts music and sound effects separately |
| **Experimental** | Renderer | OpenGL | Vulkan is unavailable in this release |
| | Field of view | 90° | Horizontal angle from 81° to 103°, measured at 4:3 |
| | Light from shots and blasts | Off | Lights nearby surfaces and enemies, including reflected light |
| | Dynamic shadows | Off | Adds shadows and light from lamps, panels and glowing liquids |
| | Weapon and psionic wheels | Off | Selects weapons and powers on wheels |

---

<p align="center">
  <a href="docs/PLAYING.md">Player's guide</a> ·
  <a href="docs/DISC.md">Supported disc</a> ·
  <a href="CHANGELOG.md">Changelog</a> ·
  <a href="docs/STATUS.md">Status</a> ·
  <a href="docs/BUILD.md">Build from source</a> ·
  <a href="CONTRIBUTING.md">Contributing</a>
</p>
