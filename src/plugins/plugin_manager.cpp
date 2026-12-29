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
#include <SpecialK/plugin/plugin_manager.h>
#include <SpecialK/plugin/plugin_update.h>

#include <json/json.hpp>

#include <filesystem>
#include <fstream>
#include <atomic>
#include <mutex>

#ifdef  __SK_SUBSYSTEM__
#undef  __SK_SUBSYSTEM__
#endif
#define __SK_SUBSYSTEM__ L"PlugInMgr"

extern bool SK_Import_HasPlugIn (const wchar_t* wszFileName);

namespace fs = std::filesystem;

namespace
{
  struct manager_s
  {
    // Recursive: a plug-in's init can ask for its own folder (get_path)
    std::recursive_mutex            lock;
    bool                            found = false;
    std::vector <SK_ManagedPlugIn>  plugins;

    // Installs that ask or download, left while Special K's DLL started: for the late stage
    bool                            installs_left = false;

    // The last stage loaded, -1 before the first: some stages are asked for often
    std::atomic <int>               stage_done = -1;

    // Special K's catalog for this game, and catalog installs under way or done (by name)
    std::vector <SK_ManagedPlugIn>  catalog;
    bool                            catalog_checked = false; // against the plug-ins found, once
    std::map <std::wstring, std::wstring>
                                    catalog_status;

    // Folders of "auto_install": "live" plug-ins installed in the background, to load
    //   at the end of a frame (under lock)
    std::vector <std::wstring>      live_installs;
    std::atomic <bool>              live_install_pending = false;

    // Live reload: names asked for (under lock), and when development DLLs were last looked at
    std::vector <std::wstring>      reload_queue;
    std::atomic <bool>              reload_pending = false;
    DWORD                           last_watch     = 0;
    std::map <std::wstring, fs::file_time_type>
                                    dev_dll_times; // by dll_path, as last loaded
  };

  manager_s& manager (void)
  {
    static manager_s m;
    return m;
  }

  const wchar_t* this_arch (void)
  {
    return SK_RunLHIfBitness (64, L"x64", L"x86");
  }

  std::wstring settings_section (const std::wstring& name)
  {
    return L"PlugIn." + name;
  }

  bool valid_name (const std::wstring& name)
  {
    if (name.empty () || name.length () > 64)
      return false;

    for (const wchar_t ch : name)
    {
      if (! (iswalnum (ch) || ch == L'_' || ch == L'-' || ch == L'.'))
        return false;
    }

    return true;
  }

  std::wstring json_string (const nlohmann::json& obj, const char* key)
  {
    const auto it = obj.find (key);

    if (it == obj.end () || ! it->is_string ())
      return L"";

    return SK_UTF8ToWideChar (it->get <std::string> ()).c_str ();
  }

  // The DLL's machine type from its PE header; 0 when the file is not a PE image
  WORD pe_machine (const std::wstring& path)
  {
    std::ifstream f (path, std::ios::binary);

    IMAGE_DOS_HEADER dos = { };

    if (! f.read (reinterpret_cast <char *> (&dos), sizeof (dos)) || dos.e_magic != IMAGE_DOS_SIGNATURE)
      return 0;

    DWORD            sig  = 0;
    IMAGE_FILE_HEADER file = { };

    f.seekg (dos.e_lfanew);

    if (! f.read (reinterpret_cast <char *> (&sig),  sizeof (sig)) || sig != IMAGE_NT_SIGNATURE ||
        ! f.read (reinterpret_cast <char *> (&file), sizeof (file)))
      return 0;

    return file.Machine;
  }

  bool parse_manifest ( const nlohmann::json& j, const fs::path& folder, SK_PlugInFolder kind,
                        SK_ManagedPlugIn& p, std::wstring& error );

  bool read_manifest ( const fs::path& folder, SK_PlugInFolder kind,
                       SK_ManagedPlugIn& p, std::wstring& error )
  {
    std::ifstream f (folder / L"plugin.json", std::ios::binary);

    if (! f)
    {
      error = L"plugin.json cannot be read";
      return false;
    }

    return
      parse_manifest (nlohmann::json::parse (f, nullptr, false), folder, kind, p, error);
  }

  bool parse_manifest ( const nlohmann::json& j, const fs::path& folder, SK_PlugInFolder kind,
                        SK_ManagedPlugIn& p, std::wstring& error )
  {
    if (j.is_discarded () || ! j.is_object ())
    {
      error = L"plugin.json is not a JSON object";
      return false;
    }

    p.kind   = kind;
    p.folder = folder.wstring ();
    p.name   = json_string (j, "name");

    if (! valid_name (p.name))
    {
      error = L"plugin.json has no valid name (letters, digits, _ - . only)";
      return false;
    }

    p.title     = json_string (j, "title");
    p.publisher = json_string (j, "publisher");

    if (p.title.empty ())
        p.title = p.name;

    // "dll": one name, or one per architecture
    if (const auto dll = j.find ("dll"); dll != j.end ())
    {
      if (dll->is_string ())
        p.dll = SK_UTF8ToWideChar (dll->get <std::string> ()).c_str ();

      else if (dll->is_object ())
        p.dll = json_string (*dll, SK_WideCharToUTF8 (this_arch ()).c_str ());
    }

    if (const auto scope = json_string (j, "scope"); ! scope.empty ())
      p.game_scope = (_wcsicmp (scope.c_str (), L"game") == 0);

    if (const auto games = j.find ("games"); games != j.end () && games->is_array ())
    {
      for (const auto& game : *games)
      {
        if (game.is_object ())
          p.games.push_back ({ json_string (game, "platform"), json_string (game, "id") });
      }
    }

    if (const auto stage = json_string (j, "load_stage"); ! stage.empty ())
    {
      if      (_wcsicmp (stage.c_str (), L"boot")  == 0) p.stage = SK_PlugInStage::Boot;
      else if (_wcsicmp (stage.c_str (), L"early") == 0) p.stage = SK_PlugInStage::Early;
      else if (_wcsicmp (stage.c_str (), L"late")  == 0) p.stage = SK_PlugInStage::Late;
      else
      {
        error = L"plugin.json has an unknown load_stage";
        return false;
      }
    }

    if (const auto api = j.find ("api"); api != j.end () && api->is_object ())
    {
      if (const auto major = api->find ("major");     major != api->end () && major->is_number_unsigned ())
        p.api_major = major->get <uint32_t> ();
      if (const auto minor = api->find ("min_minor"); minor != api->end () && minor->is_number_unsigned ())
        p.api_minor = minor->get <uint32_t> ();
    }

    if (const auto live = j.find ("live_reload"); live != j.end () && live->is_boolean ())
      p.live_reload = live->get <bool> ();

    if (const auto safe = j.find ("loader_lock_safe"); safe != j.end () && safe->is_boolean ())
      p.loader_lock_safe = safe->get <bool> ();

    p.manifest_version = json_string (j, "version");

    if (const auto build = j.find ("build"); build != j.end () && build->is_number_integer ())
      p.build = build->get <int> ();

    if (const auto update = j.find ("update"); update != j.end () && update->is_object ())
    {
      p.update_url  = json_string (*update, "manifest");
      p.signing_key = json_string (*update, "signing_key");
    }

    if (const auto install = json_string (j, "auto_install"); ! install.empty ())
    {
      if      (_wcsicmp (install.c_str (), L"boot")       == 0) p.auto_install = SK_PlugInAutoInstall::Boot;
      else if (_wcsicmp (install.c_str (), L"live")       == 0) p.auto_install = SK_PlugInAutoInstall::Live;
      else if (_wcsicmp (install.c_str (), L"next_start") == 0) p.auto_install = SK_PlugInAutoInstall::NextStart;
      else
      {
        error = L"plugin.json has an unknown auto_install";
        return false;
      }
    }

    return true;
  }

