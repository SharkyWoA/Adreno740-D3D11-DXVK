#!/usr/bin/env python3
"""Exercise the driver's copy and convert slots with a host D3D11 context."""
import os
from pathlib import Path
import re
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]
COPY_SLOT = re.compile(r"->pfnResource(?:Copy|Convert)(?:Region)?\s*=")


def function(source: str, signature: str) -> str:
    start = source.index(signature + "(")
    return source[start:source.index("\n}", start) + 2]


def triton_slots(source: str, name: str) -> str:
    body = function(source, "void " + name)
    return "\n".join(line for line in body.splitlines() if COPY_SLOT.search(line))


def device_slots(source: str, signature: str) -> str:
    # Keep the actual interface branch and local table pointers, dropping
    # assignments to slots outside the host's reduced DDI tables.
    body = function(source, signature)
    start = body.rindex("\n", 0, body.index("->pfnResourceCopy"))
    end = body.index("\n    }\n", start) + len("\n    }")
    return "\n".join(line for line in body[start:end].splitlines()
                     if "->pfn" not in line or COPY_SLOT.search(line))


def test_resource_convert() -> None:
    triton = ROOT / "thirdparty/triton"
    ddi = (triton / "tritonDDI.c").read_text()
    resource = (triton / "tritonResource.c").read_text()
    device = (ROOT / "a740_device.c").read_text()
    assert not re.search(r"DEFINE_TRITON_STUB_\w+\(\s*ResourceConvert(?:Region)?\s*\)", ddi)
    assert "tritonResourceConvert" not in ddi + resource + device

    # WDDM 2.3 uses the 2.2 table. Each WDDM tier inherits the 11.1 slots.
    tiers = ("D3D11", "D3D11_1", "WDDM1_3", "WDDM2_0", "WDDM2_1", "WDDM2_2")
    for parent, tier in zip(tiers, tiers[1:]):
        body = function(ddi, f"void tritonFill{tier}DeviceFuncs")
        assert f"tritonFill{parent}DeviceFuncs(" in body
        if tier.startswith("WDDM"):
            assert not COPY_SLOT.search(body)

    functions = [function(resource, "void APIENTRY\ntritonResourceCopy" + suffix)
                 for suffix in ("", "Region", "Region_11_1")]
    functions.append(function(device, "static inline void a740_consume_scanout_wait"))
    functions.extend(function(device, "static void APIENTRY a740_resource_copy" + suffix)
                     for suffix in ("", "_region", "_region_11_1"))
    functions.extend(line for line in device.splitlines()
                     if line.startswith("static VOID APIENTRY a740_wsi_res_copy"))
    source = (MODEL.replace("/* functions */", "\n".join(functions))
              .replace("/* base */", triton_slots(ddi, "tritonFillD3D11DeviceFuncs"))
              .replace("/* extended */", triton_slots(ddi, "tritonFillD3D11_1DeviceFuncs"))
              .replace("/* normal */", device_slots(device, "HRESULT APIENTRY a740_create_device"))
              .replace("/* shell */", device_slots(device, "static void a740_fill_wsi_shell_device_funcs")))

    with tempfile.TemporaryDirectory() as folder:
        binary = Path(folder) / "convert"
        subprocess.run([os.environ.get("CC", "clang"), "-std=c11", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-O1",
                        "-x", "c", "-", "-o", binary], input=source, text=True, check=True)
        subprocess.run([binary], check=True)


