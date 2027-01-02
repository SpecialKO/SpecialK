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
// The external plug-in API: one table of C functions handed to plug-in DLLs,
//   with every registration owned by the plug-in's HMODULE so it can be removed
//   when the plug-in unloads or its init fails.
//

#include <SpecialK/stdafx.h>
#include <SpecialK/plugin/plugin_api.h>
#include <SpecialK/plugin/plugin_manager.h>
#include <SpecialK/plugin/code_search.h>
#include <SpecialK/plugin/plugin_hooks.h>
#include <SpecialK/plugin/plugin_settings.h>
#include <SpecialK/render/screenshot.h>
#include <SpecialK/render/d3d11/d3d11_core.h>
#include <SpecialK/render/d3d11/d3d11_state_tracker.h>
#include <SpecialK/osd/text.h>
#include <SpecialK/window.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

#ifdef  __SK_SUBSYSTEM__
#undef  __SK_SUBSYSTEM__
#endif
#define __SK_SUBSYSTEM__ L"PlugIn API"

extern void CALLBACK SK_PluginKeyPress (BOOL Control, BOOL Shift, BOOL Alt, BYTE vkCode);
extern bool          __SK_HDR_16BitSwap;

extern SK_LazyGlobal <concurrency::concurrent_vector <d3d11_shader_tracking_s::cbuffer_override_s>>
                     __SK_D3D11_PixelShader_CBuffer_Overrides;

namespace
{
  //////////////////////////////////////////////////////////////////////////
  // Owned registrations
  //////////////////////////////////////////////////////////////////////////

  enum class reg_kind {
    Callback,
    D3D11,
    Command,
    Variable,
    CBufferOverride,
    ShaderMark
  };

  struct registration_s {
    uint64_t    id     = 0;
    reg_kind    kind   = reg_kind::Callback;
    HMODULE     owner  = nullptr;
    uint32_t    type   = 0;       // callback type, D3D11 event or shader mark
    void*       fn     = nullptr;
    void*       user   = nullptr;
    std::string name;             // console command / variable
    d3d11_shader_tracking_s::cbuffer_override_s*
                cbuffer = nullptr;
    uint32_t    crc32c = 0;       // shader mark
    SK_D3D11_ShaderType
                stage  = SK_D3D11_ShaderType::Invalid;
  };

  // Listeners for each callback type and D3D11 event, published as immutable
  //   snapshots so the hot paths (draw calls) never take a lock
  struct listener_s {
    uint64_t id;
    void*    fn;
    void*    user;
  };

  using listener_list = std::vector <listener_s>;

  constexpr size_t num_cb_types     = SK_PLUGIN_CB_COUNT_V1_2;
  constexpr size_t num_d3d11_events = SK_D3D11_EVENT_COUNT_V1_4;

  struct registry_s {
    std::mutex                                       lock;
    std::vector <registration_s>                     regs;
    uint64_t                                         next_id = 1;

    std::atomic <std::shared_ptr <const listener_list>> callbacks [num_cb_types];
    std::atomic <std::shared_ptr <const listener_list>> d3d11     [num_d3d11_events];
    std::atomic <uint64_t>                              d3d11_last [num_d3d11_events] = { }; // the last listener's id (0: none)

    std::vector <HMODULE>                            cursor_owners;   // who has the cursor confined
    std::atomic <bool>                               cursor_confined = false;
  };

  registry_s& registry (void)
  {
    static registry_s* reg = new registry_s (); // never freed: callbacks may run during teardown
    return *reg;
  }

  // Rebuilds the published listener snapshots from regs; call with the lock held
  void republish (registry_s& reg)
  {
    listener_list cbs   [num_cb_types];
    listener_list d3d11 [num_d3d11_events];

    for (const auto& r : reg.regs)
    {
      if (r.kind == reg_kind::Callback && r.type < num_cb_types)
        cbs [r.type].push_back ({ r.id, r.fn, r.user });

      else if (r.kind == reg_kind::D3D11 && r.type < num_d3d11_events)
        d3d11 [r.type].push_back ({ r.id, r.fn, r.user });
    }

    for (size_t i = 0; i < num_cb_types; ++i)
      reg.callbacks [i].store (std::make_shared <const listener_list> (std::move (cbs [i])));

    for (size_t i = 0; i < num_d3d11_events; ++i)
    {
      reg.d3d11_last [i].store (d3d11 [i].empty () ? 0 : d3d11 [i].back ().id);
      reg.d3d11       [i].store (std::make_shared <const listener_list> (std::move (d3d11 [i])));
    }
  }

  std::shared_ptr <const listener_list> callbacks_of (SK_PlugIn_CallbackType type)
  {
    if (static_cast <size_t> (type) >= num_cb_types)
      return nullptr;

    return registry ().callbacks [type].load ();
  }

  void* add_registration (registration_s&& r)
  {
    auto& reg = registry ();
    std::scoped_lock lock (reg.lock);

    r.id = reg.next_id++;

    void* cookie =
      reinterpret_cast <void *> (static_cast <uintptr_t> (r.id));

    reg.regs.push_back (std::move (r));
    republish          (reg);

    return cookie;
  }

  // Undoes what a registration did outside of the registry; call without the lock
  void undo_registration (const registration_s& r)
  {
    switch (r.kind)
    {
      case reg_kind::Command:
        SK_GetCommandProcessor ()->RemoveCommand  (r.name.c_str ());
        break;

      case reg_kind::Variable:
        SK_GetCommandProcessor ()->RemoveVariable (r.name.c_str ());
        break;

      case reg_kind::CBufferOverride:
        // Special K's override list cannot shrink (concurrent_vector); a removed
        //   override is turned off and matches no shader any more
        if (r.cbuffer != nullptr)
        {
          r.cbuffer->Enable = false;
          r.cbuffer->parent = 0;
        }
        break;

      case reg_kind::ShaderMark:
        SK_D3D11_MarkShader (r.stage, r.crc32c, static_cast <SK_D3D11_ShaderMark> (r.type), false);
        break;

      default:
        break;
    }
  }

  // Runs fn (l), keeping a plug-in's fault away from Special K's own frame;
  //   false when it raised an exception.  (No C++ objects with destructors may
  //   live in a function that uses __try, so the guard is its own function.)
  template <typename Fn>
  bool guarded_call (Fn& fn, const listener_s& l) noexcept
  {
    __try {
      fn (l);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
      return false;
    }

    return true;
  }

  // Calls fn for every listener of a callback type
  template <typename Fn>
  void for_each_callback (SK_PlugIn_CallbackType type, Fn&& fn)
  {
    auto list =
      callbacks_of (type);

    if (! list || list->empty ())
      return;

    for (const auto& l : *list)
    {
      if (! guarded_call (fn, l))
        SK_LOGs0 (__SK_SUBSYSTEM__, L"A plug-in callback (type %u) raised an exception", type);
    }
  }

  //////////////////////////////////////////////////////////////////////////
  // Adapters registered once into Special K's built-in plug-in sets
  //////////////////////////////////////////////////////////////////////////

  HRESULT __stdcall first_frame_adapter (IUnknown* pSwapChain, UINT SyncInterval, UINT Flags)
  {
    for_each_callback (SK_PLUGIN_CB_FIRST_FRAME, [&](const listener_s& l) {
      reinterpret_cast <SK_PlugInCB_FirstFrame_pfn> (l.fn) (pSwapChain, SyncInterval, Flags);
    });

    return S_OK;
  }

  void __stdcall begin_frame_adapter (void)
  {
    for_each_callback (SK_PLUGIN_CB_BEGIN_FRAME, [](const listener_s& l) {
      reinterpret_cast <SK_PlugInCB_Frame_pfn> (l.fn) ();
    });
  }

  void __stdcall exit_game_adapter (void)
  {
    SK_CodeSearch_Save ();

    for_each_callback (SK_PLUGIN_CB_EXIT_GAME, [](const listener_s& l) {
      reinterpret_cast <SK_PlugInCB_Frame_pfn> (l.fn) ();
    });
  }

  bool control_panel_adapter (void)
  {
    bool changed = false;

    for_each_callback (SK_PLUGIN_CB_CONTROL_PANEL, [&](const listener_s& l) {
      ImGui::PushID (l.fn);
      changed |= reinterpret_cast <SK_PlugInCB_ControlPanel_pfn> (l.fn) ();
      ImGui::PopID  ();
    });

    return changed;
  }

  void install_adapters (void)
  {
    static std::once_flag once;

    std::call_once (once, []
    {
      plugin_mgr->first_frame_fns.emplace (first_frame_adapter);
      plugin_mgr->begin_frame_fns.emplace (begin_frame_adapter);
      plugin_mgr->exit_game_fns.emplace   (exit_game_adapter);
      plugin_mgr->config_fns.emplace      (control_panel_adapter);
    });
  }

  //////////////////////////////////////////////////////////////////////////
  // D3D11 event state
  //////////////////////////////////////////////////////////////////////////


  //////////////////////////////////////////////////////////////////////////
  // Console command adapter
  //////////////////////////////////////////////////////////////////////////

  void run_command (SK_CommandFn fn, const char* args, char* out, size_t cap) noexcept
  {
    __try {
      fn (args, out, cap);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
      strncpy_s (out, cap, "The plug-in's command raised an exception", _TRUNCATE);
    }
  }

  class plugin_command_s : public SK_ICommand
  {
  public:
    explicit plugin_command_s (SK_CommandFn fn) : fn_ (fn) { }

    SK_ICommandResult execute (const char* szArgs) override
    {
      char out [4096] = { };

      if (fn_ != nullptr)
        run_command (fn_, szArgs != nullptr ? szArgs : "", out, sizeof (out));

      out [sizeof (out) - 1] = '\0';

      return
        SK_ICommandResult ("", szArgs != nullptr ? szArgs : "", out, 1);
    }

