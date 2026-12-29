//
// Special K plug-in SDK: Special K's everyday functions, for a plug-in
// ---------------------------------------------------------------------
//
//  Code inside Special K logs, reads settings, starts threads and hooks functions with one line each.  This
//    gives a plug-in the same names, on top of the plug-in API.  It is meant for new plug-ins, and for
//      moving a plug-in out of Special K with few changes to its code.
//
//  Compile with the plug-in:
//
//    sdk/helpers/sk_helpers.cpp
//    sdk/ini/sk_ini.cpp              Special K's own INI code
//    sdk/ini/sk_ini_compat.cpp
//    sdk/imgui_shim/*.cpp            ImGui through Special K
//
//  with these on the include path, in this order: sdk/helpers/compat, sdk/include, sdk/imgui_shim, Special K's
//    include, Special K's depends/include.  Include <SpecialK/stdafx.h>, as in Special K, and have one
//
//      SK_PLUGIN_MAIN (MyPlugIn_Init)
//
//        void MyPlugIn_Init (void)
//        {
//          plugin_mgr->config_fns.emplace (MyPlugIn_ControlPanel);
//          ...
//        }
//
//  Needs plug-in API 1.4 ("api": { "major": 1, "min_minor": 4 } in plugin.json).
//

#pragma once

#include <SpecialK/stdafx.h>

// Special K's table, and the plug-in's own module
extern const SK_PlugInAPI* SK_PlugIn_API;
extern HMODULE             SK_PlugIn_Self;

// How it was loaded (SK_PlugInInitFlags).  After a live reload, or installed while the game runs, the first
//   frame has passed, and first_frame_fns are not called: do then in init what they do
extern uint32_t            SK_PlugIn_InitFlags;

inline bool SK_PlugIn_FirstFramePassed (void)
                         { return (SK_PlugIn_InitFlags & (SK_PLUGIN_INIT_RELOAD | SK_PLUGIN_INIT_LATE)) != 0; }

// Special K gave the plug-in its table; false: it is too old.  Leave ImGui alone if it says so in the log
bool SK_PlugIn_Attach (const SK_PlugInAPI* api);
// The plug-in unloads: its threads (SK_Thread_Create...) are told to end, and waited for unless the game exits
void SK_PlugIn_Detach (SK_UnloadReason reason);

#define SK_PLUGIN_MAIN(init_fn)                                                        \
  static void init_fn (void);                                                          \
  extern "C" __declspec (dllexport) BOOL SK_PLUGIN_CALL                                \
  SKPlugIn_InitEx (HMODULE, const SK_PlugInAPI* api, uint32_t flags) {                 \
    SK_PlugIn_InitFlags = flags;                                                       \
    if (! SK_PlugIn_Attach (api)) return FALSE;                                        \
    init_fn (); SK_ApplyQueuedHooks (); return TRUE; }                                 \
  extern "C" __declspec (dllexport) BOOL SK_PLUGIN_CALL                                \
  SKPlugIn_ShutdownEx (SK_UnloadReason reason) { SK_PlugIn_Detach (reason); return TRUE; }

// -- Callbacks: plugin_mgr, as in Special K ----------------------------------------------

template <typename Fn>
class SK_PlugIn_Callbacks
{
public:
  SK_PlugIn_Callbacks (SK_PlugIn_CallbackType type, void* caller) : type_ (type), caller_ (caller) { }

  // A function or a lambda
  void emplace (std::function <Fn> fn)
  {
    list.push_back (std::move (fn));

    if (list.size () == 1)
      SK_PlugIn_API->register_cb (SK_PlugIn_Self, type_, caller_);
  }

  void insert (std::function <Fn> fn) { emplace (std::move (fn)); }

  std::vector <std::function <Fn>> list; // only add to it in the plug-in's init

private:
  SK_PlugIn_CallbackType type_;
  void*                  caller_;
};

struct SK_PlugIn_Registry
{
  SK_PlugIn_Registry (void);

