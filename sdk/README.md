# Special K plug-in SDK

A Special K plug-in is a DLL that adds to Special K for one game or for every game
(FAR for NieR:Automata is one). Special K finds the plug-in by its `plugin.json`,
loads it, keeps it up to date, and hands it one table of C functions: the plug-in
API. A plug-in needs no change to Special K.

This folder holds what a plug-in is built with. Special K's side lives in
`src/plugins/` and `include/SpecialK/plugin/`.

| Path | What it is |
|---|---|
| `include/SpecialK/plugin_api.h` | The plug-in API: the one header a plug-in needs |
| `imgui_shim/` | Special K's ImGui for plug-ins (windows, control panel sections) |
| `include/imgui/` | The ImGui headers that go with the shim (generated) |
| `include/SpecialK/imgui_layout.inl` | ImGui struct layout hashes (generated) |
| `ini/` | Special K's INI and parameter code, compiled into a plug-in |
| `samples/hello_plugin/` | A sample that uses one of everything |
| `tools/skplugin.ps1` | Signing keys, signed `.skplugin` packages, `version.ini` lines |
| `tools/imgui_gen.ps1` | Regenerates the ImGui files above from Special K's ImGui headers |

Plug-in API version: **1.5** (`SK_PLUGIN_API_MAJOR` / `SK_PLUGIN_API_MINOR`).


## Quick start: the sample

1. Open an x64 Visual Studio developer prompt (x86 for a 32-bit game) and run
   `samples\hello_plugin\build.bat`. It writes `build\x64\hello_plugin64.dll`
   and copies `plugin.json` next to it, so the build folder is a plug-in folder.
2. List that folder as a development folder in the game's Special K INI (the
   game's profile, for example `SpecialK.ini` or `dxgi.ini`):

   ```ini
   [PlugIns]
   DevFolders=C:\path\to\SpecialK\sdk\samples\hello_plugin\build\x64
   ```

   The control panel can do this too: **Plug-Ins > Special K Plug-Ins >
   Development Folders > Add Folder**. Either way it takes effect at the next
   start.
3. Start the game. The plug-in loads before the first frame (`"load_stage": "early"`).
   - The console has `Hello`, `Hello beep` and the variable `Hello.Beeps`.
   - The control panel has a **Hello plug-in** section, which shows or hides the
     sample's window.
   - The log has its lines under the `HelloPlugIn` tag.

