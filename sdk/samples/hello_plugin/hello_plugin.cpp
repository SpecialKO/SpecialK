//
// Special K plug-in SDK sample: one of everything.
//
//  * an ImGui window and a control panel section (through sk_imgui_shim)
//  * a console command and variable
//  * a hook on a game-side function (user32!MessageBeep)
//  * a D3D11 draw counter
//  * a setting kept in its own INI file (Special K's INI code, compiled in)
//
//  build.bat puts plugin.json next to the DLL. Install the build folder as
//    <Special K>\PlugIns\ThirdParty\HelloPlugIn\ (then turn it on for a game in
//    the control panel), as <game's Special K config folder>\PlugIns\HelloPlugIn\,
//    or list it as a development folder in a game's Special K INI:
//
//    [PlugIns]
//    DevFolders=<full path>\build\x64
//
//  Publishing: sdk\tools\skplugin.ps1 makes a signing key, packs a plug-in folder
//    into a signed <name>.skplugin (opened from Explorer, SKIF hands it to Special K)
//    and prints the archive lines of version.ini. plugin.json's "version", "build"
//    and "update": { "manifest": <version.ini's URL>, "signing_key": ... } turn
//    on Special K's update checks for the plug-in.
//

#include <SpecialK/plugin_api.h>
#include <imgui/imgui.h>

#include "../../imgui_shim/sk_imgui_shim.h"
#include "hello_ini.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace
{
  const SK_PlugInAPI* api   = nullptr;
  HMODULE             self  = nullptr;
  bool                imgui = false;

  volatile LONG       draws_this_frame = 0;
  volatile LONG64     draws_total      = 0; // D3D11 draws seen since load
  volatile LONG64     viewports_total  = 0; // RSSetViewports calls seen
  volatile LONG64     textures_total   = 0; // textures created
  LONG                draws_last_frame = 0;
  int                 beeps            = 0;
  int                 frames           = 0;
  int                 windows_drawn    = 0; // frames the sample window was visible

  void log (const wchar_t* fmt, ...)
  {
    va_list args;
    va_start (args, fmt);
    api->log (SK_LOG_INFO, L"HelloPlugIn", fmt, args);
    va_end   (args);
  }

  // -- Hook ------------------------------------------------------------------

  using MessageBeep_pfn = BOOL (WINAPI *)(UINT uType);
  MessageBeep_pfn MessageBeep_Original = nullptr;

  BOOL WINAPI MessageBeep_Detour (UINT uType)
  {
    ++beeps;
    return MessageBeep_Original (uType);
  }

  // -- Callbacks -------------------------------------------------------------

  void SK_PLUGIN_CALL OnDraw (SK_D3D11_Event, SK_D3D11_EventHeader* hdr, void*)
  {
    if (hdr->phase == SK_D3D11_PHASE_AFTER)
    {
      InterlockedIncrement   (&draws_this_frame);
      InterlockedIncrement64 (&draws_total);
    }
  }

  void SK_PLUGIN_CALL OnCount (SK_D3D11_Event, SK_D3D11_EventHeader* hdr, void* counter)
  {
    if (hdr->phase == SK_D3D11_PHASE_AFTER)
      InterlockedIncrement64 (static_cast <volatile LONG64 *> (counter));
  }

  void SK_PLUGIN_CALL OnEndFrame (void)
  {
    draws_last_frame = InterlockedExchange (&draws_this_frame, 0);
    ++frames;
  }

  void SK_PLUGIN_CALL OnDrawWindows (bool /*control_panel_open*/)
  {
    if (! imgui || ! hello_ini_show_window ())
      return;

    SK_ImGuiShim_Sync ();

    bool open = true;

    if (ImGui::Begin ("Hello plug-in", &open, ImGuiWindowFlags_AlwaysAutoResize))
    {
      ++windows_drawn;

      ImGui::Text       ("Frames seen:            %d",  frames);
      ImGui::Text       ("D3D11 draws last frame: %ld", draws_last_frame);
      ImGui::Text       ("MessageBeep calls:      %d",  beeps);
      ImGui::TextColored (ImVec4 (.4f, .8f, 1.f, 1.f),  "Frame time: %.2f ms", api->frame_delta () * 1000.0);
    }
    ImGui::End ();

    if (! open)
      hello_ini_set_show_window (false);
  }

  bool SK_PLUGIN_CALL OnControlPanel (void)
  {
    if (! imgui)
      return false;

    SK_ImGuiShim_Sync ();

    bool changed = false;

    if (ImGui::CollapsingHeader ("Hello plug-in"))
    {
      bool show = hello_ini_show_window ();

      if (ImGui::Checkbox ("Show the sample window", &show))
      {
        hello_ini_set_show_window (show);
        changed = true;
      }

      if (ImGui::Button ("MessageBeep"))
        MessageBeep (MB_OK);
    }

    return changed;
  }

  // "Hello" reports what the plug-in has seen; "Hello beep" calls MessageBeep to test the hook
  size_t SK_PLUGIN_CALL OnHelloCommand (const char* args, char* out, size_t cap)
  {
    if (strstr (args, "beep") != nullptr)
      MessageBeep (MB_OK);

    return (size_t)
      std::max (0, snprintf (out, cap,
        "Hello from the plug-in: %d frames, %ld D3D11 draws last frame, %lld in all, %lld RSSetViewports, %lld textures created, window drawn %d times, %d MessageBeep calls",
          frames, draws_last_frame, (long long)draws_total, (long long)viewports_total, (long long)textures_total, windows_drawn, beeps));
  }
}

