/*
 * Adreno 740 Pure-DXVK WDDM D3D11 UMD — DXGI Present, Blt/Blt1 (GPU Stretch/Convert), Rotation
 * SPDX-License-Identifier: AGPL-3.0-or-later
 * Adapted from Droid-VM/virtio-d3d11 dxgi.c & Triton blit shaders.
 */
#define INITGUID
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdlib.h>
#include <string.h>

#include "a740_d11_common.h"
#include "a740_dxvk.h"
#include <tritonBlitShaders.h>

/* =========================================================================
 * Kernel Present Context (NodeOrdinal=0, EngineAffinity=1 for MultiEngineAware KMD)
 * ========================================================================= */
HRESULT a740_ensure_km_context_locked(A740D11Device *device) {
    if (device->base.hKMContext)
        return S_OK;
    if (!device->base.KTCallbacks.pfnCreateContextCb)
        return E_FAIL;

    D3DDDICB_CREATECONTEXT cc = {0};
    cc.NodeOrdinal    = 0;
    cc.EngineAffinity = 1; /* Required by Adreno740.sys MultiEngineAware KMD */

    HRESULT hr = device->base.KTCallbacks.pfnCreateContextCb(device->base.hRTDevice.handle, &cc);
    if (FAILED(hr) || !cc.hContext) {
        A740_ERR("CreateContextCb(Node=0 Affinity=1) failed hr=0x%08lx", (unsigned long)hr);
        return FAILED(hr) ? hr : E_FAIL;
    }
    device->base.hKMContext = cc.hContext;
    return S_OK;
}

/* =========================================================================
 * Thread-Safe GPU-Done Fence Synchronization (DXVK ID3D11Fence + Event Pool)
 * ========================================================================= */
static HANDLE a740_acquire_event_locked(A740D11Device *device, int *out_slot) {
    for (UINT i = 0; i < device->base.presentEventPoolCount; i++) {
        if (device->base.presentEventPool[i] && !device->base.presentEventPoolArmed[i]) {
            device->base.presentEventPoolArmed[i] = TRUE;
            ResetEvent(device->base.presentEventPool[i]);
            *out_slot = (int)i;
            return device->base.presentEventPool[i];
        }
    }
    HANDLE ev = CreateEventA(NULL, FALSE, FALSE, NULL);
    if (!ev) {
        *out_slot = -1;
        return NULL;
    }
    if (device->base.presentEventPoolCount < TRITON_PRESENT_EVENT_POOL) {
        UINT idx = device->base.presentEventPoolCount++;
        device->base.presentEventPool[idx] = ev;
        device->base.presentEventPoolArmed[idx] = TRUE;
        *out_slot = (int)idx;
    } else {
        *out_slot = -1;
    }
    return ev;
}

#ifndef D3DDDIERR_DEVICEREMOVED
#define D3DDDIERR_DEVICEREMOVED ((HRESULT)0x88760870L)
#endif

HRESULT a740_sync_gpu_paced(A740D11Device *device, UINT run_ahead) {
    if (!device->base.pCtx1)
        return S_OK;

    if (device->base.pDev1 && FAILED(ID3D11Device1_GetDeviceRemovedReason(device->base.pDev1))) {
        device->base.presentFenceDisabled = TRUE;
        tritonSetError(&device->base, D3DDDIERR_DEVICEREMOVED);
        return D3DDDIERR_DEVICEREMOVED;
    }

    if (!device->base.presentLockInit) {
        if (run_ahead > 0u && device->base.pDev1) {
            if (FAILED(DXVK_IDXGIVkInteropDevice1_FlushRenderingCommands(device->base.pDev1)))
                ID3D11DeviceContext1_Flush(device->base.pCtx1);
        } else {
            ID3D11DeviceContext1_Flush(device->base.pCtx1);
        }
        return S_OK;
    }

    EnterCriticalSection(&device->base.presentLock);
    if (!device->base.presentFenceReady || device->base.presentFenceDisabled ||
        !device->base.pPresentFence || !device->base.pCtx4) {
        if (run_ahead > 0u && device->base.pDev1) {
            if (FAILED(DXVK_IDXGIVkInteropDevice1_FlushRenderingCommands(device->base.pDev1)))
                ID3D11DeviceContext1_Flush(device->base.pCtx1);
        } else {
            ID3D11DeviceContext1_Flush(device->base.pCtx1);
        }
        LeaveCriticalSection(&device->base.presentLock);
        return S_OK;
    }

    UINT64 sig_val = ++device->base.presentFenceValue;
    HRESULT hr = ID3D11DeviceContext4_Signal(device->base.pCtx4, device->base.pPresentFence, sig_val);
    if (run_ahead > 0u && device->base.pDev1) {
        /* Push DXVK's CS queue all the way into KMD RING[2] FIFO so Bo->LastFence is
         * stamped BEFORE pfnPresentCb hands the buffer to DWM or EngThread::Blt(). */
        if (FAILED(DXVK_IDXGIVkInteropDevice1_FlushRenderingCommands(device->base.pDev1)))
            ID3D11DeviceContext1_Flush(device->base.pCtx1);
    } else {
        ID3D11DeviceContext1_Flush(device->base.pCtx1);
    }
    if (FAILED(hr)) {
        LeaveCriticalSection(&device->base.presentLock);
        return hr;
    }

    /* Dedicated presentation fence history: wait on presented frame (N - run_ahead)
     * rather than subtracting run_ahead from the shared fence timeline, so external
     * resource retirements in a740_destroy_resource() never collapse CPU/GPU overlap.
     * run_ahead == 0 performs a full synchronous drain. */
    device->paced_present_values[device->paced_present_cursor & 3u] = sig_val;
    device->paced_present_cursor++;
    if (device->paced_present_count < 4u)
        device->paced_present_count++;

    UINT64 wait_val = 0ULL;
    if (run_ahead == 0u) {
        wait_val = sig_val;
    } else {
        UINT eff_ahead = (run_ahead > 3u) ? 3u : run_ahead;
        if (device->paced_present_count > eff_ahead) {
            UINT idx = (device->paced_present_cursor - 1u - eff_ahead) & 3u;
            wait_val = device->paced_present_values[idx];
        }
    }
    if (wait_val == 0ULL) {
        LeaveCriticalSection(&device->base.presentLock);
        return S_OK;
    }

    int slot = -1;
    HANDLE ev = a740_acquire_event_locked(device, &slot);
    if (!ev) {
        LeaveCriticalSection(&device->base.presentLock);
        return HRESULT_FROM_WIN32(GetLastError());
    }

    hr = ID3D11Fence_SetEventOnCompletion(device->base.pPresentFence, wait_val, ev);
    if (FAILED(hr)) {
        if (slot >= 0)
            device->base.presentEventPoolArmed[slot] = FALSE;
        else
            CloseHandle(ev);
        LeaveCriticalSection(&device->base.presentLock);
        return hr;
    }
    LeaveCriticalSection(&device->base.presentLock);

    /* Wait outside presentLock so concurrent DWM swapchains overlap waits cleanly. */
    DWORD wait = WaitForSingleObject(ev, TRITON_PRESENT_DEADLINE_MS * (TRITON_PRESENT_MAX_EXTENSIONS + 1));

    EnterCriticalSection(&device->base.presentLock);
    if (slot >= 0) {
        if (wait == WAIT_OBJECT_0)
            device->base.presentEventPoolArmed[slot] = FALSE;
        /* If timed out, keep Armed=TRUE so no future present reuses a still-armed event. */
    } else if (wait == WAIT_OBJECT_0) {
        CloseHandle(ev);
    }
    LeaveCriticalSection(&device->base.presentLock);

    if (wait != WAIT_OBJECT_0) {
        UINT64 completed = 0ULL;
        if (device->base.pPresentFence)
            completed = ID3D11Fence_GetCompletedValue(device->base.pPresentFence);
        A740_WARN("sync_gpu_paced: wait timed out (wait=%lu val=%llu done=%llu sig=%llu ahead=%u)",
                  (unsigned long)wait, (unsigned long long)wait_val,
                  (unsigned long long)completed, (unsigned long long)sig_val, run_ahead);
        if (completed == (~0ULL) ||
            (device->base.pDev1 && FAILED(ID3D11Device1_GetDeviceRemovedReason(device->base.pDev1)))) {
            device->base.presentFenceDisabled = TRUE;
            tritonSetError(&device->base, D3DDDIERR_DEVICEREMOVED);
            return D3DDDIERR_DEVICEREMOVED;
        }
        if (completed < wait_val) {
            return (wait == WAIT_FAILED) ? E_FAIL : ((HRESULT)0x887A000AL); /* DXGI_ERROR_WAS_STILL_DRAWING */
        }
    }
    if (device->base.pDev1 && FAILED(ID3D11Device1_GetDeviceRemovedReason(device->base.pDev1))) {
        device->base.presentFenceDisabled = TRUE;
        tritonSetError(&device->base, D3DDDIERR_DEVICEREMOVED);
        return D3DDDIERR_DEVICEREMOVED;
    }
    return S_OK;
}

HRESULT a740_sync_gpu_done(A740D11Device *device) {
    return a740_sync_gpu_paced(device, 0u);
}

/* =========================================================================
 * DXGI Present / Present1
 * ========================================================================= */
