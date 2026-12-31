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
// Special K plug-in API
// ---------------------
//
//  The one header an external plug-in needs to talk to Special K.
//
//  Rules (sdk/README.md has the whole design and how to use it):
//
//   * C types only: no std:: types and no Special K classes cross the boundary,
//       strings are passed in caller-owned buffers.  Special K and every plug-in
//       link their own CRT (/MT), so memory is always freed by the side that
//       allocated it.
//
//   * Fields are only ever appended.  A plug-in checks SK_PlugInAPI::size
//       (or SK_PLUGIN_API_HAS) before it uses a field newer than the minor
//       version it asked for, and turns that feature off when it is missing.
//
//   * A new major version is a breaking change; Special K refuses plug-ins
//       built for another major version.
//
//   * Every registration (callback, hook, D3D11 listener, console command or
//       variable) is owned by the HMODULE passed in.  Special K removes whatever
//       a plug-in leaves behind when it unloads or when its init fails.
//
//   * Every function pointer and callback uses SK_PLUGIN_CALL (__cdecl), so
//       32-bit plug-ins and Special K agree whatever default either is built with.
//

#ifndef SK_PLUGIN_API_H
#define SK_PLUGIN_API_H

#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>

#ifndef __cplusplus
# include <stdbool.h>
#endif

#include <Windows.h>
#include <d3d11.h>

// XINPUT_STATE, by its struct tag: Special K has its own XInput declarations,
//   so this header does not include <Xinput.h>; plug-ins include it themselves
struct _XINPUT_STATE;
// Likewise from <mmdeviceapi.h>
struct IMMDevice;

#define SK_PLUGIN_API_MAJOR 1 // breaking change
#define SK_PLUGIN_API_MINOR 5 // fields appended

#define SK_PLUGIN_CALL __cdecl

// True when the API table a plug-in received carries the given field
#define SK_PLUGIN_API_HAS(api,field)                                  \
  ( (api) != NULL &&                                                  \
    (api)->size >= offsetof (SK_PlugInAPI, field) + sizeof ((api)->field) )

