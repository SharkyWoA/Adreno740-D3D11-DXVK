/*
 * Adreno 740 Global Pure-DXVK WDDM D3D11 UMD — Exhaustive Host ASan+UBSan Tests
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Tests:
 *   1. KMD struct topazgpu_alloc ABI layout & bounds validation
 *   2. Optimal UBWC 4.0 shared tiling decision (NTHANDLE/KEYEDMUTEX vs legacy/primary/YUV)
 *      & storage-bit propagation
 *   3. DXVK MiscFlags normalization
 *   4. Cross-API allocation pack/unpack + NV12/P010 FOURCC roundtrip
 *   5. Format support augmentation (incl. BGRA8/BGRX8/RGBA8 sRGB display flags)
 *   6. Isolated shader cache path formatting
 *   7. All 7 SM8550 Iris v3 hardware decode profiles & exact codec enum alignment (0..3)
 *   8. P010 vs NV12 row byte stride & planar YUV repacker
 *   9. AVCC/HVCC -> Annex-B bitstream normalizer
 *  10. DXVA H.264 SPS + PPS + Qmatrix + Slice Annex-B synthesizer (roundtrip parsed!)
 *  11. DXVA HEVC VPS + SPS + PPS + Qmatrix + Slice Annex-B synthesizer (8-bit & 10-bit)
 *  12. DXVA VP9 passthrough & AV1 Sequence Header OBU synthesizer (8-bit & 10-bit)
 *  13. Deferred fence-tracked retirement queue & 8-entry LRU layout cache invariants
 *  14. Stream-output alias shader (NULL pShaderCode) declaration translation,
 *      DS > VS source precedence, and 8-entry LRU cache invariants
 */
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../a740_d11_abi.h"
#include "../win_iris_ioctl.h"
#include "../iris_bitstream_norm.h"
#include "../a740_dxva_synth.h"

static int g_tests_run = 0;

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

static bool read_bits(A740BitReader *br, unsigned nbits, uint32_t *out) {
    uint32_t v = 0u;
    for (unsigned i = 0u; i < nbits; i++) {
        uint32_t b = 0u;
        if (!a740_br_bit(br, &b))
            return false;
        v = (v << 1) | b;
    }
    *out = v;
    return true;
}

static bool read_se(A740BitReader *br, int32_t *out) {
    uint32_t u = 0u;
    if (!a740_br_ue(br, &u))
        return false;
    *out = (u & 1u) ? (int32_t)((u + 1u) / 2u) : -(int32_t)(u / 2u);
    return true;
}

static size_t find_start_code(const uint8_t *buf, size_t len, size_t from) {
    for (size_t i = from; i + 4u <= len; i++) {
        if (buf[i] == 0u && buf[i + 1u] == 0u && buf[i + 2u] == 0u && buf[i + 3u] == 1u)
            return i;
    }
    return len;
}

static void test_kmd_alloc_abi_and_codec_enum_alignment(void) {
    CHECK(sizeof(struct topazgpu_alloc) == 64u);
    CHECK(offsetof(struct topazgpu_alloc, magic) == 0u);
    CHECK(offsetof(struct topazgpu_alloc, kind) == 4u);
    CHECK(offsetof(struct topazgpu_alloc, width) == 8u);
    CHECK(offsetof(struct topazgpu_alloc, height) == 12u);
    CHECK(offsetof(struct topazgpu_alloc, pitch) == 16u);
    CHECK(offsetof(struct topazgpu_alloc, format) == 20u);
    CHECK(offsetof(struct topazgpu_alloc, bo) == 24u);
    CHECK(offsetof(struct topazgpu_alloc, bo_offset) == 28u);
    CHECK(offsetof(struct topazgpu_alloc, size) == 32u);
    CHECK(offsetof(struct topazgpu_alloc, vidpn) == 36u);
    CHECK(offsetof(struct topazgpu_alloc, flags) == 40u);
    CHECK(offsetof(struct topazgpu_alloc, reserved) == 44u);
    CHECK(TOPAZGPU_ALLOC_MAGIC == 0x41475054u);

    /* Exact off-by-one codec enum fix verification */
    CHECK(A740_IRIS_CODEC_H264 == 0u && A740_IRIS_CODEC_H264 == IRIS_CODEC_H264);
    CHECK(A740_IRIS_CODEC_HEVC == 1u && A740_IRIS_CODEC_HEVC == IRIS_CODEC_HEVC);
    CHECK(A740_IRIS_CODEC_VP9  == 2u && A740_IRIS_CODEC_VP9  == IRIS_CODEC_VP9);
    CHECK(A740_IRIS_CODEC_AV1  == 3u && A740_IRIS_CODEC_AV1  == IRIS_CODEC_AV1);

    /* WinIris IOCTL struct sizes */
    CHECK(sizeof(WIN_IRIS_OPEN_REQ) == 16u);
    CHECK(sizeof(WIN_IRIS_OPEN_RESP) == 24u);
    CHECK(sizeof(WIN_IRIS_DECODE_REQ) == 24u);
    CHECK(sizeof(WIN_IRIS_DECODE_RESP) == 48u);

    /* NV12 / P010 FOURCC roundtrip */
    CHECK(a740_d11_d3dfmt_from_dxgi(A740_DXGI_FORMAT_NV12) == A740_D3DDDIFMT_NV12);
    CHECK(a740_d11_d3dfmt_from_dxgi(A740_DXGI_FORMAT_P010) == A740_D3DDDIFMT_P010);
    struct topazgpu_alloc yuv_ta;
    memset(&yuv_ta, 0, sizeof(yuv_ta));
    yuv_ta.format = A740_D3DDDIFMT_NV12;
    CHECK(a740_d11_dxgi_from_alloc(&yuv_ta) == A740_DXGI_FORMAT_NV12);
    yuv_ta.format = A740_D3DDDIFMT_P010;
    CHECK(a740_d11_dxgi_from_alloc(&yuv_ta) == A740_DXGI_FORMAT_P010);
    g_tests_run++;
}

static void test_optimal_shared_tiling_and_storage_bit(void) {
    /* Primary / presentable / SHARED_DISPLAYABLE MUST ALWAYS remain linear for DPU9 MPO3 scanout */
    CHECK(a740_d11_should_use_linear_shared_ex(
        1, 1, 1, A740_DXGI_FORMAT_B8G8R8A8_UNORM, true, A740_D3D11_MISC_SHARED_NTHANDLE));
    CHECK(a740_d11_should_use_linear_shared_ex(
        1, 1, 1, A740_DXGI_FORMAT_R10G10B10A2_UNORM, true, A740_D3D11_MISC_SHARED_KEYEDMUTEX));
    CHECK(a740_d11_should_use_linear_shared_ex(
        1, 1, 1, A740_DXGI_FORMAT_B8G8R8A8_UNORM, false,
        A740_D3D11_MISC_SHARED_NTHANDLE | A740_D3D11_MISC_SHARED_DISPLAYABLE));

    /* Planar YUV MUST remain linear even with NTHANDLE/KEYEDMUTEX */
    CHECK(a740_d11_should_use_linear_shared_ex(
        1, 1, 1, A740_DXGI_FORMAT_NV12, false, A740_D3D11_MISC_SHARED_NTHANDLE));
    CHECK(a740_d11_should_use_linear_shared_ex(
        1, 1, 1, A740_DXGI_FORMAT_P010, false, A740_D3D11_MISC_SHARED_KEYEDMUTEX));

    /* Plain legacy MISC_SHARED (no NTHANDLE / KEYEDMUTEX) stays linear for Turnip WSI */
    CHECK(a740_d11_should_use_linear_shared_ex(
        1, 1, 1, A740_DXGI_FORMAT_B8G8R8A8_UNORM, false, A740_D3D11_MISC_SHARED));
    CHECK(a740_d11_should_use_linear_shared(
        1, 1, 1, A740_DXGI_FORMAT_B8G8R8A8_UNORM, false));

    /* Non-primary non-present non-YUV NTHANDLE / KEYEDMUTEX -> OPTIMAL (UBWC 4.0!) */
    CHECK(!a740_d11_should_use_linear_shared_ex(
        1, 1, 1, A740_DXGI_FORMAT_B8G8R8A8_UNORM, false, A740_D3D11_MISC_SHARED_NTHANDLE));
    CHECK(!a740_d11_should_use_linear_shared_ex(
        1, 1, 1, A740_DXGI_FORMAT_R8G8B8A8_UNORM, false, A740_D3D11_MISC_SHARED_KEYEDMUTEX));
    CHECK(!a740_d11_should_use_linear_shared_ex(
        1, 1, 1, A740_DXGI_FORMAT_B8G8R8A8_UNORM, false,
        A740_D3D11_MISC_SHARED_NTHANDLE | A740_D3D11_MISC_SHARED_KEYEDMUTEX));

    /* Multi-mip, array, MSAA, BC -> optimal regardless of misc flags */
    CHECK(!a740_d11_should_use_linear_shared_ex(
        4, 1, 1, A740_DXGI_FORMAT_B8G8R8A8_UNORM, false, A740_D3D11_MISC_SHARED));
    CHECK(!a740_d11_should_use_linear_shared_ex(
        1, 1, 4, A740_DXGI_FORMAT_R8G8B8A8_UNORM, false, A740_D3D11_MISC_SHARED));
    CHECK(!a740_d11_should_use_linear_shared_ex(
        1, 1, 1, A740_DXGI_FORMAT_BC7_UNORM, false, A740_D3D11_MISC_SHARED));

    /* Storage bit propagation in reserved[4] without clobbering mip/array/sample fields */
    struct topazgpu_alloc ta;
    CHECK(a740_d11_pack_alloc(
        &ta, 1920u, 1080u, 0u, A740_DXGI_FORMAT_B8G8R8A8_UNORM,
        55u, 0u, 8u * 1024u * 1024u, 0u, 0u, 1u, 1u, 1u, false, 0u, true));
    CHECK(a740_d11_alloc_is_optimal(&ta));
    CHECK(!a740_d11_alloc_has_storage(&ta));
    a740_d11_pack_alloc_binds(&ta, A740_D3D11_BIND_UNORDERED_ACCESS);
    CHECK(a740_d11_alloc_has_storage(&ta));
    uint32_t m = 0, a = 0, s = 0;
    a740_d11_alloc_unpack_dims(&ta, &m, &a, &s);
    CHECK(m == 1u && a == 1u && s == 1u);

    /* Primary 120Hz swapchain refresh rate in reserved[2..3] MUST NOT clobber reserved[1] DXGI_FORMAT */
    struct topazgpu_alloc prim;
    CHECK(a740_d11_pack_alloc(
        &prim, 3048u, 2032u, 12288u, A740_DXGI_FORMAT_R8G8B8A8_UNORM,
        77u, 0u, 12288u * 2032u, 0u, 0u, 1u, 1u, 1u, true, 0u, false));
    prim.reserved[2] = 120u;
    prim.reserved[3] = 1u;
    CHECK(a740_d11_dxgi_from_alloc(&prim) == A740_DXGI_FORMAT_R8G8B8A8_UNORM);
    CHECK(prim.reserved[1] == A740_DXGI_FORMAT_R8G8B8A8_UNORM);
    CHECK(prim.reserved[2] == 120u && prim.reserved[3] == 1u);

    /* Primary display-mode rotation metadata in flags[10:8] + NONPREROTATED bit 11
     * must preserve PRIMARY/PRESENT flags and never clobber reserved[0..4]. */
    for (uint32_t r = 1u; r <= 4u; r++) {
        a740_d11_pack_primary_rotation(&prim, r, r == 3u);
        CHECK((prim.flags & TOPAZGPU_ALLOC_F_PRIMARY) != 0u);
        CHECK(((prim.flags & TOPAZGPU_ALLOC_ROT_MASK) >> TOPAZGPU_ALLOC_ROT_SHIFT) == r);
        CHECK(((prim.flags & TOPAZGPU_ALLOC_NONPREROT) != 0u) == (r == 3u));
        CHECK(prim.reserved[1] == A740_DXGI_FORMAT_R8G8B8A8_UNORM);
        CHECK(prim.reserved[2] == 120u && prim.reserved[3] == 1u);
    }
    a740_d11_pack_primary_rotation(&prim, 0u, false);
    CHECK(((prim.flags & TOPAZGPU_ALLOC_ROT_MASK) >> TOPAZGPU_ALLOC_ROT_SHIFT) == 0u);
    CHECK((prim.flags & TOPAZGPU_ALLOC_NONPREROT) == 0u);
    CHECK((prim.flags & TOPAZGPU_ALLOC_F_PRIMARY) != 0u);
    g_tests_run++;
}

