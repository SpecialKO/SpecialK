/**
 * This file is part of Special K.
 *
 * Special K is free software : you can redistribute it
 * and/or modify it under the terms of the GNU General Public License
 * as published by The Free Software Foundation, either version 3 of
 * the License, or (at your option) any later version.
 *
 * Special K is distributed in the hope that it will be useful,
 *
 * But WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with Special K.
 *
 *   If not, see <http://www.gnu.org/licenses/>.
 *
**/

//
// Special K's side of the external plug-in API (sdk/include/SpecialK/plugin_api.h)
//

#pragma once

#include "../../../sdk/include/SpecialK/plugin_api.h"

extern "C"
const SK_PlugInAPI* SK_PLUGIN_CALL
SKX_GetPlugInAPI (uint32_t major, uint32_t min_minor);

// Calls a plug-in's entry point, preferring SKPlugIn_InitEx over SKPlugIn_Init;
//   false when the plug-in has neither or its init failed (its registrations are
//   then removed)
bool SK_PlugInAPI_InitModule     (HMODULE hModule, uint32_t flags);
// Calls SKPlugIn_ShutdownEx (or SKPlugIn_Shutdown) and removes everything the
//   module registered
void SK_PlugInAPI_ShutdownModule (HMODULE hModule, SK_UnloadReason reason);
// Removes every callback, hook, listener, console command and variable owned by hModule; restore_code:
//   what it patched goes back, too
void SK_PlugInAPI_ReleaseOwner   (HMODULE hModule, bool restore_code);

// Called from Special K at the matching points
void SK_PlugInAPI_EndFrame         (void);
void SK_PlugInAPI_DisplayChange    (void) noexcept; // Windows told the game's window that displays have changed
bool SK_PlugInAPI_WantsCursorConfined (void) noexcept; // see SK_Window_GetPlugInClipRect (...)
void SK_PlugInAPI_KeyPress       (BOOL Control, BOOL Shift, BOOL Alt, BYTE vkCode);
void SK_PlugInAPI_DrawWindows    (bool control_panel_open);
void SK_PlugInAPI_DrawEULA       (void);
void SK_PlugInAPI_KeyboardFilter (BYTE* keys, bool dinput);
bool SK_PlugInAPI_DI8MouseFilter (DWORD cbData, void* state);
bool SK_PlugInAPI_XInputVirtualPad (XINPUT_STATE* pState);

// D3D11 events: Listening is a cheap check that is false when no plug-in listens to
//   the event, or when this thread is inside the call the event is about, or inside the
//   last listener for it (a call made there raises the event for the ones after it)
bool SK_PlugInAPI_D3D11_Listening (SK_D3D11_Event ev) noexcept;
// Returns true when a listener asked to skip the call; the after step has then been run
bool SK_PlugInAPI_D3D11_Before    (SK_D3D11_Event ev, SK_D3D11_EventHeader* args) noexcept;
void SK_PlugInAPI_D3D11_After     (SK_D3D11_Event ev, SK_D3D11_EventHeader* args) noexcept;

// ImGui exports (src/plugins/plugin_api_imgui.cpp, generated table)
void* SK_PLUGIN_CALL SK_PlugInAPI_ImGuiResolve  (const char* name, uint64_t sig_hash);
bool  SK_PLUGIN_CALL SK_PlugInAPI_ImGuiStructOK (uint32_t group, uint64_t layout_hash);

// Events whose call this thread is making.  A nested call of the same kind (Special
//   K's wrapped context calling the hooked vtable) raises no second event.
extern thread_local uint32_t SK_PlugInAPI_D3D11_Busy;

struct SK_PlugInAPI_D3D11_BusyScope
{
  explicit SK_PlugInAPI_D3D11_BusyScope (SK_D3D11_Event ev) noexcept :
    bit_ (1u << static_cast <uint32_t> (ev))
  {
    SK_PlugInAPI_D3D11_Busy |= bit_;
  }

  ~SK_PlugInAPI_D3D11_BusyScope (void) noexcept { SK_PlugInAPI_D3D11_Busy &= ~bit_; }

  uint32_t bit_;
};

// Raises the before / after events of a void D3D11 call; body (args) makes the call
//   with the (possibly rewritten) arguments
template <typename Args, typename Body>
__forceinline void
SK_PlugInAPI_D3D11_Void (SK_D3D11_Event ev, Args&& args, Body&& body) noexcept
{
  if (! SK_PlugInAPI_D3D11_Listening (ev))
  {
    body (args);
    return;
  }

  if (SK_PlugInAPI_D3D11_Before (ev, &args.hdr))
    return;

  {
    SK_PlugInAPI_D3D11_BusyScope busy (ev);
    body (args);
  }

  args.hdr.hr = S_OK;

  SK_PlugInAPI_D3D11_After (ev, &args.hdr);
}

// The same for D3D11 calls returning an HRESULT
template <typename Args, typename Body>
__forceinline HRESULT
SK_PlugInAPI_D3D11_HR (SK_D3D11_Event ev, Args&& args, Body&& body) noexcept
{
  if (! SK_PlugInAPI_D3D11_Listening (ev))
    return body (args);

  if (SK_PlugInAPI_D3D11_Before (ev, &args.hdr))
    return args.hdr.hr;

  {
    SK_PlugInAPI_D3D11_BusyScope busy (ev);
    args.hdr.hr = body (args);
  }

  SK_PlugInAPI_D3D11_After (ev, &args.hdr);

  return args.hdr.hr;
}