  SK_PlugIn_Callbacks <bool    (void)>                   config_fns;      // the control panel
  SK_PlugIn_Callbacks <void    (bool)>                   window_fns;      // own windows (is the panel open?)
  SK_PlugIn_Callbacks <HRESULT (IUnknown*, UINT, UINT)>  first_frame_fns;
  SK_PlugIn_Callbacks <void    (void)>                   begin_frame_fns;
  SK_PlugIn_Callbacks <void    (void)>                   end_frame_fns;
  SK_PlugIn_Callbacks <void    (void)>                   exit_game_fns;
  SK_PlugIn_Callbacks <void    (BOOL, BOOL, BOOL, BYTE)> key_press_fns;   // Ctrl, Shift, Alt, key
};

extern SK_PlugIn_Registry* plugin_mgr;

// -- Settings ------------------------------------------------------------------------------

template <typename T> constexpr uint32_t SK_PlugIn_SettingType =
  std::is_same_v <T, bool>    ? SK_SETTING_BOOL  :
  std::is_same_v <T, int>     ? SK_SETTING_INT   :
  std::is_same_v <T, float>   ? SK_SETTING_FLOAT :
  std::is_same_v <T, int64_t> ? SK_SETTING_INT64 : UINT32_MAX;

// One of Special K's settings, in place of config.<...>, by its section and name in Special K's INI file:
//
//   SK_PlugIn_Setting <bool> sleepless { "Render.FrameRate", "SleeplessRenderThread" };
//   sleepless = true;  // until the plug-in unloads; sleepless.save (true): for good
template <typename T>
struct SK_PlugIn_Setting
{
  static_assert (SK_PlugIn_SettingType <T> != UINT32_MAX, "bool, int, float or int64_t");

  const char* section;
  const char* name;

  T get (T none = { }) const
  {
    SK_PlugIn_API->get_setting (SK_PlugIn_Self, section, name, SK_PlugIn_SettingType <T>, &none, sizeof (T));
    return none;
  }

  bool set  (T value) const { return SK_PlugIn_API->set_setting (SK_PlugIn_Self, section, name, SK_PlugIn_SettingType <T>, &value, 0);               }
  bool save (T value) const { return SK_PlugIn_API->set_setting (SK_PlugIn_Self, section, name, SK_PlugIn_SettingType <T>, &value, SK_SETTING_SAVE); }

  operator T (void) const { return get (); }

  const SK_PlugIn_Setting& operator= (T value) const { set (value); return *this; }
};

// The limit that Special K's limiter applies now
struct SK_PlugIn_FramerateLimit
{
  operator float (void) const;
  float operator= (float fps) const;
};

inline SK_PlugIn_FramerateLimit __target_fps;

// The plug-in's own settings, as in Special K: reads ref, or saves what is in it if there is none yet, and
//   ->store saves another value.  Special K keeps them in [PlugIn.<name>], by key: give two sections no
//     equal keys.  What the user has from the time when this was a part of Special K, in section, is taken over
sk::ParameterBool*    _CreateConfigParameterBool    (const wchar_t* section, const wchar_t* key, bool&         ref, const wchar_t* description = L"");
sk::ParameterInt*     _CreateConfigParameterInt     (const wchar_t* section, const wchar_t* key, int&          ref, const wchar_t* description = L"");
sk::ParameterInt64*   _CreateConfigParameterInt64   (const wchar_t* section, const wchar_t* key, int64_t&      ref, const wchar_t* description = L"");
sk::ParameterFloat*   _CreateConfigParameterFloat   (const wchar_t* section, const wchar_t* key, float&        ref, const wchar_t* description = L"");
sk::ParameterStringW* _CreateConfigParameterStringW (const wchar_t* section, const wchar_t* key, std::wstring& ref, const wchar_t* description = L"");

// (Special K saves what changes by itself)
inline void SK_SaveConfig (void) { }

// -- Hooks: Special K owns them, and removes them with the plug-in --------------------------