  // Adds the plug-in in folder (holding plugin.json) unless this folder was found already
  void add_folder (manager_s& m, const fs::path& folder, SK_PlugInFolder kind)
  {
    std::error_code ec;

    if (! fs::is_regular_file (folder / L"plugin.json", ec))
      return;

    const fs::path canonical =
      fs::weakly_canonical (folder, ec);

    for (const auto& p : m.plugins)
    {
      if (_wcsicmp (fs::weakly_canonical (p.folder, ec).c_str (), canonical.c_str ()) == 0)
        return;
    }

    SK_ManagedPlugIn p;
    std::wstring     error;

    if (! read_manifest (canonical, kind, p, error))
    {
      SK_LOGs0 ( __SK_SUBSYSTEM__, L"Skipping %ws: %ws",
                   SK_StripUserNameFromPathW (std::wstring (canonical.wstring ()).data ()),
                   error.c_str () );
      return;
    }

    m.plugins.push_back (std::move (p));
  }

  // Each subfolder of parent that holds a plugin.json
  void scan_parent (manager_s& m, const fs::path& parent, SK_PlugInFolder kind)
  {
    std::error_code ec;

    if (! fs::is_directory (parent, ec))
      return;

    for (const auto& entry : fs::directory_iterator (parent, ec))
    {
      if (entry.is_directory (ec))
        add_folder (m, entry.path (), kind);
    }
  }

  bool setting_enabled (const SK_ManagedPlugIn& p)
  {
    auto ini = SK_GetDLLConfig ();

    const std::wstring section =
      settings_section (p.name);

    if (ini != nullptr && ini->contains_section (section.c_str ()))
    {
      auto& sec = ini->get_section (section.c_str ());

      if (sec.contains_key (L"Enable"))
      {
        const std::wstring& value =
          sec.get_value (L"Enable");

        return (_wcsicmp (value.c_str (), L"true") == 0 || value == L"1");
      }
    }

    // Installed for this game (or a development build): on; installed for every game: off
    return p.kind != SK_PlugInFolder::Global;
  }

  // Whether the plug-in at m.plugins [i] can load, and its settings
  void settle (manager_s& m, size_t i)
  {
    auto& p = m.plugins [i];

    p.enabled = setting_enabled (p);

    if (! p.dll.empty ())
    {
      p.dll_path = (fs::path (p.folder) / p.dll).wstring ();

      if (PathFileExistsW (p.dll_path.c_str ()))
        p.version = SK_GetDLLVersionStr (p.dll_path.c_str ());
    }

    for (size_t j = 0; j < i; ++j)
    {
      if (_wcsicmp (m.plugins [j].name.c_str (), p.name.c_str ()) == 0)
      {
        p.status = SK_PlugInStatus::Duplicate;
        p.detail = L"Loads from " + m.plugins [j].folder + L" instead";
        break;
      }
    }

    if (p.status == SK_PlugInStatus::Duplicate)
      return;

    const WORD machine_wanted =
      SK_RunLHIfBitness (64, IMAGE_FILE_MACHINE_AMD64, IMAGE_FILE_MACHINE_I386);

    if (p.dll.empty ())
    {
      p.status = SK_PlugInStatus::Unavailable;
      p.detail = std::wstring (L"No ") + this_arch () + L" DLL";
    }

    else if (! PathFileExistsW (p.dll_path.c_str ()))
    {
      p.status = SK_PlugInStatus::Unavailable;
      p.detail = p.dll + L" is missing";
    }

    else if (pe_machine (p.dll_path) != machine_wanted)
    {
      p.status = SK_PlugInStatus::Unavailable;
      p.detail = p.dll + L" is not an " + this_arch () + L" DLL";
    }

    else if (p.api_major != SK_PLUGIN_API_MAJOR || p.api_minor > SK_PLUGIN_API_MINOR)
    {
      p.status = SK_PlugInStatus::Incompatible;
      p.detail = SK_FormatStringW ( L"Needs plug-in API %u.%u; Special K has %u.%u",
                                      p.api_major, p.api_minor,
                                        SK_PLUGIN_API_MAJOR, SK_PLUGIN_API_MINOR );
    }

    else if (! p.enabled)
    {
      p.status = SK_PlugInStatus::Disabled;
    }

    else if (SK_Import_HasPlugIn (PathFindFileNameW (p.dll.c_str ())))
    {
      p.status = SK_PlugInStatus::Imported;
      p.detail = L"An [Import.*] entry loads " + std::wstring (PathFindFileNameW (p.dll.c_str ()));
    }
  }

  void log_found (const SK_ManagedPlugIn& p)
  {
    std::wstring folder = p.folder;

    SK_LOGs0 ( __SK_SUBSYSTEM__, L"Found %ws (%hs, %hs stage) in %ws: %hs%ws%ws",
                 p.name.c_str (),
                 SK_PlugInManager_FolderName (p.kind),
                 SK_PlugInManager_StageName  (p.stage),
                 SK_StripUserNameFromPathW   (folder.data ()),
                 SK_PlugInManager_StatusName (p.status),
                 p.detail.empty () ? L"" : L"; ", p.detail.c_str () );

    if (p.game_scope && p.kind == SK_PlugInFolder::Global)
    {
      SK_LOGs0 ( __SK_SUBSYSTEM__, L" * %ws is made for one game but is installed for every game",
                   p.name.c_str () );
    }
  }

