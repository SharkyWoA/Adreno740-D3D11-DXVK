/*
 * Copyright 2026 Turing Software LLC
 * SPDX-License-Identifier: MIT
 *
 * Shader create / destroy / set, GS-with-stream-output, and lazy
 * ID3D11InputLayout resolution against the bound VS.
 *
 * The DDI passes pShaderCode as a tokenized program (pShaderCode[0] is
 * the version token, pShaderCode[1] is length in DWORDs). D3D11's
 * CreateXxxShader API expects a DXBC container, so we wrap via
 * tritonBuildDxbc before forwarding.
 */

#include "triton.h"
#include "triton_log.h"
#ifndef TRITON_BUILD_COMMON_TRANSLATION_LAYER
#include "npt_workaround.h"  /* npt_host_workaround_flags() + NPT_WA_* bits */
#endif

/* Declared early so tritonVsSetShader can call it. */
void tritonResolveInputLayout(PTRITON_DEVICE pD);

/* DXBC wrapper from tritonDxbc.c. */
void *tritonBuildDxbc(const UINT *pTokens, SIZE_T cbTokens,
                                  const void *pInEntries,    UINT cInSigs,
                                  const void *pOutEntries,   UINT cOutSigs,
                                  const void *pPatchEntries, UINT cPatchSigs,
                                  UINT entryStride,
                                  SIZE_T *pcbOut);

/* Synthetic ISGN-only container builder from tritonDxbc.c. */
void *tritonBuildInputSigDxbc(const char *const *pNames,
                              const UINT *pSemanticIndices,
                              const UINT *pRegisters,
                              UINT cEntries, SIZE_T *pcbOut);

/* VS input-signature reconciler from tritonDxbc.c (see there for rationale). */
void *tritonReconcileVsInputSig(const void *pDxbc, SIZE_T cbDxbc,
                                const unsigned char compReg[32],
                                SIZE_T *pcbOut);

static SIZE_T tritonShaderTokenBytes(const UINT *pShaderCode)
{
    return (SIZE_T)pShaderCode[1] * sizeof(UINT);
}

/* Choose the DDI signature-entry stride based on interface version: 10.0
 * and 11.0 tables pass D3D10DDIARG_SIGNATURE_ENTRY (12 B); the 11.1 table
 * passes D3D11_1DDIARG_SIGNATURE_ENTRY (20 B, adds RegisterComponentType
 * + MinPrecision). */
static UINT tritonSigStride(const PTRITON_DEVICE pD)
{
    return (pD && pD->uIfVersion >= D3D11_1_DDI_INTERFACE_VERSION) ? 20u : 12u;
}

static HRESULT tritonShaderCreateNative(PTRITON_DEVICE pD, TRITON_SHADER_KIND k,
                                        const void *p, SIZE_T cb,
                                        ID3D11DeviceChild **out)
{
    switch (k) {
    case TRITON_SHADER_VS: return ID3D11Device1_CreateVertexShader(
                                pD->pDev1, p, cb, NULL, (ID3D11VertexShader **)out);
    case TRITON_SHADER_PS: return ID3D11Device1_CreatePixelShader(
                                pD->pDev1, p, cb, NULL, (ID3D11PixelShader **)out);
    case TRITON_SHADER_GS: return ID3D11Device1_CreateGeometryShader(
                                pD->pDev1, p, cb, NULL, (ID3D11GeometryShader **)out);
    case TRITON_SHADER_HS: return ID3D11Device1_CreateHullShader(
                                pD->pDev1, p, cb, NULL, (ID3D11HullShader **)out);
    case TRITON_SHADER_DS: return ID3D11Device1_CreateDomainShader(
                                pD->pDev1, p, cb, NULL, (ID3D11DomainShader **)out);
    case TRITON_SHADER_CS: return ID3D11Device1_CreateComputeShader(
                                pD->pDev1, p, cb, NULL, (ID3D11ComputeShader **)out);
    }
    return E_INVALIDARG;
}

SIZE_T APIENTRY
tritonCalcPrivateShaderSize(D3D10DDI_HDEVICE hDev, const UINT *pTokens, const VOID *pArgs)
{
    return sizeof(TRITON_SHADER);
}

/* Tessellation shader size — same as regular shader size. The DDI hands
 * tessellation IO signatures separately but we forward DXBC unchanged.
 * Must return non-zero: a 0-sized allocation would cause the create
 * handler to write into a 0-byte buffer. */
SIZE_T APIENTRY
tritonCalcPrivateTessellationShaderSize(D3D10DDI_HDEVICE hDev, const UINT *pTokens, const VOID *pArgs)
{
    return sizeof(TRITON_SHADER);
}

/* Unpack a stage-IO or tessellation-IO signatures struct from a raw
 * void*. D3D10DDIARG_STAGE_IO_SIGNATURES and
 * D3D11_1DDIARG_STAGE_IO_SIGNATURES share the same head layout -- 2
 * (ptr, count) pairs. The tessellation variant tacks on a third pair for
 * patch-constant signatures.
 *
 * The pair stride is POINTER-SIZE dependent: {const void *; UINT} pads to
 * pointer alignment, so a pair is 16 B on x64/arm64 but 8 B on x86, and the
 * count sits at +8 vs +4. Deriving the offsets from sizeof(void *) reproduces
 * the 64-bit layout byte for byte while making the 32-bit (WOW64) UMD read the
 * right fields. */
typedef struct TritonStageSigs {
    const void *pIn;     UINT cIn;
    const void *pOut;    UINT cOut;
    const void *pPatch;  UINT cPatch;
} TritonStageSigs;

static void tritonUnpackSigs(const void *pRaw, BOOL fTess, TritonStageSigs *out)
{
    out->pIn = NULL;    out->cIn = 0;
    out->pOut = NULL;   out->cOut = 0;
    out->pPatch = NULL; out->cPatch = 0;
    if (!pRaw) return;
    const BYTE *p = (const BYTE *)(pRaw);
    const SIZE_T cbPtr  = sizeof(void *);      /* 8 on x64/arm64, 4 on x86 */
    const SIZE_T cbPair = 2 * cbPtr;           /* ptr + UINT + tail padding  */
    out->pIn  = *(const void *const *)(p);
    out->cIn  = *(const UINT *)(p + cbPtr);
    out->pOut = *(const void *const *)(p + cbPair);
    out->cOut = *(const UINT *)(p + cbPair + cbPtr);
    if (fTess) {
        out->pPatch = *(const void *const *)(p + 2 * cbPair);
        out->cPatch = *(const UINT *)(p + 2 * cbPair + cbPtr);
    }
}

