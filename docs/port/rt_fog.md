# The light that reaches the fog indoors (`F4RHI_FOGLIGHT`)

State: built, tested offline, run in the game on one machine (RTX 5070 Ti, without a measurement). On in the play configuration; live; the row
"Ray-traced indoor fog" on the options window's page "Ray tracing". Needs the indirect light (`F4RHI_GI`).

Files: `rhi/rt/rt_fog.hlsli` (the game's fog formula and the volume's lookup, one text for all), `rt_fog.hlsl` (two passes), `rt_fog.h/.cpp`
(`rtp::FogLight`), `rt_fog_apply.h` (the pixel shader), `rt_fog_game.inl` (the game's side).

## The problem

Dark tunnels and rooms turn grey with distance, and an opening with nothing behind it glows. Two things of the game do it:

1. **The distance fog has a fixed colour.** Every shader blends what it draws towards a colour of the cell's (rows 42 to 45 of the
   per-frame constants), by distance alone. Whether any light reaches the air in between is never asked.
2. **The empty background is that colour, bare.** Indoors `Sky::UpdateInterior` 0x14064e3e0 makes 0x146722010 from the far fog's colour
   (x 0.83333), and the scene is cleared to it (to the power 2.2; `DrawWorld::Begin` 0x14284d9d0 and the deferred lights).

In the original game the fill light everywhere was of much the same brightness, and hid it. With traced light the surfaces are as dark as
they should be, and the fog is the brightest thing in the room.

## What is done

For a frame in a room (sky mode 1; 2, a room that shows the sky; or 3, a room lit as if out of doors), with the indirect light running:

1. The fog's colours are taken out of the constants on their way to the card. How thick it is stays: what is far off still fades, to black.
   The scene's clear goes to black too; it is told from other clears by its colour.
2. The light in the air is traced: 128 x 72 tiles of the picture by 24 slices along the view, closer together near the eye. Each cell
   sends two rays a frame, shaded as the indirect light's are, and asks one lamp with a shadow ray each time (in a
   room lit as if out of doors the sun or the moon too, for the air and for what the rays meet);
   averaged over up to 12 frames, looked up where the camera's movement took the cell. A cell behind a surface keeps what was known of it.
3. Down each column the lit share of all fog up to there is summed.
4. Once the scene is drawn, before the image-space effects, a full-screen pass adds the fog the game would have added, times that share.

**Full light** is the room's ambient light, or the fog's own colour if that is brighter. The share stops at 1: the fog is never brighter than
the game's, and where there is light it is the game's. It keeps the game's colour; the lamps' colours do not tint it.

Out of doors nothing changes. Rooms lit as if out of doors (the cell's flag "use sky lighting": the Museum of Freedom, East Boston
Preparatory School and 22 more of the game's 1,194) have their fog's colours from the weather, which moves them and the fog's reach a
little every frame; the average over the frames goes on through that. If a frame was begun this way and the volume could not be
traced, step 4 adds the game's fog whole; so it does with the background of a cell that has no fog.

| Switch | Values | |
|---|---|---|
| `F4RHI_FOGLIGHT` | 0 / 1 | 0: the game's fog |
| `F4RHI_FOGLIGHT_HISTORY` | 1 to 250, 12 | most frames a cell's light is averaged over (read once) |

The log says `fog light: ready`, then `fog light (F4RHI_FOGLIGHT): on`, and every 1800 frames the room's fog as the game has it.

## Offline results (RTX 5070 Ti, 1280 x 720; the volume does not grow with the picture)

Measured with test programs that are not in this repository. The scene: a closed tunnel 4000 units long, one lamp, a doorway onto nothing, and behind an 8 unit wall a closed room.

- Under an even sky, in the open: lit share 0.999. The fog is the game's.
- Tunnel dark: of the fog's light far down it 8 % is left, and as much of the background's. The picture's mean goes from 0.00349 to 0.00078
  (0.00063 with no fog at all).
- Lamp lit: the fog has its light up to the lamp and less and less beyond it. The air is lit 1.00 beside the lamp and 0.12 at 3,000 units.
- A bright lamp behind the wall adds nothing.
- After 48 frames the lit share is within 0.003 of the mean of 400, and changes by 0.0006 from one frame to the next. Walking: within 0.004. With the lamp
  switched off the fog is dark after 50 frames.
- Under the steps of "Indoor light bounces" (`F4RHI_GI_INDOORS`), lamp out, far down the tunnel: 5 % of the fog's light is left with One, 8 % with Many (the
  figures above), 32 % with Many, brighter, which lights the walls more too.
- Both passes: 0.08 ms in that scene, 0.13 ms in a room with 64 lamps, 0.24 ms in a street of many things with 64 lamps. The full-screen pass and the cost in a room
  of the game are not measured.

The pixel shader against the game's formula, in full light: 0.07 of 255 off on average, under 0.4 on dark
surfaces, up to 3.3 on bright ones in thick fog (the game dims the fog's colour by the surface's brightness without its fog, blending
can only by that with it). With no light: nothing added. A cell without fog: the background is the game's.

## Limits

- A lamp that the ray tracing scene does not know gives the fog no light.
- Blended things (glass, smoke) have the fog of what lies behind them.
- The share has no colour: a red lamp does not make red fog.
