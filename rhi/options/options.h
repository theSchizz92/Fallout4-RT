// The settings store: the user-facing switches of the DLL in one table (docs/port/CHANGES.md 3.13; dev notes options_menu.md).
//
// Every read of a name in the table goes through f4opt::Env, a drop-in for GetEnvironmentVariableA:
//   1. a value set through f4opt::Set this session, for LIVE options only (a change made in a menu shows at once);
//   2. the environment variable, exactly as before (tests and launchers depend on it);
//   3. the value loaded at start from f4rhi.ini beside the module (OUR file; never one of the game's);
//   4. the play configuration's value (kPlay below), once f4rhi.dll has called StartDefaults from its DllMain;
//   5. nothing: the caller's built-in default, as when the variable is not set.
// With no f4rhi.ini and before StartDefaults, Env returns what GetEnvironmentVariableA returns. F4RHI_INI=0 makes the
// file ignored (test runs that must not pick up the user's saved choices). Names outside the table go straight to the
// environment.
//
// Release defaults (docs/port/release_defaults.md). A game started with nothing set (the stock launcher, no batch file,
// no f4rhi.ini) runs the play configuration: StartDefaults gives every table option without an environment or file
// value its kPlay value (step 4), and puts the switches of kPlaySwitches, which are read all over the module straight
// from the environment, into the process environment where they are not set. Both lists are the only place the play
// configuration is written down. F4RHI_DEFAULTS=0, or F4RHI_MODE set to anything but native, leaves everything as it
// was before (unset = off): tests and comparison runs. A program that compiles these headers on its own (the offline
// suites) never calls StartDefaults and is not affected.
//
// Header-only (inline functions, one table for the whole module) because the native layer's headers, which several
// test programs compile on their own, read some of these switches too. Only kernel32 is used: safe from DllMain.
#pragma once
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct F4RhiOptionInfo   // what F4RHI_OptionInfo fills; the caller sets `size` to sizeof(F4RhiOptionInfo) first
{
    unsigned size;
    int type;                  // 0 toggle ("0" / "1"), 1 choice (one of `choices`), 2 slider (a number, min..max in steps)
    int cls;                   // 0 live (applied at once), 1 after a restart
    int source;                // where the value in effect comes from: 0 built-in default, 1 f4rhi.ini, 2 environment, 3 set this session
    int pending;               // 1: changed this session and waiting for a restart
    int envSet;                // 1: the environment variable is set and will win over f4rhi.ini at the next start
    double min, max, step;     // sliders
    const char* name;          // the switch, e.g. "F4RHI_DLSS"; also the key in f4rhi.ini
    const char* label;         // for a menu row
    const char* group;         // for a menu heading
    const char* choices;       // choice values, '|' between them, as written to the file
    const char* choiceLabels;  // the same number of names for display
    const char* builtin;       // what the code does when nothing is set, as a value
    const char* description;
    const char* offered;       // null: a menu offers the option as it is. "": not offered in menus. Otherwise the values a menu offers, '|' between them
};

