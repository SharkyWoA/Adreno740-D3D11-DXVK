/*
 * Adreno 740 Pure-DXVK WDDM D3D11 UMD — Portable ABI & Logic Helpers
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Pure C99/C11 helpers with ZERO Windows/Vulkan/DXVK header dependencies so
 * both the Windows ARM64X/x86 UMD and macOS/Linux ASan+UBSan host unit tests
 * execute the exact same allocation packing, tiling selection, format support,
 * MiscFlags normalization, shader-cache path selection, and Iris v3 video
 * profile validation logic.
 */
#ifndef A740_D11_ABI_H
#define A740_D11_ABI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#if defined(__has_include) && __has_include("adreno740_escape.h")
#  include "adreno740_escape.h"
#  include "msm_drm_k.h"
#  include "disp_ubwc.h"
#else
#  include "../../kmd/src/adreno740_escape.h"
#  include "../../kmd/src/msm_drm_k.h"
#  include "../../kmd/src/disp_ubwc.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * Allocation Private Data ABI (struct topazgpu_alloc)
 *
 * Compatible with:
 *   - Adreno740.sys KMD (TgCreateAllocation / DispPresent / DPU9 scanout)
 *   - adreno740_d3d12umd.dll (reads reserved[1] as DXGI_FORMAT!)
 *   - vulkan_freedreno.dll WSI & adreno740_ogl.dll WGL (reads linear pitch/bo)
 *   - Windows GDI redirection (TOPAZGPU_ALLOC_GDI, reserved[1]==0, D3DDDIFORMAT)
 * ========================================================================= */
#define A740_D11_ALLOC_TAG_MASK    0xFFFFFFF0u
#define A740_D11_ALLOC_TAG_LINEAR  0xA740D110u
#define A740_D11_ALLOC_TAG_OPTIMAL 0xA740D111u
/* Bit 24 of topazgpu_alloc::reserved[4]: producer requested UAV / VK_IMAGE_USAGE_STORAGE_BIT
 * on an optimal shared texture (consumer must match so Turnip UBWC eligibility agrees). */
#define A740_D11_ALLOC_OPT_STORAGE_BIT (1u << 24)
/* Linear and optimal planar textures can have renderable Y and UV views.
 * Keep this separate from the plane offsets/pitches in reserved[2..3]. */
#define A740_D11_ALLOC_PLANAR_RT_BIT   (1u << 25)

/* Primary display-mode rotation (D3DDDI_ROTATION 1..4) in topazgpu_alloc::flags[10:8]
 * and DXGI_DDI_PRIMARY_NONPREROTATED in bit 11 (ABI-compatible with 64-byte struct). */
#ifndef TOPAZGPU_ALLOC_ROT_SHIFT
#define TOPAZGPU_ALLOC_ROT_SHIFT     8u
#define TOPAZGPU_ALLOC_ROT_MASK      (7u << TOPAZGPU_ALLOC_ROT_SHIFT)
#define TOPAZGPU_ALLOC_NONPREROT     (1u << 11)
#endif

/* Portable DXGI_FORMAT numeric constants matching dxgiformat.h */
#define A740_DXGI_FORMAT_UNKNOWN                  0u
#define A740_DXGI_FORMAT_R32G32B32A32_TYPELESS    1u
#define A740_DXGI_FORMAT_R32G32B32A32_FLOAT       2u
#define A740_DXGI_FORMAT_R32G32B32A32_UINT        3u
#define A740_DXGI_FORMAT_R32G32B32A32_SINT        4u
#define A740_DXGI_FORMAT_R32G32B32_TYPELESS       5u
#define A740_DXGI_FORMAT_R32G32B32_FLOAT          6u
#define A740_DXGI_FORMAT_R32G32B32_UINT           7u
#define A740_DXGI_FORMAT_R32G32B32_SINT           8u
#define A740_DXGI_FORMAT_R16G16B16A16_TYPELESS    9u
#define A740_DXGI_FORMAT_R16G16B16A16_FLOAT       10u
#define A740_DXGI_FORMAT_R16G16B16A16_UNORM       11u
#define A740_DXGI_FORMAT_R16G16B16A16_UINT        12u
#define A740_DXGI_FORMAT_R16G16B16A16_SNORM       13u
#define A740_DXGI_FORMAT_R16G16B16A16_SINT        14u
#define A740_DXGI_FORMAT_R32G32_TYPELESS          15u
#define A740_DXGI_FORMAT_R32G32_FLOAT             16u
#define A740_DXGI_FORMAT_R32G32_UINT              17u
#define A740_DXGI_FORMAT_R32G32_SINT              18u
#define A740_DXGI_FORMAT_R10G10B10A2_TYPELESS     23u
#define A740_DXGI_FORMAT_R10G10B10A2_UNORM        24u
#define A740_DXGI_FORMAT_R10G10B10A2_UINT         25u
#define A740_DXGI_FORMAT_R11G11B10_FLOAT          26u
#define A740_DXGI_FORMAT_R8G8B8A8_TYPELESS        27u
#define A740_DXGI_FORMAT_R8G8B8A8_UNORM           28u
#define A740_DXGI_FORMAT_R8G8B8A8_UNORM_SRGB      29u
#define A740_DXGI_FORMAT_R8G8B8A8_UINT            30u
#define A740_DXGI_FORMAT_R8G8B8A8_SNORM           31u
#define A740_DXGI_FORMAT_R8G8B8A8_SINT            32u
#define A740_DXGI_FORMAT_R16G16_TYPELESS          33u
#define A740_DXGI_FORMAT_R16G16_FLOAT             34u
#define A740_DXGI_FORMAT_R16G16_UNORM             35u
#define A740_DXGI_FORMAT_R16G16_UINT              36u
#define A740_DXGI_FORMAT_R16G16_SNORM             37u
#define A740_DXGI_FORMAT_R16G16_SINT              38u
#define A740_DXGI_FORMAT_R32_TYPELESS             39u
#define A740_DXGI_FORMAT_D32_FLOAT                40u
#define A740_DXGI_FORMAT_R32_FLOAT                41u
#define A740_DXGI_FORMAT_R32_UINT                 42u
#define A740_DXGI_FORMAT_R32_SINT                 43u
#define A740_DXGI_FORMAT_R8G8_TYPELESS            48u
#define A740_DXGI_FORMAT_R8G8_UNORM               49u
#define A740_DXGI_FORMAT_R8G8_UINT                50u
#define A740_DXGI_FORMAT_R8G8_SNORM               51u
#define A740_DXGI_FORMAT_R8G8_SINT                52u
#define A740_DXGI_FORMAT_R16_TYPELESS             53u
#define A740_DXGI_FORMAT_R16_FLOAT                54u
#define A740_DXGI_FORMAT_D16_UNORM                55u
#define A740_DXGI_FORMAT_R16_UNORM                56u
#define A740_DXGI_FORMAT_R16_UINT                 57u
#define A740_DXGI_FORMAT_R16_SNORM                58u
#define A740_DXGI_FORMAT_R16_SINT                 59u
#define A740_DXGI_FORMAT_R8_TYPELESS              60u
#define A740_DXGI_FORMAT_R8_UNORM                 61u
#define A740_DXGI_FORMAT_R8_UINT                  62u
#define A740_DXGI_FORMAT_R8_SNORM                 63u
#define A740_DXGI_FORMAT_R8_SINT                  64u
#define A740_DXGI_FORMAT_A8_UNORM                 65u
#define A740_DXGI_FORMAT_BC1_TYPELESS             70u
#define A740_DXGI_FORMAT_BC1_UNORM                71u
#define A740_DXGI_FORMAT_BC1_UNORM_SRGB           72u
#define A740_DXGI_FORMAT_BC2_TYPELESS             73u
#define A740_DXGI_FORMAT_BC2_UNORM                74u
#define A740_DXGI_FORMAT_BC2_UNORM_SRGB           75u
#define A740_DXGI_FORMAT_BC3_TYPELESS             76u
#define A740_DXGI_FORMAT_BC3_UNORM                77u
#define A740_DXGI_FORMAT_BC3_UNORM_SRGB           78u
#define A740_DXGI_FORMAT_BC4_TYPELESS             79u
#define A740_DXGI_FORMAT_BC4_UNORM                80u
#define A740_DXGI_FORMAT_BC4_SNORM                81u
#define A740_DXGI_FORMAT_BC5_TYPELESS             82u
#define A740_DXGI_FORMAT_BC5_UNORM                83u
#define A740_DXGI_FORMAT_BC5_SNORM                84u
#define A740_DXGI_FORMAT_B5G6R5_UNORM             85u
#define A740_DXGI_FORMAT_B5G5R5A1_UNORM           86u
#define A740_DXGI_FORMAT_B8G8R8A8_UNORM           87u
#define A740_DXGI_FORMAT_B8G8R8X8_UNORM           88u
#define A740_DXGI_FORMAT_B8G8R8A8_TYPELESS        90u
#define A740_DXGI_FORMAT_B8G8R8A8_UNORM_SRGB      91u
#define A740_DXGI_FORMAT_B8G8R8X8_TYPELESS        92u
#define A740_DXGI_FORMAT_B8G8R8X8_UNORM_SRGB      93u
#define A740_DXGI_FORMAT_BC6H_TYPELESS            94u
#define A740_DXGI_FORMAT_BC6H_UF16                95u
#define A740_DXGI_FORMAT_BC6H_SF16                96u
#define A740_DXGI_FORMAT_BC7_TYPELESS             97u
#define A740_DXGI_FORMAT_BC7_UNORM                98u
#define A740_DXGI_FORMAT_BC7_UNORM_SRGB           99u
#define A740_DXGI_FORMAT_AYUV                     100u
#define A740_DXGI_FORMAT_NV12                     103u
#define A740_DXGI_FORMAT_P010                     104u
#define A740_DXGI_FORMAT_P016                     105u
#define A740_DXGI_FORMAT_420_OPAQUE               106u
#define A740_DXGI_FORMAT_YUY2                     107u
#define A740_DXGI_FORMAT_B4G4R4A4_UNORM           115u

