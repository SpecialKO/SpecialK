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
// Hooks for plug-ins, on functions that Special K or other plug-ins may have hooked, too.
//
//   A function can only be hooked once.  So all plug-ins that want one share a hook, and call each other:
//
//     function -> stub -> plug-in -> plug-in -> Special K's own hook, if it has one -> the function
//
//   The stub only jumps to the plug-in that hooked it last, by a pointer.  Plug-ins come and go by changing
//     that one and the "original" pointers of the others, one at a time, so threads may run through it
//       meanwhile, and Special K's hook is never touched.
//
//   With Special K's own hook, the shared one is on the function that Special K's leads to (as its built-in
//     plug-ins do by hand).  It does not matter who comes first.
//

#include <SpecialK/stdafx.h>
#include <SpecialK/plugin/plugin_hooks.h>

#include <mutex>
#include <string>
#include <vector>

#ifdef  __SK_SUBSYSTEM__
#undef  __SK_SUBSYSTEM__
#endif
#define __SK_SUBSYSTEM__ L"PlugInHook"

namespace
{
  struct link_s {
    HMODULE owner    = nullptr;
    void*   detour   = nullptr;
    void**  original = nullptr; // the plug-in's pointer to what it calls next; may be nullptr
    bool    on       = false;   // since the queued hooks were applied
  };

  struct chain_s {
    std::wstring         name;
    void*                target   = nullptr; // what the plug-ins asked for
    void*                base     = nullptr; // what is hooked: target, or Special K's own hook function
    void*                original = nullptr; // what base did before
    void*                stub     = nullptr;
    void**               first    = nullptr; // where stub jumps to
    std::vector <link_s> links;              // the one that is called first is the first
  };

  struct hooks_s {
    std::recursive_mutex  lock;              // Special K's hook functions come back here
    std::vector <chain_s> chains;

    uint8_t*              stubs = nullptr;   // the last page of them, their pointers in the page after it
    size_t                used  = 0;
  };

  hooks_s& hooks (void)
  {
    static hooks_s* h = new hooks_s (); // never freed: hooks may run during teardown
    return *h;
  }

  constexpr size_t page_size = 4096,
                   stub_size = 8;

  // Stubs are not used again: a thread may still be in one after its last hook is gone
  bool new_stub (hooks_s& h, chain_s& chain)
  {
    if (h.stubs == nullptr || h.used == page_size / stub_size)
    {
      auto* pages = static_cast <uint8_t *> (
        VirtualAlloc (nullptr, page_size * 2, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE)
      );

      if (pages == nullptr)
        return false;

      for (size_t i = 0; i < page_size; i += stub_size)
      {
        // jmp [its pointer]: relative to the next instruction (x64), or absolute (x86)
#ifdef _M_X64
        const auto where = static_cast <uint32_t> (page_size - 6);
#else
        const auto where = reinterpret_cast <uint32_t> (pages + page_size + i);
#endif
        pages [i]     = 0xFF;
        pages [i + 1] = 0x25;
        memcpy (&pages [i + 2], &where, sizeof (where));
        pages [i + 6] = 0xCC;
        pages [i + 7] = 0xCC;
      }

      DWORD                                                    dwOld = 0;
      VirtualProtect (pages, page_size, PAGE_EXECUTE_READ,    &dwOld);
      FlushInstructionCache (GetCurrentProcess (), pages, page_size);

      h.stubs = pages;
      h.used  = 0;
    }

    chain.stub  =                             h.stubs             + h.used * stub_size;
    chain.first = reinterpret_cast <void **> (h.stubs + page_size + h.used * stub_size);

    ++h.used;

    return true;
  }

  // Special K's function for a target that it has hooked, else the target
  void* base_of (void* target)
  {
    for (int i = 0; i < 8; ++i)
    {
      void* detour = nullptr;

      if (SH_Introspect (target, SH_DETOUR, &detour) != MH_OK || detour == nullptr)
        break;

#ifdef _M_X64
      // The hook library has a jump to it: jmp [rip+0], and the address
      const auto* code = static_cast <const uint8_t *> (detour);

      if (code [0] == 0xFF && code [1] == 0x25 && *reinterpret_cast <const uint32_t *> (&code [2]) == 0)
        memcpy (&detour, &code [6], sizeof (detour));
#endif

      target = detour;
    }

    return target;
  }

  void store (void** where, void* what)
  {
    if (where != nullptr && *where != what)
      InterlockedExchangePointer (where, what);
  }

