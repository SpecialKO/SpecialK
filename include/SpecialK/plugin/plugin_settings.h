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
// Special K's settings by name, and those of plug-ins: see src/plugins/plugin_settings.cpp
//

#pragma once

#include <SpecialK/plugin/plugin_api.h>

interface iSK_INI;

// get_setting and set_setting of the plug-in API; plugin is the name of owner
uint32_t SK_PlugInSettings_Get     (const std::string& plugin, const char* section, const char* name,
                                    uint32_t type, void* value, uint32_t cb);
bool     SK_PlugInSettings_Set     (HMODULE owner, const std::string& plugin, const char* section, const char* name,
                                    uint32_t type, const void* value, uint32_t flags);

// Puts back what owner has changed for as long as it is there; returns how many settings that were
size_t   SK_PlugInSettings_Release (HMODULE owner);

// The INI file was loaded (again)
void     SK_PlugInSettings_Reload  (void);
// Before it is written: what plug-ins have changed goes in
void     SK_PlugInSettings_Store   (iSK_INI* ini);
