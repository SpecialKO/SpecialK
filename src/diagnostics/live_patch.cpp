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

// Applies patches made by sk-live (sk-devtools) to the running Special K, see docs/live-patching.md
//
//   tools/livepatch.props adds this file to development builds, it is not part of SpecialK.vcxproj.

#include <SpecialK/stdafx.h>
#include <SpecialK/diagnostics/live_patch.h>
#include <SpecialK/control_panel.h>

#include <json/json.hpp>
#include <filesystem>
#include <forward_list>
#include <map>
#include <fstream>
#include <ranges>

#ifdef  __SK_SUBSYSTEM__
#undef  __SK_SUBSYSTEM__
#endif
#define __SK_SUBSYSTEM__ L"Live Patch"

// The format of a patch; keep in step with live/patch.h in sk-devtools
//
//   Every address is relative to a DLL's base. For target and from that is the module next to it: 0 for Special K, or the
//     sequence number of an earlier patch. For the rest it is the patch itself.
//
struct SK_LivePatch_Table {
  uint32_t rva;
  uint32_t count;
};

struct SK_LivePatch_Header {
  static constexpr uint32_t Magic   = 0x504C4B53; // "SKLP"
  static constexpr uint32_t Version = 1;

  uint32_t           magic;
  uint32_t           version;
  uint32_t           sk_timestamp;                // The build it was made for
  uint32_t           sk_image_size;
  GUID               sk_pdb_guid;
  uint32_t           sequence;
  uint32_t           title;                       // What was saved, such as a header
  SK_LivePatch_Table units;
  SK_LivePatch_Table fixups;
  SK_LivePatch_Table slots;
  SK_LivePatch_Table inits;                       // uint32_t, initializers of new variables
};

// One source file. A header can change many, which are switched together but can be undone one by one.
struct SK_LivePatch_Unit {
  uint32_t           source;                      // Its name
  SK_LivePatch_Table redirects;
  uint32_t           added;                       // How many new functions
};

// A place in the patch that refers to something that was there before it
struct SK_LivePatch_Fixup {
  uint32_t site;
  uint16_t type;                                  // IMAGE_REL_AMD64_... or IMAGE_REL_I386_...
  uint16_t module;
  uint32_t target;
  int32_t  addend;
};

// A pointer that the patch jumps through to reach an earlier function
struct SK_LivePatch_Slot {
  uint32_t slot;
  uint32_t target;
  uint32_t module;
};

struct SK_LivePatch_Redirect {
  uint32_t from;
  uint32_t module;
  uint32_t to;
  uint32_t name;
};

static_assert (sizeof (SK_LivePatch_Header)   == 72);
static_assert (sizeof (SK_LivePatch_Unit)     == 16);
static_assert (sizeof (SK_LivePatch_Fixup)    == 16);
static_assert (sizeof (SK_LivePatch_Slot)     == 12);
static_assert (sizeof (SK_LivePatch_Redirect) == 16);

static constexpr int    MaxPatches  = 256;
static constexpr SIZE_T ReserveSize = 64UL * 1024UL * 1024UL;

struct SK_LivePatch_Module;

struct SK_LivePatch_File {
  const SK_LivePatch_Module*              patch;
  std::string                             source;
  std::span <const SK_LivePatch_Redirect> redirects;
  uint32_t                                added;
  uint32_t                                undone; // Which undo did it, 0 if none

  // As in messages
  std::string number (void) const;
};

struct SK_LivePatch_Module {
  HMODULE                         hMod;
  uint32_t                        image_size;
  const SK_LivePatch_Header*      header;
  std::string                     title;
  std::vector <SK_LivePatch_File> files;

  uint8_t* at (uint32_t rva) const noexcept {
    return reinterpret_cast <uint8_t *> (hMod) + rva;
  }

  template <typename T>
  std::span <const T> table (const SK_LivePatch_Table& entry) const noexcept {
    return { reinterpret_cast <const T *> (at (entry.rva)), entry.count };
  }
};

std::string
SK_LivePatch_File::number (void) const
{
  return
    SK_FormatString ("#%u %hs", patch->header->sequence, source.c_str ());
}

// A function that has been patched at least once. Its hook leads to "jmp [slot]" and stays installed, so
//   from then on, changing versions is a single write.
struct SK_LivePatch_Function {
  void** slot     = nullptr;
  void*  original = nullptr;
};

struct SK_LivePatch_Job {
  SK_LivePatch_Module* patch     = nullptr; // Apply this one, or

  bool                 redo      = false;   //   use undone ones again, instead of undoing
  bool                 all       = false;   //   all of them, instead of the last one
  std::vector <std::string>
                       sources;             //   those of these source files, if not empty

  // Results
  std::string          error;
  std::string          affected;
  size_t               functions = 0;
  size_t               hooked    = 0;
  double               ms        = 0.0;
};

// Only the thread that runs a job touches these, and there is one job at a time
static std::vector        <std::unique_ptr <SK_LivePatch_Module>> patches;
static std::unordered_map <uint64_t,        SK_LivePatch_Function> functions; // By module and address

// Read by any thread, entries are never removed
static volatile HMODULE  patch_modules [MaxPatches] = { };
static volatile LONG     patch_module_count         =   0;

// For crash logs. Every version stays in memory, because a crash can come at any time
static std::atomic <const wchar_t *>    summary     = nullptr;

// For the control panel. Replaced as a whole, so that it can be read at any time
struct SK_LivePatch_State {
  struct file_s {
    std::string source;
    std::string functions;
    uint32_t    sequence = 0;               // The newest patch, or the one in use
    uint32_t    count    = 0;
    bool        used     = false;
    bool        redo     = false;           // There is something to redo
  };

  std::vector <file_s> files;
  std::string          result;              // Of the last request
  bool                 ok = true;
};

static std::atomic <std::shared_ptr <const SK_LivePatch_State>> panel_state;

// From the control panel and the console, for the worker thread
static std::mutex                   requests_lock;
static std::vector <nlohmann::json> requests;
static HANDLE                       hRequest    = nullptr;

