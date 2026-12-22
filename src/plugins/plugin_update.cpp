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
#include <SpecialK/plugin/plugin_update.h>
#include <SpecialK/update/archive.h>

#include <json/json.hpp>

#include <bcrypt.h>
#include <wincrypt.h>
#include <wininet.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <thread>

#pragma comment (lib, "bcrypt.lib")
#pragma comment (lib, "crypt32.lib")

#ifdef  __SK_SUBSYSTEM__
#undef  __SK_SUBSYSTEM__
#endif
#define __SK_SUBSYSTEM__ L"PlugInUpd"

HRESULT WINAPI
SK_TaskDialogIndirect ( _In_      const TASKDIALOGCONFIG* pTaskConfig,
                        _Out_opt_       int*              pnButton,
                        _Out_opt_       int*              pnRadioButton,
                        _Out_opt_       BOOL*             pfVerificationFlagChecked );

namespace fs = std::filesystem;

namespace
{
  constexpr DWORD    recovery_budget_ms = 2500;
  constexpr uint64_t default_frequency  = 6 * 60 * 60;

  ///////////////////////////////////////////////////////////////////////////
  // Strings
  ///////////////////////////////////////////////////////////////////////////

  std::wstring widen (const std::string& s)
  {
    if (s.empty ())
      return L"";

    const int len =
      MultiByteToWideChar (CP_UTF8, 0, s.data (), static_cast <int> (s.size ()), nullptr, 0);

    std::wstring out (len, L'\0');
    MultiByteToWideChar (CP_UTF8, 0, s.data (), static_cast <int> (s.size ()), out.data (), len);

    return out;
  }

  std::string narrow (const std::wstring& s)
  {
    if (s.empty ())
      return "";

    const int len =
      WideCharToMultiByte (CP_UTF8, 0, s.data (), static_cast <int> (s.size ()), nullptr, 0, nullptr, nullptr);

    std::string out (len, '\0');
    WideCharToMultiByte (CP_UTF8, 0, s.data (), static_cast <int> (s.size ()), out.data (), len, nullptr, nullptr);

    return out;
  }

  std::string trim (std::string s)
  {
    while (! s.empty () && isspace (static_cast <unsigned char> (s.back  ()))) s.pop_back ();
    while (! s.empty () && isspace (static_cast <unsigned char> (s.front ()))) s.erase (0, 1);

    return s;
  }

  std::string lower (std::string s)
  {
    for (auto& ch : s)
      ch = static_cast <char> (tolower (static_cast <unsigned char> (ch)));

    return s;
  }

  std::string to_hex (const uint8_t* data, size_t len)
  {
    static const char digits [] = "0123456789abcdef";

    std::string out;

    for (size_t i = 0; i < len; ++i)
    {
      out += digits [data [i] >> 4];
      out += digits [data [i] & 15];
    }

    return out;
  }

  bool from_base64 (const std::string& in, std::vector <BYTE>& out)
  {
    DWORD len = 0;

    if (! CryptStringToBinaryA (in.c_str (), 0, CRYPT_STRING_BASE64, nullptr, &len, nullptr, nullptr))
      return false;

    out.resize (len);

    return
      CryptStringToBinaryA (in.c_str (), 0, CRYPT_STRING_BASE64, out.data (), &len, nullptr, nullptr) != FALSE;
  }

  // Special K's date-based versions (26.11.26) compare part by part
  int compare_versions (const std::string& a, const std::string& b)
  {
    std::istringstream sa (a), sb (b);
    std::string        pa,     pb;

    while (true)
    {
      const bool ha = static_cast <bool> (std::getline (sa, pa, '.'));
      const bool hb = static_cast <bool> (std::getline (sb, pb, '.'));

      if (! ha && ! hb)
        return 0;

      const long va = ha ? strtol (pa.c_str (), nullptr, 10) : 0;
      const long vb = hb ? strtol (pb.c_str (), nullptr, 10) : 0;

      if (va != vb)
        return va < vb ? -1 : 1;
    }
  }

  ///////////////////////////////////////////////////////////////////////////
  // Files
  ///////////////////////////////////////////////////////////////////////////

  bool read_bytes (const fs::path& path, std::string& data)
  {
    std::ifstream f (path, std::ios::binary);

    if (! f)
      return false;

    std::ostringstream ss;
    ss << f.rdbuf ();
    data = ss.str ();

    return true;
  }

  bool write_bytes (const fs::path& path, const std::string& data)
  {
    std::error_code ec;
    fs::create_directories (path.parent_path (), ec);

    std::ofstream f (path, std::ios::binary | std::ios::trunc);

    return f && f.write (data.data (), data.size ()).good ();
  }

  std::wstring sk_root (void)
  {
    return SK_GetInstallPath ();
  }

  ///////////////////////////////////////////////////////////////////////////
  // Crypto: SHA-256 and ECDSA P-256 through Windows CNG
  ///////////////////////////////////////////////////////////////////////////

  bool sha256 (const void* data, size_t len, uint8_t hash [32])
  {
    BCRYPT_ALG_HANDLE  hAlg  = nullptr;
    BCRYPT_HASH_HANDLE hHash = nullptr;

    bool ok =
      BCRYPT_SUCCESS (BCryptOpenAlgorithmProvider (&hAlg, BCRYPT_SHA256_ALGORITHM, nullptr, 0)) &&
      BCRYPT_SUCCESS (BCryptCreateHash            ( hAlg, &hHash, nullptr, 0, nullptr, 0, 0));

    // In pieces: BCryptHashData takes a ULONG length
    const auto* p    = static_cast <const UCHAR *> (data);
    size_t      left = len;

    while (ok && left > 0)
    {
      const ULONG chunk = static_cast <ULONG> (std::min <size_t> (left, 1u << 30));

      ok    = BCRYPT_SUCCESS (BCryptHashData (hHash, const_cast <PUCHAR> (p), chunk, 0));
      p    += chunk;
      left -= chunk;
    }

    ok = ok && BCRYPT_SUCCESS (BCryptFinishHash (hHash, hash, 32, 0));

    if (hHash != nullptr) BCryptDestroyHash           (hHash);
    if (hAlg  != nullptr) BCryptCloseAlgorithmProvider (hAlg, 0);

    return ok;
  }

  // public_key_b64: the key's X and Y (32 bytes each); signature_b64: r and s (32 bytes each)
  bool verify (const uint8_t hash [32], const std::string& signature_b64, const std::string& public_key_b64)
  {
    std::vector <BYTE> key, sig;

    if (! from_base64 (trim (public_key_b64), key) || key.size () != 64 ||
        ! from_base64 (trim (signature_b64),  sig) || sig.size () != 64)
      return false;

    std::vector <BYTE> blob (sizeof (BCRYPT_ECCKEY_BLOB) + 64);

    auto* header = reinterpret_cast <BCRYPT_ECCKEY_BLOB *> (blob.data ());
    header->dwMagic = BCRYPT_ECDSA_PUBLIC_P256_MAGIC;
    header->cbKey   = 32;

    memcpy (blob.data () + sizeof (BCRYPT_ECCKEY_BLOB), key.data (), 64);

    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_KEY_HANDLE hKey = nullptr;

    bool ok =
      BCRYPT_SUCCESS (BCryptOpenAlgorithmProvider (&hAlg, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0)) &&
      BCRYPT_SUCCESS (BCryptImportKeyPair ( hAlg, nullptr, BCRYPT_ECCPUBLIC_BLOB, &hKey,
                                              blob.data (), static_cast <ULONG> (blob.size ()), 0 ));

    ok = ok &&
      BCRYPT_SUCCESS (BCryptVerifySignature ( hKey, nullptr, const_cast <PUCHAR> (hash), 32,
                                                sig.data (), static_cast <ULONG> (sig.size ()), 0 ));

    if (hKey != nullptr) BCryptDestroyKey             (hKey);
    if (hAlg != nullptr) BCryptCloseAlgorithmProvider (hAlg, 0);

    return ok;
  }

