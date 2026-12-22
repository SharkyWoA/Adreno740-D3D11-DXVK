/*
 * Adreno 740 Pure-DXVK WDDM D3D11 UMD — Zero-Copy Shared/Primary Resource Management
 * SPDX-License-Identifier: AGPL-3.0-or-later
 * Adapted from Droid-VM/virtio-d3d11 resource.c for Adreno740.sys KMD + Turnip 27.0.
 */
#define INITGUID
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdlib.h>
#include <string.h>

#include "a740_d11_common.h"
#include "a740_dxvk.h"

/* =========================================================================
 * WDDM 2.0+ Explicit Residency (MakeResident / Evict via Paging Queue)
 *
 * Adreno740.sys is a WDDM 2.7 GpuMmu KMD; dxgmms2 enforces explicit residency
 * on every allocation referenced by a DMA buffer (including legacy BitBlt
 * D3DKMTPresent swapchains such as DXGI_SWAP_EFFECT_DISCARD / SEQUENTIAL).
 * Without MakeResident, dxgmms2 rejects the present DMA buffer with
 * "Allocation is not requested to be resident" -> DeviceState=DMAPAGEFAULT
 * (DXGI_ERROR_DEVICE_HUNG) + STATUS_GRAPHICS_PRESENT_OCCLUDED.
 * ========================================================================= */
static HRESULT a740_ensure_paging_queue_locked(A740D11Device *device) {
    if (device->base.hPagingQueue != 0)
        return S_OK;
    if (!device->base.KTCallbacks.pfnCreatePagingQueueCb ||
        !device->base.KTCallbacks.pfnMakeResidentCb) {
        return S_FALSE;
    }
    if (device->base.PagingQueueTried)
        return E_FAIL;
    device->base.PagingQueueTried = TRUE;

    D3DDDICB_CREATEPAGINGQUEUE cpq = {0};
    cpq.Priority             = D3DDDI_PAGINGQUEUE_PRIORITY_NORMAL;
    cpq.PhysicalAdapterIndex = 0u;
    HRESULT hr = device->base.KTCallbacks.pfnCreatePagingQueueCb(device->base.hRTDevice.handle, &cpq);
    if (FAILED(hr) || cpq.hPagingQueue == 0) {
        A740_WARN("CreatePagingQueueCb failed hr=0x%08lx pq=0x%x",
                  (unsigned long)hr, (unsigned)cpq.hPagingQueue);
        return FAILED(hr) ? hr : E_FAIL;
    }

    device->base.hPagingQueue  = cpq.hPagingQueue;
    device->base.PagingFenceVa = (volatile const UINT64 *)cpq.FenceValueCPUVirtualAddress;
    device->hPagingSyncObj     = cpq.hSyncObject;
    A740_INFO("CreatePagingQueueCb ready: pq=0x%x sync=0x%x va=%p",
              (unsigned)cpq.hPagingQueue, (unsigned)cpq.hSyncObject, cpq.FenceValueCPUVirtualAddress);
    return S_OK;
}

HRESULT a740_make_resident(A740D11Device *device, D3DKMT_HANDLE hAlloc) {
    if (!device || hAlloc == 0)
        return S_OK;
    if (!device->base.KTCallbacks.pfnMakeResidentCb)
        return S_OK;

    if (device->base.presentLockInit)
        EnterCriticalSection(&device->base.kmCtxLock);
    HRESULT pq_hr = a740_ensure_paging_queue_locked(device);
    D3DKMT_HANDLE pq = device->base.hPagingQueue;
    D3DKMT_HANDLE sync_obj = device->hPagingSyncObj;
    volatile const UINT64 *fence_va = device->base.PagingFenceVa;
    if (device->base.presentLockInit)
        LeaveCriticalSection(&device->base.kmCtxLock);

    if (FAILED(pq_hr))
        return pq_hr;
    if (pq == 0)
        return S_OK;

    D3DDDI_MAKERESIDENT mr = {0};
    mr.hPagingQueue          = pq;
    mr.NumAllocations        = 1u;
    mr.AllocationList        = &hAlloc;
    mr.Flags.CantTrimFurther = 1u;
    mr.Flags.MustSucceed     = 1u;

    HRESULT hr = device->base.KTCallbacks.pfnMakeResidentCb(device->base.hRTDevice.handle, &mr);
    if (hr == E_PENDING) {
        if (device->base.KTCallbacks.pfnWaitForSynchronizationObjectFromCpuCb && sync_obj != 0) {
            D3DDDICB_WAITFORSYNCHRONIZATIONOBJECTFROMCPU w = {0};
            w.ObjectCount       = 1u;
            w.ObjectHandleArray = &sync_obj;
            w.FenceValueArray   = &mr.PagingFenceValue;
            hr = device->base.KTCallbacks.pfnWaitForSynchronizationObjectFromCpuCb(
                device->base.hRTDevice.handle, &w);
        } else if (fence_va != NULL) {
            DWORD start = GetTickCount();
            while (*fence_va < mr.PagingFenceValue && (GetTickCount() - start) < 2000u)
                Sleep(0);
            hr = (*fence_va >= mr.PagingFenceValue) ? S_OK : E_FAIL;
        } else {
            hr = E_FAIL;
        }
    }
    if (FAILED(hr)) {
        A740_ERR("MakeResidentCb failed alloc=0x%x hr=0x%08lx",
                 (unsigned)hAlloc, (unsigned long)hr);
    }
    return hr;
}

void a740_evict(A740D11Device *device, D3DKMT_HANDLE hAlloc) {
    if (!device || hAlloc == 0 || !device->base.KTCallbacks.pfnEvictCb)
        return;
    D3DDDICB_EVICT ev = {0};
    ev.NumAllocations = 1u;
    ev.AllocationList = &hAlloc;
    (void)device->base.KTCallbacks.pfnEvictCb(device->base.hRTDevice.handle, &ev);
}

SIZE_T APIENTRY a740_calc_resource_size(
    D3D10DDI_HDEVICE hDevice, const D3D11DDIARG_CREATERESOURCE *pArgs)
{
    (void)hDevice; (void)pArgs;
    return sizeof(A740D11Resource);
}

SIZE_T APIENTRY a740_calc_opened_resource_size(
    D3D10DDI_HDEVICE hDevice, const D3D10DDIARG_OPENRESOURCE *pArgs)
{
    (void)hDevice; (void)pArgs;
    return sizeof(A740D11Resource);
}

