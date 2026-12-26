# Project status

**The full campaign is playable from start to finish.** As of 26 December 2026, there are no known issues.

[Disruptor Recompiled 0.24.0](https://github.com/RecompTeam/DisruptorRecomp/releases/tag/v0.24.0) is the first beta for Windows and Linux.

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
| [Motion](PLAYING.md#graphics-and-performance) | Choose a frame rate from **60–320 FPS**. The default is 60 FPS. |
| [Camera](PLAYING.md#camera-and-lighting) | Vertical mouse look rotates the view about 31° up or down. Panini projection reduces stretching at wide angles. The horizontal field of view ranges from 81° to 103° at 4:3. |
| [Graphics](PLAYING.md#graphics-and-performance) | OpenGL is the default renderer. Enhanced skies, ambient occlusion, dynamic lighting and dynamic shadows start on. Updates keep your saved settings. Vulkan requires a [separate source build](BUILD.md#experimental-vulkan-renderer). |
| [Controls](PLAYING.md#controls) | Use a controller or a keyboard and mouse throughout the menus. Remap buttons, save two keyboard and mouse profiles, test both sticks and preview the crosshair. Weapon and psionic selection wheels are optional. |
| [Audio](PLAYING.md#audio) and [movies](PLAYING.md#movies) | Adjust master, music and effects volume separately. The optional HD pack includes 15 movies at 1080p and three opening logos. The audio comes from your disc. |
| [RetroAchievements](PLAYING.md#retroachievements) | Sign in through the launcher to earn 52 achievements in casual mode. Hardcore mode is unavailable. |

**Use [memory card saves](PLAYING.md#saves) for long-term progress.** They carry across builds.
Save states depend on the game build and language. After an update the launcher [tries each older state once](PLAYING.md#save-states-of-an-earlier-build) and keeps the originals in `saves/old-states/`.

## Troubleshooting

If the game hangs at startup, check for a graphics driver update. This [resolved a startup freeze on AMD hardware](https://github.com/RecompTeam/DisruptorRecomp/issues/72) in 0.24.0.
To [report a problem](PLAYING.md#reporting-a-problem), open **Troubleshooting → Report a problem** in the launcher and attach the ZIP with the mission name and steps to reproduce it.

See the [changelog](../CHANGELOG.md) for changes in each release.
