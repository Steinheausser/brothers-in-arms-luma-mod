// Brothers in Arms: Road to Hill 30 — Luma HDR + SMAA Ultra + RCAS + HDR Bloom + DLSS/FSR/XeSS mod
// (Unreal Engine 2, 32-bit, Direct3D 9 -> Direct3D 11 via dgVoodoo2 2.87.x).
//
// Architecture notes (v2.1):
//  - Keeps internal D3D9 render targets as R8G8B8A8_UNORM (texture_format_upgrades_type = None) so BiA's 120+ ps_1_1
//    shaders, MAD oFog distance fog, smoke, and alpha blends retain authentic D3D9 [0, 1] clamping with zero black-fog
//    artifacts.
//  - Resolves dgVoodoo2's typeless R8G8B8A8_TYPELESS scene targets to explicit R8G8B8A8_UNORM SRVs with zero-copy
//    direct linearization (eliminates per-frame 1440p CopyResource snapshot whenever D3D11_BIND_SHADER_RESOURCE is set).
//  - Upgrades the DXGI swapchain to 16-bit scRGB HDR (R16G16B16A16_FLOAT) and performs highlight expansion
//    (PumboAutoHDR) + Exposure/Contrast/Saturation + soft peak rolloff directly in Luma_DisplayComposition.hlsl on
//    the FP16 swapchain (preserving dark night scenes with zero black crush).
//  - High-performance draw-hook path: tracks RTVs/DSV via ReShade bind events (zero per-draw OMGetRenderTargets),
//    skips redundant PSGetShaderResources on active scene_rtv and depth-tested shadow/cubemap passes, keeps MV/jitter
//    bindings hot across consecutive 3D draws (flushing once before non-MV draws or finalization), caches CB
//    registrations, and caches rejected non-scene RTVs.

#define DISABLE_AUTO_DEBUGGER 1
#define DISABLE_FOCUS_LOSS_SUPPRESSION 1
#define AVOID_INPUT_LOSS 1

#define GAME_BROTHERS_IN_ARMS 1

#define ENABLE_NGX 0
#define ENABLE_FIDELITY_SK 0
#define GEOMETRY_SHADER_SUPPORT 0
#define ENABLE_SMAA 1
#define ENABLE_RCAS 1
#define ENABLE_BLOOM 1
#define ENABLE_POST_DRAW_DISPATCH_CALLBACK 1

#include "..\..\Core\core.hpp"
#include "motion_vector_patch.h"
#include "patched_draws.h"
#include "raw_input_mouse.h"

#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <format>
#include <shared_mutex>
#include <unordered_map>
#include <vector>

namespace
{
   constexpr uint32_t kMvObjectSlot = MotionVectorPatch::DgVoodoo::OBJECT_SLOT;
   constexpr uint32_t kMvJitterSlot = MotionVectorPatch::DgVoodoo::JITTER_SLOT;
   constexpr uint32_t kMvTargetSlot = MotionVectorPatch::DgVoodoo::TARGET_SLOT;
   constexpr uint32_t kMvReactiveSlot = kMvTargetSlot + 1;
   constexpr auto& kMvPreviousSlots = MotionVectorPatch::DgVoodoo::PREVIOUS_SLOTS;
   constexpr MotionVectorPatch::Layout kMvLayout = MotionVectorPatch::DgVoodoo::MakeLayout(MotionVectorPatch::Layout::NO_ROW);

   constexpr uint32_t kDepthEdgesCSName = CompileTimeStringHash("BiA Depth Edges CS");
   constexpr uint32_t kSMAALinearizeCSName = CompileTimeStringHash("BiA SMAA Linearize CS");
   constexpr uint32_t kMotionVectorFillCSName = CompileTimeStringHash("BiA Motion Vector Fill CS");
   constexpr uint32_t kHDRGradePSName = CompileTimeStringHash("BiA HDR Grade PS");

   constexpr float kBloomSigmas[] = { 1.5f, 2.0f, 2.0f, 2.0f, 1.0f, 0.5f };
   constexpr int kBloomNMips = int(std::size(kBloomSigmas));
   constexpr float kReactiveScale = 1.0f;
   constexpr float kReactiveThreshold = 0.5f;
   constexpr uint32_t kMinSceneDrawsToFinalize = 16;

   // User settings (persisted in ReShade.ini under [Luma]).
   bool g_smaa_enable = true;
   bool g_smaa_predication = true;
   float g_smaa_pred_tolerance = 0.03f;
   float g_rcas_sharpness = 0.25f;
   bool g_luma_bloom_enable = true;
   bool g_hdr_grade_enable = true;
   bool g_raw_mouse_enable = true;
   float g_raw_mouse_sens = 1.0f;

   std::shared_mutex g_depth_upgrade_mutex;
   std::unordered_map<uint64_t, reshade::api::format> g_upgraded_depth_formats;

   inline uint64_t HashCombine64(uint64_t seed, uint64_t value)
   {
      seed ^= value + 0x9E3779B97F4A7C15ull + (seed << 6) + (seed >> 2);
      return seed;
   }

   PatchedDraws::ObjectTransform ExtractConstantsSignature(const std::vector<uint8_t>& constants)
   {
      PatchedDraws::ObjectTransform sig = {};
      constexpr size_t kBaseOffset = MotionVectorPatch::DgVoodoo::OBJECT_ROW_OFFSET * 16;
      if (constants.size() >= kBaseOffset + 4 * 16)
      {
         for (size_t r = 0; r < 4; r++)
            std::memcpy(sig.data() + r * 3, constants.data() + kBaseOffset + r * 16, 3 * sizeof(float));
         float mag = 0.f;
         for (float v : sig)
            mag += fabsf(v);
         if (mag < 1e-6f && constants.size() >= kBaseOffset + 8 * 16)
         {
            for (size_t r = 0; r < 4; r++)
               std::memcpy(sig.data() + r * 3, constants.data() + kBaseOffset + (r + 4) * 16, 3 * sizeof(float));
         }
      }
      return sig;
   }

   DXGI_FORMAT GetColorSRVFormat(DXGI_FORMAT tex_format)
   {
      switch (tex_format)
      {
      case DXGI_FORMAT_R8G8B8A8_TYPELESS:
         return DXGI_FORMAT_R8G8B8A8_UNORM;
      case DXGI_FORMAT_B8G8R8A8_TYPELESS:
         return DXGI_FORMAT_B8G8R8A8_UNORM;
      case DXGI_FORMAT_B8G8R8X8_TYPELESS:
         return DXGI_FORMAT_B8G8R8X8_UNORM;
      case DXGI_FORMAT_R16G16B16A16_TYPELESS:
         return DXGI_FORMAT_R16G16B16A16_FLOAT;
      case DXGI_FORMAT_R10G10B10A2_TYPELESS:
         return DXGI_FORMAT_R10G10B10A2_UNORM;
      default:
         return tex_format;
      }
   }

   DXGI_FORMAT GetDepthSRVFormat(DXGI_FORMAT tex_format)
   {
      switch (tex_format)
      {
      case DXGI_FORMAT_R24G8_TYPELESS:
      case DXGI_FORMAT_D24_UNORM_S8_UINT:
         return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
      case DXGI_FORMAT_R32_TYPELESS:
      case DXGI_FORMAT_D32_FLOAT:
         return DXGI_FORMAT_R32_FLOAT;
      case DXGI_FORMAT_R32G8X24_TYPELESS:
      case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
         return DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
      case DXGI_FORMAT_R16_TYPELESS:
      case DXGI_FORMAT_D16_UNORM:
         return DXGI_FORMAT_R16_UNORM;
      default:
         return DXGI_FORMAT_UNKNOWN;
      }
   }

   template <typename ShaderType>
   ShaderType* FindNativeShader(const std::unordered_map<uint32_t, com_ptr<ShaderType>>& map, uint32_t hash)
   {
      const auto it = map.find(hash);
      return (it != map.end()) ? it->second.get() : nullptr;
   }
} // namespace

