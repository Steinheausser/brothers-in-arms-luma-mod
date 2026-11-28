#pragma once

// Brothers in Arms: Road to Hill 30 — Native 1:1 Windows Raw Input (WM_INPUT) proxy for WinDrv!UWindowsViewport::Mouse.
//
// Replaces legacy DirectInput8 mouse X/Y axis polling with true, unaccelerated, DPI-independent HID counts from
// RegisterRawInputDevices (HID_USAGE_PAGE_GENERIC / HID_USAGE_GENERIC_MOUSE) on a dedicated message-only thread,
// coalesced cleanly into at most one X and one Y event per frame while preserving DirectInput8 buttons, scroll wheel,
// Alt-Tab unacquire behavior, and ReShade overlay input suppression.

#ifndef DIRECTINPUT_VERSION
#define DIRECTINPUT_VERSION 0x0800
#endif
#include <dinput.h>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <format>
#include <include/reshade.hpp>

namespace BiARawInput
{
   static_assert(sizeof(DIDEVICEOBJECTDATA) == 20, "Expected 32-bit DIDEVICEOBJECTDATA size (20 bytes)");

   inline std::atomic<bool> g_enabled{ true };
   inline std::atomic<float> g_sens_scale{ 1.0f };
   inline std::atomic<bool> g_overlay_open{ false };
   inline std::atomic<LONG> g_accum_dx{ 0 };
   inline std::atomic<LONG> g_accum_dy{ 0 };
   inline std::atomic<uint64_t> g_packets_received{ 0 };

   namespace detail
   {
      constexpr DWORD kOfsX = 0; // DIMOFS_X
      constexpr DWORD kOfsY = 4; // DIMOFS_Y
      constexpr wchar_t kSinkClassName[] = L"BiA_Luma_RawInputSink";

      inline HANDLE g_thread = nullptr;
      inline DWORD g_thread_id = 0;
      inline HWND g_sink_hwnd = nullptr;
      inline std::atomic<bool> g_thread_started{ false };
      inline std::atomic<bool> g_hook_installed{ false };

      inline bool IsProcessForeground()
      {
         HWND fg = GetForegroundWindow();
         if (!fg)
            return false;
         DWORD fg_pid = 0;
         GetWindowThreadProcessId(fg, &fg_pid);
         return fg_pid == GetCurrentProcessId();
      }

      inline void ClearAccumulators()
      {
         g_accum_dx.store(0, std::memory_order_relaxed);
         g_accum_dy.store(0, std::memory_order_relaxed);
      }