static void tritonCreateShaderCommon(D3D10DDI_HDEVICE hDevice, TRITON_SHADER_KIND kind,
                                     const UINT *pShaderCode,
                                     D3D10DDI_HSHADER hShader,
                                     D3D10DDI_HRTSHADER hRTShader,
                                     const void *pSigsRaw)
{
    PTRITON_DEVICE pD = (PTRITON_DEVICE)(hDevice.pDrvPrivate);
    PTRITON_SHADER s  = (PTRITON_SHADER)(hShader.pDrvPrivate);
    if (!pD || !s) return;
    s->kind           = kind;
    s->pBytecode      = NULL;
    s->cbBytecode     = 0;
    s->u.pDeviceChild = NULL;
    s->pSoAlias       = NULL;
    s->cookie         = (UINT64)InterlockedIncrement64(&pD->nextShaderCookie);

    const SIZE_T cbTokens = tritonShaderTokenBytes(pShaderCode);
    /* Compute shaders have no input/output signature; HS/DS carry an
     * additional patch-constant signature. */
    const BOOL fTess = (kind == TRITON_SHADER_HS || kind == TRITON_SHADER_DS);
    TritonStageSigs sigs;
    tritonUnpackSigs(pSigsRaw, fTess, &sigs);

    if (sigs.cIn > 4096 || sigs.cOut > 4096 || sigs.cPatch > 4096) {
        TR_LOG("CreateShader[%d]: signature counts exceed 4096 (in=%u out=%u patch=%u)",
               (int)kind, sigs.cIn, sigs.cOut, sigs.cPatch);
        tritonSetError(pD, E_INVALIDARG);
        return;
    }

    SIZE_T cbDxbc = 0;
    void *pDxbc = tritonBuildDxbc(pShaderCode, cbTokens,
                                   sigs.pIn,    sigs.cIn,
                                   sigs.pOut,   sigs.cOut,
                                   sigs.pPatch, sigs.cPatch,
                                   tritonSigStride(pD),
                                   &cbDxbc);
    if (!pDxbc) {
        TR_LOG("CreateShader[%d]: tritonBuildDxbc failed", (int)kind);
        tritonSetError(pD, E_OUTOFMEMORY);
        return;
    }
    s->pBytecode  = pDxbc;
    s->cbBytecode = cbDxbc;

    if (tritonShaderDiagEnabled()) {
        char dir[MAX_PATH], path[MAX_PATH + 128];
        DWORD len = GetEnvironmentVariableA("VIRTIO_WDDM_SHADER_DIAG", dir, sizeof(dir));
        if (len && len < sizeof(dir)) {
            snprintf(path, sizeof(path), "%s\\pid%lu-dev%p-sh%llu-kind%u.dxbc",
                dir, GetCurrentProcessId(), pD, (unsigned long long)s->cookie, (UINT)kind);
            FILE *file = fopen(path, "wb");
            BOOL saved = FALSE;
            if (file) {
                saved = fwrite(pDxbc, cbDxbc, 1, file) == 1;
                if (fclose(file)) saved = FALSE;
            }
            TR_SHADER_DIAG("CreateShader dev=%p shader=%p cookie=%llu kind=%u saved=%u file=%s",
                pD, s, (unsigned long long)s->cookie, (UINT)kind, saved, path);
            const void *entries[] = {sigs.pIn, sigs.pOut, sigs.pPatch};
            UINT counts[] = {sigs.cIn, sigs.cOut, sigs.cPatch};
            UINT stride = tritonSigStride(pD);
            for (UINT group = 0; group < 3; ++group)
                for (UINT i = 0; entries[group] && i < counts[group]; ++i) {
                    const UINT *e = (const UINT *)((const BYTE *)entries[group] + i * stride);
                    TR_SHADER_DIAG("Signature cookie=%llu group=%u entry=%u stride=%u sys=%u reg=%u mask=%x type=%u precision=%u",
                        (unsigned long long)s->cookie, group, i, stride, e[0], e[1],
                        e[2] & 255, stride >= 20 ? e[3] : 0, stride >= 20 ? e[4] : 0);
                }
        }
    }

    HRESULT hr = tritonShaderCreateNative(pD, kind, s->pBytecode, s->cbBytecode,
                                          &s->u.pDeviceChild);
    if (FAILED(hr)) {
        TR_LOG("CreateShader[%d]: D3D11 create failed 0x%08lx", (int)kind, hr);
        s->u.pDeviceChild = NULL;
        /* The runtime does not call pfnDestroyShader after a create error,
         * so free the DXBC container now or it leaks. */
        HeapFree(GetProcessHeap(), 0, s->pBytecode);
        s->pBytecode  = NULL;
        s->cbBytecode = 0;
        tritonSetError(pD, hr);
    }
}

void APIENTRY
tritonCreateVertexShader(D3D10DDI_HDEVICE hDevice, const UINT *pCode,
                         D3D10DDI_HSHADER h, D3D10DDI_HRTSHADER hRT, const VOID *pSigs)
{
    TR_TRACE();
    tritonCreateShaderCommon(hDevice, TRITON_SHADER_VS, pCode, h, hRT, pSigs);
}
void APIENTRY
tritonCreatePixelShader(D3D10DDI_HDEVICE hDevice, const UINT *pCode,
                        D3D10DDI_HSHADER h, D3D10DDI_HRTSHADER hRT, const VOID *pSigs)
{
    TR_TRACE();
    tritonCreateShaderCommon(hDevice, TRITON_SHADER_PS, pCode, h, hRT, pSigs);
}

void APIENTRY
tritonCreateGeometryShader(D3D10DDI_HDEVICE hDevice, const UINT *pCode,
                           D3D10DDI_HSHADER h, D3D10DDI_HRTSHADER hRT, const VOID *pSigs)
{
    TR_TRACE();
    tritonCreateShaderCommon(hDevice, TRITON_SHADER_GS, pCode, h, hRT, pSigs);
}

void APIENTRY
tritonCreateHullShader(D3D10DDI_HDEVICE hDevice, const UINT *pCode,
                      D3D10DDI_HSHADER h, D3D10DDI_HRTSHADER hRT, const VOID *pSigs)
{
    TR_TRACE();
    tritonCreateShaderCommon(hDevice, TRITON_SHADER_HS, pCode, h, hRT, pSigs);
}

void APIENTRY
tritonCreateDomainShader(D3D10DDI_HDEVICE hDevice, const UINT *pCode,
                         D3D10DDI_HSHADER h, D3D10DDI_HRTSHADER hRT, const VOID *pSigs)
{
    TR_TRACE();
    tritonCreateShaderCommon(hDevice, TRITON_SHADER_DS, pCode, h, hRT, pSigs);
}

void APIENTRY
tritonCreateComputeShader(D3D10DDI_HDEVICE hDevice, const UINT *pCode,
                          D3D10DDI_HSHADER h, D3D10DDI_HRTSHADER hRT)
{
    TR_TRACE();
    tritonCreateShaderCommon(hDevice, TRITON_SHADER_CS, pCode, h, hRT, NULL);
}

