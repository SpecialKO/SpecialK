# Live patching Special K: design

Status: **all five [milestones](#milestones) are done, tested in a small D3D11 app and in two real games, 64-bit and 32-bit, with local and global injection.**
Written 2026-12-28 against `09905c48a` (main, 26.12.28.2) and sk-devtools 0.10.0.
*(tested)* means tried, with the current code or with the throwaway prototype before it; see [Test results](#test-results).

To use it, see `docs/live.md` in sk-devtools.

## Goal

Edit a function in Special K, save, and have the running game use the new code a few seconds later, with
Special K's state intact. For development only: none of this is in a release build.

## Summary

| Question | Decision |
|---|---|
| Who does what | A new tool in sk-devtools, **`sk-live`**, compiles the file and builds a patch. **Special K** loads it and switches functions over between two frames. SKIF is not involved. |
| What a patch is | A normal DLL made by `link.exe`, holding what changed in one or more recompiled source files, what that needs, and tables. It has no code of its own to run. |
| How it keeps state | Every use of a variable or function Special K already has is redirected to Special K's copy. |
| Which build | A separate development build **without link-time code generation (LTCG)**. |
| Headers | Every file that the change can reach is compiled again, and all of them become one patch. |

## What it covers

| Change | Live? |
|---|---|
| Code inside existing functions, including lambdas, `__try` and C++ exceptions | Yes |
| New functions, new global or static variables, new Windows API calls | Yes, also if other files use them. New variables keep their value in later patches |
| New `SK_RunOnce` in a function that already has some | Yes, see [Matching state](#matching-state) |
| Initial value of an existing variable | No. The variable keeps its current value; `sk-live` warns |
| Type of an existing variable | Yes, but it starts over; `sk-live` warns |
| Length of an existing array | No. `sk-live` refuses |
| Virtual functions, new `thread_local` | No. `sk-live` refuses and says why |
| Members of a class or struct | No. `sk-live` refuses and names it, because existing objects keep the old layout. New methods that are not virtual are fine |
| What a lambda captures | Yes. It counts as a new lambda, and one that is still in use keeps running its old code |
| Value of an existing `enum` constant | Yes, but values stored before keep the old one; `sk-live` warns |
| Headers | Yes, mostly in 4 to 15 seconds, up to 55 for what every file uses; see [Headers](#headers) |
| Files outside of `src` and `include` | No. `sk-live` refuses, because there is no copy to compare with |
| Start-up code that already ran | Patched, but it does not run again |
| A thread's endless loop | Only the functions it calls. The loop itself never returns to be replaced |

## How it works

```
save file ─> compile it ─> compare with ─> link a ─────> Special K loads ─> between two frames:
             (as before)   the original    patch DLL     and fixes it up    switch functions over
             └────────────── sk-live ─────────────┘      └───────────── Special K ─────────────┘
```

1. Special K starts and writes a **session file** saying which exact build it is and where it is loaded.
2. `sk-live` finds the session and the saved objects, sources and map of that build.
3. After a save, it recompiles that file, or all files that use a header, and works out which functions changed.
4. It links a patch DLL and puts it in the session's folder.
5. Special K checks it, loads it and fills in the addresses. The game does not wait for this.
6. At the end of a frame, Special K switches the changed functions over and reports back.

## Development build

A property sheet, `tools/livepatch.props`, applied on top of the existing project, so `SpecialK.vcxproj` stays as it is.
`tools\livepatch.bat` runs it:

| Command | Does |
|---|---|
| `tools\livepatch.bat` | Builds `SpecialK64.dll` into `build\LivePatch\bin`. The installed Special K is not touched |
| `tools\livepatch.bat 32` | Builds `SpecialK32.dll` instead. `32 64` builds both |
| `tools\livepatch.bat rebuild` | From scratch |
| `tools\livepatch.bat install` | Builds, then copies the DLL and PDB over the installed Special K |

Options can be combined, e.g. `32 64 rebuild install`.

| Setting | Value | Why |
|---|---|---|
| `WholeProgramOptimization`, `LinkTimeCodeGeneration` | off | LTCG object files hold no usable code or symbols |
| `DebugInformationFormat` | `/Z7` | Debug information stays in each object, so one file can be compiled alone |
| `OptimizeReferences` | off | Keeps functions a later patch may call |
| `DelayLoadDLLs` | `tobii_stream_engine_sk64.dll` (or `sk32`) | Without the setting above, its import stays in and Special K won't load where that DLL is missing. *(tested)* |
| Map file | on | Lists the address of every function |
| DirectXTex, MinHook, lzma | own copies in `build\LivePatch\obj\<platform>\lib` | The normal ones use LTCG. One such library makes the linker restart with LTCG for everything |
| Headers made from shaders | `build\LivePatch\obj\<platform>\SpecialK\generated` | In `include\shaders` every build writes them again, with other content per platform, and `sk-live` took that for an edit. A first build in a new checkout could not be patched at all *(tested)* |
| `SK_LIVE_PATCH`, `src\diagnostics\live_patch.cpp` | on, added | Special K's half of live patching. No other build has it |
| Everything else | as Release | Same optimisation, so behaviour stays close to what users run |

Also needed:

- **Special K 26.12.28.2 or later.** From 26.8.29.1 until then, `SK_SleepEx` was `__forceinline` in a `.cpp` file, so
  without LTCG other files had nothing to call and the link failed. **Never remove `__forceinline` from an older version:**
  it hid an invalid `noexcept` that ends the game when one of its APC callbacks throws; see [Test results](#test-results).
- **A copy of the sources and headers**, which the script makes in `build\LivePatch\obj\<platform>`. Patches always compare with the build, never
  with the last patch. The objects, DLL and map are used where the build left them, so after another build, games that
  still run the previous one can't be patched any more. A full copy per build (about 1 GB) would lift that.
- **The types in the precompiled header**, as a small object that `sk-live` makes from the same build's `stdafx.obj`. One from an older build made
  `link.exe` run forever, so `sk-live` also stops a link after two minutes. *(tested)*

## `sk-live` (sk-devtools)

A C++ command line tool in a new `live` folder, like the existing tools.

| Command | Does |
|---|---|
| `sk-live watch` | Patches on every save |
| `sk-live patch <file>` | One patch, for a `.cpp` file or a header |
| `sk-live check <file>` | Shows what would change, or why it can't, without applying. `--32` for the 32-bit build |
| `sk-live check all` | Recompiles and compares every file. Without edits, nothing may look changed. Fails if a file could not be compared |
| `sk-live undo [all \| <file.cpp>]`, `sk-live redo [<file.cpp>]` | Takes patches back, or takes that back |
| `sk-live status` | Lists games and their patches |

### Watching

**The game follows the source.** That one rule decides every case:

| Case | What `watch` does |
|---|---|
| A file is as it was built, or only comments differ | Takes its patch back |
| A game starts | Patches in all edits since the build |
| Saved without a change | Nothing |
| More than 10 files at once | Nothing: that is another branch, and needs a build. Later saves are patched |
| A header changed | Patches every file that the change can reach |
| Several files saved together | One patch, since one can need the other. If that fails, one by one |
| A file uses a function that is not there yet | Says so, and tries again once another file was patched |
| It does not compile, or is refused | Says why, in the game too, where someone is probably looking |
| Several games run this build | Refuses and lists them, unless `--pid` names one |

It looks at `src` and `include`, waits until nothing has changed for 0.2 seconds, because editors save in several steps, and then does the same as
`sk-live patch`. Several `sk-live` commands can run at once: they wait for each other per game and per build.

### Building a patch

1. **Compile** with the original command line, changing only the output path. The object file holds that command line, the
   compiler's path and a checksum of every source, so nothing depends on MSBuild. The source path must be spelled exactly
   as before: it is part of `__FILE__`, and a different spelling makes unchanged functions look changed. *(tested)*
2. **Find every address.** The map has functions but not static variables. The original object file says where in each
   function a variable is used, so the address is read from that spot in the linked DLL. Every section read this way is
   also compared byte for byte, which proves the snapshot matches. *(tested)*
3. **Find changed functions** by comparing code and what it refers to, against the original object. Contents of
   constants are compared too, or an edited table would be missed. Exception handlers and unwind data count as part of
   their function, and are never switched on their own. *(tested)*
4. **Match renamed state**; see below.
5. **Write the tables** and link. Each place to fix is given to `link.exe` as a relocation, so the linker
   itself works out where it ended up. No PDB or map of the patch has to be read back.

Rules the prototype showed are needed:

| Case | Rule |
|---|---|
| Existing function or writable variable | Always use Special K's copy |
| String literals and other constants | Use the patch's copy |
| `__ImageBase` | Leave to the linker. It must be the patch's own |
| Array access relative to the image base, in code | Redirect like any variable. Missing this silently gives the patch its own copy |
| Unwind data and exception tables | Must stay inside the patch, so outside functions go through a small jump |
| Weak symbols (`operator delete`) | Use Special K's definition, or that of the default they name |
| `.drectve` linker directives in the object | Blank them |
| Precompiled header types | Link a small object with only the type records, so the debugger still works |
| A Windows function Special K did not import | Comes from the import library as usual |

### Headers

1. **Which files.** MSBuild's log lists every file that the compiler read for each source file. A recompiled file may use other headers by
   now, so the compiler writes that list again each time (`-sourceDependencies`).
2. **The precompiled header** holds 65 of the 139 headers. If one of those changed, it is made again beside the original, in 4 seconds, and
   used for the about 205 files that need it. Changed classes are found in it at once, before compiling anything else.
3. **Leave out the files that the change can't reach**; see below. Compiling is nearly all of the time: 640 seconds of work for one of those headers, or 50 with 14
   compilers at once.
4. **Compile** the others in parallel, below normal priority. A file whose code came out the same needs no closer look, and is remembered.
5. **Compare each file** with its original, as for a single one. Lines in an edited header count as places in the source too.
6. **One patch for all.** If any file does not compile or is refused, nothing is patched: files that disagree about a header must not run together.

**Which files a change reaches.** C++ can only use something by its name, or by the name of something whose declaration leads to it. So `sk-live` splits
the old and the new header into declarations, takes the names of those that differ, adds the names of every declaration that mentions one of
them, and so on. A file without any of these names would compile to the same code. The special cases:

| Case | Rule |
|---|---|
| Method that is not virtual | Only reached by code that names it and also something that leads to its class. Otherwise `Release` would connect everything |
| Constructors, destructors, operators, virtual methods, default values of members | Used without their name, so the class counts |
| Methods that library code calls by itself, such as `lock` or `begin` | The class counts |
| Macros that glue names together (`a##b`) | Reached if one of the names can be made of the pieces that are written there |
| Code or a variable that every file with the header gets | All files that use that header |
| `#if` and `#include`, macros without SK in their name, anything it can't read | All files are compiled, and it says why |
| Comments only | Nothing is compiled |

This reads the source, so it can be wrong in a way that compiling can't. `--full` compiles everything. It was tested against that; see
[Which files a header reaches](#which-files-a-header-reaches).

What several files have in common stays one thing:

| Case | Rule |
|---|---|
| `inline` function in many files | The linker keeps one copy, as in Special K itself, and it replaces Special K's |
| `inline` variable, or static variable in an `inline` function | One for all files. An earlier patch's is used, also if another file added it |
| Function that one file adds and another calls | Calls go to its first version for good, which is redirected like any other function. So either file can be patched alone later |
| Static variable in an `inline` function of a header that was not edited | Its name can't have changed, so it is matched by name. The compiler can leave out some of its uses |
| Undo of one file | Possible, but the others keep the new header. That is up to the user |

### 32-bit

The same steps, with these differences:

| Case | Rule |
|---|---|
| Distance | No limit, so no address is reserved and Windows chooses where a patch goes |
| C names (`_f@12`) | Static variables in such a function have the 12 in their name too, which Windows' `UnDecorateSymbolName` can't read. `sk-live` takes it out first. *(tested)* |
| Exception handlers | They are registered at run time instead of in a table. `link.exe` gets `/SAFESEH:NO`, or Windows would ignore those in a patch |
| `__except` | `_except_handler3` checks that its own address is in the same DLL as the function's table, so a patch has a jump to it. Without that, `__except` in a patch catches nothing. *(tested)* |
| `__tls_array`, `__except_list` | Fixed numbers that only the linker knows |
| First patch of a function | Pausing all threads takes 16 to 72 ms, against 4 to 12 ms, so one frame is longer. After that, 0.1 ms or less |

### Matching state

The compiler names a static local by its position among the braces in its function. Adding one `if` block above an
`SK_RunOnce` renames its "already ran" flag, and once-only code would run again. *(tested: it does)*

`sk-live` therefore matches static locals by **place in the source**. It compares the old and new source. A place is either a
line that both have, or everything between two such lines. For each variable it collects all places where it is used, and
pairs those that share the most. Variables that share equally much are paired in order, if there are as many before
as after. If not, it **refuses the patch** and names the variable; `--new-state` overrides that. *(tested)*

| Special case | Rule |
|---|---|
| "Already initialised" flag of a static variable | Follows its variable, which the code that sets it shows. A mismatch would initialise a variable twice or never |
| Code inlined from another function in the file | Counts at its own line, which the debug information has |
| Variable only used in places that are gone | Starts over, with a warning |
| Lambdas and types inside functions | Matched by the line that defines them |
| Several statements in a macro's argument | The compiler puts all of them on one line, so adding an `SK_RunOnce` there is refused |
| Functions and constants | Need no such care: a second copy does no harm |

### Class layout

The debug information lists every class with its members. If one that existed before has other members, offsets or sizes, the patch is
refused. *(tested)* A few variables are missing from the debug information, and which ones varies per compile. For those only the size is compared.

### Later patches

Each patch is compared with the original build, so a newer patch of a file replaces the older one completely. A
variable first added by a patch survives that: `sk-live` leaves a list of them beside each patch, with their
types, places and addresses, and later patches refer to them there. That is why fix-ups name a module. *(tested)*

- They are matched against every earlier patch of the file, so removing one and adding it back finds it again.
- Undo does not reset them.
- Variables and functions that other files can use are found in patches of any file. Static ones belong to their file.

## Patch format

The DLL exports one symbol, `SKLivePatch`:

```c
struct SK_LivePatch
{
  uint32_t magic, version;                    // refuse if either is unknown
  uint32_t sk_timestamp, sk_image_size;       // must match the running Special K
  GUID     sk_pdb_guid;
  uint32_t sequence;
  uint32_t title;                             // what was saved, such as a header
  struct { uint32_t rva, count; } units, fixups, slots;
  struct { uint32_t rva, count; } inits;      // initialisers of new variables
};

struct Unit     { uint32_t source; struct { uint32_t rva, count; } redirects; uint32_t added; }; // one source file
struct Fixup    { uint32_t site; uint16_t type, module; uint32_t target; int32_t addend; };
struct Slot     { uint32_t slot, target, module; };       // jump to an outside function
struct Redirect { uint32_t from, module, to, name; };     // from: in that module, to: in the patch
```

`module` is 0 for Special K, or the sequence number of an earlier patch. Every address is relative to its DLL's base.

## Special K

One new file, `src/diagnostics/live_patch.cpp`, compiled only when the property sheet defines `SK_LIVE_PATCH`.

### Session

`%TEMP%\SK\LivePatch\<pid>\session.json` holds the process ID, DLL path, load address, timestamp, PDB GUID, and
**a free address near Special K for the next patch**. `sk-live` links with `/BASE:<that address> /DYNAMICBASE:NO`.
This is not optional: left to Windows, patches landed 2.2 to 2.5 GB away, beyond the 2 GB that 64-bit code can reach. *(tested)*
Special K keeps that address reserved until just before it loads the patch, or something else may take it first.

The same folder carries everything else: patches, `request.json` from `sk-live` and `result.json` from Special K. Each is renamed into
place when complete. Special K must try again if it can't open a request at first: it is notified while the
other side is still renaming. *(tested)*

| Request | Special K does |
|---|---|
| `{"do":"apply","file":"patch_3.dll","undo":["x.cpp"]}` | Loads that patch from the session's folder and switches to it. In the same step, takes back those of files that are as they were built |
| `{"do":"undo","all":true}`, or with `"source":"x.cpp"` or `"sources":[...]` | Takes back all patches, or those of these files. Without either, the last one, with all of its files |
| `{"do":"redo","source":"x.cpp"}` | Takes back that undo. Without a file, for every one |
| `{"do":"report","message":"..."}` | Shows why a save could not be patched |

Each has an `id`, which the answer repeats. `session.json` lists the patches so far and whether each is in use.

### Prepare (worker thread)

1. Check magic, version, timestamp, size and GUID.
2. `LoadLibrary` the patch. In 64-bit, check that Special K is within 2 GB of all of it, or refuse and publish another address.
3. Check that every fix-up is inside the patch, leads to something in Special K or an earlier patch, and fits. Then write them. Change page protection once per section: the prototype did it per
   fix-up and took 18 to 63 ms.

Nothing uses the patch yet, so failing here changes nothing.

### Commit (between two frames)

In `SK_EndBufferSwap`, right before the plug-ins' end-of-frame callbacks:

1. For a function patched for the first time, create a hook with `MH_CreateHook`. It leads to `jmp [slot]`, and
   the slot holds the current version, the original for now. Queue them all, then one `MH_ApplyQueued`: for 16 functions
   that took 6 ms, against 221 ms when enabled one by one. If any of this fails, take it back and refuse. *(tested)*
2. Run the initialisers of new variables.
3. Write the slots. That is one atomic write per function, and all there is to do for functions patched before.

The worker thread then writes the result file, the log lines and a notification.

Use `MH_CreateHook` directly: `SK_CreateFuncHook` silently removes an existing hook. If a function already has one, such
as an sk-devtools probe, refuse.

If no frame is drawn for two seconds, commit from the worker thread and say so in the log.

**Undo** points the slot at the previous version or the original. Patches are never unloaded, because a thread may
still be inside one.

### "Is the caller Special K?"

Special K checks who called a hook with `SK_GetCallingDLL ()`: 51 comparisons in 19 files, at least 25 of them against
itself. Code in a patch is in another DLL, so it would look like the game calling, for example in the HID and
waitable timer hooks.

`SK_GetCallingDLL` and both versions of `SK_GetModuleFromAddr` return Special K for any address inside a patch. *(tested)* The other
direct uses of `GetModuleHandleEx (..FROM_ADDRESS..)` stay as they are: they pin or name a DLL, or load its symbols, and
for that the patch's own DLL is the right answer.

### Crash reports

Every patch applied is logged, and a crash log starts with the list, so that a patched session is never mistaken for a clean one.
*(tested)*

```
This is not the code Special K was built from, these functions were live patched:
  #4 framerate.cpp
    SK::Framerate::Tick
    SK::Framerate::TickEx
    SK::Framerate::Limiter::wait
Live patches that are not used anymore, but still loaded: #3 sound.cpp (undone), #2 framerate.cpp (replaced), #1 framerate.cpp (replaced)
```

Each patch has its own PDB beside it. The stack in the crash log shows patched functions with their name, file and line, if Special K's
own PDB is there too.

### Console and control panel

| Where | What |
|---|---|
| Control panel, section **Live Patches** | One line per source file: a checkbox that switches between the patch and the original code, the number of the patch, and its functions as a tooltip. Buttons to undo the last patch, undo all and redo all. The last result, also when `sk-live` could not make a patch |
| `LivePatch.Status` | The same list as in a crash log, and the last result |
| `LivePatch.Undo [all \| <file.cpp>]`, `LivePatch.Redo [<file.cpp>]` | As in `sk-live` |

All of them only hand a request to the worker thread and return: they often run on the thread that draws, which can't wait for the end of its own frame.

**Undo** without a file name takes back the newest patch in use, and the one before it of the same file takes over. With `all` or a file name, the original code returns.
**Redo** restores what the last undo of that file took back.

There is no command that loads a patch from a path. `sk-live` puts it in the session's folder, and nothing else is ever loaded.

`sk-mcp` has the tool `sk_live`, which runs `sk-live.exe` for the attached game. Changing something needs its highest permission level, `full`.

## Safety

- **Development builds only.** The code does not exist in a release.
- **Exact build only.** A mismatch is refused, never guessed around.
- **Off in elevated games.** The session folder is writable without administrator rights, so loading DLLs from it would
  let any program gain them. Use `SK_IsAdmin ()`, with no override in the first version.
- **Not for online games or anti-cheat,** like the rest of sk-devtools.
- **Refuse rather than apply part of a patch.** Everything is checked before the first function is switched.

A patch can still crash the game by being wrong, or by changing how two functions share data while another thread is
between them. That is accepted for development.

## Alternatives not chosen

| Alternative | Why not |
|---|---|
| SKIF applies patches from outside | It can't pick the moment between frames, has no code for writing into games, and ships to players |
| Patch as a plug-in, on the plug-in branch | A reload removes the old hooks first, so the original code runs for a moment. A failed init can't be retried by rebuilding. The changes to `SK_GetCallingDLL` and load address are needed in Special K anyway. It would also tie this to an unmerged branch |
| Copy code into plain memory, like blink | On 64-bit, C++ exceptions thrown from code outside a DLL are not expected to work, and debuggers can't show it. blink also gives static variables new copies |
| Live++ | Does all this today and can apply between frames, but is commercial and also needs the non-LTCG build. Still a good fallback, or a way to try the idea first |

## Test results

MSVC 14.44. 64-bit, unless it says otherwise.

### Which files a header reaches

A different marker was put into every `inline` function of Special K's headers and, in a second round, in place of numbers in them. Everything was compiled once with
all of them, and the machine code shows which files each one ended up in. That was compared with what `sk-live` works out for each change alone.

| Test | Result |
|---|---|
| 1,159 `inline` functions, 20,802 places in the machine code | No file left out that needed it. Half of the changes reach at most 2 files of 210 |
| 905 default values, arguments, constants and macros | The same, after 11 cases turned out to be other numbers that looked like a marker |
| First version of the rules | Left out files in 50 cases. All are fixed |

| Change, in the small app | Before | Now |
|---|---|---|
| Comment in `config.h` | 50 s | 0.3 s |
| New function in `config.h`, enumeration in `core.h`, `inline` function in `thread.h` | 50 s | 4 to 5 s |
| `inline` method that two files use | 50 s | 8 s |
| Constructor that seven files use | 50 s | 10 to 14 s |
| `SK_QueryPerf`, which is `inline` in 60 files | 54 s | 27 s, with the same 103 functions switched |

One of the numbers became the size of an array, and the compiler took 32 GB of memory. `sk-live` now stops it at 8 GB.

### Wider testing

**Normal release builds**, 64-bit and 32-bit, of the same source:

| Test | Result |
|---|---|
| The five changed files compiled with and without the changes, without link-time code generation | No reference to live patching is left. What differs are line numbers in macros, and the order of a few instructions in 32-bit |
| Exports and imports of the DLLs, against a build without the changes | The same |
| Helltaker (both versions) and Celeste with global injection | Start, run and close with exit code 0, and create no session for `sk-live` |

**Global injection**, with an install of its own whose shared names were changed, so that the user's Special K and SKIF took no notice:

| | Helltaker, 64-bit | Helltaker, 32-bit | Celeste, 32-bit |
|---|---|---|---|
| Engine and API | Unity, D3D11 | Unity, D3D11 | .NET (XNA), D3D9 |
| Patches in one session, headers and `.cpp` files | 12 | 8 | 22 |
| Header used by six files, from saving to running code | 6.7 to 6.9 s | 6.2 to 6.3 s | 6.2 to 6.6 s |
| Frame rate meanwhile | 60 FPS | 60 FPS | 61 FPS |
| `injection.cpp` with 68 or 69 changed functions, which use memory that all programs share | Works, also while the service starts and stops | Works | Not tried |
| Large files with an edit in every function, at once | 4 files, 378 functions | Not tried | 17 files, 1,266 functions, the D3D9 code among them |
| Closing the game | Exit code 0 | Exit code 0 | Exit code 0 |

Celeste was only tried on its title screen.

**Not caused by live patching, but found on the way:** with NvAPI on, Special K crashed at every start of 64-bit Helltaker with global injection, inside NVIDIA's DLL, also
without any of these changes. In 32-bit it did not. These tests ran with NvAPI off.

### Milestone 5

**Headers**, in the small app, 64-bit and 32-bit:

| Test | Result |
|---|---|
| Header used by six files, given an `inline` function, an `inline` variable, a constant and a declaration; a fourth file starts to use it | One patch for three files. The variable and the function's counter are shared by both users |
| Only the header saved again, with another static variable in front of the counter | Files that began to use it are found, and the counter goes on |
| New function in one file, called from another. Changed in its own file only, then with another parameter in both | The caller uses the new version each time |
| Variable in the header becomes a `float` | Starts over, with a warning |
| Undo of the last patch and of all, redo, header restored | All files of a patch go back together, down to the original code |
| Error in the header, or in one of its files | Nothing patched. Two files saved together are then tried one by one |
| Function that is used before it exists | Named, and patched in once the other file was saved |
| Header saved again while its files compile | Only the last version is patched |
| Comment in `config.h`, which 208 files use | 50 s, no function changed. The app stayed at 60 FPS |
| New member in `sk_config_t` | Refused by name after 4 s |
| `SK_QueryPerf` in `framerate.h` changed, which is inlined all over Special K | 54 s. 103 different functions in 60 files switched in 12 ms |

**32-bit**, in the small app:

| Test | Result |
|---|---|
| All 195 source files recompiled unedited | None of 37,922 functions reported as changed, 35 s. In 64-bit none of 40,924 in 210 files, 51 s |
| Random edits as in milestone 3, two rounds each: 5,479 places per round, then two patches in a row | 0 variables wrong. 7,626 found again, 5,334 new |
| The same in 64-bit | 0 wrong. 8,554 found again, 5,967 new |
| Edits in every function of 14 large files, all patched at once, both versions side by side | Over 1,050 functions replaced in each, 60 FPS, all undone, exit code 0 |
| C++ exceptions, `__except`, exceptions from Special K's own code | Caught, once `__except` was fixed as above |
| Broken, foreign and repeated patches | All refused |
| Crash in patched code | The crash log names the patches and the patched functions. **Once in nine crashes the app hung** while writing it; not reproduced, cause unknown |

**In Helltaker**, both versions, only by saving files while the character kept moving:

| | 64-bit | 32-bit |
|---|---|---|
| Patches in one session, headers and `.cpp` files | 14 | 13 |
| Header used by six files, from saving to running code | 6.6 to 7.2 s | 6.1 to 6.6 s |
| Header used by 209 files (194 in 32-bit) | 54 s | 54 s |
| Frame rate meanwhile | 60 FPS, 8 frames over 25 ms | 60 FPS, 6 frames over 25 ms |
| Longest frame around a switch, first patch of a function | 18 ms | 37 to 58 ms |
| The same, later patches | 18 to 20 ms | 18 to 26 ms |
| Closing the game | Exit code 0 | Exit code 0 |

The game itself has frames of 50 to 60 ms whenever the level restarts, with and without patches.

### Milestone 4

In the small app, with `sk-live watch` running:

| Test | Result |
|---|---|
| Save `framerate.cpp` | New code runs 1.5 to 2 s later, and the measured frame rate followed |
| Revert a file, change only a comment, save without a change | Patch undone, nothing changed, nothing done |
| Edits made before the game or `watch` started | Patched in when both run |
| Compile error, changed header | Shown in the console, the log and the game. The next good save is patched |
| Save by writing a new file and renaming it, save again during the compile, two files at once | The last version is patched, each file once |
| 12 files saved at once and back again, with a patch in use | Not patched, and the patch undone when its file was reverted |
| Build again while `watch` runs, with edits | The next game runs the new build, and later edits are compared with that one |
| All 210 source files recompiled unedited, once more | None of 40,813 functions reported as changed |
| Header saved with the same content, or with a change | Fine, or refused by name |
| Two games running this build | Refused with both listed; `--pid` works |
| Undo and redo of the last patch, one file and all, from `sk-live`, the console, the panel and `sk_live` | As described above. Nothing to undo or redo is refused |

**In Helltaker** (64-bit), only by saving files, while the character kept moving:

| Test | Result |
|---|---|
| 31 saves in two minutes over `framerate`, `dxgi`, `core` and `window`, two of them with a compile error | 20 patches and 9 undos, all in use without touching the game |
| From saving to running code | 1.8 s (`framerate.cpp`), 3.6 s (`dxgi.cpp`), 2 to 5.5 s (`window.cpp`, `core.cpp`). Undo: 0.3 s |
| Frames, timed by a patch of `core.cpp` in 13 of those saves | 60 FPS throughout. Longest frame around a switch: 17 to 21 ms. Two frames elsewhere took longer than 25 ms, up to 53 ms; the cause was not looked into |
| Game closed and started again with edits in three files | All three patched in again. Exit code 0 both times |

**Found:** the compiler keeps the file it reads locked, for 0.2 to 0.8 s, so an editor can't save it again in that time. And building
fails while a game still uses the build, because Special K keeps its PDB open.

### Milestone 3

With random edits, `sk-live` was tried on every source file of Special K. Each test compiles the edited file for real and checks what every
variable was matched to.

| Test | Result |
|---|---|
| Every source file recompiled unedited | None of 40,750 functions in 210 files reported as changed, no warnings |
| Static variables and extra lines at the start of every function, 5,698 places in 210 files | All 9,251 new variables and flags recognised, none of the existing ones lost or swapped |
| Two patches in a row, the second with shifted lines, other types and more variables | 4,284 variables found again, 3,008 new, 0 wrong |
| New `SK_RunOnce` in front of existing ones, 270 places (10 of them in code that is not compiled) | Right in 208 files. Refused in 2, where the code is in a macro's argument |
| 25 edits to classes, structs, unions, enums and lambdas in three files | Layout changes refused by name, the rest allowed |
| Every "No" in [What it covers](#what-it-covers) | Refused with the reason |
| Eight patches and an undo in the small app | Added numbers, a list, a string and a once-only flag kept their values throughout |
| Crash in patched code, in the small app and Helltaker | The list above, and names and lines in the stack |
| Broken, foreign and repeated patches | All refused |

**In Helltaker** (64-bit): three sessions of 14 to 20 patches each over `framerate`, `dxgi`, `core` and `window`, with undos. Added variables
continued across all of them. The game stayed at 60 FPS and closed with exit code 0. Most switches had no longer frame than usual (17 to
20 ms). A few had one of 23 to 51 ms, but so did a refused patch, which changes nothing.

The first round of these tests found that `sk-live` could silently give an existing variable a second copy, or initialise one twice or never. Causes: only the first line
of use counted, some flags could not be told apart, and Windows' `UnDecorateSymbolName` gets some numbers wrong. All fixed,
and `sk-live` now refuses if two variables claim the same original.

### Milestone 2

`sk-live` and `live_patch.cpp`, in a small D3D11 app with Special K as a local `dxgi.dll`.

| Test | Result |
|---|---|
| Every source file recompiled unedited | 40,741 functions in 210 files, none reported as changed. Faults this found in `sk-live` are fixed |
| Addresses of writable variables, six large files | All found, at the same addresses as the prototype's |
| `Limiter::wait` patched to 30, then 45 FPS, undone twice | 60, 30, 45, 30, 60 FPS measured |
| From starting `sk-live` to running code | 1.5 s (`framerate.cpp`), 3 s (`dxgi.cpp`), 13 s (`config.cpp`), nearly all of it compiling |
| Switching functions over | 4 to 17 ms for a function's first patch, under 0.1 ms after that. **Once 454 ms**, right after a full build; not explained |
| 12 patches with undos across three versions, then other files | All took effect. Exit code 0 when closing |
| Six large files patched, `core.cpp` and `dxgi.cpp` among them | All took effect without disturbing the app, four of them in one session |
| Edited constant table, exception filter, `catch` type, `switch` | Only the functions using them reported. The new `switch` ran every case |
| C++ exceptions and `__try` in a patch | Caught as expected |
| Timer created by the app, and one by a patch | Special K logged the app's as the game's, not the patch's |
| Broken, foreign, far away and repeated patches, unknown and malformed requests, hooked function | Refused or ignored. The app kept running at 60 FPS |
| No frame drawn for two seconds | Switched at once, and logged |
| 200 requests while something keeps opening the answer file | None lost. Before Special K retried the rename, 35 of 54 were |
| The crash tests below | 6 of 6 |

**In a real game:** 64-bit Helltaker (Unity 2019, D3D11), local `dxgi.dll`, one session of 8 minutes with 45 patches.

| Test | Result |
|---|---|
| Frame limiter patched to 30 and 45 FPS and undone, repeatedly | 60, 30, 45, 30, 60 FPS measured with PresentMon |
| Eight files patched at once while playing: `dxgi`, `d3d11`, `core`, `window`, `control_panel`, `render_backend`, `scheduler`, `framerate` | All took effect |
| Longest frame around each switch | 17 to 20 ms at 60 FPS, never longer than a frame of the limit in use. First patch of a function: 4 to 5 ms |
| Sleep functions switched while threads were in them (18 threads use them, up to 9 asleep at once) | No crash, no stutter |
| Control panel open while its text was patched | Changed on screen |
| C++ exceptions and `__except` in a patch | Caught as expected |
| Frame times and frame rate after 45 patches, against a run without patches | Same. 50 to 60 ms frames when the level restarts occur in both |
| Memory | 531 MB against 508 MB. Patches are never unloaded |
| Closing with eight files patched | Exit code 0, no crash |

Patching was also useful for its real purpose: log lines added this way showed why Special K's limit was off in this game, without
restarting it.

**Still not tested:** D3D12, Vulkan and OpenGL games, a 64-bit game other than Helltaker, a game running as administrator, and patching with NvAPI on in 64-bit.

### Before milestone 2

A prototype: about 300 lines of Python and a small test program, in a scratch folder.

**Special K builds without LTCG** with `tools\livepatch.bat`, on 26.12.28.2.

| | |
|---|---|
| Full build (low priority) | 64-bit 1.3 to 2 minutes, 32-bit 1 minute |
| Change `framerate.cpp` and relink everything | 6 s, plus restarting the game |
| Compile one file | 2.4 s (`framerate.cpp`) to 14 s (`control_panel.cpp`, with three others compiling) |
| Build and link its patch | about 2 to 3 s more |
| DLL size | 20.3 MB, against 16.1 MB for the installed build |

**Addresses.** Over all 213 object files, every one of the 34,160 writable variables was located. Of about 77,500
functions, 4 were not. For eight large files the PDB named 3,730 of the variables, and agreed on all of them. It had no
entry for another 1,122, nearly all static locals. In 642 of 256,402 sections the bytes differed. All 642 are code or data
that several files share, where the linker keeps one copy. For 460 the kept copy was found in another object file; the
other 182 probably come from a library.

**Changed functions.**

| Test | Reported as changed |
|---|---|
| Four large files recompiled unedited (2,936 functions) | 0 |
| `SK_RunOnce` block added to `SK_EndBufferSwap` | 1. The shifted flags were matched by line |
| Same, `Limiter::wait` | 3 |
| Same, `SK_ImGui_ControlPanel` | 3 |
| Same, `SK_DXGI_DispatchPresent` | 10. The other nine match functions using macros that embed the file and line. Harmless |

**Applying.** All four patches loaded near the real `SpecialK64.dll` and applied. The DLL was mapped but **not running**.

**Running patched code** was tested in a small DLL standing in for Special K. Globals, file statics, static locals,
a `thread_local` and a lambda's static kept their values. New code ran, a new global was constructed, `__try` worked, and an
exception thrown by patched code was caught by both patched and original code. Undo restored the original. Without
state matching, the once-only code ran twice.

**In a running Special K** (a small D3D11 app, local injection). Two runs, 19 patches, no crash.

| Test | Result |
|---|---|
| Frame limiter patched to 45, 30 and 60 FPS | The measured rate followed. Ten patches in a row all took effect |
| Control panel patched while open | The change showed at once |
| `SK_EndBufferSwap` patched from inside itself | Worked, and its once-only code did not run again |
| 600 switches with four threads calling the function | No crash, no wrong result |
| C++ exceptions and `__try` in patched code | Caught as expected |
| Wrong build, too far away, failed load, already hooked | Refused |
| Stack in a debugger | Shows the patch's file and line |
| From starting the compiler to running code | 3 s (`framerate.cpp`) to 14 s (`control_panel.cpp`) |

**`SK_SleepEx` and `noexcept`.** `SK_SleepEx` and `SK_DelayExecution` can run the game's APC callbacks while they wait. Both
were `noexcept`, so a C++ exception from such a callback ended the process with `0xC0000409`, before the game's own handler
was tried. With `noexcept` the test app died every time. In 26.12.28.2, which removes it, all six exceptions reached the
app's handler. Inlining had only hidden this. Unity interrupts sleeping threads this way, and
Kaldaien confirmed that removing `noexcept` fixes the crash.

**The development build in a real game**, before patching existed. Helltaker (Unity 2019, D3D11), compared with a normal release build of the same
commit.

| | 64-bit development | 64-bit release | 32-bit development | 32-bit release |
|---|---|---|---|---|
| Intro and first level | Runs, keys work | Same | Same | Same |
| Frame rate (the game stays at 60) | 59.7 FPS | 59.7 FPS | 59.9 FPS | 59.9 FPS |
| 99% of frames under, first level | 18.1 to 20.0 ms | 18.1 to 18.2 ms | 18.9 to 19.4 ms | 19.3 to 19.6 ms |
| CPU use of one core, side by side, 16 samples | 50% (22 to 65) | 46% (25 to 74) | 45% (33 to 60) | 42% (29 to 54) |
| Special K's start-up, median of 6 | 404 ms | 401 ms | 351 ms | 347 ms |
| Closing the game | Exit code 0 | Exit code 0 | Exit code 0 | Exit code 0 |

The CPU difference is within the swings, though the development build was a little higher in both. The 60 FPS limit means a
difference in top speed would not have shown. The crash tests above pass 6 of 6 on both development builds.

**Not made, so not tested:** clang builds.

## Milestones

Each ends with something to show, and a reason to stop if it fails.

| # | Work | Done when |
|---|---|---|
| 1 | Property sheet, build script. *Done, checked in 64- and 32-bit Helltaker* | The development build runs a real game as well as Release does |
| 2 | `sk-live patch` in C++, `live_patch.cpp`, caller check. *Done, see [Test results](#test-results)* | An edit to `Limiter::wait` takes effect in a small D3D11 app, and undo works |
| 3 | Variables added by earlier patches, refusing layout changes, crash log. *Done, see [Milestone 3](#milestone-3)* | 20 patches in a row in a real game; every "No" in [What it covers](#what-it-covers) is refused with a clear message |
| 4 | `watch`, panel, `sk-mcp` commands, documentation. *Done, see [Milestone 4](#milestone-4)* | Save to running code without touching the game |
| 5 | Header changes, then 32-bit. *Done, see [Milestone 5](#milestone-5)* | A header edit patches every file that includes it |