  bool sha256_file (const fs::path& path, uint8_t hash [32])
  {
    std::string data;

    return read_bytes (path, data) && sha256 (data.data (), data.size (), hash);
  }

  ///////////////////////////////////////////////////////////////////////////
  // version.ini (UTF-8 text from the network)
  ///////////////////////////////////////////////////////////////////////////

  struct ini_text_s
  {
    std::vector <std::pair <std::string, std::map <std::string, std::string>>> sections;

    const std::map <std::string, std::string>* find (const std::string& name) const
    {
      for (const auto& [sec_name, keys] : sections)
      {
        if (_stricmp (sec_name.c_str (), name.c_str ()) == 0)
          return &keys;
      }

      return nullptr;
    }

    static std::string get (const std::map <std::string, std::string>& keys, const char* key)
    {
      for (const auto& [k, v] : keys)
      {
        if (_stricmp (k.c_str (), key) == 0)
          return v;
      }

      return "";
    }
  };

  ini_text_s parse_ini (const std::string& text)
  {
    ini_text_s ini;

    std::istringstream lines (text);
    std::string        line;

    while (std::getline (lines, line))
    {
      line = trim (line);

      if (line.size () >= 3 && (unsigned char)line [0] == 0xEF && (unsigned char)line [1] == 0xBB && (unsigned char)line [2] == 0xBF)
        line = line.substr (3);

      if (line.empty () || line [0] == ';' || line [0] == '#')
        continue;

      if (line.front () == '[' && line.back () == ']')
      {
        ini.sections.push_back ({ trim (line.substr (1, line.size () - 2)), { } });
        continue;
      }

      const size_t eq = line.find ('=');

      if (eq != std::string::npos && ! ini.sections.empty ())
        ini.sections.back ().second [trim (line.substr (0, eq))] = trim (line.substr (eq + 1));
    }

    return ini;
  }

  struct build_s
  {
    std::string package;
    int         build       = 0;
    std::string title;
    std::string notes;
    std::string url;
    std::string sha256;
    std::string signature;
    std::string fingerprints;  // game executables this build is known to work with
    bool        live_reload = true;
  };

  // The newest build in the branch that this Special K can load: the right plug-in
  //   API, and made against the newest SDK that is not newer than this Special K
  bool choose_build (const ini_text_s& ini, const std::string& branch, build_s& out, std::wstring& why)
  {
    const std::string sk_version = narrow (SK_GetVersionStrW ());
    const std::string prefix     = "Version." + branch;

    const std::map <std::string, std::string>* best     = nullptr;
    std::string                                best_sdk;
    bool                                       any      = false;

    for (const auto& [name, keys] : ini.sections)
    {
      const bool in_branch =
        _stricmp (name.c_str (), prefix.c_str ()) == 0 ||
        ( name.size () > prefix.size () && name [prefix.size ()] == '.' &&
          _strnicmp (name.c_str (), prefix.c_str (), prefix.size ()) == 0 );

      if (! in_branch)
        continue;

      any = true;

      const std::string major = ini_text_s::get (keys, "ApiMajor");
      const std::string minor = ini_text_s::get (keys, "MinApiMinor");
      const std::string sdk   = ini_text_s::get (keys, "SdkVersion");

      if (( ! major.empty () && strtoul (major.c_str (), nullptr, 10) != SK_PLUGIN_API_MAJOR) ||
          ( ! minor.empty () && strtoul (minor.c_str (), nullptr, 10) >  SK_PLUGIN_API_MINOR))
        continue;

      if (! sdk.empty () && compare_versions (sdk, sk_version) > 0)
        continue;

      if (best == nullptr || compare_versions (sdk, best_sdk) > 0)
      {
        best     = &keys;
        best_sdk = sdk;
      }
    }

    if (best == nullptr)
    {
      why = any ? L"No build for this Special K" : L"No such branch in version.ini";
      return false;
    }

    const std::string install = ini_text_s::get (*best, "InstallPackage");
    const size_t      comma   = install.find (',');

    out.package      = trim (install.substr (0, comma));
    out.build        = comma == std::string::npos ? 0 : atoi (install.substr (comma + 1).c_str ());
    out.title        = ini_text_s::get (*best, "Title");
    out.notes        = ini_text_s::get (*best, "ReleaseNotes");
    out.fingerprints = ini_text_s::get (*best, "GameFingerprints");
    out.live_reload  = _stricmp (ini_text_s::get (*best, "LiveReload").c_str (), "false") != 0;

    const auto* archive = ini.find ("Archive." + out.package);

    if (out.package.empty () || archive == nullptr)
    {
      why = L"version.ini names no archive";
      return false;
    }

    out.url       = ini_text_s::get (*archive, "URL");
    out.sha256    = lower (ini_text_s::get (*archive, "SHA256"));
    out.signature = ini_text_s::get (*archive, "Signature");

    if (out.url.empty () || out.sha256.size () != 64)
    {
      why = L"version.ini has no URL or SHA256 for the archive";
      return false;
    }

    return true;
  }

  ///////////////////////////////////////////////////////////////////////////
  // Network (WinINet: no ImGui, no renderer)
  ///////////////////////////////////////////////////////////////////////////

  struct http_result_s
  {
    DWORD        status = 0;   // 0: no connection
    std::string  body;
    std::wstring etag;
    std::wstring last_modified;
  };

  std::wstring query_header (HINTERNET hReq, DWORD id)
  {
    wchar_t buf [512] = { };
    DWORD   len       = sizeof (buf);

    if (HttpQueryInfoW (hReq, id, buf, &len, nullptr))
      return buf;

    return L"";
  }

  http_result_s http_get ( const std::wstring& url, const std::wstring& etag,
                           const std::wstring& last_modified, DWORD timeout_ms )
  {
    http_result_s r;

    HINTERNET hNet =
      InternetOpenW (L"Special K Plug-In Updater", INTERNET_OPEN_TYPE_PRECONFIG, nullptr, nullptr, 0);

    if (hNet == nullptr)
      return r;

    for (DWORD opt : { INTERNET_OPTION_CONNECT_TIMEOUT, INTERNET_OPTION_SEND_TIMEOUT, INTERNET_OPTION_RECEIVE_TIMEOUT })
      InternetSetOptionW (hNet, opt, &timeout_ms, sizeof (timeout_ms));

    std::wstring headers;

    if (! etag.empty          ()) headers += L"If-None-Match: "     + etag          + L"\r\n";
    if (! last_modified.empty ()) headers += L"If-Modified-Since: " + last_modified + L"\r\n";

    HINTERNET hReq =
      InternetOpenUrlW ( hNet, url.c_str (),
                           headers.empty () ? nullptr : headers.c_str (),
                           headers.empty () ? 0       : static_cast <DWORD> (-1L),
                             INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE |
                             INTERNET_FLAG_NO_UI  | INTERNET_FLAG_NO_COOKIES, 0 );

    if (hReq != nullptr)
    {
      DWORD status = 0;
      DWORD len    = sizeof (status);

      HttpQueryInfoW (hReq, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &status, &len, nullptr);

      r.status        = status;
      r.etag          = query_header (hReq, HTTP_QUERY_ETAG);
      r.last_modified = query_header (hReq, HTTP_QUERY_LAST_MODIFIED);

      if (status == 200)
      {
        char  buf  [16384];
        DWORD read = 0;

        while (InternetReadFile (hReq, buf, sizeof (buf), &read) && read > 0)
          r.body.append (buf, read);
      }

      InternetCloseHandle (hReq);
    }

    InternetCloseHandle (hNet);

    return r;
  }

  ///////////////////////////////////////////////////////////////////////////
  // Per-plug-in state: <Special K>\Version\PlugIns\<name>.<crc of folder>\
  ///////////////////////////////////////////////////////////////////////////