  private:
    SK_CommandFn fn_;
  };

  //////////////////////////////////////////////////////////////////////////
  // API functions
  //////////////////////////////////////////////////////////////////////////

  void* SK_PLUGIN_CALL api_register_cb (HMODULE owner, SK_PlugIn_CallbackType type, void* fn)
  {
    if (fn == nullptr || static_cast <size_t> (type) >= num_cb_types)
      return nullptr;

    install_adapters ();

    registration_s r;
    r.kind  = reg_kind::Callback;
    r.owner = owner;
    r.type  = static_cast <uint32_t> (type);
    r.fn    = fn;

    return add_registration (std::move (r));
  }

  void SK_PLUGIN_CALL api_unregister_cb (void* cookie)
  {
    if (cookie == nullptr)
      return;

    const auto id =
      static_cast <uint64_t> (reinterpret_cast <uintptr_t> (cookie));

    registration_s removed;
    bool           found = false;

    {
      auto& reg = registry ();
      std::scoped_lock lock (reg.lock);

      for (auto it = reg.regs.begin (); it != reg.regs.end (); ++it)
      {
        if (it->id == id)
        {
          removed = std::move (*it);
          found   = true;

          reg.regs.erase (it);
          republish      (reg);
          break;
        }
      }
    }

    if (found)
      undo_registration (removed);
  }

  int SK_PLUGIN_CALL api_create_hook (HMODULE owner, const wchar_t* name, void* target, void* detour, void** orig)
  {
    return
      SK_PlugInHooks_Create (owner, name, target, detour, orig);
  }

  int SK_PLUGIN_CALL api_apply_queued_hooks (void)
  {
    return SK_ApplyQueuedHooks ();
  }

  void* SK_PLUGIN_CALL api_register_d3d11_cb (HMODULE owner, SK_D3D11_Event ev, SK_D3D11_Callback fn, void* user)
  {
    if (fn == nullptr || static_cast <size_t> (ev) >= num_d3d11_events)
      return nullptr;

    registration_s r;
    r.kind  = reg_kind::D3D11;
    r.owner = owner;
    r.type  = static_cast <uint32_t> (ev);
    r.fn    = reinterpret_cast <void *> (fn);
    r.user  = user;

    return add_registration (std::move (r));
  }

  void copy_cbuffer_override ( d3d11_shader_tracking_s::cbuffer_override_s& dst,
                               const SK_CBufferOverride&                     src )
  {
    dst.parent     = src.shader_crc32c;
    dst.BufferSize = src.buffer_size;
    dst.Slot       = src.slot;
    dst.StartAddr  = src.start_addr;
    dst.Size       = std::min (src.size, static_cast <uint32_t> (sizeof (dst.Values)));

    memcpy (dst.Values, src.values, sizeof (dst.Values));

    // Last, so a half-written override is never applied
    dst.Enable     = src.enable;
  }

  void* SK_PLUGIN_CALL api_d3d11_add_ps_cbuffer_override (HMODULE owner, const SK_CBufferOverride* pod)
  {
    if (pod == nullptr)
      return nullptr;

    d3d11_shader_tracking_s::cbuffer_override_s ovr = { };
    copy_cbuffer_override (ovr, *pod);

    auto it =
      __SK_D3D11_PixelShader_CBuffer_Overrides->push_back (ovr);

    registration_s r;
    r.kind    = reg_kind::CBufferOverride;
    r.owner   = owner;
    r.cbuffer = &(*it);

    return add_registration (std::move (r));
  }

  bool SK_PLUGIN_CALL api_d3d11_set_ps_cbuffer_override (void* cookie, const SK_CBufferOverride* pod)
  {
    if (cookie == nullptr || pod == nullptr)
      return false;

    const auto id =
      static_cast <uint64_t> (reinterpret_cast <uintptr_t> (cookie));

    auto& reg = registry ();
    std::scoped_lock lock (reg.lock);

    for (auto& r : reg.regs)
    {
      if (r.id == id && r.kind == reg_kind::CBufferOverride && r.cbuffer != nullptr)
      {
        copy_cbuffer_override (*r.cbuffer, *pod);
        return true;
      }
    }

    return false;
  }

  bool SK_PLUGIN_CALL api_hdr_16bit_swap (void)
  {
    return __SK_HDR_16BitSwap;
  }

  IUnknown* SK_PLUGIN_CALL api_render_device (void)
  {
    IUnknown* pDev =
      SK_GetCurrentRenderBackend ().device.p;

    if (pDev != nullptr)
        pDev->AddRef ();

    return pDev;
  }

  int SK_PLUGIN_CALL api_render_api (void)
  {
    return static_cast <int> (SK_GetCurrentRenderBackend ().api);
  }

  double SK_PLUGIN_CALL api_frame_delta (void)
  {
    return
      static_cast <double> (SK_GetCurrentRenderBackend ().frame_delta.getDeltaTime ()) /
      static_cast <double> (SK_PerfFreq);
  }

  HWND SK_PLUGIN_CALL api_game_window (bool child)
  {
    return child ? game_window.child != nullptr ? game_window.child
                                                : game_window.hWnd
                 : game_window.hWnd;
  }

  template <typename T>
  bool cfg_read (const T& src, void* value, size_t cb)
  {
    if (value == nullptr || cb != sizeof (T))
      return false;

    memcpy (value, &src, sizeof (T));
    return true;
  }

  template <typename T>
  bool cfg_write (T& dst, const void* value, size_t cb)
  {
    if (value == nullptr || cb != sizeof (T))
      return false;

    memcpy (&dst, value, sizeof (T));
    return true;
  }

  // The display the game's window is on, as Special K's display list has it
  const SK_RenderBackend::output_s* active_display (void)
  {
    const SK_RenderBackend& rb =
      SK_GetCurrentRenderBackend ();

    if (rb.active_display < 0 || rb.active_display >= SK_RenderBackend::_MAX_DISPLAYS)
      return nullptr;

    return &rb.displays [rb.active_display];
  }

  bool SK_PLUGIN_CALL api_get_cfg (SK_CfgKey key, void* value, size_t cb)
  {
    switch (key)
    {
      case SK_CFG_FRAMERATE_TARGET_FPS:       return cfg_read (config.render.framerate.target_fps,       value, cb);
      case SK_CFG_FRAMERATE_PRESENT_INTERVAL: return cfg_read (config.render.framerate.present_interval, value, cb);
      case SK_CFG_FRAMERATE_SLEEPLESS_WINDOW: return cfg_read (config.render.framerate.sleepless_window, value, cb);
      case SK_CFG_FRAMERATE_SLEEPLESS_RENDER: return cfg_read (config.render.framerate.sleepless_render, value, cb);
      case SK_CFG_SYSTEM_LOG_LEVEL:           return cfg_read (config.system.log_level,                  value, cb);
      case SK_CFG_IMGUI_SHOW_EULA:            return cfg_read (config.imgui.show_eula,                   value, cb);
      case SK_CFG_OSD_SHOW:                   return cfg_read (config.osd.show,                          value, cb);
      case SK_CFG_DISPLAY_MAX_LUMINANCE:      return cfg_read (SK_GetCurrentRenderBackend ().display_gamut.maxLocalY,
                                                                                                         value, cb);
      case SK_CFG_FRAMERATE_LIMIT_NOW:        return cfg_read (__target_fps,                             value, cb);
      case SK_CFG_DXGI_HIDE_HDR_SUPPORT:      return cfg_read (config.render.dxgi.hide_hdr_support,      value, cb);
      case SK_CFG_NVAPI_DISABLE_HDR:          return cfg_read (config.apis.NvAPI.disable_hdr,            value, cb);
      case SK_CFG_DISPLAY_HDR_SUPPORTED:
      case SK_CFG_DISPLAY_HDR_ENABLED:
      {
        const auto* display = active_display ();

        if (display == nullptr)
          return false;

        return cfg_read (key == SK_CFG_DISPLAY_HDR_SUPPORTED ? display->hdr.supported
                                                             : display->hdr.enabled, value, cb);
      }
      default:
        return false;
    }
  }

  bool SK_PLUGIN_CALL api_set_cfg (SK_CfgKey key, const void* value, size_t cb)
  {
    switch (key)
    {
      case SK_CFG_FRAMERATE_TARGET_FPS:       return cfg_write (config.render.framerate.target_fps,       value, cb);
      case SK_CFG_FRAMERATE_PRESENT_INTERVAL: return cfg_write (config.render.framerate.present_interval, value, cb);
      case SK_CFG_FRAMERATE_SLEEPLESS_WINDOW: return cfg_write (config.render.framerate.sleepless_window, value, cb);
      case SK_CFG_FRAMERATE_SLEEPLESS_RENDER: return cfg_write (config.render.framerate.sleepless_render, value, cb);
      case SK_CFG_SYSTEM_LOG_LEVEL:           return cfg_write (config.system.log_level,                  value, cb);
      case SK_CFG_IMGUI_SHOW_EULA:            return cfg_write (config.imgui.show_eula,                   value, cb);
      case SK_CFG_OSD_SHOW:                   return cfg_write (config.osd.show,                          value, cb);
      case SK_CFG_FRAMERATE_LIMIT_NOW:        return cfg_write (__target_fps,                             value, cb);

      // Read by the game when it asks about HDR, which it may do only at startup: saved, so
      //   the next start has it too
      case SK_CFG_DXGI_HIDE_HDR_SUPPORT:
      case SK_CFG_NVAPI_DISABLE_HDR:
      {
        bool& dst = (key == SK_CFG_DXGI_HIDE_HDR_SUPPORT) ? config.render.dxgi.hide_hdr_support
                                                          : config.apis.NvAPI.disable_hdr;

        if (! cfg_write (dst, value, cb))
          return false;

        config.utility.save_async ();
        return true;
      }

      default: // SK_CFG_DISPLAY_MAX_LUMINANCE and SK_CFG_DISPLAY_HDR_* are read-only
        return false;
    }
  }

