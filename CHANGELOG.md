# Changelog

What changed in each release. The launcher shows the section of its own version on its home page.

## v0.25.0

### Optimizations Optimizations Optimizations

- Reduced GPU work when drawing the crosshair, lighting and shadows
- The game can now reuse the paused scene while you change settings

### Fixes

- In Prison, choosing a psionic power or picking up your first weapon no longer jolts the camera
- The psionic power icon no longer lights up the room in 4:3
- Fixed a gap beside the starting grille and a piece of floor sticking through a wall in The Gauntlet
- Fixed mouse clicks landing on the wrong option after a window resize
- Moving the mouse between main menu items now plays the menu sound

## v0.24.0

Disruptor Recompiled is now in Beta. There are no gameplay changes in this release

### In-game Options

- This is the first version of the new Options menu. We'll keep improving it and welcome all your feedback
- Pause with Esc or P and open Options to change settings without leaving your mission
- Use a controller or keyboard and mouse throughout the menu
- Preview the size of your HUD and crosshair as you adjust them
- See all eight texture filters at once, with tips on which one to choose

### Controls and menus

- Save two keyboard and mouse layouts with your favourite weapon and psionic shortcuts
- Remap controller buttons and test how your sticks respond
- In Practice Mode, B now takes you back on the default Xbox layout
- With Mouse Cursor set to Automatic, the pointer stays hidden when you pause with a controller

### Launcher and defaults

- Find field of view under Display and lighting under Graphics in both menus
- Dynamic Shadows and Dynamic Lighting are now on by default
- Widescreen HUD Scale starts at 50% to give you a clearer view
- Updating keeps your saved settings

## v0.23.0

### Downloads

- Windows builds include the Visual C++ runtime. Extract the portable ZIP and run `current/DisruptorLauncher.exe`
- Linux AppImage downloads and updates use the same refreshed AppImage runtime
- The GitHub download table links each file to its VirusTotal report

## v0.22.0

### Dynamic lighting and shadows

- More detailed shadows follow enemies as they move past lights
- Lamps, panels and glowing liquids cast their colour onto nearby surfaces
- Exit teleporters pulse gently as beams of light rise from the rim
- Each mission has its own balance of light from the sky and the lights indoors

### Performance and responsiveness

- Steadier motion in busy areas and quicker response to the mouse and sticks
- The main menu and pause screen follow your In-between frames target
- Water and lava keep moving smoothly when you stand still

### Weapons and psionic powers

- Updated effects for every weapon, including enemy fire
- Extra animation frames make impacts and explosions look smoother
- Cleaner Shock bolts and smoother enemy movement
- Turn off Auto-switch to new weapons under Controls → Keybindings to keep your current weapon on pickup

### Sound

- Clearer music and less distortion when loud effects overlap
- Less rumble when collecting several Drain orbs in a row
- Restored pause menu sounds and added cues for Save States and Options

### Steam Deck and controllers

- Choose Add to Steam beside Play to start the game directly from your library
- Press confirm to play or choose Exit below About to close the launcher
- Set Mouse cursor to Always hidden to keep the pointer out of menus and Save States

### Camera

- Nearby walls look straighter and distant enemies stay visible when you turn towards them

### Vulkan

- We're working on the Vulkan renderer
- Vulkan is greyed out under Experimental → Renderer in 0.22.0 and OpenGL remains the default

## v0.21.0

### Camera and enhanced skies

- Real three-dimensional vertical look with Panini projection to reduce wide-angle stretching
- Vertical mouse look is enabled by default
- Enhanced skies with moving atmospheres, distant station towers, Neptune, a revised Earth and moonlit mountain silhouettes
- Original or Enhanced skyboxes under Enhancements
- Demos use the selected field of view

### Performance and display

- Less CPU and GPU work when matching and drawing geometry in regular and In-between frames
- Reduced video memory use at high internal resolutions without lowering the visible resolution
- More efficient depth drawing, gap filling and geometry uploads
- Skip unnecessary intermediate-frame preparation when native gameplay already matches the 60 FPS target
- Improved frame delivery under load and when a display forces synchronized swaps

### Effects and controls

- Smoother Blast, TerraBlast and Drain animation
- Continuous liquid motion on Mars, Io and Dream
- Mouse wheel switches weapons, Shift with the wheel switches psionics, enabled by default
- Optional Impact indicator with separate size, colour and opacity, off by default
- Mouse settings grouped into Mouse look, Aiming and Weapons and psionics
- Gamepad triggers work in Load Game with custom Fire and Confirm bindings
- Fixed the impact marker after weapon changes and during lift movement

