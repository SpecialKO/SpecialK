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
// Byte patterns in a module's code, for plug-ins (find_code)
//
//   A pattern is looked for once, in all of the code (~5 ms for 12 MB), and all of its matches are kept,
//     so asking for it again costs nothing.  They are also kept between starts, in CodeSearch.txt in the
//       game's profile, for one build of the module (its time stamp, size and checksum).
//
//   A kept match is only used if the bytes there are still the pattern's.  When the module is another
//     build, the patterns of the one before are all looked for in one pass, on several threads.
//
//   The bytes are read from memory, not from the module's file, which some protections encrypt: what
//     has been patched before is not found.  Special K keeps the matches when a plug-in is reloaded,
//       and its new copy finds them again once the old one's patches are undone.
//
//   (From FAR, the plug-in for NieR: Automata)
//

#include <SpecialK/stdafx.h>
#include <SpecialK/plugin/code_search.h>

#include <algorithm>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#ifdef  __SK_SUBSYSTEM__
#undef  __SK_SUBSYSTEM__
#endif
#define __SK_SUBSYSTEM__ L"CodeSearch"

namespace
{

constexpr char file_heading [] = "Special K code search 1";

// How often each byte is in a game's code (12.6 MB of x86-64, 65535 = 0x00, the most common).  A
//   pass looks for a pattern's rarest fixed byte first: 0x48, the REX.W prefix that starts most
//     patterns, is in 7% of the code, and a rare byte in under 0.1%
constexpr uint16_t byte_frequency [256] = {
  65535,  9150,  3805,  3551,  2862,  6057,  1676,  1685,  4001,   956,  1051,   924,  1600,  3606,   719, 23251,
   6487,  3031,   640,   655,  1187,  1929,   485,   531,  1761,   622,   565,   423,   697,  1014,   476,  1034,
   5320,   361,   340,   438, 13513,   548,   328,   361,  5421,  1309,   565,   779,   639,   461,   388,   954,
   3640,   396,   502,  3373,   581,   609,   293,   319,  1880,  1276,   377,  1811,   785,   849,   348,   497,
   4779,  7689,  1166,  1517,  7672,  3975,   719,   994, 41178,  3936,   783,  1050,  6829,  2137,   567,   753,
   3007,   636,   410,   969,  1726,  1223,   928,  2333,  2145,  1872,   343,  1325,  2847,   705,   904,  1561,
   1639,   331,   304,  1000,   727,   398,  2356,   330,   899,   510,   294,   517,  1044,   346,   594,   584,
   1608,   348,   659,   929,  6884,  3058,   600,   678,  1163,   508,   341,   601,  1622,   640,   751,   731,
   2255,  2163,   588,  8555,  2923,  5853,   720,  1549,  1212, 10625,   493, 23439,   785, 13529,   636,  1013,
   2346,   413,   373,   498,   651,   363,   343,   515,   827,   355,   284,   252,   653,   257,   266,   349,
   1012,   284,   258,   309,   490,   348,   318,   377,   764,   377,   356,   384,   616,   354,   337,   505,
   1116,   424,   349,   515,   822,   308,  1003,   977,  1565,   888,  1422,   774,   713,   382,   567,   754,
   6773,  2989,  1368,  3605,  2829,   698,  1796,  3915,  2631,  2480,   971,  1879, 16250,   574,  1116,  1711,
   1858,   862,  1751,   769,   472,   433,   752,   778,  1240,   937,   580,  1069,   425,   332,   502,   501,
   1200,   681,   471,   447,   447,   319,   334,   384, 10477,  2059,   471,  2051,  1866,   506,   404,   432,
   1611,   678,  1095,  7455,   479,   356,  1067,   827,  1648,  1136,   787,   548,   639,   593,  1155, 16202,
};

// A pattern: where it is looked for ('C' the code, 'I' the whole image), its bytes, then its
//   mask (0xFF fixed, 0x00 any byte), wildcards stored as 0
using key_t = std::string;

key_t
MakeKey (const uint8_t* bytes, const uint8_t* mask, size_t len, bool code_only)
{
  key_t key (1 + len * 2, '\0');

  key [0] = code_only ? 'C' : 'I';

  for ( size_t i = 0; i < len; ++i )
  {
    const uint8_t m = (mask == nullptr || mask [i] != 0) ? 0xFF : 0x00;

    key [1 + i]       = static_cast <char> (bytes [i] & m);
    key [1 + len + i] = static_cast <char> (m);
  }

  return key;
}

struct pattern_view_s
{
  const uint8_t* bytes;
  const uint8_t* mask;
  size_t         len;
  bool           code_only;

