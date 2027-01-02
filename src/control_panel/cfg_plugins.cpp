// This is an open source non-commercial project. Dear PVS-Studio, please check it.
// PVS-Studio Static Code Analyzer for C, C++, C#, and Java: https://pvs-studio.com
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

#include <SpecialK/stdafx.h>
#include <SpecialK/control_panel/plugins.h>
#include <SpecialK/plugin/plugin_manager.h>
#include <SpecialK/plugin/plugin_update.h>
#include <imgui/imfilebrowser.h>

#include <filesystem>

using namespace SK::ControlPanel;
bool
SK_ImGui_SavePlugInPreference (iSK_INI* ini, bool enable, const wchar_t* import_name, const wchar_t* role, SK_Import_LoadOrder order, const wchar_t* path, const wchar_t* mode)
{
  if (! ini)
    return false;

  if (! enable)
  {
    ini->remove_section (import_name);
    ini->write          ();

    return true;
  }

  if (GetFileAttributesW (path) != INVALID_FILE_ATTRIBUTES)
  {
    wchar_t wszImportRecord [4096] = { };

    swprintf ( wszImportRecord, L"[%s]\n"
#ifdef _WIN64
                                 L"Architecture=x64\n"
#else
                                 L"Architecture=Win32\n"
#endif
                                 L"Role=%s\n"
                                 L"When=%s\n"
                                 L"Filename=%s\n"
                                 L"Mode=%s\n\n",
                                   import_name,
                                     role,
      order == SK_Import_LoadOrder::Early  ? L"Early"  :
      order == SK_Import_LoadOrder::PlugIn ? L"PlugIn" :
                                             L"Lazy",
                                         path, mode );

    ini->import (wszImportRecord);
    ini->write  ();

    return true;
  }

  return false;
}


void
SK_ImGui_PlugInDisclaimer (void)
{
  ImGui::PushStyleColor (ImGuiCol_Text, ImColor::HSV (0.15f, 0.95f, 0.98f).Value);
  ImGui::TextWrapped    ("If you run into problems with a Plug-In, press and hold Ctrl + Shift at game startup to disable them.");
  ImGui::PopStyleColor  ();
}

extern HMODULE
SK_ReShade_LoadDLL (const wchar_t *wszDllFile, const wchar_t *wszMode = L"Normal");

bool
SK_ImGui_PlugInSelector (iSK_INI* ini, const std::string& name, const wchar_t* path, const wchar_t* import_name, bool& enable, SK_Import_LoadOrder& order, SK_Import_LoadOrder default_order)
{
  static float max_name_width = 0.0f;

  if (! ini)
    return false;

  std::string hash_name  = name + "##PlugIn";
  std::string hash_load  = "Load Order##";
              hash_load += name;

  float cursor_x =
    ImGui::GetCursorPosX ();

  bool changed =
    ImGui::Checkbox (hash_name.c_str (), &enable);

  ImGui::SameLine ();

  max_name_width =
    std::max (max_name_width, ImGui::GetCursorPosX () - cursor_x);

  if (ImGui::IsItemHovered ())
  {
    if (GetFileAttributesW (path) == INVALID_FILE_ATTRIBUTES)
      ImGui::SetTooltip ("Please install %hs to %ws", name.c_str (), path);
  }

  if (ini->contains_section (import_name))
  {
    if (     ini->get_section (import_name).get_value (L"When") == L"Early")
      order = SK_Import_LoadOrder::Early;
    else if (ini->get_section (import_name).get_value (L"When") == L"PlugIn")
      order = SK_Import_LoadOrder::PlugIn;
    else
      order = SK_Import_LoadOrder::Lazy;
  }
  else
    order = default_order;

  ImGui::SameLine      ();
  ImGui::SetCursorPosX (cursor_x + max_name_width);

  int iOrder =
    static_cast <int> (order);

  changed |=
    ImGui::Combo (hash_load.c_str (), &iOrder, "Early\0Plug-In\0Lazy\0\0");

  if (changed)
    order = static_cast <SK_Import_LoadOrder> (iOrder);

  if (ImGui::IsItemHovered ())
  {
    ImGui::BeginTooltip ();
    if (! SK_IsInjected ())
      ImGui::Text       ("Plug-In Load Order is Suggested by Default.");
    else
      ImGui::Text       ("Early Load Order is Suggested by Default.");
    ImGui::Separator    ();
    ImGui::BulletText   ("Early plug-ins handle rendering before Special K.");
    ImGui::BulletText   ("Plug-In load order applies after Special K sets all of its own hooks up.");
    ImGui::BulletText   ("Lazy may allow old versions of ReShade (6.5.1-) to load as a plug-in in some stubborn games.");
    ImGui::EndTooltip   ();
  }

  return changed;
}