struct BrothersInArmsDeviceData final : public GameDeviceData
{
   // ---- Tracked game render target bindings (eliminates per-draw OMGetRenderTargets) ----
   ID3D11RenderTargetView* tracked_rtvs[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
   ID3D11DepthStencilView* tracked_dsv = nullptr;
   bool rtvs_tracked = false;

   // ---- Lazy MV/Jitter extra binding state ----
   uint8_t mv_extra_rtv_state = 0; // 0 = none, 1 = mv_rtv in slot 4, 2 = reactive_rtv in slot 5
   ID3D11RenderTargetView* mv_bound_rtv0 = nullptr;
   ID3D11DepthStencilView* mv_bound_dsv = nullptr;
   bool mv_jitter_bound = false;

   // ---- Cached CB registration (avoids per-draw GetDesc) ----
   ID3D11Buffer* mv_last_cb = nullptr;
   PatchedDraws::ObjectConstants::Entry* mv_last_cb_entry = nullptr;

   // ---- Scene tracking ----
   bool scene_open = false;
   bool scene_finalized = false;
   uint32_t scene_draw_count = 0;
   uint32_t mv_draw_count = 0;
   uint32_t jitter_draw_count = 0;
   uint32_t diag_frames = 0;

   com_ptr<ID3D11Resource> scene_color;
   com_ptr<ID3D11RenderTargetView> scene_rtv;
   com_ptr<ID3D11ShaderResourceView> scene_color_srv;
   com_ptr<ID3D11Resource> scene_depth;
   com_ptr<ID3D11ShaderResourceView> scene_depth_srv;

   // ---- Scratch resources (rebuilt on resolution change) ----
   uint32_t scratch_w = 0;
   uint32_t scratch_h = 0;
   DXGI_FORMAT scratch_fmt = DXGI_FORMAT_UNKNOWN;
   com_ptr<ID3D11Texture2D> tex_snapshot;
   com_ptr<ID3D11ShaderResourceView> srv_snapshot;
   com_ptr<ID3D11Texture2D> tex_linear;
   com_ptr<ID3D11UnorderedAccessView> uav_linear;
   com_ptr<ID3D11ShaderResourceView> srv_linear;
   com_ptr<ID3D11Texture2D> tex_smaa_out;
   com_ptr<ID3D11RenderTargetView> rtv_smaa_out;
   com_ptr<ID3D11ShaderResourceView> srv_smaa_out;
   com_ptr<ID3D11Texture2D> tex_pred;
   com_ptr<ID3D11UnorderedAccessView> uav_pred;
   com_ptr<ID3D11ShaderResourceView> srv_pred;
   com_ptr<ID3D11Buffer> cb_smaa_metrics;
   float smaa_metrics_pred_scale = -1.f;
   com_ptr<ID3D11Buffer> cb_pred;
   float pred_tolerance_uploaded = -1.f;
   com_ptr<ID3D11Buffer> cb_grade_mode;
   com_ptr<ID3D11ShaderResourceView> srv_luma_bloom;

   // ---- Super Resolution (DLSS / FSR 4 / FSR 3 / XeSS via 64-bit SR Bridge) ----
   std::atomic<bool> sr_active = false;
   std::atomic<bool> release_sr_resources = false;
   com_ptr<ID3D11ShaderResourceView> sr_output_srv;

   std::shared_mutex mv_mutex;
   template <typename T>
   struct PatchedShader
   {
      com_ptr<T> shader;
      UINT read_size = 0;
   };
   std::unordered_map<uint32_t, PatchedShader<ID3D11VertexShader>> mv_vertex_shaders;
   std::unordered_map<uint32_t, PatchedShader<ID3D11PixelShader>> mv_pixel_shaders;
   std::unordered_map<uint32_t, PatchedShader<ID3D11PixelShader>> mv_reactive_pixel_shaders[2];

   com_ptr<ID3D11Texture2D> mv_texture;
   com_ptr<ID3D11RenderTargetView> mv_rtv;
   com_ptr<ID3D11UnorderedAccessView> mv_uav;
   com_ptr<ID3D11Texture2D> mv_device_depth;
   com_ptr<ID3D11UnorderedAccessView> mv_device_depth_uav;
   com_ptr<ID3D11Texture2D> mv_reactive;
   com_ptr<ID3D11UnorderedAccessView> mv_reactive_uav;
   com_ptr<ID3D11Texture2D> mv_transparency;
   com_ptr<ID3D11UnorderedAccessView> mv_transparency_uav;
   com_ptr<ID3D11Texture2D> mv_reactive_target;
   com_ptr<ID3D11RenderTargetView> mv_reactive_target_rtv;
   com_ptr<ID3D11ShaderResourceView> mv_reactive_target_srv;
   com_ptr<ID3D11Buffer> mv_fill_cb;

   std::array<float, 2> mv_jitter = {};
   std::array<float, 2> mv_jitter_ndc = {};
   com_ptr<ID3D11Buffer> mv_jitter_buffer;

   ID3D11DepthStencilView* jitter_dsv = nullptr;
   bool jitter_dsv_scene = false;
   ID3D11DepthStencilView* mv_accepted_dsv = nullptr;
   ID3D11RenderTargetView* mv_rejected_rtv = nullptr;
   ID3D11BlendState* mv_blend_state = nullptr;
   bool mv_blend_opaque = true;
   uint8_t mv_reactive_blend = 0;

   PatchedDraws::BoundStates<kMvObjectSlot> bound_states;
   uint32_t mv_last_vs_hash = 0;
   PatchedShader<ID3D11VertexShader> mv_last_vs;
   uint32_t mv_last_ps_hash = 0;
   ID3D11PixelShader* mv_last_ps = nullptr;
   PatchedDraws::BoundShader<ID3D11VertexShader> mv_bound_vs;
   PatchedDraws::BoundShader<ID3D11PixelShader> mv_bound_ps;

   using ConstantsCopy = PatchedDraws::ObjectConstants::Copy;
   std::shared_mutex mv_constants_mutex;
   PatchedDraws::ObjectConstants mv_constants;
   PatchedDraws::PreviousConstants mv_previous_constants;

   struct MotionVectorObject
   {
      PatchedDraws::ObjectTransform transform;
      ConstantsCopy constants;
   };
   PatchedDraws::FrameObjects<MotionVectorObject, PatchedDraws::KeyHash> mv_objects;
   uint32_t mv_frame_index = 0;
   bool mv_frame_ended = true;

   void ReleaseScratch()
   {
      scratch_w = 0;
      scratch_h = 0;
      scratch_fmt = DXGI_FORMAT_UNKNOWN;
      tex_snapshot.reset();
      srv_snapshot.reset();
      tex_linear.reset();
      uav_linear.reset();
      srv_linear.reset();
      tex_smaa_out.reset();
      rtv_smaa_out.reset();
      srv_smaa_out.reset();
      tex_pred.reset();
      uav_pred.reset();
      srv_pred.reset();
      cb_smaa_metrics.reset();
      smaa_metrics_pred_scale = -1.f;
   }

   void ReleaseReactiveMasks()
   {
      mv_reactive.reset();
      mv_reactive_uav.reset();
      mv_transparency.reset();
      mv_transparency_uav.reset();
      mv_reactive_target.reset();
      mv_reactive_target_rtv.reset();
      mv_reactive_target_srv.reset();
   }

   void ReleaseMotionVectorTargets()
   {
      mv_texture.reset();
      mv_rtv.reset();
      mv_uav.reset();
      mv_device_depth.reset();
      mv_device_depth_uav.reset();
      ReleaseReactiveMasks();
   }
};

class BrothersInArms final : public Game
{
   static BrothersInArmsDeviceData& GetGameDeviceData(DeviceData& device_data)
   {
      return *static_cast<BrothersInArmsDeviceData*>(device_data.game);
   }

   static bool IsSRActive(const DeviceData& device_data)
   {
      return device_data.sr_type != SR::Type::None && !device_data.sr_suppressed;
   }

   static bool IsReactiveMaskUsed(const DeviceData& device_data)
   {
      return IsSRActive(device_data) && (device_data.sr_type == SR::Type::FSR || device_data.sr_type == SR::Type::FSR_4);
   }

   static auto* GetBoundStates(reshade::api::command_list* cmd_list)
   {
      DeviceData* const device_data = cmd_list->get_device()->get_private_data<DeviceData>();
      const CommandListData* const cmd_list_data = cmd_list->get_private_data<CommandListData>();
      return ((device_data && device_data->game && cmd_list_data && cmd_list_data->is_primary) ? &GetGameDeviceData(*device_data).bound_states : nullptr);
   }

   static bool OnOpenOverlay(reshade::api::effect_runtime*, bool open, reshade::api::input_source)
   {
      BiARawInput::g_overlay_open.store(open, std::memory_order_release);
      return false;
   }

   static void OnBindRenderTargetsAndDepthStencil(reshade::api::command_list* cmd_list, uint32_t count, const reshade::api::resource_view* rtvs, reshade::api::resource_view dsv)
   {
      DeviceData* const device_data = cmd_list->get_device()->get_private_data<DeviceData>();
      const CommandListData* const cmd_list_data = cmd_list->get_private_data<CommandListData>();
      if (!device_data || !device_data->game || !cmd_list_data || !cmd_list_data->is_primary)
         return;
      auto& gd = GetGameDeviceData(*device_data);
      const uint32_t n = (std::min)(count, uint32_t(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT));
      for (uint32_t i = 0; i < n; i++)
         gd.tracked_rtvs[i] = reinterpret_cast<ID3D11RenderTargetView*>(rtvs[i].handle);
      for (uint32_t i = n; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; i++)
         gd.tracked_rtvs[i] = nullptr;
      gd.tracked_dsv = reinterpret_cast<ID3D11DepthStencilView*>(dsv.handle);
      gd.rtvs_tracked = true;
      gd.mv_extra_rtv_state = 0;
   }

   static void FlushMVExtraRTV(ID3D11DeviceContext* ctx, BrothersInArmsDeviceData& gd, ID3D11RenderTargetView* const* game_rtvs, ID3D11DepthStencilView* game_dsv)
   {
      if (gd.mv_extra_rtv_state != 0)
      {
         ID3D11RenderTargetView* restore[4] = { game_rtvs[0], game_rtvs[1], game_rtvs[2], game_rtvs[3] };
         UINT count = 1;
         for (UINT s = 3; s > 0; s--)
         {
            if (restore[s])
            {
               count = s + 1;
               break;
            }
         }
         ctx->OMSetRenderTargets(count, restore, game_dsv);
         gd.mv_extra_rtv_state = 0;
         gd.mv_bound_rtv0 = nullptr;
         gd.mv_bound_dsv = nullptr;
      }
   }

   // ---- Depth Buffer SRV Upgrade Hooks ----
   static bool OnCreateDepthResource(reshade::api::device*, reshade::api::resource_desc& desc, reshade::api::subresource_data*, reshade::api::resource_usage)
   {
      if (desc.type != reshade::api::resource_type::texture_2d)
         return false;
      if ((desc.usage & reshade::api::resource_usage::depth_stencil) == 0)
         return false;
      if (desc.texture.samples > 1 || desc.texture.width < 512 || desc.texture.height < 360)
         return false;

      reshade::api::format typeless = reshade::api::format::unknown;
      switch (desc.texture.format)
      {
      case reshade::api::format::d24_unorm_s8_uint:
      case reshade::api::format::r24_g8_typeless:
         typeless = reshade::api::format::r24_g8_typeless;
         break;
      case reshade::api::format::d32_float:
      case reshade::api::format::r32_typeless:
         typeless = reshade::api::format::r32_typeless;
         break;
      default:
         return false;
      }

      if (desc.texture.format == typeless && (desc.usage & reshade::api::resource_usage::shader_resource) != 0)
         return false;

      desc.texture.format = typeless;
      desc.usage |= reshade::api::resource_usage::shader_resource;
      return true;
   }

   static void OnInitDepthResource(reshade::api::device*, const reshade::api::resource_desc& desc, const reshade::api::subresource_data*, reshade::api::resource_usage, reshade::api::resource resource)
   {
      if (desc.type != reshade::api::resource_type::texture_2d || (desc.usage & reshade::api::resource_usage::depth_stencil) == 0)
         return;
      if (desc.texture.format == reshade::api::format::r24_g8_typeless || desc.texture.format == reshade::api::format::r32_typeless)
      {
         const std::unique_lock lock(g_depth_upgrade_mutex);
         g_upgraded_depth_formats[resource.handle] = desc.texture.format;
      }
   }

   static void OnDestroyDepthResource(reshade::api::device*, reshade::api::resource resource)
   {
      const std::unique_lock lock(g_depth_upgrade_mutex);
      g_upgraded_depth_formats.erase(resource.handle);
   }

   static bool OnCreateDepthResourceView(reshade::api::device*, reshade::api::resource resource, reshade::api::resource_usage usage_type, reshade::api::resource_view_desc& desc)
   {
      if ((usage_type & reshade::api::resource_usage::depth_stencil) == 0)
         return false;
      reshade::api::format fmt = reshade::api::format::unknown;
      {
         const std::shared_lock lock(g_depth_upgrade_mutex);
         const auto it = g_upgraded_depth_formats.find(resource.handle);
         if (it == g_upgraded_depth_formats.end())
            return false;
         fmt = it->second;
      }
      if (desc.format == reshade::api::format::unknown || desc.format == reshade::api::format::r24_g8_typeless || desc.format == reshade::api::format::r32_typeless)
      {
         desc.format = (fmt == reshade::api::format::r24_g8_typeless) ? reshade::api::format::d24_unorm_s8_uint : reshade::api::format::d32_float;
         return true;
      }
      return false;
   }

   // ---- Constant Buffer Tracking Hooks (dgVoodoo vc4) ----
   static void OnMapBufferRegion(reshade::api::device* device, reshade::api::resource resource, uint64_t offset, uint64_t, reshade::api::map_access access, void** data)
   {
      DeviceData* const device_data = device->get_private_data<DeviceData>();
      if (!device_data || !device_data->game || !GetGameDeviceData(*device_data).sr_active || !data || !*data)
         return;
      auto& gd = GetGameDeviceData(*device_data);
      if (!gd.mv_constants.MayBeRegistered(resource.handle))
         return;
      const std::lock_guard lock(gd.mv_constants_mutex);
      gd.mv_constants.OnMap(resource.handle, offset, access, data);
   }