namespace f4opt {

enum { TOGGLE = 0, CHOICE = 1, SLIDER = 2 };
enum { LIVE = 0, RESTART = 1 };
enum { SRC_DEFAULT = 0, SRC_INI = 1, SRC_ENV = 2, SRC_SESSION = 3 };
enum { VALUE = 32 };

struct Option
{
    const char* name; const char* label; const char* group; int type, cls; double min, max, step;
    const char* choices; const char* choiceLabels; const char* builtin; const char* text;
    char boot[VALUE]; bool hasBoot;         // f4rhi.ini at start; never changed afterwards (start-up reads stay consistent)
    char saved[VALUE]; bool hasSaved;       // what the file holds or will hold
    char session[VALUE]; bool hasSession;   // set this session and applied live
    bool pending;                           // set this session, not applied before a restart
    const char* offer;                      // what menus offer (F4RhiOptionInfo::offered); the store and the environment take every valid value regardless
    const char* play;                       // the play configuration's value where it is not `builtin` (null: the same); in effect after StartDefaults
};

// The play configuration, part 1: options of the table whose value in play differs from what the code does unasked.
// (F4RHI_DLSS: quality is the documented mode, check D3; a user's own choice, e.g. balanced, lives in f4rhi.ini.)
struct PlayValue { const char* name; const char* value; };
inline const PlayValue* PlayOptions(int* count)
{
    static const PlayValue k[] = {
        { "F4RHI_DLSS", "quality" }, { "F4RHI_DLSS_RR", "1" }, { "F4RHI_HDR", "1" }, { "F4RHI_TEX_DETAIL", "100" }, { "F4RHI_SHARPEN", "50" },
        { "F4RHI_SHADOWS", "1" }, { "F4RHI_SOFTSHADOWS", "1" }, { "F4RHI_SUNCASCADES", "95" }, { "F4RHI_CASTERS", "1" }, { "F4RHI_CONTACTSHADOWS", "1" },   // (F4RHI_CASTER_RANGE stays at the code's 10000: a longer range is a choice for f4rhi.ini)
        { "F4RHI_GI", "1" }, { "F4RHI_GI_SUNSCALE", "2.3" }, { "F4RHI_GI_COLOUR", "55" }, { "F4RHI_GODRAYS", "1" }, { "F4RHI_GODRAYS_SCALE", "20" }, { "F4RHI_GGX", "1" },   // (F4RHI_RTREFLECT stays at the code's 0: reflections are a choice in the Display menu, Off / On / Lite)
        { "F4RHI_LIGHTSHADOWS", "1" }, { "F4RHI_LIGHTFILL", "2" }, { "F4RHI_LIGHTFILL_SCALE", "0.5" }, { "F4RHI_LIGHTSHADOWS_SHADE", "40" }, { "F4RHI_CHARLIGHT", "0" },
        { "F4RHI_PIPBOYLIGHT_MODE", "1" },   // the player's own light casts shadows; the Display row offers Game's own / Shadows / Flashlight
        { "F4RHI_REFLEX", "1" }, { "F4RHI_FRESH", "3" }, { "F4RHI_WAVES", "1" }, { "F4RHI_FOG_BRIGHT", "0.6" }, { "F4RHI_FOG_FAR", "0.04" }, { "F4RHI_AIR", "0.25" }, { "F4RHI_AIR_WARM", "0.5" },
        { "F4RHI_SMOOTH", "1" }, { "F4RHI_RELEASEMS", "1" }, { "F4RHI_PLACED", "2" }, { "F4RHI_LOADHOLD", "5" }, { "F4RHI_RAM_PROFILE", "auto" }, { "F4RHI_EXTCACHE", "1" }, { "F4RHI_DOORPRELOAD", "1" },
        { "F4RHI_LOADSCALE", "1" }, { "F4RHI_PIPBOYSCALE", "1" }, { "F4RHI_POSTSCALE", "1" }, { "F4RHI_FLARESCALE", "1" },
    };
    *count = (int)(sizeof k / sizeof k[0]); return k;
}
// Part 2: switches outside the table (no menu row, no f4rhi.ini line), read with GetEnvironmentVariableA where they are
// used. What the development batch file set at the end of development, less F4RHI_ADAPTER (the adapter is now chosen by
// the module when the variable is not set: f4rhi.cpp, F4RHI_CreateDeviceAndSwapChain).
inline const PlayValue* PlaySwitches(int* count)
{
    static const PlayValue k[] = {
        { "F4RHI_MODE", "native" },            // the game's Direct3D 11 calls carried out in Direct3D 12 (rhi\native); everything else needs it
        { "F4RHI_DXIL", "1" },                 // the dxc-built shader package f4rhi_shaders.bin beside the executable, where it exists
        { "F4RHI_GODRAYS_PACK", "1" }, { "F4RHI_GODRAYS_WARM", "1" }, { "F4RHI_GODRAYS_DARK", "1" }, { "F4RHI_GODRAYS_STRIDE", "4" },   // sun shafts: packed trace, warm pipeline, no pass without light, one pixel in 16
        { "F4RHI_BLASPOOL", "1" }, { "F4RHI_BLASRATE", "64" }, { "F4RHI_READBATCH", "1" },   // hitches: pooled bottom-level structures, 64 new ones a frame, one read-back wait a frame
        { "F4RHI_FRAMETIME", "0x801" },        // bit 0: the game's timer from the performance counter; bits 8-15: 8 ms of sleep after each loading-screen frame. Not a log.
        { "F4RHI_MOVEKEEP", "1" },             // moved rigid objects keep their place in the ray scene
        { "F4RHI_DLSS_RR_HEADROOM", "1" },     // Ray Reconstruction under HDR output keeps highlights up to the display's peak; does nothing without both

        { "F4RHI_DXIL_RT", "1" },              // the water shaders rebuilt with rhi\fwd (traced sun, and the four below): needs a package with them, else nothing changes
        { "F4RHI_WATER", "1" }, { "F4RHI_WATER_GLINT", "0" }, { "F4RHI_WATER_GUIDES", "0" },   // depth colour with the game's own highlight
        { "F4RHI_OPTIONS_INGAME", "1" },       // our rows in the game's Settings > Display
        { "F4RHI_LODCASTERS", "1" }, { "F4RHI_LODCASTERS_TREES", "1" },   // distant stand-in buildings and trees cast sun shadows
        { "F4RHI_MENUSCALE", "1" },            // the pause menu fills the screen under a render scale
        { "F4RHI_MENUAA", "1" },               // the upscaler goes on behind a workbench's menu (rhi\dlss\menu_scale.inl, part E)
        { "F4RHI_UMBRA_NOSHADOW", "1" }, { "F4RHI_UMBRA_JOBS", "6" },   // the game's visibility query: none for the shadow view, six tiles
        { "F4RHI_TEX_THREADS", "4" },          // streamed textures unpacked on four helper threads (rhi\hitch\tex_ahead.inl); needs the executable that asks for it
        { "F4RHI_SPRINTCAM", "1" },            // the first-person camera stays smooth above 500 units a second (rhi\camera\bumps.inl)
        { "F4RHI_DOORSTEP", "1" },             // the first-person camera does not leap on the sill of a sliding door (rhi\camera\doorstep.inl)
        { "F4RHI_STUCKFIX", "1" }, { "F4RHI_TWICEFIX", "1" }, { "F4RHI_TPOSEFIX", "1" }, { "F4RHI_WALKFIX", "1" }, { "F4RHI_RELOADFIX", "1" }, { "F4RHI_LANDFIX", "1" },   // animation faults of the original game (rhi\gamefix)
        { "F4RHI_FASTLOAD", "1" }, { "F4RHI_GAME_LOADPOLL", "1" }, { "F4RHI_GAME_TEXSWAPS", "256" }, { "F4RHI_LOAD", "1" }, { "F4RHI_LOADHOLD_BLACK", "0.15" }, { "F4RHI_BA2_THREADS", "6" },   // Phase 1 & 2 fast transitions (rhi\hitch\fast_transition.inl, ba2_ahead.inl)
    };
    *count = (int)(sizeof k / sizeof k[0]); return k;
}

// The order of our rows in the game's Settings > Display: what a player notices most comes first, so that it is found quickly.
// Frame rate first (measured at 3840 x 2160; the figures are in docs/port/options_menu.md section 6), then how much the picture
// changes. `under`: the option this one belongs to or needs; such a row stands below it, with nothing between but its like.
// The table's own order (f4rhi.ini, the row ids, the F10 panel) does not depend on this. An offered option that is not named
// here still gets its row, at the end.
struct MenuPlace { const char* name; const char* under; };
inline const MenuPlace* MenuOrder(int* count)
{
    static const MenuPlace k[] = {
        { "F4RHI_DLSS", "" }, { "F4RHI_UPSCALER", "F4RHI_DLSS" }, { "F4RHI_DLSS_RR", "F4RHI_DLSS" }, { "F4RHI_DLSS_RR_HUE", "F4RHI_DLSS_RR" }, { "F4RHI_RAYREGEN", "F4RHI_DLSS" }, { "F4RHI_DLSS_HDR", "F4RHI_DLSS" }, { "F4RHI_TEX_DETAIL", "F4RHI_DLSS" }, { "F4RHI_SHARPEN", "F4RHI_DLSS" },
        { "F4RHI_FG", "" }, { "F4RHI_FPSCAP", "" }, { "F4RHI_REFLEX", "" }, { "F4RHI_COUNTER", "" },
        { "F4RHI_SHADOWS", "" }, { "F4RHI_SOFTSHADOWS", "F4RHI_SHADOWS" }, { "F4RHI_CASTER_RANGE", "F4RHI_SHADOWS" }, { "F4RHI_LODCASTERS_RANGE", "F4RHI_SHADOWS" },
        { "F4RHI_GI", "" }, { "F4RHI_GI_SUNSCALE", "F4RHI_GI" }, { "F4RHI_GI_INDOORS", "F4RHI_GI" }, { "F4RHI_GI_COLOUR", "F4RHI_GI" }, { "F4RHI_CHARLIGHT", "" },
        { "F4RHI_LIGHTSHADOWS", "" }, { "F4RHI_LIGHTFILL_SCALE", "F4RHI_LIGHTSHADOWS" }, { "F4RHI_PIPBOYLIGHT_MODE", "F4RHI_LIGHTSHADOWS" }, { "F4RHI_PIPBOYLIGHT_WIDTH", "F4RHI_PIPBOYLIGHT_MODE" }, { "F4RHI_LIGHTSHADOWS_SHADE", "F4RHI_LIGHTSHADOWS" },
        { "F4RHI_AO", "" },
        { "F4RHI_GODRAYS", "" }, { "F4RHI_GODRAYS_SCALE", "F4RHI_GODRAYS" }, { "F4RHI_FOG_STYLE", "F4RHI_GODRAYS" }, { "F4RHI_AIR", "F4RHI_GODRAYS" }, { "F4RHI_AIR_WARM", "F4RHI_AIR" },
        { "F4RHI_FOV_FIRST", "" }, { "F4RHI_FOV_THIRD", "" }, { "F4RHI_FOV_HANDS", "" }, { "F4RHI_CLASSIC", "" },
        { "F4RHI_METAL", "" }, { "F4RHI_RTREFLECT", "" }, { "F4RHI_RTREFLECT_RAYS", "F4RHI_RTREFLECT" }, { "F4RHI_FOG_FAR", "" }, { "F4RHI_FOG_BRIGHT", "" }, { "F4RHI_WAVES", "" }, { "F4RHI_GRASS_FAR", "" }, { "F4RHI_CONTACTSHADOWS", "" },
        { "F4RHI_FAR_COLOUR", "" }, { "F4RHI_HDR", "" }, { "F4RHI_HDR_BRIGHTNESS", "F4RHI_HDR" }, { "F4RHI_HDR_COLOUR", "F4RHI_HDR" },
        { "F4RHI_PIPBOYSCALE", "" }, { "F4RHI_POSTSCALE", "" }, { "F4RHI_FLARESCALE", "" }, { "F4RHI_LOADSCALE", "" },   // repairs under a render scale: on in play, seldom touched
        { "F4RHI_DOORPRELOAD", "" },
    };
    *count = (int)(sizeof k / sizeof k[0]); return k;
}

#define F4OPT(name, label, group, type, cls, lo, hi, step, choices, labels, builtin, text) { name, label, group, type, cls, lo, hi, step, choices, labels, builtin, text, "", false, "", false, "", false, false }
struct Table
{
    enum { MAX = 96, SWITCHES = 64 }; Option o[MAX]; int count; SRWLOCK lock; char path[MAX_PATH]; bool fileRead; bool dirty = false; bool defaults = false; bool seeded[SWITCHES] = {}; char extra[2048];   // defaults: StartDefaults ran (the play values are in effect); seeded: which of PlaySwitches it put into the environment   // dirty: a change waits for Flush   // extra: lines of the file that are not ours to interpret, kept on save
    Table() : o{
        F4OPT("F4RHI_DLSS", "DLSS", "Upscaling", CHOICE, LIVE, 0, 0, 0, "0|quality|balanced|performance|dlaa", "Off|Quality|Balanced|Performance|DLAA (native)", "0", "NVIDIA DLSS super resolution in place of the game's anti-aliasing, and the resolution the world is rendered at."),
        F4OPT("F4RHI_UPSCALER", "Upscaler", "Upscaling", CHOICE, LIVE, 0, 0, 0, "dlss|fsr|xess", "NVIDIA DLSS|AMD FSR|Intel XeSS", "dlss", "The upscaler to use, in the mode set in the DLSS row. FSR and XeSS run on all supported graphics cards; Ray Reconstruction requires DLSS. An upscaler this card does not support is replaced by one it does."),
        F4OPT("F4RHI_DLSS_RR", "Ray Reconstruction", "Upscaling", TOGGLE, LIVE, 0, 1, 1, "", "", "0", "NVIDIA's neural network removes noise from the ray-traced light, in place of the built-in filters. Requires DLSS."),
        F4OPT("F4RHI_DLSS_RR_HUE", "True colours in shade (%)", "Upscaling", SLIDER, LIVE, 0, 100, 5, "", "", "60", "How closely light bounced into the shade keeps the colour of the surface it falls on. Lower is more vivid: yellows turn orange and reds go deep. Needs Ray Reconstruction."),
        F4OPT("F4RHI_RAYREGEN", "Ray Regeneration", "Upscaling", CHOICE, LIVE, 0, 0, 0, "0|nolamps|1", "Off|Without lamps|All", "0", "AMD's network cleans up the ray-traced light, in place of our own filters: sun shadows, bounced light and reflections, and the lamps, which cost the most. Needs a Radeon RX 9000."),
        F4OPT("F4RHI_DLSS_HDR", "Upscale before effects", "Upscaling", TOGGLE, LIVE, 0, 1, 1, "", "", "0", "The upscaler works on the scene's own light, before bloom, tone map and depth of field. A steadier picture, smoother skies and true black in dark rooms, which look darker for it. Needs DLSS."),
        F4OPT("F4RHI_TEX_DETAIL", "Texture sharpness (%)", "Upscaling", SLIDER, LIVE, 0, 100, 10, "", "", "0", "How much detail textures keep while an upscaler is used. 100 is the amount NVIDIA recommends for DLSS. Lower it if fine patterns shimmer while you move."),
        F4OPT("F4RHI_SHARPEN", "Sharpening (%)", "Upscaling", SLIDER, LIVE, 0, 100, 5, "", "", "0", "Sharpens the finished picture after upscaling, more so in motion, without outlines around hard edges. Menus and the HUD are left as they are. 0 is off."),
        F4OPT("F4RHI_HDR", "HDR output", "Display", CHOICE, RESTART, 0, 0, 0, "0|1|scrgb", "Off|HDR10|scRGB", "0", "HDR output while HDR is enabled for this display in Windows. Without HDR in Windows this setting has no effect."),
        F4OPT("F4RHI_HDR_BRIGHTNESS", "HDR brightness (%)", "Display", SLIDER, LIVE, 50, 250, 5, "", "", "100", "How bright the picture and the menus are under HDR. The brightest highlights stay within what the display can show."),
        F4OPT("F4RHI_HDR_PAPERWHITE", "HDR paper white (nits)", "Display", SLIDER, RESTART, 40, 1000, 10, "", "", "200", "Brightness of white in the scene under HDR."),
        F4OPT("F4RHI_HDR_PEAK", "HDR peak (nits, 0 = as the display reports)", "Display", SLIDER, RESTART, 0, 10000, 50, "", "", "0", "Brightest value sent to the display under HDR."),
        F4OPT("F4RHI_HDR_COLOUR", "HDR colour match (%)", "Display", SLIDER, LIVE, 0, 100, 5, "", "", "100", "How far bright colours under HDR keep the hue and strength they have without it. At 0 bright yellows lean to orange and bright reds are deeper."),
        F4OPT("F4RHI_FAR_COLOUR", "Distant colour strength", "Display", SLIDER, LIVE, 0.5, 1.5, 0.05, "", "", "1.25", "Colour of sunlit surfaces far away (100 m and more). 1 is the game's own. Needs GGX lighting."),
        F4OPT("F4RHI_METAL", "Metal surfaces", "Display", TOGGLE, RESTART, 0, 1, 1, "", "", "0", "Bare metal reflects like metal: stronger, in its own colour, with less of a flat body colour. The game's materials do not say what is metal; it is worked out from the material files. Needs GGX lighting."),
        F4OPT("F4RHI_SHADOWS", "Ray-traced sun shadows", "Ray tracing", TOGGLE, RESTART, 0, 1, 1, "", "", "0", "The sun's shadows traced with rays, in place of the game's shadow maps: right at every distance."),
        F4OPT("F4RHI_SOFTSHADOWS", "Soft sun shadows", "Ray tracing", TOGGLE, RESTART, 0, 1, 1, "", "", "0", "Sun shadows that grow softer with the distance from what casts them."),
        F4OPT("F4RHI_SUNCASCADES", "Sun cascade plan (advanced)", "Ray tracing", SLIDER, RESTART, 0, 95, 1, "", "", "0", "Which of the game's own sun shadow work is left out under ray-traced sun shadows (a bit mask; 95 in the play configuration)."),
        F4OPT("F4RHI_GI", "Indirect light", "Ray tracing", CHOICE, RESTART, 0, 0, 0, "0|1|restir", "Off|On|ReSTIR", "0", "Light that bounces off sunlit ground, walls and lamps' surroundings into the shade, traced with rays."),
        F4OPT("F4RHI_GI_INDOORS", "Indoor light bounces", "Ray tracing", CHOICE, LIVE, 0, 0, 0, "0|1|2", "One|Many|Many, brighter", "0", "Inside buildings light bounces on from surface to surface. Needs indirect light."),
        F4OPT("F4RHI_GI_SUNSCALE", "Bounced light strength", "Ray tracing", SLIDER, LIVE, 0, 4, 0.1, "", "", "1", "How much sunlight comes back from sunlit walls and ground into the shade outdoors. 1 is the measured amount. Needs indirect light."),
        F4OPT("F4RHI_GI_COLOUR", "Bounced light colour (%)", "Ray tracing", SLIDER, LIVE, 0, 100, 5, "", "", "50", "Colour of light bounced into the shade. High: true to life, walls look redder and more orange. Low: the hues of the original game, just as bright."),
        F4OPT("F4RHI_CHARLIGHT", "NPC self-lighting", "Ray tracing", TOGGLE, LIVE, 0, 1, 1, "", "", "1", "The game gives characters a little light of their own, which can make them glow in dark rooms. Off: they are lit like everything else."),
        F4OPT("F4RHI_AO", "Ambient occlusion (ray-traced)", "Ray tracing", TOGGLE, RESTART, 0, 1, 1, "", "", "0", "Darker corners and creases, traced with short rays. Hard to see while Indirect light is on."),
        F4OPT("F4RHI_CONTACTSHADOWS", "Contact shadows", "Ray tracing", TOGGLE, RESTART, 0, 1, 1, "", "", "0", "Small shadows where things touch each other, for the sun and the lamps."),
        F4OPT("F4RHI_GODRAYS", "God rays", "Ray tracing", TOGGLE, RESTART, 0, 1, 1, "", "", "0", "Shafts of sunlight between buildings and trees, traced with rays."),
        F4OPT("F4RHI_GODRAYS_SCALE", "God ray strength", "Ray tracing", SLIDER, LIVE, 0, 100, 1, "", "", "1", "How bright the shafts of sunlight are."),
        F4OPT("F4RHI_LIGHTSHADOWS", "Lamp shadows", "Ray tracing", TOGGLE, RESTART, 0, 1, 1, "", "", "0", "Ray-traced shadows for lamps and other local lights."),
        F4OPT("F4RHI_LIGHTSHADOWS_SHADE", "Fitting-shadow distance", "Ray tracing", SLIDER, LIVE, 0, 252, 4, "", "", "64", "How far a lamp's own housing may shadow its light. Seen on lamps you come to after the change."),
        F4OPT("F4RHI_LIGHTFILL", "Fill lights", "Ray tracing", CHOICE, RESTART, 0, 0, 0, "0|1|2|3|4", "As any light|Lit, not shadowed|Dimmed|Removed|Shadowed softly", "3", "What happens to the game's invisible fill lights under lamp shadows."),
        F4OPT("F4RHI_LIGHTFILL_SCALE", "Fill-light level", "Ray tracing", SLIDER, LIVE, 0, 4, 0.05, "", "", "0.25", "Brightness of the game's invisible helper lights, which light rooms without a lamp to be seen. Lower is darker and truer."),
        F4OPT("F4RHI_RTTRANSMIT", "Light through thin surfaces", "Ray tracing", CHOICE, RESTART, 0, 0, 0, "0|1|2", "Off|Foliage|Foliage and sheets", "0", "Leaves and thin sheets let part of the light through."),
        F4OPT("F4RHI_RTREFLECT", "Reflections", "Ray tracing", CHOICE, RESTART, 0, 0, 0, "0|1|lite|metal", "Off|All glossy surfaces|Lite|Metal", "0", "Ray-traced reflections. All glossy surfaces: floors and paint as well as metal, but less steady on metal than Metal. Lite: shiny cube-mapped surfaces only, short rays. Metal: metal alone, whole parts of it (needs Metal surfaces)."),
        F4OPT("F4RHI_RTREFLECT_RAYS", "Metal reflection rays", "Ray tracing", CHOICE, LIVE, 0, 0, 0, "1|2|4", "Every pixel|1 in 2|1 in 4", "1", "How many of metal's pixels get a reflection ray each frame. Every pixel is clean; fewer rays are a little faster and leave fine grain on bright metal. Needs Reflections: Metal. Without Ray Reconstruction, 1 in 2 is 1 in 4."),
        F4OPT("F4RHI_GGX", "GGX lighting", "Ray tracing", CHOICE, RESTART, 0, 0, 0, "0|1|2", "Off|On|Comparison (numpad + steps through the sets)", "0", "Replacement light shaders with GGX highlights. 2 is a developer comparison mode and is not offered in menus."),
        F4OPT("F4RHI_CASTERS", "Shadow caster feed", "Ray tracing", TOGGLE, RESTART, 0, 1, 1, "", "", "0", "Objects outside the view still cast ray-traced shadows."),
        F4OPT("F4RHI_CASTER_RANGE", "Caster range (units)", "Ray tracing", SLIDER, LIVE, 1000, 40000, 500, "", "", "10000", "How far away things outside the picture still cast shadows into it. 70 units are about a metre."),
        F4OPT("F4RHI_LODCASTERS_RANGE", "Distant shadows", "Ray tracing", CHOICE, LIVE, 0, 0, 0, "0|24000|48000|96000|300000", "Off|350 m|700 m|1400 m|Maximum", "24000", "How far away the distant trees and buildings cast sun shadows. These are the simplified ones the game shows beyond the area it has loaded. A new setting takes a few seconds to appear."),
        F4OPT("F4RHI_PLAYERSHADOW", "First-person body shadow", "Ray tracing", TOGGLE, LIVE, 0, 1, 1, "", "", "0", "The player's body casts a shadow in first person."),
        F4OPT("F4RHI_PIPBOYLIGHT_MODE", "Pip-Boy light", "Ray tracing", CHOICE, LIVE, 0, 0, 0, "0|1|2", "Game's own|Shadows|Flashlight", "0", "The Pip-Boy light (and a helmet's lamp) casts ray-traced shadows, or shines ahead as a flashlight. Needs lamp shadows."),
        F4OPT("F4RHI_PIPBOYLIGHT_WIDTH", "Flashlight size (%)", "Ray tracing", SLIDER, LIVE, 25, 250, 5, "", "", "100", "How wide the flashlight's circle of light is. 200 is twice as wide as 100. It also changes the headlamp of power armor. Needs Pip-Boy light set to Flashlight."),
        F4OPT("F4RHI_FG", "Frame generation", "Upscaling", CHOICE, LIVE, 0, 0, 0, "0|2|3|4|auto", "Off|2x|3x|4x|Automatic", "0", "DLSS Frame Generation creates additional frames between the rendered ones for smoother motion. It adds some input latency. Requires a GeForce RTX 40 series card or newer. Use it together with Reflex."),
        F4OPT("F4RHI_REFLEX", "Reflex", "Latency", CHOICE, RESTART, 0, 0, 0, "0|1|2", "Off|On|On + boost", "0", "Reduces the delay between your input and the picture. Requires a GeForce card. Recommended with frame generation."),
        F4OPT("F4RHI_FRESH", "Reduced input lag", "Latency", CHOICE, LIVE, 0, 0, 0, "0|3", "Off|On", "0", "Reads the mouse and the gamepad just before a frame is drawn instead of one frame earlier. The effect is largest with frame generation."),
        F4OPT("F4RHI_REFLEXFPS", "Reflex frame cap (0 = none)", "Latency", SLIDER, RESTART, 0, 1000, 1, "", "", "", "Frames a second held by Reflex. Not set: just under the display's refresh rate."),
        F4OPT("F4RHI_FPSCAP", "Frame cap (0 = none)", "Latency", SLIDER, LIVE, 0, 1000, 1, "", "", "0", "The highest number of frames per second the game renders. 0: no limit."),
        F4OPT("F4RHI_SMOOTH", "Smooth streaming", "Smoothness", TOGGLE, RESTART, 0, 1, 1, "", "", "0", "Scene and acceleration-structure work off the main thread or inside a time budget."),
        F4OPT("F4RHI_RELEASEMS", "Release budget (ms a frame)", "Smoothness", SLIDER, RESTART, 0, 20, 0.5, "", "", "0", "Freed resources are released a little each frame."),
        F4OPT("F4RHI_PLACED", "Pooled video memory", "Smoothness", CHOICE, RESTART, 0, 0, 0, "0|1|2", "Off|First form|Pool", "0", "Textures and buffers placed in shared heaps."),
        F4OPT("F4RHI_LOADHOLD", "Hold after loading (seconds)", "Smoothness", SLIDER, RESTART, 0, 30, 1, "", "", "0", "The loading screen stays until the scene's work has caught up, at most this long."),
        F4OPT("F4RHI_RAM_PROFILE", "System memory profile", "Smoothness", CHOICE, RESTART, 0, 0, 0, "auto|16|32", "Automatic|16 GB RAM|32 GB+ RAM", "auto", "Memory budget used for keeping outdoor cells, archive buffers and ray-tracing structures cached across door transitions. Automatic selects 32 GB+ when at least 24 GB of physical RAM is installed."),
        F4OPT("F4RHI_EXTCACHE", "Keep outdoor world across doors", "Smoothness", TOGGLE, RESTART, 0, 1, 1, "", "", "0", "Keeps the 5x5 outdoor cell grid, precombines and ray-tracing structures ready in RAM while inside buildings, guarded by the system memory profile."),
        F4OPT("F4RHI_DOORPRELOAD", "Preload nearby doors", "Smoothness", TOGGLE, LIVE, 0, 1, 1, "", "", "0", "Quietly preloads the cell behind a nearby door before you open it, guarded by the system memory profile."),
        F4OPT("F4RHI_WAVES", "Water waves", "Water and fog", TOGGLE, LIVE, 0, 1, 1, "", "", "0", "Waves on outdoor water that run in from the sea, and algae that floats on them. Needs the shader package with the water shaders."),
        F4OPT("F4RHI_FOG_BRIGHT", "Fog brightness", "Water and fog", SLIDER, LIVE, 0.3, 1, 0.05, "", "", "1", "Brightness of the outdoor distance fog. 1 is the game's own."),
        F4OPT("F4RHI_FOG_FAR", "Fog amount", "Water and fog", SLIDER, LIVE, 0.04, 1, 0.04, "", "", "1", "How thick the outdoor distance fog is. 1 is the game's own."),
        F4OPT("F4RHI_GRASS_FAR", "Grass distance", "Water and fog", CHOICE, LIVE, 0, 0, 0, "0|3|4", "Game's own|Far|Farthest", "0", "Shows grass beyond the area the game has loaded, across the Commonwealth. Requires the grass file, which is built with the row \"Grass file\" in the options window (F10)."),
        F4OPT("F4RHI_FOG_STYLE", "Fog and sunbeams", "Water and fog", CHOICE, LIVE, 0, 0, 0, "0|1", "Soft beams|Clear air", "0", "Soft beams: sunbeams in a thin ground fog, as the rows Ground fog, Fog amount and Sunbeam colour set them. Clear air: the look of version 1.0, no ground fog; those three rows then rest."),
        F4OPT("F4RHI_AIR", "Ground fog", "Water and fog", SLIDER, LIVE, 0, 3, 0.25, "", "", "0", "Fog that lies near the ground, drifts, and is lit by the sun only where the sun reaches it. 0 is off; 1 is about the street haze of the original game. Below 1 the sunbeams in it stay as strong. Needs God rays."),
        F4OPT("F4RHI_AIR_WARM", "Sunbeam colour", "Water and fog", CHOICE, LIVE, 0, 0, 0, "0|0.5|1", "White|Half amber|Amber", "0", "Colour of the sunbeams in the ground fog when you look toward the sun. Amber is close to the original game's; just as bright. Needs Ground fog."),
        F4OPT("F4RHI_CLASSIC", "Classic view", "Camera", TOGGLE, LIVE, 0, 1, 1, "", "", "0", "The game seen from above, as in the first two Fallouts: hold the middle mouse button to turn the view, the wheel goes nearer and further. What hides the player is cut away. Needs the shader package made for it."),
        F4OPT("F4RHI_CLASSIC_SELF", "Yellow outline on your character", "Gameplay", TOGGLE, LIVE, 0, 1, 1, "", "", "1", "Classic view: a yellow line round your character, also through whatever stands in front."),
        F4OPT("F4RHI_CLASSIC_WASD", "Walking keys move the camera", "Gameplay", TOGGLE, LIVE, 0, 1, 1, "", "", "0", "Classic view: W, A, S and D move the view over the ground instead of your character, who walks by clicks. The view stays where you put it; Home brings it back to him."),
        F4OPT("F4RHI_CLASSIC_CLEANSTEP", "Clean steps", "Gameplay", TOGGLE, LIVE, 0, 1, 1, "", "", "1", "Classic view: your character turns at once, runs at full speed from the first step, keeps to the line and stops exactly on the hexagon, as in the old games. Off: he speeds up, runs in curves and glides to a stop, as Fallout 4 does it."),
        F4OPT("F4RHI_CLASSIC_SECTIONS", "Buildings in the way", "Gameplay", CHOICE, LIVE, 0, 0, 0, "6|4|3", "Whole objects|Whole pieces|Soft oval", "6", "Classic view, outdoors: what fades when something hides your character. Whole objects: every thing in the way, whole, with what hangs on it. Whole pieces: every part of a building in the way, cut at a height. Soft oval: only an oval round your character."),
        F4OPT("F4RHI_CLASSIC_PIPLIGHT", "Pip-Boy light indoors", "Gameplay", CHOICE, LIVE, 0, 0, 0, "2|1|0", "Beam|All round|Off", "2", "Classic view: your Pip-Boy lights up by itself in every interior and inside buildings outdoors, and goes out when you leave. A beam to where you look, or all round. Enemies do not see you better by it. Switching the game's own Pip-Boy light on and off again turns it off until you next come in."),
        F4OPT("F4RHI_CLASSIC_BOUNCES", "Light bounces in buildings", "Gameplay", CHOICE, LIVE, 0, 0, 0, "0|1|2", "One|Many|Many, brighter", "0", "Classic view, outdoors: light that falls into a building through windows, doors and holes, and that of its lamps, goes on from wall to wall. Needs indirect light."),
        F4OPT("F4RHI_FOV_FIRST", "First-person FOV (70 to 130)", "Camera", SLIDER, LIVE, 70, 130, 1, "", "", "", "Field of view of the world in first person, in degrees. Not set: the game's own (fDefault1stPersonFOV)."),
        F4OPT("F4RHI_FOV_HANDS", "Hands and weapon FOV (70 to 130)", "Camera", SLIDER, LIVE, 70, 130, 1, "", "", "", "Field of view the hands and the weapon are drawn with. Larger makes them smaller. Not set: what the save holds."),
        F4OPT("F4RHI_FOV_THIRD", "Third-person FOV (70 to 130)", "Camera", SLIDER, LIVE, 70, 130, 1, "", "", "", "The view in third person, in degrees. Not set: the game's own (fDefaultWorldFOV)."),
        F4OPT("F4RHI_LOADSCALE", "Loading screens at full size", "Screens", TOGGLE, LIVE, 0, 1, 1, "", "", "0", "Loading screens fill the whole screen while DLSS is on."),
        F4OPT("F4RHI_PIPBOYSCALE", "Pip-Boy keeps the render scale", "Screens", CHOICE, LIVE, 0, 0, 0, "0|1|2", "Off|Pip-Boy|All such screens", "0", "The world behind the Pip-Boy stays at the size DLSS renders it, so the frame rate does not drop when it opens."),
        F4OPT("F4RHI_POSTSCALE", "Effects after DLSS at full size", "Screens", TOGGLE, LIVE, 0, 1, 1, "", "", "0", "Effects drawn after DLSS (VATS and others) fill the whole screen."),
        F4OPT("F4RHI_FLARESCALE", "Sun glare follows the render scale", "Screens", TOGGLE, LIVE, 0, 1, 1, "", "", "0", "The sun's glare stays hidden behind buildings while DLSS is on."),
        F4OPT("F4RHI_COUNTER", "Frame counter", "Display", TOGGLE, LIVE, 0, 1, 1, "", "", "0", "Shows frames per second, the frame time and its recent history in the top left corner."),
    }, count(0), lock(SRWLOCK_INIT), fileRead(false)
    {
        while (count < MAX && o[count].name) ++count;
        // Not offered in menus (decided 2026-12-25); still in the store, the file and the environment, for tests:
        if (Option* p = Find("F4RHI_PLAYERSHADOW")) p->offer = "";   // the body shadow in first person: withdrawn after play
        if (Option* p = Find("F4RHI_FRESH")) p->offer = "";          // low input latency: always on, nothing speaks for turning it off (decided 2026-12-31)
        if (Option* p = Find("F4RHI_CLASSIC_BOUNCES")) p->offer = "";   // further bounces in opened buildings: hardly to be seen; for tests
        if (Option* p = Find("F4RHI_FG")) p->offer = "0|2";          // more pictures than 2x would hold the renderer to a third or a quarter of the display's rate
        if (Option* p = Find("F4RHI_HDR")) p->offer = "0|1";         // scRGB shows the same picture (hdr/hdr_out.inl); for tests and capture tools
        if (Option* p = Find("F4RHI_GI")) p->offer = "0|1";          // ReSTIR is not a choice in menus: off / on
        if (Option* p = Find("F4RHI_GGX")) p->offer = "0|1";         // 2 is the comparison mode (lighting\ggx_hook.cpp), a developer's tool
        { int n = 0; const PlayValue* k = PlayOptions(&n); for (int i = 0; i < n; ++i) if (Option* p = Find(k[i].name)) p->play = k[i].value; }
        path[0] = 0; extra[0] = 0; Load();
    }