static std::atomic <SK_LivePatch_Job *> pending_job = nullptr;
static HANDLE                           hJobDone    = nullptr;

static void*                 reserved_addr = nullptr;
static std::filesystem::path session_dir;

static uint8_t*
SK_LivePatch_Base (void) noexcept
{
  return
    reinterpret_cast <uint8_t *> (SK_GetDLL ());
}

// Special K or an earlier patch. What a patch added stays in use, even if it was undone
static uint8_t*
SK_LivePatch_BaseOf (uint32_t module) noexcept
{
  if (module == 0)
    return SK_LivePatch_Base ();

  for (const auto& patch : patches)
  {
    if (patch->header->sequence == module)
      return patch->at (0);
  }

  return nullptr;
}

static uint64_t
SK_LivePatch_KeyOf (const SK_LivePatch_Redirect& redirect) noexcept
{
  return
    (static_cast <uint64_t> (redirect.module) << 32) | redirect.from;
}

static uint8_t*
SK_LivePatch_AddressOf (uint64_t key) noexcept
{
  return
    SK_LivePatch_BaseOf (static_cast <uint32_t> (key >> 32)) + static_cast <uint32_t> (key);
}

static IMAGE_NT_HEADERS*
SK_LivePatch_NtHeaders (HMODULE hMod) noexcept
{
  auto* pBase =
    reinterpret_cast <uint8_t *> (hMod);

  return
    reinterpret_cast <IMAGE_NT_HEADERS *> (
      pBase + reinterpret_cast <IMAGE_DOS_HEADER *> (pBase)->e_lfanew
    );
}

static GUID
SK_LivePatch_PdbGuid (void) noexcept
{
  struct CodeViewInfo {
    DWORD signature;
    GUID  guid;
  };

  const auto& entry =
    SK_LivePatch_NtHeaders (SK_GetDLL ())->OptionalHeader.DataDirectory [IMAGE_DIRECTORY_ENTRY_DEBUG];

  auto* pDebug =
    reinterpret_cast <const IMAGE_DEBUG_DIRECTORY *> (SK_LivePatch_Base () + entry.VirtualAddress);

  for (DWORD i = 0; i < entry.Size / sizeof (IMAGE_DEBUG_DIRECTORY); ++i)
  {
    if (pDebug [i].Type == IMAGE_DEBUG_TYPE_CODEVIEW)
      return reinterpret_cast <const CodeViewInfo *> (SK_LivePatch_Base () + pDebug [i].AddressOfRawData)->guid;
  }

  return { };
}

HMODULE
SK_LivePatch_GetOwner (HMODULE hMod) noexcept
{
  const LONG count =
    ReadAcquire (&patch_module_count);

  for (LONG i = 0; i < count; ++i)
  {
    if (patch_modules [i] == hMod)
      return SK_GetDLL ();
  }

  return hMod;
}

// 64-bit code reaches 2 GiB, and Windows would load a patch further away than that. Holding on to
//   the address until the patch is loaded keeps anything else from taking it.
static void
SK_LivePatch_ReserveNearby (void)
{
#ifdef _M_AMD64
  constexpr uintptr_t Reach       = 0x70000000ULL,
                      Granularity = 0x10000ULL;

  const auto base =
    reinterpret_cast <uintptr_t> (SK_GetDLL ());

  MEMORY_BASIC_INFORMATION mbi = { };

  for ( uintptr_t addr = base > Reach ? base - Reach : Granularity ;
          addr < base + Reach && VirtualQuery ((LPCVOID)addr, &mbi, sizeof (mbi)) != 0 ;
          addr = (uintptr_t)mbi.BaseAddress + mbi.RegionSize )
  {
    if (mbi.State != MEM_FREE)
      continue;

    const uintptr_t aligned =
      (std::max (addr, (uintptr_t)mbi.BaseAddress) + Granularity - 1) & ~(Granularity - 1);

    if (aligned + ReserveSize <= (uintptr_t)mbi.BaseAddress + mbi.RegionSize)
    {
      reserved_addr =
        VirtualAlloc ((LPVOID)aligned, ReserveSize, MEM_RESERVE, PAGE_NOACCESS);

      if (reserved_addr != nullptr)
        return;
    }
  }

  SK_LOGi0 (L"No free memory within reach of Special K, patches cannot be loaded");
#endif
}

static std::string
SK_LivePatch_ToUTF8 (const std::filesystem::path& path)
{
  const auto utf8 =
    path.u8string ();

  return
    std::string (reinterpret_cast <const char *> (utf8.data ()), utf8.size ());
}

// The other side only ever sees complete files
static void
SK_LivePatch_WriteJson (const wchar_t* wszName, const nlohmann::json& json)
{
  const auto path = session_dir / wszName,
             temp = session_dir / (std::wstring (wszName) + L".tmp");

  std::ofstream (temp, std::ios::binary | std::ios::trunc) << json.dump (2);

  // Fails while anything has the old file open, such as the other side looking for an answer
  for (int tries = 0; ! MoveFileExW (temp.c_str (), path.c_str (), MOVEFILE_REPLACE_EXISTING); ++tries)
  {
    if (tries == 100)
    {
      SK_LOGi0 (L"Could not write %ws (error %lu)", path.c_str (), GetLastError ());
      return;
    }

    SK_Sleep (10UL);
  }
}

// The newest patch of every source file that was not undone, newest first.
//
//   Patches are always made against the original build, so a newer one for the same source file
//     replaces the older one completely.
//
static std::vector <SK_LivePatch_File *>
SK_LivePatch_GetUsed (void)
{
  std::vector <SK_LivePatch_File *>     used;
  std::unordered_set <std::string_view> seen;

  for (auto& patch : patches | std::views::reverse)
  {
    for (auto& file : patch->files)
    {
      if (file.undone == 0 && seen.insert (file.source).second)
        used.push_back (&file);
    }
  }

  return used;
}