#ifdef __cplusplus
extern "C" {
#endif

//////////////////////////////////////////////////////////////////////////////
// Callbacks
//////////////////////////////////////////////////////////////////////////////

typedef enum SK_PlugIn_CallbackType {
  SK_PLUGIN_CB_FIRST_FRAME        = 0, // SK_PlugInCB_FirstFrame_pfn
  SK_PLUGIN_CB_BEGIN_FRAME        = 1, // SK_PlugInCB_Frame_pfn
  SK_PLUGIN_CB_END_FRAME          = 2, // SK_PlugInCB_Frame_pfn
  SK_PLUGIN_CB_KEY_PRESS          = 3, // SK_PlugInCB_KeyPress_pfn
  SK_PLUGIN_CB_CONTROL_PANEL      = 4, // SK_PlugInCB_ControlPanel_pfn
  SK_PLUGIN_CB_DRAW_WINDOWS       = 5, // SK_PlugInCB_DrawWindows_pfn
  SK_PLUGIN_CB_EULA               = 6, // SK_PlugInCB_EULA_pfn
  SK_PLUGIN_CB_KEYBOARD_FILTER    = 7, // SK_PlugInCB_KeyboardFilter_pfn
  SK_PLUGIN_CB_DI8_MOUSE_FILTER   = 8, // SK_PlugInCB_DI8MouseFilter_pfn
  SK_PLUGIN_CB_XINPUT_VIRTUAL_PAD = 9, // SK_PlugInCB_XInputVirtualPad_pfn
  SK_PLUGIN_CB_EXIT_GAME          = 10,// SK_PlugInCB_Frame_pfn

  SK_PLUGIN_CB_COUNT_V1_0,

  // 1.1
  SK_PLUGIN_CB_CONTROLLERS_CHANGED = 11, // SK_PlugInCB_Frame_pfn; see get_controllers

  SK_PLUGIN_CB_COUNT_V1_1,

  // 1.2
  SK_PLUGIN_CB_DISPLAYS_CHANGED    = 12, // SK_PlugInCB_Frame_pfn; see get_displays

  SK_PLUGIN_CB_COUNT_V1_2
} SK_PlugIn_CallbackType;

// The first frame the game presents (swap chain, sync interval, flags)
typedef void (SK_PLUGIN_CALL *SK_PlugInCB_FirstFrame_pfn)    (IUnknown* pSwapChain, UINT SyncInterval, UINT Flags);
// Begin frame, end frame and exit game
typedef void (SK_PLUGIN_CALL *SK_PlugInCB_Frame_pfn)         (void);
// A key went down while the game had focus
typedef void (SK_PLUGIN_CALL *SK_PlugInCB_KeyPress_pfn)      (BOOL Control, BOOL Shift, BOOL Alt, BYTE vkCode);
// The plug-in's part of Special K's control panel; return true when a setting changed
typedef bool (SK_PLUGIN_CALL *SK_PlugInCB_ControlPanel_pfn)  (void);
// Every frame: the plug-in's own ImGui windows, whether or not the control panel is open
typedef void (SK_PLUGIN_CALL *SK_PlugInCB_DrawWindows_pfn)   (bool control_panel_open);
// Extra terms shown in Special K's EULA dialog
typedef void (SK_PLUGIN_CALL *SK_PlugInCB_EULA_pfn)          (void);
// What the game reads from the keyboard, after Special K's own filtering, and may be changed:
//   256 virtual-key bytes from GetKeyboardState (dinput = false) or 256 DIK scan-code bytes
//   from a DirectInput 8 keyboard (dinput = true)
typedef void (SK_PLUGIN_CALL *SK_PlugInCB_KeyboardFilter_pfn)(BYTE* keys, bool dinput);
// DirectInput 8 mouse state (DIMOUSESTATE or DIMOUSESTATE2, by cbData); returning true makes
//   the call succeed, for example to replay input while the device is not acquired
typedef bool (SK_PLUGIN_CALL *SK_PlugInCB_DI8MouseFilter_pfn)(DWORD cbData, void* state);
// A virtual gamepad for the game's XInput slot 0: returning true gives the game pState as the
//   plug-in left it, connected, as a new packet
typedef bool (SK_PLUGIN_CALL *SK_PlugInCB_XInputVirtualPad_pfn)(struct _XINPUT_STATE* pState);

//////////////////////////////////////////////////////////////////////////////
// D3D11 events
//////////////////////////////////////////////////////////////////////////////
//
//  Each listener is called before and after the call, in registration order.
//
//  Before: the arguments are writable.  A listener may point them elsewhere (a
//    changed texture description, other viewports) for the rest of the call.
//    Setting skip = true skips the call and the remaining listeners; for calls
//    that return an HRESULT, hr is then returned to the game.
//
//  After: hr holds the result, and created objects are in their out pointers.
//    A listener that skipped the call gets no after step.  Those called before it
//    do since 1.4, with skip = true; older versions left it out.
//
//  A call a listener makes from inside its own event does not raise the event for
//    it again.  Since 1.4 it does so for the listeners after it, which would not
//    hear of the call otherwise: a listener can make the call itself, once, several
//    times or changed, set skip, and the others see what is really drawn.  Older
//    versions raised no event for such a call.
//

typedef enum SK_D3D11_Event {
  SK_D3D11_EVENT_CREATE_BUFFER               = 0, // SK_D3D11_CreateBufferArgs
  SK_D3D11_EVENT_CREATE_TEXTURE2D            = 1, // SK_D3D11_CreateTexture2DArgs
  SK_D3D11_EVENT_CREATE_SHADER_RESOURCE_VIEW = 2, // SK_D3D11_CreateShaderResourceViewArgs
  SK_D3D11_EVENT_DRAW                        = 3, // SK_D3D11_DrawArgs
  SK_D3D11_EVENT_DRAW_INDEXED                = 4, // SK_D3D11_DrawIndexedArgs
  SK_D3D11_EVENT_DISPATCH                    = 5, // SK_D3D11_DispatchArgs
  SK_D3D11_EVENT_RS_SET_VIEWPORTS            = 6, // SK_D3D11_RSSetViewportsArgs
  SK_D3D11_EVENT_OM_SET_RENDER_TARGETS       = 7, // SK_D3D11_OMSetRenderTargetsArgs
  SK_D3D11_EVENT_RESOLVE_SUBRESOURCE         = 8, // SK_D3D11_ResolveSubresourceArgs

  SK_D3D11_EVENT_COUNT_V1_0,

  // 1.4: the other draws and dispatches
  SK_D3D11_EVENT_DRAW_INSTANCED                    =  9, // SK_D3D11_DrawInstancedArgs
  SK_D3D11_EVENT_DRAW_INDEXED_INSTANCED            = 10, // SK_D3D11_DrawIndexedInstancedArgs
  SK_D3D11_EVENT_DRAW_AUTO                         = 11, // SK_D3D11_DrawAutoArgs
  SK_D3D11_EVENT_DRAW_INSTANCED_INDIRECT           = 12, // SK_D3D11_DrawInstancedIndirectArgs
  SK_D3D11_EVENT_DRAW_INDEXED_INSTANCED_INDIRECT   = 13, // SK_D3D11_DrawIndexedInstancedIndirectArgs
  SK_D3D11_EVENT_DISPATCH_INDIRECT                 = 14, // SK_D3D11_DispatchIndirectArgs

  SK_D3D11_EVENT_COUNT_V1_4
} SK_D3D11_Event;

typedef enum SK_D3D11_Phase {
  SK_D3D11_PHASE_BEFORE = 0,
  SK_D3D11_PHASE_AFTER  = 1
} SK_D3D11_Phase;

typedef struct SK_D3D11_EventHeader {
  uint32_t       size;  // sizeof the whole args struct
  SK_D3D11_Phase phase;
  bool           skip;  // before: set to skip the call; after: a later listener did (1.4)
  HRESULT        hr;    // before + skip: returned to the game; after: the result
} SK_D3D11_EventHeader;

typedef struct SK_D3D11_CreateBufferArgs {
  SK_D3D11_EventHeader          hdr;
  ID3D11Device*                 pDevice;
  const D3D11_BUFFER_DESC*      pDesc;
  const D3D11_SUBRESOURCE_DATA* pInitialData;
  ID3D11Buffer**                ppBuffer;
} SK_D3D11_CreateBufferArgs;

typedef struct SK_D3D11_CreateTexture2DArgs {
  SK_D3D11_EventHeader          hdr;
  ID3D11Device*                 pDevice;
  const D3D11_TEXTURE2D_DESC*   pDesc;
  const D3D11_SUBRESOURCE_DATA* pInitialData;
  ID3D11Texture2D**             ppTexture2D;
} SK_D3D11_CreateTexture2DArgs;

typedef struct SK_D3D11_CreateShaderResourceViewArgs {
  SK_D3D11_EventHeader                   hdr;
  ID3D11Device*                          pDevice;
  ID3D11Resource*                        pResource;
  const D3D11_SHADER_RESOURCE_VIEW_DESC* pDesc;
  ID3D11ShaderResourceView**             ppSRView;
} SK_D3D11_CreateShaderResourceViewArgs;

typedef struct SK_D3D11_DrawArgs {
  SK_D3D11_EventHeader hdr;
  ID3D11DeviceContext* pDevCtx;
  UINT                 VertexCount;
  UINT                 StartVertexLocation;
} SK_D3D11_DrawArgs;

typedef struct SK_D3D11_DrawIndexedArgs {
  SK_D3D11_EventHeader hdr;
  ID3D11DeviceContext* pDevCtx;
  UINT                 IndexCount;
  UINT                 StartIndexLocation;
  INT                  BaseVertexLocation;
} SK_D3D11_DrawIndexedArgs;

typedef struct SK_D3D11_DispatchArgs {
  SK_D3D11_EventHeader hdr;
  ID3D11DeviceContext* pDevCtx;
  UINT                 ThreadGroupCountX;
  UINT                 ThreadGroupCountY;
  UINT                 ThreadGroupCountZ;
} SK_D3D11_DispatchArgs;

typedef struct SK_D3D11_RSSetViewportsArgs {
  SK_D3D11_EventHeader  hdr;
  ID3D11DeviceContext*  pDevCtx;
  UINT                  NumViewports;
  const D3D11_VIEWPORT* pViewports;
} SK_D3D11_RSSetViewportsArgs;

typedef struct SK_D3D11_OMSetRenderTargetsArgs {
  SK_D3D11_EventHeader           hdr;
  ID3D11DeviceContext*           pDevCtx;
  UINT                           NumViews;
  ID3D11RenderTargetView* const* ppRenderTargetViews;
  ID3D11DepthStencilView*        pDepthStencilView;
} SK_D3D11_OMSetRenderTargetsArgs;

typedef struct SK_D3D11_ResolveSubresourceArgs {
  SK_D3D11_EventHeader hdr;
  ID3D11DeviceContext* pDevCtx;
  ID3D11Resource*      pDstResource;
  UINT                 DstSubresource;
  ID3D11Resource*      pSrcResource;
  UINT                 SrcSubresource;
  DXGI_FORMAT          Format;
} SK_D3D11_ResolveSubresourceArgs;

typedef struct SK_D3D11_DrawInstancedArgs {
  SK_D3D11_EventHeader hdr;
  ID3D11DeviceContext* pDevCtx;
  UINT                 VertexCountPerInstance;
  UINT                 InstanceCount;
  UINT                 StartVertexLocation;
  UINT                 StartInstanceLocation;
} SK_D3D11_DrawInstancedArgs;

typedef struct SK_D3D11_DrawIndexedInstancedArgs {
  SK_D3D11_EventHeader hdr;
  ID3D11DeviceContext* pDevCtx;
  UINT                 IndexCountPerInstance;
  UINT                 InstanceCount;
  UINT                 StartIndexLocation;
  INT                  BaseVertexLocation;
  UINT                 StartInstanceLocation;
} SK_D3D11_DrawIndexedInstancedArgs;

typedef struct SK_D3D11_DrawAutoArgs {
  SK_D3D11_EventHeader hdr;
  ID3D11DeviceContext* pDevCtx;
} SK_D3D11_DrawAutoArgs;

typedef struct SK_D3D11_DrawInstancedIndirectArgs {
  SK_D3D11_EventHeader hdr;
  ID3D11DeviceContext* pDevCtx;
  ID3D11Buffer*        pBufferForArgs;
  UINT                 AlignedByteOffsetForArgs;
} SK_D3D11_DrawInstancedIndirectArgs;

typedef struct SK_D3D11_DrawIndexedInstancedIndirectArgs {
  SK_D3D11_EventHeader hdr;
  ID3D11DeviceContext* pDevCtx;
  ID3D11Buffer*        pBufferForArgs;
  UINT                 AlignedByteOffsetForArgs;
} SK_D3D11_DrawIndexedInstancedIndirectArgs;

typedef struct SK_D3D11_DispatchIndirectArgs {
  SK_D3D11_EventHeader hdr;
  ID3D11DeviceContext* pDevCtx;
  ID3D11Buffer*        pBufferForArgs;
  UINT                 AlignedByteOffsetForArgs;
} SK_D3D11_DispatchIndirectArgs;

// args points at the event's args struct, which starts with SK_D3D11_EventHeader
typedef void (SK_PLUGIN_CALL *SK_D3D11_Callback)(SK_D3D11_Event ev, SK_D3D11_EventHeader* args, void* user);

// For d3d11_mark_shader (1.4)
typedef enum SK_ShaderStage {
  SK_SHADER_VERTEX   = 0,
  SK_SHADER_PIXEL    = 1,
  SK_SHADER_GEOMETRY = 2,
  SK_SHADER_HULL     = 3,
  SK_SHADER_DOMAIN   = 4,
  SK_SHADER_COMPUTE  = 5
} SK_ShaderStage;

typedef enum SK_ShaderMark {
  SK_SHADER_MARK_HUD       = 0, // it draws the game's HUD: hidden by Special K's key for that, and in its
                                //   screenshots without HUD
  SK_SHADER_MARK_HIDE      = 1, // nothing is drawn with it (compute shaders: not run)
  SK_SHADER_MARK_ON_TOP    = 2, // drawn over everything that is there already, whatever its depth
  SK_SHADER_MARK_WIREFRAME = 3
} SK_ShaderMark;

// A pixel shader constant buffer override (Special K's existing mechanism):
//   while enabled, bytes [start_addr, start_addr + size) of the constant buffer bound
//   at slot, for the pixel shader with this hash and a buffer of buffer_size bytes,
//   are replaced with values
typedef struct SK_CBufferOverride {
  uint32_t shader_crc32c;   // pixel shader hash, as shown in Special K's shader tools
  uint32_t buffer_size;     // bytes
  bool     enable;
  uint32_t slot;
  uint32_t start_addr;      // bytes
  uint32_t size;            // bytes, at most sizeof (values)
  float    values [128];
} SK_CBufferOverride;

//////////////////////////////////////////////////////////////////////////////
// Settings
//////////////////////////////////////////////////////////////////////////////

typedef enum SK_CfgKey {
  SK_CFG_FRAMERATE_TARGET_FPS       = 0, // float
  SK_CFG_FRAMERATE_PRESENT_INTERVAL = 1, // int
  SK_CFG_FRAMERATE_SLEEPLESS_WINDOW = 2, // bool
  SK_CFG_FRAMERATE_SLEEPLESS_RENDER = 3, // bool
  SK_CFG_SYSTEM_LOG_LEVEL           = 4, // int
  SK_CFG_IMGUI_SHOW_EULA            = 5, // bool
  SK_CFG_OSD_SHOW                   = 6, // bool
  SK_CFG_DISPLAY_MAX_LUMINANCE      = 7, // float (read-only), nits
  SK_CFG_FRAMERATE_LIMIT_NOW        = 8, // float: the limit the limiter applies now (may differ
                                         //   from the setting, e.g. in the background)
  SK_CFG_DXGI_HIDE_HDR_SUPPORT      = 9, // bool: the game is not told the display supports HDR
                                         //   ([Render.DXGI] HideHDRSupport; saved when set)
  SK_CFG_NVAPI_DISABLE_HDR          = 10,// bool: NVAPI's HDR is off for the game
                                         //   ([NVIDIA.API] DisableHDR; saved when set)
  SK_CFG_DISPLAY_HDR_SUPPORTED      = 11,// bool (read-only): the game's display can show HDR,
                                         //   whether or not HDR is on in Windows
  SK_CFG_DISPLAY_HDR_ENABLED        = 12,// bool (read-only): HDR is on in Windows for the game's
                                         //   display (both from Windows' display configuration,
                                         //     so hiding HDR from the game does not change them)

  SK_CFG_COUNT_V1_0
} SK_CfgKey;

// For get_setting and set_setting (1.4)
typedef enum SK_SettingType {
  SK_SETTING_BOOL  = 0, // bool
  SK_SETTING_INT   = 1, // int32_t
  SK_SETTING_FLOAT = 2, // float
  SK_SETTING_INT64 = 3, // int64_t
  SK_SETTING_TEXT  = 4  // UTF-8 with its NUL, as in the INI file: any setting can be read and set like this
} SK_SettingType;

#define SK_SETTING_SAVE 0x1u // as if the user had changed it: also for the next starts

//////////////////////////////////////////////////////////////////////////////
// Console
//////////////////////////////////////////////////////////////////////////////

typedef enum SK_VarType {
  SK_VAR_BOOL   = 0, // bool
  SK_VAR_INT    = 1, // int32_t
  SK_VAR_FLOAT  = 2, // float
  SK_VAR_DOUBLE = 3  // double
} SK_VarType;

// Writes up to cap bytes (UTF-8, NUL-terminated) of reply text to out; returns the length written
typedef size_t (SK_PLUGIN_CALL *SK_CommandFn)(const char* args, char* out, size_t cap);

//////////////////////////////////////////////////////////////////////////////
// UI helpers
//////////////////////////////////////////////////////////////////////////////

typedef struct SK_KeybindPOD {
  const char* bind_name;            // label shown in the dialog
  BOOL        ctrl, shift, alt;
  USHORT      vKey;
  wchar_t     human_readable [64];  // filled in by Special K
} SK_KeybindPOD;

// For keybind_prompt (1.2)
#define SK_KEYBIND_MODIFIERS 0x1u // Shift, Ctrl and Alt can be bound on their own, as the left or right key
#define SK_KEYBIND_MOUSE     0x2u // Mouse 3 to 5 can be bound (VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2)

typedef enum SK_LogLevel {
  SK_LOG_INFO    = 0,
  SK_LOG_WARNING = 1,
  SK_LOG_ERROR   = 2,
  SK_LOG_DEBUG   = 3
} SK_LogLevel;

//////////////////////////////////////////////////////////////////////////////
// ImGui (see sdk/imgui_shim)
//////////////////////////////////////////////////////////////////////////////

//////////////////////////////////////////////////////////////////////////////
// Folders and input state
//////////////////////////////////////////////////////////////////////////////

typedef enum SK_PathId {
  SK_PATH_CONFIG      = 0, // the game's Special K profile folder, ending in a backslash
  SK_PATH_HOST        = 1, // the game executable's folder, no trailing backslash
  SK_PATH_DOCUMENTS   = 2, // the user's Documents folder, no trailing backslash
  SK_PATH_SCREENSHOTS = 3, // Special K's screenshot folder for this game
  SK_PATH_PLUGIN      = 4  // the calling plug-in's install folder (holding its plugin.json),
                           //   no trailing backslash; it runs from a copy elsewhere.
                           //   Fails for a plug-in loaded through an [Import.*] entry
} SK_PathId;

// imgui_wants_input flags
#define SK_IMGUI_WANTS_MOUSE        0x1u // Special K's UI uses the mouse
#define SK_IMGUI_WANTS_KEYBOARD     0x2u // Special K's UI uses the keyboard
#define SK_IMGUI_CONTROL_PANEL_OPEN 0x4u // the control panel is open
#define SK_IMGUI_WANTS_GAMEPAD      0x8u // Special K's UI uses the gamepad (1.4; an older one never sets this)

//////////////////////////////////////////////////////////////////////////////
// Controllers (1.4)
//////////////////////////////////////////////////////////////////////////////

// Whose buttons it has
typedef enum SK_ControllerFamily {
  SK_CONTROLLER_PLAYSTATION = 1,
  SK_CONTROLLER_XBOX        = 2, // or one that works like it: everything that XInput knows
  SK_CONTROLLER_NINTENDO    = 3, // through Steam Input only
  SK_CONTROLLER_OTHER       = 4
} SK_ControllerFamily;

typedef enum SK_ControllerModel {
  SK_CONTROLLER_DUALSHOCK3     = 1,
  SK_CONTROLLER_DUALSHOCK4     = 2,
  SK_CONTROLLER_DUALSENSE      = 3, // or one that works like it
  SK_CONTROLLER_DUALSENSE_EDGE = 4
} SK_ControllerModel;

typedef enum SK_ControllerConnection {
  SK_CONTROLLER_USB       = 1,
  SK_CONTROLLER_BLUETOOTH = 2,
  SK_CONTROLLER_ADAPTOR   = 3, // SONY's USB wireless adaptor for the DualShock 4
  SK_CONTROLLER_WIRELESS  = 4  // XInput does not tell whether that is Bluetooth or an adaptor
} SK_ControllerConnection;

typedef struct SK_ControllerInfo {
  uint32_t id;           // the same one for as long as the game runs, also when it is connected again
                         //   (one of XInput's: the same slot)
  uint32_t family;       // SK_ControllerFamily
  uint32_t model;        // SK_ControllerModel, 0: none of those; a newer Special K may know more of them
  uint32_t connection;   // SK_ControllerConnection, 0: unknown
  uint16_t vid, pid;     // 0: unknown
  int32_t  xinput_slot;  // 0 to 3; -1: not one of XInput's.  (Special K can show a PlayStation controller
                         //   to the game as slot 0; that is still -1)
  uint32_t steam_input;  // 1: Special K only knows it through Steam Input
  uint32_t active;       // 1: the one that was used last, or the first one while none has been.  Exactly
                         //   one of them is
  uint64_t last_active;  // QueryPerformanceCounter when a button or stick last moved, 0: not so far
  uint32_t headphones;   // 1: its headphone jack is in use (PlayStation controllers)
  uint32_t audio;        // 1: Windows has an audio device for it, see controller_audio_endpoint
} SK_ControllerInfo;

//////////////////////////////////////////////////////////////////////////////
// Displays (1.2)
//////////////////////////////////////////////////////////////////////////////

typedef struct SK_DisplayInfo {
  HMONITOR monitor;
  RECT     rect;             // on the desktop
  uint32_t primary;          // 1: Windows' main display
  uint32_t active;           // 1: the one the game's window is on
  uint32_t hdr_supported;    // 1: it can show HDR, whether or not HDR is on in Windows
  uint32_t hdr_enabled;      // 1: HDR is on in Windows, also while Special K hides that from the game
  uint32_t bits_per_color;
  uint32_t native_width, native_height;
  float    refresh_rate;     // Hz, as it runs now (0: unknown)
  float    max_luminance;    // nits, as the display tells (0: it does not)
  float    sdr_white;        // nits: how bright Windows shows SDR white while HDR is on
  wchar_t  device [32];      // Windows' name for it: \\.\DISPLAY1
  wchar_t  name   [64];      // its own name
} SK_DisplayInfo;

//////////////////////////////////////////////////////////////////////////////
// Notifications (1.3)
//////////////////////////////////////////////////////////////////////////////

typedef enum SK_NotificationType {
  SK_NOTIFY_SUCCESS = 0,
  SK_NOTIFY_WARNING = 1,
  SK_NOTIFY_ERROR   = 2,
  SK_NOTIFY_INFO    = 3
} SK_NotificationType;

#define SK_NOTIFY_ONCE   0x1u // not again in this run of the game
#define SK_NOTIFY_NEWEST 0x2u // takes the place of an earlier one with this id
#define SK_NOTIFY_STAY   0x4u // until dismiss_notification; duration_ms does not matter

typedef struct SK_Notification {
  uint32_t    size;         // sizeof (SK_Notification)
  uint32_t    type;         // SK_NotificationType
  uint32_t    flags;        // SK_NOTIFY_*
  uint32_t    duration_ms;
  const char* id;           // the plug-in's own name for it.  The user's settings for it (how long, not at
                            //   all, only once) are kept under that; NULL: none, and none of the flags work
  const char* title;        // UTF-8, as are the others; either may be NULL
  const char* text;
} SK_Notification;

//////////////////////////////////////////////////////////////////////////////
// Code search (1.3)
//////////////////////////////////////////////////////////////////////////////

#define SK_SEARCH_WHOLE_IMAGE 0x1u // all of the module's sections (for text and data), not only its code
#define SK_SEARCH_KEEP_NONE   0x2u // that there is no match is also kept for the next starts: only for a
                                   //   search made before anything patches the code

typedef struct SK_CodeSearch {
  uint32_t       size;      // sizeof (SK_CodeSearch)
  uint32_t       flags;     // SK_SEARCH_*
  HMODULE        module;    // NULL: the game's exe
  const uint8_t* bytes;
  const uint8_t* mask;      // 0: any byte matches there; NULL: all count.  The first byte has to count
  uint32_t       length;    // of bytes, and of mask; at most 4096
} SK_CodeSearch;

typedef enum SK_ImGuiStructGroup {
  SK_IMGUI_STRUCTS_PUBLIC   = 0, // ImGuiIO, ImGuiStyle, ImDrawList and the other imgui.h structs
  SK_IMGUI_STRUCTS_INTERNAL = 1  // ImGuiContext, ImGuiWindow and the other imgui_internal.h structs
} SK_ImGuiStructGroup;

//////////////////////////////////////////////////////////////////////////////
// The API table
//////////////////////////////////////////////////////////////////////////////

typedef struct SK_PlugInAPI {
  uint32_t size, major, minor;

  // Registration, owned by the caller's HMODULE; returns a cookie (NULL on failure)
  void*  (SK_PLUGIN_CALL *register_cb)  (HMODULE owner, SK_PlugIn_CallbackType type, void* fn);
  void   (SK_PLUGIN_CALL *unregister_cb)(void* cookie);

  // Hooks on game code, owned and removed on unload; returns an MH_STATUS (0 = MH_OK).
  //   The hook is queued: it takes effect at the next apply_queued_hooks.
  //   A function that Special K or another plug-in has hooked can be hooked, too: the last plug-in is called
  //     first, then the ones before it, and Special K keeps its own.  (Before 1.4 it took the place of any
  //     hook that was there.)  *orig can change later, so do not keep a copy of it
  int    (SK_PLUGIN_CALL *create_hook)       (HMODULE owner, const wchar_t* name, void* target, void* detour, void** orig);
  int    (SK_PLUGIN_CALL *apply_queued_hooks)(void);

  // D3D11 before / after events; returns a cookie for unregister_cb
  void*  (SK_PLUGIN_CALL *register_d3d11_cb)            (HMODULE owner, SK_D3D11_Event ev, SK_D3D11_Callback fn, void* user);
  void*  (SK_PLUGIN_CALL *d3d11_add_ps_cbuffer_override)(HMODULE owner, const SK_CBufferOverride* pod); // returns a cookie
  bool   (SK_PLUGIN_CALL *d3d11_set_ps_cbuffer_override)(void* cookie, const SK_CBufferOverride* pod);   // change it live
  bool   (SK_PLUGIN_CALL *hdr_16bit_swap)               (void);

  // Render, window and settings
  IUnknown* (SK_PLUGIN_CALL *render_device)(void);            // AddRef'd, NULL when none
  int       (SK_PLUGIN_CALL *render_api)   (void);            // SK_RenderAPI value
  double    (SK_PLUGIN_CALL *frame_delta)  (void);            // seconds
  HWND      (SK_PLUGIN_CALL *game_window)  (bool child);
  bool      (SK_PLUGIN_CALL *get_cfg)      (SK_CfgKey key, void*       value, size_t cb);
  bool      (SK_PLUGIN_CALL *set_cfg)      (SK_CfgKey key, const void* value, size_t cb);

  // Console; returns a cookie for unregister_cb
  void*  (SK_PLUGIN_CALL *add_command) (HMODULE owner, const char* name, SK_CommandFn fn);
  void*  (SK_PLUGIN_CALL *add_variable)(HMODULE owner, const char* name, SK_VarType type, void* storage);

  // Logging, input and UI helpers
  void   (SK_PLUGIN_CALL *log)                (int level, const wchar_t* tag, const wchar_t* fmt, va_list args);
  bool   (SK_PLUGIN_CALL *keybind_dialog)     (SK_KeybindPOD* kb);
  bool   (SK_PLUGIN_CALL *xinput_poll)        (int slot, struct _XINPUT_STATE* pState);
  SHORT  (SK_PLUGIN_CALL *get_async_key_state)(int vk);
  bool   (SK_PLUGIN_CALL *take_screenshot)    (int stage, bool allow_sound);
  void   (SK_PLUGIN_CALL *set_plugin_name)    (const wchar_t* name);

  // ImGui functions by name, checked per function and per struct group (see sdk/imgui_shim)
  void*  (SK_PLUGIN_CALL *imgui_resolve)  (const char* name, uint64_t sig_hash); // NULL on mismatch
  bool   (SK_PLUGIN_CALL *imgui_struct_ok)(uint32_t group, uint64_t layout_hash);

  // Folders, console, OSD, frames, window and input state, keybinds, HDR UI

  // Writes a folder (SK_PathId) to out, up to cch characters; false when unknown
  bool     (SK_PLUGIN_CALL *get_path)          (SK_PathId id, wchar_t* out, size_t cch);
  // Runs a console command line (as typed in Special K's console); the reply,
  //   UTF-8, goes to out (may be NULL).  False when the command failed.
  bool     (SK_PLUGIN_CALL *console_exec)      (const char* cmd_line, char* out, size_t cap);
  // Text in Special K's OSD under the plug-in's name (UTF-8; "" removes it)
  void     (SK_PLUGIN_CALL *osd_text)          (const char* app_name, const char* text);
  // Suspends (true) or resumes (false) Special K's frame rate limiter
  void     (SK_PLUGIN_CALL *limiter_suspend)   (bool suspend);
  uint64_t (SK_PLUGIN_CALL *frames_drawn)      (void);
  bool     (SK_PLUGIN_CALL *game_window_active)(void);
  HMONITOR (SK_PLUGIN_CALL *render_monitor)    (void);
  // Which of SK_IMGUI_WANTS_* / SK_IMGUI_CONTROL_PANEL_OPEN hold now
  uint32_t (SK_PLUGIN_CALL *imgui_wants_input) (void);
  // The cursor position as Special K sees it (unaffected by its cursor hooks);
  //   with local, in the game window's client coordinates
  bool     (SK_PLUGIN_CALL *cursor_pos)        (POINT* pt, bool local);
  // Frame of the last keybind editor shown; key presses within a few frames
  //   of it belong to the editor
  uint64_t (SK_PLUGIN_CALL *keybind_editor_frame)(void);
  // kb->human_readable to vKey and modifiers (parse), or back (update)
  void     (SK_PLUGIN_CALL *keybind_parse)     (SK_KeybindPOD* kb);
  void     (SK_PLUGIN_CALL *keybind_update)    (SK_KeybindPOD* kb);
  // An ImDrawCallback: the draws after it in the same draw list use the HDR
  //   brightness in its UserCallbackData (a float's bits, in nits; 0 = the OSD's).
  //   NULL when the renderer has no such support.
  void*    (SK_PLUGIN_CALL *imgui_hdr_nits_callback)(void);

  // 1.4: controllers.  (1.1 to 1.3 had other functions in these places, and no plug-in was released for
  //   them: look at minor)

  // The controllers that are connected, up to count of them, each cb bytes apart
  //   (sizeof (SK_ControllerInfo)); returns how many there are: PlayStation controllers, everything that
  //   XInput knows, and what Steam Input makes of others (a Switch Pro Controller ...).  A controller is
  //   there once, also when Special K or Steam Input shows it to the game as an Xbox one.
  //   Special K reads them anyway, so this costs next to nothing.  SK_PLUGIN_CB_CONTROLLERS_CHANGED comes
  //   when anything but last_active changes, so also when another one is used than before; for
  //   last_active of those in XInput's slots, a plug-in has to listen for it.
  //   None until Special K has looked for them, soon after the first frame
  uint32_t (SK_PLUGIN_CALL *get_controllers)     (SK_ControllerInfo* out, uint32_t count, uint32_t cb);
  // Has a controller play its audio device on its speaker (true), or as it does without this (false):
  //   through its headphone jack if something is plugged into it, else on a DualSense's speaker.
  //   The speaker plays the right channel; a DualSense's channels 3 and 4 are its vibration motors.
  //   Takes a few milliseconds: not for the render thread
  bool     (SK_PLUGIN_CALL *controller_speaker)  (uint32_t id, bool enable);
  // The controller's audio device, as Special K keeps it (AddRef'd, NULL when there is none): a
  //   DualSense's or a DualShock 4's on a cable or on SONY's adaptor.  None on Bluetooth, and for the
  //   first DualShock 4 (PID 05C4).  Once it is gone from Windows, what was made with it fails
  struct IMMDevice* (SK_PLUGIN_CALL *controller_audio_endpoint)(uint32_t id);
  void*    reserved; // NULL

  // 1.2: shaders, key bindings, displays and the cursor

  // The number Special K names a shader by (the CRC32C of its bytecode, as in its shader tools and in
  //   SK_CBufferOverride); 0 for one it does not know
  uint32_t (SK_PLUGIN_CALL *d3d11_shader_crc32c)  (ID3D11DeviceChild* shader);
  // A shader's bytecode as the game created it: returns its size in bytes, and copies it to out if
  //   it fits in cb.  0 when Special K did not keep it.  Not meant for every draw
  uint32_t (SK_PLUGIN_CALL *d3d11_shader_bytecode)(ID3D11DeviceChild* shader, void* out, uint32_t cb);
  // Like keybind_dialog, for bindings a plug-in reads by the state of their key: flags are
  //   SK_KEYBIND_*.  keybind_parse and keybind_update know what it binds.
  //   Open it with ImGui::OpenPopup (kb->bind_name).  True when the binding has changed
  bool     (SK_PLUGIN_CALL *keybind_prompt)       (SK_KeybindPOD* kb, uint32_t flags);
  // The displays of the graphics card the game runs on, up to count of them, each cb bytes apart
  //   (sizeof (SK_DisplayInfo)); returns how many there are.  SK_PLUGIN_CB_DISPLAYS_CHANGED comes when
  //   one of them or the game's display is another one or has changed, and half a second after Windows
  //   last told of a change, even if none of this is different (its list of modes may be)
  uint32_t (SK_PLUGIN_CALL *get_displays)         (SK_DisplayInfo* out, uint32_t count, uint32_t cb);
  // Keeps the cursor inside the game's picture (true) until owner lets it go again (false), or unloads.
  //   Not while Special K's control panel is open, the window is moved or not in front, or the user has
  //   set the cursor to be confined or not, or the mouse to stay out of the game; then the game's own
  //   choice is back.  Cheap to repeat
  void     (SK_PLUGIN_CALL *confine_cursor)       (HMODULE owner, bool confine);

  // 1.3: notifications, code search and code patches

  // Shows one of Special K's notifications, from any thread.  False when it is not shown (one with
  //   SK_NOTIFY_ONCE that was there already); the user can turn each of them off
  bool     (SK_PLUGIN_CALL *notify)               (HMODULE owner, const SK_Notification* notification);
  // Takes down those with this id; returns how many there were
  uint32_t (SK_PLUGIN_CALL *dismiss_notification) (HMODULE owner, const char* id);
  // Every place where a pattern matches, lowest address first: up to count of them go to out (may be
  //   NULL); returns how many there are, so 1 means that it is unique.  Matches are kept, also for the
  //   next starts of this build of the game, so asking again is cheap.  Search before you patch:
  //   code that has been changed is not found
  uint32_t (SK_PLUGIN_CALL *find_code)            (const SK_CodeSearch* search, void** out, uint32_t count);
  // Writes over code (or read-only data).  Special K keeps the bytes that were there, and puts them back
  //   when owner is unloaded or reloaded (not when the game exits).  At most 8 bytes within 8 aligned
  //   ones, or 16 within 16 (x64), change at once; of anything longer, a thread that runs through it
  //   meanwhile can see a part
  bool     (SK_PLUGIN_CALL *patch_code)           (HMODULE owner, void* addr, const void* bytes, uint32_t length);
  // For code a plug-in changes itself: only keeps the bytes that are there now, to be put back likewise
  bool     (SK_PLUGIN_CALL *keep_code)            (HMODULE owner, void* addr, uint32_t length);
  // Puts back what owner changed in this range now, or all of it (addr NULL).  Bytes that another
  //   plug-in has changed since stay as they are until it goes.  Returns the number of places
  uint32_t (SK_PLUGIN_CALL *restore_code)         (HMODULE owner, void* addr, uint32_t length);

  // 1.4: settings by name, and shader marks.  Settings can be read and set from any thread

  // Reads a setting: one of Special K's by the section and name it has in an INI file, as it is now
  //   ("Render.FrameRate", "SleeplessRenderThread"), or, with section NULL, one of the plug-in's own.
  //   Also what else there is in the game's INI file, for a plug-in that was a part of Special K before: that
  //   can only be read
  //   Returns its size in bytes, and copies it to value if it fits in cb.  0 when there is none, it is of
  //   another type, or (a few of Special K's, such as Window.System XOffset) it has another form while the
  //   game runs than in the INI file
  uint32_t (SK_PLUGIN_CALL *get_setting)          (HMODULE owner, const char* section, const char* name,
                                                   uint32_t type, void* value, uint32_t cb);
  // Changes a setting; value NULL takes that back.
  //
  //   One of Special K's (section and name as above) is only changed for as long as owner is there: the
  //   user's own value stays in the INI file, and is used again after that.  If the user changes it in the
  //   control panel meanwhile, theirs counts.  With SK_SETTING_SAVE it is changed for good; some are for all
  //   of the user's games.  Special K looks at many settings only when the game starts, so set them in
  //   init, and those that have to do with its start may even be too late then
  //
  //   One of the plug-in's own (section NULL) is always saved, in the section [PlugIn.<name>] of the game's
  //   INI file.  Text is one line; an empty one is as none, a float keeps six decimals, and "Enable" is
  //   Special K's.  The file is written a moment later, on another thread: cheap enough for a slider.
  //
  //   False if get_setting would not find it either, or it cannot be named or saved like this
  bool     (SK_PLUGIN_CALL *set_setting)          (HMODULE owner, const char* section, const char* name,
                                                   uint32_t type, const void* value, uint32_t flags);
  // What Special K's shader tools can do with a shader: stage is SK_ShaderStage, crc32c its number (see
  //   d3d11_shader_crc32c; the game does not have to have created it yet), mark SK_ShaderMark, for
  //   compute shaders only SK_SHADER_MARK_HIDE.  Returns a cookie for unregister_cb, which takes it back
  void*    (SK_PLUGIN_CALL *d3d11_mark_shader)    (HMODULE owner, uint32_t stage, uint32_t crc32c, uint32_t mark);
  // Whether frames are generated now, as far as Special K knows: its frame rate limiter and statistics
  //   go by that.  It notices a game's own DLSS Frame Generation; for one that it does not (added by a mod,
  //   for example), set tells it, whenever that is turned on or off.  Off again when owner is unloaded
  bool     (SK_PLUGIN_CALL *get_frame_generation) (void);
  void     (SK_PLUGIN_CALL *set_frame_generation) (HMODULE owner, bool active);

  // 1.5

  // How loud the controller's speaker is while controller_speaker has it, 0 to 100 (100 until this is
  //   called).  Use this rather than the volume Windows has for the audio device: that one also changes a
  //   DualSense's vibration, and stays changed.  Takes a few milliseconds: not for the render thread
  bool     (SK_PLUGIN_CALL *controller_speaker_volume)(uint32_t id, uint32_t percent);
} SK_PlugInAPI;

// Exported by SpecialK64.dll / SpecialK32.dll; NULL when major differs or min_minor is too new
typedef const SK_PlugInAPI* (SK_PLUGIN_CALL *SKX_GetPlugInAPI_pfn)(uint32_t major, uint32_t min_minor);

//////////////////////////////////////////////////////////////////////////////
// Plug-in entry points (exported by the plug-in)
//////////////////////////////////////////////////////////////////////////////

typedef enum SK_PlugInInitFlags {
  SK_PLUGIN_INIT_BOOT        = 0x1, // first load in this process
  SK_PLUGIN_INIT_RELOAD      = 0x2, // a reload; boot-only steps already ran
  SK_PLUGIN_INIT_LATE        = 0x4, // with BOOT: installed and loaded while the game runs; its
                                    //   swap chain exists and the first-frame callback has passed
  SK_PLUGIN_INIT_LOADER_LOCK = 0x8  // with BOOT: init runs while Special K's DLL starts, under
                                    //   the loader lock and before the game's code (only for a
                                    //   plug-in whose plugin.json says "loader_lock_safe": true).
                                    //   No thread starts until it returns: init must not wait
                                    //   for one (thread pool work included); work that does
                                    //   runs inline or later (SK_PLUGIN_CB_FIRST_FRAME)
} SK_PlugInInitFlags;

typedef enum SK_UnloadReason {
  SK_UNLOAD_EXIT   = 0, // the game is closing
  SK_UNLOAD_RELOAD = 1, // a newer copy is about to load
  SK_UNLOAD_FAILED = 2  // init failed
} SK_UnloadReason;

// BOOL SK_PLUGIN_CALL SKPlugIn_InitEx     (HMODULE hSpecialK, const SK_PlugInAPI* api, uint32_t flags);
// BOOL SK_PLUGIN_CALL SKPlugIn_ShutdownEx (SK_UnloadReason reason);
//
// The older pair, still called when the Ex versions are missing:
// BOOL WINAPI         SKPlugIn_Init       (HMODULE hSpecialK);
// BOOL WINAPI         SKPlugIn_Shutdown   (LPVOID  reserved);
//
// The Ex names are new rather than reused, because the old ones are __stdcall
//   and a 32-bit plug-in exporting a __cdecl function under an old name would
//   corrupt the stack of an older Special K.
typedef BOOL (SK_PLUGIN_CALL *SKPlugIn_InitEx_pfn)  (HMODULE hSpecialK, const SK_PlugInAPI* api, uint32_t flags);
typedef BOOL (SK_PLUGIN_CALL *SKPlugIn_ShutdownEx_pfn)(SK_UnloadReason reason);

#ifdef __cplusplus
}
#endif

#endif /* SK_PLUGIN_API_H */