    Option* Find(const char* name) { if (!name || strncmp(name, "F4RHI_", 6)) return nullptr; for (int i = 0; i < count; ++i) if (!strcmp(o[i].name + 6, name + 6)) return &o[i]; return nullptr; }

    void Load()
    {
        HMODULE module = nullptr; char off[8];
        if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCSTR>(&InfoOf), &module)) return;
        DWORD n = GetModuleFileNameA(module, path, MAX_PATH); if (!n || n >= MAX_PATH) { path[0] = 0; return; }
        char* slash = strrchr(path, '\\'); if (!slash || (slash - path) + 12 >= MAX_PATH) { path[0] = 0; return; }
        strcpy_s(slash + 1, MAX_PATH - (slash + 1 - path), "f4rhi.ini");
        if (GetEnvironmentVariableA("F4RHI_INI", off, sizeof off) && off[0] == '0') return;   // the file is neither read nor (see Save) written over
        HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f == INVALID_HANDLE_VALUE) return;
        static char text[16384]; DWORD got = 0; if (!ReadFile(f, text, sizeof text - 1, &got, nullptr)) got = 0; CloseHandle(f); text[got] = 0; fileRead = true;
        for (char* line = text; line && *line; ) {
            char* end = strpbrk(line, "\r\n"); char* next = end ? end + 1 : nullptr; if (end) *end = 0;
            char* p = line; while (*p == ' ' || *p == '\t') ++p;
            char* eq = strchr(p, '=');
            Option* opt = nullptr;
            if (*p && *p != ';' && *p != '#' && *p != '[' && eq) {
                char* ne = eq; while (ne > p && (ne[-1] == ' ' || ne[-1] == '\t')) --ne; const char keep = *ne; *ne = 0; opt = Find(p); *ne = keep;
                if (opt) { char* v = eq + 1; while (*v == ' ' || *v == '\t') ++v; size_t len = strlen(v); while (len && (v[len - 1] == ' ' || v[len - 1] == '\t')) --len;
                           if (len && len < VALUE) { memcpy(opt->boot, v, len); opt->boot[len] = 0; opt->hasBoot = true; memcpy(opt->saved, opt->boot, VALUE); opt->hasSaved = true; } }
            }
            if (!opt && *p && strncmp(p, "; f4rhi.ini", 11) && strlen(extra) + strlen(line) + 3 < sizeof extra) { strcat_s(extra, sizeof extra, line); strcat_s(extra, sizeof extra, "\r\n"); }
            line = next;
        }
    }

    // Called with the lock held. The whole file is written anew: our header, the saved options, the lines we did not understand.
    bool Save()
    {
        char off[8]; if (!path[0] || (GetEnvironmentVariableA("F4RHI_INI", off, sizeof off) && off[0] == '0')) return false;
        static char text[8192]; size_t at = 0;
        at += sprintf_s(text + at, sizeof text - at, "; f4rhi.ini: options of f4rhi.dll saved from its menu. One NAME=value a line, the same names and values as the\r\n; f4rhi.ini: F4RHI_* environment variables, which win over this file when set. Delete the file to go back to the defaults.\r\n");
        for (int i = 0; i < count; ++i) if (o[i].hasSaved) at += sprintf_s(text + at, sizeof text - at, "%s=%s\r\n", o[i].name, o[i].saved);
        if (extra[0]) at += sprintf_s(text + at, sizeof text - at, "%s", extra);
        char tmp[MAX_PATH + 8]; sprintf_s(tmp, "%s.tmp", path);
        HANDLE f = CreateFileA(tmp, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr); if (f == INVALID_HANDLE_VALUE) return false;
        DWORD wrote = 0; const bool ok = WriteFile(f, text, (DWORD)at, &wrote, nullptr) && wrote == at; CloseHandle(f);
        if (!ok || !MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING)) { DeleteFileA(tmp); return false; }
        return true;
    }

    static void InfoOf() {}   // an address inside this module, for Load
};
#undef F4OPT

