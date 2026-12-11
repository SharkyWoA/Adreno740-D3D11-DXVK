/*
 * Adreno 740 Pure-DXVK WDDM D3D11 UMD — Adapter Entrypoint & Opt-In Logging
 * SPDX-License-Identifier: AGPL-3.0-or-later
 * Adapted from Droid-VM/virtio-d3d11 adapter.c.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "a740_d11_common.h"
#include "a740_vk_bootstrap.h"

/* Opt-in file logging: set ADRENO_D3D11_LOG_FILE (or VIRTIO_WDDM_LOG_FILE) to a writable path.
 * Off by default so DWM and games suffer zero NTFS I/O latency. */
void a740_d11_log_raw(const char *line) {
    static volatile LONG state = 0; /* 0 = pending, 1 = disabled, 2 = file enabled */
    static FILE *out = NULL;
    static CRITICAL_SECTION log_cs;
    static volatile LONG cs_init = 0;

    if (!line)
        return;

    LONG value = InterlockedCompareExchange(&state, 0, 0);
    if (!value) {
        char path[MAX_PATH] = {0};
        DWORD len = GetEnvironmentVariableA("ADRENO_D3D11_LOG_FILE", path, sizeof(path));
        if (len == 0 || len >= sizeof(path))
            len = GetEnvironmentVariableA("VIRTIO_WDDM_LOG_FILE", path, sizeof(path));
        FILE *f = NULL;
        if (len > 0 && len < sizeof(path)) {
            if (len == 1 && path[0] == '1')
                strcpy(path, "C:\\Users\\Public\\adreno_d3d11_umd.log");
            if (!(len == 1 && path[0] == '0'))
                f = fopen(path, "a+");
        }
        if (f && InterlockedCompareExchange(&cs_init, 1, 0) == 0)
            InitializeCriticalSection(&log_cs);
        if (InterlockedCompareExchange(&state, f ? 2 : 1, 0) == 0)
            out = f;
        else if (f)
            fclose(f);
        value = InterlockedCompareExchange(&state, 0, 0);
    }

    BOOL verbose = tritonVerboseLogEnabled();
    if (value != 2 && !verbose)
        return;

    char tagged[1024];
    int n = snprintf(tagged, sizeof(tagged), "[a740-d11 pid=%lu tid=%lu] %s",
                     (unsigned long)GetCurrentProcessId(),
                     (unsigned long)GetCurrentThreadId(), line);
    if (n <= 0)
        return;
    tagged[sizeof(tagged) - 1] = '\0';

    if (verbose)
        OutputDebugStringA(tagged);

    if (value == 2 && out != NULL) {
        EnterCriticalSection(&log_cs);
        fwrite(tagged, strlen(tagged), 1, out);
        fflush(out);
        LeaveCriticalSection(&log_cs);
    }
}

void a740_d11_log(const char *level, const char *fmt, ...) {
    char buf[768];
    int prefix = snprintf(buf, sizeof(buf), "[%s] ", level ? level : "LOG");
    if (prefix < 0)
        prefix = 0;
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(buf + prefix, sizeof(buf) - (size_t)prefix, fmt, args);
    va_end(args);
    size_t len = (n > 0) ? (size_t)prefix + (size_t)n : (size_t)prefix;
    if (len >= sizeof(buf) - 1u) {
        buf[sizeof(buf) - 2u] = '\n';
        buf[sizeof(buf) - 1u] = '\0';
    } else if (len == 0u || buf[len - 1u] != '\n') {
        buf[len] = '\n';
        buf[len + 1u] = '\0';
    }
    a740_d11_log_raw(buf);
}

/* Hooks expected by DXVK (DXVK_BUILD_UMD) and triton (TRITON_BUILD_COMMON_TRANSLATION_LAYER). */
int __cdecl DXVK_umd_log_output(const char *line) {
    a740_d11_log_raw(line);
    return 0;
}

void triton_log_raw(const char *line) {
    a740_d11_log_raw(line);
}

static volatile LONG g_wsi_shell_tls_state = 0; /* 0=uninit, 1=initing, 2=ready */
static DWORD         g_wsi_shell_tls_slot  = TLS_OUT_OF_INDEXES;

static DWORD a740_ensure_wsi_shell_tls(void) {
    LONG st = InterlockedCompareExchange(&g_wsi_shell_tls_state, 0, 0);
    if (st == 2)
        return g_wsi_shell_tls_slot;
    if (InterlockedCompareExchange(&g_wsi_shell_tls_state, 1, 0) == 0) {
        g_wsi_shell_tls_slot = TlsAlloc();
        InterlockedExchange(&g_wsi_shell_tls_state, 2);
    } else {
        while (InterlockedCompareExchange(&g_wsi_shell_tls_state, 2, 2) != 2)
            SwitchToThread();
    }
    return g_wsi_shell_tls_slot;
}

__attribute__((visibility("default"))) void __cdecl
A740D11SetWsiShell(A740WsiShellHook *hook) {
    DWORD slot = a740_ensure_wsi_shell_tls();
    if (slot != TLS_OUT_OF_INDEXES)
        TlsSetValue(slot, hook);
}

A740WsiShellHook *a740_get_tls_wsi_shell(void) {
    if (InterlockedCompareExchange(&g_wsi_shell_tls_state, 0, 0) != 2)
        return NULL;
    DWORD slot = g_wsi_shell_tls_slot;
    if (slot == TLS_OUT_OF_INDEXES)
        return NULL;
    return (A740WsiShellHook *)TlsGetValue(slot);
}

static HRESULT APIENTRY a740_close_adapter(D3D10DDI_HADAPTER hAdapter) {
    free(hAdapter.pDrvPrivate);
    return S_OK;
}

__attribute__((visibility("default"))) HRESULT APIENTRY
OpenAdapter10_2(D3D10DDIARG_OPENADAPTER *pArgs) {
    if (!pArgs || !pArgs->pAdapterCallbacks || !pArgs->pAdapterFuncs_2)
        return E_INVALIDARG;

    /* Initialize DXVK shader cache environment eagerly before any device creation. */
    a740_ensure_shader_cache_env();

    A740D11Adapter *adapter = (A740D11Adapter *)calloc(1, sizeof(*adapter));
    if (!adapter)
        return E_OUTOFMEMORY;

    adapter->base.hRTAdapter  = pArgs->hRTAdapter;
    adapter->base.uIfVersion  = pArgs->Interface;
    adapter->base.uRtVersion  = pArgs->Version;
    adapter->base.KTCallbacks = *pArgs->pAdapterCallbacks;

    pArgs->hAdapter.pDrvPrivate                      = adapter;
    pArgs->pAdapterFuncs_2->pfnCalcPrivateDeviceSize = a740_calc_device_size;
    pArgs->pAdapterFuncs_2->pfnCreateDevice          = a740_create_device;
    pArgs->pAdapterFuncs_2->pfnCloseAdapter          = a740_close_adapter;
    pArgs->pAdapterFuncs_2->pfnGetSupportedVersions  = tritonGetSupportedVersions;
    pArgs->pAdapterFuncs_2->pfnGetCaps               = tritonGetCaps;

    A740_INFO("OpenAdapter10_2: Adreno 740 Pure-DXVK D3D11 UMD ready (if=0x%x ver=0x%x)",
              pArgs->Interface, pArgs->Version);
    return S_OK;
}