static VkFormat a740_dxgi_to_vk_format(DXGI_FORMAT format) {
    switch (format) {
        case DXGI_FORMAT_R32G32B32A32_TYPELESS: return VK_FORMAT_R32G32B32A32_SFLOAT;
        case DXGI_FORMAT_R32G32B32A32_FLOAT:    return VK_FORMAT_R32G32B32A32_SFLOAT;
        case DXGI_FORMAT_R32G32B32A32_UINT:     return VK_FORMAT_R32G32B32A32_UINT;
        case DXGI_FORMAT_R32G32B32A32_SINT:     return VK_FORMAT_R32G32B32A32_SINT;
        case DXGI_FORMAT_R32G32B32_TYPELESS:    return VK_FORMAT_R32G32B32_SFLOAT;
        case DXGI_FORMAT_R32G32B32_FLOAT:       return VK_FORMAT_R32G32B32_SFLOAT;
        case DXGI_FORMAT_R32G32B32_UINT:        return VK_FORMAT_R32G32B32_UINT;
        case DXGI_FORMAT_R32G32B32_SINT:        return VK_FORMAT_R32G32B32_SINT;
        case DXGI_FORMAT_R16G16B16A16_TYPELESS: return VK_FORMAT_R16G16B16A16_SFLOAT;
        case DXGI_FORMAT_R16G16B16A16_FLOAT:    return VK_FORMAT_R16G16B16A16_SFLOAT;
        case DXGI_FORMAT_R16G16B16A16_UNORM:    return VK_FORMAT_R16G16B16A16_UNORM;
        case DXGI_FORMAT_R16G16B16A16_UINT:     return VK_FORMAT_R16G16B16A16_UINT;
        case DXGI_FORMAT_R16G16B16A16_SNORM:    return VK_FORMAT_R16G16B16A16_SNORM;
        case DXGI_FORMAT_R16G16B16A16_SINT:     return VK_FORMAT_R16G16B16A16_SINT;
        case DXGI_FORMAT_R32G32_TYPELESS:       return VK_FORMAT_R32G32_SFLOAT;
        case DXGI_FORMAT_R32G32_FLOAT:          return VK_FORMAT_R32G32_SFLOAT;
        case DXGI_FORMAT_R32G32_UINT:           return VK_FORMAT_R32G32_UINT;
        case DXGI_FORMAT_R32G32_SINT:           return VK_FORMAT_R32G32_SINT;
        case DXGI_FORMAT_R10G10B10A2_TYPELESS:  return VK_FORMAT_A2B10G10R10_UNORM_PACK32;
        case DXGI_FORMAT_R10G10B10A2_UNORM:     return VK_FORMAT_A2B10G10R10_UNORM_PACK32;
        case DXGI_FORMAT_R10G10B10A2_UINT:      return VK_FORMAT_A2B10G10R10_UINT_PACK32;
        case DXGI_FORMAT_R11G11B10_FLOAT:       return VK_FORMAT_B10G11R11_UFLOAT_PACK32;
        case DXGI_FORMAT_R8G8B8A8_TYPELESS:     return VK_FORMAT_R8G8B8A8_UNORM;
        case DXGI_FORMAT_R8G8B8A8_UNORM:        return VK_FORMAT_R8G8B8A8_UNORM;
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:   return VK_FORMAT_R8G8B8A8_SRGB;
        case DXGI_FORMAT_R8G8B8A8_UINT:         return VK_FORMAT_R8G8B8A8_UINT;
        case DXGI_FORMAT_R8G8B8A8_SNORM:        return VK_FORMAT_R8G8B8A8_SNORM;
        case DXGI_FORMAT_R8G8B8A8_SINT:         return VK_FORMAT_R8G8B8A8_SINT;
        case DXGI_FORMAT_R16G16_TYPELESS:       return VK_FORMAT_R16G16_SFLOAT;
        case DXGI_FORMAT_R16G16_FLOAT:          return VK_FORMAT_R16G16_SFLOAT;
        case DXGI_FORMAT_R16G16_UNORM:          return VK_FORMAT_R16G16_UNORM;
        case DXGI_FORMAT_R16G16_UINT:           return VK_FORMAT_R16G16_UINT;
        case DXGI_FORMAT_R16G16_SNORM:          return VK_FORMAT_R16G16_SNORM;
        case DXGI_FORMAT_R16G16_SINT:           return VK_FORMAT_R16G16_SINT;
        case DXGI_FORMAT_R32_TYPELESS:          return VK_FORMAT_R32_UINT;
        case DXGI_FORMAT_D32_FLOAT:             return VK_FORMAT_D32_SFLOAT;
        case DXGI_FORMAT_R32_FLOAT:             return VK_FORMAT_R32_SFLOAT;
        case DXGI_FORMAT_R32_UINT:              return VK_FORMAT_R32_UINT;
        case DXGI_FORMAT_R32_SINT:              return VK_FORMAT_R32_SINT;
        case DXGI_FORMAT_R8G8_TYPELESS:         return VK_FORMAT_R8G8_UNORM;
        case DXGI_FORMAT_R8G8_UNORM:            return VK_FORMAT_R8G8_UNORM;
        case DXGI_FORMAT_R8G8_UINT:             return VK_FORMAT_R8G8_UINT;
        case DXGI_FORMAT_R8G8_SNORM:            return VK_FORMAT_R8G8_SNORM;
        case DXGI_FORMAT_R8G8_SINT:             return VK_FORMAT_R8G8_SINT;
        case DXGI_FORMAT_R16_TYPELESS:          return VK_FORMAT_R16_UINT;
        case DXGI_FORMAT_R16_FLOAT:             return VK_FORMAT_R16_SFLOAT;
        case DXGI_FORMAT_D16_UNORM:             return VK_FORMAT_D16_UNORM;
        case DXGI_FORMAT_R16_UNORM:             return VK_FORMAT_R16_UNORM;
        case DXGI_FORMAT_R16_UINT:              return VK_FORMAT_R16_UINT;
        case DXGI_FORMAT_R16_SNORM:             return VK_FORMAT_R16_SNORM;
        case DXGI_FORMAT_R16_SINT:              return VK_FORMAT_R16_SINT;
        case DXGI_FORMAT_R8_TYPELESS:           return VK_FORMAT_R8_UNORM;
        case DXGI_FORMAT_R8_UNORM:              return VK_FORMAT_R8_UNORM;
        case DXGI_FORMAT_R8_UINT:               return VK_FORMAT_R8_UINT;
        case DXGI_FORMAT_R8_SNORM:              return VK_FORMAT_R8_SNORM;
        case DXGI_FORMAT_R8_SINT:               return VK_FORMAT_R8_SINT;
        case DXGI_FORMAT_A8_UNORM:              return VK_FORMAT_A8_UNORM;
        case DXGI_FORMAT_BC1_TYPELESS:
        case DXGI_FORMAT_BC1_UNORM:             return VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
        case DXGI_FORMAT_BC1_UNORM_SRGB:        return VK_FORMAT_BC1_RGBA_SRGB_BLOCK;
        case DXGI_FORMAT_BC2_TYPELESS:
        case DXGI_FORMAT_BC2_UNORM:             return VK_FORMAT_BC2_UNORM_BLOCK;
        case DXGI_FORMAT_BC2_UNORM_SRGB:        return VK_FORMAT_BC2_SRGB_BLOCK;
        case DXGI_FORMAT_BC3_TYPELESS:
        case DXGI_FORMAT_BC3_UNORM:             return VK_FORMAT_BC3_UNORM_BLOCK;
        case DXGI_FORMAT_BC3_UNORM_SRGB:        return VK_FORMAT_BC3_SRGB_BLOCK;
        case DXGI_FORMAT_BC4_TYPELESS:
        case DXGI_FORMAT_BC4_UNORM:             return VK_FORMAT_BC4_UNORM_BLOCK;
        case DXGI_FORMAT_BC4_SNORM:             return VK_FORMAT_BC4_SNORM_BLOCK;
        case DXGI_FORMAT_BC5_TYPELESS:
        case DXGI_FORMAT_BC5_UNORM:             return VK_FORMAT_BC5_UNORM_BLOCK;
        case DXGI_FORMAT_BC5_SNORM:             return VK_FORMAT_BC5_SNORM_BLOCK;
        case DXGI_FORMAT_BC6H_TYPELESS:
        case DXGI_FORMAT_BC6H_UF16:             return VK_FORMAT_BC6H_UFLOAT_BLOCK;
        case DXGI_FORMAT_BC6H_SF16:             return VK_FORMAT_BC6H_SFLOAT_BLOCK;
        case DXGI_FORMAT_BC7_TYPELESS:
        case DXGI_FORMAT_BC7_UNORM:             return VK_FORMAT_BC7_UNORM_BLOCK;
        case DXGI_FORMAT_BC7_UNORM_SRGB:        return VK_FORMAT_BC7_SRGB_BLOCK;
        case DXGI_FORMAT_B5G6R5_UNORM:          return VK_FORMAT_R5G6B5_UNORM_PACK16;
        case DXGI_FORMAT_B5G5R5A1_UNORM:        return VK_FORMAT_A1R5G5B5_UNORM_PACK16;
        case DXGI_FORMAT_B8G8R8A8_UNORM:        return VK_FORMAT_B8G8R8A8_UNORM;
        case DXGI_FORMAT_B8G8R8X8_UNORM:        return VK_FORMAT_B8G8R8A8_UNORM;
        case DXGI_FORMAT_B8G8R8A8_TYPELESS:     return VK_FORMAT_B8G8R8A8_UNORM;
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:   return VK_FORMAT_B8G8R8A8_SRGB;
        case DXGI_FORMAT_B8G8R8X8_TYPELESS:     return VK_FORMAT_B8G8R8A8_UNORM;
        case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:   return VK_FORMAT_B8G8R8A8_SRGB;
        case DXGI_FORMAT_AYUV:                  return VK_FORMAT_R8G8B8A8_UNORM;
        case DXGI_FORMAT_NV12:                  return VK_FORMAT_G8_B8R8_2PLANE_420_UNORM;
        case DXGI_FORMAT_P010:                  return VK_FORMAT_G10X6_B10X6R10X6_2PLANE_420_UNORM_3PACK16;
        case DXGI_FORMAT_P016:                  return VK_FORMAT_G16_B16R16_2PLANE_420_UNORM;
        case DXGI_FORMAT_420_OPAQUE:            return VK_FORMAT_G8_B8R8_2PLANE_420_UNORM;
        case DXGI_FORMAT_YUY2:                  return VK_FORMAT_G8B8G8R8_422_UNORM;
        case DXGI_FORMAT_B4G4R4A4_UNORM:        return VK_FORMAT_A4R4G4B4_UNORM_PACK16;
        default:                                return VK_FORMAT_UNDEFINED;
    }
}

#define A740_FMT_FAMILY(...) do { \
    static const VkFormat fmts[] = { __VA_ARGS__ }; \
    *vk_formats = fmts; \
    *vk_count = (uint32_t)ARRAY_SIZE(fmts); \
    return true; \
} while (0)

static bool a740_dxgi_to_vk_format_family(
    DXGI_FORMAT format, const VkFormat **vk_formats, uint32_t *vk_count)
{
    switch (format) {
        case DXGI_FORMAT_R32G32B32A32_TYPELESS:
            A740_FMT_FAMILY(VK_FORMAT_R32G32B32A32_UINT, VK_FORMAT_R32G32B32A32_SINT, VK_FORMAT_R32G32B32A32_SFLOAT);
        case DXGI_FORMAT_R32G32B32_TYPELESS:
            A740_FMT_FAMILY(VK_FORMAT_R32G32B32_UINT, VK_FORMAT_R32G32B32_SINT, VK_FORMAT_R32G32B32_SFLOAT);
        case DXGI_FORMAT_R16G16B16A16_TYPELESS:
            A740_FMT_FAMILY(VK_FORMAT_R16G16B16A16_UNORM, VK_FORMAT_R16G16B16A16_SNORM, VK_FORMAT_R16G16B16A16_UINT, VK_FORMAT_R16G16B16A16_SINT, VK_FORMAT_R16G16B16A16_SFLOAT);
        case DXGI_FORMAT_R10G10B10A2_TYPELESS:
            A740_FMT_FAMILY(VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_FORMAT_A2B10G10R10_UINT_PACK32);
        case DXGI_FORMAT_R8G8B8A8_TYPELESS:
            A740_FMT_FAMILY(VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_SNORM, VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_R8G8B8A8_UINT, VK_FORMAT_R8G8B8A8_SINT);
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
            A740_FMT_FAMILY(VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_SRGB);
        case DXGI_FORMAT_R16G16_TYPELESS:
            A740_FMT_FAMILY(VK_FORMAT_R16G16_UNORM, VK_FORMAT_R16G16_SNORM, VK_FORMAT_R16G16_UINT, VK_FORMAT_R16G16_SINT, VK_FORMAT_R16G16_SFLOAT);
        case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_B8G8R8X8_UNORM:
        case DXGI_FORMAT_B8G8R8A8_TYPELESS:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        case DXGI_FORMAT_B8G8R8X8_TYPELESS:
        case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
            A740_FMT_FAMILY(VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_B8G8R8A8_SRGB);
        case DXGI_FORMAT_R8_TYPELESS:
            A740_FMT_FAMILY(VK_FORMAT_R8_UNORM, VK_FORMAT_R8_UINT, VK_FORMAT_R8_SNORM);
        case DXGI_FORMAT_A8_UNORM:
            A740_FMT_FAMILY(VK_FORMAT_R8_UNORM, VK_FORMAT_A8_UNORM);
        /* VUID-VkImageCreateInfo-pNext-10062: list only plane-compatible
         * formats, in the same Y/UV pairs as DXVK's DXGI format families. */
        case DXGI_FORMAT_NV12:
        case DXGI_FORMAT_420_OPAQUE:
            A740_FMT_FAMILY(VK_FORMAT_R8_UNORM, VK_FORMAT_R8G8_UNORM, VK_FORMAT_R8_UINT, VK_FORMAT_R8G8_UINT);
        case DXGI_FORMAT_P010:
        case DXGI_FORMAT_P016:
            A740_FMT_FAMILY(VK_FORMAT_R16_UNORM, VK_FORMAT_R16G16_UNORM, VK_FORMAT_R16_UINT, VK_FORMAT_R16G16_UINT);
        case DXGI_FORMAT_YUY2:
            A740_FMT_FAMILY(VK_FORMAT_G8B8G8R8_422_UNORM, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_UINT);
        default:
            return false;
    }
}