   static void OnUnmapBufferRegion(reshade::api::device* device, reshade::api::resource resource)
   {
      DeviceData* const device_data = device->get_private_data<DeviceData>();
      if (!device_data || !device_data->game)
         return;
      auto& gd = GetGameDeviceData(*device_data);
      if (!gd.mv_constants.MayBeRegistered(resource.handle))
         return;
      const std::lock_guard lock(gd.mv_constants_mutex);
      gd.mv_constants.OnUnmap(resource.handle);
   }

   static bool OnUpdateBufferRegion(reshade::api::device* device, const void* data, reshade::api::resource resource, uint64_t offset, uint64_t size)
   {
      DeviceData* const device_data = device->get_private_data<DeviceData>();
      if (!device_data || !device_data->game || !data || !GetGameDeviceData(*device_data).sr_active)
         return false;
      auto& gd = GetGameDeviceData(*device_data);
      if (!gd.mv_constants.MayBeRegistered(resource.handle))
         return false;
      const std::lock_guard lock(gd.mv_constants_mutex);
      gd.mv_constants.OnUpdate(resource.handle, data, offset, size);
      return false;
   }

   // ---- Shader Patching for Motion Vectors & Jitter ----
   template <typename T>
   static BrothersInArmsDeviceData::PatchedShader<T> GetMotionVectorShader(ID3D11Device* native_device, DeviceData& device_data,
      std::unordered_map<uint32_t, BrothersInArmsDeviceData::PatchedShader<T>>* shaders, uint32_t hash, reshade::api::pipeline pipeline, uint8_t reactive = 0)
   {
      auto& gd = GetGameDeviceData(device_data);
      {
         const std::shared_lock lock(gd.mv_mutex);
         if (const auto it = shaders->find(hash); it != shaders->end())
            return it->second;
      }

      constexpr bool is_vs = std::is_same_v<T, ID3D11VertexShader>;
      std::vector<uint8_t> patched;
      UINT read_size = 0;
      std::string error = "no bytecode";
      {
         const std::shared_lock lock(s_mutex_generic);
         const auto it = device_data.pipeline_cache_by_pipeline_handle.find(pipeline.handle);
         if (it != device_data.pipeline_cache_by_pipeline_handle.end() && it->second->subobjects_cache)
         {
            const auto* desc = static_cast<const reshade::api::shader_desc*>(it->second->subobjects_cache[0].data);
            const auto* code = static_cast<const uint8_t*>(desc->code);
            const size_t code_size = desc->code_size;
            if constexpr (is_vs)
            {
               patched = MotionVectorPatch::PatchVertexShader(code, code_size, kMvLayout, &error);
               if (!patched.empty())
                  read_size = DXBC::ConstantBufferBytes(code, code_size, kMvObjectSlot);
            }
            else if (reactive != 0)
            {
               patched = MotionVectorPatch::PatchPixelShaderReactive(code, code_size, kMvLayout, kMvReactiveSlot,
                  reactive == 2 ? MotionVectorPatch::ReactiveMode::ADDITIVE : MotionVectorPatch::ReactiveMode::ALPHA, &error);
            }
            else
            {
               patched = MotionVectorPatch::PatchPixelShader(code, code_size, kMvLayout, &error);
            }
         }
      }

      com_ptr<T> shader;
      if (!patched.empty())
      {
         HRESULT hr;
         if constexpr (is_vs)
            hr = native_device->CreateVertexShader(patched.data(), patched.size(), nullptr, &shader);
         else
            hr = native_device->CreatePixelShader(patched.data(), patched.size(), nullptr, &shader);
         if (FAILED(hr))
            shader.reset();
      }

      const std::unique_lock lock(gd.mv_mutex);
      return shaders->try_emplace(hash, BrothersInArmsDeviceData::PatchedShader<T>{ .shader = shader, .read_size = read_size }).first->second;
   }

   static const BrothersInArmsDeviceData::PatchedShader<ID3D11VertexShader>& GetPatchedVS(ID3D11Device* native_device, CommandListData& cmd_list_data, DeviceData& device_data, uint32_t hash)
   {
      auto& gd = GetGameDeviceData(device_data);
      if (hash != gd.mv_last_vs_hash)
      {
         gd.mv_last_vs = GetMotionVectorShader(native_device, device_data, &gd.mv_vertex_shaders, hash, cmd_list_data.pipeline_state_original_vertex_shader);
         gd.mv_last_vs_hash = hash;
      }
      return gd.mv_last_vs;
   }

   static void ClassifyBoundBlend(ID3D11DeviceContext* ctx, BrothersInArmsDeviceData* gd)
   {
      ID3D11BlendState* const bs = gd->bound_states.BlendState(ctx);
      if (bs == gd->mv_blend_state)
         return;
      D3D11_BLEND_DESC desc = CD3D11_BLEND_DESC(D3D11_DEFAULT);
      if (bs)
         bs->GetDesc(&desc);
      const auto& rt0 = desc.RenderTarget[0];
      gd->mv_blend_opaque = rt0.RenderTargetWriteMask != 0 && (!rt0.BlendEnable || (rt0.SrcBlend == D3D11_BLEND_ONE && rt0.DestBlend == D3D11_BLEND_ZERO && rt0.BlendOp == D3D11_BLEND_OP_ADD));
      gd->mv_reactive_blend = ((!rt0.BlendEnable || rt0.SrcBlend != D3D11_BLEND_SRC_ALPHA) ? 0 : (rt0.DestBlend == D3D11_BLEND_ONE ? 2 : 1));
      gd->mv_blend_state = bs;
   }

   static bool EnsureScratchResources(ID3D11Device* device, BrothersInArmsDeviceData& gd, uint32_t w, uint32_t h, DXGI_FORMAT fmt)
   {
      const DXGI_FORMAT srv_fmt = GetColorSRVFormat(fmt);
      if (gd.scratch_w == w && gd.scratch_h == h && gd.scratch_fmt == srv_fmt && gd.tex_snapshot && gd.srv_snapshot && gd.tex_linear)
         return true;

      gd.ReleaseScratch();
      gd.scratch_w = w;
      gd.scratch_h = h;
      gd.scratch_fmt = srv_fmt;

      D3D11_TEXTURE2D_DESC snap_desc = CD3D11_TEXTURE2D_DESC(srv_fmt, w, h, 1, 1, D3D11_BIND_SHADER_RESOURCE);
      if (FAILED(device->CreateTexture2D(&snap_desc, nullptr, &gd.tex_snapshot)) ||
          FAILED(device->CreateShaderResourceView(gd.tex_snapshot.get(), nullptr, &gd.srv_snapshot)))
         return false;

      D3D11_TEXTURE2D_DESC lin_desc = CD3D11_TEXTURE2D_DESC(DXGI_FORMAT_R16G16B16A16_FLOAT, w, h, 1, 1, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS);
      if (FAILED(SRBridge::CreateSharableTexture(device, lin_desc, &gd.tex_linear)) ||
          FAILED(device->CreateUnorderedAccessView(gd.tex_linear.get(), nullptr, &gd.uav_linear)) ||
          FAILED(device->CreateShaderResourceView(gd.tex_linear.get(), nullptr, &gd.srv_linear)))
         return false;

      D3D11_TEXTURE2D_DESC smaa_desc = CD3D11_TEXTURE2D_DESC(DXGI_FORMAT_R16G16B16A16_FLOAT, w, h, 1, 1, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);
      if (SUCCEEDED(device->CreateTexture2D(&smaa_desc, nullptr, &gd.tex_smaa_out)))
      {
         device->CreateRenderTargetView(gd.tex_smaa_out.get(), nullptr, &gd.rtv_smaa_out);
         device->CreateShaderResourceView(gd.tex_smaa_out.get(), nullptr, &gd.srv_smaa_out);
      }

      D3D11_TEXTURE2D_DESC pred_desc = CD3D11_TEXTURE2D_DESC(DXGI_FORMAT_R16_FLOAT, w, h, 1, 1, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS);
      if (SUCCEEDED(device->CreateTexture2D(&pred_desc, nullptr, &gd.tex_pred)))
      {
         device->CreateUnorderedAccessView(gd.tex_pred.get(), nullptr, &gd.uav_pred);
         device->CreateShaderResourceView(gd.tex_pred.get(), nullptr, &gd.srv_pred);
      }

      return true;
   }

   static bool EnsureMotionVectorTargets(ID3D11Device* device, ID3D11DeviceContext* ctx, DeviceData& device_data, BrothersInArmsDeviceData& gd, uint32_t w, uint32_t h)
   {
      D3D11_TEXTURE2D_DESC existing = {};
      if (gd.mv_texture)
         gd.mv_texture->GetDesc(&existing);

      if (existing.Width != w || existing.Height != h)
      {
         gd.ReleaseMotionVectorTargets();

         const D3D11_TEXTURE2D_DESC mv_desc = CD3D11_TEXTURE2D_DESC(DXGI_FORMAT_R16G16_FLOAT, w, h, 1, 1,
            D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS);
         if (FAILED(SRBridge::CreateSharableTexture(device, mv_desc, &gd.mv_texture)) ||
             FAILED(device->CreateRenderTargetView(gd.mv_texture.get(), nullptr, &gd.mv_rtv)) ||
             FAILED(device->CreateUnorderedAccessView(gd.mv_texture.get(), nullptr, &gd.mv_uav)))
         {
            gd.ReleaseMotionVectorTargets();
            return false;
         }

         const D3D11_TEXTURE2D_DESC depth_desc = CD3D11_TEXTURE2D_DESC(DXGI_FORMAT_R32_FLOAT, w, h, 1, 1,
            D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS);
         if (FAILED(SRBridge::CreateSharableTexture(device, depth_desc, &gd.mv_device_depth)) ||
             FAILED(device->CreateUnorderedAccessView(gd.mv_device_depth.get(), nullptr, &gd.mv_device_depth_uav)))
         {
            gd.ReleaseMotionVectorTargets();
            return false;
         }
      }

      if (IsReactiveMaskUsed(device_data) && !gd.mv_reactive_target)
      {
         const D3D11_TEXTURE2D_DESC r_desc = CD3D11_TEXTURE2D_DESC(DXGI_FORMAT_R8_UNORM, w, h, 1, 1, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS);
         if (SUCCEEDED(SRBridge::CreateSharableTexture(device, r_desc, &gd.mv_reactive)) &&
             SUCCEEDED(device->CreateUnorderedAccessView(gd.mv_reactive.get(), nullptr, &gd.mv_reactive_uav)) &&
             SUCCEEDED(SRBridge::CreateSharableTexture(device, r_desc, &gd.mv_transparency)) &&
             SUCCEEDED(device->CreateUnorderedAccessView(gd.mv_transparency.get(), nullptr, &gd.mv_transparency_uav)))
         {
            const D3D11_TEXTURE2D_DESC t_desc = CD3D11_TEXTURE2D_DESC(DXGI_FORMAT_R8G8_UNORM, w, h, 1, 1, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);
            if (SUCCEEDED(device->CreateTexture2D(&t_desc, nullptr, &gd.mv_reactive_target)))
            {
               device->CreateRenderTargetView(gd.mv_reactive_target.get(), nullptr, &gd.mv_reactive_target_rtv);
               device->CreateShaderResourceView(gd.mv_reactive_target.get(), nullptr, &gd.mv_reactive_target_srv);
            }
         }
      }

      static constexpr float kClearMarker[4] = { 65504.0f, 65504.0f, 0.0f, 0.0f };
      ctx->ClearRenderTargetView(gd.mv_rtv.get(), kClearMarker);
      if (gd.mv_reactive_target_rtv)
      {
         static constexpr float kClearZero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
         ctx->ClearRenderTargetView(gd.mv_reactive_target_rtv.get(), kClearZero);
      }
      return true;
   }