### Save states

- Redesigned pause Save States screen with the game visible behind its panel
- Fixed mouse hover highlighting in save state confirmations

### Level and picture fixes

- Fixed reported geometry gaps at steep viewing angles and during fast turns
- Fixed the reported wall and window openings in Training (Mission 1)
- Improved distant building visibility and fog on Chemical Factory (Mission 2)
- Fixed disappearing door surfaces in Rooftops (Mission 3)
- Fixed HUD transparency and sky clipping in Jupiter Station (Mission 4)
- Fixed reported floor and ceiling gaps on Mars (Mission 6)
- Fixed lava escaping its boundaries, floor seams and an incorrect railing texture on Io (Mission 8)
- Fixed camera jumps, vanishing floors, white wall flashes and Blast floor gaps on Dream (Mission 11)
- Fixed unintended coloured light from weapon and psionic selection lists

### Compatibility

- Fixed HD movie playback in the Linux AppImage
- Fixed Windows portable startup on FAT32 and exFAT drives
- Request the high-performance GPU on Windows systems with switchable graphics
- More useful graphics adapter details in troubleshooting reports
- Signed Windows payload manifest for file verification

## v0.20.0

### HD movies

- Optional 443.5 MB pack with 15 movies at 1080p and three upgraded opening logos
- Download, enable, update or remove the pack from Movies in the launcher
- Pause and resume downloads across launcher restarts
- One pack for all four disc languages, with original disc audio and native-video fallback

### Performance and display

- Less CPU and GPU work during gameplay and In-between frames
- More efficient dynamic lighting, audio mixing and disc reads
- Lower launcher CPU usage while idle
- In-between frames defaults to On at 60 FPS
- Ambient occlusion defaults to On

### Audio

- Fixed excessive bass and clipping when several Drain pickups overlap
- Music volume and Sound volume adjust music and effects independently
- Fixed a music-loop fault that could leave the next mission silent
- Removed duplicate volume controls from the pause menu

### Settings and controls

- One In-between frames row with an on/off switch and exact FPS entry from 30 to 320
- Hover over question marks for graphics settings help and recommendations
- Camera sway calls its original mode Original
- Fixed mouse capture moving the camera during mission loading
- Options in the main menu and pause menu opens in-game Settings
- Save States remains visible when Settings is open over the pause menu

### Level and picture fixes

- Repaired the wall and ceiling around the final doorway in Training (Mission 1)
- Fixed sky flashes on Triton (Mission 5) after leaving the pause menu

### Saves and stability

- Safer save and memory card writes, retaining existing previews and achievement progress if a replacement save fails
- Reject replay capsules from a different disc language
- Recovery from repeated slow NVIDIA VSync swaps without changing the saved setting
- Troubleshooting reports no longer overwrite one another when created in the same second

## v0.19.0

### Experimental

- Field of view from 81° to 103°, with the original 90° as the default
- Dynamic shadows from level lights, including sun and moon shadows where available
- Light from shots and blasts lights nearby surfaces and bounces off them
- The two lighting options start off and can be enabled separately

### Performance and display

- Less CPU work during gameplay
- Smoother Blast shockwaves, with fewer stalls and gaps in the picture
- Fixed VSync with regular and in-between frames
- Steadier world surfaces as they fade into distance fog during in-between frames

### Movies and startup

- Movies fill the window by default, keeping their proportions and cropping the edges where needed
- The launcher has a Movies page with Movie filter and Fill the screen
- Skip the logos and the title movie is also available from the Play menu
- Startup skips the OpenBIOS animation

### Settings and controls

- Camera sway under Enhancements offers Normal, Light and Off, with Light as the default
- Music volume and Sound volume move from General Options to Audio
- Controls groups action bindings and direct weapon and psionic keys under Keybindings
- Crosshair size starts at 70%
- Weapon and psionic wheels is under Experimental in the launcher and Controls in the game
- Fixed analog movement and right-stick turning dropping out in parts of a mission
- Geometry correction, perspective-correct textures, gap filling, depth sorting and smooth distance fade are applied automatically
- Smooth turning follows Mouse turning, and the render thread starts automatically
- The in-game settings window remembers its size between starts
- The launcher distinguishes an open launcher from a game already running
- Escape exits Credits even when the mouse is inactive
- Fixed the game view briefly showing through the main menu when you stop a demo

### Level and picture fixes