  // log: false when the caller logs what it keeps
  void find_plugins (manager_s& m, bool log = true)
  {
    for (const auto& folder : SK_PlugInManager_DevFolders ())
      add_folder (m, folder, SK_PlugInFolder::Development);

    scan_parent (m, fs::path (SK_GetConfigPath ())  / L"PlugIns",               SK_PlugInFolder::Game);
    scan_parent (m, fs::path (SK_GetInstallPath ()) / LR"(PlugIns\ThirdParty)", SK_PlugInFolder::Global);

    // Most specific first, then in the order found
    std::stable_sort ( m.plugins.begin (), m.plugins.end (),
      [] (const SK_ManagedPlugIn& a, const SK_ManagedPlugIn& b) { return a.kind < b.kind; } );

    for (size_t i = 0; i < m.plugins.size (); ++i)
      settle (m, i);

    if (log)
    {
      for (const auto& p : m.plugins)
        log_found (p);
    }
  }

  bool read_file (const std::wstring& path, std::vector <char>& data)
  {
    std::ifstream f (path, std::ios::binary | std::ios::ate);

    if (! f)
      return false;

    data.resize (static_cast <size_t> (f.tellg ()));
    f.seekg     (0);

    return data.empty () || f.read (data.data (), data.size ()).good ();
  }

  // Copies the DLL (and its PDB) to %TEMP%\SK\PlugIns\<name>.<gen>.<crc>\, so the
  //   original can be rebuilt or updated while the game runs
  bool make_shadow_copy ( const SK_ManagedPlugIn& p, uint32_t gen,
                          std::wstring& shadow, std::wstring& error )
  {
    std::vector <char> data;

    if (! read_file (p.dll_path, data))
    {
      error = L"Cannot read " + p.dll;
      return false;
    }

    const uint32_t crc =
      data.empty () ? 0 : crc32c (0, data.data (), data.size ());

    wchar_t wszTemp [MAX_PATH + 2] = { };
    GetTempPathW (MAX_PATH, wszTemp);

    const fs::path root =
      fs::path (wszTemp) / LR"(SK\PlugIns)";

    const fs::path dir =
      root / SK_FormatStringW (L"%ws.%u.%08x", p.name.c_str (), gen, crc);

    const fs::path dll =
      dir / fs::path (p.dll).filename ();

    std::error_code ec;
    fs::create_directories (dir, ec);

    // Another process of this game may have made (and loaded) the same copy
    std::vector <char> existing;

    const bool reuse =
      read_file (dll.wstring (), existing) && existing == data;

    if (! reuse)
    {
      std::ofstream out (dll, std::ios::binary | std::ios::trunc);

      if (! (out && out.write (data.data (), data.size ()).good ()))
      {
        error = L"Cannot write " + dll.wstring ();
        return false;
      }
    }

    // The debugger looks for the PDB by its original name, next to the module
    const fs::path pdb =
      fs::path (p.dll_path).replace_extension (L".pdb");

    if (fs::is_regular_file (pdb, ec))
    {
      const fs::path pdb_copy =
        dir / pdb.filename ();

      if (! (fs::is_regular_file (pdb_copy, ec) && fs::file_size (pdb_copy, ec) == fs::file_size (pdb, ec)))
        fs::copy_file (pdb, pdb_copy, fs::copy_options::overwrite_existing, ec);
    }

    shadow = dll.wstring ();

    return true;
  }

  // Removes this plug-in's older copies; a copy still loaded by a game is in use and stays
  void remove_old_copies (const SK_ManagedPlugIn& p)
  {
    wchar_t wszTemp [MAX_PATH + 2] = { };
    GetTempPathW (MAX_PATH, wszTemp);

    const fs::path root =
      fs::path (wszTemp) / LR"(SK\PlugIns)";

    const fs::path current =
      fs::path (p.shadow_path).parent_path ();

    const std::wstring prefix = p.name + L".";

    std::error_code ec;

    for (const auto& entry : fs::directory_iterator (root, ec))
    {
      const std::wstring folder = entry.path ().filename ().wstring ();

      if (_wcsnicmp (folder.c_str (), prefix.c_str (), prefix.length ()) != 0 ||
          _wcsicmp  (entry.path ().c_str (), current.c_str ()) == 0)
        continue;

      // The DLL first: deleting a loaded one fails, and its folder then stays whole
      if (DeleteFileW ((entry.path () / fs::path (p.dll).filename ()).c_str ()) ||
          GetLastError () == ERROR_FILE_NOT_FOUND)
      {
        fs::remove_all (entry.path (), ec);
      }
    }
  }

  HMODULE load_library (const std::wstring& shadow, const std::wstring& folder)
  {
    using AddDllDirectory_pfn    = DLL_DIRECTORY_COOKIE (WINAPI *)(PCWSTR);
    using RemoveDllDirectory_pfn = BOOL                 (WINAPI *)(DLL_DIRECTORY_COOKIE);

    static const auto AddDllDirectory_ = reinterpret_cast <AddDllDirectory_pfn> (
      GetProcAddress (GetModuleHandleW (L"kernel32.dll"), "AddDllDirectory"));
    static const auto RemoveDllDirectory_ = reinterpret_cast <RemoveDllDirectory_pfn> (
      GetProcAddress (GetModuleHandleW (L"kernel32.dll"), "RemoveDllDirectory"));

    // DLLs the plug-in ships next to it still load from its install folder
    if (AddDllDirectory_ != nullptr && RemoveDllDirectory_ != nullptr)
    {
      DLL_DIRECTORY_COOKIE cookie =
        AddDllDirectory_ (folder.c_str ());

      HMODULE hModule =
        LoadLibraryExW ( shadow.c_str (), nullptr,
                           LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS );

      const DWORD dwErr = GetLastError ();

      if (cookie != nullptr)
        RemoveDllDirectory_ (cookie);

      SetLastError (dwErr);

      return hModule;
    }

    return
      LoadLibraryExW (shadow.c_str (), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
  }

  void load (SK_ManagedPlugIn& p, uint32_t flags = SK_PLUGIN_INIT_BOOT)
  {
    std::wstring folder = p.folder;

    SK_LOGs0 ( __SK_SUBSYSTEM__, L"Loading %ws from %ws (%hs stage)...",
                 p.name.c_str (), SK_StripUserNameFromPathW (folder.data ()),
                 SK_PlugInManager_StageName (p.stage) );

    std::wstring error;

    if (! make_shadow_copy (p, 0, p.shadow_path, error))
    {
      p.status = SK_PlugInStatus::Failed;
      p.detail = error;

      SK_LOGs0 (__SK_SUBSYSTEM__, L" * Failed: %ws", error.c_str ());
      return;
    }

    HMODULE hModule =
      load_library (p.shadow_path, p.folder);

    if (hModule == nullptr)
    {
      _com_error err (HRESULT_FROM_WIN32 (GetLastError ()));

      p.status = SK_PlugInStatus::Failed;
      p.detail = SK_FormatStringW (L"LoadLibrary failed: %ws", err.ErrorMessage ());

      SK_LOGs0 (__SK_SUBSYSTEM__, L" * Failed: %ws", p.detail.c_str ());
      return;
    }

    // Before init: a plug-in may ask for its folder while it starts
    p.hModule = hModule;

    // Cleared after the first frame; still set at the next launch, it flags the
    //   plug-in for the recovery check
    SK_PlugInUpdate_MarkStarting (p);

    if (! SK_PlugInAPI_InitModule (hModule, flags))
    {
      p.hModule = nullptr;
      p.status  = SK_PlugInStatus::Failed;
      p.detail  = L"The plug-in's init failed (see SpecialK64.log / SpecialK32.log)";

      FreeLibrary (hModule);
      return;
    }

    p.status = SK_PlugInStatus::Loaded;
    p.detail.clear ();

    remove_old_copies (p);

    std::error_code ec;
    manager ().dev_dll_times [p.dll_path] = fs::last_write_time (p.dll_path, ec);

    SK_ImGui_CreateNotification (
      "PlugIn.Load", SK_ImGui_Toast::Success,
        SK_WideCharToUTF8 (p.title).c_str (),
          "Special K Plug-In Loaded",
            5000, SK_ImGui_Toast::UseDuration |
                  SK_ImGui_Toast::ShowCaption |
                  SK_ImGui_Toast::ShowTitle );
  }
}

namespace
{
  bool installed (const manager_s& m, const std::wstring& name)
  {
    return
      std::any_of (m.plugins.begin (), m.plugins.end (),
        [&](const SK_ManagedPlugIn& p) { return _wcsicmp (p.name.c_str (), name.c_str ()) == 0; });
  }