  void* SK_PLUGIN_CALL api_add_command (HMODULE owner, const char* name, SK_CommandFn fn)
  {
    if (name == nullptr || *name == '\0' || fn == nullptr)
      return nullptr;

    if (SK_GetCommandProcessor ()->AddCommand (name, new plugin_command_s (fn)) == nullptr)
      return nullptr;

    registration_s r;
    r.kind  = reg_kind::Command;
    r.owner = owner;
    r.name  = name;

    return add_registration (std::move (r));
  }

  void* SK_PLUGIN_CALL api_add_variable (HMODULE owner, const char* name, SK_VarType type, void* storage)
  {
    if (name == nullptr || *name == '\0' || storage == nullptr)
      return nullptr;

    SK_IVariable::VariableType var_type;

    switch (type)
    {
      case SK_VAR_BOOL:   var_type = SK_IVariable::Boolean; break;
      case SK_VAR_INT:    var_type = SK_IVariable::Int;     break;
      case SK_VAR_FLOAT:  var_type = SK_IVariable::Float;   break;
      case SK_VAR_DOUBLE: var_type = SK_IVariable::Double;  break;
      default:
        return nullptr;
    }

    if (SK_GetCommandProcessor ()->AddVariable (name, SK_CreateVar (var_type, storage)) == nullptr)
      return nullptr;

    registration_s r;
    r.kind  = reg_kind::Variable;
    r.owner = owner;
    r.name  = name;

    return add_registration (std::move (r));
  }

  void SK_PLUGIN_CALL api_log (int level, const wchar_t* tag, const wchar_t* fmt, va_list args)
  {
    if (fmt == nullptr)
      return;

    wchar_t msg [2048] = { };

    _vsnwprintf_s (msg, _TRUNCATE, fmt, args);

    const wchar_t* lvl =
      level == SK_LOG_WARNING ? L"Warning" :
      level == SK_LOG_ERROR   ? L"Error"   :
      level == SK_LOG_DEBUG   ? L"Debug"   : L"Info";

    if (level == SK_LOG_DEBUG && config.system.log_level < 1)
      return;

    dll_log->Log ( L"[%15.15s] [%s] %s", tag != nullptr ? tag : L"PlugIn", lvl, msg );
  }

  bool SK_PLUGIN_CALL api_keybind_dialog (SK_KeybindPOD* kb)
  {
    if (kb == nullptr)
      return false;

    SK_Keybind bind;

    bind.bind_name = kb->bind_name;
    bind.ctrl      = kb->ctrl;
    bind.shift     = kb->shift;
    bind.alt       = kb->alt;
    bind.vKey      = kb->vKey;
    bind.update ();

    const USHORT vKey  = bind.vKey;
    const BOOL   ctrl  = bind.ctrl,
                 shift = bind.shift,
                 alt   = bind.alt;

    SK_ImGui_KeybindDialog (&bind);

    kb->ctrl  = bind.ctrl;
    kb->shift = bind.shift;
    kb->alt   = bind.alt;
    kb->vKey  = bind.vKey;

    wcsncpy_s (kb->human_readable, bind.human_readable.c_str (), _TRUNCATE);

    return vKey != bind.vKey || ctrl  != bind.ctrl ||
          shift != bind.shift || alt  != bind.alt;
  }

  bool SK_PLUGIN_CALL api_xinput_poll (int slot, XINPUT_STATE* pState)
  {
    return SK_XInput_PollController (slot, pState);
  }

  SHORT SK_PLUGIN_CALL api_get_async_key_state (int vk)
  {
    return SK_GetAsyncKeyState (vk);
  }

  bool SK_PLUGIN_CALL api_take_screenshot (int stage, bool allow_sound)
  {
    return
      SK::SteamAPI::TakeScreenshot (static_cast <SK_ScreenshotStage> (stage), allow_sound);
  }

  void SK_PLUGIN_CALL api_set_plugin_name (const wchar_t* name)
  {
    if (name != nullptr)
      SKX_SetPluginName (name);
  }

  // -- Folders, console, OSD, frames, window and input state, keybinds, HDR UI

  bool SK_PLUGIN_CALL api_get_path (SK_PathId id, wchar_t* out, size_t cch)
  {
    if (out == nullptr || cch == 0)
      return false;

    const wchar_t* path = nullptr;
    std::wstring   folder;

    switch (id)
    {
      case SK_PATH_PLUGIN:
      {
        // The calling plug-in: the module its return address is in
        if (SK_PlugInManager_GetFolder (SK_GetModuleFromAddr (_ReturnAddress ()), folder))
          path = folder.c_str ();
      } break;
      case SK_PATH_CONFIG:    path = SK_GetConfigPath   ();          break;
      case SK_PATH_HOST:      path = SK_GetHostPath     ();          break;
      case SK_PATH_DOCUMENTS: path = SK_GetDocumentsDir ().c_str (); break;
      case SK_PATH_SCREENSHOTS:
      {
        auto& rb = SK_GetCurrentRenderBackend ();
        path = rb.screenshot_mgr->getBasePath ();
      } break;
      default: break;
    }

    if (path == nullptr)
      return false;

    return wcsncpy_s (out, cch, path, _TRUNCATE) == 0;
  }

  bool SK_PLUGIN_CALL api_console_exec (const char* cmd_line, char* out, size_t cap)
  {
    if (cmd_line == nullptr)
      return false;

    const SK_ICommandResult result =
      SK_GetCommandProcessor ()->ProcessCommandLine (cmd_line);

    if (out != nullptr && cap != 0)
      strncpy_s (out, cap, result.getResult () != nullptr ? result.getResult () : "", _TRUNCATE);

    return result.getStatus () != 0;
  }

  void SK_PLUGIN_CALL api_osd_text (const char* app_name, const char* text)
  {
    if (app_name != nullptr)
      SK_DrawExternalOSD (app_name, text != nullptr ? text : "");
  }

  void SK_PLUGIN_CALL api_limiter_suspend (bool suspend)
  {
    auto pLimiter =
      SK::Framerate::GetLimiter (SK_GetCurrentRenderBackend ().swapchain.p);

    if (pLimiter == nullptr)
      return;

    if (suspend) pLimiter->suspend ();
    else         pLimiter->resume  ();
  }

  uint64_t SK_PLUGIN_CALL api_frames_drawn       (void) { return SK_GetFramesDrawn      ();      }
  bool     SK_PLUGIN_CALL api_game_window_active (void) { return SK_IsGameWindowActive  ();      }
  HMONITOR SK_PLUGIN_CALL api_render_monitor     (void) { return SK_GetCurrentRenderBackend ().monitor; }
  uint64_t SK_PLUGIN_CALL api_keybind_editor_frame (void) { return SK_ImGui_GetLastKeybindEditorFrame (); }

  uint32_t SK_PLUGIN_CALL api_imgui_wants_input (void)
  {
    uint32_t wants = 0;

    if (SK_ImGui_WantMouseCapture    ()) wants |= SK_IMGUI_WANTS_MOUSE;
    if (SK_ImGui_WantKeyboardCapture ()) wants |= SK_IMGUI_WANTS_KEYBOARD;
    if (SK_ImGui_Visible)                wants |= SK_IMGUI_CONTROL_PANEL_OPEN;
    if (SK_ImGui_WantGamepadCapture  ()) wants |= SK_IMGUI_WANTS_GAMEPAD;

    return wants;
  }

  bool SK_PLUGIN_CALL api_cursor_pos (POINT* pt, bool local)
  {
    if (pt == nullptr || ! SK_GetCursorPos (pt))
      return false;

    if (local)
      SK_ImGui_Cursor.ScreenToLocal (pt);

    return true;
  }

  void keybind_from_pod (SK_Keybind& bind, const SK_KeybindPOD* kb)
  {
    bind.bind_name      = kb->bind_name;
    bind.ctrl           = kb->ctrl;
    bind.shift          = kb->shift;
    bind.alt            = kb->alt;
    bind.vKey           = kb->vKey;
    bind.human_readable = kb->human_readable;
  }

  void keybind_to_pod (const SK_Keybind& bind, SK_KeybindPOD* kb)
  {
    kb->ctrl  = bind.ctrl;
    kb->shift = bind.shift;
    kb->alt   = bind.alt;
    kb->vKey  = bind.vKey;

    wcsncpy_s (kb->human_readable, bind.human_readable.c_str (), _TRUNCATE);
  }

  void SK_PLUGIN_CALL api_keybind_parse (SK_KeybindPOD* kb)
  {
    if (kb == nullptr)
      return;

    SK_Keybind bind;
    keybind_from_pod (bind, kb);
    bind.parse       ();
    keybind_to_pod   (bind, kb);
  }

  void SK_PLUGIN_CALL api_keybind_update (SK_KeybindPOD* kb)
  {
    if (kb == nullptr)
      return;

    SK_Keybind bind;
    keybind_from_pod (bind, kb);
    bind.update      ();
    keybind_to_pod   (bind, kb);
  }

  void* SK_PLUGIN_CALL api_imgui_hdr_nits_callback (void)
  {
    return reinterpret_cast <void *> (&SK_ImGui_HDRNitsCallback);
  }

  //////////////////////////////////////////////////////////////////////////
  // Controllers
  //////////////////////////////////////////////////////////////////////////

  // Structs grow at the end: a plug-in gets as much as it knows of
  template <typename T>
  void copy_sized (void* out, const T& in, uint32_t cb)
  {
    memset (out, 0,   cb);
    memcpy (out, &in, std::min (static_cast <size_t> (cb), sizeof (T)));
  }