   static void OpenScene(ID3D11Device* device, ID3D11DeviceContext* ctx, DeviceData& device_data,
      ID3D11RenderTargetView* rtv0, ID3D11DepthStencilView* dsv)
   {
      auto& gd = GetGameDeviceData(device_data);
      if (!rtv0 || !dsv)
         return;

      uint4 depth_size, rt_size;
      DXGI_FORMAT depth_fmt = DXGI_FORMAT_UNKNOWN, rt_fmt = DXGI_FORMAT_UNKNOWN;
      GetResourceInfo(dsv, depth_size, depth_fmt);
      GetResourceInfo(rtv0, rt_size, rt_fmt);

      if (depth_size.x != device_data.output_resolution.x || depth_size.y != device_data.output_resolution.y)
         return;
      if (rt_size.x != device_data.output_resolution.x || rt_size.y != device_data.output_resolution.y)
         return;

      gd.scene_open = true;
      gd.scene_draw_count = 0;
      gd.mv_draw_count = 0;
      gd.jitter_draw_count = 0;
      gd.scene_color.reset();
      gd.scene_color_srv.reset();
      rtv0->GetResource(&gd.scene_color);
      gd.scene_rtv = rtv0;

      // Create direct SRV on scene_color (resolving TYPELESS -> UNORM) to eliminate CopyResource snapshot.
      com_ptr<ID3D11Texture2D> color_tex;
      if (gd.scene_color && SUCCEEDED(gd.scene_color->QueryInterface(&color_tex)))
      {
         D3D11_TEXTURE2D_DESC cdesc = {};
         color_tex->GetDesc(&cdesc);
         if ((cdesc.BindFlags & D3D11_BIND_SHADER_RESOURCE) != 0 && cdesc.SampleDesc.Count == 1)
         {
            D3D11_SHADER_RESOURCE_VIEW_DESC csrv_desc = {};
            csrv_desc.Format = GetColorSRVFormat(cdesc.Format);
            csrv_desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            csrv_desc.Texture2D.MipLevels = 1;
            device->CreateShaderResourceView(color_tex.get(), &csrv_desc, &gd.scene_color_srv);
         }
      }

      com_ptr<ID3D11Resource> new_depth;
      dsv->GetResource(&new_depth);
      gd.scene_depth = new_depth;
      gd.scene_depth_srv.reset();
      com_ptr<ID3D11Texture2D> depth_tex;
      if (gd.scene_depth && SUCCEEDED(gd.scene_depth->QueryInterface(&depth_tex)))
      {
         D3D11_TEXTURE2D_DESC ddesc = {};
         depth_tex->GetDesc(&ddesc);
         const DXGI_FORMAT srv_fmt = GetDepthSRVFormat(ddesc.Format);
         if ((ddesc.BindFlags & D3D11_BIND_SHADER_RESOURCE) != 0 && ddesc.SampleDesc.Count == 1 && srv_fmt != DXGI_FORMAT_UNKNOWN)
         {
            D3D11_SHADER_RESOURCE_VIEW_DESC srv_desc = {};
            srv_desc.Format = srv_fmt;
            srv_desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            srv_desc.Texture2D.MipLevels = 1;
            device->CreateShaderResourceView(depth_tex.get(), &srv_desc, &gd.scene_depth_srv);
         }
      }

      gd.jitter_dsv = nullptr;
      gd.jitter_dsv_scene = false;
      gd.mv_accepted_dsv = dsv;
      gd.mv_rejected_rtv = nullptr;
      gd.mv_blend_state = nullptr;
      gd.mv_blend_opaque = true;
      gd.mv_reactive_blend = 0;
      gd.mv_extra_rtv_state = 0;
      gd.mv_bound_rtv0 = nullptr;
      gd.mv_bound_dsv = nullptr;
      gd.mv_jitter_bound = false;
      gd.bound_states.ResetDepthTest();

      if (gd.mv_frame_ended)
      {
         const bool consecutive = (cb_luma_global_settings.FrameIndex == gd.mv_frame_index + 1);
         gd.mv_objects.EndFrame(consecutive);
         gd.mv_frame_index = cb_luma_global_settings.FrameIndex;
         gd.mv_frame_ended = false;
      }

      gd.mv_jitter = {};
      gd.mv_jitter_ndc = {};
      if (gd.sr_active)
      {
         EnsureMotionVectorTargets(device, ctx, device_data, gd, rt_size.x, rt_size.y);

         const SR::Type sr_type = device_data.sr_type;
         const SR::InstanceData* sr_inst = (IsSRActive(device_data) && sr_type != SR::Type::None) ? device_data.GetSRInstanceData() : nullptr;
         if (sr_inst && sr_implementations[sr_type]->IsReady(sr_inst))
         {
            const unsigned int phases = unsigned((std::max)(sr_implementations[sr_type]->GetJitterPhases(sr_inst), 1));
            const unsigned int phase = cb_luma_global_settings.FrameIndex % phases;
            gd.mv_jitter = { SR::HaltonSequence(phase, 2), SR::HaltonSequence(phase, 3) };
            gd.mv_jitter_ndc = { gd.mv_jitter[0] * 2.f / float(rt_size.x), gd.mv_jitter[1] * -2.f / float(rt_size.y) };
         }
         const float ndc_jitter[4] = { gd.mv_jitter_ndc[0], gd.mv_jitter_ndc[1], 0.f, 0.f };
         if (!PatchedDraws::WriteDynamicConstants(device, ctx, std::addressof(gd.mv_jitter_buffer), ndc_jitter, sizeof(ndc_jitter)))
         {
            gd.mv_jitter = {};
            gd.mv_jitter_ndc = {};
            gd.mv_jitter_buffer.reset();
         }
      }
   }

   static bool DrawWithMotionVectors(ID3D11Device* device, ID3D11DeviceContext* ctx, CommandListData& cmd_list_data, DeviceData& device_data,
      const ShaderHashesList<OneShaderPerPipeline>& original_shader_hashes, const std::function<void()>& draw,
      ID3D11RenderTargetView* const* rtvs, ID3D11DepthStencilView* dsv)
   {
      auto& gd = GetGameDeviceData(device_data);
      if (!gd.sr_active || !gd.scene_open || !gd.mv_rtv || !gd.mv_jitter_buffer || !rtvs[0] || !dsv)
         return false;

      if (rtvs[1] || rtvs[2] || rtvs[3])
         return false;

      if (!gd.bound_states.DepthTested(ctx))
         return false;
      ClassifyBoundBlend(ctx, &gd);
      if (!gd.mv_blend_opaque)
         return false;

      if (rtvs[0] != gd.scene_rtv.get() || dsv != gd.mv_accepted_dsv)
      {
         if (rtvs[0] == gd.mv_rejected_rtv)
            return false;
         com_ptr<ID3D11Resource> d_res, c_res;
         dsv->GetResource(&d_res);
         rtvs[0]->GetResource(&c_res);
         if (d_res != gd.scene_depth || c_res != gd.scene_color)
         {
            if (c_res != gd.scene_color)
               gd.mv_rejected_rtv = rtvs[0];
            return false;
         }
         gd.mv_accepted_dsv = dsv;
      }

      const uint32_t vs_hash = original_shader_hashes.vertex_shaders[0];
      const uint32_t ps_hash = original_shader_hashes.pixel_shaders[0];
      const auto& pvs = GetPatchedVS(device, cmd_list_data, device_data, vs_hash);
      if (!pvs.shader)
         return false;

      if (ps_hash != gd.mv_last_ps_hash)
      {
         gd.mv_last_ps = GetMotionVectorShader(device, device_data, &gd.mv_pixel_shaders, ps_hash, cmd_list_data.pipeline_state_original_pixel_shader).shader.get();
         gd.mv_last_ps_hash = ps_hash;
      }
      if (!gd.mv_last_ps)
         return false;

      ID3D11Buffer* const current_cb = gd.bound_states.ObjectBuffer(ctx);
      if (!current_cb)
         return false;

      UINT vb_offset = 0, ib_offset = 0;
      ID3D11Buffer* const vb = gd.bound_states.VertexBuffer(ctx, &vb_offset);
      ID3D11Buffer* const ib = gd.bound_states.IndexBuffer(ctx, &ib_offset);

      BrothersInArmsDeviceData::ConstantsCopy constants;
      {
         const std::lock_guard lock(gd.mv_constants_mutex);
         PatchedDraws::ObjectConstants::Entry* entry = (current_cb == gd.mv_last_cb && gd.mv_last_cb_entry)
            ? gd.mv_last_cb_entry
            : &gd.mv_constants.Register(current_cb);
         gd.mv_last_cb = current_cb;
         gd.mv_last_cb_entry = entry;
         constants = gd.mv_constants.Snapshot(entry);
      }

      const std::vector<uint8_t>* upload = nullptr;
      if (constants)
      {
         uint64_t key = HashCombine64(vs_hash, ps_hash);
         key = HashCombine64(key, uint64_t(reinterpret_cast<uintptr_t>(vb)));
         key = HashCombine64(key, vb_offset);
         key = HashCombine64(key, uint64_t(reinterpret_cast<uintptr_t>(ib)));
         key = HashCombine64(key, ib_offset);

         const PatchedDraws::ObjectTransform sig = ExtractConstantsSignature(*constants);
         const auto* match = gd.mv_objects.FindNearest(key, sig, [&](const auto& cand) { return cand.constants->size() == constants->size(); });
         if (match)
            upload = match->constants.get();

         gd.mv_objects.Push(key, { .transform = sig, .constants = std::move(constants) });
      }

      ID3D11Buffer* const current_arr[] = { current_cb };
      gd.mv_previous_constants.Bind(device, ctx, kMvPreviousSlots, { &upload, 1 }, current_arr, "BiA", { &pvs.read_size, 1 });
      if (!gd.mv_jitter_bound)
      {
         ID3D11Buffer* const jitter_cb = gd.mv_jitter_buffer.get();
         ctx->VSSetConstantBuffers(kMvJitterSlot, 1, &jitter_cb);
         gd.mv_jitter_bound = true;
      }

      if (gd.mv_extra_rtv_state != 1 || gd.mv_bound_rtv0 != rtvs[0] || gd.mv_bound_dsv != dsv)
      {
         ID3D11RenderTargetView* targets[kMvTargetSlot + 1] = {};
         targets[0] = rtvs[0];
         targets[kMvTargetSlot] = gd.mv_rtv.get();
         ctx->OMSetRenderTargets(kMvTargetSlot + 1, targets, dsv);
         gd.mv_extra_rtv_state = 1;
         gd.mv_bound_rtv0 = rtvs[0];
         gd.mv_bound_dsv = dsv;
      }

      PatchedDraws::BindPatchedShader(ctx, pvs.shader.get(), &gd.mv_bound_vs);
      PatchedDraws::BindPatchedShader(ctx, gd.mv_last_ps, &gd.mv_bound_ps);
      draw();

      gd.scene_draw_count++;
      gd.mv_draw_count++;
      return true;
   }