static void
SK_LivePatch_WriteSession (void)
{
  const auto* pNt =
    SK_LivePatch_NtHeaders (SK_GetDLL ());

  wchar_t               wszGuid [40] = { };
  StringFromGUID2 (
    SK_LivePatch_PdbGuid (), wszGuid, 40 );

  FILETIME ftCreate = { }, ftExit   = { },
           ftKernel = { }, ftUser   = { };

  GetProcessTimes (GetCurrentProcess (), &ftCreate, &ftExit, &ftKernel, &ftUser);

  nlohmann::json list =
    nlohmann::json::array ();

  const auto used =
    SK_LivePatch_GetUsed ();

  const std::unordered_set <const SK_LivePatch_File *>
    used_files (used.begin (), used.end ());

  for (const auto& patch : patches)
  {
    for (const auto& file : patch->files)
    {
      list.push_back ({ { "sequence", patch->header->sequence    },
                        { "title",    patch->title               },
                        { "source",   file.source                },
                        { "changed",  file.redirects.size ()     },
                        { "added",    file.added                 },
                        { "undone",   file.undone != 0           },
                        { "used",     used_files.contains (&file) } });
    }
  }

  SK_LivePatch_WriteJson (L"session.json",
  {
    { "format",     SK_LivePatch_Header::Version                                                         },
    { "pid",        GetCurrentProcessId ()                                                               },
    { "started",    ((uint64_t)ftCreate.dwHighDateTime << 32) | ftCreate.dwLowDateTime                   },
    { "exe",        SK_LivePatch_ToUTF8 (SK_GetFullyQualifiedApp ())                                     },
    { "dll",        SK_LivePatch_ToUTF8 (SK_GetModuleFullName (SK_GetDLL ()))                            },
    { "version",    SK_LivePatch_ToUTF8 (SK_GetVersionStrW ())                                           },
    { "timestamp",  pNt->FileHeader.TimeDateStamp                                                        },
    { "image_size", pNt->OptionalHeader.SizeOfImage                                                      },
    { "pdb_guid",   SK_LivePatch_ToUTF8 (wszGuid)                                                        },
    { "patch_base", (uint64_t)reserved_addr                                                              },
    { "sequence",   patches.empty () ? 1 : patches.back ()->header->sequence + 1                         },
    { "patches",    list                                                                                 }
  });
}

// Something else than us changed the start of the function, such as a probe
//
//   The compiler makes jumps too, but those lead to Special K or to an earlier patch
//
static bool
SK_LivePatch_IsHooked (const uint8_t* pFunc) noexcept
{
  const uint8_t* target = nullptr;

  if (pFunc [0] == 0xE9)
    target = pFunc + 5 + *reinterpret_cast <const UNALIGNED int32_t *> (pFunc + 1);

  else if (pFunc [0] == 0xFF && pFunc [1] == 0x25)
#ifdef _M_AMD64
    target = pFunc + 6 + *reinterpret_cast <const UNALIGNED int32_t *> (pFunc + 2);
#else
    target = *reinterpret_cast <const uint8_t* const UNALIGNED *> (pFunc + 2);
#endif

  else
    return false;

  const auto IsIn =
  [&](const uint8_t* base, size_t size) {
    return target >= base && target < base + size;
  };

  return
    ! IsIn (SK_LivePatch_Base (), SK_LivePatch_NtHeaders (SK_GetDLL ())->OptionalHeader.SizeOfImage) &&
    std::ranges::none_of (patches, [&](const auto& patch) { return IsIn (patch->at (0), patch->image_size); });
}