inline Table& T() { static Table t; return t; }

// GetEnvironmentVariableA for a switch that may be in the table. Same return values and last error.
// A switch that is no option of the table: the environment, else a line NAME=VALUE of f4rhi.ini (which keeps such lines). Its length, 0: neither.
inline DWORD Line(const char* name, char* buf, DWORD size)
{
    if (const DWORD n = GetEnvironmentVariableA(name, buf, size)) return n < size ? n : 0;
    const size_t w = strlen(name); if (size) buf[0] = 0;
    for (const char* p = T().extra; *p; ) {
        const char* const end = p + strcspn(p, "\r\n");
        if (!_strnicmp(p, name, w) && p[w] == '=') { const size_t n = (size_t)(end - p) - w - 1; if (!n || n >= size) return 0; memcpy(buf, p + w + 1, n); buf[n] = 0; return (DWORD)n; }
        p = end + strspn(end, "\r\n");
    }
    return 0;
}
inline DWORD Env(const char* name, char* buf, DWORD size)
{
    Table& t = T(); Option* o = t.Find(name);
    if (!o) return GetEnvironmentVariableA(name, buf, size);
    char v[VALUE]; bool have = false;
    if (o->cls == LIVE) { AcquireSRWLockShared(&t.lock); if (o->hasSession) { memcpy(v, o->session, VALUE); have = true; } ReleaseSRWLockShared(&t.lock); }
    if (!have) {
        SetLastError(ERROR_SUCCESS); const DWORD n = GetEnvironmentVariableA(name, buf, size);
        if (n || GetLastError() != ERROR_ENVVAR_NOT_FOUND) return n;
        if (o->hasBoot) memcpy(v, o->boot, VALUE);
        else if (t.defaults && o->play) strcpy_s(v, VALUE, o->play);   // the play configuration (StartDefaults)
        else return 0;   // (the last error is ERROR_ENVVAR_NOT_FOUND)
    }
    const DWORD len = (DWORD)strlen(v);
    if (!buf || size <= len) return len + 1;
    memcpy(buf, v, len + 1); SetLastError(ERROR_SUCCESS); return len;
}