  fs::path state_dir_for (const std::wstring& name, const std::wstring& folder)
  {
    std::wstring key = folder;
    for (auto& ch : key) ch = towlower (ch);

    const uint32_t crc =
      crc32c (0, key.data (), key.size () * sizeof (wchar_t));

    return fs::path (sk_root ()) / LR"(Version\PlugIns)" / SK_FormatStringW (L"%ws.%08x", name.c_str (), crc);
  }

  struct state_s
  {
    fs::path dir;

    std::wstring ini (void) const { return (dir / L"installed.ini").wstring (); }

    std::wstring get (const wchar_t* section, const wchar_t* key, const wchar_t* def = L"") const
    {
      wchar_t buf [1024] = { };
      GetPrivateProfileStringW (section, key, def, buf, 1024, ini ().c_str ());
      return buf;
    }

    void set (const wchar_t* section, const wchar_t* key, const std::wstring& value) const
    {
      std::error_code ec;
      fs::create_directories (dir, ec);

      WritePrivateProfileStringW (section, key, value.empty () ? nullptr : value.c_str (), ini ().c_str ());
    }

    std::wstring games_ini (void) const { return (dir / L"games.ini").wstring (); }
  };

  state_s state_for (const SK_ManagedPlugIn& p)
  {
    return { state_dir_for (p.name, p.folder) };
  }

  // Per game: a plug-in installed for every game keeps one installed.ini, but its
  //   fingerprint and crash marker are this game's
  std::wstring game_key (void)
  {
    std::wstring exe = SK_GetFullyQualifiedApp ();
    for (auto& ch : exe) ch = towlower (ch);

    return SK_FormatStringW (L"Game.%08x", crc32c (0, exe.data (), exe.size () * sizeof (wchar_t)));
  }

  // What the recovery check looks at: the plug-in's last start in this game drew no
  //   frame (its crash marker is still set), or the game executable changed since
  bool recovery_flagged ( const state_s& st, const std::wstring& game, const std::wstring& fingerprint,
                          bool* crashed = nullptr )
  {
    wchar_t last [256] = { };
    GetPrivateProfileStringW (game.c_str (), L"Fingerprint", L"", last, 256, st.games_ini ().c_str ());

    const bool crash =
      GetPrivateProfileIntW (game.c_str (), L"Starting", 0, st.games_ini ().c_str ()) != 0;

    if (crashed != nullptr)
       *crashed = crash;

    return crash || (last [0] != L'\0' && fingerprint != last);
  }

  int installed_build (const SK_ManagedPlugIn& p, const state_s& st)
  {
    const std::wstring build = st.get (L"Version.Local", L"InstalledBuild");

    if (! build.empty ())
      return _wtoi (build.c_str ());

    return p.build;
  }

  uint64_t frequency (const state_s& st)
  {
    const std::wstring freq = st.get (L"Update.User", L"Frequency", L"6h");

    if (_wcsicmp (freq.c_str (), L"never") == 0)
      return UINT64_MAX;

    const uint64_t n = wcstoull (freq.c_str (), nullptr, 10);

    switch (towlower (freq.empty () ? L'h' : freq.back ()))
    {
      case L'd': return n * 86400;
      case L'h': return n * 3600;
      case L'm': return n * 60;
      default:   return n != 0 ? n : default_frequency;
    }
  }

  uint64_t now_seconds (void)
  {
    return static_cast <uint64_t> (std::chrono::duration_cast <std::chrono::seconds> (
      std::chrono::system_clock::now ().time_since_epoch ()).count ());
  }

  // Fetches version.ini, or reuses the cached copy when the server says it did not change
  bool fetch_manifest (const SK_ManagedPlugIn& p, const state_s& st, DWORD timeout_ms,
                       ini_text_s& ini, std::wstring& why)
  {
    const fs::path cache = st.dir / L"repository.ini";

    std::string cached;
    const bool  have_cache = read_bytes (cache, cached);

    const http_result_s r =
      http_get ( p.update_url,
                 have_cache ? st.get (L"Repository", L"ETag")         : L"",
                 have_cache ? st.get (L"Repository", L"LastModified") : L"",
                 timeout_ms );

    if (r.status == 200)
    {
      write_bytes (cache, r.body);

      st.set (L"Repository", L"ETag",         r.etag);
      st.set (L"Repository", L"LastModified", r.last_modified);

      ini = parse_ini (r.body);
    }

    else if (r.status == 304 && have_cache)
      ini = parse_ini (cached);

    else
    {
      why = r.status == 0 ? L"No connection" : SK_FormatStringW (L"version.ini: HTTP %u", r.status);
      return false;
    }

    st.set (L"Update.User", L"LastCheck", std::to_wstring (now_seconds ()));

    return true;
  }

  ///////////////////////////////////////////////////////////////////////////
  // Installing
  ///////////////////////////////////////////////////////////////////////////

  struct manifest_s
  {
    std::wstring name, title, publisher, signing_key, update_url;
    std::vector <std::pair <std::wstring, std::wstring>> games; // platform, id
    bool game_scope = false;
  };

  bool read_manifest_text (const std::string& text, manifest_s& m)
  {
    const nlohmann::json j = nlohmann::json::parse (text, nullptr, false);

    if (j.is_discarded () || ! j.is_object ())
      return false;

    auto str = [] (const nlohmann::json& o, const char* key) -> std::wstring
    {
      const auto it = o.find (key);
      return (it != o.end () && it->is_string ()) ? widen (it->get <std::string> ()) : L"";
    };

    m.name       = str (j, "name");
    m.title      = str (j, "title");
    m.publisher  = str (j, "publisher");
    m.game_scope = _wcsicmp (str (j, "scope").c_str (), L"game") == 0;

    if (const auto upd = j.find ("update"); upd != j.end () && upd->is_object ())
    {
      m.update_url  = str (*upd, "manifest");
      m.signing_key = str (*upd, "signing_key");
    }

    if (const auto games = j.find ("games"); games != j.end () && games->is_array ())
    {
      for (const auto& g : *games)
      {
        if (g.is_object ())
          m.games.push_back ({ str (g, "platform"), str (g, "id") });
      }
    }

    if (m.title.empty ())
        m.title = m.name;

    return ! m.name.empty ();
  }

  // Unpacks a 7z (a .skplugin package or an update) into a new temporary folder;
  //   refuses entries that would land outside it
  bool unpack (const fs::path& archive, fs::path& out, std::wstring& why)
  {
    std::vector <sk_file_entry_s> files;
    SK_Get7ZFileContents (archive.c_str (), files);

    if (files.empty ())
    {
      why = L"The archive is empty or not a 7z";
      return false;
    }

    for (const auto& f : files)
    {
      const fs::path rel (f.name);

      if (rel.is_absolute () || rel.has_root_name () || f.name.find (L"..") != std::wstring::npos)
      {
        why = L"The archive holds a path outside its folder: " + f.name;
        return false;
      }
    }

    wchar_t wszTemp [MAX_PATH + 2] = { };
    GetTempPathW (MAX_PATH, wszTemp);

    out = fs::path (wszTemp) / LR"(SK\PlugInUnpack)" /
            SK_FormatStringW (L"%08x%08x", GetCurrentProcessId (), GetTickCount ());

    std::error_code ec;
    fs::remove_all         (out, ec);
    fs::create_directories (out, ec);

    if (FAILED (SK_Decompress7zEx (archive.c_str (), out.c_str (), nullptr)))
    {
      why = L"The archive could not be unpacked";
      return false;
    }

    return true;
  }