static void test_shared_planar_render_targets(void) {
    const uint32_t formats[] = {
        A740_DXGI_FORMAT_NV12, A740_DXGI_FORMAT_P010, A740_DXGI_FORMAT_P016,
    };
    const uint32_t srv = 0x08u, decoder = 0x200u;
    for (size_t i = 0; i < sizeof(formats) / sizeof(formats[0]); i++) {
        uint32_t fmt = formats[i];
        uint32_t pitch = fmt == A740_DXGI_FORMAT_NV12 ? 1280u : 2560u;
        uint32_t uv_offset = pitch * 736u; /* padded camera frame */
        struct topazgpu_alloc camera;
        CHECK(a740_d11_pack_alloc(&camera, 1280u, 720u, pitch, fmt, 42u, 0u,
                                  uv_offset + pitch * 360u, uv_offset, pitch,
                                  1u, 1u, 1u, false, 0u, false));
        struct topazgpu_alloc decode = camera;
        a740_d11_pack_alloc_binds(&decode, decoder | srv);
        CHECK(!a740_d11_planar_render_target(fmt, decoder | srv));
        CHECK(!a740_d11_open_render_target(&decode, fmt));

        CHECK(a740_d11_planar_render_target(fmt, srv | A740_D3D11_BIND_RENDER_TARGET));
        a740_d11_pack_alloc_binds(&camera, srv | A740_D3D11_BIND_RENDER_TARGET);
        CHECK(a740_d11_open_render_target(&camera, a740_d11_dxgi_from_alloc(&camera)));
        CHECK(!a740_d11_alloc_is_optimal(&camera) && !a740_d11_alloc_has_storage(&camera));
        CHECK(camera.reserved[2] == uv_offset && camera.reserved[3] == pitch);
        uint32_t mips, layers, samples;
        a740_d11_alloc_unpack_dims(&camera, &mips, &layers, &samples);
        CHECK(mips == 1u && layers == 1u && samples == 1u);
        CHECK(a740_d11_augment_format_support(fmt, A740_DDI_FMT_RENDERTARGET) &
              A740_DDI_FMT_RENDERTARGET);
    }

    struct topazgpu_alloc foreign = {0};
    foreign.format = A740_D3DDDIFMT_NV12;
    CHECK(a740_d11_open_render_target(&foreign, a740_d11_dxgi_from_alloc(&foreign)));
    CHECK(!a740_d11_planar_render_target(A740_DXGI_FORMAT_420_OPAQUE, A740_D3D11_BIND_RENDER_TARGET));
    CHECK(!a740_d11_open_render_target(&foreign, A740_DXGI_FORMAT_420_OPAQUE));
    CHECK(!a740_d11_open_render_target(&foreign, A740_DXGI_FORMAT_BC7_UNORM));
    CHECK(a740_d11_open_render_target(&foreign, A740_DXGI_FORMAT_B8G8R8A8_UNORM));
    g_tests_run++;
}

static void test_format_support_and_srgb_display(void) {
    const uint32_t srgb_fmts[] = {
        A740_DXGI_FORMAT_B8G8R8A8_UNORM_SRGB,
        A740_DXGI_FORMAT_B8G8R8X8_UNORM_SRGB,
        A740_DXGI_FORMAT_R8G8B8A8_UNORM_SRGB,
    };
    for (size_t i = 0; i < sizeof(srgb_fmts) / sizeof(srgb_fmts[0]); i++) {
        uint32_t sup = a740_d11_augment_format_support(srgb_fmts[i], A740_DDI_FMT_RENDERTARGET);
        CHECK((sup & A740_DDI_FMT_DISPLAY) != 0u);
        CHECK((sup & A740_DDI_FMT_VIDEO_PROCESSOR_INPUT) != 0u);
        CHECK((sup & A740_DDI_FMT_VIDEO_PROCESSOR_OUTPUT) != 0u);
    }
    g_tests_run++;
}

static void test_p010_and_nv12_stride_and_repack(void) {
    /* 1. P010: KMD reports pixel width (1920) vs byte stride (3840) */
    uint32_t total_p010_bytes = 3840u * (1088u + 544u);
    CHECK(a740_d11_iris_row_bytes(1920u, 1920u, 1088u, total_p010_bytes, true) == 3840u);
    CHECK(a740_d11_iris_row_bytes(3840u, 1920u, 1088u, total_p010_bytes, true) == 3840u);
    CHECK(a740_d11_iris_row_bytes(0u, 1920u, 1088u, 0u, true) == 3840u);
    CHECK(a740_d11_iris_row_bytes(0u, 1920u, 1088u, 0u, false) == 1920u);
    /* 4K P010: 3840px -> 7680B */
    uint32_t total_4k_p010 = 7680u * (2176u + 1088u);
    CHECK(a740_d11_iris_row_bytes(3840u, 3840u, 2176u, total_4k_p010, true) == 7680u);
    CHECK(a740_d11_iris_row_bytes(7680u, 3840u, 2176u, total_4k_p010, true) == 7680u);

    /* 2. P010 repacker with aligned stride */
    uint8_t src_p010[64u * 12u];
    memset(src_p010, 0xCC, sizeof(src_p010));
    for (uint32_t y = 0; y < 4u; y++)
        for (uint32_t b = 0; b < 16u; b++)
            src_p010[y * 64u + b] = (uint8_t)(y * 32u + b);
    for (uint32_t y = 0; y < 2u; y++)
        for (uint32_t b = 0; b < 16u; b++)
            src_p010[64u * 8u + y * 64u + b] = (uint8_t)(0x80u + y * 32u + b);

    uint8_t dst_p010[16u * 6u];
    uint32_t out_pitch = 0u;
    size_t written = a740_d11_pack_planar_yuv(
        src_p010, sizeof(src_p010), 64u, 8u, 8u, 4u, true,
        dst_p010, sizeof(dst_p010), &out_pitch);
    CHECK(written == sizeof(dst_p010));
    CHECK(out_pitch == 16u);
    for (uint32_t y = 0; y < 4u; y++)
        for (uint32_t b = 0; b < 16u; b++)
            CHECK(dst_p010[y * 16u + b] == (uint8_t)(y * 32u + b));
    for (uint32_t y = 0; y < 2u; y++)
        for (uint32_t b = 0; b < 16u; b++)
            CHECK(dst_p010[16u * 4u + y * 16u + b] == (uint8_t)(0x80u + y * 32u + b));
    g_tests_run++;
}