extern "C"
BOOL SK_PLUGIN_CALL SKPlugIn_InitEx (HMODULE /*hSpecialK*/, const SK_PlugInAPI* pAPI, uint32_t flags)
{
  if (pAPI == nullptr || pAPI->major != SK_PLUGIN_API_MAJOR)
    return FALSE;

  api = pAPI;

  GetModuleHandleExW ( GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                       GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         reinterpret_cast <LPCWSTR> (&SKPlugIn_InitEx), &self );

  api->set_plugin_name (L"Hello Plug-In");

  // Where plugin.json is (the DLL itself runs from a copy); loaded through an
  //   [Import.*] entry instead, the DLL's own folder
  wchar_t folder [MAX_PATH] = { };

  if (! api->get_path (SK_PATH_PLUGIN, folder, MAX_PATH))
  {
    GetModuleFileNameW (self, folder, MAX_PATH);

    if (wchar_t* slash = wcsrchr (folder, L'\\'))
      *slash = L'\0';
  }

  hello_ini_load (folder);

  uint32_t missing = 0;
  imgui = SK_ImGuiShim_Init (api, &missing);

  log (L"Init (flags %x): ImGui %s, %u function(s) missing; settings in %s", flags,
         imgui ? L"ready" : L"unavailable (struct layouts differ)", missing, folder);

  api->register_cb (self, SK_PLUGIN_CB_END_FRAME,     reinterpret_cast <void *> (&OnEndFrame));
  api->register_cb (self, SK_PLUGIN_CB_DRAW_WINDOWS,  reinterpret_cast <void *> (&OnDrawWindows));
  api->register_cb (self, SK_PLUGIN_CB_CONTROL_PANEL, reinterpret_cast <void *> (&OnControlPanel));

  api->register_d3d11_cb (self, SK_D3D11_EVENT_DRAW_INDEXED, &OnDraw, nullptr);
  api->register_d3d11_cb (self, SK_D3D11_EVENT_DRAW,         &OnDraw, nullptr);
  api->register_d3d11_cb (self, SK_D3D11_EVENT_RS_SET_VIEWPORTS,  &OnCount, (void *)&viewports_total);
  api->register_d3d11_cb (self, SK_D3D11_EVENT_CREATE_TEXTURE2D, &OnCount, (void *)&textures_total);

  api->add_command  (self, "Hello",       &OnHelloCommand);
  api->add_variable (self, "Hello.Beeps", SK_VAR_INT, &beeps);

  if (api->create_hook ( self, L"user32!MessageBeep",
                           reinterpret_cast <void *> (GetProcAddress (GetModuleHandleW (L"user32.dll"), "MessageBeep")),
                           reinterpret_cast <void *> (&MessageBeep_Detour),
                           reinterpret_cast <void **> (&MessageBeep_Original) ) == 0)
  {
    api->apply_queued_hooks ();
  }

  return TRUE;
}

extern "C"
BOOL SK_PLUGIN_CALL SKPlugIn_ShutdownEx (SK_UnloadReason reason)
{
  // Special K removes the callbacks, hook, command and variable itself
  log (L"Shutdown (reason %d)", (int)reason);

  hello_ini_save ();

  return TRUE;
}