/* Portable D3D11 bind and resource misc flags (matching d3d11.h) */
#define A740_D3D11_BIND_RENDER_TARGET       0x20u
#define A740_D3D11_BIND_UNORDERED_ACCESS    0x80u
#define A740_D3D11_MISC_SHARED              0x2u
#define A740_D3D11_MISC_SHARED_KEYEDMUTEX   0x100u
#define A740_D3D11_MISC_SHARED_NTHANDLE     0x800u
#define A740_D3D11_MISC_SHARED_DISPLAYABLE  0x100000u

/* Portable D3D10_DDI_FORMAT_SUPPORT_* / D3D11_1DDI_FORMAT_SUPPORT_* bits
 * (exact values from WDK d3d10umddi.h) */
#define A740_DDI_FMT_SHADER_SAMPLE          0x00000001u
#define A740_DDI_FMT_RENDERTARGET           0x00000002u
#define A740_DDI_FMT_BLENDABLE              0x00000004u
#define A740_DDI_FMT_DECODER_OUTPUT         0x00000020u
#define A740_DDI_FMT_VIDEO_PROCESSOR_OUTPUT 0x00000040u
#define A740_DDI_FMT_VIDEO_PROCESSOR_INPUT  0x00000080u
#define A740_DDI_FMT_VIDEO_ENCODER          0x00001000u
#define A740_DDI_FMT_DISPLAY                0x00200000u

/* Portable D3DDDIFORMAT codes understood by Adreno740.sys KMD */
#define A740_D3DDDIFMT_A8R8G8B8       21u
#define A740_D3DDDIFMT_X8R8G8B8       22u
#define A740_D3DDDIFMT_A2B10G10R10    31u
#define A740_D3DDDIFMT_A8B8G8R8       32u
#define A740_D3DDDIFMT_A16B16G16R16F  113u
#define A740_D3DDDIFMT_NV12           0x3231564Eu /* MAKEFOURCC('N','V','1','2') */
#define A740_D3DDDIFMT_P010           0x30313050u /* MAKEFOURCC('P','0','1','0') */

/* Portable 16-byte GUID for host-testable D3D11VA profile matching */
typedef struct A740Guid16 {
    uint32_t Data1;
    uint16_t Data2;
    uint16_t Data3;
    uint8_t  Data4[8];
} A740Guid16;

/* Codec IDs matching win_iris_ioctl.h (IRIS_CODEC_H264=0 .. IRIS_CODEC_AV1=3) */
#define A740_IRIS_CODEC_H264 0u
#define A740_IRIS_CODEC_HEVC 1u
#define A740_IRIS_CODEC_VP9  2u
#define A740_IRIS_CODEC_AV1  3u

static inline bool a740_d11_is_block_compressed(uint32_t dxgi_fmt) {
    return (dxgi_fmt >= A740_DXGI_FORMAT_BC1_TYPELESS && dxgi_fmt <= A740_DXGI_FORMAT_BC5_SNORM) ||
           (dxgi_fmt >= A740_DXGI_FORMAT_BC6H_TYPELESS && dxgi_fmt <= A740_DXGI_FORMAT_BC7_UNORM_SRGB);
}

static inline bool a740_d11_has_plane_views(uint32_t dxgi_fmt) {
    return dxgi_fmt == A740_DXGI_FORMAT_NV12 ||
           dxgi_fmt == A740_DXGI_FORMAT_P010 ||
           dxgi_fmt == A740_DXGI_FORMAT_P016;
}