static VkSampleCountFlagBits a740_dxgi_to_vk_samples(UINT count) {
    switch (count) {
        case 0:
        case 1:  return VK_SAMPLE_COUNT_1_BIT;
        case 2:  return VK_SAMPLE_COUNT_2_BIT;
        case 4:  return VK_SAMPLE_COUNT_4_BIT;
        case 8:  return VK_SAMPLE_COUNT_8_BIT;
        case 16: return VK_SAMPLE_COUNT_16_BIT;
        default: return 0;
    }
}

static int a740_find_mem_type(A740D11Device *device, VkMemoryPropertyFlags flags, uint32_t req_bits) {
    VkPhysicalDeviceMemoryProperties2 props = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2,
    };
    device->vk_GetPhysicalDeviceMemoryProperties2(device->vk_phys, &props);
    for (uint32_t i = 0; i < props.memoryProperties.memoryTypeCount; i++) {
        if ((req_bits & (1u << i)) &&
            (props.memoryProperties.memoryTypes[i].propertyFlags & flags) == flags) {
            return (int)i;
        }
    }
    return -1;
}

static VkImageUsageFlags a740_shared_image_usage(DXGI_FORMAT fmt, UINT bind_flags) {
    if (a740_d11_is_planar_yuv((uint32_t)fmt)) {
        /* MUTABLE_FORMAT + EXTENDED_USAGE allow color attachments through
         * the R/RG plane views even when the parent YUV format lacks it. */
        VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                  VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                  VK_IMAGE_USAGE_SAMPLED_BIT;
        if (a740_d11_planar_render_target((uint32_t)fmt, bind_flags))
            usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        return usage;
    }
    if (fmt == DXGI_FORMAT_D32_FLOAT || fmt == DXGI_FORMAT_D16_UNORM) {
        return VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
               VK_IMAGE_USAGE_TRANSFER_DST_BIT |
               VK_IMAGE_USAGE_SAMPLED_BIT |
               VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    }
    if (a740_d11_is_block_compressed((uint32_t)fmt)) {
        return VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
               VK_IMAGE_USAGE_TRANSFER_DST_BIT |
               VK_IMAGE_USAGE_SAMPLED_BIT;
    }
    VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                              VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                              VK_IMAGE_USAGE_SAMPLED_BIT |
                              VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    /* Only set VK_IMAGE_USAGE_STORAGE_BIT when UAV is explicitly requested,
     * otherwise Turnip disables UBWC 4.0 on MUTABLE_FORMAT optimal shared images! */
    if (bind_flags & D3D11_BIND_UNORDERED_ACCESS)
        usage |= VK_IMAGE_USAGE_STORAGE_BIT;
    return usage;
}

static VkFormat a740_resolve_vk_format(A740D11Device *device, DXGI_FORMAT format) {
    VkFormat vk_fmt = a740_dxgi_to_vk_format(format);
    if (vk_fmt == VK_FORMAT_A8_UNORM && device && device->vk_GetPhysicalDeviceFormatProperties2) {
        VkFormatProperties2 fp = { .sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2 };
        device->vk_GetPhysicalDeviceFormatProperties2(device->vk_phys, VK_FORMAT_A8_UNORM, &fp);
        const VkFormatFeatureFlags need = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                                          VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT |
                                          VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT;
        if ((fp.formatProperties.optimalTilingFeatures & need) != need)
            vk_fmt = VK_FORMAT_R8_UNORM;
    }
    return vk_fmt;
}

/* Create or import a dedicated external VkImage + VkDeviceMemory backed by Adreno740 GEM BO.
 * If import_bo != 0: imports existing GEM BO via OPAQUE_WIN32_KMT_BIT.
 * If import_bo == 0: allocates new shareable GEM BO and exports its handle to *out_gem_bo. */
static HRESULT a740_create_or_import_vk_image(
    A740D11Device *device,
    const D3D11_TEXTURE2D_DESC1 *desc,
    VkImageTiling tiling,
    const void *image_pnext,
    uint32_t import_bo,
    VkDeviceMemory *out_memory,
    VkImage *out_image,
    uint32_t *out_gem_bo,
    uint64_t *out_alloc_size)
{
    VkFormat vk_fmt = a740_resolve_vk_format(device, desc->Format);
    VkSampleCountFlagBits samples = a740_dxgi_to_vk_samples(desc->SampleDesc.Count);
    if (vk_fmt == VK_FORMAT_UNDEFINED || samples == 0)
        return E_INVALIDARG;

    VkExternalMemoryImageCreateInfo ext_info = {
        .sType       = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,
        .pNext       = image_pnext,
        .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_KMT_BIT,
    };

    VkImageFormatListCreateInfo fmt_list = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO,
        .pNext = &ext_info,
    };

    VkImageCreateFlags img_flags = VK_IMAGE_CREATE_EXTENDED_USAGE_BIT;
    const void *ci_pnext = &ext_info;
    if (a740_dxgi_to_vk_format_family(desc->Format, &fmt_list.pViewFormats, &fmt_list.viewFormatCount)) {
        img_flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
        ci_pnext = &fmt_list;
    }

    VkImageCreateInfo img_ci = {
        .sType                 = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .pNext                 = ci_pnext,
        .flags                 = img_flags,
        .imageType             = VK_IMAGE_TYPE_2D,
        .format                = vk_fmt,
        .extent                = { desc->Width, desc->Height, 1 },
        .mipLevels             = desc->MipLevels ? desc->MipLevels : 1u,
        .arrayLayers           = desc->ArraySize ? desc->ArraySize : 1u,
        .samples               = samples,
        .tiling                = tiling,
        .usage                 = a740_shared_image_usage(desc->Format, desc->BindFlags),
        .sharingMode           = VK_SHARING_MODE_EXCLUSIVE,
        .queueFamilyIndexCount = 0,
        .pQueueFamilyIndices   = NULL,
        .initialLayout         = VK_IMAGE_LAYOUT_UNDEFINED,
    };

    VkImage img = VK_NULL_HANDLE;
    VkResult vkr = device->vk_CreateImage(device->vk_dev, &img_ci, NULL, &img);
    if (vkr != VK_SUCCESS) {
        A740_ERR("vkCreateImage failed: fmt=%u %ux%u tiling=%d res=%s",
                 (unsigned)desc->Format, desc->Width, desc->Height, (int)tiling, a740_vk_result_str(vkr));
        return (vkr == VK_ERROR_OUT_OF_HOST_MEMORY || vkr == VK_ERROR_OUT_OF_DEVICE_MEMORY)
            ? E_OUTOFMEMORY
            : (vkr == VK_ERROR_DEVICE_LOST ? (HRESULT)0x887A0005L /* DXGI_ERROR_DEVICE_REMOVED */ : E_FAIL);
    }

    VkImageMemoryRequirementsInfo2 req_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2,
        .image = img,
    };
    VkMemoryRequirements2 req = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2,
    };
    device->vk_GetImageMemoryRequirements2(device->vk_dev, &req_info, &req);

    int mem_idx = a740_find_mem_type(device, 0, req.memoryRequirements.memoryTypeBits);
    if (mem_idx < 0) {
        device->vk_DestroyImage(device->vk_dev, img, NULL);
        return E_FAIL;
    }

    VkMemoryDedicatedAllocateInfo dedicated = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,
        .image = img,
    };
    VkExportMemoryAllocateInfo export_info = {
        .sType       = VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO,
        .pNext       = &dedicated,
        .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_KMT_BIT,
    };
    VkImportMemoryWin32HandleInfoKHR import_info = {
        .sType      = VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR,
        .pNext      = &dedicated,
        .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_KMT_BIT,
        .handle     = (HANDLE)(uintptr_t)import_bo,
    };

    VkMemoryAllocateInfo alloc_ci = {
        .sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .pNext           = (import_bo != 0u) ? (const void *)&import_info : (const void *)&export_info,
        .allocationSize  = req.memoryRequirements.size,
        .memoryTypeIndex = (uint32_t)mem_idx,
    };

    VkDeviceMemory mem = VK_NULL_HANDLE;
    vkr = device->vk_AllocateMemory(device->vk_dev, &alloc_ci, NULL, &mem);
    if (vkr != VK_SUCCESS) {
        A740_ERR("vkAllocateMemory(import=%u size=%llu) failed: %s",
                 import_bo, (unsigned long long)req.memoryRequirements.size, a740_vk_result_str(vkr));
        device->vk_DestroyImage(device->vk_dev, img, NULL);
        /* Never map VK_ERROR_INVALID_EXTERNAL_HANDLE to E_OUTOFMEMORY: dwmcore.dll calls
         * TerminateProcessOnMemoryExhaustion (0xC00001AD) on E_OUTOFMEMORY from OpenResource! */
        if (vkr == VK_ERROR_OUT_OF_HOST_MEMORY || vkr == VK_ERROR_OUT_OF_DEVICE_MEMORY)
            return E_OUTOFMEMORY;
        if (vkr == VK_ERROR_DEVICE_LOST)
            return (HRESULT)0x887A0005L /* DXGI_ERROR_DEVICE_REMOVED */;
        if (vkr == VK_ERROR_INVALID_EXTERNAL_HANDLE)
            return E_INVALIDARG;
        return E_FAIL;
    }

    VkBindImageMemoryInfo bind_info = {
        .sType        = VK_STRUCTURE_TYPE_BIND_IMAGE_MEMORY_INFO,
        .image        = img,
        .memory       = mem,
        .memoryOffset = 0,
    };
    vkr = device->vk_BindImageMemory2(device->vk_dev, 1, &bind_info);
    if (vkr != VK_SUCCESS) {
        A740_ERR("vkBindImageMemory2 failed: %s", a740_vk_result_str(vkr));
        device->vk_FreeMemory(device->vk_dev, mem, NULL);
        device->vk_DestroyImage(device->vk_dev, img, NULL);
        return (vkr == VK_ERROR_OUT_OF_HOST_MEMORY || vkr == VK_ERROR_OUT_OF_DEVICE_MEMORY)
            ? E_OUTOFMEMORY
            : (vkr == VK_ERROR_DEVICE_LOST ? (HRESULT)0x887A0005L /* DXGI_ERROR_DEVICE_REMOVED */ : E_FAIL);
    }

    if (import_bo == 0u && out_gem_bo != NULL) {
        VkMemoryGetWin32HandleInfoKHR get_h = {
            .sType      = VK_STRUCTURE_TYPE_MEMORY_GET_WIN32_HANDLE_INFO_KHR,
            .memory     = mem,
            .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_KMT_BIT,
        };
        HANDLE raw_h = NULL;
        vkr = device->vk_GetMemoryWin32HandleKHR(device->vk_dev, &get_h, &raw_h);
        if (vkr != VK_SUCCESS || raw_h == NULL) {
            A740_ERR("vkGetMemoryWin32HandleKHR failed: %s", a740_vk_result_str(vkr));
            device->vk_FreeMemory(device->vk_dev, mem, NULL);
            device->vk_DestroyImage(device->vk_dev, img, NULL);
            if (vkr == VK_ERROR_OUT_OF_HOST_MEMORY || vkr == VK_ERROR_OUT_OF_DEVICE_MEMORY)
                return E_OUTOFMEMORY;
            if (vkr == VK_ERROR_DEVICE_LOST)
                return (HRESULT)0x887A0005L /* DXGI_ERROR_DEVICE_REMOVED */;
            if (vkr == VK_ERROR_INVALID_EXTERNAL_HANDLE)
                return E_INVALIDARG;
            return E_FAIL;
        }
        *out_gem_bo = (uint32_t)(uintptr_t)raw_h;
    }

    *out_image = img;
    *out_memory = mem;
    if (out_alloc_size)
        *out_alloc_size = req.memoryRequirements.size;
    return S_OK;
}