// Another list of choices for a row, for this PC's card (cards.h kFewer): gone is no value of the row any more, and wherever it was set, instead counts. For a RESTART option, before anything reads it.
// values null: the table's own list again (tests).
inline bool Narrow(const char* name, const char* values, const char* names, const char* text, const char* gone, const char* instead)
{
    Table& t = T(); Option* const o = t.Find(name); if (!o) return false; static struct { const char* values; const char* names; const char* text; } own[Table::MAX] = {}; auto& w = own[o - t.o]; bool was = false;
    if (!w.values) w = { o->choices, o->choiceLabels, o->text };
    char e[VALUE] = ""; const DWORD n = values ? GetEnvironmentVariableA(name, e, sizeof e) : 0; if (n && n < sizeof e && !_stricmp(e, gone)) { SetEnvironmentVariableA(name, instead); was = true; }
    AcquireSRWLockExclusive(&t.lock); o->choices = values ? values : w.values; o->choiceLabels = values ? names : w.names; o->text = values ? text : w.text;
    if (values && o->hasBoot && !_stricmp(o->boot, gone)) { strcpy_s(o->boot, instead); was = true; } if (values && o->hasSaved && !_stricmp(o->saved, gone)) strcpy_s(o->saved, instead);
    ReleaseSRWLockExclusive(&t.lock); return was;
}