static inline bool a740_d11_is_planar_yuv(uint32_t dxgi_fmt) {
    return a740_d11_has_plane_views(dxgi_fmt) || dxgi_fmt == A740_DXGI_FORMAT_420_OPAQUE;
}

static inline bool a740_d11_planar_render_target(uint32_t dxgi_fmt, uint32_t bind_flags) {
    return a740_d11_has_plane_views(dxgi_fmt) && (bind_flags & A740_D3D11_BIND_RENDER_TARGET);
}

static inline uint32_t a740_d11_dxgi_bpp_or_y_bpp(uint32_t dxgi_fmt) {
    switch (dxgi_fmt) {
        case A740_DXGI_FORMAT_R32G32B32A32_TYPELESS:
        case A740_DXGI_FORMAT_R32G32B32A32_FLOAT:
        case A740_DXGI_FORMAT_R32G32B32A32_UINT:
        case A740_DXGI_FORMAT_R32G32B32A32_SINT:
            return 16u;
        case A740_DXGI_FORMAT_R32G32B32_TYPELESS:
        case A740_DXGI_FORMAT_R32G32B32_FLOAT:
        case A740_DXGI_FORMAT_R32G32B32_UINT:
        case A740_DXGI_FORMAT_R32G32B32_SINT:
            return 12u;
        case A740_DXGI_FORMAT_R16G16B16A16_TYPELESS:
        case A740_DXGI_FORMAT_R16G16B16A16_FLOAT:
        case A740_DXGI_FORMAT_R16G16B16A16_UNORM:
        case A740_DXGI_FORMAT_R16G16B16A16_UINT:
        case A740_DXGI_FORMAT_R16G16B16A16_SNORM:
        case A740_DXGI_FORMAT_R16G16B16A16_SINT:
        case A740_DXGI_FORMAT_R32G32_TYPELESS:
        case A740_DXGI_FORMAT_R32G32_FLOAT:
        case A740_DXGI_FORMAT_R32G32_UINT:
        case A740_DXGI_FORMAT_R32G32_SINT:
            return 8u;
        case A740_DXGI_FORMAT_R10G10B10A2_TYPELESS:
        case A740_DXGI_FORMAT_R10G10B10A2_UNORM:
        case A740_DXGI_FORMAT_R10G10B10A2_UINT:
        case A740_DXGI_FORMAT_R11G11B10_FLOAT:
        case A740_DXGI_FORMAT_R8G8B8A8_TYPELESS:
        case A740_DXGI_FORMAT_R8G8B8A8_UNORM:
        case A740_DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        case A740_DXGI_FORMAT_R8G8B8A8_UINT:
        case A740_DXGI_FORMAT_R8G8B8A8_SNORM:
        case A740_DXGI_FORMAT_R8G8B8A8_SINT:
        case A740_DXGI_FORMAT_R16G16_TYPELESS:
        case A740_DXGI_FORMAT_R16G16_FLOAT:
        case A740_DXGI_FORMAT_R16G16_UNORM:
        case A740_DXGI_FORMAT_R16G16_UINT:
        case A740_DXGI_FORMAT_R16G16_SNORM:
        case A740_DXGI_FORMAT_R16G16_SINT:
        case A740_DXGI_FORMAT_R32_TYPELESS:
        case A740_DXGI_FORMAT_D32_FLOAT:
        case A740_DXGI_FORMAT_R32_FLOAT:
        case A740_DXGI_FORMAT_R32_UINT:
        case A740_DXGI_FORMAT_R32_SINT:
        case A740_DXGI_FORMAT_B8G8R8A8_UNORM:
        case A740_DXGI_FORMAT_B8G8R8X8_UNORM:
        case A740_DXGI_FORMAT_B8G8R8A8_TYPELESS:
        case A740_DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        case A740_DXGI_FORMAT_B8G8R8X8_TYPELESS:
        case A740_DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
        case A740_DXGI_FORMAT_AYUV:
        case A740_DXGI_FORMAT_YUY2:
            return 4u;
        case A740_DXGI_FORMAT_R8G8_TYPELESS:
        case A740_DXGI_FORMAT_R8G8_UNORM:
        case A740_DXGI_FORMAT_R8G8_UINT:
        case A740_DXGI_FORMAT_R8G8_SNORM:
        case A740_DXGI_FORMAT_R8G8_SINT:
        case A740_DXGI_FORMAT_R16_TYPELESS:
        case A740_DXGI_FORMAT_R16_FLOAT:
        case A740_DXGI_FORMAT_D16_UNORM:
        case A740_DXGI_FORMAT_R16_UNORM:
        case A740_DXGI_FORMAT_R16_UINT:
        case A740_DXGI_FORMAT_R16_SNORM:
        case A740_DXGI_FORMAT_R16_SINT:
        case A740_DXGI_FORMAT_B5G6R5_UNORM:
        case A740_DXGI_FORMAT_B5G5R5A1_UNORM:
        case A740_DXGI_FORMAT_B4G4R4A4_UNORM:
        case A740_DXGI_FORMAT_P010:
        case A740_DXGI_FORMAT_P016:
            return 2u;
        case A740_DXGI_FORMAT_R8_TYPELESS:
        case A740_DXGI_FORMAT_R8_UNORM:
        case A740_DXGI_FORMAT_R8_UINT:
        case A740_DXGI_FORMAT_R8_SNORM:
        case A740_DXGI_FORMAT_R8_SINT:
        case A740_DXGI_FORMAT_A8_UNORM:
        case A740_DXGI_FORMAT_NV12:
        case A740_DXGI_FORMAT_420_OPAQUE:
            return 1u;
        default:
            return 4u;
    }
}

/*
 * Shared 2D texture tiling selection (UBWC 4.0 + Macrotiling vs Linear):
 *  - Primary / presentable surfaces MUST use VK_IMAGE_TILING_LINEAR for DPU9 scanout & KMD CPU Blt.
 *  - Planar YUV (NV12/P010/P016) shared surfaces use VK_IMAGE_TILING_LINEAR for QcomIris zero-copy.
 *  - Multi-mip, array, MSAA, and BC1..BC7 shared textures MUST use VK_IMAGE_TILING_OPTIMAL.
 *  - Modern NTHANDLE / KEYEDMUTEX non-primary non-present non-YUV shared 2D textures
 *    (DWM Mica/Acrylic blur intermediates, DirectComposition, Edge/Chromium ANGLE, Electron,
 *    D3D11<->D3D12 interop) use VK_IMAGE_TILING_OPTIMAL (UBWC 4.0 + Macrotiling) and tag
 *    A740_D11_ALLOC_TAG_OPTIMAL so both D3D11 and D3D12 OpenResource import identically.
 *  - Plain legacy MISC_SHARED (without NTHANDLE or KEYEDMUTEX, e.g. Turnip wsi_common_win32.cpp
 *    swapchain interop / WGL) stays VK_IMAGE_TILING_LINEAR.
 */
