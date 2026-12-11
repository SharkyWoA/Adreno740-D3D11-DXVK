/*
 * Adreno 740 D3D11VA / DXVA2 Bitstream Synthesizer (H.264 / HEVC / VP9 / AV1)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Pure C99/C++17 header (ASan+UBSan host-testable, zero Windows-header deps).
 * Converts DXVA2 / D3D11VA PicParams + Qmatrix + SliceControl + Bitstream into
 * complete Annex-B (H.264/HEVC) or OBU/frame (AV1/VP9) bitstreams for Qualcomm
 * SM8550 Iris v3 HFI Gen2 (\\.\QcomIris).
 *
 * Also defines the exact #pragma pack(1) Microsoft DXVA binary ABI structs
 * matching Windows SDK / mingw-w64 <dxva.h> so compilation never breaks even on
 * older mingw-w64 sysroots that omit DXVA_PicParams_AV1 or HEVC extensions.
 */
#ifndef A740_DXVA_SYNTH_H
#define A740_DXVA_SYNTH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * Exact #pragma pack(1) Microsoft DXVA Binary Structures (matching dxva.h)
 * ========================================================================= */
#pragma pack(push, 1)

typedef struct A740DxvaPicEntry {
    uint8_t bPicEntry;
} A740DxvaPicEntry;

typedef struct A740DxvaPicParamsH264 {
    uint16_t wFrameWidthInMbsMinus1;
    uint16_t wFrameHeightInMbsMinus1;
    A740DxvaPicEntry CurrPic;
    uint8_t  num_ref_frames;
    uint16_t wBitFields;
    uint8_t  bit_depth_luma_minus8;
    uint8_t  bit_depth_chroma_minus8;
    uint16_t Reserved16Bits;
    uint32_t StatusReportFeedbackNumber;
    A740DxvaPicEntry RefFrameList[16];
    int32_t  CurrFieldOrderCnt[2];
    int32_t  FieldOrderCntList[16][2];
    int8_t   pic_init_qs_minus26;
    int8_t   chroma_qp_index_offset;
    int8_t   second_chroma_qp_index_offset;
    uint8_t  ContinuationFlag;
    int8_t   pic_init_qp_minus26;
    uint8_t  num_ref_idx_l0_active_minus1;
    uint8_t  num_ref_idx_l1_active_minus1;
    uint8_t  Reserved8BitsA;
    uint16_t FrameNumList[16];
    uint32_t UsedForReferenceFlags;
    uint16_t NonExistingFrameFlags;
    uint16_t frame_num;
    uint8_t  log2_max_frame_num_minus4;
    uint8_t  pic_order_cnt_type;
    uint8_t  log2_max_pic_order_cnt_lsb_minus4;
    uint8_t  delta_pic_order_always_zero_flag;
    uint8_t  direct_8x8_inference_flag;
    uint8_t  entropy_coding_mode_flag;
    uint8_t  pic_order_present_flag;
    uint8_t  num_slice_groups_minus1;
    uint8_t  slice_group_map_type;
    uint8_t  deblocking_filter_control_present_flag;
    uint8_t  redundant_pic_cnt_present_flag;
    uint8_t  Reserved8BitsB;
    uint16_t slice_group_change_rate_minus1;
    uint8_t  SliceGroupMap[810];
} A740DxvaPicParamsH264;

typedef struct A740DxvaQmatrixH264 {
    uint8_t bScalingLists4x4[6][16];
    uint8_t bScalingLists8x8[2][64];
} A740DxvaQmatrixH264;

typedef struct A740DxvaSliceShort {
    uint32_t BSNALunitDataLocation;
    uint32_t SliceBytesInBuffer;
    uint16_t wBadSliceChopping;
} A740DxvaSliceShort;

typedef struct A740DxvaPicParamsHEVC {
    uint16_t PicWidthInMinCbsY;
    uint16_t PicHeightInMinCbsY;
    uint16_t wFormatAndSequenceInfoFlags;
    A740DxvaPicEntry CurrPic;
    uint8_t  sps_max_dec_pic_buffering_minus1;
    uint8_t  log2_min_luma_coding_block_size_minus3;
    uint8_t  log2_diff_max_min_luma_coding_block_size;
    uint8_t  log2_min_transform_block_size_minus2;
    uint8_t  log2_diff_max_min_transform_block_size;
    uint8_t  max_transform_hierarchy_depth_inter;
    uint8_t  max_transform_hierarchy_depth_intra;
    uint8_t  num_short_term_ref_pic_sets;
    uint8_t  num_long_term_ref_pics_sps;
    uint8_t  num_ref_idx_l0_default_active_minus1;
    uint8_t  num_ref_idx_l1_default_active_minus1;
    int8_t   init_qp_minus26;
    uint8_t  ucNumDeltaPocsOfRefRpsIdx;
    uint16_t wNumBitsForShortTermRPSInSlice;
    uint16_t ReservedBits2;
    uint32_t dwCodingParamToolFlags;
    uint32_t dwCodingSettingPicturePropertyFlags;
    int8_t   pps_cb_qp_offset;
    int8_t   pps_cr_qp_offset;
    uint8_t  num_tile_columns_minus1;
    uint8_t  num_tile_rows_minus1;
    uint16_t column_width_minus1[19];
    uint16_t row_height_minus1[21];
    uint8_t  diff_cu_qp_delta_depth;
    int8_t   pps_beta_offset_div2;
    int8_t   pps_tc_offset_div2;
    uint8_t  log2_parallel_merge_level_minus2;
    int32_t  CurrPicOrderCntVal;
    A740DxvaPicEntry RefPicList[15];
    uint8_t  ReservedBits5;
    int32_t  PicOrderCntValList[15];
    uint8_t  RefPicSetStCurrBefore[8];
    uint8_t  RefPicSetStCurrAfter[8];
    uint8_t  RefPicSetLtCurr[8];
    uint16_t ReservedBits6;
    uint16_t ReservedBits7;
    uint32_t StatusReportFeedbackNumber;
} A740DxvaPicParamsHEVC;

typedef struct A740DxvaQmatrixHEVC {
    uint8_t ucScalingLists0[6][16];
    uint8_t ucScalingLists1[6][64];
    uint8_t ucScalingLists2[6][64];
    uint8_t ucScalingLists3[2][64];
    uint8_t ucScalingListDCCoefSizeID2[6];
    uint8_t ucScalingListDCCoefSizeID3[2];
} A740DxvaQmatrixHEVC;

typedef struct A740DxvaPicParamsAV1Head {
    uint32_t width;
    uint32_t height;
    uint32_t max_width;
    uint32_t max_height;
    uint8_t  CurrPicTextureIndex;
    uint8_t  superres_denom;
    uint8_t  bitdepth;
    uint8_t  seq_profile;
    struct {
        uint8_t  cols;
        uint8_t  rows;
        uint16_t context_update_id;
        uint16_t widths[64];
        uint16_t heights[64];
    } tiles;
    uint32_t CodingParamToolFlags;
    uint8_t  FormatAndPictureInfoFlags;
    uint8_t  primary_ref_frame;
    uint8_t  order_hint;
    uint8_t  order_hint_bits;
} A740DxvaPicParamsAV1Head;

/* Exact Microsoft DXVA AV1 structures (dxva.h, #pragma pack(1)) */
typedef struct A740DxvaPicEntryAV1 {
    uint32_t width;
    uint32_t height;
    int32_t  wmmat[6];
    uint8_t  GlobalMotionFlags; /* bit0=wminvalid, bits1..2=wmtype */
    uint8_t  Index;             /* ref slot 0..7 or 0xFF */
    uint16_t Reserved16Bits;
} A740DxvaPicEntryAV1;

typedef struct A740DxvaPicParamsAV1 {
    uint32_t width;
    uint32_t height;
    uint32_t max_width;
    uint32_t max_height;
    uint8_t  CurrPicTextureIndex;
    uint8_t  superres_denom;
    uint8_t  bitdepth;
    uint8_t  seq_profile;
    struct {
        uint8_t  cols;
        uint8_t  rows;
        uint16_t context_update_id;
        uint16_t widths[64];
        uint16_t heights[64];
    } tiles;
    uint32_t CodingParamToolFlags;
    uint8_t  FormatAndPictureInfoFlags;
    uint8_t  primary_ref_frame;
    uint8_t  order_hint;
    uint8_t  order_hint_bits;
    A740DxvaPicEntryAV1 frame_refs[7];
    uint8_t  RefFrameMapTextureIndex[8];
    struct {
        uint8_t  filter_level[2];
        uint8_t  filter_level_u;
        uint8_t  filter_level_v;
        uint8_t  sharpness_level;
        uint8_t  ControlFlags; /* b0=mode_ref_delta_en, b1=update, b2=delta_lf_multi, b3=delta_lf_present */
        int8_t   ref_deltas[8];
        int8_t   mode_deltas[2];
        uint8_t  delta_lf_res;
        uint8_t  frame_restoration_type[3];
        uint16_t log2_restoration_unit_size[3];
        uint16_t Reserved16Bits;
    } loop_filter;
    struct {
        uint8_t  ControlFlags; /* b0=delta_q_present, b1..2=delta_q_res */
        uint8_t  base_qindex;
        int8_t   y_dc_delta_q;
        int8_t   u_dc_delta_q;
        int8_t   v_dc_delta_q;
        int8_t   u_ac_delta_q;
        int8_t   v_ac_delta_q;
        uint8_t  qm_y;
        uint8_t  qm_u;
        uint8_t  qm_v;
        uint16_t Reserved16Bits;
    } quantization;
    struct {
        uint8_t  ControlFlags; /* b0..1=damping, b2..3=bits */
        uint8_t  y_strengths[8];  /* b0..5=primary, b6..7=secondary */
        uint8_t  uv_strengths[8]; /* b0..5=primary, b6..7=secondary */
    } cdef;
    uint8_t  interp_filter;
    struct {
        uint8_t  ControlFlags; /* b0=enabled, b1=update_map, b2=update_data, b3=temporal_update */
        uint8_t  Reserved24Bits[3];
        uint8_t  feature_mask[8];
        int16_t  feature_data[8][8];
    } segmentation;
    struct {
        uint16_t ControlFlags;
        uint16_t grain_seed;
        uint8_t  scaling_points_y[14][2];
        uint8_t  num_y_points;
        uint8_t  scaling_points_cb[10][2];
        uint8_t  num_cb_points;
        uint8_t  scaling_points_cr[10][2];
        uint8_t  num_cr_points;
        uint8_t  ar_coeffs_y[24];
        uint8_t  ar_coeffs_cb[25];
        uint8_t  ar_coeffs_cr[25];
        uint8_t  cb_mult;
        uint8_t  cb_luma_mult;
        uint8_t  cr_mult;
        uint8_t  cr_luma_mult;
        uint8_t  Reserved8Bits;
        int16_t  cb_offset;
        int16_t  cr_offset;
    } film_grain;
    uint32_t Reserved32Bits;
    uint32_t StatusReportFeedbackNumber;
} A740DxvaPicParamsAV1;

typedef struct A740DxvaTileAV1 {
    uint32_t DataOffset;
    uint32_t DataSize;
    uint16_t row;
    uint16_t column;
    uint16_t Reserved16Bits;
    uint8_t  anchor_frame;
    uint8_t  Reserved8Bits;
} A740DxvaTileAV1;

#pragma pack(pop)

/* =========================================================================
 * Bitstream Writer + Reader + RBSP Emulation Prevention
 * ========================================================================= */
typedef struct A740BitWriter {
    uint8_t *buf;
    size_t   cap;
    size_t   byte_pos;
    uint8_t  bit_pos; /* 0..7 bits already written into current byte */
    bool     overflow;
} A740BitWriter;

static inline void a740_bw_init(A740BitWriter *bw, uint8_t *buf, size_t cap) {
    bw->buf      = buf;
    bw->cap      = cap;
    bw->byte_pos = 0u;
    bw->bit_pos  = 0u;
    bw->overflow = false;
    if (buf && cap > 0u)
        buf[0] = 0u;
}

static inline void a740_bw_bit(A740BitWriter *bw, uint32_t bit) {
    if (bw->overflow || !bw->buf || bw->byte_pos >= bw->cap) {
        bw->overflow = true;
        return;
    }
    if (bit & 1u)
        bw->buf[bw->byte_pos] |= (uint8_t)(1u << (7u - bw->bit_pos));
    bw->bit_pos++;
    if (bw->bit_pos == 8u) {
        bw->bit_pos = 0u;
        bw->byte_pos++;
        if (bw->byte_pos < bw->cap)
            bw->buf[bw->byte_pos] = 0u;
    }
}

static inline void a740_bw_bits(A740BitWriter *bw, uint32_t val, unsigned nbits) {
    for (unsigned i = nbits; i > 0u; i--)
        a740_bw_bit(bw, (val >> (i - 1u)) & 1u);
}

static inline void a740_bw_ue(A740BitWriter *bw, uint32_t val) {
    uint32_t code = val + 1u;
    unsigned len  = 0u;
    for (uint32_t t = code; t > 0u; t >>= 1)
        len++;
    if (len > 1u)
        a740_bw_bits(bw, 0u, len - 1u);
    a740_bw_bits(bw, code, len);
}

static inline void a740_bw_se(A740BitWriter *bw, int32_t val) {
    uint32_t code = (val <= 0) ? (uint32_t)(-2 * (int64_t)val)
                               : (uint32_t)(2 * (int64_t)val - 1);
    a740_bw_ue(bw, code);
}

static inline void a740_bw_rbsp_trailing(A740BitWriter *bw) {
    a740_bw_bit(bw, 1u);
    while (bw->bit_pos != 0u && !bw->overflow)
        a740_bw_bit(bw, 0u);
}

static inline void a740_bw_byte_align_zero(A740BitWriter *bw) {
    while (bw->bit_pos != 0u && !bw->overflow)
        a740_bw_bit(bw, 0u);
}

static inline unsigned a740_av1_floor_log2(uint32_t x) {
    unsigned s = 0u;
    while (x > 1u) {
        x >>= 1;
        s++;
    }
    return s;
}

static inline void a740_bw_su(A740BitWriter *bw, int32_t val, unsigned nbits) {
    uint32_t mask = (nbits >= 32u) ? 0xFFFFFFFFu : ((1u << nbits) - 1u);
    a740_bw_bits(bw, ((uint32_t)val) & mask, nbits);
}

static inline void a740_bw_delta_q(A740BitWriter *bw, int32_t delta) {
    if (delta != 0) {
        if (delta < -64) delta = -64;
        if (delta > 63)  delta = 63;
        a740_bw_bit(bw, 1u);
        a740_bw_su(bw, delta, 7u);
    } else {
        a740_bw_bit(bw, 0u);
    }
}

static inline void a740_bw_ns(A740BitWriter *bw, uint32_t n, uint32_t v) {
    if (n <= 1u)
        return;
    if (v >= n)
        v = n - 1u;
    unsigned w = a740_av1_floor_log2(n) + 1u;
    uint32_t m = (1u << w) - n;
    if (v < m) {
        a740_bw_bits(bw, v, w - 1u);
    } else {
        a740_bw_bits(bw, v + m, w);
    }
}

static inline void a740_bw_increment(A740BitWriter *bw, uint32_t val, uint32_t min_v, uint32_t max_v) {
    if (val < min_v) val = min_v;
    if (val > max_v) val = max_v;
    for (uint32_t i = min_v; i < val; i++)
        a740_bw_bit(bw, 1u);
    if (val < max_v)
        a740_bw_bit(bw, 0u);
}

