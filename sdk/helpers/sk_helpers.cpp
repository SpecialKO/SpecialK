//
// Special K plug-in SDK: Special K's everyday functions, for a plug-in (see sk_helpers.h)
//

#include <SpecialK/stdafx.h>

#include <cstdarg>
#include <map>

const SK_PlugInAPI* SK_PlugIn_API  = nullptr;
HMODULE             SK_PlugIn_Self = nullptr;
HANDLE              SK_PlugIn_Stop = nullptr;
uint32_t            SK_PlugIn_InitFlags = 0;

const LONGLONG SK_PerfFreq = []
{
  LARGE_INTEGER freq;
  QueryPerformanceFrequency (&freq);
  return freq.QuadPart;
}();

namespace
{
  bool                  imgui_works = false;

  std::mutex            threads_lock;
  std::vector <HANDLE>  threads;
}

// -- Start and end ----------------------------------------------------------------------

bool
SK_PlugIn_Attach (const SK_PlugInAPI* api)
{
  if (! SK_PLUGIN_API_HAS (api, set_frame_generation))
    return false;

  SK_PlugIn_API = api;

  GetModuleHandleExW ( GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         reinterpret_cast <LPCWSTR> (&SK_PlugIn_Attach), &SK_PlugIn_Self );

  SK_PlugIn_Stop = CreateEventW (nullptr, TRUE, FALSE, nullptr);

  static SK_PlugIn_Registry registry;
  plugin_mgr = &registry;

  uint32_t missing = 0;
  imgui_works      = SK_ImGuiShim_Init (api, &missing);

  if (! imgui_works)
    SK_LOGi0 (L"Built for another version of Special K's ImGui: no control panel section or windows");

  return true;
}

void
SK_PlugIn_Detach (SK_UnloadReason reason)
{
  if (SK_PlugIn_Stop == nullptr)
    return;

  SetEvent (SK_PlugIn_Stop);

  // Windows has ended them by then if the game exits
  if (reason == SK_UNLOAD_EXIT)
    return;

  std::scoped_lock lock (threads_lock);

  for (HANDLE thread : threads)
  {
    if (WaitForSingleObject (thread, 5000) != WAIT_OBJECT_0)
      SK_LOGi0 (L"Thread %lu has not ended", GetThreadId (thread));

    CloseHandle (thread);
  }

  threads.clear ();
}

// -- Callbacks ---------------------------------------------------------------------------

SK_PlugIn_Registry* plugin_mgr = nullptr;

namespace
{
  bool SK_PLUGIN_CALL call_config (void)
  {
    if (! imgui_works)
      return false;

    SK_ImGuiShim_Sync ();

    bool changed = false;

    for (const auto& fn : plugin_mgr->config_fns.list)
      changed |= fn ();

    return changed;
  }

  void SK_PLUGIN_CALL call_windows (bool control_panel_open)
  {
    if (! imgui_works)
      return;

    SK_ImGuiShim_Sync ();

    for (const auto& fn : plugin_mgr->window_fns.list)
      fn (control_panel_open);
  }

  void SK_PLUGIN_CALL call_first_frame (IUnknown* pSwapChain, UINT SyncInterval, UINT Flags)
  {
    for (const auto& fn : plugin_mgr->first_frame_fns.list)
      fn (pSwapChain, SyncInterval, Flags);
  }

  void SK_PLUGIN_CALL call_begin_frame (void) { for (const auto& fn : plugin_mgr->begin_frame_fns.list) fn (); }
  void SK_PLUGIN_CALL call_end_frame   (void) { for (const auto& fn : plugin_mgr->end_frame_fns.list)   fn (); }
  void SK_PLUGIN_CALL call_exit_game   (void) { for (const auto& fn : plugin_mgr->exit_game_fns.list)   fn (); }

  void SK_PLUGIN_CALL call_key_press (BOOL Control, BOOL Shift, BOOL Alt, BYTE vkCode)
  {
    for (const auto& fn : plugin_mgr->key_press_fns.list)
      fn (Control, Shift, Alt, vkCode);
  }
}