- Steadier death poses for the tall robots with In-between frames enabled
- Closed gaps where ceilings, walls and floors meet in Training (Mission 1) and Fortress (Mission 13)
- Repaired missing pillar surfaces and a bright sliver by a door in Fortress
- Smoother ripples across the joins in the Fortress pools
- Blended tile joins in mission 7's sky
- Fixed surfaces disappearing at the edges of wide views when walking close to walls
- The room on your side of a closed doorway stays visible when you stand beside it
- Fixed geometry gaps during the teleport effect
- Fixed thin gaps at the right edge of held weapon sprites in widescreen

## v0.18.0

### Performance and display

- Less GPU work in busy areas of Triton and Rooftops with regular frames and In-between frames
- Steadier frame pacing with In-between frames enabled
- Less rendering work during Blast
- Lower overhead for ambient occlusion and the crosshair on the render thread
- Less CPU work around moving doors
- Dynamic resolution starts adjusting sooner and waits for usable GPU timings
- Dynamic resolution holds its scale while the pause, weapon or psionic menu is open
- The pause menu and the weapon and psionic lists stay sharp at lower render resolutions
- Fixed clipped digits in the weapon and psionic lists

### Chemical Factory

- Smoother joins on the river and in the pools
- Removed small bright squares from the pool texture
- A darker river that animates in the direction of the current, including during In-between frames
- Smoke rises from the three chimneys and fades into the yellow fog
- Clearer DANGER and BIOHAZARD lettering on the fence signs

### Motion, rendering and combat

- Steadier lift platforms and railings when moving on a lift
- Steadier pickups near the edges of the picture with In-between frames on
- Steadier firing poses for Triton guards and Reactor soldiers
- Less wobble when soldiers with red visors die
- Fixed a dark grid on some ceiling lights and flicker at the screen edges with ambient occlusion on
- Fixed enemy legs and pickups showing through the upper floor in Reactor
- More reliable projectile auto-aim for nearby enemies on steps and ledges

## v0.17.0

### Gamepad

- Analog movement is on by default, with slower walking at a light stick tilt
- Optional controller vibration for shots and hits, off by default

### Sky, geometry and motion

- New skyboxes for Chemical Factory and Rooftops
- Buildings by the Rooftops bridge stay visible when the doors close
- Smoother sky joins in Dream and Fortress, plus a corrected pipe texture in Dream
- Sky colours stay consistent when looking up across a join
- Triton's upper deck has a night sky, a repaired floor tile and a clean balcony edge
- Triton's sky stays visible through openings and behind gameplay menus
- Distant enemies fade into the night fog on Triton
- The Fortress entrance stays visible on approach with extended Draw distance
- The wall by Console 02 on Jupiter Station stays solid
- Reduced slowdowns on Rooftops with In-between frames on
- Steadier enemy sprites when firing, extending spikes or turning shields
- Fixed brief black flashes during gameplay with In-between frames on
- Fixed red outlines in the fog on Mars during in-between frames

### Main menu

- Load Game starts reading save-state slots ahead of time
- Password opens promptly and Escape goes back from Password and Credits
- The strafe keys and right-click can change the New Game difficulty

### Launcher, controls and combat

- Disc and language controls share one section in the launcher
- The session options and activity log are beside Play
- Mouse turning works while the map is open
- Auto-aim accounts for your look angle and the target's height with Vertical mouse look
- Drain checks the path between projectile updates in both aiming modes

## v0.16.0

### Launcher and Linux packages

- Steam and other game managers can pass `--play` to start the game directly after disc import.
- `--data-dir` selects the folder for the imported disc, saves and settings. On Linux, `--portable` keeps them beside the AppImage.
- Linux x64 now also has a portable tar.gz archive. Extract it and run `DisruptorLauncher` from the extracted folder.
- After import, Game disc shows the installed copy. The original USA image can be moved. Optional language discs are still read from their original location.
- The updater checks for saves and disc images in folders it will replace and asks you to move them first.

## v0.15.0

### Enhancements

- Texture filtering: Nearest, Bilinear, Trilinear, Anisotropic 2x to 16x and xBR under Enhancements, beside Anti-aliasing, with Nearest (original) as the default
- Sky: new upper artwork for all eight panoramas when looking up, including a continuous Earth above mission 10
- Launcher: Play becomes available sooner after opening an installed copy, without reading the whole unchanged disc image again or waiting for older save states to be checked
- Performance: less processor work in gameplay, rendering and In-between frames
- Replay capsules: recordings now include frame timings to help investigate uneven motion