static void a740_upload_initial_subresources(
    A740D11Device *device, ID3D11Resource *res,
    const D3D11_SUBRESOURCE_DATA *init_data, size_t count)
{
    for (size_t i = 0; i < count; i++) {
        ID3D11DeviceContext1_UpdateSubresource(
            device->base.pCtx1, res, (UINT)i, NULL,
            init_data[i].pSysMem, init_data[i].SysMemPitch, init_data[i].SysMemSlicePitch);
    }
    if (FAILED(DXVK_IDXGIVkInteropDevice1_FlushRenderingCommands(device->base.pDev1)))
        ID3D11DeviceContext1_Flush(device->base.pCtx1);
}

static uint32_t a740_ddi_shared_misc_flags(UINT ddi_misc) {
    uint32_t out = 0u;
    if (ddi_misc & D3D10_DDI_RESOURCE_MISC_SHARED)
        out |= A740_D3D11_MISC_SHARED;
#ifdef D3D10_1_DDI_RESOURCE_MISC_SHARED_KEYEDMUTEX
    if (ddi_misc & D3D10_1_DDI_RESOURCE_MISC_SHARED_KEYEDMUTEX)
        out |= A740_D3D11_MISC_SHARED_KEYEDMUTEX;
#endif
#ifdef D3D11_1DDI_RESOURCE_MISC_SHARED_NTHANDLE
    if (ddi_misc & D3D11_1DDI_RESOURCE_MISC_SHARED_NTHANDLE)
        out |= A740_D3D11_MISC_SHARED_NTHANDLE;
#endif
#ifdef D3DWDDM2_0DDI_RESOURCE_MISC_DISPLAYABLE_SURFACE
    if (ddi_misc & D3DWDDM2_0DDI_RESOURCE_MISC_DISPLAYABLE_SURFACE)
        out |= A740_D3D11_MISC_SHARED_DISPLAYABLE;
#else
    if (ddi_misc & 0x00020000u)
        out |= A740_D3D11_MISC_SHARED_DISPLAYABLE;
#endif
    return out;
}

static bool a740_is_shared_ddi_misc(UINT misc_flags) {
    return a740_ddi_shared_misc_flags(misc_flags) != 0u;
}

#ifndef TOPAZGPU_NR_SCANOUT_HINT
#define TOPAZGPU_NR_SCANOUT_HINT 0x1004u
#endif
#ifndef TOPAZGPU_NR_DPU_UBWC_INFO
#define TOPAZGPU_NR_DPU_UBWC_INFO 0x1009u
#endif
#ifndef TOPAZGPU_ALLOC_F_UBWC
#define TOPAZGPU_ALLOC_F_UBWC 0x10u
#endif

static void a740_send_scanout_hint(A740D11Device *device, uint32_t enable) {
    if (!device || !device->base.pAdapter || !device->base.pAdapter->hRTAdapter.handle ||
        !device->base.KTCallbacks.pfnEscapeCb)
        return;
    struct topazgpu_escape esc;
    memset(&esc, 0, sizeof(esc));
    esc.magic = TOPAZGPU_ESC_MAGIC;
    esc.nr    = TOPAZGPU_NR_SCANOUT_HINT;
    esc.size  = sizeof(uint32_t);
    memcpy(esc.data, &enable, sizeof(enable));
    D3DDDICB_ESCAPE cb;
    memset(&cb, 0, sizeof(cb));
    cb.hDevice               = device->base.hRTDevice.handle;
    cb.pPrivateDriverData    = &esc;
    cb.PrivateDriverDataSize = sizeof(esc);
    (void)device->base.KTCallbacks.pfnEscapeCb(device->base.pAdapter->hRTAdapter.handle, &cb);
}

static bool a740_query_dpu_ubwc_ready(A740D11Device *device, uint32_t vidpn) {
    const char *env = getenv("ADRENO_DPU_UBWC");
    if (env != NULL && env[0] == '0' && env[1] == '\0')
        return false;
    if (!device || !device->base.pAdapter || !device->base.pAdapter->hRTAdapter.handle ||
        !device->base.KTCallbacks.pfnEscapeCb)
        return false;
    struct {
        uint32_t ready;
        uint32_t scanout_eligible;
        uint32_t ubwc_dec_version;
        uint32_t ubwc_static;
        uint32_t ubwc_ctrl2;
        uint32_t ubwc_pred_mode;
        uint32_t highest_bank_bit;
        uint32_t ubwc_swizzle;
        uint32_t ubwc_flips;
        uint32_t ubwc_errors;
        uint32_t ubwc_locked_out;
        uint32_t last_error_status;
        uint32_t reserved[4];
    } info;
    memset(&info, 0, sizeof(info));
    struct topazgpu_escape esc;
    memset(&esc, 0, sizeof(esc));
    esc.magic = TOPAZGPU_ESC_MAGIC;
    esc.nr    = TOPAZGPU_NR_DPU_UBWC_INFO;
    esc.size  = (uint32_t)sizeof(info);
    D3DDDICB_ESCAPE cb;
    memset(&cb, 0, sizeof(cb));
    cb.hDevice               = device->base.hRTDevice.handle;
    cb.pPrivateDriverData    = &esc;
    cb.PrivateDriverDataSize = sizeof(esc);
    if (FAILED(device->base.KTCallbacks.pfnEscapeCb(device->base.pAdapter->hRTAdapter.handle, &cb)))
        return false;
    if (esc.ret != 0)
        return false;
    memcpy(&info, esc.data, sizeof(info));
    return a740_d11_ubwc_info_eligible_for_target(
        info.ready, info.scanout_eligible, info.ubwc_locked_out, info.reserved[0], vidpn);
}

static bool a740_query_bo_ubwc_meta(
    A740D11Device *device, uint32_t gem_bo,
    const D3D11_TEXTURE2D_DESC1 *desc, uint64_t size, uint32_t *pitch)
{
    if (!device || gem_bo == 0u || !device->base.pAdapter || !device->base.pAdapter->hRTAdapter.handle ||
        !device->base.KTCallbacks.pfnEscapeCb)
        return false;
    A740_UBWC_BO_META_WIRE meta;
    struct topazgpu_escape esc;
    a740_d11_ubwc_query(&esc, gem_bo, &meta);
    D3DDDICB_ESCAPE cb;
    memset(&cb, 0, sizeof(cb));
    cb.hDevice               = device->base.hRTDevice.handle;
    cb.pPrivateDriverData    = &esc;
    cb.PrivateDriverDataSize = sizeof(esc);
    if (FAILED(device->base.KTCallbacks.pfnEscapeCb(device->base.pAdapter->hRTAdapter.handle, &cb)))
        return false;
    return a740_d11_ubwc_result(&esc, &meta, desc->Width, desc->Height,
                                (uint32_t)desc->Format, size, pitch);
}

