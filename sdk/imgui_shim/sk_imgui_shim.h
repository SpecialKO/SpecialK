//
// Special K plug-in SDK: ImGui through Special K
// -----------------------------------------------
//
//  Link sk_imgui_shim (sk_imgui_shim.cpp + sk_imgui_shim_gen.cpp) into the
//    plug-in and include <imgui/imgui.h> from sdk/include.  Every out-of-line
//    ImGui function then calls Special K's own ImGui, so plug-in windows draw
//    in Special K's ImGui frame with its fonts, style and input.
//
//  1. In SKPlugIn_InitEx, call SK_ImGuiShim_Init (api).  It fails when the
//       struct layouts differ from Special K's; leave ImGui alone then.
//  2. At the start of every callback that uses ImGui, call SK_ImGuiShim_Sync ()
//       (cheap: it picks up Special K's current ImGui context).
//

#pragma once

#include <SpecialK/plugin_api.h>

#ifdef __cplusplus
extern "C" {
#endif

// Resolves every ImGui function; false when the struct layouts differ from
//   Special K's.  Functions Special K lacks are counted in *missing (may be
//   NULL) and log a message if called.
bool SK_ImGuiShim_Init (const SK_PlugInAPI* api, uint32_t* missing);

// Points the plug-in's GImGui at Special K's current context
void SK_ImGuiShim_Sync (void);

#ifdef __cplusplus
}
#endif