  // False when there is no controller: SONY's adaptor is a device even without one
  bool controller_info (const SK_HID_PlayStationDevice& dev, uint32_t id, SK_ControllerInfo& info)
  {
    info = { };

    if (! dev.bConnected)
      return false;

    const bool adaptor =
      (dev.pid == SK_HID_PID_DUALSHOCK4_DONGLE);

    // Since it was connected; its headphone jack is not known before
    const bool reported =
      (dev.latency.last_poll != 0);

    if (adaptor && (dev.bAdaptorEmpty || (! reported)))
      return false;

    info.id          = id;
    info.family      = SK_CONTROLLER_PLAYSTATION;
    info.model       = dev.bDualSenseEdge ? SK_CONTROLLER_DUALSENSE_EDGE :
                       dev.bDualSense     ? SK_CONTROLLER_DUALSENSE      :
                       dev.bDualShock4    ? SK_CONTROLLER_DUALSHOCK4     :
                                            SK_CONTROLLER_DUALSHOCK3;
    info.connection  = adaptor            ? SK_CONTROLLER_ADAPTOR        :
                       dev.bBluetooth     ? SK_CONTROLLER_BLUETOOTH      :
                                            SK_CONTROLLER_USB;
    info.vid         = dev.vid;
    info.pid         = dev.pid;
    info.xinput_slot = -1;
    info.last_active = ReadULong64Acquire (&dev.xinput.last_active);
    info.headphones  = dev.bHeadphonesPlugged ? 1 : 0;
    info.audio       = reported && (! dev.bBluetooth) && dev.getAudioEndpoint ().p != nullptr ? 1 : 0;

    return true;
  }

  uint32_t controller_family (uint16_t vid, uint16_t pid)
  {
    return vid == SK_HID_VID_SONY || SK_HID_IsDeviceDualSenseCompatible (vid, pid)
                                       ? SK_CONTROLLER_PLAYSTATION :
           vid == SK_HID_VID_MICROSOFT ? SK_CONTROLLER_XBOX        :
           vid == SK_HID_VID_NINTENDO  ? SK_CONTROLLER_NINTENDO    :
                                         SK_CONTROLLER_OTHER;
  }

  void controller_info (const SK_XInput_Controller& dev, uint32_t slot, SK_ControllerInfo& info)
  {
    // PlayStation controllers have their place in Special K's list as their id
    static constexpr uint32_t _XInputIds = 0x1000,
                              _SteamIds  = 0x2000;

    info = { };

    info.id          = slot + (dev.steam_input ? _SteamIds : _XInputIds);
    info.connection  = dev.battery_type == BATTERY_TYPE_DISCONNECTED ? 0                 :
                       dev.battery_type == BATTERY_TYPE_WIRED        ? SK_CONTROLLER_USB :
                                                                       SK_CONTROLLER_WIRELESS;
    info.vid         = dev.vid;
    info.pid         = dev.pid;
    info.last_active = dev.last_active;
    info.family      = dev.steam_input ? controller_family (dev.vid, dev.pid)
                                       : SK_CONTROLLER_XBOX;
    info.xinput_slot = static_cast <int32_t> (slot);
    info.steam_input = dev.steam_input ? 1 : 0;
  }

  struct controllers_s {
    SK_ControllerInfo info [16];
    uint32_t          count = 0;

    // The next one to fill in; the last one again if there is no more room
    SK_ControllerInfo& next (void) { return info [std::min (count, static_cast <uint32_t> (std::size (info)) - 1)]; }
    void               add  (void) { count = std::min (count + 1,  static_cast <uint32_t> (std::size (info)));      }
  };

  // All of them, each once
  void list_controllers (controllers_s& list)
  {
    if (SK_HID_IsPlayStationSetupFinished ())
    {
      uint32_t id = 0;

      for (const auto& dev : SK_HID_PlayStationControllers)
      {
        if (controller_info (dev, id++, list.next ()))
          list.add ();
      }
    }

    const auto xinput =
      SK_XInput_GetControllers ();

    for (uint32_t i = 0; i < XUSER_MAX_COUNT; ++i)
    {
      if (xinput.real [i].connected)
      {
        controller_info (xinput.real [i], i, list.next ());
        list.add        ();
      }
    }

    // What Steam Input makes is only listed if the real one is not there yet: first by its numbers, then
    //   any of its kind that is left, as XInput and Steam can have different ones for the same controller
    bool       taken [std::size (list.info)] = { };
    const auto _Listed = [&, real = list.count](auto&& same) -> bool
    {
      for (uint32_t i = 0; i < real; ++i)
      {
        if ((! taken [i]) && same (list.info [i]))
          return (taken [i] = true);
      }

      return false;
    };

    SK_ControllerInfo steam [XUSER_MAX_COUNT];
    uint32_t          left = 0;

    for (uint32_t i = 0; i < XUSER_MAX_COUNT; ++i)
    {
      if (! xinput.steam [i].connected)
        continue;

      auto& info = steam [left];

      controller_info (xinput.steam [i], i, info);

      if (info.vid == 0 || ! _Listed ([&](const auto& it) { return it.vid == info.vid && it.pid == info.pid; }))
        ++left;
    }

    for (uint32_t i = 0; i < left; ++i)
    {
      const auto& info   = steam [i];
      const auto  family =
        (info.family == SK_CONTROLLER_OTHER) ? static_cast <uint32_t> (SK_CONTROLLER_XBOX) : info.family;

      if (! _Listed ([&](const auto& it) { return it.family == family || info.vid == 0; }))
      {
        list.next () = info;
        list.add  ();
      }
    }

    // The one used last.  What is in one of XInput's slots can be another program's emulation of a
    //   PlayStation controller, which reacts a moment after it: that one has to be left alone first
    const uint64_t lead = 100 * SK_PerfTicksPerMs;
    uint32_t       best = 0;

    const auto _When = [&](const SK_ControllerInfo& it) { return it.last_active + (it.xinput_slot < 0 ? lead : 0); };

    for (uint32_t i = 1; i < list.count; ++i)
    {
      if (_When (list.info [i]) > _When (list.info [best]))
        best = i;
    }

    if (list.count > 0)
      list.info [best].active = 1;
  }

  uint32_t SK_PLUGIN_CALL api_get_controllers (SK_ControllerInfo* out, uint32_t count, uint32_t cb)
  {
    controllers_s     list;
    list_controllers (list);

    for (uint32_t i = 0; out != nullptr && i < std::min (list.count, count); ++i)
      copy_sized (reinterpret_cast <uint8_t *> (out) + static_cast <size_t> (i) * cb, list.info [i], cb);

    return list.count;
  }

  bool SK_PLUGIN_CALL api_controller_speaker (uint32_t id, bool enable)
  {
    if ((! SK_HID_IsPlayStationSetupFinished ()) || id >= SK_HID_PlayStationControllers.size ())
      return false;

    return
      SK_HID_PlayStationControllers [id].setSpeaker (enable);
  }

  bool SK_PLUGIN_CALL api_controller_speaker_volume (uint32_t id, uint32_t percent)
  {
    if ((! SK_HID_IsPlayStationSetupFinished ()) || id >= SK_HID_PlayStationControllers.size ())
      return false;

    return
      SK_HID_PlayStationControllers [id].setSpeakerVolume (percent);
  }

  IMMDevice* SK_PLUGIN_CALL api_controller_audio_endpoint (uint32_t id)
  {
    if ((! SK_HID_IsPlayStationSetupFinished ()) || id >= SK_HID_PlayStationControllers.size ())
      return nullptr;

    const auto& dev =
      SK_HID_PlayStationControllers [id];

    return
      dev.bConnected && (! dev.bBluetooth) ? dev.getAudioEndpoint ().Detach () : nullptr;
  }

  // Called each frame: everything a controller's state can change in is written by
  //   its own threads, and comparing it is cheaper than having all of them tell
  bool controllers_changed (void)
  {
    static uint32_t last_state = 0;

    controllers_s     list;
    list_controllers (list);

    uint32_t state = 0;

    for (uint32_t i = 0; i < list.count; ++i)
    {
      list.info [i].last_active = 0;

      state =
        crc32c (state, &list.info [i], sizeof (SK_ControllerInfo));
    }

    return
      std::exchange (last_state, state) != state;
  }

  //////////////////////////////////////////////////////////////////////////
  // Shaders
  //////////////////////////////////////////////////////////////////////////

  uint32_t SK_PLUGIN_CALL api_d3d11_shader_crc32c (ID3D11DeviceChild* shader)
  {
    uint32_t checksum = 0;
    UINT     size     = sizeof (checksum);

    if ( shader == nullptr ||
         FAILED (shader->GetPrivateData (SKID_D3D11KnownShaderCrc32c, &size, &checksum)) ||
         size   != sizeof (checksum) )
      return 0;

    return checksum;
  }