### Bug fixes

- New game: overwriting an existing save no longer corrupts password symbols or mission 2's water
- Pause menu: Save states disappears with the menu when resuming play
- In-between frames: fixes dropouts in busy scenes with many enemies and effects
- Render thread: keeps drawing while the crosshair is visible
- Dynamic resolution: adjusts while the crosshair or an achievement popup is visible and still pauses for an open menu
- Mission 8: lava no longer stretches out of its channel or shows through nearby walls at the reported angles
- Triton: fixes gaps at wall corners and ice formations appearing hollow or losing faces at certain viewing angles
- Triton: no purple strip across the sky when looking up or down
- Ambient occlusion: stays aligned with the world when looking up or down
- Crosshair: keeps its chosen colour during the red damage flash with In-between frames on
- Missions 6 and 11: weapon keys and the weapon wheel no longer equip the baton where the original game forbids it

## v0.14.0

### Enhancements

- Launcher: Close the launcher when the game starts, under PLAY, off by default, the launcher comes back with the reason if the game stops with an error
- Replay capsules: a capsule recorded in a window of any size with Adaptive view replays at that window's aspect

### Bug fixes

- Triton: in-between frames no longer drop out in the red pipe corridor behind the second drop down
- Triton: the far walls and the nearest pipes there no longer flicker and change shape every other frame
- Sixth mission: the game no longer closes to the desktop after the jump into the underground, broken since 0.10.0
- Sixth mission: enemies and effects in the underground no longer turn into squares
- Sixth mission: Vertical mouse look, the crosshair and the Draw distance you chose work at the start while you own no weapon
- Sky: a patch of sky no longer shows through a wall in front of you while you turn
- Depth-sorted world: turning near a pillar on the first mission's roof no longer draws the ledge over the pillar's foot
## v0.13.0

### Changes

- Mouse look: Mouse aim is called Mouse turning, Smooth mouse turning Smooth turning, both with Vertical mouse look in one Mouse look group
- Mouse look: Vertical mouse look and tilting the view with the turning stick need Mouse turning
- Mouse look: the crosshair is on by default, a crosshair you turned off stays off
- Launcher: the Controls tabs go Mouse, Gamepad, Weapons, Keybindings, Keys is called Keybindings

### Enhancements

- Sky: with Vertical mouse look the sky moves with the world, more sky is grown above the game's sky picture
- Sky: the first mission's city is drawn a little smaller and smooth, it no longer runs ahead of the roof as you turn
- Mouse look: looking up and down answers sooner
- Launcher: a setting that needs another keeps its value while that one is off
- Replay capsules: two looks a frame are kept, older capsules replay as before

### Bug fixes

- Continue from mid mission: Vertical mouse look, the crosshair and the Draw distance you chose work to the end of the mission

## v0.12.0

### Changes

- Vertical mouse look: shots go where you look, Auto-aim brings back the game's aim at the enemy it picks

### Enhancements

- Vertical mouse look: no longer experimental
- Vertical mouse look: looking up and down is smooth, 0.11.0 moved the view in steps
- Vertical mouse look: Auto-aim, off by default
- Vertical mouse look: a crosshair in the middle of the screen, a dot, a plus or a ring, its size, colour and opacity, with a preview on the launcher's Controls page

### Bug fixes

- Vertical mouse look: items, bodies and enemies no longer shake while you look up or down and move
- Vertical mouse look: a shadow on the floor keeps its shape when you look up or down
- Weapon and psionics lists: a name no longer shows alone at the side of the screen for a frame after its list closes

## v0.11.0

### Changes

- Main menu: MEMORY CARD OPTIONS and CONTROLLER OPTIONS are gone, keys and buttons are set in the launcher
- Audio: Bass starts at Reduced, a Bass you chose stays
- Save states: those of 0.10.2 and earlier do not load, saved games, settings, keys and memory cards stay

### Enhancements

- Save states: LOAD GAME and the pause menu show the F1 to F11 slots, to load, save and delete
- Menus: the mouse points and clicks in every menu of the game, the pause menu included
- Menus: Escape goes back, the strafe keys step left and right
- Menus: the mouse and keys keep the demo from starting, as pad buttons do
- Password: the screen shows the key or button of each symbol, Backspace takes one back
- Main menu: saves on the right card are found too
- Gamepad: buttons are named after the pad pressed last, Nintendo and GameCube pads included
- Launcher: moves through its pages with whichever pad you press
- Linux: the launcher and the game show the game's icon
- Performance: busy scenes take less processor time with Render thread or In-between frames on, movies and the wait for the next frame too