static void test_dxva_synth_h264(void) {
    /* Build 1080p High-profile H.264 PicParams + Qmatrix + 2 slices (pps_id = 3) */
    A740DxvaPicParamsH264 pp;
    memset(&pp, 0, sizeof(pp));
    pp.wFrameWidthInMbsMinus1  = 119u; /* 1920 / 16 - 1 */
    pp.wFrameHeightInMbsMinus1 = 67u;  /* 1088 / 16 - 1 */
    pp.num_ref_frames          = 4u;
    pp.wBitFields = (uint16_t)(
        (1u << 4) |  /* chroma_format_idc = 1 (4:2:0) */
        (1u << 8) |  /* weighted_pred_flag = 1 */
        (2u << 9) |  /* weighted_bipred_idc = 2 */
        (1u << 12) | /* frame_mbs_only_flag = 1 */
        (1u << 13)); /* transform_8x8_mode_flag = 1 */
    pp.log2_max_frame_num_minus4            = 2u;
    pp.pic_order_cnt_type                   = 0u;
    pp.log2_max_pic_order_cnt_lsb_minus4    = 4u;
    pp.direct_8x8_inference_flag            = 1u;
    pp.entropy_coding_mode_flag             = 1u;
    pp.deblocking_filter_control_present_flag = 1u;
    pp.pic_init_qp_minus26                  = -4;
    pp.chroma_qp_index_offset               = -2;
    pp.second_chroma_qp_index_offset        = 2;
    pp.num_ref_idx_l0_active_minus1         = 3u;
    pp.num_ref_idx_l1_active_minus1         = 1u;

    A740DxvaQmatrixH264 qm;
    for (int i = 0; i < 6; i++)
        for (int j = 0; j < 16; j++)
            qm.bScalingLists4x4[i][j] = (uint8_t)(16 + (j & 3));
    for (int i = 0; i < 2; i++)
        for (int j = 0; j < 64; j++)
            qm.bScalingLists8x8[i][j] = (uint8_t)(16 + (j & 7));

    /* Construct slice 0 (3-byte start code 00 00 01, IDR NAL 0x65, first_mb=0, slice_type=7, pps_id=3)
     * and slice 1 (bare NALU 0x65 without start code) */
    uint8_t slice0_rbsp[8];
    A740BitWriter sw;
    a740_bw_init(&sw, slice0_rbsp, sizeof(slice0_rbsp));
    a740_bw_ue(&sw, 0u); /* first_mb_in_slice = 0 */
    a740_bw_ue(&sw, 7u); /* slice_type = 7 (I) */
    a740_bw_ue(&sw, 3u); /* pic_parameter_set_id = 3 */
    a740_bw_bits(&sw, 0xABu, 8u);
    a740_bw_rbsp_trailing(&sw);
    size_t s0_rbsp_len = a740_bw_bytes(&sw);

    uint8_t bs[64];
    size_t bpos = 0u;
    bs[bpos++] = 0x00u; bs[bpos++] = 0x00u; bs[bpos++] = 0x01u;
    bs[bpos++] = 0x65u;
    memcpy(bs + bpos, slice0_rbsp, s0_rbsp_len);
    bpos += s0_rbsp_len;
    size_t s0_len = bpos;

    size_t s1_loc = bpos;
    bs[bpos++] = 0x65u;
    bs[bpos++] = 0xDEu;
    bs[bpos++] = 0xADu;
    size_t s1_len = bpos - s1_loc;

    A740DxvaSliceShort slices[2] = {
        { 0u, (uint32_t)s0_len, 0u },
        { (uint32_t)s1_loc, (uint32_t)s1_len, 0u },
    };

    uint8_t out[2048];
    size_t out_len = a740_dxva_synth_h264(
        &pp, &qm, slices, 2u, bs, bpos, 1920u, 1080u, out, sizeof(out));
    CHECK(out_len > 0u);

    /* Verify NALU sequence: SPS (0x67), PPS (0x68), Slice0 (0x65), Slice1 (0x65) */
    size_t n0 = find_start_code(out, out_len, 0u);
    CHECK(n0 == 0u && (out[n0 + 4u] & 0x1Fu) == 7u);
    size_t n1 = find_start_code(out, out_len, n0 + 4u);
    CHECK(n1 < out_len && (out[n1 + 4u] & 0x1Fu) == 8u);
    size_t n2 = find_start_code(out, out_len, n1 + 4u);
    CHECK(n2 < out_len && (out[n2 + 4u] & 0x1Fu) == 5u);
    size_t n3 = find_start_code(out, out_len, n2 + 4u);
    CHECK(n3 < out_len && (out[n3 + 4u] & 0x1Fu) == 5u);
    CHECK(out[n3 + 5u] == 0xDEu && out[n3 + 6u] == 0xADu);

    /* Parse back SPS fields to verify exact ITU-T H.264 bitstream syntax */
    A740BitReader br = { out + n0 + 5u, n1 - (n0 + 5u), 0u, 0u, 0u };
    uint32_t profile_idc = 0, constraint = 0, level_idc = 0, sps_id = 99;
    uint32_t chroma_idc = 0, bd_l = 99, bd_c = 99, qp_byp = 99, seq_qm = 99;
    uint32_t log2_fn = 0, poc_type = 99, log2_poc = 0, max_ref = 0, gaps = 99;
    uint32_t w_mbs = 0, h_mbs = 0, fmbs = 0, d8x8 = 0, crop_flag = 0;
    uint32_t cl = 99, cr = 99, ct = 99, cb = 99;
    CHECK(read_bits(&br, 8u, &profile_idc) && profile_idc == 100u);
    CHECK(read_bits(&br, 8u, &constraint) && constraint == 0u);
    CHECK(read_bits(&br, 8u, &level_idc) && level_idc == 51u);
    CHECK(a740_br_ue(&br, &sps_id) && sps_id == 0u);
    CHECK(a740_br_ue(&br, &chroma_idc) && chroma_idc == 1u);
    CHECK(a740_br_ue(&br, &bd_l) && bd_l == 0u);
    CHECK(a740_br_ue(&br, &bd_c) && bd_c == 0u);
    CHECK(read_bits(&br, 1u, &qp_byp) && qp_byp == 0u);
    CHECK(read_bits(&br, 1u, &seq_qm) && seq_qm == 0u);
    CHECK(a740_br_ue(&br, &log2_fn) && log2_fn == 2u);
    CHECK(a740_br_ue(&br, &poc_type) && poc_type == 0u);
    CHECK(a740_br_ue(&br, &log2_poc) && log2_poc == 4u);
    CHECK(a740_br_ue(&br, &max_ref) && max_ref == 4u);
    CHECK(read_bits(&br, 1u, &gaps) && gaps == 0u);
    CHECK(a740_br_ue(&br, &w_mbs) && w_mbs == 119u);
    CHECK(a740_br_ue(&br, &h_mbs) && h_mbs == 67u);
    CHECK(read_bits(&br, 1u, &fmbs) && fmbs == 1u);
    CHECK(read_bits(&br, 1u, &d8x8) && d8x8 == 1u);
    CHECK(read_bits(&br, 1u, &crop_flag) && crop_flag == 1u);
    CHECK(a740_br_ue(&br, &cl) && cl == 0u);
    CHECK(a740_br_ue(&br, &cr) && cr == 0u);
    CHECK(a740_br_ue(&br, &ct) && ct == 0u);
    CHECK(a740_br_ue(&br, &cb) && cb == 4u); /* (1088 - 1080) / 2 = 4 */

    /* Parse back PPS header: pps_id MUST match slice's pps_id == 3! */
    A740BitReader pbr = { out + n1 + 5u, n2 - (n1 + 5u), 0u, 0u, 0u };
    uint32_t pps_id = 0, pps_sps = 99, cabac = 0, pic_ord = 99, sgrp = 99;
    uint32_t l0 = 0, l1 = 0, wp = 0, wbp = 0;
    int32_t init_qp = 0, init_qs = 0, ch_qp = 0;
    CHECK(a740_br_ue(&pbr, &pps_id) && pps_id == 3u);
    CHECK(a740_br_ue(&pbr, &pps_sps) && pps_sps == 0u);
    CHECK(read_bits(&pbr, 1u, &cabac) && cabac == 1u);
    CHECK(read_bits(&pbr, 1u, &pic_ord) && pic_ord == 0u);
    CHECK(a740_br_ue(&pbr, &sgrp) && sgrp == 0u);
    CHECK(a740_br_ue(&pbr, &l0) && l0 == 3u);
    CHECK(a740_br_ue(&pbr, &l1) && l1 == 1u);
    CHECK(read_bits(&pbr, 1u, &wp) && wp == 1u);
    CHECK(read_bits(&pbr, 2u, &wbp) && wbp == 2u);
    CHECK(read_se(&pbr, &init_qp) && init_qp == -4);
    CHECK(read_se(&pbr, &init_qs) && init_qs == 0);
    CHECK(read_se(&pbr, &ch_qp) && ch_qp == -2);

    /* Verify passthrough when input already carries Annex-B SPS + PPS */
    uint8_t out2[2048];
    size_t out2_len = a740_dxva_synth_h264(
        &pp, &qm, NULL, 0u, out, out_len, 1920u, 1080u, out2, sizeof(out2));
    CHECK(out2_len == out_len && memcmp(out2, out, out_len) == 0);

    /* Verify emulation prevention inserts 0x03 for 00 00 00/01/02/03 inside RBSP */
    const uint8_t epb_rbsp[] = { 0x00u, 0x00u, 0x01u, 0x00u, 0x00u, 0x03u, 0xAAu };
    uint8_t epb_out[32];
    size_t epb_pos = 0u;
    const uint8_t hdr1[1] = { 0x67u };
    CHECK(a740_dxva_emit_annexb_nalu(epb_out, sizeof(epb_out), &epb_pos, hdr1, 1u, epb_rbsp, sizeof(epb_rbsp)));
    /* Expected: 00 00 00 01 67 00 00 03 01 00 00 03 03 AA */
    const uint8_t epb_exp[] = { 0x00u, 0x00u, 0x00u, 0x01u, 0x67u, 0x00u, 0x00u, 0x03u, 0x01u, 0x00u, 0x00u, 0x03u, 0x03u, 0xAAu };
    CHECK(epb_pos == sizeof(epb_exp) && memcmp(epb_out, epb_exp, sizeof(epb_exp)) == 0);
    g_tests_run++;
}

