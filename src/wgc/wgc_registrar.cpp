//
// Copyright 2026 Andon "Kaldaien" Coleman
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to
// deal in the Software without restriction, including without limitation the
// rights to use, copy, modify, merge, publish, distribute, sublicense, and/or
// sell copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
// THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
// FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
// DEALINGS IN THE SOFTWARE.
//

#include <windows.h>
#include <atlbase.h>
#include <iostream>
#include <string>
#include <vector>
#include <algorithm>
#include <wincrypt.h>
#include <combaseapi.h>
#include <shlwapi.h>

#ifdef SK_BUILTIN
#ifdef  __SK_SUBSYSTEM__
#undef  __SK_SUBSYSTEM__
#endif
#define __SK_SUBSYSTEM__ L"WinGameCfg"

#include <SpecialK/log.h>
#include <SpecialK/config.h>
#include <../imgui/imgui.h>
#endif

#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "ole32.lib")

// Helper to convert lowercase string to SHA1 Hex string
std::wstring
GetSha1Utf16Le (const std::wstring& text)
{
  HCRYPTPROV hProv = 0;
  HCRYPTHASH hHash = 0;

  std::wstring hexResult = L"";

  if (CryptAcquireContext (&hProv, NULL, NULL, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT))
  {
    if (CryptCreateHash (hProv, CALG_SHA1, 0, 0, &hHash))
    {
      // Hash the UTF-16LE bytes directly
      DWORD cbData =
        static_cast <DWORD> (text.length () * sizeof (wchar_t));

      if (CryptHashData (hHash, reinterpret_cast <const BYTE *>(text.c_str ()), cbData, 0))
      {
        BYTE rgbHash [20] = {};
        DWORD cbHash      = sizeof (rgbHash);

        if (CryptGetHashParam (hHash, HP_HASHVAL, rgbHash, &cbHash, 0))
        {
          wchar_t hex [3];

          for (DWORD i = 0; i < cbHash; i++)
          {
            swprintf_s (hex, 3, L"%02x", rgbHash [i]);

            hexResult += hex;
          }
        }
      }

      CryptDestroyHash (hHash);
    }

    CryptReleaseContext (hProv, 0);
  }

  return hexResult;
}

// Helper for DPAPI CryptProtectData using LocalMachine scope
std::vector<BYTE>
ProtectLocalMachineUtf16Le (const std::wstring& text)
{
  DATA_BLOB dataIn;
  DATA_BLOB dataOut;

  std::vector <BYTE> encryptedBlob;

  dataIn.pbData = reinterpret_cast <BYTE *>(const_cast <wchar_t *> (text.c_str ()));
  dataIn.cbData = static_cast      <DWORD> (text.length () * sizeof (wchar_t));

  if (CryptProtectData (&dataIn, NULL, NULL, NULL, NULL, CRYPTPROTECT_LOCAL_MACHINE, &dataOut))
  {
    encryptedBlob.assign (dataOut.pbData, dataOut.pbData + dataOut.cbData);
    LocalFree            (dataOut.pbData);
  }

  return encryptedBlob;
}

// Helper to generate an upper/lowercase GUID string via COM API
std::wstring
CreateGuidString (void)
{
  GUID         guid;
  std::wstring guidStr = L"";

  if (SUCCEEDED (CoCreateGuid (&guid)))
  {
    wchar_t wszGuid [40];

    // StringFromGUID2 includes braces; we can manually format to match PowerShell's GUID string
    swprintf_s (wszGuid, 40, L"%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x",
        guid.Data1, guid.Data2, guid.Data3,
        guid.Data4[0], guid.Data4[1], guid.Data4[2], guid.Data4[3],
        guid.Data4[4], guid.Data4[5], guid.Data4[6], guid.Data4[7]);

    guidStr = wszGuid;
  }

  return guidStr;
}