### Bug fixes

- Keys: those set in the launcher work in an installed or portable copy again, since 0.10.0 the game used the keys it ships with
- Problem report: holds the player's keys too
- Movies: a save state made in the middle of a movie loads without the risk of a crash
- Sound: no short gap after fast-forward or a skipped intro

## v0.10.2

### Bug fixes

- Game package: the game's own enhancements and fixes run when the launcher starts the game, 0.10.1 still looked for their package in the player's folder
- Main menu: EXIT is back under CREDITS and closes the game
- Mission start: no lock-up in the teleport, where only the music played on
- Match window: the game starts matching the screen again, 0.10.0 and 0.10.1 started at the widest view with black bars above and below
- Game package: without it the game now says so and does not start, 0.10.0 and 0.10.1 started broken without a word

## v0.10.1

### Bug fixes

- Game package: the game's own enhancements and fixes run again, 0.10.0's files left their package out
- Main menu: EXIT is back under CREDITS and closes the game, in 0.10.0 that item read RETURN TO MAIN MENU and opened the death screen

## v0.10.0

### Changes

- Framework: the game runs on PSXRecomp v0.3.4-alpha
- Render thread: on by default
- Save states: those of 0.9.0 do not load, settings, keys and memory cards stay

### Enhancements

- Render thread: works with In-between frames
- Performance: less processor time at the same settings, busy scenes take the graphics card less time
- Sky: drawn pixel by pixel from the level's panorama

### Bug fixes

- Windows: no green wedge at a frame, no next room in place of the sky, no green square through a doorway, no ticks along a frame
- Window sky: no lag behind the frame while turning with In-between frames
- Sky: no green line along the screen's bottom edge outdoors, no fog-coloured line beside a pillar in widescreen
- Walls: a wall at arm's length stays solid in widescreen, no light line down the edge of some wall textures
- Fog: no lighter hole at a far corridor wall with a longer Draw distance
- Dynamic resolution: works below 15 FPS and does not count in-between pictures
- Save states: loading one with Render thread on keeps the picture
- Launcher: page titles keep their letters' size

## v0.9.0

### Changes

- Gamepad: Dual analog is the default, the left stick moves and strafes and the right stick turns, Classic keeps the old layout
- Anti-aliasing: 16x MSAA and 16x SSAA are gone, a saved 16x reads as 8x
- Resolution: in exclusive fullscreen with Desktop it takes the desktop's display mode, it took the window's size
- Window frames: in a window or borderless fullscreen on Windows a frame is shown at once, as with Immediate
- Save states: those of 0.8.0 are carried over on the first start

### Enhancements

- Gamepad sticks: Dual analog, Classic and Southpaw layouts, turning speed and dead zone, the right stick looks up and down with Vertical mouse look
- Second keys: every action takes one, a mouse button may be among them
- Disc images: the launcher takes a CHD of the game disc or a language disc
- Start: about 2 seconds sooner when no mod is on
- Display resolution: sets an exclusive fullscreen's display mode or a window's size
- Render thread: off at first, the drawing goes to the graphics card from its own thread
- Dynamic resolution: off at first, the internal resolution steps down while the graphics card cannot keep up
- Sprites face the camera: off at first, enemies, pickups and shots turn to the player as cut-outs
- Main menu: EXIT under CREDITS closes the game
- Level loading: the data the game streams arrives at once, the pause near the prison's H Block is gone
- Updates window: names this copy's version once

### Bug fixes

- Prison H Block: the game no longer stops for seconds while it loads two parts of a level in turn
- Crash: no access violation after an hour or more of play
- Teleport wave: stays in widescreen at the end of a level
- Pause menu: whole pictures under 60 FPS gameplay with many sprites in view
- Menu demo: plays at the console's speed with a longer draw distance or a wide screen
- Ceilings: no grey patches at the screen's edge
- Sky: no flat purple rectangle in a doorway, no strip of sky at the edge with smooth mouse aim
- Depth-sorted world: a pillar's line between two faces stays still, bodies and enemies behind walls and columns stay hidden
- Near textures: keep their shape while turning
- Floor at the screen's corner: no sky beside you under a wall button
- Staircase: no empty strip under the landing's edge
- Fog: a far shape in the fog loses its faint blue edge line
- Memory cards: written to a new file, a failed or unreadable card is no longer lost or replaced
- Save states: one that cannot be read whole or cannot run is refused
- Launcher: held back while the game runs, Down on a Controls tab goes into the page
- Language discs: one is not loaded while the game runs and uses the file