  bool ini_false (const std::wstring& section, const wchar_t* key)
  {
    auto ini = SK_GetDLLConfig ();

    if (ini == nullptr || ! ini->contains_section (section.c_str ()))
      return false;

    auto& sec = ini->get_section (section.c_str ());

    if (! sec.contains_key (key))
      return false;

    const std::wstring& value =
      sec.get_value (key);

    return (_wcsicmp (value.c_str (), L"false") == 0 || value == L"0");
  }

  // [PlugIns] AutoInstall=false turns automatic installs off for the game, and
  //   [PlugIn.<name>] Enable=false for one plug-in
  bool auto_install_allowed (const SK_ManagedPlugIn& c)
  {
    return
      c.auto_install != SK_PlugInAutoInstall::None &&
      ! ini_false (L"PlugIns",                 L"AutoInstall") &&
      ! ini_false (settings_section (c.name),  L"Enable");
  }

  // With the manager's lock held: downloads and installs a catalog plug-in on a
  //   background thread. automatic: "auto_install" asked for it, not the control panel
  void install_in_background (manager_s& m, const SK_ManagedPlugIn& c, bool automatic)
  {
    // Under way or done; a failed install can be tried again
    if (const auto it = m.catalog_status.find (c.name); it != m.catalog_status.end () &&
          (it->second == L"Downloading..." || it->second.rfind (L"Installed", 0) == 0))
      return;

    m.catalog_status [c.name] = L"Downloading...";

    std::thread ( [c, automatic]
    {
      SetCurrentThreadDescription (L"[SK] Plug-In Catalog Install");

      std::wstring status;

      const bool ok =
        SK_PlugInUpdate_InstallInto (c, c.folder, status);

      const bool live =
        ok && automatic && c.live_reload && ( c.auto_install == SK_PlugInAutoInstall::Live ||
                                              c.auto_install == SK_PlugInAutoInstall::Boot );

      if (ok)
        status += live ? L"; loading it" : L"; it loads the next time the game starts";

      auto& m = manager ();
      std::scoped_lock lock (m.lock);

      m.catalog_status [c.name] = status;

      if (live)
      {
        m.live_installs.push_back (c.folder);
        m.live_install_pending.store (true);
      }

      else if (ok && automatic)
      {
        SK_ImGui_CreateNotification (
          "PlugIn.Install", SK_ImGui_Toast::Info,
            SK_FormatString ("%ws was installed; it loads the next time the game starts",
                               c.title.c_str ()).c_str (),
              "Special K Plug-In Installed",
                10000, SK_ImGui_Toast::UseDuration |
                       SK_ImGui_Toast::ShowCaption |
                       SK_ImGui_Toast::ShowTitle );
      }
    } ).detach ();
  }

  // Once the plug-ins were found: catalog plug-ins with "auto_install" that are missing
  //   install in the background (the game's start-up does not wait for a download)
  void auto_install (manager_s& m)
  {
    for (const auto& c : m.catalog)
    {
      if (installed (m, c.name) || c.auto_install == SK_PlugInAutoInstall::None)
        continue;

      if (! auto_install_allowed (c))
      {
        SK_LOGs0 (__SK_SUBSYSTEM__, L"%ws is not installed, and the game's settings turn its automatic install off", c.name.c_str ());
        continue;
      }

      SK_LOGs0 ( __SK_SUBSYSTEM__, L"%ws is not installed; installing it in the background (%ws)",
                   c.name.c_str (), c.auto_install != SK_PlugInAutoInstall::NextStart && c.live_reload ? L"loads when done"
                                                                                                      : L"loads at the next start" );

      install_in_background (m, c, true);
    }
  }

  // At the end of a frame, with the manager's lock held: "auto_install": "live" plug-ins
  //   that finished installing
  void load_live_installs (manager_s& m)
  {
    std::vector <std::wstring> folders;
    std::swap (folders, m.live_installs);
    m.live_install_pending.store (false);

    for (const auto& folder : folders)
    {
      const size_t count = m.plugins.size ();

      add_folder (m, folder, SK_PlugInFolder::Game);

      if (m.plugins.size () == count)
        continue;

      settle    (m, count);
      log_found (m.plugins [count]);

      auto& p = m.plugins [count];

      // Checked again from the installed plugin.json: the catalog's may be older
      if (p.status != SK_PlugInStatus::NotLoaded)
        continue;

      if (! p.live_reload)
      {
        p.detail = L"Loads the next time the game starts";
        continue;
      }

      load (p, SK_PLUGIN_INIT_BOOT | SK_PLUGIN_INIT_LATE);

      // Its first frame has passed
      if (p.status == SK_PlugInStatus::Loaded)
      {
        SK_PlugInUpdate_MarkWorking (p);

        // It would load before the first frame on any other start: what it changes as the
        //   game starts comes with the next one
        if (p.stage < SK_PlugInStage::Late)
        {
          SK_LOGs0 ( __SK_SUBSYSTEM__, L"%ws loaded into the running game; what it changes as "
                                       L"the game starts comes with the next start", p.name.c_str () );

          SK_ImGui_CreateNotification (
            "PlugIn.Install", SK_ImGui_Toast::Info,
              SK_FormatString ("%ws was installed and is running. Restart the game for all of "
                               "it: some of what it changes only takes effect as the game starts.",
                                 p.title.c_str ()).c_str (),
                "Special K Plug-In Installed",
                  20000, SK_ImGui_Toast::UseDuration |
                         SK_ImGui_Toast::ShowCaption |
                         SK_ImGui_Toast::ShowTitle );
        }
      }
    }
  }