inline int Count() { return T().count; }
inline int IndexOf(const char* name) { Table& t = T(); Option* o = t.Find(name); return o ? (int)(o - t.o) : -1; }

// The value a menu shows: what the user last chose if anything was chosen this session, otherwise what is in effect.
// *source: SRC_*. Returns false for a bad index.
inline bool Get(int index, char* out, size_t size, int* source = nullptr, bool* envSet = nullptr)
{
    Table& t = T(); if (index < 0 || index >= t.count || !out || !size) return false;
    Option& o = t.o[index]; char env[VALUE] = ""; SetLastError(ERROR_SUCCESS);
    const DWORD n = GetEnvironmentVariableA(o.name, env, sizeof env); const bool inEnv = (n && n < sizeof env) || (!n && GetLastError() != ERROR_ENVVAR_NOT_FOUND);
    if (envSet) *envSet = inEnv;
    AcquireSRWLockShared(&t.lock);
    const char* v; int src;
    if (o.hasSession) { v = o.session; src = SRC_SESSION; } else if (o.pending) { v = o.saved; src = SRC_SESSION; }
    else if (inEnv) { v = env; src = SRC_ENV; } else if (o.hasBoot) { v = o.boot; src = SRC_INI; } else { v = t.defaults && o.play ? o.play : o.builtin; src = SRC_DEFAULT; }
    strncpy_s(out, size, v, _TRUNCATE);
    ReleaseSRWLockShared(&t.lock);
    if (source) *source = src; return true;
}