void APIENTRY
tritonDestroyShader(D3D10DDI_HDEVICE hDevice, D3D10DDI_HSHADER hShader)
{
    TR_TRACE();
    PTRITON_DEVICE pD = (PTRITON_DEVICE)(hDevice.pDrvPrivate);
    PTRITON_SHADER s = (PTRITON_SHADER)(hShader.pDrvPrivate);
    if (!s) return;
    if (pD) {
        if (pD->pCurrentVS == s) {
            pD->pCurrentVS = NULL;
            if (pD->pCurrentGS && pD->pCurrentGS->pSoAlias)
                pD->soAliasDirty = TRUE;
        }
        if (pD->pCurrentDS == s) {
            pD->pCurrentDS = NULL;
            if (pD->pCurrentGS && pD->pCurrentGS->pSoAlias)
                pD->soAliasDirty = TRUE;
        }
        if (pD->pCurrentGS == s) {
            pD->pCurrentGS = NULL;
            pD->soAliasDirty = FALSE;
        }
    }
    if (s->pSoAlias) {
        for (UINT i = 0; i < s->pSoAlias->cacheCount; ++i) {
            if (s->pSoAlias->cache[i].pGS) {
                ID3D11GeometryShader_Release(s->pSoAlias->cache[i].pGS);
                s->pSoAlias->cache[i].pGS = NULL;
            }
        }
        if (s->pSoAlias->pDecls) {
            HeapFree(GetProcessHeap(), 0, s->pSoAlias->pDecls);
            s->pSoAlias->pDecls = NULL;
        }
        HeapFree(GetProcessHeap(), 0, s->pSoAlias);
        s->pSoAlias = NULL;
    }
    if (s->u.pDeviceChild) { ID3D11DeviceChild_Release(s->u.pDeviceChild); s->u.pDeviceChild = NULL; }
    if (s->pBytecode)      { HeapFree(GetProcessHeap(), 0, s->pBytecode);  s->pBytecode = NULL; }
    s->cbBytecode = 0;
}

void APIENTRY
tritonVsSetShader(D3D10DDI_HDEVICE hDevice, D3D10DDI_HSHADER hShader)
{
    TR_TRACE();
    PTRITON_DEVICE pD = (PTRITON_DEVICE)(hDevice.pDrvPrivate);
    PTRITON_SHADER s  = (PTRITON_SHADER)(hShader.pDrvPrivate);
    if (!pD) return;
    ID3D11VertexShader *vs = (s && s->u.pVS) ? s->u.pVS : NULL;
    ID3D11DeviceContext1_VSSetShader(pD->pCtx1, vs, NULL, 0);
    pD->pBoundReconVS = NULL;
    pD->pCurrentVS = s;
    if (pD->pCurrentGS && pD->pCurrentGS->pSoAlias)
        pD->soAliasDirty = TRUE;
    TR_SHADER_DIAG("VS dev=%p shader=%p cookie=%llu", pD, s,
        s ? (unsigned long long)s->cookie : 0);
    tritonResolveInputLayout(pD);
}

void APIENTRY
tritonPsSetShader(D3D10DDI_HDEVICE hDevice, D3D10DDI_HSHADER hShader)
{
    TR_TRACE();
    PTRITON_DEVICE pD = (PTRITON_DEVICE)(hDevice.pDrvPrivate);
    PTRITON_SHADER s  = (PTRITON_SHADER)(hShader.pDrvPrivate);
    if (!pD) return;
    ID3D11PixelShader *ps = (s && s->u.pPS) ? s->u.pPS : NULL;
    ID3D11DeviceContext1_PSSetShader(pD->pCtx1, ps, NULL, 0);
    TR_SHADER_DIAG("PS dev=%p shader=%p cookie=%llu", pD, s,
        s ? (unsigned long long)s->cookie : 0);
}

void APIENTRY
tritonGsSetShader(D3D10DDI_HDEVICE hDevice, D3D10DDI_HSHADER hShader)
{
    TR_TRACE();
    PTRITON_DEVICE pD = (PTRITON_DEVICE)(hDevice.pDrvPrivate);
    PTRITON_SHADER s  = (PTRITON_SHADER)(hShader.pDrvPrivate);
    if (!pD) return;
    pD->pCurrentGS = s;
    if (s && s->pSoAlias) {
        /* Defer pass-through GS resolution until draw time so transient
         * state transitions (setting GS before VS/DS or switching VS before
         * unbinding GS) never trigger spurious compiles against mismatched
         * shader output signatures. */
        pD->soAliasDirty = TRUE;
        return;
    }
    pD->soAliasDirty = FALSE;
    ID3D11DeviceContext1_GSSetShader(pD->pCtx1,
        (s && s->u.pGS) ? s->u.pGS : NULL, NULL, 0);
}

void APIENTRY
tritonHsSetShader(D3D10DDI_HDEVICE hDevice, D3D10DDI_HSHADER hShader)
{
    TR_TRACE();
    PTRITON_DEVICE pD = (PTRITON_DEVICE)(hDevice.pDrvPrivate);
    PTRITON_SHADER s  = (PTRITON_SHADER)(hShader.pDrvPrivate);
    if (!pD) return;
    ID3D11DeviceContext1_HSSetShader(pD->pCtx1,
        (s && s->u.pHS) ? s->u.pHS : NULL, NULL, 0);
}

void APIENTRY
tritonDsSetShader(D3D10DDI_HDEVICE hDevice, D3D10DDI_HSHADER hShader)
{
    TR_TRACE();
    PTRITON_DEVICE pD = (PTRITON_DEVICE)(hDevice.pDrvPrivate);
    PTRITON_SHADER s  = (PTRITON_SHADER)(hShader.pDrvPrivate);
    if (!pD) return;
    pD->pCurrentDS = s;
    if (pD->pCurrentGS && pD->pCurrentGS->pSoAlias)
        pD->soAliasDirty = TRUE;
    ID3D11DeviceContext1_DSSetShader(pD->pCtx1,
        (s && s->u.pDS) ? s->u.pDS : NULL, NULL, 0);
}

void APIENTRY
tritonCsSetShader(D3D10DDI_HDEVICE hDevice, D3D10DDI_HSHADER hShader)
{
    TR_TRACE();
    PTRITON_DEVICE pD = (PTRITON_DEVICE)(hDevice.pDrvPrivate);
    PTRITON_SHADER s  = (PTRITON_SHADER)(hShader.pDrvPrivate);
    if (!pD) return;
    ID3D11DeviceContext1_CSSetShader(pD->pCtx1,
        (s && s->u.pCS) ? s->u.pCS : NULL, NULL, 0);
}

/* ---------- Geometry Shader with Stream Output ----------
 *
 * D3D11's CreateGeometryShaderWithStreamOutput needs the per-element
 * D3D11_SO_DECLARATION_ENTRY filled with SemanticName + SemanticIndex,
 * but the DDI gives only Stream + RegisterIndex + RegisterMask +
 * OutputSlot. We resolve the missing fields by parsing the GS's DXBC
 * output signature (OSG5 for SM5, OSGN for SM4).
 *
 * The parser is bounds-checked and accepts only chunks we recognize. */

#define TRITON_DXBC_MAGIC 0x43425844u  /* "DXBC" */
#define TRITON_TAG_OSGN   0x4E47534Fu  /* "OSGN" — output signature, no Stream */
#define TRITON_TAG_OSG5   0x3547534Fu  /* "OSG5" — adds Stream */
#define TRITON_TAG_OSG1   0x3147534Fu  /* "OSG1" — Stream + MinPrecision */
#define TRITON_TAG_ISGN   0x4E475349u  /* "ISGN" — input signature */
#define TRITON_TAG_ISG1   0x31475349u  /* "ISG1" — input + MinPrecision */