To install it the way users would, copy the build folder to
`<game's Special K profile>\PlugIns\HelloPlugIn\` (this game only, on by default)
or `<Special K>\PlugIns\ThirdParty\HelloPlugIn\` (every game, off until it is
turned on for a game).


## Design

### One table of C functions

Special K exports `SKX_GetPlugInAPI (major, min_minor)` from `SpecialK64.dll` /
`SpecialK32.dll`. It returns a `const SK_PlugInAPI*`, or NULL when `major` is
not Special K's or `min_minor` is newer than Special K's. Special K passes the
same table to the plug-in's `SKPlugIn_InitEx`, so most plug-ins never call the
export themselves.

The rules that keep Special K and plug-ins built apart compatible:

- **C types only.** No `std::` types and no Special K classes cross the boundary.
  Strings go in caller-owned buffers. Special K and every plug-in link their own
  CRT, so memory is always freed by the side that allocated it.
- **Fields are only appended.** `SK_PlugInAPI::size` says how much of the table
  this Special K has. Before using a field newer than the minor version it asked
  for, a plug-in checks `SK_PLUGIN_API_HAS (api, field)` and turns the feature
  off when it is missing.
- **A new major version is a breaking change.** Special K refuses a plug-in built
  for another major version, or for a newer minor one.
- **Everything is owned.** Each callback, hook, D3D11 listener, constant buffer
  override, shader mark, changed setting, console command and variable is registered
  with the plug-in's `HMODULE`. Special K removes whatever a plug-in leaves behind when it unloads,
  reloads or fails its init.
- **One calling convention.** Every function pointer and callback is
  `SK_PLUGIN_CALL` (`__cdecl`), so 32-bit builds agree whatever default either
  side is compiled with.

Calls into a plug-in (its entry points, callbacks, D3D11 listeners and console
commands) run under an SEH guard. An exception is logged and the frame goes on.
An exception in init counts as a failed init.

### Entry points

A plug-in exports, undecorated (use a `.def` file, as the sample does, so 32-bit
names come out exact):

```c
BOOL SK_PLUGIN_CALL SKPlugIn_InitEx     (HMODULE hSpecialK, const SK_PlugInAPI* api, uint32_t flags);
BOOL SK_PLUGIN_CALL SKPlugIn_ShutdownEx (SK_UnloadReason reason);
```

`flags` is `SK_PLUGIN_INIT_BOOT` on the first load in the process and
`SK_PLUGIN_INIT_RELOAD` after a live reload, when boot-only steps (patches made
before the game started, for example) have already run. A boot-stage plug-in
loaded while Special K's DLL starts also gets `SK_PLUGIN_INIT_LOADER_LOCK`: init
then must not wait for another thread (see Load stages). A plug-in installed from
Special K's catalog and loaded while the game runs gets `SK_PLUGIN_INIT_BOOT |
SK_PLUGIN_INIT_LATE`: the game's swap chain exists and `SK_PLUGIN_CB_FIRST_FRAME`
has already passed (see Special K's catalog).

`reason` is `SK_UNLOAD_EXIT` (the game is closing), `SK_UNLOAD_RELOAD` (a newer
copy is about to load) or `SK_UNLOAD_FAILED` (init returned FALSE or raised an
exception, so the plug-in can undo what it did so far).

Returning FALSE from init unloads the plug-in. Its registrations are removed
first.

Older plug-ins export `SKPlugIn_Init (HMODULE)` / `SKPlugIn_Shutdown (LPVOID)`
(`WINAPI`). Special K still calls them when the Ex versions are missing. They get
no table, but can get it from `SKX_GetPlugInAPI`. The Ex names are new rather
than reused because the old ones are `__stdcall`, and a 32-bit plug-in exporting
a `__cdecl` function under an old name would corrupt an older Special K's stack.

### What a plug-in can do

All of it is in `plugin_api.h`, with a comment on every function. In short:

**Callbacks** (`register_cb`, type `SK_PlugIn_CallbackType`):

| Type | Called |
|---|---|
| `FIRST_FRAME` | Once, at the game's first Present (swap chain, sync interval, flags) |
| `BEGIN_FRAME`, `END_FRAME` | Every frame. End-frame runs once per Present. |
| `KEY_PRESS` | A key went down while the game had focus |
| `CONTROL_PANEL` | Draws the plug-in's part of Special K's control panel; returns true when a setting changed |
| `DRAW_WINDOWS` | Every frame, for the plug-in's own ImGui windows, whether or not the control panel is open |
| `EULA` | Extra terms in Special K's EULA dialog |
| `KEYBOARD_FILTER` | What the game reads from the keyboard (Win32 key state or DirectInput 8 scan codes), after Special K's filtering; may be changed |
| `DI8_MOUSE_FILTER` | DirectInput 8 mouse state; may be changed or made up |
| `XINPUT_VIRTUAL_PAD` | A virtual gamepad on XInput slot 0 |
| `EXIT_GAME` | The game is closing |
| `CONTROLLERS_CHANGED` (1.4) | A controller was connected or disconnected, another one is used than before, its headphone jack is or is no longer in use, or its audio device came or went. Called on the render thread, before `END_FRAME`; `get_controllers` has the new state. |
| `DISPLAYS_CHANGED` (1.2) | A display was connected or disconnected or has changed (its mode, HDR in Windows ...), or the game's window is on another one. Also half a second after Windows last told of a change, even when none of that is different. Called like `CONTROLLERS_CHANGED`; `get_displays` has the new state. |

**D3D11 events** (`register_d3d11_cb`): before and after `CreateBuffer`,
`CreateTexture2D`, `CreateShaderResourceView`, `Draw`, `DrawIndexed`, `Dispatch`,
`RSSetViewports`, `OMSetRenderTargets` and `ResolveSubresource`, on the hooked
vtable and on Special K's wrapped device context. Since 1.4 also the other draws and
dispatches: `DrawInstanced`, `DrawIndexedInstanced`, `DrawAuto`, the indirect ones and
`DispatchIndirect`.

- Each listener gets an args struct that starts with `SK_D3D11_EventHeader`.
- Before the call, the arguments are writable. Setting `skip` skips the call, the
  listeners after this one and this one's after step; calls that return an HRESULT then
  return `hr` to the game. The listeners before it get their after step, with `skip` set
  (since 1.4), so that they can put back what they changed.
- After the call, `hr` holds the result and created objects are in their out
  pointers.
- Listeners run on whatever thread makes the call, for any context: check
  `pDevCtx` if only the immediate context matters.
- A call a listener makes from inside its own event, on the same thread, does
  not raise that event for it again. Since 1.4 the listeners after it do get the event: a
  plug-in can make the call itself (twice, or with other arguments) and set `skip`, and
  the plug-ins after it see the calls that are really made.

**Everything else:**

- **Hooks:** `create_hook` (queued, takes effect at `apply_queued_hooks`), removed
  on unload. Since 1.4 several plug-ins can hook the same function, also one that Special
  K hooks itself (`SleepEx`, the methods of a D3D11 device context...): the plug-in that
  came last is called first, and its `original` leads to the next one, then to Special
  K's, then to the function. An older Special K loses its own hook on such a function.
- **Pixel shader constant buffer overrides:** `d3d11_add_ps_cbuffer_override` /
  `_set_`, Special K's existing mechanism, by shader hash.
- **Console:** `add_command`, `add_variable`, and `console_exec` to run any
  console command line.
- **Special K's settings (1.4):** `get_setting` / `set_setting` with the section and
  name a setting has in Special K's INI files, such as `Render.FrameRate`,
  `SleeplessRenderThread`. What a plug-in changes is only so while it is loaded: the
  INI file keeps the user's value, which is back when the plug-in goes. If the user
  changes the setting meanwhile, theirs counts. `SK_SETTING_SAVE` changes it for good.
- **A plug-in's own settings (1.4):** the same two functions without a section. Special
  K keeps them in `[PlugIn.<name>]` of the game's INI file:

  ```c
  bool skip_intro = true; // unless the user has another value
  api->get_setting (self, NULL, "SkipIntro", SK_SETTING_BOOL, &skip_intro, sizeof (skip_intro));

  if (ImGui::Checkbox ("Skip Intro", &skip_intro))
    api->set_setting (self, NULL, "SkipIntro", SK_SETTING_BOOL, &skip_intro, 0);
  ```

  `get_setting` with a section also reads what else is in that INI file, so a plug-in that
  was a part of Special K before can take over what its users have there.

- **Settings by key:** `get_cfg` / `set_cfg` with an `SK_CfgKey`. These cover the frame
  rate limit (as set, and as applied now), sleepless window and render thread,
  log level, EULA, OSD, the display's peak brightness, HDR support and state, and
  hiding HDR from the game. A key this Special K does not know returns false:
  leave that option out.
- **Folders:** `get_path` (`SK_PathId`). `SK_PATH_PLUGIN` is the plug-in's
  install folder, the one holding its `plugin.json`. Use it for the plug-in's own
  files, since the DLL itself runs from a copy (see below). Call it from the
  plug-in's own code: Special K finds the caller by its return address.
- **Render and window:** device, render API, frame time, frames drawn, game
  window, whether it is active, render monitor.
- **UI and input:** OSD text, frame limiter suspend, keybind dialog / parse /
  update, async key state, XInput poll, cursor position, what Special K's UI is
  using (`imgui_wants_input`, since 1.4 also the gamepad), screenshots, logging to Special K's log, and the
  HDR brightness draw callback for ImGui.
- **Controllers (1.4):** `get_controllers` lists the controllers that are connected:
  whose buttons they have (PlayStation, Xbox, Nintendo), how they are connected, when
  each was last used, which one is in use, and whether headphones are in its jack.
  These are PlayStation controllers, everything that XInput knows, and through Steam
  Input others such as a Switch Pro Controller. One that is shown to the game as an
  Xbox controller is not listed twice. Special K reads them anyway, so a plug-in needs
  no HID code and no search of its own.
- **Sound on a controller (1.4):** `controller_audio_endpoint` is the audio device of a
  DualSense or DualShock 4, which Special K keeps for it; `controller_speaker` has the
  controller play it on its speaker, and `controller_speaker_volume` (1.5) sets how
  loud that is. Leave the device's volume in Windows alone: it also changes a
  DualSense's vibration. The sound itself is up to the plug-in (WASAPI).
- **Shaders (1.2):** `d3d11_shader_crc32c` has the number Special K names a shader
  by, `d3d11_shader_bytecode` the shader as the game created it, to make a changed
  copy of it.
- **Shader marks (1.4):** `d3d11_mark_shader` does what Special K's shader tools do, by
  a shader's number: hide what is drawn with it, count it as part of the game's HUD
  (then Special K's key hides it, and screenshots without HUD work), draw it on top of
  everything, or as a wireframe.
- **Frame generation (1.4):** `get_frame_generation` tells whether Special K knows of
  frame generation in the game. A plug-in that finds it out in its own way (the game's
  DLSS-G state, say) tells Special K with `set_frame_generation`, so that its limiter
  and statistics count right.
- **Key bindings (1.2):** `keybind_prompt` is `keybind_dialog` for bindings that are
  read by the state of their key: Shift, Ctrl and Alt can be bound on their own, and
  Mouse 3 to 5.
- **Displays (1.2):** `get_displays`: where each is, HDR support and state, refresh
  rate, brightness, names.
- **Cursor (1.2):** `confine_cursor` keeps the cursor in the game's picture for as
  long as the plug-in needs it, and leaves the game's own setting in place otherwise.
- **Notifications (1.3):** `notify` and `dismiss_notification`: Special K's own, from
  any thread. The user can set for each how long it shows, or turn it off.
- **Code search (1.3):** `find_code` finds byte patterns in the game's exe or any other
  module, and tells how many places match. The places are kept in `CodeSearch.txt` in
  the game's profile, for one build of the module, so later starts do not search.
- **Code patches (1.3):** `patch_code` writes over code, and Special K puts the old
  bytes back when the plug-in unloads or reloads. `keep_code` does the same for code a
  plug-in writes itself, `restore_code` puts it back at once. Two plug-ins can patch
  the same place: when one goes, the other's patch stays.

Fields marked 1.2 to 1.4 are missing from an older Special K. Check for them with
`SK_PLUGIN_API_HAS` (for the controllers: that `minor` is at least 4), or set `min_minor` when the plug-in is no use without them. Registering a callback type Special K does not know returns NULL.

Register and unregister at any time. Every cookie a registration returns goes
back through `unregister_cb`. A hook has no unregister: it goes when the plug-in
unloads.

### ImGui through Special K (`imgui_shim/`)

A plug-in does not bring its own ImGui. It compiles `sk_imgui_shim.cpp` and
`sk_imgui_shim_gen.cpp` and includes `<imgui/imgui.h>` from `sdk/include`. Every
out-of-line ImGui function then calls Special K's, so plug-in windows draw in
Special K's frame with its fonts, style and input.

1. In init, call `SK_ImGuiShim_Init (api, &missing)`. It compares the ImGui
   struct layouts (public and internal) with Special K's and returns false when
   they differ: leave ImGui alone then, the plug-in was built against another
   ImGui. Functions Special K lacks are counted in `missing` and return zero if
   called.
2. At the start of every callback that uses ImGui, call `SK_ImGuiShim_Sync ()`.
   It picks up Special K's current ImGui context and costs next to nothing.

Each control panel callback runs inside its own ImGui ID, so two plug-ins' widgets
never clash.

### Special K's INI code (`ini/`)

`ini/sk_ini.cpp` compiles Special K's own `src/ini.cpp` and `src/parameter.cpp`
into the plug-in, so it can keep settings the way Special K does
(`SK_CreateINI`, `sk::ParameterBool`...). It needs a Special K checkout, not
only this folder. Put `sdk/ini/compat` first on the include path, then
`sdk/include`, then Special K's `include` (`build.bat` shows the order).

`ini/compat/SpecialK/stdafx.h` supplies what the INI code needs from the rest of
Special K. A plug-in with its own versions defines, before including it:

- `SK_PLUGIN_SDK_OWN_LOG`: its own log macros
- `SK_PLUGIN_SDK_OWN_FRAMES`: its own `SK_GetFramesDrawn` (for example from
  `api->frames_drawn`)
- `SK_PLUGIN_SDK_OWN_CONFIG`: its own `config` object

### Special K's everyday functions (`helpers/`)

Optional, for C++. Code inside Special K logs, reads settings, starts threads and hooks
functions with one line each. `helpers/` gives a plug-in the same names on top of the
API, for new plug-ins and for moving one out of Special K with few changes:

```cpp
#include <SpecialK/stdafx.h>