  // At the end of a frame, with the manager's lock held
  void reload (manager_s& m, SK_ManagedPlugIn& p)
  {
    if (p.status != SK_PlugInStatus::Loaded || p.hModule == nullptr)
      return;

    if (! p.live_reload)
    {
      SK_LOGs0 (__SK_SUBSYSTEM__, L"%ws does not allow live reload; restart the game", p.name.c_str ());
      return;
    }

    // plugin.json as it is now (an update may have changed it)
    SK_ManagedPlugIn fresh;
    std::wstring     error;

    if (! read_manifest (p.folder, p.kind, fresh, error) || _wcsicmp (fresh.name.c_str (), p.name.c_str ()) != 0 ||
          fresh.api_major != SK_PLUGIN_API_MAJOR || fresh.api_minor > SK_PLUGIN_API_MINOR || ! fresh.live_reload)
    {
      SK_LOGs0 ( __SK_SUBSYSTEM__, L"Not reloading %ws: %ws", p.name.c_str (),
                   ! error.empty () ? error.c_str () : L"its plugin.json now names another plug-in, API or no live reload" );
      return;
    }

    if (fresh.dll.empty ())
    {
      SK_LOGs0 (__SK_SUBSYSTEM__, L"Not reloading %ws: plugin.json names no DLL for this architecture", p.name.c_str ());
      return;
    }

    fresh.dll_path = (fs::path (fresh.folder) / fresh.dll).wstring ();

    std::wstring shadow;

    if (! make_shadow_copy (fresh, p.generation + 1, shadow, error))
    {
      SK_LOGs0 (__SK_SUBSYSTEM__, L"Not reloading %ws: %ws", p.name.c_str (), error.c_str ());
      return;
    }

    SK_LOGs0 ( __SK_SUBSYSTEM__, L"Reloading %ws (generation %u)...",
                 p.name.c_str (), p.generation + 1 );

    // The old copy is not freed: see SK_PlugInManager_RequestReload
    SK_PlugInAPI_ShutdownModule (p.hModule, SK_UNLOAD_RELOAD);

    fresh.version     = SK_GetDLLVersionStr (fresh.dll_path.c_str ());
    fresh.kind        = p.kind;
    fresh.enabled     = p.enabled;
    fresh.generation  = p.generation + 1;
    fresh.shadow_path = shadow;
    fresh.status      = SK_PlugInStatus::NotLoaded;

    p = std::move (fresh);

    HMODULE hModule =
      load_library (p.shadow_path, p.folder);

    if (hModule == nullptr)
    {
      _com_error err (HRESULT_FROM_WIN32 (GetLastError ()));

      p.status = SK_PlugInStatus::Failed;
      p.detail = SK_FormatStringW (L"Reload: LoadLibrary failed: %ws", err.ErrorMessage ());

      SK_LOGs0 (__SK_SUBSYSTEM__, L" * Failed: %ws", p.detail.c_str ());
      return;
    }

    p.hModule = hModule;

    if (! SK_PlugInAPI_InitModule (hModule, SK_PLUGIN_INIT_RELOAD))
    {
      p.hModule = nullptr;
      p.status  = SK_PlugInStatus::Failed;
      p.detail  = L"The reloaded plug-in's init failed (see SpecialK64.log / SpecialK32.log)";

      SK_LOGs0 (__SK_SUBSYSTEM__, L" * Failed: %ws", p.detail.c_str ());
      return;
    }

    p.status = SK_PlugInStatus::Loaded;
    p.detail.clear ();

    std::error_code ec;
    m.dev_dll_times [p.dll_path] = fs::last_write_time (p.dll_path, ec);

    remove_old_copies (p);

    SK_ImGui_CreateNotification (
      "PlugIn.Load", SK_ImGui_Toast::Success,
        SK_WideCharToUTF8 (p.title).c_str (),
          "Special K Plug-In Reloaded",
            3000, SK_ImGui_Toast::UseDuration |
                  SK_ImGui_Toast::ShowCaption |
                  SK_ImGui_Toast::ShowTitle );
  }

  // A development plug-in's DLL was rebuilt: its time changed, and the linker is done
  //   with it (it can be opened for reading without sharing writes)
  bool rebuilt (manager_s& m, const SK_ManagedPlugIn& p)
  {
    std::error_code ec;

    const auto now = fs::last_write_time (p.dll_path, ec);

    if (ec || now == m.dev_dll_times [p.dll_path])
      return false;

    HANDLE hFile =
      CreateFileW ( p.dll_path.c_str (), GENERIC_READ, FILE_SHARE_READ, nullptr,
                      OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr );

    if (hFile == INVALID_HANDLE_VALUE)
      return false;

    CloseHandle (hFile);

    // Once per rebuild, whether the reload works or not
    m.dev_dll_times [p.dll_path] = now;

    return true;
  }
}

// PlugIn.Reload <name>
class SK_PlugInReloadCmd : public SK_ICommand
{
public:
  SK_ICommandResult execute (const char* szArgs) override
  {
    const std::wstring name =
      SK_UTF8ToWideChar (szArgs != nullptr ? szArgs : "");

    const bool queued =
      ! name.empty () && SK_PlugInManager_RequestReload (name);

    return
      SK_ICommandResult ( "PlugIn.Reload", szArgs,
                            queued ? "reloads at the end of this frame"
                                   : "no loaded plug-in by that name allows live reload",
                              queued );
  }