  // Who calls whom.  From the end, so that all behind a pointer is right before it is set
  void connect (chain_s& chain)
  {
    void* next = chain.original;

    for (auto it = chain.links.rbegin (); it != chain.links.rend (); ++it)
    {
      if (! it->on)
        continue;

      store (it->original, next);

      next = it->detour;
    }

    store (chain.first, next);

    // Not called yet, but its plug-in may call the original already
    for (auto& link : chain.links)
    {
      if (! link.on)
        store (link.original, next);
    }
  }

  // Hooks base; the stub leads to the original until the links are on
  MH_STATUS install (chain_s& chain)
  {
    void* const base = base_of (chain.target);

    *chain.first = base;

    const MH_STATUS status =
      SK_CreateFuncHook (chain.name.c_str (), base, chain.stub, &chain.original);

    if (status == MH_OK)
      chain.base = base;

    return status;
  }

  chain_s* find (hooks_s& h, void* target)
  {
    // The stub, if it is hooked already
    void* const base = base_of (target);

    for (auto& chain : h.chains)
    {
      if (chain.target == target || chain.base == target || chain.stub == base)
        return &chain;
    }

    return nullptr;
  }
}

int
SK_PlugInHooks_Create (HMODULE owner, const wchar_t* name, void* target, void* detour, void** original)
{
  if (target == nullptr || detour == nullptr)
    return MH_ERROR_NOT_EXECUTABLE;

  auto& h = hooks ();

  std::scoped_lock lock (h.lock);

  auto* chain = find (h, target);

  if (chain == nullptr)
  {
    chain_s fresh;
    fresh.name   = name != nullptr ? name : L"PlugIn Hook";
    fresh.target = target;

    if (! new_stub (h, fresh))
      return MH_ERROR_MEMORY_ALLOC;

    if (const MH_STATUS status = install (fresh); status != MH_OK)
      return status;

    MH_QueueEnableHook (fresh.base);

    if (fresh.base != target)
      SK_LOGs1 (__SK_SUBSYSTEM__, L"%ws: on top of Special K's own hook", fresh.name.c_str ());

    h.chains.push_back (std::move (fresh));

    chain = &h.chains.back ();
  }

  // Hooked with the same function again: it must not call itself
  for (auto& link : chain->links)
  {
    if (link.detour == detour)
    {
      if (original != nullptr && link.original != nullptr)
        *original = *link.original;

      link.original = original;

      connect (*chain);

      return MH_OK;
    }
  }

  chain->links.insert (chain->links.begin (), { owner, detour, original, false });

  connect (*chain);

  return MH_OK;
}

size_t
SK_PlugInHooks_Release (HMODULE owner)
{
  auto& h = hooks ();

  std::scoped_lock lock (h.lock);

  size_t released = 0;

  for (auto it = h.chains.begin (); it != h.chains.end ();)
  {
    auto& chain = *it;

    const size_t theirs =
      std::erase_if (chain.links, [&](const link_s& link) { return link.owner == owner; });

    released += theirs;

    if (theirs != 0)
      connect (chain);

    if (theirs == 0 || (! chain.links.empty ()))
    {
      ++it;
      continue;
    }

    if (chain.base != nullptr)
    {
      SK_DisableHook (chain.base);

      // A thread may still be on its way through the stub
      store (chain.first, chain.base);

      SK_RemoveHook  (chain.base);
    }

    it = h.chains.erase (it);
  }

  return released;
}

void
SK_PlugInHooks_MakeWay (void* target)
{
  auto& h = hooks ();

  std::scoped_lock lock (h.lock);

  for (auto& chain : h.chains)
  {
    if (chain.base == nullptr || chain.base != target)
      continue;

    // Nobody comes this way any more, then what the plug-ins call is the function itself again
    MH_DisableHook (target);

    chain.original = target;
    chain.base     = nullptr;

    connect (chain);

    MH_RemoveHook (target);
  }
}

void
SK_PlugInHooks_Applied (bool queued)
{
  auto& h = hooks ();

  std::scoped_lock lock (h.lock);

  for (auto& chain : h.chains)
  {
    if (chain.base == nullptr)
    {
      if (install (chain) != MH_OK)
        continue;

      connect (chain);

      MH_EnableHook (chain.base);

      SK_LOGs1 (__SK_SUBSYSTEM__, L"%ws: moved on top of Special K's own hook", chain.name.c_str ());
    }

    bool turned_on = false;

    for (auto& link : chain.links)
      turned_on |= queued && (! std::exchange (link.on, true));

    if (turned_on)
      connect (chain);
  }
}