  // files.sha256 (sha256sum format) lists every other file; files.sig signs its hash
  bool verify_package (const fs::path& dir, const std::wstring& key, std::wstring& why)
  {
    std::string list, sig;

    if (! read_bytes (dir / L"files.sha256", list) || ! read_bytes (dir / L"files.sig", sig))
    {
      why = L"The package has no files.sha256 / files.sig";
      return false;
    }

    uint8_t hash [32];
    sha256 (list.data (), list.size (), hash);

    if (! verify (hash, sig, narrow (key)))
    {
      why = L"The package's signature does not match its signing key";
      return false;
    }

    std::istringstream lines (list);
    std::string        line;
    size_t             listed = 0;

    while (std::getline (lines, line))
    {
      line = trim (line);

      if (line.empty ())
        continue;

      const size_t sp = line.find (' ');

      if (sp == std::string::npos)
        continue;

      std::string file = trim (line.substr (sp + 1));

      if (! file.empty () && file [0] == '*')
        file.erase (0, 1);

      uint8_t file_hash [32];

      if (! sha256_file (dir / widen (file), file_hash) ||
          _stricmp (to_hex (file_hash, 32).c_str (), line.substr (0, sp).c_str ()) != 0)
      {
        why = L"The package's file " + widen (file) + L" does not match files.sha256";
        return false;
      }

      ++listed;
    }

    // Everything in the package must be listed (and so signed)
    std::error_code ec;
    size_t          present = 0;

    for (const auto& e : fs::recursive_directory_iterator (dir, ec))
    {
      if (e.is_regular_file (ec) && e.path ().filename () != L"files.sha256" && e.path ().filename () != L"files.sig")
        ++present;
    }

    if (present != listed)
    {
      why = L"The package holds files that files.sha256 does not list";
      return false;
    }

    return true;
  }

  // Copies an unpacked package over the plug-in's folder
  bool install_files (const fs::path& from, const fs::path& to, std::wstring& why)
  {
    std::error_code ec;
    fs::create_directories (to, ec);

    fs::copy ( from, to,
                 fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec );

    if (ec)
    {
      why = L"Cannot write to " + to.wstring () + L": " + widen (ec.message ());
      return false;
    }

    fs::remove (to / L"files.sha256", ec);
    fs::remove (to / L"files.sig",    ec);

    return true;
  }

  // Downloads an archive into the plug-in's staging folder and checks it against
  //   version.ini's SHA256 and the signing key
  bool download_and_verify ( const state_s& st, const build_s& b, const std::wstring& key,
                             fs::path& archive, std::wstring& why )
  {
    const http_result_s r =
      http_get (widen (b.url), L"", L"", 60000);

    if (r.status != 200)
    {
      why = r.status == 0 ? L"Download failed: no connection" : SK_FormatStringW (L"Download failed: HTTP %u", r.status);
      return false;
    }

    uint8_t hash [32];
    sha256 (r.body.data (), r.body.size (), hash);

    if (_stricmp (to_hex (hash, 32).c_str (), b.sha256.c_str ()) != 0)
    {
      why = L"The download does not match version.ini's SHA256";
      return false;
    }

    if (! key.empty () && ! verify (hash, b.signature, narrow (key)))
    {
      why = L"The download's signature does not match the plug-in's signing key";
      return false;
    }

    archive = st.dir / L"staging" / widen (b.package + ".7z");

    if (! write_bytes (archive, r.body))
    {
      why = L"Cannot write " + archive.wstring ();
      return false;
    }

    return true;
  }

  // Installs a verified archive into folder; the package's plugin.json must keep the
  //   name, and a new signing key needs the user's OK (asked by the caller)
  bool install_archive ( const fs::path& archive, const fs::path& folder, const std::wstring& name,
                         manifest_s& new_manifest, std::wstring& why )
  {
    fs::path unpacked;

    if (! unpack (archive, unpacked, why))
      return false;

    std::string text;
    std::error_code ec;

    bool ok =
      read_bytes (unpacked / L"plugin.json", text) && read_manifest_text (text, new_manifest);

    if (! ok)
      why = L"The update has no valid plugin.json";

    else if (_wcsicmp (new_manifest.name.c_str (), name.c_str ()) != 0)
    {
      why = L"The update is for another plug-in (" + new_manifest.name + L")";
      ok  = false;
    }

    ok = ok && install_files (unpacked, folder, why);

    fs::remove_all (unpacked, ec);

    return ok;
  }

  ///////////////////////////////////////////////////////////////////////////
  // Task dialogs (Win32: they work before the game renders anything)
  ///////////////////////////////////////////////////////////////////////////