   static bool DrawWithJitter(ID3D11Device* device, ID3D11DeviceContext* ctx, CommandListData& cmd_list_data, DeviceData& device_data,
      const ShaderHashesList<OneShaderPerPipeline>& original_shader_hashes, const std::function<void()>& draw,
      ID3D11RenderTargetView* const* rtvs, ID3D11DepthStencilView* dsv)
   {
      auto& gd = GetGameDeviceData(device_data);
      if (!gd.sr_active || !gd.scene_open || !gd.mv_jitter_buffer || !dsv)
         return false;
      if (gd.mv_jitter[0] == 0.f && gd.mv_jitter[1] == 0.f && !IsReactiveMaskUsed(device_data))
         return false;

      if (dsv != gd.jitter_dsv)
      {
         com_ptr<ID3D11Resource> depth;
         dsv->GetResource(&depth);
         gd.jitter_dsv = dsv;
         gd.jitter_dsv_scene = (depth == gd.scene_depth);
      }
      if (!gd.jitter_dsv_scene || !gd.bound_states.DepthTested(ctx))
         return false;

      if (!gd.bound_states.VertexBuffer(ctx))
         return false;

      ID3D11VertexShader* const pvs = GetPatchedVS(device, cmd_list_data, device_data, original_shader_hashes.vertex_shaders[0]).shader.get();
      if (!pvs)
         return false;

      ID3D11PixelShader* reactive_ps = nullptr;
      if (IsReactiveMaskUsed(device_data) && gd.mv_reactive_target_rtv && rtvs[0] && rtvs[0] == gd.scene_rtv.get())
      {
         ClassifyBoundBlend(ctx, &gd);
         if (gd.mv_reactive_blend != 0)
         {
            reactive_ps = GetMotionVectorShader(device, device_data, &gd.mv_reactive_pixel_shaders[gd.mv_reactive_blend - 1],
               original_shader_hashes.pixel_shaders[0], cmd_list_data.pipeline_state_original_pixel_shader, gd.mv_reactive_blend).shader.get();
         }
      }

      PatchedDraws::BindPatchedShader(ctx, pvs, &gd.mv_bound_vs);
      if (!gd.mv_jitter_bound)
      {
         ID3D11Buffer* const jitter_cb = gd.mv_jitter_buffer.get();
         ctx->VSSetConstantBuffers(kMvJitterSlot, 1, &jitter_cb);
         gd.mv_jitter_bound = true;
      }

      if (reactive_ps)
      {
         if (gd.mv_extra_rtv_state != 2 || gd.mv_bound_rtv0 != rtvs[0] || gd.mv_bound_dsv != dsv)
         {
            ID3D11RenderTargetView* targets[kMvReactiveSlot + 1] = {};
            for (UINT s = 0; s < 4; s++)
               targets[s] = rtvs[s];
            targets[kMvReactiveSlot] = gd.mv_reactive_target_rtv.get();
            ctx->OMSetRenderTargets(kMvReactiveSlot + 1, targets, dsv);
            gd.mv_extra_rtv_state = 2;
            gd.mv_bound_rtv0 = rtvs[0];
            gd.mv_bound_dsv = dsv;
         }
         PatchedDraws::BindPatchedShader(ctx, reactive_ps, &gd.mv_bound_ps);
      }
      else
      {
         FlushMVExtraRTV(ctx, gd, rtvs, dsv);
         PatchedDraws::RestoreGameShader(ctx, &gd.mv_bound_ps);
      }

      draw();

      gd.scene_draw_count++;
      gd.jitter_draw_count++;
      return true;
   }

   static bool RunSuperResolution(ID3D11Device* device, ID3D11DeviceContext* ctx, DeviceData& device_data, BrothersInArmsDeviceData& gd, uint32_t w, uint32_t h)
   {
      if (!gd.sr_active || !gd.mv_texture || !gd.mv_device_depth || !gd.tex_linear)
         return false;

      const SR::Type sr_type = device_data.sr_type;
      SR::InstanceData* const sr_inst = (IsSRActive(device_data) && sr_type != SR::Type::None) ? device_data.GetSRInstanceData() : nullptr;
      if (!sr_inst)
         return false;
      SR::SuperResolutionImpl* const sr_impl = sr_implementations[sr_type].get();
      if (!sr_impl)
         return false;

      const bool write_reactive = IsReactiveMaskUsed(device_data) && gd.mv_reactive_target_srv && gd.mv_reactive_uav && gd.mv_transparency_uav;

      D3D11_TEXTURE2D_DESC out_desc = {};
      if (device_data.sr_output_color)
         device_data.sr_output_color->GetDesc(&out_desc);
      if (out_desc.Width != w || out_desc.Height != h)
      {
         device_data.sr_output_color.reset();
         gd.sr_output_srv.reset();
         out_desc = CD3D11_TEXTURE2D_DESC(DXGI_FORMAT_R16G16B16A16_FLOAT, w, h, 1, 1, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS);
         if (SUCCEEDED(SRBridge::CreateSharableTexture(device, out_desc, &device_data.sr_output_color)))
            device->CreateShaderResourceView(device_data.sr_output_color.get(), nullptr, &gd.sr_output_srv);
      }
      if (!device_data.sr_output_color || !gd.sr_output_srv)
      {
         device_data.sr_suppressed = true;
         return false;
      }

      if (sr_type == SR::Type::FSR_4 && !device_data.sr_exposure)
      {
         const CD3D11_TEXTURE2D_DESC exp_desc(DXGI_FORMAT_R32_FLOAT, 1, 1, 1, 1, D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_IMMUTABLE);
         const D3D11_SUBRESOURCE_DATA exp_data = { .pSysMem = &device_data.sr_exposure_texture_value, .SysMemPitch = sizeof(float) };
         device->CreateTexture2D(&exp_desc, &exp_data, &device_data.sr_exposure);
      }

      const bool is_fsr = (sr_type == SR::Type::FSR || sr_type == SR::Type::FSR_4);
      const SR::SettingsData settings = {
         .output_width = w,
         .output_height = h,
         .render_width = w,
         .render_height = h,
         .hdr = true,
         .inverted_depth = false,
         .mvs_jittered = false,
         .mvs_x_scale = float(w),
         .mvs_y_scale = float(h),
         .auto_exposure = !is_fsr,
         .render_preset = dlss_render_preset,
      };
      sr_impl->UpdateSettings(sr_inst, ctx, settings);

      const SR::SuperResolutionImpl::DrawData draw_data = {
         .reset = device_data.force_reset_sr,
         .output_color = device_data.sr_output_color.get(),
         .source_color = gd.tex_linear.get(),
         .motion_vectors = gd.mv_texture.get(),
         .depth_buffer = gd.mv_device_depth.get(),
         .exposure = (sr_type == SR::Type::FSR_4) ? device_data.sr_exposure.get() : nullptr,
         .bias_mask = write_reactive ? gd.mv_reactive.get() : nullptr,
         .transparency_alpha = write_reactive ? gd.mv_transparency.get() : nullptr,
         .jitter_x = gd.mv_jitter[0],
         .jitter_y = gd.mv_jitter[1],
         .vert_fov = 0.9006f,
         .near_plane = 0.1f,
         .far_plane = 1000.0f,
      };

      if (!sr_impl->Draw(sr_inst, ctx, draw_data))
      {
         device_data.sr_suppressed = true;
         return false;
      }

      device_data.has_drawn_sr = true;
      return true;
   }