static inline bool a740_d11_should_use_linear_shared_ex(
    uint32_t mip_levels, uint32_t array_size, uint32_t sample_count,
    uint32_t dxgi_fmt, bool is_primary_or_present, uint32_t d3d11_misc_flags)
{
    if (is_primary_or_present || (d3d11_misc_flags & A740_D3D11_MISC_SHARED_DISPLAYABLE) != 0u)
        return true;
    if (mip_levels > 1u || array_size > 1u || sample_count > 1u)
        return false;
    if (a740_d11_is_block_compressed(dxgi_fmt))
        return false;
    if (a740_d11_is_planar_yuv(dxgi_fmt))
        return true;
    if ((d3d11_misc_flags & (A740_D3D11_MISC_SHARED_NTHANDLE | A740_D3D11_MISC_SHARED_KEYEDMUTEX)) != 0u)
        return false;
    return true;
}

#define A740_DXGI_DDI_PRIMARY_NONPREROTATED 0x2u

static inline bool a740_d11_ubwc_info_eligible_for_target(
    uint32_t ready, uint32_t scanout_eligible, uint32_t ubwc_locked_out,
    uint32_t target_mask_field, uint32_t vidpn)
{
    if (ready == 0u || ubwc_locked_out != 0u || scanout_eligible == 0u)
        return false;
    if ((target_mask_field & 0x100u) != 0u) {
        if (vidpn > 1u)
            return false;
        return (target_mask_field & (1u << vidpn)) != 0u;
    }
    return true;
}

static inline bool a740_d11_is_ubwc_scanout_eligible_ex(
    uint32_t width, uint32_t height,
    uint32_t mip_levels, uint32_t array_size, uint32_t sample_count,
    uint32_t dxgi_fmt, uint32_t d3d11_bind_flags, uint32_t cpu_access_flags,
    uint32_t vidpn, uint32_t rotation, uint32_t primary_flags)
{
    if (width < 16u || height == 0u || mip_levels != 1u || array_size != 1u || sample_count != 1u)
        return false;
    /* Disallow UAV / CPU-accessible / unsupported VidPn */
    if ((d3d11_bind_flags & A740_D3D11_BIND_UNORDERED_ACCESS) != 0u)
        return false;
    if (cpu_access_flags != 0u || vidpn > 1u)
        return false;
    if (rotation > 1u) {
        /* Allow UBWC on genuine pre-rotated internal-panel compositor primaries
         * (D3DKMDT_VPPR_ROTATE90/180/270 stored in physical landscape orientation).
         * Reject NONPREROTATED, external DP targets, and raw portrait buffers. */
        if (rotation > 4u || vidpn != 0u)
            return false;
        if ((primary_flags & A740_DXGI_DDI_PRIMARY_NONPREROTATED) != 0u)
            return false;
        if (width <= height)
            return false;
    }
    switch (dxgi_fmt) {
        case A740_DXGI_FORMAT_B8G8R8A8_UNORM:
        case A740_DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        case A740_DXGI_FORMAT_B8G8R8X8_UNORM:
        case A740_DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
        case A740_DXGI_FORMAT_R8G8B8A8_UNORM:
        case A740_DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        case A740_DXGI_FORMAT_R10G10B10A2_UNORM:
            return true;
        default:
            return false;
    }
}

static inline bool a740_d11_is_ubwc_scanout_eligible(
    uint32_t width, uint32_t height,
    uint32_t mip_levels, uint32_t array_size, uint32_t sample_count,
    uint32_t dxgi_fmt, uint32_t d3d11_bind_flags, uint32_t cpu_access_flags,
    uint32_t vidpn, uint32_t rotation)
{
    /* Conservative default when primary flags are unavailable: reject rotated primaries. */
    return a740_d11_is_ubwc_scanout_eligible_ex(
        width, height, mip_levels, array_size, sample_count,
        dxgi_fmt, d3d11_bind_flags, cpu_access_flags,
        vidpn, rotation, A740_DXGI_DDI_PRIMARY_NONPREROTATED);
}

static inline bool a740_d11_should_try_ubwc_scanout_ex(
    bool is_primary,
    uint32_t width, uint32_t height,
    uint32_t mip_levels, uint32_t array_size, uint32_t sample_count,
    uint32_t dxgi_fmt, uint32_t d3d11_bind_flags, uint32_t cpu_access_flags,
    uint32_t vidpn, uint32_t rotation, uint32_t primary_flags)
{
    return is_primary &&
           a740_d11_is_ubwc_scanout_eligible_ex(
               width, height, mip_levels, array_size, sample_count,
               dxgi_fmt, d3d11_bind_flags, cpu_access_flags,
               vidpn, rotation, primary_flags);
}

static inline bool a740_d11_should_try_ubwc_scanout(
    bool is_primary,
    uint32_t width, uint32_t height,
    uint32_t mip_levels, uint32_t array_size, uint32_t sample_count,
    uint32_t dxgi_fmt, uint32_t d3d11_bind_flags, uint32_t cpu_access_flags,
    uint32_t vidpn, uint32_t rotation)
{
    return a740_d11_should_try_ubwc_scanout_ex(
        is_primary, width, height, mip_levels, array_size, sample_count,
        dxgi_fmt, d3d11_bind_flags, cpu_access_flags,
        vidpn, rotation, A740_DXGI_DDI_PRIMARY_NONPREROTATED);
}

static inline bool a740_d11_should_use_linear_shared(
    uint32_t mip_levels, uint32_t array_size, uint32_t sample_count,
    uint32_t dxgi_fmt, bool is_primary_or_present)
{
    return a740_d11_should_use_linear_shared_ex(
        mip_levels, array_size, sample_count, dxgi_fmt,
        is_primary_or_present, A740_D3D11_MISC_SHARED);
}

/*
 * Normalize D3D11_TEXTURE2D_DESC1::MiscFlags before passing to DXVK's
 * CreateTexture2DFromVkImage(). DXVK's D3D11CommonTexture constructor throws
 * DxvkError if BOTH MISC_SHARED and MISC_SHARED_KEYEDMUTEX are set, or if
 * MISC_SHARED_NTHANDLE is set without SHARED/KEYEDMUTEX. Also ensure at least
 * one sharing bit is set so DXVK configures imageInfo.sharing.mode != None
 * (keeping VK_IMAGE_LAYOUT_GENERAL across cross-process/KMD boundaries).
 */