MODEL = r"""
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#define APIENTRY
#define TR_TRACE() ((void)0)
#define FALSE 0
#define D3D11_0_DDI_INTERFACE_VERSION 0x000b000a
#define D3D11_1_DDI_INTERFACE_VERSION 0x000b000f
typedef void VOID;
typedef uint32_t UINT;
typedef struct { void *pDrvPrivate; } D3D10DDI_HDEVICE;
typedef struct { void *pDrvPrivate; } D3D10DDI_HRESOURCE;
typedef struct { int32_t left, top, front, right, bottom, back; } D3D10_DDI_BOX;
typedef struct { UINT left, top, front, right, bottom, back; } D3D11_BOX;

typedef void (*Copy)(D3D10DDI_HDEVICE, D3D10DDI_HRESOURCE, D3D10DDI_HRESOURCE);
#define REGION_PARAMS D3D10DDI_HDEVICE, D3D10DDI_HRESOURCE, UINT, UINT, UINT, UINT, \
                      D3D10DDI_HRESOURCE, UINT, const D3D10_DDI_BOX *
typedef void (*Region)(REGION_PARAMS);
typedef void (*Region1)(REGION_PARAMS, UINT);
typedef struct {
    Copy pfnResourceCopy, pfnResourceConvert;
    Region pfnResourceCopyRegion, pfnResourceConvertRegion;
} D3D11DDI_DEVICEFUNCS;
/* Keep the retyped slots separate so a missing 11.1 override is visible. */
typedef struct {
    Region1 pfnResourceCopyRegion, pfnResourceConvertRegion;
} D3D11_1DDI_DEVICEFUNCS;
typedef struct {
    UINT Interface;
    D3D11DDI_DEVICEFUNCS *p11DeviceFuncs;
    D3D11_1DDI_DEVICEFUNCS *p11_1DeviceFuncs;
} D3D10DDIARG_CREATEDEVICE;

typedef struct { UINT pCtx1; } TRITON_DEVICE, *PTRITON_DEVICE;
typedef struct { UINT pResource, MipLevels; } TRITON_RESOURCE, *PTRITON_RESOURCE;
typedef struct { TRITON_DEVICE base; UINT av1_decoder_count; } A740D11Device;
typedef struct { TRITON_RESOURCE base; UINT gem_bo, needs_scanout_wait; } A740D11Resource;
static A740D11Device dev = {{1}, 1};
static A740D11Resource dst = {{2, 3}, 42, 0}, src = {{3, 3}, 0, 0};
static const D3D10_DDI_BOX box = {4, 8, 0, 12, 16, 1};
static UINT copies, waits, flushes, flags;
static const D3D10_DDI_BOX *expected_box;

static void a740_video_flush_av1_for_resource(A740D11Device *d, const A740D11Resource *r,
                                              UINT first, UINT count) {
    assert(d == &dev && r == &src);
    assert(first == (copies ? 2u : 0u) && count == (copies ? 1u : 0u));
    ++flushes;
}
static void a740_wait_scanout_idle(A740D11Device *d, UINT bo, UINT timeout) {
    assert(d == &dev && bo == dst.gem_bo && timeout && !dst.needs_scanout_wait);
    ++waits;
}
static void ID3D11DeviceContext1_CopyResource(UINT ctx, UINT d, UINT s) {
    assert(ctx == 1 && d == 2 && s == 3 && !dst.needs_scanout_wait);
    assert(copies == 0);
    ++copies;
}
static void ID3D11DeviceContext1_CopySubresourceRegion1(
        UINT ctx, UINT d, UINT ds, UINT x, UINT y, UINT z,
        UINT s, UINT ss, const D3D11_BOX *b, UINT f) {
    assert(ctx == 1 && d == 2 && s == 3 && !dst.needs_scanout_wait);
    assert(ds == 5 && ss == 7 && x == 8 && y == 12 && z == 4);
    assert((const void *)b == expected_box && f == flags);
    ++copies;
}
static void ID3D11DeviceContext1_CopySubresourceRegion(
        UINT ctx, UINT d, UINT ds, UINT x, UINT y, UINT z,
        UINT s, UINT ss, const D3D11_BOX *b) {
    ID3D11DeviceContext1_CopySubresourceRegion1(ctx, d, ds, x, y, z, s, ss, b, 0);
}

/* functions */

enum Path { TRITON, NORMAL, WSI };
static void exercise(enum Path path, UINT version) {
    D3D11DDI_DEVICEFUNCS base = {0}, *p = &base;
    D3D11_1DDI_DEVICEFUNCS extended = {0};
    D3D10DDIARG_CREATEDEVICE args = {version, p, &extended}, *pArgs = &args;
    /* base */
    if (version != D3D11_0_DDI_INTERFACE_VERSION) {
        D3D11_1DDI_DEVICEFUNCS *p = &extended;
        /* extended */
    }
    if (path == WSI) {
        /* shell */
    } else if (path == NORMAL) {
        /* normal */
    }
    D3D10DDI_HDEVICE h = {&dev};
    D3D10DDI_HRESOURCE d = {&dst}, s = {&src};
    copies = waits = flushes = 0;
    dst.needs_scanout_wait = path == NORMAL;
    assert(base.pfnResourceConvert && base.pfnResourceConvert == base.pfnResourceCopy);
    base.pfnResourceConvert(h, d, s);
    for (UINT i = 0; i < 2; ++i) {
        expected_box = i ? &box : NULL;
        dst.needs_scanout_wait = path == NORMAL;
        if (version == D3D11_0_DDI_INTERFACE_VERSION) {
            flags = 0;
            assert(base.pfnResourceConvertRegion &&
                   base.pfnResourceConvertRegion == base.pfnResourceCopyRegion);
            base.pfnResourceConvertRegion(h, d, 5, 8, 12, 4, s, 7, expected_box);
        } else {
            flags = i ? 2u : 1u; /* DISCARD / NO_OVERWRITE */
            assert(extended.pfnResourceConvertRegion &&
                   extended.pfnResourceConvertRegion == extended.pfnResourceCopyRegion);
            extended.pfnResourceConvertRegion(h, d, 5, 8, 12, 4, s, 7, expected_box, flags);
        }
    }
    assert(copies == (path == WSI ? 0u : 3u));
    assert(flushes == (path == NORMAL ? 3u : 0u) && waits == flushes);
}

int main(void) {
    for (enum Path path = TRITON; path <= WSI; ++path) {
        exercise(path, D3D11_0_DDI_INTERFACE_VERSION);
        exercise(path, D3D11_1_DDI_INTERFACE_VERSION);
    }
    puts("PASS: Triton, normal and WSI ResourceConvert/Region, 11.0 and 11.1+");
}
"""

if __name__ == "__main__":
    test_resource_convert()