      LRESULT CALLBACK RawInputSinkWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
      {
         if (msg == WM_INPUT)
         {
            UINT size = 0;
            if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER)) == 0 &&
                size >= sizeof(RAWINPUTHEADER) && size <= 256)
            {
               alignas(8) uint8_t buf[256];
               if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, buf, &size, sizeof(RAWINPUTHEADER)) == size)
               {
                  const auto* raw = reinterpret_cast<const RAWINPUT*>(buf);
                  if (raw->header.dwType == RIM_TYPEMOUSE && (raw->data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE) == 0)
                  {
                     const LONG dx = raw->data.mouse.lLastX;
                     const LONG dy = raw->data.mouse.lLastY;
                     if (dx != 0)
                        g_accum_dx.fetch_add(dx, std::memory_order_relaxed);
                     if (dy != 0)
                        g_accum_dy.fetch_add(dy, std::memory_order_relaxed);
                     if (dx != 0 || dy != 0)
                        g_packets_received.fetch_add(1, std::memory_order_relaxed);
                  }
               }
            }
            return 0;
         }
         return DefWindowProcW(hwnd, msg, wParam, lParam);
      }

      DWORD WINAPI RawInputThreadProc(LPVOID)
      {
         HINSTANCE hInst = GetModuleHandleW(nullptr);
         WNDCLASSEXW wc = {};
         wc.cbSize = sizeof(wc);
         wc.lpfnWndProc = RawInputSinkWndProc;
         wc.hInstance = hInst;
         wc.lpszClassName = kSinkClassName;
         RegisterClassExW(&wc);

         HWND hwnd = CreateWindowExW(0, kSinkClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, hInst, nullptr);
         if (!hwnd)
         {
            reshade::log::message(reshade::log::level::warning, "[BiA RawInput] Failed to create message-only WM_INPUT window");
            UnregisterClassW(kSinkClassName, hInst);
            return 1;
         }
         g_sink_hwnd = hwnd;

         RAWINPUTDEVICE rid = {};
         rid.usUsagePage = 0x01; // HID_USAGE_PAGE_GENERIC
         rid.usUsage = 0x02;     // HID_USAGE_GENERIC_MOUSE
         rid.dwFlags = RIDEV_INPUTSINK;
         rid.hwndTarget = hwnd;

         if (!RegisterRawInputDevices(&rid, 1, sizeof(rid)))
         {
            reshade::log::message(reshade::log::level::warning,
               std::format("[BiA RawInput] RegisterRawInputDevices failed (error {})", GetLastError()).c_str());
            DestroyWindow(hwnd);
            g_sink_hwnd = nullptr;
            UnregisterClassW(kSinkClassName, hInst);
            return 1;
         }

         reshade::log::message(reshade::log::level::info, "[BiA RawInput] Started 1:1 WM_INPUT HID mouse thread");

         MSG msg = {};
         while (GetMessageW(&msg, nullptr, 0, 0) > 0)
         {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
         }

         rid.dwFlags = RIDEV_REMOVE;
         rid.hwndTarget = nullptr;
         RegisterRawInputDevices(&rid, 1, sizeof(rid));
         DestroyWindow(hwnd);
         g_sink_hwnd = nullptr;
         UnregisterClassW(kSinkClassName, hInst);
         return 0;
      }

      class RawInputMouseProxy final : public IDirectInputDevice8W
      {
      public:
         IDirectInputDevice8W* m_real = nullptr;
         bool m_acquired = true; // WinDrv typically already called Acquire() before our first OnPresent wrap.
         LONG m_pending_dy = 0;
         float m_frac_x = 0.f;
         float m_frac_y = 0.f;
         DWORD m_seq = 1;

         explicit RawInputMouseProxy(IDirectInputDevice8W* real) : m_real(real) {}

         // ---- IUnknown ----
         HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, LPVOID* ppvObj) override
         {
            return m_real->QueryInterface(riid, ppvObj);
         }
         ULONG STDMETHODCALLTYPE AddRef() override
         {
            return m_real->AddRef();
         }
         ULONG STDMETHODCALLTYPE Release() override;

         // ---- IDirectInputDevice8W ----
         HRESULT STDMETHODCALLTYPE GetCapabilities(LPDIDEVCAPS p) override { return m_real->GetCapabilities(p); }
         HRESULT STDMETHODCALLTYPE EnumObjects(LPDIENUMDEVICEOBJECTSCALLBACKW cb, LPVOID ref, DWORD fl) override { return m_real->EnumObjects(cb, ref, fl); }
         HRESULT STDMETHODCALLTYPE GetProperty(REFGUID g, LPDIPROPHEADER h) override { return m_real->GetProperty(g, h); }
         HRESULT STDMETHODCALLTYPE SetProperty(REFGUID g, LPCDIPROPHEADER h) override { return m_real->SetProperty(g, h); }

         HRESULT STDMETHODCALLTYPE Acquire() override
         {
            const HRESULT hr = m_real->Acquire();
            if (SUCCEEDED(hr))
            {
               m_acquired = true;
               ClearAccumulators();
               m_pending_dy = 0;
               m_frac_x = 0.f;
               m_frac_y = 0.f;
            }
            return hr;
         }

         HRESULT STDMETHODCALLTYPE Unacquire() override
         {
            m_acquired = false;
            ClearAccumulators();
            m_pending_dy = 0;
            m_frac_x = 0.f;
            m_frac_y = 0.f;
            return m_real->Unacquire();
         }

         HRESULT STDMETHODCALLTYPE GetDeviceState(DWORD cbData, LPVOID lpvData) override
         {
            return m_real->GetDeviceState(cbData, lpvData);
         }

         HRESULT STDMETHODCALLTYPE GetDeviceData(DWORD cbObjectData, LPDIDEVICEOBJECTDATA rgdod, LPDWORD pdwInOut, DWORD dwFlags) override
         {
            if (!g_enabled.load(std::memory_order_relaxed))
            {
               ClearAccumulators();
               m_pending_dy = 0;
               return m_real->GetDeviceData(cbObjectData, rgdod, pdwInOut, dwFlags);
            }

            if (!rgdod || !pdwInOut || *pdwInOut == 0 || (dwFlags & DIGDD_PEEK) != 0 || cbObjectData < 16)
            {
               return m_real->GetDeviceData(cbObjectData, rgdod, pdwInOut, dwFlags);
            }

            if (!m_acquired || g_overlay_open.load(std::memory_order_acquire) || !IsProcessForeground())
            {
               ClearAccumulators();
               m_pending_dy = 0;
               m_frac_x = 0.f;
               m_frac_y = 0.f;
               return m_real->GetDeviceData(cbObjectData, rgdod, pdwInOut, dwFlags);
            }

            const DWORD max_out = *pdwInOut;
            auto write_event = [&](DWORD index, DWORD ofs, LONG delta)
            {
               auto* dst = reinterpret_cast<DIDEVICEOBJECTDATA*>(reinterpret_cast<uint8_t*>(rgdod) + index * cbObjectData);
               dst->dwOfs = ofs;
               dst->dwData = static_cast<DWORD>(delta);
               dst->dwTimeStamp = GetTickCount();
               dst->dwSequence = ++m_seq;
               if (cbObjectData >= sizeof(DIDEVICEOBJECTDATA))
                  dst->uAppData = 0;
            };

            // Emit leftover Y delta from the previous single-element WinDrv loop iteration.
            if (m_pending_dy != 0)
            {
               write_event(0, kOfsY, m_pending_dy);
               m_pending_dy = 0;
               *pdwInOut = 1;
               return DI_OK;
            }

            // Drain real DirectInput8 queue, discarding legacy DIMOFS_X / DIMOFS_Y while preserving buttons & scroll wheel.
            for (int guard = 0; guard < 256; guard++)
            {
               DWORD count = max_out;
               const HRESULT hr = m_real->GetDeviceData(cbObjectData, rgdod, &count, dwFlags);
               if (FAILED(hr))
               {
                  if (hr == DIERR_INPUTLOST || hr == DIERR_NOTACQUIRED)
                  {
                     m_acquired = false;
                     ClearAccumulators();
                     m_pending_dy = 0;
                  }
                  *pdwInOut = 0;
                  return hr;
               }
               if (count == 0)
                  break;

               DWORD kept = 0;
               for (DWORD i = 0; i < count; i++)
               {
                  auto* src = reinterpret_cast<DIDEVICEOBJECTDATA*>(reinterpret_cast<uint8_t*>(rgdod) + i * cbObjectData);
                  if (src->dwOfs == kOfsX || src->dwOfs == kOfsY)
                     continue;
                  if (kept != i)
                     std::memcpy(reinterpret_cast<uint8_t*>(rgdod) + kept * cbObjectData, src, cbObjectData);
                  kept++;
               }
               if (kept > 0)
               {
                  *pdwInOut = kept;
                  return DI_OK;
               }
            }

            // Emit coalesced 1:1 WM_INPUT HID deltas.
            const LONG raw_x = g_accum_dx.exchange(0, std::memory_order_acq_rel);
            const LONG raw_y = g_accum_dy.exchange(0, std::memory_order_acq_rel);
            if (raw_x == 0 && raw_y == 0)
            {
               *pdwInOut = 0;
               return DI_OK;
            }

            LONG out_x = raw_x;
            LONG out_y = raw_y;
            const float scale = g_sens_scale.load(std::memory_order_relaxed);
            if (fabsf(scale - 1.0f) > 1e-4f)
            {
               m_frac_x += float(raw_x) * scale;
               m_frac_y += float(raw_y) * scale;
               out_x = static_cast<LONG>(std::trunc(m_frac_x));
               out_y = static_cast<LONG>(std::trunc(m_frac_y));
               m_frac_x -= float(out_x);
               m_frac_y -= float(out_y);
            }

            DWORD written = 0;
            if (out_x != 0 && written < max_out)
            {
               write_event(written++, kOfsX, out_x);
            }
            if (out_y != 0)
            {
               if (written < max_out)
                  write_event(written++, kOfsY, out_y);
               else
                  m_pending_dy = out_y;
            }

            *pdwInOut = written;
            return DI_OK;
         }

         HRESULT STDMETHODCALLTYPE SetDataFormat(LPCDIDATAFORMAT f) override { return m_real->SetDataFormat(f); }
         HRESULT STDMETHODCALLTYPE SetEventNotification(HANDLE h) override { return m_real->SetEventNotification(h); }
         HRESULT STDMETHODCALLTYPE SetCooperativeLevel(HWND hwnd, DWORD fl) override { return m_real->SetCooperativeLevel(hwnd, fl); }
         HRESULT STDMETHODCALLTYPE GetObjectInfo(LPDIDEVICEOBJECTINSTANCEW p, DWORD obj, DWORD how) override { return m_real->GetObjectInfo(p, obj, how); }
         HRESULT STDMETHODCALLTYPE GetDeviceInfo(LPDIDEVICEINSTANCEW p) override { return m_real->GetDeviceInfo(p); }
         HRESULT STDMETHODCALLTYPE RunControlPanel(HWND hwnd, DWORD fl) override { return m_real->RunControlPanel(hwnd, fl); }
         HRESULT STDMETHODCALLTYPE Initialize(HINSTANCE hi, DWORD v, REFGUID g) override { return m_real->Initialize(hi, v, g); }
         HRESULT STDMETHODCALLTYPE CreateEffect(REFGUID g, LPCDIEFFECT e, LPDIRECTINPUTEFFECT* pe, LPUNKNOWN u) override { return m_real->CreateEffect(g, e, pe, u); }
         HRESULT STDMETHODCALLTYPE EnumEffects(LPDIENUMEFFECTSCALLBACKW cb, LPVOID ref, DWORD t) override { return m_real->EnumEffects(cb, ref, t); }
         HRESULT STDMETHODCALLTYPE GetEffectInfo(LPDIEFFECTINFOW p, REFGUID g) override { return m_real->GetEffectInfo(p, g); }
         HRESULT STDMETHODCALLTYPE GetForceFeedbackState(LPDWORD p) override { return m_real->GetForceFeedbackState(p); }
         HRESULT STDMETHODCALLTYPE SendForceFeedbackCommand(DWORD f) override { return m_real->SendForceFeedbackCommand(f); }
         HRESULT STDMETHODCALLTYPE EnumCreatedEffectObjects(LPDIENUMCREATEDEFFECTOBJECTSCALLBACK cb, LPVOID ref, DWORD f) override { return m_real->EnumCreatedEffectObjects(cb, ref, f); }
         HRESULT STDMETHODCALLTYPE Escape(LPDIEFFESCAPE p) override { return m_real->Escape(p); }
         HRESULT STDMETHODCALLTYPE Poll() override { return m_real->Poll(); }
         HRESULT STDMETHODCALLTYPE SendDeviceData(DWORD cb, LPCDIDEVICEOBJECTDATA d, LPDWORD c, DWORD f) override { return m_real->SendDeviceData(cb, d, c, f); }
         HRESULT STDMETHODCALLTYPE EnumEffectsInFile(LPCWSTR s, LPDIENUMEFFECTSINFILECALLBACK cb, LPVOID r, DWORD f) override { return m_real->EnumEffectsInFile(s, cb, r, f); }
         HRESULT STDMETHODCALLTYPE WriteEffectToFile(LPCWSTR s, DWORD n, LPDIFILEEFFECT e, DWORD f) override { return m_real->WriteEffectToFile(s, n, e, f); }
         HRESULT STDMETHODCALLTYPE BuildActionMap(LPDIACTIONFORMATW a, LPCWSTR u, DWORD f) override { return m_real->BuildActionMap(a, u, f); }
         HRESULT STDMETHODCALLTYPE SetActionMap(LPDIACTIONFORMATW a, LPCWSTR u, DWORD f) override { return m_real->SetActionMap(a, u, f); }
         HRESULT STDMETHODCALLTYPE GetImageInfo(LPDIDEVICEIMAGEINFOHEADERW p) override { return m_real->GetImageInfo(p); }
      };

      inline RawInputMouseProxy* g_proxy = nullptr;

      inline ULONG STDMETHODCALLTYPE RawInputMouseProxy::Release()
      {
         IDirectInputDevice8W* real = m_real;
         const ULONG ref = real->Release();
         if (ref == 0)
         {
            if (g_proxy == this)
            {
               g_proxy = nullptr;
               g_hook_installed.store(false, std::memory_order_release);
            }
            delete this;
            return 0;
         }
         return ref;
      }

      inline IDirectInputDevice8W** g_cached_p_mouse = nullptr;

      inline IDirectInputDevice8W** FindWinDrvMouseGlobal()
      {
         if (g_cached_p_mouse)
            return g_cached_p_mouse;
         HMODULE win_drv = GetModuleHandleW(L"WinDrv.dll");
         if (!win_drv)
            return nullptr;
         g_cached_p_mouse = reinterpret_cast<IDirectInputDevice8W**>(GetProcAddress(win_drv, "?Mouse@UWindowsViewport@@2PAUIDirectInputDevice8W@@A"));
         return g_cached_p_mouse;
      }
   } // namespace detail

   inline bool IsActive()
   {
      return g_enabled.load(std::memory_order_relaxed) && detail::g_hook_installed.load(std::memory_order_acquire);
   }

   inline void EnsureInstalled()
   {
      if (!detail::g_thread_started.exchange(true))
      {
         detail::g_thread = CreateThread(nullptr, 0, detail::RawInputThreadProc, nullptr, 0, &detail::g_thread_id);
      }

      IDirectInputDevice8W** p_mouse = detail::FindWinDrvMouseGlobal();
      if (!p_mouse || !*p_mouse || *p_mouse == detail::g_proxy)
         return;

      // WinDrv created (or recreated) its DirectInput8 mouse device — wrap it with our 1:1 WM_INPUT proxy.
      if (detail::g_proxy)
      {
         delete detail::g_proxy;
         detail::g_proxy = nullptr;
      }
      detail::g_proxy = new detail::RawInputMouseProxy(*p_mouse);
      *p_mouse = detail::g_proxy;
      detail::g_hook_installed.store(true, std::memory_order_release);
      reshade::log::message(reshade::log::level::info, "[BiA RawInput] Wrapped WinDrv!UWindowsViewport::Mouse with 1:1 WM_INPUT Raw Input proxy");
   }

   inline void Shutdown(bool wait_for_thread = true)
   {
      if (detail::g_proxy)
      {
         if (IDirectInputDevice8W** p_mouse = detail::FindWinDrvMouseGlobal(); p_mouse && *p_mouse == detail::g_proxy)
         {
            *p_mouse = detail::g_proxy->m_real;
         }
         delete detail::g_proxy;
         detail::g_proxy = nullptr;
         detail::g_hook_installed.store(false, std::memory_order_release);
      }
      detail::g_cached_p_mouse = nullptr;

      if (detail::g_thread)
      {
         if (detail::g_sink_hwnd)
            PostMessageW(detail::g_sink_hwnd, WM_QUIT, 0, 0);
         if (detail::g_thread_id)
            PostThreadMessageW(detail::g_thread_id, WM_QUIT, 0, 0);
         if (wait_for_thread)
            WaitForSingleObject(detail::g_thread, 300);
         CloseHandle(detail::g_thread);
         detail::g_thread = nullptr;
         detail::g_thread_id = 0;
         detail::g_thread_started.store(false, std::memory_order_release);
      }
   }
} // namespace BiARawInput