static inline void a740_bw_subexp(A740BitWriter *bw, uint32_t range_max, uint32_t value) {
    if (range_max == 0u)
        return;
    if (value >= range_max)
        value = range_max - 1u;
    uint32_t max_len = (range_max > 1u && a740_av1_floor_log2(range_max - 1u) > 3u)
                           ? (a740_av1_floor_log2(range_max - 1u) - 3u)
                           : 0u;
    uint32_t len, range_bits, range_offset;
    if (value < 8u) {
        range_bits   = 3u;
        range_offset = 0u;
        len          = 0u;
    } else {
        range_bits = a740_av1_floor_log2(value);
        len        = range_bits - 2u;
        if (len > max_len) {
            range_bits--;
            len = max_len;
        }
        range_offset = 1u << range_bits;
    }
    a740_bw_increment(bw, len, 0u, max_len);
    if (len < max_len) {
        a740_bw_bits(bw, value - range_offset, range_bits);
    } else {
        a740_bw_ns(bw, range_max - range_offset, value - range_offset);
    }
}

static inline uint32_t a740_av1_recenter_nonneg(int32_t r, int32_t v) {
    if (v > (2 * r))
        return (uint32_t)v;
    if (v >= r)
        return (uint32_t)(2 * (v - r));
    return (uint32_t)(2 * (r - v) - 1);
}

static inline void a740_av1_encode_signed_subexp_with_ref(
    A740BitWriter *bw, int32_t target, int32_t low, int32_t high, int32_t r)
{
    int32_t mx = high - low;
    if (mx <= 0)
        return;
    if (target < low) target = low;
    if (target >= high) target = high - 1;
    if (r < low) r = low;
    if (r >= high) r = high - 1;
    int32_t u_r = r - low;
    int32_t u_v = target - low;
    uint32_t sub_exp;
    if ((u_r << 1) <= mx) {
        sub_exp = a740_av1_recenter_nonneg(u_r, u_v);
    } else {
        sub_exp = a740_av1_recenter_nonneg(mx - 1 - u_r, mx - 1 - u_v);
    }
    a740_bw_subexp(bw, (uint32_t)mx, sub_exp);
}

static inline size_t a740_av1_write_leb128(uint8_t *dst, size_t cap, uint64_t val) {
    size_t n = 0u;
    do {
        if (n >= cap)
            return 0u;
        uint8_t b = (uint8_t)(val & 0x7Fu);
        val >>= 7;
        if (val != 0u)
            b |= 0x80u;
        dst[n++] = b;
    } while (val != 0u);
    return n;
}

static inline uint32_t a740_av1_tile_log2(uint32_t blk_size, uint32_t target) {
    uint32_t k = 0u;
    while ((blk_size << k) < target && k < 16u)
        k++;
    return k;
}

static inline int32_t a740_av1_get_relative_dist(uint32_t order_hint_bits, int32_t a, int32_t b) {
    if (order_hint_bits == 0u)
        return 0;
    int32_t diff = a - b;
    int32_t m = 1 << (order_hint_bits - 1u);
    diff = (diff & (m - 1)) - (diff & m);
    return diff;
}

static inline size_t a740_bw_bytes(const A740BitWriter *bw) {
    if (bw->overflow)
        return 0u;
    return bw->byte_pos + (bw->bit_pos ? 1u : 0u);
}

/* Minimal Exp-Golomb reader to extract pps_id from an existing slice NALU */
typedef struct A740BitReader {
    const uint8_t *buf;
    size_t         len;
    size_t         byte_pos;
    uint8_t        bit_pos;
    uint8_t        zeros; /* consecutive 0x00 bytes seen for EPB skipping */
} A740BitReader;

static inline bool a740_br_bit(A740BitReader *br, uint32_t *out) {
    if (br->bit_pos == 0u) {
        /* Skip RBSP emulation prevention byte 0x03 after 0x00 0x00 */
        if (br->zeros >= 2u && br->byte_pos < br->len && br->buf[br->byte_pos] == 0x03u) {
            br->byte_pos++;
            br->zeros = 0u;
        }
        if (br->byte_pos >= br->len)
            return false;
    }
    uint8_t b = br->buf[br->byte_pos];
    *out = (uint32_t)((b >> (7u - br->bit_pos)) & 1u);
    br->bit_pos++;
    if (br->bit_pos == 8u) {
        br->bit_pos = 0u;
        br->byte_pos++;
        if (b == 0x00u)
            br->zeros = (br->zeros < 2u) ? (uint8_t)(br->zeros + 1u) : 2u;
        else
            br->zeros = 0u;
    }
    return true;
}

static inline bool a740_br_ue(A740BitReader *br, uint32_t *out) {
    unsigned lz = 0u;
    uint32_t bit = 0u;
    while (lz < 31u) {
        if (!a740_br_bit(br, &bit))
            return false;
        if (bit)
            break;
        lz++;
    }
    if (lz >= 31u)
        return false;
    uint32_t val = 1u;
    for (unsigned i = 0u; i < lz; i++) {
        if (!a740_br_bit(br, &bit))
            return false;
        val = (val << 1) | bit;
    }
    *out = val - 1u;
    return true;
}

/* Emit Annex-B 4-byte start code + NAL header + emulation-prevented RBSP */
static inline bool a740_dxva_emit_annexb_nalu(
    uint8_t *out, size_t out_cap, size_t *pos,
    const uint8_t *nal_hdr, size_t hdr_len,
    const uint8_t *rbsp, size_t rbsp_len)
{
    if (!out || !pos || !nal_hdr || hdr_len == 0u || (!rbsp && rbsp_len > 0u))
        return false;
    if (*pos + 4u + hdr_len > out_cap)
        return false;
    out[(*pos)++] = 0x00u;
    out[(*pos)++] = 0x00u;
    out[(*pos)++] = 0x00u;
    out[(*pos)++] = 0x01u;
    for (size_t i = 0u; i < hdr_len; i++)
        out[(*pos)++] = nal_hdr[i];

    unsigned zeros = 0u;
    for (size_t i = 0u; i < rbsp_len; i++) {
        uint8_t b = rbsp[i];
        if (zeros == 2u && b <= 0x03u) {
            if (*pos >= out_cap)
                return false;
            out[(*pos)++] = 0x03u;
            zeros = 0u;
        }
        if (*pos >= out_cap)
            return false;
        out[(*pos)++] = b;
        zeros = (b == 0x00u) ? (zeros < 2u ? zeros + 1u : 2u) : 0u;
    }
    return true;
}

static inline bool a740_dxva_emit_slice_annexb(
    uint8_t *out, size_t out_cap, size_t *pos,
    const uint8_t *slice, size_t slice_len)
{
    if (!out || !pos || !slice || slice_len == 0u)
        return false;
    /* Normalize 3-byte start code (00 00 01) -> 4-byte (00 00 00 01), keep 4-byte,
     * or prepend 00 00 00 01 to bare NALUs. */
    if (slice_len >= 4u && slice[0] == 0u && slice[1] == 0u && slice[2] == 0u && slice[3] == 1u) {
        if (*pos + slice_len > out_cap)
            return false;
        memcpy(out + *pos, slice, slice_len);
        *pos += slice_len;
        return true;
    }
    if (slice_len >= 3u && slice[0] == 0u && slice[1] == 0u && slice[2] == 1u) {
        if (*pos + 1u + slice_len > out_cap)
            return false;
        out[(*pos)++] = 0x00u;
        memcpy(out + *pos, slice, slice_len);
        *pos += slice_len;
        return true;
    }
    if (*pos + 4u + slice_len > out_cap)
        return false;
    out[(*pos)++] = 0x00u;
    out[(*pos)++] = 0x00u;
    out[(*pos)++] = 0x00u;
    out[(*pos)++] = 0x01u;
    memcpy(out + *pos, slice, slice_len);
    *pos += slice_len;
    return true;
}

/* =========================================================================
 * Annex-B Parameter Set Detection & Slice PPS ID Extraction
 * ========================================================================= */
static inline bool a740_dxva_h264_has_sps_pps(const uint8_t *bs, size_t len) {
    bool has_sps = false, has_pps = false;
    for (size_t i = 0u; i + 3u < len; i++) {
        size_t sc = 0u;
        if (bs[i] == 0u && bs[i + 1u] == 0u && bs[i + 2u] == 1u) {
            sc = 3u;
        } else if (i + 4u < len && bs[i] == 0u && bs[i + 1u] == 0u && bs[i + 2u] == 0u && bs[i + 3u] == 1u) {
            sc = 4u;
        }
        if (sc > 0u) {
            uint8_t nal_type = bs[i + sc] & 0x1Fu;
            if (nal_type == 7u) has_sps = true;
            if (nal_type == 8u) has_pps = true;
            if (has_sps && has_pps) return true;
            i += sc;
        }
    }
    return false;
}

static inline uint32_t a740_dxva_h264_peek_slice_pps_id(const uint8_t *slice, size_t len) {
    size_t off = 0u;
    if (len >= 4u && slice[0] == 0u && slice[1] == 0u && slice[2] == 0u && slice[3] == 1u)
        off = 4u;
    else if (len >= 3u && slice[0] == 0u && slice[1] == 0u && slice[2] == 1u)
        off = 3u;
    if (off + 2u > len)
        return 0u;
    uint8_t nal_type = slice[off] & 0x1Fu;
    if (nal_type < 1u || nal_type > 5u)
        return 0u;
    A740BitReader br = { slice + off + 1u, len - off - 1u, 0u, 0u, 0u };
    uint32_t first_mb = 0u, slice_type = 0u, pps_id = 0u;
    if (a740_br_ue(&br, &first_mb) && a740_br_ue(&br, &slice_type) && a740_br_ue(&br, &pps_id)) {
        if (pps_id <= 255u)
            return pps_id;
    }
    return 0u;
}

static inline bool a740_dxva_hevc_has_vps_sps_pps(const uint8_t *bs, size_t len) {
    bool has_vps = false, has_sps = false, has_pps = false;
    for (size_t i = 0u; i + 4u < len; i++) {
        size_t sc = 0u;
        if (bs[i] == 0u && bs[i + 1u] == 0u && bs[i + 2u] == 1u) {
            sc = 3u;
        } else if (i + 5u < len && bs[i] == 0u && bs[i + 1u] == 0u && bs[i + 2u] == 0u && bs[i + 3u] == 1u) {
            sc = 4u;
        }
        if (sc > 0u) {
            uint8_t nal_type = (uint8_t)((bs[i + sc] >> 1) & 0x3Fu);
            if (nal_type == 32u) has_vps = true;
            if (nal_type == 33u) has_sps = true;
            if (nal_type == 34u) has_pps = true;
            if (has_vps && has_sps && has_pps) return true;
            i += sc;
        }
    }
    return false;
}

static inline uint32_t a740_dxva_hevc_peek_slice_pps_id(const uint8_t *slice, size_t len) {
    size_t off = 0u;
    if (len >= 4u && slice[0] == 0u && slice[1] == 0u && slice[2] == 0u && slice[3] == 1u)
        off = 4u;
    else if (len >= 3u && slice[0] == 0u && slice[1] == 0u && slice[2] == 1u)
        off = 3u;
    if (off + 3u > len)
        return 0u;
    uint8_t nal_type = (uint8_t)((slice[off] >> 1) & 0x3Fu);
    if (nal_type > 21u)
        return 0u;
    A740BitReader br = { slice + off + 2u, len - off - 2u, 0u, 0u, 0u };
    uint32_t first_slice = 0u, no_output = 0u, pps_id = 0u;
    if (!a740_br_bit(&br, &first_slice))
        return 0u;
    if (nal_type >= 16u && nal_type <= 23u) {
        if (!a740_br_bit(&br, &no_output))
            return 0u;
    }
    if (a740_br_ue(&br, &pps_id) && pps_id <= 63u)
        return pps_id;
    return 0u;
}

/* =========================================================================
 * H.264 Annex-B SPS + PPS + Slice Synthesizer
 * ========================================================================= */
static inline void a740_dxva_write_h264_scaling_list(
    A740BitWriter *bw, const uint8_t *list, unsigned count)
{
    int32_t last_scale = 8;
    for (unsigned i = 0u; i < count; i++) {
        int32_t target = (int32_t)list[i];
        if (target == 0)
            target = 16; /* prevent accidental fallback-to-default sentinel */
        int32_t delta = (target - last_scale + 256) % 256;
        if (delta > 127)
            delta -= 256;
        a740_bw_se(bw, delta);
        last_scale = target;
    }
}