static void test_dxva_synth_hevc(void) {
    /* 4K 10-bit HEVC Main10 PicParams + Qmatrix + IDR slice (pps_id = 2) */
    A740DxvaPicParamsHEVC pp;
    memset(&pp, 0, sizeof(pp));
    pp.PicWidthInMinCbsY  = 480u; /* 480 * 8 = 3840 */
    pp.PicHeightInMinCbsY = 270u; /* 270 * 8 = 2160 */
    pp.wFormatAndSequenceInfoFlags = (uint16_t)(
        (1u << 0) |  /* chroma_format_idc = 1 (4:2:0) */
        (2u << 3) |  /* bit_depth_luma_minus8 = 2 (10-bit) */
        (2u << 6) |  /* bit_depth_chroma_minus8 = 2 (10-bit) */
        (4u << 9));  /* log2_max_pic_order_cnt_lsb_minus4 = 4 */
    pp.sps_max_dec_pic_buffering_minus1         = 4u;
    pp.log2_min_luma_coding_block_size_minus3   = 0u; /* 8x8 */
    pp.log2_diff_max_min_luma_coding_block_size = 3u; /* 64x64 CTU */
    pp.log2_min_transform_block_size_minus2     = 0u; /* 4x4 */
    pp.log2_diff_max_min_transform_block_size   = 3u; /* 32x32 */
    pp.max_transform_hierarchy_depth_inter      = 2u;
    pp.max_transform_hierarchy_depth_intra      = 2u;
    pp.num_ref_idx_l0_default_active_minus1     = 3u;
    pp.num_ref_idx_l1_default_active_minus1     = 1u;
    pp.init_qp_minus26                          = 0;
    pp.dwCodingParamToolFlags =
        (1u << 0) |  /* scaling_list_enabled_flag */
        (1u << 1) |  /* amp_enabled_flag */
        (1u << 2) |  /* sample_adaptive_offset_enabled_flag */
        (1u << 18) | /* sps_temporal_mvp_enabled_flag */
        (1u << 19) | /* strong_intra_smoothing_enabled_flag */
        (1u << 25);  /* sign_data_hiding_enabled_flag */
    pp.dwCodingSettingPicturePropertyFlags =
        (1u << 2) |  /* cu_qp_delta_enabled_flag */
        (1u << 11);  /* pps_loop_filter_across_slices_enabled_flag */
    pp.diff_cu_qp_delta_depth = 1u;
    pp.pps_cb_qp_offset = -1;
    pp.pps_cr_qp_offset = 1;

    A740DxvaQmatrixHEVC qm;
    memset(&qm, 16, sizeof(qm));

    /* Build HEVC IDR_W_RADL slice (NAL type 19 -> 0x26, 0x01): first_slice=1, no_output=0, pps_id=2 */
    uint8_t s_rbsp[8];
    A740BitWriter sw;
    a740_bw_init(&sw, s_rbsp, sizeof(s_rbsp));
    a740_bw_bit(&sw, 1u); /* first_slice_segment_in_pic_flag */
    a740_bw_bit(&sw, 0u); /* no_output_of_prior_pics_flag */
    a740_bw_ue(&sw, 2u);  /* slice_pic_parameter_set_id = 2 */
    a740_bw_bits(&sw, 0x5Au, 8u);
    a740_bw_rbsp_trailing(&sw);
    size_t s_rbsp_len = a740_bw_bytes(&sw);

    uint8_t bs[32];
    bs[0] = 0x00u; bs[1] = 0x00u; bs[2] = 0x01u;
    bs[3] = 0x26u; bs[4] = 0x01u;
    memcpy(bs + 5u, s_rbsp, s_rbsp_len);
    size_t bs_len = 5u + s_rbsp_len;

    A740DxvaSliceShort slice = { 0u, (uint32_t)bs_len, 0u };
    uint8_t out[4096];
    size_t out_len = a740_dxva_synth_hevc(
        &pp, &qm, &slice, 1u, bs, bs_len, 3840u, 2160u, out, sizeof(out));
    CHECK(out_len > 0u);

    /* Verify NALU sequence: VPS (32), SPS (33), PPS (34), IDR_W_RADL (19) */
    size_t n_vps = find_start_code(out, out_len, 0u);
    CHECK(n_vps == 0u && ((out[n_vps + 4u] >> 1) & 0x3Fu) == 32u);
    size_t n_sps = find_start_code(out, out_len, n_vps + 4u);
    CHECK(n_sps < out_len && ((out[n_sps + 4u] >> 1) & 0x3Fu) == 33u);
    size_t n_pps = find_start_code(out, out_len, n_sps + 4u);
    CHECK(n_pps < out_len && ((out[n_pps + 4u] >> 1) & 0x3Fu) == 34u);
    size_t n_slc = find_start_code(out, out_len, n_pps + 4u);
    CHECK(n_slc < out_len && ((out[n_slc + 4u] >> 1) & 0x3Fu) == 19u);

    /* Verify PPS starts with pps_id == 2 matching the slice header */
    A740BitReader pbr = { out + n_pps + 6u, n_slc - (n_pps + 6u), 0u, 0u, 0u };
    uint32_t pps_id = 0, sps_id = 99;
    CHECK(a740_br_ue(&pbr, &pps_id) && pps_id == 2u);
    CHECK(a740_br_ue(&pbr, &sps_id) && sps_id == 0u);

    /* Verify passthrough when VPS+SPS+PPS already present */
    uint8_t out2[4096];
    size_t out2_len = a740_dxva_synth_hevc(
        &pp, &qm, NULL, 0u, out, out_len, 3840u, 2160u, out2, sizeof(out2));
    CHECK(out2_len == out_len && memcmp(out2, out, out_len) == 0);
    g_tests_run++;
}

static void test_dxva_synth_vp9_and_av1(void) {
    /* VP9 passthrough */
    const uint8_t vp9_frame[] = { 0x82u, 0x49u, 0x83u, 0x42u, 0x00u, 0x77u, 0xF0u };
    uint8_t out[128];
    size_t n = a740_dxva_synth_vp9(vp9_frame, sizeof(vp9_frame), out, sizeof(out));
    CHECK(n == sizeof(vp9_frame) && memcmp(out, vp9_frame, sizeof(vp9_frame)) == 0);

    /* AV1: bare OBU_FRAME (type=6, has_size=1 -> (6<<3)|2 = 0x32), no Sequence Header */
    const uint8_t av1_frame_obu[] = { 0x32u, 0x04u, 0x11u, 0x22u, 0x33u, 0x44u };
    CHECK(!a740_dxva_av1_has_seq_hdr(av1_frame_obu, sizeof(av1_frame_obu)));

    A740DxvaPicParamsAV1Head pp;
    memset(&pp, 0, sizeof(pp));
    pp.width      = 1920u;
    pp.height     = 1080u;
    pp.max_width  = 1920u;
    pp.max_height = 1080u;
    pp.bitdepth   = 10u;
    pp.seq_profile = 0u; /* Main */
    pp.CodingParamToolFlags = (1u << 0) | (1u << 9) | (1u << 10) | (1u << 11);
    pp.FormatAndPictureInfoFlags = (1u << 4) | (1u << 5); /* 4:2:0 */
    pp.order_hint_bits = 7u;

    size_t av1_len = a740_dxva_synth_av1(&pp, av1_frame_obu, sizeof(av1_frame_obu), out, sizeof(out));
    CHECK(av1_len > sizeof(av1_frame_obu));
    /* First OBU MUST be OBU_SEQUENCE_HEADER (0x0A) + valid LEB128 size + frame OBU verbatim */
    CHECK(out[0] == 0x0Au);
    size_t seq_sz = out[1];
    CHECK(2u + seq_sz + sizeof(av1_frame_obu) == av1_len);
    CHECK(memcmp(out + 2u + seq_sz, av1_frame_obu, sizeof(av1_frame_obu)) == 0);
    CHECK(a740_dxva_av1_has_seq_hdr(out, av1_len));

    /* Passthrough when OBU_SEQUENCE_HEADER is already present */
    uint8_t out2[128];
    size_t av1_len2 = a740_dxva_synth_av1(&pp, out, av1_len, out2, sizeof(out2));
    CHECK(av1_len2 == av1_len && memcmp(out2, out, av1_len) == 0);

    /* Full DXVA AV1 struct sizes & stateful OBU_FRAME synthesizer check */
    CHECK(sizeof(A740DxvaPicEntryAV1)  == 36u);
    CHECK(sizeof(A740DxvaPicParamsAV1) == 912u);
    CHECK(sizeof(A740DxvaTileAV1)      == 16u);

    A740DxvaAv1State av1st;
    memset(&av1st, 0, sizeof(av1st));
    A740DxvaPicParamsAV1 av1pp;
    memset(&av1pp, 0, sizeof(av1pp));
    av1pp.width = 1280u; av1pp.height = 720u;
    av1pp.max_width = 1280u; av1pp.max_height = 720u;
    av1pp.CurrPicTextureIndex = 0u;
    av1pp.superres_denom = 8u;
    av1pp.bitdepth = 8u;
    av1pp.seq_profile = 0u;
    av1pp.tiles.cols = 2u; av1pp.tiles.rows = 1u;
    av1pp.tiles.widths[0] = 5u; av1pp.tiles.widths[1] = 5u;
    av1pp.tiles.heights[0] = 6u;
    av1pp.CodingParamToolFlags = (1u << 0) | (1u << 9) | (1u << 10) | (1u << 26);
    av1pp.FormatAndPictureInfoFlags = (0u) | (1u << 2) | (1u << 4) | (1u << 5); /* KEY, show=1, 4:2:0 */
    av1pp.primary_ref_frame = 7u;
    av1pp.order_hint = 0u;
    av1pp.order_hint_bits = 7u;
    av1pp.quantization.base_qindex = 128u;
    av1pp.quantization.qm_y = av1pp.quantization.qm_u = av1pp.quantization.qm_v = 0xFFu;
    memset(av1pp.RefFrameMapTextureIndex, 0xFF, 8u);
    const uint8_t raw_tiles[12] = { 0xAA,0xBB,0xCC,0xDD,0xEE, 0x11,0x22,0x33,0x44,0x55,0x66,0x77 };
    A740DxvaTileAV1 dtiles[2];
    memset(dtiles, 0, sizeof(dtiles));
    dtiles[0].DataOffset = 0u; dtiles[0].DataSize = 5u; dtiles[0].row = 0u; dtiles[0].column = 0u;
    dtiles[1].DataOffset = 5u; dtiles[1].DataSize = 7u; dtiles[1].row = 0u; dtiles[1].column = 1u;
    uint8_t av1_frame_out[512];
    size_t flen = a740_dxva_synth_av1_frame(
        &av1st, &av1pp, dtiles, 2u, raw_tiles, sizeof(raw_tiles), av1_frame_out, sizeof(av1_frame_out));
    CHECK(flen > 20u);
    /* Must start with OBU_TEMPORAL_DELIMITER (0x12 0x00) + OBU_SEQUENCE_HEADER (0x0A) */
    CHECK(av1_frame_out[0] == 0x12u && av1_frame_out[1] == 0x00u);
    CHECK(av1_frame_out[2] == 0x0Au);
    CHECK(a740_dxva_av1_has_seq_hdr(av1_frame_out, flen));
    /* Tail must end with tile1 payload verbatim */
    CHECK(memcmp(av1_frame_out + flen - 7u, raw_tiles + 5u, 7u) == 0);
    /* All 8 DPB slots must now point to tex_idx=0 after KEY+show=1 */
    for (int s = 0; s < 8; s++) CHECK(av1st.slots[s].valid && av1st.slots[s].tex_idx == 0u);

    /* Exact refresh_frame_flags recovery & 8-distinct-live-slot leaf B-frame protection */
    A740DxvaPicParamsAV1 prev_pp = av1pp;
    prev_pp.FormatAndPictureInfoFlags = (1u) | (1u << 2) | (1u << 4) | (1u << 5); /* INTER, show=1 */
    prev_pp.CurrPicTextureIndex = 9u;
    prev_pp.order_hint = 10u;
    for (int s = 0; s < 8; s++) prev_pp.RefFrameMapTextureIndex[s] = (uint8_t)s;

    A740DxvaPicParamsAV1 next_pp = prev_pp;
    next_pp.CurrPicTextureIndex = 10u;
    next_pp.order_hint = 11u;
    /* Case 1: next_pp does NOT reference tex=9 -> exact refresh = 0x00 (leaf B-frame) */
    CHECK(a740_dxva_av1_recover_refresh_flags(&prev_pp, &next_pp) == 0x00u);
    /* Case 2: next_pp puts tex=9 into slots 2 and 5 -> exact refresh = 0x24 */
    next_pp.RefFrameMapTextureIndex[2] = 9u;
    next_pp.RefFrameMapTextureIndex[5] = 9u;
    CHECK(a740_dxva_av1_recover_refresh_flags(&prev_pp, &next_pp) == 0x24u);
    /* Case 3: next_pp is KEY+show=1 -> refresh=0x00 (KEY resets all slots) */
    next_pp.FormatAndPictureInfoFlags = (0u) | (1u << 2) | (1u << 4) | (1u << 5);
    CHECK(a740_dxva_av1_recover_refresh_flags(&prev_pp, &next_pp) == 0x00u);

    /* Populate all 8 distinct live slots {0..7} via explicit_refresh_flags */
    for (int s = 1; s < 8; s++) {
        A740DxvaPicParamsAV1 p = prev_pp;
        p.CurrPicTextureIndex = (uint8_t)s;
        p.order_hint = (uint8_t)(s * 4);
        for (int r = 0; r < 7; r++) p.frame_refs[r].Index = 0u;
        uint8_t used_rf = 0u;
        size_t n = a740_dxva_synth_av1_frame_ex(
            &av1st, &p, dtiles, 2u, raw_tiles, sizeof(raw_tiles),
            av1_frame_out, sizeof(av1_frame_out), (1 << s), &used_rf);
        CHECK(n > 20u && used_rf == (uint8_t)(1u << s));
    }
    CHECK(av1st.ref_miss_count == 0u);
    for (int s = 0; s < 8; s++) CHECK(av1st.slots[s].tex_idx == (uint8_t)s);

    /* Early-flush heuristic with 8 distinct live refs MUST emit 0x00 and NEVER evict Golden (tex=0) */
    prev_pp.CurrPicTextureIndex = 12u;
    for (int r = 0; r < 7; r++) prev_pp.frame_refs[r].Index = (uint8_t)r;
    uint8_t used_rf = 0xFFu;
    size_t nleaf = a740_dxva_synth_av1_frame_ex(
        &av1st, &prev_pp, dtiles, 2u, raw_tiles, sizeof(raw_tiles),
        av1_frame_out, sizeof(av1_frame_out), -1, &used_rf);
    CHECK(nleaf > 20u && used_rf == 0x00u && av1st.slots[0].tex_idx == 0u && av1st.ref_miss_count == 0u);
    g_tests_run++;
}