## v0.8.0

### Changes

- Cheats: the tab is gone from this release, God Mode and all weapons and psionics are no longer offered
- Debug tab: Detailed logging and the capsules stay, Record the screen and the diagnostic views are left out
- Experimental: the page holds a note for now, what is tried there comes in a later version
- Anti-aliasing: moved from Experimental to Enhancements, in the launcher and in the game's menu
- Ambient occlusion: strength 100% at first (it was 80%) and at most, reach at most 160, a saved value past the end is the default
- Psionic keys use the power: off at first, it was on
- Save states: those of 0.7.0 load as they are
- Capsules: those of 0.7.0 load, but the game leaves their recording at once

### Enhancements

- RetroAchievements: the game counts Disruptor's 52 achievements, sign in on the launcher's new Achievements page
- Unlock cards: picture, name and points in a corner with a chime or a WAV of your own, for 3 to 30 seconds
- Achievements tab: every achievement with its progress in the game's menu, with Sign out and the profile link
- Save states: keep how far each achievement has counted
- Launcher keyboard: Tab and the arrows move, Space or Enter presses, Escape goes back to the side bar
- Launcher gamepad: the D-pad moves, A presses, B goes back, LB and RB change pages
- Launcher pages: a column in the middle of a wide window, each keeps its scroll
- Controls hints: a choice's name stands in a column of its own, one fact a line beside it
- Settings file: one that cannot be read is named on the page, with Start over with defaults
- HUD text: bolder with a dark edge below HUD size 100
- Mission 9: the countdown stays while a list is open, and the list shows the chosen name too
- Psionic keys: a key uses its power 9 to 13 frames after the press instead of 21 to 23

### Bug fixes