static inline size_t a740_dxva_synth_h264(
    const A740DxvaPicParamsH264 *pp,
    const A740DxvaQmatrixH264   *qm,
    const A740DxvaSliceShort    *slices,
    size_t                       num_slices,
    const uint8_t               *bs,
    size_t                       bs_len,
    uint32_t                     coded_width,
    uint32_t                     coded_height,
    uint8_t                     *out,
    size_t                       out_cap)
{
    if (!bs || bs_len == 0u || !out || out_cap == 0u)
        return 0u;

    /* Passthrough if bitstream already contains Annex-B SPS + PPS */
    if (!pp || a740_dxva_h264_has_sps_pps(bs, bs_len)) {
        if (bs_len > out_cap)
            return 0u;
        memcpy(out, bs, bs_len);
        return bs_len;
    }

    const uint16_t bf                = pp->wBitFields;
    const uint32_t mbaff             = (bf >> 1) & 1u;
    const uint32_t sep_color_plane   = (bf >> 2) & 1u;
    const uint32_t chroma_fmt_idc    = (bf >> 4) & 3u;
    const uint32_t constrained_intra = (bf >> 7) & 1u;
    const uint32_t weighted_pred     = (bf >> 8) & 1u;
    const uint32_t weighted_bipred   = (bf >> 9) & 3u;
    const uint32_t frame_mbs_only    = (bf >> 12) & 1u;
    const uint32_t transform_8x8     = (bf >> 13) & 1u;

    const bool has_qm = (qm != NULL);
    const bool need_pps_ext = (transform_8x8 != 0u) || has_qm ||
                              (pp->second_chroma_qp_index_offset != pp->chroma_qp_index_offset);

    uint32_t profile_idc = 77u; /* Main */
    if (pp->bit_depth_luma_minus8 > 0u || pp->bit_depth_chroma_minus8 > 0u)
        profile_idc = 110u; /* High 10 */
    else if (chroma_fmt_idc == 2u)
        profile_idc = 122u; /* High 4:2:2 */
    else if (chroma_fmt_idc == 3u)
        profile_idc = 244u; /* High 4:4:4 */
    else if (need_pps_ext)
        profile_idc = 100u; /* High */

    /* Peek active pps_id from first slice so synthesized PPS always matches */
    uint32_t pps_id = 0u;
    if (slices && num_slices > 0u &&
        slices[0].BSNALunitDataLocation < bs_len &&
        slices[0].SliceBytesInBuffer > 0u &&
        (size_t)slices[0].BSNALunitDataLocation + (size_t)slices[0].SliceBytesInBuffer <= bs_len) {
        pps_id = a740_dxva_h264_peek_slice_pps_id(
            bs + slices[0].BSNALunitDataLocation, slices[0].SliceBytesInBuffer);
    } else {
        pps_id = a740_dxva_h264_peek_slice_pps_id(bs, bs_len);
    }

    size_t pos = 0u;

    /* ---- Synthesize H.264 SPS (NAL type 7) ---- */
    uint8_t sps_rbsp[128];
    A740BitWriter bw;
    a740_bw_init(&bw, sps_rbsp, sizeof(sps_rbsp));

    a740_bw_bits(&bw, profile_idc, 8u);
    a740_bw_bits(&bw, 0u, 8u);    /* constraint_set0..5_flags + reserved_zero_2bits */
    a740_bw_bits(&bw, 51u, 8u);   /* level_idc = 5.1 */
    a740_bw_ue(&bw, 0u);          /* seq_parameter_set_id */

    if (profile_idc == 100u || profile_idc == 110u ||
        profile_idc == 122u || profile_idc == 244u) {
        a740_bw_ue(&bw, chroma_fmt_idc);
        if (chroma_fmt_idc == 3u)
            a740_bw_bit(&bw, sep_color_plane);
        a740_bw_ue(&bw, pp->bit_depth_luma_minus8);
        a740_bw_ue(&bw, pp->bit_depth_chroma_minus8);
        a740_bw_bit(&bw, 0u); /* qpprime_y_zero_transform_bypass_flag */
        a740_bw_bit(&bw, 0u); /* seq_scaling_matrix_present_flag (lists placed in PPS) */
    }

    a740_bw_ue(&bw, pp->log2_max_frame_num_minus4);
    a740_bw_ue(&bw, pp->pic_order_cnt_type);
    if (pp->pic_order_cnt_type == 0u) {
        a740_bw_ue(&bw, pp->log2_max_pic_order_cnt_lsb_minus4);
    } else if (pp->pic_order_cnt_type == 1u) {
        a740_bw_bit(&bw, pp->delta_pic_order_always_zero_flag ? 1u : 0u);
        a740_bw_se(&bw, 0);
        a740_bw_se(&bw, 0);
        a740_bw_ue(&bw, 0u);
    }

    a740_bw_ue(&bw, pp->num_ref_frames);
    a740_bw_bit(&bw, 0u); /* gaps_in_frame_num_value_allowed_flag */
    a740_bw_ue(&bw, pp->wFrameWidthInMbsMinus1);
    uint32_t pic_h_map_units_m1 = pp->wFrameHeightInMbsMinus1;
    if (!frame_mbs_only && pic_h_map_units_m1 >= 1u)
        pic_h_map_units_m1 = ((pic_h_map_units_m1 + 1u) / 2u) - 1u;
    a740_bw_ue(&bw, pic_h_map_units_m1);
    a740_bw_bit(&bw, frame_mbs_only);
    if (!frame_mbs_only)
        a740_bw_bit(&bw, mbaff);
    a740_bw_bit(&bw, pp->direct_8x8_inference_flag ? 1u : 0u);

    uint32_t mb_w = ((uint32_t)pp->wFrameWidthInMbsMinus1 + 1u) * 16u;
    uint32_t mb_h = ((uint32_t)pp->wFrameHeightInMbsMinus1 + 1u) * 16u;
    uint32_t crop_unit_x = (chroma_fmt_idc == 1u || chroma_fmt_idc == 2u) ? 2u : 1u;
    uint32_t crop_unit_y = ((chroma_fmt_idc == 1u) ? 2u : 1u) * (2u - frame_mbs_only);
    uint32_t crop_r = (coded_width > 0u && coded_width < mb_w)
                        ? ((mb_w - coded_width) / crop_unit_x) : 0u;
    uint32_t crop_b = (coded_height > 0u && coded_height < mb_h)
                        ? ((mb_h - coded_height) / crop_unit_y) : 0u;
    if (crop_r > 0u || crop_b > 0u) {
        a740_bw_bit(&bw, 1u);
        a740_bw_ue(&bw, 0u);
        a740_bw_ue(&bw, crop_r);
        a740_bw_ue(&bw, 0u);
        a740_bw_ue(&bw, crop_b);
    } else {
        a740_bw_bit(&bw, 0u);
    }
    a740_bw_bit(&bw, 0u); /* vui_parameters_present_flag */
    a740_bw_rbsp_trailing(&bw);

    size_t sps_len = a740_bw_bytes(&bw);
    const uint8_t sps_hdr[1] = { 0x67u };
    if (sps_len == 0u || !a740_dxva_emit_annexb_nalu(out, out_cap, &pos, sps_hdr, 1u, sps_rbsp, sps_len))
        return 0u;

    /* ---- Synthesize H.264 PPS (NAL type 8) ---- */
    uint8_t pps_rbsp[512];
    a740_bw_init(&bw, pps_rbsp, sizeof(pps_rbsp));

    a740_bw_ue(&bw, pps_id);
    a740_bw_ue(&bw, 0u); /* seq_parameter_set_id */
    a740_bw_bit(&bw, pp->entropy_coding_mode_flag ? 1u : 0u);
    a740_bw_bit(&bw, pp->pic_order_present_flag ? 1u : 0u);
    a740_bw_ue(&bw, 0u); /* num_slice_groups_minus1 */
    a740_bw_ue(&bw, pp->num_ref_idx_l0_active_minus1);
    a740_bw_ue(&bw, pp->num_ref_idx_l1_active_minus1);
    a740_bw_bit(&bw, weighted_pred);
    a740_bw_bits(&bw, weighted_bipred, 2u);
    a740_bw_se(&bw, pp->pic_init_qp_minus26);
    a740_bw_se(&bw, pp->pic_init_qs_minus26);
    a740_bw_se(&bw, pp->chroma_qp_index_offset);
    a740_bw_bit(&bw, pp->deblocking_filter_control_present_flag ? 1u : 0u);
    a740_bw_bit(&bw, constrained_intra);
    a740_bw_bit(&bw, pp->redundant_pic_cnt_present_flag ? 1u : 0u);

    if (need_pps_ext) {
        a740_bw_bit(&bw, transform_8x8);
        a740_bw_bit(&bw, has_qm ? 1u : 0u);
        if (has_qm) {
            for (unsigned i = 0u; i < 6u; i++) {
                a740_bw_bit(&bw, 1u);
                a740_dxva_write_h264_scaling_list(&bw, qm->bScalingLists4x4[i], 16u);
            }
            if (transform_8x8) {
                for (unsigned i = 0u; i < 2u; i++) {
                    a740_bw_bit(&bw, 1u);
                    a740_dxva_write_h264_scaling_list(&bw, qm->bScalingLists8x8[i], 64u);
                }
            }
        }
        a740_bw_se(&bw, pp->second_chroma_qp_index_offset);
    }
    a740_bw_rbsp_trailing(&bw);

    size_t pps_len = a740_bw_bytes(&bw);
    const uint8_t pps_hdr[1] = { 0x68u };
    if (pps_len == 0u || !a740_dxva_emit_annexb_nalu(out, out_cap, &pos, pps_hdr, 1u, pps_rbsp, pps_len))
        return 0u;

    /* ---- Emit slices using DXVA_Slice_H264_Short ---- */
    if (slices && num_slices > 0u) {
        size_t emitted = 0u;
        for (size_t i = 0u; i < num_slices; i++) {
            size_t loc = slices[i].BSNALunitDataLocation;
            size_t sln = slices[i].SliceBytesInBuffer;
            if (sln == 0u || loc > bs_len || sln > bs_len - loc)
                continue;
            if (!a740_dxva_emit_slice_annexb(out, out_cap, &pos, bs + loc, sln))
                return 0u;
            emitted++;
        }
        if (emitted == 0u)
            return 0u;
    } else {
        if (!a740_dxva_emit_slice_annexb(out, out_cap, &pos, bs, bs_len))
            return 0u;
    }

    return pos;
}

/* =========================================================================
 * HEVC Annex-B VPS + SPS + PPS + Slice Synthesizer
 * ========================================================================= */
static inline void a740_dxva_write_hevc_ptl(A740BitWriter *bw, uint32_t profile_idc) {
    a740_bw_bits(bw, 0u, 2u); /* general_profile_space */
    a740_bw_bit(bw, 0u);      /* general_tier_flag */
    a740_bw_bits(bw, profile_idc, 5u);
    uint32_t compat = (profile_idc < 32u) ? (1u << (31u - profile_idc)) : 0u;
    a740_bw_bits(bw, compat, 32u);
    a740_bw_bit(bw, 1u);      /* general_progressive_source_flag */
    a740_bw_bit(bw, 0u);      /* general_interlaced_source_flag */
    a740_bw_bit(bw, 1u);      /* general_non_packed_constraint_flag */
    a740_bw_bit(bw, 1u);      /* general_frame_only_constraint_flag */
    a740_bw_bits(bw, 0u, 32u);
    a740_bw_bits(bw, 0u, 12u); /* 44 reserved zero bits */
    a740_bw_bits(bw, 153u, 8u); /* general_level_idc = Level 5.1 (5.1 * 30) */
}

static inline void a740_dxva_write_hevc_scaling_list_data(
    A740BitWriter *bw, const A740DxvaQmatrixHEVC *qm)
{
    for (unsigned size_id = 0u; size_id < 4u; size_id++) {
        unsigned step = (size_id == 3u) ? 3u : 1u;
        for (unsigned mat_id = 0u; mat_id < 6u; mat_id += step) {
            a740_bw_bit(bw, 1u); /* scaling_list_pred_mode_flag = explicit */
            const uint8_t *list = NULL;
            unsigned count = (size_id == 0u) ? 16u : 64u;
            int32_t next_coef = 8;
            if (size_id == 0u) {
                list = qm->ucScalingLists0[mat_id];
            } else if (size_id == 1u) {
                list = qm->ucScalingLists1[mat_id];
            } else if (size_id == 2u) {
                list = qm->ucScalingLists2[mat_id];
                int32_t dc = (int32_t)qm->ucScalingListDCCoefSizeID2[mat_id];
                if (dc < 1) dc = 16;
                a740_bw_se(bw, dc - 8);
                next_coef = dc;
            } else {
                unsigned idx3 = (mat_id == 0u) ? 0u : 1u;
                list = qm->ucScalingLists3[idx3];
                int32_t dc = (int32_t)qm->ucScalingListDCCoefSizeID3[idx3];
                if (dc < 1) dc = 16;
                a740_bw_se(bw, dc - 8);
                next_coef = dc;
            }
            for (unsigned i = 0u; i < count; i++) {
                int32_t target = (int32_t)list[i];
                if (target < 1) target = 16;
                int32_t delta = (target - next_coef + 256) % 256;
                if (delta > 127)
                    delta -= 256;
                a740_bw_se(bw, delta);
                next_coef = target;
            }
        }
    }
}

