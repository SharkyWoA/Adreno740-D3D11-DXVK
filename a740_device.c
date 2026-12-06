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

static VOID APIENTRY a740_release_resource(D3D10DDI_HDEVICE hDevice, D3D10DDI_HRESOURCE hRes, HANDLE hSync) {
    (void)hRes; (void)hSync;
    A740D11Device *device = (A740D11Device *)hDevice.pDrvPrivate;
    if (device && device->base.pDev1) {
        if (FAILED(ID3D11Device1_GetDeviceRemovedReason(device->base.pDev1))) {
            device->base.presentFenceDisabled = TRUE;
            tritonSetError(&device->base, (HRESULT)0x88760870L /* D3DDDIERR_DEVICEREMOVED */);
            return;
        }
        if (FAILED(DXVK_IDXGIVkInteropDevice1_FlushRenderingCommands(device->base.pDev1)) &&
            device->base.pCtx1) {
            ID3D11DeviceContext1_Flush(device->base.pCtx1);
        }
        (void)a740_sync_gpu_done(device);
    }
}

/* Augment triton's DXVK-queried format support with D3D11.1 video decode/VP/encode
 * and display scanout capabilities for Adreno 740 + SM8550 Iris v3. */
VOID APIENTRY a740_check_format_support(D3D10DDI_HDEVICE hDevice, DXGI_FORMAT Format, UINT *pOut) {
    if (!pOut)
        return;
    tritonCheckFormatSupport(hDevice, Format, pOut);
    *pOut = a740_d11_augment_format_support((uint32_t)Format, *pOut);
}

VOID APIENTRY a740_destroy_device(D3D10DDI_HDEVICE hDevice) {
    A740D11Device *device = (A740D11Device *)hDevice.pDrvPrivate;
    if (!device)
        return;

    /* Drain any in-flight present calls before tearing down locks or COM objects. */
    if (device->base.presentLockInit) {
        DWORD start = GetTickCount();
        while (InterlockedCompareExchange(&device->base.presentInFlight, 0, 0) > 0) {
            if (GetTickCount() - start > TRITON_PRESENT_DRAIN_MS)
                break;
            Sleep(1);
        }

        EnterCriticalSection(&device->base.presentLock);
        device->base.presentFenceReady = FALSE;
        device->base.presentFenceDisabled = TRUE;
        if (device->base.pBlitVS)      { ID3D11VertexShader_Release(device->base.pBlitVS);      device->base.pBlitVS = NULL; }
        if (device->base.pBlitPS)      { ID3D11PixelShader_Release(device->base.pBlitPS);       device->base.pBlitPS = NULL; }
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
        .apiVersion         = VK_API_VERSION_1_3,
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
    HRESULT hr = DXVK_CreateDXGIFactory(&dxvk_inst_info, &IID_IDXGIFactory4, (void **)&factory);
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
    /* Optional DXVK GPU VideoContext */
    if (FAILED(ID3D11DeviceContext_QueryInterface(raw_ctx, &IID_ID3D11VideoContext, (void **)&device->pVideoCtx)))
        device->pVideoCtx = NULL;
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
            pArgs->pWDDM2_1DeviceFuncs->pfnReleaseResource = (PFND3DWDDM2_1DDI_SYNC_TOKEN)a740_release_resource;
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

    /* Wire D3D11.1 / WDDM 2.0 / WDDM 2.1 Video SubObject (GPU VideoProcessor + opt-in Iris DXVA) */
    if (pArgs->ppfnRetrieveSubObject) {
        *pArgs->ppfnRetrieveSubObject = a740_d11_retrieve_sub_object;
    }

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

    A740_INFO("CreateDevice: Adreno 740 Pure-DXVK ready (if=0x%x ver=0x%x dxgi=%s presCb=%p FL=0x%x video=%d)",
              pArgs->Interface, pArgs->Version, dxgi_tier, (void *)device->base.pfnPresentCb,
              (unsigned)device->base.FeatureLevel, (device->pVideoDev && device->pVideoCtx) ? 1 : 0);
    return S_OK;

fail:
    a740_destroy_device((D3D10DDI_HDEVICE){ .pDrvPrivate = device });
    return FAILED(hr) ? hr : E_FAIL;
}
