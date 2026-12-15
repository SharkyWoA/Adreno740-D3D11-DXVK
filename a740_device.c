/*
 * Adreno 740 Pure-DXVK WDDM D3D11 UMD — Device Lifecycle & DDI Table Setup
 * SPDX-License-Identifier: AGPL-3.0-or-later
 * Adapted from Droid-VM/virtio-d3d11 device.c.
 */
#define INITGUID
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdlib.h>
#include <string.h>

#include "a740_d11_common.h"
#include "a740_dxvk.h"
#include "a740_vk_bootstrap.h"

const char *a740_vk_result_str(VkResult result) {
    switch (result) {
        case VK_SUCCESS:                        return "VK_SUCCESS";
        case VK_NOT_READY:                      return "VK_NOT_READY";
        case VK_TIMEOUT:                        return "VK_TIMEOUT";
        case VK_ERROR_OUT_OF_HOST_MEMORY:       return "VK_ERROR_OUT_OF_HOST_MEMORY";
        case VK_ERROR_OUT_OF_DEVICE_MEMORY:     return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
        case VK_ERROR_INITIALIZATION_FAILED:    return "VK_ERROR_INITIALIZATION_FAILED";
        case VK_ERROR_DEVICE_LOST:              return "VK_ERROR_DEVICE_LOST";
        case VK_ERROR_MEMORY_MAP_FAILED:        return "VK_ERROR_MEMORY_MAP_FAILED";
        case VK_ERROR_EXTENSION_NOT_PRESENT:    return "VK_ERROR_EXTENSION_NOT_PRESENT";
        case VK_ERROR_FEATURE_NOT_PRESENT:      return "VK_ERROR_FEATURE_NOT_PRESENT";
        case VK_ERROR_INCOMPATIBLE_DRIVER:      return "VK_ERROR_INCOMPATIBLE_DRIVER";
        case VK_ERROR_FORMAT_NOT_SUPPORTED:     return "VK_ERROR_FORMAT_NOT_SUPPORTED";
        case VK_ERROR_INVALID_EXTERNAL_HANDLE:  return "VK_ERROR_INVALID_EXTERNAL_HANDLE";
        case VK_ERROR_INVALID_DRM_FORMAT_MODIFIER_PLANE_LAYOUT_EXT:
            return "VK_ERROR_INVALID_DRM_FORMAT_MODIFIER_PLANE_LAYOUT_EXT";
        default:                                return "VK_RESULT_OTHER";
    }
}

SIZE_T APIENTRY a740_calc_device_size(
    D3D10DDI_HADAPTER hAdapter, const D3D10DDIARG_CALCPRIVATEDEVICESIZE *pArgs)
{
    (void)hAdapter; (void)pArgs;
    const SIZE_T min_sz = 4096;
    return sizeof(A740D11Device) > min_sz ? sizeof(A740D11Device) : min_sz;
}

/* Synchronously flush DXVK's async CS thread and submit Vulkan command buffers
 * to KMD RING[2] FIFO when this device owns/opens cross-process shared resources
 * (DComp / DWM / WinUI). Do NOT stall the CPU waiting for GPU idle here —
 * blocking on every pfnFlush() breaks CPU/GPU pipelining and causes visible
 * window-drag jitter. Explicit CPU->GPU completion fences remain on Present,
 * Blt1(Present), ReleaseResource (KeyedMutex), ResolveSharedResource, and
 * DestroyResource(external_vk). */
static void a740_flush_context_impl(A740D11Device *device) {
    if (!device || !device->base.pCtx1)
        return;
    if (device->base.pDev1 && FAILED(ID3D11Device1_GetDeviceRemovedReason(device->base.pDev1))) {
        device->base.presentFenceDisabled = TRUE;
        tritonSetError(&device->base, (HRESULT)0x88760870L /* D3DDDIERR_DEVICEREMOVED */);
        return;
    }
    if (InterlockedCompareExchange(&device->has_shared_resources, 0, 0) != 0 && device->base.pDev1) {
        if (FAILED(DXVK_IDXGIVkInteropDevice1_FlushRenderingCommands(device->base.pDev1)))
            ID3D11DeviceContext1_Flush(device->base.pCtx1);
    } else {
        ID3D11DeviceContext1_Flush(device->base.pCtx1);
    }
    if (device->base.pDev1 && FAILED(ID3D11Device1_GetDeviceRemovedReason(device->base.pDev1))) {
        device->base.presentFenceDisabled = TRUE;
        tritonSetError(&device->base, (HRESULT)0x88760870L /* D3DDDIERR_DEVICEREMOVED */);
        return;
    }
    if (device->retired_count > 0u)
        a740_reap_retired_vk(device, FALSE);
    tritonPerformAmortizedProcessing(&device->base);
}

static VOID APIENTRY a740_flush(D3D10DDI_HDEVICE hDevice) {
    a740_flush_context_impl((A740D11Device *)hDevice.pDrvPrivate);
}

static BOOL APIENTRY a740_flush11_1(D3D10DDI_HDEVICE hDevice, UINT FlushFlags) {
    (void)FlushFlags;
    A740D11Device *device = (A740D11Device *)hDevice.pDrvPrivate;
    if (!device || !device->base.pCtx1)
        return FALSE;
    a740_flush_context_impl(device);
    return TRUE;
}

static BOOL APIENTRY a740_flush_wddm2_0(D3D10DDI_HDEVICE hDevice, UINT ContextType, UINT FlushFlags) {
    (void)ContextType;
    return a740_flush11_1(hDevice, FlushFlags);
}

typedef struct A740SyncTokenCallCtx {
    A740D11Device        *device;
    PFND3DDDI_SYNCTOKENCB cb;
} A740SyncTokenCallCtx;

static int32_t a740_sync_token_submit_cb(void *vctx, void *sync_token, void *broadcast_ctx) {
    A740SyncTokenCallCtx *c = (A740SyncTokenCallCtx *)vctx;
    A740D11Device *device = c->device;
    D3DDDICB_SYNCTOKEN st;
    memset(&st, 0, sizeof(st));
    st.hSyncToken = (HANDLE)sync_token;
    if (broadcast_ctx) {
        HANDLE hCtx = (HANDLE)broadcast_ctx;
        st.BroadcastContextCount = 1u;
        st.BroadcastContextArray = &hCtx;
        if (device->base.presentLockInit)
            EnterCriticalSection(&device->base.kmCtxLock);
        HRESULT hr = c->cb(device->base.hRTDevice.handle, &st);
        if (device->base.presentLockInit)
            LeaveCriticalSection(&device->base.kmCtxLock);
        return (int32_t)hr;
    }
    return (int32_t)c->cb(device->base.hRTDevice.handle, &st);
}

static void *a740_sync_token_ensure_ctx_cb(void *vctx) {
    A740SyncTokenCallCtx *c = (A740SyncTokenCallCtx *)vctx;
    A740D11Device *device = c->device;
    HANDLE hCtx = NULL;
    if (device->base.presentLockInit)
        EnterCriticalSection(&device->base.kmCtxLock);
    if (SUCCEEDED(a740_ensure_km_context_locked(device)))
        hCtx = device->base.hKMContext;
    if (device->base.presentLockInit)
        LeaveCriticalSection(&device->base.kmCtxLock);
    return (void *)hCtx;
}

static void a740_dispatch_sync_token(
    A740D11Device *device, HANDLE hSync, BOOL is_release, BOOL report_error)
{
    if (!device || !hSync)
        return;

    PFND3DDDI_SYNCTOKENCB cb = is_release
        ? device->base.KTCallbacks.pfnReleaseResourceCb
        : device->base.KTCallbacks.pfnAcquireResourceCb;
    if (!cb)
        return;

    A740SyncTokenCallCtx call_ctx = {
        .device = device,
        .cb     = cb,
    };
    int32_t needs_ctx = (int32_t)InterlockedCompareExchange(
        &device->sync_token_needs_ctx, 0, 0);
    HRESULT hr = (HRESULT)a740_d11_dispatch_sync_token(
        &call_ctx,
        (void *)hSync,
        &needs_ctx,
        a740_sync_token_submit_cb,
        device->base.KTCallbacks.pfnCreateContextCb ? a740_sync_token_ensure_ctx_cb : NULL);
    if (needs_ctx != 0)
        InterlockedExchange(&device->sync_token_needs_ctx, 1);

    if (FAILED(hr)) {
        A740_ERR("%s: sync-token callback failed hr=0x%08lx (needs_ctx=%ld)",
                 is_release ? "ReleaseResource" : "AcquireResource",
                 (unsigned long)hr, (long)needs_ctx);
        if (report_error)
            tritonSetError(&device->base, hr);
    }
}

static VOID APIENTRY a740_acquire_resource(D3D10DDI_HDEVICE hDevice, D3D10DDI_HRESOURCE hRes, HANDLE hSync) {
    (void)hRes;
    A740D11Device *device = (A740D11Device *)hDevice.pDrvPrivate;
    if (!device)
        return;
    BOOL dev_removed = FALSE;
    if (device->base.pDev1) {
        if (FAILED(ID3D11Device1_GetDeviceRemovedReason(device->base.pDev1))) {
            device->base.presentFenceDisabled = TRUE;
            tritonSetError(&device->base, (HRESULT)0x88760870L /* D3DDDIERR_DEVICEREMOVED */);
            dev_removed = TRUE;
        } else {
            /* Flush queued DXVK commands before the acquire boundary so prior
             * commands on this device cannot reorder across the sync token. */
            if (FAILED(DXVK_IDXGIVkInteropDevice1_FlushRenderingCommands(device->base.pDev1)) &&
                device->base.pCtx1) {
                ID3D11DeviceContext1_Flush(device->base.pCtx1);
            }
        }
    }
    a740_dispatch_sync_token(device, hSync, FALSE, !dev_removed);
}

static VOID APIENTRY a740_release_resource(D3D10DDI_HDEVICE hDevice, D3D10DDI_HRESOURCE hRes, HANDLE hSync) {
    A740D11Device *device = (A740D11Device *)hDevice.pDrvPrivate;
    if (!device)
        return;
    if (device->av1_decoder_count > 0u && hRes.pDrvPrivate) {
        a740_video_flush_av1_for_resource(
            device, (const A740D11Resource *)hRes.pDrvPrivate, 0u, 0u);
    }
    BOOL dev_removed = FALSE;
    if (device->base.pDev1) {
        if (FAILED(ID3D11Device1_GetDeviceRemovedReason(device->base.pDev1))) {
            device->base.presentFenceDisabled = TRUE;
            tritonSetError(&device->base, (HRESULT)0x88760870L /* D3DDDIERR_DEVICEREMOVED */);
            dev_removed = TRUE;
        } else {
            /* Non-blocking flush into KMD RING[2] FIFO stamps Bo->LastFence
             * BEFORE releasing the WDDM 2.1 sync token to the consumer, without
             * stalling the producer CPU thread on KeyedMutex release! */
            if (FAILED(DXVK_IDXGIVkInteropDevice1_FlushRenderingCommands(device->base.pDev1)) &&
                device->base.pCtx1) {
                ID3D11DeviceContext1_Flush(device->base.pCtx1);
            }
        }
    }
    a740_dispatch_sync_token(device, hSync, TRUE, !dev_removed);
    if (!dev_removed && device->retired_count > 0u)
        a740_reap_retired_vk(device, FALSE);
}

/* Augment triton's DXVK-queried format support with D3D11.1 video decode/VP/encode
 * and display scanout capabilities for Adreno 740 + SM8550 Iris v3. */
VOID APIENTRY a740_check_format_support(D3D10DDI_HDEVICE hDevice, DXGI_FORMAT Format, UINT *pOut) {
    if (!pOut)
        return;
    tritonCheckFormatSupport(hDevice, Format, pOut);
    *pOut = a740_d11_augment_format_support((uint32_t)Format, *pOut);
}