// Plug-ins found by their plugin.json (src/plugins/plugin_manager.cpp)
static void
SK_ImGui_DrawManagedPlugIns (void)
{
  static bool                restart_needed = false;
  static ImGui::FileBrowser  folderDialog (ImGuiFileBrowserFlags_SelectDirectory);

  const auto plugins =
    SK_PlugInManager_List ();

  if (plugins.empty ())
  {
    ImGui::TextDisabled ("None installed.");
  }

  for (size_t i = 0; i < plugins.size (); ++i)
  {
    const auto& p = plugins [i];

    ImGui::PushID (static_cast <int> (i));

    const std::string title =
      SK_WideCharToUTF8 (p.title).c_str ();

    // Every copy of one name shares the on / off choice; only the copy that loads has it
    if (p.status == SK_PlugInStatus::Duplicate)
    {
      ImGui::TextDisabled ("    %s", title.c_str ());
    }

    // Offered by Special K for this game
    else if (p.status == SK_PlugInStatus::Available)
    {
      ImGui::BulletText ("%s", title.c_str ());
      ImGui::SameLine   ();

      const bool busy = p.detail == L"Downloading...";
      const bool done = p.detail.rfind (L"Installed", 0) == 0;

      ImGui::BeginDisabled (busy || done);

      if (ImGui::SmallButton ("Download and Install"))
        SK_PlugInManager_InstallFromCatalog (p.name);

      ImGui::EndDisabled ();

      if (ImGui::IsItemHovered (ImGuiHoveredFlags_AllowWhenDisabled))
      {
        ImGui::SetTooltip ( "From %ws\ninto %ws\nSigning key: %ws",
                              p.update_url.c_str (), p.folder.c_str (),
                              p.signing_key.empty () ? L"none (unsigned)" : p.signing_key.c_str () );
      }
    }

    else
    {
      bool enable = p.enabled;

      const bool can_load =
        p.status != SK_PlugInStatus::Unavailable &&
        p.status != SK_PlugInStatus::Incompatible;

      ImGui::BeginDisabled (! can_load);

      if (ImGui::Checkbox (title.c_str (), &enable))
      {
        SK_PlugInManager_SetEnabled (p.name, enable);

        restart_needed = true;
      }

      ImGui::EndDisabled ();
    }

    const ImVec4 color =
      p.status == SK_PlugInStatus::Loaded       ? ImVec4 (0.30f, 0.90f, 0.30f, 1.0f) :
      p.status == SK_PlugInStatus::Failed       ||
      p.status == SK_PlugInStatus::Incompatible ||
      p.status == SK_PlugInStatus::Unavailable  ? ImVec4 (0.95f, 0.45f, 0.25f, 1.0f) :
                                                  ImGui::GetStyle ().Colors [ImGuiCol_TextDisabled];

    ImGui::SameLine     ();
    ImGui::TextColored  (color, "%s", SK_PlugInManager_StatusName (p.status));
    ImGui::SameLine     ();
    ImGui::TextDisabled ("(%s folder)", SK_PlugInManager_FolderName (p.kind));

    if (! p.detail.empty ())
    {
      ImGui::SameLine     ();
      ImGui::TextDisabled ("- %ws", p.detail.c_str ());
    }

    if (ImGui::IsItemHovered () || ImGui::IsItemHovered (ImGuiHoveredFlags_AllowWhenDisabled))
    {
      ImGui::BeginTooltip ();
      ImGui::Text         ("%ws", p.title.c_str ());
      ImGui::Separator    ();

      if (! p.publisher.empty ())
        ImGui::BulletText ("Publisher:  %ws", p.publisher.c_str ());
      if (! p.version.empty () && p.version != L"N/A")
        ImGui::BulletText ("Version:    %ws", p.version.c_str ());

      ImGui::BulletText ("Name:       %ws", p.name.c_str ());
      ImGui::BulletText ("Folder:     %ws", p.folder.c_str ());
      ImGui::BulletText ("DLL:        %ws", p.dll.empty () ? L"(none for this architecture)" : p.dll.c_str ());
      ImGui::BulletText ("Loads at:   %s stage", SK_PlugInManager_StageName (p.stage));

      if (! p.shadow_path.empty ())
        ImGui::BulletText ("Runs from:  %ws", p.shadow_path.c_str ());

      for (const auto& game : p.games)
        ImGui::BulletText ("Made for:   %ws %ws", game.platform.c_str (), game.id.c_str ());

      ImGui::EndTooltip   ();
    }

    if (p.status == SK_PlugInStatus::Loaded && p.live_reload)
    {
      ImGui::SameLine ();

      ImGui::PushID (p.name.c_str ());

      if (ImGui::SmallButton ("Reload"))
        SK_PlugInManager_RequestReload (p.name);

      ImGui::PopID ();

      if (ImGui::IsItemHovered ())
        ImGui::SetTooltip ("Swaps in a fresh copy of %ws at the end of this frame (generation %u now)",
                             p.dll.c_str (), p.generation);
    }

    // Updates: only for installed plug-ins with an update address
    if ( p.status != SK_PlugInStatus::Duplicate && p.status != SK_PlugInStatus::Available &&
         p.kind   != SK_PlugInFolder::Development &&
       ! p.update_url.empty () )
    {
      const SK_PlugInUpdateInfo info =
        SK_PlugInUpdate_GetInfo (p);

      ImGui::TreePush     ("");
      ImGui::TextDisabled ( "%ws%sbuild %d%s%ws",
                              p.manifest_version.empty () ? L"" : (L"Version " + p.manifest_version).c_str (),
                              p.manifest_version.empty () ? ""  : ", ",
                              info.installed_build,
                              info.last_check.empty () ? "" : "; checked ",
                              info.last_check.c_str () );

      if (info.checking)
      {
        ImGui::SameLine     ();
        ImGui::TextDisabled ("- checking...");
      }

      else if (! info.status.empty ())
      {
        ImGui::SameLine     ();
        ImGui::TextDisabled ("- %ws", info.status.c_str ());
      }

      else if (info.staged)
      {
        ImGui::SameLine     ();
        ImGui::TextDisabled ("- an update installs at next start");
      }

      bool check = ! info.never;

      if (ImGui::Checkbox ("Check for updates", &check))
        SK_PlugInUpdate_SetNever (p, ! check);

      ImGui::SameLine ();

      ImGui::BeginDisabled (info.checking);

      if (ImGui::SmallButton ("Check now"))
        SK_PlugInUpdate_CheckNow (p);

      ImGui::EndDisabled ();

      if (p.signing_key.empty ())
      {
        ImGui::SameLine     ();
        ImGui::TextDisabled ("(unsigned: each update asks first)");
      }

      ImGui::TreePop ();
    }

    if (p.game_scope && p.kind == SK_PlugInFolder::Global)
    {
      ImGui::TreePush       ("");
      ImGui::PushStyleColor (ImGuiCol_Text, ImColor::HSV (0.15f, 0.95f, 0.98f).Value);
      ImGui::TextWrapped    ("Made for one game, but installed for every game (PlugIns\\ThirdParty).");
      ImGui::PopStyleColor  ();
      ImGui::TreePop        ();
    }

    ImGui::PopID ();
  }

  if (restart_needed)
  {
    ImGui::PushStyleColor (ImGuiCol_Text, ImColor::HSV (0.15f, 0.95f, 0.98f).Value);
    ImGui::BulletText     ("Changes apply the next time the game starts.");
    ImGui::PopStyleColor  ();
  }

  if (ImGui::TreeNode ("Development Folders"))
  {
    auto folders =
      SK_PlugInManager_DevFolders ();

    ImGui::TextDisabled ("Folders holding a plugin.json and its DLL, for this game; they load before installed copies.");

    bool reload = SK_PlugInManager_ReloadOnRebuild ();

    if (ImGui::Checkbox ("Reload a plug-in when its DLL is rebuilt", &reload))
      SK_PlugInManager_SetReloadOnRebuild (reload);

    if (ImGui::IsItemHovered ())
      ImGui::SetTooltip ("Only plug-ins whose plugin.json says \"live_reload\": true");

    for (size_t i = 0; i < folders.size (); ++i)
    {
      ImGui::PushID (static_cast <int> (i));

      if (ImGui::SmallButton ("Remove"))
      {
        folders.erase (folders.begin () + i);

        SK_PlugInManager_SetDevFolders (folders);

        restart_needed = true;

        ImGui::PopID ();
        break;
      }

      ImGui::SameLine ();
      ImGui::Text     ("%ws", folders [i].c_str ());
      ImGui::PopID    ();
    }

    if (ImGui::Button ("Add Folder"))
    {
      folderDialog.SetTitle ("Select a Plug-In Folder");
      folderDialog.Open     ();
    }

    ImGui::TreePop ();
  }

  folderDialog.Display ();

  if (folderDialog.HasSelected ())
  {
    auto folders =
      SK_PlugInManager_DevFolders ();

    folders.push_back (folderDialog.GetSelected ().wstring ());

    SK_PlugInManager_SetDevFolders (folders);

    restart_needed = true;

    folderDialog.ClearSelected ();
  }
}