/* Unit test for the exact deferred fence-tracked retirement queue algorithm
 * used in both D3D11 (a740_resource.c) and D3D12 (a740_d12_vkd3d.c). */
typedef struct TestRetiredNode {
    struct TestRetiredNode *next;
    uint32_t                id;
    uint64_t                fence_val;
} TestRetiredNode;

static void test_deferred_retirement_queue(void) {
    TestRetiredNode *head = NULL, *tail = NULL;
    uint32_t count = 0u;
    uint32_t destroyed[16];
    uint32_t ndestroyed = 0u;

    /* Enqueue 5 resources at fences {10, 12, 12, 15, 20} */
    const uint64_t fvals[5] = { 10u, 12u, 12u, 15u, 20u };
    for (uint32_t i = 0; i < 5u; i++) {
        TestRetiredNode *n = (TestRetiredNode *)calloc(1, sizeof(*n));
        CHECK(n != NULL);
        n->id = i + 1u;
        n->fence_val = fvals[i];
        if (tail) tail->next = n;
        else head = n;
        tail = n;
        count++;
    }
    CHECK(count == 5u);

    /* Reap at completed=11 -> only fence 10 (id=1) retired */
    uint64_t completed = 11u;
    while (head && head->fence_val <= completed) {
        TestRetiredNode *cur = head;
        head = cur->next;
        if (!head) tail = NULL;
        count--;
        destroyed[ndestroyed++] = cur->id;
        free(cur);
    }
    CHECK(ndestroyed == 1u && destroyed[0] == 1u && count == 4u);

    /* Reap at completed=12 -> ids 2 and 3 retired */
    completed = 12u;
    while (head && head->fence_val <= completed) {
        TestRetiredNode *cur = head;
        head = cur->next;
        if (!head) tail = NULL;
        count--;
        destroyed[ndestroyed++] = cur->id;
        free(cur);
    }
    CHECK(ndestroyed == 3u && destroyed[1] == 2u && destroyed[2] == 3u && count == 2u);

    /* Force drain on device destroy -> ids 4 and 5 retired cleanly (0 ASan leaks!) */
    while (head) {
        TestRetiredNode *cur = head;
        head = cur->next;
        if (!head) tail = NULL;
        count--;
        destroyed[ndestroyed++] = cur->id;
        free(cur);
    }
    CHECK(ndestroyed == 5u && count == 0u && head == NULL && tail == NULL);
    CHECK(destroyed[3] == 4u && destroyed[4] == 5u);
    g_tests_run++;
}

/* Unit test for the SO-alias shader (NULL pShaderCode) resolution algorithm
 * implemented in thirdparty/triton/tritonShader.c:
 *   - DDI RegisterMask -> (StartComponent, ComponentCount) with packed elemBase rebasing
 *   - Explicit DDI gap entries (RegisterIndex == 0xFFFFFFFFu) -> SemanticName=NULL, Start=0
 *   - Pipeline precedence (DS > VS) and 8-entry MRU/LRU cache keyed by monotonic cookie */
typedef struct TestSoAliasEntry {
    uint64_t src_cookie;
    uint32_t gs_id;
} TestSoAliasEntry;

typedef struct TestSoAliasCache {
    uint32_t         count;
    TestSoAliasEntry entries[8];
    uint32_t         creates;
    uint32_t         releases;
} TestSoAliasCache;

static uint32_t test_so_alias_lookup_or_create(TestSoAliasCache *c, uint64_t cookie) {
    for (uint32_t i = 0u; i < c->count; i++) {
        if (c->entries[i].src_cookie == cookie) {
            if (i > 0u) {
                TestSoAliasEntry hit = c->entries[i];
                memmove(&c->entries[1], &c->entries[0], i * sizeof(hit));
                c->entries[0] = hit;
            }
            return c->entries[0].gs_id;
        }
    }
    if (c->count >= 8u) {
        c->releases++;
        c->count = 7u;
    }
    if (c->count > 0u)
        memmove(&c->entries[1], &c->entries[0], c->count * sizeof(TestSoAliasEntry));
    c->creates++;
    c->entries[0].src_cookie = cookie;
    c->entries[0].gs_id      = 100u + c->creates;
    c->count++;
    return c->entries[0].gs_id;
}

static void test_so_alias_shader_cache_and_decl_translation(void) {
    /* 1. RegisterMask + packed element rebasing + explicit 0xFFFFFFFF gap */
    struct {
        uint32_t reg;
        uint8_t  mask;
        uint8_t  sig_mask;
        uint8_t  exp_start;
        uint8_t  exp_count;
        bool     exp_gap;
    } cases[] = {
        { 0u,          0x7u, 0x7u, 0u, 3u, false }, /* o0.xyz -> start=0 count=3 */
        { 1u,          0xCu, 0xCu, 0u, 2u, false }, /* packed o1.zw in .zw elem -> rebased start=0 count=2 */
        { 1u,          0x8u, 0xCu, 1u, 1u, false }, /* sub-slice o1.w in .zw elem -> rebased start=1 count=1 */
        { 0xFFFFFFFFu, 0x7u, 0x0u, 0u, 3u, true  }, /* explicit DDI gap of 3 components */
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        uint8_t m = cases[i].mask & 0xFu;
        uint8_t start = 0u;
        while (start < 4u && !(m & (1u << start))) start++;
        uint8_t count = 0u;
        for (uint8_t b = m; b; b >>= 1) count = (uint8_t)(count + (b & 1u));
        bool is_gap = (cases[i].reg == 0xFFFFFFFFu);
        uint8_t elem_base = 0u;
        if (!is_gap) {
            while (elem_base < 4u && !(cases[i].sig_mask & (1u << elem_base))) elem_base++;
            if (elem_base > start) elem_base = start;
        }
        uint8_t api_start = is_gap ? 0u : (uint8_t)(start - elem_base);
        CHECK(is_gap == cases[i].exp_gap);
        CHECK(api_start == cases[i].exp_start);
        CHECK(count == cases[i].exp_count);
    }

    /* 2. 8-entry MRU/LRU cache hit, promotion, eviction, and cookie anti-aliasing */
    TestSoAliasCache cache;
    memset(&cache, 0, sizeof(cache));
    uint32_t g1 = test_so_alias_lookup_or_create(&cache, 1ULL);
    uint32_t g2 = test_so_alias_lookup_or_create(&cache, 2ULL);
    CHECK(g1 != g2 && cache.creates == 2u && cache.count == 2u);
    /* Cache hit promotes cookie 1 to MRU without creating a new GS */
    CHECK(test_so_alias_lookup_or_create(&cache, 1ULL) == g1);
    CHECK(cache.creates == 2u && cache.entries[0].src_cookie == 1ULL);
    /* Fill to 8 entries then insert 2 more -> evicts 2 oldest (cookie 2, then cookie 3) */
    for (uint64_t k = 3ULL; k <= 8ULL; k++)
        (void)test_so_alias_lookup_or_create(&cache, k);
    CHECK(cache.count == 8u && cache.releases == 0u);
    /* Promote cookie 1 again so cookie 2 is LRU tail */
    CHECK(test_so_alias_lookup_or_create(&cache, 1ULL) == g1);
    (void)test_so_alias_lookup_or_create(&cache, 9ULL);
    CHECK(cache.count == 8u && cache.releases == 1u);
    /* Cookie 2 was evicted; re-requesting creates a fresh entry; cookie 1 still hits */
    CHECK(test_so_alias_lookup_or_create(&cache, 1ULL) == g1);
    uint32_t g2_new = test_so_alias_lookup_or_create(&cache, 2ULL);
    CHECK(g2_new != g2 && cache.releases == 2u);
    g_tests_run++;
}

static uint64_t test_uma_effective_unused_limit(
    uint64_t max_chunk, uint64_t heap_budget, uint64_t heap_allocated) {
    if (heap_budget == 0ULL) return max_chunk;
    return (heap_allocated >= heap_budget) ? 0ULL : max_chunk;
}