static DXGI_FORMAT a740_direct_flip_canonical_format(DXGI_FORMAT fmt) {
    switch (fmt) {
        case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        case DXGI_FORMAT_B8G8R8A8_TYPELESS:
        case DXGI_FORMAT_B8G8R8X8_UNORM:
        case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
        case DXGI_FORMAT_B8G8R8X8_TYPELESS:
            return DXGI_FORMAT_B8G8R8A8_UNORM;
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        case DXGI_FORMAT_R8G8B8A8_TYPELESS:
            return DXGI_FORMAT_R8G8B8A8_UNORM;
        case DXGI_FORMAT_R10G10B10A2_UNORM:
        case DXGI_FORMAT_R10G10B10A2_TYPELESS:
            return DXGI_FORMAT_R10G10B10A2_UNORM;
        case DXGI_FORMAT_R16G16B16A16_FLOAT:
        case DXGI_FORMAT_R16G16B16A16_TYPELESS:
            return DXGI_FORMAT_R16G16B16A16_FLOAT;
        default:
            return DXGI_FORMAT_UNKNOWN;
    }
}

/* Accepts both DXVK-backed resources and zero-DXVK WSI Present-Only shell
 * resources (which have hKMAllocation != 0 and pResource == NULL) so Win11
 * Direct Flip / Independent Flip stays active for zero-copy Vulkan WSI. */
VOID APIENTRY a740_check_direct_flip_support(
    D3D10DDI_HDEVICE hDev, D3D10DDI_HRESOURCE hRes, D3D10DDI_HRESOURCE hRes2,
    UINT flags, BOOL *pSupported)
{
    (void)hDev; (void)flags;
    if (!pSupported)
        return;
    *pSupported = FALSE;

    PTRITON_RESOURCE r1 = (PTRITON_RESOURCE)hRes.pDrvPrivate;
    PTRITON_RESOURCE r2 = (PTRITON_RESOURCE)hRes2.pDrvPrivate;
    if (!r1 || !r2)
        return;
    if ((!r1->pResource && r1->hKMAllocation == 0) ||
        (!r2->pResource && r2->hKMAllocation == 0))
        return;
    if (r1->Dimension != D3D10DDIRESOURCE_TEXTURE2D ||
        r2->Dimension != D3D10DDIRESOURCE_TEXTURE2D)
        return;
    if (r1->Width == 0 || r1->Height == 0 ||
        r1->Width != r2->Width || r1->Height != r2->Height)
        return;
    if (r1->MipLevels > 1 || r2->MipLevels > 1 ||
        r1->ArraySize > 1 || r2->ArraySize > 1 ||
        r1->SampleDesc.Count > 1 || r2->SampleDesc.Count > 1)
        return;

    DXGI_FORMAT f1 = a740_direct_flip_canonical_format(r1->Format);
    DXGI_FORMAT f2 = a740_direct_flip_canonical_format(r2->Format);
    if (f1 == DXGI_FORMAT_UNKNOWN || f1 != f2)
        return;

    BOOL p1 = r1->IsPresentable || ((r1->BindFlags & D3D10_DDI_BIND_PRESENT) != 0);
    BOOL p2 = r2->IsPresentable || ((r2->BindFlags & D3D10_DDI_BIND_PRESENT) != 0);
    if (!p1 || !p2)
        return;

    *pSupported = TRUE;
}

/* =========================================================================
 * Turnip Vulkan WSI Zero-Copy Present-Only Shell DDI Stubs
 * Exact APIENTRY (__stdcall on x86 WOW64) signatures so stack cleanup matches.
 * ========================================================================= */
static VOID APIENTRY a740_wsi_flush(D3D10DDI_HDEVICE h) { (void)h; }
static BOOL APIENTRY a740_wsi_flush11_1(D3D10DDI_HDEVICE h, UINT f) { (void)h; (void)f; return TRUE; }
static BOOL APIENTRY a740_wsi_flush_wddm2_0(D3D10DDI_HDEVICE h, UINT ct, UINT f) { (void)h; (void)ct; (void)f; return TRUE; }
static VOID APIENTRY a740_wsi_acquire_resource(D3D10DDI_HDEVICE h, D3D10DDI_HRESOURCE r, HANDLE s) {
    (void)r;
    a740_dispatch_sync_token((A740D11Device *)h.pDrvPrivate, s, FALSE, TRUE);
}
static VOID APIENTRY a740_wsi_release_resource(D3D10DDI_HDEVICE h, D3D10DDI_HRESOURCE r, HANDLE s) {
    (void)r;
    a740_dispatch_sync_token((A740D11Device *)h.pDrvPrivate, s, TRUE, TRUE);
}
static SIZE_T APIENTRY a740_wsi_calc_blend_10(D3D10DDI_HDEVICE h, const D3D10_1_DDI_BLEND_DESC *d) { (void)h; (void)d; return sizeof(void *); }
static SIZE_T APIENTRY a740_wsi_calc_blend(D3D10DDI_HDEVICE h, const D3D11_1_DDI_BLEND_DESC *d) { (void)h; (void)d; return sizeof(void *); }
static VOID APIENTRY a740_wsi_create_blend_10(D3D10DDI_HDEVICE h, const D3D10_1_DDI_BLEND_DESC *d, D3D10DDI_HBLENDSTATE s, D3D10DDI_HRTBLENDSTATE rt) { (void)h; (void)d; (void)s; (void)rt; }
static VOID APIENTRY a740_wsi_create_blend(D3D10DDI_HDEVICE h, const D3D11_1_DDI_BLEND_DESC *d, D3D10DDI_HBLENDSTATE s, D3D10DDI_HRTBLENDSTATE rt) { (void)h; (void)d; (void)s; (void)rt; }
static VOID APIENTRY a740_wsi_destroy_blend(D3D10DDI_HDEVICE h, D3D10DDI_HBLENDSTATE s) { (void)h; (void)s; }
static VOID APIENTRY a740_wsi_set_blend(D3D10DDI_HDEVICE h, D3D10DDI_HBLENDSTATE s, const FLOAT bf[4], UINT sm) { (void)h; (void)s; (void)bf; (void)sm; }
static SIZE_T APIENTRY a740_wsi_calc_dss(D3D10DDI_HDEVICE h, const D3D10_DDI_DEPTH_STENCIL_DESC *d) { (void)h; (void)d; return sizeof(void *); }
static VOID APIENTRY a740_wsi_create_dss(D3D10DDI_HDEVICE h, const D3D10_DDI_DEPTH_STENCIL_DESC *d, D3D10DDI_HDEPTHSTENCILSTATE s, D3D10DDI_HRTDEPTHSTENCILSTATE rt) { (void)h; (void)d; (void)s; (void)rt; }
static VOID APIENTRY a740_wsi_destroy_dss(D3D10DDI_HDEVICE h, D3D10DDI_HDEPTHSTENCILSTATE s) { (void)h; (void)s; }
static VOID APIENTRY a740_wsi_set_dss(D3D10DDI_HDEVICE h, D3D10DDI_HDEPTHSTENCILSTATE s, UINT sr) { (void)h; (void)s; (void)sr; }
static SIZE_T APIENTRY a740_wsi_calc_rs_10(D3D10DDI_HDEVICE h, const D3D10_DDI_RASTERIZER_DESC *d) { (void)h; (void)d; return sizeof(void *); }
static SIZE_T APIENTRY a740_wsi_calc_rs(D3D10DDI_HDEVICE h, const D3D11_1_DDI_RASTERIZER_DESC *d) { (void)h; (void)d; return sizeof(void *); }
static SIZE_T APIENTRY a740_wsi_calc_rs_2_0(D3D10DDI_HDEVICE h, const D3DWDDM2_0DDI_RASTERIZER_DESC *d) { (void)h; (void)d; return sizeof(void *); }
static VOID APIENTRY a740_wsi_create_rs_10(D3D10DDI_HDEVICE h, const D3D10_DDI_RASTERIZER_DESC *d, D3D10DDI_HRASTERIZERSTATE s, D3D10DDI_HRTRASTERIZERSTATE rt) { (void)h; (void)d; (void)s; (void)rt; }
static VOID APIENTRY a740_wsi_create_rs(D3D10DDI_HDEVICE h, const D3D11_1_DDI_RASTERIZER_DESC *d, D3D10DDI_HRASTERIZERSTATE s, D3D10DDI_HRTRASTERIZERSTATE rt) { (void)h; (void)d; (void)s; (void)rt; }
static VOID APIENTRY a740_wsi_create_rs_2_0(D3D10DDI_HDEVICE h, const D3DWDDM2_0DDI_RASTERIZER_DESC *d, D3D10DDI_HRASTERIZERSTATE s, D3D10DDI_HRTRASTERIZERSTATE rt) { (void)h; (void)d; (void)s; (void)rt; }
static VOID APIENTRY a740_wsi_destroy_rs(D3D10DDI_HDEVICE h, D3D10DDI_HRASTERIZERSTATE s) { (void)h; (void)s; }
static VOID APIENTRY a740_wsi_set_rs(D3D10DDI_HDEVICE h, D3D10DDI_HRASTERIZERSTATE s) { (void)h; (void)s; }
static SIZE_T APIENTRY a740_wsi_calc_sampler(D3D10DDI_HDEVICE h, const D3D10_DDI_SAMPLER_DESC *d) { (void)h; (void)d; return sizeof(void *); }
static VOID APIENTRY a740_wsi_create_sampler(D3D10DDI_HDEVICE h, const D3D10_DDI_SAMPLER_DESC *d, D3D10DDI_HSAMPLER s, D3D10DDI_HRTSAMPLER rt) { (void)h; (void)d; (void)s; (void)rt; }
static VOID APIENTRY a740_wsi_destroy_sampler(D3D10DDI_HDEVICE h, D3D10DDI_HSAMPLER s) { (void)h; (void)s; }
static VOID APIENTRY a740_wsi_set_samplers(D3D10DDI_HDEVICE h, UINT a, UINT b, const D3D10DDI_HSAMPLER *s) { (void)h; (void)a; (void)b; (void)s; }
static VOID APIENTRY a740_wsi_set_srvs(D3D10DDI_HDEVICE h, UINT a, UINT b, const D3D10DDI_HSHADERRESOURCEVIEW *s) { (void)h; (void)a; (void)b; (void)s; }
static VOID APIENTRY a740_wsi_set_cbs_10(D3D10DDI_HDEVICE h, UINT a, UINT b, const D3D10DDI_HRESOURCE *s) { (void)h; (void)a; (void)b; (void)s; }
static VOID APIENTRY a740_wsi_set_cbs_11_1(D3D10DDI_HDEVICE h, UINT a, UINT b, const D3D10DDI_HRESOURCE *s, const UINT *c, const UINT *d) { (void)h; (void)a; (void)b; (void)s; (void)c; (void)d; }
static VOID APIENTRY a740_wsi_set_shader(D3D10DDI_HDEVICE h, D3D10DDI_HSHADER s) { (void)h; (void)s; }
static VOID APIENTRY a740_wsi_set_rts(D3D10DDI_HDEVICE h, const D3D10DDI_HRENDERTARGETVIEW *r, UINT a, UINT b, D3D10DDI_HDEPTHSTENCILVIEW d, const D3D11DDI_HUNORDEREDACCESSVIEW *u, const UINT *c, UINT e, UINT f, UINT g, UINT k) { (void)h; (void)r; (void)a; (void)b; (void)d; (void)u; (void)c; (void)e; (void)f; (void)g; (void)k; }
static VOID APIENTRY a740_wsi_set_uavs(D3D10DDI_HDEVICE h, UINT a, UINT b, const D3D11DDI_HUNORDEREDACCESSVIEW *u, const UINT *c) { (void)h; (void)a; (void)b; (void)u; (void)c; }
static VOID APIENTRY a740_wsi_set_viewports(D3D10DDI_HDEVICE h, UINT a, UINT b, const D3D10_DDI_VIEWPORT *v) { (void)h; (void)a; (void)b; (void)v; }
static VOID APIENTRY a740_wsi_set_scissors(D3D10DDI_HDEVICE h, UINT a, UINT b, const D3D10_DDI_RECT *r) { (void)h; (void)a; (void)b; (void)r; }
static VOID APIENTRY a740_wsi_set_topology(D3D10DDI_HDEVICE h, D3D10_DDI_PRIMITIVE_TOPOLOGY t) { (void)h; (void)t; }
static VOID APIENTRY a740_wsi_set_layout(D3D10DDI_HDEVICE h, D3D10DDI_HELEMENTLAYOUT l) { (void)h; (void)l; }
static VOID APIENTRY a740_wsi_set_vbs(D3D10DDI_HDEVICE h, UINT a, UINT b, const D3D10DDI_HRESOURCE *r, const UINT *s, const UINT *o) { (void)h; (void)a; (void)b; (void)r; (void)s; (void)o; }
static VOID APIENTRY a740_wsi_set_ib(D3D10DDI_HDEVICE h, D3D10DDI_HRESOURCE r, DXGI_FORMAT f, UINT o) { (void)h; (void)r; (void)f; (void)o; }
static VOID APIENTRY a740_wsi_set_so(D3D10DDI_HDEVICE h, UINT a, UINT b, const D3D10DDI_HRESOURCE *r, const UINT *o) { (void)h; (void)a; (void)b; (void)r; (void)o; }
static VOID APIENTRY a740_wsi_set_pred(D3D10DDI_HDEVICE h, D3D10DDI_HQUERY q, BOOL v) { (void)h; (void)q; (void)v; }
static SIZE_T APIENTRY a740_wsi_calc_query(D3D10DDI_HDEVICE h, const D3D10DDIARG_CREATEQUERY *a) { (void)h; (void)a; return sizeof(void *); }
static SIZE_T APIENTRY a740_wsi_calc_query_2_0(D3D10DDI_HDEVICE h, const D3DWDDM2_0DDIARG_CREATEQUERY *a) { (void)h; (void)a; return sizeof(void *); }
static VOID APIENTRY a740_wsi_create_query(D3D10DDI_HDEVICE h, const D3D10DDIARG_CREATEQUERY *a, D3D10DDI_HQUERY q, D3D10DDI_HRTQUERY rt) { (void)h; (void)a; (void)q; (void)rt; }
static VOID APIENTRY a740_wsi_create_query_2_0(D3D10DDI_HDEVICE h, const D3DWDDM2_0DDIARG_CREATEQUERY *a, D3D10DDI_HQUERY q, D3D10DDI_HRTQUERY rt) { (void)h; (void)a; (void)q; (void)rt; }
static VOID APIENTRY a740_wsi_destroy_query(D3D10DDI_HDEVICE h, D3D10DDI_HQUERY q) { (void)h; (void)q; }
static VOID APIENTRY a740_wsi_query_begin_end(D3D10DDI_HDEVICE h, D3D10DDI_HQUERY q) { (void)h; (void)q; }
static VOID APIENTRY a740_wsi_query_get_data(D3D10DDI_HDEVICE h, D3D10DDI_HQUERY q, VOID *pData, UINT sz, UINT fl) {
    (void)h; (void)q; (void)fl;
    if (pData && sz > 0u) {
        memset(pData, 0, sz);
        if (sz == sizeof(BOOL))
            *(BOOL *)pData = TRUE;
    }
}
static VOID APIENTRY a740_wsi_discard(D3D10DDI_HDEVICE h, D3D11DDI_HANDLETYPE t, VOID *v, const D3D10_DDI_RECT *r, UINT n) { (void)h; (void)t; (void)v; (void)r; (void)n; }
static VOID APIENTRY a740_wsi_clear_rtv(D3D10DDI_HDEVICE h, D3D10DDI_HRENDERTARGETVIEW v, FLOAT c[4]) { (void)h; (void)v; (void)c; }
static VOID APIENTRY a740_wsi_clear_dsv(D3D10DDI_HDEVICE h, D3D10DDI_HDEPTHSTENCILVIEW v, UINT fl, FLOAT d, UINT8 s) { (void)h; (void)v; (void)fl; (void)d; (void)s; }
static VOID APIENTRY a740_wsi_clear_view(D3D10DDI_HDEVICE h, D3D11DDI_HANDLETYPE t, VOID *v, const FLOAT c[4], const D3D10_DDI_RECT *r, UINT n) { (void)h; (void)t; (void)v; (void)c; (void)r; (void)n; }
static VOID APIENTRY a740_wsi_res_copy(D3D10DDI_HDEVICE h, D3D10DDI_HRESOURCE d, D3D10DDI_HRESOURCE s) { (void)h; (void)d; (void)s; }
static VOID APIENTRY a740_wsi_res_copy_region(D3D10DDI_HDEVICE h, D3D10DDI_HRESOURCE d, UINT ds, UINT dx, UINT dy, UINT dz, D3D10DDI_HRESOURCE s, UINT ss, const D3D10_DDI_BOX *b) { (void)h; (void)d; (void)ds; (void)dx; (void)dy; (void)dz; (void)s; (void)ss; (void)b; }
static VOID APIENTRY a740_wsi_res_copy_region_11_1(D3D10DDI_HDEVICE h, D3D10DDI_HRESOURCE d, UINT ds, UINT dx, UINT dy, UINT dz, D3D10DDI_HRESOURCE s, UINT ss, const D3D10_DDI_BOX *b, UINT fl) { (void)h; (void)d; (void)ds; (void)dx; (void)dy; (void)dz; (void)s; (void)ss; (void)b; (void)fl; }