SK_PlugIn_Registry::SK_PlugIn_Registry (void) :
  config_fns      (SK_PLUGIN_CB_CONTROL_PANEL, reinterpret_cast <void *> (&call_config)),
  window_fns      (SK_PLUGIN_CB_DRAW_WINDOWS,  reinterpret_cast <void *> (&call_windows)),
  first_frame_fns (SK_PLUGIN_CB_FIRST_FRAME,   reinterpret_cast <void *> (&call_first_frame)),
  begin_frame_fns (SK_PLUGIN_CB_BEGIN_FRAME,   reinterpret_cast <void *> (&call_begin_frame)),
  end_frame_fns   (SK_PLUGIN_CB_END_FRAME,     reinterpret_cast <void *> (&call_end_frame)),
  exit_game_fns   (SK_PLUGIN_CB_EXIT_GAME,     reinterpret_cast <void *> (&call_exit_game)),
  key_press_fns   (SK_PLUGIN_CB_KEY_PRESS,     reinterpret_cast <void *> (&call_key_press))
{
}

// -- Log, frames ----------------------------------------------------------------------------

void
SK_PlugIn_Log (int level, const wchar_t* source, const wchar_t* fmt, ...)
{
  if (SK_PlugIn_API == nullptr)
    return;

  if (level > 0)
  {
    int log_level = 0;
    SK_PlugIn_API->get_cfg (SK_CFG_SYSTEM_LOG_LEVEL, &log_level, sizeof (log_level));

    if (log_level < level)
      return;
  }

  va_list            args;
  va_start          (args, fmt);
  SK_PlugIn_API->log (SK_LOG_INFO, source, fmt, args);
  va_end            (args);
}

uint64_t
SK_GetFramesDrawn (void)
{
  return SK_PlugIn_API != nullptr ? SK_PlugIn_API->frames_drawn () : 0;
}

// -- Settings ----------------------------------------------------------------------------------

SK_PlugIn_FramerateLimit::operator float (void) const
{
  float fps = 0.0f;
  SK_PlugIn_API->get_cfg (SK_CFG_FRAMERATE_LIMIT_NOW, &fps, sizeof (fps));
  return fps;
}

float
SK_PlugIn_FramerateLimit::operator= (float fps) const
{
  SK_PlugIn_API->set_cfg (SK_CFG_FRAMERATE_LIMIT_NOW, &fps, sizeof (fps));
  return fps;
}

namespace
{
  // One of Special K's own parameters, kept by the plug-in API in place of an INI file
  template <typename _P>
  struct own_parameter_s final : _P
  {
    using value_t = typename _P::value_type;

    std::string section, name;

    bool read (const char* from, value_t& ref)
    {
      char text [4096] = { };

      const uint32_t size =
        SK_PlugIn_API->get_setting (SK_PlugIn_Self, from, name.c_str (), SK_SETTING_TEXT, text, sizeof (text));

      if (size == 0 || size > sizeof (text))
        return false;

      this->set_value_str (SK_UTF8ToWideChar (text).c_str ());

      ref = this->get_value ();

      return true;
    }

    // Its own, else the one from when this was a part of Special K
    bool load (value_t& ref) override
    {
      return
        read (nullptr, ref) || read (section.c_str (), ref);
    }

    void store (value_t val) override
    {
      this->set_value (val);

      SK_PlugIn_API->set_setting ( SK_PlugIn_Self, nullptr, name.c_str (), SK_SETTING_TEXT,
                                     SK_WideCharToUTF8 (this->get_value_str ()).c_str (), 0 );
    }
  };

  template <typename _P>
  _P* create_parameter (const wchar_t* section, const wchar_t* key, typename _P::value_type& ref)
  {
    // As long as the plug-in is loaded
    static std::vector <std::unique_ptr <own_parameter_s <_P>>> parameters;

    auto param = std::make_unique <own_parameter_s <_P>> ();

    param->section = SK_WideCharToUTF8 (section);
    param->name    = SK_WideCharToUTF8 (key);

    param->load  (ref);
    param->store (ref);

    parameters.push_back (std::move (param));

    return parameters.back ().get ();
  }
}

sk::ParameterBool*    _CreateConfigParameterBool    (const wchar_t* section, const wchar_t* key, bool&         ref, const wchar_t*) { return create_parameter <sk::ParameterBool>    (section, key, ref); }
sk::ParameterInt*     _CreateConfigParameterInt     (const wchar_t* section, const wchar_t* key, int&          ref, const wchar_t*) { return create_parameter <sk::ParameterInt>     (section, key, ref); }
sk::ParameterInt64*   _CreateConfigParameterInt64   (const wchar_t* section, const wchar_t* key, int64_t&      ref, const wchar_t*) { return create_parameter <sk::ParameterInt64>   (section, key, ref); }
sk::ParameterFloat*   _CreateConfigParameterFloat   (const wchar_t* section, const wchar_t* key, float&        ref, const wchar_t*) { return create_parameter <sk::ParameterFloat>   (section, key, ref); }
sk::ParameterStringW* _CreateConfigParameterStringW (const wchar_t* section, const wchar_t* key, std::wstring& ref, const wchar_t*) { return create_parameter <sk::ParameterStringW> (section, key, ref); }