static inline size_t a740_dxva_synth_hevc(
    const A740DxvaPicParamsHEVC *pp,
    const A740DxvaQmatrixHEVC   *qm,
    const A740DxvaSliceShort    *slices,
    size_t                       num_slices,
    const uint8_t               *bs,
    size_t                       bs_len,
    uint32_t                     coded_width,
    uint32_t                     coded_height,
    uint8_t                     *out,
    size_t                       out_cap)
{
    if (!bs || bs_len == 0u || !out || out_cap == 0u)
        return 0u;

    /* Passthrough if bitstream already carries Annex-B VPS + SPS + PPS */
    if (!pp || a740_dxva_hevc_has_vps_sps_pps(bs, bs_len)) {
        if (bs_len > out_cap)
            return 0u;
        memcpy(out, bs, bs_len);
        return bs_len;
    }

    const uint16_t fsi              = pp->wFormatAndSequenceInfoFlags;
    const uint32_t chroma_fmt_idc   = (fsi >> 0) & 3u;
    const uint32_t sep_color_plane  = (fsi >> 2) & 1u;
    const uint32_t bd_luma_m8       = (fsi >> 3) & 7u;
    const uint32_t bd_chroma_m8     = (fsi >> 6) & 7u;
    const uint32_t log2_max_poc_m4  = (fsi >> 9) & 15u;
    const uint32_t no_reorder       = (fsi >> 13) & 1u;

    const uint32_t cpt              = pp->dwCodingParamToolFlags;
    const uint32_t scaling_en       = (cpt >> 0) & 1u;
    const uint32_t amp_en           = (cpt >> 1) & 1u;
    const uint32_t sao_en           = (cpt >> 2) & 1u;
    const uint32_t pcm_en           = (cpt >> 3) & 1u;
    const uint32_t pcm_bd_luma_m1   = (cpt >> 4) & 15u;
    const uint32_t pcm_bd_chroma_m1 = (cpt >> 8) & 15u;
    const uint32_t pcm_min_cb_m3    = (cpt >> 12) & 3u;
    const uint32_t pcm_diff_cb      = (cpt >> 14) & 3u;
    const uint32_t pcm_lf_dis       = (cpt >> 16) & 1u;
    const uint32_t ltrp_present     = (cpt >> 17) & 1u;
    const uint32_t sps_tmvp_en      = (cpt >> 18) & 1u;
    const uint32_t strong_smooth    = (cpt >> 19) & 1u;
    const uint32_t dep_slices_en    = (cpt >> 20) & 1u;
    const uint32_t out_flag_pres    = (cpt >> 21) & 1u;
    const uint32_t extra_sh_bits    = (cpt >> 22) & 7u;
    const uint32_t sign_hiding_en   = (cpt >> 25) & 1u;
    const uint32_t cabac_init_pres  = (cpt >> 26) & 1u;

    const uint32_t csp              = pp->dwCodingSettingPicturePropertyFlags;
    const uint32_t constr_intra     = (csp >> 0) & 1u;
    const uint32_t xform_skip_en    = (csp >> 1) & 1u;
    const uint32_t cu_qp_delta_en   = (csp >> 2) & 1u;
    const uint32_t slice_ch_qp_pres = (csp >> 3) & 1u;
    const uint32_t weighted_pred    = (csp >> 4) & 1u;
    const uint32_t weighted_bipred  = (csp >> 5) & 1u;
    const uint32_t transquant_byp   = (csp >> 6) & 1u;
    const uint32_t tiles_en         = (csp >> 7) & 1u;
    const uint32_t wpp_en           = (csp >> 8) & 1u;
    const uint32_t uniform_tiles    = (csp >> 9) & 1u;
    const uint32_t lf_across_tiles  = (csp >> 10) & 1u;
    const uint32_t lf_across_slices = (csp >> 11) & 1u;
    const uint32_t db_override_en   = (csp >> 12) & 1u;
    const uint32_t db_disabled      = (csp >> 13) & 1u;
    const uint32_t lists_mod_pres   = (csp >> 14) & 1u;
    const uint32_t sh_ext_pres      = (csp >> 15) & 1u;

    const uint32_t profile_idc = (bd_luma_m8 > 0u || bd_chroma_m8 > 0u) ? 2u : 1u; /* Main10 : Main */
    const uint32_t max_dpb_m1  = pp->sps_max_dec_pic_buffering_minus1;
    const uint32_t max_reorder = no_reorder ? 0u : max_dpb_m1;

    /* Peek active pps_id from first slice */
    uint32_t pps_id = 0u;
    if (slices && num_slices > 0u &&
        slices[0].BSNALunitDataLocation < bs_len &&
        slices[0].SliceBytesInBuffer > 0u &&
        (size_t)slices[0].BSNALunitDataLocation + (size_t)slices[0].SliceBytesInBuffer <= bs_len) {
        pps_id = a740_dxva_hevc_peek_slice_pps_id(
            bs + slices[0].BSNALunitDataLocation, slices[0].SliceBytesInBuffer);
    } else {
        pps_id = a740_dxva_hevc_peek_slice_pps_id(bs, bs_len);
    }

    size_t pos = 0u;
    A740BitWriter bw;

    /* ---- Synthesize HEVC VPS (NAL type 32 -> 0x40 0x01) ---- */
    uint8_t vps_rbsp[64];
    a740_bw_init(&bw, vps_rbsp, sizeof(vps_rbsp));
    a740_bw_bits(&bw, 0u, 4u);       /* vps_video_parameter_set_id */
    a740_bw_bit(&bw, 1u);            /* vps_base_layer_internal_flag */
    a740_bw_bit(&bw, 1u);            /* vps_base_layer_available_flag */
    a740_bw_bits(&bw, 0u, 6u);       /* vps_max_layers_minus1 */
    a740_bw_bits(&bw, 0u, 3u);       /* vps_max_sub_layers_minus1 */
    a740_bw_bit(&bw, 1u);            /* vps_temporal_id_nesting_flag */
    a740_bw_bits(&bw, 0xFFFFu, 16u); /* vps_reserved_0xffff_16bits */
    a740_dxva_write_hevc_ptl(&bw, profile_idc);
    a740_bw_bit(&bw, 0u);            /* vps_sub_layer_ordering_info_present_flag */
    a740_bw_ue(&bw, max_dpb_m1);
    a740_bw_ue(&bw, max_reorder);
    a740_bw_ue(&bw, 0u);             /* vps_max_latency_increase_plus1 */
    a740_bw_bits(&bw, 0u, 6u);       /* vps_max_layer_id */
    a740_bw_ue(&bw, 0u);             /* vps_num_layer_sets_minus1 */
    a740_bw_bit(&bw, 0u);            /* vps_timing_info_present_flag */
    a740_bw_bit(&bw, 0u);            /* vps_extension_flag */
    a740_bw_rbsp_trailing(&bw);

    size_t vps_len = a740_bw_bytes(&bw);
    const uint8_t vps_hdr[2] = { 0x40u, 0x01u };
    if (vps_len == 0u || !a740_dxva_emit_annexb_nalu(out, out_cap, &pos, vps_hdr, 2u, vps_rbsp, vps_len))
        return 0u;

    /* ---- Synthesize HEVC SPS (NAL type 33 -> 0x42 0x01) ---- */
    uint8_t sps_rbsp[1536];
    a740_bw_init(&bw, sps_rbsp, sizeof(sps_rbsp));
    a740_bw_bits(&bw, 0u, 4u); /* sps_video_parameter_set_id */
    a740_bw_bits(&bw, 0u, 3u); /* sps_max_sub_layers_minus1 */
    a740_bw_bit(&bw, 1u);      /* sps_temporal_id_nesting_flag */
    a740_dxva_write_hevc_ptl(&bw, profile_idc);
    a740_bw_ue(&bw, 0u);       /* sps_seq_parameter_set_id */
    a740_bw_ue(&bw, chroma_fmt_idc);
    if (chroma_fmt_idc == 3u)
        a740_bw_bit(&bw, sep_color_plane);

    uint32_t min_cb_log2 = (uint32_t)pp->log2_min_luma_coding_block_size_minus3 + 3u;
    if (min_cb_log2 > 6u) min_cb_log2 = 6u;
    uint32_t pic_w = (uint32_t)pp->PicWidthInMinCbsY  << min_cb_log2;
    uint32_t pic_h = (uint32_t)pp->PicHeightInMinCbsY << min_cb_log2;
    a740_bw_ue(&bw, pic_w);
    a740_bw_ue(&bw, pic_h);

    uint32_t sub_w = (chroma_fmt_idc == 1u || chroma_fmt_idc == 2u) ? 2u : 1u;
    uint32_t sub_h = (chroma_fmt_idc == 1u) ? 2u : 1u;
    uint32_t conf_r = (coded_width > 0u && coded_width < pic_w) ? ((pic_w - coded_width) / sub_w) : 0u;
    uint32_t conf_b = (coded_height > 0u && coded_height < pic_h) ? ((pic_h - coded_height) / sub_h) : 0u;
    if (conf_r > 0u || conf_b > 0u) {
        a740_bw_bit(&bw, 1u);
        a740_bw_ue(&bw, 0u);
        a740_bw_ue(&bw, conf_r);
        a740_bw_ue(&bw, 0u);
        a740_bw_ue(&bw, conf_b);
    } else {
        a740_bw_bit(&bw, 0u);
    }

    a740_bw_ue(&bw, bd_luma_m8);
    a740_bw_ue(&bw, bd_chroma_m8);
    a740_bw_ue(&bw, log2_max_poc_m4);
    a740_bw_bit(&bw, 0u); /* sps_sub_layer_ordering_info_present_flag */
    a740_bw_ue(&bw, max_dpb_m1);
    a740_bw_ue(&bw, max_reorder);
    a740_bw_ue(&bw, 0u);  /* sps_max_latency_increase_plus1 */
    a740_bw_ue(&bw, pp->log2_min_luma_coding_block_size_minus3);
    a740_bw_ue(&bw, pp->log2_diff_max_min_luma_coding_block_size);
    a740_bw_ue(&bw, pp->log2_min_transform_block_size_minus2);
    a740_bw_ue(&bw, pp->log2_diff_max_min_transform_block_size);
    a740_bw_ue(&bw, pp->max_transform_hierarchy_depth_inter);
    a740_bw_ue(&bw, pp->max_transform_hierarchy_depth_intra);

    a740_bw_bit(&bw, scaling_en);
    if (scaling_en) {
        a740_bw_bit(&bw, qm ? 1u : 0u); /* sps_scaling_list_data_present_flag */
        if (qm)
            a740_dxva_write_hevc_scaling_list_data(&bw, qm);
    }
    a740_bw_bit(&bw, amp_en);
    a740_bw_bit(&bw, sao_en);
    a740_bw_bit(&bw, pcm_en);
    if (pcm_en) {
        a740_bw_bits(&bw, pcm_bd_luma_m1, 4u);
        a740_bw_bits(&bw, pcm_bd_chroma_m1, 4u);
        a740_bw_ue(&bw, pcm_min_cb_m3);
        a740_bw_ue(&bw, pcm_diff_cb);
        a740_bw_bit(&bw, pcm_lf_dis);
    }

    uint32_t n_st_rps = pp->num_short_term_ref_pic_sets;
    if (n_st_rps > 64u) n_st_rps = 64u;
    a740_bw_ue(&bw, n_st_rps);
    for (uint32_t i = 0u; i < n_st_rps; i++) {
        if (i > 0u)
            a740_bw_bit(&bw, 0u); /* inter_ref_pic_set_prediction_flag */
        a740_bw_ue(&bw, 0u);      /* num_negative_pics */
        a740_bw_ue(&bw, 0u);      /* num_positive_pics */
    }

    a740_bw_bit(&bw, ltrp_present);
    if (ltrp_present) {
        uint32_t n_lt = pp->num_long_term_ref_pics_sps;
        if (n_lt > 32u) n_lt = 32u;
        a740_bw_ue(&bw, n_lt);
        for (uint32_t i = 0u; i < n_lt; i++) {
            a740_bw_bits(&bw, 0u, log2_max_poc_m4 + 4u);
            a740_bw_bit(&bw, 0u);
        }
    }
    a740_bw_bit(&bw, sps_tmvp_en);
    a740_bw_bit(&bw, strong_smooth);
    a740_bw_bit(&bw, 0u); /* vui_parameters_present_flag */
    a740_bw_bit(&bw, 0u); /* sps_extension_present_flag */
    a740_bw_rbsp_trailing(&bw);

    size_t sps_len = a740_bw_bytes(&bw);
    const uint8_t sps_hdr[2] = { 0x42u, 0x01u };
    if (sps_len == 0u || !a740_dxva_emit_annexb_nalu(out, out_cap, &pos, sps_hdr, 2u, sps_rbsp, sps_len))
        return 0u;

    /* ---- Synthesize HEVC PPS (NAL type 34 -> 0x44 0x01) ---- */
    uint8_t pps_rbsp[256];
    a740_bw_init(&bw, pps_rbsp, sizeof(pps_rbsp));
    a740_bw_ue(&bw, pps_id);
    a740_bw_ue(&bw, 0u); /* pps_seq_parameter_set_id */
    a740_bw_bit(&bw, dep_slices_en);
    a740_bw_bit(&bw, out_flag_pres);
    a740_bw_bits(&bw, extra_sh_bits, 3u);
    a740_bw_bit(&bw, sign_hiding_en);
    a740_bw_bit(&bw, cabac_init_pres);
    a740_bw_ue(&bw, pp->num_ref_idx_l0_default_active_minus1);
    a740_bw_ue(&bw, pp->num_ref_idx_l1_default_active_minus1);
    a740_bw_se(&bw, pp->init_qp_minus26);
    a740_bw_bit(&bw, constr_intra);
    a740_bw_bit(&bw, xform_skip_en);
    a740_bw_bit(&bw, cu_qp_delta_en);
    if (cu_qp_delta_en)
        a740_bw_ue(&bw, pp->diff_cu_qp_delta_depth);
    a740_bw_se(&bw, pp->pps_cb_qp_offset);
    a740_bw_se(&bw, pp->pps_cr_qp_offset);
    a740_bw_bit(&bw, slice_ch_qp_pres);
    a740_bw_bit(&bw, weighted_pred);
    a740_bw_bit(&bw, weighted_bipred);
    a740_bw_bit(&bw, transquant_byp);
    a740_bw_bit(&bw, tiles_en);
    a740_bw_bit(&bw, wpp_en);
    if (tiles_en) {
        uint32_t cols_m1 = pp->num_tile_columns_minus1;
        uint32_t rows_m1 = pp->num_tile_rows_minus1;
        if (cols_m1 > 19u) cols_m1 = 19u;
        if (rows_m1 > 21u) rows_m1 = 21u;
        a740_bw_ue(&bw, cols_m1);
        a740_bw_ue(&bw, rows_m1);
        a740_bw_bit(&bw, uniform_tiles);
        if (!uniform_tiles) {
            for (uint32_t c = 0u; c < cols_m1; c++)
                a740_bw_ue(&bw, pp->column_width_minus1[c]);
            for (uint32_t r = 0u; r < rows_m1; r++)
                a740_bw_ue(&bw, pp->row_height_minus1[r]);
        }
        a740_bw_bit(&bw, lf_across_tiles);
    }
    a740_bw_bit(&bw, lf_across_slices);

    const uint32_t db_ctrl_pres = (db_override_en || db_disabled ||
                                   pp->pps_beta_offset_div2 != 0 ||
                                   pp->pps_tc_offset_div2 != 0) ? 1u : 0u;
    a740_bw_bit(&bw, db_ctrl_pres);
    if (db_ctrl_pres) {
        a740_bw_bit(&bw, db_override_en);
        a740_bw_bit(&bw, db_disabled);
        if (!db_disabled) {
            a740_bw_se(&bw, pp->pps_beta_offset_div2);
            a740_bw_se(&bw, pp->pps_tc_offset_div2);
        }
    }
    a740_bw_bit(&bw, 0u); /* pps_scaling_list_data_present_flag */
    a740_bw_bit(&bw, lists_mod_pres);
    a740_bw_ue(&bw, pp->log2_parallel_merge_level_minus2);
    a740_bw_bit(&bw, sh_ext_pres);
    a740_bw_bit(&bw, 0u); /* pps_extension_present_flag */
    a740_bw_rbsp_trailing(&bw);

    size_t pps_len = a740_bw_bytes(&bw);
    const uint8_t pps_hdr[2] = { 0x44u, 0x01u };
    if (pps_len == 0u || !a740_dxva_emit_annexb_nalu(out, out_cap, &pos, pps_hdr, 2u, pps_rbsp, pps_len))
        return 0u;

    /* ---- Emit slices using DXVA_Slice_HEVC_Short ---- */
    if (slices && num_slices > 0u) {
        size_t emitted = 0u;
        for (size_t i = 0u; i < num_slices; i++) {
            size_t loc = slices[i].BSNALunitDataLocation;
            size_t sln = slices[i].SliceBytesInBuffer;
            if (sln == 0u || loc > bs_len || sln > bs_len - loc)
                continue;
            if (!a740_dxva_emit_slice_annexb(out, out_cap, &pos, bs + loc, sln))
                return 0u;
            emitted++;
        }
        if (emitted == 0u)
            return 0u;
    } else {
        if (!a740_dxva_emit_slice_annexb(out, out_cap, &pos, bs, bs_len))
            return 0u;
    }

    return pos;
}

/* =========================================================================
 * AV1 Sequence Header OBU Detection & Synthesizer + VP9 Passthrough
 * ========================================================================= */
static inline bool a740_dxva_av1_has_seq_hdr(const uint8_t *bs, size_t len) {
    size_t pos = 0u;
    while (pos < len) {
        uint8_t hdr = bs[pos++];
        if (hdr & 0x80u) /* obu_forbidden_bit must be 0 */
            return false;
        uint8_t obu_type = (uint8_t)((hdr >> 3) & 0x0Fu);
        bool has_ext     = ((hdr >> 2) & 1u) != 0u;
        bool has_size    = ((hdr >> 1) & 1u) != 0u;
        if (obu_type == 1u) /* OBU_SEQUENCE_HEADER */
            return true;
        if (has_ext) {
            if (pos >= len) return false;
            pos++;
        }
        if (!has_size)
            return false;
        uint64_t obu_size = 0u;
        unsigned shift = 0u;
        bool leb_ok = false;
        for (unsigned i = 0u; i < 8u && pos < len; i++) {
            uint8_t b = bs[pos++];
            obu_size |= ((uint64_t)(b & 0x7Fu)) << shift;
            shift += 7u;
            if ((b & 0x80u) == 0u) {
                leb_ok = true;
                break;
            }
        }
        if (!leb_ok || obu_size > (uint64_t)(len - pos))
            return false;
        pos += (size_t)obu_size;
    }
    return false;
}

static inline unsigned a740_dxva_bits_needed_u32(uint32_t v) {
    unsigned n = 1u;
    while (n < 16u && (1u << n) <= v)
        n++;
    return n;
}