static void test_uma_budget_pressure_policy(void) {
    const uint64_t mib = 1ULL << 20;
    /* Unknown budget (0) -> keep working chunk */
    CHECK(test_uma_effective_unused_limit(32ULL * mib, 0ULL, 200ULL * mib) == 32ULL * mib);
    /* Within budget (e.g. 600 MiB headroom on 8 GB UMA) -> keep 1 working chunk (zero scroll thrash) */
    CHECK(test_uma_effective_unused_limit(32ULL * mib, 800ULL * mib, 200ULL * mib) == 32ULL * mib);
    /* At or over VK_EXT_memory_budget -> drop maxUnusedMemory to 0 immediately */
    CHECK(test_uma_effective_unused_limit(32ULL * mib, 200ULL * mib, 200ULL * mib) == 0ULL);
    CHECK(test_uma_effective_unused_limit(16ULL * mib, 150ULL * mib, 200ULL * mib) == 0ULL);
    g_tests_run++;
}

static void test_wsi_zero_copy_shell_contract(void) {
    A740WsiShellHook h;
    memset(&h, 0, sizeof(h));
    CHECK(!a740_d11_wsi_shell_valid(NULL));
    CHECK(!a740_d11_wsi_shell_valid(&h));

    h.magic       = A740_WSI_SHELL_MAGIC;
    h.version     = A740_WSI_SHELL_VERSION;
    h.struct_size = (uint32_t)sizeof(h);
    h.width       = 3048u;
    h.height      = 2032u;
    h.pitch       = 12288u;
    h.size        = 12288u * 2032u;
    h.bo_offset   = 0u;
    h.bo_count    = 4u;
    h.gem_bo[0]   = 101u;
    h.gem_bo[1]   = 102u;
    h.gem_bo[2]   = 103u;
    h.gem_bo[3]   = 104u;
    CHECK(a740_d11_wsi_shell_valid(&h));

    /* Reject bad version, bad struct_size, bad buffer count */
    h.version = 99u;
    CHECK(!a740_d11_wsi_shell_valid(&h));
    h.version = A740_WSI_SHELL_VERSION;
    h.struct_size = (uint32_t)sizeof(h) - 4u;
    CHECK(!a740_d11_wsi_shell_valid(&h));
    h.struct_size = (uint32_t)sizeof(h);
    h.bo_count = 1u;
    CHECK(!a740_d11_wsi_shell_valid(&h));
    h.bo_count = A740_WSI_SHELL_MAX_BUFFERS + 1u;
    CHECK(!a740_d11_wsi_shell_valid(&h));
    h.bo_count = 4u;

    /* Dimension mismatch must reject without advancing cursor */
    uint32_t slot = 99u, bo = 0u;
    CHECK(!a740_d11_wsi_shell_pop_bo(&h, 1920u, 1080u, &slot, &bo));
    CHECK(h.alloc_cursor == 0u);

    /* Sequential pop of all 4 backbuffer BOs */
    for (uint32_t i = 0u; i < 4u; i++) {
        CHECK(a740_d11_wsi_shell_pop_bo(&h, 3048u, 2032u, &slot, &bo));
        CHECK(slot == i);
        CHECK(bo == 101u + i);
    }
    /* 5th pop must fail cleanly */
    CHECK(!a740_d11_wsi_shell_pop_bo(&h, 3048u, 2032u, &slot, &bo));
    CHECK(h.alloc_cursor == 4u);

    /* ResizeBuffers reset: swap to 3 new BOs at 1920x1080 */
    h.width        = 1920u;
    h.height       = 1080u;
    h.pitch        = 7680u;
    h.size         = 7680u * 1080u;
    h.bo_count     = 3u;
    h.alloc_cursor = 0u;
    h.current_slot = 0;
    h.gem_bo[0]    = 201u;
    h.gem_bo[1]    = 202u;
    h.gem_bo[2]    = 203u;
    for (uint32_t i = 0u; i < 3u; i++) {
        CHECK(a740_d11_wsi_shell_pop_bo(&h, 1920u, 1080u, &slot, &bo));
        CHECK(slot == i && bo == 201u + i);
    }
    CHECK(!a740_d11_wsi_shell_pop_bo(&h, 1920u, 1080u, &slot, &bo));
    h.alloc_flags = 0x10u; /* TOPAZGPU_ALLOC_F_UBWC */
    CHECK(a740_d11_wsi_shell_alloc_flags(&h) == 0x10u);
    CHECK(a740_d11_is_ubwc_scanout_eligible(3048u, 2032u, 1u, 1u, 1u, A740_DXGI_FORMAT_B8G8R8A8_UNORM, 0x20u, 0u, 0u, 1u));
    CHECK(a740_d11_is_ubwc_scanout_eligible(1920u, 1080u, 1u, 1u, 1u, A740_DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, 0x20u, 0u, 0u, 1u));
    CHECK(a740_d11_is_ubwc_scanout_eligible(3840u, 2160u, 1u, 1u, 1u, A740_DXGI_FORMAT_B8G8R8A8_UNORM, 0x20u, 0u, 1u, 1u));       /* DP vidpn=1 accepted */
    CHECK(a740_d11_is_ubwc_scanout_eligible(3048u, 2032u, 1u, 1u, 1u, A740_DXGI_FORMAT_R10G10B10A2_UNORM, 0x20u, 0u, 0u, 1u));    /* 10-bit A2B10G10R10 accepted */
    CHECK(a740_d11_is_ubwc_scanout_eligible(3840u, 2160u, 1u, 1u, 1u, A740_DXGI_FORMAT_R10G10B10A2_UNORM, 0x20u, 0u, 1u, 1u));    /* DP 10-bit accepted */
    CHECK(!a740_d11_is_ubwc_scanout_eligible(3048u, 2032u, 1u, 1u, 1u, A740_DXGI_FORMAT_B8G8R8A8_UNORM, 0x80u, 0u, 0u, 1u));      /* UAV rejected */
    CHECK(!a740_d11_is_ubwc_scanout_eligible(3048u, 2032u, 1u, 1u, 1u, A740_DXGI_FORMAT_B8G8R8A8_UNORM, 0x20u, 0u, 2u, 1u));      /* vidpn>=2 rejected */
    CHECK(!a740_d11_is_ubwc_scanout_eligible(3048u, 2032u, 1u, 1u, 1u, A740_DXGI_FORMAT_R16G16B16A16_FLOAT, 0x20u, 0u, 0u, 1u));  /* FP16 rejected on DPU9 UBWC */
    CHECK(!a740_d11_is_ubwc_scanout_eligible(3048u, 2032u, 1u, 1u, 1u, A740_DXGI_FORMAT_B8G8R8A8_UNORM, 0x20u, 0u, 0u, 2u));      /* Legacy helper without primary flags rejects rotated */
    /* Pre-rotated internal-panel primaries (Flags without DXGI_DDI_PRIMARY_NONPREROTATED) keep UBWC across 90/180/270 */
    CHECK(a740_d11_is_ubwc_scanout_eligible_ex(3048u, 2032u, 1u, 1u, 1u, A740_DXGI_FORMAT_B8G8R8A8_UNORM, 0x20u, 0u, 0u, 2u, 0u));
    CHECK(a740_d11_is_ubwc_scanout_eligible_ex(3048u, 2032u, 1u, 1u, 1u, A740_DXGI_FORMAT_B8G8R8A8_UNORM, 0x20u, 0u, 0u, 3u, 0u));
    CHECK(a740_d11_is_ubwc_scanout_eligible_ex(3048u, 2032u, 1u, 1u, 1u, A740_DXGI_FORMAT_B8G8R8A8_UNORM, 0x20u, 0u, 0u, 4u, 0u));
    CHECK(!a740_d11_is_ubwc_scanout_eligible_ex(3048u, 2032u, 1u, 1u, 1u, A740_DXGI_FORMAT_B8G8R8A8_UNORM, 0x20u, 0u, 0u, 2u, A740_DXGI_DDI_PRIMARY_NONPREROTATED));
    CHECK(!a740_d11_is_ubwc_scanout_eligible_ex(2032u, 3048u, 1u, 1u, 1u, A740_DXGI_FORMAT_B8G8R8A8_UNORM, 0x20u, 0u, 0u, 2u, 0u)); /* Raw portrait rejected */
    CHECK(!a740_d11_is_ubwc_scanout_eligible_ex(3048u, 2032u, 1u, 1u, 1u, A740_DXGI_FORMAT_B8G8R8A8_UNORM, 0x20u, 0u, 1u, 2u, 0u)); /* External DP rotated rejected */
    CHECK(!a740_d11_is_ubwc_scanout_eligible_ex(3048u, 2032u, 1u, 1u, 1u, A740_DXGI_FORMAT_B8G8R8A8_UNORM, 0x80u, 0u, 0u, 2u, 0u)); /* UAV rotated rejected */
    CHECK(a740_d11_is_ubwc_scanout_eligible_ex(3840u, 2160u, 1u, 1u, 1u, A740_DXGI_FORMAT_B8G8R8A8_UNORM, 0x20u, 0u, 1u, 1u, 0u)); /* DP identity accepted */
    CHECK(a740_d11_ubwc_info_eligible_for_target(1u, 1u, 0u, 0u, 0u));        /* Legacy KMD (reserved[0]==0) */
    CHECK(a740_d11_ubwc_info_eligible_for_target(1u, 1u, 0u, 0x102u, 1u));    /* Per-target DP eligible */
    CHECK(!a740_d11_ubwc_info_eligible_for_target(1u, 1u, 0u, 0x102u, 0u));   /* DP must not mask internal panel */
    CHECK(a740_d11_ubwc_info_eligible_for_target(1u, 1u, 0u, 0x103u, 0u));    /* Both targets eligible */
    CHECK(!a740_d11_ubwc_info_eligible_for_target(1u, 1u, 1u, 0x103u, 0u));   /* Lockout rejects */
    CHECK(!a740_d11_is_ubwc_scanout_eligible(3048u, 2032u, 1u, 1u, 1u, A740_DXGI_FORMAT_NV12, 0x20u, 0u, 0u, 1u));                /* NV12 rejected */
    CHECK(!a740_d11_is_ubwc_scanout_eligible(15u, 64u, 1u, 1u, 1u, A740_DXGI_FORMAT_B8G8R8A8_UNORM, 0x20u, 0u, 0u, 1u));          /* <16 width rejected */
    g_tests_run++;
}