inline bool Valid(const Option& o, const char* value, char* clean)
{
    if (!value) return false; while (*value == ' ') ++value; const size_t len = strlen(value); if (!len || len >= VALUE) return false;
    if (o.type == TOGGLE) { if (strcmp(value, "0") && strcmp(value, "1")) return false; strcpy_s(clean, VALUE, value); return true; }
    if (o.type == CHOICE) { for (const char* c = o.choices; c && *c; ) { const char* bar = strchr(c, '|'); const size_t n = bar ? (size_t)(bar - c) : strlen(c); if (n == len && !_strnicmp(c, value, n)) { memcpy(clean, c, n); clean[n] = 0; return true; } c = bar ? bar + 1 : nullptr; } return false; }
    char* end = nullptr; const double d = strtod(value, &end); if (end == value || *end || !(d >= o.min && d <= o.max)) return false;
    sprintf_s(clean, VALUE, "%.6g", d); return true;
}

// Set by the module that owns the features (f4rhi.cpp): puts a LIVE option's new value to work. Returns false when
// it could not be applied now (the value then waits for a restart like any other).
typedef bool (*ApplyFn)(int index, const char* name, const char* value);
inline ApplyFn& Apply() { static ApplyFn fn = nullptr; return fn; }

// Returns 0 refused (bad index or value), 1 applied live, 2 saved for the next start; +4: the environment variable is
// set and will win over the saved value at the next start; +8: the file could not be written (or F4RHI_INI=0).
// saveNow false: the file is written by the next Flush (a slider dragged in a menu reports many values).
inline int Set(int index, const char* value, bool saveNow = true)
{
    Table& t = T(); if (index < 0 || index >= t.count) return 0;
    Option& o = t.o[index]; char clean[VALUE]; if (!Valid(o, value, clean)) return 0;
    char env[VALUE]; SetLastError(ERROR_SUCCESS); const bool inEnv = GetEnvironmentVariableA(o.name, env, sizeof env) || GetLastError() != ERROR_ENVVAR_NOT_FOUND;
    bool live = false;
    if (o.cls == LIVE) {
        char before[VALUE]; bool had;
        AcquireSRWLockExclusive(&t.lock); had = o.hasSession; memcpy(before, o.session, VALUE); memcpy(o.session, clean, VALUE); o.hasSession = true; ReleaseSRWLockExclusive(&t.lock);
        live = Apply() && Apply()(index, o.name, clean);   // (outside the lock: the owner reads other options through Env)
        if (!live) { AcquireSRWLockExclusive(&t.lock); memcpy(o.session, before, VALUE); o.hasSession = had; ReleaseSRWLockExclusive(&t.lock); }
    }
    AcquireSRWLockExclusive(&t.lock);
    memcpy(o.saved, clean, VALUE); o.hasSaved = true; if (!live) o.pending = true; else o.pending = false;
    bool wrote = true; if (saveNow) { wrote = t.Save(); t.dirty = false; } else t.dirty = true;
    ReleaseSRWLockExclusive(&t.lock);
    return (live ? 1 : 2) | (inEnv ? 4 : 0) | (wrote ? 0 : 8);
}

