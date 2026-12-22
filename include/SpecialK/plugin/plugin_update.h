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
// Plug-in updater: per-plug-in version.ini (the URL in plugin.json's "update"),
//   SHA-256 and ECDSA P-256 signature checks, build choice by plug-in API and
//   SDK version, recovery after a game patch or a crash, and .skplugin installs.
//
//   A normal launch never waits on the network: the background check after the
//     first frame downloads and verifies updates into a staging folder, and they
//     install from there before the plug-in next loads. Only a plug-in flagged
//     for recovery (the game executable changed since it last worked, or it
//     crashed while starting) is checked before it loads, within ~2.5 seconds.
//
//   Updater state lives under <Special K>\Version\PlugIns\, never in a game folder.
//

#pragma once

#include <SpecialK/plugin/plugin_manager.h>

#include <string>
#include <vector>

// Before the plug-ins are found: installs dropped .skplugin files and staged updates, asking
//   first where it has to. asks false (while Special K's DLL starts, when no window can show
//     and no thread can run): only signed updates install, and what would ask or download (a
//       dropped package or pointer, an unsigned update, a new signing key's notice) is left
//         for a call that asks; returns whether anything was
bool SK_PlugInUpdate_BeforeFind   (bool asks = true);
// After they are found, before any loads: recovery checks and their dialog; may
//   install fixes (then returns true: find the plug-ins again) or hold plug-ins back
bool SK_PlugInUpdate_RecoveryCheck (std::vector <SK_ManagedPlugIn>& plugins);

// Whether the recovery check has work (it downloads and waits for a thread), with no
//   dialog, download or thread: a plug-in to check after a crash or a game update
bool SK_PlugInUpdate_RecoveryPending (const std::vector <SK_ManagedPlugIn>& plugins);

// Crash marker: set before a plug-in's init, cleared once a frame was drawn with it
void SK_PlugInUpdate_MarkStarting (const SK_ManagedPlugIn& p);
void SK_PlugInUpdate_MarkWorking  (const SK_ManagedPlugIn& p);

// After the first frame: the Frequency check for every plug-in, in the background
void SK_PlugInUpdate_StartBackgroundCheck (const std::vector <SK_ManagedPlugIn>& plugins);
// The control panel's "Check now": one plug-in, in the background
void SK_PlugInUpdate_CheckNow     (const SK_ManagedPlugIn& p);

struct SK_PlugInUpdateInfo {
  int          installed_build = 0;
  std::wstring status;           // last check's result, for the control panel
  std::wstring last_check;
  bool         staged          = false;
  bool         checking        = false;
  bool         never           = false; // Frequency=never
};

SK_PlugInUpdateInfo SK_PlugInUpdate_GetInfo (const SK_ManagedPlugIn& p);
void                SK_PlugInUpdate_SetNever (const SK_ManagedPlugIn& p, bool never);

// A signed update staged for a plug-in that allows live reload (and whose build does
//   not say LiveReload=false): the manager takes it at the end of a frame, installs it
//   (ApplyStagedNow) and reloads the plug-in
bool SK_PlugInUpdate_TakeLiveUpdate (std::wstring& folder);
bool SK_PlugInUpdate_ApplyStagedNow (const SK_ManagedPlugIn& p);

// Installs the latest build named by p.update_url into folder (a catalog install), checked
//   against p.signing_key; status says how it went ("Installed <title>" or why not), for
//   the control panel
bool SK_PlugInUpdate_InstallInto (const SK_ManagedPlugIn& p, const std::wstring& folder, std::wstring& status);

// The game executable's fingerprint, from its loaded PE headers
std::wstring SK_PlugInUpdate_GameFingerprint (void);

// Crypto helpers (also for the SDK's signing tool tests)
bool SK_PlugInUpdate_SHA256File  (const std::wstring& path, uint8_t hash [32]);
bool SK_PlugInUpdate_VerifyHash  (const uint8_t hash [32], const std::string& signature_b64,
                                  const std::string& public_key_b64);