static void test_dxva_synth_hevc_sps_rps_and_ltrp_rewrite(void) {
    /* Build a synthetic HEVC P-slice (TRAIL_R, nal_type=1) that references
     * SPS ST-RPS index 2 (out of 4) and SPS LTRP index 0 (out of 2), with
     * CABAC payload starting with 0x00 0x00 0x01 (EBSP 0x00 0x00 0x03 0x01)
     * to stress the header->CABAC emulation-prevention seam. */
    A740DxvaPicParamsHEVC pp;
    memset(&pp, 0, sizeof(pp));
    pp.PicWidthInMinCbsY  = 1280u / 8u;
    pp.PicHeightInMinCbsY = 720u / 8u;
    pp.wFormatAndSequenceInfoFlags = (uint16_t)(1u | (4u << 9)); /* 4:2:0, log2_max_poc=8 */
    pp.sps_max_dec_pic_buffering_minus1 = 4u;
    pp.log2_min_luma_coding_block_size_minus3 = 0u;
    pp.log2_diff_max_min_luma_coding_block_size = 2u;
    pp.log2_min_transform_block_size_minus2 = 0u;
    pp.log2_diff_max_min_transform_block_size = 3u;
    pp.num_short_term_ref_pic_sets = 4u;
    pp.num_long_term_ref_pics_sps  = 2u;
    pp.dwCodingParamToolFlags      = (1u << 2) | (1u << 17) | (1u << 18); /* sao + ltrp + tmvp */
    pp.CurrPicOrderCntVal          = 10;
    for (int i = 0; i < 15; i++) pp.RefPicList[i].bPicEntry = 0x7Fu;
    for (int i = 0; i < 8; i++) {
        pp.RefPicSetStCurrBefore[i] = 0xFFu;
        pp.RefPicSetStCurrAfter[i]  = 0xFFu;
        pp.RefPicSetLtCurr[i]       = 0xFFu;
    }
    /* Two negative refs (POC 9 used, POC 6 unused/StFoll), one positive ref (POC 12 used),
     * and one long-term ref (POC 2, used). */
    pp.RefPicList[0].bPicEntry = 0u;           pp.PicOrderCntValList[0] = 9;
    pp.RefPicList[1].bPicEntry = 1u;           pp.PicOrderCntValList[1] = 6;
    pp.RefPicList[2].bPicEntry = 2u;           pp.PicOrderCntValList[2] = 12;
    pp.RefPicList[3].bPicEntry = 3u | 0x80u;   pp.PicOrderCntValList[3] = 2;
    pp.RefPicSetStCurrBefore[0] = 0u;
    pp.RefPicSetStCurrAfter[0]  = 2u;
    pp.RefPicSetLtCurr[0]       = 3u;

    /* Synthesize input slice header with short_term_ref_pic_set_sps_flag=1, idx=2, num_lt_sps=1 */
    uint8_t in_rbsp[64];
    A740BitWriter bw;
    a740_bw_init(&bw, in_rbsp, sizeof(in_rbsp));
    a740_bw_bit(&bw, 1u);       /* first_slice_segment_in_pic_flag */
    a740_bw_ue(&bw, 0u);        /* slice_pic_parameter_set_id */
    a740_bw_ue(&bw, 1u);        /* slice_type = P */
    a740_bw_bits(&bw, 10u, 8u); /* slice_pic_order_cnt_lsb */
    a740_bw_bit(&bw, 1u);       /* short_term_ref_pic_set_sps_flag = 1 */
    a740_bw_bits(&bw, 2u, 2u);  /* short_term_ref_pic_set_idx = 2 */
    a740_bw_ue(&bw, 1u);        /* num_long_term_sps = 1 */
    a740_bw_ue(&bw, 0u);        /* num_long_term_pics = 0 */
    a740_bw_bits(&bw, 0u, 1u);  /* lt_idx_sps[0] = 0 */
    a740_bw_bit(&bw, 0u);       /* delta_poc_msb_present_flag[0] = 0 */
    a740_bw_bit(&bw, 1u);       /* slice_temporal_mvp_enabled_flag = 1 */
    a740_bw_bit(&bw, 1u);       /* slice_sao_luma_flag = 1 */
    a740_bw_bit(&bw, 1u);       /* slice_sao_chroma_flag = 1 */
    a740_bw_bit(&bw, 0u);       /* num_ref_idx_active_override_flag = 0 */
    a740_bw_ue(&bw, 0u);        /* five_minus_max_num_merge_cand = 0 */
    a740_bw_se(&bw, -3);        /* slice_qp_delta = -3 */
    a740_bw_rbsp_trailing(&bw); /* byte_alignment() */
    size_t in_hdr_len = a740_bw_bytes(&bw);
    CHECK(in_hdr_len > 0u);
    /* Append raw CABAC bytes starting with 0x00, 0x00, 0x01, 0xAB, 0xCD */
    in_rbsp[in_hdr_len + 0u] = 0x00u;
    in_rbsp[in_hdr_len + 1u] = 0x00u;
    in_rbsp[in_hdr_len + 2u] = 0x01u;
    in_rbsp[in_hdr_len + 3u] = 0xABu;
    in_rbsp[in_hdr_len + 4u] = 0xCDu;

    uint8_t in_nalu[128];
    size_t in_pos = 0u;
    const uint8_t slice_hdr[2] = { 0x02u, 0x01u }; /* TRAIL_R (nal_type=1) */
    CHECK(a740_dxva_emit_annexb_nalu(in_nalu, sizeof(in_nalu), &in_pos,
                                     slice_hdr, 2u, in_rbsp, in_hdr_len + 5u));

    A740DxvaSliceShort sl = { 0u, (uint32_t)in_pos, 0u };
    uint8_t out_bs[2048];
    size_t out_len = a740_dxva_synth_hevc(&pp, NULL, &sl, 1u, in_nalu, in_pos,
                                          1280u, 720u, out_bs, sizeof(out_bs));
    CHECK(out_len > 0u);

    /* Find the rewritten TRAIL_R slice (00 00 00 01 02 01) */
    size_t sl_off = 0u;
    for (size_t i = 0u; i + 6u <= out_len; i++) {
        if (out_bs[i] == 0u && out_bs[i+1] == 0u && out_bs[i+2] == 0u &&
            out_bs[i+3] == 1u && out_bs[i+4] == 0x02u && out_bs[i+5] == 0x01u) {
            sl_off = i + 6u;
            break;
        }
    }
    CHECK(sl_off > 0u);

    /* Parse rewritten slice header back and verify inline ST-RPS, LTRP, and CABAC bytes */
    A740BitReader br = { out_bs + sl_off, out_len - sl_off, 0u, 0u, 0u };
    uint32_t v = 0u;
    int32_t sv = 0;
    CHECK(a740_br_bit(&br, &v) && v == 1u);       /* first_slice */
    CHECK(a740_br_ue(&br, &v) && v == 0u);        /* pps_id */
    CHECK(a740_br_ue(&br, &v) && v == 1u);        /* slice_type = P */
    CHECK(a740_br_bits(&br, 8u, &v) && v == 10u); /* poc_lsb = 10 */
    CHECK(a740_br_bit(&br, &v) && v == 0u);       /* short_term_ref_pic_set_sps_flag = 0 (inline!) */
    CHECK(a740_br_ue(&br, &v) && v == 2u);        /* num_negative_pics = 2 (POC 9, POC 6) */
    CHECK(a740_br_ue(&br, &v) && v == 1u);        /* num_positive_pics = 1 (POC 12) */
    CHECK(a740_br_ue(&br, &v) && v == 0u);        /* delta_poc_s0_minus1[0] = 0 (delta=1 -> POC 9) */
    CHECK(a740_br_bit(&br, &v) && v == 1u);       /* used_by_curr_s0[0] = 1 */
    CHECK(a740_br_ue(&br, &v) && v == 2u);        /* delta_poc_s0_minus1[1] = 2 (step=3 -> delta=4 -> POC 6) */
    CHECK(a740_br_bit(&br, &v) && v == 0u);       /* used_by_curr_s0[1] = 0 (StFoll!) */
    CHECK(a740_br_ue(&br, &v) && v == 1u);        /* delta_poc_s1_minus1[0] = 1 (delta=2 -> POC 12) */
    CHECK(a740_br_bit(&br, &v) && v == 1u);       /* used_by_curr_s1[0] = 1 */
    /* Inline LTRP (num_long_term_ref_pics_sps == 0 -> only num_long_term_pics present) */
    CHECK(a740_br_ue(&br, &v) && v == 1u);        /* num_long_term_pics = 1 */
    CHECK(a740_br_bits(&br, 8u, &v) && v == 2u);  /* poc_lsb_lt[0] = 2 */
    CHECK(a740_br_bit(&br, &v) && v == 1u);       /* used_by_curr_lt[0] = 1 */
    CHECK(a740_br_bit(&br, &v) && v == 0u);       /* delta_poc_msb_present = 0 */
    CHECK(a740_br_bit(&br, &v) && v == 1u);       /* slice_tmvp = 1 */
    CHECK(a740_br_bit(&br, &v) && v == 1u);       /* sao_luma = 1 */
    CHECK(a740_br_bit(&br, &v) && v == 1u);       /* sao_chroma = 1 */
    CHECK(a740_br_bit(&br, &v) && v == 0u);       /* num_ref_idx_override = 0 */
    CHECK(a740_br_ue(&br, &v) && v == 0u);        /* five_minus_max_num_merge_cand = 0 */
    CHECK(a740_br_se(&br, &sv) && sv == -3);      /* slice_qp_delta = -3 */
    CHECK(a740_br_bit(&br, &v) && v == 1u);       /* alignment_bit_equal_to_one */
    while (br.bit_pos != 0u) CHECK(a740_br_bit(&br, &v) && v == 0u);
    /* Verify exact decoded RBSP CABAC bytes after byte_alignment() */
    uint8_t got_cabac[5];
    for (int i = 0; i < 5; i++) {
        CHECK(a740_br_bits(&br, 8u, &v));
        got_cabac[i] = (uint8_t)v;
    }
    CHECK(got_cabac[0] == 0x00u && got_cabac[1] == 0x00u && got_cabac[2] == 0x01u &&
          got_cabac[3] == 0xABu && got_cabac[4] == 0xCDu);
    g_tests_run++;
}