static inline uint32_t a740_d11_normalize_dxvk_misc_flags(uint32_t misc_flags) {
    /* Strip displayable bit from DXVK internal desc if combined awkwardly */
    misc_flags &= ~A740_D3D11_MISC_SHARED_DISPLAYABLE;
    if (misc_flags & A740_D3D11_MISC_SHARED_KEYEDMUTEX) {
        /* DXVK forbids SHARED | SHARED_KEYEDMUTEX simultaneously */
        misc_flags &= ~A740_D3D11_MISC_SHARED;
        return misc_flags;
    }
    /* Ensure SHARED is set (also satisfies SHARED_NTHANDLE pairing) */
    misc_flags |= A740_D3D11_MISC_SHARED;
    return misc_flags;
}

static inline uint32_t a740_d11_d3dfmt_from_dxgi(uint32_t dxgi_fmt) {
    switch (dxgi_fmt) {
        case A740_DXGI_FORMAT_B8G8R8A8_UNORM:
        case A740_DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        case A740_DXGI_FORMAT_B8G8R8A8_TYPELESS:
            return A740_D3DDDIFMT_A8R8G8B8;
        case A740_DXGI_FORMAT_B8G8R8X8_UNORM:
        case A740_DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
        case A740_DXGI_FORMAT_B8G8R8X8_TYPELESS:
            return A740_D3DDDIFMT_X8R8G8B8;
        case A740_DXGI_FORMAT_R8G8B8A8_UNORM:
        case A740_DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        case A740_DXGI_FORMAT_R8G8B8A8_TYPELESS:
            return A740_D3DDDIFMT_A8B8G8R8;
        case A740_DXGI_FORMAT_R10G10B10A2_UNORM:
        case A740_DXGI_FORMAT_R10G10B10A2_TYPELESS:
            return A740_D3DDDIFMT_A2B10G10R10;
        case A740_DXGI_FORMAT_R16G16B16A16_FLOAT:
        case A740_DXGI_FORMAT_R16G16B16A16_TYPELESS:
            return A740_D3DDDIFMT_A16B16G16R16F;
        case A740_DXGI_FORMAT_NV12:
            return A740_D3DDDIFMT_NV12;
        case A740_DXGI_FORMAT_P010:
            return A740_D3DDDIFMT_P010;
        default:
            return 0u;
    }
}

static inline uint32_t a740_d11_dxgi_from_alloc(const struct topazgpu_alloc *a) {
    if (!a)
        return A740_DXGI_FORMAT_B8G8R8A8_UNORM;
    /* Both our DXVK D3D11 UMD and Adreno740 D3D12 UMD store exact DXGI_FORMAT in reserved[1]. */
    if (a->reserved[1] > 0u && a->reserved[1] < 256u)
        return a->reserved[1];
    switch (a->format) {
        case A740_D3DDDIFMT_X8R8G8B8:      return A740_DXGI_FORMAT_B8G8R8X8_UNORM;
        case A740_D3DDDIFMT_A2B10G10R10:   return A740_DXGI_FORMAT_R10G10B10A2_UNORM;
        case A740_D3DDDIFMT_A8B8G8R8:      return A740_DXGI_FORMAT_R8G8B8A8_UNORM;
        case A740_D3DDDIFMT_A16B16G16R16F: return A740_DXGI_FORMAT_R16G16B16A16_FLOAT;
        case A740_D3DDDIFMT_NV12:          return A740_DXGI_FORMAT_NV12;
        case A740_D3DDDIFMT_P010:          return A740_DXGI_FORMAT_P010;
        case A740_D3DDDIFMT_A8R8G8B8:
        default:                           return A740_DXGI_FORMAT_B8G8R8A8_UNORM;
    }
}

static inline bool a740_d11_alloc_is_optimal(const struct topazgpu_alloc *a) {
    return a && (a->reserved[0] == A740_D11_ALLOC_TAG_OPTIMAL);
}

/* Record the image usage that OpenResource cannot infer from the format. */
static inline void a740_d11_pack_alloc_binds(struct topazgpu_alloc *a, uint32_t bind_flags) {
    if (a740_d11_alloc_is_optimal(a) && (bind_flags & A740_D3D11_BIND_UNORDERED_ACCESS))
        a->reserved[4] |= A740_D11_ALLOC_OPT_STORAGE_BIT;
    if (a740_d11_planar_render_target(a->reserved[1], bind_flags))
        a->reserved[4] |= A740_D11_ALLOC_PLANAR_RT_BIT;
}

static inline bool a740_d11_alloc_has_storage(const struct topazgpu_alloc *a) {
    return a && ((a->reserved[0] & A740_D11_ALLOC_TAG_MASK) == A740_D11_ALLOC_TAG_LINEAR) &&
           ((a->reserved[4] & A740_D11_ALLOC_OPT_STORAGE_BIT) != 0u);
}

static inline bool a740_d11_open_render_target(const struct topazgpu_alloc *a, uint32_t dxgi_fmt) {
    if (!a740_d11_is_planar_yuv(dxgi_fmt))
        return !a740_d11_is_block_compressed(dxgi_fmt);
    /* Only our allocations carry bind metadata. For foreign camera BOs use
     * the usual shared SRV+RTV import policy for viewable formats. */
    bool tagged = (a->reserved[0] & A740_D11_ALLOC_TAG_MASK) == A740_D11_ALLOC_TAG_LINEAR;
    return a740_d11_has_plane_views(dxgi_fmt) &&
           (!tagged || (a->reserved[4] & A740_D11_ALLOC_PLANAR_RT_BIT));
}

static inline void a740_d11_alloc_unpack_dims(
    const struct topazgpu_alloc *a,
    uint32_t *out_mips, uint32_t *out_array, uint32_t *out_samples)
{
    uint32_t mips = 1u, arr = 1u, samples = 1u;
    if (a && ((a->reserved[0] & A740_D11_ALLOC_TAG_MASK) == A740_D11_ALLOC_TAG_LINEAR) &&
        a->reserved[4] != 0u) {
        uint32_t m = a->reserved[4] & 0xFFu;
        uint32_t ar = (a->reserved[4] >> 8) & 0xFFu;
        uint32_t s = (a->reserved[4] >> 16) & 0xFFu;
        if (m >= 1u && m <= 16u) mips = m;
        if (ar >= 1u && ar <= 64u) arr = ar;
        if (s == 1u || s == 2u || s == 4u || s == 8u || s == 16u) samples = s;
    }
    if (out_mips) *out_mips = mips;
    if (out_array) *out_array = arr;
    if (out_samples) *out_samples = samples;
}

/* Use the KMD wire types and opcode: GEM_NEW and GEM_INFO accept different
 * payloads, but the escape dispatcher only checks the minimum size. */
