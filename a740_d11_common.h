/*
 * Adreno 740 Pure-DXVK WDDM D3D11 UMD — Common Windows Declarations
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef A740_D11_COMMON_H
#define A740_D11_COMMON_H

#ifndef COBJMACROS
#define COBJMACROS
#endif

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <winddk_compat.h>
#include <triton.h>
#include <triton_log.h>
#include <vulkan/vulkan.h>

#include "a740_d11_abi.h"

#undef ERROR

#ifdef __cplusplus
extern "C" {
#endif

#ifndef ARRAY_SIZE
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#endif

/* DRM_FORMAT_MOD_LINEAR = 0 (drm_fourcc.h) */
#ifndef DRM_FORMAT_MOD_LINEAR
#define DRM_FORMAT_MOD_LINEAR 0ULL
#endif

/* Logging: silent by default (zero I/O overhead); enable via ADRENO_D3D11_LOG_FILE or VIRTIO_WDDM_VERBOSE=1 */
void a740_d11_log(const char *level, const char *fmt, ...);
void a740_d11_log_raw(const char *line);

#define A740_ERR(fmt, ...)  a740_d11_log("ERR",  fmt, ##__VA_ARGS__)
#define A740_WARN(fmt, ...) a740_d11_log("WARN", fmt, ##__VA_ARGS__)
#define A740_INFO(fmt, ...) do { if (tritonVerboseLogEnabled()) a740_d11_log("INFO", fmt, ##__VA_ARGS__); } while (0)

const char *a740_vk_result_str(VkResult res);

/* =========================================================================
 * Adapter / Device / Resource State
 * ========================================================================= */
typedef struct A740D11Adapter {
    TRITON_ADAPTER base;
} A740D11Adapter;

#define A740_VK_INSTANCE_FUNCS \
    X(GetPhysicalDeviceMemoryProperties2) \
    X(GetPhysicalDeviceFormatProperties2) \
    X(DestroyInstance)

#define A740_VK_DEVICE_FUNCS \
    X(AllocateMemory) \
    X(FreeMemory) \
    X(CreateBuffer) \
    X(DestroyBuffer) \
    X(BindBufferMemory2) \
    X(GetBufferMemoryRequirements2) \
    X(CreateImage) \
    X(DestroyImage) \
    X(BindImageMemory2) \
    X(GetImageMemoryRequirements2) \
    X(GetImageSubresourceLayout) \
    X(GetMemoryWin32HandleKHR)

typedef struct A740D11RetiredVk {
    struct A740D11RetiredVk *next;
    VkImage                  vk_image;
    VkDeviceMemory           vk_memory;
    UINT64                   fence_value;
} A740D11RetiredVk;

#define A740_BLIT_VIEW_CACHE_SIZE 4u

typedef struct A740BlitSrvCacheEntry {
    ID3D11Resource           *pResource;
    DXGI_FORMAT               format;
    UINT                      mip;
    UINT                      array_slice;
    UINT                      is_array;
    ID3D11ShaderResourceView *srv;
} A740BlitSrvCacheEntry;

typedef struct A740BlitRtvCacheEntry {
    ID3D11Resource         *pResource;
    DXGI_FORMAT             format;
    UINT                    mip;
    UINT                    array_slice;
    UINT                    is_array;
    ID3D11RenderTargetView *rtv;
} A740BlitRtvCacheEntry;