static HRESULT a740_dxgi_present_common(
    const DXGI_DDI_ARG_PRESENT *pArgs,
    BOOLEAN optimize_for_composition)
{
    if (!pArgs || !pArgs->hDevice) {
        A740_ERR("Present: E_INVALIDARG (pArgs=%p)", (const void *)pArgs);
        return E_INVALIDARG;
    }

    A740D11Device *device   = (A740D11Device *)(uintptr_t)pArgs->hDevice;
    A740D11Resource *src    = (A740D11Resource *)(uintptr_t)pArgs->hSurfaceToPresent;
    A740D11Resource *dst    = (A740D11Resource *)(uintptr_t)pArgs->hDstResource;
    A740_INFO("Present: src=%p(alloc=0x%x %ux%u) dst=%p(alloc=0x%x) fl=0x%x int=%u cb=%p",
              (void *)src, src ? (unsigned)src->base.hKMAllocation : 0u,
              src ? src->base.Width : 0u, src ? src->base.Height : 0u,
              (void *)dst, dst ? (unsigned)dst->base.hKMAllocation : 0u,
              (unsigned)pArgs->Flags.Value, (unsigned)pArgs->FlipInterval,
              (void *)device->base.pfnPresentCb);
    if (!src || src->base.hKMAllocation == 0) {
        A740_WARN("Present: source has no KM allocation (src=%p)", (void *)src);
        return S_OK;
    }

    InterlockedIncrement(&device->base.presentInFlight);

    /* Bounded CPU/GPU run-ahead pacing:
     * - Multi-buffer FLIP/primary chains (detected via RotateResourceIdentities OR distinct
     *   primary allocations rotated directly via Present1/PresentMPO, such as DWM's 3-buffer
     *   swapchain): run ahead up to min(chainLen - 1, TRITON_PRESENT_MAX_AHEAD - 1)
     *   (KMD DispScanoutWork / ring FIFO wait on Bo->LastFence, so never scans out an unfinished frame).
     * - Legacy BitBlt DISCARD/SEQUENTIAL (!IsPresentable): run ahead 1 frame (KMD EngThread::Blt waits
     *   on HwWaitFenceEx(Bo->LastFence) before reading pixels, letting CPU record frame N+1 while GPU
     *   finishes frame N). */
    UINT run_ahead = 0u;
    UINT chain_len = device->base.lastFlipChainLength;
    if (src->base.IsPresentable && src->base.hKMAllocation != 0u) {
        if (device->base.presentLockInit)
            EnterCriticalSection(&device->base.presentLock);
        BOOL seen = FALSE;
        for (UINT i = 0u; i < device->recent_primary_count; i++) {
            if (device->recent_primary_allocs[i] == src->base.hKMAllocation) {
                seen = TRUE;
                break;
            }
        }
        if (!seen && device->recent_primary_count < 4u) {
            device->recent_primary_allocs[device->recent_primary_count++] = src->base.hKMAllocation;
        }
        if (device->recent_primary_count > chain_len)
            chain_len = device->recent_primary_count;
        if (device->base.presentLockInit)
            LeaveCriticalSection(&device->base.presentLock);
    }
    if (chain_len >= 2u) {
        run_ahead = chain_len - 1u;
        if (run_ahead > TRITON_PRESENT_MAX_AHEAD - 1u)
            run_ahead = TRITON_PRESENT_MAX_AHEAD - 1u;
    } else if (!src->base.IsPresentable) {
        run_ahead = 1u;
    }
    if (run_ahead != device->base.lastPaceDepthLogged) {
        device->base.lastPaceDepthLogged = run_ahead;
        A740_INFO("Present pacing depth=%u (chain=%u prim=%d)",
                  run_ahead, chain_len, src->base.IsPresentable ? 1 : 0);
    }

    HRESULT hr = a740_sync_gpu_paced(device, run_ahead);
    if (SUCCEEDED(hr) && device->base.pfnPresentCb) {
        if (device->base.presentLockInit)
            EnterCriticalSection(&device->base.kmCtxLock);
        hr = a740_ensure_km_context_locked(device);
        if (SUCCEEDED(hr)) {
            DXGIDDICB_PRESENT cb = {0};
            cb.hSrcAllocation          = src->base.hKMAllocation;
            cb.hDstAllocation          = dst ? dst->base.hKMAllocation : 0; /* Supports DWM Blt-Present! */
            cb.pDXGIContext            = pArgs->pDXGIContext;
            cb.hContext                = device->base.hKMContext;
            cb.bOptimizeForComposition = optimize_for_composition;
            hr = device->base.pfnPresentCb(device->base.hRTDevice.handle, &cb);
            if (hr != S_OK && SUCCEEDED(hr)) {
                A740_WARN("PresentCb returned status hr=0x%08lx src=0x%x dst=0x%x fl=0x%x",
                          (unsigned long)hr, (unsigned)cb.hSrcAllocation,
                          (unsigned)cb.hDstAllocation, (unsigned)pArgs->Flags.Value);
            } else if (SUCCEEDED(hr)) {
                A740_INFO("PresentCb -> S_OK (src=0x%x dst=0x%x)",
                          (unsigned)cb.hSrcAllocation, (unsigned)cb.hDstAllocation);
            }
        }
        if (device->base.presentLockInit)
            LeaveCriticalSection(&device->base.kmCtxLock);
    }

    InterlockedDecrement(&device->base.presentInFlight);

    if (FAILED(hr)) {
        A740_ERR("Present failed: hr=0x%08lx src=0x%x dst=0x%x fl=0x%x",
                 (unsigned long)hr, (unsigned)src->base.hKMAllocation,
                 dst ? (unsigned)dst->base.hKMAllocation : 0u,
                 (unsigned)pArgs->Flags.Value);
        if (hr == D3DDDIERR_DEVICEREMOVED ||
            hr == (HRESULT)0x887A0005L /* DXGI_ERROR_DEVICE_REMOVED */ ||
            hr == (HRESULT)0x887A0007L /* DXGI_ERROR_DEVICE_RESET */ ||
            hr == (HRESULT)0xC00002B6L /* STATUS_DEVICE_REMOVED */) {
            device->base.presentFenceDisabled = TRUE;
            tritonSetError(&device->base, D3DDDIERR_DEVICEREMOVED);
            return D3DDDIERR_DEVICEREMOVED;
        }
        return hr;
    }

    if (device->retired_count > 0u)
        a740_reap_retired_vk(device, FALSE);

    tritonPerformAmortizedProcessing(&device->base);
    return hr;
}

HRESULT APIENTRY a740_dxgi_present(DXGI_DDI_ARG_PRESENT *pArgs) {
    return a740_dxgi_present_common(pArgs, FALSE);
}

/* =========================================================================
 * DXGI 1.3+ Present1 (WDDM 1.3 / 2.0 / 2.1 / 2.2 / 2.3 swapchains)
 * Note: DXGI forwards DirtyRects to dxgkrnl via pArgs->pDXGIContext; we also
 * flag bOptimizeForComposition when dirty rects are supplied.
 * ========================================================================= */
HRESULT APIENTRY a740_dxgi_present1(DXGI_DDI_ARG_PRESENT1 *pArgs) {
    if (!pArgs || !pArgs->hDevice) {
        A740_ERR("Present1: E_INVALIDARG (pArgs=%p)", (void *)pArgs);
        return E_INVALIDARG;
    }
    A740_INFO("Present1: count=%u dst=%p fl=0x%x int=%u dirty=%u",
              pArgs->SurfacesToPresent, (void *)(uintptr_t)pArgs->hDstResource,
              (unsigned)pArgs->Flags.Value, (unsigned)pArgs->FlipInterval,
              pArgs->DirtyRects);
    if (!pArgs->phSurfacesToPresent || pArgs->SurfacesToPresent == 0u)
        return S_OK;

    DXGI_DDI_ARG_PRESENT p0 = {0};
    p0.hDevice             = pArgs->hDevice;
    p0.hSurfaceToPresent   = pArgs->phSurfacesToPresent[0].hSurface;
    p0.SrcSubResourceIndex = pArgs->phSurfacesToPresent[0].SubResourceIndex;
    p0.hDstResource        = pArgs->hDstResource;
    p0.DstSubResourceIndex = pArgs->DstSubResourceIndex;
    p0.pDXGIContext        = pArgs->pDXGIContext;
    p0.Flags               = pArgs->Flags;
    p0.FlipInterval        = pArgs->FlipInterval;
    return a740_dxgi_present_common(&p0, (pArgs->DirtyRects > 0u && pArgs->pDirtyRects != NULL) ? TRUE : FALSE);
}

/* =========================================================================
 * GPU Shader Stretch / Format-Convert Blit (using precompiled SM5 tritonBlitShaders)
 * ========================================================================= */
static DXGI_FORMAT a740_make_view_format(DXGI_FORMAT fmt) {
    switch (fmt) {
        case DXGI_FORMAT_B8G8R8A8_TYPELESS:     return DXGI_FORMAT_B8G8R8A8_UNORM;
        case DXGI_FORMAT_B8G8R8X8_TYPELESS:     return DXGI_FORMAT_B8G8R8X8_UNORM;
        case DXGI_FORMAT_R8G8B8A8_TYPELESS:     return DXGI_FORMAT_R8G8B8A8_UNORM;
        case DXGI_FORMAT_R10G10B10A2_TYPELESS:  return DXGI_FORMAT_R10G10B10A2_UNORM;
        case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
        default:                                return fmt;
    }
}

extern void tritonDxbcComputeHash(const void *pvData, uint32_t cbData, uint8_t pabDigest[16]);