VOID APIENTRY a740_create_resource(
    D3D10DDI_HDEVICE hDevice,
    const D3D11DDIARG_CREATERESOURCE *pArgs,
    D3D10DDI_HRESOURCE hResource,
    D3D10DDI_HRTRESOURCE hRTResource)
{
    A740D11Device *device     = (A740D11Device *)hDevice.pDrvPrivate;
    A740D11Resource *resource = (A740D11Resource *)hResource.pDrvPrivate;
    if (!device || !resource || !pArgs)
        return;

    memset(resource, 0, sizeof(*resource));
    resource->base.hRTResource = hRTResource;
    resource->base.Dimension   = pArgs->ResourceDimension;
    resource->base.Format      = pArgs->Format;
    resource->base.MipLevels   = pArgs->MipLevels ? pArgs->MipLevels : 1u;
    resource->base.ArraySize   = pArgs->ArraySize ? pArgs->ArraySize : 1u;
    resource->base.BindFlags   = pArgs->BindFlags;
    resource->base.MiscFlags   = pArgs->MiscFlags;
    resource->base.MapFlags    = pArgs->MapFlags;
    resource->base.Usage       = pArgs->Usage;
    resource->base.SampleDesc  = pArgs->SampleDesc;
    if (resource->base.SampleDesc.Count == 0)
        resource->base.SampleDesc.Count = 1;
    resource->base.ByteStride  = pArgs->ByteStride;

    if (pArgs->pMipInfoList) {
        resource->base.Width  = pArgs->pMipInfoList[0].TexelWidth;
        resource->base.Height = pArgs->pMipInfoList[0].TexelHeight;
        resource->base.Depth  = pArgs->pMipInfoList[0].TexelDepth;
    }

    bool bind_present = (pArgs->BindFlags & D3D10_DDI_BIND_PRESENT) != 0u;
    bool is_primary   = (pArgs->pPrimaryDesc != NULL);
    bool is_shared    = a740_is_shared_ddi_misc(pArgs->MiscFlags);

    resource->base.IsPresentable = is_primary ? TRUE : FALSE;
    resource->base.IsShared      = is_shared ? TRUE : FALSE;

    /* Zero-copy Turnip Vulkan WSI Present-Only Shell: wrap the app's own Turnip
     * scanout BO directly into a WDDM KMD allocation with ZERO DXVK device,
     * ZERO second Turnip BO, and ZERO CopyResource indirection. */
    if (device->wsi_shell_mode) {
        if (pArgs->ResourceDimension != D3D10DDIRESOURCE_TEXTURE2D ||
            !(is_primary || bind_present) || !device->wsi_shell) {
            A740_ERR("CreateResource(WSI shell): unexpected resource dim=%u bind=0x%x prim=%d",
                     (unsigned)pArgs->ResourceDimension, (unsigned)pArgs->BindFlags, is_primary ? 1 : 0);
            tritonSetError(&device->base, E_NOTIMPL);
            return;
        }
        uint32_t slot = 0u, gem_bo = 0u;
        if (!a740_d11_wsi_shell_pop_bo(device->wsi_shell,
                                       resource->base.Width, resource->base.Height,
                                       &slot, &gem_bo)) {
            A740_ERR("CreateResource(WSI shell): BO pop failed (%ux%u cursor=%u count=%u)",
                     resource->base.Width, resource->base.Height,
                     device->wsi_shell->alloc_cursor, device->wsi_shell->bo_count);
            tritonSetError(&device->base, E_OUTOFMEMORY);
            return;
        }

        bool shell_ubwc = (a740_d11_wsi_shell_alloc_flags(device->wsi_shell) & TOPAZGPU_ALLOC_F_UBWC) != 0u;
        struct topazgpu_alloc ta;
        if (!a740_d11_pack_alloc(
                &ta, resource->base.Width, resource->base.Height,
                device->wsi_shell->pitch, (uint32_t)resource->base.Format,
                gem_bo, device->wsi_shell->bo_offset, (uint64_t)device->wsi_shell->size,
                0u, 0u, 1u, 1u, 1u,
                is_primary, is_primary ? pArgs->pPrimaryDesc->VidPnSourceId : 0u,
                shell_ubwc)) {
            A740_ERR("CreateResource(WSI shell): topazgpu_alloc pack failed (%ux%u pitch=%u sz=%u bo=%u)",
                     resource->base.Width, resource->base.Height,
                     device->wsi_shell->pitch, device->wsi_shell->size, gem_bo);
            tritonSetError(&device->base, E_OUTOFMEMORY);
            return;
        }
        if (is_primary) {
            ta.reserved[2] = pArgs->pPrimaryDesc->ModeDesc.RefreshRate.Numerator;
            ta.reserved[3] = pArgs->pPrimaryDesc->ModeDesc.RefreshRate.Denominator;
            a740_d11_pack_primary_rotation(
                &ta, (uint32_t)pArgs->pPrimaryDesc->ModeDesc.Rotation,
                (pArgs->pPrimaryDesc->Flags & 0x2u /* DXGI_DDI_PRIMARY_NONPREROTATED */) != 0u);
        }
        if (bind_present && !is_primary)
            ta.flags |= TOPAZGPU_ALLOC_F_PRESENT;
        if (shell_ubwc)
            ta.flags |= TOPAZGPU_ALLOC_F_UBWC;

        D3DDDI_ALLOCATIONINFO2 ai = {0};
        ai.pPrivateDriverData    = &ta;
        ai.PrivateDriverDataSize = sizeof(ta);
        ai.Flags.Primary         = is_primary ? 1u : 0u;
        if (is_primary)
            ai.VidPnSourceId     = pArgs->pPrimaryDesc->VidPnSourceId;

        D3DDDICB_ALLOCATE allocate = {0};
        allocate.hResource        = hRTResource.handle;
        allocate.NumAllocations   = 1;
        allocate.pAllocationInfo2 = &ai;

        HRESULT whr = device->base.KTCallbacks.pfnAllocateCb(device->base.hRTDevice.handle, &allocate);
        if (FAILED(whr) || ai.hAllocation == 0) {
            A740_ERR("CreateResource(WSI shell): pfnAllocateCb failed hr=0x%08lx bo=%u slot=%u",
                     (unsigned long)whr, gem_bo, slot);
            tritonSetError(&device->base, FAILED(whr) ? whr : E_OUTOFMEMORY);
            return;
        }

        resource->base.hKMAllocation = ai.hAllocation;
        resource->base.hKMResource   = allocate.hKMResource;
        resource->gem_bo             = gem_bo;
        resource->wsi_slot           = slot;
        resource->owns_km_alloc      = TRUE;
        resource->is_optimal_shared  = shell_ubwc ? TRUE : FALSE;

        whr = a740_make_resident(device, ai.hAllocation);
        if (FAILED(whr)) {
            a740_destroy_resource(hDevice, hResource);
            tritonSetError(&device->base, whr);
            return;
        }
        resource->is_resident = (device->base.hPagingQueue != 0) ? TRUE : FALSE;
        A740_INFO("CreateResource(WSI zero-copy): slot=%u %ux%u fmt=%u bo=%u alloc=0x%x pitch=%u",
                  slot, resource->base.Width, resource->base.Height,
                  (unsigned)resource->base.Format, gem_bo, (unsigned)ai.hAllocation,
                  device->wsi_shell->pitch);
        return;
    }

    D3D11_USAGE usage = D3D11_USAGE_DEFAULT;
    UINT cpu_access = 0, bind = 0, misc = 0;
    tritonTranslateUsage(pArgs, &usage, &cpu_access, &bind, &misc);

    if (bind_present || is_primary) {
        if (usage != D3D11_USAGE_STAGING)
            bind |= D3D11_BIND_SHADER_RESOURCE;
        misc |= D3D11_RESOURCE_MISC_SHARED;
    }

    D3D11_SUBRESOURCE_DATA *init_data = tritonBuildInitData(pArgs);
    if (pArgs->pInitialDataUP != NULL && init_data == NULL) {
        A740_ERR("CreateResource: failed to build initial subresource data (%ux%u)",
                 resource->base.Width, resource->base.Height);
        tritonSetError(&device->base, E_OUTOFMEMORY);
        return;
    }
    HRESULT hr = E_FAIL;

    /* Zero-copy WDDM KMD shared / primary / presentable 2D textures */
    if (pArgs->ResourceDimension == D3D10DDIRESOURCE_TEXTURE2D &&
        (is_primary || bind_present || is_shared)) {
        uint32_t shared_misc = a740_ddi_shared_misc_flags(pArgs->MiscFlags);
        bool is_scanout_candidate = is_primary || bind_present ||
                                    (shared_misc & A740_D3D11_MISC_SHARED_DISPLAYABLE) != 0u;
        bool use_linear = a740_d11_should_use_linear_shared_ex(
            resource->base.MipLevels, resource->base.ArraySize,
            resource->base.SampleDesc.Count, (uint32_t)resource->base.Format,
            is_primary || bind_present, shared_misc);
        /* Only genuine primary allocations may opt into automatic UBWC 4.0 scanout.
         * Non-primary BIND_PRESENT / SHARED_DISPLAYABLE backbuffers (e.g. BitBlt swapchains
         * such as Unity force-d3d11-bitblt-model) are consumed via KMD linear CPU Blt
         * (srcFlags=0x14 -> silently dropped by eng.c), and check_mpo_support rejects
         * is_optimal_shared anyway. */
        uint32_t primary_vidpn = is_primary ? pArgs->pPrimaryDesc->VidPnSourceId : 0u;
        bool try_ubwc_scanout = a740_d11_should_try_ubwc_scanout_ex(
                is_primary,
                resource->base.Width, resource->base.Height,
                resource->base.MipLevels, resource->base.ArraySize,
                resource->base.SampleDesc.Count, (uint32_t)resource->base.Format,
                bind, cpu_access,
                primary_vidpn,
                is_primary ? (uint32_t)pArgs->pPrimaryDesc->ModeDesc.Rotation : 1u,
                is_primary ? (uint32_t)pArgs->pPrimaryDesc->Flags : 0u) &&
            a740_query_dpu_ubwc_ready(device, primary_vidpn);
        if (try_ubwc_scanout)
            use_linear = false;

        D3D11_TEXTURE2D_DESC1 desc = {
            .Width          = resource->base.Width,
            .Height         = resource->base.Height,
            .MipLevels      = resource->base.MipLevels,
            .ArraySize      = resource->base.ArraySize,
            .Format         = resource->base.Format,
            .SampleDesc     = resource->base.SampleDesc,
            .Usage          = usage,
            .BindFlags      = bind,
            .CPUAccessFlags = cpu_access,
            .MiscFlags      = a740_d11_normalize_dxvk_misc_flags(misc | shared_misc),
            .TextureLayout  = D3D11_TEXTURE_LAYOUT_UNDEFINED,
        };

        uint32_t gem_bo = 0;
        uint64_t alloc_size = 0;
        bool ubwc_active = false;
        uint32_t ubwc_pix_pitch = 0u;
        bool want_scanout_wc = is_scanout_candidate && (use_linear || try_ubwc_scanout);
        if (want_scanout_wc)
            a740_send_scanout_hint(device, 1u);
        hr = a740_create_or_import_vk_image(
            device, &desc,
            use_linear ? VK_IMAGE_TILING_LINEAR : VK_IMAGE_TILING_OPTIMAL,
            NULL, 0u,
            &resource->vk_memory, &resource->vk_image, &gem_bo, &alloc_size);
        if (want_scanout_wc)
            a740_send_scanout_hint(device, 0u);

        if (SUCCEEDED(hr) && try_ubwc_scanout) {
            if (a740_query_bo_ubwc_meta(device, gem_bo, &desc, alloc_size, &ubwc_pix_pitch)) {
                ubwc_active = true;
            } else {
                static LONG fallback_count;
                if (InterlockedIncrement(&fallback_count) <= 4)
                    A740_WARN("UBWC metadata unavailable or incompatible, using linear bo=%u %ux%u fmt=%u",
                              gem_bo, desc.Width, desc.Height, (unsigned)desc.Format);
                /* Turnip declined UBWC (e.g. TU_DEBUG=noubwc or mutable swap):
                 * seamlessly re-allocate as WC linear scanout surface! */
                device->vk_DestroyImage(device->vk_dev, resource->vk_image, NULL);
                device->vk_FreeMemory(device->vk_dev, resource->vk_memory, NULL);
                resource->vk_image = VK_NULL_HANDLE;
                resource->vk_memory = VK_NULL_HANDLE;
                gem_bo = 0u;
                alloc_size = 0u;
                use_linear = true;
                try_ubwc_scanout = false;
                a740_send_scanout_hint(device, 1u);
                hr = a740_create_or_import_vk_image(
                    device, &desc, VK_IMAGE_TILING_LINEAR, NULL, 0u,
                    &resource->vk_memory, &resource->vk_image, &gem_bo, &alloc_size);
                a740_send_scanout_hint(device, 0u);
            }
        }
        if (FAILED(hr)) {
            free(init_data);
            tritonSetError(&device->base, hr);
            return;
        }

        uint32_t pitch0 = ubwc_active ? ubwc_pix_pitch : 0u, off0 = 0, pitch1 = 0, off1 = 0;
        if (use_linear) {
            VkImageSubresource sub0 = {
                .aspectMask = a740_d11_is_planar_yuv((uint32_t)desc.Format)
                    ? VK_IMAGE_ASPECT_PLANE_0_BIT : VK_IMAGE_ASPECT_COLOR_BIT,
                .mipLevel   = 0,
                .arrayLayer = 0,
            };
            VkSubresourceLayout lay0 = {0};
            device->vk_GetImageSubresourceLayout(device->vk_dev, resource->vk_image, &sub0, &lay0);
            pitch0 = (uint32_t)lay0.rowPitch;
            off0   = (uint32_t)lay0.offset;
            if (a740_d11_is_planar_yuv((uint32_t)desc.Format)) {
                VkImageSubresource sub1 = {
                    .aspectMask = VK_IMAGE_ASPECT_PLANE_1_BIT,
                    .mipLevel   = 0,
                    .arrayLayer = 0,
                };
                VkSubresourceLayout lay1 = {0};
                device->vk_GetImageSubresourceLayout(device->vk_dev, resource->vk_image, &sub1, &lay1);
                pitch1 = (uint32_t)lay1.rowPitch;
                off1   = (uint32_t)lay1.offset;
            }
        }

        struct topazgpu_alloc ta;
        if (!a740_d11_pack_alloc(
                &ta, desc.Width, desc.Height, pitch0, (uint32_t)desc.Format,
                gem_bo, off0, alloc_size, off1, pitch1,
                desc.MipLevels, desc.ArraySize, desc.SampleDesc.Count,
                is_primary, is_primary ? pArgs->pPrimaryDesc->VidPnSourceId : 0u,
                !use_linear)) {
            A740_ERR("CreateResource: topazgpu_alloc packing failed (%ux%u fmt=%u pitch=%u sz=%llu)",
                     desc.Width, desc.Height, (unsigned)desc.Format, pitch0, (unsigned long long)alloc_size);
            device->vk_DestroyImage(device->vk_dev, resource->vk_image, NULL);
            device->vk_FreeMemory(device->vk_dev, resource->vk_memory, NULL);
            resource->vk_image = VK_NULL_HANDLE;
            resource->vk_memory = VK_NULL_HANDLE;
            free(init_data);
            tritonSetError(&device->base, E_OUTOFMEMORY);
            return;
        }

        if (is_primary && !a740_d11_is_planar_yuv((uint32_t)desc.Format)) {
            /* Keep reserved[1] strictly for DXGI_FORMAT (cross-process OpenResource ABI
             * shared with DWM and D3D12 UMD); store primary refresh rate in reserved[2..3]
             * which are unused for single-plane RGB primaries. */
            ta.reserved[2] = pArgs->pPrimaryDesc->ModeDesc.RefreshRate.Numerator;
            ta.reserved[3] = pArgs->pPrimaryDesc->ModeDesc.RefreshRate.Denominator;
        }
        if (is_primary) {
            a740_d11_pack_primary_rotation(
                &ta, (uint32_t)pArgs->pPrimaryDesc->ModeDesc.Rotation,
                (pArgs->pPrimaryDesc->Flags & 0x2u /* DXGI_DDI_PRIMARY_NONPREROTATED */) != 0u);
        }
        if (bind_present && !is_primary)
            ta.flags |= TOPAZGPU_ALLOC_F_PRESENT;
        if (ubwc_active)
            ta.flags |= TOPAZGPU_ALLOC_F_UBWC;
        a740_d11_pack_alloc_binds(&ta, desc.BindFlags);

        D3DDDI_ALLOCATIONINFO2 ai = {0};
        ai.pPrivateDriverData    = &ta;
        ai.PrivateDriverDataSize = sizeof(ta);
        ai.Flags.Primary         = is_primary ? 1u : 0u;
        if (is_primary)
            ai.VidPnSourceId     = pArgs->pPrimaryDesc->VidPnSourceId;

        D3DDDICB_ALLOCATE allocate = {0};
        allocate.hResource        = hRTResource.handle;
        allocate.NumAllocations   = 1;
        allocate.pAllocationInfo2 = &ai;

        hr = device->base.KTCallbacks.pfnAllocateCb(device->base.hRTDevice.handle, &allocate);
        if (FAILED(hr) || ai.hAllocation == 0) {
            A740_ERR("CreateResource: pfnAllocateCb failed hr=0x%08lx alloc=0x%x bo=%u",
                     (unsigned long)hr, (unsigned)ai.hAllocation, gem_bo);
            device->vk_DestroyImage(device->vk_dev, resource->vk_image, NULL);
            device->vk_FreeMemory(device->vk_dev, resource->vk_memory, NULL);
            resource->vk_image = VK_NULL_HANDLE;
            resource->vk_memory = VK_NULL_HANDLE;
            free(init_data);
            tritonSetError(&device->base, FAILED(hr) ? hr : E_OUTOFMEMORY);
            return;
        }

        resource->base.hKMAllocation = ai.hAllocation;
        resource->base.hKMResource   = allocate.hKMResource;
        resource->gem_bo             = gem_bo;
        resource->owns_km_alloc      = TRUE;
        resource->is_optimal_shared  = !use_linear ? TRUE : FALSE;

        hr = a740_make_resident(device, ai.hAllocation);
        if (FAILED(hr)) {
            a740_destroy_resource(hDevice, hResource);
            free(init_data);
            tritonSetError(&device->base, hr);
            return;
        }
        resource->is_resident = (device->base.hPagingQueue != 0) ? TRUE : FALSE;

        ID3D11Texture2D *tex = NULL;
        hr = DXVK_IDXGIVkInteropDevice1_CreateTexture2DFromVkImageEx(
            device->base.pDev1, &desc, resource->vk_image,
            use_linear ? TRUE : FALSE, FALSE, &tex);
        if (FAILED(hr) || !tex) {
            A740_ERR("CreateResource: DXVK CreateTexture2DFromVkImageEx failed hr=0x%08lx", (unsigned long)hr);
            a740_destroy_resource(hDevice, hResource);
            free(init_data);
            tritonSetError(&device->base, FAILED(hr) ? hr : E_FAIL);
            return;
        }

        InterlockedExchange(&device->has_shared_resources, 1);
        resource->base.pResource = (ID3D11Resource *)tex;
        if (is_primary || bind_present) {
            A740_INFO("CreateResource(present): %ux%u fmt=%u bind=0x%x misc=0x%x prim=%d lin=%d bo=%u alloc=0x%x pitch=%u",
                      desc.Width, desc.Height, (unsigned)desc.Format,
                      (unsigned)pArgs->BindFlags, (unsigned)pArgs->MiscFlags,
                      is_primary ? 1 : 0, use_linear ? 1 : 0,
                      gem_bo, (unsigned)ai.hAllocation, pitch0);
        }
        if (init_data) {
            a740_upload_initial_subresources(device, resource->base.pResource, init_data,
                                             (size_t)desc.MipLevels * (size_t)desc.ArraySize);
            free(init_data);
        }
        return;
    }

    /* Non-shared resources: delegate straight to DXVK ID3D11Device1 */
    switch (pArgs->ResourceDimension) {
        case D3D10DDIRESOURCE_TEXTURE2D: {
            D3D11_TEXTURE2D_DESC desc = {
                .Width          = resource->base.Width,
                .Height         = resource->base.Height,
                .MipLevels      = resource->base.MipLevels,
                .ArraySize      = resource->base.ArraySize,
                .Format         = resource->base.Format,
                .SampleDesc     = resource->base.SampleDesc,
                .Usage          = usage,
                .BindFlags      = bind,
                .CPUAccessFlags = cpu_access,
                .MiscFlags      = misc,
            };
            ID3D11Texture2D *tex = NULL;
            hr = ID3D11Device1_CreateTexture2D(device->base.pDev1, &desc, init_data, &tex);
            if (SUCCEEDED(hr))
                resource->base.pResource = (ID3D11Resource *)tex;
            break;
        }
        case D3D10DDIRESOURCE_BUFFER:
        case D3D11DDIRESOURCE_BUFFEREX: {
            D3D11_BUFFER_DESC desc = {
                .ByteWidth           = resource->base.Width,
                .Usage               = usage,
                .BindFlags           = bind,
                .CPUAccessFlags      = cpu_access,
                .MiscFlags           = misc,
                .StructureByteStride = resource->base.ByteStride,
            };
            ID3D11Buffer *buf = NULL;
            hr = ID3D11Device1_CreateBuffer(device->base.pDev1, &desc, init_data, &buf);
            if (SUCCEEDED(hr))
                resource->base.pResource = (ID3D11Resource *)buf;
            break;
        }
        case D3D10DDIRESOURCE_TEXTURE1D: {
            D3D11_TEXTURE1D_DESC desc = {
                .Width          = resource->base.Width,
                .MipLevels      = resource->base.MipLevels,
                .ArraySize      = resource->base.ArraySize,
                .Format         = resource->base.Format,
                .Usage          = usage,
                .BindFlags      = bind,
                .CPUAccessFlags = cpu_access,
                .MiscFlags      = misc,
            };
            ID3D11Texture1D *tex = NULL;
            hr = ID3D11Device1_CreateTexture1D(device->base.pDev1, &desc, init_data, &tex);
            if (SUCCEEDED(hr))
                resource->base.pResource = (ID3D11Resource *)tex;
            break;
        }
        case D3D10DDIRESOURCE_TEXTURE3D: {
            D3D11_TEXTURE3D_DESC desc = {
                .Width          = resource->base.Width,
                .Height         = resource->base.Height,
                .Depth          = resource->base.Depth,
                .MipLevels      = resource->base.MipLevels,
                .Format         = resource->base.Format,
                .Usage          = usage,
                .BindFlags      = bind,
                .CPUAccessFlags = cpu_access,
                .MiscFlags      = misc,
            };
            ID3D11Texture3D *tex = NULL;
            hr = ID3D11Device1_CreateTexture3D(device->base.pDev1, &desc, init_data, &tex);
            if (SUCCEEDED(hr))
                resource->base.pResource = (ID3D11Resource *)tex;
            break;
        }
        case D3D10DDIRESOURCE_TEXTURECUBE: {
            D3D11_TEXTURE2D_DESC desc = {
                .Width          = resource->base.Width,
                .Height         = resource->base.Height,
                .MipLevels      = resource->base.MipLevels,
                .ArraySize      = resource->base.ArraySize >= 6u ? resource->base.ArraySize : 6u,
                .Format         = resource->base.Format,
                .SampleDesc     = resource->base.SampleDesc,
                .Usage          = usage,
                .BindFlags      = bind,
                .CPUAccessFlags = cpu_access,
                .MiscFlags      = misc | D3D11_RESOURCE_MISC_TEXTURECUBE,
            };
            ID3D11Texture2D *tex = NULL;
            hr = ID3D11Device1_CreateTexture2D(device->base.pDev1, &desc, init_data, &tex);
            if (SUCCEEDED(hr))
                resource->base.pResource = (ID3D11Resource *)tex;
            break;
        }
        default:
            hr = E_INVALIDARG;
            break;
    }

    free(init_data);
    if (FAILED(hr) || !resource->base.pResource) {
        A740_ERR("CreateResource: DXVK create dim=%u fmt=%u %ux%u failed hr=0x%08lx",
                 (unsigned)pArgs->ResourceDimension, (unsigned)pArgs->Format,
                 resource->base.Width, resource->base.Height, (unsigned long)hr);
        tritonSetError(&device->base, FAILED(hr) ? hr : E_FAIL);
    }
}