  int getNumArgs         (void) noexcept override { return 1; }
  int getNumOptionalArgs (void) noexcept override { return 0; }
  int getNumRequiredArgs (void) noexcept override { return 1; }
};

void
SK_PlugInManager_AddCatalogEntry (const char* plugin_json)
{
  auto& m = manager ();

  std::scoped_lock lock (m.lock);

  // It installs into the game's config folder
  const fs::path folder =
    fs::path (SK_GetConfigPath ()) / L"PlugIns";

  SK_ManagedPlugIn p;
  std::wstring     error;

  if (! parse_manifest (nlohmann::json::parse (plugin_json, nullptr, false), folder, SK_PlugInFolder::Game, p, error) ||
        p.update_url.empty ())
  {
    SK_LOGs0 (__SK_SUBSYSTEM__, L"Catalog entry skipped: %ws", error.empty () ? L"no update address" : error.c_str ());
    return;
  }

  p.folder = (folder / p.name).wstring ();
  p.status = SK_PlugInStatus::Available;
  p.detail = L"Not installed";

  m.catalog.push_back (std::move (p));
}

void
SK_PlugInManager_InstallFromCatalog (const std::wstring& name)
{
  auto& m = manager ();

  std::scoped_lock lock (m.lock);

  const auto it =
    std::find_if (m.catalog.begin (), m.catalog.end (),
      [&](const SK_ManagedPlugIn& c) { return _wcsicmp (c.name.c_str (), name.c_str ()) == 0; });

  if (it != m.catalog.end ())
    install_in_background (m, *it, false);
}

bool
SK_PlugInManager_RequestReload (const std::wstring& name)
{
  auto& m = manager ();

  std::scoped_lock lock (m.lock);

  for (const auto& p : m.plugins)
  {
    if (_wcsicmp (p.name.c_str (), name.c_str ()) == 0 && p.status == SK_PlugInStatus::Loaded)
    {
      if (! p.live_reload)
        return false;

      m.reload_queue.push_back (p.name);
      m.reload_pending.store (true);

      return true;
    }
  }

  return false;
}

void
SK_PlugInManager_EndFrame (void)
{
  auto& m = manager ();

  if (m.stage_done.load () < static_cast <int> (SK_PlugInStage::Late))
    return;

  // Development folders: once a second, when asked for
  const DWORD now = SK_timeGetTime ();

  const bool watch =
    now - m.last_watch >= 1000 && SK_PlugInManager_ReloadOnRebuild ();

  std::wstring live_update;

  if (now - m.last_watch >= 1000)
  {
    m.last_watch = now;
    SK_PlugInUpdate_TakeLiveUpdate (live_update);
  }

  if (! watch && live_update.empty () && ! m.reload_pending.load () && ! m.live_install_pending.load ())
    return;

  std::scoped_lock lock (m.lock);

  if (m.live_install_pending.load ())
    load_live_installs (m);

  std::vector <std::wstring> queue;
  std::swap (queue, m.reload_queue);
  m.reload_pending.store (false);

  for (auto& p : m.plugins)
  {
    if (p.status != SK_PlugInStatus::Loaded)
      continue;

    if (watch && p.kind == SK_PlugInFolder::Development && p.live_reload && rebuilt (m, p))
      queue.push_back (p.name);

    if (! live_update.empty () && _wcsicmp (p.folder.c_str (), live_update.c_str ()) == 0 &&
        SK_PlugInUpdate_ApplyStagedNow (p))
      queue.push_back (p.name);
  }

  for (auto& p : m.plugins)
  {
    for (const auto& name : queue)
    {
      if (_wcsicmp (p.name.c_str (), name.c_str ()) == 0)
      {
        reload (m, p);
        break;
      }
    }
  }
}

bool
SK_PlugInManager_ReloadOnRebuild (void)
{
  static bool  reload = false;
  static DWORD last   = 0;

  // The INI is read at most once a second
  if (const DWORD now = SK_timeGetTime (); now - last >= 1000 || last == 0)
  {
    last = now;

    auto ini = SK_GetDLLConfig ();

    reload =
      ini != nullptr && ini->contains_section (L"PlugIns") &&
      ini->get_section (L"PlugIns").contains_key (L"ReloadOnRebuild") &&
      SK_IsTrue (ini->get_section (L"PlugIns").get_value (L"ReloadOnRebuild").c_str ());
  }

  return reload;
}

void
SK_PlugInManager_SetReloadOnRebuild (bool reload)
{
  auto ini = SK_GetDLLConfig ();

  if (ini == nullptr)
    return;

  auto& sec = ini->get_section (L"PlugIns");

  if (! reload)
    sec.remove_key (L"ReloadOnRebuild");
  else if (sec.contains_key (L"ReloadOnRebuild"))
    sec.get_value (L"ReloadOnRebuild") = L"true";
  else
    sec.add_key_value (L"ReloadOnRebuild", L"true");

  ini->write ();
}

// At the game's first frame, before the late stage's plug-ins load (SK_FrameCallback, on the
//   thread that presents it, for every graphics API): the installs SK_PlugInManager_LoadBootAtStartup
//     left, as they ask or download. Special K's hooks are in by then, so nothing in the game's
//       start-up waits for them; the game's frame does, while a dialog is open. A plug-in installed
//         here loads now if it is a late-stage one; one of an earlier stage, and an update to one
//           that runs (from its copy), load when the game starts again (next_start: added to the
//             list once the late stage's plug-ins are loaded)
static void
SK_PlugInManager_FinishInstalls (manager_s& m, std::vector <SK_ManagedPlugIn>& next_start)
{
  SK_LOGs0 (__SK_SUBSYSTEM__, L"Installs that ask or download, at the game's first frame...");

  SK_PlugInUpdate_BeforeFind ();

  manager_s now;
  find_plugins (now, false);

  for (auto& p : now.plugins)
  {
    auto known =
      std::find_if ( m.plugins.begin (), m.plugins.end (),
        [&] (const SK_ManagedPlugIn& k) { return _wcsicmp (k.folder.c_str (), p.folder.c_str ()) == 0; } );

    if (known != m.plugins.end ())
    {
      // Not loaded yet (a late-stage one): it loads from its files as they are now
      if (known->status == SK_PlugInStatus::NotLoaded && p.status == SK_PlugInStatus::NotLoaded)
        *known = p;

      else if (known->status == SK_PlugInStatus::Loaded && p.version != known->version)
      {
        SK_LOGs0 ( __SK_SUBSYSTEM__, L"%ws was updated to %ws while %ws runs: it loads when the game starts again",
                     p.name.c_str (), p.version.c_str (), known->version.c_str () );
      }

      continue;
    }

    // The same name already found (a copy of it may run): one copy loads per start
    for (const auto& k : m.plugins)
    {
      if (_wcsicmp (k.name.c_str (), p.name.c_str ()) == 0 && k.status != SK_PlugInStatus::Duplicate)
      {
        p.status = SK_PlugInStatus::Duplicate;
        // More specific (Development < Game < Global): it wins from the next start on
        p.detail = p.kind < k.kind ? L"Installed while the copy in " + k.folder + L" is in use: loads instead when the game starts again"
                                   : L"Loads from " + k.folder + L" instead";
        break;
      }
    }

    // Its stage has passed
    if (p.status == SK_PlugInStatus::NotLoaded && p.stage < SK_PlugInStage::Late)
    {
      p.detail = L"Loads the next time the game starts";

      log_found (p);
      next_start.push_back (std::move (p));
      continue;
    }

    log_found (p);
    m.plugins.push_back (std::move (p));
  }
}

// The game's [PlugIns] LoadBootAtStartup (default true): false loads every boot-stage
//   plug-in on Special K's init thread, as before SK_PlugInManager_LoadBootAtStartup
static bool
SK_PlugInManager_BootAtStartupOn (void)
{
  auto ini = SK_GetDLLConfig ();

  return
    ini == nullptr || ! ini->contains_section (L"PlugIns") ||
    ! ini->get_section (L"PlugIns").contains_key (L"LoadBootAtStartup") ||
    SK_IsTrue (ini->get_section (L"PlugIns").get_value (L"LoadBootAtStartup").c_str ());
}

// The boot stage's plug-ins that say they can ("loader_lock_safe": true) load here,
//   before the game's code runs: their start-up patches are in before the game gets
//     there, and Special K's init thread no longer spends their start-up time before
//       its DXGI start-up while the game runs on. The others load at the boot stage on
//         Special K's init thread, as before: a plug-in whose init waits for another
//           thread (FAR 2.0.17 and older) would hang the game here.
//
// This runs under the loader lock: no window can show (a task dialog returns at once, as
//   if declined) and no thread can run. Signed updates install first, on this thread: they
//     ask nothing. What asks or downloads (a dropped package or pointer, an unsigned update,
//       a new signing key's notice) is left to SK_PlugInManager_FinishInstalls, at the game's
//         first frame. The check after a crash or a game update must come before its plug-in
//           loads and downloads fixes: then nothing loads here, and the boot stage on Special
//             K's init thread finds and loads every plug-in, as before
void
SK_PlugInManager_LoadBootAtStartup (void)
{
  auto& m = manager ();

  std::scoped_lock lock (m.lock);

  if (m.found)
    return;

  const bool left =
    SK_PlugInUpdate_BeforeFind (false);

  find_plugins (m);

  if (SK_PlugInUpdate_RecoveryPending (m.plugins))
  {
    m.plugins.clear ();

    SK_LOGs0 ( __SK_SUBSYSTEM__, L"A plug-in is checked after a crash or a game update: "
                                 L"plug-ins are found again and load on Special K's init thread" );
    return;
  }

  m.found = true;

  SK_GetCommandProcessor ()->AddCommand ("PlugIn.Reload", new SK_PlugInReloadCmd ());

  if (left)
  {
    m.installs_left = true;

    SK_LOGs0 ( __SK_SUBSYSTEM__, L"A plug-in install or update asks first or downloads: "
                                 L"at the game's first frame, before the late stage's plug-ins load" );
  }

  const bool early =
    SK_PlugInManager_BootAtStartupOn ();

  if (! early)
    SK_LOGs0 ( __SK_SUBSYSTEM__, L"[PlugIns] LoadBootAtStartup=false: boot-stage plug-ins "
                                 L"load on Special K's init thread" );

  // Told so: a plug-in's init must not wait for another thread here
  for (auto& p : m.plugins)
  {
    if (p.status != SK_PlugInStatus::NotLoaded || p.stage > SK_PlugInStage::Boot || ! early)
      continue;

    if (p.loader_lock_safe)
      load (p, SK_PLUGIN_INIT_BOOT | SK_PLUGIN_INIT_LOADER_LOCK);

    else
      SK_LOGs0 ( __SK_SUBSYSTEM__, L"%ws loads on Special K's init thread: its plugin.json "
                                   L"does not say \"loader_lock_safe\": true", p.name.c_str () );
  }
}

void
SK_PlugInManager_LoadStage (SK_PlugInStage stage)
{
  auto& m = manager ();

  if (m.stage_done.load () >= static_cast <int> (stage))
    return;

  std::scoped_lock lock (m.lock);

  if (! std::exchange (m.found, true))
  {
    SK_GetCommandProcessor ()->AddCommand ("PlugIn.Reload", new SK_PlugInReloadCmd ());

    // Dropped .skplugin files and staged updates install before anything is found
    SK_PlugInUpdate_BeforeFind ();

    find_plugins (m);

    // A plug-in flagged after a game patch or a crash: maybe updated (then found
    //   again), maybe held back for this session
    if (SK_PlugInUpdate_RecoveryCheck (m.plugins))
    {
      std::vector <SK_ManagedPlugIn> held;

      for (const auto& p : m.plugins)
      {
        if (p.status == SK_PlugInStatus::HeldBack)
          held.push_back (p);
      }

      m.plugins.clear ();
      find_plugins (m);

      for (auto& p : m.plugins)
      {
        for (const auto& h : held)
        {
          if (p.status == SK_PlugInStatus::NotLoaded && _wcsicmp (p.folder.c_str (), h.folder.c_str ()) == 0)
          {
            p.status = SK_PlugInStatus::HeldBack;
            p.detail = h.detail;
          }
        }
      }
    }
  }

  // Special K's catalog for this game, listed on its init thread before the boot stage:
  //   the plug-ins were found already, as Special K's DLL started or just above
  if (! m.catalog.empty () && ! std::exchange (m.catalog_checked, true))
  {
    for (const auto& c : m.catalog)
    {
      if (! installed (m, c.name) && c.auto_install == SK_PlugInAutoInstall::None)
        SK_LOGs0 (__SK_SUBSYSTEM__, L"%ws is not installed; the control panel offers it", c.name.c_str ());
    }

    auto_install (m);
  }

  std::vector <SK_ManagedPlugIn> next_start;

  if (stage == SK_PlugInStage::Late && std::exchange (m.installs_left, false))
    SK_PlugInManager_FinishInstalls (m, next_start);

  for (auto& p : m.plugins)
  {
    if (p.status == SK_PlugInStatus::NotLoaded && p.stage <= stage)
      load (p);
  }

  for (auto& p : next_start)
    m.plugins.push_back (std::move (p));

  // After the first frame: what loaded works with this game executable, and the
  //   background update check starts
  if (stage == SK_PlugInStage::Late && m.stage_done.load () < static_cast <int> (stage))
  {
    for (const auto& p : m.plugins)
    {
      if (p.status == SK_PlugInStatus::Loaded)
        SK_PlugInUpdate_MarkWorking (p);
    }

    SK_PlugInUpdate_StartBackgroundCheck (m.plugins);
  }

  if (m.stage_done.load () < static_cast <int> (stage))
      m.stage_done.store (static_cast <int> (stage));
}

void
SK_PlugInManager_Shutdown (void)
{
  auto& m = manager ();

  std::scoped_lock lock (m.lock);

  // Reverse load order
  for (auto p = m.plugins.rbegin (); p != m.plugins.rend (); ++p)
  {
    if (p->status != SK_PlugInStatus::Loaded || p->hModule == nullptr)
      continue;

    SK_PlugInAPI_ShutdownModule (p->hModule, SK_UNLOAD_EXIT);

    p->status = SK_PlugInStatus::NotLoaded;
  }
}

std::vector <SK_ManagedPlugIn>
SK_PlugInManager_List (void)
{
  auto& m = manager ();

  std::scoped_lock lock (m.lock);

  std::vector <SK_ManagedPlugIn> list = m.plugins;

  // Catalog plug-ins that have no installed copy
  for (const auto& c : m.catalog)
  {
    const bool installed =
      std::any_of (m.plugins.begin (), m.plugins.end (),
        [&](const SK_ManagedPlugIn& p) { return _wcsicmp (p.name.c_str (), c.name.c_str ()) == 0; });

    if (installed)
      continue;

    list.push_back (c);

    if (const auto it = m.catalog_status.find (c.name); it != m.catalog_status.end ())
      list.back ().detail = it->second;
  }

  return list;
}

void
SK_PlugInManager_SetEnabled (const std::wstring& name, bool enable)
{
  auto ini = SK_GetDLLConfig ();

  if (ini == nullptr || ! valid_name (name))
    return;

  ini->import (
    SK_FormatStringW ( L"[%ws]\nEnable=%ws\n\n",
                         settings_section (name).c_str (),
                           enable ? L"true" : L"false" ).c_str () );
  ini->write  ();

  auto& m = manager ();

  std::scoped_lock lock (m.lock);

  for (auto& p : m.plugins)
  {
    if (_wcsicmp (p.name.c_str (), name.c_str ()) == 0)
      p.enabled = enable;
  }
}

std::vector <std::wstring>
SK_PlugInManager_DevFolders (void)
{
  std::vector <std::wstring> folders;

  auto ini = SK_GetDLLConfig ();

  if (ini == nullptr || ! ini->contains_section (L"PlugIns"))
    return folders;

  auto& sec = ini->get_section (L"PlugIns");

  if (! sec.contains_key (L"DevFolders"))
    return folders;

  std::wstring list = sec.get_value (L"DevFolders");

  size_t start = 0;

  while (start <= list.length ())
  {
    size_t end = list.find (L';', start);

    if (end == std::wstring::npos)
        end = list.length ();

    std::wstring folder =
      list.substr (start, end - start);

    while (! folder.empty () && iswspace (folder.back  ())) folder.pop_back ();
    while (! folder.empty () && iswspace (folder.front ())) folder.erase (0, 1);

    if (! folder.empty ())
      folders.push_back (folder);

    start = end + 1;
  }

  return folders;
}

void
SK_PlugInManager_SetDevFolders (const std::vector <std::wstring>& folders)
{
  auto ini = SK_GetDLLConfig ();

  if (ini == nullptr)
    return;

  std::wstring list;

  for (const auto& folder : folders)
  {
    if (! list.empty ())
      list += L";";

    list += folder;
  }

  auto& sec = ini->get_section (L"PlugIns");

  if (list.empty ())
    sec.remove_key (L"DevFolders");
  else if (sec.contains_key (L"DevFolders"))
    sec.get_value (L"DevFolders") = list;
  else
    sec.add_key_value (L"DevFolders", list);

  ini->write ();
}

bool
SK_PlugInManager_HasDLL (const wchar_t* wszFileName)
{
  if (wszFileName == nullptr)
    return false;

  auto& m = manager ();

  std::scoped_lock lock (m.lock);

  for (const auto& p : m.plugins)
  {
    const bool loads =
      p.status == SK_PlugInStatus::Loaded || p.status == SK_PlugInStatus::NotLoaded;

    if (loads && _wcsicmp (PathFindFileNameW (p.dll.c_str ()), wszFileName) == 0)
      return true;
  }

  return false;
}

bool
SK_PlugInManager_GetFolder (HMODULE hModule, std::wstring& folder)
{
  if (hModule == nullptr)
    return false;

  auto& m = manager ();

  std::scoped_lock lock (m.lock);

  for (const auto& p : m.plugins)
  {
    if (p.hModule == hModule)
    {
      folder = p.folder;
      return true;
    }
  }

  return false;
}

bool
SK_PlugInManager_GetName (HMODULE hModule, std::wstring& name)
{
  if (hModule == nullptr)
    return false;

  auto& m = manager ();

  std::scoped_lock lock (m.lock);

  for (const auto& p : m.plugins)
  {
    if (p.hModule == hModule)
    {
      name = p.name;
      return true;
    }
  }

  return false;
}

bool
SK_PlugInManager_ValidName (const std::wstring& name)
{
  return valid_name (name);
}

const char*
SK_PlugInManager_StatusName (SK_PlugInStatus status)
{
  switch (status)
  {
    case SK_PlugInStatus::NotLoaded:    return "Not loaded yet";
    case SK_PlugInStatus::Loaded:       return "Loaded";
    case SK_PlugInStatus::Disabled:     return "Off";
    case SK_PlugInStatus::Duplicate:    return "Duplicate";
    case SK_PlugInStatus::Imported:     return "Imported";
    case SK_PlugInStatus::Unavailable:  return "Unavailable";
    case SK_PlugInStatus::Incompatible: return "Incompatible";
    case SK_PlugInStatus::HeldBack:     return "Held back";
    case SK_PlugInStatus::Available:    return "Available";
    case SK_PlugInStatus::Failed:       return "Failed";
  }

  return "?";
}

const char*
SK_PlugInManager_StageName (SK_PlugInStage stage)
{
  switch (stage)
  {
    case SK_PlugInStage::Boot:  return "boot";
    case SK_PlugInStage::Early: return "early";
    case SK_PlugInStage::Late:  return "late";
  }

  return "?";
}

const char*
SK_PlugInManager_FolderName (SK_PlugInFolder kind)
{
  switch (kind)
  {
    case SK_PlugInFolder::Development: return "development";
    case SK_PlugInFolder::Game:        return "game";
    case SK_PlugInFolder::Global:      return "global";
  }

  return "?";
}