// -- Hooks --------------------------------------------------------------------------------------

MH_STATUS
SK_CreateFuncHook (const wchar_t* name, void* target, void* detour, void** original)
{
  return static_cast <MH_STATUS> (
    SK_PlugIn_API->create_hook (SK_PlugIn_Self, name, target, detour, original)
  );
}

MH_STATUS
SK_CreateDLLHook2 (const wchar_t* module, const char* proc, void* detour, void** original, void** target)
{
  HMODULE hModule =
    GetModuleHandleW (module);

  if (hModule == nullptr)
    hModule = LoadLibraryW (module);

  void* address =
    hModule != nullptr ? reinterpret_cast <void *> (GetProcAddress (hModule, proc)) : nullptr;

  if (target != nullptr)
     *target = address;

  if (address == nullptr)
    return hModule == nullptr ? MH_ERROR_MODULE_NOT_FOUND : MH_ERROR_FUNCTION_NOT_FOUND;

  return SK_CreateFuncHook (SK_UTF8ToWideChar (proc).c_str (), address, detour, original);
}

MH_STATUS
SK_ApplyQueuedHooks (void)
{
  return static_cast <MH_STATUS> (SK_PlugIn_API->apply_queued_hooks ());
}

// -- Notifications ---------------------------------------------------------------------------------

bool
SK_ImGui_CreateNotification (const char* id, SK_ImGui_Toast::Type type, const char* caption, const char* title, DWORD ms, DWORD flags)
{
  SK_Notification n = { };

  n.size        = sizeof (n);
  n.type        = type == SK_ImGui_Toast::Success ? SK_NOTIFY_SUCCESS :
                  type == SK_ImGui_Toast::Warning ? SK_NOTIFY_WARNING :
                  type == SK_ImGui_Toast::Error   ? SK_NOTIFY_ERROR   : SK_NOTIFY_INFO;
  n.flags       = ((flags & SK_ImGui_Toast::ShowOnce)   != 0 ? SK_NOTIFY_ONCE   : 0) |
                  ((flags & SK_ImGui_Toast::ShowNewest) != 0 ? SK_NOTIFY_NEWEST : 0) |
                  (ms == INFINITE                            ? SK_NOTIFY_STAY   : 0);
  n.duration_ms = ms;
  n.id          = id;
  n.title       = (flags & SK_ImGui_Toast::ShowTitle)   != 0 ? title   : nullptr;
  n.text        = (flags & SK_ImGui_Toast::ShowCaption) != 0 ? caption : nullptr;

  return SK_PlugIn_API->notify (SK_PlugIn_Self, &n);
}

int
SK_ImGui_DismissNotification (const char* id)
{
  return static_cast <int> (SK_PlugIn_API->dismiss_notification (SK_PlugIn_Self, id));
}

// -- D3D11 --------------------------------------------------------------------------------------------

namespace
{
  std::vector <std::function <bool (ID3D11DeviceContext*, UINT)>> draw_fns;

  void SK_PLUGIN_CALL call_draw (SK_D3D11_Event ev, SK_D3D11_EventHeader* args, void*)
  {
    if (args->phase != SK_D3D11_PHASE_BEFORE)
      return;

    // The context is the first after the header in all of them
    auto* const pDevCtx = reinterpret_cast <SK_D3D11_DrawAutoArgs *> (args)->pDevCtx;
    UINT        count   = 0;

    switch (ev)
    {
      case SK_D3D11_EVENT_DRAW:                   count = reinterpret_cast <SK_D3D11_DrawArgs                 *> (args)->VertexCount;            break;
      case SK_D3D11_EVENT_DRAW_INDEXED:           count = reinterpret_cast <SK_D3D11_DrawIndexedArgs          *> (args)->IndexCount;             break;
      case SK_D3D11_EVENT_DRAW_INSTANCED:         count = reinterpret_cast <SK_D3D11_DrawInstancedArgs        *> (args)->VertexCountPerInstance; break;
      case SK_D3D11_EVENT_DRAW_INDEXED_INSTANCED: count = reinterpret_cast <SK_D3D11_DrawIndexedInstancedArgs *> (args)->IndexCountPerInstance;  break;
      default:                                                                                                                                   break;
    }

    for (const auto& fn : draw_fns)
      args->skip |= fn (pDevCtx, count);
  }