typedef struct TritonDxbcSig {
    UINT Stream;
    UINT Register;
    UINT SemanticIndex;
    UINT Mask;          /* 4-bit xyzw component mask */
    char Name[64];
} TritonDxbcSig;

/* Generic OSG-style signature parser. fInput=TRUE searches for the input
 * signature (ISGN/ISG1); FALSE for output (OSG5/OSG1/OSGN). */
static UINT tritonDxbcParseSig(const void *pBytecode, SIZE_T cbBytecode,
                               BOOL fInput,
                               TritonDxbcSig *pOut, UINT maxEntries)
{
    if (!pBytecode || cbBytecode < 32 || !pOut || !maxEntries) return 0;
    const BYTE  *p   = (const BYTE *)(pBytecode);
    const UINT  *pH  = (const UINT *)(p);
    if (pH[0] != TRITON_DXBC_MAGIC) return 0;

    UINT fileSize = pH[6];
    UINT cChunks  = pH[7];
    if (fileSize > cbBytecode) fileSize = (UINT)cbBytecode;
    if (cChunks == 0 || cChunks > 256) return 0;
    if (32 + cChunks * 4u > fileSize) return 0;

    const UINT *pOffsets = (const UINT *)(p + 32);

    /* Tags by priority — newer variants (with extra fields) first.
     *   OSGN/ISGN: 24 B entries (no Stream)
     *   OSG5:      28 B entries (Stream prefix)
     *   OSG1/ISG1: 32 B entries (Stream prefix + MinPrecision suffix) */
    const UINT tagPrefer = fInput ? TRITON_TAG_ISG1 : TRITON_TAG_OSG1;
    const UINT tagMid    = fInput ? TRITON_TAG_ISG1 : TRITON_TAG_OSG5;
    const UINT tagBasic  = fInput ? TRITON_TAG_ISGN : TRITON_TAG_OSGN;
    UINT  dataOff = 0, dataLen = 0;
    UINT  entrySize = 0;
    BOOL  fHasStream = FALSE;
    for (UINT i = 0; i < cChunks; ++i) {
        UINT off = pOffsets[i];
        if (off > fileSize - 8) continue;
        UINT tag = *(const UINT *)(p + off);
        UINT len = *(const UINT *)(p + off + 4);
        if (len > fileSize - off - 8) continue;

        if (tag == tagPrefer) {
            dataOff    = off + 8;
            dataLen    = len;
            entrySize  = 32u;
            fHasStream = TRUE;  /* ISG1 carries the Stream field too */
            break;
        }
        if (tag == tagMid && !fInput) {
            dataOff    = off + 8;
            dataLen    = len;
            entrySize  = 28u;
            fHasStream = TRUE;
            break;
        }
        if (tag == tagBasic && dataOff == 0) {
            dataOff    = off + 8;
            dataLen    = len;
            entrySize  = 24u;
            fHasStream = FALSE;
        }
    }
    if (dataOff == 0 || dataLen < 8 || entrySize == 0) return 0;

    const BYTE *pData = p + dataOff;
    UINT cElem = *(const UINT *)(pData + 0);
    if (cElem == 0 || cElem > 256) return 0;
    if (8u + cElem * entrySize > dataLen) return 0;

    UINT cWritten = 0;
    for (UINT i = 0; i < cElem && cWritten < maxEntries; ++i) {
        const BYTE *pe = pData + 8 + i * entrySize;
        /* Field offsets (OSG5/OSG1 share these; OSGN omits Stream):
         *      Stream  NameOff  SemIdx  Register  Mask
         *  OSGN  -        0       4       16       20
         *  OSG5  0        4       8       20       24
         *  OSG1  0        4       8       20       24   (+ MinPrecision @ 28) */
        UINT stream = 0, off, semIdx, reg, mask;
        if (fHasStream) {
            stream = *(const UINT *)(pe + 0);
            off    = *(const UINT *)(pe + 4);
            semIdx = *(const UINT *)(pe + 8);
            reg    = *(const UINT *)(pe + 20);
            mask   = *(const BYTE *)(pe + 24) & 0xFu;
        } else {
            off    = *(const UINT *)(pe + 0);
            semIdx = *(const UINT *)(pe + 4);
            reg    = *(const UINT *)(pe + 16);
            mask   = *(const BYTE *)(pe + 20) & 0xFu;
        }
        if (off >= dataLen) continue;

        TritonDxbcSig *out = &pOut[cWritten];
        out->Stream        = stream;
        out->Register      = reg;
        out->SemanticIndex = semIdx;
        out->Mask          = mask;

        const char *psz   = (const char *)(pData + off);
        UINT        avail = dataLen - off;
        UINT        j     = 0;
        const UINT  cap   = sizeof(out->Name) - 1;
        while (j < cap && j < avail && psz[j]) {
            out->Name[j] = psz[j];
            ++j;
        }
        out->Name[j] = '\0';
        ++cWritten;
    }
    return cWritten;
}

/* Packing can place several elements in one register (e.g. ATTRIB0 in .xy,
 * ATTRIB1 in .zw), so prefer the element whose mask covers the requested
 * component; fall back to the first element of the register. */
static const TritonDxbcSig *tritonDxbcFindSig(const TritonDxbcSig *p, UINT cnt,
                                              UINT stream, UINT reg, UINT comp)
{
    const TritonDxbcSig *fallback = NULL;
    for (UINT i = 0; i < cnt; ++i) {
        if (p[i].Stream != stream || p[i].Register != reg)
            continue;
        if (comp < 4 && (p[i].Mask & (1u << comp)))
            return &p[i];
        if (!fallback)
            fallback = &p[i];
    }
    return fallback;
}

/* Two flavors of the GS-with-SO create struct:
 *   10.0/10.1: D3D10DDIARG_CREATEGEOMETRYSHADERWITHSTREAMOUTPUT — no
 *     per-entry Stream, single StreamOutputStrideInBytes.
 *   11.0/11.1: D3D11DDIARG_CREATEGEOMETRYSHADERWITHSTREAMOUTPUT — per-entry
 *     Stream, BufferStridesInBytes[NumStrides], RasterizedStream. */

SIZE_T APIENTRY
tritonCalcPrivateGSWithSOSize(D3D10DDI_HDEVICE hDev, const VOID *pArgs)
{
    return sizeof(TRITON_SHADER);
}

/* Shared helper used by both regular GS-with-SO creation and lazy SO-alias
 * resolution (where pBytecode belongs to the currently bound VS or DS).
 * Translates DDI stream-output entries against pBytecode's output signature
 * and creates the host ID3D11GeometryShader via DXVK. */
