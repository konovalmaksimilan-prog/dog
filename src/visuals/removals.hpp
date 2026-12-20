#pragma once
// Camera options and removals (world tab, "camera" and "removals" pages).
//
// Camera, in the client mode's OverrideView (the hook unlock spectating already uses, installed when either needs it):
//   field of view   CViewSetup +0x498 (not while scoped: the zoom stays)
//   viewmodel fov   CViewSetup +0x49C
//   viewmodel x/y/z -10 ... 10: client CalcViewModel hooked, its result replaced after the game's own clamp (x -2 ... 2.5, y and z
//                   -2 ... 2, fov 60 ... 68) for your own pawn; the viewmodel_offset_x / _y / _z convars get the part inside those limits
//   third person    the view origin (+0x4A0) moved behind the eyes, stopped by a hull trace at walls; the viewmodel hidden meanwhile
//   view punch      the view angles' (+0x4B8) pitch / yaw set to CCSGOInput's own (GetViewAngles), as the reference does
// Removals, from the velocity reference (signatures checked unique on the installed client.dll):
//   crosshair  client RenderCrosshair -> false          scope    client RenderScope, then the scope's draw flag (+4) cleared
//   legs       client DrawLegs -> nothing               decals   client RenderDecals -> nothing
//   3D skybox, post processing, particles, the HUD (kill feed kept), the viewmodel: their convars (r_draw3dskybox,
//   r_csgo_postprocess_enable, r_drawparticles, cl_draw_only_deathnotices, r_drawviewmodel), put back as they were when switched off.
// Nothing is hooked or written until an option is first switched on.
#include <cstdint>

namespace removals {

// Every frame (render thread): hooks what the options need the first time, keeps the convars where the options want them.
void tick();
// Puts the convars back (unload).
void shutdown();

// The camera's part of OverrideView (main thread). True when a camera option is on (the hook is wanted).
bool camera_wanted();
void on_override_view(uintptr_t view_setup);

} // namespace removals