  std::mutex                             marks_lock;
  std::map <std::array <uint32_t, 3>, void*> marks;
}

void
SK_PlugIn_OnDraw (std::function <bool (ID3D11DeviceContext*, UINT)> fn)
{
  draw_fns.push_back (std::move (fn));

  if (draw_fns.size () > 1)
    return;

  for ( auto ev : { SK_D3D11_EVENT_DRAW,           SK_D3D11_EVENT_DRAW_INDEXED, SK_D3D11_EVENT_DRAW_INSTANCED,
                    SK_D3D11_EVENT_DRAW_INDEXED_INSTANCED, SK_D3D11_EVENT_DRAW_AUTO,
                    SK_D3D11_EVENT_DRAW_INSTANCED_INDIRECT, SK_D3D11_EVENT_DRAW_INDEXED_INSTANCED_INDIRECT } )
  {
    SK_PlugIn_API->register_d3d11_cb (SK_PlugIn_Self, ev, call_draw, nullptr);
  }
}

uint32_t
SK_PlugIn_CurrentShader (ID3D11DeviceContext* pDevCtx, uint32_t stage)
{
  const auto _Number = [](ID3D11DeviceChild* shader) -> uint32_t
  {
    if (shader == nullptr)
      return 0;

    const uint32_t crc32c =
      SK_PlugIn_API->d3d11_shader_crc32c (shader);

    shader->Release ();

    return crc32c;
  };

  switch (stage)
  {
    case SK_SHADER_VERTEX:   { ID3D11VertexShader*   s = nullptr; pDevCtx->VSGetShader (&s, nullptr, nullptr); return _Number (s); }
    case SK_SHADER_PIXEL:    { ID3D11PixelShader*    s = nullptr; pDevCtx->PSGetShader (&s, nullptr, nullptr); return _Number (s); }
    case SK_SHADER_GEOMETRY: { ID3D11GeometryShader* s = nullptr; pDevCtx->GSGetShader (&s, nullptr, nullptr); return _Number (s); }
    case SK_SHADER_HULL:     { ID3D11HullShader*     s = nullptr; pDevCtx->HSGetShader (&s, nullptr, nullptr); return _Number (s); }
    case SK_SHADER_DOMAIN:   { ID3D11DomainShader*   s = nullptr; pDevCtx->DSGetShader (&s, nullptr, nullptr); return _Number (s); }
    case SK_SHADER_COMPUTE:  { ID3D11ComputeShader*  s = nullptr; pDevCtx->CSGetShader (&s, nullptr, nullptr); return _Number (s); }
    default:                 return 0;
  }
}

void
SK_PlugIn_MarkShader (uint32_t stage, uint32_t crc32c, uint32_t mark, bool set)
{
  std::scoped_lock lock (marks_lock);

  auto& cookie =
    marks [{ stage, crc32c, mark }];

  if (set == (cookie != nullptr))
    return;

  if (set)
    cookie = SK_PlugIn_API->d3d11_mark_shader (SK_PlugIn_Self, stage, crc32c, mark);

  else
  {
    SK_PlugIn_API->unregister_cb (cookie);
    cookie = nullptr;
  }
}

// -- The game's code -------------------------------------------------------------------------------------

LPVOID
SK_Debug_GetImageBaseAddr (void)
{
  return GetModuleHandleW (nullptr);
}

void*
SK_ScanAlignedEx (const void* pattern, size_t len, const void* mask, void* after, int align)
{
  SK_CodeSearch search = { };

  search.size   = sizeof (search);
  search.flags  = SK_SEARCH_WHOLE_IMAGE;
  search.bytes  = static_cast <const uint8_t *> (pattern);
  search.mask   = static_cast <const uint8_t *> (mask);
  search.length = static_cast <uint32_t>        (len);

  std::vector <void *> found (64);

  const uint32_t count =
    SK_PlugIn_API->find_code (&search, found.data (), static_cast <uint32_t> (found.size ()));

  if (count > found.size ())
  {
    found.resize (count);
    SK_PlugIn_API->find_code (&search, found.data (), count);
  }

  const auto base = reinterpret_cast <uintptr_t> (GetModuleHandleW (nullptr));

  for (uint32_t i = 0; i < std::min <size_t> (count, found.size ()); ++i)
  {
    if (found [i] > after && (reinterpret_cast <uintptr_t> (found [i]) - base) % std::max (align, 1) == 0)
      return found [i];
  }

  return nullptr;
}