static inline void a740_d11_ubwc_query(struct topazgpu_escape *esc, uint32_t bo,
                                      A740_UBWC_BO_META_WIRE *meta)
{
    struct drm_msm_gem_info req;
    memset(&req, 0, sizeof(req));
    memset(meta, 0, sizeof(*meta));
    req.handle = bo;
    req.info = MSM_INFO_GET_METADATA;
    req.value = (uintptr_t)meta;
    req.len = sizeof(*meta);
    memset(esc, 0, sizeof(*esc));
    esc->magic = TOPAZGPU_ESC_MAGIC;
    esc->nr = DRM_COMMAND_BASE + DRM_MSM_GEM_INFO;
    esc->size = sizeof(req);
    memcpy(esc->data, &req, sizeof(req));
}

static inline bool a740_d11_ubwc_result(const struct topazgpu_escape *esc,
                                        const A740_UBWC_BO_META_WIRE *meta,
                                        uint32_t width, uint32_t height, uint32_t dxgi_fmt,
                                        uint64_t size, uint32_t *pitch)
{
    struct drm_msm_gem_info req;
    A740_DPU9_UBWC_LAYOUT layout;
    memcpy(&req, esc->data, sizeof(req));
    if (esc->ret || req.len < sizeof(*meta) ||
        !a740_dpu9_validate_bo_ubwc((const uint8_t *)meta, sizeof(*meta), size, 0,
                                    width, height, a740_d11_d3dfmt_from_dxgi(dxgi_fmt),
                                    0, &layout))
        return false;
    *pitch = layout.pixel_pitch;
    return true;
}

/* Exact 64-bit bounds check matching Adreno740/kmd/src/ddi.c TgCreateAllocation */
static inline bool a740_d11_validate_alloc_bounds(
    uint64_t bo_size, uint32_t bo_offset, uint32_t alloc_size)
{
    uint64_t check_sz = alloc_size != 0u ? (uint64_t)alloc_size : 4096ULL;
    if (alloc_size > 0x20000000u)
        return false;
    if (bo_size < (uint64_t)bo_offset + check_sz)
        return false;
    return true;
}

static inline bool a740_d11_pack_alloc(
    struct topazgpu_alloc *out,
    uint32_t width, uint32_t height, uint32_t pitch,
    uint32_t dxgi_fmt, uint32_t gem_bo, uint32_t bo_offset,
    uint64_t vk_alloc_size, uint32_t plane1_offset, uint32_t plane1_pitch,
    uint32_t mip_levels, uint32_t array_size, uint32_t sample_count,
    bool is_primary, uint32_t vidpn, bool is_optimal)
{
    if (!out || gem_bo == 0u || width == 0u || height == 0u || vk_alloc_size == 0u)
        return false;
    if (vk_alloc_size > 0x20000000ULL)
        return false;

    uint64_t desired_size;
    if (is_optimal) {
        desired_size = vk_alloc_size;
        if (pitch == 0u)
            pitch = width * a740_d11_dxgi_bpp_or_y_bpp(dxgi_fmt);
    } else {
        if (pitch == 0u)
            return false;
        if (a740_d11_is_planar_yuv(dxgi_fmt)) {
            uint64_t uv_end = (uint64_t)plane1_offset +
                              (uint64_t)(plane1_pitch ? plane1_pitch : pitch) * ((uint64_t)(height + 1u) / 2u);
            uint64_t y_end = (uint64_t)bo_offset + (uint64_t)pitch * (uint64_t)height;
            uint64_t end = uv_end > y_end ? uv_end : y_end;
            desired_size = (end > bo_offset) ? (end - bo_offset) : ((uint64_t)pitch * (uint64_t)height);
        } else {
            desired_size = (uint64_t)pitch * (uint64_t)height;
        }
        if (desired_size > vk_alloc_size - bo_offset)
            desired_size = vk_alloc_size - bo_offset;
    }

    if (desired_size == 0u || desired_size > 0x20000000ULL)
        return false;
    if (!a740_d11_validate_alloc_bounds(vk_alloc_size, bo_offset, (uint32_t)desired_size))
        return false;

    memset(out, 0, sizeof(*out));
    out->magic       = TOPAZGPU_ALLOC_MAGIC;
    out->kind        = TOPAZGPU_ALLOC_UMD;
    out->width       = width;
    out->height      = height;
    out->pitch       = pitch;
    out->format      = a740_d11_d3dfmt_from_dxgi(dxgi_fmt);
    out->bo          = gem_bo;
    out->bo_offset   = bo_offset;
    out->size        = (uint32_t)desired_size;
    out->vidpn       = is_primary ? vidpn : 0u;
    out->flags       = is_primary ? TOPAZGPU_ALLOC_F_PRIMARY : 0u;
    out->reserved[0] = is_optimal ? A740_D11_ALLOC_TAG_OPTIMAL : A740_D11_ALLOC_TAG_LINEAR;
    out->reserved[1] = dxgi_fmt;
    out->reserved[2] = plane1_offset;
    out->reserved[3] = plane1_pitch;
    out->reserved[4] = (mip_levels & 0xFFu) |
                       ((array_size & 0xFFu) << 8) |
                       ((sample_count & 0xFFu) << 16);
    return true;
}

static inline void a740_d11_pack_primary_rotation(
    struct topazgpu_alloc *out, uint32_t rotation, bool non_prerotated) {
    if (!out)
        return;
    out->flags &= ~(TOPAZGPU_ALLOC_ROT_MASK | TOPAZGPU_ALLOC_NONPREROT);
    if (rotation >= 1u && rotation <= 4u)
        out->flags |= (rotation << TOPAZGPU_ALLOC_ROT_SHIFT);
    if (non_prerotated)
        out->flags |= TOPAZGPU_ALLOC_NONPREROT;
}

static inline uint32_t a740_d11_augment_format_support(uint32_t dxgi_fmt, uint32_t base_support) {
    switch (dxgi_fmt) {
        case A740_DXGI_FORMAT_NV12:
        case A740_DXGI_FORMAT_P010:
            return base_support |
                   A740_DDI_FMT_SHADER_SAMPLE |
                   A740_DDI_FMT_DECODER_OUTPUT |
                   A740_DDI_FMT_VIDEO_PROCESSOR_INPUT |
                   A740_DDI_FMT_VIDEO_PROCESSOR_OUTPUT |
                   A740_DDI_FMT_VIDEO_ENCODER;
        case A740_DXGI_FORMAT_B8G8R8A8_UNORM:
        case A740_DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        case A740_DXGI_FORMAT_B8G8R8X8_UNORM:
        case A740_DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
        case A740_DXGI_FORMAT_R8G8B8A8_UNORM:
        case A740_DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        case A740_DXGI_FORMAT_R10G10B10A2_UNORM:
        case A740_DXGI_FORMAT_R16G16B16A16_FLOAT:
            return base_support |
                   A740_DDI_FMT_DISPLAY |
                   A740_DDI_FMT_VIDEO_PROCESSOR_INPUT |
                   A740_DDI_FMT_VIDEO_PROCESSOR_OUTPUT;
        default:
            return base_support;
    }
}