  uint32_t SK_PLUGIN_CALL api_d3d11_shader_bytecode (ID3D11DeviceChild* shader, void* out, uint32_t cb)
  {
    const uint32_t checksum =
      api_d3d11_shader_crc32c (shader);

    if (checksum == 0)
      return 0;

    auto& shaders =
      SK_D3D11_Shaders;

    using registry_t = SK_D3D11_KnownShaders::ShaderRegistry <IUnknown>;

    const std::pair <SK_Thread_HybridSpinlock*, registry_t*> repositories [] = {
      { cs_shader_vs.get (), reinterpret_cast <registry_t *> (&shaders->vertex)   },
      { cs_shader_ps.get (), reinterpret_cast <registry_t *> (&shaders->pixel)    },
      { cs_shader_gs.get (), reinterpret_cast <registry_t *> (&shaders->geometry) },
      { cs_shader_hs.get (), reinterpret_cast <registry_t *> (&shaders->hull)     },
      { cs_shader_ds.get (), reinterpret_cast <registry_t *> (&shaders->domain)   },
      { cs_shader_cs.get (), reinterpret_cast <registry_t *> (&shaders->compute)  }
    };

    for (const auto& [lock, repository] : repositories)
    {
      if (lock == nullptr)
        continue;

      std::scoped_lock <SK_Thread_HybridSpinlock> hold (*lock);

      // By the shader itself: its private data has a pointer to the same record, but
      //   that is not cleared when a device and its records are gone
      for (const auto& [device, known] : repository->rev)
      {
        const auto it =
          known.find (shader);

        if (it == known.cend () || it->second == nullptr || it->second->crc32c != checksum)
          continue;

        const auto& bytecode =
          it->second->bytecode;

        if (out != nullptr && (! bytecode.empty ()) && bytecode.size () <= cb)
          memcpy (out, bytecode.data (), bytecode.size ());

        return
          static_cast <uint32_t> (bytecode.size ());
      }
    }

    return 0;
  }

  //////////////////////////////////////////////////////////////////////////
  // Displays
  //////////////////////////////////////////////////////////////////////////

  bool display_info (const SK_RenderBackend& rb, int idx, SK_DisplayInfo& info)
  {
    info = { };

    const auto& display =
      rb.displays [idx];

    if ((! display.attached) || IsRectEmpty (&display.rect))
      return false;

    info.monitor        = display.monitor;
    info.rect           = display.rect;
    info.primary        = display.primary          ? 1 : 0;
    info.active         = idx == rb.active_display ? 1 : 0;
    info.hdr_supported  = display.hdr.supported    ? 1 : 0;
    info.hdr_enabled    = display.hdr.enabled      ? 1 : 0;
    info.bits_per_color = static_cast <uint32_t> (display.bpc);
    info.native_width   = display.native.width;
    info.native_height  = display.native.height;
    info.max_luminance  = display.gamut.maxY;
    info.sdr_white      = display.hdr.white_level;

    if (const auto& hz = display.signal.timing.vsync_freq; hz.Denominator != 0)
      info.refresh_rate = static_cast <float> ( static_cast <double> (hz.Numerator) /
                                                static_cast <double> (hz.Denominator) );

    wcsncpy_s (info.device, display.gdi_name, _TRUNCATE);
    wcsncpy_s (info.name,   display.name,     _TRUNCATE);

    return true;
  }

  uint32_t SK_PLUGIN_CALL api_get_displays (SK_DisplayInfo* out, uint32_t count, uint32_t cb)
  {
    const SK_RenderBackend& rb =
      SK_GetCurrentRenderBackend ();

    uint32_t found = 0;

    for (int i = 0; i < SK_RenderBackend::_MAX_DISPLAYS; ++i)
    {
      SK_DisplayInfo info;

      if (! display_info (rb, i, info))
        continue;

      if (out != nullptr && found < count)
        copy_sized (reinterpret_cast <uint8_t *> (out) + static_cast <size_t> (found) * cb, info, cb);

      ++found;
    }

    return found;
  }

  // When Windows last told the game's window of a change
  std::atomic <DWORD> display_message = 0;

  // Called each frame, while a plug-in wants to know
  bool displays_changed (void)
  {
    // Windows sends several messages while the desktop settles, and the answers it gives right
    //   after them can still be the old ones: Special K asks again at these times (ms) after the
    //     last.  Not more often, it can take a few frames' time
    static constexpr DWORD ask_after [] = { 500, 2500 };

    static DWORD    message = 0;
    static size_t   asked   = std::size (ask_after);
    static bool     settled = false;
    static uint32_t last_state;
    static bool     known   = false;

    SK_RenderBackend& rb =
      SK_GetCurrentRenderBackend ();

    // (What was asked for in the last frame is there now)
    const bool tell =
      std::exchange (settled, false);

    const DWORD newest =
      display_message.load ();

    if (std::exchange (message, newest) != newest)
      asked = 0;

    if (asked < std::size (ask_after) && SK_timeGetTime () - message >= ask_after [asked])
    {
      rb.queueUpdateOutputs ();

      settled = (asked++ == 0);
    }

    uint32_t state = 0;

    for (int i = 0; i < SK_RenderBackend::_MAX_DISPLAYS; ++i)
    {
      if (SK_DisplayInfo info; display_info (rb, i, info))
        state = crc32c (state, &info, sizeof (info));
    }

    const bool changed =
      std::exchange (last_state, state) != state;

    return
      ( changed && std::exchange (known, true) ) || tell;
  }

  //////////////////////////////////////////////////////////////////////////
  // Key bindings and the cursor
  //////////////////////////////////////////////////////////////////////////

  bool SK_PLUGIN_CALL api_keybind_prompt (SK_KeybindPOD* kb, uint32_t flags)
  {
    if (kb == nullptr || kb->bind_name == nullptr)
      return false;

    SK_Keybind       bind;
    keybind_from_pod (bind, kb);

    if (! SK_ImGui_KeybindPrompt (&bind, (flags & SK_KEYBIND_MODIFIERS) != 0,
                                         (flags & SK_KEYBIND_MOUSE)     != 0))
      return false;

    keybind_to_pod (bind, kb);

    return true;
  }

  void SK_PLUGIN_CALL api_confine_cursor (HMODULE owner, bool confine)
  {
    auto& reg = registry ();

    // Called each frame by some
    if ((! confine) && (! reg.cursor_confined.load ()))
      return;

    std::scoped_lock lock (reg.lock);

    auto& owners = reg.cursor_owners;

    const auto it =
      std::find (owners.begin (), owners.end (), owner);

    if      (  confine  && it == owners.end ()) owners.push_back (owner);
    else if ((! confine) && it != owners.end ()) owners.erase     (it);

    reg.cursor_confined.store (! owners.empty ());
  }

  //////////////////////////////////////////////////////////////////////////
  // Notifications
  //////////////////////////////////////////////////////////////////////////

  // The plug-ins' names, from their init on: to ask the manager for one takes its lock, and that is held
  //   while a plug-in shuts down, maybe waiting for a thread of its own that is in notify
  struct owner_names_s {
    std::mutex                      lock;
    std::map <HMODULE, std::string> names;
  };

  owner_names_s& owner_names (void)
  {
    static owner_names_s* names = new owner_names_s (); // never freed, like the registry
    return *names;
  }

  std::string module_name (HMODULE hModule)
  {
    const std::wstring name = SK_GetModuleName (hModule);

    return
      SK_WideCharToUTF8 (name.substr (0, name.find_last_of (L'.')));
  }

  void remember_name (HMODULE hModule)
  {
    std::wstring name;

    const bool managed =
      SK_PlugInManager_GetName (hModule, name);

    auto& known = owner_names ();

    std::scoped_lock lock (known.lock);

    known.names [hModule] =
      managed ? SK_WideCharToUTF8 (name) : module_name (hModule);
  }

  std::string plugin_name (HMODULE owner)
  {
    auto& known = owner_names ();

    std::scoped_lock lock (known.lock);

    const auto it =
      known.names.find (owner);

    return
      it != known.names.cend () ? it->second : module_name (owner);
  }

  // The plug-in's name goes before its own, so two plug-ins' never clash
  std::string notification_id (HMODULE owner, const char* id)
  {
    return
      "PlugIn." + plugin_name (owner) + "." + id;
  }

  bool SK_PLUGIN_CALL api_notify (HMODULE owner, const SK_Notification* n)
  {
    if (n == nullptr || n->size < sizeof (SK_Notification) || (n->title == nullptr && n->text == nullptr))
      return false;

    const auto type =
      n->type == SK_NOTIFY_SUCCESS ? SK_ImGui_Toast::Success :
      n->type == SK_NOTIFY_WARNING ? SK_ImGui_Toast::Warning :
      n->type == SK_NOTIFY_ERROR   ? SK_ImGui_Toast::Error   : SK_ImGui_Toast::Info;

    const bool has_id =
      n->id != nullptr && *n->id != '\0';

    const std::string id =
      has_id ? notification_id (owner, n->id) : std::string ();

    DWORD flags =
      SK_ImGui_Toast::UseDuration | SK_ImGui_Toast::ShowCaption | SK_ImGui_Toast::ShowTitle;

    if (has_id && (n->flags & SK_NOTIFY_ONCE)   != 0) flags |= SK_ImGui_Toast::ShowOnce;
    if (has_id && (n->flags & SK_NOTIFY_NEWEST) != 0) flags |= SK_ImGui_Toast::ShowNewest;

    // (One that stays has no duration for the user to set)
    const bool stay =
      has_id && (n->flags & SK_NOTIFY_STAY) != 0;

    if (stay)
      flags |= SK_ImGui_Toast::DoNotSaveINI;

    return
      SK_ImGui_CreateNotification ( has_id ? id.c_str () : nullptr, type, n->text, n->title,
                                      stay ? INFINITE : n->duration_ms, flags );
  }

  uint32_t SK_PLUGIN_CALL api_dismiss_notification (HMODULE owner, const char* id)
  {
    if (id == nullptr || *id == '\0')
      return 0;

    return static_cast <uint32_t> (
      SK_ImGui_DismissNotification (notification_id (owner, id).c_str ())
    );
  }

  //////////////////////////////////////////////////////////////////////////
  // Code search and patches
  //////////////////////////////////////////////////////////////////////////

  // An init runs under the loader lock on this thread: no other thread may be waited for
  thread_local bool under_loader_lock = false;

  uint32_t SK_PLUGIN_CALL api_find_code (const SK_CodeSearch* search, void** out, uint32_t count)
  {
    return
      SK_CodeSearch_Find (search, out, count, ! under_loader_lock);
  }