enum MH_STATUS
{
  MH_UNKNOWN = -1, MH_OK = 0,
  MH_ERROR_ALREADY_INITIALIZED, MH_ERROR_NOT_INITIALIZED, MH_ERROR_ALREADY_CREATED,
  MH_ERROR_NOT_CREATED, MH_ERROR_ENABLED, MH_ERROR_DISABLED, MH_ERROR_NOT_EXECUTABLE,
  MH_ERROR_UNSUPPORTED_FUNCTION, MH_ERROR_MEMORY_ALLOC, MH_ERROR_MEMORY_PROTECT,
  MH_ERROR_MODULE_NOT_FOUND, MH_ERROR_FUNCTION_NOT_FOUND
};

// All of them are queued: they work from the next SK_ApplyQueuedHooks on (SK_PLUGIN_MAIN has one after init).
//   A function that Special K has hooked, too, can be hooked by itself, never by Special K's name for it
MH_STATUS SK_CreateFuncHook   (const wchar_t* name, void* target, void* detour, void** original);
MH_STATUS SK_CreateDLLHook2   (const wchar_t* module, const char* proc, void* detour, void** original, void** target = nullptr);
MH_STATUS SK_ApplyQueuedHooks (void);

inline MH_STATUS SK_CreateDLLHook   (const wchar_t* module, const char* proc, void* detour, void** original, void** target = nullptr)
                                          { return SK_CreateDLLHook2 (module, proc, detour, original, target); }
inline MH_STATUS SK_EnableHook      (void*) { return SK_ApplyQueuedHooks (); }
inline MH_STATUS SK_QueueEnableHook (void*) { return MH_OK; }
inline MH_STATUS MH_QueueEnableHook (void*) { return MH_OK; }
inline MH_STATUS MH_EnableHook      (void*) { return SK_ApplyQueuedHooks (); }

template <typename T, typename U>
constexpr T** static_cast_p2p (U** pp) noexcept { return reinterpret_cast <T **> (pp); }

// A method of a COM object, to be hooked: its place in the interface, from 0 (QueryInterface)
inline void* SK_PlugIn_Method (IUnknown* object, size_t index) { return (*reinterpret_cast <void ***> (object)) [index]; }

// -- Notifications ------------------------------------------------------------------------------

struct SK_ImGui_Toast
{
  enum Type  { Success, Warning, Error, Info, Other };
  enum Flags { UseDuration  = 0x001, ShowCaption  = 0x002, ShowTitle    = 0x004, ShowOnce     = 0x008,
               ShowNewest   = 0x010, ShowDismiss  = 0x020, Silenced     = 0x040, Unsilencable = 0x080,
               DoNotSaveINI = 0x100, ShowCfgPanel = 0x200 };
};

bool SK_ImGui_CreateNotification  (const char* id, SK_ImGui_Toast::Type type, const char* caption, const char* title, DWORD ms,
                                   DWORD flags = SK_ImGui_Toast::UseDuration | SK_ImGui_Toast::ShowCaption | SK_ImGui_Toast::ShowTitle);
int  SK_ImGui_DismissNotification (const char* id);

// (SK_ImGui_Warning is in <imgui/imgui.h>)

// -- D3D11 -------------------------------------------------------------------------------------------

// Called before each draw of the game, whatever kind; true: it is not drawn.  count: vertices or indices, 0 if
//   only the graphics card knows
void SK_PlugIn_OnDraw (std::function <bool (ID3D11DeviceContext* pDevCtx, UINT count)> fn);

// Special K's number of the shader that is used now (stage: SK_ShaderStage), 0: none
uint32_t SK_PlugIn_CurrentShader (ID3D11DeviceContext* pDevCtx, uint32_t stage = SK_SHADER_PIXEL);

// Sets or takes back one of SK_ShaderMark; again is as once
void SK_PlugIn_MarkShader (uint32_t stage, uint32_t crc32c, uint32_t mark, bool set = true);