// Fills in every address in the patch. Nothing uses it yet, so it is simply unloaded if anything is wrong.
static std::string
SK_LivePatch_Prepare (SK_LivePatch_Module& patch)
{
  const auto* pNt      = SK_LivePatch_NtHeaders (SK_GetDLL ());
  const auto* pNtPatch = SK_LivePatch_NtHeaders (patch.hMod);

  patch.header =
    reinterpret_cast <const SK_LivePatch_Header *> (
      SK_GetProcAddress (patch.hMod, "SKLivePatch")
    );

  if (patch.header == nullptr || patch.header->magic != SK_LivePatch_Header::Magic)
    return "This is not a patch";

  const auto& header = *patch.header;

  if (header.version != SK_LivePatch_Header::Version)
    return "sk-live and Special K use different patch formats, update both";

  if (header.sk_timestamp  != pNt->FileHeader.TimeDateStamp    ||
      header.sk_image_size != pNt->OptionalHeader.SizeOfImage  ||
      header.sk_pdb_guid   != SK_LivePatch_PdbGuid ())
    return "The patch was made for another build of Special K";

  if (patches.size () >= MaxPatches)
    return "Too many patches, restart the game";

  if (! patches.empty () && header.sequence <= patches.back ()->header->sequence)
    return "A patch with this number was already applied";

  patch.image_size = pNtPatch->OptionalHeader.SizeOfImage;
  patch.title      = reinterpret_cast <const char *> (patch.at (header.title));

  for (const auto& unit : patch.table <SK_LivePatch_Unit> (header.units))
  {
    patch.files.push_back ({ &patch, reinterpret_cast <const char *> (patch.at (unit.source)),
                               patch.table <SK_LivePatch_Redirect> (unit.redirects), unit.added, 0 });
  }

  const auto fixups =
    patch.table <SK_LivePatch_Fixup> (header.fixups);

  const auto slots =
    patch.table <SK_LivePatch_Slot> (header.slots);

  std::unordered_map <uint32_t, std::span <uint8_t>> modules =
    { { 0, { SK_LivePatch_Base (), pNt->OptionalHeader.SizeOfImage } } };

  for (const auto& earlier : patches)
    modules.emplace (earlier->header->sequence, std::span (earlier->at (0), earlier->image_size));

  const auto Exists =
  [&](uint32_t module, uint32_t rva) -> bool
  {
    const auto it = modules.find (module);

    return
      it != modules.end () && rva < it->second.size ();
  };

  constexpr auto Missing =
    "The patch refers to something in an earlier patch or in Special K that is not there";

  // Returns false if it does not fit
  const auto GetValue =
  [&](const SK_LivePatch_Fixup& fixup, int64_t& value, size_t& size) -> bool
  {
    const int64_t site   = static_cast <int64_t> (reinterpret_cast <uintptr_t> (patch.at (fixup.site)));
    const int64_t target = static_cast <int64_t> (reinterpret_cast <uintptr_t> (modules [fixup.module].data () + fixup.target)) + fixup.addend;
    const int64_t own    = static_cast <int64_t> (reinterpret_cast <uintptr_t> (patch.hMod));

    size = 4;

    switch (fixup.type)
    {
#ifdef _M_AMD64
      case IMAGE_REL_AMD64_ADDR64:
        value = target;
        size  = 8;
        return true;

      case IMAGE_REL_AMD64_ADDR32NB:
        value = target - own;
        break;

      case IMAGE_REL_AMD64_REL32:
      case IMAGE_REL_AMD64_REL32_1:
      case IMAGE_REL_AMD64_REL32_2:
      case IMAGE_REL_AMD64_REL32_3:
      case IMAGE_REL_AMD64_REL32_4:
      case IMAGE_REL_AMD64_REL32_5:
        value = target - (site + 4 + (fixup.type - IMAGE_REL_AMD64_REL32));
        break;

      // Offset of a thread_local variable
      case IMAGE_REL_AMD64_SECREL:
#else
      case IMAGE_REL_I386_DIR32:
        value = target;
        return true;

      case IMAGE_REL_I386_DIR32NB:
        value = target - own;
        return true;

      // Every address is within reach
      case IMAGE_REL_I386_REL32:
        value = target - (site + 4);
        return true;

      case IMAGE_REL_I386_SECREL:
#endif
        value = static_cast <int64_t> (fixup.target) + fixup.addend;
        break;

      default:
        size = 0;
        return false;
    }

    return
      value == static_cast <int32_t> (value);
  };

  int64_t value = 0;
  size_t  size  = 0;

  for (const auto& slot : slots)
  {
    if (! Exists (slot.module, slot.target))
      return Missing;
  }

  for (const auto& fixup : fixups)
  {
    if (! Exists (fixup.module, fixup.target))
      return Missing;

    if (fixup.site < pNtPatch->OptionalHeader.SizeOfHeaders || fixup.site > patch.image_size - sizeof (int64_t))
      return "The patch has a reference outside of its own code, please report this";

    if (! GetValue (fixup, value, size))
      return size == 0 ? "The patch has an unknown kind of reference, update sk-live and Special K"
                       : "Windows loaded the patch too far away from Special K, try again";
  }

  for (const auto& file : patch.files)
  {
    for (const auto& redirect : file.redirects)
    {
      if (! Exists (redirect.module, redirect.from))
        return Missing;

      if (! functions.contains (SK_LivePatch_KeyOf (redirect)) && SK_LivePatch_IsHooked (modules [redirect.module].data () + redirect.from))
        return SK_FormatString ("Something already hooks %hs", patch.at (redirect.name));
    }
  }

  auto* pSections =
    IMAGE_FIRST_SECTION (pNtPatch);

  std::vector <DWORD> protection (pNtPatch->FileHeader.NumberOfSections);

  for (size_t i = 0; i < protection.size (); ++i)
  {
    if (! VirtualProtect ( patch.at (pSections [i].VirtualAddress), pSections [i].Misc.VirtualSize,
                             PAGE_READWRITE, &protection [i] ))
      return "Could not make the patch writable";
  }

  for (const auto& fixup : fixups)
  {
    GetValue (fixup, value, size);
    memcpy   (patch.at (fixup.site), &value, size);
  }

  for (const auto& slot : slots)
  {
    void*                          target = modules [slot.module].data () + slot.target;
    memcpy (patch.at (slot.slot), &target, sizeof (target));
  }

  for (size_t i = 0; i < protection.size (); ++i)
  {
    DWORD                                                                                    dwOld = 0;
    VirtualProtect ( patch.at (pSections [i].VirtualAddress), pSections [i].Misc.VirtualSize,
                       protection [i], &dwOld );
  }

  FlushInstructionCache (GetCurrentProcess (), patch.hMod, patch.image_size);

  return "";
}

const wchar_t*
SK_LivePatch_GetSummary (void) noexcept
{
  return summary.load ();
}

static void
SK_LivePatch_UpdateSummary (void)
{
  constexpr size_t MaxFiles = 24,
                   MaxNames = 12;

  static std::forward_list <std::wstring> texts;

  const auto  used = SK_LivePatch_GetUsed ();
  std::string active, inactive;

  for (const auto* file : used | std::views::take (MaxFiles))
  {
    active += "  " + file->number () + (file->patch->title != file->source ? " (" + file->patch->title + ")\n" : "\n");

    for (const auto& redirect : file->redirects | std::views::take (MaxNames))
      active += SK_FormatString ("    %hs\n", file->patch->at (redirect.name));

    if (file->redirects.size () > MaxNames)
      active += SK_FormatString ("    and %zu more\n", file->redirects.size () - MaxNames);
  }

  if (used.size () > MaxFiles)
    active += SK_FormatString ("  and %zu more files\n", used.size () - MaxFiles);

  const std::unordered_set <const SK_LivePatch_File *>
    used_files (used.begin (), used.end ());

  size_t unused = 0;

  for (const auto& patch : patches | std::views::reverse)
  {
    for (const auto& file : patch->files)
    {
      if (! used_files.contains (&file) && ++unused <= MaxFiles)
        inactive += (inactive.empty () ? "" : ", ") + file.number () + (file.undone ? " (undone)" : " (replaced)");
    }
  }

  if (unused > MaxFiles)
    inactive += SK_FormatString (" and %zu more", unused - MaxFiles);

  std::string text;

  if (! active  .empty ()) text += "This is not the code Special K was built from, these functions were live patched:\n" + active;
  if (! inactive.empty ()) text += "Live patches that are not used anymore, but still loaded: " + inactive + "\n";

  if (text.empty ())
  {
    summary.store (nullptr);
    return;
  }

  texts.push_front (SK_UTF8ToWideChar (text));
  summary.store    (texts.front ().c_str ());
}