static const auto Keybinding =
[] (SK_ConfigSerializedKeybind* binding, sk::ParameterStringW* param) ->
auto
{
  if (! (binding != nullptr && param != nullptr))
    return false;

  std::string label =
    SK_WideCharToUTF8 (binding->human_readable);

  ImGui::PushID (binding->bind_name);

  if (SK_ImGui_KeybindSelect (binding, label.c_str ()))
  {
    ImGui::OpenPopup (        binding->bind_name);
                              binding->assigning = true;
  }

  std::wstring original_binding = binding->human_readable;

  SK_ImGui_KeybindDialog (binding);

  ImGui::PopID ();

  if (original_binding != binding->human_readable)
  {
    param->store (binding->human_readable);

    return true;
  }

  return false;
};

bool
SK::ControlPanel::PlugIns::Draw (void)
{
  if (ImGui::CollapsingHeader ("Plug-Ins"))
  {
    ImGui::TreePush ("");

    static bool bUnity =
      SK_GetCurrentRenderBackend ().windows.unity;

    wchar_t imp_path_reshade    [MAX_PATH + 2] = { };
    wchar_t imp_name_reshade    [64]           = { };

    wchar_t imp_path_reshade_ex [MAX_PATH + 2] = { };
    wchar_t imp_name_reshade_ex [64]           = { };

#ifdef _WIN64
    wcscat   (imp_name_reshade, L"Import.ReShade64");
    swprintf (imp_path_reshade, LR"(%ws\PlugIns\ThirdParty\ReShade\ReShade64.dll)",
                                SK_GetInstallPath ());

    wcscat   (imp_name_reshade_ex, L"Import.ReShade64_Custom");

    if (SK_IsInjected ())
    {
      swprintf (imp_path_reshade_ex, LR"(%ws\PlugIns\Unofficial\ReShade\ReShade64.dll)",
                                     SK_GetInstallPath ());
    }

    else
    {
      static const wchar_t wszShimFormat [] =
        LR"(%ws\PlugIns\Unofficial\ReShade\ReShade%u.dll)";

      swprintf (imp_path_reshade_ex,  wszShimFormat,
                SK_GetInstallPath (), SK_GetBitness ());
    }
#else
    wcscat   (imp_name_reshade, L"Import.ReShade32");
    swprintf (imp_path_reshade, LR"(%ws\PlugIns\ThirdParty\ReShade\ReShade32.dll)",
                                SK_GetInstallPath ());

    wcscat   (imp_name_reshade_ex, L"Import.ReShade32_Custom");

    if (SK_IsInjected ())
    {
      swprintf (imp_path_reshade_ex, LR"(%ws\PlugIns\Unofficial\ReShade\ReShade32.dll)",
                                     SK_GetInstallPath ());
    }

    else
    {
      static constexpr wchar_t* wszShimFormat =
        LR"(%s\PlugIns\Unofficial\ReShade\ReShade%u.dll)";

      swprintf (imp_path_reshade_ex,  wszShimFormat,
                SK_GetInstallPath (), SK_GetBitness ());
    }
#endif
    auto dll_ini =
      SK_GetDLLConfig ();

    bool reshade_official   = dll_ini->contains_section (imp_name_reshade);
    bool reshade_unofficial = dll_ini->contains_section (imp_name_reshade_ex);

    static SK_Import_LoadOrder order    = SK_Import_LoadOrder::Early;
    static SK_Import_LoadOrder order_ex = SK_Import_LoadOrder::PlugIn;

    bool changed = false;

    if (ImGui::CollapsingHeader ("Special K Plug-Ins", ImGuiTreeNodeFlags_DefaultOpen))
    {
      ImGui::TreePush             ("");
      SK_ImGui_DrawManagedPlugIns (  );
      ImGui::TreePop              (  );
    }

    ImGui::PushStyleColor (ImGuiCol_Header,        ImVec4 (0.90f, 0.68f, 0.02f, 0.45f));
    ImGui::PushStyleColor (ImGuiCol_HeaderHovered, ImVec4 (0.90f, 0.72f, 0.07f, 0.80f));
    ImGui::PushStyleColor (ImGuiCol_HeaderActive,  ImVec4 (0.87f, 0.78f, 0.14f, 0.80f));

    if (ImGui::CollapsingHeader ("Third-Party", ImGuiTreeNodeFlags_DefaultOpen))
    {
      ImGui::TreePush    ("");

      //if (! config.reshade.is_addon)
      {
        bool original = reshade_official;

        changed |=
          SK_ImGui_PlugInSelector (
            dll_ini, "ReShade", imp_path_reshade, imp_name_reshade, reshade_official, order,
              SK_IsInjected () ? SK_Import_LoadOrder::Early :
                                 SK_Import_LoadOrder::PlugIn );

        static bool compatibility = false;

        if (reshade_official)
        {
          if (changed && !original)
          {
            dll_ini->get_section (imp_name_reshade).add_key_value (L"Mode", L"Compatibility");
            config.utility.save_async ();
          }

          auto& mode =
            dll_ini->get_section (imp_name_reshade).get_cvalue (L"Mode");

          if (! mode._Equal (L"Normal"))
          {
            compatibility = true;
          }
        }

        if ((! config.reshade.is_addon) && (! GetModuleHandleW (imp_path_reshade)))
        {
          ImGui::SameLine ();

          if (ImGui::Button ("Load Now"))
          {
            HMODULE hModReShade =
              SK_ReShade_LoadDLL (imp_path_reshade, L"Compatibility");

            if (hModReShade != 0)
            {
              if (SK_ReShadeAddOn_Init (hModReShade))
              {
                //
              }
            }
          }

          if (ImGui::IsItemHovered ())
          {
            ImGui::SetTooltip (
              "If using a version of ReShade 6.0 or newer, you can "
              "hot-load ReShade without restarting the game."
            );
          }
        }

        ImGui::TreePush ("");

        if (ImGui::Checkbox ("Compatibility Mode", &compatibility))
        {
          dll_ini->get_section (imp_name_reshade).get_value (L"Mode").assign (
            compatibility ? L"Compatibility" :
                            L"Normal"
          );

          if (! compatibility)
          {
            dll_ini->get_section (imp_name_reshade).get_value (L"When").assign (L"Early");
          }

          config.utility.save_async ();
        }

        if (ImGui::IsItemHovered ())
        {
          ImGui::BeginTooltip    ();
          ImGui::TextUnformatted ("Compatibility mode should be preferred unless you need a specific Add-On.");
          ImGui::Separator       ();
          ImGui::BulletText      ("Load Order is irrelevant in Compatibility mode.");
          ImGui::BulletText      ("Frame Generation games are more stable in Compatibility mode.");
          ImGui::BulletText      ("Some Add-Ons (i.e. RenoDX, REST, Depth Buffer) are unsupported in Compatibility mode.");
          ImGui::EndTooltip      ();
        }

        ImGui::SameLine    ();
        ImGui::SeparatorEx (ImGuiSeparatorFlags_Vertical);
        ImGui::SameLine    ();
      }

      if (! config.reshade.is_addon)
      {
        static std::set <SK_ConfigSerializedKeybind *>
          keybinds = {
            &config.reshade.inject_reshade_keybind,
            //&config.reshade.toggle_overlay_keybind,
          };

        ImGui::BeginGroup ();
        ImGui::BeginGroup ();
        for ( auto& keybind : keybinds )
        {
          ImGui::Text
          ( "%s:  ",keybind->bind_name );
        }
        ImGui::EndGroup   ();
        ImGui::SameLine   ();
        ImGui::BeginGroup ();
        for ( auto& keybind : keybinds )
        {Keybinding(keybind,  keybind->param);}
        ImGui::EndGroup   ();
        ImGui::EndGroup   ();
      }

      else if (ImGui::Button ("Browse ReShade Config / Logs"))
      {
        std::wstring reshade_profile_path =
          std::wstring (SK_GetConfigPath ()) + LR"(\ReShade)";

        if (config.reshade.has_local_ini)
        {
          wchar_t                        wszWorkingDir [MAX_PATH + 2] = { };
          GetCurrentDirectory (MAX_PATH, wszWorkingDir);

          reshade_profile_path = wszWorkingDir;
        }

        SK_Util_ExplorePath (reshade_profile_path.c_str ());
      }

      if (config.reshade.has_local_ini)
      {
        ImGui::BeginGroup  ( );
        ImGui::TextColored ( ImVec4 (1.f, 1.f, 0.0f, 1.f), "%s",
                               ICON_FA_EXCLAMATION_TRIANGLE " NOTE: " );
        ImGui::SameLine    ( );
        ImGui::TextColored ( ImColor::HSV (.15f, .8f, .9f), "%s",
                               "There is a ReShade.ini file in the game's directory." );
        ImGui::EndGroup    ( );
        
        if (ImGui::IsItemHovered ())
        {
          ImGui::BeginTooltip    ();
          ImGui::TextUnformatted ("All ReShade Config, Logs and Presets will use the game's install directory");
          ImGui::Separator       ();
          ImGui::BulletText      ("Global config defaults/masters (Global/ReShade/{default_|master_}ReShade.ini) will not work");
          ImGui::BulletText      ("Delete local ReShade.ini file to opt-in to SK managed configuration");
          ImGui::EndTooltip      ();
        }
      }

      ImGui::TreePop     (  );
      ImGui::TreePop     (  );
    }
    ImGui::PopStyleColor ( 3);

#if 0
    if (SK_IsInjected () || StrStrIW (SK_GetModuleName (SK_GetDLL ()).c_str (), L"dxgi.dll")     ||
                            StrStrIW (SK_GetModuleName (SK_GetDLL ()).c_str (), L"d3d11.dll")    ||
                            StrStrIW (SK_GetModuleName (SK_GetDLL ()).c_str (), L"d3d9.dll")     ||
                            StrStrIW (SK_GetModuleName (SK_GetDLL ()).c_str (), L"OpenGL32.dll") ||
                            StrStrIW (SK_GetModuleName (SK_GetDLL ()).c_str (), L"dinput8.dll"))
    {
      ImGui::PushStyleColor (ImGuiCol_Header,        ImVec4 (0.02f, 0.68f, 0.90f, 0.45f));
      ImGui::PushStyleColor (ImGuiCol_HeaderHovered, ImVec4 (0.07f, 0.72f, 0.90f, 0.80f));
      ImGui::PushStyleColor (ImGuiCol_HeaderActive,  ImVec4 (0.14f, 0.78f, 0.87f, 0.80f));

      const bool unofficial =
        ImGui::CollapsingHeader ("Unofficial");

      ImGui::PushStyleColor (ImGuiCol_Text, (ImVec4&&)ImColor::HSV (.247f, .95f, .98f));
      ImGui::SameLine       ();
      ImGui::Text           ("           Customized for Special K");
      ImGui::PopStyleColor  ();

      if (unofficial)
      {
        ImGui::TreePush    ("");
        changed |=
            SK_ImGui_PlugInSelector (dll_ini, "ReShade (Deprecated!!)", imp_path_reshade_ex, imp_name_reshade_ex, reshade_unofficial, order_ex);
        ImGui::TreePop     (  );
      }
      ImGui::PopStyleColor ( 3);
    }
#endif

    struct import_s {
      wchar_t             path     [MAX_PATH + 2] = { };
      wchar_t             ini_name [64]           = L"Import.";
      std::string         label                   = "";
      std::string         version                 = "";
      SK_Import_LoadOrder order                   = SK_Import_LoadOrder::Undefined;
      bool                enabled                 = true;
      bool                loaded                  = false;
      std::wstring        mode                    = L"";
    };

    static ImGui::FileBrowser                          fileDialog (ImGuiFileBrowserFlags_MultipleSelection);
    static std::unordered_map <std::wstring, import_s> plugins;
    static bool                                        plugins_init = false;

    if (! std::exchange (plugins_init, true))
    {
      auto& sections =
        dll_ini->get_sections ();

      for (auto &[name, section] : sections)
      {
        if (StrStrIW (name.c_str (), L"Import."))
        {
          if (! ( name._Equal (imp_name_reshade) ||
                  name._Equal (imp_name_reshade_ex) ))
          {
            import_s import;

            if (     section.get_value (L"When") == L"Early")
              import.order = SK_Import_LoadOrder::Early;
            else if (section.get_value (L"When") == L"Lazy")
              import.order = SK_Import_LoadOrder::Lazy;
            else
              import.order = SK_Import_LoadOrder::PlugIn;

            wcsncpy_s (import.path,     section.get_value (L"Filename").c_str (), MAX_PATH);
            wcsncpy_s (import.ini_name, name.c_str (),                                  64);

            import.label =
              SK_WideCharToUTF8 (
                wcsrchr (import.ini_name, L'.') + 1
              );

            import.loaded =
              SK_GetModuleHandleW (import.path) != nullptr;

            auto wide_ver_str =
              SK_GetDLLVersionStr (import.path);

            // If DLL has no version, GetDLLVersionStr returns N/A
            if (! wide_ver_str._Equal (L"N/A"))
            {
              import.version =
                SK_WideCharToUTF8 (wide_ver_str);
            }

            // nb: was emplace actually intended?
            plugins.try_emplace ( import.ini_name,
                                  import );
          }
        }
      }
    }

    ImGui::Separator ();

    if (ImGui::Button ("Add Plug-In"))
    {
      fileDialog.SetTitle       ("Select a Plug-In DLL");
      fileDialog.SetTypeFilters (  { ".dll", ".asi",
                                     ".addon",
              SK_RunLHIfBitness (64, ".addon64"    ,
                                     ".addon32") } );
      fileDialog.Open ();
    }

    fileDialog.Display ();

    if (fileDialog.HasSelected ())
    {
      const auto &selections =
        fileDialog.GetMultiSelected ();

      for ( const auto& selected : selections )
      {
        import_s   import;
        wcsncpy_s (import.path, selected.c_str (), MAX_PATH);

        PathStripPathW       (import.path);
        PathRemoveExtensionW (import.path);

        import.label =
          SK_WideCharToUTF8 (import.path);

        wcscat_s  (import.ini_name, 64, import.path);
        wcsncpy_s (import.path,       selected.c_str (), MAX_PATH);

        auto wide_ver_str =
          SK_GetDLLVersionStr (import.path);

        // If DLL has no version, GetDLLVersionStr returns N/A
        if (! wide_ver_str._Equal (L"N/A"))
        {
          import.version =
            SK_WideCharToUTF8 (wide_ver_str);
        }

        // nb: was emplace actually intended?
        plugins.try_emplace ( import.ini_name,
                              import );

        SK_ImGui_SavePlugInPreference ( dll_ini,
                                            import.enabled, import.ini_name,
                             L"ThirdParty", import.order,   import.path,
                                                            import.mode.c_str () );
      }

      fileDialog.ClearSelected ();
    }

    ImGui::SameLine   ();
    ImGui::BeginGroup ();

    for ( auto& [name, import] : plugins )
    {
      ImGui::BeginGroup ();

      bool clicked =
        SK_ImGui_PlugInSelector ( dll_ini,
                                      import.label,    import.path,
                                      import.ini_name, import.enabled,
                                      import.order );

      ImGui::EndGroup ();

      if (ImGui::IsItemHovered () && (! import.version.empty ()))
        ImGui::SetTooltip ( "%hs",      import.version.c_str () );

      if (clicked)
      {
        SK_ImGui_SavePlugInPreference ( dll_ini,
                                          import.enabled, import.ini_name,
                           L"ThirdParty", import.order,   import.path,
                                                          import.mode.c_str () );
      }
    }

    ImGui::EndGroup ();

    ImGui::SameLine   ();
    ImGui::BeginGroup ();

    for ( auto& [name, import] : plugins )
    {
      ImGui::PushID (import.label.c_str ());

      if (! import.loaded)
      {
        if (ImGui::Button ("Load DLL"))
        {
          if (SK_LoadLibraryW (import.path) != nullptr)
          {
            import.loaded = true;
          }
        }
      }

      else
      {
        if (ImGui::Button ("Unload DLL (Risky)"))
        {
          if ( SK_FreeLibrary (
                 SK_GetModuleHandleW (import.path) )
             )
          {
            import.loaded = false;
          }
        }
      }
      ImGui::PopID ();
    }
    ImGui::EndGroup  ();

    SK_ImGui_PlugInDisclaimer ();

    if (changed)
    {
      if (reshade_unofficial)
        reshade_official = false;

      if (reshade_official)
        reshade_unofficial = false;

      SK_ImGui_SavePlugInPreference (dll_ini, reshade_official,   imp_name_reshade,    L"ThirdParty", order,    imp_path_reshade   , dll_ini->get_section (imp_name_reshade   ).get_cvalue (L"Mode").c_str ());
      SK_ImGui_SavePlugInPreference (dll_ini, reshade_unofficial, imp_name_reshade_ex, L"Unofficial", order_ex, imp_path_reshade_ex, dll_ini->get_section (imp_name_reshade_ex).get_cvalue (L"Mode").c_str ());

      if (reshade_official)
      {
        ///// Non-Unity engines benefit from a small (0 ms) injection delay
        ///if (config.system.global_inject_delay < 0.001f)
        ///{   config.system.global_inject_delay = 0.001f;
        ///
        ///  if (bUnity)
        ///  {
        ///    SK_ImGui_Warning (
        ///      L"NOTE: This is unlikely to work in a Unity Engine game, a local version of ReShade may be necessary."
        ///    );
        ///  }
        ///}

        // Remove hook cache records when setting up a plug-in
        dll_ini->get_section (L"DXGI.Hooks").set_name  (L"Invalid.Section.DoNotFlush");
        dll_ini->get_section (L"D3D11.Hooks").set_name (L"Invalid.Section.DoNotFlush");

        config.utility.save_async ();
      }
    }

    ImGui::TreePop ();

    return true;
  }

  return false;
}