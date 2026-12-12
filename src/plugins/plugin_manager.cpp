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

    // The last stage loaded, -1 before the first: some stages are asked for often
    std::atomic <int>               stage_done = -1;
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

  bool read_manifest ( const fs::path& folder, SK_PlugInFolder kind,
                       SK_ManagedPlugIn& p, std::wstring& error )
  {
    std::ifstream f (folder / L"plugin.json", std::ios::binary);

    if (! f)
    {
      error = L"plugin.json cannot be read";
      return false;
    }

    const nlohmann::json j =
      nlohmann::json::parse (f, nullptr, false);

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

    p.manifest_version = json_string (j, "version");

    if (const auto build = j.find ("build"); build != j.end () && build->is_number_integer ())
      p.build = build->get <int> ();

    if (const auto update = j.find ("update"); update != j.end () && update->is_object ())
    {
      p.update_url  = json_string (*update, "manifest");
      p.signing_key = json_string (*update, "signing_key");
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

  void find_plugins (manager_s& m)
  {
    for (const auto& folder : SK_PlugInManager_DevFolders ())
      add_folder (m, folder, SK_PlugInFolder::Development);

    scan_parent (m, fs::path (SK_GetConfigPath ())  / L"PlugIns",               SK_PlugInFolder::Game);
    scan_parent (m, fs::path (SK_GetInstallPath ()) / LR"(PlugIns\ThirdParty)", SK_PlugInFolder::Global);

    // Most specific first, then in the order found
    std::stable_sort ( m.plugins.begin (), m.plugins.end (),
      [] (const SK_ManagedPlugIn& a, const SK_ManagedPlugIn& b) { return a.kind < b.kind; } );

    for (size_t i = 0; i < m.plugins.size (); ++i)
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
        continue;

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

    for (const auto& p : m.plugins)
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

  void load (SK_ManagedPlugIn& p)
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

    if (! SK_PlugInAPI_InitModule (hModule, SK_PLUGIN_INIT_BOOT))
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

    SK_ImGui_CreateNotification (
      "PlugIn.Load", SK_ImGui_Toast::Success,
        SK_WideCharToUTF8 (p.title).c_str (),
          "Special K Plug-In Loaded",
            5000, SK_ImGui_Toast::UseDuration |
                  SK_ImGui_Toast::ShowCaption |
                  SK_ImGui_Toast::ShowTitle );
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

  for (auto& p : m.plugins)
  {
    if (p.status == SK_PlugInStatus::NotLoaded && p.stage <= stage)
      load (p);
  }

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

  return m.plugins;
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