/* =========================================================================
 * Shader Cache Path Resolution (DXVK IR Cache + Turnip Vulkan ISA Cache)
 * ========================================================================= */
static inline bool a740_d11_format_cache_dir(
    const char *base, const char *leaf, char *out_buf, size_t out_sz)
{
    if (!base || !base[0] || !out_buf || out_sz < 16u)
        return false;
    size_t len = strlen(base);
    while (len > 0u && (base[len - 1u] == '\\' || base[len - 1u] == '/'))
        len--;
    if (len == 0u)
        return false;
    int n = leaf && leaf[0]
        ? snprintf(out_buf, out_sz, "%.*s\\Adreno740\\shader_cache\\%s", (int)len, base, leaf)
        : snprintf(out_buf, out_sz, "%.*s\\Adreno740\\shader_cache", (int)len, base);
    return n > 0 && (size_t)n < out_sz;
}

/* =========================================================================
 * SM8550 Iris v3 Hardware Decode Profiles (ALL 7 D3D11VA/DXVA2 Profiles)
 * ========================================================================= */
static const A740Guid16 kA740ProfileH264VldNoFgt   = { 0x1B81BE68u, 0xA0C7u, 0x11D3u, {0xB9,0x84,0x00,0xC0,0x4F,0x2E,0x73,0xC5} };
static const A740Guid16 kA740ProfileH264VldFgt     = { 0x1B81BE69u, 0xA0C7u, 0x11D3u, {0xB9,0x84,0x00,0xC0,0x4F,0x2E,0x73,0xC5} };
static const A740Guid16 kA740ProfileHevcVldMain    = { 0x5B11D51Bu, 0x2F4Cu, 0x4452u, {0xBC,0xC3,0x09,0xF2,0xA1,0x16,0x0C,0xC0} };
static const A740Guid16 kA740ProfileHevcVldMain10  = { 0x107AF0E0u, 0xEF1Au, 0x4D19u, {0xAB,0xA8,0x67,0xA1,0x63,0x07,0x3D,0x13} };
static const A740Guid16 kA740ProfileVp9VldProfile0 = { 0x463707F8u, 0xA1D0u, 0x4585u, {0x87,0x6D,0x83,0xAA,0x6D,0x60,0xB8,0x9E} };
static const A740Guid16 kA740ProfileVp9VldProfile2 = { 0xA4C749EFu, 0x6ECFu, 0x48AAu, {0x84,0x48,0x50,0xA7,0xA1,0x16,0x5F,0xF7} };
static const A740Guid16 kA740ProfileAv1VldProfile0 = { 0xB8BE4CCBu, 0xCF53u, 0x46BAu, {0x8D,0x59,0xD6,0xB8,0xA6,0xDA,0x5D,0x2A} };
static const A740Guid16 kA740DxvaNoEncrypt         = { 0x1B81BE64u, 0xA0C7u, 0x11D3u, {0xB9,0x84,0x00,0xC0,0x4F,0x2E,0x73,0xC5} };

#define A740_VIDEO_PROFILE_COUNT 7u

static inline const A740Guid16 *a740_d11_video_profile_at(uint32_t index) {
    static const A740Guid16 *const kProfiles[A740_VIDEO_PROFILE_COUNT] = {
        &kA740ProfileH264VldNoFgt,
        &kA740ProfileH264VldFgt,
        &kA740ProfileHevcVldMain,
        &kA740ProfileHevcVldMain10,
        &kA740ProfileVp9VldProfile0,
        &kA740ProfileVp9VldProfile2,
        &kA740ProfileAv1VldProfile0,
    };
    return (index < A740_VIDEO_PROFILE_COUNT) ? kProfiles[index] : NULL;
}

static inline bool a740_d11_guid16_eq(const void *a, const A740Guid16 *b) {
    return a && b && memcmp(a, b, sizeof(A740Guid16)) == 0;
}

static inline bool a740_d11_video_profile_to_codec(
    const void *guid16, uint32_t *out_codec, bool *out_allow_10bit)
{
    if (a740_d11_guid16_eq(guid16, &kA740ProfileH264VldNoFgt) ||
        a740_d11_guid16_eq(guid16, &kA740ProfileH264VldFgt)) {
        if (out_codec) *out_codec = A740_IRIS_CODEC_H264;
        if (out_allow_10bit) *out_allow_10bit = false;
        return true;
    }
    if (a740_d11_guid16_eq(guid16, &kA740ProfileHevcVldMain)) {
        if (out_codec) *out_codec = A740_IRIS_CODEC_HEVC;
        if (out_allow_10bit) *out_allow_10bit = false;
        return true;
    }
    if (a740_d11_guid16_eq(guid16, &kA740ProfileHevcVldMain10)) {
        if (out_codec) *out_codec = A740_IRIS_CODEC_HEVC;
        if (out_allow_10bit) *out_allow_10bit = true;
        return true;
    }
    if (a740_d11_guid16_eq(guid16, &kA740ProfileVp9VldProfile0)) {
        if (out_codec) *out_codec = A740_IRIS_CODEC_VP9;
        if (out_allow_10bit) *out_allow_10bit = false;
        return true;
    }
    if (a740_d11_guid16_eq(guid16, &kA740ProfileVp9VldProfile2)) {
        if (out_codec) *out_codec = A740_IRIS_CODEC_VP9;
        if (out_allow_10bit) *out_allow_10bit = true;
        return true;
    }
    if (a740_d11_guid16_eq(guid16, &kA740ProfileAv1VldProfile0)) {
        if (out_codec) *out_codec = A740_IRIS_CODEC_AV1;
        if (out_allow_10bit) *out_allow_10bit = true;
        return true;
    }
    return false;
}

static inline bool a740_d11_video_format_supported(const void *guid16, uint32_t dxgi_fmt) {
    bool allow10 = false;
    if (!a740_d11_video_profile_to_codec(guid16, NULL, &allow10))
        return false;
    if (dxgi_fmt == A740_DXGI_FORMAT_NV12)
        return true;
    if (dxgi_fmt == A740_DXGI_FORMAT_P010 && allow10)
        return true;
    return false;
}

/* Pack padded NV12/P010 Iris VPU output (stride * out_h + stride * out_h/2)
 * into tightly-packed (row_bytes * tex_h + row_bytes * tex_h/2) for DXVK
 * UpdateSubresource when out_h != tex_h. */