   static void FinalizeSceneBeforeHUD(ID3D11Device* device, ID3D11DeviceContext* ctx, CommandListData& cmd_list_data, DeviceData& device_data,
      const char* trigger_reason, ID3D11RenderTargetView* const* game_rtvs, ID3D11DepthStencilView* game_dsv)
   {
      auto& gd = GetGameDeviceData(device_data);
      if (!gd.scene_open || gd.scene_finalized || !gd.scene_color || !gd.scene_rtv)
         return;
      gd.scene_finalized = true;

      // Flush any lazy MV/reactive RTV or patched shaders BEFORE caching graphics state so gfx_state.Restore restores clean game state.
      if (game_rtvs)
         FlushMVExtraRTV(ctx, gd, game_rtvs, game_dsv);
      PatchedDraws::RestoreGameShader(ctx, &gd.mv_bound_vs);
      PatchedDraws::RestoreGameShader(ctx, &gd.mv_bound_ps);
      gd.mv_jitter_bound = false;

      com_ptr<ID3D11Texture2D> scene_tex;
      if (FAILED(gd.scene_color->QueryInterface(&scene_tex)))
         return;
      D3D11_TEXTURE2D_DESC sdesc = {};
      scene_tex->GetDesc(&sdesc);
      if (sdesc.SampleDesc.Count > 1 || sdesc.Width < 320 || sdesc.Height < 200)
         return;

      if (!EnsureScratchResources(device, gd, sdesc.Width, sdesc.Height, sdesc.Format))
         return;

      DrawStateStack<DrawStateStackType::FullGraphics> gfx_state;
      gfx_state.Cache(ctx, device_data.uav_max_count);

      ctx->OMSetRenderTargets(0, nullptr, nullptr);

      // Zero-copy direct SRV on scene_color when supported; fallback to CopyResource snapshot otherwise.
      ID3D11ShaderResourceView* scene_src_srv = gd.scene_color_srv.get();
      if (!scene_src_srv)
      {
         ctx->CopyResource(gd.tex_snapshot.get(), gd.scene_color.get());
         scene_src_srv = gd.srv_snapshot.get();
      }

      auto* const lin_cs = FindNativeShader(device_data.native_compute_shaders, kSMAALinearizeCSName);
      auto* const pred_cs = FindNativeShader(device_data.native_compute_shaders, kDepthEdgesCSName);
      auto* const fill_cs = FindNativeShader(device_data.native_compute_shaders, kMotionVectorFillCSName);
      bool pred_ok = false;

      // Single Compute DrawStateStack for Linearize + DepthEdges/MotionVectorFill.
      if (lin_cs || (gd.sr_active && fill_cs))
      {
         DrawStateStack<DrawStateStackType::Compute> cs_state;
         cs_state.Cache(ctx, device_data.uav_max_count);

         if (lin_cs)
         {
            ID3D11UnorderedAccessView* lin_uav = gd.uav_linear.get();
            ctx->CSSetUnorderedAccessViews(0, 1, &lin_uav, nullptr);
            ctx->CSSetShaderResources(0, 1, &scene_src_srv);
            ctx->CSSetShader(lin_cs, nullptr, 0);
            ctx->Dispatch((sdesc.Width + 7) / 8, (sdesc.Height + 7) / 8, 1);
         }

         if (gd.sr_active && fill_cs && gd.mv_uav && gd.mv_device_depth_uav)
         {
            const bool write_reactive = IsReactiveMaskUsed(device_data) && gd.mv_reactive_target_srv && gd.mv_reactive_uav && gd.mv_transparency_uav;
            struct FillCB { float reactive_scale; float reactive_threshold; float reactive_enabled; float has_depth_srv; };
            const FillCB fill_data = { kReactiveScale, kReactiveThreshold, write_reactive ? 1.f : 0.f, gd.scene_depth_srv ? 1.f : 0.f };
            if (PatchedDraws::WriteDynamicConstants(device, ctx, std::addressof(gd.mv_fill_cb), &fill_data, sizeof(fill_data)))
            {
               ID3D11Buffer* cbs[] = { gd.mv_fill_cb.get() };
               ID3D11ShaderResourceView* srvs[] = { gd.scene_depth_srv.get(), write_reactive ? gd.mv_reactive_target_srv.get() : nullptr };
               ID3D11UnorderedAccessView* uavs[] = { gd.mv_uav.get(), gd.mv_device_depth_uav.get(),
                  write_reactive ? gd.mv_reactive_uav.get() : nullptr, write_reactive ? gd.mv_transparency_uav.get() : nullptr };
               ctx->CSSetConstantBuffers(0, 1, cbs);
               ctx->CSSetShaderResources(0, 2, srvs);
               ctx->CSSetUnorderedAccessViews(0, 4, uavs, nullptr);
               ctx->CSSetShader(fill_cs, nullptr, 0);
               ctx->Dispatch((sdesc.Width + 7) / 8, (sdesc.Height + 7) / 8, 1);
            }
         }
         else if (g_smaa_enable && g_smaa_predication && !gd.sr_active && pred_cs && gd.scene_depth_srv && gd.uav_pred)
         {
            if (gd.pred_tolerance_uploaded != g_smaa_pred_tolerance || !gd.cb_pred)
            {
               const float pred_data[4] = { g_smaa_pred_tolerance, 0.f, 0.f, 0.f };
               if (PatchedDraws::WriteDynamicConstants(device, ctx, std::addressof(gd.cb_pred), pred_data, sizeof(pred_data)))
                  gd.pred_tolerance_uploaded = g_smaa_pred_tolerance;
            }
            if (gd.cb_pred)
            {
               ID3D11ShaderResourceView* d_srv = gd.scene_depth_srv.get();
               ID3D11UnorderedAccessView* p_uav = gd.uav_pred.get();
               ID3D11Buffer* p_cb = gd.cb_pred.get();
               ctx->CSSetUnorderedAccessViews(0, 1, &p_uav, nullptr);
               ctx->CSSetShaderResources(0, 1, &d_srv);
               ctx->CSSetConstantBuffers(0, 1, &p_cb);
               ctx->CSSetShader(pred_cs, nullptr, 0);
               ctx->Dispatch((sdesc.Width + 7) / 8, (sdesc.Height + 7) / 8, 1);
               pred_ok = true;
            }
         }

         ID3D11UnorderedAccessView* null_uavs[4] = {};
         ID3D11ShaderResourceView* null_srvs[2] = {};
         ctx->CSSetUnorderedAccessViews(0, 4, null_uavs, nullptr);
         ctx->CSSetShaderResources(0, 2, null_srvs);
         cs_state.Restore(ctx);
      }

      ID3D11ShaderResourceView* aa_result_srv = scene_src_srv;
      bool aa_result_is_linear = false;

      const bool sr_ran = RunSuperResolution(device, ctx, device_data, gd, sdesc.Width, sdesc.Height);
      if (sr_ran && gd.sr_output_srv)
      {
         aa_result_srv = gd.sr_output_srv.get();
         aa_result_is_linear = true;
         if (g_rcas_sharpness > 0.001f && PrepareRCAS(device, device_data) && gd.rtv_smaa_out && gd.srv_smaa_out)
         {
            DrawRCAS(ctx, device_data, aa_result_srv, gd.rtv_smaa_out.get(), g_rcas_sharpness);
            aa_result_srv = gd.srv_smaa_out.get();
         }
      }
      else if (g_smaa_enable && gd.rtv_smaa_out && gd.srv_smaa_out && gd.srv_linear)
      {
         const float pred_scale = pred_ok ? 2.0f : 1.0f;
         if (gd.smaa_metrics_pred_scale != pred_scale || !gd.cb_smaa_metrics)
         {
            const float metrics[8] = {
               1.f / float(sdesc.Width), 1.f / float(sdesc.Height), float(sdesc.Width), float(sdesc.Height),
               pred_scale, 0.f, 0.f, 0.f
            };
            if (PatchedDraws::WriteDynamicConstants(device, ctx, std::addressof(gd.cb_smaa_metrics), metrics, sizeof(metrics)))
               gd.smaa_metrics_pred_scale = pred_scale;
         }

         if (gd.cb_smaa_metrics)
         {
            DrawSMAA(device, ctx, device_data, gd.rtv_smaa_out.get(), gd.srv_linear.get(), scene_src_srv,
               pred_ok ? gd.srv_pred.get() : nullptr, gd.cb_smaa_metrics.get());
            aa_result_srv = gd.srv_smaa_out.get();
            aa_result_is_linear = false;

            if (g_rcas_sharpness > 0.001f && PrepareRCAS(device, device_data))
            {
               DrawRCAS(ctx, device_data, aa_result_srv, gd.scene_rtv.get(), g_rcas_sharpness);
               if (!g_hdr_grade_enable || !g_luma_bloom_enable)
               {
                  gfx_state.Restore(ctx);
                  return;
               }
               ctx->OMSetRenderTargets(0, nullptr, nullptr);
               if (gd.scene_color_srv)
               {
                  aa_result_srv = gd.scene_color_srv.get();
               }
               else
               {
                  ctx->CopyResource(gd.tex_snapshot.get(), gd.scene_color.get());
                  aa_result_srv = gd.srv_snapshot.get();
               }
            }
         }
      }

      gd.srv_luma_bloom.reset();
      if (g_hdr_grade_enable && g_luma_bloom_enable && cb_luma_global_settings.GameSettings.BloomIntensity > 0.001f)
      {
         ID3D11ShaderResourceView* bloom_src = aa_result_is_linear ? aa_result_srv : gd.srv_linear.get();
         if (bloom_src)
         {
            SetLumaConstantBuffers(ctx, cmd_list_data, device_data, reshade::api::shader_stage::pixel, LumaConstantBufferType::LumaSettings);
            if (luma_settings_cbuffer_index < D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT)
            {
               ID3D11Buffer* settings_cb = device_data.luma_global_settings.get();
               ctx->PSSetConstantBuffers(luma_settings_cbuffer_index, 1, &settings_cb);
            }
            com_ptr<ID3D11ShaderResourceView> srv_karis;
            DrawKarisAverage(device, ctx, device_data, bloom_src, &srv_karis);
            if (srv_karis)
               DrawBloom(device, ctx, device_data, srv_karis.get(), kBloomNMips, kBloomSigmas, &gd.srv_luma_bloom);
         }
      }

      // If reading scene_color_srv while writing to scene_rtv, snapshot first so D3D11 doesn't reject SRV+RTV hazard.
      if (aa_result_srv == gd.scene_color_srv.get() && (g_hdr_grade_enable && g_luma_bloom_enable && gd.srv_luma_bloom))
      {
         ctx->OMSetRenderTargets(0, nullptr, nullptr);
         ctx->CopyResource(gd.tex_snapshot.get(), gd.scene_color.get());
         aa_result_srv = gd.srv_snapshot.get();
      }

      auto* const copy_vs = FindNativeShader(device_data.native_vertex_shaders, CompileTimeStringHash("Copy VS"));
      auto* const grade_ps = FindNativeShader(device_data.native_pixel_shaders, kHDRGradePSName);
      auto* const copy_ps = FindNativeShader(device_data.native_pixel_shaders, CompileTimeStringHash("Copy PS"));

      if (copy_vs && grade_ps && (aa_result_is_linear || (g_hdr_grade_enable && g_luma_bloom_enable && gd.srv_luma_bloom)))
      {
         const float mode_data[4] = { aa_result_is_linear ? 1.f : 0.f, 0.f, 0.f, 0.f };
         PatchedDraws::WriteDynamicConstants(device, ctx, std::addressof(gd.cb_grade_mode), mode_data, sizeof(mode_data));

         SetLumaConstantBuffers(ctx, cmd_list_data, device_data, reshade::api::shader_stage::pixel, LumaConstantBufferType::LumaSettings);
         ID3D11Buffer* mode_cb = gd.cb_grade_mode.get();
         ID3D11Buffer* settings_cb = device_data.luma_global_settings.get();
         ctx->PSSetConstantBuffers(0, 1, &mode_cb);
         if (luma_settings_cbuffer_index < D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT)
            ctx->PSSetConstantBuffers(luma_settings_cbuffer_index, 1, &settings_cb);

         ID3D11ShaderResourceView* srvs[2] = { aa_result_srv, gd.srv_luma_bloom.get() };
         ID3D11SamplerState* smp = device_data.sampler_state_linear.get();
         ctx->PSSetShaderResources(0, 2, srvs);
         ctx->PSSetSamplers(0, 1, &smp);

         DrawCustomPixelShader(ctx, device_data.default_depth_stencil_state.get(), device_data.default_blend_state.get(), nullptr,
            copy_vs, grade_ps, aa_result_srv, gd.scene_rtv.get(), sdesc.Width, sdesc.Height, false);

         ID3D11ShaderResourceView* null_srvs[2] = {};
         ctx->PSSetShaderResources(0, 2, null_srvs);
         device_data.has_drawn_main_post_processing = true;
      }
      else if (aa_result_srv != scene_src_srv && aa_result_srv != gd.srv_snapshot.get() && copy_vs && copy_ps)
      {
         DrawCustomPixelShader(ctx, device_data.default_depth_stencil_state.get(), device_data.default_blend_state.get(), nullptr,
            copy_vs, copy_ps, aa_result_srv, gd.scene_rtv.get(), sdesc.Width, sdesc.Height, false);
         device_data.has_drawn_main_post_processing = true;
      }

      if ((gd.diag_frames++ % 600) == 0)
      {
         reshade::log::message(reshade::log::level::info,
            std::format("[BiA] scene_draws={} mv_draws={} jitter_draws={} depth_srv={} sr_ran={} trigger={} fmt={}",
               gd.scene_draw_count, gd.mv_draw_count, gd.jitter_draw_count, gd.scene_depth_srv ? 1 : 0, sr_ran ? 1 : 0, trigger_reason, uint32_t(sdesc.Format)).c_str());
      }

      gfx_state.Restore(ctx);
   }

public:
   static void UnregisterEvents()
   {
      reshade::unregister_event<reshade::addon_event::create_resource>(OnCreateDepthResource);
      reshade::unregister_event<reshade::addon_event::init_resource>(OnInitDepthResource);
      reshade::unregister_event<reshade::addon_event::destroy_resource>(OnDestroyDepthResource);
      reshade::unregister_event<reshade::addon_event::create_resource_view>(OnCreateDepthResourceView);
      reshade::unregister_event<reshade::addon_event::map_buffer_region>(OnMapBufferRegion);
      reshade::unregister_event<reshade::addon_event::unmap_buffer_region>(OnUnmapBufferRegion);
      reshade::unregister_event<reshade::addon_event::update_buffer_region>(OnUpdateBufferRegion);
      reshade::unregister_event<reshade::addon_event::create_pipeline>(PatchedDraws::OnCreateBlendState<kMvTargetSlot, kMvReactiveSlot>);
      reshade::unregister_event<reshade::addon_event::bind_pipeline>(PatchedDraws::OnBindPipeline<GetBoundStates>);
      reshade::unregister_event<reshade::addon_event::push_descriptors>(PatchedDraws::OnPushConstantBuffers<GetBoundStates>);
      reshade::unregister_event<reshade::addon_event::bind_vertex_buffers>(PatchedDraws::OnBindVertexBuffers<GetBoundStates>);
      reshade::unregister_event<reshade::addon_event::bind_index_buffer>(PatchedDraws::OnBindIndexBuffer<GetBoundStates>);
      reshade::unregister_event<reshade::addon_event::bind_render_targets_and_depth_stencil>(OnBindRenderTargetsAndDepthStencil);
      reshade::unregister_event<reshade::addon_event::reshade_open_overlay>(OnOpenOverlay);
   }

