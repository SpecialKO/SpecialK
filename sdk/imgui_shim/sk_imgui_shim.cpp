// Special K plug-in SDK: ImGui through Special K (see sk_imgui_shim.h)

#include "sk_imgui_shim.h"
#include "sk_imgui_shim_internal.h"

#include <SpecialK/imgui_layout.inl>

// The plug-in's own ImGui context pointer, the one its inline ImGui code reads
ImGuiContext* GImGui = nullptr;

namespace
{
  const SK_PlugInAPI* shim_api = nullptr;

  ImGuiContext* (SK_PLUGIN_CALL *shim_get_context)(void) = nullptr;

  // Stands in for a function Special K does not have.  Every shim call uses
  //   SK_PLUGIN_CALL (__cdecl), where the caller cleans the stack, so this is
  //   safe to call with any arguments; it returns zero.
  uint64_t SK_PLUGIN_CALL shim_missing (void)
  {
    static bool once = false;

    if (! once)
    {
      once = true;
      OutputDebugStringW (L"[SK ImGui shim] A plug-in called an ImGui function Special K does not have\n");
    }

    return 0;
  }
}

extern "C"
bool SK_ImGuiShim_Init (const SK_PlugInAPI* api, uint32_t* missing)
{
  if (missing != nullptr)
     *missing = 0;

  if (api == nullptr || ! SK_PLUGIN_API_HAS (api, imgui_struct_ok))
    return false;

  if (! api->imgui_struct_ok (SK_IMGUI_STRUCTS_PUBLIC,   SK_ImGui_LayoutHash (SK_IMGUI_STRUCTS_PUBLIC)) ||
      ! api->imgui_struct_ok (SK_IMGUI_STRUCTS_INTERNAL, SK_ImGui_LayoutHash (SK_IMGUI_STRUCTS_INTERNAL)))
    return false;

  shim_api = api;

  for (size_t i = 0; i < sk_imgui_shim_count; ++i)
  {
    void* fn =
      api->imgui_resolve (sk_imgui_shim_entries [i].key,
                          sk_imgui_shim_entries [i].hash);

    if (fn == nullptr)
    {
      fn = reinterpret_cast <void *> (&shim_missing);

      if (missing != nullptr)
        ++*missing;
    }

    sk_imgui_shim_fns [i] = fn;
  }

  // GImGui follows Special K's current context
  for (size_t i = 0; i < sk_imgui_shim_count; ++i)
  {
    if (strcmp (sk_imgui_shim_entries [i].key, "ImGui::GetCurrentContext()") == 0)
    {
      shim_get_context =
        reinterpret_cast <ImGuiContext* (SK_PLUGIN_CALL *)(void)> (sk_imgui_shim_fns [i]);
      break;
    }
  }

  SK_ImGuiShim_Sync ();

  return true;
}

extern "C"
void SK_ImGuiShim_Sync (void)
{
  if (shim_get_context != nullptr)
    GImGui = shim_get_context ();
}
