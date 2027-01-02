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
// Byte patterns in a module's code, for plug-ins: see src/plugins/code_search.cpp
//

#pragma once

#include <SpecialK/plugin/plugin_api.h>

// Every match, lowest address first, up to count in out; returns how many there are.  threads: other
//   threads may be waited for (not under the loader lock)
uint32_t SK_CodeSearch_Find           (const SK_CodeSearch* search, void** out, uint32_t count, bool threads);

// From now on searches may see code that a plug-in has patched (one was loaded again, or while the
//   game runs): their results are not kept for the next start
void     SK_CodeSearch_CodeHasChanged (void);

// Writes what is new to the file; WantsSave: there is something, and nothing was added for a while
void     SK_CodeSearch_Save           (void);
bool     SK_CodeSearch_WantsSave      (void);
