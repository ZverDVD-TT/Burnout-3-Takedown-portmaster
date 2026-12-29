## Notes

Thanks to Criterion Games and Electronic Arts for the game, to Rinnegatamante for vitaGL, whose behaviour the renderer follows, and to the SDL authors.

This port runs the code of the Burnout 3 Vita port (a decompilation of the Xbox game) on Linux handhelds, drawing with OpenGL ES 2.

You need your own PAL Xbox disc of Burnout 3: Takedown, Europe edition (En, Es, Nl, Sv). Other editions don't run yet, and the installer refuses them.

## Installing the game

1. Copy your disc image (`.iso`, any name) into `ports/burnout3takedown`. `ports/burnout3takedown/gamedata` and the `xbox` ROM folder are searched too.
2. Start the port. The first run installs the game from the image; keep the device on and charged. It needs about 2.8 GB free besides the image. If it is interrupted, start the port again and it continues.
3. When the game runs you can delete the image: the port doesn't use it again.

On a FAT32 card use an image under 4 GB (an "xiso"). The install's messages are kept in `ports/burnout3takedown/install.txt`. You can also extract the disc on a computer with `extract-xiso -x` and copy `default.xbe`, `Data`, `Graphics`, `sound`, `ovid`, `pveh` and `tracks` into `gamedata`.

Saves and logs go to `gamedata` too.

## Controls

Two layouts, chosen in the game: **Driver Details > Settings > Controllers**. On the handhelds that page's rows are the port's control settings:

| Row | Values |
|--|--|
| VIBRATION | Vibration of the first pad |
| PS2 LAYOUT | On (default): the PS2 game's buttons. Off: the Xbox game's buttons |
| SWAP A/B X/Y | On for muOS devices, whose pads report the face buttons by their label rather than their position (on by default under muOS) |
| PAD 4 RUMBLE | Vibration of a fourth pad |

Display settings: **Driver Details > Settings > Graphics** (an entry the port adds to the game's Settings list):

| Row | Values |
|--|--|
| FPS LOCK | 30, 50, 60 (default), 90, 120. A lock below the screen's refresh rate holds the game there (30 is a steady 30 fps and a cooler device); at or above it the lock does nothing. The game itself runs at most 60 frames a second, so 90 and 120 behave like 60 |
| RENDER SCALE | 50% to 100% (default) in steps of 10%: the 3D scene in races is drawn at that fraction of its size and stretched; the HUD, text, pause menu and menus stay at full resolution |
| ASPECT RATIO | 4:3 (default), 3:2, 16:10, 16:9, 1:1. The 4:3 picture is cropped to that shape (top and bottom for the wide ratios, the sides for 1:1), never stretched; where it does not fill the screen the borders show its edges mirrored and blurred. Applies at once |
| MOTION BLUR | On (default), Off |
| BLOOM | HIGH (default), LOW (drawn at half size), Off |
| REFLECTIONS | HIGH (default), LOW (half size), Off: the reflections on the cars |
| DETAIL | HIGH (default), MEDIUM, LOW: how far away cars and scenery stay detailed, plus shadows, skid marks, debris and small effects |

For more speed, turn MOTION BLUR, BLOOM and REFLECTIONS off and set DETAIL to LOW.

Races follow the real clock, so they keep their speed when the frame rate is under 60. An empty `gamedata/race_clock.off` turns that off (races then slow down with the frame rate).

Changes apply at once; Confirm keeps them, Cancel undoes them. All of these are also kept in `gamedata/controles.txt` (`layout`, `swap_abxy`, `fps_lock`, `render_scale`, `aspect`, `motion_blur`, `bloom`, `reflections`, `detail`). Face buttons are named here by their position as on a PlayStation pad (bottom = ✕, which is the button labelled B on most Linux handhelds).

PS2 layout (the default), while driving:

| Button | Action |
|--|--|
| Bottom (✕) | Accelerate |
| Left (□) | Brake / reverse |
| R1 | Boost; aftertouch when crashing |
| L1 | Look back |
| Top (△) | Change camera |
| Right (○) | Xbox B |
| L2, R2 | Xbox Black, White (change music) |

In the menus and the pause menu the buttons work by position, as on the Xbox pad: bottom confirms, right goes back. A button held while the game switches between racing and a menu counts again only once released.

Xbox layout: by position everywhere, as on the Xbox pad. Right trigger (R1) accelerates, left trigger (L1) brakes, bottom (A) boosts, left (X) looks back, top (Y) changes the camera, L2/R2 are Black/White.

Both layouts: left stick or D-pad steer, right stick is the right stick, L3/R3 are the stick clicks, Start is Start, Select is Back, Select + Start quits.

## Compile

The source and the build steps are at https://github.com/manuelpllull/Burnout-3-Takedown-portmaster. GitHub Actions builds this zip there; no game files are needed.