/* Populate triton's process-global s_fmtCache / s_msaaCache ONCE from real
 * DXVK + Turnip hardware capabilities, then immediately destroy the temporary
 * DXVK device and VkInstance so zero-copy Vulkan WSI runs with ZERO persistent
 * DXVK threads, ZERO second Turnip VkDevice, and ZERO second SMMU ASID while
 * 100% satisfying Windows 11 d3d11.dll's strict FL10/FL11 format validation. */
static HRESULT a740_wsi_warm_format_cache_once(void) {
    static volatile LONG s_warm_state = 0; /* 0=cold, 1=warming, 2=warm */
    LONG st = InterlockedCompareExchange(&s_warm_state, 0, 0);
    if (st == 2)
        return S_OK;
    if (InterlockedCompareExchange(&s_warm_state, 1, 0) != 0) {
        while (InterlockedCompareExchange(&s_warm_state, 0, 0) == 1)
            SwitchToThread();
        return (InterlockedCompareExchange(&s_warm_state, 0, 0) == 2) ? S_OK : E_FAIL;
    }

    HRESULT hr = E_FAIL;
    VkInstance vk_inst = VK_NULL_HANDLE;
    PFN_vkDestroyInstance vk_DestroyInstance = NULL;
    IDXGIAdapter *dxvk_adapter = NULL;
    ID3D11Device *raw_dev = NULL;
    ID3D11DeviceContext *raw_ctx = NULL;
    ID3D11Device1 *pDev1 = NULL;
    ID3D11Device3 *pDev3 = NULL;
    TRITON_DEVICE *tmp = (TRITON_DEVICE *)calloc(1, sizeof(*tmp));
    if (!tmp) {
        hr = E_OUTOFMEMORY;
        goto out;
    }

    PFN_vkGetInstanceProcAddr gipa = a740_vk_get_shim_gipa();
    if (!gipa)
        goto out;
    PFN_vkCreateInstance vk_CreateInstance = (PFN_vkCreateInstance)gipa(VK_NULL_HANDLE, "vkCreateInstance");
    if (!vk_CreateInstance)
        goto out;

    VkApplicationInfo app_info = {
        .sType              = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName   = "Adreno740 WSI Format Probe",
        .applicationVersion = 1,
        .pEngineName        = "Adreno740 DXVK UMD",
        .engineVersion      = VK_MAKE_API_VERSION(0, 2, 13, 0),
#ifdef VK_API_VERSION_1_4
        .apiVersion         = VK_API_VERSION_1_4,
#else
        .apiVersion         = VK_API_VERSION_1_3,
#endif
    };
    VkInstanceCreateInfo inst_info = {
        .sType            = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &app_info,
    };
    if (vk_CreateInstance(&inst_info, NULL, &vk_inst) != VK_SUCCESS || vk_inst == VK_NULL_HANDLE)
        goto out;
    vk_DestroyInstance = (PFN_vkDestroyInstance)gipa(vk_inst, "vkDestroyInstance");

    A740VkInstanceInfo dxvk_inst_info = {
        .loader_proc = gipa,
        .instance    = vk_inst,
    };
    IDXGIFactory4 *factory = NULL;
    hr = DXVK_CreateDXGIFactory(&dxvk_inst_info, &IID_IDXGIFactory4, (void **)&factory);
    if (FAILED(hr) || !factory)
        goto out;
    hr = IDXGIFactory4_EnumAdapters(factory, 0, &dxvk_adapter);
    IDXGIFactory4_Release(factory);
    if (FAILED(hr) || !dxvk_adapter)
        goto out;

    D3D_FEATURE_LEVEL req_fl = D3D_FEATURE_LEVEL_11_0;
    D3D_FEATURE_LEVEL got_fl = D3D_FEATURE_LEVEL_11_0;
    hr = D3D11CreateDevice(dxvk_adapter, D3D_DRIVER_TYPE_UNKNOWN, NULL, 0,
                           &req_fl, 1, D3D11_SDK_VERSION,
                           &raw_dev, &got_fl, &raw_ctx);
    if (FAILED(hr) || !raw_dev)
        goto out;

    hr = ID3D11Device_QueryInterface(raw_dev, &IID_ID3D11Device1, (void **)&pDev1);
    if (FAILED(hr) || !pDev1)
        goto out;
    if (FAILED(ID3D11Device_QueryInterface(raw_dev, &IID_ID3D11Device3, (void **)&pDev3)))
        pDev3 = NULL;

    tmp->pDev1 = pDev1;
    tmp->pDev3 = pDev3;
    D3D10DDI_HDEVICE hTmp = { .pDrvPrivate = tmp };
    static const UINT kSampleCounts[] = { 1u, 2u, 4u, 8u, 16u };
    for (UINT fmt = 0u; fmt <= 192u; fmt++) {
        UINT sup = 0u;
        tritonCheckFormatSupport(hTmp, (DXGI_FORMAT)fmt, &sup);
        for (UINT si = 0u; si < (UINT)ARRAY_SIZE(kSampleCounts); si++) {
            UINT q = 0u;
            tritonCheckMultisampleQualityLevels(hTmp, (DXGI_FORMAT)fmt, kSampleCounts[si], &q);
        }
    }
    hr = S_OK;

out:
    if (pDev3) ID3D11Device3_Release(pDev3);
    if (pDev1) ID3D11Device1_Release(pDev1);
    if (raw_ctx) ID3D11DeviceContext_Release(raw_ctx);
    if (raw_dev) ID3D11Device_Release(raw_dev);
    if (dxvk_adapter) IDXGIAdapter_Release(dxvk_adapter);
    if (vk_inst && vk_DestroyInstance) vk_DestroyInstance(vk_inst, NULL);
    free(tmp);
    InterlockedExchange(&s_warm_state, SUCCEEDED(hr) ? 2 : 0);
    return hr;
}