static inline size_t a740_d11_pack_planar_yuv(
    const uint8_t *src, size_t src_bytes,
    uint32_t src_stride, uint32_t src_h,
    uint32_t dst_w, uint32_t dst_h, bool is_p010,
    uint8_t *dst, size_t dst_cap, uint32_t *out_row_pitch)
{
    uint32_t bpp_y = is_p010 ? 2u : 1u;
    uint32_t row_bytes = dst_w * bpp_y;
    uint32_t uv_h = (dst_h + 1u) / 2u;
    size_t need = (size_t)row_bytes * ((size_t)dst_h + (size_t)uv_h);
    if (!src || !dst || dst_cap < need || dst_w == 0u || dst_h == 0u || src_stride == 0u || src_h == 0u)
        return 0u;
    uint32_t copy_row = row_bytes < src_stride ? row_bytes : src_stride;
    uint32_t copy_y = dst_h < src_h ? dst_h : src_h;
    uint32_t src_uv_h = (src_h + 1u) / 2u;
    uint32_t copy_uv = uv_h < src_uv_h ? uv_h : src_uv_h;

    memset(dst, 0, need);
    for (uint32_t y = 0u; y < copy_y; y++) {
        size_t soff = (size_t)y * (size_t)src_stride;
        if (soff + copy_row <= src_bytes)
            memcpy(dst + (size_t)y * (size_t)row_bytes, src + soff, copy_row);
    }
    size_t src_uv_base = (size_t)src_stride * (size_t)src_h;
    uint8_t *dst_uv = dst + (size_t)row_bytes * (size_t)dst_h;
    for (uint32_t y = 0u; y < copy_uv; y++) {
        size_t soff = src_uv_base + (size_t)y * (size_t)src_stride;
        if (soff + copy_row <= src_bytes)
            memcpy(dst_uv + (size_t)y * (size_t)row_bytes, src + soff, copy_row);
    }
    if (out_row_pitch) *out_row_pitch = row_bytes;
    return need;
}

/* =========================================================================
 * Turnip Vulkan WSI Zero-Copy Present-Only Shell Contract
 *
 * Allows vulkan_freedreno.dll to attach a Win11 DXGI FLIP_DISCARD swapchain
 * directly to its own Turnip-allocated scanout BOs without spinning up a
 * persistent DXVK device / second Turnip ASID, without extra shared_tex RAM,
 * and without per-frame CopyResource blits.
 * ========================================================================= */
#define A740_WSI_SHELL_MAGIC       0xA7405753u  /* 'A740WS' */
#define A740_WSI_SHELL_VERSION     1u
#define A740_WSI_SHELL_MAX_BUFFERS 16u

typedef struct A740WsiShellHook {
    uint32_t magic;
    uint32_t version;
    uint32_t struct_size;
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint32_t size;
    uint32_t bo_offset;
    uint32_t bo_count;
    uint32_t alloc_cursor;
    volatile int32_t current_slot;
    uint32_t gem_bo[A740_WSI_SHELL_MAX_BUFFERS];
    uint32_t alloc_flags;
} A740WsiShellHook;

static inline uint32_t a740_d11_wsi_shell_alloc_flags(const A740WsiShellHook *h) {
    if (!h || h->struct_size < (uint32_t)(offsetof(A740WsiShellHook, alloc_flags) + sizeof(uint32_t)))
        return 0u;
    return h->alloc_flags;
}

static inline bool a740_d11_wsi_shell_valid(const A740WsiShellHook *h) {
    return h != NULL &&
           h->magic == A740_WSI_SHELL_MAGIC &&
           h->version == A740_WSI_SHELL_VERSION &&
           h->struct_size >= (uint32_t)sizeof(A740WsiShellHook) &&
           h->bo_count >= 2u &&
           h->bo_count <= A740_WSI_SHELL_MAX_BUFFERS &&
           h->width > 0u && h->height > 0u &&
           h->pitch > 0u && h->size > 0u;
}

static inline bool a740_d11_wsi_shell_pop_bo(
    A740WsiShellHook *h, uint32_t req_w, uint32_t req_h,
    uint32_t *out_slot, uint32_t *out_bo)
{
    if (!a740_d11_wsi_shell_valid(h) || !out_slot || !out_bo)
        return false;
    if (req_w != h->width || req_h != h->height)
        return false;
    uint32_t slot = h->alloc_cursor;
    if (slot >= h->bo_count || slot >= A740_WSI_SHELL_MAX_BUFFERS)
        return false;
    uint32_t bo = h->gem_bo[slot];
    if (bo == 0u)
        return false;
    h->alloc_cursor = slot + 1u;
    *out_slot = slot;
    *out_bo = bo;
    return true;
}

/* =========================================================================
 * WDDM 2.1 Sync-Token Dispatch Policy (AcquireResource / ReleaseResource)
 *
 * WDDM 2.1+ D3D11 UMDs must forward the runtime's hSyncToken back through
 * D3DDDI_DEVICECALLBACKS::pfnAcquireResourceCb / pfnReleaseResourceCb.
 * Dropping hSyncToken causes IDXGIKeyedMutex::ReleaseSync() to fail with
 * E_INVALIDARG (0x80070057) and breaks cross-device shared texture handoff.
 *
 * Following D3D11On12/D3D9On12, try BroadcastContextCount = 0 first (no extra
 * kernel context needed for non-presenting devices). If the runtime rejects
 * 0 broadcast contexts with E_INVALIDARG, lazily fall back to a 1-context
 * broadcast (device KM context) and latch *needs_ctx so subsequent calls skip
 * the failing 0-context attempt.
 * ========================================================================= */
#define A740_HR_OK          ((int32_t)0x00000000u)
#define A740_HR_INVALIDARG  ((int32_t)0x80070057u)

typedef int32_t (*a740_sync_token_submit_fn)(
    void *ctx, void *sync_token, void *broadcast_ctx);
typedef void *(*a740_sync_token_ensure_ctx_fn)(void *ctx);

static inline int32_t a740_d11_dispatch_sync_token(
    void *ctx,
    void *sync_token,
    int32_t *needs_ctx,
    a740_sync_token_submit_fn submit_fn,
    a740_sync_token_ensure_ctx_fn ensure_ctx_fn)
{
    if (!sync_token || !submit_fn)
        return A740_HR_OK;

    if (needs_ctx && *needs_ctx != 0) {
        void *km_ctx = ensure_ctx_fn ? ensure_ctx_fn(ctx) : NULL;
        return submit_fn(ctx, sync_token, km_ctx);
    }

    int32_t hr = submit_fn(ctx, sync_token, NULL);
    if (hr == A740_HR_INVALIDARG && ensure_ctx_fn) {
        void *km_ctx = ensure_ctx_fn(ctx);
        if (km_ctx) {
            int32_t retry_hr = submit_fn(ctx, sync_token, km_ctx);
            if (retry_hr >= 0 && needs_ctx)
                *needs_ctx = 1;
            return retry_hr;
        }
    }
    return hr;
}

#ifdef __cplusplus
}
#endif

#endif /* A740_D11_ABI_H */