  int task_dialog ( const std::wstring& title, const std::wstring& main, const std::wstring& content,
                    const std::vector <std::pair <int, std::wstring>>& buttons, PCWSTR icon = TD_INFORMATION_ICON )
  {
    std::vector <TASKDIALOG_BUTTON> btns;

    for (const auto& [id, text] : buttons)
      btns.push_back ({ id, text.c_str () });

    TASKDIALOGCONFIG cfg   = { };
    cfg.cbSize             = sizeof (cfg);
    cfg.hwndParent         = nullptr;
    cfg.dwFlags            = TDF_USE_COMMAND_LINKS | TDF_SIZE_TO_CONTENT | TDF_ALLOW_DIALOG_CANCELLATION;
    cfg.pszWindowTitle     = title.c_str ();
    cfg.pszMainIcon        = icon;
    cfg.pszMainInstruction = main.c_str ();
    cfg.pszContent         = content.c_str ();
    cfg.cButtons           = static_cast <UINT> (btns.size ());
    cfg.pButtons           = btns.data ();
    cfg.nDefaultButton     = btns.empty () ? 0 : btns.front ().nButtonID;

    // Over the game's window: install questions come at its first frame. Not owned by it,
    //   as disabling the game's window could wait for a thread that waits for this frame
    cfg.pfCallback =
      [](HWND hWnd, UINT uNotification, WPARAM, LPARAM, LONG_PTR) -> HRESULT
      {
        if (uNotification == TDN_CREATED)
        {
          SetWindowPos        (hWnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
          SetForegroundWindow (hWnd);
        }

        return S_OK;
      };

    int button = 0;

    if (FAILED (SK_TaskDialogIndirect (&cfg, &button, nullptr, nullptr)))
      return 0;

    return button;
  }

  std::wstring key_text (const std::wstring& key)
  {
    return key.empty () ? L"none (unsigned: nothing ties it to its publisher)" : key;
  }

  ///////////////////////////////////////////////////////////////////////////
  // Control panel state
  ///////////////////////////////////////////////////////////////////////////

  struct live_s
  {
    std::mutex                                lock;
    std::map <std::wstring, std::wstring>     status;    // by state dir
    std::map <std::wstring, bool>             checking;
    std::vector <std::wstring>                live_updates; // plug-in folders
  };

  live_s& live (void)
  {
    static live_s l;
    return l;
  }

  void set_status (const state_s& st, const std::wstring& text)
  {
    std::scoped_lock lock (live ().lock);
    live ().status [st.dir.wstring ()] = text;
  }

  ///////////////////////////////////////////////////////////////////////////
  // Background check: one plug-in
  ///////////////////////////////////////////////////////////////////////////

  void check_one (const SK_ManagedPlugIn& p, bool forced)
  {
    const state_s st = state_for (p);

    if (! forced)
    {
      const uint64_t freq = frequency (st);
      const uint64_t last = wcstoull (st.get (L"Update.User", L"LastCheck", L"0").c_str (), nullptr, 10);

      if (freq == UINT64_MAX || now_seconds () - last < freq)
        return;
    }

    {
      std::scoped_lock lock (live ().lock);
      live ().checking [st.dir.wstring ()] = true;
    }

    ini_text_s   ini;
    build_s      b;
    std::wstring why;

    const std::string branch =
      narrow (st.get (L"Version.Local", L"Branch", L"Latest"));

    if (! fetch_manifest (p, st, 15000, ini, why) || ! choose_build (ini, branch, b, why))
      set_status (st, why);

    else if (b.build <= installed_build (p, st))
      set_status (st, L"Up to date");

    else if (_wtoi (st.get (L"Staged", L"Build", L"0").c_str ()) == b.build)
      set_status (st, L"Downloaded; installs at next start");

    else
    {
      fs::path archive;

      // An unsigned plug-in's update is staged too, but asks before it installs
      const std::wstring key =
        st.get (L"Trust", L"SigningKey", p.signing_key.c_str ());

      if (download_and_verify (st, b, key, archive, why))
      {
        st.set (L"Staged", L"Build",    std::to_wstring (b.build));
        st.set (L"Staged", L"Title",    widen (b.title));
        st.set (L"Staged", L"Archive",  archive.wstring ());
        st.set (L"Staged", L"Signed",   key.empty () ? L"0" : L"1");
        st.set (L"Staged", L"Folder",   p.folder);
        st.set (L"Staged", L"Name",     p.name);

        // Signed, loaded, and neither the plug-in nor this build asks for a restart: installs
        //   now, and SK_PlugInUpdate_ApplyStagedNow says how that went
        const bool now =
          ! key.empty () && p.live_reload && b.live_reload && p.status == SK_PlugInStatus::Loaded;

        if (now)
        {
          set_status (st, L"Downloaded " + widen (b.title) + L"; installing while the game runs");

          std::scoped_lock lock (live ().lock);
          live ().live_updates.push_back (p.folder);
        }

        else
        {
          set_status (st, L"Downloaded " + widen (b.title) + L"; installs at next start");

          SK_ImGui_CreateNotification (
            "PlugIn.Update", SK_ImGui_Toast::Info,
              SK_FormatString ("%ws downloaded; it installs the next time the game starts", widen (b.title).c_str ()).c_str (),
                SK_WideCharToUTF8 (p.title).c_str (),
                  8000, SK_ImGui_Toast::UseDuration | SK_ImGui_Toast::ShowCaption | SK_ImGui_Toast::ShowTitle );
        }
      }

      else
        set_status (st, why);
    }

    SK_LOGs0 (__SK_SUBSYSTEM__, L"%ws: %ws", p.name.c_str (), SK_PlugInUpdate_GetInfo (p).status.c_str ());

    std::scoped_lock lock (live ().lock);
    live ().checking [st.dir.wstring ()] = false;
  }

  ///////////////////////////////////////////////////////////////////////////
  // Staged updates: install before the plug-in loads
  ///////////////////////////////////////////////////////////////////////////

  // asks: false while Special K's DLL starts, when no window can show (a task dialog
  //   returns at once, as if declined): an update that would ask is then left (left = true),
  //     and a signing key's notice waits for the next call that asks
  void apply_staged (const fs::path& dir, bool asks, bool& left)
  {
    const state_s st { dir };

    const std::wstring new_key = st.get (L"Notice", L"NewSigningKey");

    if (! new_key.empty ())
    {
      if (! asks)
        left = true;

      else
      {
        task_dialog ( L"Special K Plug-In Update", st.get (L"Notice", L"Title") + L" changed its signing key",
                      L"The update installed, but later updates are only trusted if they are signed with the new key:\n\n" + new_key,
                      { { IDOK, L"OK" } }, TD_WARNING_ICON );

        WritePrivateProfileStringW (L"Notice", nullptr, nullptr, st.ini ().c_str ());
      }
    }

    const std::wstring archive = st.get (L"Staged", L"Archive");
    const std::wstring folder  = st.get (L"Staged", L"Folder");
    const std::wstring name    = st.get (L"Staged", L"Name");
    const std::wstring title   = st.get (L"Staged", L"Title");
    const int          build   = _wtoi (st.get (L"Staged", L"Build", L"0").c_str ());

    if (archive.empty () || folder.empty ())
      return;

    auto clear = [&] {
      std::error_code ec;
      fs::remove (archive, ec);
      WritePrivateProfileStringW (L"Staged", nullptr, nullptr, st.ini ().c_str ());
    };

    if (! PathFileExistsW (archive.c_str ()) || ! PathFileExistsW (folder.c_str ()))
    {
      clear ();
      return;
    }

    if (st.get (L"Staged", L"Signed") != L"1")
    {
      if (! asks)
      {
        left = true;
        return;
      }

      const int choice =
        task_dialog ( L"Special K Plug-In Update", L"Install an unsigned update?",
                      title + L" is ready to install into\n" + folder + L"\n\n"
                      L"The plug-in is not signed, so nothing ties this update to the publisher you installed it from.",
                      { { 100, L"Install it" }, { 101, L"Not now\nAsk again next time" }, { 102, L"Skip this version" } },
                      TD_WARNING_ICON );

      if (choice == 101) return;
      if (choice != 100) { clear (); return; }
    }

    manifest_s   m;
    std::wstring why;

    if (install_archive (archive, folder, name, m, why))
    {
      const std::wstring old_key = st.get (L"Trust", L"SigningKey");

      // A plug-in that starts signing, or changes its key, asks once
      if (! m.signing_key.empty () && m.signing_key != old_key)
      {
        if (! old_key.empty ())
        {
          if (asks)
          {
            task_dialog ( L"Special K Plug-In Update", m.title + L" changed its signing key",
                          L"The update installed, but later updates are only trusted if they are signed with the new key:\n\n" + m.signing_key,
                          { { IDOK, L"OK" } }, TD_WARNING_ICON );
          }

          else
          {
            st.set (L"Notice", L"Title",         m.title);
            st.set (L"Notice", L"NewSigningKey", m.signing_key);
            left = true;
          }
        }

        st.set (L"Trust", L"SigningKey", m.signing_key);
      }

      st.set (L"Version.Local", L"InstalledBuild", std::to_wstring (build));

      SK_LOGs0 (__SK_SUBSYSTEM__, L"Installed %ws into %ws", title.c_str (), folder.c_str ());
    }

    else
      SK_LOGs0 (__SK_SUBSYSTEM__, L"Could not install %ws: %ws", title.c_str (), why.c_str ());

    clear ();
  }

  ///////////////////////////////////////////////////////////////////////////
  // .skplugin drop-in: a 7z package, or a pointer (the manifest alone)
  ///////////////////////////////////////////////////////////////////////////

  bool already_processed (const fs::path& processed_ini, const std::string& hash)
  {
    wchar_t buf [8] = { };
    GetPrivateProfileStringW (L"Processed", widen (hash).c_str (), L"", buf, 8, processed_ini.c_str ());
    return buf [0] != L'\0';
  }

  // A plug-in's "games": a Steam app id, or (any other platform) an id that is part of
  //   the game executable's path, such as an Xbox package name
  bool game_matches (const manifest_s& m)
  {
    if (m.games.empty ())
      return true;

    std::wstring exe = SK_GetFullyQualifiedApp ();
    for (auto& ch : exe) ch = towlower (ch);

    for (const auto& [platform, id] : m.games)
    {
      if (_wcsicmp (platform.c_str (), L"steam") == 0)
      {
        if (wcstoul (id.c_str (), nullptr, 10) == SK_Steam_GetAppID_NoAPI ())
          return true;
      }

      else if (! id.empty ())
      {
        std::wstring lid = id;
        for (auto& ch : lid) ch = towlower (ch);

        if (exe.find (lid) != std::wstring::npos)
          return true;
      }
    }

    return false;
  }

  // inbox: <Special K>\PlugIns\Inbox, where SKIF puts a package that was opened from
  //   Explorer. A plug-in for every game installs from there into PlugIns\ThirdParty;
  //   one for a game waits there for that game. The file goes once handled.
  // asks: false while Special K's DLL starts, when no window can show and no thread can
  //   run: a package (it asks first) or a pointer (it asks, then downloads) is then left
  //     (left = true)
  void install_drop (const fs::path& file, bool inbox, const fs::path& processed_ini, bool asks, bool& left)
  {
    std::string data;

    if (! read_bytes (file, data) || data.empty ())
      return;

    uint8_t hash [32];
    sha256 (data.data (), data.size (), hash);

    const std::string hex = to_hex (hash, 32);

    if (! inbox && already_processed (processed_ini, hex))
      return;

    auto mark_done = [&] {
      std::error_code ec;

      if (inbox)
      {
        fs::remove (file, ec);
        return;
      }

      fs::create_directories (processed_ini.parent_path (), ec);
      WritePrivateProfileStringW (L"Processed", widen (hex).c_str (), file.filename ().c_str (), processed_ini.c_str ());
    };

    static const char sevenzip [] = { '7', 'z', '\xBC', '\xAF', '\x27', '\x1C' };

    const bool package = data.size () > 6 && memcmp (data.data (), sevenzip, 6) == 0;

    size_t first = 0;
    if (data.size () >= 3 && (unsigned char)data [0] == 0xEF && (unsigned char)data [1] == 0xBB && (unsigned char)data [2] == 0xBF)
      first = 3;
    while (first < data.size () && isspace ((unsigned char)data [first])) ++first;

    const bool pointer = ! package && first < data.size () && data [first] == '{';

    if (! package && ! pointer)
    {
      SK_LOGs0 (__SK_SUBSYSTEM__, L"%ws is neither a plug-in package nor a pointer", file.filename ().c_str ());
      mark_done ();
      return;
    }

    if (! asks)
    {
      left = true;
      return;
    }

    manifest_s   m;
    fs::path     unpacked;
    std::wstring why;
    std::error_code ec;

    if (package)
    {
      std::string text;

      if (! unpack (file, unpacked, why) ||
          ! read_bytes (unpacked / L"plugin.json", text) || ! read_manifest_text (text, m))
      {
        task_dialog ( L"Special K Plug-In", L"This plug-in package cannot be installed",
                      file.wstring () + L"\n\n" + (why.empty () ? L"It has no valid plugin.json." : why),
                      { { IDOK, L"OK" } }, TD_ERROR_ICON );
        fs::remove_all (unpacked, ec);
        mark_done ();
        return;
      }

      if (! m.signing_key.empty () && ! verify_package (unpacked, m.signing_key, why))
      {
        task_dialog ( L"Special K Plug-In", m.title + L" was not installed",
                      file.wstring () + L"\n\n" + why, { { IDOK, L"OK" } }, TD_ERROR_ICON );
        fs::remove_all (unpacked, ec);
        mark_done ();
        return;
      }
    }

    else if (! read_manifest_text (data.substr (first), m) || m.update_url.empty ())
    {
      task_dialog ( L"Special K Plug-In", L"This plug-in pointer cannot be installed",
                    file.wstring () + L"\n\nIt is not a plugin.json with an update address.",
                    { { IDOK, L"OK" } }, TD_ERROR_ICON );
      mark_done ();
      return;
    }

    if (! SK_PlugInManager_ValidName (m.name))
    {
      fs::remove_all (unpacked, ec);
      mark_done ();
      return;
    }

    // Not this game's: left for the game it is for
    if (inbox && m.game_scope && ! game_matches (m))
    {
      fs::remove_all (unpacked, ec);
      return;
    }

    const fs::path target =
      ( (inbox && ! m.game_scope) ? fs::path (sk_root ()) / LR"(PlugIns\ThirdParty)"
                                  : fs::path (SK_GetConfigPath ()) / L"PlugIns" ) / m.name;

    std::wstring games;
    for (const auto& [platform, id] : m.games)
      games += L"\n    " + platform + L" " + id;

    std::wstring content =
      L"Publisher:  " + (m.publisher.empty () ? L"(not given)" : m.publisher) +
      L"\nMade for:  " + (games.empty () ? (m.game_scope ? L"one game" : L"any game") : games) +
      L"\nInstalls into:  " + target.wstring () +
      (pointer ? L"\nDownloads from:  " + m.update_url : L"") +
      L"\nSigning key:  " + key_text (m.signing_key);

    const int choice =
      task_dialog ( L"Special K Plug-In", L"Install " + m.title + L"?", content,
                    { { 100, L"Install" }, { 101, L"Don't install" } },
                    m.signing_key.empty () ? TD_WARNING_ICON : TD_INFORMATION_ICON );

    if (choice != 100)
    {
      fs::remove_all (unpacked, ec);
      mark_done ();
      return;
    }

    SK_ManagedPlugIn p;
    p.name        = m.name;
    p.folder      = target.wstring ();
    p.update_url  = m.update_url;
    p.signing_key = m.signing_key;

    const state_s st = state_for (p);

    bool ok = false;

    if (package)
      ok = install_files (unpacked, target, why);

    else
    {
      ini_text_s ini;
      build_s    b;
      fs::path   archive;
      manifest_s installed;

      ok = fetch_manifest     (p, st, 15000, ini, why)              &&
           choose_build       (ini, "Latest", b, why)               &&
           download_and_verify(st, b, m.signing_key, archive, why)  &&
           install_archive    (archive, target, m.name, installed, why);

      if (ok)
        st.set (L"Version.Local", L"InstalledBuild", std::to_wstring (b.build));

      fs::remove (archive, ec);
    }

    fs::remove_all (unpacked, ec);
    mark_done ();

    if (ok)
    {
      st.set (L"Trust", L"SigningKey", m.signing_key);

      SK_LOGs0 (__SK_SUBSYSTEM__, L"Installed %ws from %ws into %ws",
                  m.name.c_str (), file.filename ().c_str (), target.c_str ());
    }

    else
    {
      task_dialog ( L"Special K Plug-In", m.title + L" was not installed", why,
                    { { IDOK, L"OK" } }, TD_ERROR_ICON );
    }
  }
}

//////////////////////////////////////////////////////////////////////////////

bool
SK_PlugInUpdate_SHA256File (const std::wstring& path, uint8_t hash [32])
{
  return sha256_file (path, hash);
}

bool
SK_PlugInUpdate_VerifyHash (const uint8_t hash [32], const std::string& signature_b64, const std::string& public_key_b64)
{
  return verify (hash, signature_b64, public_key_b64);
}

std::wstring
SK_PlugInUpdate_GameFingerprint (void)
{
  const auto base = reinterpret_cast <const BYTE *> (GetModuleHandleW (nullptr));

  const auto dos = reinterpret_cast <const IMAGE_DOS_HEADER *> (base);
  const auto nt  = reinterpret_cast <const IMAGE_NT_HEADERS *> (base + dos->e_lfanew);

  std::wstring fp =
    SK_FormatStringW ( L"%08x-%08x", nt->FileHeader.TimeDateStamp,
                                     nt->OptionalHeader.SizeOfImage );

  // The CodeView record's GUID and age: unique per build, even when the time stamp is not
  const auto& dir =
    nt->OptionalHeader.DataDirectory [IMAGE_DIRECTORY_ENTRY_DEBUG];

  if (dir.VirtualAddress != 0 && dir.Size >= sizeof (IMAGE_DEBUG_DIRECTORY))
  {
    const auto dbg = reinterpret_cast <const IMAGE_DEBUG_DIRECTORY *> (base + dir.VirtualAddress);

    for (size_t i = 0; i < dir.Size / sizeof (IMAGE_DEBUG_DIRECTORY); ++i)
    {
      if (dbg [i].Type != IMAGE_DEBUG_TYPE_CODEVIEW || dbg [i].AddressOfRawData == 0)
        continue;

      struct cv_s { DWORD sig; GUID guid; DWORD age; };

      const auto cv = reinterpret_cast <const cv_s *> (base + dbg [i].AddressOfRawData);

      if (cv->sig == 0x53445352) // "RSDS"
      {
        fp += SK_FormatStringW ( L"-%08x%04x%04x%02x%02x%02x%02x%02x%02x%02x%02x-%x",
                                   cv->guid.Data1, cv->guid.Data2, cv->guid.Data3,
                                   cv->guid.Data4 [0], cv->guid.Data4 [1], cv->guid.Data4 [2], cv->guid.Data4 [3],
                                   cv->guid.Data4 [4], cv->guid.Data4 [5], cv->guid.Data4 [6], cv->guid.Data4 [7],
                                   cv->age );
      }

      break;
    }
  }

  return fp;
}

namespace
{
  fs::path staged_root (void)
  {
    return fs::path (sk_root ()) / LR"(Version\PlugIns)";
  }