std::wstring
SK_Win32_ToLowerInvariant (const std::wstring& input)
{
  if (input.empty ())
    return L"";

  // Determine the required buffer size
  int size = LCMapStringEx (LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, 
                            input.c_str (), -1, nullptr, 0, nullptr, nullptr, 0);

  if (size <= 0)
    return L"";

  std::wstring output (size, 0);

  // Map the string to lowercase
  LCMapStringEx (LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, 
                 input.c_str (), -1, &output [0], size, nullptr, nullptr, 0);

  if (size > 1)
  {
    // Remove the trailing null terminator that LCMapStringEx includes
    output.resize (size - 1);
  }

  return output;
}

#define WGC_CHILDREN_ROOT LR"(System\GameConfigStore\Children)"
#define WGC_PARENTS_ROOT  LR"(System\GameConfigStore\Parents)"

// "Type 1" records with both of these flags set are treated as games by Windows
constexpr DWORD WGC_TYPE_GAME  = 0x01;
constexpr DWORD WGC_FLAGS_GAME = 0x11;

struct WGC_Record
{
  std::wstring guid;
  std::wstring exe_path;         // MatchedExeFullPath (not present until Windows has matched the record)
  std::wstring exe_parent_dir;   // ExeParentDirectory
  std::wstring working_dir;      // WorkingDirectory
  DWORD        type     = 0;
  DWORD        revision = 0;
  DWORD        flags    = 0;
  bool         exists   = false;
  bool         titled   = false; // Has an Xbox Title ID
  bool         has_utm  = false; // Has a UtmItemId, assigned by Windows
  bool         ours     = false; // Written by Special K and never updated by Windows since

  bool isGame (void) const
  {
    return exists && type == WGC_TYPE_GAME && (flags & WGC_FLAGS_GAME) == WGC_FLAGS_GAME;
  }

  // Originates from Windows' Known Game List; records added by the user or by SK are Revision 1
  bool isKnownGame (void) const
  {
    return isGame () && revision > 1;
  }
};

// CRegKey::Query{Multi}StringValue (...) fails with ERROR_INVALID_DATA if a string is not correctly terminated.
//
//   Windows itself writes 'Children' without the second null-terminator, so it is necessary to use
//     RegGetValueW (...), which adds any missing terminators.
LSTATUS
SK_WGC_GetStrings (HKEY hKey, const wchar_t* wszName, DWORD dwTypeFlags, std::vector <wchar_t>& buffer)
{
  LSTATUS status = ERROR_MORE_DATA;
  DWORD   cbData = 1024 * sizeof (wchar_t);

  // The value might grow between calls
  for ( int tries = 0 ; tries < 8 && status == ERROR_MORE_DATA ; ++tries )
  {
    buffer.assign (cbData / sizeof (wchar_t) + 2, L'\0');

    cbData = static_cast <DWORD> (buffer.size () * sizeof (wchar_t));
    status = RegGetValueW (hKey, nullptr, wszName, dwTypeFlags, nullptr, buffer.data (), &cbData);
  }

  if (status != ERROR_SUCCESS)
    buffer.assign (2, L'\0');

  return status;
}

std::wstring
SK_WGC_GetString (HKEY hKey, const wchar_t* wszName)
{
  std::vector <wchar_t>            buffer;
  SK_WGC_GetStrings (hKey, wszName, RRF_RT_REG_SZ, buffer);

  return buffer.data ();
}

// Success and an empty list if the value does not exist, any other failure means that the contents are unknown.
LSTATUS
SK_WGC_GetChildren (HKEY hParentKey, std::vector <std::wstring>& children)
{
  children.clear ();

  std::vector <wchar_t> buffer;

  const LSTATUS status =
    SK_WGC_GetStrings (hParentKey, L"Children", RRF_RT_REG_MULTI_SZ, buffer);

  if (status == ERROR_FILE_NOT_FOUND)
    return ERROR_SUCCESS;

  if (status == ERROR_SUCCESS)
  {
    for (const wchar_t* p = buffer.data (); *p != L'\0'; p += children.back ().length () + 1)
    {
      children.emplace_back (p);
    }
  }

  return status;
}