static bool a740_ensure_blit_rig_locked(A740D11Device *device) {
    if (device->base.pBlitVS && device->base.pBlitPS &&
        device->base.pBlitSampler && device->base.pBlitCB)
        return true;
    if (device->base.blitInitFailed)
        return false;

    HRESULT hr = ID3D11Device1_CreateVertexShader(
        device->base.pDev1, g_tritonBlitVS, sizeof(g_tritonBlitVS), NULL, &device->base.pBlitVS);
    if (SUCCEEDED(hr)) {
        hr = ID3D11Device1_CreatePixelShader(
            device->base.pDev1, g_tritonBlitPS, sizeof(g_tritonBlitPS), NULL, &device->base.pBlitPS);
    }
    if (SUCCEEDED(hr) && sizeof(g_tritonBlitPS) > 628u &&
        g_tritonBlitPS[624] == 0x46 && g_tritonBlitPS[625] == 0x10 && g_tritonBlitPS[626] == 0x10) {
        /* Synthesize UV-swapped PS (v1.yxxx) for hardware 90/270 degree rotated Blt1 */
        BYTE ps_rot[sizeof(g_tritonBlitPS)];
        memcpy(ps_rot, g_tritonBlitPS, sizeof(ps_rot));
        ps_rot[624] = 0x16; /* swizzle .yxxx instead of .xyxx */
        tritonDxbcComputeHash(ps_rot + 20, (uint32_t)(sizeof(ps_rot) - 20), ps_rot + 4);
        if (FAILED(ID3D11Device1_CreatePixelShader(
                device->base.pDev1, ps_rot, sizeof(ps_rot), NULL, &device->pBlitPSRot))) {
            device->pBlitPSRot = NULL;
        }
    }
    if (SUCCEEDED(hr)) {
        D3D11_SAMPLER_DESC sd = {0};
        sd.Filter         = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
        sd.AddressU       = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.AddressV       = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.AddressW       = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
        sd.MaxLOD         = D3D11_FLOAT32_MAX;
        hr = ID3D11Device1_CreateSamplerState(device->base.pDev1, &sd, &device->base.pBlitSampler);
    }
    if (SUCCEEDED(hr)) {
        D3D11_BUFFER_DESC bd = {0};
        bd.ByteWidth      = 16;
        bd.Usage          = D3D11_USAGE_DEFAULT;
        bd.BindFlags      = D3D11_BIND_CONSTANT_BUFFER;
        hr = ID3D11Device1_CreateBuffer(device->base.pDev1, &bd, NULL, &device->base.pBlitCB);
    }

    if (FAILED(hr)) {
        A740_ERR("Blt: failed to initialize GPU stretch/convert blit rig hr=0x%08lx", (unsigned long)hr);
        if (device->base.pBlitVS)      { ID3D11VertexShader_Release(device->base.pBlitVS);      device->base.pBlitVS = NULL; }
        if (device->base.pBlitPS)      { ID3D11PixelShader_Release(device->base.pBlitPS);       device->base.pBlitPS = NULL; }
        if (device->pBlitPSRot)        { ID3D11PixelShader_Release(device->pBlitPSRot);         device->pBlitPSRot = NULL; }
        if (device->base.pBlitSampler) { ID3D11SamplerState_Release(device->base.pBlitSampler); device->base.pBlitSampler = NULL; }
        if (device->base.pBlitCB)      { ID3D11Buffer_Release(device->base.pBlitCB);            device->base.pBlitCB = NULL; }
        device->base.blitInitFailed = TRUE;
        return false;
    }
    return true;
}

void a740_dxgi_clear_blit_view_cache_locked(A740D11Device *device) {
    if (!device)
        return;
    for (UINT i = 0u; i < A740_BLIT_VIEW_CACHE_SIZE; i++) {
        if (device->blit_srv_cache[i].srv) {
            ID3D11ShaderResourceView_Release(device->blit_srv_cache[i].srv);
            device->blit_srv_cache[i].srv = NULL;
        }
        device->blit_srv_cache[i].pResource = NULL;
        if (device->blit_rtv_cache[i].rtv) {
            ID3D11RenderTargetView_Release(device->blit_rtv_cache[i].rtv);
            device->blit_rtv_cache[i].rtv = NULL;
        }
        device->blit_rtv_cache[i].pResource = NULL;
    }
    device->blit_srv_cursor = 0u;
    device->blit_rtv_cursor = 0u;
}

void a740_dxgi_evict_resource_cache(A740D11Device *device, ID3D11Resource *pResource, D3DKMT_HANDLE hKMAllocation) {
    if (!device || (!pResource && hKMAllocation == 0u))
        return;

    ID3D11ShaderResourceView *drop_srvs[A740_BLIT_VIEW_CACHE_SIZE] = {0};
    ID3D11RenderTargetView   *drop_rtvs[A740_BLIT_VIEW_CACHE_SIZE] = {0};
    UINT drop_srv_n = 0u;
    UINT drop_rtv_n = 0u;

    if (device->base.presentLockInit)
        EnterCriticalSection(&device->base.presentLock);

    if (pResource) {
        for (UINT i = 0u; i < A740_BLIT_VIEW_CACHE_SIZE; i++) {
            if (device->blit_srv_cache[i].pResource == pResource) {
                drop_srvs[drop_srv_n++] = device->blit_srv_cache[i].srv;
                device->blit_srv_cache[i].srv = NULL;
                device->blit_srv_cache[i].pResource = NULL;
            }
            if (device->blit_rtv_cache[i].pResource == pResource) {
                drop_rtvs[drop_rtv_n++] = device->blit_rtv_cache[i].rtv;
                device->blit_rtv_cache[i].rtv = NULL;
                device->blit_rtv_cache[i].pResource = NULL;
            }
        }
    }

    if (hKMAllocation != 0u && device->recent_primary_count > 0u) {
        for (UINT i = 0u; i < device->recent_primary_count; ) {
            if (device->recent_primary_allocs[i] == hKMAllocation) {
                device->recent_primary_allocs[i] = device->recent_primary_allocs[--device->recent_primary_count];
                device->recent_primary_allocs[device->recent_primary_count] = 0u;
            } else {
                i++;
            }
        }
    }

    if (device->base.presentLockInit)
        LeaveCriticalSection(&device->base.presentLock);

    for (UINT i = 0u; i < drop_srv_n; i++) {
        if (drop_srvs[i])
            ID3D11ShaderResourceView_Release(drop_srvs[i]);
    }
    for (UINT i = 0u; i < drop_rtv_n; i++) {
        if (drop_rtvs[i])
            ID3D11RenderTargetView_Release(drop_rtvs[i]);
    }
}

static ID3D11ShaderResourceView *a740_blit_get_srv_locked(
    A740D11Device *device,
    ID3D11Resource *pResource,
    DXGI_FORMAT fmt,
    UINT mip,
    UINT arr,
    UINT is_array)
{
    for (UINT i = 0u; i < A740_BLIT_VIEW_CACHE_SIZE; i++) {
        A740BlitSrvCacheEntry *e = &device->blit_srv_cache[i];
        if (e->pResource == pResource && e->srv &&
            e->format == fmt && e->mip == mip &&
            e->array_slice == arr && e->is_array == is_array) {
            return e->srv;
        }
    }

    D3D11_SHADER_RESOURCE_VIEW_DESC srvd = {0};
    srvd.Format = fmt;
    if (is_array) {
        srvd.ViewDimension                  = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
        srvd.Texture2DArray.MostDetailedMip = mip;
        srvd.Texture2DArray.MipLevels       = 1;
        srvd.Texture2DArray.FirstArraySlice = arr;
        srvd.Texture2DArray.ArraySize       = 1;
    } else {
        srvd.ViewDimension             = D3D11_SRV_DIMENSION_TEXTURE2D;
        srvd.Texture2D.MostDetailedMip = mip;
        srvd.Texture2D.MipLevels       = 1;
    }

    ID3D11ShaderResourceView *srv = NULL;
    HRESULT hr = ID3D11Device1_CreateShaderResourceView(device->base.pDev1, pResource, &srvd, &srv);
    if (FAILED(hr) || !srv)
        return NULL;

    UINT slot = (device->blit_srv_cursor++) % A740_BLIT_VIEW_CACHE_SIZE;
    A740BlitSrvCacheEntry *e = &device->blit_srv_cache[slot];
    if (e->srv)
        ID3D11ShaderResourceView_Release(e->srv);
    e->pResource   = pResource;
    e->format      = fmt;
    e->mip         = mip;
    e->array_slice = arr;
    e->is_array    = is_array;
    e->srv         = srv;
    return srv;
}

static ID3D11RenderTargetView *a740_blit_get_rtv_locked(
    A740D11Device *device,
    ID3D11Resource *pResource,
    DXGI_FORMAT fmt,
    UINT mip,
    UINT arr,
    UINT is_array)
{
    for (UINT i = 0u; i < A740_BLIT_VIEW_CACHE_SIZE; i++) {
        A740BlitRtvCacheEntry *e = &device->blit_rtv_cache[i];
        if (e->pResource == pResource && e->rtv &&
            e->format == fmt && e->mip == mip &&
            e->array_slice == arr && e->is_array == is_array) {
            return e->rtv;
        }
    }

    D3D11_RENDER_TARGET_VIEW_DESC rtvd = {0};
    rtvd.Format = fmt;
    if (is_array) {
        rtvd.ViewDimension                  = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
        rtvd.Texture2DArray.MipSlice        = mip;
        rtvd.Texture2DArray.FirstArraySlice = arr;
        rtvd.Texture2DArray.ArraySize       = 1;
    } else {
        rtvd.ViewDimension      = D3D11_RTV_DIMENSION_TEXTURE2D;
        rtvd.Texture2D.MipSlice = mip;
    }

    ID3D11RenderTargetView *rtv = NULL;
    HRESULT hr = ID3D11Device1_CreateRenderTargetView(device->base.pDev1, pResource, &rtvd, &rtv);
    if (FAILED(hr) || !rtv)
        return NULL;

    UINT slot = (device->blit_rtv_cursor++) % A740_BLIT_VIEW_CACHE_SIZE;
    A740BlitRtvCacheEntry *e = &device->blit_rtv_cache[slot];
    if (e->rtv)
        ID3D11RenderTargetView_Release(e->rtv);
    e->pResource   = pResource;
    e->format      = fmt;
    e->mip         = mip;
    e->array_slice = arr;
    e->is_array    = is_array;
    e->rtv         = rtv;
    return rtv;
}