// Points every patched function at its newest version, or back at the original
static size_t
SK_LivePatch_Retarget (void)
{
  std::unordered_map <uint64_t, void *> current;

  for (const auto* file : SK_LivePatch_GetUsed ())
  {
    for (const auto& redirect : file->redirects)
      current.try_emplace (SK_LivePatch_KeyOf (redirect), file->patch->at (redirect.to));
  }

  size_t changed = 0;

  for (auto& [key, function] : functions)
  {
    const auto  it     = current.find (key);
    void* const target = it != current.end () ? it->second
                                              : function.original;

    if (InterlockedExchangePointer (function.slot, target) != target)
      ++changed;
  }

  return changed;
}

// Code and pointers for "jmp [slot]"
static bool
SK_LivePatch_AllocStub (uint8_t*& stub, void**& slot)
{
  constexpr size_t PageSize = 4096,
                   Count    = PageSize / 8;

  static uint8_t* pages = nullptr;
  static size_t   used  = Count;

  if (used == Count)
  {
    pages =
      static_cast <uint8_t *> (
        VirtualAlloc (nullptr, PageSize * 2, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE)
      );

    if (pages == nullptr)
      return false;

    // The slot of a stub is always one page further on
    for (size_t i = 0; i < Count; ++i)
    {
      uint8_t* const jump = pages + i * 8;
#ifdef _M_AMD64
      const uint32_t address = PageSize - 6;
#else
      const uint32_t address = reinterpret_cast <uint32_t> (jump + PageSize);
#endif
      jump [0] = 0xFF;
      jump [1] = 0x25;
      memcpy (jump + 2, &address, 4);
      memset (jump + 6, 0xCC,     2);
    }

    DWORD                                                  dwOld = 0;
    VirtualProtect (pages, PageSize, PAGE_EXECUTE_READ,   &dwOld);
    FlushInstructionCache (GetCurrentProcess (), pages, PageSize);

    used = 0;
  }

  stub =                             pages + used * 8;
  slot = reinterpret_cast <void **> (pages + used * 8 + PageSize);

  ++used;

  return true;
}

static std::string
SK_LivePatch_Commit (SK_LivePatch_Job& job)
{
  auto& patch = *job.patch;

  std::vector <uint64_t> hooked;
  std::string            error;

  // Creating hooks changes nothing yet, so there is still a way back
  for (const auto& file : patch.files)
  {
    for (const auto& redirect : file.redirects)
    {
      const uint64_t key =
        SK_LivePatch_KeyOf (redirect);

      if (! error.empty () || functions.contains (key))
        continue;

      SK_LivePatch_Function function;
      uint8_t*              stub = nullptr;

      const MH_STATUS status =
        SK_LivePatch_AllocStub (stub, function.slot) ? MH_CreateHook (SK_LivePatch_AddressOf (key), stub, &function.original)
                                                     : MH_ERROR_MEMORY_ALLOC;

      if (status != MH_OK)
      {
        error =
          SK_FormatString ("Could not hook %hs (%hs)", patch.at (redirect.name), MH_StatusToString (status));

        continue;
      }

      *function.slot = function.original;

      functions.emplace (key, function);
      hooked.push_back  (key);
    }
  }

  if (error.empty ())
  {
    for (const uint64_t key : hooked)
      MH_QueueEnableHook (SK_LivePatch_AddressOf (key));

    // One pause of all threads for everything
    if (! hooked.empty ())
    {
      if (const MH_STATUS status = MH_ApplyQueued (); status != MH_OK)
        error = SK_FormatString ("Could not enable the hooks (%hs)", MH_StatusToString (status));
    }
  }

  if (! error.empty ())
  {
    for (const uint64_t key : hooked)
    {
      MH_RemoveHook   (SK_LivePatch_AddressOf (key));
      functions.erase (key);
    }

    return error;
  }

  for (const uint32_t init : patch.table <uint32_t> (patch.header->inits))
    reinterpret_cast <void (*)(void)> (patch.at (init)) ();

  job.hooked = hooked.size ();

  return "";
}

static void
SK_LivePatch_RunJob (SK_LivePatch_Job& job)
{
  const auto start =
    SK_QueryPerf ();

  static uint32_t undo_count = 0;

  const auto IsMeant =
  [&](const SK_LivePatch_File& file) {
    return std::ranges::any_of (job.sources, [&](const auto& source) { return _stricmp (file.source.c_str (), source.c_str ()) == 0; });
  };

  const auto UndoIf =
  [&](auto&& pred) {
    ++undo_count;

    for (auto& patch : patches)
      for (auto& file : patch->files)
        if (file.undone == 0 && pred (file)) file.undone = undo_count;
  };

  std::vector <SK_LivePatch_File *> affected;

  if (job.patch != nullptr)
  {
    // Files that are as they were built again
    affected = SK_LivePatch_GetUsed ();
    std::erase_if (affected, [&](const auto* file) { return ! IsMeant (*file); });

    // Before any of its code runs, including that of its initializers
    const LONG index =
      ReadAcquire (&patch_module_count);

    patch_modules [index] = job.patch->hMod;
    WriteRelease (&patch_module_count, index + 1);

    patches.emplace_back       (job.patch);
    SK_LivePatch_UpdateSummary ();

    job.error =
      SK_LivePatch_Commit (job);

    if (! job.error.empty ())
    {
      std::ignore = patches.back ().release (); // Still belongs to the caller
      patches.pop_back ();

      SK_LivePatch_UpdateSummary ();

      WriteRelease (&patch_module_count, index);
      return;
    }

    if (! affected.empty ())
    {
      UndoIf (IsMeant);

      SK_LivePatch_UpdateSummary ();
    }
  }

  else
  {
    if (! job.redo)
    {
      affected = SK_LivePatch_GetUsed ();

      // Of the last one, the patch before it comes back. The rest goes back to the original code
      const bool  last_only = job.sources.empty () && ! job.all;
      const auto* last      = affected.empty () ? nullptr : affected.front ()->patch;

      if (last_only)
        std::erase_if (affected, [&](const auto* file) { return file->patch != last; });
      else if (! job.all)
        std::erase_if (affected, [&](const auto* file) { return ! IsMeant (*file);   });

      UndoIf (
      [&](const auto& file) {
        return last_only ? file.patch == last : job.all || IsMeant (file);
      });
    }

    else
    {
      // Of each source file
      std::unordered_map <std::string_view, std::vector <SK_LivePatch_File *>> versions;

      for (auto& patch : patches)
        for (auto& file : patch->files)
          if (job.sources.empty () || IsMeant (file)) versions [file.source].push_back (&file);

      std::unordered_set <std::string_view> back;

      for (auto& [source, files] : versions)
      {
        if (files.back ()->undone == 0)
          continue;

        const uint32_t last_undo =
          std::ranges::max (files, { }, &SK_LivePatch_File::undone)->undone;

        for (auto* file : files)
          if (file->undone == last_undo) file->undone = 0;

        back.insert (source);
      }

      affected = SK_LivePatch_GetUsed ();
      std::erase_if (affected, [&](const auto* file) { return ! back.contains (file->source); });
    }

    if (affected.empty ())
    {
      job.error = job.redo ? "There is nothing to redo" : "There is nothing to undo";
      return;
    }

    SK_LivePatch_UpdateSummary ();
  }

  constexpr size_t MaxNames = 5;

  for (const auto* file : affected | std::views::take (MaxNames))
    job.affected += (job.affected.empty () ? "" : ", ") + file->number ();

  if (affected.size () > MaxNames)
    job.affected += SK_FormatString (" and %zu more", affected.size () - MaxNames);

  job.functions = SK_LivePatch_Retarget ();
  job.ms        = SK_DeltaPerfMS (start.QuadPart, 1);
}