#define SK_D3D11_DeclHUDShader_Vtx(crc32c) SK_PlugIn_MarkShader (SK_SHADER_VERTEX, (crc32c), SK_SHADER_MARK_HUD)
#define SK_D3D11_DeclHUDShader_Pix(crc32c) SK_PlugIn_MarkShader (SK_SHADER_PIXEL,  (crc32c), SK_SHADER_MARK_HUD)

// -- The game's code ----------------------------------------------------------------------------------

LPVOID SK_Debug_GetImageBaseAddr (void); // the game's exe

// The first match in the game's exe, at a multiple of align from its start; mask 0: any byte.  Search before
//   patching.  nullptr: none
void* SK_ScanAlignedEx (const void* pattern, size_t len, const void* mask, void* after, int align = 1);
void* SK_ScanAligned   (const void* pattern, size_t len, const void* mask,              int align = 1);

// Writes over code; Special K puts it back when the plug-in unloads
bool SK_InjectMemory (LPVOID addr, const void* bytes, size_t len, DWORD protection = PAGE_EXECUTE_READWRITE);

bool SK_IsAddressExecutable (LPCVOID addr);
bool SK_ValidatePointer     (LPCVOID addr); // can be read

// -- The game, folders, frames ---------------------------------------------------------------------------

const wchar_t* SK_GetHostApp      (void); // the exe's name
const wchar_t* SK_GetHostPath     (void); // its folder
const wchar_t* SK_GetConfigPath   (void); // the game's profile, ending in a backslash
const wchar_t* SK_GetPlugInPath   (void); // the plug-in's own folder; the DLL runs from a copy elsewhere
std::wstring&  SK_GetDocumentsDir (void);

HWND SK_PlugIn_GameWindow     (void);
bool SK_IsGameWindowActive    (void);
void __stdcall SK_SetPluginName (const std::wstring& name);

// -- Modules, text, time, threads --------------------------------------------------------------------------

inline HMODULE SK_GetModuleHandleW (const wchar_t* name)                { return GetModuleHandleW (name); }
inline HMODULE SK_GetModuleHandle  (const wchar_t* name)                { return GetModuleHandleW (name); }
inline FARPROC SK_GetProcAddress   (HMODULE module, const char* proc)   { return module != nullptr ? GetProcAddress (module, proc) : nullptr; }
inline FARPROC SK_GetProcAddress   (const wchar_t* module, const char* proc) { return SK_GetProcAddress (GetModuleHandleW (module), proc); }

std::string  __cdecl SK_FormatString (const char* const fmt, ...);
std::wstring         SK_UTF8ToWideChar (const std::string& in);

// (Special K's versions of these step around its own hooks; a plug-in's go through them, as the game's do)
inline DWORD SK_SleepEx     (DWORD ms, BOOL alertable) { return SleepEx (ms, alertable); }
inline void  SK_Sleep       (DWORD ms)                 { SleepEx (ms, FALSE);            }
inline BOOL  SK_CloseHandle (HANDLE handle)            { return CloseHandle (handle);    }
inline DWORD SK_timeGetTime (void)                     { return static_cast <DWORD> (GetTickCount64 ()); }

inline LARGE_INTEGER SK_QueryPerf (void) { LARGE_INTEGER now; QueryPerformanceCounter (&now); return now; }
extern const LONGLONG SK_PerfFreq;

// A thread of the plug-in has to end before it unloads: wait for this, or look whether it is set
extern HANDLE SK_PlugIn_Stop;
#define __SK_DLL_TeardownEvent SK_PlugIn_Stop

void WINAPI SK_Thread_CreateEx  (LPTHREAD_START_ROUTINE fn, LPCWSTR name = nullptr, LPVOID user = nullptr);
inline void SK_Thread_Create    (LPTHREAD_START_ROUTINE fn, LPVOID user = nullptr) { SK_Thread_CreateEx (fn, nullptr, user); }
inline bool SK_Thread_CloseSelf (void)                                             { return true; }

#define SK_RunOnce(x) do { static volatile LONG __once = TRUE; \
               if (InterlockedCompareExchange (&__once, FALSE, TRUE)) { x; } } while (0)