LSTATUS
SK_WGC_SetChildren (HKEY hParentKey, const std::vector <std::wstring>& children)
{
  std::vector <wchar_t> buffer;

  for (const auto& str : children)
  {
    buffer.insert    (buffer.end (), str.begin (), str.end ());
    buffer.push_back (L'\0');
  }

  buffer.push_back (L'\0');

  return
    RegSetValueExW ( hParentKey, L"Children", 0, REG_MULTI_SZ,
                       reinterpret_cast <const BYTE *> (buffer.data ()),
                            static_cast <DWORD>        (buffer.size () * sizeof (wchar_t)) );
}

// Only SK writes a correctly terminated list, so this detects lists that have been modified by SK.
bool
SK_WGC_IsListModifiedBySK (HKEY hParentKey)
{
  DWORD                          cbData = 0;
  if (RegQueryValueExW (hParentKey, L"Children", nullptr, nullptr, nullptr,  &cbData) != ERROR_SUCCESS || cbData < 2 * sizeof (wchar_t))
    return false;

  std::vector <wchar_t> buffer (cbData / sizeof (wchar_t) + 1);

  if (RegQueryValueExW (hParentKey, L"Children", nullptr, nullptr, reinterpret_cast <BYTE *> (buffer.data ()), &cbData) != ERROR_SUCCESS)
    return false;

  const size_t len =
    cbData / sizeof (wchar_t);

  return len >= 2 && buffer [len - 1] == L'\0' && buffer [len - 2] == L'\0';
}