typedef struct A740D11Device {
    /* MUST be at offset 0 so triton's (PTRITON_DEVICE)hDevice.pDrvPrivate works! */
    TRITON_DEVICE           base;
    DXGI_DDI_BASE_CALLBACKS *dxgi_callbacks;
    IDXGIAdapter            *dxvk_adapter;

    /* Optional DXVK GPU Video Processor COM interfaces (queried from pDev1/pCtx1) */
    ID3D11VideoDevice       *pVideoDev;
    ID3D11VideoContext      *pVideoCtx;
    ID3D11VideoContext1     *pVideoCtx1;
    ID3D11PixelShader       *pBlitPSRot;
    volatile LONG            has_shared_resources;

    /* Per-device deferred retirement queue for external VkImage/VkDeviceMemory
     * keyed by base.pPresentFence timeline values (zero CPU-idle stalls on DestroyResource). */
    CRITICAL_SECTION         retire_lock;
    BOOL                     retire_lock_init;
    A740D11RetiredVk        *retired_head;
    A740D11RetiredVk        *retired_tail;
    UINT                     retired_count;

    /* Track distinct primary allocations presented on this device so multi-buffer
     * flip chains that alternate primary handles directly (e.g. DWM's 3-buffer
     * Present1/PresentMPO chain without RotateResourceIdentities) still enable
     * bounded CPU/GPU run-ahead pacing instead of stalling to idle every frame. */
    D3DKMT_HANDLE            recent_primary_allocs[4];
    UINT                     recent_primary_count;

    /* Dedicated presentation fence ring (protected by presentLock) so asynchronous
     * external-resource retirement signals on base.pPresentFence never collapse
     * bounded CPU/GPU run-ahead pacing during texture churn. */
    UINT64                   paced_present_values[4];
    UINT                     paced_present_count;
    UINT                     paced_present_cursor;

    /* Bounded per-device SRV/RTV cache for DXGI shader Blt1 stretch/convert passes
     * (protected by presentLock, evicted on DestroyResource and DestroyDevice). */
    A740BlitSrvCacheEntry    blit_srv_cache[A740_BLIT_VIEW_CACHE_SIZE];
    UINT                     blit_srv_cursor;
    A740BlitRtvCacheEntry    blit_rtv_cache[A740_BLIT_VIEW_CACHE_SIZE];
    UINT                     blit_rtv_cursor;

    /* WDDM 2.0+ paging queue sync object for MakeResident E_PENDING waits */
    D3DKMT_HANDLE            hPagingSyncObj;

    /* Latched to 1 if runtime rejects 0-context D3DDDICB_SYNCTOKEN with E_INVALIDARG
     * and accepts 1-context broadcast via base.hKMContext. */
    volatile LONG            sync_token_needs_ctx;

    /* Turnip Vulkan WSI zero-copy Present-Only shell mode (zero DXVK, zero 2nd Turnip ASID) */
    BOOL                     wsi_shell_mode;
    A740WsiShellHook        *wsi_shell;

    /* Active DXVA AV1 decoders on this device (for 1-frame deferred exact refresh_frame_flags flush) */
    void                    *av1_decoders[16];
    UINT                     av1_decoder_count;

    /* Pinned Turnip Vulkan handles shared with DXVK */
    VkInstance               vk_inst;
    VkPhysicalDevice         vk_phys;
    VkDevice                 vk_dev;
#define X(name) PFN_vk##name vk_##name;
    A740_VK_INSTANCE_FUNCS
    A740_VK_DEVICE_FUNCS
#undef X
} A740D11Device;

typedef struct A740D11Resource {
    /* MUST be at offset 0 so triton's (PTRITON_RESOURCE)hResource.pDrvPrivate works! */
    TRITON_RESOURCE base;
    VkDeviceMemory  vk_memory;
    VkImage         vk_image;
    uint32_t        gem_bo;
    uint32_t        wsi_slot;
    BOOL            needs_scanout_wait;
    BOOL            owns_km_alloc;
    BOOL            is_optimal_shared;
    BOOL            is_resident;
} A740D11Resource;

/* Turnip Vulkan WSI Present-Only shell TLS registration (exported undecorated __cdecl) */
void __cdecl A740D11SetWsiShell(A740WsiShellHook *hook);
A740WsiShellHook *a740_get_tls_wsi_shell(void);

/* Adapter / Device entrypoints */
void    APIENTRY tritonCheckFormatSupport(D3D10DDI_HDEVICE hDevice, DXGI_FORMAT Format, UINT *pOut);
void    APIENTRY tritonCheckMultisampleQualityLevels(D3D10DDI_HDEVICE hDevice, DXGI_FORMAT Format, UINT SampleCount, UINT *pNumQualityLevels);
void    APIENTRY tritonCheckMultisampleQualityLevels_1_3(D3D10DDI_HDEVICE hDevice, DXGI_FORMAT Format, UINT SampleCount, UINT Flags, UINT *pNumQualityLevels);
SIZE_T  APIENTRY a740_calc_device_size(D3D10DDI_HADAPTER hAdapter, const D3D10DDIARG_CALCPRIVATEDEVICESIZE *pArgs);
HRESULT APIENTRY a740_create_device(D3D10DDI_HADAPTER hAdapter, D3D10DDIARG_CREATEDEVICE *pArgs);
VOID    APIENTRY a740_destroy_device(D3D10DDI_HDEVICE hDevice);
VOID    APIENTRY a740_check_format_support(D3D10DDI_HDEVICE hDevice, DXGI_FORMAT Format, UINT *pOut);
VOID    APIENTRY a740_check_direct_flip_support(D3D10DDI_HDEVICE hDev, D3D10DDI_HRESOURCE hRes, D3D10DDI_HRESOURCE hRes2, UINT flags, BOOL *pSupported);

/* Video SubObject + AV1 deferred flush helpers */
void a740_video_flush_av1_for_resource(
    A740D11Device *dev, const A740D11Resource *res, UINT first_slice, UINT slice_count);

/* WDDM 2.0+ explicit residency helpers */
HRESULT a740_make_resident(A740D11Device *device, D3DKMT_HANDLE hAlloc);
void    a740_evict(A740D11Device *device, D3DKMT_HANDLE hAlloc);

/* Resource entrypoints */
void    a740_reap_retired_vk(A740D11Device *device, BOOL force_drain);
SIZE_T  APIENTRY a740_calc_resource_size(D3D10DDI_HDEVICE hDevice, const D3D11DDIARG_CREATERESOURCE *pArgs);
SIZE_T  APIENTRY a740_calc_opened_resource_size(D3D10DDI_HDEVICE hDevice, const D3D10DDIARG_OPENRESOURCE *pArgs);
VOID    APIENTRY a740_create_resource(D3D10DDI_HDEVICE hDevice, const D3D11DDIARG_CREATERESOURCE *pArgs, D3D10DDI_HRESOURCE hResource, D3D10DDI_HRTRESOURCE hRTResource);
VOID    APIENTRY a740_open_resource(D3D10DDI_HDEVICE hDevice, const D3D10DDIARG_OPENRESOURCE *pArgs, D3D10DDI_HRESOURCE hResource, D3D10DDI_HRTRESOURCE hRTResource);
VOID    APIENTRY a740_destroy_resource(D3D10DDI_HDEVICE hDevice, D3D10DDI_HRESOURCE hResource);