  explicit pattern_view_s (const key_t& key) :
    bytes     (reinterpret_cast <const uint8_t *> (key.data ()) + 1),
    mask      (bytes + (key.size () - 1) / 2),
    len       ((key.size () - 1) / 2),
    code_only (key [0] == 'C') { }

  bool matches (const uint8_t* p) const
  {
    for ( size_t i = 0; i < len; ++i )
    {
      if (mask [i] != 0 && p [i] != bytes [i])
        return false;
    }

    return true;
  }
};


struct entry_s
{
  std::vector <uint32_t> rvas;            // Every match, from the start of the module, in order
  bool                   checked = false; // Kept from an earlier start: compared with the code this time
  bool                   none    = false; // No match, kept (SK_SEARCH_KEEP_NONE)
};

using entries_t = std::unordered_map <key_t, entry_s>;
using ranges_t  = std::vector <std::pair <uint8_t*, uint8_t*>>;

// A module's build
struct build_s
{
  DWORD stamp    = 0,
        size     = 0,
        checksum = 0;

  bool operator== (const build_s&) const = default;
};

struct module_s
{
  uint8_t*    base = nullptr;
  std::string name;            // Lower case, without its folder
  build_s     build;
  ranges_t    code;            // Executable sections, [begin, end), as far as they can be read
  ranges_t    image;           // All sections
  entries_t   entries;
};

// What the file has for a module that has not been searched this time
struct saved_s
{
  build_s   build;
  entries_t entries;
};

struct cache_s
{
  SRWLOCK                                 lock     = SRWLOCK_INIT;
  bool                                    loaded   = false;
  bool                                    dirty    = false;
  bool                                    reliable = true; // See SK_CodeSearch_CodeHasChanged
  std::map <HMODULE, std::unique_ptr <module_s>>
                                          modules;
  std::vector <std::unique_ptr <module_s>>
                                          unloaded;        // Kept: another thread may be searching one
  std::map <std::string, saved_s>         saved;
  ULONGLONG                               changed  = 0;    // When something was last added