WGC_Record
SK_WGC_ReadRecord (HKEY hChildRoot, const std::wstring& guid)
{
  WGC_Record
    record;
    record.guid = guid;

  CRegKey                  hkRecord;
  const LSTATUS   status = hkRecord.Open (hChildRoot, guid.c_str (), KEY_READ);

  // Failing to open a record for any other reason does not mean it can be dropped
  record.exists = status != ERROR_FILE_NOT_FOUND &&
                  status != ERROR_PATH_NOT_FOUND;

  if (status != ERROR_SUCCESS)
    return record;

  hkRecord.QueryDWORDValue (L"Type",     record.type);
  hkRecord.QueryDWORDValue (L"Revision", record.revision);
  hkRecord.QueryDWORDValue (L"Flags",    record.flags);

  record.exe_path       = SK_WGC_GetString (hkRecord, L"MatchedExeFullPath");
  record.exe_parent_dir = SK_WGC_GetString (hkRecord, L"ExeParentDirectory");
  record.working_dir    = SK_WGC_GetString (hkRecord, L"WorkingDirectory");
  record.titled         = RegQueryValueExW (hkRecord, L"TitleId", nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
  record.has_utm        = RegQueryValueExW (hkRecord, L"UtmItemId", nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS;

  // Records created by Windows have an identical layout, but start with Type; this tells SK's records
  //   apart from those the user has added using Game Bar ("Remember this is a game").
  wchar_t wszFirstValue [64] = {};
  DWORD   dwNameLen          = _countof (wszFirstValue);

  record.ours =
    record.type == WGC_TYPE_GAME && record.revision == 1 && (! record.titled) &&
      RegEnumValueW (hkRecord, 0, wszFirstValue, &dwNameLen, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS &&
        0 == _wcsicmp (wszFirstValue, L"ExeParentDirectory");

  return record;
}

// The (lowercase) executable filename a record belongs to; encrypted, and needed only when a record was never matched.
std::wstring
SK_WGC_GetParentName (HKEY hChildRoot, const std::wstring& guid)
{
  std::wstring name;

  CRegKey hkRecord;
  ULONG   cbData = 0;

  if (hkRecord.Open (hChildRoot, guid.c_str (), KEY_READ) != ERROR_SUCCESS ||
      hkRecord.QueryBinaryValue (L"Parent", nullptr, &cbData) != ERROR_SUCCESS || cbData == 0)
    return name;

  std::vector <BYTE> blob (cbData);

  if (hkRecord.QueryBinaryValue (L"Parent", blob.data (), &cbData) != ERROR_SUCCESS)
    return name;

  DATA_BLOB dataIn  = { cbData, blob.data () };
  DATA_BLOB dataOut = { };

  if (CryptUnprotectData (&dataIn, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &dataOut))
  {
    name.assign (reinterpret_cast <const wchar_t *> (dataOut.pbData),
                                                     dataOut.cbData / sizeof (wchar_t));
    LocalFree   (                                    dataOut.pbData);

    while (! name.empty () && name.back () == L'\0')
      name.pop_back ();
  }

  return name;
}

// Does Windows consider the executable a game because of this Known Game List record?
bool
SK_WGC_IsCoveredBy (const WGC_Record& record, const std::wstring& exe_path, const std::wstring& exe_dir_lower)
{
  if (! record.isKnownGame ())
    return false;

  if (0 == _wcsicmp (record.exe_path.c_str (), exe_path.c_str ()))
    return true;

  const auto parent_dir =
    SK_Win32_ToLowerInvariant (record.exe_parent_dir);
  const auto working_dir =
    SK_Win32_ToLowerInvariant (record.working_dir);

  if (! parent_dir.empty ())
  {
    // Full path (was originally not a Known Game List record)
    if (parent_dir.find (L'\\') != std::wstring::npos)
    {
      if (parent_dir != exe_dir_lower)
        return false;
    }

    // Otherwise, a partial name of any of the parent directories
    else if (exe_dir_lower.find (parent_dir) == std::wstring::npos)
      return false;
  }

  // The full name of any of the parent directories
  if (! working_dir.empty () &&
      (exe_dir_lower + L"\\").find (L"\\" + working_dir + L"\\") == std::wstring::npos)
    return false;

  return true;
}

// Find Known Game List records for an executable that its parent does not reference.
//
//   SK used to overwrite the list of children rather than adding to it, which detached the original records and
//     broke anything that needs their Title ID (e.g. Xbox presence).
std::vector <WGC_Record>
SK_WGC_FindDetachedRecords (HKEY hChildRoot, const std::wstring& exe_file_lower, const std::vector <WGC_Record>& linked)
{
  std::vector <WGC_Record> detached;

  DWORD min_revision = 2;

  // Records from older revisions than what is already in the list have been superseded
  for (const auto& record : linked)
  {
    if (record.isKnownGame ())
      min_revision = (std::max) (min_revision, record.revision);
  }

  wchar_t wszGuid [256] = {};
  DWORD   dwNameLen     = _countof (wszGuid);

  for ( DWORD idx = 0 ; RegEnumKeyExW (hChildRoot, idx, wszGuid, &dwNameLen, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS ;
              ++idx )
  {
    dwNameLen = _countof (wszGuid);

    if (std::any_of (linked.begin (), linked.end (), [&](const WGC_Record& record) { return 0 == _wcsicmp (record.guid.c_str (), wszGuid); }))
      continue;

    // Skip as many records as possible before reading (and decrypting) all of their data, there can be hundreds
    {
      CRegKey hkRecord;
      DWORD   revision = 0;

      if (hkRecord.Open (hChildRoot, wszGuid, KEY_READ)         != ERROR_SUCCESS ||
          hkRecord.QueryDWORDValue (L"Revision", revision)      != ERROR_SUCCESS || revision < min_revision)
        continue;

      const auto exe_path =
        SK_WGC_GetString (hkRecord, L"MatchedExeFullPath");

      if (! exe_path.empty () &&
            _wcsicmp (PathFindFileNameW (exe_path.c_str ()), exe_file_lower.c_str ()) != 0)
        continue;
    }

    auto record =
      SK_WGC_ReadRecord (hChildRoot, wszGuid);

    if (! record.isKnownGame ())
      continue;

    if (SK_WGC_GetParentName (hChildRoot, record.guid) != exe_file_lower)
      continue;

    if (record.revision > min_revision)
    {
      min_revision = record.revision;
      detached.clear ();
    }

    detached.emplace_back (std::move (record));
  }

  return detached;
}

bool
SK_WGC_AddGameIfNeeded (const wchar_t* wszExePath)
{
  if (wszExePath == nullptr || *wszExePath == L'\0')
    return false;

  CRegKey hkGameConfigParentsRoot;
  CRegKey hkGameConfigChildRoot;

  if (hkGameConfigChildRoot.  Open (HKEY_CURRENT_USER, WGC_CHILDREN_ROOT) != ERROR_SUCCESS ||
      hkGameConfigParentsRoot.Open (HKEY_CURRENT_USER, WGC_PARENTS_ROOT)  != ERROR_SUCCESS)
    return false;

  const std::wstring exe_path       = wszExePath;
  const std::wstring exe_file_lower = SK_Win32_ToLowerInvariant (PathFindFileNameW (wszExePath));
  const std::wstring parent_name    = GetSha1Utf16Le (exe_file_lower);

  const size_t       dir_end        = exe_path.find_last_of (L"\\/");
  const std::wstring exe_dir        = dir_end != std::wstring::npos ? exe_path.substr (0, dir_end)
                                                                    : std::wstring ();
  const std::wstring exe_dir_lower  = SK_Win32_ToLowerInvariant (exe_dir);

  // An empty name would open the root key
  if (exe_file_lower.empty () || parent_name.empty ())
    return false;

  std::vector <WGC_Record> records;

  bool modified_by_sk = false;
  bool needs_update   = false;

  {
    CRegKey                  hkParent;
    const LSTATUS   status = hkParent.Open (hkGameConfigParentsRoot, parent_name.c_str (), KEY_READ);

    if (status == ERROR_SUCCESS)
    {
      std::vector <std::wstring>                  children;
      if (SK_WGC_GetChildren (hkParent, children) != ERROR_SUCCESS)
        return false; // Contents are unknown; must not be overwritten

      for (const auto& child : children)
        records.emplace_back (SK_WGC_ReadRecord (hkGameConfigChildRoot, child));

      modified_by_sk =
        SK_WGC_IsListModifiedBySK (hkParent);
    }

    else if (status != ERROR_FILE_NOT_FOUND)
      return false;
  }

  // Can this executable be found using the current list?
  const auto isCovered = [&](void)
  {
    return std::any_of (records.begin (), records.end (),
      [&](const WGC_Record& record) { return SK_WGC_IsCoveredBy (record, exe_path, exe_dir_lower); });
  };

  bool covered =
    isCovered ();

  // Repair lists that were overwritten by older versions of SK
  if (modified_by_sk && ! covered)
  {
    const auto detached =
      SK_WGC_FindDetachedRecords (hkGameConfigChildRoot, exe_file_lower, records);

    if (! detached.empty ())
    {
      records.insert (records.begin (), detached.begin (), detached.end ());

      needs_update = true;
      covered      = isCovered ();

#ifdef SK_BUILTIN
      SK_LOGi0 (L"Restored %zu Known Game List record(s) for %ws", detached.size (), exe_file_lower.c_str ());
#endif
    }
  }

  // Records from SK have no Title ID and are redundant if the game is known to Windows.
  //
  //   Even if a game is not known to Windows, it needs only one record. All records are listed in Windows'
  //     graphics settings, regardless of being referenced, so redundant records need to be deleted.
  std::vector <std::wstring> redundant;

  {
    const auto isOurs = [&](const WGC_Record& record)
    {
      return record.ours && 0 == _wcsicmp (record.exe_path.c_str (), exe_path.c_str ());
    };

    std::wstring keep;

    if (! covered)
    {
      auto it =
        std::find_if (records.begin (), records.end (), [&](const WGC_Record& record) { return isOurs (record) && record.has_utm; });

      if (it == records.end ())
          it = std::find_if (records.begin (), records.end (), isOurs);

      if (it != records.end ())
        keep = it->guid;
    }

    const auto first =
      std::remove_if (records.begin (), records.end (),
        [&](const WGC_Record& record)
        {
          if (! isOurs (record) || record.guid == keep)
            return false;

          // Windows has associated something with this record, so it must continue to exist
          if (record.has_utm)
            return covered;

          redundant.emplace_back (record.guid);

          return true;
        });

    if (first != records.end ())
    {
      records.erase (first, records.end ());

      needs_update = true;
    }
  }

  const bool is_a_game = covered ||
    std::any_of (records.begin (), records.end (),
      [&](const WGC_Record& record) { return 0 == _wcsicmp (record.exe_path.c_str (), exe_path.c_str ()); });

#ifdef SK_BUILTIN
  if (is_a_game && config.system.log_level > 0)
    SK_ImGui_Warning (L"Game Detection: This is a game!");
#endif

  if (is_a_game && ! needs_update)
    return false;

  std::wstring new_guid;

  if (! is_a_game)
  {
    const auto game_guid  = CreateGuidString ();
               new_guid   = CreateGuidString ();

    const auto parentBlob =
      ProtectLocalMachineUtf16Le (exe_file_lower);

    if (new_guid.empty () || game_guid.empty () || parentBlob.empty ())
      return false;

#ifdef SK_BUILTIN
    if (config.system.log_level > 0)
      SK_ImGui_Warning (SK_FormatStringW (L"New Game GUID: %ws", new_guid.c_str ()).c_str ());
#endif

    // Calculate current 64-bit UTC file time
    FILETIME                  ft = {};
    GetSystemTimeAsFileTime (&ft);

    ULARGE_INTEGER
      uli          = {};
      uli.LowPart  = ft.dwLowDateTime;
      uli.HighPart = ft.dwHighDateTime;

    CRegKey hkChild;
    if (hkChild.Create (hkGameConfigChildRoot, new_guid.c_str (), REG_NONE, REG_OPTION_NON_VOLATILE, KEY_READ|KEY_WRITE) != ERROR_SUCCESS)
      return false;

    // nb: ExeParentDirectory must be written first, see WGC_Record::ours
    hkChild.SetStringValue (L"ExeParentDirectory",     exe_dir.c_str ());
    hkChild.SetDWORDValue  (L"Type",                     WGC_TYPE_GAME);
    hkChild.SetDWORDValue  (L"Revision",                             1);
    hkChild.SetDWORDValue  (L"Flags",                   WGC_FLAGS_GAME);
    hkChild.SetBinaryValue (L"Parent",              parentBlob.data (),
                              static_cast <ULONG> (parentBlob.size ()));
    hkChild.SetStringValue (L"GameDVR_GameGUID",   game_guid.c_str ());
    hkChild.SetStringValue (L"MatchedExeFullPath",  exe_path.c_str ());
    hkChild.SetQWORDValue  (L"LastAccessed",              uli.QuadPart);

    WGC_Record
      record;
      record.guid   = new_guid;
      record.exists = true;

    records.emplace_back (std::move (record));
  }

  // If there is no matching Child record, then remove it from Parents in order
  //   to prevent Windows from ignoring ALL of the children.
  std::vector <std::wstring> children;

  for (const auto& record : records)
  {
    if (record.exists && std::find (children.begin (), children.end (), record.guid) == children.end ())
      children.emplace_back (record.guid);
  }

  CRegKey hkParent;
  if (hkParent.Create (hkGameConfigParentsRoot, parent_name.c_str (), REG_NONE, REG_OPTION_NON_VOLATILE, KEY_READ|KEY_WRITE) != ERROR_SUCCESS ||
      SK_WGC_SetChildren (hkParent, children) != ERROR_SUCCESS)
  {
    // Do not leave a record behind that nothing references
    if (! new_guid.empty ())
      hkGameConfigChildRoot.DeleteSubKey (new_guid.c_str ());

    return false;
  }

  // Nothing references these anymore
  for (const auto& guid : redundant)
  {
    if (std::find (children.begin (), children.end (), guid) == children.end ())
      hkGameConfigChildRoot.DeleteSubKey (guid.c_str ());
  }

#ifdef SK_BUILTIN
  if (! redundant.empty ())
    SK_LOGi0 (L"Removed %zu redundant record(s) for %ws", redundant.size (), exe_file_lower.c_str ());
#endif

  return
    (! new_guid.empty ());
}