  // Dropped .skplugin files: the game's folder and config folder install for this
  //   game (and are remembered by hash in the game's profile); the inbox, where SKIF
  //   puts a package opened from Explorer, per the plug-in's scope. Each file once,
  //   with whether it came from the inbox
  std::vector <std::pair <fs::path, bool>> dropped_files (void)
  {
    std::error_code ec;

    const std::pair <fs::path, bool> places [] = {
      { fs::path (SK_GetHostPath   ()),                 false },
      { fs::path (SK_GetConfigPath ()),                 false },
      { fs::path (sk_root ()) / LR"(PlugIns\Inbox)",    true  }
    };

    std::vector <std::pair <fs::path, bool>> files;

    for (const auto& [folder, inbox] : places)
    {
      for (const auto& entry : fs::directory_iterator (folder, ec))
      {
        if (! entry.is_regular_file (ec) || _wcsicmp (entry.path ().extension ().c_str (), L".skplugin") != 0)
          continue;

        const fs::path file = fs::weakly_canonical (entry.path (), ec);

        if (std::find_if (files.begin (), files.end (), [&] (const auto& f) { return f.first == file; }) != files.end ())
          continue;

        files.emplace_back (file, inbox);
      }
    }

    return files;
  }

  fs::path processed_ini (void)
  {
    return fs::path (SK_GetConfigPath ()) / L"skplugin.ini";
  }
}

bool
SK_PlugInUpdate_BeforeFind (bool asks)
{
  // Staged updates: downloaded already, unpacked and copied here
  std::error_code ec;

  bool left = false;

  for (const auto& entry : fs::directory_iterator (staged_root (), ec))
  {
    if (entry.is_directory (ec))
      apply_staged (entry.path (), asks, left);
  }

  const fs::path processed = processed_ini ();

  for (const auto& [file, inbox] : dropped_files ())
    install_drop (file, inbox, processed, asks, left);

  return left;
}

bool
SK_PlugInUpdate_RecoveryPending (const std::vector <SK_ManagedPlugIn>& plugins)
{
  const std::wstring fingerprint = SK_PlugInUpdate_GameFingerprint ();
  const std::wstring game        = game_key ();

  for (const auto& p : plugins)
  {
    if (p.status != SK_PlugInStatus::NotLoaded || p.kind == SK_PlugInFolder::Development)
      continue;

    if (recovery_flagged (state_for (p), game, fingerprint))
      return true;
  }

  return false;
}

bool
SK_PlugInUpdate_RecoveryCheck (std::vector <SK_ManagedPlugIn>& plugins)
{
  const std::wstring fingerprint = SK_PlugInUpdate_GameFingerprint ();
  const std::wstring game        = game_key ();

  struct flagged_s
  {
    SK_ManagedPlugIn* p;          // only used on this thread
    SK_ManagedPlugIn  copy;       // what the check thread reads
    state_s           st;
    bool              crashed   = false;
    std::atomic <bool>
                      checked   = false; // the fields below are set
    bool              has_fix   = false;
    bool              supported = false;
    bool              unsigned_ = false;
    build_s           fix;
    std::wstring      why;

    // Copied from the fields above once checked, on this thread
    struct result_s {
      bool         has_fix   = false;
      bool         supported = false;
      bool         unsigned_ = false;
      build_s      fix;
      std::wstring why;
    }                 result;
    bool              answered  = false;
  };

  std::vector <std::shared_ptr <flagged_s>> flagged;

  for (auto& p : plugins)
  {
    if (p.status != SK_PlugInStatus::NotLoaded || p.kind == SK_PlugInFolder::Development)
      continue;

    const state_s st      = state_for (p);
    bool          crashed = false;

    if (recovery_flagged (st, game, fingerprint, &crashed))
    {
      auto f     = std::make_shared <flagged_s> ();
      f->p       = &p;
      f->copy    = p;
      f->st      = st;
      f->crashed = crashed;
      flagged.push_back (f);
    }
  }

  if (flagged.empty ())
    return false;

  // One after another, all within the budget; what has not answered by then is
  //   treated as having no fix
  {
    auto work = std::make_shared <std::vector <std::shared_ptr <flagged_s>>> (flagged);
    auto done = std::make_shared <std::atomic <bool>> (false);

    const DWORD start = GetTickCount ();

    std::thread ( [work, done, start, fingerprint]
    {
      for (auto& f : *work)
      {
        // Nothing to ask: answered at once, with the reason
        if (f->copy.update_url.empty ())
        {
          f->why = L"Its plugin.json has no update address";
          f->checked.store (true);
          continue;
        }

        const DWORD spent = GetTickCount () - start;

        if (spent >= recovery_budget_ms)
          continue;

        ini_text_s ini;

        const std::string branch =
          narrow (f->st.get (L"Version.Local", L"Branch", L"Latest"));

        if (fetch_manifest (f->copy, f->st, recovery_budget_ms - spent, ini, f->why) &&
            choose_build   (ini, branch, f->fix, f->why))
        {
          f->supported = f->fix.fingerprints.find (narrow (fingerprint)) != std::string::npos;
          f->has_fix   = f->fix.build > installed_build (f->copy, f->st);
          f->unsigned_ = f->st.get (L"Trust", L"SigningKey", f->copy.signing_key.c_str ()).empty ();
        }

        f->checked.store (true);
      }

      done->store (true);
    } ).detach ();

    while (! done->load () && GetTickCount () - start < recovery_budget_ms + 250)
      SK_Sleep (10);

    if (! done->load ())
      SK_LOGs0 (__SK_SUBSYSTEM__, L"Recovery check ran out of time");
  }

  std::wstring with_fix, without_fix;
  int          fixes = 0;

  std::vector <std::shared_ptr <flagged_s>> affected;

  for (auto& f : flagged)
  {
    // Not answered in time: no fix known (and the check thread may still be
    //   writing that entry, so its fields are not read)
    if (! f->checked.load ())
    {
      f->answered = false;
    }

    else
    {
      f->answered = true;
      f->result   = { f->has_fix, f->supported, f->unsigned_, f->fix, f->why };
    }

    const auto& res = f->result;

    // The installed build already works with this executable
    if (res.supported && ! res.has_fix && ! f->crashed)
      continue;

    affected.push_back (f);

    const std::wstring reason =
      f->crashed ? L"it did not start last time" : L"the game changed";

    if (res.has_fix)
    {
      ++fixes;
      with_fix += L"\n  \x2022 " + f->p->title + L" (" + reason + L"): " + widen (res.fix.title) +
                  (res.unsigned_ ? L"  [unsigned]" : L"") +
                  (res.fix.notes.empty () ? L"" : L"\n      " + widen (res.fix.notes));
    }

    else
      without_fix += L"\n  \x2022 " + f->p->title + L" (" + reason + L")" +
                     (! f->answered ? L": no answer in time" : res.why.empty () ? L"" : L": " + res.why);
  }

  if (affected.empty ())
    return false;

  std::wstring content;

  if (! with_fix.empty    ()) content += L"An update is available for:" + with_fix + L"\n\n";
  if (! without_fix.empty ()) content += L"No update fixes these yet:"  + without_fix;

  std::vector <std::pair <int, std::wstring>> buttons;

  if (fixes > 0)
    buttons.push_back ({ 100, L"Update and start" });

  buttons.push_back ({ 101, L"Start without the affected plug-ins" });
  buttons.push_back ({ 102, L"Start anyway" });

  const int choice =
    task_dialog ( L"Special K Plug-Ins", L"Some plug-ins may not work with this version of the game",
                  content, buttons, TD_WARNING_ICON );

  bool installed_any = false;

  for (auto& f : affected)
  {
    const auto& res = f->result;

    if (choice == 100 && res.has_fix)
    {
      fs::path     archive;
      manifest_s   m;
      std::wstring why;

      const std::wstring key =
        f->st.get (L"Trust", L"SigningKey", f->p->signing_key.c_str ());

      if (download_and_verify (f->st, res.fix, key, archive, why) &&
          install_archive     (archive, f->p->folder, f->p->name, m, why))
      {
        f->st.set (L"Version.Local", L"InstalledBuild", std::to_wstring (res.fix.build));

        if (! m.signing_key.empty ())
          f->st.set (L"Trust", L"SigningKey", m.signing_key);

        installed_any = true;

        SK_LOGs0 (__SK_SUBSYSTEM__, L"Installed %hs for %ws", res.fix.title.c_str (), f->p->name.c_str ());
      }

      else
      {
        SK_LOGs0 (__SK_SUBSYSTEM__, L"Could not update %ws: %ws", f->p->name.c_str (), why.c_str ());

        f->p->status = SK_PlugInStatus::HeldBack;
        f->p->detail = L"Its update failed: " + why;
      }

      std::error_code ec;
      fs::remove (archive, ec);
    }

    else if (choice == 100 || choice == 101)
    {
      f->p->status = SK_PlugInStatus::HeldBack;
      f->p->detail = f->crashed ? L"Did not start last time; held back this session"
                                : L"The game changed; held back until an update fixes it";
    }
  }

  return installed_any;
}

void
SK_PlugInUpdate_MarkStarting (const SK_ManagedPlugIn& p)
{
  if (p.kind == SK_PlugInFolder::Development)
    return;

  const state_s st = state_for (p);

  std::error_code ec;
  fs::create_directories (st.dir, ec);

  WritePrivateProfileStringW (game_key ().c_str (), L"Starting", L"1", st.games_ini ().c_str ());
}

void
SK_PlugInUpdate_MarkWorking (const SK_ManagedPlugIn& p)
{
  if (p.kind == SK_PlugInFolder::Development)
    return;

  const state_s st = state_for (p);

  WritePrivateProfileStringW (game_key ().c_str (), L"Starting",    nullptr,                                   st.games_ini ().c_str ());
  WritePrivateProfileStringW (game_key ().c_str (), L"Fingerprint", SK_PlugInUpdate_GameFingerprint ().c_str (), st.games_ini ().c_str ());
}

void
SK_PlugInUpdate_StartBackgroundCheck (const std::vector <SK_ManagedPlugIn>& plugins)
{
  std::vector <SK_ManagedPlugIn> work;

  for (const auto& p : plugins)
  {
    if (p.kind != SK_PlugInFolder::Development && ! p.update_url.empty () &&
        (p.status == SK_PlugInStatus::Loaded || p.status == SK_PlugInStatus::HeldBack))
      work.push_back (p);
  }

  if (work.empty ())
    return;

  std::thread ( [work]
  {
    SetCurrentThreadDescription (L"[SK] Plug-In Update Check");

    for (const auto& p : work)
      check_one (p, false);
  } ).detach ();
}

void
SK_PlugInUpdate_CheckNow (const SK_ManagedPlugIn& p)
{
  if (p.update_url.empty () || p.kind == SK_PlugInFolder::Development)
    return;

  std::thread ( [p]
  {
    SetCurrentThreadDescription (L"[SK] Plug-In Update Check");
    check_one (p, true);
  } ).detach ();
}

bool
SK_PlugInUpdate_InstallInto (const SK_ManagedPlugIn& p, const std::wstring& folder, std::wstring& status)
{
  // Installs from Special K's catalog are always signed
  if (p.signing_key.empty ())
  {
    status = L"Special K's catalog has no signing key for " + p.name;
    return false;
  }

  SK_ManagedPlugIn target = p;
  target.folder           = folder;

  const state_s st = state_for (target);

  ini_text_s   ini;
  build_s      b;
  fs::path     archive;
  manifest_s   installed;
  std::wstring why;

  const bool ok =
    fetch_manifest      (target, st, 15000, ini, why)         &&
    choose_build        (ini, "Latest", b, why)               &&
    download_and_verify (st, b, p.signing_key, archive, why)  &&
    install_archive     (archive, folder, p.name, installed, why);

  std::error_code ec;
  fs::remove (archive, ec);

  if (ok)
  {
    st.set (L"Version.Local", L"InstalledBuild", std::to_wstring (b.build));
    st.set (L"Trust",         L"SigningKey",     installed.signing_key);

    status = L"Installed " + widen (b.title);
  }

  else
    status = why;

  SK_LOGs0 (__SK_SUBSYSTEM__, L"%ws from the catalog: %ws", p.name.c_str (), status.c_str ());

  return ok;
}

bool
SK_PlugInUpdate_TakeLiveUpdate (std::wstring& folder)
{
  std::scoped_lock lock (live ().lock);

  if (live ().live_updates.empty ())
    return false;

  folder = live ().live_updates.front ();
  live ().live_updates.erase (live ().live_updates.begin ());

  return true;
}

bool
SK_PlugInUpdate_ApplyStagedNow (const SK_ManagedPlugIn& p)
{
  const state_s st = state_for (p);

  if (st.get (L"Staged", L"Signed") != L"1")
    return false;

  const int          before = installed_build (p, st);
  const std::wstring title  = st.get (L"Staged", L"Title");

  bool left = false;

  apply_staged (st.dir, true, left);

  const bool installed = installed_build (p, st) != before;

  set_status (st, installed ? L"Updated to " + title + L" while the game runs"
                            : L"The update could not install; see the log");

  SK_ImGui_CreateNotification (
    "PlugIn.Update", installed ? SK_ImGui_Toast::Info : SK_ImGui_Toast::Warning,
      installed ? SK_FormatString ("Updated to %ws while the game runs",             title.c_str ()).c_str ()
                : SK_FormatString ("%ws could not install; see SpecialK.log",         title.c_str ()).c_str (),
        SK_WideCharToUTF8 (p.title).c_str (),
          8000, SK_ImGui_Toast::UseDuration | SK_ImGui_Toast::ShowCaption | SK_ImGui_Toast::ShowTitle );

  return installed;
}

SK_PlugInUpdateInfo
SK_PlugInUpdate_GetInfo (const SK_ManagedPlugIn& p)
{
  SK_PlugInUpdateInfo info;

  const state_s st = state_for (p);

  info.installed_build = installed_build (p, st);
  info.staged          = ! st.get (L"Staged", L"Archive").empty ();
  info.never           = frequency (st) == UINT64_MAX;

  const uint64_t last =
    wcstoull (st.get (L"Update.User", L"LastCheck", L"0").c_str (), nullptr, 10);

  if (last != 0)
  {
    const uint64_t ago = now_seconds () - last;

    info.last_check =
      ago < 120    ? L"just now" :
      ago < 7200   ? SK_FormatStringW (L"%llu minutes ago", ago / 60) :
      ago < 172800 ? SK_FormatStringW (L"%llu hours ago",   ago / 3600) :
                     SK_FormatStringW (L"%llu days ago",    ago / 86400);
  }

  std::scoped_lock lock (live ().lock);

  if (const auto it = live ().status.find (st.dir.wstring ()); it != live ().status.end ())
    info.status = it->second;

  if (const auto it = live ().checking.find (st.dir.wstring ()); it != live ().checking.end ())
    info.checking = it->second;

  return info;
}

void
SK_PlugInUpdate_SetNever (const SK_ManagedPlugIn& p, bool never)
{
  state_for (p).set (L"Update.User", L"Frequency", never ? L"never" : L"6h");
}