static HRESULT a740_dxgi_blt_stretch(
    A740D11Device *device,
    A740D11Resource *dst, UINT dst_sub,
    A740D11Resource *src, UINT src_sub,
    const DXGI_DDI_ARG_BLT1 *pArgs)
{
    if (!a740_ensure_blit_rig_locked(device))
        return E_FAIL;

    UINT src_mip = src->base.MipLevels ? (src_sub % src->base.MipLevels) : 0u;
    UINT src_arr = src->base.MipLevels ? (src_sub / src->base.MipLevels) : 0u;
    UINT dst_mip = dst->base.MipLevels ? (dst_sub % dst->base.MipLevels) : 0u;
    UINT dst_arr = dst->base.MipLevels ? (dst_sub / dst->base.MipLevels) : 0u;

    UINT src_w = src->base.Width  >> src_mip; if (!src_w) src_w = 1;
    UINT src_h = src->base.Height >> src_mip; if (!src_h) src_h = 1;

    DXGI_FORMAT src_fmt = a740_make_view_format(src->base.Format);
    DXGI_FORMAT dst_fmt = a740_make_view_format(dst->base.Format);

    ID3D11ShaderResourceView *srv = a740_blit_get_srv_locked(
        device, src->base.pResource, src_fmt, src_mip, src_arr, (src->base.ArraySize > 1u) ? 1u : 0u);
    if (!srv)
        return E_FAIL;
    ID3D11RenderTargetView *rtv = a740_blit_get_rtv_locked(
        device, dst->base.pResource, dst_fmt, dst_mip, dst_arr, (dst->base.ArraySize > 1u) ? 1u : 0u);
    if (!rtv)
        return E_FAIL;

    ID3D11DeviceContext1 *ctx = device->base.pCtx1;

    /* Save full pipeline state so app/DWM rendering state is completely undisturbed */
    ID3D11VertexShader *old_vs = NULL;   ID3D11PixelShader *old_ps = NULL;
    ID3D11GeometryShader *old_gs = NULL; ID3D11HullShader *old_hs = NULL;
    ID3D11DomainShader *old_ds = NULL;   ID3D11InputLayout *old_il = NULL;
    ID3D11RenderTargetView *old_rtvs[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {0};
    ID3D11DepthStencilView *old_dsv = NULL;
    ID3D11ShaderResourceView *old_srv0 = NULL;
    ID3D11SamplerState *old_smp0 = NULL;
    ID3D11Buffer *old_cb0 = NULL;
    UINT old_cb0_first = 0, old_cb0_num = 4096;
    ID3D11BlendState *old_bs = NULL; FLOAT old_bf[4] = {0}; UINT old_sm = 0xFFFFFFFFu;
    ID3D11DepthStencilState *old_dss = NULL; UINT old_sref = 0;
    ID3D11RasterizerState *old_rs = NULL;
    D3D11_PRIMITIVE_TOPOLOGY old_topo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    D3D11_VIEWPORT old_vps[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    UINT old_vp_cnt = ARRAY_SIZE(old_vps);

    ID3D11DeviceContext1_VSGetShader(ctx, &old_vs, NULL, NULL);
    ID3D11DeviceContext1_PSGetShader(ctx, &old_ps, NULL, NULL);
    ID3D11DeviceContext1_GSGetShader(ctx, &old_gs, NULL, NULL);
    ID3D11DeviceContext1_HSGetShader(ctx, &old_hs, NULL, NULL);
    ID3D11DeviceContext1_DSGetShader(ctx, &old_ds, NULL, NULL);
    ID3D11DeviceContext1_IAGetInputLayout(ctx, &old_il);
    ID3D11DeviceContext1_IAGetPrimitiveTopology(ctx, &old_topo);
    ID3D11DeviceContext1_OMGetRenderTargets(ctx, D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, old_rtvs, &old_dsv);
    ID3D11DeviceContext1_OMGetBlendState(ctx, &old_bs, old_bf, &old_sm);
    ID3D11DeviceContext1_OMGetDepthStencilState(ctx, &old_dss, &old_sref);
    ID3D11DeviceContext1_RSGetState(ctx, &old_rs);
    ID3D11DeviceContext1_RSGetViewports(ctx, &old_vp_cnt, old_vps);
    ID3D11DeviceContext1_PSGetShaderResources(ctx, 0, 1, &old_srv0);
    ID3D11DeviceContext1_PSGetSamplers(ctx, 0, 1, &old_smp0);
    ID3D11DeviceContext1_PSGetConstantBuffers1(ctx, 0, 1, &old_cb0, &old_cb0_first, &old_cb0_num);

    float u0 = (float)pArgs->SrcLeft   / (float)src_w;
    float v0 = (float)pArgs->SrcTop    / (float)src_h;
    float u1 = (float)pArgs->SrcRight  / (float)src_w;
    float v1 = (float)pArgs->SrcBottom / (float)src_h;
    float du = u1 - u0;
    float dv = v1 - v0;
    float st[4];
    ID3D11PixelShader *use_ps = device->base.pBlitPS;
    switch (pArgs->Rotate) {
        case DXGI_DDI_MODE_ROTATION_ROTATE90:
            if (device->pBlitPSRot) {
                use_ps = device->pBlitPSRot;
                st[0] = du; st[1] = -dv; st[2] = u0; st[3] = v1;
            } else {
                st[0] = du; st[1] = dv; st[2] = u0; st[3] = v0;
            }
            break;
        case DXGI_DDI_MODE_ROTATION_ROTATE180:
            st[0] = -du; st[1] = -dv; st[2] = u1; st[3] = v1;
            break;
        case DXGI_DDI_MODE_ROTATION_ROTATE270:
            if (device->pBlitPSRot) {
                use_ps = device->pBlitPSRot;
                st[0] = -du; st[1] = dv; st[2] = u1; st[3] = v0;
            } else {
                st[0] = du; st[1] = dv; st[2] = u0; st[3] = v0;
            }
            break;
        default:
            st[0] = du; st[1] = dv; st[2] = u0; st[3] = v0;
            break;
    }
    ID3D11DeviceContext1_UpdateSubresource(ctx, (ID3D11Resource *)device->base.pBlitCB, 0, NULL, st, 0, 0);

    D3D11_VIEWPORT vp = {
        .TopLeftX = (float)pArgs->DstLeft,
        .TopLeftY = (float)pArgs->DstTop,
        .Width    = (float)(pArgs->DstRight  - pArgs->DstLeft),
        .Height   = (float)(pArgs->DstBottom - pArgs->DstTop),
        .MinDepth = 0.0f,
        .MaxDepth = 1.0f,
    };

    ID3D11DeviceContext1_OMSetRenderTargets(ctx, 1, &rtv, NULL);
    ID3D11DeviceContext1_OMSetBlendState(ctx, NULL, NULL, 0xFFFFFFFFu);
    ID3D11DeviceContext1_OMSetDepthStencilState(ctx, NULL, 0);
    ID3D11DeviceContext1_RSSetState(ctx, NULL);
    ID3D11DeviceContext1_RSSetViewports(ctx, 1, &vp);
    ID3D11DeviceContext1_IASetInputLayout(ctx, NULL);
    ID3D11DeviceContext1_IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext1_VSSetShader(ctx, device->base.pBlitVS, NULL, 0);
    ID3D11DeviceContext1_PSSetShader(ctx, use_ps, NULL, 0);
    ID3D11DeviceContext1_GSSetShader(ctx, NULL, NULL, 0);
    ID3D11DeviceContext1_HSSetShader(ctx, NULL, NULL, 0);
    ID3D11DeviceContext1_DSSetShader(ctx, NULL, NULL, 0);
    ID3D11DeviceContext1_PSSetShaderResources(ctx, 0, 1, &srv);
    ID3D11DeviceContext1_PSSetSamplers(ctx, 0, 1, &device->base.pBlitSampler);
    ID3D11DeviceContext1_PSSetConstantBuffers(ctx, 0, 1, &device->base.pBlitCB);
    ID3D11DeviceContext1_Draw(ctx, 3, 0);

    /* Unbind our temporary SRV before restoring caller state */
    ID3D11ShaderResourceView *null_srv = NULL;
    ID3D11DeviceContext1_PSSetShaderResources(ctx, 0, 1, &null_srv);

    /* Restore caller state */
    ID3D11DeviceContext1_PSSetConstantBuffers1(ctx, 0, 1, &old_cb0, &old_cb0_first, &old_cb0_num);
    ID3D11DeviceContext1_PSSetSamplers(ctx, 0, 1, &old_smp0);
    ID3D11DeviceContext1_PSSetShaderResources(ctx, 0, 1, &old_srv0);
    ID3D11DeviceContext1_RSSetViewports(ctx, old_vp_cnt, old_vps);
    ID3D11DeviceContext1_RSSetState(ctx, old_rs);
    ID3D11DeviceContext1_OMSetDepthStencilState(ctx, old_dss, old_sref);
    ID3D11DeviceContext1_OMSetBlendState(ctx, old_bs, old_bf, old_sm);
    ID3D11DeviceContext1_OMSetRenderTargets(ctx, D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, old_rtvs, old_dsv);
    ID3D11DeviceContext1_IASetPrimitiveTopology(ctx, old_topo);
    ID3D11DeviceContext1_IASetInputLayout(ctx, old_il);
    ID3D11DeviceContext1_DSSetShader(ctx, old_ds, NULL, 0);
    ID3D11DeviceContext1_HSSetShader(ctx, old_hs, NULL, 0);
    ID3D11DeviceContext1_GSSetShader(ctx, old_gs, NULL, 0);
    ID3D11DeviceContext1_PSSetShader(ctx, old_ps, NULL, 0);
    ID3D11DeviceContext1_VSSetShader(ctx, old_vs, NULL, 0);

    if (old_cb0)  ID3D11Buffer_Release(old_cb0);
    if (old_smp0) ID3D11SamplerState_Release(old_smp0);
    if (old_srv0) ID3D11ShaderResourceView_Release(old_srv0);
    if (old_rs)   ID3D11RasterizerState_Release(old_rs);
    if (old_dss)  ID3D11DepthStencilState_Release(old_dss);
    if (old_bs)   ID3D11BlendState_Release(old_bs);
    if (old_dsv)  ID3D11DepthStencilView_Release(old_dsv);
    for (UINT i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; i++) {
        if (old_rtvs[i]) ID3D11RenderTargetView_Release(old_rtvs[i]);
    }
    if (old_il) ID3D11InputLayout_Release(old_il);
    if (old_ds) ID3D11DomainShader_Release(old_ds);
    if (old_hs) ID3D11HullShader_Release(old_hs);
    if (old_gs) ID3D11GeometryShader_Release(old_gs);
    if (old_ps) ID3D11PixelShader_Release(old_ps);
    if (old_vs) ID3D11VertexShader_Release(old_vs);

    return S_OK;
}

HRESULT APIENTRY a740_dxgi_blt1(DXGI_DDI_ARG_BLT1 *pArgs) {
    if (!pArgs || !pArgs->hDevice || !pArgs->hDstResource || !pArgs->hSrcResource) {
        A740_ERR("Blt1: E_INVALIDARG (pArgs=%p)", (void *)pArgs);
        return E_INVALIDARG;
    }

    A740D11Device *device = (A740D11Device *)(uintptr_t)pArgs->hDevice;
    A740D11Resource *dst  = (A740D11Resource *)(uintptr_t)pArgs->hDstResource;
    A740D11Resource *src  = (A740D11Resource *)(uintptr_t)pArgs->hSrcResource;
    A740_INFO("Blt1: src=%p(%ux%u fmt=%u) dst=%p(%ux%u fmt=%u) fl=0x%x",
              (void *)src, src->base.Width, src->base.Height, (unsigned)src->base.Format,
              (void *)dst, dst->base.Width, dst->base.Height, (unsigned)dst->base.Format,
              (unsigned)pArgs->Flags.Value);
    if (device->wsi_shell_mode || !dst->base.pResource || !src->base.pResource) {
        A740_ERR("Blt1: missing pResource (shell=%d src=%p dst=%p)",
                 device->wsi_shell_mode ? 1 : 0,
                 (void *)src->base.pResource, (void *)dst->base.pResource);
        return E_INVALIDARG;
    }

    InterlockedIncrement(&device->base.presentInFlight);

    if (device->base.presentLockInit)
        EnterCriticalSection(&device->base.presentLock);

    if (pArgs->Flags.Resolve) {
        ID3D11DeviceContext1_ResolveSubresource(
            device->base.pCtx1,
            dst->base.pResource, pArgs->DstSubresource,
            src->base.pResource, pArgs->SrcSubresource,
            dst->base.Format);
    } else {
        UINT src_w = (pArgs->SrcRight  > pArgs->SrcLeft) ? (pArgs->SrcRight  - pArgs->SrcLeft) : 0u;
        UINT src_h = (pArgs->SrcBottom > pArgs->SrcTop)  ? (pArgs->SrcBottom - pArgs->SrcTop)  : 0u;
        UINT dst_w = (pArgs->DstRight  > pArgs->DstLeft) ? (pArgs->DstRight  - pArgs->DstLeft) : 0u;
        UINT dst_h = (pArgs->DstBottom > pArgs->DstTop)  ? (pArgs->DstBottom - pArgs->DstTop)  : 0u;

        bool need_rotate = (pArgs->Rotate == DXGI_DDI_MODE_ROTATION_ROTATE90 ||
                            pArgs->Rotate == DXGI_DDI_MODE_ROTATION_ROTATE180 ||
                            pArgs->Rotate == DXGI_DDI_MODE_ROTATION_ROTATE270);
        /* Avoid a full-resolution 3K pixel-shader pass + state save/restore when DXGI
         * sets Flags.Stretch on an identical 1:1 same-format non-rotating single-sample copy. */
        bool need_shader = (pArgs->Flags.Convert || need_rotate ||
                            src_w != dst_w || src_h != dst_h ||
                            src->base.Format != dst->base.Format ||
                            src->base.SampleDesc.Count > 1u || dst->base.SampleDesc.Count > 1u ||
                            src->base.pResource == dst->base.pResource);

        bool done = false;
        HRESULT blt_hr = S_OK;
        if (need_shader && src_w > 0u && src_h > 0u && dst_w > 0u && dst_h > 0u) {
            blt_hr = a740_dxgi_blt_stretch(device, dst, pArgs->DstSubresource,
                                           src, pArgs->SrcSubresource, pArgs);
            if (SUCCEEDED(blt_hr)) {
                done = true;
            }
        }
        if (!done && src_w > 0u && src_h > 0u && dst_w > 0u && dst_h > 0u) {
            bool can_raw_copy = (!need_rotate && !pArgs->Flags.Convert &&
                                 src_w == dst_w && src_h == dst_h &&
                                 src->base.Format == dst->base.Format &&
                                 src->base.SampleDesc.Count <= 1u &&
                                 dst->base.SampleDesc.Count <= 1u &&
                                 src->base.pResource != dst->base.pResource);
            if (!need_shader || can_raw_copy) {
                UINT cw = src_w < dst_w ? src_w : dst_w;
                UINT ch = src_h < dst_h ? src_h : dst_h;
                D3D11_BOX src_box = {
                    .left   = pArgs->SrcLeft,
                    .top    = pArgs->SrcTop,
                    .front  = 0,
                    .right  = pArgs->SrcLeft + cw,
                    .bottom = pArgs->SrcTop  + ch,
                    .back   = 1,
                };
                ID3D11DeviceContext1_CopySubresourceRegion(
                    device->base.pCtx1,
                    dst->base.pResource, pArgs->DstSubresource,
                    pArgs->DstLeft, pArgs->DstTop, 0,
                    src->base.pResource, pArgs->SrcSubresource, &src_box);
                done = true;
            } else {
                A740_ERR("Blt1: shader path failed (rot=%u conv=%u %ux%u->%ux%u fmt %u->%u) hr=0x%08lx",
                         (unsigned)pArgs->Rotate, (unsigned)pArgs->Flags.Convert,
                         src_w, src_h, dst_w, dst_h,
                         (unsigned)src->base.Format, (unsigned)dst->base.Format,
                         (unsigned long)blt_hr);
                if (device->base.presentLockInit)
                    LeaveCriticalSection(&device->base.presentLock);
                InterlockedDecrement(&device->base.presentInFlight);
                return FAILED(blt_hr) ? blt_hr : E_FAIL;
            }
        }
    }

    if (device->base.presentLockInit)
        LeaveCriticalSection(&device->base.presentLock);

    HRESULT hr = S_OK;
    if (pArgs->Flags.Present) {
        /* Redirected/shared BitBlt present relies on KMD Bo->LastFence ordering (run_ahead=1);
         * direct primary Blt-Present drains before returning to GDI scanout. */
        hr = dst->base.IsPresentable ? a740_sync_gpu_done(device) : a740_sync_gpu_paced(device, 1u);
    } else if (dst->base.IsShared) {
        /* Non-Present shared Blt: submit into KMD RING[2] FIFO (stamps Bo->LastFence)
         * without stalling the producer CPU thread. */
        if (device->base.pDev1 &&
            FAILED(DXVK_IDXGIVkInteropDevice1_FlushRenderingCommands(device->base.pDev1)) &&
            device->base.pCtx1) {
            ID3D11DeviceContext1_Flush(device->base.pCtx1);
        }
    }

    InterlockedDecrement(&device->base.presentInFlight);
    return hr;
}

HRESULT APIENTRY a740_dxgi_blt(DXGI_DDI_ARG_BLT *pArgs) {
    if (!pArgs || !pArgs->hSrcResource)
        return E_INVALIDARG;
    A740D11Resource *src = (A740D11Resource *)(uintptr_t)pArgs->hSrcResource;
    DXGI_DDI_ARG_BLT1 args1 = {
        .hDevice        = pArgs->hDevice,
        .hDstResource   = pArgs->hDstResource,
        .DstSubresource = pArgs->DstSubresource,
        .DstLeft        = pArgs->DstLeft,
        .DstTop         = pArgs->DstTop,
        .DstRight       = pArgs->DstRight,
        .DstBottom      = pArgs->DstBottom,
        .hSrcResource   = pArgs->hSrcResource,
        .SrcSubresource = pArgs->SrcSubresource,
        .SrcLeft        = 0,
        .SrcTop         = 0,
        .SrcRight       = src->base.Width,
        .SrcBottom      = src->base.Height,
        .Flags          = pArgs->Flags,
        .Rotate         = pArgs->Rotate,
    };
    return a740_dxgi_blt1(&args1);
}

/* =========================================================================
 * Other DXGI DDI Callbacks
 * ========================================================================= */
HRESULT APIENTRY a740_dxgi_get_gamma_caps(DXGI_DDI_ARG_GET_GAMMA_CONTROL_CAPS *pArgs) {
    if (!pArgs || !pArgs->pGammaCapabilities)
        return E_INVALIDARG;
    pArgs->pGammaCapabilities->ScaleAndOffsetSupported = FALSE;
    pArgs->pGammaCapabilities->MinConvertedValue       = 0.0f;
    pArgs->pGammaCapabilities->MaxConvertedValue       = 1.0f;
    pArgs->pGammaCapabilities->NumGammaControlPoints   = 17;
    for (UINT i = 0; i < 17; i++)
        pArgs->pGammaCapabilities->ControlPointPositions[i] = (float)i / 16.0f;
    return S_OK;
}

HRESULT APIENTRY a740_dxgi_set_display_mode(DXGI_DDI_ARG_SETDISPLAYMODE *pArgs) {
    if (!pArgs || !pArgs->hDevice || !pArgs->hResource) {
        A740_ERR("SetDisplayMode: E_INVALIDARG");
        return E_INVALIDARG;
    }
    A740D11Device *device = (A740D11Device *)(uintptr_t)pArgs->hDevice;
    A740D11Resource *res  = (A740D11Resource *)(uintptr_t)pArgs->hResource;
    A740_INFO("SetDisplayMode: res=%p alloc=0x%x %ux%u",
              (void *)res, (unsigned)res->base.hKMAllocation, res->base.Width, res->base.Height);
    if (!res->base.hKMAllocation || !device->base.KTCallbacks.pfnSetDisplayModeCb) {
        A740_ERR("SetDisplayMode: missing alloc=0x%x or SetDisplayModeCb=%p",
                 (unsigned)res->base.hKMAllocation,
                 (void *)(uintptr_t)device->base.KTCallbacks.pfnSetDisplayModeCb);
        return E_FAIL;
    }

    D3DDDICB_SETDISPLAYMODE dm = {0};
    dm.hPrimaryAllocation = res->base.hKMAllocation;
    HRESULT hr = device->base.KTCallbacks.pfnSetDisplayModeCb(device->base.hRTDevice.handle, &dm);
    if (FAILED(hr))
        A740_ERR("SetDisplayModeCb failed hr=0x%08lx alloc=0x%x", (unsigned long)hr, (unsigned)dm.hPrimaryAllocation);
    return hr;
}

HRESULT APIENTRY a740_dxgi_set_resource_priority(DXGI_DDI_ARG_SETRESOURCEPRIORITY *pArgs) {
    (void)pArgs;
    return S_OK;
}

HRESULT APIENTRY a740_dxgi_query_resource_residency(DXGI_DDI_ARG_QUERYRESOURCERESIDENCY *pArgs) {
    if (!pArgs || !pArgs->hDevice)
        return E_INVALIDARG;
    A740D11Device *device = (A740D11Device *)(uintptr_t)pArgs->hDevice;
    HRESULT ret = S_OK;

    for (UINT i = 0; i < pArgs->Resources; i++) {
        A740D11Resource *res = (A740D11Resource *)(uintptr_t)pArgs->pResources[i];
        if (!res || res->base.hKMAllocation == 0 || !device->base.KTCallbacks.pfnQueryResidencyCb) {
            pArgs->pStatus[i] = DXGI_DDI_RESIDENCY_FULLY_RESIDENT;
            continue;
        }
        D3DDDI_RESIDENCYSTATUS st = D3DDDI_RESIDENCYSTATUS_RESIDENTINGPUMEMORY;
        D3DDDICB_QUERYRESIDENCY q = {
            .NumAllocations   = 1,
            .HandleList       = &res->base.hKMAllocation,
            .pResidencyStatus = &st,
        };
        HRESULT hr = device->base.KTCallbacks.pfnQueryResidencyCb(device->base.hRTDevice.handle, &q);
        if (FAILED(hr))
            return hr;
        switch (st) {
            case D3DDDI_RESIDENCYSTATUS_RESIDENTINGPUMEMORY:
                pArgs->pStatus[i] = DXGI_DDI_RESIDENCY_FULLY_RESIDENT;
                break;
            case D3DDDI_RESIDENCYSTATUS_RESIDENTINSHAREDMEMORY:
                pArgs->pStatus[i] = DXGI_DDI_RESIDENCY_RESIDENT_IN_SHARED_MEMORY;
                break;
            default:
                pArgs->pStatus[i] = DXGI_DDI_RESIDENCY_EVICTED_TO_DISK;
                break;
        }
    }
    return ret;
}

#ifndef TOPAZGPU_NR_WAIT_SCANOUT_IDLE
#define TOPAZGPU_NR_WAIT_SCANOUT_IDLE 0x1005u
#endif

void a740_wait_scanout_idle(A740D11Device *device, uint32_t gem_bo, uint32_t timeout_ms) {
    if (!device || gem_bo == 0u || !device->base.pAdapter ||
        !device->base.pAdapter->hRTAdapter.handle ||
        !device->base.KTCallbacks.pfnEscapeCb) {
        return;
    }
    struct {
        uint32_t handle;
        uint32_t timeout_ms;
    } req = { gem_bo, timeout_ms };
    struct topazgpu_escape esc;
    memset(&esc, 0, sizeof(esc));
    esc.magic = TOPAZGPU_ESC_MAGIC;
    esc.nr    = TOPAZGPU_NR_WAIT_SCANOUT_IDLE;
    esc.size  = (uint32_t)sizeof(req);
    memcpy(esc.data, &req, sizeof(req));

    D3DDDICB_ESCAPE cb;
    memset(&cb, 0, sizeof(cb));
    cb.hDevice               = device->base.hRTDevice.handle;
    cb.pPrivateDriverData    = &esc;
    cb.PrivateDriverDataSize = sizeof(esc);
    (void)device->base.KTCallbacks.pfnEscapeCb(device->base.pAdapter->hRTAdapter.handle, &cb);
}

HRESULT APIENTRY a740_dxgi_rotate_resource_identities(DXGI_DDI_ARG_ROTATE_RESOURCE_IDENTITIES *pArgs) {
    if (!pArgs || !pArgs->hDevice || pArgs->Resources <= 1u)
        return S_OK;

    A740D11Device *device = (A740D11Device *)(uintptr_t)pArgs->hDevice;
    device->base.lastFlipChainLength = pArgs->Resources;

    AcquireSRWLockExclusive(&device->base.viewListLock);
    A740D11Resource first = *(A740D11Resource *)(uintptr_t)pArgs->pResources[0];
    for (UINT i = 0; i + 1u < pArgs->Resources; i++) {
        A740D11Resource *curr = (A740D11Resource *)(uintptr_t)pArgs->pResources[i];
        A740D11Resource *next = (A740D11Resource *)(uintptr_t)pArgs->pResources[i + 1u];
        D3D10DDI_HRTRESOURCE rt = curr->base.hRTResource;
        TRITON_VIEWLINK *views  = curr->base.pViewList;
        *curr = *next;
        curr->base.hRTResource = rt;
        curr->base.pViewList   = views;
    }
    A740D11Resource *last = (A740D11Resource *)(uintptr_t)pArgs->pResources[pArgs->Resources - 1u];
    D3D10DDI_HRTRESOURCE rt = last->base.hRTResource;
    TRITON_VIEWLINK *views  = last->base.pViewList;
    *last = first;
    last->base.hRTResource = rt;
    last->base.pViewList   = views;
    A740D11Resource *new_back = (A740D11Resource *)(uintptr_t)pArgs->pResources[0];
    if (new_back) {
        new_back->needs_scanout_wait = (new_back->gem_bo != 0u) ? TRUE : FALSE;
        if (device->wsi_shell_mode && device->wsi_shell) {
            InterlockedExchange((volatile LONG *)&device->wsi_shell->current_slot, (LONG)new_back->wsi_slot);
        }
    }
    ReleaseSRWLockExclusive(&device->base.viewListLock);

    if (device->wsi_shell_mode)
        return S_OK;

    for (UINT i = 0; i < pArgs->Resources; i++) {
        A740D11Resource *r = (A740D11Resource *)(uintptr_t)pArgs->pResources[i];
        tritonResourceRecreateViews(&device->base, &r->base);
    }

    if (device->base.pUMCallbacks) {
        device->base.pUMCallbacks->pfnStateVsSrvCb(device->base.hRTCoreLayer, 0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT);
        device->base.pUMCallbacks->pfnStateGsSrvCb(device->base.hRTCoreLayer, 0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT);
        device->base.pUMCallbacks->pfnStatePsSrvCb(device->base.hRTCoreLayer, 0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT);
        if (device->base.uIfVersion >= D3D11_0_DDI_INTERFACE_VERSION) {
            device->base.pUMCallbacks->pfnStateHsSrvCb(device->base.hRTCoreLayer, 0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT);
            device->base.pUMCallbacks->pfnStateDsSrvCb(device->base.hRTCoreLayer, 0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT);
            device->base.pUMCallbacks->pfnStateCsSrvCb(device->base.hRTCoreLayer, 0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT);
            device->base.pUMCallbacks->pfnStateCsUavCb(device->base.hRTCoreLayer, 0, D3D11_PS_CS_UAV_REGISTER_COUNT);
        }
        device->base.pUMCallbacks->pfnStateOmRenderTargetsCb(device->base.hRTCoreLayer);
    }

    /* Defer scanout-idle wait until the first Clear/SetRenderTargets/Copy into new_back
     * so SwapChain->Present1() returns immediately before VSync (keeps full 120 Hz pacing
     * in Chromium/Viz while still blocking mid-scanout GMEM overwrites on 2-buffer chains). */
    return S_OK;
}

HRESULT APIENTRY a740_dxgi_resolve_shared_resource(DXGI_DDI_ARG_RESOLVESHAREDRESOURCE *pArgs) {
    if (!pArgs || !pArgs->hDevice)
        return E_INVALIDARG;
    A740D11Device *device = (A740D11Device *)(uintptr_t)pArgs->hDevice;
    if (device && device->base.pDev1) {
        if (FAILED(ID3D11Device1_GetDeviceRemovedReason(device->base.pDev1))) {
            device->base.presentFenceDisabled = TRUE;
            tritonSetError(&device->base, D3DDDIERR_DEVICEREMOVED);
            return D3DDDIERR_DEVICEREMOVED;
        }
        /* Non-blocking flush into KMD RING[2] FIFO stamps Bo->LastFence without
         * stalling the producer CPU thread on ResolveSharedResource! */
        if (FAILED(DXVK_IDXGIVkInteropDevice1_FlushRenderingCommands(device->base.pDev1)) &&
            device->base.pCtx1) {
            ID3D11DeviceContext1_Flush(device->base.pCtx1);
        }
        return S_OK;
    }
    return S_OK;
}

HRESULT APIENTRY a740_dxgi_offer_resources(DXGI_DDI_ARG_OFFERRESOURCES *pArgs) {
    if (pArgs && pArgs->hDevice && pArgs->Resources > 0u) {
        A740D11Device *device = (A740D11Device *)(uintptr_t)pArgs->hDevice;
        a740_reap_retired_vk(device, FALSE);
    }
    return S_OK;
}

HRESULT APIENTRY a740_dxgi_offer_resources1(DXGI_DDI_ARG_OFFERRESOURCES1 *pArgs) {
    if (pArgs && pArgs->hDevice && pArgs->Resources > 0u) {
        A740D11Device *device = (A740D11Device *)(uintptr_t)pArgs->hDevice;
        a740_reap_retired_vk(device, FALSE);
    }
    return S_OK;
}

HRESULT APIENTRY a740_dxgi_reclaim_resources(DXGI_DDI_ARG_RECLAIMRESOURCES *pArgs) {
    if (!pArgs)
        return E_INVALIDARG;
    for (UINT i = 0; i < pArgs->Resources; i++) {
        if (pArgs->pDiscarded)
            pArgs->pDiscarded[i] = FALSE;
    }
    return S_OK;
}

HRESULT APIENTRY a740_dxgi_reclaim_resources1(DXGI_DDI_ARG_RECLAIMRESOURCES1 *pArgs) {
    if (!pArgs)
        return E_INVALIDARG;
    for (UINT i = 0; i < pArgs->Resources; i++) {
        if (pArgs->pResults)
            pArgs->pResults[i] = D3DDDI_RECLAIM_RESULT_OK;
    }
    return S_OK;
}

HRESULT APIENTRY a740_dxgi_check_present_duration_support(DXGI_DDI_ARG_CHECKPRESENTDURATIONSUPPORT *pArgs) {
    if (!pArgs)
        return E_INVALIDARG;
    pArgs->ClosestSmallerDuration = 0u;
    pArgs->ClosestLargerDuration  = 0u;
    return S_OK;
}

HRESULT APIENTRY a740_dxgi_trim_residency_set(DXGI_DDI_ARG_TRIMRESIDENCYSET *pArgs) {
    if (pArgs && pArgs->hDevice) {
        A740D11Device *device = (A740D11Device *)(uintptr_t)pArgs->hDevice;
        a740_reap_retired_vk(device, FALSE);
        if (device->base.pDev1 &&
            SUCCEEDED(ID3D11Device1_GetDeviceRemovedReason(device->base.pDev1))) {
            DXVK_TrimMemory(device->base.pDev1);
        }
    }
    return S_OK;
}

static BOOL a740_dxgi_mpo_format_is_rgb(DXGI_FORMAT fmt) {
    switch (fmt) {
        case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        case DXGI_FORMAT_B8G8R8X8_UNORM:
        case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
            return TRUE;
        default:
            return FALSE;
    }
}

HRESULT APIENTRY a740_dxgi_check_mpo_colorspace_support(DXGI_DDI_ARG_CHECKMULTIPLANEOVERLAYCOLORSPACESUPPORT *pArgs) {
    if (!pArgs)
        return E_INVALIDARG;
    pArgs->Supported = FALSE;
    UINT cs = (UINT)pArgs->ColorSpace;
    if (a740_dxgi_mpo_format_is_rgb(pArgs->Format)) {
        /* 0=RGB_FULL_G22_NONE_P709, 1=RGB_STUDIO_G22_NONE_P709 */
        if (cs == 0u || cs == 1u) {
            pArgs->Supported = TRUE;
        }
    } else if (pArgs->Format == DXGI_FORMAT_NV12 && pArgs->VidPnSourceId == 0u) {
        /* 6/7=YCBCR_601, 8/9/14=YCBCR_709, 22=YCBCR_FULL_G22_NONE */
        if (cs == 6u || cs == 7u || cs == 8u || cs == 9u || cs == 14u || cs == 22u) {
            pArgs->Supported = TRUE;
        }
    }
    return S_OK;
}

HRESULT APIENTRY a740_dxgi_get_mpo_caps(DXGI_DDI_ARG_GETMULTIPLANEOVERLAYCAPS *pArgs) {
    if (!pArgs)
        return E_INVALIDARG;
    memset(&pArgs->MultiplaneOverlayCaps, 0, sizeof(pArgs->MultiplaneOverlayCaps));
    if (pArgs->VidPnSourceId == 0u) {
        /* SM8550 DPU 9.0 Target 0: 4 SSPP pairs = Group 0 (VIG0+1: YUV/Scaled) + Group 1 (DMA0..5: 3x 1:1 RGB) */
        pArgs->MultiplaneOverlayCaps.MaxPlanes           = 4u;
        pArgs->MultiplaneOverlayCaps.NumCapabilityGroups = 2u;
    } else {
        /* Target 1 (External DP on VIG2+VIG3): honest single-plane */
        pArgs->MultiplaneOverlayCaps.MaxPlanes           = 1u;
        pArgs->MultiplaneOverlayCaps.NumCapabilityGroups = 1u;
    }
    return S_OK;
}

HRESULT APIENTRY a740_dxgi_get_mpo_group_caps(DXGI_DDI_ARG_GETMULTIPLANEOVERLAYGROUPCAPS *pArgs) {
    if (!pArgs)
        return E_INVALIDARG;
    memset(&pArgs->MultiplaneOverlayGroupCaps, 0, sizeof(pArgs->MultiplaneOverlayGroupCaps));
    if (pArgs->VidPnSourceId == 0u && pArgs->GroupIndex == 0u) {
        /* Group 0: VIG0+VIG1 (RGB + YUV NV12 + QSEED4 bilinear scaling 0.25x..8.0x) */
        pArgs->MultiplaneOverlayGroupCaps.NumPlanes        = 1u;
        pArgs->MultiplaneOverlayGroupCaps.MaxStretchFactor = 8.0f;
        pArgs->MultiplaneOverlayGroupCaps.MaxShrinkFactor  = 0.25f;
        pArgs->MultiplaneOverlayGroupCaps.OverlayCaps      =
            DXGI_DDI_MULTIPLANE_OVERLAY_FEATURE_CAPS_RGB |
            DXGI_DDI_MULTIPLANE_OVERLAY_FEATURE_CAPS_YUV |
            DXGI_DDI_MULTIPLANE_OVERLAY_FEATURE_CAPS_BILINEAR_FILTER;
    } else if (pArgs->VidPnSourceId == 0u && pArgs->GroupIndex == 1u) {
        /* Group 1: DMA0+1, DMA2+3, DMA4+5 (3x 1:1 RGB/BGRA/RGBA + Premultiplied Alpha) */
        pArgs->MultiplaneOverlayGroupCaps.NumPlanes        = 3u;
        pArgs->MultiplaneOverlayGroupCaps.MaxStretchFactor = 1.0f;
        pArgs->MultiplaneOverlayGroupCaps.MaxShrinkFactor  = 1.0f;
        pArgs->MultiplaneOverlayGroupCaps.OverlayCaps      =
            DXGI_DDI_MULTIPLANE_OVERLAY_FEATURE_CAPS_RGB;
    } else {
        pArgs->MultiplaneOverlayGroupCaps.NumPlanes        = 1u;
        pArgs->MultiplaneOverlayGroupCaps.MaxStretchFactor = 1.0f;
        pArgs->MultiplaneOverlayGroupCaps.MaxShrinkFactor  = 1.0f;
        pArgs->MultiplaneOverlayGroupCaps.OverlayCaps      =
            DXGI_DDI_MULTIPLANE_OVERLAY_FEATURE_CAPS_RGB;
    }
    return S_OK;
}

HRESULT APIENTRY a740_dxgi_get_mpo_filter_range(void *pArgs) {
    (void)pArgs;
    return S_OK;
}

HRESULT APIENTRY a740_dxgi_check_mpo_support(DXGI_DDI_ARG_CHECKMULTIPLANEOVERLAYSUPPORT *pArgs) {
    if (!pArgs)
        return E_INVALIDARG;
    pArgs->Supported = FALSE;
    if (pArgs->NumPlaneInfo == 0u || pArgs->NumPlaneInfo > 4u || !pArgs->pPlaneInfo)
        return S_OK;
    if (pArgs->VidPnSourceId != 0u && pArgs->NumPlaneInfo > 1u)
        return S_OK;

    UINT vig_used = 0u;
    for (UINT i = 0u; i < pArgs->NumPlaneInfo; i++) {
        const struct DXGI_DDI_CHECK_MULTIPLANEOVERLAYSUPPORT_PLANE_INFO *pl = &pArgs->pPlaneInfo[i];
        A740D11Resource *res = (A740D11Resource *)(uintptr_t)pl->hResource;
        if (!res || res->is_optimal_shared)
            return S_OK;
        BOOL is_yuv = (res->base.Format == DXGI_FORMAT_NV12);
        if (!is_yuv && !a740_dxgi_mpo_format_is_rgb(res->base.Format))
            return S_OK;
        if (pl->PlaneAttributes.Rotation != DXGI_DDI_MODE_ROTATION_IDENTITY)
            return S_OK;
        if ((pl->PlaneAttributes.Flags & 3u) != 0u)
            return S_OK;
        LONG sw = pl->PlaneAttributes.SrcRect.right  - pl->PlaneAttributes.SrcRect.left;
        LONG sh = pl->PlaneAttributes.SrcRect.bottom - pl->PlaneAttributes.SrcRect.top;
        LONG dw = pl->PlaneAttributes.DstRect.right  - pl->PlaneAttributes.DstRect.left;
        LONG dh = pl->PlaneAttributes.DstRect.bottom - pl->PlaneAttributes.DstRect.top;
        if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0)
            return S_OK;
        BOOL scaled = (sw != dw || sh != dh);
        if (is_yuv || scaled) {
            if (pArgs->VidPnSourceId != 0u || vig_used >= 1u)
                return S_OK;
            if (dw > sw * 8 || sw > dw * 4 || dh > sh * 8 || sh > dh * 4)
                return S_OK;
            vig_used++;
        }
    }
    pArgs->Supported = TRUE;
    return S_OK;
}

static UINT a740_dxgi_mpo_compute_run_ahead(A740D11Device *device, A740D11Resource *first_res) {
    UINT chain_len = device->base.lastFlipChainLength;
    if (first_res && first_res->base.hKMAllocation != 0u) {
        if (device->base.presentLockInit)
            EnterCriticalSection(&device->base.presentLock);
        BOOL seen = FALSE;
        for (UINT i = 0u; i < device->recent_primary_count; i++) {
            if (device->recent_primary_allocs[i] == first_res->base.hKMAllocation) {
                seen = TRUE;
                break;
            }
        }
        if (!seen && device->recent_primary_count < 4u) {
            device->recent_primary_allocs[device->recent_primary_count++] = first_res->base.hKMAllocation;
        }
        if (device->recent_primary_count > chain_len)
            chain_len = device->recent_primary_count;
        if (device->base.presentLockInit)
            LeaveCriticalSection(&device->base.presentLock);
    }
    if (chain_len >= 2u) {
        UINT run_ahead = chain_len - 1u;
        if (run_ahead > TRITON_PRESENT_MAX_AHEAD - 1u)
            run_ahead = TRITON_PRESENT_MAX_AHEAD - 1u;
        return run_ahead;
    }
    return 1u;
}

HRESULT APIENTRY a740_dxgi_present_mpo(DXGI_DDI_ARG_PRESENTMULTIPLANEOVERLAY *pArgs) {
    if (!pArgs || !pArgs->hDevice)
        return E_INVALIDARG;
    A740D11Device *device = (A740D11Device *)(uintptr_t)pArgs->hDevice;
    A740_INFO("PresentMPO: planes=%u fl=0x%x int=%u",
              pArgs->PresentPlaneCount, (unsigned)pArgs->Flags.Value, (unsigned)pArgs->FlipInterval);
    if (!pArgs->pPresentPlanes || pArgs->PresentPlaneCount == 0u)
        return S_OK;

    A740D11Resource *first_res = NULL;
    UINT enabled_cnt = 0u;
    for (UINT i = 0u; i < pArgs->PresentPlaneCount; i++) {
        if (pArgs->pPresentPlanes[i].Enabled && pArgs->pPresentPlanes[i].hResource) {
            A740D11Resource *r = (A740D11Resource *)(uintptr_t)pArgs->pPresentPlanes[i].hResource;
            if (r && r->base.hKMAllocation != 0u) {
                if (!first_res) first_res = r;
                enabled_cnt++;
            }
        }
    }
    if (enabled_cnt == 0u)
        return S_OK;

    if (device->dxgi_callbacks && device->dxgi_callbacks->pfnPresentMultiplaneOverlayCb) {
        InterlockedIncrement(&device->base.presentInFlight);
        UINT run_ahead = a740_dxgi_mpo_compute_run_ahead(device, first_res);
        HRESULT hr = a740_sync_gpu_paced(device, run_ahead);
        if (SUCCEEDED(hr)) {
            if (device->base.presentLockInit)
                EnterCriticalSection(&device->base.kmCtxLock);
            hr = a740_ensure_km_context_locked(device);
            if (SUCCEEDED(hr)) {
                DXGIDDICB_PRESENT_MULTIPLANE_OVERLAY cb;
                memset(&cb, 0, sizeof(cb));
                cb.pDXGIContext = pArgs->pDXGIContext;
                cb.hContext     = device->base.hKMContext;
                DWORD out_cnt = 0u;
                for (UINT i = 0u; i < pArgs->PresentPlaneCount &&
                                  out_cnt < DXGI_DDI_MAX_MULTIPLANE_OVERLAY_ALLOCATIONS; i++) {
                    if (pArgs->pPresentPlanes[i].Enabled && pArgs->pPresentPlanes[i].hResource) {
                        A740D11Resource *r = (A740D11Resource *)(uintptr_t)pArgs->pPresentPlanes[i].hResource;
                        if (r && r->base.hKMAllocation != 0u) {
                            cb.AllocationInfo[out_cnt].PresentAllocation = r->base.hKMAllocation;
                            cb.AllocationInfo[out_cnt].SubResourceIndex  = pArgs->pPresentPlanes[i].SubResourceIndex;
                            out_cnt++;
                        }
                    }
                }
                cb.AllocationInfoCount = out_cnt;
                hr = device->dxgi_callbacks->pfnPresentMultiplaneOverlayCb(device->base.hRTDevice.handle, &cb);
            }
            if (device->base.presentLockInit)
                LeaveCriticalSection(&device->base.kmCtxLock);
        }
        InterlockedDecrement(&device->base.presentInFlight);
        if (SUCCEEDED(hr)) {
            if (device->retired_count > 0u)
                a740_reap_retired_vk(device, FALSE);
            tritonPerformAmortizedProcessing(&device->base);
        }
        return hr;
    }

    for (UINT i = 0u; i < pArgs->PresentPlaneCount; i++) {
        if (pArgs->pPresentPlanes[i].Enabled && pArgs->pPresentPlanes[i].hResource) {
            DXGI_DDI_ARG_PRESENT p0 = {0};
            p0.hDevice             = pArgs->hDevice;
            p0.hSurfaceToPresent   = pArgs->pPresentPlanes[i].hResource;
            p0.SrcSubResourceIndex = pArgs->pPresentPlanes[i].SubResourceIndex;
            p0.pDXGIContext        = pArgs->pDXGIContext;
            p0.Flags               = pArgs->Flags;
            p0.FlipInterval        = pArgs->FlipInterval;
            return a740_dxgi_present(&p0);
        }
    }
    return S_OK;
}

HRESULT APIENTRY a740_dxgi_present_mpo1(DXGI_DDI_ARG_PRESENTMULTIPLANEOVERLAY1 *pArgs) {
    if (!pArgs || !pArgs->hDevice)
        return E_INVALIDARG;
    A740D11Device *device = (A740D11Device *)(uintptr_t)pArgs->hDevice;
    A740_INFO("PresentMPO1: planes=%u fl=0x%x int=%u",
              pArgs->PresentPlaneCount, (unsigned)pArgs->Flags.Value, (unsigned)pArgs->FlipInterval);
    if (!pArgs->pPresentPlanes || pArgs->PresentPlaneCount == 0u)
        return S_OK;

    A740D11Resource *first_res = NULL;
    UINT enabled_cnt = 0u;
    for (UINT i = 0u; i < pArgs->PresentPlaneCount; i++) {
        if (pArgs->pPresentPlanes[i].Enabled && pArgs->pPresentPlanes[i].hResource) {
            A740D11Resource *r = (A740D11Resource *)(uintptr_t)pArgs->pPresentPlanes[i].hResource;
            if (r && r->base.hKMAllocation != 0u) {
                if (!first_res) first_res = r;
                enabled_cnt++;
            }
        }
    }
    if (device->dxgi_callbacks && device->dxgi_callbacks->pfnPresentMultiplaneOverlay1Cb) {
        InterlockedIncrement(&device->base.presentInFlight);
        HRESULT hr = S_OK;
        if (enabled_cnt > 0u) {
            UINT run_ahead = a740_dxgi_mpo_compute_run_ahead(device, first_res);
            hr = a740_sync_gpu_paced(device, run_ahead);
        }
        if (SUCCEEDED(hr)) {
            if (device->base.presentLockInit)
                EnterCriticalSection(&device->base.kmCtxLock);
            hr = a740_ensure_km_context_locked(device);
            if (SUCCEEDED(hr)) {
                UINT count = pArgs->PresentPlaneCount;
                if (count > 8u) count = 8u;
                DXGIDDI_MULTIPLANE_OVERLAY_PLANE_INFO  plane_infos[8];
                DXGIDDI_MULTIPLANE_OVERLAY_PLANE_INFO *plane_ptrs[8];
                HANDLE        ctx_list[8];
                D3DKMT_HANDLE alloc_list[8];
                memset(plane_infos, 0, sizeof(plane_infos));
                for (UINT i = 0u; i < count; i++) {
                    plane_ptrs[i] = &plane_infos[i];
                    /* Windows 11 d3d11.dll (pfnPresentMultiplaneOverlay1Cb) unconditionally
                     * dereferences ppPresentPlanes[0]->pContextList[0] when ALL planes are
                     * disabled (ContextCount==0, e.g. ESC exiting fullscreen MPO), crashing
                     * dwm.exe with 0xc0000005 if pContextList is NULL! Always provide a valid
                     * context handle on every plane entry while leaving pAllocationList NULL
                     * for disabled planes. */
                    ctx_list[i]                 = device->base.hKMContext;
                    plane_infos[i].ContextCount = 1u;
                    plane_infos[i].pContextList = &ctx_list[i];
                    if (pArgs->pPresentPlanes[i].Enabled && pArgs->pPresentPlanes[i].hResource) {
                        A740D11Resource *r = (A740D11Resource *)(uintptr_t)pArgs->pPresentPlanes[i].hResource;
                        if (r && r->base.hKMAllocation != 0u) {
                            alloc_list[i] = r->base.hKMAllocation;
                            plane_infos[i].pAllocationList = &alloc_list[i];
                        }
                    }
                }
                DXGIDDICB_PRESENT_MULTIPLANE_OVERLAY1 cb;
                memset(&cb, 0, sizeof(cb));
                cb.pDXGIContext      = pArgs->pDXGIContext;
                cb.PresentPlaneCount = (DWORD)count;
                cb.ppPresentPlanes   = plane_ptrs;
                hr = device->dxgi_callbacks->pfnPresentMultiplaneOverlay1Cb(device->base.hRTDevice.handle, &cb);
            }
            if (device->base.presentLockInit)
                LeaveCriticalSection(&device->base.kmCtxLock);
        }
        InterlockedDecrement(&device->base.presentInFlight);
        if (SUCCEEDED(hr)) {
            if (device->retired_count > 0u)
                a740_reap_retired_vk(device, FALSE);
            tritonPerformAmortizedProcessing(&device->base);
        }
        return hr;
    }

    if (device->dxgi_callbacks && device->dxgi_callbacks->pfnPresentMultiplaneOverlayCb) {
        InterlockedIncrement(&device->base.presentInFlight);
        UINT run_ahead = a740_dxgi_mpo_compute_run_ahead(device, first_res);
        HRESULT hr = a740_sync_gpu_paced(device, run_ahead);
        if (SUCCEEDED(hr)) {
            if (device->base.presentLockInit)
                EnterCriticalSection(&device->base.kmCtxLock);
            hr = a740_ensure_km_context_locked(device);
            if (SUCCEEDED(hr)) {
                DXGIDDICB_PRESENT_MULTIPLANE_OVERLAY cb;
                memset(&cb, 0, sizeof(cb));
                cb.pDXGIContext = pArgs->pDXGIContext;
                cb.hContext     = device->base.hKMContext;
                DWORD out_cnt = 0u;
                for (UINT i = 0u; i < pArgs->PresentPlaneCount &&
                                  out_cnt < DXGI_DDI_MAX_MULTIPLANE_OVERLAY_ALLOCATIONS; i++) {
                    if (pArgs->pPresentPlanes[i].Enabled && pArgs->pPresentPlanes[i].hResource) {
                        A740D11Resource *r = (A740D11Resource *)(uintptr_t)pArgs->pPresentPlanes[i].hResource;
                        if (r && r->base.hKMAllocation != 0u) {
                            cb.AllocationInfo[out_cnt].PresentAllocation = r->base.hKMAllocation;
                            cb.AllocationInfo[out_cnt].SubResourceIndex  = pArgs->pPresentPlanes[i].SubResourceIndex;
                            out_cnt++;
                        }
                    }
                }
                cb.AllocationInfoCount = out_cnt;
                hr = device->dxgi_callbacks->pfnPresentMultiplaneOverlayCb(device->base.hRTDevice.handle, &cb);
            }
            if (device->base.presentLockInit)
                LeaveCriticalSection(&device->base.kmCtxLock);
        }
        InterlockedDecrement(&device->base.presentInFlight);
        if (SUCCEEDED(hr)) {
            if (device->retired_count > 0u)
                a740_reap_retired_vk(device, FALSE);
            tritonPerformAmortizedProcessing(&device->base);
        }
        return hr;
    }

    for (UINT i = 0u; i < pArgs->PresentPlaneCount; i++) {
        if (pArgs->pPresentPlanes[i].Enabled && pArgs->pPresentPlanes[i].hResource) {
            DXGI_DDI_ARG_PRESENT p0 = {0};
            p0.hDevice             = pArgs->hDevice;
            p0.hSurfaceToPresent   = pArgs->pPresentPlanes[i].hResource;
            p0.SrcSubResourceIndex = pArgs->pPresentPlanes[i].SubResourceIndex;
            p0.pDXGIContext        = pArgs->pDXGIContext;
            p0.Flags               = pArgs->Flags;
            p0.FlipInterval        = pArgs->FlipInterval;
            return a740_dxgi_present(&p0);
        }
    }
    return S_OK;
}