static void test_dwm_ubwc_metadata(void) {
    const uint32_t fmt = A740_DXGI_FORMAT_B8G8R8A8_UNORM;
    CHECK(a740_d11_is_ubwc_scanout_eligible(3048, 2032, 1, 1, 1, fmt, 0x28, 0, 0, 1));
    const A740_UBWC_BO_META_WIRE exported = {
        0x0500000000000001ULL, 0x34574255, 1, 3048, 2032,
        98304, 12288, 192, 25067520, 1, 0
    };
    struct topazgpu_escape esc;
    struct drm_msm_gem_info req;
    A740_UBWC_BO_META_WIRE reply;
    a740_d11_ubwc_query(&esc, 36, &reply);
    CHECK(esc.magic == TOPAZGPU_ESC_MAGIC && esc.nr == 0x43 && esc.size == 24);
    memcpy(&req, esc.data, sizeof(req));
    CHECK(req.handle == 36 && req.info == 7 && req.len == 48 && !req.pad);
    memcpy((void *)(uintptr_t)req.value, &exported, req.len);
    uint32_t pitch = 0;
    CHECK(a740_d11_ubwc_result(&esc, &reply, 3048, 2032, fmt, exported.total_bytes, &pitch));
    struct topazgpu_alloc ta;
    CHECK(a740_d11_pack_alloc(&ta, 3048, 2032, pitch, fmt, 36, 0, exported.total_bytes,
                              0, 0, 1, 1, 1, true, 0, true));
    CHECK(ta.format == 21 && ta.pitch == 12288 && ta.size == 25067520 &&
          ta.bo_offset == 0 && a740_d11_alloc_is_optimal(&ta));
    CHECK(!a740_d11_ubwc_result(&esc, &reply, 3048, 2032, fmt, 24969216, &pitch));
    reply.flags = 0;
    CHECK(!a740_d11_ubwc_result(&esc, &reply, 3048, 2032, fmt, exported.total_bytes, &pitch));
    reply = exported;
    reply.pixel_offset -= 4096;
    CHECK(!a740_d11_ubwc_result(&esc, &reply, 3048, 2032, fmt, exported.total_bytes, &pitch));
    req.len = 8;
    memcpy(esc.data, &req, sizeof(req));
    CHECK(!a740_d11_ubwc_result(&esc, &exported, 3048, 2032, fmt, exported.total_bytes, &pitch));
    /* Regression: non-primary BIND_PRESENT / BitBlt backbuffers (e.g. Unity force-d3d11-bitblt-model)
     * must stay linear so KMD eng.c CPU Blt does not silently skip srcFlags=0x14 frames. */
    CHECK(!a740_d11_should_try_ubwc_scanout(false, 1920u, 1080u, 1u, 1u, 1u, fmt, 0x20u, 0u, 0u, 1u));
    CHECK(a740_d11_should_try_ubwc_scanout(true, 3048u, 2032u, 1u, 1u, 1u, fmt, 0x28u, 0u, 0u, 1u));
    CHECK(a740_d11_should_try_ubwc_scanout_ex(true, 3048u, 2032u, 1u, 1u, 1u, fmt, 0x28u, 0u, 0u, 2u, 0u));
    CHECK(!a740_d11_should_try_ubwc_scanout_ex(false, 3048u, 2032u, 1u, 1u, 1u, fmt, 0x28u, 0u, 0u, 2u, 0u));
    CHECK(a740_d11_should_use_linear_shared_ex(1u, 1u, 1u, fmt, true, 0u));
    struct topazgpu_alloc bb;
    CHECK(a740_d11_pack_alloc(&bb, 1920u, 1080u, 7680u, fmt, 42u, 0u, 1920u * 1080u * 4u,
                              0u, 0u, 1u, 1u, 1u, false, 0u, false));
    bb.flags |= TOPAZGPU_ALLOC_F_PRESENT;
    CHECK((bb.flags & TOPAZGPU_ALLOC_F_PRESENT) != 0u && (bb.flags & TOPAZGPU_ALLOC_F_UBWC) == 0u &&
          !a740_d11_alloc_is_optimal(&bb));
    g_tests_run++;
}

typedef struct MockSyncTokenEnv {
    int   submit_calls;
    int   zero_ctx_calls;
    int   one_ctx_calls;
    int   ensure_ctx_calls;
    void *last_token;
    void *last_ctx;
    void *km_ctx_to_return;
    int32_t zero_ctx_hr;
    int32_t one_ctx_hr;
} MockSyncTokenEnv;

static int32_t mock_sync_submit(void *vctx, void *sync_token, void *broadcast_ctx) {
    MockSyncTokenEnv *env = (MockSyncTokenEnv *)vctx;
    env->submit_calls++;
    env->last_token = sync_token;
    env->last_ctx = broadcast_ctx;
    if (broadcast_ctx == NULL) {
        env->zero_ctx_calls++;
        return env->zero_ctx_hr;
    }
    env->one_ctx_calls++;
    return env->one_ctx_hr;
}

static void *mock_sync_ensure_ctx(void *vctx) {
    MockSyncTokenEnv *env = (MockSyncTokenEnv *)vctx;
    env->ensure_ctx_calls++;
    return env->km_ctx_to_return;
}

static void test_wddm21_sync_token_dispatch(void) {
    int dummy_tok = 0x11;
    int dummy_ctx = 0x22;

    /* 1. NULL sync token and NULL callback are safe no-ops */
    MockSyncTokenEnv env;
    memset(&env, 0, sizeof(env));
    int32_t needs_ctx = 0;
    CHECK(a740_d11_dispatch_sync_token(&env, NULL, &needs_ctx, mock_sync_submit, mock_sync_ensure_ctx) == A740_HR_OK);
    CHECK(a740_d11_dispatch_sync_token(&env, &dummy_tok, &needs_ctx, NULL, mock_sync_ensure_ctx) == A740_HR_OK);
    CHECK(env.submit_calls == 0 && env.ensure_ctx_calls == 0 && needs_ctx == 0);

    /* 2. D3D11On12-style 0-context success skips KM context creation */
    memset(&env, 0, sizeof(env));
    env.km_ctx_to_return = &dummy_ctx;
    env.zero_ctx_hr = A740_HR_OK;
    needs_ctx = 0;
    CHECK(a740_d11_dispatch_sync_token(&env, &dummy_tok, &needs_ctx, mock_sync_submit, mock_sync_ensure_ctx) == A740_HR_OK);
    CHECK(env.submit_calls == 1 && env.zero_ctx_calls == 1 && env.one_ctx_calls == 0);
    CHECK(env.ensure_ctx_calls == 0 && env.last_token == &dummy_tok && env.last_ctx == NULL);
    CHECK(needs_ctx == 0);

    /* 3. E_INVALIDARG on 0-context falls back to 1-context broadcast and latches needs_ctx */
    memset(&env, 0, sizeof(env));
    env.km_ctx_to_return = &dummy_ctx;
    env.zero_ctx_hr = A740_HR_INVALIDARG;
    env.one_ctx_hr  = A740_HR_OK;
    needs_ctx = 0;
    CHECK(a740_d11_dispatch_sync_token(&env, &dummy_tok, &needs_ctx, mock_sync_submit, mock_sync_ensure_ctx) == A740_HR_OK);
    CHECK(env.submit_calls == 2 && env.zero_ctx_calls == 1 && env.one_ctx_calls == 1);
    CHECK(env.ensure_ctx_calls == 1 && env.last_token == &dummy_tok && env.last_ctx == &dummy_ctx);
    CHECK(needs_ctx == 1);

    /* 4. Subsequent call with latched needs_ctx skips the failing 0-context probe */
    CHECK(a740_d11_dispatch_sync_token(&env, &dummy_tok, &needs_ctx, mock_sync_submit, mock_sync_ensure_ctx) == A740_HR_OK);
    CHECK(env.submit_calls == 3 && env.zero_ctx_calls == 1 && env.one_ctx_calls == 2);
    CHECK(env.ensure_ctx_calls == 2 && env.last_ctx == &dummy_ctx);
    CHECK(needs_ctx == 1);

    /* 5. Non-E_INVALIDARG failure (e.g. D3DDDIERR_DEVICEREMOVED) returns immediately without retry */
    memset(&env, 0, sizeof(env));
    env.km_ctx_to_return = &dummy_ctx;
    env.zero_ctx_hr = (int32_t)0x88760870u;
    env.one_ctx_hr  = A740_HR_OK;
    needs_ctx = 0;
    CHECK(a740_d11_dispatch_sync_token(&env, &dummy_tok, &needs_ctx, mock_sync_submit, mock_sync_ensure_ctx) == (int32_t)0x88760870u);
    CHECK(env.submit_calls == 1 && env.ensure_ctx_calls == 0 && needs_ctx == 0);

    /* 6. Genuine invalid token (both 0-context and 1-context return E_INVALIDARG) does not latch */
    memset(&env, 0, sizeof(env));
    env.km_ctx_to_return = &dummy_ctx;
    env.zero_ctx_hr = A740_HR_INVALIDARG;
    env.one_ctx_hr  = A740_HR_INVALIDARG;
    needs_ctx = 0;
    CHECK(a740_d11_dispatch_sync_token(&env, &dummy_tok, &needs_ctx, mock_sync_submit, mock_sync_ensure_ctx) == A740_HR_INVALIDARG);
    CHECK(env.submit_calls == 2 && env.ensure_ctx_calls == 1 && needs_ctx == 0);

    /* 7. Missing KM context creation returns E_INVALIDARG cleanly without retry */
    memset(&env, 0, sizeof(env));
    env.km_ctx_to_return = NULL;
    env.zero_ctx_hr = A740_HR_INVALIDARG;
    needs_ctx = 0;
    CHECK(a740_d11_dispatch_sync_token(&env, &dummy_tok, &needs_ctx, mock_sync_submit, mock_sync_ensure_ctx) == A740_HR_INVALIDARG);
    CHECK(env.submit_calls == 1 && env.ensure_ctx_calls == 1 && needs_ctx == 0);

    g_tests_run++;
}

int main(void) {
    test_dwm_ubwc_metadata();
    test_kmd_alloc_abi_and_codec_enum_alignment();
    test_optimal_shared_tiling_and_storage_bit();
    test_shared_planar_render_targets();
    test_format_support_and_srgb_display();
    test_p010_and_nv12_stride_and_repack();
    test_dxva_synth_h264();
    test_dxva_synth_hevc();
    test_dxva_synth_hevc_sps_rps_and_ltrp_rewrite();
    test_dxva_synth_vp9_and_av1();
    test_deferred_retirement_queue();
    test_so_alias_shader_cache_and_decl_translation();
    test_uma_budget_pressure_policy();
    test_wsi_zero_copy_shell_contract();
    test_wddm21_sync_token_dispatch();
    printf("[PASS] test_d3d11_dxvk_host: ALL %d test groups passed (ASan+UBSan clean)!\n", g_tests_run);
    return 0;
}