  // What was in a place before a plug-in changed it, in the order the changes were made.  Those of
  //   different plug-ins can overlap: each has what it found there
  struct kept_code_s {
    HMODULE               owner = nullptr;
    uint8_t*              addr  = nullptr;
    std::vector <uint8_t> bytes;

    uint8_t* end    (void)             const { return addr + bytes.size ();   }
    bool     covers (const uint8_t* p) const { return p >= addr && p < end (); }
  };

  struct code_journal_s {
    std::mutex                lock;
    std::vector <kept_code_s> kept;
  };

  code_journal_s& code_journal (void)
  {
    static code_journal_s* journal = new code_journal_s (); // never freed, like the registry
    return *journal;
  }

  bool copy_bytes (void* to, const void* from, size_t length) noexcept
  {
    __try {
      memcpy (to, from, length);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
      return false;
    }

    return true;
  }

  // In one atomic store if it fits in 8 aligned bytes, or 16 on x64, so no thread runs half of it
  bool store_bytes (uint8_t* addr, const uint8_t* bytes, size_t length) noexcept
  {
    const auto at = reinterpret_cast <uintptr_t> (addr);

    __try
    {
      if ((at & 7) + length <= 8)
      {
        auto* whole = reinterpret_cast <volatile LONG64 *> (at & ~uintptr_t { 7 });

        for (;;)
        {
          LONG64 was = *whole,
                 now =  was;

          memcpy (reinterpret_cast <uint8_t *> (&now) + (at & 7), bytes, length);

          if (InterlockedCompareExchange64 (whole, now, was) == was)
            return true;
        }
      }

#ifdef _M_AMD64
      if ((at & 15) + length <= 16)
      {
        auto* whole = reinterpret_cast <volatile LONG64 *> (at & ~uintptr_t { 15 });

        for (;;)
        {
          LONG64 was [2] = { whole [0], whole [1] },
                 now [2] = { was   [0], was   [1] };

          memcpy (reinterpret_cast <uint8_t *> (now) + (at & 15), bytes, length);

          if (_InterlockedCompareExchange128 (whole, now [1], now [0], was) != 0)
            return true;
        }
      }
#endif

      memcpy (addr, bytes, length);
    }

    __except (EXCEPTION_EXECUTE_HANDLER) {
      return false;
    }

    return true;
  }

  bool write_code (uint8_t* addr, const uint8_t* bytes, size_t length)
  {
    DWORD dwProtect = 0;

    if (! VirtualProtect (addr, length, PAGE_EXECUTE_READWRITE, &dwProtect))
      return false;

    const bool written =
      store_bytes (addr, bytes, length);

    VirtualProtect        (addr, length, dwProtect, &dwProtect);
    FlushInstructionCache (GetCurrentProcess (), addr, length);

    return written;
  }

  // Keeps the bytes of the range, except those that this owner was the last to change; call with
  //   the lock held
  bool keep_bytes (code_journal_s& journal, HMODULE owner, uint8_t* addr, size_t length)
  {
    std::vector <uint8_t> now (length);

    if (! copy_bytes (now.data (), addr, length))
      return false;

    bool more = false; // the last one kept goes on

    for (size_t i = 0; i < length; ++i)
    {
      const auto last =
        std::find_if ( journal.kept.crbegin (), journal.kept.crend (),
          [&](const kept_code_s& k) { return k.covers (addr + i); } );

      const bool known =
        last != journal.kept.crend () && last->owner == owner;

      if (! known)
      {
        if (! more)
          journal.kept.push_back ({ owner, addr + i, { } });

        journal.kept.back ().bytes.push_back (now [i]);
      }

      more = ! known;
    }

    return true;
  }

  // Puts back what owner changed in [from, to); call with the lock held
  uint32_t restore_bytes (code_journal_s& journal, HMODULE owner, const uint8_t* from, const uint8_t* to)
  {
    uint32_t places = 0;

    for (size_t n = journal.kept.size (); n-- > 0;)
    {
      if ( journal.kept [n].owner != owner || journal.kept [n].end () <= from ||
                                              journal.kept [n].addr   >= to )
        continue;

      const kept_code_s  kept  = std::move (journal.kept [n]);
      const size_t       first = kept.addr   < from ? static_cast <size_t> (from - kept.addr) : 0,
                         last  = kept.end () > to   ? static_cast <size_t> (to   - kept.addr)
                                                    : kept.bytes.size ();
      std::vector <bool> write (kept.bytes.size (), false);

      // A byte that was changed again since is not ours to write: the one who did gets what was here before
      for (size_t i = first; i < last; ++i)
      {
        write [i] = true;

        for (size_t later = n + 1; later < journal.kept.size (); ++later)
        {
          auto& k = journal.kept [later];

          if (k.covers (kept.addr + i))
          {
            k.bytes [static_cast <size_t> (kept.addr + i - k.addr)] = kept.bytes [i];

            write [i] = false;
            break;
          }
        }
      }

      for (size_t i = first; i < last;)
      {
        size_t next = i;

        while (next < last && write [next] == write [i])
               ++next;

        if (write [i])
          write_code (kept.addr + i, kept.bytes.data () + i, next - i);

        i = next;
      }

      ++places;

      // What is outside of the range stays kept
      const auto at =
        journal.kept.erase (journal.kept.begin () + static_cast <ptrdiff_t> (n));

      std::vector <kept_code_s> rest;

      if (first > 0)
        rest.push_back ({ owner, kept.addr,        { kept.bytes.begin (), kept.bytes.begin () + static_cast <ptrdiff_t> (first) } });
      if (last < kept.bytes.size ())
        rest.push_back ({ owner, kept.addr + last, { kept.bytes.begin () + static_cast <ptrdiff_t> (last), kept.bytes.end () } });

      journal.kept.insert (at, rest.begin (), rest.end ());
    }

    return places;
  }

  bool SK_PLUGIN_CALL api_keep_code (HMODULE owner, void* addr, uint32_t length)
  {
    if (addr == nullptr || length == 0)
      return false;

    auto& journal = code_journal ();

    std::scoped_lock lock (journal.lock);

    return
      keep_bytes (journal, owner, static_cast <uint8_t *> (addr), length);
  }

  bool SK_PLUGIN_CALL api_patch_code (HMODULE owner, void* addr, const void* bytes, uint32_t length)
  {
    if (addr == nullptr || bytes == nullptr || length == 0)
      return false;

    auto& journal = code_journal ();

    std::scoped_lock lock (journal.lock);

    return
      keep_bytes (journal, owner, static_cast <uint8_t *> (addr), length) &&
      write_code (static_cast <uint8_t *> (addr), static_cast <const uint8_t *> (bytes), length);
  }

  uint32_t SK_PLUGIN_CALL api_restore_code (HMODULE owner, void* addr, uint32_t length)
  {
    auto& journal = code_journal ();

    std::scoped_lock lock (journal.lock);

    const auto* from = static_cast <const uint8_t *> (addr);

    return
      from == nullptr ? restore_bytes (journal, owner, nullptr, reinterpret_cast <const uint8_t *> (UINTPTR_MAX))
                      : restore_bytes (journal, owner, from,    from + length);
  }

  //////////////////////////////////////////////////////////////////////////
  // Settings and shader marks
  //////////////////////////////////////////////////////////////////////////

  uint32_t SK_PLUGIN_CALL api_get_setting ( HMODULE  owner, const char* section, const char* name,
                                            uint32_t type,  void*       value,   uint32_t    cb )
  {
    return
      SK_PlugInSettings_Get (plugin_name (owner), section, name, type, value, cb);
  }

  bool SK_PLUGIN_CALL api_set_setting ( HMODULE  owner, const char* section, const char* name,
                                        uint32_t type,  const void* value,   uint32_t    flags )
  {
    return
      SK_PlugInSettings_Set (owner, plugin_name (owner), section, name, type, value, flags);
  }

  void* SK_PLUGIN_CALL api_d3d11_mark_shader (HMODULE owner, uint32_t stage, uint32_t crc32c, uint32_t mark)
  {
    constexpr SK_D3D11_ShaderType types [] = {
      SK_D3D11_ShaderType::Vertex, SK_D3D11_ShaderType::Pixel,  SK_D3D11_ShaderType::Geometry,
      SK_D3D11_ShaderType::Hull,   SK_D3D11_ShaderType::Domain, SK_D3D11_ShaderType::Compute
    };

    constexpr SK_D3D11_ShaderMark marks [] = {
      SK_D3D11_ShaderMark::HUD,   SK_D3D11_ShaderMark::Hide,
      SK_D3D11_ShaderMark::OnTop, SK_D3D11_ShaderMark::Wireframe
    };

    if ( crc32c == 0 || stage >= std::size (types) || mark >= std::size (marks) ||
           (! SK_D3D11_MarkShader (types [stage], crc32c, marks [mark], true)) )
      return nullptr;

    registration_s r;
    r.kind   = reg_kind::ShaderMark;
    r.owner  = owner;
    r.type   = static_cast <uint32_t> (marks [mark]);
    r.crc32c = crc32c;
    r.stage  = types [stage];

    return add_registration (std::move (r));
  }

  //////////////////////////////////////////////////////////////////////////
  // Frame generation
  //////////////////////////////////////////////////////////////////////////

  std::atomic <HMODULE> frame_generation_owner = nullptr; // whose plug-in has turned it on

  bool SK_PLUGIN_CALL api_get_frame_generation (void)
  {
    return __SK_IsDLSSGActive;
  }

  void SK_PLUGIN_CALL api_set_frame_generation (HMODULE owner, bool active)
  {
    // One plug-in does not turn off what another one, or the game, has on
    if ((! active) && frame_generation_owner.load () != owner)
      return;

    frame_generation_owner.store (active ? owner : nullptr);

    if (active)
      __SK_HasDLSSGStatusSupport = true;

    __SK_IsDLSSGActive    = active;
    __SK_ForceDLSSGPacing = active;
  }