static inline size_t a740_dxva_synth_av1(
    const A740DxvaPicParamsAV1Head *pp,
    const uint8_t                  *bs,
    size_t                          bs_len,
    uint8_t                        *out,
    size_t                          out_cap)
{
    if (!bs || bs_len == 0u || !out || out_cap == 0u)
        return 0u;

    /* Passthrough if bitstream already contains an OBU_SEQUENCE_HEADER */
    if (!pp || a740_dxva_av1_has_seq_hdr(bs, bs_len)) {
        if (bs_len > out_cap)
            return 0u;
        memcpy(out, bs, bs_len);
        return bs_len;
    }

    uint32_t max_w = pp->max_width  ? pp->max_width  : pp->width;
    uint32_t max_h = pp->max_height ? pp->max_height : pp->height;
    if (max_w == 0u || max_h == 0u) {
        if (bs_len > out_cap)
            return 0u;
        memcpy(out, bs, bs_len);
        return bs_len;
    }

    const uint32_t cf  = pp->CodingParamToolFlags;
    const uint8_t  ff  = pp->FormatAndPictureInfoFlags;
    const uint32_t use_128_sb         = (cf >> 0) & 1u;
    const uint32_t intra_edge_filter  = (cf >> 1) & 1u;
    const uint32_t interintra         = (cf >> 2) & 1u;
    const uint32_t masked_comp        = (cf >> 3) & 1u;
    const uint32_t warped_motion      = (cf >> 4) & 1u;
    const uint32_t dual_filter        = (cf >> 5) & 1u;
    const uint32_t jnt_comp           = (cf >> 6) & 1u;
    const uint32_t screen_tools       = (cf >> 7) & 1u;
    const uint32_t integer_mv         = (cf >> 8) & 1u;
    const uint32_t cdef_en            = (cf >> 9) & 1u;
    const uint32_t restoration_en     = (cf >> 10) & 1u;
    const uint32_t film_grain_en      = (cf >> 11) & 1u;
    const uint32_t filter_intra       = (cf >> 15) & 1u;
    const uint32_t superres_en        = (cf >> 21) & 1u;
    const uint32_t enable_ref_mvs     = (cf >> 25) & 1u;

    const uint32_t sub_x              = (ff >> 4) & 1u;
    const uint32_t sub_y              = (ff >> 5) & 1u;
    const uint32_t mono_chrome        = (ff >> 6) & 1u;
    const uint32_t seq_profile        = pp->seq_profile & 7u;
    const uint32_t enable_order_hint  = (pp->order_hint_bits > 0u) ? 1u : 0u;
    const uint32_t order_hint_m1      = enable_order_hint ? ((uint32_t)(pp->order_hint_bits - 1u) & 7u) : 0u;

    uint32_t w_m1 = max_w - 1u;
    uint32_t h_m1 = max_h - 1u;
    unsigned w_bits = a740_dxva_bits_needed_u32(w_m1);
    unsigned h_bits = a740_dxva_bits_needed_u32(h_m1);

    uint8_t seq_payload[32];
    A740BitWriter bw;
    a740_bw_init(&bw, seq_payload, sizeof(seq_payload));

    a740_bw_bits(&bw, seq_profile, 3u);
    a740_bw_bit(&bw, 0u);  /* still_picture */
    a740_bw_bit(&bw, 0u);  /* reduced_still_picture_header */
    a740_bw_bit(&bw, 0u);  /* timing_info_present_flag */
    a740_bw_bit(&bw, 0u);  /* initial_display_delay_present_flag */
    a740_bw_bits(&bw, 0u, 5u);   /* operating_points_cnt_minus_1 */
    a740_bw_bits(&bw, 0u, 12u);  /* operating_point_idc[0] */
    a740_bw_bits(&bw, 13u, 5u);  /* seq_level_idx[0] = 5.1 */
    a740_bw_bit(&bw, 0u);        /* seq_tier[0] */

    a740_bw_bits(&bw, w_bits - 1u, 4u);
    a740_bw_bits(&bw, h_bits - 1u, 4u);
    a740_bw_bits(&bw, w_m1, w_bits);
    a740_bw_bits(&bw, h_m1, h_bits);
    a740_bw_bit(&bw, 0u); /* frame_id_numbers_present_flag */

    a740_bw_bit(&bw, use_128_sb);
    a740_bw_bit(&bw, filter_intra);
    a740_bw_bit(&bw, intra_edge_filter);
    a740_bw_bit(&bw, interintra);
    a740_bw_bit(&bw, masked_comp);
    a740_bw_bit(&bw, warped_motion);
    a740_bw_bit(&bw, dual_filter);
    a740_bw_bit(&bw, enable_order_hint);
    if (enable_order_hint) {
        a740_bw_bit(&bw, jnt_comp);
        a740_bw_bit(&bw, enable_ref_mvs);
    }
    a740_bw_bit(&bw, 0u); /* seq_choose_screen_content_tools */
    a740_bw_bit(&bw, screen_tools);
    if (screen_tools) {
        a740_bw_bit(&bw, 0u); /* seq_choose_integer_mv */
        a740_bw_bit(&bw, integer_mv);
    }
    if (enable_order_hint)
        a740_bw_bits(&bw, order_hint_m1, 3u);

    a740_bw_bit(&bw, superres_en);
    a740_bw_bit(&bw, cdef_en);
    a740_bw_bit(&bw, restoration_en);

    /* color_config() (AV1 spec §5.5.2) */
    uint32_t high_bd = (pp->bitdepth > 8u) ? 1u : 0u;
    a740_bw_bit(&bw, high_bd);
    if (seq_profile == 2u && high_bd)
        a740_bw_bit(&bw, (pp->bitdepth >= 12u) ? 1u : 0u);
    if (seq_profile != 1u)
        a740_bw_bit(&bw, mono_chrome);
    a740_bw_bit(&bw, 0u); /* color_description_present_flag */
    if (mono_chrome) {
        a740_bw_bit(&bw, 0u); /* color_range */
    } else {
        a740_bw_bit(&bw, 0u); /* color_range */
        uint32_t eff_sub_x = (seq_profile == 0u) ? 1u : (seq_profile == 1u ? 0u : sub_x);
        uint32_t eff_sub_y = (seq_profile == 0u) ? 1u : (seq_profile == 1u ? 0u : sub_y);
        if (seq_profile == 2u && pp->bitdepth >= 12u) {
            a740_bw_bit(&bw, sub_x);
            if (sub_x)
                a740_bw_bit(&bw, sub_y);
        }
        if (eff_sub_x && eff_sub_y)
            a740_bw_bits(&bw, 0u, 2u); /* chroma_sample_position = CSP_UNKNOWN */
        a740_bw_bit(&bw, 0u); /* separate_uv_delta_q */
    }
    a740_bw_bit(&bw, film_grain_en);
    a740_bw_rbsp_trailing(&bw);

    size_t seq_len = a740_bw_bytes(&bw);
    if (seq_len == 0u || seq_len >= 128u || (2u + seq_len + bs_len) > out_cap)
        return 0u;

    /* OBU header: forbidden=0, type=1 (OBU_SEQUENCE_HEADER), ext=0, has_size=1 -> 0x0A */
    out[0] = 0x0Au;
    out[1] = (uint8_t)seq_len; /* single-byte LEB128 since seq_len < 128 */
    memcpy(out + 2u, seq_payload, seq_len);
    memcpy(out + 2u + seq_len, bs, bs_len);
    return 2u + seq_len + bs_len;
}

/* =========================================================================
 * Full Stateful DXVA AV1 -> OBU Frame Synthesizer (AV1 Spec v1.0.0)
 *
 * Reconstructs OBU_TEMPORAL_DELIMITER + OBU_SEQUENCE_HEADER + OBU_FRAME
 * (uncompressed_header + byte_alignment + tile_group_obu) from DXVA_PicParams_AV1
 * and DXVA_Tile_AV1[], maintaining an exact shadow of Iris v3's 8-slot AV1 DPB
 * (tex_idx, order_hint, global motion params) with slot remapping so SM8550
 * Iris v3 hardware decodes DXVA AV1 streams (Edge/Chrome/FFmpeg) bit-accurately.
 * ========================================================================= */
typedef struct A740DxvaAv1Slot {
    uint8_t  valid;
    uint8_t  tex_idx;
    uint8_t  order_hint;
    uint32_t width;
    uint32_t height;
    uint64_t last_use_seq;
    int32_t  gm_params[7][6];
} A740DxvaAv1Slot;

typedef struct A740DxvaAv1State {
    bool            seq_sent;
    uint32_t        seq_max_w;
    uint32_t        seq_max_h;
    uint8_t         seq_profile;
    uint8_t         seq_bitdepth;
    uint8_t         seq_order_hint_bits;
    uint8_t         seq_sub_x;
    uint8_t         seq_sub_y;
    uint8_t         seq_mono;
    uint32_t        seq_tools_key;
    uint64_t        decode_seq;
    uint32_t        ref_miss_count;
    A740DxvaAv1Slot slots[8];
} A740DxvaAv1State;

static inline void a740_av1_gm_set_identity(int32_t gm[7][6]) {
    for (int r = 0; r < 7; r++) {
        gm[r][0] = 0;
        gm[r][1] = 0;
        gm[r][2] = (1 << 16);
        gm[r][3] = 0;
        gm[r][4] = 0;
        gm[r][5] = (1 << 16);
    }
}

static inline size_t a740_av1_write_seq_hdr_obu(
    const A740DxvaPicParamsAV1 *pp,
    uint8_t                    *out,
    size_t                      out_cap)
{
    uint32_t max_w = pp->max_width  ? pp->max_width  : pp->width;
    uint32_t max_h = pp->max_height ? pp->max_height : pp->height;
    if (max_w == 0u || max_h == 0u)
        return 0u;

    const uint32_t cf  = pp->CodingParamToolFlags;
    const uint8_t  ff  = pp->FormatAndPictureInfoFlags;
    const uint32_t use_128_sb        = (cf >> 0) & 1u;
    const uint32_t intra_edge_filter = (cf >> 1) & 1u;
    const uint32_t interintra        = (cf >> 2) & 1u;
    const uint32_t masked_comp       = (cf >> 3) & 1u;
    const uint32_t dual_filter       = (cf >> 5) & 1u;
    const uint32_t jnt_comp          = (cf >> 6) & 1u;
    const uint32_t cdef_en           = (cf >> 9) & 1u;
    const uint32_t restoration_en    = (cf >> 10) & 1u;
    const uint32_t film_grain_en     = (cf >> 11) & 1u;
    const uint32_t filter_intra      = (cf >> 15) & 1u;
    const uint32_t enable_ref_mvs    = (cf >> 25) & 1u;

    const uint32_t sub_x             = (ff >> 4) & 1u;
    const uint32_t sub_y             = (ff >> 5) & 1u;
    const uint32_t mono_chrome       = (ff >> 6) & 1u;
    const uint32_t seq_profile       = pp->seq_profile & 7u;
    const uint32_t enable_order_hint = (pp->order_hint_bits > 0u) ? 1u : 0u;
    const uint32_t order_hint_m1     = enable_order_hint ? ((uint32_t)(pp->order_hint_bits - 1u) & 7u) : 0u;

    uint32_t w_m1   = max_w - 1u;
    uint32_t h_m1   = max_h - 1u;
    unsigned w_bits = a740_dxva_bits_needed_u32(w_m1);
    unsigned h_bits = a740_dxva_bits_needed_u32(h_m1);

    uint8_t seq_payload[48];
    A740BitWriter bw;
    a740_bw_init(&bw, seq_payload, sizeof(seq_payload));

    a740_bw_bits(&bw, seq_profile, 3u);
    a740_bw_bit(&bw, 0u);          /* still_picture */
    a740_bw_bit(&bw, 0u);          /* reduced_still_picture_header */
    a740_bw_bit(&bw, 0u);          /* timing_info_present_flag */
    a740_bw_bit(&bw, 0u);          /* initial_display_delay_present_flag */
    a740_bw_bits(&bw, 0u, 5u);     /* operating_points_cnt_minus_1 */
    a740_bw_bits(&bw, 0u, 12u);    /* operating_point_idc[0] */
    a740_bw_bits(&bw, 15u, 5u);    /* seq_level_idx[0] = 5.3 (covers up to 4K60) */
    a740_bw_bit(&bw, 0u);          /* seq_tier[0] */

    a740_bw_bits(&bw, w_bits - 1u, 4u);
    a740_bw_bits(&bw, h_bits - 1u, 4u);
    a740_bw_bits(&bw, w_m1, w_bits);
    a740_bw_bits(&bw, h_m1, h_bits);
    a740_bw_bit(&bw, 0u);          /* frame_id_numbers_present_flag */

    a740_bw_bit(&bw, use_128_sb);
    a740_bw_bit(&bw, filter_intra);
    a740_bw_bit(&bw, intra_edge_filter);
    a740_bw_bit(&bw, interintra);
    a740_bw_bit(&bw, masked_comp);
    /* Always enable per-frame selectable tools at sequence level so inter frames
     * can freely toggle warped_motion, screen_content_tools, integer_mv, superres. */
    a740_bw_bit(&bw, 1u);          /* enable_warped_motion */
    a740_bw_bit(&bw, dual_filter);
    a740_bw_bit(&bw, enable_order_hint);
    if (enable_order_hint) {
        a740_bw_bit(&bw, jnt_comp);
        a740_bw_bit(&bw, enable_ref_mvs);
    }
    a740_bw_bit(&bw, 1u);          /* seq_choose_screen_content_tools = SELECT */
    a740_bw_bit(&bw, 1u);          /* seq_choose_integer_mv = SELECT */
    if (enable_order_hint)
        a740_bw_bits(&bw, order_hint_m1, 3u);

    a740_bw_bit(&bw, 1u);          /* enable_superres (per-frame selectable) */
    a740_bw_bit(&bw, cdef_en);
    a740_bw_bit(&bw, restoration_en);

    /* color_config() (AV1 spec §5.5.2) */
    uint32_t high_bd = (pp->bitdepth > 8u) ? 1u : 0u;
    a740_bw_bit(&bw, high_bd);
    if (seq_profile == 2u && high_bd)
        a740_bw_bit(&bw, (pp->bitdepth >= 12u) ? 1u : 0u);
    if (seq_profile != 1u)
        a740_bw_bit(&bw, mono_chrome);
    a740_bw_bit(&bw, 0u);          /* color_description_present_flag */
    if (mono_chrome) {
        a740_bw_bit(&bw, 0u);      /* color_range */
    } else {
        a740_bw_bit(&bw, 0u);      /* color_range */
        uint32_t eff_sub_x = (seq_profile == 0u) ? 1u : (seq_profile == 1u ? 0u : sub_x);
        uint32_t eff_sub_y = (seq_profile == 0u) ? 1u : (seq_profile == 1u ? 0u : sub_y);
        if (seq_profile == 2u && pp->bitdepth >= 12u) {
            a740_bw_bit(&bw, sub_x);
            if (sub_x)
                a740_bw_bit(&bw, sub_y);
        }
        if (eff_sub_x && eff_sub_y)
            a740_bw_bits(&bw, 0u, 2u); /* chroma_sample_position = CSP_UNKNOWN */
        a740_bw_bit(&bw, 1u);          /* separate_uv_delta_q = 1 (allow distinct U/V deltas & QMs) */
    }
    a740_bw_bit(&bw, film_grain_en);
    a740_bw_rbsp_trailing(&bw);

    size_t seq_len = a740_bw_bytes(&bw);
    if (seq_len == 0u || seq_len >= 128u || (2u + seq_len) > out_cap)
        return 0u;

    out[0] = 0x0Au; /* OBU_SEQUENCE_HEADER, has_size=1 */
    out[1] = (uint8_t)seq_len;
    memcpy(out + 2u, seq_payload, seq_len);
    return 2u + seq_len;
}

static inline uint8_t a740_dxva_av1_recover_refresh_flags(
    const A740DxvaPicParamsAV1 *prev_pp,
    const A740DxvaPicParamsAV1 *next_pp)
{
    if (!prev_pp || !next_pp)
        return 0u;
    uint32_t next_ft   = next_pp->FormatAndPictureInfoFlags & 3u;
    uint32_t next_show = (next_pp->FormatAndPictureInfoFlags >> 2) & 1u;
    if (next_ft == 0u && next_show == 1u)
        return 0u; /* Next frame is KEY+show=1 which resets all 8 slots anyway */
    uint8_t prev_tex = prev_pp->CurrPicTextureIndex;
    if (prev_tex == 0xFFu)
        return 0u;
    uint8_t flags = 0u;
    for (int s = 0; s < 8; s++) {
        if (next_pp->RefFrameMapTextureIndex[s] == prev_tex)
            flags |= (uint8_t)(1u << s);
    }
    return flags;
}