void*
SK_ScanAligned (const void* pattern, size_t len, const void* mask, int align)
{
  return SK_ScanAlignedEx (pattern, len, mask, nullptr, align);
}

bool
SK_InjectMemory (LPVOID addr, const void* bytes, size_t len, DWORD)
{
  return SK_PlugIn_API->patch_code (SK_PlugIn_Self, addr, bytes, static_cast <uint32_t> (len));
}

namespace
{
  bool has_protection (LPCVOID addr, DWORD wanted)
  {
    MEMORY_BASIC_INFORMATION info = { };

    return
      VirtualQuery (addr, &info, sizeof (info)) != 0 && info.State == MEM_COMMIT &&
        (info.Protect & (PAGE_GUARD | PAGE_NOACCESS)) == 0 && (info.Protect & wanted) != 0;
  }

  constexpr DWORD executable = PAGE_EXECUTE  | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY,
                  readable   = PAGE_READONLY | PAGE_READWRITE    | PAGE_WRITECOPY         | executable;
}

bool SK_IsAddressExecutable (LPCVOID addr) { return has_protection (addr, executable); }
bool SK_ValidatePointer     (LPCVOID addr) { return has_protection (addr, readable);   }

// -- The game, folders ---------------------------------------------------------------------------------------

namespace
{
  std::wstring get_path (SK_PathId id)
  {
    wchar_t                  path [MAX_PATH * 2] = { };
    SK_PlugIn_API->get_path (id, path, std::size (path));

    return path;
  }
}

const wchar_t* SK_GetHostPath     (void) { static const std::wstring path = get_path (SK_PATH_HOST);      return path.c_str (); }
const wchar_t* SK_GetConfigPath   (void) { static const std::wstring path = get_path (SK_PATH_CONFIG);    return path.c_str (); }
const wchar_t* SK_GetPlugInPath   (void) { static const std::wstring path = get_path (SK_PATH_PLUGIN);    return path.c_str (); }
std::wstring&  SK_GetDocumentsDir (void) { static       std::wstring path = get_path (SK_PATH_DOCUMENTS); return path;          }

const wchar_t*
SK_GetHostApp (void)
{
  static const std::wstring name = []
  {
    wchar_t             path [MAX_PATH * 2] = { };
    GetModuleFileNameW (nullptr, path, static_cast <DWORD> (std::size (path)));

    return std::wstring (PathFindFileNameW (path));
  }();

  return name.c_str ();
}

HWND SK_PlugIn_GameWindow       (void)                     { return SK_PlugIn_API->game_window        (false);         }
bool SK_IsGameWindowActive      (void)                     { return SK_PlugIn_API->game_window_active ();              }
void __stdcall SK_SetPluginName (const std::wstring& name) {        SK_PlugIn_API->set_plugin_name    (name.c_str ()); }

// -- Text, threads ---------------------------------------------------------------------------------------------

std::string
__cdecl
SK_FormatString (const char* const fmt, ...)
{
  va_list args;
  va_start (args, fmt);
  const int len = _vscprintf (fmt, args);
  va_end   (args);

  std::string out (static_cast <size_t> (std::max (len, 0)), '\0');

  va_start  (args, fmt);
  vsnprintf (out.data (), out.size () + 1, fmt, args);
  va_end    (args);

  return out;
}

std::wstring
SK_UTF8ToWideChar (const std::string& in)
{
  const int len =
    MultiByteToWideChar (CP_UTF8, 0, in.data (), static_cast <int> (in.size ()), nullptr, 0);

  std::wstring out (static_cast <size_t> (len), L'\0');

  MultiByteToWideChar (CP_UTF8, 0, in.data (), static_cast <int> (in.size ()), out.data (), len);

  return out;
}

void
WINAPI
SK_Thread_CreateEx (LPTHREAD_START_ROUTINE fn, LPCWSTR name, LPVOID user)
{
  const HANDLE thread =
    CreateThread (nullptr, 0, fn, user, 0, nullptr);

  if (thread == nullptr)
    return;

  if (name != nullptr)
    SetThreadDescription (thread, name);

  std::scoped_lock lock (threads_lock);

  // Those that are done need no waiting for
  std::erase_if (threads, [](HANDLE h)
  {
    return WaitForSingleObject (h, 0) == WAIT_OBJECT_0 && CloseHandle (h);
  });

  threads.push_back (thread);
}
