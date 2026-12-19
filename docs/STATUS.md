# Project status

[**Disruptor Recompiled 0.24.0**](https://github.com/RecompTeam/DisruptorRecomp/releases/tag/v0.24.0) is the first **Beta**, released on 17 December 2026.
The campaign is playable from start to finish on Windows. A Steam Deck player reached the first mission on Linux. A full Linux playthrough remains unconfirmed.

## What you need

Both platforms require a graphics driver with OpenGL 3.3 or newer.
The release page links to a VirusTotal report for each of the four signed downloads.

| Platform | Downloads | Updates |
| --- | --- | --- |
| Windows 10 or 11 x64 | Installer or portable ZIP | Built into both |
| Linux x64 with glibc 2.35 or newer | AppImage or portable tar.gz | Built into the AppImage. [Update the tar.gz manually](PLAYING.md#install). |

Supply your own [Disruptor (USA, SLUS-00224) disc image](DISC.md). The launcher verifies it before play.
You can add [French, German or Japanese](PLAYING.md#other-languages) from a matching language disc. The US disc is still required.
If you [build from source](BUILD.md#generated-game-code), you also need to generate the game code locally.

## Playing the Beta

Open **Options** from the title screen or pause with **Esc** or **P** during a mission.
The game and launcher share [six settings pages](PLAYING.md#where-to-change-them). Most changes take effect immediately.
If a new resolution leaves the screen blank, wait 15 seconds for the previous resolution to return.

| Area | Available in 0.24.0 |
| --- | --- |
| [Display](PLAYING.md#display) | The game starts at 4:3 with 4× internal resolution. Choose 1× to 8×, enable dynamic resolution or match the window up to 32:9. The widescreen HUD starts at 50%. |
| [Motion](PLAYING.md#graphics-and-performance) | **60 FPS Gameplay** and **Frame Interpolation** both start on. The display target defaults to 60 FPS and goes up to 320 FPS. Interpolation adds frames between game updates. Some objects still update at 30 Hz. |
| [Camera](PLAYING.md#camera-and-lighting) | Vertical mouse look rotates the view about 31° up or down. Panini projection reduces stretching at wide angles. The horizontal field of view ranges from 81° to 103° at 4:3. |
| [Graphics](PLAYING.md#graphics-and-performance) | OpenGL is the default renderer. Enhanced skies, ambient occlusion, dynamic lighting and dynamic shadows start on. Updates keep your saved settings. Vulkan requires a [separate source build](BUILD.md#experimental-vulkan-renderer). |
| [Controls](PLAYING.md#controls) | Use a controller or a keyboard and mouse throughout the menus. Remap buttons, save two keyboard and mouse profiles, test both sticks and preview the crosshair. Weapon and psionic selection wheels are optional. |
| [Audio](PLAYING.md#audio) and [movies](PLAYING.md#movies) | Adjust master, music and effects volume separately. The optional HD pack includes 15 movies at 1080p and three opening logos. The audio comes from your disc. |
| [RetroAchievements](PLAYING.md#retroachievements) | Sign in through the launcher to earn 52 achievements in casual mode. Hardcore mode is unavailable. |

**Use [memory card saves](PLAYING.md#saves) for long-term progress.** They carry across builds.
Save states depend on the game build and language. After an update the launcher [tries each older state once](PLAYING.md#save-states-of-an-earlier-build) and keeps the originals in `saves/old-states/`.

## What has been verified

| Platform | Evidence and limits |
| --- | --- |
| Windows | [Full campaign playability was documented in 0.17.0](https://github.com/RecompTeam/DisruptorRecomp/blob/v0.17.0/docs/STATUS.md). A full playthrough on 0.24.0 remains unconfirmed. |
| Linux and Steam Deck | A player [ran the first mission in Practice Mode](https://github.com/RecompTeam/DisruptorRecomp/issues/53#issuecomment-7443853616) on the native AppImage and reported slowdowns. Players later confirmed [HD movie playback in 0.21.0](https://github.com/RecompTeam/DisruptorRecomp/issues/64#issuecomment-7517044164) and [Play, Exit and cursor hiding on SteamOS in 0.23.0](https://github.com/RecompTeam/DisruptorRecomp/issues/70#issuecomment-7805784809). |
| Both platforms | The [0.24.0 build and tests](https://github.com/RecompTeam/DisruptorRecomp/actions/runs/49948387469) passed on Windows with MinGW-w64 and Linux with GCC. These checks run [without the game](BUILD.md#without-the-game). |

## Remaining limits

- Small gaps between polygons and occasional texture wobble can still appear. Widescreen sky and skyline checks at 16:9, 21:9 and 32:9 covered the first mission only.
- Automated tests cover 5×, 6× and 7× resolution. Individual gameplay checks at those scales remain unconfirmed.
- Broader memory card testing, volume changes across restarts and the new Options menu on a physical controller still need confirmation on 0.24.0.

If the game hangs at startup, check for a graphics driver update. This [resolved a startup freeze on AMD hardware](https://github.com/RecompTeam/DisruptorRecomp/issues/72) in 0.24.0.
To [report a problem](PLAYING.md#reporting-a-problem), open **Troubleshooting → Report a problem** in the launcher and attach the ZIP with the mission name and steps to reproduce it.

See the [changelog](../CHANGELOG.md) for changes in each release.