SK_PLUGIN_MAIN (MyPlugIn_Init)

bool               skip_intro     = true;
sk::ParameterBool* skip_intro_cfg = nullptr;

void MyPlugIn_Init (void)
{
  skip_intro_cfg =
    _CreateConfigParameterBool (L"MyGame.PlugIn", L"SkipIntro", skip_intro);

  plugin_mgr->config_fns.emplace ([]
  {
    if (ImGui::Checkbox ("Skip Intro", &skip_intro))
      skip_intro_cfg->store (skip_intro);

    return true;
  });

  SK_LOGi0 (L"Ready, skip_intro=%d", skip_intro);
}
```

| Part | Names |
|---|---|
| Start and end | `SK_PLUGIN_MAIN`: both entry points, ImGui, hooks applied after init, own threads waited for |
| Callbacks | `plugin_mgr->config_fns`, `begin_frame_fns`, `end_frame_fns`, `first_frame_fns`, `exit_game_fns`; also `window_fns`, `key_press_fns` |
| Log | `SK_LOG0` to `SK_LOG4`, `SK_LOGi0`, `SK_LOGs0`, `SK_ReleaseAssert` |
| Own settings | `_CreateConfigParameterBool`, `Int`, `Int64`, `Float`, `StringW` |
| Special K's settings | `SK_PlugIn_Setting <bool> x { "Render.FrameRate", "SleeplessRenderThread" }` in place of `config.<...>`; `__target_fps` |
| Hooks | `SK_CreateFuncHook`, `SK_CreateDLLHook2`, `SK_ApplyQueuedHooks`, `MH_QueueEnableHook` |
| D3D11 | `SK_ComPtr`, `SK_ComQIPtr`, `SK_PlugIn_OnDraw`, `SK_PlugIn_CurrentShader`, `SK_D3D11_DeclHUDShader_Vtx` / `_Pix` |
| Code | `SK_ScanAligned`, `SK_InjectMemory`, `SK_Debug_GetImageBaseAddr` |
| The rest | text, modules, time, threads, folders, notifications: see `sk_helpers.h` |

It compiles Special K's own `ini.cpp`, `parameter.cpp` and `com_util.h`, so it needs a
Special K checkout, as `ini/` does. `sk_helpers.h` says which files to compile and which
folders go on the include path, in which order. It needs API 1.4 (`min_minor`: 4).

Differences to the code inside Special K:

- Special K's own functions and variables are not there: hook the function that Special K
  hooks (`SleepEx`), not Special K's name for it (`SleepEx_Detour`).
- Draw handlers are not named in `d3d11.cpp`; a plug-in registers its own with
  `SK_PlugIn_OnDraw`.
- A plug-in's settings are in `[PlugIn.<name>]`, by key. What a user has in the old
  section is taken over at the first start.
- A thread of a plug-in must end when it unloads: have it wait for
  `__SK_DLL_TeardownEvent`.
- `first_frame_fns` are not called after a live reload: `SK_PlugIn_FirstFramePassed` tells.

### Building

The sample's `build.bat` is the reference: `/std:c++20 /EHsc /MT`, the shim and
the INI code compiled in, exports from a `.def` file, `user32.lib`. Build x64 for
64-bit games and x86 for 32-bit ones. Name the DLLs so both can sit in one
folder (`hello_plugin64.dll`, `hello_plugin32.dll`).


## Installing and loading

### plugin.json

Every plug-in folder holds a `plugin.json`. The sample's:

```json
{
  "name":        "HelloPlugIn",
  "title":       "Hello Plug-In (SDK sample)",
  "publisher":   "Special K",
  "dll":         { "x64": "hello_plugin64.dll", "x86": "hello_plugin32.dll" },
  "scope":       "global",
  "load_stage":  "early",
  "api":         { "major": 1, "min_minor": 0 }
}
```

| Key | Meaning |
|---|---|
| `name` | Required. Letters, digits, `_`, `-` and `.`, at most 64 characters. Becomes the INI section `[PlugIn.<name>]` and folder names; two plug-ins with the same name never both load. |
| `title` | Shown to users. Defaults to `name`. |
| `publisher` | Shown in the install dialog. |
| `dll` | The DLL file name, or one per architecture: `{ "x64": ..., "x86": ... }`. |
| `scope` | `"global"` (default) or `"game"`: made for one game. Decides where a `.skplugin` from the inbox installs, and a `"game"` plug-in installed for every game gets a warning in the log. |
| `games` | `[ { "platform": "steam", "id": "524220" }, ... ]`. A Steam app id, or for any other platform an id that is part of the game executable's path (an Xbox package name, for example). Used to install `.skplugin` files from the inbox for the right game and shown in the install dialog. It does not stop the plug-in from loading in other games. |
| `load_stage` | `"boot"`, `"early"` (default) or `"late"`. See below. |
| `api` | `{ "major": 1, "min_minor": 0 }`: the plug-in API version the plug-in needs. Defaults to Special K's major and minor 0. |
| `live_reload` | `true` lets Special K swap in a new copy of the DLL while the game runs. Default `false`. |
| `loader_lock_safe` | `true` says a `boot` plug-in's init waits for no other thread and shows no window, so it can load while Special K's DLL starts. Default `false`: it loads at the boot stage on Special K's init thread instead. See Load stages. |
| `version` | A version string shown to users. |
| `build` | An integer, compared with `version.ini`'s builds to find updates. |
| `update` | `{ "manifest": "<URL of version.ini>", "signing_key": "<base64>" }`. Turns on update checks. See Publishing. |
| `auto_install` | Only in a catalog entry: `"live"`, `"next_start"` or `"boot"` (installs as `"live"`). The plug-in installs itself when it is missing. See Special K's catalog. |

### Where plug-ins are found

Most specific first. A name loads only from the first folder that has it; other
copies show as **Duplicate**.

| Kind | Folder | On by default |
|---|---|---|
| Development | Each folder in the game's `[PlugIns] DevFolders` (separated by `;`). The folder holds `plugin.json` itself. | Yes |
| Game | `<game's Special K profile>\PlugIns\<name>\` (the game folder when it has a local config) | Yes |
| Global | `<Special K>\PlugIns\ThirdParty\<name>\` | No |

A game's INI turns a plug-in on or off, at the next start:

```ini
[PlugIn.HelloPlugIn]
Enable=true
```

The control panel's **Plug-Ins > Special K Plug-Ins** lists every plug-in found
with its status, folder kind, version and details, and has the on / off switch.

### Load stages

| Stage | When |
|---|---|
| `boot` | For plug-ins that patch the game's start-up code. With `"loader_lock_safe": true`, while Special K's DLL starts, before any of the game's code runs. This is under the loader lock, and init gets `SK_PLUGIN_INIT_LOADER_LOCK`: no thread starts until init returns, so init must not wait for one (thread pool work included) or show a window. Do such work inline, on a thread that is not waited for, or in `SK_PLUGIN_CB_FIRST_FRAME`. Without it (or with the game's `[PlugIns] LoadBootAtStartup=false`), on Special K's init thread while the game starts, before Special K's DXGI start-up; the game does not wait for it. Signed updates install before it. What asks first or downloads (a dropped package or pointer file, an unsigned update) can't happen while Special K's DLL starts, so it happens at the game's first frame, before the `late` plug-ins load, once Special K's hooks are in; nothing in the game's start-up waits for it. A `late` plug-in it installs loads then; one of an earlier stage, and an update to one that already runs, load when the game starts again. On a start where Special K checks plug-ins after a crash or a game update, the boot stage runs on Special K's init thread instead, while the game starts; the game does not wait for it, so it can create its device and swap chain before Special K's DXGI start-up. |
| `early` | With the `When=PlugIn` imports: render and input hooks are in, the first frame has not been drawn. |
| `late` | At the game's first Present (after any install questions left from Special K's start-up). |

Each stage also loads anything from earlier stages that has not loaded yet.

### How a plug-in loads

1. Special K copies the DLL, and its PDB when there is one, to
   `%TEMP%\SK\PlugIns\<name>.<generation>.<crc>\` and loads the copy. The plug-in's
   own folder can then be rebuilt or updated while the game runs, and debuggers
   still find the symbols. DLLs the plug-in ships next to it still load from its
   install folder. Older copies not in use are removed.
2. Special K calls `SKPlugIn_InitEx`. On success the plug-in shows as **Loaded**
   and a notification says so.

A plug-in that does not load shows why in the control panel and in the log
(`PlugInMgr`):

| Status | Why |
|---|---|
| Off | Turned off for this game |
| Duplicate | A more specific copy of the same name loads instead |
| Imported | An `[Import.*]` entry loads the same DLL |
| Unavailable | `plugin.json` names no DLL for this architecture, the file is missing, or it is built for the other architecture |
| Incompatible | Built for another plug-in API major, or a newer minor |
| Held back | The game changed or the plug-in crashed while starting, and the user chose to start without it |
| Failed | The copy, `LoadLibrary` or the plug-in's init failed |
| Available | In Special K's catalog for this game and not installed (see below) |

### Special K's catalog

Special K can offer plug-ins for the game that runs: its catalog. Each entry is a
`plugin.json` that Special K's own code adds for a game with
`SK_PlugInManager_AddCatalogEntry`, on Special K's init thread before the boot
stage. An entry needs `update` with both `manifest` and `signing_key`: without a
manifest it is skipped, and without a signing key it can't be installed. Installs
from the catalog are always signed.

A catalog plug-in with no installed copy shows as **Available** in the control
panel, with **Download and Install**. Special K then fetches the latest build
named by the manifest in the background, checks it against the catalog's signing
key and installs it into the game's `PlugIns\<name>\` folder (see Where plug-ins
are found). It loads the next time the game starts. From then on it is a plug-in
like any other and updates from its own `version.ini`. A failed install can be
tried again.

An entry with `auto_install` installs the plug-in without asking when it is
missing. The boot stage checks this once per start, and the download always runs
in the background: the game's start-up never waits for it.

| `auto_install` | Then |
|---|---|
| `"live"` | Loads into the running game at the end of a frame when the installed `plugin.json` allows live reload, else at the next start |
| `"next_start"` | Loads at the next start; a notification says it was installed |
| `"boot"` | Installs as `"live"` |

A plug-in loaded into the running game gets `SK_PLUGIN_INIT_BOOT |
SK_PLUGIN_INIT_LATE`. A `boot` or `early` plug-in missed the moments it would load
at on any other start, so a notification asks the user to restart the game for
the parts that only take effect as the game starts.

A game's INI turns automatic installs off for every catalog plug-in:

```ini
[PlugIns]
AutoInstall=false
```

`[PlugIn.<name>] Enable=false` turns one plug-in off, its automatic install
included.

### The older way: `[Import.*]`

A plug-in can still be loaded by an import entry:

```ini
[Import.HelloPlugIn]
Filename=C:\path\to\hello_plugin64.dll
Architecture=x64
When=PlugIn
```

It gets `SKPlugIn_InitEx` and the table the same way, but loads in place (no
copy), has no `plugin.json`, no updates and no live reload, and
`get_path (SK_PATH_PLUGIN)` fails for it.


## Developing

### Development folders

Point `[PlugIns] DevFolders` at the build output folder. It needs `plugin.json`
next to the DLL; the sample's `build.bat` copies it there. Development plug-ins
are on by default, never update, and are never held back by the recovery check.

### Live reload

A loaded plug-in whose `plugin.json` says `"live_reload": true` can be swapped
for a fresh copy of its DLL while the game runs. A reload is asked for by:

- the **Reload** button next to the plug-in in the control panel,
- the console command `PlugIn.Reload <name>`,
- a rebuilt DLL in a development folder, when **Reload a plug-in when its DLL is
  rebuilt** is checked under Development Folders (`[PlugIns] ReloadOnRebuild=true`).
  Special K looks once a second and waits until the linker has let go of the file.
- a signed update for the plug-in (see Publishing).

The reload happens between two frames, after the end-of-frame callbacks:

1. `plugin.json` is read again. It must keep the same name, a compatible API
   and `"live_reload": true`, or the reload is skipped.
2. `SKPlugIn_ShutdownEx (SK_UNLOAD_RELOAD)`, then Special K removes everything
   the old copy registered, its hooks included.
3. The DLL is copied to the next generation's folder and loaded, and
   `SKPlugIn_InitEx` gets `SK_PLUGIN_INIT_RELOAD`.

The old copy stays mapped, because a thread or a hooked call may still be
returning through it. So in `ShutdownEx (SK_UNLOAD_RELOAD)` a plug-in should:

- stop its threads,
- undo memory patches and hooks it made without the API,
- release the D3D objects it holds,
- save its settings.

Moments that already passed, like the first frame, do not come again for the new
copy.


## Publishing

### Signing key

```powershell
powershell -ExecutionPolicy Bypass -File sdk\tools\skplugin.ps1 NewKey -KeyFile MyPlugIn.key
```

This prints the public key for `plugin.json`'s `"update": { "signing_key": ... }`
and writes the private key to `MyPlugIn.key`. Keep that file secret, and keep a
backup. For CI, store its content as a secret: the script reads
`SKPLUGIN_SIGNING_KEY` when `-KeyFile` is not given.

Signatures are ECDSA P-256 over a SHA-256 hash. The key is base64 of the
public key's X and Y (64 bytes).

### Packages (`.skplugin`)

```powershell
powershell -ExecutionPolicy Bypass -File sdk\tools\skplugin.ps1 Pack -Folder build\x64 -Out MyPlugIn.skplugin -KeyFile MyPlugIn.key
```

Pack (it needs 7-Zip) makes a 7z of the folder's `plugin.json`, DLLs and PDBs
(`-Include` changes the list). It adds `files.sha256`, which lists every file,
and `files.sig`, which signs that list. It warns when `plugin.json`'s
`signing_key` is not the key used. Without a key it makes an unsigned package.

The same file serves as a drop-in package and as an update archive.

### Drop-in install

Special K looks for `.skplugin` files at start-up, before any plug-in loads:

- **In the game's folder or its Special K profile folder:** installs into
  `<profile>\PlugIns\<name>\` for this game. Each file is handled once:
  `<profile>\skplugin.ini` remembers it by hash.
- **In `<Special K>\PlugIns\Inbox`:** where SKIF puts a `.skplugin` opened from
  Explorer (this needs a SKIF build that handles `.skplugin` files). A
  `"global"` plug-in installs into `PlugIns\ThirdParty`. A `"game"` plug-in waits
  until a game its `games` list matches starts, then installs for that game. The
  file is deleted once handled.

Each install asks first. The dialog shows the publisher, the games, the target
folder, the download address for a pointer, and the signing key (or a warning
that there is none). A package whose `plugin.json` has a signing key must be
signed with it.

A `.skplugin` can also be a **pointer**: a `plugin.json` with an
`update.manifest`, and no files. After the dialog, Special K downloads the
newest build from that `version.ini`.

### Updates: version.ini

`plugin.json`'s `update.manifest` points at a `version.ini`:

```ini
[Version.Latest]
InstallPackage=MyPlugIn_1_2_0,120
Title=My Plug-In 1.2.0
ReleaseNotes=Fixes the menu after the 2026 game patch
ApiMajor=1
MinApiMinor=0
SdkVersion=26.12.18
GameFingerprints=6789abcd-01234000-0123456789abcdef0123456789abcdef-1
LiveReload=true