   void OnInit(bool) override
   {
      static bool initialized = false;
      if (std::exchange(initialized, true))
         return;

      // sRGB decode (no 2.2 shadow crush in dark night scenes) + raw UI (HDR expansion runs in DisplayComposition).
      GetShaderDefineData(POST_PROCESS_SPACE_TYPE_HASH).SetDefaultValue('0');
      GetShaderDefineData(EARLY_DISPLAY_ENCODING_HASH).SetDefaultValue('0');
      GetShaderDefineData(VANILLA_ENCODING_TYPE_HASH).SetDefaultValue('0');
      GetShaderDefineData(GAMMA_CORRECTION_TYPE_HASH).SetDefaultValue('0');
      GetShaderDefineData(GAMUT_MAPPING_TYPE_HASH).SetDefaultValue('1');
      GetShaderDefineData(UI_DRAW_TYPE_HASH).SetDefaultValue('0');

      use_os_reference_white_level = false;

      sr_game_tooltip = "DLSS, FSR 4, FSR 3 and XeSS run in Luma-Upscaler.exe next to bia.exe.\n";

      native_shaders_definitions.emplace(kDepthEdgesCSName,
         ShaderDefinition("Luma_BiA_DepthEdges", reshade::api::pipeline_subobject_type::compute_shader));
      native_shaders_definitions.emplace(kSMAALinearizeCSName,
         ShaderDefinition("Luma_BiA_SMAALinearize", reshade::api::pipeline_subobject_type::compute_shader));
      native_shaders_definitions.emplace(kMotionVectorFillCSName,
         ShaderDefinition("Luma_BiA_MotionVectorFill", reshade::api::pipeline_subobject_type::compute_shader));
      native_shaders_definitions.emplace(kHDRGradePSName,
         ShaderDefinition("Luma_BiA_HDRGrade", reshade::api::pipeline_subobject_type::pixel_shader));

      reshade::register_event<reshade::addon_event::create_resource>(OnCreateDepthResource);
      reshade::register_event<reshade::addon_event::init_resource>(OnInitDepthResource);
      reshade::register_event<reshade::addon_event::destroy_resource>(OnDestroyDepthResource);
      reshade::register_event<reshade::addon_event::create_resource_view>(OnCreateDepthResourceView);
      reshade::register_event<reshade::addon_event::map_buffer_region>(OnMapBufferRegion);
      reshade::register_event<reshade::addon_event::unmap_buffer_region>(OnUnmapBufferRegion);
      reshade::register_event<reshade::addon_event::update_buffer_region>(OnUpdateBufferRegion);
      reshade::register_event<reshade::addon_event::create_pipeline>(PatchedDraws::OnCreateBlendState<kMvTargetSlot, kMvReactiveSlot>);
      reshade::register_event<reshade::addon_event::bind_pipeline>(PatchedDraws::OnBindPipeline<GetBoundStates>);
      reshade::register_event<reshade::addon_event::push_descriptors>(PatchedDraws::OnPushConstantBuffers<GetBoundStates>);
      reshade::register_event<reshade::addon_event::bind_vertex_buffers>(PatchedDraws::OnBindVertexBuffers<GetBoundStates>);
      reshade::register_event<reshade::addon_event::bind_index_buffer>(PatchedDraws::OnBindIndexBuffer<GetBoundStates>);
      reshade::register_event<reshade::addon_event::bind_render_targets_and_depth_stencil>(OnBindRenderTargetsAndDepthStencil);
      reshade::register_event<reshade::addon_event::reshade_open_overlay>(OnOpenOverlay);

      luma_settings_cbuffer_index = 13;
      luma_data_cbuffer_index = 12;

      default_luma_global_game_settings.Exposure = 1.0f;
      default_luma_global_game_settings.Contrast = 1.0f;
      default_luma_global_game_settings.Saturation = 1.0f;
      default_luma_global_game_settings.HDRBoost = 0.75f;
      default_luma_global_game_settings.HDRShoulderPow = 2.5f;
      default_luma_global_game_settings.BloomIntensity = 0.30f;
      default_luma_global_game_settings.BloomThreshold = 0.85f;
      default_luma_global_game_settings.LumaBloomEnable = 1.0f;
      default_luma_global_game_settings.Dithering = 1.0f;
      cb_luma_global_settings.GameSettings = default_luma_global_game_settings;
   }

   void OnCreateDevice(ID3D11Device*, DeviceData& device_data) override
   {
      device_data.game = new BrothersInArmsDeviceData();
   }

   void CleanExtraSRResources(DeviceData& device_data) override
   {
      if (device_data.game)
         GetGameDeviceData(device_data).release_sr_resources = true;
   }

   void OnDestroyDeviceData(DeviceData& device_data) override
   {
      BiARawInput::Shutdown(true);
      delete static_cast<BrothersInArmsDeviceData*>(device_data.game);
      device_data.game = nullptr;
   }

   DrawOrDispatchOverrideType OnDrawOrDispatch(ID3D11Device* native_device, ID3D11DeviceContext* native_device_context,
      CommandListData& cmd_list_data, DeviceData& device_data, reshade::api::shader_stage stages,
      const ShaderHashesList<OneShaderPerPipeline>& original_shader_hashes, bool is_custom_pass, bool&,
      std::function<void()>* original_draw_dispatch_func) override
   {
      if (is_custom_pass || native_device_context->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE)
         return DrawOrDispatchOverrideType::None;
      if ((stages & reshade::api::shader_stage::vertex) != reshade::api::shader_stage::vertex)
         return DrawOrDispatchOverrideType::None;

      auto& gd = GetGameDeviceData(device_data);

      // Fast path: use tracked game RTVs/DSV (zero COM AddRef/Release per draw).
      com_ptr<ID3D11RenderTargetView> fallback_rtvs[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT];
      com_ptr<ID3D11DepthStencilView> fallback_dsv;
      ID3D11RenderTargetView* rtvs_raw[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT];
      ID3D11RenderTargetView* const* rtvs = gd.tracked_rtvs;
      ID3D11DepthStencilView* dsv = gd.tracked_dsv;
      if (!gd.rtvs_tracked)
      {
         native_device_context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, &fallback_rtvs[0], &fallback_dsv);
         for (UINT i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; i++)
            rtvs_raw[i] = fallback_rtvs[i].get();
         rtvs = rtvs_raw;
         dsv = fallback_dsv.get();
      }

      // Finalize 3D scene ONLY when transitioning cleanly out of 3D geometry (no DSV bound = 2D HUD, or post-process sampling scene).
      if (gd.scene_open && !gd.scene_finalized && gd.scene_draw_count >= kMinSceneDrawsToFinalize)
      {
         const char* trigger = nullptr;
         if (rtvs[0] == gd.scene_rtv.get())
         {
            // While scene_rtv is bound as RTV0, D3D11 forbids binding scene_color as a PS SRV — no PSGetShaderResources needed.
            if (!dsv)
               trigger = "no_dsv";
         }
         else if (!dsv || !gd.bound_states.DepthTested(native_device_context))
         {
            // Only fullscreen / non-depth-tested post-process passes sample scene_color; skip shadow/cubemap 3D passes.
            com_ptr<ID3D11ShaderResourceView> ps_srvs[4];
            native_device_context->PSGetShaderResources(0, 4, &ps_srvs[0]);
            for (auto& srv : ps_srvs)
            {
               if (!srv)
                  continue;
               com_ptr<ID3D11Resource> res;
               srv->GetResource(&res);
               if (res && res == gd.scene_color)
               {
                  trigger = "srv_read";
                  break;
               }
            }
         }

         if (trigger)
         {
            FinalizeSceneBeforeHUD(native_device, native_device_context, cmd_list_data, device_data, trigger, rtvs, dsv);
            return DrawOrDispatchOverrideType::None;
         }
      }

      if (!gd.scene_open && !gd.scene_finalized && rtvs[0] && dsv && gd.bound_states.DepthTested(native_device_context))
      {
         OpenScene(native_device, native_device_context, device_data, rtvs[0], dsv);
      }

      if (gd.scene_open && !gd.scene_finalized)
      {
         if (gd.sr_active && original_draw_dispatch_func && *original_draw_dispatch_func)
         {
            if (DrawWithMotionVectors(native_device, native_device_context, cmd_list_data, device_data, original_shader_hashes, *original_draw_dispatch_func, rtvs, dsv) ||
                DrawWithJitter(native_device, native_device_context, cmd_list_data, device_data, original_shader_hashes, *original_draw_dispatch_func, rtvs, dsv))
               return DrawOrDispatchOverrideType::Replaced;
         }
         else if (rtvs[0] == gd.scene_rtv.get() && dsv && gd.bound_states.DepthTested(native_device_context))
         {
            gd.scene_draw_count++;
         }
      }

      // Non-MV / non-jitter draw: flush extra MV/reactive RTV and patched shaders before letting the game draw.
      FlushMVExtraRTV(native_device_context, gd, rtvs, dsv);
      PatchedDraws::RestoreGameShader(native_device_context, &gd.mv_bound_vs);
      PatchedDraws::RestoreGameShader(native_device_context, &gd.mv_bound_ps);
      return DrawOrDispatchOverrideType::None;
   }

