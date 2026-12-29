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
// Plug-in manager: finds plug-ins by their plugin.json and loads the enabled ones
//
//   Folders, most specific first (one plug-in name loads only from the first):
//
//     Development  any folder listed in the game's [PlugIns] DevFolders
//     Game         <config folder>\PlugIns\<name>\  (the game's profile, or the game folder)
//     Global       <Special K>\PlugIns\ThirdParty\<name>\
//
//   Game and development plug-ins are on unless the game's settings turn them off;
//     global plug-ins are off unless they turn them on ([PlugIn.<name>] Enable).
//

#pragma once

#include <SpecialK/plugin/plugin_api.h>

#include <string>
#include <vector>

enum class SK_PlugInFolder {
  Development = 0,
  Game        = 1,
  Global      = 2
};

enum class SK_PlugInStage {
  Boot  = 0, // SK_StartupCore, before the game's code runs (SK_InitCore when a plug-in
             //   is checked after a crash or a game update)
  Early = 1, // render and input hooks installed, before the first frame
  Late  = 2  // after the first frame
};

enum class SK_PlugInStatus {
  NotLoaded,    // its stage has not been reached yet
  Loaded,
  Disabled,     // turned off in the game's settings
  Duplicate,    // a more specific copy of the same name loads instead
  Imported,     // an [Import.*] entry loads the same DLL
  Unavailable,  // no DLL for this architecture, or the DLL file is missing
  Incompatible, // built for another plug-in API version
  HeldBack,     // the game changed or it crashed while starting, and the user chose to start without it
  Available,    // in Special K's catalog for this game and not installed: the control panel offers it
  Failed        // the copy, the load or the plug-in's init failed
};

// A catalog plug-in's "auto_install": installed without asking when it is missing
enum class SK_PlugInAutoInstall {
  None,      // offered in the control panel only
  Boot,      // "boot": as "live". The game's start-up does not wait for a download (Special
             //   K never holds it), so nothing can install before the game's swap chain
  Live,      // "live": downloaded in the background and loaded into the running game
             //   (SK_PLUGIN_INIT_LATE) when it allows live reload, else at the next start
  NextStart  // "next_start": downloaded in the background, loads at the next start
};

struct SK_PlugInGame {
  std::wstring platform;
  std::wstring id;
};

struct SK_ManagedPlugIn {
  // From plugin.json
  std::wstring name;
  std::wstring title;
  std::wstring publisher;
  std::wstring dll;          // for this architecture; empty when there is none
  bool         game_scope  = false;
  std::vector <SK_PlugInGame>
               games;
  SK_PlugInStage
               stage       = SK_PlugInStage::Early;
  uint32_t     api_major   = SK_PLUGIN_API_MAJOR;
  uint32_t     api_minor   = 0;
  bool         live_reload = false;
  bool         loader_lock_safe = false; // "loader_lock_safe": init waits for no other thread, so
                                         //   it may load while Special K's DLL starts
  std::wstring manifest_version; // "version": shown to users
  int          build       = 0;  // "build": compared with version.ini's builds
  std::wstring update_url;       // "update": { "manifest": version.ini's address }
  std::wstring signing_key;      // "update": { "signing_key": base64 of the P-256 key's X and Y }
  SK_PlugInAutoInstall
               auto_install = SK_PlugInAutoInstall::None; // read for catalog entries only

  SK_PlugInFolder
               kind        = SK_PlugInFolder::Global;
  std::wstring folder;       // holds plugin.json, no trailing backslash
  std::wstring dll_path;     // folder + dll
  std::wstring version;      // the DLL's version resource

  bool         enabled     = false;
  SK_PlugInStatus
               status      = SK_PlugInStatus::NotLoaded;
  std::wstring detail;       // why it is not loaded, for the control panel and log

  HMODULE      hModule     = nullptr;
  std::wstring shadow_path;  // the copy that was loaded
  uint32_t     generation  = 0; // reloads so far: the copy's folder is <name>.<generation>.<crc>
};

