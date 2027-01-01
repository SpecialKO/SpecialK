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

#include <SpecialK/control_panel/d3d9.h>
#include <SpecialK/control_panel/osd.h>

#include <SpecialK/render/d3d9/d3d9_swapchain.h>
#include <SpecialK/render/d3d9/d3d9_texmgr.h>

extern bool __remap_textures; // RENAME

using namespace SK::ControlPanel;

bool SK::ControlPanel::D3D9::show_shader_mod_dlg = false;
extern bool              SK_D3D9_TextureModDlg (void);

bool
SK::ControlPanel::D3D9::Draw (void)
{
  if (show_shader_mod_dlg)
    show_shader_mod_dlg = SK_D3D9_TextureModDlg ();


  if ( ( static_cast <int> (SK::ControlPanel::render_api) & static_cast <int> (SK_RenderAPI::D3D9) ) ==
                                                            static_cast <int> (SK_RenderAPI::D3D9)   &&
       ImGui::CollapsingHeader ("Direct3D 9 Settings", ImGuiTreeNodeFlags_DefaultOpen) )
  {
    ImGui::TreePush ("");

    if (ImGui::Button ("  D3D9 Render Mod Tools  "))
      show_shader_mod_dlg ^= 1;

    ImGui::SameLine ();

    ImGui::Checkbox ("Enable Texture Modding", &config.textures.d3d9_mod);

    if (ImGui::IsItemHovered ())
    {
      ImGui::SetTooltip ("Requires a game restart.");
    }

    ImGui::SameLine ();

    ImGui::Checkbox ("Clamp LOD Bias", &config.textures.clamp_lod_bias);

    if (ImGui::IsItemHovered ())
    {
      ImGui::SetTooltip ("Prevents artificial texture sharpening / shimmer");
    }

    // This only works when we have wrapped SwapChains
    if ( ReadAcquire (&SK_D3D9_LiveWrappedSwapChains)   != 0 ||
         ReadAcquire (&SK_D3D9_LiveWrappedSwapChainsEx) != 0 )
    {
      ImGui::SameLine              ();
      OSD::DrawVideoCaptureOptions ();
    }

    if (config.textures.d3d9_mod)
    {
    ImGui::TreePush ("");
    if (ImGui::CollapsingHeader ("Texture Memory Stats", ImGuiTreeNodeFlags_DefaultOpen))
    {
      SK::D3D9::TextureManager& tex_mgr =
        SK_D3D9_GetTextureManager ();

      ImGui::PushStyleVar (ImGuiStyleVar_ChildRounding, 15.0f);
      ImGui::TreePush     ("");

      ImGui::BeginChild  ("Texture Details", ImVec2 ( font.size           * 30.0f,
                                                      font.size_multiline * 6.0f ),
                                               true, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NavFlattened );

      ImGui::Columns   ( 3 );
        ImGui::PushStyleColor (ImGuiCol_Text, ImVec4 (1.0f, 1.0f, 1.0f, 1.0f));
        ImGui::Text    ( "          Size" );                                                                 ImGui::NextColumn ();
        ImGui::Text    ( "      Activity" );                                                                 ImGui::NextColumn ();
        ImGui::Text    ( "       Savings" );
        ImGui::PopStyleColor  ();
      ImGui::Columns   ( 1 );

      ImGui::PushStyleColor
                       ( ImGuiCol_Text, ImVec4 (0.75f, 0.75f, 0.75f, 1.0f) );

      ImGui::Separator (   );

    //ImGui::PushFont  (ImGui::GetIO ().Fonts->Fonts [1]);
      ImGui::Columns   ( 3 );
        ImGui::Text    ( "%6zi MiB Total",
                                                       tex_mgr.cacheSizeTotal () >> 20ULL ); ImGui::NextColumn ();

        static DWORD  dwLastVRAMUpdate   = 0UL;
        static size_t d3d9_tex_mem_avail = 0UL;

        if (dwLastVRAMUpdate < current_time - 1500)
        {
          SK_ComQIPtr <IDirect3DDevice9> pDev (SK_GetCurrentRenderBackend ().device);

          if (pDev != nullptr)
          {
             d3d9_tex_mem_avail =
              static_cast <size_t> (
                pDev->GetAvailableTextureMem () / 1048576ui32
              );
            dwLastVRAMUpdate = current_time;
          }
        }

        ImGui::TextColored
                       (ImVec4 (0.3f, 1.0f, 0.3f, 1.0f),
                         "%5li     Hits",              tex_mgr.getHitCount    ()          ); ImGui::NextColumn ();
        ImGui::Text       ( "Budget: %7zi MiB  ",     d3d9_tex_mem_avail );
      ImGui::Columns   ( 1 );

      ImGui::Separator (   );

      ImVec4  active   ( 1.0f,  1.0f,  1.0f, 1.0f);
      ImVec4  inactive (0.75f, 0.75f, 0.75f, 1.0f);
      ImVec4& color   = __remap_textures ? inactive : active;

      ImGui::PushStyleColor (ImGuiCol_Text, color);

      bool selected = (! __remap_textures);

      ImGui::Columns   ( 3 );
        ImGui::Selectable  ( SK_FormatString ( "%6zi MiB Base###D3D9_BaseTextures",
                                                 tex_mgr.cacheSizeBasic () >> 20ULL ).c_str (),
                               &selected ); ImGui::NextColumn ();

        ImGui::PopStyleColor ();

        if (SK_ImGui_IsItemClicked ())
          __remap_textures = false;
        if ((! selected) && (ImGui::IsItemHovered () || ImGui::IsItemFocused ()))
          ImGui::SetTooltip ("Click here to use the game's original textures.");

        ImGui::TextColored
                       (ImVec4 (1.0f, 0.3f, 0.3f, 1.0f),
                         "%5li   Misses",              tex_mgr.getMissCount   ()          );  ImGui::NextColumn ();
        ImGui::Text    ( "Time:    %#7.03lf  s  ",     tex_mgr.getTimeSaved   () / 1000.0f);
      ImGui::Columns   ( 1 );

      ImGui::Separator (   );

      color    = __remap_textures ? active : inactive;
      selected = __remap_textures;

      ImGui::PushStyleColor (ImGuiCol_Text, color);

      ImGui::Columns   ( 3 );
        ImGui::Selectable  ( SK_FormatString ( "%6zi MiB Injected###D3D9_InjectedTextures",
                                                           tex_mgr.cacheSizeInjected () >> 20ULL ).c_str (),
                                         &selected ); ImGui::NextColumn ();

        ImGui::PopStyleColor ();

        if (SK_ImGui_IsItemClicked ())
          __remap_textures = true;
        if ((! selected) && (ImGui::IsItemHovered () || ImGui::IsItemFocused ()))
          ImGui::SetTooltip ("Click here to use custom textures.");

        ImGui::TextColored (ImColor::HSV (std::min ( 0.4f * (float)tex_mgr.getHitCount  () /
                                                            (float)tex_mgr.getMissCount (), 0.4f ), 0.98f, 1.0f),
                         "%.2f  Hit/Miss",                 (double)tex_mgr.getHitCount  () /
                                                           (double)tex_mgr.getMissCount ()          ); ImGui::NextColumn ();

#ifdef _M_AMD64
                               ImGui::Text ("Driver: %7lli MiB  ", tex_mgr.getByteSaved () >> 20ULL);
#else /* _M_IX86 */
                               ImGui::Text ("Driver: %7i MiB  ",   tex_mgr.getByteSaved () >> 20ULL);

#endif

      ImGui::PopStyleColor
                       (   );
      ImGui::Columns   ( 1 );
      ImGui::SliderInt ("Cache Size (in MiB)###D3D9_TexCache_Size_MiB", &config.textures.cache.max_size, 256, 4096);
    //ImGui::PopFont   (   );
      ImGui::EndChild  (   );

#if 0
      if (ImGui::CollapsingHeader ("Thread Stats"))
      {
        std::vector <SK::D3D9::TexThreadStats> stats =
          SK::D3D9::tex_mgr.getThreadStats ();

        int thread_id = 0;

        for (auto it : stats)
        {
          ImGui::Text ("Thread #%lu  -  %6lu jobs retired, %5lu MiB loaded  -  %.6f User / %.6f Kernel / %3.1f Idle",
                       thread_id++,
                       it.jobs_retired, it.bytes_loaded >> 20UL,
                       (double)ULARGE_INTEGER
          {
            it.runtime.user.dwLowDateTime, it.runtime.user.dwHighDateTime
          }.QuadPart / 10000000.0,
                       (double)ULARGE_INTEGER
          {
            it.runtime.kernel.dwLowDateTime, it.runtime.kernel.dwHighDateTime
          }.QuadPart / 10000000.0,
              (double)ULARGE_INTEGER
            {
              it.runtime.idle.dwLowDateTime, it.runtime.idle.dwHighDateTime
            }.QuadPart / 10000000.0);
        }
      }
#endif

      ImGui::TreePop     ();
      ImGui::PopStyleVar ();
    }
    ImGui::TreePop ();
    }

    ImGui::Separator            ();
    SK_ImGui_DrawVRAMGauge      ();
    ImGui::OpenPopupOnItemClick ("DXGI_VRAM_BUDGET", 1);

    if (
      ImGui::BeginItemTooltip())
    {
      ImGui::TextUnformatted ("Right-click to Configure VRAM Quotas or Reset Warnings");
      ImGui::Separator       ();
      ImGui::TreePush        ("");
      ImGui::TextUnformatted ("The statistics shown are graphics memory actively used by the GAME (Resident VRAM) vs. VRAM the driver can dedicate to the GAME (VRAM Budget).\r\n\r\n");
      ImGui::BulletText      ("This differs significantly from all current monitoring tools...\r\n\r\n");
      ImGui::TreePush        ("");
      ImGui::TextUnformatted ("MSI Afterburner, for example, can measure system-wide graphics memory allocation or per-process allocation depending on how it is configured,");
      ImGui::TextUnformatted ("but is incapable of measuring Resident VRAM, nor does it know anything about per-process limits on VRAM (Budgets).\r\n\r\n");
      ImGui::TreePop         ();
      ImGui::TextUnformatted ("Correctly measuring a game's VRAM requirements involves knowledge of VRAM Residency and per-process VRAM Budgets!\r\n");
      ImGui::TextUnformatted ("Budgets change dynamically in WDDM 2.0+ when there is demand by other applications for VRAM that reduces the amount available to the game.\r\n\r\n");
      ImGui::BulletText      ("Special K's VRAM gauge adjusts to changing VRAM Budgets in real-time to correctly assess VRAM availability.");
      ImGui::TreePop         ();
      ImGui::Separator       ();
      ImGui::TextUnformatted ("VRAM statistics for game sessions are summarized at exit in logs/dxgi_budget.log");
      ImGui::EndTooltip      ();
    }

    if (ImGui::BeginPopup ("DXGI_VRAM_BUDGET"))
    {
      bool warn =
        config.render.dxgi.warn_if_vram_exceeds > 0.0f;

      if (ImGui::Checkbox ( warn ? "Warn if Used VRAM Exceeds"
                                 : "Warn if Useable VRAM is Low", &warn ))
      {
        if (warn) config.render.dxgi.warn_if_vram_exceeds = 95.0f;
        else      config.render.dxgi.warn_if_vram_exceeds =  0.0f;
      }

      if (config.render.dxgi.warn_if_vram_exceeds > 0.0f)
      {
        static float limit =
          config.render.dxgi.warn_if_vram_exceeds;

        ImGui::SameLine ();

        /// XXX: FIXME
        SK_ImGui::SliderFloatDeferred (
          "###VRAM_QUOTA", &config.render.dxgi.warn_if_vram_exceeds,
                           &limit, 15.0f, 105.0f, "%2.2f%% of Available" );

        if (config.render.dxgi.warned_low_vram)
        {
          if (ImGui::SameLine ();
              ImGui::Button   ("Reset Warning"))
            config.render.dxgi.warned_low_vram = false;
        }
      }
      ImGui::EndPopup    ( );
    }

    ImGui::TreePop ();

    return true;
  }

  return false;
}