static void a740_fill_wsi_shell_device_funcs(D3D10DDIARG_CREATEDEVICE *pArgs) {
    D3D11DDI_DEVICEFUNCS *p = pArgs->p11DeviceFuncs;
    p->pfnCalcPrivateResourceSize       = a740_calc_resource_size;
    p->pfnCalcPrivateOpenedResourceSize = a740_calc_opened_resource_size;
    p->pfnCreateResource                = a740_create_resource;
    p->pfnOpenResource                  = a740_open_resource;
    p->pfnDestroyResource               = a740_destroy_resource;
    p->pfnCheckFormatSupport            = a740_check_format_support;
    p->pfnDestroyDevice                 = a740_destroy_device;
    p->pfnFlush                         = a740_wsi_flush;

    p->pfnCalcPrivateBlendStateSize        = a740_wsi_calc_blend_10;
    p->pfnCreateBlendState                 = a740_wsi_create_blend_10;
    p->pfnDestroyBlendState                = a740_wsi_destroy_blend;
    p->pfnSetBlendState                    = a740_wsi_set_blend;
    p->pfnCalcPrivateDepthStencilStateSize = a740_wsi_calc_dss;
    p->pfnCreateDepthStencilState          = a740_wsi_create_dss;
    p->pfnDestroyDepthStencilState         = a740_wsi_destroy_dss;
    p->pfnSetDepthStencilState             = a740_wsi_set_dss;
    p->pfnCalcPrivateRasterizerStateSize   = a740_wsi_calc_rs_10;
    p->pfnCreateRasterizerState            = a740_wsi_create_rs_10;
    p->pfnDestroyRasterizerState           = a740_wsi_destroy_rs;
    p->pfnSetRasterizerState               = a740_wsi_set_rs;
    p->pfnCalcPrivateSamplerSize           = a740_wsi_calc_sampler;
    p->pfnCreateSampler                    = a740_wsi_create_sampler;
    p->pfnDestroySampler                   = a740_wsi_destroy_sampler;
    p->pfnVsSetSamplers                    = a740_wsi_set_samplers;
    p->pfnPsSetSamplers                    = a740_wsi_set_samplers;
    p->pfnGsSetSamplers                    = a740_wsi_set_samplers;
    p->pfnHsSetSamplers                    = a740_wsi_set_samplers;
    p->pfnDsSetSamplers                    = a740_wsi_set_samplers;
    p->pfnCsSetSamplers                    = a740_wsi_set_samplers;
    p->pfnVsSetShaderResources             = a740_wsi_set_srvs;
    p->pfnPsSetShaderResources             = a740_wsi_set_srvs;
    p->pfnGsSetShaderResources             = a740_wsi_set_srvs;
    p->pfnHsSetShaderResources             = a740_wsi_set_srvs;
    p->pfnDsSetShaderResources             = a740_wsi_set_srvs;
    p->pfnCsSetShaderResources             = a740_wsi_set_srvs;
    p->pfnVsSetConstantBuffers             = a740_wsi_set_cbs_10;
    p->pfnPsSetConstantBuffers             = a740_wsi_set_cbs_10;
    p->pfnGsSetConstantBuffers             = a740_wsi_set_cbs_10;
    p->pfnHsSetConstantBuffers             = a740_wsi_set_cbs_10;
    p->pfnDsSetConstantBuffers             = a740_wsi_set_cbs_10;
    p->pfnCsSetConstantBuffers             = a740_wsi_set_cbs_10;
    p->pfnVsSetShader                      = a740_wsi_set_shader;
    p->pfnPsSetShader                      = a740_wsi_set_shader;
    p->pfnGsSetShader                      = a740_wsi_set_shader;
    p->pfnHsSetShader                      = a740_wsi_set_shader;
    p->pfnDsSetShader                      = a740_wsi_set_shader;
    p->pfnCsSetShader                      = a740_wsi_set_shader;
    p->pfnSetRenderTargets                 = a740_wsi_set_rts;
    p->pfnCsSetUnorderedAccessViews        = a740_wsi_set_uavs;
    p->pfnSetViewports                     = a740_wsi_set_viewports;
    p->pfnSetScissorRects                  = a740_wsi_set_scissors;
    p->pfnIaSetTopology                    = a740_wsi_set_topology;
    p->pfnIaSetInputLayout                 = a740_wsi_set_layout;
    p->pfnIaSetVertexBuffers               = a740_wsi_set_vbs;
    p->pfnIaSetIndexBuffer                 = a740_wsi_set_ib;
    p->pfnSoSetTargets                     = a740_wsi_set_so;
    p->pfnSetPredication                   = a740_wsi_set_pred;
    p->pfnCalcPrivateQuerySize             = a740_wsi_calc_query;
    p->pfnCreateQuery                      = a740_wsi_create_query;
    p->pfnDestroyQuery                     = a740_wsi_destroy_query;
    p->pfnQueryBegin                       = a740_wsi_query_begin_end;
    p->pfnQueryEnd                         = a740_wsi_query_begin_end;
    p->pfnQueryGetData                     = a740_wsi_query_get_data;
    p->pfnClearRenderTargetView            = a740_wsi_clear_rtv;
    p->pfnClearDepthStencilView            = a740_wsi_clear_dsv;
    p->pfnResourceCopy                     = a740_wsi_res_copy;
    p->pfnResourceCopyRegion               = a740_wsi_res_copy_region;

    if (pArgs->Interface != D3D11_0_DDI_INTERFACE_VERSION) {
        D3D11_1DDI_DEVICEFUNCS *p11_1 = pArgs->p11_1DeviceFuncs;
        p11_1->pfnFlush                      = a740_wsi_flush11_1;
        p11_1->pfnCalcPrivateBlendStateSize  = a740_wsi_calc_blend;
        p11_1->pfnCreateBlendState           = a740_wsi_create_blend;
        p11_1->pfnCalcPrivateRasterizerStateSize = a740_wsi_calc_rs;
        p11_1->pfnCreateRasterizerState      = a740_wsi_create_rs;
        p11_1->pfnVsSetConstantBuffers       = a740_wsi_set_cbs_11_1;
        p11_1->pfnPsSetConstantBuffers       = a740_wsi_set_cbs_11_1;
        p11_1->pfnGsSetConstantBuffers       = a740_wsi_set_cbs_11_1;
        p11_1->pfnHsSetConstantBuffers       = a740_wsi_set_cbs_11_1;
        p11_1->pfnDsSetConstantBuffers       = a740_wsi_set_cbs_11_1;
        p11_1->pfnCsSetConstantBuffers       = a740_wsi_set_cbs_11_1;
        p11_1->pfnDiscard                    = a740_wsi_discard;
        p11_1->pfnCheckDirectFlipSupport     = a740_check_direct_flip_support;
        p11_1->pfnClearView                  = a740_wsi_clear_view;
        p11_1->pfnResourceCopyRegion         = a740_wsi_res_copy_region_11_1;
    }
    if (pArgs->Interface == D3DWDDM2_0_DDI_INTERFACE_VERSION ||
        pArgs->Interface == D3DWDDM2_1_DDI_INTERFACE_VERSION ||
        pArgs->Interface == D3DWDDM2_2_DDI_INTERFACE_VERSION ||
        pArgs->Interface == D3DWDDM2_3_DDI_INTERFACE_VERSION) {
        D3DWDDM2_0DDI_DEVICEFUNCS *p20 = pArgs->pWDDM2_0DeviceFuncs;
        p20->pfnFlush                        = a740_wsi_flush_wddm2_0;
        p20->pfnCalcPrivateRasterizerStateSize = a740_wsi_calc_rs_2_0;
        p20->pfnCreateRasterizerState        = a740_wsi_create_rs_2_0;
        p20->pfnCalcPrivateQuerySize         = a740_wsi_calc_query_2_0;
        p20->pfnCreateQuery                  = a740_wsi_create_query_2_0;
    }
    if (pArgs->Interface == D3DWDDM2_1_DDI_INTERFACE_VERSION ||
        pArgs->Interface == D3DWDDM2_2_DDI_INTERFACE_VERSION ||
        pArgs->Interface == D3DWDDM2_3_DDI_INTERFACE_VERSION) {
        D3DWDDM2_1DDI_DEVICEFUNCS *p21 = pArgs->pWDDM2_1DeviceFuncs;
        p21->pfnAcquireResource = (PFND3DWDDM2_1DDI_SYNC_TOKEN)a740_wsi_acquire_resource;
        p21->pfnReleaseResource = (PFND3DWDDM2_1DDI_SYNC_TOKEN)a740_wsi_release_resource;
    }
}