  // This start
  uint32_t                                hits     = 0,
                                          misses   = 0,
                                          rescans  = 0;
  double                                  scan_ms  = 0.0;
};

cache_s&
Cache (void)
{
  static cache_s* cache = new cache_s (); // Never freed: plug-ins may search during teardown
  return         *cache;
}

double
MillisecondsSince (const LARGE_INTEGER& start)
{
  return 1000.0 * static_cast <double> (SK_QueryPerf ().QuadPart - start.QuadPart) /
                  static_cast <double> (SK_PerfFreq);
}

// Runs fn; false if it raised an exception.  A protection may take a page away at any time.
template <typename Fn>
bool
Guarded (Fn&& fn) noexcept
{
  __try
  {
    fn ();
  }

  __except (EXCEPTION_EXECUTE_HANDLER)
  {
    return false;
  }

  return true;
}

// The parts of [begin, end) that can be read
void
AddReadable (ranges_t& ranges, uint8_t* begin, uint8_t* end)
{
  static constexpr DWORD _Unreadable =
    PAGE_NOACCESS | PAGE_GUARD;

  for ( uint8_t* at = begin ; at < end ; )
  {
    MEMORY_BASIC_INFORMATION minfo = { };

    if (VirtualQuery (at, &minfo, sizeof (minfo)) == 0)
      break;

    uint8_t* next =
      std::min (end, static_cast <uint8_t *> (minfo.BaseAddress) + minfo.RegionSize);

    if (minfo.State == MEM_COMMIT && minfo.Protect != 0 && (minfo.Protect & _Unreadable) == 0)
    {
      if ((! ranges.empty ()) && ranges.back ().second == at)
           ranges.back ().second = next;
      else ranges.emplace_back (at, next);
    }

    at = next;
  }
}

const IMAGE_NT_HEADERS*
HeadersOf (HMODULE hModule)
{
  const auto* base = reinterpret_cast <const uint8_t *> (hModule);

  return
    reinterpret_cast <const IMAGE_NT_HEADERS *> (
      base + reinterpret_cast <const IMAGE_DOS_HEADER *> (base)->e_lfanew
    );
}

build_s
BuildOf (const IMAGE_NT_HEADERS* nt)
{
  return
    { nt->FileHeader.TimeDateStamp, nt->OptionalHeader.SizeOfImage, nt->OptionalHeader.CheckSum };
}

bool
ReadModule (HMODULE hModule, module_s& module)
{
  return Guarded ([&]
  {
    module.base = reinterpret_cast <uint8_t *> (hModule);

    const auto* nt = HeadersOf (hModule);

    module.build = BuildOf (nt);

    const IMAGE_SECTION_HEADER* section =
      IMAGE_FIRST_SECTION (nt);

    for ( WORD i = 0 ; i < nt->FileHeader.NumberOfSections ; ++i, ++section )
    {
      uint8_t* begin = module.base + section->VirtualAddress;
      uint8_t* end   = begin       + section->Misc.VirtualSize;

      AddReadable (module.image, begin, end);

      if ((section->Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0)
        AddReadable (module.code, begin, end);
    }

    wchar_t wszPath [MAX_PATH + 2] = { };
    GetModuleFileNameW (hModule, wszPath, MAX_PATH);

    module.name =
      SK_WideCharToUTF8 (PathFindFileNameW (wszPath));

    for (auto& c : module.name)
      c = static_cast <char> (tolower (static_cast <unsigned char> (c)));
  });
}

// Every match of one pattern, in one pass: memchr for its rarest fixed byte, then the rest
std::vector <uint32_t>
ScanOne (const module_s& module, const key_t& key)
{
  const pattern_view_s pat (key);

  size_t anchor = SIZE_MAX;

  for ( size_t i = 0; i < pat.len; ++i )
  {
    if (pat.mask [i] != 0 && (anchor == SIZE_MAX || byte_frequency [pat.bytes [i]] <
                                                    byte_frequency [pat.bytes [anchor]]))
      anchor = i;
  }

  std::vector <uint32_t> rvas;

  if (anchor == SIZE_MAX)
    return rvas;

  const uint8_t want = pat.bytes [anchor];

  for (const auto& [begin, end] : (pat.code_only ? module.code : module.image))
  {
    if (static_cast <size_t> (end - begin) < pat.len)
      continue;

    // Where the anchor byte can be: the pattern must fit in the section around it
    const uint8_t* it   = begin + anchor;
    const uint8_t* last = end   - pat.len + anchor;

    while (it <= last)
    {
      it = static_cast <const uint8_t *> (
        memchr (it, want, static_cast <size_t> (last - it) + 1)
      );

      if (it == nullptr)
        break;

      const uint8_t* p = it - anchor;

      if (pat.matches (p))
        rvas.push_back (static_cast <uint32_t> (p - module.base));

      ++it;
    }
  }

  return rvas;
}

// Every match of many patterns in one pass of the same sections. Each starts with a fixed byte.
//   Most also have their first three fixed, and a bitmap of those turns away most of the code
//     with one test; the rest are found by their first four bytes (patterns often start alike:
//       in one plug-in 72 of 330 with F3 0F 10, movss). Patterns with a wildcard in their first three
//         are sorted by their first two bytes, or the first alone.
std::vector <std::vector <uint32_t>>
ScanMany (const module_s& module, const std::vector <const key_t*>& keys, const ranges_t& sections, bool threads)
{
  std::vector <std::vector <uint32_t>> found (keys.size ());

  std::vector <uint64_t>                                    first3 ((1 << 24) / 64, 0);
  std::unordered_map <uint32_t, std::vector <uint32_t>>     by_four,   // Fourth byte fixed
                                                            by_three;  // Fourth byte a wildcard (or none)
  std::vector <std::vector <uint32_t>>                      by_two (65536),
                                                            by_one (256);
  std::vector <uint8_t>                                     any_short (256, 0); // A first byte of these

  for ( uint32_t k = 0; k < keys.size (); ++k )
  {
    const pattern_view_s pat (*keys [k]);

    const uint32_t key3 = pat.len >= 3 ?
      pat.bytes [0] | (pat.bytes [1] << 8) | (pat.bytes [2] << 16) : 0;

    if (pat.len >= 3 && pat.mask [1] != 0 && pat.mask [2] != 0)
    {
      first3 [key3 >> 6] |= 1ULL << (key3 & 63);

      if (pat.len >= 4 && pat.mask [3] != 0)
        by_four  [key3 | (static_cast <uint32_t> (pat.bytes [3]) << 24)].push_back (k);
      else
        by_three [key3].push_back (k);
    }

    else
    {
      if (pat.len >= 2 && pat.mask [1] != 0)
        by_two [pat.bytes [0] | (pat.bytes [1] << 8)].push_back (k);
      else
        by_one [pat.bytes [0]].push_back (k);

      any_short [pat.bytes [0]] = 1;
    }
  }

  // The pass in pieces, one for each of the thread pool's threads: a piece is where matches
  //   start, the bytes after it are still read to the end of the section
  struct piece_s
  {
    const uint8_t*                        from;
    const uint8_t*                        to;
    const uint8_t*                        end;
    std::vector <std::pair <uint32_t, uint32_t>> hits; // Pattern, match
  };

  SYSTEM_INFO          si = { };
  GetSystemInfo      (&si);

  const size_t ways =
    std::clamp <size_t> (si.dwNumberOfProcessors, 1, 8);

  std::vector <piece_s> pieces;

  for (const auto& [begin, end] : sections)
  {
    const size_t size = static_cast <size_t> (end - begin);
    const size_t step = std::max <size_t> ((size + ways - 1) / ways, 65536);

    for ( size_t at = 0; at < size; at += step )
      pieces.push_back ({ begin + at, begin + std::min (size, at + step), end, { } });
  }

  auto scan_piece = [&](piece_s& piece)
  {
    auto test = [&](const std::vector <uint32_t>& list, const uint8_t* p)
    {
      for ( const uint32_t k : list )
      {
        const pattern_view_s pat (*keys [k]);

        if (p + pat.len <= piece.end && pat.matches (p))
          piece.hits.emplace_back (k, static_cast <uint32_t> (p - module.base));
      }
    };

    const uint8_t* end = piece.end;

    for ( const uint8_t* p = piece.from; p < piece.to; ++p )
    {
      if (p + 3 <= end)
      {
        const uint32_t key3 = p [0] | (p [1] << 8) | (p [2] << 16);

        if (first3 [key3 >> 6] & (1ULL << (key3 & 63)))
        {
          if (p + 4 <= end)
          {
            auto four = by_four.find (key3 | (static_cast <uint32_t> (p [3]) << 24));

            if (four != by_four.end ())
              test (four->second, p);
          }

          auto three = by_three.find (key3);

          if (three != by_three.end ())
            test (three->second, p);
        }
      }

      if (any_short [p [0]])
      {
        test (by_one [p [0]], p);

        if (p + 2 <= end)
          test (by_two [p [0] | (p [1] << 8)], p);
      }
    }
  };

  struct job_s
  {
    decltype (scan_piece)* scan;
    piece_s*               piece;
  };

  std::vector <job_s>    jobs;
  std::vector <PTP_WORK> works;

  jobs.reserve (pieces.size ());

  for (auto& piece : pieces)
  {
    // Under the loader lock no pool thread would start before the wait below ends
    if (! threads)
    {
      scan_piece (piece);
      continue;
    }

    jobs.push_back ({ &scan_piece, &piece });

    PTP_WORK work =
      CreateThreadpoolWork ([](PTP_CALLBACK_INSTANCE, PVOID context, PTP_WORK)
      {
        auto* job = static_cast <job_s *> (context);
        (*job->scan) (*job->piece);
      }, &jobs.back (), nullptr);

    if (work != nullptr)
    {
      SubmitThreadpoolWork (work);
      works.push_back      (work);
    }

    else
      scan_piece (piece); // No pool: here
  }

  for (PTP_WORK work : works)
  {
    WaitForThreadpoolWorkCallbacks (work, FALSE);
    CloseThreadpoolWork            (work);
  }

  // In order: the pieces are, and so is each piece's list
  for (const auto& piece : pieces)
  {
    for (const auto& [k, rva] : piece.hits)
      found [k].push_back (rva);
  }

  return found;
}

std::wstring
CachePath (void)
{
  return std::wstring (SK_GetConfigPath ()) + L"CodeSearch.txt";
}

std::string
PatternText (const key_t& key)
{
  const pattern_view_s pat (key);

  std::string text (pat.code_only ? "" : "image ");
  text.reserve (pat.len * 3 + 6);

  char hex [4];

  for ( size_t i = 0; i < pat.len; ++i )
  {
    if (i != 0)
      text += ' ';

    if (pat.mask [i] == 0)
      text += "??";
    else
    {
      snprintf (hex, sizeof (hex), "%02X", pat.bytes [i]);
      text += hex;
    }
  }

  return text;
}

bool
ParseKey (const char* text, size_t len, key_t& key)
{
  std::vector <uint8_t> bytes, mask;

  const bool code_only =
    ! (len > 6 && strncmp (text, "image ", 6) == 0);

  if (! code_only)
  {
    text += 6;
    len  -= 6;
  }

  for ( size_t i = 0; i < len; )
  {
    if (text [i] == ' ') { ++i; continue; }

    if (i + 1 >= len)
      return false;

    if (text [i] == '?' && text [i + 1] == '?')
    {
      bytes.push_back (0x00);
      mask.push_back  (0x00);
    }

    else
    {
      char  hex [3] = { text [i], text [i + 1], '\0' };
      char* end     = nullptr;

      bytes.push_back (static_cast <uint8_t> (strtoul (hex, &end, 16)));
      mask.push_back  (0xFF);

      if (end != &hex [2])
        return false;
    }

    i += 2;
  }

  if (bytes.empty () || mask [0] == 0)
    return false;

  key = MakeKey (bytes.data (), mask.data (), bytes.size (), code_only);

  return true;
}

// The file, once (the cache's lock is held)
void
Load (cache_s& cache)
{
  cache.loaded = true;

  FILE* f = _wfopen (CachePath ().c_str (), L"rb");

  if (f == nullptr)
    return;

  std::string text;
  char        buf [16384];

  for ( size_t n; (n = fread (buf, 1, sizeof (buf), f)) > 0; )
    text.append (buf, n);

  fclose (f);

  saved_s* module  = nullptr;
  bool     heading = true;

  for ( size_t at = 0; at < text.size (); )
  {
    size_t eol = text.find ('\n', at);

    if (eol == std::string::npos)
      eol = text.size ();

    std::string line = text.substr (at, eol - at);
    at = eol + 1;

    while ((! line.empty ()) && (line.back () == '\r' || line.back () == ' '))
      line.pop_back ();

    if (line.empty ())
      continue;

    if (std::exchange (heading, false))
    {
      if (line != file_heading)
        return;

      continue;
    }

    if (line.rfind ("module ", 0) == 0)
    {
      unsigned long stamp = 0, size = 0, checksum = 0;
      int           name  = 0;

      if (sscanf (line.c_str (), "module %lx %lx %lx %n", &stamp, &size, &checksum, &name) != 3 || name == 0)
        return;

      module        = &cache.saved [line.substr (static_cast <size_t> (name))];
      module->build = { stamp, size, checksum };

      continue;
    }

    const size_t eq = line.find ('=');

    key_t key;

    if (module == nullptr || eq == std::string::npos || (! ParseKey (line.c_str (), eq, key)))
      continue;

    entry_s entry;

    if (strstr (line.c_str () + eq + 1, "none") != nullptr)
      entry.none = entry.checked = true;

    else for ( const char* p = line.c_str () + eq + 1; *p != '\0'; )
    {
      char*               end = nullptr;
      const unsigned long rva = strtoul (p, &end, 16);

      if (end == p)
        break;

      // (Within the module, whatever is in the file)
      if (static_cast <uint64_t> (rva) + pattern_view_s (key).len <= module->build.size)
        entry.rvas.push_back (static_cast <uint32_t> (rva));

      p = end;
    }

    if (entry.none || (! entry.rvas.empty ()))
      module->entries.emplace (std::move (key), std::move (entry));
  }
}

// The module, with what the file has for it (the cache's lock is held); nullptr if it can not be read
module_s*
FindModule (cache_s& cache, HMODULE hModule, bool threads)
{
  if (! cache.loaded)
    Load (cache);

  if (auto it = cache.modules.find (hModule); it != cache.modules.end ())
  {
    build_s now;

    const bool read =
      Guarded ([&] { now = BuildOf (HeadersOf (hModule)); });

    if (read && now == it->second->build)
      return it->second.get ();

    // It was unloaded, and another one may be in its place.  What was found in it is still right for its file
    saved_s saved =
      { it->second->build, it->second->entries };

    for (auto& [key, entry] : saved.entries)
      entry.checked = entry.none;

    cache.saved [it->second->name] = std::move (saved);
    cache.unloaded.push_back        (std::move (it->second));
    cache.modules.erase             (it);
  }

  auto  owned  = std::make_unique <module_s> ();
  auto& module = *owned;

  if (! ReadModule (hModule, module))
    return nullptr;

  if (auto it = cache.saved.find (module.name); it != cache.saved.end ())
  {
    saved_s saved = std::move (it->second);
              cache.saved.erase (it);

    if (saved.build == module.build)
    {
      module.entries = std::move (saved.entries);

      SK_LOGi0 (L"%hs: %zu pattern(s) kept for this build", module.name.c_str (), module.entries.size ());
    }

    // Another build: the patterns all at once, before anything changes its code
    else if (cache.reliable)
    {
      const LARGE_INTEGER start =
        SK_QueryPerf ();

      for ( const bool code_only : { true, false } )
      {
        std::vector <const key_t*> keys;

        for (const auto& [key, entry] : saved.entries)
        {
          if ((key [0] == 'C') == code_only)
            keys.push_back (&key);
        }

        std::vector <std::vector <uint32_t>> found;

        const bool read = keys.empty () || Guarded ([&]
        {
          // A few text patterns in the whole image: one by one, they skip most of it
          if (code_only)
            found = ScanMany (module, keys, module.code, threads);

          else
          {
            for (const key_t* key : keys)
              found.push_back (ScanOne (module, *key));
          }
        });

        for ( size_t i = 0; read && i < keys.size (); ++i )
        {
          if (found [i].empty ())
            continue;

          auto& entry = module.entries [*keys [i]];

          entry.rvas    = std::move (found [i]);
          entry.checked = true;
        }
      }

      const double ms = MillisecondsSince (start);

      cache.scan_ms += ms;
      cache.dirty    = true;
      cache.changed  = GetTickCount64 ();

      SK_LOGi0 ( L"%hs: another build, %zu pattern(s) looked for in one pass in %.1f ms",
                   module.name.c_str (), saved.entries.size (), ms );
    }
  }

  return
    cache.modules.emplace (hModule, std::move (owned)).first->second.get ();
}

} // namespace


uint32_t
SK_CodeSearch_Find (const SK_CodeSearch* search, void** out, uint32_t count, bool threads)
{
  static constexpr uint32_t _MaxLength = 4096;

  if ( search         == nullptr || search->size < sizeof (SK_CodeSearch) ||
       search->bytes  == nullptr || search->length == 0 || search->length > _MaxLength ||
      (search->mask   != nullptr && search->mask [0] == 0) )
    return 0;

  const HMODULE hModule =
    search->module != nullptr ? search->module : GetModuleHandleW (nullptr);

  const bool code_only = (search->flags & SK_SEARCH_WHOLE_IMAGE) == 0;
  const bool keep_none = (search->flags & SK_SEARCH_KEEP_NONE)   != 0;

  const key_t key =
    MakeKey (search->bytes, search->mask, search->length, code_only);

  auto& cache = Cache ();

  std::vector <uint32_t> rvas;

  AcquireSRWLockExclusive (&cache.lock);

  // (Never freed, so this stays valid without the lock)
  module_s* module =
    FindModule (cache, hModule, threads);

  if (module == nullptr)
  {
    ReleaseSRWLockExclusive (&cache.lock);
    return 0;
  }

  bool known = false;

  if (auto it = module->entries.find (key); it != module->entries.end ())
  {
    auto& entry = it->second;

    // Kept from an earlier start: every match must still be one
    if (! entry.checked)
    {
      const pattern_view_s pat (it->first);

      const bool read = Guarded ([&]
      {
        for ( const uint32_t rva : entry.rvas )
        {
          if (! pat.matches (module->base + rva))
          {
            entry.rvas.clear ();
            break;
          }
        }
      });

      if (! read)
        entry.rvas.clear ();

      entry.checked = true;
    }

    known = entry.none || (! entry.rvas.empty ());
    rvas  = entry.rvas;

    ++(known ? cache.hits : cache.rescans);
  }

  else
    ++cache.misses;

  ReleaseSRWLockExclusive (&cache.lock);

  // Not kept: one pass, outside of the lock
  if (! known)
  {
    const LARGE_INTEGER start =
      SK_QueryPerf ();

    if (! Guarded ([&] { rvas = ScanOne (*module, key); }))
      rvas.clear ();

    const double ms = MillisecondsSince (start);

    AcquireSRWLockExclusive (&cache.lock);

    cache.scan_ms += ms;

    // No match is only kept on request: it can also mean that the code has been patched already
    if (keep_none || (! rvas.empty ()))
    {
      auto& entry = module->entries [key];

      entry.rvas    = rvas;
      entry.none    = rvas.empty ();
      entry.checked = true;

      cache.dirty   = true;
      cache.changed = GetTickCount64 ();
    }

    else
    {
      module->entries.erase (key);

      SK_LOGi0 ( L"No match in %hs, %.1f ms: %hs", module->name.c_str (), ms,
                   PatternText (key).c_str () );
    }

    ReleaseSRWLockExclusive (&cache.lock);
  }

  // The matches whose bytes are still the pattern's: one may have been patched since
  const pattern_view_s pat (key);

  uint32_t found = 0;

  std::ignore = Guarded ([&]
  {
    for ( const uint32_t rva : rvas )
    {
      uint8_t* p = module->base + rva;

      if (! pat.matches (p))
        continue;

      if (out != nullptr && found < count)
        out [found] = p;

      ++found;
    }
  });

  return found;
}

void
SK_CodeSearch_CodeHasChanged (void)
{
  // What was found until now is right
  SK_CodeSearch_Save ();

  auto& cache = Cache ();

  AcquireSRWLockExclusive (&cache.lock);
  cache.reliable = false;
  ReleaseSRWLockExclusive (&cache.lock);
}

bool
SK_CodeSearch_WantsSave (void)
{
  auto& cache = Cache ();

  if (! TryAcquireSRWLockShared (&cache.lock))
    return false;

  const bool wants =
    cache.dirty && cache.reliable && GetTickCount64 () - cache.changed > 3000;

  ReleaseSRWLockShared (&cache.lock);

  return wants;
}

void
SK_CodeSearch_Save (void)
{
  auto& cache = Cache ();

  AcquireSRWLockExclusive (&cache.lock);

  if (! (cache.dirty && cache.reliable))
  {
    ReleaseSRWLockExclusive (&cache.lock);
    return;
  }

  cache.dirty = false;

  SK_LOGi0 ( L"%u pattern(s) kept, %u looked for, %u looked for again; %.1f ms searching so far",
               cache.hits, cache.misses, cache.rescans, cache.scan_ms );

  std::string text = file_heading;
              text += "\r\n";

  auto _Write = [&](const std::string& name, const build_s& build, const entries_t& entries)
  {
    if (entries.empty ())
      return;

    char num [64] = { };

    snprintf (num, sizeof (num), "module %08lX %08lX %08lX ", build.stamp, build.size, build.checksum);
    text += num + name + "\r\n";

    // In order, so the file changes little between starts
    std::vector <std::pair <std::string, const entry_s*>> sorted;
    sorted.reserve (entries.size ());

    for (const auto& [key, entry] : entries)
      sorted.emplace_back (PatternText (key), &entry);

    std::sort (sorted.begin (), sorted.end (),
      [](const auto& a, const auto& b) { return a.first < b.first; });

    for (const auto& [pattern, entry] : sorted)
    {
      text += pattern + " =";

      if (entry->none)
        text += " none";

      for ( const uint32_t rva : entry->rvas )
      {
        snprintf (num, sizeof (num), " %X", rva);
        text += num;
      }

      text += "\r\n";
    }
  };

  // Two modules can have the same name; the first one's are kept
  std::unordered_map <std::string, bool> written;

  for (const auto& [hModule, module] : cache.modules)
  {
    if (! std::exchange (written [module->name], true))
      _Write (module->name, module->build, module->entries);
  }

  for (const auto& [name, saved] : cache.saved)
  {
    if (! std::exchange (written [name], true))
      _Write (name, saved.build, saved.entries);
  }

  ReleaseSRWLockExclusive (&cache.lock);

  // Written next to it, then moved over it: a start never reads half a file
  const std::wstring path = CachePath ();
  const std::wstring temp = path + SK_FormatStringW (L".%lu", GetCurrentProcessId ());

  FILE* f = _wfopen (temp.c_str (), L"wb");

  if (f == nullptr)
    return;

  const bool ok =
    fwrite (text.data (), 1, text.size (), f) == text.size ();

  fclose (f);

  if (! (ok && MoveFileExW (temp.c_str (), path.c_str (), MOVEFILE_REPLACE_EXISTING)))
    DeleteFileW (temp.c_str ());
}