/* DXGI entrypoints */
HRESULT a740_ensure_km_context_locked(A740D11Device *device);
void    a740_dxgi_evict_resource_cache(A740D11Device *device, ID3D11Resource *pResource, D3DKMT_HANDLE hKMAllocation);
void    a740_dxgi_clear_blit_view_cache_locked(A740D11Device *device);
void    a740_wait_scanout_idle(A740D11Device *device, uint32_t gem_bo, uint32_t timeout_ms);
HRESULT a740_sync_gpu_paced(A740D11Device *device, UINT run_ahead);
HRESULT a740_sync_gpu_done(A740D11Device *device);
HRESULT APIENTRY a740_dxgi_present(DXGI_DDI_ARG_PRESENT *pArgs);
HRESULT APIENTRY a740_dxgi_present1(DXGI_DDI_ARG_PRESENT1 *pArgs);
HRESULT APIENTRY a740_dxgi_get_gamma_caps(DXGI_DDI_ARG_GET_GAMMA_CONTROL_CAPS *pArgs);
HRESULT APIENTRY a740_dxgi_set_display_mode(DXGI_DDI_ARG_SETDISPLAYMODE *pArgs);
HRESULT APIENTRY a740_dxgi_set_resource_priority(DXGI_DDI_ARG_SETRESOURCEPRIORITY *pArgs);
HRESULT APIENTRY a740_dxgi_query_resource_residency(DXGI_DDI_ARG_QUERYRESOURCERESIDENCY *pArgs);
HRESULT APIENTRY a740_dxgi_rotate_resource_identities(DXGI_DDI_ARG_ROTATE_RESOURCE_IDENTITIES *pArgs);
HRESULT APIENTRY a740_dxgi_blt(DXGI_DDI_ARG_BLT *pArgs);
HRESULT APIENTRY a740_dxgi_resolve_shared_resource(DXGI_DDI_ARG_RESOLVESHAREDRESOURCE *pArgs);
HRESULT APIENTRY a740_dxgi_blt1(DXGI_DDI_ARG_BLT1 *pArgs);
HRESULT APIENTRY a740_dxgi_offer_resources(DXGI_DDI_ARG_OFFERRESOURCES *pArgs);
HRESULT APIENTRY a740_dxgi_offer_resources1(DXGI_DDI_ARG_OFFERRESOURCES1 *pArgs);
HRESULT APIENTRY a740_dxgi_reclaim_resources(DXGI_DDI_ARG_RECLAIMRESOURCES *pArgs);
HRESULT APIENTRY a740_dxgi_reclaim_resources1(DXGI_DDI_ARG_RECLAIMRESOURCES1 *pArgs);
HRESULT APIENTRY a740_dxgi_check_present_duration_support(DXGI_DDI_ARG_CHECKPRESENTDURATIONSUPPORT *pArgs);
HRESULT APIENTRY a740_dxgi_trim_residency_set(DXGI_DDI_ARG_TRIMRESIDENCYSET *pArgs);
HRESULT APIENTRY a740_dxgi_check_mpo_colorspace_support(DXGI_DDI_ARG_CHECKMULTIPLANEOVERLAYCOLORSPACESUPPORT *pArgs);
HRESULT APIENTRY a740_dxgi_get_mpo_caps(DXGI_DDI_ARG_GETMULTIPLANEOVERLAYCAPS *pArgs);
HRESULT APIENTRY a740_dxgi_get_mpo_group_caps(DXGI_DDI_ARG_GETMULTIPLANEOVERLAYGROUPCAPS *pArgs);
HRESULT APIENTRY a740_dxgi_get_mpo_filter_range(void *pArgs);
HRESULT APIENTRY a740_dxgi_check_mpo_support(DXGI_DDI_ARG_CHECKMULTIPLANEOVERLAYSUPPORT *pArgs);
HRESULT APIENTRY a740_dxgi_present_mpo(DXGI_DDI_ARG_PRESENTMULTIPLANEOVERLAY *pArgs);
HRESULT APIENTRY a740_dxgi_present_mpo1(DXGI_DDI_ARG_PRESENTMULTIPLANEOVERLAY1 *pArgs);

/* D3D11.1 Video SubObject hook */
HRESULT APIENTRY a740_d11_retrieve_sub_object(
    D3D10DDI_HDEVICE hDevice,
    UINT32 SubDeviceID,
    SIZE_T ParamSize,
    void *pParams,
    SIZE_T OutputParamSize,
    void *pOutputParamsBuffer);

#ifdef __cplusplus
}
#endif

#endif /* A740_D11_COMMON_H */