VOID APIENTRY a740_open_resource(
    D3D10DDI_HDEVICE hDevice,
    const D3D10DDIARG_OPENRESOURCE *pArgs,
    D3D10DDI_HRESOURCE hResource,
    D3D10DDI_HRTRESOURCE hRTResource)
{
    A740D11Device *device     = (A740D11Device *)hDevice.pDrvPrivate;
    A740D11Resource *resource = (A740D11Resource *)hResource.pDrvPrivate;
    if (!device || !resource || !pArgs || pArgs->NumAllocations < 1u) {
        if (device) tritonSetError(&device->base, E_INVALIDARG);
        return;
    }

    memset(resource, 0, sizeof(*resource));

    const struct topazgpu_alloc *a = NULL;
    D3DKMT_HANDLE hAlloc = 0;
    if (pArgs->pOpenAllocationInfo2) {
        hAlloc = pArgs->pOpenAllocationInfo2[0].hAllocation;
        if (pArgs->pOpenAllocationInfo2[0].pPrivateDriverData &&
            pArgs->pOpenAllocationInfo2[0].PrivateDriverDataSize >= sizeof(*a)) {
            a = (const struct topazgpu_alloc *)pArgs->pOpenAllocationInfo2[0].pPrivateDriverData;
        }
    } else if (pArgs->pOpenAllocationInfo) {
        hAlloc = pArgs->pOpenAllocationInfo[0].hAllocation;
        if (pArgs->pOpenAllocationInfo[0].pPrivateDriverData &&
            pArgs->pOpenAllocationInfo[0].PrivateDriverDataSize >= sizeof(*a)) {
            a = (const struct topazgpu_alloc *)pArgs->pOpenAllocationInfo[0].pPrivateDriverData;
        }
    }

    if (!a || a->magic != TOPAZGPU_ALLOC_MAGIC || a->bo == 0u ||
        a->width == 0u || a->height == 0u) {
        A740_ERR("OpenResource: invalid topazgpu_alloc (ptr=%p magic=0x%x bo=%u %ux%u)",
                 (const void *)a, a ? a->magic : 0u, a ? a->bo : 0u,
                 a ? a->width : 0u, a ? a->height : 0u);
        tritonSetError(&device->base, E_INVALIDARG);
        return;
    }

    DXGI_FORMAT fmt = (DXGI_FORMAT)a740_d11_dxgi_from_alloc(a);
    bool is_opt = a740_d11_alloc_is_optimal(a);
    uint32_t mips = 1u, arr = 1u, samples = 1u;
    a740_d11_alloc_unpack_dims(a, &mips, &arr, &samples);

    resource->base.hRTResource   = hRTResource;
    resource->base.Dimension     = D3D10DDIRESOURCE_TEXTURE2D;
    resource->base.Format        = fmt;
    resource->base.Width         = a->width;
    resource->base.Height        = a->height;
    resource->base.Depth         = 1;
    resource->base.MipLevels     = mips;
    resource->base.ArraySize     = arr;
    resource->base.SampleDesc.Count   = samples;
    resource->base.SampleDesc.Quality = 0;
    resource->base.BindFlags     = D3D10_DDI_BIND_SHADER_RESOURCE;
    resource->base.MiscFlags     = D3D10_DDI_RESOURCE_MISC_SHARED;
    resource->base.IsShared      = TRUE;
    resource->base.IsPresentable = (a->flags & TOPAZGPU_ALLOC_F_PRIMARY) ? TRUE : FALSE;
    resource->base.hKMResource   = pArgs->hKMResource.handle;
    resource->base.hKMAllocation = hAlloc;
    resource->gem_bo             = a->bo;
    resource->owns_km_alloc      = FALSE;
    resource->is_optimal_shared  = is_opt ? TRUE : FALSE;

    UINT dxvk_bind = D3D11_BIND_SHADER_RESOURCE;
    if (a740_d11_open_render_target(a, (uint32_t)fmt)) {
        resource->base.BindFlags |= D3D10_DDI_BIND_RENDER_TARGET;
        dxvk_bind |= D3D11_BIND_RENDER_TARGET;
    }
    if (is_opt && a740_d11_alloc_has_storage(a))
        dxvk_bind |= D3D11_BIND_UNORDERED_ACCESS;

    D3D11_TEXTURE2D_DESC1 desc = {
        .Width          = resource->base.Width,
        .Height         = resource->base.Height,
        .MipLevels      = resource->base.MipLevels,
        .ArraySize      = resource->base.ArraySize,
        .Format         = resource->base.Format,
        .SampleDesc     = resource->base.SampleDesc,
        .Usage          = D3D11_USAGE_DEFAULT,
        .BindFlags      = dxvk_bind,
        .CPUAccessFlags = 0,
        .MiscFlags      = D3D11_RESOURCE_MISC_SHARED,
        .TextureLayout  = D3D11_TEXTURE_LAYOUT_UNDEFINED,
    };

    HRESULT hr = E_FAIL;
    if (!is_opt && a->pitch > 0u && a740_d11_is_planar_yuv((uint32_t)fmt)) {
        VkSubresourceLayout planes[2] = {0};
        uint32_t plane_cnt = 2u;
        planes[0].offset   = a->bo_offset;
        planes[0].rowPitch = a->pitch;
        planes[1].offset   = a->reserved[2] ? a->reserved[2] : (a->bo_offset + (uint64_t)a->pitch * a->height);
        planes[1].rowPitch = a->reserved[3] ? a->reserved[3] : a->pitch;
        VkImageDrmFormatModifierExplicitCreateInfoEXT mod_ci = {
            .sType                       = VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_EXPLICIT_CREATE_INFO_EXT,
            .drmFormatModifier           = DRM_FORMAT_MOD_LINEAR,
            .drmFormatModifierPlaneCount = plane_cnt,
            .pPlaneLayouts               = planes,
        };
        hr = a740_create_or_import_vk_image(
            device, &desc, VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT, &mod_ci,
            a->bo, &resource->vk_memory, &resource->vk_image, NULL, NULL);
        if (FAILED(hr)) {
            /* Fallback: plain VK_IMAGE_TILING_LINEAR if Turnip rejects explicit modifier for this format */
            hr = a740_create_or_import_vk_image(
                device, &desc, VK_IMAGE_TILING_LINEAR, NULL,
                a->bo, &resource->vk_memory, &resource->vk_image, NULL, NULL);
        }
    } else if (!is_opt) {
        hr = a740_create_or_import_vk_image(
            device, &desc, VK_IMAGE_TILING_LINEAR, NULL,
            a->bo, &resource->vk_memory, &resource->vk_image, NULL, NULL);
    } else {
        hr = a740_create_or_import_vk_image(
            device, &desc, VK_IMAGE_TILING_OPTIMAL, NULL,
            a->bo, &resource->vk_memory, &resource->vk_image, NULL, NULL);
    }

    if (FAILED(hr)) {
        A740_ERR("OpenResource: Vulkan import failed bo=%u %ux%u fmt=%u hr=0x%08lx",
                 a->bo, a->width, a->height, (unsigned)fmt, (unsigned long)hr);
        tritonSetError(&device->base, hr);
        return;
    }

    ID3D11Texture2D *tex = NULL;
    hr = DXVK_IDXGIVkInteropDevice1_CreateTexture2DFromVkImageEx(
        device->base.pDev1, &desc, resource->vk_image,
        !is_opt ? TRUE : FALSE, TRUE, &tex);
    if (FAILED(hr) || !tex) {
        A740_ERR("OpenResource: DXVK CreateTexture2DFromVkImageEx failed hr=0x%08lx", (unsigned long)hr);
        device->vk_DestroyImage(device->vk_dev, resource->vk_image, NULL);
        device->vk_FreeMemory(device->vk_dev, resource->vk_memory, NULL);
        resource->vk_image = VK_NULL_HANDLE;
        resource->vk_memory = VK_NULL_HANDLE;
        tritonSetError(&device->base, FAILED(hr) ? hr : E_FAIL);
        return;
    }

    if (hAlloc != 0) {
        hr = a740_make_resident(device, hAlloc);
        if (FAILED(hr)) {
            A740_ERR("OpenResource: MakeResident failed alloc=0x%x bo=%u hr=0x%08lx",
                     (unsigned)hAlloc, a->bo, (unsigned long)hr);
            ID3D11Texture2D_Release(tex);
            device->vk_DestroyImage(device->vk_dev, resource->vk_image, NULL);
            device->vk_FreeMemory(device->vk_dev, resource->vk_memory, NULL);
            resource->vk_image = VK_NULL_HANDLE;
            resource->vk_memory = VK_NULL_HANDLE;
            tritonSetError(&device->base, hr);
            return;
        }
        if (device->base.hPagingQueue != 0)
            resource->is_resident = TRUE;
    }

    InterlockedExchange(&device->has_shared_resources, 1);
    resource->base.pResource = (ID3D11Resource *)tex;
}