[Archive.MyPlugIn_1_2_0]
URL=https://example.com/MyPlugIn_1_2_0.skplugin
SHA256=<from skplugin.ps1 Sign>
Signature=<from skplugin.ps1 Sign>
```

`skplugin.ps1 Sign -File MyPlugIn_1_2_0.skplugin -KeyFile MyPlugIn.key` prints
the `SHA256=` and `Signature=` lines.

| Key | Meaning |
|---|---|
| `[Version.<branch>]` | A build. A branch can list several: `[Version.Latest]`, `[Version.Latest.2]`... The branch is `Latest` unless the plug-in's `installed.ini` names another (`[Version.Local] Branch`). |
| `InstallPackage` | `<archive section name>,<build number>` |
| `Title`, `ReleaseNotes` | Shown to users |
| `ApiMajor`, `MinApiMinor` | The plug-in API the build needs |
| `SdkVersion` | The oldest Special K version the build works with (Special K's version number, compared part by part) |
| `GameFingerprints` | Game executables the build is known to work with (see Recovery) |
| `LiveReload` | `false` makes this build install at the next start even when the plug-in allows live reload |
| `[Archive.<name>]` | `URL`, `SHA256` (hex) and `Signature` (base64, over the archive's SHA-256) |

Which build: of the builds in the branch for this plug-in API and no newer than
this Special K, the one with the newest `SdkVersion`. On a tie, the first in the
file wins, so list the newest first. It is an update when its build number is
higher than the installed one.

How it runs:

- **Background check.** After the first frame, every plug-in with an update
  address (development folders excepted) is checked every 6 hours by default.
  Requests use `If-None-Match` / `If-Modified-Since`. The control panel shows
  each plug-in's build, last check and state, with **Check for updates** (on /
  off) and **Check now**.
- **Install.** A download must match `SHA256`, and its signature must match the
  key Special K trusts for the plug-in. It is staged and installs before the
  plug-in loads at the next start. A signed update for a plug-in that allows
  live reload, whose build does not say `LiveReload=false`, installs while the
  game runs and reloads the plug-in.
- **Trust.** The key is first taken from `plugin.json` at install. An update
  whose `plugin.json` has a new key installs (it was signed with the old one), and
  later updates must use the new key; the user is told once. Unsigned plug-ins
  ask before each update.
- An update must keep the plug-in's name. Its files are copied over the
  plug-in's folder; files it no longer has are not removed.

### Recovery

Special K remembers, per game, the game executable each plug-in last worked with:
its time stamp, image size and CodeView GUID. It also notices when a plug-in did
not get past its first frame. At the next start, such a plug-in is checked
against its `version.ini` within 2.5 seconds, before it loads.

- When the plug-in did not crash, the build for this Special K lists the new
  executable in `GameFingerprints`, and there is no newer build, the plug-in
  loads as usual.
- Otherwise one dialog lists the affected plug-ins and offers **Update and
  start** (when an update exists), **Start without the affected plug-ins** (they
  show as Held back) or **Start anyway**.

The fingerprint a plug-in last worked with is in its `games.ini` (below), as
`Fingerprint=` under the game's `[Game.<crc>]` section. Copy it from there into
`GameFingerprints`.

### Where the updater keeps its state

`<Special K>\Version\PlugIns\<name>.<crc of the plug-in's folder>\`:

| File | What |
|---|---|
| `installed.ini` | `[Version.Local] InstalledBuild, Branch`; `[Update.User] Frequency` (`6h`, `1d`, `30m` or `never`), `LastCheck`; `[Trust] SigningKey`; `[Repository]` cache headers; `[Staged]` |
| `repository.ini` | The last `version.ini` downloaded |
| `games.ini` | Per game: the executable fingerprint it last worked with, and the crash marker |
| `staging\` | Downloaded updates waiting to install |


## Maintaining the SDK

- **ImGui:** whenever Special K's ImGui headers change, run
  `tools\imgui_gen.ps1` from the Special K checkout in an x64 Visual Studio
  developer prompt, and commit what it writes. That is
  `src/plugins/plugin_imgui_table.inl`, `imgui_shim/sk_imgui_shim_gen.cpp`,
  `include/SpecialK/imgui_layout.inl` and `include/imgui/*.h`. When a struct
  layout changes, plug-ins built against the old headers lose their UI (the
  shim's init fails) until they are rebuilt.
- **API versions:** append to `SK_PlugInAPI` and the enums, and raise
  `SK_PLUGIN_API_MINOR` once the previous minor version has shipped. Changing or
  removing anything means a new `SK_PLUGIN_API_MAJOR`.