VOID APIENTRY a740_destroy_device(D3D10DDI_HDEVICE hDevice) {
    A740D11Device *device = (A740D11Device *)hDevice.pDrvPrivate;
    if (!device)
        return;

    /* Drain any in-flight present calls before tearing down locks or COM objects. */
    if (device->base.presentLockInit) {
        DWORD start = GetTickCount();
        BOOL drained = TRUE;
        while (InterlockedCompareExchange(&device->base.presentInFlight, 0, 0) > 0) {
            if (GetTickCount() - start > TRITON_PRESENT_DRAIN_MS) {
                drained = FALSE;
                break;
            }
            Sleep(1);
        }
        if (!drained) {
            A740_ERR("DestroyDevice: presentInFlight=%ld did not drain in %u ms; skipping unsafe teardown",
                     (long)InterlockedCompareExchange(&device->base.presentInFlight, 0, 0),
                     (unsigned)TRITON_PRESENT_DRAIN_MS);
            device->base.presentFenceReady = FALSE;
            device->base.presentFenceDisabled = TRUE;
            return;
        }

        /* Unbind all active pipeline views and flush DXVK's immediate context
         * BEFORE reaping external VkImage/VkDeviceMemory handles, so even on
         * DEVICE_REMOVED teardown DXVK's CS thread never touches a destroyed VkImage. */
        if (device->base.pCtx1) {
            ID3D11DeviceContext1_ClearState(device->base.pCtx1);
            ID3D11DeviceContext1_Flush(device->base.pCtx1);
        }

        /* Drain deferred external VkImage/VkDeviceMemory retirements completely before
         * releasing DXVK device/fence or destroying VkInstance. */
        if (device->retire_lock_init && device->retired_count > 0u) {
            if (device->base.pDev1 && SUCCEEDED(ID3D11Device1_GetDeviceRemovedReason(device->base.pDev1))) {
                (void)DXVK_IDXGIVkInteropDevice1_FlushRenderingCommands(device->base.pDev1);
                (void)a740_sync_gpu_done(device);
            }
            a740_reap_retired_vk(device, TRUE);
        }

        EnterCriticalSection(&device->base.presentLock);
        device->base.presentFenceReady = FALSE;
        device->base.presentFenceDisabled = TRUE;
        a740_dxgi_clear_blit_view_cache_locked(device);
        if (device->base.pBlitVS)      { ID3D11VertexShader_Release(device->base.pBlitVS);      device->base.pBlitVS = NULL; }
        if (device->base.pBlitPS)      { ID3D11PixelShader_Release(device->base.pBlitPS);       device->base.pBlitPS = NULL; }
        if (device->pBlitPSRot)        { ID3D11PixelShader_Release(device->pBlitPSRot);         device->pBlitPSRot = NULL; }
        if (device->base.pBlitSampler) { ID3D11SamplerState_Release(device->base.pBlitSampler); device->base.pBlitSampler = NULL; }
        if (device->base.pBlitCB)      { ID3D11Buffer_Release(device->base.pBlitCB);            device->base.pBlitCB = NULL; }
        if (device->base.pPresentFence) {
            ID3D11Fence_Release(device->base.pPresentFence);
            device->base.pPresentFence = NULL;
        }
        for (UINT i = 0; i < device->base.presentEventPoolCount; i++) {
            if (device->base.presentEventPool[i] && !device->base.presentEventPoolArmed[i])
                CloseHandle(device->base.presentEventPool[i]);
            device->base.presentEventPool[i] = NULL;
        }
        device->base.presentEventPoolCount = 0;
        LeaveCriticalSection(&device->base.presentLock);
        DeleteCriticalSection(&device->base.presentLock);
        DeleteCriticalSection(&device->base.kmCtxLock);
        device->base.presentLockInit = FALSE;
    } else if (device->base.pPresentFence) {
        ID3D11Fence_Release(device->base.pPresentFence);
        device->base.pPresentFence = NULL;
    }

    if (device->retire_lock_init) {
        a740_reap_retired_vk(device, TRUE);
        DeleteCriticalSection(&device->retire_lock);
        device->retire_lock_init = FALSE;
    }

    if (device->pVideoCtx1) {
        ID3D11VideoContext1_Release(device->pVideoCtx1);
        device->pVideoCtx1 = NULL;
    }
    if (device->pVideoCtx) {
        ID3D11VideoContext_Release(device->pVideoCtx);
        device->pVideoCtx = NULL;
    }
    if (device->pVideoDev) {
        ID3D11VideoDevice_Release(device->pVideoDev);
        device->pVideoDev = NULL;
    }

    if (device->base.pCtx1)
        ID3D11DeviceContext1_Flush(device->base.pCtx1);

    if (device->base.pCtx4) { ID3D11DeviceContext4_Release(device->base.pCtx4); device->base.pCtx4 = NULL; }
    if (device->base.pCtx3) { ID3D11DeviceContext3_Release(device->base.pCtx3); device->base.pCtx3 = NULL; }
    if (device->base.pCtx2) { ID3D11DeviceContext2_Release(device->base.pCtx2); device->base.pCtx2 = NULL; }
    if (device->base.pCtx1) { ID3D11DeviceContext1_Release(device->base.pCtx1); device->base.pCtx1 = NULL; }

    if (device->base.pDev5) { ID3D11Device5_Release(device->base.pDev5); device->base.pDev5 = NULL; }
    if (device->base.pDev3) { ID3D11Device3_Release(device->base.pDev3); device->base.pDev3 = NULL; }
    if (device->base.pDev2) { ID3D11Device2_Release(device->base.pDev2); device->base.pDev2 = NULL; }
    if (device->base.pDev1) { ID3D11Device1_Release(device->base.pDev1); device->base.pDev1 = NULL; }

    if (device->base.hKMContext && device->base.KTCallbacks.pfnDestroyContextCb) {
        D3DDDICB_DESTROYCONTEXT dc = {0};
        dc.hContext = device->base.hKMContext;
        device->base.KTCallbacks.pfnDestroyContextCb(device->base.hRTDevice.handle, &dc);
        device->base.hKMContext = NULL;
    }

    if (device->base.hPagingQueue && device->base.KTCallbacks.pfnDestroyPagingQueueCb) {
        D3DDDI_DESTROYPAGINGQUEUE dpq = {0};
        dpq.hPagingQueue = device->base.hPagingQueue;
        (void)device->base.KTCallbacks.pfnDestroyPagingQueueCb(device->base.hRTDevice.handle, &dpq);
        device->base.hPagingQueue  = 0;
        device->base.PagingFenceVa = NULL;
        device->hPagingSyncObj     = 0;
    }

    if (device->dxvk_adapter) {
        IDXGIAdapter_Release(device->dxvk_adapter);
        device->dxvk_adapter = NULL;
    }

    if (device->vk_inst && device->vk_DestroyInstance) {
        device->vk_DestroyInstance(device->vk_inst, NULL);
        device->vk_inst = VK_NULL_HANDLE;
    }

    memset(device, 0, sizeof(*device));
}

/* Deferred DPU9 scanout-release barrier on first GPU write to a rotated swapchain backbuffer.
 * Keeps SwapChain->Present1() non-blocking (full 120 Hz compositor cadence) while guaranteeing
 * Adreno 740 never clears or draws into a buffer that DPU9 is still actively scanning out. */
extern void APIENTRY tritonSetRenderTargets(
    D3D10DDI_HDEVICE, const D3D10DDI_HRENDERTARGETVIEW *, UINT, UINT,
    D3D10DDI_HDEPTHSTENCILVIEW, const D3D11DDI_HUNORDEREDACCESSVIEW *,
    const UINT *, UINT, UINT, UINT, UINT);
extern void APIENTRY tritonClearRenderTargetView(
    D3D10DDI_HDEVICE, D3D10DDI_HRENDERTARGETVIEW, FLOAT[4]);
extern void APIENTRY tritonClearView(
    D3D10DDI_HDEVICE, D3D11DDI_HANDLETYPE, VOID *, const FLOAT[4],
    const D3D10_DDI_RECT *, UINT);
extern void APIENTRY tritonResourceCopy(
    D3D10DDI_HDEVICE, D3D10DDI_HRESOURCE, D3D10DDI_HRESOURCE);
extern void APIENTRY tritonResourceCopyRegion(
    D3D10DDI_HDEVICE, D3D10DDI_HRESOURCE, UINT, UINT, UINT, UINT,
    D3D10DDI_HRESOURCE, UINT, const D3D10_DDI_BOX *);
extern void APIENTRY tritonResourceCopyRegion_11_1(
    D3D10DDI_HDEVICE, D3D10DDI_HRESOURCE, UINT, UINT, UINT, UINT,
    D3D10DDI_HRESOURCE, UINT, const D3D10_DDI_BOX *, UINT);
extern void APIENTRY tritonPsSetShaderResources(
    D3D10DDI_HDEVICE, UINT, UINT, const D3D10DDI_HSHADERRESOURCEVIEW *);
extern void APIENTRY tritonCsSetShaderResources(
    D3D10DDI_HDEVICE, UINT, UINT, const D3D10DDI_HSHADERRESOURCEVIEW *);

static inline void a740_consume_scanout_wait(A740D11Device *dev, A740D11Resource *res) {
    if (dev && res && res->needs_scanout_wait) {
        res->needs_scanout_wait = FALSE;
        if (res->gem_bo != 0u) {
            a740_wait_scanout_idle(dev, res->gem_bo, 25u);
        }
    }
}

static void APIENTRY a740_set_render_targets(
    D3D10DDI_HDEVICE hDevice,
    const D3D10DDI_HRENDERTARGETVIEW *phRTVs,
    UINT NumRTVs, UINT ClearSlots,
    D3D10DDI_HDEPTHSTENCILVIEW hDSV,
    const D3D11DDI_HUNORDEREDACCESSVIEW *phUAVs,
    const UINT *pUAVInitialCounts,
    UINT UAVStartSlot, UINT NumUAVs,
    UINT UAVRangeStart, UINT UAVRangeSize)
{
    A740D11Device *dev = (A740D11Device *)hDevice.pDrvPrivate;
    if (dev && phRTVs) {
        for (UINT i = 0u; i < NumRTVs; i++) {
            PTRITON_RTVIEW v = (PTRITON_RTVIEW)phRTVs[i].pDrvPrivate;
            if (v && v->pResource) {
                a740_consume_scanout_wait(dev, (A740D11Resource *)v->pResource);
            }
        }
    }
    tritonSetRenderTargets(hDevice, phRTVs, NumRTVs, ClearSlots, hDSV,
                           phUAVs, pUAVInitialCounts, UAVStartSlot, NumUAVs,
                           UAVRangeStart, UAVRangeSize);
}

static void APIENTRY a740_clear_render_target_view(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HRENDERTARGETVIEW hRTV,
    FLOAT color[4])
{
    A740D11Device *dev = (A740D11Device *)hDevice.pDrvPrivate;
    PTRITON_RTVIEW v   = (PTRITON_RTVIEW)hRTV.pDrvPrivate;
    if (dev && v && v->pResource) {
        a740_consume_scanout_wait(dev, (A740D11Resource *)v->pResource);
    }
    tritonClearRenderTargetView(hDevice, hRTV, color);
}

static void APIENTRY a740_clear_view(
    D3D10DDI_HDEVICE hDevice, D3D11DDI_HANDLETYPE HandleType,
    VOID *hView, const FLOAT Color[4],
    const D3D10_DDI_RECT *pRect, UINT NumRects)
{
    if (HandleType == D3D10DDI_HT_RENDERTARGETVIEW && hView) {
        A740D11Device *dev = (A740D11Device *)hDevice.pDrvPrivate;
        PTRITON_RTVIEW v   = (PTRITON_RTVIEW)hView;
        if (dev && v->pResource) {
            a740_consume_scanout_wait(dev, (A740D11Resource *)v->pResource);
        }
    }
    tritonClearView(hDevice, HandleType, hView, Color, pRect, NumRects);
}

static void a740_flush_av1_srvs(
    A740D11Device *dev, UINT NumViews, const D3D10DDI_HSHADERRESOURCEVIEW *phSRVs)
{
    if (!dev || dev->av1_decoder_count == 0u || !phSRVs)
        return;
    for (UINT i = 0u; i < NumViews; i++) {
        PTRITON_SRVIEW v = (PTRITON_SRVIEW)phSRVs[i].pDrvPrivate;
        if (!v || !v->pResource)
            continue;
        A740D11Resource *res = (A740D11Resource *)v->pResource;
        /* Only query SRV desc when binding a video/planar texture (avoid GetDesc on every game SRV) */
        if (res->base.Format != DXGI_FORMAT_NV12 && res->base.Format != DXGI_FORMAT_P010 &&
            res->base.Format != DXGI_FORMAT_420_OPAQUE)
            continue;
        UINT first_slice = 0u;
        UINT slice_count = 1u;
        if (v->pSRV) {
            D3D11_SHADER_RESOURCE_VIEW_DESC d;
            memset(&d, 0, sizeof(d));
            ID3D11ShaderResourceView_GetDesc(v->pSRV, &d);
            if (d.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2DARRAY) {
                first_slice = d.Texture2DArray.FirstArraySlice;
                slice_count = d.Texture2DArray.ArraySize ? d.Texture2DArray.ArraySize : 1u;
            }
        }
        a740_video_flush_av1_for_resource(dev, res, first_slice, slice_count);
    }
}

static void APIENTRY a740_ps_set_shader_resources(
    D3D10DDI_HDEVICE hDevice, UINT Offset, UINT NumViews,
    const D3D10DDI_HSHADERRESOURCEVIEW *phSRVs)
{
    A740D11Device *dev = (A740D11Device *)hDevice.pDrvPrivate;
    if (dev && dev->av1_decoder_count > 0u)
        a740_flush_av1_srvs(dev, NumViews, phSRVs);
    tritonPsSetShaderResources(hDevice, Offset, NumViews, phSRVs);
}

static void APIENTRY a740_cs_set_shader_resources(
    D3D10DDI_HDEVICE hDevice, UINT Offset, UINT NumViews,
    const D3D10DDI_HSHADERRESOURCEVIEW *phSRVs)
{
    A740D11Device *dev = (A740D11Device *)hDevice.pDrvPrivate;
    if (dev && dev->av1_decoder_count > 0u)
        a740_flush_av1_srvs(dev, NumViews, phSRVs);
    tritonCsSetShaderResources(hDevice, Offset, NumViews, phSRVs);
}