  const SK_PlugInAPI* the_api (void)
  {
    static const SK_PlugInAPI api = []
    {
      SK_PlugInAPI a = { };

      a.size  = sizeof (SK_PlugInAPI);
      a.major = SK_PLUGIN_API_MAJOR;
      a.minor = SK_PLUGIN_API_MINOR;

      a.register_cb                   = api_register_cb;
      a.unregister_cb                 = api_unregister_cb;
      a.create_hook                   = api_create_hook;
      a.apply_queued_hooks            = api_apply_queued_hooks;
      a.register_d3d11_cb             = api_register_d3d11_cb;
      a.d3d11_add_ps_cbuffer_override = api_d3d11_add_ps_cbuffer_override;
      a.d3d11_set_ps_cbuffer_override = api_d3d11_set_ps_cbuffer_override;
      a.hdr_16bit_swap                = api_hdr_16bit_swap;
      a.render_device                 = api_render_device;
      a.render_api                    = api_render_api;
      a.frame_delta                   = api_frame_delta;
      a.game_window                   = api_game_window;
      a.get_cfg                       = api_get_cfg;
      a.set_cfg                       = api_set_cfg;
      a.add_command                   = api_add_command;
      a.add_variable                  = api_add_variable;
      a.log                           = api_log;
      a.keybind_dialog                = api_keybind_dialog;
      a.xinput_poll                   = api_xinput_poll;
      a.get_async_key_state           = api_get_async_key_state;
      a.take_screenshot               = api_take_screenshot;
      a.set_plugin_name               = api_set_plugin_name;
      a.imgui_resolve                 = SK_PlugInAPI_ImGuiResolve;
      a.imgui_struct_ok               = SK_PlugInAPI_ImGuiStructOK;
      a.get_path                      = api_get_path;
      a.console_exec                  = api_console_exec;
      a.osd_text                      = api_osd_text;
      a.limiter_suspend               = api_limiter_suspend;
      a.frames_drawn                  = api_frames_drawn;
      a.game_window_active            = api_game_window_active;
      a.render_monitor                = api_render_monitor;
      a.imgui_wants_input             = api_imgui_wants_input;
      a.cursor_pos                    = api_cursor_pos;
      a.keybind_editor_frame          = api_keybind_editor_frame;
      a.keybind_parse                 = api_keybind_parse;
      a.keybind_update                = api_keybind_update;
      a.imgui_hdr_nits_callback       = api_imgui_hdr_nits_callback;
      a.get_controllers               = api_get_controllers;
      a.controller_speaker            = api_controller_speaker;
      a.controller_audio_endpoint     = api_controller_audio_endpoint;
      a.d3d11_shader_crc32c           = api_d3d11_shader_crc32c;
      a.d3d11_shader_bytecode         = api_d3d11_shader_bytecode;
      a.keybind_prompt                = api_keybind_prompt;
      a.get_displays                  = api_get_displays;
      a.confine_cursor                = api_confine_cursor;
      a.notify                        = api_notify;
      a.dismiss_notification          = api_dismiss_notification;
      a.find_code                     = api_find_code;
      a.patch_code                    = api_patch_code;
      a.keep_code                     = api_keep_code;
      a.restore_code                  = api_restore_code;
      a.get_setting                   = api_get_setting;
      a.set_setting                   = api_set_setting;
      a.d3d11_mark_shader             = api_d3d11_mark_shader;
      a.get_frame_generation          = api_get_frame_generation;
      a.set_frame_generation          = api_set_frame_generation;

      a.controller_speaker_volume     = api_controller_speaker_volume;

      return a;
    }();

    return &api;
  }
}

//////////////////////////////////////////////////////////////////////////////
// Exported entry point
//////////////////////////////////////////////////////////////////////////////

extern "C"
const SK_PlugInAPI* SK_PLUGIN_CALL
SKX_GetPlugInAPI (uint32_t major, uint32_t min_minor)
{
  if (major != SK_PLUGIN_API_MAJOR || min_minor > SK_PLUGIN_API_MINOR)
  {
    SK_LOGs0 ( __SK_SUBSYSTEM__,
               L"A plug-in asked for API %u.%u; this Special K offers %u.%u",
                 major, min_minor, SK_PLUGIN_API_MAJOR, SK_PLUGIN_API_MINOR );
    return nullptr;
  }

  install_adapters ();

  return the_api ();
}

//////////////////////////////////////////////////////////////////////////////
// Module lifetime
//////////////////////////////////////////////////////////////////////////////

void
SK_PlugInAPI_ReleaseOwner (HMODULE hModule, bool restore_code)
{
  if (hModule == nullptr)
    return;

  std::vector <registration_s> removed;

  {
    auto& reg = registry ();
    std::scoped_lock lock (reg.lock);

    for (auto it = reg.regs.begin (); it != reg.regs.end ();)
    {
      if (it->owner == hModule)
      {
        removed.push_back (std::move (*it));
        it = reg.regs.erase (it);
      }
      else ++it;
    }

    std::erase (reg.cursor_owners, hModule);

    reg.cursor_confined.store (! reg.cursor_owners.empty ());

    republish (reg);
  }

  for (const auto& r : removed)
    undo_registration (r);

  api_set_frame_generation (hModule, false);

  const size_t hooks =
    SK_PlugInHooks_Release (hModule);

  // After the hooks: one can be on a function that was patched before
  const uint32_t patches =
    restore_code ? api_restore_code (hModule, nullptr, 0) : 0;

  const size_t changed_settings =
    SK_PlugInSettings_Release (hModule);

  if (! removed.empty () || hooks != 0 || patches != 0 || changed_settings != 0)
  {
    SK_LOGs0 ( __SK_SUBSYSTEM__,
               L"Removed %zu registration(s) and %zu hook(s) left by %ws, and undid %u code patch(es) and %zu setting(s)",
                 removed.size (), hooks,
                   SK_GetModuleName (hModule).c_str (), patches, changed_settings );
  }
}

bool
SK_PlugInAPI_InitModule (HMODULE hModule, uint32_t flags)
{
  using SKPlugIn_Init_pfn = BOOL (WINAPI *)(HMODULE hSpecialK);

  auto SKPlugIn_InitEx =
    reinterpret_cast <SKPlugIn_InitEx_pfn> (
      SK_GetProcAddress (hModule, "SKPlugIn_InitEx")
    );

  auto SKPlugIn_Init =
    reinterpret_cast <SKPlugIn_Init_pfn> (
      SK_GetProcAddress (hModule, "SKPlugIn_Init")
    );

  if (SKPlugIn_InitEx == nullptr && SKPlugIn_Init == nullptr)
  {
    dll_log->Log (L"[ SpecialK ] [*] Plug-In Init Failed (Lacks SpecialK PlugIn Entry Point)!");
    return false;
  }

  struct init_call {
    static BOOL run ( SKPlugIn_InitEx_pfn init_ex, SKPlugIn_Init_pfn init,
                      const SK_PlugInAPI* api,     uint32_t          flags ) noexcept
    {
      __try {
        return init_ex != nullptr ? init_ex (SK_GetDLL (), api, flags)
                                  : init    (SK_GetDLL ());
      }
      __except (EXCEPTION_EXECUTE_HANDLER) {
        return FALSE;
      }
    }
  };

  remember_name (hModule);

  // The code is no longer as the game brought it: the one before, or another plug-in, patched it
  if ((flags & (SK_PLUGIN_INIT_RELOAD | SK_PLUGIN_INIT_LATE)) != 0)
    SK_CodeSearch_CodeHasChanged ();

  under_loader_lock =
    (flags & SK_PLUGIN_INIT_LOADER_LOCK) != 0;

  const BOOL ok =
    init_call::run (SKPlugIn_InitEx, SKPlugIn_Init, the_api (), flags);

  under_loader_lock = false;

  SK_CodeSearch_Save ();

  if (! ok)
  {
    dll_log->Log (L"[ SpecialK ] [*] Plug-In Init Failed (Plug-In returned false)!");

    SK_PlugInAPI_ShutdownModule (hModule, SK_UNLOAD_FAILED);

    return false;
  }

  dll_log->Log ( L"[ SpecialK ] [*] Plug-In Init Success (%s, %hs)!",
                   SK_GetModuleName (hModule).c_str (),
                   SKPlugIn_InitEx != nullptr ? "plug-in API" : "legacy entry point" );

  return true;
}

void
SK_PlugInAPI_ShutdownModule (HMODULE hModule, SK_UnloadReason reason)
{
  using SKPlugIn_Shutdown_pfn = BOOL (WINAPI *)(LPVOID user);

  auto SKPlugIn_ShutdownEx =
    reinterpret_cast <SKPlugIn_ShutdownEx_pfn> (
      SK_GetProcAddress (hModule, "SKPlugIn_ShutdownEx")
    );

  auto SKPlugIn_Shutdown =
    reinterpret_cast <SKPlugIn_Shutdown_pfn> (
      SK_GetProcAddress (hModule, "SKPlugIn_Shutdown")
    );

  // A failed init gets ShutdownEx so the plug-in can undo partial work; the
  //   legacy shutdown was never called after a failed init, so it still isn't
  struct shutdown_call {
    static bool run ( SKPlugIn_ShutdownEx_pfn shutdown_ex, SKPlugIn_Shutdown_pfn shutdown,
                      SK_UnloadReason         reason ) noexcept
    {
      __try {
        if      (shutdown_ex != nullptr) shutdown_ex (reason);
        else if (shutdown    != nullptr && reason != SK_UNLOAD_FAILED)
                                         shutdown    (nullptr);
      }
      __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
      }

      return true;
    }
  };

  if (! shutdown_call::run (SKPlugIn_ShutdownEx, SKPlugIn_Shutdown, reason))
  {
    SK_LOGs0 ( __SK_SUBSYSTEM__, L"%ws raised an exception during shutdown",
                 SK_GetModuleName (hModule).c_str () );
  }

  SK_PlugInAPI_ReleaseOwner (hModule, reason != SK_UNLOAD_EXIT);
}