// Between two frames, on the thread that draws
void
SK_LivePatch_EndFrame (void)
{
  if (pending_job.load (std::memory_order_relaxed) == nullptr)
    return;

  if (auto* job = pending_job.exchange (nullptr); job != nullptr)
  {
    SK_LivePatch_RunJob (*job);
    SetEvent            (hJobDone);
  }
}

static bool
SK_LivePatch_RunBetweenFrames (SK_LivePatch_Job& job)
{
  ResetEvent (hJobDone);
  pending_job.store (&job);

  if (WaitForSingleObject (hJobDone, 2000UL) == WAIT_OBJECT_0)
    return true;

  // Nothing is being drawn, unless it just started
  if (pending_job.exchange (nullptr) == nullptr)
  {
    WaitForSingleObject (hJobDone, INFINITE);
    return true;
  }

  SK_LivePatch_RunJob (job);
  return false;
}

static std::string
SK_LivePatch_Apply (const std::wstring& file, SK_LivePatch_Job& job)
{
  // Only from the session's folder
  if (file.empty () || file.find_first_of (L"\\/:") != std::wstring::npos)
    return "Invalid file name";

  auto patch =
    std::make_unique <SK_LivePatch_Module> ();

  if (reserved_addr != nullptr)
  {
    VirtualFree (std::exchange (reserved_addr, nullptr), 0, MEM_RELEASE);
  }

  patch->hMod =
    SK_LoadLibraryW ((session_dir / file).c_str ());

  const DWORD dwError =
    GetLastError ();

  SK_LivePatch_ReserveNearby ();

  if (patch->hMod == nullptr)
    return SK_FormatString ("Windows could not load the patch (error %lu)", dwError);

  std::string error =
    SK_LivePatch_Prepare (*patch);

  if (error.empty ())
  {
    job.patch = patch.get ();

    if (! SK_LivePatch_RunBetweenFrames (job))
      SK_LOGi0 (L"No frame was drawn for two seconds, so the functions were switched right away");

    error = job.error;
  }

  if (! error.empty ())
    SK_FreeLibrary (patch->hMod);
  else
    std::ignore = patch.release (); // Now in the list. Never unloaded, a thread may still be in it

  return error;
}

static void
SK_LivePatch_UpdateState (bool ok, const std::string& result)
{
  constexpr size_t MaxNames = 25;

  auto next =
    std::make_shared <SK_LivePatch_State> ();

  next->ok     = ok;
  next->result = result;

  std::unordered_map <std::string_view, const SK_LivePatch_File *> used;

  for (const auto* file : SK_LivePatch_GetUsed ())
    used.emplace (file->source, file);

  std::unordered_set <std::string_view> seen;

  for (const auto& patch : patches | std::views::reverse)
  {
    for (const auto& newest : patch->files)
    {
      if (! seen.insert (newest.source).second)
        continue;

      const auto  in_use = used.find (newest.source);
      const auto& file   = in_use != used.end () ? *in_use->second : newest;

      auto& row =
        next->files.emplace_back ( file.source, "", file.patch->header->sequence, static_cast <uint32_t> (file.redirects.size ()),
                                     in_use != used.end (), newest.undone != 0 );

      for (const auto& redirect : file.redirects | std::views::take (MaxNames))
        row.functions += SK_FormatString ("%hs%hs", row.functions.empty () ? "" : "\n", file.patch->at (redirect.name));

      if (file.redirects.size () > MaxNames)
        row.functions += SK_FormatString ("\nand %zu more", file.redirects.size () - MaxNames);
    }
  }

  panel_state.store (std::move (next));
}