static inline size_t a740_dxva_synth_av1_frame_ex(
    A740DxvaAv1State           *st,
    const A740DxvaPicParamsAV1 *pp,
    const A740DxvaTileAV1      *tiles,
    size_t                      num_tiles,
    const uint8_t              *bs,
    size_t                      bs_len,
    uint8_t                    *out,
    size_t                      out_cap,
    int32_t                     explicit_refresh_flags,
    uint8_t                    *out_used_refresh_flags)
{
    if (out_used_refresh_flags)
        *out_used_refresh_flags = 0u;
    if (!st || !pp || !bs || bs_len == 0u || !out || out_cap < 64u)
        return 0u;

    /* Backwards-compatible OBU passthrough if caller supplied no DXVA_Tile_AV1 entries */
    if (!tiles || num_tiles == 0u) {
        return a740_dxva_synth_av1(
            (const A740DxvaPicParamsAV1Head *)pp, bs, bs_len, out, out_cap);
    }

    uint32_t max_w = pp->max_width  ? pp->max_width  : pp->width;
    uint32_t max_h = pp->max_height ? pp->max_height : pp->height;
    uint32_t cur_w = pp->width      ? pp->width      : max_w;
    uint32_t cur_h = pp->height     ? pp->height     : max_h;
    if (max_w == 0u || max_h == 0u || cur_w == 0u || cur_h == 0u)
        return 0u;

    const uint32_t cf = pp->CodingParamToolFlags;
    const uint8_t  ff = pp->FormatAndPictureInfoFlags;

    const uint32_t use_128_sb              = (cf >> 0) & 1u;
    const uint32_t intra_edge_filter       = (cf >> 1) & 1u;
    const uint32_t interintra              = (cf >> 2) & 1u;
    const uint32_t masked_comp             = (cf >> 3) & 1u;
    const uint32_t allow_warped_motion     = (cf >> 4) & 1u;
    const uint32_t dual_filter             = (cf >> 5) & 1u;
    const uint32_t jnt_comp                = (cf >> 6) & 1u;
    const uint32_t screen_content_tools    = (cf >> 7) & 1u;
    const uint32_t force_integer_mv_in     = (cf >> 8) & 1u;
    const uint32_t seq_cdef                = (cf >> 9) & 1u;
    const uint32_t seq_restoration         = (cf >> 10) & 1u;
    const uint32_t seq_film_grain          = (cf >> 11) & 1u;
    const uint32_t allow_intrabc           = (cf >> 12) & 1u;
    const uint32_t allow_high_prec_mv      = (cf >> 13) & 1u;
    const uint32_t switchable_motion_mode  = (cf >> 14) & 1u;
    const uint32_t filter_intra            = (cf >> 15) & 1u;
    const uint32_t disable_fe_update_cdf   = (cf >> 16) & 1u;
    const uint32_t disable_cdf_update      = (cf >> 17) & 1u;
    const uint32_t reference_select        = (cf >> 18) & 1u;
    const uint32_t skip_mode_present       = (cf >> 19) & 1u;
    const uint32_t reduced_tx_set          = (cf >> 20) & 1u;
    const uint32_t use_superres            = (cf >> 21) & 1u;
    const uint32_t tx_mode                 = (cf >> 22) & 3u;
    const uint32_t use_ref_frame_mvs       = (cf >> 24) & 1u;
    const uint32_t enable_ref_frame_mvs    = (cf >> 25) & 1u;
    const uint32_t reference_frame_update  = (cf >> 26) & 1u;

    const uint32_t frame_type      = ff & 3u; /* 0=KEY, 1=INTER, 2=INTRA_ONLY, 3=SWITCH */
    const uint32_t orig_show_frame = (ff >> 2) & 1u;
    const uint32_t orig_showable   = (ff >> 3) & 1u;
    const uint32_t sub_x           = (ff >> 4) & 1u;
    const uint32_t sub_y           = (ff >> 5) & 1u;
    const uint32_t mono_chrome     = (ff >> 6) & 1u;
    const uint32_t seq_profile     = pp->seq_profile & 7u;
    const uint32_t num_planes      = mono_chrome ? 1u : 3u;
    const uint32_t order_hint_bits = (pp->order_hint_bits <= 8u) ? (uint32_t)pp->order_hint_bits : 8u;
    const uint32_t enable_oh       = (order_hint_bits > 0u) ? 1u : 0u;
    const bool     frame_is_intra  = (frame_type == 0u || frame_type == 2u);

    /* For INTER / INTRA_ONLY hidden frames (show_frame == 0), set show_frame = 1 in the
     * synthesized OBU so Iris v3 always outputs the decoded surface into Chromium's DPB
     * texture slice immediately (zero effect on entropy/prediction/reconstruction; avoids
     * uninitialized green slices when Chromium later displays them via show_existing_frame). */
    const uint32_t emit_show_frame = (frame_type == 1u || frame_type == 2u) ? 1u : orig_show_frame;
    const uint32_t emit_showable   = emit_show_frame ? ((frame_type != 0u) ? 1u : 0u) : orig_showable;
    const uint32_t error_resilient = (frame_type == 3u || (frame_type == 0u && emit_show_frame)) ? 1u : 0u;

    st->decode_seq++;

    /* Track whether we must emit OBU_SEQUENCE_HEADER */
    uint32_t tools_key = (use_128_sb << 0) | (intra_edge_filter << 1) | (interintra << 2) |
                         (masked_comp << 3) | (dual_filter << 5) | (jnt_comp << 6) |
                         (seq_cdef << 9) | (seq_restoration << 10) | (seq_film_grain << 11) |
                         (filter_intra << 15) | (enable_ref_frame_mvs << 25);
    bool seq_changed = !st->seq_sent ||
                       st->seq_max_w != max_w || st->seq_max_h != max_h ||
                       st->seq_profile != (uint8_t)seq_profile ||
                       st->seq_bitdepth != pp->bitdepth ||
                       st->seq_order_hint_bits != (uint8_t)order_hint_bits ||
                       st->seq_sub_x != (uint8_t)sub_x || st->seq_sub_y != (uint8_t)sub_y ||
                       st->seq_mono != (uint8_t)mono_chrome ||
                       st->seq_tools_key != tools_key;
    bool emit_seq = seq_changed || (frame_type == 0u);

    /* If KEY_FRAME && show_frame, reset shadow DPB slots before decoding (AV1 spec §5.9.2) */
    if (frame_type == 0u && emit_show_frame) {
        memset(st->slots, 0, sizeof(st->slots));
        for (int s = 0; s < 8; s++)
            st->slots[s].tex_idx = 0xFFu;
    }

    /* Map host ref_frame_idx[0..6] -> Iris internal DPB slot indices [0..7] */
    uint8_t iris_ref_idx[7] = { 0u, 0u, 0u, 0u, 0u, 0u, 0u };
    uint8_t used_slot_mask = 0u;
    if (!frame_is_intra) {
        for (int r = 0; r < 7; r++) {
            uint8_t host_slot = pp->frame_refs[r].Index;
            uint8_t want_tex  = (host_slot < 8u) ? pp->RefFrameMapTextureIndex[host_slot] : 0xFFu;
            int found = -1;
            if (want_tex != 0xFFu) {
                /* Prefer identical slot index if it already holds want_tex */
                if (host_slot < 8u && st->slots[host_slot].valid && st->slots[host_slot].tex_idx == want_tex) {
                    found = (int)host_slot;
                } else {
                    for (int s = 0; s < 8; s++) {
                        if (st->slots[s].valid && st->slots[s].tex_idx == want_tex) {
                            found = s;
                            break;
                        }
                    }
                }
            }
            if (found < 0) {
                if (want_tex != 0xFFu)
                    st->ref_miss_count++;
                /* Fall back to host_slot if valid, else first valid slot */
                if (host_slot < 8u && st->slots[host_slot].valid) {
                    found = (int)host_slot;
                } else {
                    found = 0;
                    for (int s = 0; s < 8; s++) {
                        if (st->slots[s].valid) { found = s; break; }
                    }
                }
            }
            iris_ref_idx[r] = (uint8_t)found;
            used_slot_mask |= (uint8_t)(1u << found);
            st->slots[found].last_use_seq = st->decode_seq;
        }
    }

    /* Determine effective primary_ref_frame (0..6 or 7=PRIMARY_REF_NONE) */
    uint32_t eff_primary_ref = (frame_is_intra || error_resilient)
                                   ? 7u
                                   : ((pp->primary_ref_frame < 7u) ? (uint32_t)pp->primary_ref_frame : 7u);
    if (eff_primary_ref < 7u && !st->slots[iris_ref_idx[eff_primary_ref]].valid)
        eff_primary_ref = 7u;

    /* Determine refresh_frame_flags (which Iris DPB slot(s) store the decoded frame).
     * When explicit_refresh_flags >= 0 (recovered exactly by diffing next_pp->RefFrameMapTextureIndex
     * against prev_pp->CurrPicTextureIndex), Iris's 8-slot DPB stays 1:1 identical to host with 0 misses.
     * On an early flush (explicit_refresh_flags < 0), NEVER evict a live reference slot: only write to
     * an empty/self-overwritten/dead/duplicate slot, otherwise emit 0x00 (protecting all 8 live refs). */
    uint8_t refresh_flags = 0u;
    if (frame_type == 3u || (frame_type == 0u && emit_show_frame)) {
        refresh_flags = 0xFFu;
    } else if (explicit_refresh_flags >= 0) {
        refresh_flags = (uint8_t)(explicit_refresh_flags & 0xFF);
    } else if (reference_frame_update == 0u) {
        refresh_flags = 0x00u;
    } else {
        int pick = -1;
        /* Priority 0: invalid/empty slot */
        for (int s = 0; s < 8; s++) {
            if (!st->slots[s].valid) { pick = s; break; }
        }
        /* Priority 0.5: slot holding CurrPicTextureIndex (host is overwriting that surface!) */
        if (pick < 0 && pp->CurrPicTextureIndex != 0xFFu) {
            for (int s = 0; s < 8; s++) {
                if (st->slots[s].valid && st->slots[s].tex_idx == pp->CurrPicTextureIndex) {
                    pick = s;
                    break;
                }
            }
        }
        /* Priority 1: dead slot (its tex_idx is no longer in host RefFrameMapTextureIndex[0..7]) */
        if (pick < 0) {
            uint64_t best_seq = UINT64_MAX;
            for (int s = 0; s < 8; s++) {
                bool alive = false;
                for (int h = 0; h < 8; h++) {
                    if (pp->RefFrameMapTextureIndex[h] == st->slots[s].tex_idx) {
                        alive = true;
                        break;
                    }
                }
                if (!alive && st->slots[s].last_use_seq < best_seq) {
                    best_seq = st->slots[s].last_use_seq;
                    pick = s;
                }
            }
        }
        /* Priority 2: duplicate slot (another slot holds the exact same tex_idx & order_hint) */
        if (pick < 0) {
            for (int s = 0; s < 8 && pick < 0; s++) {
                for (int s2 = s + 1; s2 < 8; s2++) {
                    if (st->slots[s].tex_idx == st->slots[s2].tex_idx &&
                        st->slots[s].order_hint == st->slots[s2].order_hint) {
                        pick = ((used_slot_mask & (1u << s2)) == 0u) ? s2 : s;
                        break;
                    }
                }
            }
        }
        /* If all 8 slots are distinct & alive, emit 0x00 (never evict a live ref on early flush!) */
        refresh_flags = (pick >= 0) ? (uint8_t)(1u << (pick & 7)) : 0x00u;
    }
    if (out_used_refresh_flags)
        *out_used_refresh_flags = refresh_flags;

    /* =====================================================================
     * Build uncompressed_header() + byte_alignment() into fh_buf
     * ===================================================================== */
    uint8_t fh_buf[2048];
    A740BitWriter bw;
    a740_bw_init(&bw, fh_buf, sizeof(fh_buf));

    a740_bw_bit(&bw, 0u);                  /* show_existing_frame = 0 */
    a740_bw_bits(&bw, frame_type, 2u);     /* frame_type */
    a740_bw_bit(&bw, emit_show_frame);     /* show_frame */
    if (!emit_show_frame)
        a740_bw_bit(&bw, emit_showable);   /* showable_frame */
    if (!error_resilient)
        a740_bw_bit(&bw, 0u);              /* error_resilient_mode = 0 */

    a740_bw_bit(&bw, disable_cdf_update);
    a740_bw_bit(&bw, screen_content_tools); /* allow_screen_content_tools */
    uint32_t eff_force_int_mv = 0u;
    if (screen_content_tools) {
        eff_force_int_mv = force_integer_mv_in;
        a740_bw_bit(&bw, eff_force_int_mv); /* force_integer_mv */
    }
    if (frame_is_intra)
        eff_force_int_mv = 1u;

    uint32_t frame_size_override = (frame_type == 3u)
                                       ? 1u
                                       : ((cur_w != max_w || cur_h != max_h) ? 1u : 0u);
    if (frame_type != 3u)
        a740_bw_bit(&bw, frame_size_override);

    if (enable_oh)
        a740_bw_bits(&bw, pp->order_hint, order_hint_bits);

    if (!frame_is_intra && !error_resilient)
        a740_bw_bits(&bw, eff_primary_ref, 3u);

    if (!(frame_type == 3u || (frame_type == 0u && emit_show_frame)))
        a740_bw_bits(&bw, refresh_flags, 8u);

    if ((!frame_is_intra || refresh_flags != 0xFFu) && enable_oh && error_resilient) {
        for (int s = 0; s < 8; s++)
            a740_bw_bits(&bw, st->slots[s].order_hint, order_hint_bits);
    }

    uint32_t sr_denom = (use_superres && pp->superres_denom >= 9u && pp->superres_denom <= 16u)
                            ? (uint32_t)pp->superres_denom
                            : 8u;
    uint32_t eff_superres = (sr_denom > 8u) ? 1u : 0u;
    uint32_t coded_w = eff_superres ? ((cur_w * 8u + sr_denom / 2u) / sr_denom) : cur_w;
    uint32_t coded_h = cur_h;
    unsigned w_bits = a740_dxva_bits_needed_u32(max_w - 1u);
    unsigned h_bits = a740_dxva_bits_needed_u32(max_h - 1u);
    uint32_t eff_intrabc = 0u;

    if (frame_is_intra) {
        if (frame_size_override) {
            a740_bw_bits(&bw, cur_w - 1u, w_bits);
            a740_bw_bits(&bw, cur_h - 1u, h_bits);
        }
        a740_bw_bit(&bw, eff_superres);
        if (eff_superres)
            a740_bw_bits(&bw, sr_denom - 9u, 3u);
        a740_bw_bit(&bw, 0u); /* render_and_frame_size_different = 0 */
        if (screen_content_tools && !eff_superres) {
            eff_intrabc = allow_intrabc;
            a740_bw_bit(&bw, eff_intrabc);
        }
    } else {
        if (enable_oh)
            a740_bw_bit(&bw, 0u); /* frame_refs_short_signaling = 0 */
        for (int r = 0; r < 7; r++)
            a740_bw_bits(&bw, iris_ref_idx[r], 3u);

        if (frame_size_override && !error_resilient) {
            for (int r = 0; r < 7; r++)
                a740_bw_bit(&bw, 0u); /* found_ref[r] = 0 -> explicit frame_size + render_size */
        }
        if (frame_size_override) {
            a740_bw_bits(&bw, cur_w - 1u, w_bits);
            a740_bw_bits(&bw, cur_h - 1u, h_bits);
        }
        a740_bw_bit(&bw, eff_superres);
        if (eff_superres)
            a740_bw_bits(&bw, sr_denom - 9u, 3u);
        a740_bw_bit(&bw, 0u); /* render_and_frame_size_different = 0 */

        if (!eff_force_int_mv)
            a740_bw_bit(&bw, allow_high_prec_mv);

        /* interpolation_filter() */
        if (pp->interp_filter == 4u) {
            a740_bw_bit(&bw, 1u); /* is_filter_switchable = 1 */
        } else {
            a740_bw_bit(&bw, 0u);
            a740_bw_bits(&bw, pp->interp_filter & 3u, 2u);
        }

        a740_bw_bit(&bw, switchable_motion_mode);

        if (!error_resilient && enable_ref_frame_mvs)
            a740_bw_bit(&bw, use_ref_frame_mvs);
    }

    if (!disable_cdf_update)
        a740_bw_bit(&bw, disable_fe_update_cdf);

    /* tile_info() — emit uniform_tile_spacing_flag = 0 with exact DXVA widths[]/heights[] */
    uint32_t mi_cols = 2u * ((coded_w + 7u) >> 3);
    uint32_t mi_rows = 2u * ((coded_h + 7u) >> 3);
    uint32_t sb_cols = use_128_sb ? ((mi_cols + 31u) >> 5) : ((mi_cols + 15u) >> 4);
    uint32_t sb_rows = use_128_sb ? ((mi_rows + 31u) >> 5) : ((mi_rows + 15u) >> 4);
    uint32_t sb_size = use_128_sb ? 7u : 6u; /* log2(128)=7, log2(64)=6 */
    uint32_t max_tile_w_sb = 4096u >> sb_size;
    uint32_t max_tile_area_sb = (4096u * 2304u) >> (2u * sb_size);
    uint32_t min_log2_cols = a740_av1_tile_log2(max_tile_w_sb, sb_cols);
    uint32_t min_log2_area = a740_av1_tile_log2(max_tile_area_sb, sb_rows * sb_cols);
    uint32_t min_log2_tiles = (min_log2_cols > min_log2_area) ? min_log2_cols : min_log2_area;

    uint32_t tile_cols = (pp->tiles.cols > 0u && pp->tiles.cols <= 64u) ? (uint32_t)pp->tiles.cols : 1u;
    uint32_t tile_rows = (pp->tiles.rows > 0u && pp->tiles.rows <= 64u) ? (uint32_t)pp->tiles.rows : 1u;

    a740_bw_bit(&bw, 0u); /* uniform_tile_spacing_flag = 0 */

    uint32_t widest_tile_sb = 1u;
    uint32_t start_sb = 0u;
    uint32_t actual_cols = 0u;
    for (uint32_t i = 0u; start_sb < sb_cols && i < 64u; i++) {
        uint32_t max_w_sb = (sb_cols - start_sb < max_tile_w_sb) ? (sb_cols - start_sb) : max_tile_w_sb;
        uint32_t sz_sb = (i < tile_cols && pp->tiles.widths[i] > 0u) ? (uint32_t)pp->tiles.widths[i] : max_w_sb;
        if (sz_sb > max_w_sb) sz_sb = max_w_sb;
        if (sz_sb == 0u) sz_sb = 1u;
        a740_bw_ns(&bw, max_w_sb, sz_sb - 1u);
        if (sz_sb > widest_tile_sb) widest_tile_sb = sz_sb;
        start_sb += sz_sb;
        actual_cols++;
    }
    uint32_t tile_cols_log2 = a740_av1_tile_log2(1u, actual_cols);

    uint32_t max_area_h = (min_log2_tiles > 0u)
                              ? ((sb_rows * sb_cols) >> (min_log2_tiles + 1u))
                              : (sb_rows * sb_cols);
    uint32_t max_tile_h_sb = max_area_h / widest_tile_sb;
    if (max_tile_h_sb == 0u) max_tile_h_sb = 1u;

    start_sb = 0u;
    uint32_t actual_rows = 0u;
    for (uint32_t i = 0u; start_sb < sb_rows && i < 64u; i++) {
        uint32_t max_h_sb = (sb_rows - start_sb < max_tile_h_sb) ? (sb_rows - start_sb) : max_tile_h_sb;
        uint32_t sz_sb = (i < tile_rows && pp->tiles.heights[i] > 0u) ? (uint32_t)pp->tiles.heights[i] : max_h_sb;
        if (sz_sb > max_h_sb) sz_sb = max_h_sb;
        if (sz_sb == 0u) sz_sb = 1u;
        a740_bw_ns(&bw, max_h_sb, sz_sb - 1u);
        start_sb += sz_sb;
        actual_rows++;
    }
    uint32_t tile_rows_log2 = a740_av1_tile_log2(1u, actual_rows);

    if (tile_cols_log2 > 0u || tile_rows_log2 > 0u) {
        a740_bw_bits(&bw, pp->tiles.context_update_id, tile_cols_log2 + tile_rows_log2);
        a740_bw_bits(&bw, 3u, 2u); /* tile_size_bytes_minus1 = 3 (4-byte LE tile size) */
    }

    /* quantization_params() */
    a740_bw_bits(&bw, pp->quantization.base_qindex, 8u);
    a740_bw_delta_q(&bw, pp->quantization.y_dc_delta_q);
    if (num_planes > 1u) {
        uint32_t diff_uv = (pp->quantization.u_dc_delta_q != pp->quantization.v_dc_delta_q ||
                            pp->quantization.u_ac_delta_q != pp->quantization.v_ac_delta_q) ? 1u : 0u;
        a740_bw_bit(&bw, diff_uv); /* separate_uv_delta_q == 1 in our seq header */
        a740_bw_delta_q(&bw, pp->quantization.u_dc_delta_q);
        a740_bw_delta_q(&bw, pp->quantization.u_ac_delta_q);
        if (diff_uv) {
            a740_bw_delta_q(&bw, pp->quantization.v_dc_delta_q);
            a740_bw_delta_q(&bw, pp->quantization.v_ac_delta_q);
        }
    }
    uint32_t using_qm = (pp->quantization.qm_y <= 15u) ? 1u : 0u;
    a740_bw_bit(&bw, using_qm);
    if (using_qm) {
        a740_bw_bits(&bw, pp->quantization.qm_y & 0xFu, 4u);
        a740_bw_bits(&bw, pp->quantization.qm_u & 0xFu, 4u);
        if (!mono_chrome) /* separate_uv_delta_q == 1 */
            a740_bw_bits(&bw, pp->quantization.qm_v & 0xFu, 4u);
    }

    /* segmentation_params() */
    static const uint8_t kSegBits[8] = { 8u, 6u, 6u, 6u, 6u, 3u, 0u, 0u };
    static const uint8_t kSegSign[8] = { 1u, 1u, 1u, 1u, 1u, 0u, 0u, 0u };
    uint32_t seg_en = pp->segmentation.ControlFlags & 1u;
    a740_bw_bit(&bw, seg_en);
    if (seg_en) {
        if (eff_primary_ref != 7u) {
            uint32_t upd_map = (pp->segmentation.ControlFlags >> 1) & 1u;
            uint32_t tmp_upd = (pp->segmentation.ControlFlags >> 3) & 1u;
            a740_bw_bit(&bw, upd_map);
            if (upd_map)
                a740_bw_bit(&bw, tmp_upd);
            a740_bw_bit(&bw, 1u); /* segmentation_update_data = 1 (explicit exact table) */
        }
        for (int i = 0; i < 8; i++) {
            for (int j = 0; j < 8; j++) {
                uint32_t fen = (pp->segmentation.feature_mask[i] >> j) & 1u;
                a740_bw_bit(&bw, fen);
                if (fen && kSegBits[j] > 0u) {
                    if (kSegSign[j])
                        a740_bw_su(&bw, pp->segmentation.feature_data[i][j], 1u + kSegBits[j]);
                    else
                        a740_bw_bits(&bw, (uint32_t)pp->segmentation.feature_data[i][j], kSegBits[j]);
                }
            }
        }
    }

    /* delta_q_params() */
    uint32_t delta_q_present = 0u;
    if (pp->quantization.base_qindex > 0u) {
        delta_q_present = pp->quantization.ControlFlags & 1u;
        a740_bw_bit(&bw, delta_q_present);
        if (delta_q_present)
            a740_bw_bits(&bw, (pp->quantization.ControlFlags >> 1) & 3u, 2u);
    }

    /* delta_lf_params() */
    if (delta_q_present && !eff_intrabc) {
        uint32_t delta_lf_present = (pp->loop_filter.ControlFlags >> 3) & 1u;
        a740_bw_bit(&bw, delta_lf_present);
        if (delta_lf_present) {
            a740_bw_bits(&bw, pp->loop_filter.delta_lf_res & 3u, 2u);
            a740_bw_bit(&bw, (pp->loop_filter.ControlFlags >> 2) & 1u); /* delta_lf_multi */
        }
    }

    /* Compute coded_lossless & all_lossless (AV1 spec §5.9.2) */
    bool coded_lossless = true;
    for (int i = 0; i < 8; i++) {
        int32_t qidx = (int32_t)pp->quantization.base_qindex;
        if (seg_en && (pp->segmentation.feature_mask[i] & 1u))
            qidx += (int32_t)pp->segmentation.feature_data[i][0];
        if (qidx < 0) qidx = 0;
        if (qidx > 255) qidx = 255;
        if (qidx != 0 || pp->quantization.y_dc_delta_q != 0 ||
            (!mono_chrome && (pp->quantization.u_dc_delta_q != 0 || pp->quantization.u_ac_delta_q != 0 ||
                              pp->quantization.v_dc_delta_q != 0 || pp->quantization.v_ac_delta_q != 0))) {
            coded_lossless = false;
            break;
        }
    }
    bool all_lossless = coded_lossless && !eff_superres;

    /* loop_filter_params() */
    if (!coded_lossless && !eff_intrabc) {
        a740_bw_bits(&bw, pp->loop_filter.filter_level[0] & 0x3Fu, 6u);
        a740_bw_bits(&bw, pp->loop_filter.filter_level[1] & 0x3Fu, 6u);
        if (num_planes > 1u && (pp->loop_filter.filter_level[0] || pp->loop_filter.filter_level[1])) {
            a740_bw_bits(&bw, pp->loop_filter.filter_level_u & 0x3Fu, 6u);
            a740_bw_bits(&bw, pp->loop_filter.filter_level_v & 0x3Fu, 6u);
        }
        a740_bw_bits(&bw, pp->loop_filter.sharpness_level & 7u, 3u);
        uint32_t lf_delta_en = pp->loop_filter.ControlFlags & 1u;
        a740_bw_bit(&bw, lf_delta_en);
        if (lf_delta_en) {
            a740_bw_bit(&bw, 1u); /* loop_filter_delta_update = 1 (explicit exact deltas) */
            for (int i = 0; i < 8; i++) {
                a740_bw_bit(&bw, 1u);
                a740_bw_su(&bw, pp->loop_filter.ref_deltas[i], 7u);
            }
            for (int i = 0; i < 2; i++) {
                a740_bw_bit(&bw, 1u);
                a740_bw_su(&bw, pp->loop_filter.mode_deltas[i], 7u);
            }
        }
    }

    /* cdef_params() */
    if (!coded_lossless && !eff_intrabc && seq_cdef) {
        uint32_t cdef_damping = pp->cdef.ControlFlags & 3u;
        uint32_t cdef_bits    = (pp->cdef.ControlFlags >> 2) & 3u;
        a740_bw_bits(&bw, cdef_damping, 2u);
        a740_bw_bits(&bw, cdef_bits, 2u);
        uint32_t n_cdef = 1u << cdef_bits;
        for (uint32_t i = 0u; i < n_cdef; i++) {
            uint8_t ys = pp->cdef.y_strengths[i];
            a740_bw_bits(&bw, ys & 0xFu, 4u);
            a740_bw_bits(&bw, (ys >> 6) & 3u, 2u);
            if (num_planes > 1u) {
                uint8_t uvs = pp->cdef.uv_strengths[i];
                a740_bw_bits(&bw, uvs & 0xFu, 4u);
                a740_bw_bits(&bw, (uvs >> 6) & 3u, 2u);
            }
        }
    }

    /* lr_params() — inverse Remap_Lr_Type: DXVA {0=NONE,1=WIENER,2=SGRPROJ,3=SWITCHABLE} -> bitstream {0,2,3,1} */
    if (!all_lossless && !eff_intrabc && seq_restoration) {
        static const uint8_t kInvLrType[4] = { 0u, 2u, 3u, 1u };
        bool uses_lr = false, uses_chroma_lr = false;
        for (uint32_t p = 0u; p < num_planes; p++) {
            uint8_t dxva_lr = pp->loop_filter.frame_restoration_type[p] & 3u;
            a740_bw_bits(&bw, kInvLrType[dxva_lr], 2u);
            if (dxva_lr != 0u) {
                uses_lr = true;
                if (p > 0u) uses_chroma_lr = true;
            }
        }
        if (uses_lr) {
            uint32_t min_shift = use_128_sb ? 1u : 0u;
            uint32_t lr_y_log2 = pp->loop_filter.log2_restoration_unit_size[0];
            uint32_t lr_shift  = (lr_y_log2 >= 6u) ? (lr_y_log2 - 6u) : min_shift;
            if (lr_shift < min_shift) lr_shift = min_shift;
            if (lr_shift > 2u) lr_shift = 2u;
            a740_bw_increment(&bw, lr_shift, min_shift, 2u);
            uint32_t eff_sub_x = (seq_profile == 0u) ? 1u : (seq_profile == 1u ? 0u : sub_x);
            uint32_t eff_sub_y = (seq_profile == 0u) ? 1u : (seq_profile == 1u ? 0u : sub_y);
            if (eff_sub_x && eff_sub_y && uses_chroma_lr) {
                uint32_t lr_uv_shift = (pp->loop_filter.log2_restoration_unit_size[0] >
                                        pp->loop_filter.log2_restoration_unit_size[1]) ? 1u : 0u;
                a740_bw_bit(&bw, lr_uv_shift);
            }
        }
    }

    /* read_tx_mode() */
    if (!coded_lossless)
        a740_bw_bit(&bw, (tx_mode == 2u) ? 1u : 0u);

    /* frame_reference_mode() */
    uint32_t eff_ref_select = frame_is_intra ? 0u : reference_select;
    if (!frame_is_intra)
        a740_bw_bit(&bw, eff_ref_select);

    /* skip_mode_params() (AV1 spec §5.9.22) */
    if (!frame_is_intra && eff_ref_select && enable_oh) {
        int fwd_idx = -1, bwd_idx = -1;
        int32_t fwd_hint = 0, bwd_hint = 0;
        for (int r = 0; r < 7; r++) {
            int32_t rh = (int32_t)st->slots[iris_ref_idx[r]].order_hint;
            int32_t d  = a740_av1_get_relative_dist(order_hint_bits, rh, (int32_t)pp->order_hint);
            if (d < 0) {
                if (fwd_idx < 0 || a740_av1_get_relative_dist(order_hint_bits, rh, fwd_hint) > 0) {
                    fwd_idx  = r;
                    fwd_hint = rh;
                }
            } else if (d > 0) {
                if (bwd_idx < 0 || a740_av1_get_relative_dist(order_hint_bits, rh, bwd_hint) < 0) {
                    bwd_idx  = r;
                    bwd_hint = rh;
                }
            }
        }
        bool skip_allowed = false;
        if (fwd_idx >= 0) {
            if (bwd_idx >= 0) {
                skip_allowed = true;
            } else {
                int sec_idx = -1;
                int32_t sec_hint = 0;
                for (int r = 0; r < 7; r++) {
                    int32_t rh = (int32_t)st->slots[iris_ref_idx[r]].order_hint;
                    if (a740_av1_get_relative_dist(order_hint_bits, rh, fwd_hint) < 0) {
                        if (sec_idx < 0 || a740_av1_get_relative_dist(order_hint_bits, rh, sec_hint) > 0) {
                            sec_idx  = r;
                            sec_hint = rh;
                        }
                    }
                }
                if (sec_idx >= 0)
                    skip_allowed = true;
            }
        }
        if (skip_allowed)
            a740_bw_bit(&bw, skip_mode_present);
    }

    /* allow_warped_motion (seq header always sets enable_warped_motion = 1) */
    if (!frame_is_intra && !error_resilient)
        a740_bw_bit(&bw, allow_warped_motion);

    a740_bw_bit(&bw, reduced_tx_set);

    /* global_motion_params() */
    int32_t cur_gm[7][6];
    a740_av1_gm_set_identity(cur_gm);
    if (!frame_is_intra) {
        int32_t prev_gm[7][6];
        if (eff_primary_ref == 7u) {
            a740_av1_gm_set_identity(prev_gm);
        } else {
            memcpy(prev_gm, st->slots[iris_ref_idx[eff_primary_ref]].gm_params, sizeof(prev_gm));
        }
        uint32_t eff_hp_mv = eff_force_int_mv ? 0u : allow_high_prec_mv;
        for (int r = 0; r < 7; r++) {
            uint8_t gmf    = pp->frame_refs[r].GlobalMotionFlags;
            uint32_t wminv = gmf & 1u;
            uint32_t wmt   = wminv ? 0u : ((gmf >> 1) & 3u);
            if (wmt == 0u) {
                a740_bw_bit(&bw, 0u); /* is_global = 0 (IDENTITY) */
            } else {
                a740_bw_bit(&bw, 1u); /* is_global = 1 */
                if (wmt == 2u) {
                    a740_bw_bit(&bw, 1u); /* is_rot_zoom = 1 */
                } else {
                    a740_bw_bit(&bw, 0u); /* is_rot_zoom = 0 */
                    a740_bw_bit(&bw, (wmt == 1u) ? 1u : 0u); /* is_translation */
                }
                static const uint8_t kGmOrderRot[2] = { 2u, 3u };
                static const uint8_t kGmOrderAff[4] = { 2u, 3u, 4u, 5u };
                if (wmt >= 2u) {
                    const uint8_t *ord = (wmt == 3u) ? kGmOrderAff : kGmOrderRot;
                    int cnt = (wmt == 3u) ? 4 : 2;
                    for (int k = 0; k < cnt; k++) {
                        int idx = (int)ord[k];
                        uint32_t abs_bits  = 12u;
                        uint32_t prec_bits = 15u;
                        uint32_t prec_diff = 16u - prec_bits;
                        int32_t  sub       = ((idx % 3) == 2) ? (1 << prec_bits) : 0;
                        int32_t  mx        = 1 << abs_bits;
                        int32_t  rv        = (prev_gm[r][idx] >> prec_diff) - sub;
                        int32_t  tv        = (pp->frame_refs[r].wmmat[idx] >> prec_diff) - sub;
                        a740_av1_encode_signed_subexp_with_ref(&bw, tv, -mx, mx + 1, rv);
                        cur_gm[r][idx] = (tv + sub) << prec_diff;
                    }
                    if (wmt == 2u) {
                        cur_gm[r][4] = -cur_gm[r][3];
                        cur_gm[r][5] =  cur_gm[r][2];
                    }
                }
                for (int idx = 0; idx < 2; idx++) {
                    uint32_t abs_bits  = (wmt == 1u) ? (9u - (eff_hp_mv ? 0u : 1u)) : 12u;
                    uint32_t prec_bits = (wmt == 1u) ? (3u - (eff_hp_mv ? 0u : 1u)) : 6u;
                    uint32_t prec_diff = 16u - prec_bits;
                    int32_t  mx        = 1 << abs_bits;
                    int32_t  rv        = prev_gm[r][idx] >> prec_diff;
                    int32_t  tv        = pp->frame_refs[r].wmmat[idx] >> prec_diff;
                    a740_av1_encode_signed_subexp_with_ref(&bw, tv, -mx, mx + 1, rv);
                    cur_gm[r][idx] = tv << prec_diff;
                }
            }
        }
    }

    /* film_grain_params() (AV1 spec §5.9.30) */
    if (seq_film_grain && (emit_show_frame || emit_showable)) {
        uint32_t fg_cf       = pp->film_grain.ControlFlags;
        uint32_t apply_grain = fg_cf & 1u;
        a740_bw_bit(&bw, apply_grain);
        if (apply_grain) {
            a740_bw_bits(&bw, pp->film_grain.grain_seed, 16u);
            if (frame_type == 1u)
                a740_bw_bit(&bw, 1u); /* update_grain = 1 */
            uint32_t ny = (pp->film_grain.num_y_points <= 14u) ? (uint32_t)pp->film_grain.num_y_points : 14u;
            a740_bw_bits(&bw, ny, 4u);
            for (uint32_t i = 0u; i < ny; i++) {
                a740_bw_bits(&bw, pp->film_grain.scaling_points_y[i][0], 8u);
                a740_bw_bits(&bw, pp->film_grain.scaling_points_y[i][1], 8u);
            }
            uint32_t csfl = mono_chrome ? 0u : ((fg_cf >> 3) & 1u);
            if (!mono_chrome)
                a740_bw_bit(&bw, csfl);
            uint32_t eff_sub_x = (seq_profile == 0u) ? 1u : (seq_profile == 1u ? 0u : sub_x);
            uint32_t eff_sub_y = (seq_profile == 0u) ? 1u : (seq_profile == 1u ? 0u : sub_y);
            uint32_t ncb = 0u, ncr = 0u;
            if (!mono_chrome && !csfl && !(eff_sub_x && eff_sub_y && ny == 0u)) {
                ncb = (pp->film_grain.num_cb_points <= 10u) ? (uint32_t)pp->film_grain.num_cb_points : 10u;
                a740_bw_bits(&bw, ncb, 4u);
                for (uint32_t i = 0u; i < ncb; i++) {
                    a740_bw_bits(&bw, pp->film_grain.scaling_points_cb[i][0], 8u);
                    a740_bw_bits(&bw, pp->film_grain.scaling_points_cb[i][1], 8u);
                }
                ncr = (pp->film_grain.num_cr_points <= 10u) ? (uint32_t)pp->film_grain.num_cr_points : 10u;
                a740_bw_bits(&bw, ncr, 4u);
                for (uint32_t i = 0u; i < ncr; i++) {
                    a740_bw_bits(&bw, pp->film_grain.scaling_points_cr[i][0], 8u);
                    a740_bw_bits(&bw, pp->film_grain.scaling_points_cr[i][1], 8u);
                }
            }
            uint32_t ar_lag = (fg_cf >> 4) & 3u;
            a740_bw_bits(&bw, (fg_cf >> 1) & 3u, 2u); /* scaling_shift_minus8 */
            a740_bw_bits(&bw, ar_lag, 2u);
            uint32_t npos_y = 2u * ar_lag * (ar_lag + 1u);
            uint32_t npos_c = ny ? (npos_y + 1u) : npos_y;
            if (ny) {
                for (uint32_t i = 0u; i < npos_y && i < 24u; i++)
                    a740_bw_bits(&bw, pp->film_grain.ar_coeffs_y[i], 8u);
            }
            if (csfl || ncb) {
                for (uint32_t i = 0u; i < npos_c && i < 25u; i++)
                    a740_bw_bits(&bw, pp->film_grain.ar_coeffs_cb[i], 8u);
            }
            if (csfl || ncr) {
                for (uint32_t i = 0u; i < npos_c && i < 25u; i++)
                    a740_bw_bits(&bw, pp->film_grain.ar_coeffs_cr[i], 8u);
            }
            a740_bw_bits(&bw, (fg_cf >> 6) & 3u, 2u); /* ar_coeff_shift_minus6 */
            a740_bw_bits(&bw, (fg_cf >> 8) & 3u, 2u); /* grain_scale_shift */
            if (ncb) {
                a740_bw_bits(&bw, pp->film_grain.cb_mult, 8u);
                a740_bw_bits(&bw, pp->film_grain.cb_luma_mult, 8u);
                a740_bw_bits(&bw, (uint32_t)pp->film_grain.cb_offset & 0x1FFu, 9u);
            }
            if (ncr) {
                a740_bw_bits(&bw, pp->film_grain.cr_mult, 8u);
                a740_bw_bits(&bw, pp->film_grain.cr_luma_mult, 8u);
                a740_bw_bits(&bw, (uint32_t)pp->film_grain.cr_offset & 0x1FFu, 9u);
            }
            a740_bw_bit(&bw, (fg_cf >> 10) & 1u); /* overlap_flag */
            a740_bw_bit(&bw, (fg_cf >> 11) & 1u); /* clip_to_restricted_range */
        }
    }

    /* OBU_FRAME byte_alignment() between uncompressed_header() and tile_group_obu() */
    a740_bw_byte_align_zero(&bw);
    size_t fh_len = a740_bw_bytes(&bw);
    if (fh_len == 0u || bw.overflow)
        return 0u;

    /* Validate tiles and compute tile_group_obu() byte size */
    uint32_t expected_tiles = actual_cols * actual_rows;
    if (expected_tiles == 0u || num_tiles < expected_tiles)
        return 0u;

    size_t tg_hdr_len = (expected_tiles > 1u) ? 1u : 0u; /* tile_start_and_end_present_flag=0 + 7 zero pad bits */
    size_t tg_data_len = 0u;
    for (uint32_t t = 0u; t < expected_tiles; t++) {
        uint32_t want_r = t / actual_cols;
        uint32_t want_c = t % actual_cols;
        const A740DxvaTileAV1 *ti = &tiles[t];
        if (ti->row != want_r || ti->column != want_c) {
            ti = NULL;
            for (size_t k = 0u; k < num_tiles; k++) {
                if (tiles[k].row == want_r && tiles[k].column == want_c) {
                    ti = &tiles[k];
                    break;
                }
            }
            if (!ti)
                return 0u;
        }
        if (ti->DataSize == 0u || (size_t)ti->DataOffset > bs_len ||
            (size_t)ti->DataSize > (bs_len - (size_t)ti->DataOffset))
            return 0u;
        if (t + 1u < expected_tiles)
            tg_data_len += 4u; /* 4-byte LE tile_size_minus_1 */
        tg_data_len += (size_t)ti->DataSize;
    }

    /* Assemble final OBU stream: OBU_TEMPORAL_DELIMITER + [OBU_SEQUENCE_HEADER] + OBU_FRAME */
    size_t pos = 0u;

    /* 1. OBU_TEMPORAL_DELIMITER (type=2, has_size=1, size=0 -> 0x12 0x00) */
    if (pos + 2u > out_cap)
        return 0u;
    out[pos++] = 0x12u;
    out[pos++] = 0x00u;

    /* 2. OBU_SEQUENCE_HEADER when needed */
    if (emit_seq) {
        size_t s_len = a740_av1_write_seq_hdr_obu(pp, out + pos, out_cap - pos);
        if (s_len == 0u)
            return 0u;
        pos += s_len;
        st->seq_sent            = true;
        st->seq_max_w           = max_w;
        st->seq_max_h           = max_h;
        st->seq_profile         = (uint8_t)seq_profile;
        st->seq_bitdepth        = pp->bitdepth;
        st->seq_order_hint_bits = (uint8_t)order_hint_bits;
        st->seq_sub_x           = (uint8_t)sub_x;
        st->seq_sub_y           = (uint8_t)sub_y;
        st->seq_mono            = (uint8_t)mono_chrome;
        st->seq_tools_key       = tools_key;
    }

    /* 3. OBU_FRAME (type=6, has_size=1 -> 0x32) */
    size_t frame_payload_len = fh_len + tg_hdr_len + tg_data_len;
    uint8_t leb[8];
    size_t leb_len = a740_av1_write_leb128(leb, sizeof(leb), (uint64_t)frame_payload_len);
    if (leb_len == 0u || (pos + 1u + leb_len + frame_payload_len) > out_cap)
        return 0u;

    out[pos++] = 0x32u;
    memcpy(out + pos, leb, leb_len);
    pos += leb_len;
    memcpy(out + pos, fh_buf, fh_len);
    pos += fh_len;

    if (expected_tiles > 1u)
        out[pos++] = 0x00u; /* tile_start_and_end_present_flag=0 + 7 zero pad bits */

    for (uint32_t t = 0u; t < expected_tiles; t++) {
        uint32_t want_r = t / actual_cols;
        uint32_t want_c = t % actual_cols;
        const A740DxvaTileAV1 *ti = &tiles[t];
        if (ti->row != want_r || ti->column != want_c) {
            for (size_t k = 0u; k < num_tiles; k++) {
                if (tiles[k].row == want_r && tiles[k].column == want_c) {
                    ti = &tiles[k];
                    break;
                }
            }
        }
        if (t + 1u < expected_tiles) {
            uint32_t sz_m1 = ti->DataSize - 1u;
            out[pos++] = (uint8_t)(sz_m1 & 0xFFu);
            out[pos++] = (uint8_t)((sz_m1 >> 8) & 0xFFu);
            out[pos++] = (uint8_t)((sz_m1 >> 16) & 0xFFu);
            out[pos++] = (uint8_t)((sz_m1 >> 24) & 0xFFu);
        }
        memcpy(out + pos, bs + ti->DataOffset, ti->DataSize);
        pos += ti->DataSize;
    }

    /* Update Iris shadow DPB slots according to refresh_flags */
    for (int s = 0; s < 8; s++) {
        if ((refresh_flags >> s) & 1u) {
            st->slots[s].valid        = 1u;
            st->slots[s].tex_idx      = pp->CurrPicTextureIndex;
            st->slots[s].order_hint   = pp->order_hint;
            st->slots[s].width        = cur_w;
            st->slots[s].height       = cur_h;
            st->slots[s].last_use_seq = st->decode_seq;
            memcpy(st->slots[s].gm_params, cur_gm, sizeof(cur_gm));
        }
    }

    return pos;
}