- Mission 9: under 60 FPS the teleport comes before the explosion again (#51)
- Mission 9: the countdown no longer flickers with a pickup's message under 60 FPS (#51)
- Sounds: no longer cut at half their length under 60 FPS, the reactor says its whole line
- Abort mission: the world no longer flashes behind the darkening pause screen
- Mission 9's end: the "0 SECONDS" line no longer blinks while the screen fades
- Lists: a list's name no longer shows a frame before its box
- Menu demo: the mouse no longer turns its camera and number keys no longer change its weapon

## v0.7.0

### Changes

- Movies: drawn smoothly by the new Movie filter at first, Original keeps every pixel square
- Capsules: those of 0.6.0 load, but the game leaves their recording at once

### Enhancements

- Movie filter: Original or Smooth on the Enhancements page, Smooth takes away the blocks and grain
- Launcher Controls: four tabs, Keys, Weapons, Mouse and Gamepad
- Launcher sliders: the value stands beside the track
- Launcher paths: a long folder path is shortened in the middle
- Launcher fonts: Japanese, Chinese and Korean folder names show
- Detailed logging: the pictures shown and the longest gap between them

### Bug fixes

- Mars: pickups no longer turn into pink or cyan squares after the second part loads (#49)
- Prison: windows and gates no longer solid green up close with Smooth distance fade (#49)
- Walls: no light cracks along polygon edges in widescreen, with Smooth distance fade or a longer draw distance
- Launcher: no cut text in its smallest window

## v0.6.0

### Changes

- Weapon keys: Number keys pick weapons is now Weapon and psionic keys, no longer experimental
- Game menu: Master volume and Mute all audio moved from System to a new Audio tab
- Game code: changed, the launcher carries save states of 0.5.0 over
- Capsules: those of 0.5.0 no longer load
- Text: lines in the launcher and the game's menu end without a full stop

### Enhancements

- Weapon and psionic keys: two keys for every weapon and power, set on the Controls page
- Psionic keys: a power's key also uses the power once it is in hand, on at first
- Key profiles: two sets of every key on the Controls page, saved and loaded there
- Bass: Original, Reduced or TV speaker on the Audio page
- Mute in the background: silences the game while its window is not in front
- 60 FPS gameplay: enemies and shots move on every frame
- Launcher colours: headings red, what a line is about green, the date grey

### Bug fixes

- Weapon switch: the far draw distance and the vertical look hold while a weapon changes
- Widescreen: a list's name no longer flashes at the screen's edge as the list opens

## v0.5.0

### Changes

- Game code: translated anew, the launcher carries save states of 0.4.x over
- Capsules: those of 0.4.x no longer load
- Settings: one the settings file does not name plays as the launcher shows it, also without the launcher
- Settings file: none ships with the game
- Fog shape: its one choice is called Original instead of Even
- 60 FPS gameplay: the game's processor runs eight times faster inside a frame, instead of four

### Enhancements

- Draw distance: 1.25x is offered again
- Emulation: about 20% less processor time a frame

### Bug fixes

- Smooth distance fade: the far fogged shapes show again, up to where the game stops drawing
- Big fights: 60 FPS and higher hold far out on an open level with 60 FPS gameplay

## v0.4.0

### Changes

- Move Fog shape and Draw distance to the Enhancements page and offer only Even and Original for now
- Keep about 45 ms of sound before the system instead of 180
- Drop the comparisons page, each release's notes carry its before and after pairs

### Enhancements

- Fade distant walls and floors in instead of drawing them in blocks, under Smooth distance fade
- Write the sound output and the movies' timing to the detailed log

### Bug fixes

- Slow down less when many enemies are on screen
- Start a movie's sound on the frame the French or German version starts it, with such a disc
- Let briefings play to the end with a French, German or Japanese disc
- Draw no dark lines along the held weapon with multisampling

## v0.3.1

### Changes

- Show the launcher's last message in the banner beside Play
- Drop Play Disruptor.cmd from the portable ZIP, DisruptorLauncher.exe starts the game
- Drop the -alpha label from version numbers

### Enhancements

- Add a Report a problem button to the launcher's Troubleshooting page

### Bug fixes

- Keep the Linux AppImage's memory cards in ~/.local/share/DisruptorRecompData/saves, so the game can save
- Draw the textures of mission 1 right with a French or German disc, and of every level that disc has pictures of its own for
- Draw the drones' shadows right with a French or German disc
- Put the pause menu's quit question and its answers where the French or German version puts them

## v0.3.0-alpha.1

### Changes

- Pick weapons with the number keys only when Number keys pick weapons is on, off at first, in either scheme
- Keep a baton picked by a number key or on the wheel in hand, where the game would take a gun with ammunition
- Mark the number keys and the weapon and psionic wheels experimental

### Bug fixes

- Keep the psionic wheel shut until the first psionic is found
- Stop the mouse turning the view while the game is paused or one of its lists is open
- Pick the weapon of a number key pressed during a weapon change once the change ends, instead of opening the one before again
- Keep a pickup or a body under a shut door behind the door
- Keep a drone under the stairs behind the floor in front of it
- Keep the sky in a window while the view turns with in-between frames
- Stop a dark rim hanging in the air beside a column in in-between frames

## v0.2.0-alpha.1

### Changes

- Move fast-forward from ] to B, which does nothing on the save-name screen
- Turn on 60 FPS gameplay and smooth mouse turning for a new installation, while a settings file that names them keeps its choice
- Turn on the smooth distance fade and the depth-sorted world for a new installation
- Drop the shadow setting, as shadows now follow the picture's shape by themselves

### Enhancements

- Install the game with `DisruptorRecomp-win-Setup.exe`, or play from `DisruptorRecomp-win-Portable.zip` without installing
- Update from the launcher: by default it looks for a new release at every start, downloads only what changed when it can and installs it with Restart and update
- Keep saves, settings and save states outside the program folder, so an update keeps them
- Copy the saves of an older copy with Bring saves
- Carry the save states of an earlier build over after a trial run of each
- Add `DisruptorRecomp.AppImage` for Linux x64 with glibc 2.35 or newer, updated in place
- Show art from your own disc, the disc's state and this version's notes on the launcher's home page
- Show the player's guide on the launcher's Help page
- Reset one settings page at a time
- Choose Modern or Classic controls
- Move each game action to another key or gamepad button on the launcher's Controls page
- Play with a gamepad beside the keyboard and mouse, with an adjustable stick dead zone
- Add experimental anti-aliasing: MSAA for polygon edges, SSAA for textures and cut-out outlines too
- Move doors and a ridden lift on every frame under 60 FPS gameplay
- Let in-between frames reach 320 FPS on any display
- List replay capsules with their pictures in the Debug tab, record one with Ctrl+F12 and load the newest with F12
- Add a texture coordinates view to the Debug tab
- Give the game's window the launcher's icon

### Bug fixes

- Turn the sky backdrop with the world under smooth mouse turning
- Turn bodies and pickups with the world under smooth mouse turning
- Keep a far corner from being thrown across the screen under smooth mouse turning
- Draw a wall beside the player whole, without holes or smears
- Keep bodies whole over the floor they lie on
- Stop world textures jumping a texel as the camera moves
- Show all 320 columns of movies and logos
- Keep a level's end wide in widescreen while the game fades its last frame
- Keep sprites drawn to the edges of a wide picture
- Let gap filling fill only empty space
- Keep a state loaded mid-run from freezing the game
- Keep a number key bound to an action from also picking a weapon
- Open a wheel only on the key its choice is bound to
- Step through a wheel with the Up and Down arrows in the Modern scheme while they are bound to no action

## v0.1.0-alpha.5

### Enhancements

- Choose a weapon with the number keys under modern controls, on the number row or the keypad
- Add weapon and psionic wheels, off by default: hold the selector, point with the mouse or the left stick and release to equip
- Count both of the game's ammo pools on the wheels, live, with no number for special weapons, as in the game
- Record wheel selections in replay capsules
- Capture the mouse while the game window has focus, with no click
- Share the setting descriptions and dependency rules between the launcher and the game, with a hint over each in-game setting
- Gather logs and settings for a bug report with Report a problem in the launcher
- Add an optional detailed log on the Troubleshooting page

### Bug fixes

- Keep the held weapon at its size and place in widescreen
- Order in-between frames by the depth their corners have there
- Capture and resume save states at checked points of the game's code
- Keep letter and number keys typed into a save's name from pressing controller buttons
- Close an open wheel when a state is loaded
- Name Windows 11 in a report

## v0.1.0-alpha.4

### Enhancements

- Fill a wide screen with the front-end menus, the logo and text keeping their shape
- Type a save's name on the keyboard
- Add smooth mouse turning, off by default, which turns the picture between the game's 256 heading steps and needs captured mouse aim and exact geometry
- Add gap filling, an optional depth-sorted world and experimental ambient occlusion, all needing exact geometry
- Record a replay capsule with Ctrl+F12: a save state, the input that follows it, the settings and the build's details
- Replay a capsule only in the build that recorded it, and record none in a network game
- Add a Debug tab with diagnostic views and a short screen recording
- Scroll long settings pages in the launcher, with a hint over each option
- Set the experimental renderer options in the launcher before the game starts
- Restore settings an older settings file lacks when Play starts
- Give the language its own tab in the game's settings

### Bug fixes

- Draw loading screens, the pause menu's text and the order of world sprites correctly in widescreen
- Keep borderless fullscreen borderless on Windows
- Take the mouse back when the window regains focus
- Resume loaded states with their saved CPU timing, also without a window
- Handle paths with letters outside ASCII
- Wrap long notes in the game's settings
- Label the 60 FPS and in-between frame options more clearly

## v0.1.0-alpha.3

### Enhancements

- Add a Windows launcher that copies your USA disc image into place, writes its CUE, verifies its whole SHA-256 and starts the game
- Keep your original disc image where it is
- Verify the installed disc at every later start
- Change Display, Enhancements, Controls and Audio settings in the launcher before playing
- Add Original and Enhanced presets, a reset, the language choice and the start-up log's errors to the launcher
- Add French, German and Japanese content from a second disc image of yours, while the USA disc SLUS-00224 stays the game disc
- Take movies, speech, menus, messages and mission hints from a French or German disc
- Take movies, speech and hints from a Japanese disc, with English menus as on that disc
- Leave a language disc image where it is
- Keep separate save state slots for each language
- Add a skip of the boot logos and the title movie, off by default
- Skip a logo or a movie with Escape

### Bug fixes

- Retry a settings save through a brief file lock without damaging the file
- Keep the weapon and psionic lists and the map whole in widescreen
- Close holes along near walls in widescreen
- Fix the noise around movies with the OpenGL renderer

## v0.1.0-alpha.2

### Enhancements

- Add optional 60 FPS gameplay, off by default
- Add optional in-between frames with their rate, off by default and needing exact geometry
- Add a HUD size for widescreen, from 50% to 100%, which leaves the weapon at its size
- Add a choice of original or improved shadows when geometry correction is on

### Bug fixes

- Keep the true projection of near-wall corners
- Match in-between frames better and place sprites between whole pixels in them
- Keep the widescreen sky's proportions with extra tile columns
- Keep enemy shadows at their width while the player moves

## v0.1.0-alpha.1

### Enhancements

- Release the first Windows x64 alpha with the in-game settings menu, 1x to 8x rendering, modern mouse and keyboard controls and geometry and perspective correction
- Leave frame interpolation out of this release

### Bug fixes

- Stop ultrawide texture corruption and freezes