void
SK_ImGui_SummarizeD3D9Swapchain (IDirect3DSwapChain9 *pSwap9)
{
  if (pSwap9 != nullptr)
  {
    D3DPRESENT_PARAMETERS pparams = { };

    if (SUCCEEDED (pSwap9->GetPresentParameters (&pparams)))
    {
      ImGui::BeginTooltip    ();
      ImGui::PushStyleColor  (ImGuiCol_Text, ImVec4 (0.95f, 0.95f, 0.45f, 1.0f));
      ImGui::TextUnformatted ("Framebuffer and Presentation Setup");
      ImGui::PopStyleColor   ();
      ImGui::Separator       ();

      ImGui::BeginGroup      ();
      ImGui::PushStyleColor  (ImGuiCol_Text, ImVec4 (0.685f, 0.685f, 0.685f, 1.0f));
      ImGui::TextUnformatted ("Color:");
      ImGui::TextUnformatted ("Depth/Stencil:");
      ImGui::TextUnformatted ("Resolution:");
      ImGui::TextUnformatted ("Back Buffers:");
      if (! pparams.Windowed)
        ImGui::TextUnformatted
                             ("Refresh Rate:");
      ImGui::TextUnformatted ("Swap Interval:");
      ImGui::TextUnformatted ("Swap Effect:");
      ImGui::TextUnformatted ("MSAA Samples:");
      if (pparams.Flags != 0)
        ImGui::TextUnformatted
                             ("Flags:");
      ImGui::PopStyleColor   ();
      ImGui::EndGroup        ();

      ImGui::SameLine        ();

      ImGui::BeginGroup      ();
      ImGui::PushStyleColor  (ImGuiCol_Text, ImVec4 (1.0f, 1.0f, 1.0f, 1.0f));
      ImGui::Text            ("%hs",                SK_D3D9_FormatToStr (pparams.BackBufferFormat).c_str       ());
      ImGui::Text            ("%hs",                SK_D3D9_FormatToStr (pparams.AutoDepthStencilFormat).c_str ());
      ImGui::Text            ("%ux%u",                                   pparams.BackBufferWidth, pparams.BackBufferHeight);
      ImGui::Text            ("%u",                                      pparams.BackBufferCount);
      if (! pparams.Windowed)
        ImGui::Text          ("%u Hz",                                   pparams.FullScreen_RefreshRateInHz);
      if (pparams.PresentationInterval == D3DPRESENT_INTERVAL_IMMEDIATE ||
          pparams.PresentationInterval == D3DPRESENT_FORCEIMMEDIATE)
        ImGui::Text          ("%u: VSYNC OFF",                           SK_D3D9_GetNominalPresentInterval (pparams.PresentationInterval));
      else if (pparams.PresentationInterval == D3DPRESENT_INTERVAL_DEFAULT)
        ImGui::Text          ("%u: Default V-SYNC",                      SK_D3D9_GetNominalPresentInterval (pparams.PresentationInterval));
      else if (pparams.PresentationInterval == D3DPRESENT_INTERVAL_ONE)
        ImGui::Text          ("%u: Normal V-SYNC",                       SK_D3D9_GetNominalPresentInterval (pparams.PresentationInterval));
      else if (pparams.PresentationInterval == D3DPRESENT_INTERVAL_TWO)
        ImGui::Text          ("%u: 1/2 Refresh V-SYNC",                  SK_D3D9_GetNominalPresentInterval (pparams.PresentationInterval));
      else if (pparams.PresentationInterval == D3DPRESENT_INTERVAL_THREE)
        ImGui::Text          ("%u: 1/3 Refresh V-SYNC",                  SK_D3D9_GetNominalPresentInterval (pparams.PresentationInterval));
      else if (pparams.PresentationInterval == D3DPRESENT_INTERVAL_FOUR)
        ImGui::Text          ("%u: 1/4 Refresh V-SYNC",                  SK_D3D9_GetNominalPresentInterval (pparams.PresentationInterval));
      else
        ImGui::Text          ("%u: UNKNOWN or Invalid",                  pparams.PresentationInterval);
      ImGui::Text            ("%hs",            SK_D3D9_SwapEffectToStr (pparams.SwapEffect).c_str ());
      ImGui::Text            ("%u",                                      pparams.MultiSampleType);
      if (pparams.Flags != 0)
        ImGui::Text
                             ("%hs", SK_D3D9_PresentParameterFlagsToStr (pparams.Flags).c_str ());
      ImGui::PopStyleColor   ();
      ImGui::EndGroup        ();
      ImGui::EndTooltip      ();
    }
  }
}