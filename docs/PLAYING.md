# Getting started

Disruptor Recompiled runs on Windows x64 and Linux x64 from your own **Disruptor (USA,
SLUS-00224)** disc image.

- Game assets are not included.
- You do not need to build the project or extract its executable.
- No PlayStation BIOS is needed. OpenBIOS is included.

Join the [community Discord](https://discord.gg/hWbFatkXpU) to talk about the
project and share feedback.

## Setup

### Install

1. Download **DisruptorRecomp-win-Setup.exe** from the
   [GitHub releases](https://github.com/RecompTeam/DisruptorRecomp/releases).
2. Verify the download against the release's published signature, then run it.
3. Setup installs the game for your Windows user, puts shortcuts on the desktop
   and in the Start menu, and opens the launcher.

To play without installing:

- Download **DisruptorRecomp-win-Portable.zip** instead.
- Unpack it into a folder of its own and run `current/DisruptorLauncher.exe`.
- Your saves and settings stay in its `data` folder.

Windows 10 or 11 x64 and a graphics driver with OpenGL 3.3 are needed.

On Linux x64:

- Download **DisruptorRecomp.AppImage**.
- Make it executable: `chmod +x DisruptorRecomp.AppImage`
- Run it.
- It needs glibc 2.35 or newer (Ubuntu 22.04, Debian 12, Fedora 36 and later)
  and OpenGL 3.3.
- Your saves and settings are kept in `~/.local/share/DisruptorRecompData`.
- The launcher updates the AppImage in place.

The Linux x64 tarball contains the launcher, game and runtime files. Extract
`DisruptorRecomp-linux-x64.tar.gz` and run `./DisruptorRecomp/DisruptorLauncher`.
The archive uses its own `data/` folder. To update it, close both the game and
the launcher, extract the new archive into an empty directory and move your
old `data/` folder into the new `DisruptorRecomp/` folder. If you already
use `--data-dir`, pass the absolute path of the existing data folder. A game manager
can also manage these files. The AppImage offers the built-in updater.

### Add your disc

1. Open **Disruptor Recompiled** from the desktop or the Start menu.
2. Press **Choose file...** and pick your USA **MODE2/2352** CUE, BIN or CHD,
   or drop the image on the launcher's window.
3. The launcher copies the image into `input/discs/SLUS-00224/` in the
   [folder of your files](#where-your-files-are), writes its CUE and checks
   the SHA-256 of every byte. A CHD stays a CHD, and the bytes checked are the
   sectors in it. Your original files stay where they are.
4. Leave **Start the game after importing** on to play at once.

After import, open **Disc & language**, then **Disc details** to see the
installed image. **Open folder** opens its directory. Keep that copy to play.
You can move your original USA image back to your collection. An optional
language disc is read from its original location.

What the launcher accepts:

- A CUE with its BIN beside it, or the BIN alone. The file names do not
  matter.
- A raw `.iso` or `.img` whose bytes match the supported dump.
- A `.chd` that chdman made of the supported dump.
- Not a cooked 2048-byte ISO, and not a PAL or Japanese disc as the game
  disc. Those discs can give the game its language, see
  [Other languages](#other-languages).

An import needs about 610 MiB of free space, about 425 MiB for a CHD.

### Play

Press **Play** on the launcher's home page. The disc is checked before every
start.

In the game's menu, pick **New Game** with the arrow keys and **Enter**, or
**Practice Mode** for a training mission.

- Open the arrow beside **Play** for **Close the launcher when the game starts**. This closes the
  launcher once the game is on the screen. It comes back if the game stops
  with an error.
- If the game stops with an error, the launcher says so in its banner, beside
  **Play**.
- **Details** opens the activity log for the error. You can also select **View activity log**
  from the arrow beside **Play** to see background checks.
- **Help** in the side bar shows this guide. F1 opens it too.
- **EXIT**, under **CREDITS** in the game's main menu, closes the game.

### Launch from Steam or another game manager

On Steam Deck, switch to Desktop Mode and exit Steam. Open the launcher,
select the arrow beside **Play** and choose **Add to Steam**. If several
accounts are available, choose the one you play with. Leave **Skip launcher
when starting from Steam** checked to start the game directly. Reopen Steam
and look for **Disruptor Recompiled** in your library.

After moving the game, choose **Manage Steam shortcut** and **Update shortcut**.
**Remove from Steam** removes only the shortcut created by this launcher.
Your game and saves stay in place.

With a controller connected, the launcher starts on **Play** or the disc
picker if you still need to import the game. Use **Exit** below **About** to
close the launcher.

Point the manager at the launcher and pass `--play` as its launch option.
Use `current/DisruptorLauncher.exe` inside a Windows installation or portable
copy, the AppImage itself, or `DisruptorLauncher` from the Linux archive.
The top-level Windows shortcut forwards arguments and exits immediately.
Managers that track play time should run the launcher directly. The launcher checks
the imported game and selected language, starts the game directly and
returns its exit code. If setup is incomplete, it writes the reason to
standard error and returns a nonzero exit code.

For example, to import a disc once and then play from the same library:

```
./DisruptorRecomp.AppImage --import "/media/games/Disruptor.chd" --data-dir "/media/games/Disruptor data"
./DisruptorRecomp.AppImage --play --data-dir "/media/games/Disruptor data"
```

Use `--verify IMAGE` to check a source disc. `--check` verifies the imported
disc and checks for the game executable, configuration, BIOS and bundled game
manifest. Open the launcher window to check save states carried over from an
older build. Prefix an image name beginning with two hyphens with `./`
or use its absolute path. Run the launcher with `--help` for the available player
commands. Opening it without a command shows its usual window.

### Older releases

Releases up to alpha.5 came as a ZIP. Install the new release with its
Setup.exe, then press **Bring saves...** in the side bar and choose the old
folder: saves, settings, keys and the imported disc come over.

A repair keeps the files it replaced in an `input/discs/.previous-*` folder.
Delete it once the repaired copy works.

## Controls

| Action | Default key or button |
| --- | --- |
| Move / strafe | W / S / A / D |
| Turn | Mouse. The Left and Right arrows too |
| Free / hold the mouse | The game holds it while its window has focus. A middle-click frees it, a left click holds it again |
| Fire / menu confirm | Left mouse / Enter |
| Menus | Point with the mouse and click, the pause menu too. On a value a left click steps it on, a right click back |
| Password | The face buttons type its symbols, the screen shows their keys. Backspace takes one back, Left on a pad |
| Psionic attack | Right mouse / F |
| Jump / menu cancel | Space |
| Use | E |
| Choose weapon / psionic | Q / R |
| Cycle weapons / psionics | Mouse wheel / Shift + mouse wheel |
| Select weapon directly | 1–9 / 0 or the keypad, when Quick Select Keys is on |
| Select psionic directly | The keys you give the powers, when Quick Select Keys is on |
| Map / pause | Tab / P or Escape |
| Settings | Options on the main menu or pause menu |
| Fullscreen | Alt+Enter |
| Skip a logo or movie | Escape |
| Back in a menu | Escape: RETURN TO MAIN MENU on a screen of the main menu, RESUME MISSION in the pause, NO while ABORT asks |
| Left / right in a menu | The arrows, or the strafe keys (A / D) on the main menu and its screens |
| Fast-forward | Hold B |
| Save / load state | Shift+F1–F11 / F1–F11 |
| See save states | LOAD GAME, under the saved games. In play, SAVE STATES under RESUME MISSION in the pause menu |
| Name a save | Type it: letters, digits, Space, Backspace and Delete. Enter moves to DONE |
| Start / end a replay capsule | Ctrl+F12 |
| Load the newest replay capsule | F12 |
| Mark the moment in a capsule | Ctrl+F11 |

The table shows the Modern scheme, which a new installation has.

**Mouse Wheel Switching** is under **Controls → Gameplay**, on at first.
Scroll down for the next owned weapon and up for the previous one. Hold either
Shift key while scrolling to cycle the psionics you own. The game keeps running,
and the existing selection list shows the choice. Scrolling never uses a psionic.

**Selection Wheels** replace both selection lists and start off.
Find **Selection Wheels** under **Controls → Gameplay**. Set the two selection buttons under **Keybindings**.

- Hold the key or gamepad button of Choose weapon or Choose psionic. In the
  Modern scheme these are **Q** and **R** until you move them.
- Point with the mouse or the left stick and let go to equip.
- The arrows and the D-pad step through what you own. An arrow you bind to an
  action other than moving or turning does not step.
- A left click or Enter confirms.
- Escape, a right click or the gamepad's cancel button cancels.
- The psionic wheel opens once you have a psionic.
- The game keeps running while a wheel is open.

**Auto-switch to new weapons** is on by default. Turn it off under
**Controls → Gameplay** in the launcher or **Controls** in the game to
keep your current weapon when you find a new one. You still collect the
weapon and its ammo. If you start empty-handed, you equip your first weapon.

**Quick Select Keys** is under **Controls → Gameplay** in the
launcher, off at first in either scheme. Each weapon and each psionic power
takes two keys. The weapons have these at first, the powers none:

| Key | Weapon |
| --- | --- |
| 1 | Baton |
| 2 | 18mm Semi |
| 3 | 18mm Auto |
| 4 | Phase Rifle |
| 5 | Phase Repeater |
| 6 | Lockon Cannon |
| 7 | AM Blaster |
| 8 | AM Cyclone |
| 9 | Zodiac |
| 0 | Plasma Lance |

- The second key is the same number on the keypad. Each press picks once.
- A key that changes the weapon or the power shows the weapon list or the
  psionics list for a second, as while its button is held. The key of the one
  already in hand shows no list.
- A baton you pick stays in hand. On its own the game takes a gun with
  ammunition instead.
- Open **Keybindings → Quick Select** to change keys in the Weapons and Psionics groups.
  Click a key, then press the new one. Delete takes a key away. Default weapon
  and psionic keys puts these back.
- A key an action has cannot go to a weapon or a power, and theirs cannot go to an
  action. The note says who has it, and Take it moves it: the one that had it gets
  the other's old key, or none. Two weapons or powers swap their keys.
- In the Modern scheme an arrow a weapon or a power has no longer walks.
- The fixed keys, Shift, Ctrl, Alt and the system key never pick. While Alt is
  held nothing is picked, so Alt+Enter stays the window's.
- Menus and the save-name screen keep their keys for their own input.
- A key that an action gets in another scheme does only that action. The table
  shows it faint.
- Blast's key still picks it once the game turns it into TeraBlast.
- **Psionic keys use the power**, under the setting and off at first, makes a
  power's key use the power too, as Psionic attack does. A power not in hand is
  used the moment the game has it ready, and the game reads its pictures from
  the disc four times as fast, so it is ready in about half the time. Holding
  the key keeps using it. While it is off the key only picks the power.

### Scheme and keys

**Control scheme** on the launcher's Controls page, and in the game's
settings, is Modern or Classic.

- **Modern:** WASD and the mouse. The left button fires, the right one uses
  psionics, the side buttons choose weapon and psionic: they are these actions'
  second keys. The Up and Down arrows also walk while no action has them.
- **Classic:** the original keys. The mouse only turns the view.

Open **Keybindings → Keyboard & Mouse**. Select a key and press the new one. If another action uses that key, choose **Reassign** to accept the change or **Cancel** to keep both bindings. Delete clears the slot. **Default keys** brings
back the scheme's own keys once you say yes. It is greyed out while the keys
are the scheme's own.

Each action takes two keys. The second may be a mouse button: click the second
key, then click it with the button. The left, the right and the two side
buttons can be given. The middle button stays the one that frees and holds the
mouse. A mouse button works while the game holds the mouse, in either scheme,
and only as a second key.

Open **Keybindings** and select **Profiles** beside the tabs. In the game you can also press P or click the left stick.
Each slot stores the action keys, secondary bindings, mouse buttons and Quick Select keys.
Choose **Save** or **Load** beside a profile. Saving over an existing profile asks for confirmation.
Older profiles without secondary bindings leave them unchanged.
Controller bindings, the control scheme and mouse settings stay unchanged.
The files are `keys-1.ini` and `keys-2.ini` beside `keybinds.ini`.

These keys do the same in both schemes and cannot be changed:

- **Escape** pauses a mission, goes back in menus and skips logos and movies.
  In a menu it goes back: RETURN TO MAIN MENU on the main menu's screens,
  RESUME MISSION in the pause, NO while ABORT asks. On the main menu itself
  and while a screen asks a question it does nothing.
- The strafe keys step left and right on the main menu and its screens, as
  the arrows do. In New Game, press A or D (the default strafe keys) or
  right-click the difficulty row to switch between Regular and Hard.
  In play and in the pause the keys strafe.
- **B** fast-forwards while held, except on the save-name screen.
- **F1 to F11** load a save state. With Shift they save one.
- **F12** loads the newest replay capsule. Ctrl+F12 records one.
- **Alt+Enter** switches between a window and fullscreen.

The keys are kept in `keybinds.ini` in the folder of your files, the second
keys in `settings.toml`. A change of scheme brings the other scheme's layout
only while the keys are a scheme's own: keys you set yourself stay.

### Mouse look

- **Mouse Look** is on at first. The mouse turns the view while the game's
  window has focus. A middle-click lets the mouse go, a click takes
  it back.
  The view moves smoothly between the game's 256 heading steps.
- **Invert X** and **Sensitivity** are under Mouse Look.
- Set **Mouse cursor** to **Always hidden** to hide the pointer in the game
  and its menus, including Save States. The crosshair keeps its own settings.
- **Vertical Look** needs Mouse Look and starts on. It tilts as fast
  as the view turns unless **Separate Y Sensitivity** is on.
- Speeds are shown as a multiple of the default speed, 1.0x.

### Aiming

- **Aim Assist** needs Vertical Look and starts off. Off, a shot goes
  where you look. On, it rises or falls to the enemy the game picks, as in the
  original. Homing shots follow their target either way.
- **Crosshair** needs Vertical Look and starts on. It puts a mark in
  the middle of the screen while you play. Its shape (a dot, a plus or a
  ring), size, colour and opacity are set under it, and the launcher shows
  how it will look. **Crosshair size** starts at 70%.
- **Impact indicator**, off at first, adds a small ring where the central
  shot is expected to meet a visible level surface with Aim Assist off. The
  central crosshair stays still and the shots themselves are unchanged.
  Set the ring's size, colour and opacity separately under Impact indicator.

### Gamepad

A connected gamepad plays beside the keyboard and mouse. The launcher's
**Controls → Controller** tab identifies the connected gamepad. Menus show
its buttons as the pad you pressed last prints them: Xbox, PlayStation,
Nintendo or GameCube.

**Stick layout** sets what the sticks do in play:

| Stick layout | Left stick | Right stick |
| --- | --- | --- |
| Dual analog, at first | Move and strafe | Turn |
| Classic | Move and turn, as the D-pad | Nothing |
| Southpaw | Turn | Move and strafe |

The original game read only the buttons, so the sticks here are an addition.
In menus the left stick works as the D-pad in every layout.

**Analog movement** lets you walk slowly with a small tilt of the movement
stick and reach full speed at the edge. It is on by default.
**Vibration** is off by default. Turn it on under Controls to feel
shots and hits on a gamepad that supports vibration.

| Xbox | PlayStation | In the game |
| --- | --- | --- |
| D-pad | D-pad | Move and turn |
| A | Cross | Fire, confirm |
| B | Circle | Jump, cancel |
| X | Square | Psionic attack |
| Y | Triangle | Use |
| LB | L1 | Choose weapon |
| RB | R1 | Choose psionic |
| LT | L2 | Strafe left |
| RT | R2 | Strafe right |
| View | Create | Map |
| Menu | Options | Pause |

- A light push of the turning stick turns slowly, for fine aim. A full push
  turns as fast as the D-pad at **Look Sensitivity** 100%, which goes from 25% to
  300%. With **Mouse Look** on, the stick's turn is smooth too.
- **Look Deadzone** sets how far the turning stick moves before it turns.
- With **Vertical Look** on, the turning stick also looks up and down.
  Vertical Look needs Mouse Look.
  **Invert Stick Y** turns that around.
- **Stick Deadzone** sets how far the moving stick goes before it counts.
  Raise it if you walk without touching the stick.
- To change a button, connect the gamepad, click the button on the launcher's
  **Keybindings → Controller** page, then press the new one. Escape cancels.
  **Default buttons** brings back the table above once you say yes. The sticks
  and the D-pad keep their places.
- The buttons are kept in `input.ini`, in the folder of your files.

## Settings

### Where to change them

Open **Options** from the main menu or the pause menu. Both menus use the same six categories as the launcher.

| Page | Settings |
| --- | --- |
| Display | Frame rate, VSync, screen, resolution scale, dynamic resolution, camera and HUD |
| Graphics | Anti-aliasing, textures, sky, lighting and renderer |
| Audio | Volume, bass and muting |
| Controls | Gameplay, mouse, controller and aiming |
| Keybindings | Keyboard, mouse and controller bindings, direct selection and two key profiles |
| System | Startup and language, plus movie playback, logging and achievement settings in the game |

The launcher has dedicated **Movies**, **Achievements** and **Troubleshooting** pages. Manage the HD movie pack and sign in to RetroAchievements there.

- Options opens on the first setting. The window stays the same size across sections. Use Up and Down or the mouse wheel to scroll through long lists
- Tab and Shift+Tab switch sections. On a controller, use the right and left triggers
- Page Up and Page Down switch tabs within a section. On a controller, use the shoulder buttons
- Use left and right to change a value. Click the number beside a slider for exact input, then press Enter
- Click the **×** in the top right to close Options. Right-click, Escape and the right face button also close Options and cancel an open list or dialog first
- Click the value beside **Default** to restore one setting, or press Backspace or the left face button
- **Reset Page** or **Reset Tab** below the sections asks for confirmation. R or the top face button opens the same dialog
- To rebind a key or button, select its slot and press the new control. Escape or D-pad left cancels capture
- Open **Controls → Controller** and press T or click the left stick to test both sticks without moving through the menu. The amber area shows the deadzone. Press Escape or the right face button to finish
- **Controls → Aiming** shows the crosshair and optional impact ring as you adjust them
- **Aspect Ratio** and **HUD Scale** show how the screen and HUD change
- **GPU Cost** and **CPU Cost** estimate the extra work a setting can add. More bars mean more work. The estimates change as you browse the choices
- **Frame Interpolation** and **Target Frame Rate** show both costs. Auto depends on your display refresh rate. **Resolution Scale**, **Anti-Aliasing**, **Texture Filtering**, **Ambient Occlusion** and **Dynamic Shadows** show GPU cost
- In **Display Mode**, choose a mode and select **Apply**. Cancel keeps the current window unchanged
- Changing **Resolution** starts a 15-second preview. Select **Keep** to save it

The game applies changes immediately where possible and marks settings that need a restart. The launcher saves changes for the next start. Its pages are locked while the game runs.

A change that cannot be written is named in red under the page's title, and
the setting stays as it was. If `settings.toml` cannot be read, the launcher's
pages say so and show no settings. Mend the file, or press **Start over with
defaults**: the file is kept beside it as `settings.unreadable.toml`.

### The launcher without a mouse

- **Tab** and the arrow keys move through a page. **Space** or **Enter**
  presses what the cursor is on. **Escape** goes back to the side bar.
- On the side bar, **Right** or **Space** opens a page and goes into it.
- **Ctrl+Tab** and **Ctrl+Shift+Tab** step through the pages. **F1** opens
  Help.
- **Enter** starts the game on the home page while no control has the cursor.
- A gamepad moves with the D-pad, presses with **A**, goes back with **B** and
  steps through the pages with **LB** and **RB**. **Start** starts the game on
  the home page.
- On Help and under What's new, **PageUp** and **PageDown**, or the gamepad's
  triggers, scroll the text.

### Display

- **Display Mode** switches between windowed, borderless and exclusive fullscreen
- **Aspect ratio**, 4:3 or wider. The main menu and its screens fill a wide
  screen: the backdrop is stretched, the logo and the text keep their shape.
  The map and loading screens stay 4:3.
- **HUD Scale** for widescreen, from 50% to 100%. The weapon in hand keeps its
  size. Below 100% the game's text is drawn a little bolder and gets a dark
  edge, so a small line stays readable. At 100% it is drawn as the game draws it.
- Shadows keep the game's own shape at 4:3 and lie flat on the floor in
  widescreen.
- **Resolution** sets the display mode in exclusive fullscreen, the nearest
  one the display has, and the window's size in a window. Borderless
  fullscreen keeps the desktop's size. Desktop, the default, takes the
  desktop's display mode.
- **Display → Dynamic Resolution** lowers the internal resolution while the graphics
  card cannot keep up and raises it back when it can. It is meant for weaker
  graphics cards, integrated ones above all. It starts off.
- Rendering uses a separate thread to help keep motion smooth.

### Graphics and performance

| Page | Setting | Default |
| --- | --- | --- |
| Display | Camera Sway | Light |
| Display | Resolution Scale | 4x |
| Display | HUD Scale | 50% |
| Graphics | View Distance | Original |
| Graphics | Anti-Aliasing | Off |
| Graphics | Texture Filtering | Nearest (original) |
| Graphics | Sky Quality | Enhanced |
| Graphics | Face Sprites Toward Camera | Off |
| Graphics | Ambient Occlusion | On |
| Display | 60 FPS Gameplay | On |
| Display | Frame Interpolation | On at 60 FPS |
| Display | Dynamic Resolution | Off |
| System | Skip Intro | Off |

Geometry correction, perspective-correct textures, gap filling, depth sorting
and smooth distance fade are built in.

- Gap filling closes small gaps between polygons.
- Smooth distance fade fades walls and floors evenly into the distance,
  where the game steps through twelve shades. Distant walls and floors fade in
  instead of appearing in blocks.
- **View Distance** offers Original and 1.25x, a quarter further.
- Depth sorting draws world polygons by their depth where the game's
  own order puts a far one over a near one.
- **Sky Quality** offers Original and Enhanced. Original keeps the disc's skies
  and flat backgrounds, with the existing widescreen and vertical look fixes.
  Enhanced adds moving cloud layers on outdoor levels, keeping their distant
  skylines and the views into space.
  The choice applies the next time the game starts.
- **Sprites face the camera** stands enemies, pickups and shots in the world
  like cut-outs that face you. Without it they turn with the view when you
  turn on the spot. Toward the screen's sides they get wider, as walls there
  do.
- **Anti-aliasing (MSAA / SSAA)** smooths edges.
  - MSAA at 2x, 4x or 8x smooths the edges of polygons and of the HUD's
    rectangles. A saved 16x reads as 8x: at 8x internal resolution with in-between frames 16x took about 40% more of the graphics card's work, with no difference we could see.
  - SSAA at the same counts also smooths textures and cut-out outlines, the
    HUD's among them, and costs the graphics card that many times the shading.
    It needs OpenGL 4.0 or its sample shading extension. Without it the card
    draws MSAA of that count.
  - A card with fewer samples uses its most.
  - Video memory grows with the count and the internal resolution.
- **Ambient occlusion** shades corners and the floor under things.
- **Skip Intro** skips the boot intro. It is also
  available from the arrow beside **Play**. Escape skips the logo or movie
  on screen while the settings menu is closed.

### Movies

Open **Movies** in the launcher or **System** in the game's settings.

- **Movie filter** starts at Smooth, which reduces compression blocks and
  grain. Original shows every source pixel as a square.
- **Fill the screen** starts on. It fills the window while keeping the movie's
  proportions and can crop the edges.
- **HD movies** is an optional download managed on the launcher's Movies
  page. Choose **Download**, then enable the switch. The pack includes 15
  movies at 1080p and three upgraded opening logos.
- One download serves the English, French, German and Japanese discs.
  Your disc supplies the original audio. Movies without a matching HD
  replacement play as usual.
- Downloads can be paused and resumed, including after closing the launcher.
  You can play while a download is paused. Use **Check for updates** to look
  for a new pack or remove the pack to reclaim its space.
- HD movies can be enabled or disabled only in the launcher. Movie filter
  is unavailable while HD movies are active. Fill the screen still applies.

### Camera and lighting

Adjust the camera under **Display** and lighting under **Graphics**.

- **Field of view** goes from 81° to 103°, measured at 4:3. It starts at the
  original 90°. Raise it to see more at the sides.
  Panini projection reduces stretching at wide angles and keeps the sky and level together.
- **Dynamic shadows** adds shadows from level lights, including sunlight and
  moonlight where available. Enemies, bodies and pickups cast shadows.
  Nearby surfaces also catch the glow of lamps, lit panels and the exit pad in Training.
  Watch for shifting orange light beside the lava on Io and in Dream, and a softer green glow along the river on Mars. Set
  `sun_lighting = false` under `[disruptor]` in `settings.toml` to turn off sunlight and moonlight while keeping other dynamic shadows.
- **Dynamic Lighting** lights nearby surfaces as shots fly, hit or
  explode. Some of that light bounces onto nearby surfaces.

Both lighting switches start on. You can turn them off separately. The game keeps any choice you already saved.

### Texture filtering

Open **Options → Graphics → Texture Filtering**. Click the value or press Enter or the bottom face button to see all eight choices.
Highlight a filter to read what it changes, the recommended choices and the default. Press Enter to apply it or cancel with Escape or a right click.

The filter estimates use scene drawing times on Rooftops at 1080p with 4x resolution scale on a GeForce RTX 4090. Actual performance varies by hardware and level.

| Filter | Effect |
| --- | --- |
| Nearest (original) | Keeps the PlayStation's sharp texels and is the default |
| Bilinear | Smooths textures up close |
| Trilinear | Also reduces shimmer on distant floors |
| Anisotropic 2x, 4x, 8x or 16x | Keeps slanted floors sharper, with more graphics card work at higher counts |
| xBR | Smooths diagonal edges in the pixel art |

The filter applies to the world and sprites. The HUD, text and menus stay
sharp. Filtering can make seams between some floor polygons more visible.

### Audio

- **Master volume** sets the loudness of everything the game plays.
- **Music volume** and **Effects Volume** adjust music and sound effects
  separately. Both start at 5 on a scale from 0 to 7.
- The game brings out detail in music and effects and softens loud peaks.
- **Bass Profile** adjusts the low end of effects, music, voices and movies.
  Original keeps the most bass and reduces rumble below 30 Hz. Reduced,
  the setting at first, softens the deepest rumble, under 80 Hz. TV speaker
  plays it as a television's own speakers did, with little under 160 Hz. The
  psionics and explosions carry most of their sound down there, and headphones
  and subwoofers play it in full.
- **Mute When Unfocused** silences the game while its window is not in
  front. It is off at first.
- **Mute Audio** silences the game and keeps the volume.

## Other languages

The game can take its language from a second disc image you own: the
French, German or Japanese release. The US disc stays the game disc and is
still needed.

### Add a language disc

- **In the launcher:** press **Add disc...** under **Language**, or drop the
  image on the window. A CUE, BIN or CHD works. The launcher checks that it
  fits your US disc and uses it where it is. It is not copied, so keep it there.
- In **Options → System**, cycle through the discs already added in the launcher. Restart the game to change languages

The **Language** list keeps every disc you added. Choose one of them or
**English** before **Play**. The **×** beside the list takes a disc off the
list and leaves its file alone. **English** in the game's menu removes the
second disc too.

### What each disc gives

- **French and German:** movies, speech, menus, messages and the hints shown
  while a mission reloads. A few long menu lines are shortened to fit.
- **Japanese:** movies, speech and hints. Its menus are in English on that
  disc too.

### Save states and languages

Save states belong to the language they were made in, because the discs are
not cut alike. With a language disc the twelve slots live in a folder of
their own, `saves/German` for the German disc. The slots are empty after a
change of language and come back when you return to it. Memory card saves do
not depend on the language.

Replay capsules also belong to their recorded disc language. Select that
language in the launcher before loading a capsule.

## RetroAchievements

The game counts the [RetroAchievements](https://retroachievements.org) set
of Disruptor: 52 achievements for finishing levels, finding hidden areas and
clearing a whole map.

- Unlocks count as casual. RetroAchievements has not approved our client for
  hardcore yet.
- Any copy of the disc counts as the USA one, a language disc too.

### Sign in

1. Open the launcher's **Achievements** page.
2. Type your RetroAchievements name and password and press **Sign in**.
3. Start the game. It signs in by itself and shows how many you have.

The password goes to retroachievements.org once and is not kept. The game
keeps the token the site gives back instead, in `retroachievements.toml` in
the folder of your files. On Windows the token is sealed for your Windows
account. A problem report never carries it. **Sign out** on the same page,
or in the game's menu, forgets it.

### In the game

Open **Options → System** to adjust unlocks and notifications. When signed in, scroll down to see the achievements and your progress.

An unlock appears in a corner of the screen with its picture and a chime.

| Setting | Default | What it changes |
| --- | --- | --- |
| Count achievements | On | Off plays without them, the account stays signed in |
| Show notifications | On | The popup of each unlock |
| Notification time | 12 seconds | 3, 5, 8, 12, 15 or 30 seconds |
| Notification corner | Top right | Any corner of the screen |
| Progress indicator | Off | A short note when a count moves |
| Unlock sound | On | The chime, at the game's volume |
| Sound file | The chime | A WAV of your own in place of the chime |
| Encore | Off | Achievements you have can trigger again |
| Unofficial achievements | On | Also the set's three unofficial ones, which the site does not record |

Encore and unofficial achievements take effect at the next start of the
game. The pictures are fetched once and kept in `achievements/badges/`.

**Sound file** under Unlock sound takes a WAV of your own: plain PCM or
32-bit float, mono or stereo, up to 10 seconds and 8 MB. The launcher
copies it to `achievements/unlock.wav` in the folder of your files, so the
original can move or go. It plays for every unlock and for a mastered set,
from the game's next start. **Default** brings the chime back. A file that
does not play leaves the chime, and the game's log says why.

### Save states and achievements

A save state keeps how far each achievement had counted, in a file beside
it. Loading the state puts the counts back, so a 100% achievement still
counts the kills before the save. The file fits that one state only. A state
made with RetroAchievements off has none, and loading it starts every count
over.

Save states work as before. In casual play they do not stop an unlock.

## Where your files are

Your saves, settings, keys and gamepad buttons, replay capsules, reports and
the imported disc are kept apart from the program, wherever an update
replaces it:

| Copy | Folder of your files |
| --- | --- |
| Installed by Setup | `%LOCALAPPDATA%\DisruptorRecompData` |
| Windows Portable ZIP | `data/` in the extracted ZIP folder |
| Linux AppImage | `$XDG_DATA_HOME/DisruptorRecompData`, normally `~/.local/share/DisruptorRecompData` |
| Linux AppImage with `--portable` | `DisruptorRecompData/` beside the AppImage |
| Linux tarball | `DisruptorRecomp/data/` in the extracted archive |
| A ZIP of alpha.5 or earlier, or a build folder | the folder of the executable |

- **Saves folder** in the launcher's side bar opens `saves/` there.
  **About** names the folder.
- An update or an uninstall leaves the folder of an installed copy alone.
  Delete it by hand to remove your saves for good.
- Setting `PSX_USER_DIR` to a whole path makes the launcher and the game use
  that folder instead.
- `--data-dir DIR` selects the folder for this invocation and takes precedence
  over `PSX_USER_DIR`. Relative paths are resolved from the working directory.
  On Linux, `--portable` selects the portable location explicitly. Use the
  same option for import and play. Existing saves stay in their original folder.

### Clean up downloads

After installation or extraction, you can delete the downloaded Setup.exe,
Portable ZIP or tarball. You can also delete an older AppImage once the new
one works. The AppImage you launch is the program itself. Leave the installed
updater's packages to the updater, including any download awaiting restart.

### Remove player data

To keep progress when removing an extracted copy, move its `data/` folder
somewhere safe first. The **Saves folder** button opens the memory cards and
save states. **About** shows the active data folder. Delete that folder only
if you intend to remove the imported disc, saves, settings and backups together.

### Bring files from an earlier copy

**Bring saves...** in the side bar brings the files of an earlier copy, such
as an unzipped older release, into this one.

1. Choose the folder of that copy.
2. The launcher lists the saves, settings, keys and gamepad buttons, capsules,
   mods and the imported disc it found.
3. It copies them once you agree. The earlier copy is left as it was.

A file here that one of them replaces is kept in `backups/replaced-<time>/`
first. The disc is not copied when this copy has one already. Save states of
the earlier build are then tried, see [Saves and updates](#saves-and-updates).
This also saves a second import after unzipping a new release.

## Saves and updates

### Updates

The launcher's home page says whether a newer release is out and offers to
download and install it.

If you run this installation with several data folders, close its other
launchers and game sessions before applying an update.
If the launcher reports player data inside the program folder, move it to a
safe location, including any BIN referenced by a CUE. Choose a data folder
outside the installation and import the saved image there before updating.

- **What's new** beside it, **Update options** and the version at the foot of
  the side bar open the **Updates** window.
- That window shows the release notes and this copy's version.
- **Check at start** there looks for a newer release each time the launcher
  opens. Switch it off to stop that.
- A portable copy is updated the same way, in its own folder, and only when
  you press the button.
- A copy unzipped from a ZIP of alpha.5 or older is updated by installing the
  new release with its Setup.exe.

Below them the home page shows what is new: in this version, or in the next one
once it is out. The notes come from [CHANGELOG.md](../CHANGELOG.md).

Before the updater installs a new version, the launcher copies `saves/` to
`backups/saves-<time>-<version>/` beside it. It keeps the newest five copies.

### Saves

- Use the game's memory card saves for long-term progress. They do not
  depend on the build. The game's password system works too.
- Memory cards and save states are stored in `saves/` in the folder of your
  files.
- LOAD GAME shows the game's saved games and, under them, SAVE STATES: the
  eleven slots with a picture, the mission, the difficulty and when each was
  saved. A saved game starts the mission its card shows: the arrows on the
  card, the strafe keys or the pad's shoulder buttons step through the
  reached missions. A state loads at once. In the pause menu SAVE STATES shows the slots alone: a state
  can be saved there too, and a load asks first. A state can be deleted in
  both, after a question.
- **Save states from v0.1.0-alpha.1 and alpha.2 are incompatible with
  v0.1.0-alpha.3.** Load a memory card save or start a new game, then make
  new save states.

### Save states of an earlier build

A save state carries the mark of the build that made it, and the game loads
only its own. When the launcher finds states of an earlier build, it tries
each one on this build in a hidden, silent run of a second.

- A state that runs is given this build's mark.
- A state that does not run stays as it was and is not tried again.
- The originals are kept in `saves/old-states/` either way.

## Reporting a problem

### Make a report

Press **Report a problem** on the launcher's **Troubleshooting** page. It
gathers into one ZIP:

- the game's log of the last two runs and the mouse log,
- your settings and keys,
- the notes the game leaves of how its last run ended and of a freeze,
- a note of the system.

The ZIP goes to `reports/` in the folder of your files and Explorer shows it.
Where Windows cannot make a ZIP, it is a folder of the same name: attach its
files. The name of your Windows user folder is cut out of paths, and your
disc image, BIOS and saves are never included.

Attach the ZIP to a
[bug report](https://github.com/RecompTeam/DisruptorRecomp/issues) with the
level and the steps that lead to the problem. For a fault in the picture, add
a replay capsule or a screen recording, see
[Recordings and capsules](#recordings-and-capsules).

### A problem you can repeat

1. Switch on **Detailed logging** on the launcher's **Troubleshooting** page.
2. Play until the problem shows, then close the game.
3. Press **Report a problem** on the same page.

The log then also says every ten seconds how the frames ran and how the
sound queue stood, and records each setting changed in the game's menu,
controllers connected and removed, and what the graphics driver complains of.
It names the sound driver and device, and during a movie it writes once a
second where the sound and the picture are and how late the sound leaves. The switch is in the game's menu
too, under **Settings → Debug**. There the driver's part starts with the
next launch.

## Recordings and capsules

### Replay capsules

A capsule records a stretch of play so that it can be replayed for
investigation. It holds a save state, the inputs, the settings and the
build's details.

- **Ctrl+F12** starts a capsule and ends it. F12 alone also ends one that is
  recording.
- **Ctrl+F11** while recording marks the moment you see a fault. The capsule
  keeps a full picture of the screen for it.
- **F12** loads the newest capsule: the game stands where that recording
  began. The save states have F1 to F11.
- Every capsule is kept in `capsules/` in the folder of your files.
- **Settings → Debug** lists them, the newest on top, with the last picture,
  time and length of each. It can load one, open their folder or delete one.
  Hold the mouse over a picture to see that capsule play.
- A capsule replays only on the build that made it. Network games record
  none.

The [replay instructions](https://github.com/RecompTeam/DisruptorRecomp/blob/v0.1.0-alpha.4/docs/BUILD.md#replay-capsules)
describe the replay tool and its limits.

## Troubleshooting

- **Missing MSVCP140 or VCRUNTIME140 DLL:** install the latest
  [x64 Visual C++ Redistributable](https://aka.ms/vc14/vc_redist.x64.exe),
  then start again. Older builds may need it. See
  Microsoft's
  [runtime download guidance](https://learn.microsoft.com/en-us/cpp/windows/latest-supported-vc-redist/).
- **Disc not found:** open the launcher and choose your original image again.
  A CUE needs its BIN where its `FILE` line says. Import from an extracted,
  writable folder.
- **Import rejected:** only the complete, unmodified USA raw dump is taken.
  Cooked ISO files, other regions, missing CUE tracks, offset tracks and
  multi-track layouts are refused. A correct raw BIN alone works too: the
  launcher writes its CUE. A CHD has to hold the same one MODE2/2352 track,
  as chdman makes it of the dump's CUE.
- **Import cancelled or interrupted:** your source files are untouched.
  Choose the image again. Incomplete data is never used to start the game.
- **Wrong disc or the game does not start:** only the supported USA revision
  works. Its BIN is 636,350,064 bytes with the SHA-256
  `3b49f9874e30c613ca9d17720716764cd76d0ac968c0acd0f53159366c0cf3a4`.
- **Slow rendering:** lower the resolution to 2x or 1x on the Display page and
  update your graphics driver. Turn off 60 FPS gameplay and in-between frames
  if they are on.
- **Mouse does not turn:** the game holds the mouse while its window has
  focus and **Mouse Look** is on or the scheme is Modern. After
  a middle-click, left-click in the window to hold it again.
- **Other problems:** see [Reporting a problem](#reporting-a-problem). Do not
  attach your game image, game assets or BIOS files.

This is an early version. The whole campaign can be played through. Small
geometry or texture faults can remain.