void a740_reap_retired_vk(A740D11Device *device, BOOL force_drain) {
    if (!device || !device->retire_lock_init)
        return;

    UINT64 completed = ~0ULL;
    if (!force_drain) {
        if (!device->base.pPresentFence)
            return;
        completed = ID3D11Fence_GetCompletedValue(device->base.pPresentFence);
    }

    A740D11RetiredVk *ready_head = NULL;
    A740D11RetiredVk *ready_tail = NULL;

    EnterCriticalSection(&device->retire_lock);
    A740D11RetiredVk *prev = NULL;
    A740D11RetiredVk *cur  = device->retired_head;
    while (cur) {
        A740D11RetiredVk *next = cur->next;
        if (force_drain || (cur->fence_value != 0ULL && cur->fence_value <= completed)) {
            if (prev)
                prev->next = next;
            else
                device->retired_head = next;
            if (cur == device->retired_tail)
                device->retired_tail = prev;
            if (device->retired_count > 0u)
                device->retired_count--;

            cur->next = NULL;
            if (ready_tail)
                ready_tail->next = cur;
            else
                ready_head = cur;
            ready_tail = cur;
        } else {
            prev = cur;
        }
        cur = next;
    }
    LeaveCriticalSection(&device->retire_lock);

    while (ready_head) {
        A740D11RetiredVk *next = ready_head->next;
        if (ready_head->vk_image != VK_NULL_HANDLE && device->vk_DestroyImage)
            device->vk_DestroyImage(device->vk_dev, ready_head->vk_image, NULL);
        if (ready_head->vk_memory != VK_NULL_HANDLE && device->vk_FreeMemory)
            device->vk_FreeMemory(device->vk_dev, ready_head->vk_memory, NULL);
        free(ready_head);
        ready_head = next;
    }
}