static inline size_t a740_dxva_synth_av1_frame(
    A740DxvaAv1State           *st,
    const A740DxvaPicParamsAV1 *pp,
    const A740DxvaTileAV1      *tiles,
    size_t                      num_tiles,
    const uint8_t              *bs,
    size_t                      bs_len,
    uint8_t                    *out,
    size_t                      out_cap)
{
    return a740_dxva_synth_av1_frame_ex(
        st, pp, tiles, num_tiles, bs, bs_len, out, out_cap, -1, NULL);
}

static inline size_t a740_dxva_synth_vp9(
    const uint8_t *bs, size_t bs_len, uint8_t *out, size_t out_cap)
{
    if (!bs || bs_len == 0u || !out || bs_len > out_cap)
        return 0u;
    memcpy(out, bs, bs_len);
    return bs_len;
}

/* =========================================================================
 * P010 / NV12 Iris Row Byte Stride Helper
 * ========================================================================= */
static inline uint32_t a740_d11_iris_row_bytes(
    uint32_t reported_width, uint32_t tex_w, uint32_t out_h,
    uint32_t out_bytes, bool is_p010)
{
    uint32_t bpp_y = is_p010 ? 2u : 1u;
    uint32_t min_row_bytes = tex_w * bpp_y;
    uint32_t stride = reported_width;
    if (stride == 0u) {
        uint32_t align = is_p010 ? 256u : 128u;
        stride = (min_row_bytes + (align - 1u)) & ~(align - 1u);
    } else if (is_p010 && stride < min_row_bytes) {
        /* Handle Iris KMD reporting aligned pixel width instead of byte stride for P010 */
        uint32_t doubled = stride * 2u;
        uint32_t total_rows = out_h + ((out_h + 1u) / 2u);
        if (total_rows == 0u || out_bytes == 0u ||
            (size_t)doubled * (size_t)total_rows <= (size_t)out_bytes) {
            stride = doubled;
        }
    }
    return stride;
}

#ifdef __cplusplus
}
#endif

#endif /* A740_DXVA_SYNTH_H */