static void APIENTRY a740_resource_copy(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HRESOURCE hDstResource,
    D3D10DDI_HRESOURCE hSrcResource)
{
    A740D11Device *dev = (A740D11Device *)hDevice.pDrvPrivate;
    if (dev && dev->av1_decoder_count > 0u && hSrcResource.pDrvPrivate) {
        a740_video_flush_av1_for_resource(
            dev, (const A740D11Resource *)hSrcResource.pDrvPrivate, 0u, 0u);
    }
    a740_consume_scanout_wait(dev, (A740D11Resource *)hDstResource.pDrvPrivate);
    tritonResourceCopy(hDevice, hDstResource, hSrcResource);
}

static void APIENTRY a740_resource_copy_region(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HRESOURCE hDstResource, UINT DstSubresource,
    UINT DstX, UINT DstY, UINT DstZ,
    D3D10DDI_HRESOURCE hSrcResource, UINT SrcSubresource,
    const D3D10_DDI_BOX *pSrcBox)
{
    A740D11Device *dev = (A740D11Device *)hDevice.pDrvPrivate;
    if (dev && dev->av1_decoder_count > 0u && hSrcResource.pDrvPrivate) {
        const A740D11Resource *srcRes = (const A740D11Resource *)hSrcResource.pDrvPrivate;
        UINT mips = srcRes->base.MipLevels ? srcRes->base.MipLevels : 1u;
        a740_video_flush_av1_for_resource(dev, srcRes, SrcSubresource / mips, 1u);
    }
    a740_consume_scanout_wait(dev, (A740D11Resource *)hDstResource.pDrvPrivate);
    tritonResourceCopyRegion(hDevice, hDstResource, DstSubresource,
                             DstX, DstY, DstZ, hSrcResource, SrcSubresource, pSrcBox);
}

static void APIENTRY a740_resource_copy_region_11_1(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HRESOURCE hDstResource, UINT DstSubresource,
    UINT DstX, UINT DstY, UINT DstZ,
    D3D10DDI_HRESOURCE hSrcResource, UINT SrcSubresource,
    const D3D10_DDI_BOX *pSrcBox, UINT CopyFlags)
{
    A740D11Device *dev = (A740D11Device *)hDevice.pDrvPrivate;
    if (dev && dev->av1_decoder_count > 0u && hSrcResource.pDrvPrivate) {
        const A740D11Resource *srcRes = (const A740D11Resource *)hSrcResource.pDrvPrivate;
        UINT mips = srcRes->base.MipLevels ? srcRes->base.MipLevels : 1u;
        a740_video_flush_av1_for_resource(dev, srcRes, SrcSubresource / mips, 1u);
    }
    a740_consume_scanout_wait(dev, (A740D11Resource *)hDstResource.pDrvPrivate);
    tritonResourceCopyRegion_11_1(hDevice, hDstResource, DstSubresource,
                                  DstX, DstY, DstZ, hSrcResource, SrcSubresource,
                                  pSrcBox, CopyFlags);
}

