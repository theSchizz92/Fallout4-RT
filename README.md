# Test version 1.4.4-test2: AMD's Ray Regeneration

**This is a test for players with a Radeon RX 9000.** Everyone else: please take the [normal version](https://github.com/theSchizz92/Fallout4-RT).

It is 1.4.3 with these changes. They only do something while Ray Regeneration is on:

- **No more bright dots.** They came from AMD's filter on the bounced light. Our own filter now makes that light, and AMD's only adds fine detail.
- **New in test2: metal without dots, whatever "Metal surfaces" says.** In test1 this only worked with that option on. The look of metal does not change.
- **Steadier light** while you walk, and no flicker at the right edge of the screen.
- **Cheaper sun rays.** They took three times as long as with Ray Regeneration off.

We have no such card. We tested it with a copy of AMD's filter that makes the same mistakes. **You are the first to see it on the real one.**

## Install

1. Download `Fallout4-RT-1.4.4-test2.zip` from [this release](https://github.com/theSchizz92/Fallout4-RT/releases/tag/v1.4.4-test2) and unpack it.
2. Close Fallout 4, double-click `Install.cmd` and click "Install". Your settings stay.
3. To go back, install 1.4.3 again the same way.

## Test

Walk the same way three times, about a minute each. Walk past metal, thin edges in front of the sky, and shadows.

1. **Off:** press F10, page "Performance", Ray Regeneration: Off.
2. **Without lamps:** the same row, "Without lamps".
3. **Only the sun:** close the game. Open `f4rhi.ini` in the game folder with Notepad (make the file if it isn't there) and add this line:

   `F4RHI_RAYREGEN_SIGNALS=sun`

   Start the game and leave the row on "Without lamps". Delete the line after the test.

## Tell us

Write it in [issue 14](https://github.com/theSchizz92/Fallout4-RT/issues/14):

- Which of the three looks best, and which one flickers most?
- Do shadows from the sun look better in 2 or 3 than in 1?
- The frame time of each (F10, page "Display", "Frame counter"), and your resolution.
- `f4rhi.log` from the game folder. It has folder names in it, so look through it first.

How it works: [`docs/port/fsr_rayregen.md`](docs/port/fsr_rayregen.md).