   void OnPresent(ID3D11Device* native_device, DeviceData& device_data) override
   {
      BiARawInput::EnsureInstalled();
      auto& gd = GetGameDeviceData(device_data);

      if (gd.scene_open && !gd.scene_finalized && gd.scene_draw_count >= 4)
      {
         com_ptr<ID3D11DeviceContext> ctx;
         native_device->GetImmediateContext(&ctx);
         if (ctx)
         {
            CommandListData dummy_cmd = {};
            dummy_cmd.is_primary = true;
            FinalizeSceneBeforeHUD(native_device, ctx.get(), dummy_cmd, device_data, "present", gd.rtvs_tracked ? gd.tracked_rtvs : nullptr, gd.tracked_dsv);
         }
      }

      const bool next_sr_active = IsSRActive(device_data);
      const bool prev_sr_active = gd.sr_active.exchange(next_sr_active);
      if (next_sr_active && !prev_sr_active)
         gd.mv_constants.Restart();

      if (gd.release_sr_resources.exchange(false) && !next_sr_active)
      {
         gd.sr_output_srv.reset();
         {
            const std::unique_lock lock(gd.mv_mutex);
            gd.ReleaseMotionVectorTargets();
            gd.mv_objects.Reset();
            gd.mv_fill_cb.reset();
            gd.mv_jitter_buffer.reset();
            gd.mv_previous_constants = {};
         }
         const std::lock_guard lock(gd.mv_constants_mutex);
         gd.mv_constants.ReleasePool();
      }
      {
         const std::lock_guard lock(gd.mv_constants_mutex);
         gd.mv_constants.TrimPool(next_sr_active);
      }

      // Always release per-frame game resource refs so ResizeBuffers never fails with E_ACCESSDENIED (0x80070005).
      gd.scene_open = false;
      gd.scene_finalized = false;
      gd.scene_draw_count = 0;
      gd.mv_draw_count = 0;
      gd.jitter_draw_count = 0;
      gd.mv_extra_rtv_state = 0;
      gd.mv_bound_rtv0 = nullptr;
      gd.mv_bound_dsv = nullptr;
      gd.mv_rejected_rtv = nullptr;
      gd.mv_jitter_bound = false;
      gd.mv_last_cb = nullptr;
      gd.mv_last_cb_entry = nullptr;
      gd.scene_color.reset();
      gd.scene_rtv.reset();
      gd.scene_color_srv.reset();
      gd.scene_depth.reset();
      gd.scene_depth_srv.reset();
      gd.mv_frame_ended = true;

      if (!custom_texture_mip_lod_bias_offset)
      {
         std::shared_lock shared_lock_samplers(s_mutex_samplers);
         device_data.texture_mip_lod_bias_offset = (next_sr_active ? SR::GetMipLODBias(device_data.sr_type, device_data.output_resolution.y, device_data.output_resolution.y) : 0.f);
      }
   }

   void LoadConfigs() override
   {
      reshade::get_config_value(nullptr, NAME, "SMAAEnable", g_smaa_enable);
      reshade::get_config_value(nullptr, NAME, "SMAAPredication", g_smaa_predication);
      reshade::get_config_value(nullptr, NAME, "SMAAPredicationTolerance", g_smaa_pred_tolerance);
      reshade::get_config_value(nullptr, NAME, "RCASSharpness", g_rcas_sharpness);
      reshade::get_config_value(nullptr, NAME, "HDRGradeEnable", g_hdr_grade_enable);
      reshade::get_config_value(nullptr, NAME, "LumaBloomEnable", g_luma_bloom_enable);
      reshade::get_config_value(nullptr, NAME, "RawMouseInput", g_raw_mouse_enable);
      reshade::get_config_value(nullptr, NAME, "RawMouseSensitivityScale", g_raw_mouse_sens);
      BiARawInput::g_enabled.store(g_raw_mouse_enable, std::memory_order_relaxed);
      BiARawInput::g_sens_scale.store(g_raw_mouse_sens, std::memory_order_relaxed);

      auto& gs = cb_luma_global_settings.GameSettings;
      reshade::get_config_value(nullptr, NAME, "Exposure", gs.Exposure);
      reshade::get_config_value(nullptr, NAME, "Contrast", gs.Contrast);
      reshade::get_config_value(nullptr, NAME, "Saturation", gs.Saturation);
      reshade::get_config_value(nullptr, NAME, "HDRBoost", gs.HDRBoost);
      reshade::get_config_value(nullptr, NAME, "HDRShoulderPow", gs.HDRShoulderPow);
      reshade::get_config_value(nullptr, NAME, "BloomIntensity", gs.BloomIntensity);
      reshade::get_config_value(nullptr, NAME, "BloomThreshold", gs.BloomThreshold);
      reshade::get_config_value(nullptr, NAME, "Dithering", gs.Dithering);
      gs.LumaBloomEnable = g_luma_bloom_enable ? 1.f : 0.f;
   }

   void DrawImGuiSettings(DeviceData& device_data) override
   {
      auto& gs = cb_luma_global_settings.GameSettings;
      const auto& def = default_luma_global_game_settings;

      ImGui::SeparatorText("Anti-Aliasing & Sharpening");
      if (ImGui::Checkbox("SMAA Ultra (Fallback when SR is Off)", &g_smaa_enable))
         reshade::set_config_value(nullptr, NAME, "SMAAEnable", g_smaa_enable);
      if (ImGui::Checkbox("SMAA Hardware Depth Predication", &g_smaa_predication))
         reshade::set_config_value(nullptr, NAME, "SMAAPredication", g_smaa_predication);
      ImGui::SliderFloat("RCAS Sharpness", &g_rcas_sharpness, 0.f, 1.f);
      if (ImGui::IsItemDeactivatedAfterEdit())
         reshade::set_config_value(nullptr, NAME, "RCASSharpness", g_rcas_sharpness);

      ImGui::SeparatorText("HDR Grading & AutoHDR Expansion");
      if (ImGui::SliderFloat("HDR Highlight Expansion", &gs.HDRBoost, 0.f, 1.f))
         device_data.cb_luma_global_settings_dirty = true;
      if (ImGui::IsItemDeactivatedAfterEdit())
         reshade::set_config_value(nullptr, NAME, "HDRBoost", gs.HDRBoost);
      if (DrawResetButton<float, false>(gs.HDRBoost, def.HDRBoost, "HDRBoost"))
      {
         device_data.cb_luma_global_settings_dirty = true;
         reshade::set_config_value(nullptr, NAME, "HDRBoost", gs.HDRBoost);
      }

      if (ImGui::SliderFloat("HDR Shoulder Curve", &gs.HDRShoulderPow, 1.5f, 4.0f))
         device_data.cb_luma_global_settings_dirty = true;
      if (ImGui::IsItemDeactivatedAfterEdit())
         reshade::set_config_value(nullptr, NAME, "HDRShoulderPow", gs.HDRShoulderPow);

      if (ImGui::SliderFloat("Exposure", &gs.Exposure, 0.25f, 2.0f))
         device_data.cb_luma_global_settings_dirty = true;
      if (ImGui::IsItemDeactivatedAfterEdit())
         reshade::set_config_value(nullptr, NAME, "Exposure", gs.Exposure);

      if (ImGui::SliderFloat("Contrast", &gs.Contrast, 0.5f, 1.5f))
         device_data.cb_luma_global_settings_dirty = true;
      if (ImGui::IsItemDeactivatedAfterEdit())
         reshade::set_config_value(nullptr, NAME, "Contrast", gs.Contrast);

      if (ImGui::SliderFloat("Saturation", &gs.Saturation, 0.5f, 1.5f))
         device_data.cb_luma_global_settings_dirty = true;
      if (ImGui::IsItemDeactivatedAfterEdit())
         reshade::set_config_value(nullptr, NAME, "Saturation", gs.Saturation);

      ImGui::SeparatorText("Luma HDR Bloom");
      if (ImGui::Checkbox("Enable Luma HDR Pyramidal Bloom", &g_luma_bloom_enable))
      {
         gs.LumaBloomEnable = g_luma_bloom_enable ? 1.f : 0.f;
         device_data.cb_luma_global_settings_dirty = true;
         reshade::set_config_value(nullptr, NAME, "LumaBloomEnable", g_luma_bloom_enable);
      }
      ImGui::BeginDisabled(!g_luma_bloom_enable);
      if (ImGui::SliderFloat("Bloom Intensity", &gs.BloomIntensity, 0.f, 2.f))
         device_data.cb_luma_global_settings_dirty = true;
      if (ImGui::IsItemDeactivatedAfterEdit())
         reshade::set_config_value(nullptr, NAME, "BloomIntensity", gs.BloomIntensity);

      if (ImGui::SliderFloat("Bloom Threshold", &gs.BloomThreshold, 0.2f, 2.0f))
         device_data.cb_luma_global_settings_dirty = true;
      if (ImGui::IsItemDeactivatedAfterEdit())
         reshade::set_config_value(nullptr, NAME, "BloomThreshold", gs.BloomThreshold);
      ImGui::EndDisabled();

      ImGui::SeparatorText("Mouse Input (Native 1:1 Raw Input)");
      if (ImGui::Checkbox("Enable Native 1:1 Raw Input (WM_INPUT)", &g_raw_mouse_enable))
      {
         BiARawInput::g_enabled.store(g_raw_mouse_enable, std::memory_order_relaxed);
         reshade::set_config_value(nullptr, NAME, "RawMouseInput", g_raw_mouse_enable);
      }
      ImGui::BeginDisabled(!g_raw_mouse_enable);
      if (ImGui::SliderFloat("Raw Input Sensitivity Scale", &g_raw_mouse_sens, 0.1f, 3.0f, "%.2fx"))
         BiARawInput::g_sens_scale.store(g_raw_mouse_sens, std::memory_order_relaxed);
      if (ImGui::IsItemDeactivatedAfterEdit())
         reshade::set_config_value(nullptr, NAME, "RawMouseSensitivityScale", g_raw_mouse_sens);
      if (DrawResetButton<float, false>(g_raw_mouse_sens, 1.0f, "RawMouseSens"))
      {
         BiARawInput::g_sens_scale.store(g_raw_mouse_sens, std::memory_order_relaxed);
         reshade::set_config_value(nullptr, NAME, "RawMouseSensitivityScale", g_raw_mouse_sens);
      }
      ImGui::EndDisabled();
      ImGui::TextDisabled("Raw Input Status: %s",
         !g_raw_mouse_enable ? "Disabled (Legacy DirectInput8)" :
         (BiARawInput::IsActive() ? "Active (1:1 WM_INPUT -> WinDrv::Mouse)" : "Waiting for WinDrv::Mouse..."));
   }

   void PrintImGuiAbout() override
   {
      ImGui::PushTextWrapPos(0.f);
      ImGui::Text(
         "Custom Luma Mod v2.2 for Brothers in Arms: Road to Hill 30 (UE2, DX9 -> DX11 via dgVoodoo2).\n"
         "Native scRGB HDR via DisplayComposition, 1:1 WM_INPUT Raw Mouse Input, zero-copy scene linearization,\n"
         "Luma HDR bloom, 16x AF, SMAA Ultra + RCAS, and DLSS / FSR 4 / FSR 3 / XeSS.");
      ImGui::PopTextWrapPos();
   }
};

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved)
{
   if (ul_reason_for_call == DLL_PROCESS_ATTACH)
   {
      Globals::SetGlobals(PROJECT_NAME, "Brothers in Arms: Road to Hill 30 Luma HDR + SR + RawInput Mod v2.2");
      Globals::VERSION = 2;

      // Upgrade ONLY the DXGI swapchain to 16-bit scRGB HDR; keep internal D3D9 ps_1_1 / oFog render targets
      // as R8G8B8A8_UNORM so hardware [0,1] clamping prevents black-fog & alpha-inversion artifacts.
      swapchain_format_upgrade_type = TextureFormatUpgradesType::AllowedEnabled;
      swapchain_upgrade_type = SwapchainUpgradeType::scRGB;
      texture_format_upgrades_type = TextureFormatUpgradesType::None;
      enable_indirect_texture_format_upgrades = false;

      // Force 16x Anisotropic Filtering on all upgraded texture samplers.
      enable_samplers_upgrade = true;
      samplers_upgrade_mode = 4;

      game = new BrothersInArms();
   }
   else if (ul_reason_for_call == DLL_PROCESS_DETACH)
   {
      BiARawInput::Shutdown(false);
      BrothersInArms::UnregisterEvents();
   }

   CoreMain(hModule, ul_reason_for_call, lpReserved);
   return TRUE;
}