//////////////////////////////////////////////////////////////////////////////
// Calls from Special K
//////////////////////////////////////////////////////////////////////////////

void
SK_PlugInAPI_KeyPress (BOOL Control, BOOL Shift, BOOL Alt, BYTE vkCode)
{
  for_each_callback (SK_PLUGIN_CB_KEY_PRESS, [&](const listener_s& l) {
    reinterpret_cast <SK_PlugInCB_KeyPress_pfn> (l.fn) (Control, Shift, Alt, vkCode);
  });
}

// Called once per present from SK_EndBufferSwap
void
SK_PlugInAPI_EndFrame (void)
{
  // Told of a change, if there is one; nothing is looked at without a listener
  const auto _Notify = [](SK_PlugIn_CallbackType type, bool (*changed)(void))
  {
    if ( const auto listeners = callbacks_of (type) ;
                    listeners != nullptr && (! listeners->empty ()) && changed () )
    {
      for_each_callback (type, [](const listener_s& l) {
        reinterpret_cast <SK_PlugInCB_Frame_pfn> (l.fn) ();
      });
    }
  };

  // What plug-ins have looked for after their init
  if (SK_CodeSearch_WantsSave ())
  {
    static std::atomic_flag saving = ATOMIC_FLAG_INIT;

    if (! saving.test_and_set ())
    {
      SK_Thread_Create ([](LPVOID) -> DWORD
      {
        SK_CodeSearch_Save ();
        saving.clear       ();

        SK_Thread_CloseSelf ();

        return 0;
      });
    }
  }

  _Notify (SK_PLUGIN_CB_CONTROLLERS_CHANGED, controllers_changed);
  _Notify (SK_PLUGIN_CB_DISPLAYS_CHANGED,    displays_changed);

  for_each_callback (SK_PLUGIN_CB_END_FRAME, [](const listener_s& l) {
    reinterpret_cast <SK_PlugInCB_Frame_pfn> (l.fn) ();
  });
}

void
SK_PlugInAPI_DisplayChange (void) noexcept
{
  display_message.store (SK_timeGetTime ());
}

bool
SK_PlugInAPI_WantsCursorConfined (void) noexcept
{
  return
    registry ().cursor_confined.load ();
}

void
SK_PlugInAPI_DrawWindows (bool control_panel_open)
{
  for_each_callback (SK_PLUGIN_CB_DRAW_WINDOWS, [&](const listener_s& l) {
    ImGui::PushID (l.fn);
    reinterpret_cast <SK_PlugInCB_DrawWindows_pfn> (l.fn) (control_panel_open);
    ImGui::PopID  ();
  });
}

void
SK_PlugInAPI_DrawEULA (void)
{
  for_each_callback (SK_PLUGIN_CB_EULA, [](const listener_s& l) {
    reinterpret_cast <SK_PlugInCB_EULA_pfn> (l.fn) ();
  });
}

void
SK_PlugInAPI_KeyboardFilter (BYTE* keys, bool dinput)
{
  for_each_callback (SK_PLUGIN_CB_KEYBOARD_FILTER, [&](const listener_s& l) {
    reinterpret_cast <SK_PlugInCB_KeyboardFilter_pfn> (l.fn) (keys, dinput);
  });
}

bool
SK_PlugInAPI_DI8MouseFilter (DWORD cbData, void* state)
{
  bool succeed = false;

  for_each_callback (SK_PLUGIN_CB_DI8_MOUSE_FILTER, [&](const listener_s& l) {
    succeed |= reinterpret_cast <SK_PlugInCB_DI8MouseFilter_pfn> (l.fn) (cbData, state);
  });

  return succeed;
}

bool
SK_PlugInAPI_XInputVirtualPad (XINPUT_STATE* pState)
{
  bool replaced = false;

  for_each_callback (SK_PLUGIN_CB_XINPUT_VIRTUAL_PAD, [&](const listener_s& l) {
    replaced |= reinterpret_cast <SK_PlugInCB_XInputVirtualPad_pfn> (l.fn) (pState);
  });

  return replaced;
}

//////////////////////////////////////////////////////////////////////////////
// D3D11 events
//////////////////////////////////////////////////////////////////////////////

thread_local uint32_t SK_PlugInAPI_D3D11_Busy = 0;

namespace
{
  // The listener this thread is inside of, for each event (0: none).  A call it makes from there raises
  //   the event for the listeners after it, as a hook's original leads to the next hook: a plug-in that
  //     makes the call itself and skips Special K's does not hide it from the other plug-ins.
  thread_local uint64_t d3d11_inside [num_d3d11_events] = { };
}

bool
SK_PlugInAPI_D3D11_Listening (SK_D3D11_Event ev) noexcept
{
  const auto idx =
    static_cast <uint32_t> (ev);

  if (idx >= num_d3d11_events)
    return false;

  // Listeners are in the order of their ids
  const uint64_t last =
    registry ().d3d11_last [idx].load (std::memory_order_relaxed);

  if (last == 0 || last <= d3d11_inside [idx])
    return false;

  return
    (SK_PlugInAPI_D3D11_Busy & (1u << idx)) == 0;
}

namespace
{
  void call_d3d11_listener ( SK_D3D11_Callback fn,   SK_D3D11_Event ev,
                             SK_D3D11_EventHeader* args, void*     user ) noexcept
  {
    __try {
      fn (ev, args, user);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
    }
  }

  struct listener_run_s {
    uint64_t first      = 0; // the first listener that was called (0: none)
    uint64_t skipped_by = 0; // the one that asked to skip the call (0: none)
  };

  // Runs one phase for the listeners after the one this thread is inside of, up to the one with the id end
  listener_run_s run_d3d11_listeners (SK_D3D11_Event ev, SK_D3D11_EventHeader* args, uint64_t end = UINT64_MAX) noexcept
  {
    listener_run_s run;

    const auto idx = static_cast <uint32_t> (ev);

    auto list =
      registry ().d3d11 [idx].load ();

    if (! list)
      return run;

    auto&          inside = d3d11_inside [idx];
    const uint64_t outer  = inside;

    for (const auto& l : *list)
    {
      if (l.id <= outer)
        continue;

      if (l.id >= end)
        break;

      inside = l.id;

      if (run.first == 0)
          run.first  = l.id;

      call_d3d11_listener (reinterpret_cast <SK_D3D11_Callback> (l.fn), ev, args, l.user);

      if (args->phase == SK_D3D11_PHASE_BEFORE && args->skip)
      {
        run.skipped_by = l.id;
        break;
      }
    }

    inside = outer;

    return run;
  }
}

bool
SK_PlugInAPI_D3D11_Before (SK_D3D11_Event ev, SK_D3D11_EventHeader* args) noexcept
{
  args->phase = SK_D3D11_PHASE_BEFORE;
  args->skip  = false;

  const auto run =
    run_d3d11_listeners (ev, args);

  if (run.skipped_by == 0)
    return false;

  // Those that were called before that one have had their before step, and may have something to undo:
  //   they get their after step as well, with skip still set
  args->phase = SK_D3D11_PHASE_AFTER;

  if (run.skipped_by != run.first)
    run_d3d11_listeners (ev, args, run.skipped_by);

  return true;
}

void
SK_PlugInAPI_D3D11_After (SK_D3D11_Event ev, SK_D3D11_EventHeader* args) noexcept
{
  args->phase = SK_D3D11_PHASE_AFTER;
  args->skip  = false;

  run_d3d11_listeners (ev, args);
}

//////////////////////////////////////////////////////////////////////////////
// ImGui functions for plug-ins (generated by sdk/tools/imgui_gen.ps1)
//////////////////////////////////////////////////////////////////////////////

namespace
{
  struct SK_ImGuiExport {
    const char* key;   // qualified name + parameter types
    uint64_t    hash;  // name, canonical types and qualifiers
    void*       fn;    // SK_PLUGIN_CALL thunk; members take the object first
  };
}

#include "plugin_imgui_table.inl"
#include "../../sdk/include/SpecialK/imgui_layout.inl"

void*
SK_PLUGIN_CALL
SK_PlugInAPI_ImGuiResolve (const char* name, uint64_t sig_hash)
{
  static const auto* index = []
  {
    auto* map =
      new std::unordered_map <std::string_view, const SK_ImGuiExport*> ();

    map->reserve (std::size (sk_imgui_exports));

    for (const auto& e : sk_imgui_exports)
      map->emplace (e.key, &e);

    return map;
  }();

  if (name == nullptr)
    return nullptr;

  const auto it =
    index->find (name);

  if (it == index->cend ())
  {
    SK_LOGs1 (__SK_SUBSYSTEM__, L"A plug-in asked for an unknown ImGui function: %hs", name);
    return nullptr;
  }

  if (it->second->hash != sig_hash)
  {
    SK_LOGs0 (__SK_SUBSYSTEM__, L"A plug-in asked for %hs with a different signature", name);
    return nullptr;
  }

  return it->second->fn;
}

bool
SK_PLUGIN_CALL
SK_PlugInAPI_ImGuiStructOK (uint32_t group, uint64_t layout_hash)
{
  if (group > SK_IMGUI_STRUCTS_INTERNAL)
    return false;

  const bool ok =
    SK_ImGui_LayoutHash (group) == layout_hash;

  if (! ok)
    SK_LOGs0 (__SK_SUBSYSTEM__, L"A plug-in's ImGui %ws structs differ from Special K's",
                group == SK_IMGUI_STRUCTS_PUBLIC ? L"public" : L"internal");

  return ok;
}