static HRESULT tritonCreateNativeGsWithSo(
    PTRITON_DEVICE pD,
    const void *pBytecode,
    SIZE_T cbBytecode,
    const D3D11DDIARG_STREAM_OUTPUT_DECLARATION_ENTRY *pDecls,
    UINT numEntries,
    const UINT *pStrides,
    UINT numStrides,
    UINT rasterizedStream,
    ID3D11GeometryShader **ppGS)
{
    if (!pD || !pBytecode || cbBytecode == 0 || !ppGS)
        return E_INVALIDARG;
    *ppGS = NULL;

    /* The SO declaration's SemanticName/Index must match the source shader's
     * output signature. Since we synthesise that signature from the DDI entries
     * and the shader's declarations, the parser normally returns matching
     * names -- but a miss degrades the entry to a gap rather than failing, so
     * report it: an all-gap declaration is rejected outright by the runtime,
     * while a partial one succeeds and silently drops those attributes and
     * shifts the buffer layout. */
    TritonDxbcSig *dxsigs = (TritonDxbcSig *)HeapAlloc(
        GetProcessHeap(), HEAP_ZERO_MEMORY, 128 * sizeof(TritonDxbcSig));
    if (!dxsigs)
        return E_OUTOFMEMORY;

    const UINT cDxSigs = tritonDxbcParseSig(pBytecode, cbBytecode,
                                             FALSE, dxsigs, 128);
    if (cDxSigs == 0 && numEntries > 0)
        TR_LOG("CreateGSWithSO: no output signature parsed; every SO entry "
               "will be a gap");

    UINT soAllocCount = numEntries ? numEntries : 1u;
    D3D11_SO_DECLARATION_ENTRY *soEntries = (D3D11_SO_DECLARATION_ENTRY *)(
        HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                  soAllocCount * sizeof(D3D11_SO_DECLARATION_ENTRY)));
    if (!soEntries) {
        TR_LOG("CreateGSWithSO: HeapAlloc for SO entries failed");
        HeapFree(GetProcessHeap(), 0, dxsigs);
        return E_OUTOFMEMORY;
    }

    for (UINT i = 0; i < numEntries; ++i) {
        const D3D11DDIARG_STREAM_OUTPUT_DECLARATION_ENTRY *src = &pDecls[i];

        /* Convert 4-bit RegisterMask -> contiguous (start, count). */
        BYTE m = src->RegisterMask & 0xF;
        BYTE start = 0;
        while (start < 4 && !(m & (1u << start))) ++start;
        BYTE count = 0;
        for (BYTE b = m; b; b >>= 1) count = (BYTE)(count + (b & 1));

        /* DDI encodes an explicit stream-output padding gap with
         * RegisterIndex == 0xFFFFFFFFu (skip `count` components in OutputSlot). */
        const BOOL isExplicitGap = (src->RegisterIndex == 0xFFFFFFFFu);

        /* An SM5 GS output signature (OSG5/OSG1) carries per-entry streams;
         * OSGN entries (VS/DS/SM4 GS) all parse as stream 0. */
        const TritonDxbcSig *sig = isExplicitGap
            ? NULL
            : tritonDxbcFindSig(dxsigs, cDxSigs, src->Stream, src->RegisterIndex,
                                start);

        /* The DDI RegisterMask is register-relative but the API's
         * StartComponent counts within the named element, so rebase against
         * the element's own first component (differs only for elements
         * packed away from .x). */
        BYTE elemBase = 0;
        if (sig) {
            while (elemBase < 4 && !(sig->Mask & (1u << elemBase)))
                ++elemBase;
            if (elemBase > start)
                elemBase = start;
        }

        if (!sig && !isExplicitGap)
            TR_LOG("CreateGSWithSO: SO entry %u (stream %u reg %u mask 0x%x) has "
                   "no output-signature match; emitting a gap",
                   i, src->Stream, src->RegisterIndex, src->RegisterMask);

        D3D11_SO_DECLARATION_ENTRY *dst = &soEntries[i];
        dst->Stream         = src->Stream;
        dst->SemanticName   = sig ? sig->Name : NULL;   /* gap entry: NULL */
        dst->SemanticIndex  = sig ? sig->SemanticIndex : 0;
        dst->StartComponent = sig ? (BYTE)(start - elemBase) : 0;
        dst->ComponentCount = count;
        dst->OutputSlot     = (BYTE)src->OutputSlot;
    }

    HRESULT hr = ID3D11Device1_CreateGeometryShaderWithStreamOutput(
        pD->pDev1,
        pBytecode, cbBytecode,
        numEntries ? soEntries : NULL, numEntries,
        numStrides ? pStrides : NULL, numStrides,
        rasterizedStream,
        NULL,
        ppGS);

    HeapFree(GetProcessHeap(), 0, soEntries);
    HeapFree(GetProcessHeap(), 0, dxsigs);
    return hr;
}

void tritonResolveSoAliasGS(PTRITON_DEVICE pD)
{
    if (!pD) return;
    pD->soAliasDirty = FALSE;

    PTRITON_SHADER gs = pD->pCurrentGS;
    if (!gs || !gs->pSoAlias)
        return;

    PTRITON_SO_ALIAS alias = gs->pSoAlias;
    /* Per D3D11 pipeline rules, a pass-through SO shader captures outputs from
     * the Domain Shader when tessellation is active, else the Vertex Shader. */
    PTRITON_SHADER src = pD->pCurrentDS ? pD->pCurrentDS : pD->pCurrentVS;
    if (!src || !src->pBytecode || src->cbBytecode == 0) {
        ID3D11DeviceContext1_GSSetShader(pD->pCtx1, NULL, NULL, 0);
        return;
    }

    /* Check 8-entry MRU cache keyed by source shader cookie (index 0 = MRU). */
    for (UINT i = 0; i < alias->cacheCount; ++i) {
        if (alias->cache[i].srcCookie == src->cookie && alias->cache[i].pGS) {
            if (i > 0) {
                TRITON_SO_ALIAS_CACHE_ENTRY hit = alias->cache[i];
                memmove(&alias->cache[1], &alias->cache[0], i * sizeof(hit));
                alias->cache[0] = hit;
            }
            ID3D11DeviceContext1_GSSetShader(pD->pCtx1, alias->cache[0].pGS, NULL, 0);
            return;
        }
    }

    ID3D11GeometryShader *newGS = NULL;
    HRESULT hr = tritonCreateNativeGsWithSo(
        pD,
        src->pBytecode, src->cbBytecode,
        alias->pDecls, alias->numEntries,
        alias->strides, alias->numStrides,
        alias->rasterizedStream,
        &newGS);
    if (FAILED(hr) || !newGS) {
        TR_LOG("ResolveSoAliasGS: CreateGeometryShaderWithStreamOutput failed 0x%08lx "
               "(src kind=%u cookie=%llu entries=%u strides=%u)",
               hr, (UINT)src->kind, (unsigned long long)src->cookie,
               alias->numEntries, alias->numStrides);
        ID3D11DeviceContext1_GSSetShader(pD->pCtx1, NULL, NULL, 0);
        return;
    }

    /* Insert into MRU slot 0, evicting LRU tail if full. */
    if (alias->cacheCount >= TRITON_SO_ALIAS_CACHE_SIZE) {
        TRITON_SO_ALIAS_CACHE_ENTRY *ev = &alias->cache[TRITON_SO_ALIAS_CACHE_SIZE - 1u];
        if (ev->pGS) {
            ID3D11GeometryShader_Release(ev->pGS);
            ev->pGS = NULL;
        }
        ev->srcCookie = 0;
        alias->cacheCount = TRITON_SO_ALIAS_CACHE_SIZE - 1u;
    }
    if (alias->cacheCount > 0) {
        memmove(&alias->cache[1], &alias->cache[0],
                alias->cacheCount * sizeof(TRITON_SO_ALIAS_CACHE_ENTRY));
    }
    alias->cache[0].pGS       = newGS;
    alias->cache[0].srcCookie = src->cookie;
    alias->cacheCount++;

    ID3D11DeviceContext1_GSSetShader(pD->pCtx1, newGS, NULL, 0);
}