static nlohmann::json
SK_LivePatch_HandleRequest (const nlohmann::json& request)
{
  SK_LivePatch_Job job;

  const std::string action =
    request.value ("do", "");

  if (request.contains ("source") && ! request ["source"].get <std::string> ().empty ())
    job.sources.push_back (request ["source"]);

  // "undo" goes with a patch, so that everything is switched at once
  for (const char* name : { "sources", "undo" })
    for (const auto& source : request.value (name, nlohmann::json::array ()))
      job.sources.push_back (source);

  // Several files can have the same inline function
  std::map <uint64_t, const char *> names;

  std::string message;

  if (action == "apply")
  {
    const std::string file =
      request.value ("file", "");

    job.error =
      SK_LivePatch_Apply (std::wstring (file.begin (), file.end ()), job);

    if (job.error.empty ())
    {
      const auto& patch = *job.patch;

      for (const auto& unit : patch.files)
        for (const auto& redirect : unit.redirects)
          names.try_emplace (SK_LivePatch_KeyOf (redirect), reinterpret_cast <const char *> (patch.at (redirect.name)));

      message =
        SK_FormatString ( "#%u %hs, %zu changed function%hs", patch.header->sequence, patch.title.c_str (), names.size (),
                                                                                                    names.size () == 1 ? "" : "s" );

      if (names.empty ())
        message = SK_FormatString ("#%u %hs, only new functions or variables", patch.header->sequence, patch.title.c_str ());

      if (patch.files.size () > 1)
        message += SK_FormatString (" in %zu files", patch.files.size ());

      else if (patch.files.front ().source != patch.title)
        message += " in " + patch.files.front ().source;

      if (! job.affected.empty ())
        message += ". Undone: " + job.affected;
    }
  }

  else if (action == "undo" || action == "redo")
  {
    job.redo = action == "redo";
    job.all  = request.value ("all", false);

    SK_LivePatch_RunBetweenFrames (job);

    message =
      (job.redo ? "In use again: " : "Undone: ") + job.affected;
  }

  // Why sk-live could not make a patch, for someone who is looking at the game
  else if (action == "report")
    job.error = request.value ("message", "");

  else
    job.error = "Unknown request";

  const bool ok =
    job.error.empty ();

  if (ok)
  {
    SK_LOGi0 ( L"%hs (%zu switched, %zu for the first time, %.2f ms)", message.c_str (),
                                                        job.functions, job.hooked, job.ms );

    constexpr size_t MaxNames = 100;

    for (const auto& [key, name] : names | std::views::take (MaxNames))
      SK_LOGi0 (L"  %hs", name);

    if (names.size () > MaxNames)
      SK_LOGi0 (L"  and %zu more", names.size () - MaxNames);
  }

  else
    SK_LOGi0 ( L"Refused: %hs", job.error.c_str () );

  SK_ImGui_CreateNotification (
    "LivePatch", ok ? SK_ImGui_Toast::Success : SK_ImGui_Toast::Error,
                 ok ? message.c_str ()        : job.error.c_str (),
      "Live Patch", 5000, SK_ImGui_Toast::UseDuration |
                          SK_ImGui_Toast::ShowCaption |
                          SK_ImGui_Toast::ShowTitle   |
                          SK_ImGui_Toast::ShowNewest );

  SK_LivePatch_UpdateState (ok, ok ? message : job.error);

  return {
    { "id",       request.value ("id", 0ULL) },
    { "ok",       ok                         },
    { "message",  ok ? message : job.error   },
    { "switched", job.functions              },
    { "hooked",   job.hooked                 },
    { "ms",       job.ms                     }
  };
}

static DWORD
WINAPI
SK_LivePatch_Thread (LPVOID)
{
  SetCurrentThreadDescription (L"[SK] Live Patch");

  std::error_code                               ec;
  std::filesystem::create_directories (session_dir, ec);

  const HANDLE hChange =
    FindFirstChangeNotificationW (session_dir.c_str (), FALSE, FILE_NOTIFY_CHANGE_FILE_NAME);

  if (ec || hChange == INVALID_HANDLE_VALUE)
  {
    SK_LOGi0 (L"Live patching is off, could not use %ws", session_dir.c_str ());

    SK_Thread_CloseSelf ();
    return 0;
  }

  hJobDone =
    SK_CreateEvent (nullptr, TRUE, FALSE, nullptr);

  const auto request_path =
    session_dir / L"request.json";

  // From a game that had the same process ID. Once there is a session, a request is a new one
  DeleteFileW (request_path.c_str ());

  SK_LivePatch_ReserveNearby ();
  SK_LivePatch_WriteSession  ();
  SK_LivePatch_UpdateState   (true, "");

  SK_LOGi0 (L"Ready for sk-live");

  const HANDLE hWaits [] =
    { __SK_DLL_TeardownEvent, hChange, hRequest };

  DWORD    dwTimeout = INFINITE;
  uint64_t last_id   = 0;

  while (const DWORD dwWait = WaitForMultipleObjects (3, hWaits, FALSE, dwTimeout))
  {
    if (dwWait == WAIT_OBJECT_0 + 1)
      FindNextChangeNotification (hChange);

    else if (dwWait == WAIT_OBJECT_0 + 2)
    {
      std::vector <nlohmann::json> queued;
      {
        std::scoped_lock <std::mutex> lock (requests_lock);
        queued.swap (requests);
      }

      for (const auto& request : queued)
        SK_LivePatch_HandleRequest (request);

      SK_LivePatch_WriteSession ();
    }

    else if (dwWait != WAIT_TIMEOUT)
      break;

    std::string text;

    if (std::ifstream file (request_path, std::ios::binary); file)
    {
      text.assign ( std::istreambuf_iterator <char> (file),
                    std::istreambuf_iterator <char> (    ) );
    }

    // The notification comes while the other side is still renaming the file, which can keep it from being opened
    dwTimeout =
      text.empty () && PathFileExistsW (request_path.c_str ()) ? 10UL : INFINITE;

    if (text.empty ())
      continue;

    DeleteFileW (request_path.c_str ());

    const auto request =
      nlohmann::json::parse (text, nullptr, false);

    try
    {
      if (request.value ("id", 0ULL) == last_id)
        continue;

      last_id = request.value ("id", 0ULL);

      const auto result =
        SK_LivePatch_HandleRequest (request);

      // The session first: it has to be up to date once the other side sees the result
      SK_LivePatch_WriteSession ();
      SK_LivePatch_WriteJson    (L"result.json", result);
    }

    catch (const nlohmann::json::exception& e)
    {
      SK_LOGi0 (L"Invalid request: %hs", e.what ());
    }
  }

  FindCloseChangeNotification (hChange);

  DeleteFileW ((session_dir / L"session.json").c_str ());

  SK_Thread_CloseSelf ();
  return 0;
}

// Never waits: the thread that asks may be the one that draws, and changes are made between two frames
static void
SK_LivePatch_Request (const nlohmann::json& request)
{
  {
    std::scoped_lock <std::mutex> lock (requests_lock);
    requests.push_back (request);
  }

  SetEvent (hRequest);
}