// Writes the file if a change made with saveNow false is waiting. Returns true when the file is up to date.
inline bool Flush()
{
    Table& t = T(); AcquireSRWLockExclusive(&t.lock); bool ok = true; if (t.dirty) { ok = t.Save(); t.dirty = false; } ReleaseSRWLockExclusive(&t.lock); return ok;
}

inline bool Info(int index, F4RhiOptionInfo* out)
{
    Table& t = T(); if (index < 0 || index >= t.count || !out || out->size < sizeof(F4RhiOptionInfo)) return false;
    const Option& o = t.o[index]; char v[VALUE]; int src = 0; bool inEnv = false; Get(index, v, sizeof v, &src, &inEnv);
    out->type = o.type; out->cls = o.cls; out->source = src; out->pending = o.pending ? 1 : 0; out->envSet = inEnv ? 1 : 0; out->min = o.min; out->max = o.max; out->step = o.step;
    out->name = o.name; out->label = o.label; out->group = o.group; out->choices = o.choices; out->choiceLabels = o.choiceLabels; out->builtin = t.defaults && o.play ? o.play : o.builtin; out->description = o.text; out->offered = o.offer;
    return true;
}

// ---- release defaults ----
// Called once by f4rhi.dll at the start of its DllMain, before anything reads a switch (f4rhi.cpp). Returns whether the
// play configuration is now the default. It is not when F4RHI_DEFAULTS=0, or when F4RHI_MODE names another mode than
// native (dx11, on12 and the two-device mode are comparison paths: nothing is switched on for them unasked).
// A switch that is set in the environment, even to nothing, is never touched.
inline bool StartDefaults()
{
    char e[16]; SetLastError(ERROR_SUCCESS);
    DWORD n = GetEnvironmentVariableA("F4RHI_DEFAULTS", e, sizeof e); if (n && n < sizeof e && e[0] == '0') return false;
    n = GetEnvironmentVariableA("F4RHI_MODE", e, sizeof e); if (n && (n >= sizeof e || _stricmp(e, "native"))) return false;
    Table& t = T(); int count = 0; const PlayValue* k = PlaySwitches(&count);
    for (int i = 0; i < count && i < Table::SWITCHES; ++i) {
        SetLastError(ERROR_SUCCESS);
        if (GetEnvironmentVariableA(k[i].name, nullptr, 0) || GetLastError() != ERROR_ENVVAR_NOT_FOUND) continue;
        t.seeded[i] = SetEnvironmentVariableA(k[i].name, k[i].value) != 0;
    }
    // The frame counter: off, and on in Fallout Classic (a start with F4RHI_CLASSIC=1). A choice in f4rhi.ini or the environment wins, as for every option.
    { char c[VALUE] = ""; const DWORD got = GetEnvironmentVariableA("F4RHI_CLASSIC", c, sizeof c); const Option* const view = t.Find("F4RHI_CLASSIC"); if (!got && view && view->hasBoot) strcpy_s(c, view->boot); if (Option* const p = t.Find("F4RHI_COUNTER")) p->play = !strcmp(c, "1") ? "1" : nullptr; }
    t.defaults = true; return true;
}
// Takes StartDefaults back: the switches it set are removed and the table's options read as unset again. For the one
// case where the play configuration cannot run at all: native mode failed to start and the game goes on in Direct3D 11.
// Values a feature has already read stay read; nothing but the device set-up has read any by then.
inline void StopDefaults()
{
    Table& t = T(); if (!t.defaults) return;
    int count = 0; const PlayValue* k = PlaySwitches(&count);
    for (int i = 0; i < count && i < Table::SWITCHES; ++i) if (t.seeded[i]) { SetEnvironmentVariableA(k[i].name, nullptr); t.seeded[i] = false; }
    t.defaults = false;
}
inline bool DefaultsOn() { return T().defaults; }

// A notice shown once per install: true the first time `key` (e.g. "F4RHI_NOTICE_NATIVE") is asked about, and the line
// "key=1" is then kept in f4rhi.ini among the lines that are not options, so the next start answers false. With
// F4RHI_INI=0 (unattended runs) the answer is always false. If the file cannot be written the notice comes again at
// the next start, which is the honest side to err on.
inline bool NoticeOnce(const char* key)
{
    Table& t = T(); char off[8], line[80];
    if (!key || !t.path[0] || (GetEnvironmentVariableA("F4RHI_INI", off, sizeof off) && off[0] == '0')) return false;
    sprintf_s(line, "%s=1\r\n", key);
    AcquireSRWLockExclusive(&t.lock);
    const bool seen = strstr(t.extra, line) != nullptr;
    if (!seen && strlen(t.extra) + strlen(line) + 1 < sizeof t.extra) { strcat_s(t.extra, sizeof t.extra, line); t.Save(); }
    ReleaseSRWLockExclusive(&t.lock);
    return !seen;
}

}   // namespace f4opt