void APIENTRY
tritonCreateGSWithSO_11(D3D10DDI_HDEVICE hDevice,
                        const D3D11DDIARG_CREATEGEOMETRYSHADERWITHSTREAMOUTPUT *pArgs,
                        D3D10DDI_HSHADER hShader,
                        D3D10DDI_HRTSHADER hRTShader,
                        const VOID *pSigsRaw)
{
    TR_TRACE();
    PTRITON_DEVICE pD = (PTRITON_DEVICE)(hDevice.pDrvPrivate);
    PTRITON_SHADER s  = (PTRITON_SHADER)(hShader.pDrvPrivate);
    if (!pD || !s) return;
    s->kind            = TRITON_SHADER_GS;
    s->pBytecode      = NULL;
    s->cbBytecode     = 0;
    s->u.pDeviceChild = NULL;
    s->pSoAlias       = NULL;
    s->cookie         = (UINT64)InterlockedIncrement64(&pD->nextShaderCookie);
    if (!pArgs) {
        tritonSetError(pD, E_INVALIDARG);
        return;
    }
    if (pArgs->NumEntries > D3D11_SO_STREAM_COUNT * D3D11_SO_OUTPUT_COMPONENT_COUNT) {
        TR_LOG("CreateGSWithSO: NumEntries %u exceeds SO decl cap", pArgs->NumEntries);
        tritonSetError(pD, E_INVALIDARG);
        return;
    }
    if (pArgs->NumStrides > D3D11_SO_BUFFER_SLOT_COUNT) {
        TR_LOG("CreateGSWithSO: NumStrides %u exceeds SO buffer slot cap", pArgs->NumStrides);
        tritonSetError(pD, E_INVALIDARG);
        return;
    }
    if ((pArgs->NumEntries > 0 && !pArgs->pOutputStreamDecl) ||
        (pArgs->NumStrides > 0 && !pArgs->BufferStridesInBytes)) {
        TR_LOG("CreateGSWithSO: NULL SO decl/stride pointer with non-zero count");
        tritonSetError(pD, E_INVALIDARG);
        return;
    }

    /* When an app passes VS or DS bytecode to D3D11's
     * CreateGeometryShaderWithStreamOutput (e.g. Unity GPU skinning / SO),
     * the runtime hands the DDI pShaderCode == NULL with only the stream-output
     * declarations. Record the SO state and lazily synthesize a pass-through
     * GS via DXVK against the active DS/VS bytecode at draw time. */
    if (!pArgs->pShaderCode) {
        PTRITON_SO_ALIAS alias = (PTRITON_SO_ALIAS)HeapAlloc(
            GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(TRITON_SO_ALIAS));
        if (!alias) {
            TR_LOG("CreateGSWithSO: HeapAlloc for SO-alias state failed");
            tritonSetError(pD, E_OUTOFMEMORY);
            return;
        }
        if (pArgs->NumEntries > 0) {
            const SIZE_T cbDecls =
                (SIZE_T)pArgs->NumEntries * sizeof(D3D11DDIARG_STREAM_OUTPUT_DECLARATION_ENTRY);
            alias->pDecls = (D3D11DDIARG_STREAM_OUTPUT_DECLARATION_ENTRY *)HeapAlloc(
                GetProcessHeap(), 0, cbDecls);
            if (!alias->pDecls) {
                TR_LOG("CreateGSWithSO: HeapAlloc for SO-alias decls failed");
                HeapFree(GetProcessHeap(), 0, alias);
                tritonSetError(pD, E_OUTOFMEMORY);
                return;
            }
            memcpy(alias->pDecls, pArgs->pOutputStreamDecl, cbDecls);
        }
        alias->numEntries       = pArgs->NumEntries;
        alias->numStrides       = pArgs->NumStrides;
        alias->rasterizedStream = pArgs->RasterizedStream;
        for (UINT i = 0; i < pArgs->NumStrides; ++i)
            alias->strides[i] = pArgs->BufferStridesInBytes[i];
        s->pSoAlias = alias;
        TR_LOG("CreateGSWithSO: deferred SO-alias shader cookie=%llu entries=%u strides=%u rastStream=0x%x",
               (unsigned long long)s->cookie, alias->numEntries, alias->numStrides,
               alias->rasterizedStream);
        return;
    }

    const SIZE_T cbTokens = tritonShaderTokenBytes(pArgs->pShaderCode);
    TritonStageSigs sigs;
    tritonUnpackSigs(pSigsRaw, FALSE, &sigs);

    if (sigs.cIn > 4096 || sigs.cOut > 4096) {
        TR_LOG("CreateGSWithSO: signature counts exceed 4096 (in=%u out=%u)",
               sigs.cIn, sigs.cOut);
        tritonSetError(pD, E_INVALIDARG);
        return;
    }

    SIZE_T cbDxbc = 0;
    void *pDxbc = tritonBuildDxbc(pArgs->pShaderCode, cbTokens,
                                   sigs.pIn,  sigs.cIn,
                                   sigs.pOut, sigs.cOut,
                                   NULL, 0,
                                   tritonSigStride(pD),
                                   &cbDxbc);
    if (!pDxbc) {
        TR_LOG("CreateGSWithSO: tritonBuildDxbc failed");
        tritonSetError(pD, E_OUTOFMEMORY);
        return;
    }
    s->pBytecode  = pDxbc;
    s->cbBytecode = cbDxbc;

    HRESULT hr = tritonCreateNativeGsWithSo(
        pD,
        s->pBytecode, s->cbBytecode,
        pArgs->pOutputStreamDecl, pArgs->NumEntries,
        pArgs->BufferStridesInBytes, pArgs->NumStrides,
        pArgs->RasterizedStream,
        &s->u.pGS);
    if (FAILED(hr)) {
        TR_LOG("CreateGSWithSO: D3D11 create failed 0x%08lx", hr);
        s->u.pGS = NULL;
        /* No pfnDestroyShader after a create error — free the container. */
        HeapFree(GetProcessHeap(), 0, s->pBytecode);
        s->pBytecode  = NULL;
        s->cbBytecode = 0;
        tritonSetError(pD, hr);
    }
}

/* Map a DXGI vertex format to the DXBC input-signature component type its
 * shader register must declare for D3DMetal's shader-side fetch to read it
 * correctly: 2=sint, 1=uint, 0=leave as built (float / unorm / snorm all read
 * as float). Format numbers are the DXGI_FORMAT enum values. */