VOID APIENTRY a740_destroy_resource(D3D10DDI_HDEVICE hDevice, D3D10DDI_HRESOURCE hResource) {
    A740D11Device *device     = (A740D11Device *)hDevice.pDrvPrivate;
    A740D11Resource *resource = (A740D11Resource *)hResource.pDrvPrivate;
    if (!device || !resource)
        return;

    if (device->av1_decoder_count > 0u)
        a740_video_flush_av1_for_resource(device, resource, 0u, 0xFFFFFFFFu);

    /* Evict any cached DXGI blit views referencing this physical DXVK resource and
     * retire stale primary allocation tracking BEFORE releasing pResource. */
    a740_dxgi_evict_resource_cache(device, resource->base.pResource, resource->base.hKMAllocation);

    bool has_external_vk = (resource->vk_image != VK_NULL_HANDLE || resource->vk_memory != VK_NULL_HANDLE);

    if (resource->base.pResource) {
        ID3D11Resource_Release(resource->base.pResource);
        resource->base.pResource = NULL;
    }
    if (has_external_vk) {
        /* External VkImage/VkDeviceMemory are NOT owned by DXVK; retire them
         * asynchronously behind a timeline fence signal on device->base.pPresentFence
         * so window dragging, resizing, Task View, and Electron UI suffer ZERO
         * synchronous GPU-idle CPU stalls. */
        bool deferred = false;
        if (device->retire_lock_init && device->base.presentLockInit &&
            device->base.presentFenceReady && !device->base.presentFenceDisabled &&
            device->base.pPresentFence && device->base.pCtx4 && device->base.pDev1 &&
            SUCCEEDED(ID3D11Device1_GetDeviceRemovedReason(device->base.pDev1))) {
            a740_reap_retired_vk(device, FALSE);

            A740D11RetiredVk *item = (A740D11RetiredVk *)malloc(sizeof(*item));
            if (item) {
                EnterCriticalSection(&device->base.presentLock);
                UINT64 sig_val = ++device->base.presentFenceValue;
                HRESULT hr_sig = ID3D11DeviceContext4_Signal(
                    device->base.pCtx4, device->base.pPresentFence, sig_val);
                LeaveCriticalSection(&device->base.presentLock);

                if (SUCCEEDED(hr_sig)) {
                    item->next        = NULL;
                    item->vk_image    = resource->vk_image;
                    item->vk_memory   = resource->vk_memory;
                    item->fence_value = sig_val;
                    resource->vk_image  = VK_NULL_HANDLE;
                    resource->vk_memory = VK_NULL_HANDLE;

                    EnterCriticalSection(&device->retire_lock);
                    if (device->retired_tail)
                        device->retired_tail->next = item;
                    else
                        device->retired_head = item;
                    device->retired_tail = item;
                    UINT pending = ++device->retired_count;
                    LeaveCriticalSection(&device->retire_lock);

                    /* Bounded VRAM backpressure if an app destroys >=16 shared textures
                     * without presenting or flushing: kick the submission queue and reap. */
                    if (pending >= 16u) {
                        (void)DXVK_IDXGIVkInteropDevice1_FlushRenderingCommands(device->base.pDev1);
                        a740_reap_retired_vk(device, FALSE);
                    }
                    deferred = true;
                } else {
                    free(item);
                }
            }
        }
        if (!deferred && device->base.pDev1 &&
            SUCCEEDED(ID3D11Device1_GetDeviceRemovedReason(device->base.pDev1))) {
            (void)DXVK_IDXGIVkInteropDevice1_FlushRenderingCommands(device->base.pDev1);
            (void)a740_sync_gpu_done(device);
        } else if (!deferred && device->retire_lock_init &&
                   device->base.pDev1 &&
                   FAILED(ID3D11Device1_GetDeviceRemovedReason(device->base.pDev1))) {
            /* Device is already lost: defer external VkImage/VkDeviceMemory release
             * to DestroyDevice (after ClearState/Flush) so an unwinding DXVK CS thread
             * never touches freed Vulkan objects. */
            A740D11RetiredVk *item = (A740D11RetiredVk *)malloc(sizeof(*item));
            if (item) {
                item->next        = NULL;
                item->vk_image    = resource->vk_image;
                item->vk_memory   = resource->vk_memory;
                item->fence_value = 0ULL;
                resource->vk_image  = VK_NULL_HANDLE;
                resource->vk_memory = VK_NULL_HANDLE;
                EnterCriticalSection(&device->retire_lock);
                if (device->retired_tail)
                    device->retired_tail->next = item;
                else
                    device->retired_head = item;
                device->retired_tail = item;
                device->retired_count++;
                LeaveCriticalSection(&device->retire_lock);
            }
        }
    }
    if (resource->vk_image != VK_NULL_HANDLE && device->vk_DestroyImage) {
        device->vk_DestroyImage(device->vk_dev, resource->vk_image, NULL);
        resource->vk_image = VK_NULL_HANDLE;
    }
    if (resource->vk_memory != VK_NULL_HANDLE && device->vk_FreeMemory) {
        device->vk_FreeMemory(device->vk_dev, resource->vk_memory, NULL);
        resource->vk_memory = VK_NULL_HANDLE;
    }
    if (resource->is_resident && resource->base.hKMAllocation != 0) {
        a740_evict(device, resource->base.hKMAllocation);
        resource->is_resident = FALSE;
    }
    /* Per WDDM D3D10/D3D11 UMD spec, DestroyResource MUST call pfnDeallocateCb for BOTH
     * CreateResource and OpenResource so dxgkrnl closes this device's KMT handle and calls
     * KMD CloseAllocation/DestroyAllocation (otherwise DWM leaks every resized swapchain BO!). */
    if ((resource->base.hKMAllocation != 0 || resource->base.hKMResource != 0) &&
        device->base.KTCallbacks.pfnDeallocateCb) {
        HRESULT hr_dealloc = E_FAIL;
        if (resource->base.hRTResource.handle != NULL) {
            D3DDDICB_DEALLOCATE dealloc = {
                .hResource      = resource->base.hRTResource.handle,
                .NumAllocations = 0,
                .HandleList     = NULL,
            };
            hr_dealloc = device->base.KTCallbacks.pfnDeallocateCb(device->base.hRTDevice.handle, &dealloc);
        }
        if (FAILED(hr_dealloc) && resource->base.hKMAllocation != 0) {
            D3DDDICB_DEALLOCATE dealloc = {
                .hResource      = NULL,
                .NumAllocations = 1,
                .HandleList     = &resource->base.hKMAllocation,
            };
            (void)device->base.KTCallbacks.pfnDeallocateCb(device->base.hRTDevice.handle, &dealloc);
        }
    }
    memset(resource, 0, sizeof(*resource));
}