class SK_LivePatch_Command : public SK_ICommand
{
public:
  enum class Action { Status, Undo, Redo };

  explicit SK_LivePatch_Command (Action action) noexcept : action_ (action) { }

  SK_ICommandResult execute (const char* szArgs) override
  {
    constexpr const char* names [] = { "LivePatch.Status", "LivePatch.Undo", "LivePatch.Redo" };

    std::string args   = szArgs != nullptr ? szArgs : "";
    std::string result = "Requested, LivePatch.Status shows the result";

    args.erase (args.find_last_not_of (' ') + 1);

    if (action_ == Action::Status)
    {
      const auto* wszSummary = SK_LivePatch_GetSummary ();
      const auto  current    = panel_state.load ();

      result =
        current    == nullptr ? "Live patching is not available in this game" :
        wszSummary == nullptr ? "Nothing is patched"
                              : SK_WideCharToUTF8 (wszSummary);

      if (current != nullptr && ! current->result.empty ())
        result += "\nLast: " + std::string (current->ok ? "" : "Refused: ") + current->result;
    }

    else
    {
      SK_LivePatch_Request ({ { "do",     action_ == Action::Redo ? "redo" : "undo" },
                              { "all",    args == "all"                             },
                              { "source", args == "all" ? "" : args                 } });
    }

    return
      SK_ICommandResult ( names [static_cast <int> (action_)], args.c_str (), result.c_str (), 1, nullptr, this );
  }

  int getNumArgs         (void) noexcept override { return action_ == Action::Status ? 0 : 1; }
  int getNumOptionalArgs (void) noexcept override { return getNumArgs ();                     }

  const char* getHelp    (void) noexcept override
  {
    return action_ == Action::Status ? "Lists the functions that are patched"                                      :
           action_ == Action::Undo   ? "Takes back the last patch, all, or those of one source file (all | <file>)" :
                                       "Uses undone patches again, all or that of one source file ([<file>])";
  }

private:
  Action action_;
};

void
SK_LivePatch_ControlPanel (void)
{
  const auto current =
    panel_state.load ();

  // Not in this game, or not yet
  if (current == nullptr)
    return;

  const auto used =
    std::ranges::count (current->files, true, &SK_LivePatch_State::file_s::used);

  if (! ImGui::CollapsingHeader (SK_FormatString ("Live Patches (%zi)###SK_LivePatch", used).c_str ()))
    return;

  ImGui::TreePush ("");

  // A header can be in many files
  constexpr size_t MaxRows = 12;

  const bool scroll =
    current->files.size () > MaxRows;

  if (current->files.empty ())
    ImGui::TextUnformatted ("Nothing is patched. Run sk-live watch, edit Special K's source code and save it.");

  else if (ImGui::BeginTable ("LivePatches", 3, ImGuiTableFlags_SizingFixedFit | (scroll ? ImGuiTableFlags_ScrollY
                                                                                         : ImGuiTableFlags_NoHostExtendX),
                                ImVec2 (0.0f, scroll ? ImGui::GetFrameHeightWithSpacing () * MaxRows : 0.0f)))
  {
    for (const auto& file : current->files)
    {
      ImGui::TableNextRow    ();
      ImGui::TableNextColumn ();

      bool use = file.used;

      if (ImGui::Checkbox (file.source.c_str (), &use))
        SK_LivePatch_Request ({ { "do", use ? "redo" : "undo" }, { "source", file.source } });

      ImGui::SetItemTooltip  ("Switches between the patch and the original code");
      ImGui::TableNextColumn ();
      ImGui::Text            ("#%u", file.sequence);
      ImGui::TableNextColumn ();
      ImGui::Text            ("%u function%s", file.count, file.count == 1 ? "" : "s");
      ImGui::SetItemTooltip  ("%s", file.functions.c_str ());
    }

    ImGui::EndTable ();

    ImGui::BeginDisabled (used == 0);

    if (ImGui::Button ("Undo Last"))
      SK_LivePatch_Request ({ { "do", "undo" } });

    ImGui::SetItemTooltip ("Goes back to the patch before it, if the same file has one");
    ImGui::SameLine       ();

    if (ImGui::Button ("Undo All"))
      SK_LivePatch_Request ({ { "do", "undo" }, { "all", true } });

    ImGui::EndDisabled   ();
    ImGui::SameLine      ();
    ImGui::BeginDisabled (std::ranges::none_of (current->files, &SK_LivePatch_State::file_s::redo));

    if (ImGui::Button ("Redo All"))
      SK_LivePatch_Request ({ { "do", "redo" } });

    ImGui::EndDisabled ();
  }

  if (! current->result.empty ())
  {
    if (current->ok)
      ImGui::TextUnformatted (current->result.c_str ());
    else
      ImGui::TextColored     (ImVec4 (1.0f, 0.5f, 0.4f, 1.0f), "Refused: %s", current->result.c_str ());
  }

  ImGui::TreePop ();
}

void
SK_LivePatch_Init (void)
{
  // Any program can write to that folder, so loading a DLL from it would give away administrator rights
  if (SK_IsAdmin ())
  {
    SK_LOGi0 (L"Live patching is off, because this game is running as administrator");
    return;
  }

  std::error_code ec;

  session_dir =
    std::filesystem::temp_directory_path (ec) / L"SK" / L"LivePatch" / std::to_wstring (GetCurrentProcessId ());

  hRequest =
    SK_CreateEvent (nullptr, FALSE, FALSE, nullptr);

  auto* cp =
    SK_GetCommandProcessor ();

  cp->AddCommand ("LivePatch.Status", new SK_LivePatch_Command (SK_LivePatch_Command::Action::Status));
  cp->AddCommand ("LivePatch.Undo",   new SK_LivePatch_Command (SK_LivePatch_Command::Action::Undo));
  cp->AddCommand ("LivePatch.Redo",   new SK_LivePatch_Command (SK_LivePatch_Command::Action::Redo));

  SK_Thread_Create (SK_LivePatch_Thread);
}