static unsigned char tritonDxgiFormatComp(UINT fmt)
{
    switch (fmt) {
    /* signed integer: R32G32B32A32/B32/G32_SINT, R16G16B16A16_SINT,
     * R32G32_SINT, R8G8B8A8_SINT, R16G16_SINT, R32_SINT, R8G8_SINT,
     * R16_SINT, R8_SINT */
    case 4: case 8: case 14: case 18: case 32: case 38:
    case 43: case 52: case 59: case 64:
        return 2;
    /* unsigned integer: R32G32B32A32/B32/G32_UINT, R16G16B16A16_UINT,
     * R32G32_UINT, R10G10B10A2_UINT, R8G8B8A8_UINT, R16G16_UINT,
     * R32_UINT, R8G8_UINT, R16_UINT, R8_UINT */
    case 3: case 7: case 12: case 17: case 25: case 30:
    case 36: case 42: case 50: case 57: case 62:
        return 1;
    default:
        return 0;
    }
}

/* ---------- Lazy CreateInputLayout ----------
 *
 * The DDI's input element descriptors carry InputRegister (the shader
 * register index), not a SemanticName. D3D11 CreateInputLayout demands
 * SemanticName. We bridge by parsing the current VS's DXBC input
 * signature (ISGN/ISG1) at bind time.
 *
 * Cached per (ElementLayout, VS instance): recreate only when the bound
 * VS changes. The key is the VS's monotonic cookie, not its bytecode
 * heap pointer — a freed VS pointer reused at the same address would
 * otherwise alias a layout built against the old VS's input signature. */

/* Drop a reconciled VS left over from a previous layout.  Costs one pointer
 * test when none was ever bound, which is the common case. */
void tritonUnbindReconVs(PTRITON_DEVICE pD)
{
    if (!pD || !pD->pBoundReconVS)
        return;
    pD->pBoundReconVS = NULL;
    ID3D11DeviceContext1_VSSetShader(pD->pCtx1,
        (pD->pCurrentVS && pD->pCurrentVS->u.pVS) ? pD->pCurrentVS->u.pVS : NULL,
        NULL, 0);
}

void tritonResolveInputLayout(PTRITON_DEVICE pD)
{
    if (!pD) return;
    PTRITON_ELEMENTLAYOUT e  = pD->pCurrentLayout;
    PTRITON_SHADER        vs = pD->pCurrentVS;
    if (!e || !vs || !vs->pBytecode || !e->pElements || e->NumElements == 0) {
        tritonUnbindReconVs(pD);
        return;
    }
    /* Check 8-entry LRU cache keyed by VS cookie (index 0 = MRU). */
    for (UINT i = 0; i < e->cacheCount; ++i) {
        if (e->cache[i].vsCookie == vs->cookie && e->cache[i].pLayout) {
            if (i > 0) {
                TRITON_LAYOUT_CACHE_ENTRY hit = e->cache[i];
                memmove(&e->cache[1], &e->cache[0], i * sizeof(hit));
                e->cache[0] = hit;
            }
            ID3D11DeviceContext1_IASetInputLayout(pD->pCtx1, e->cache[0].pLayout);
            /* Skip redundant VSSetShader when neither the currently bound VS nor
             * this cached entry uses a reconciled VS copy (the app's VS is already
             * bound on the context). */
            if (pD->pBoundReconVS != e->cache[0].pReconVS) {
                ID3D11DeviceContext1_VSSetShader(pD->pCtx1,
                    e->cache[0].pReconVS ? e->cache[0].pReconVS : vs->u.pVS, NULL, 0);
                pD->pBoundReconVS = e->cache[0].pReconVS;
            }
            return;
        }
    }

    TritonDxbcSig sigs[D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT * 2];
    const UINT cSigs = tritonDxbcParseSig(vs->pBytecode, vs->cbBytecode,
                                          TRUE, sigs,
                                          sizeof(sigs) / sizeof(sigs[0]));
    if (cSigs == 0) {
        TR_LOG("ResolveInputLayout: VS has no ISGN/ISG1 chunk");
        tritonUnbindReconVs(pD);
        return;
    }

    D3D11_INPUT_ELEMENT_DESC descs[D3D11_IA_VERTEX_INPUT_STRUCTURE_ELEMENTS_COMPONENTS];
    if (e->NumElements > (sizeof(descs) / sizeof(descs[0]))) {
        TR_LOG("ResolveInputLayout: %u elements exceeds cap", e->NumElements);
        tritonUnbindReconVs(pD);
        return;
    }

    /* Collect the matched entries to synthesise a signature describing
     * exactly this element set (see below). */
    const char *sigNames[D3D11_IA_VERTEX_INPUT_STRUCTURE_ELEMENTS_COMPONENTS];
    UINT        sigSemIdx[D3D11_IA_VERTEX_INPUT_STRUCTURE_ELEMENTS_COMPONENTS];
    UINT        sigRegs[D3D11_IA_VERTEX_INPUT_STRUCTURE_ELEMENTS_COMPONENTS];
    UINT        cMatched = 0;

    for (UINT i = 0; i < e->NumElements; ++i) {
        const D3D10DDIARG_INPUT_ELEMENT_DESC *src = &e->pElements[i];
        D3D11_INPUT_ELEMENT_DESC             *dst = &descs[i];

        const TritonDxbcSig *sig = NULL;
        for (UINT j = 0; j < cSigs; ++j) {
            if (sigs[j].Register == src->InputRegister) {
                sig = &sigs[j];
                break;
            }
        }
        dst->SemanticName         = sig ? sig->Name : "";
        dst->SemanticIndex        = sig ? sig->SemanticIndex : 0;
        dst->Format               = src->Format;
        dst->InputSlot            = src->InputSlot;
        dst->AlignedByteOffset    = src->AlignedByteOffset;
        dst->InputSlotClass       = (D3D11_INPUT_CLASSIFICATION)src->InputSlotClass;
        dst->InstanceDataStepRate = src->InstanceDataStepRate;
        TR_SHADER_DIAG("Layout dev=%p layout=%p vs=%llu entry=%u reg=%u semantic=%s%u format=%u slot=%u offset=%u class=%u step=%u",
            pD, e, (unsigned long long)vs->cookie, i, src->InputRegister,
            dst->SemanticName, dst->SemanticIndex, dst->Format, dst->InputSlot,
            dst->AlignedByteOffset, dst->InputSlotClass, dst->InstanceDataStepRate);

        if (sig) {
            sigNames[cMatched]  = sig->Name;
            sigSemIdx[cMatched] = sig->SemanticIndex;
            sigRegs[cMatched]   = src->InputRegister;
            ++cMatched;
        }
    }

    /* The vertex formats are only known here, so derive the component type per
     * input register from them and, when the VS ISGN disagrees (DDI always
     * passes RegisterComponentType=UNKNOWN so ISGN defaults to float32, which
     * causes dxbc-spirv to declare OpVariable Input as f32 even for UINT/SINT
     * vertex attributes), bind a corrected private copy of the VS in its place.
     * Returns NULL (zero overhead) when all inputs are float/unorm/snorm. */
    unsigned char compReg[32] = { 0 };
    for (UINT i = 0; i < e->NumElements; ++i) {
        UINT reg = e->pElements[i].InputRegister;
        if (reg >= 32) continue;
        compReg[reg] = tritonDxgiFormatComp((UINT)e->pElements[i].Format);
    }
    ID3D11VertexShader *newReconVS = NULL;
    {
        SIZE_T cbRecon = 0;
        void *pRecon = NULL;
#ifndef TRITON_BUILD_COMMON_TRANSLATION_LAYER
        if (npt_host_workaround_flags() & NPT_WA_TYPE_VS_INPUT_FROM_VERTEX_FORMAT)
#endif
            pRecon = tritonReconcileVsInputSig(vs->pBytecode, vs->cbBytecode,
                                               compReg, &cbRecon);
        if (pRecon) {
            HRESULT hrv = ID3D11Device1_CreateVertexShader(pD->pDev1, pRecon, cbRecon,
                                                           NULL, &newReconVS);
            if (FAILED(hrv)) {
                TR_LOG("ResolveInputLayout: reconciled CreateVertexShader failed 0x%08lx", hrv);
                newReconVS = NULL;
            }
            HeapFree(GetProcessHeap(), 0, pRecon);
        }
    }
    /* CreateInputLayout validates the element descs against an input
     * signature, and the bound VS frequently declares more inputs than this
     * layout binds, which dxvk rejects (see tritonBuildInputSigDxbc).  Pass a
     * synthesised signature mirroring exactly the matched elements; the layout
     * is still re-validated against the real VS at draw-time pipeline
     * creation. */
    const void *pSigBc  = vs->pBytecode;
    SIZE_T      cbSigBc  = vs->cbBytecode;
    void       *pSynthBc = NULL;
    if (cMatched > 0) {
        SIZE_T cbSynth = 0;
        pSynthBc = tritonBuildInputSigDxbc(sigNames, sigSemIdx, sigRegs,
                                           cMatched, &cbSynth);
        if (pSynthBc) { pSigBc = pSynthBc; cbSigBc = cbSynth; }
    }

    ID3D11InputLayout *newLayout = NULL;
    HRESULT hr = ID3D11Device1_CreateInputLayout(pD->pDev1, descs, e->NumElements,
                                                 pSigBc, cbSigBc, &newLayout);
    if (pSynthBc)
        HeapFree(GetProcessHeap(), 0, pSynthBc);
    if (FAILED(hr)) {
        TR_LOG("ResolveInputLayout: CreateInputLayout failed 0x%08lx", hr);
        if (newReconVS) {
            ID3D11VertexShader_Release(newReconVS);
            newReconVS = NULL;
        }
        tritonUnbindReconVs(pD);
        return;
    }

    /* Insert into MRU slot 0, evicting LRU tail if full. */
    if (e->cacheCount >= TRITON_LAYOUT_CACHE_SIZE) {
        TRITON_LAYOUT_CACHE_ENTRY *ev = &e->cache[TRITON_LAYOUT_CACHE_SIZE - 1u];
        if (ev->pReconVS && pD->pBoundReconVS == ev->pReconVS)
            tritonUnbindReconVs(pD);
        if (ev->pLayout)  ID3D11InputLayout_Release(ev->pLayout);
        if (ev->pReconVS) ID3D11VertexShader_Release(ev->pReconVS);
        e->cacheCount = TRITON_LAYOUT_CACHE_SIZE - 1u;
    }
    if (e->cacheCount > 0) {
        memmove(&e->cache[1], &e->cache[0],
                e->cacheCount * sizeof(TRITON_LAYOUT_CACHE_ENTRY));
    }
    e->cache[0].pLayout  = newLayout;
    e->cache[0].pReconVS = newReconVS;
    e->cache[0].vsCookie = vs->cookie;
    e->cacheCount++;

    ID3D11DeviceContext1_IASetInputLayout(pD->pCtx1, newLayout);
    if (pD->pBoundReconVS != newReconVS) {
        ID3D11DeviceContext1_VSSetShader(pD->pCtx1,
            newReconVS ? newReconVS : vs->u.pVS, NULL, 0);
        pD->pBoundReconVS = newReconVS;
    }
}