HRESULT APIENTRY a740_create_device(
    D3D10DDI_HADAPTER hAdapter, D3D10DDIARG_CREATEDEVICE *pArgs)
{
    if (!hAdapter.pDrvPrivate || !pArgs || !pArgs->hDrvDevice.pDrvPrivate || !pArgs->pKTCallbacks)
        return E_INVALIDARG;

    A740D11Adapter *adapter = (A740D11Adapter *)hAdapter.pDrvPrivate;
    A740D11Device *device   = (A740D11Device *)pArgs->hDrvDevice.pDrvPrivate;
    memset(device, 0, sizeof(*device));

    device->base.pAdapter     = &adapter->base;
    device->base.hRTDevice    = pArgs->hRTDevice;
    device->base.uIfVersion   = pArgs->Interface;
    device->base.uRtVersion   = pArgs->Version;
    {
        /* Copy only the prefix of D3DDDI_DEVICECALLBACKS valid for the
         * negotiated DDI interface so older runtimes never fault on tail reads
         * while WDDM 2.0/2.1 exposes CreatePagingQueue/MakeResident/Evict. */
        size_t kt_copy_sz = offsetof(D3DDDI_DEVICECALLBACKS, pfnSetDisplayPrivateDriverFormatCb) +
                            sizeof(device->base.KTCallbacks.pfnSetDisplayPrivateDriverFormatCb);
        switch (pArgs->Interface) {
            case D3D11_1_DDI_INTERFACE_VERSION:
                kt_copy_sz = offsetof(D3DDDI_DEVICECALLBACKS, pfnPresentMultiPlaneOverlayCb) +
                             sizeof(device->base.KTCallbacks.pfnPresentMultiPlaneOverlayCb);
                break;
            case D3DWDDM1_3_DDI_INTERFACE_VERSION:
                kt_copy_sz = offsetof(D3DDDI_DEVICECALLBACKS, pfnLogUMDMarkerCb) +
                             sizeof(device->base.KTCallbacks.pfnLogUMDMarkerCb);
                break;
            case D3DWDDM2_0_DDI_INTERFACE_VERSION:
                kt_copy_sz = offsetof(D3DDDI_DEVICECALLBACKS, pfnGetResourcePresentPrivateDriverDataCb) +
                             sizeof(device->base.KTCallbacks.pfnGetResourcePresentPrivateDriverDataCb);
                break;
            case D3DWDDM2_1_DDI_INTERFACE_VERSION:
            case D3DWDDM2_2_DDI_INTERFACE_VERSION:
            case D3DWDDM2_3_DDI_INTERFACE_VERSION:
                kt_copy_sz = offsetof(D3DDDI_DEVICECALLBACKS, pfnReleaseResourceCb) +
                             sizeof(device->base.KTCallbacks.pfnReleaseResourceCb);
                break;
            default:
                break;
        }
        if (kt_copy_sz > sizeof(device->base.KTCallbacks))
            kt_copy_sz = sizeof(device->base.KTCallbacks);
        memcpy(&device->base.KTCallbacks, pArgs->pKTCallbacks, kt_copy_sz);
    }
    device->base.hRTCoreLayer = pArgs->hRTCoreLayer;
    device->base.pUMCallbacks = pArgs->p11UMCallbacks;
    device->base.FeatureLevel = D3D_FEATURE_LEVEL_11_0;
    device->dxgi_callbacks    = pArgs->DXGIBaseDDI.pDXGIBaseCallbacks;
    if (device->dxgi_callbacks)
        device->base.pfnPresentCb = device->dxgi_callbacks->pfnPresentCb;

    HRESULT hr = E_FAIL;

    A740WsiShellHook *wsi_shell = a740_get_tls_wsi_shell();
    if (a740_d11_wsi_shell_valid(wsi_shell)) {
        hr = a740_wsi_warm_format_cache_once();
        if (FAILED(hr)) {
            A740_ERR("CreateDevice(WSI shell): format cache warm failed: 0x%08lx", (unsigned long)hr);
            goto fail;
        }
        device->wsi_shell_mode = TRUE;
        device->wsi_shell      = wsi_shell;
        switch (D3D11DDI_EXTRACT_3DPIPELINELEVEL_FROM_FLAGS(pArgs->Flags)) {
            case D3D11DDI_3DPIPELINELEVEL_10_0:   device->base.FeatureLevel = D3D_FEATURE_LEVEL_10_0; break;
            case D3D11DDI_3DPIPELINELEVEL_10_1:   device->base.FeatureLevel = D3D_FEATURE_LEVEL_10_1; break;
            case D3D11DDI_3DPIPELINELEVEL_11_0:   device->base.FeatureLevel = D3D_FEATURE_LEVEL_11_0; break;
            case D3D11_1DDI_3DPIPELINELEVEL_11_1: device->base.FeatureLevel = D3D_FEATURE_LEVEL_11_1; break;
            default:                              device->base.FeatureLevel = D3D_FEATURE_LEVEL_11_0; break;
        }
        switch (pArgs->Interface) {
            case D3D11_0_DDI_INTERFACE_VERSION:   tritonFillD3D11DeviceFuncs(pArgs->p11DeviceFuncs); break;
            case D3D11_1_DDI_INTERFACE_VERSION:   tritonFillD3D11_1DeviceFuncs(pArgs->p11_1DeviceFuncs); break;
            case D3DWDDM1_3_DDI_INTERFACE_VERSION: tritonFillWDDM1_3DeviceFuncs(pArgs->pWDDM1_3DeviceFuncs); break;
            case D3DWDDM2_0_DDI_INTERFACE_VERSION: tritonFillWDDM2_0DeviceFuncs(pArgs->pWDDM2_0DeviceFuncs); break;
            case D3DWDDM2_1_DDI_INTERFACE_VERSION: tritonFillWDDM2_1DeviceFuncs(pArgs->pWDDM2_1DeviceFuncs); break;
            case D3DWDDM2_2_DDI_INTERFACE_VERSION:
            case D3DWDDM2_3_DDI_INTERFACE_VERSION: tritonFillWDDM2_2DeviceFuncs(pArgs->pWDDM2_2DeviceFuncs); break;
            default:
                hr = E_INVALIDARG;
                goto fail;
        }
        a740_fill_wsi_shell_device_funcs(pArgs);
        goto wire_dxgi;
    }

    PFN_vkGetInstanceProcAddr gipa = a740_vk_get_shim_gipa();
    if (!gipa) {
        A740_ERR("CreateDevice: failed to load Turnip ICD");
        return E_FAIL;
    }

    PFN_vkCreateInstance vk_CreateInstance = (PFN_vkCreateInstance)gipa(VK_NULL_HANDLE, "vkCreateInstance");
    if (!vk_CreateInstance) {
        A740_ERR("CreateDevice: vkCreateInstance unavailable");
        return E_FAIL;
    }

    VkApplicationInfo app_info = {
        .sType              = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName   = "Adreno740 D3D11",
        .applicationVersion = 1,
        .pEngineName        = "Adreno740 DXVK UMD",
        .engineVersion      = VK_MAKE_API_VERSION(0, 2, 13, 0),
#ifdef VK_API_VERSION_1_4
        .apiVersion         = VK_API_VERSION_1_4,
#else
        .apiVersion         = VK_API_VERSION_1_3,
#endif
    };
    VkInstanceCreateInfo inst_info = {
        .sType                   = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo        = &app_info,
        .enabledLayerCount       = 0,
        .ppEnabledLayerNames     = NULL,
        .enabledExtensionCount   = 0,
        .ppEnabledExtensionNames = NULL,
    };

    VkResult vkr = vk_CreateInstance(&inst_info, NULL, &device->vk_inst);
    if (vkr != VK_SUCCESS || device->vk_inst == VK_NULL_HANDLE) {
        A740_ERR("CreateDevice: vkCreateInstance failed: %s", a740_vk_result_str(vkr));
        goto fail;
    }
    device->vk_DestroyInstance = (PFN_vkDestroyInstance)gipa(device->vk_inst, "vkDestroyInstance");

    A740VkInstanceInfo dxvk_inst_info = {
        .loader_proc     = gipa,
        .instance        = device->vk_inst,
        .extension_count = 0,
        .extension_names = NULL,
    };

    IDXGIFactory4 *factory = NULL;
    hr = DXVK_CreateDXGIFactory(&dxvk_inst_info, &IID_IDXGIFactory4, (void **)&factory);
    if (FAILED(hr) || !factory) {
        A740_ERR("CreateDevice: DXVK_CreateDXGIFactory failed: 0x%08lx", (unsigned long)hr);
        goto fail;
    }

    /* Enumerate adapter 0 directly (our private VkInstance talks exclusively to Turnip). */
    hr = IDXGIFactory4_EnumAdapters(factory, 0, &device->dxvk_adapter);
    IDXGIFactory4_Release(factory);
    factory = NULL;
    if (FAILED(hr) || !device->dxvk_adapter) {
        A740_ERR("CreateDevice: DXVK EnumAdapters(0) failed: 0x%08lx", (unsigned long)hr);
        goto fail;
    }

    D3D_FEATURE_LEVEL req_fl = D3D_FEATURE_LEVEL_11_0;
    switch (D3D11DDI_EXTRACT_3DPIPELINELEVEL_FROM_FLAGS(pArgs->Flags)) {
        case D3D11DDI_3DPIPELINELEVEL_10_0:   req_fl = D3D_FEATURE_LEVEL_10_0; break;
        case D3D11DDI_3DPIPELINELEVEL_10_1:   req_fl = D3D_FEATURE_LEVEL_10_1; break;
        case D3D11DDI_3DPIPELINELEVEL_11_0:   req_fl = D3D_FEATURE_LEVEL_11_0; break;
        case D3D11_1DDI_3DPIPELINELEVEL_11_1: req_fl = D3D_FEATURE_LEVEL_11_1; break;
        default:
            A740_ERR("CreateDevice: unsupported pipeline level 0x%x",
                     (unsigned)D3D11DDI_EXTRACT_3DPIPELINELEVEL_FROM_FLAGS(pArgs->Flags));
            hr = E_INVALIDARG;
            goto fail;
    }

    /* Calls statically linked DXVK D3D11CreateDevice (zero dependency on system d3d11.dll). */
    ID3D11Device *raw_dev = NULL;
    ID3D11DeviceContext *raw_ctx = NULL;
    hr = D3D11CreateDevice(device->dxvk_adapter, D3D_DRIVER_TYPE_UNKNOWN, NULL, 0,
                           &req_fl, 1, D3D11_SDK_VERSION,
                           &raw_dev, &device->base.FeatureLevel, &raw_ctx);
    if (FAILED(hr) || !raw_dev || !raw_ctx) {
        A740_ERR("CreateDevice: internal DXVK D3D11CreateDevice failed: 0x%08lx", (unsigned long)hr);
        if (raw_dev) ID3D11Device_Release(raw_dev);
        if (raw_ctx) ID3D11DeviceContext_Release(raw_ctx);
        goto fail;
    }

    hr = ID3D11Device_QueryInterface(raw_dev, &IID_ID3D11Device1, (void **)&device->base.pDev1);
    if (SUCCEEDED(hr))
        hr = ID3D11Device_QueryInterface(raw_dev, &IID_ID3D11Device2, (void **)&device->base.pDev2);
    if (SUCCEEDED(hr))
        hr = ID3D11Device_QueryInterface(raw_dev, &IID_ID3D11Device3, (void **)&device->base.pDev3);
    if (SUCCEEDED(hr))
        hr = ID3D11Device_QueryInterface(raw_dev, &IID_ID3D11Device5, (void **)&device->base.pDev5);
    /* Optional DXVK GPU VideoDevice */
    if (FAILED(ID3D11Device_QueryInterface(raw_dev, &IID_ID3D11VideoDevice, (void **)&device->pVideoDev)))
        device->pVideoDev = NULL;
    ID3D11Device_Release(raw_dev);

    if (SUCCEEDED(hr))
        hr = ID3D11DeviceContext_QueryInterface(raw_ctx, &IID_ID3D11DeviceContext1, (void **)&device->base.pCtx1);
    if (SUCCEEDED(hr))
        hr = ID3D11DeviceContext_QueryInterface(raw_ctx, &IID_ID3D11DeviceContext2, (void **)&device->base.pCtx2);
    if (SUCCEEDED(hr))
        hr = ID3D11DeviceContext_QueryInterface(raw_ctx, &IID_ID3D11DeviceContext3, (void **)&device->base.pCtx3);
    if (SUCCEEDED(hr))
        hr = ID3D11DeviceContext_QueryInterface(raw_ctx, &IID_ID3D11DeviceContext4, (void **)&device->base.pCtx4);
    /* Optional DXVK GPU VideoContext + VideoContext1 (for HDR10 / BT.2020 colorspace) */
    if (FAILED(ID3D11DeviceContext_QueryInterface(raw_ctx, &IID_ID3D11VideoContext, (void **)&device->pVideoCtx)))
        device->pVideoCtx = NULL;
    if (FAILED(ID3D11DeviceContext_QueryInterface(raw_ctx, &IID_ID3D11VideoContext1, (void **)&device->pVideoCtx1)))
        device->pVideoCtx1 = NULL;
    ID3D11DeviceContext_Release(raw_ctx);

    if (FAILED(hr) || !device->base.pDev1 || !device->base.pCtx1) {
        A740_ERR("CreateDevice: QI DXVK device/context failed: 0x%08lx", (unsigned long)hr);
        goto fail;
    }

    /* WDDM free-threaded DDIs (DestroyResource / Flush / Present / Blt) can
     * invoke DXVK immediate-context methods concurrently with the app's render
     * thread. Enable DXVK's internal ID3D10Multithread lock unconditionally so
     * concurrent Flush/Signal/DestroyResource calls never race on CS chunks. */
    {
        ID3D10Multithread *mt = NULL;
        if (SUCCEEDED(ID3D11DeviceContext1_QueryInterface(
                device->base.pCtx1, &IID_ID3D10Multithread, (void **)&mt)) && mt) {
            ID3D10Multithread_SetMultithreadProtected(mt, TRUE);
            ID3D10Multithread_Release(mt);
        }
    }

    VkInstance imported_inst = VK_NULL_HANDLE;
    hr = DXVK_IDXGIVkInteropDevice1_GetVulkanHandles(
        device->base.pDev1, &imported_inst, &device->vk_phys, &device->vk_dev);
    if (FAILED(hr) || imported_inst != device->vk_inst || !device->vk_phys || !device->vk_dev) {
        A740_ERR("CreateDevice: GetVulkanHandles failed: 0x%08lx", (unsigned long)hr);
        hr = FAILED(hr) ? hr : E_FAIL;
        goto fail;
    }

    PFN_vkGetDeviceProcAddr gdpa = (PFN_vkGetDeviceProcAddr)gipa(device->vk_inst, "vkGetDeviceProcAddr");
    if (!gdpa) {
        A740_ERR("CreateDevice: vkGetDeviceProcAddr unavailable");
        hr = E_FAIL;
        goto fail;
    }

#define X(name) device->vk_##name = (PFN_vk##name)gipa(device->vk_inst, "vk" #name);
    A740_VK_INSTANCE_FUNCS
#undef X
#define X(name) device->vk_##name = (PFN_vk##name)gdpa(device->vk_dev, "vk" #name);
    A740_VK_DEVICE_FUNCS
#undef X
#define X(name) if (!device->vk_##name) { A740_ERR("CreateDevice: missing vk%s", #name); hr = E_FAIL; goto fail; }
    A740_VK_INSTANCE_FUNCS
    A740_VK_DEVICE_FUNCS
#undef X

    /* Present GPU-done fence (DXVK timeline semaphore via ID3D11Fence).
     * Pass explicit 0: mingw-w64 d3d11_3.h mistakenly defines D3D11_FENCE_FLAG_NONE = 0x1. */
    hr = ID3D11Device5_CreateFence(device->base.pDev5, 0, (D3D11_FENCE_FLAG)0,
                                   &IID_ID3D11Fence, (void **)&device->base.pPresentFence);
    if (SUCCEEDED(hr) && device->base.pPresentFence) {
        device->base.presentFenceValue = 1;
        device->base.presentFenceReady = TRUE;
    } else {
        device->base.presentFenceDisabled = TRUE;
    }

    /* Populate triton D3D11 DDI tables */
    switch (pArgs->Interface) {
        case D3D11_0_DDI_INTERFACE_VERSION:
            tritonFillD3D11DeviceFuncs(pArgs->p11DeviceFuncs);
            pArgs->p11DeviceFuncs->pfnDestroyDevice = a740_destroy_device;
            pArgs->p11DeviceFuncs->pfnFlush         = a740_flush;
            break;
        case D3D11_1_DDI_INTERFACE_VERSION:
            tritonFillD3D11_1DeviceFuncs(pArgs->p11_1DeviceFuncs);
            pArgs->p11_1DeviceFuncs->pfnDestroyDevice = a740_destroy_device;
            pArgs->p11_1DeviceFuncs->pfnFlush         = a740_flush11_1;
            break;
        case D3DWDDM1_3_DDI_INTERFACE_VERSION:
            tritonFillWDDM1_3DeviceFuncs(pArgs->pWDDM1_3DeviceFuncs);
            pArgs->pWDDM1_3DeviceFuncs->pfnDestroyDevice = a740_destroy_device;
            pArgs->pWDDM1_3DeviceFuncs->pfnFlush         = a740_flush11_1;
            break;
        case D3DWDDM2_0_DDI_INTERFACE_VERSION:
            tritonFillWDDM2_0DeviceFuncs(pArgs->pWDDM2_0DeviceFuncs);
            pArgs->pWDDM2_0DeviceFuncs->pfnDestroyDevice = a740_destroy_device;
            pArgs->pWDDM2_0DeviceFuncs->pfnFlush         = a740_flush_wddm2_0;
            break;
        case D3DWDDM2_1_DDI_INTERFACE_VERSION:
            tritonFillWDDM2_1DeviceFuncs(pArgs->pWDDM2_1DeviceFuncs);
            pArgs->pWDDM2_1DeviceFuncs->pfnDestroyDevice   = a740_destroy_device;
            pArgs->pWDDM2_1DeviceFuncs->pfnFlush           = a740_flush_wddm2_0;
            pArgs->pWDDM2_1DeviceFuncs->pfnAcquireResource = (PFND3DWDDM2_1DDI_SYNC_TOKEN)a740_acquire_resource;
            pArgs->pWDDM2_1DeviceFuncs->pfnReleaseResource = (PFND3DWDDM2_1DDI_SYNC_TOKEN)a740_release_resource;
            break;
        case D3DWDDM2_2_DDI_INTERFACE_VERSION:
        case D3DWDDM2_3_DDI_INTERFACE_VERSION:
            tritonFillWDDM2_2DeviceFuncs(pArgs->pWDDM2_2DeviceFuncs);
            pArgs->pWDDM2_2DeviceFuncs->pfnDestroyDevice   = a740_destroy_device;
            pArgs->pWDDM2_2DeviceFuncs->pfnFlush           = a740_flush_wddm2_0;
            pArgs->pWDDM2_2DeviceFuncs->pfnAcquireResource = (PFND3DWDDM2_1DDI_SYNC_TOKEN)a740_acquire_resource;
            pArgs->pWDDM2_2DeviceFuncs->pfnReleaseResource = (PFND3DWDDM2_1DDI_SYNC_TOKEN)a740_release_resource;
            break;
        default:
            A740_ERR("CreateDevice: unsupported DDI interface 0x%x", pArgs->Interface);
            hr = E_INVALIDARG;
            goto fail;
    }

    /* Override resource lifecycle and format-support queries with Adreno 740 zero-copy + video hooks */
    pArgs->p11DeviceFuncs->pfnCalcPrivateResourceSize       = a740_calc_resource_size;
    pArgs->p11DeviceFuncs->pfnCalcPrivateOpenedResourceSize = a740_calc_opened_resource_size;
    pArgs->p11DeviceFuncs->pfnCreateResource                = a740_create_resource;
    pArgs->p11DeviceFuncs->pfnOpenResource                  = a740_open_resource;
    pArgs->p11DeviceFuncs->pfnDestroyResource               = a740_destroy_resource;
    pArgs->p11DeviceFuncs->pfnCheckFormatSupport            = a740_check_format_support;
    pArgs->p11DeviceFuncs->pfnSetRenderTargets              = a740_set_render_targets;
    pArgs->p11DeviceFuncs->pfnClearRenderTargetView         = a740_clear_render_target_view;
    pArgs->p11DeviceFuncs->pfnPsSetShaderResources          = a740_ps_set_shader_resources;
    pArgs->p11DeviceFuncs->pfnCsSetShaderResources          = a740_cs_set_shader_resources;
    pArgs->p11DeviceFuncs->pfnResourceCopy                  = a740_resource_copy;
    if (pArgs->Interface == D3D11_0_DDI_INTERFACE_VERSION) {
        pArgs->p11DeviceFuncs->pfnResourceCopyRegion        = a740_resource_copy_region;
    } else {
        pArgs->p11_1DeviceFuncs->pfnResourceCopyRegion      = a740_resource_copy_region_11_1;
        pArgs->p11_1DeviceFuncs->pfnClearView               = a740_clear_view;
        pArgs->p11_1DeviceFuncs->pfnCheckDirectFlipSupport  = a740_check_direct_flip_support;
    }

    /* Wire D3D11.1 / WDDM 2.0 / WDDM 2.1 Video SubObject (GPU VideoProcessor + opt-in Iris DXVA) */
    if (pArgs->ppfnRetrieveSubObject) {
        *pArgs->ppfnRetrieveSubObject = a740_d11_retrieve_sub_object;
    }

wire_dxgi:
    /* Wire DXGI 1.0..1.5 DDI callbacks (including Present1 + MPO so zero slots remain NULL) */
    const char *dxgi_tier = "none";
    if (IS_DXGI1_5_BASE_FUNCTIONS(pArgs->Interface, pArgs->Version) &&
        pArgs->DXGIBaseDDI.pDXGIDDIBaseFunctions6) {
        dxgi_tier = "1.5";
        DXGI1_5_DDI_BASE_FUNCTIONS *f = pArgs->DXGIBaseDDI.pDXGIDDIBaseFunctions6;
        f->pfnPresent                                = a740_dxgi_present;
        f->pfnGetGammaCaps                           = a740_dxgi_get_gamma_caps;
        f->pfnSetDisplayMode                         = a740_dxgi_set_display_mode;
        f->pfnSetResourcePriority                    = a740_dxgi_set_resource_priority;
        f->pfnQueryResourceResidency                 = a740_dxgi_query_resource_residency;
        f->pfnRotateResourceIdentities               = a740_dxgi_rotate_resource_identities;
        f->pfnBlt                                    = a740_dxgi_blt;
        f->pfnResolveSharedResource                  = a740_dxgi_resolve_shared_resource;
        f->pfnBlt1                                   = a740_dxgi_blt1;
        f->pfnOfferResources1                        = a740_dxgi_offer_resources1;
        f->pfnReclaimResources                       = a740_dxgi_reclaim_resources;
        f->pfnGetMultiplaneOverlayCaps               = a740_dxgi_get_mpo_caps;
        f->pfnGetMultiplaneOverlayGroupCaps          = a740_dxgi_get_mpo_group_caps;
        f->pfnPresentMultiplaneOverlay               = a740_dxgi_present_mpo;
        f->pfnPresent1                               = a740_dxgi_present1;
        f->pfnCheckPresentDurationSupport            = a740_dxgi_check_present_duration_support;
        f->pfnTrimResidencySet                       = a740_dxgi_trim_residency_set;
        f->pfnCheckMultiplaneOverlayColorSpaceSupport = a740_dxgi_check_mpo_colorspace_support;
        f->pfnPresentMultiplaneOverlay1              = a740_dxgi_present_mpo1;
        f->pfnReclaimResources1                      = a740_dxgi_reclaim_resources1;
    } else if (IS_DXGI1_4_BASE_FUNCTIONS(pArgs->Interface, pArgs->Version) &&
               pArgs->DXGIBaseDDI.pDXGIDDIBaseFunctions5) {
        dxgi_tier = "1.4";
        DXGI1_4_DDI_BASE_FUNCTIONS *f = pArgs->DXGIBaseDDI.pDXGIDDIBaseFunctions5;
        f->pfnPresent                                = a740_dxgi_present;
        f->pfnGetGammaCaps                           = a740_dxgi_get_gamma_caps;
        f->pfnSetDisplayMode                         = a740_dxgi_set_display_mode;
        f->pfnSetResourcePriority                    = a740_dxgi_set_resource_priority;
        f->pfnQueryResourceResidency                 = a740_dxgi_query_resource_residency;
        f->pfnRotateResourceIdentities               = a740_dxgi_rotate_resource_identities;
        f->pfnBlt                                    = a740_dxgi_blt;
        f->pfnResolveSharedResource                  = a740_dxgi_resolve_shared_resource;
        f->pfnBlt1                                   = a740_dxgi_blt1;
        f->pfnOfferResources                         = a740_dxgi_offer_resources;
        f->pfnReclaimResources                       = a740_dxgi_reclaim_resources;
        f->pfnGetMultiplaneOverlayCaps               = a740_dxgi_get_mpo_caps;
        f->pfnGetMultiplaneOverlayGroupCaps          = a740_dxgi_get_mpo_group_caps;
        f->pfnPresentMultiplaneOverlay               = a740_dxgi_present_mpo;
        f->pfnPresent1                               = a740_dxgi_present1;
        f->pfnCheckPresentDurationSupport            = a740_dxgi_check_present_duration_support;
        f->pfnTrimResidencySet                       = a740_dxgi_trim_residency_set;
        f->pfnCheckMultiplaneOverlayColorSpaceSupport = a740_dxgi_check_mpo_colorspace_support;
        f->pfnPresentMultiplaneOverlay1              = a740_dxgi_present_mpo1;
    } else if (IS_DXGI1_3_BASE_FUNCTIONS(pArgs->Interface, pArgs->Version) &&
               pArgs->DXGIBaseDDI.pDXGIDDIBaseFunctions4) {
        dxgi_tier = "1.3";
        DXGI1_3_DDI_BASE_FUNCTIONS *f = pArgs->DXGIBaseDDI.pDXGIDDIBaseFunctions4;
        f->pfnPresent                                = a740_dxgi_present;
        f->pfnGetGammaCaps                           = a740_dxgi_get_gamma_caps;
        f->pfnSetDisplayMode                         = a740_dxgi_set_display_mode;
        f->pfnSetResourcePriority                    = a740_dxgi_set_resource_priority;
        f->pfnQueryResourceResidency                 = a740_dxgi_query_resource_residency;
        f->pfnRotateResourceIdentities               = a740_dxgi_rotate_resource_identities;
        f->pfnBlt                                    = a740_dxgi_blt;
        f->pfnResolveSharedResource                  = a740_dxgi_resolve_shared_resource;
        f->pfnBlt1                                   = a740_dxgi_blt1;
        f->pfnOfferResources                         = a740_dxgi_offer_resources;
        f->pfnReclaimResources                       = a740_dxgi_reclaim_resources;
        f->pfnGetMultiplaneOverlayCaps               = a740_dxgi_get_mpo_caps;
        f->pfnGetMultiplaneOverlayGroupCaps          = a740_dxgi_get_mpo_group_caps;
        f->pfnPresentMultiplaneOverlay               = a740_dxgi_present_mpo;
        f->pfnPresent1                               = a740_dxgi_present1;
        f->pfnCheckPresentDurationSupport            = a740_dxgi_check_present_duration_support;
    } else if (IS_DXGI1_2_BASE_FUNCTIONS(pArgs->Interface, pArgs->Version) &&
               pArgs->DXGIBaseDDI.pDXGIDDIBaseFunctions3) {
        dxgi_tier = "1.2";
        DXGI1_2_DDI_BASE_FUNCTIONS *f = pArgs->DXGIBaseDDI.pDXGIDDIBaseFunctions3;
        f->pfnPresent                  = a740_dxgi_present;
        f->pfnGetGammaCaps             = a740_dxgi_get_gamma_caps;
        f->pfnSetDisplayMode           = a740_dxgi_set_display_mode;
        f->pfnSetResourcePriority      = a740_dxgi_set_resource_priority;
        f->pfnQueryResourceResidency   = a740_dxgi_query_resource_residency;
        f->pfnRotateResourceIdentities = a740_dxgi_rotate_resource_identities;
        f->pfnBlt                      = a740_dxgi_blt;
        f->pfnResolveSharedResource    = a740_dxgi_resolve_shared_resource;
        f->pfnBlt1                     = a740_dxgi_blt1;
        f->pfnOfferResources           = a740_dxgi_offer_resources;
        f->pfnReclaimResources         = a740_dxgi_reclaim_resources;
        if (IS_DXGI_MULTIPLANE_OVERLAY_FUNCTIONS(pArgs->Interface, pArgs->Version)) {
            f->pfnGetMultiplaneOverlayCaps        = a740_dxgi_get_mpo_caps;
            f->pfnGetMultiplaneOverlayFilterRange = a740_dxgi_get_mpo_filter_range;
            f->pfnCheckMultiplaneOverlaySupport   = a740_dxgi_check_mpo_support;
            f->pfnPresentMultiplaneOverlay        = a740_dxgi_present_mpo;
        }
    } else if (IS_DXGI1_1_BASE_FUNCTIONS(pArgs->Interface, pArgs->Version) &&
               pArgs->DXGIBaseDDI.pDXGIDDIBaseFunctions2) {
        dxgi_tier = "1.1";
        DXGI1_1_DDI_BASE_FUNCTIONS *f = pArgs->DXGIBaseDDI.pDXGIDDIBaseFunctions2;
        f->pfnPresent                  = a740_dxgi_present;
        f->pfnGetGammaCaps             = a740_dxgi_get_gamma_caps;
        f->pfnSetDisplayMode           = a740_dxgi_set_display_mode;
        f->pfnSetResourcePriority      = a740_dxgi_set_resource_priority;
        f->pfnQueryResourceResidency   = a740_dxgi_query_resource_residency;
        f->pfnRotateResourceIdentities = a740_dxgi_rotate_resource_identities;
        f->pfnBlt                      = a740_dxgi_blt;
        f->pfnResolveSharedResource    = a740_dxgi_resolve_shared_resource;
    } else if (pArgs->DXGIBaseDDI.pDXGIDDIBaseFunctions) {
        dxgi_tier = "1.0";
        DXGI_DDI_BASE_FUNCTIONS *f = pArgs->DXGIBaseDDI.pDXGIDDIBaseFunctions;
        f->pfnPresent                  = a740_dxgi_present;
        f->pfnGetGammaCaps             = a740_dxgi_get_gamma_caps;
        f->pfnSetDisplayMode           = a740_dxgi_set_display_mode;
        f->pfnSetResourcePriority      = a740_dxgi_set_resource_priority;
        f->pfnQueryResourceResidency   = a740_dxgi_query_resource_residency;
        f->pfnRotateResourceIdentities = a740_dxgi_rotate_resource_identities;
        f->pfnBlt                      = a740_dxgi_blt;
    }

    InitializeCriticalSection(&device->base.presentLock);
    InitializeCriticalSection(&device->base.kmCtxLock);
    device->base.presentLockInit = TRUE;
    InitializeCriticalSection(&device->retire_lock);
    device->retire_lock_init = TRUE;

    A740_INFO("CreateDevice: Adreno 740 %s ready (if=0x%x ver=0x%x dxgi=%s presCb=%p FL=0x%x video=%d)",
              device->wsi_shell_mode ? "Zero-Copy WSI Shell" : "Pure-DXVK",
              pArgs->Interface, pArgs->Version, dxgi_tier, (void *)device->base.pfnPresentCb,
              (unsigned)device->base.FeatureLevel, (device->pVideoDev && device->pVideoCtx) ? 1 : 0);
    return S_OK;

fail:
    a740_destroy_device((D3D10DDI_HDEVICE){ .pDrvPrivate = device });
    return FAILED(hr) ? hr : E_FAIL;
}