// Loads every enabled plug-in whose stage is at or before this one (the first call
//   also finds them); each plug-in loads once
void SK_PlugInManager_LoadStage   (SK_PlugInStage stage);
// While Special K's DLL starts (SK_StartupCore, under the loader lock, before the
//   game's code runs): installs signed updates, finds the plug-ins and loads the boot
//   stage's that say "loader_lock_safe": true (the others load at the boot stage, on
//   Special K's init thread; all do when the game's [PlugIns] LoadBootAtStartup=false).
//   Installs that ask or download wait for the game's first frame (the late stage).
//   Loads nothing when a plug-in is checked after a crash or a game update: the boot
//   stage does it all on Special K's init thread, as before
void SK_PlugInManager_LoadBootAtStartup (void);
// Calls every loaded plug-in's shutdown
void SK_PlugInManager_Shutdown    (void);

// Special K's catalog: plug-ins it offers for the running game (a plugin.json with an
//   update address, added by the game's own code before the plug-ins are found). Listed
//   as Available while no copy is installed. An entry with "auto_install" installs
//   itself when missing, unless the game's settings say [PlugIns] AutoInstall=false or
//   [PlugIn.<name>] Enable=false.
void SK_PlugInManager_AddCatalogEntry (const char* plugin_json);
// Downloads a catalog plug-in's latest build, checks it against its signing key and
//   installs it into the game's config folder (PlugIns\<name>\), in the background; it
//   loads the next time the game starts (or now, for "auto_install": "live")
void SK_PlugInManager_InstallFromCatalog (const std::wstring& name);

// Live reload, for plug-ins whose plugin.json allows it ("live_reload": true): at the
//   end of the next frame the plug-in shuts down (SK_UNLOAD_RELOAD), its registrations
//   and hooks go, and a fresh copy of its DLL starts (SK_PLUGIN_INIT_RELOAD). The old
//   copy stays mapped: a thread or a hooked call may still be returning through it.
bool SK_PlugInManager_RequestReload (const std::wstring& name);
// Once per present, after the plug-ins' end-of-frame callbacks: reloads asked for,
//   rebuilt development plug-ins and staged updates that may install mid-session
void SK_PlugInManager_EndFrame    (void);
// [PlugIns] ReloadOnRebuild: reload a development folder's plug-in when its DLL changes
bool SK_PlugInManager_ReloadOnRebuild    (void);
void SK_PlugInManager_SetReloadOnRebuild (bool reload);

// The plug-ins found, losing duplicates included (a copy; for the control panel)
std::vector <SK_ManagedPlugIn>
     SK_PlugInManager_List        (void);
// Saves a plug-in's on / off choice in the game's settings; applies at next launch
void SK_PlugInManager_SetEnabled  (const std::wstring& name, bool enable);

// The game's development folders ([PlugIns] DevFolders)
std::vector <std::wstring>
     SK_PlugInManager_DevFolders  (void);
void SK_PlugInManager_SetDevFolders (const std::vector <std::wstring>& folders);

// True when an enabled plug-in that the manager can load uses this DLL file name
bool SK_PlugInManager_HasDLL      (const wchar_t* wszFileName);
// The install folder (holding plugin.json) of the loaded plug-in that is hModule
bool SK_PlugInManager_GetFolder   (HMODULE hModule, std::wstring& folder);
// Its name, as in plugin.json; false for one that came through an [Import.*] entry
bool SK_PlugInManager_GetName     (HMODULE hModule, std::wstring& name);

// Plug-in names become INI sections and folder names: letters, digits, _ - . only
bool SK_PlugInManager_ValidName   (const std::wstring& name);

const char* SK_PlugInManager_StatusName (SK_PlugInStatus status);
const char* SK_PlugInManager_StageName  (SK_PlugInStage  stage);
const char* SK_PlugInManager_FolderName (SK_PlugInFolder kind);