/* The 10.x variant — no per-entry Stream, just one stride. Upgrade to
 * 11.x in-place and reuse the 11.x path. */
void APIENTRY
tritonCreateGSWithSO_10(D3D10DDI_HDEVICE hDevice,
                        const D3D10DDIARG_CREATEGEOMETRYSHADERWITHSTREAMOUTPUT *pArgs,
                        D3D10DDI_HSHADER hShader,
                        D3D10DDI_HRTSHADER hRTShader,
                        const VOID *pSigs)
{
    TR_TRACE();
    PTRITON_DEVICE pD = (PTRITON_DEVICE)(hDevice.pDrvPrivate);
    D3D11DDIARG_CREATEGEOMETRYSHADERWITHSTREAMOUTPUT up11 = {};
    D3D11DDIARG_STREAM_OUTPUT_DECLARATION_ENTRY upDecl[D3D11_SO_STREAM_COUNT *
                                                       D3D11_SO_OUTPUT_COMPONENT_COUNT] = {};
    D3D11DDIARG_STREAM_OUTPUT_DECLARATION_ENTRY *pUp = upDecl;
    if (pArgs->NumEntries > (sizeof(upDecl) / sizeof(upDecl[0]))) {
        pUp = (D3D11DDIARG_STREAM_OUTPUT_DECLARATION_ENTRY *)(
            HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                      pArgs->NumEntries * sizeof(*pUp)));
        if (!pUp) {
            TR_LOG("CreateGSWithSO_10: HeapAlloc failed");
            if (pD) tritonSetError(pD, E_OUTOFMEMORY);
            return;
        }
    }
    for (UINT i = 0; i < pArgs->NumEntries; ++i) {
        pUp[i].Stream        = 0;
        pUp[i].OutputSlot    = pArgs->pOutputStreamDecl[i].OutputSlot;
        pUp[i].RegisterIndex = pArgs->pOutputStreamDecl[i].RegisterIndex;
        pUp[i].RegisterMask  = pArgs->pOutputStreamDecl[i].RegisterMask;
    }
    UINT stride = pArgs->StreamOutputStrideInBytes;
    up11.pShaderCode          = pArgs->pShaderCode;
    up11.pOutputStreamDecl    = pUp;
    up11.NumEntries           = pArgs->NumEntries;
    up11.BufferStridesInBytes = &stride;
    up11.NumStrides           = 1;
    up11.RasterizedStream     = 0;

    tritonCreateGSWithSO_11(hDevice, &up11, hShader, hRTShader, pSigs);

    if (pUp != upDecl) HeapFree(GetProcessHeap(), 0, pUp);
}

/* WDDM 2.0: RetrieveShaderComment. Triton's shader path is pure DXBC
 * passthrough; there is no driver-side commentary to surface. Return an
 * empty string with count=1 (just the NUL). */
HRESULT APIENTRY
tritonRetrieveShaderComment(D3D10DDI_HDEVICE hDev, D3D10DDI_HSHADER hShader,
                            WCHAR *pBuffer, SIZE_T *pCharacterCount)
{
    TR_STUB("RetrieveShaderComment (DXBC passthrough; no driver commentary)");
    if (pCharacterCount && *pCharacterCount > 0 && pBuffer)
        pBuffer[0] = L'\0';
    if (pCharacterCount) *pCharacterCount = 1;
    return S_OK;
}
