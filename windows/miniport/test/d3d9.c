// SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
// SPDX-License-Identifier: MIT
// Draws through the system's d3d9.dll, and so through the installed user-mode and kernel drivers:
// a clear, one triangle, a read back and presents to a window. Prints each step, so that the last
// line names the call that failed or hung.
// usage: d3d9.exe
#define COBJMACROS
#include <d3d9.h>
#include <stdio.h>

struct vertex {
    float x, y, z, rhw;
    D3DCOLOR color;
};

static int failures;

static HRESULT step(const char *name, HRESULT hr)
{
    printf("%-24s 0x%08lx\n", name, (unsigned long)hr);
    failures += FAILED(hr);
    return hr;
}

static void expect(const char *name, DWORD value, DWORD expected)
{
    printf("%-24s 0x%06lx, expected 0x%06lx\n", name, value & 0xffffff, expected);
    failures += (value & 0xffffff) != expected;
}

static void draw(IDirect3DDevice9 *device, HWND window)
{
    static const struct vertex triangle[3] = {
        {0, 0, 0.5f, 1, 0xffff0000}, {200, 0, 0.5f, 1, 0xffff0000}, {0, 200, 0.5f, 1, 0xffff0000}};
    IDirect3DSurface9 *target = NULL, *copy = NULL;
    D3DLOCKED_RECT lock;

    IDirect3DDevice9_SetRenderState(device, D3DRS_LIGHTING, FALSE);
    IDirect3DDevice9_SetRenderState(device, D3DRS_CULLMODE, D3DCULL_NONE);
    step("Clear", IDirect3DDevice9_Clear(device, 0, NULL, D3DCLEAR_TARGET, 0xff0000ff, 1, 0));
    step("BeginScene", IDirect3DDevice9_BeginScene(device));
    step("SetFVF", IDirect3DDevice9_SetFVF(device, D3DFVF_XYZRHW | D3DFVF_DIFFUSE));
    step("DrawPrimitiveUP", IDirect3DDevice9_DrawPrimitiveUP(device, D3DPT_TRIANGLELIST, 1,
                                                             triangle, sizeof(triangle[0])));
    step("EndScene", IDirect3DDevice9_EndScene(device));
    step("GetRenderTarget", IDirect3DDevice9_GetRenderTarget(device, 0, &target));
    step("CreateOffscreenSurface",
         IDirect3DDevice9_CreateOffscreenPlainSurface(device, 256, 256, D3DFMT_X8R8G8B8,
                                                      D3DPOOL_SYSTEMMEM, &copy, NULL));
    if (target && copy &&
        SUCCEEDED(step("GetRenderTargetData",
                       IDirect3DDevice9_GetRenderTargetData(device, target, copy))) &&
        SUCCEEDED(
            step("LockRect", IDirect3DSurface9_LockRect(copy, &lock, NULL, D3DLOCK_READONLY)))) {
        const BYTE *bits = lock.pBits;

        expect("inside the triangle", ((const DWORD *)(bits + 20 * lock.Pitch))[20], 0xff0000);
        expect("outside the triangle", ((const DWORD *)(bits + 240 * lock.Pitch))[240], 0x0000ff);
        IDirect3DSurface9_UnlockRect(copy);
    }
    if (copy)
        IDirect3DSurface9_Release(copy);
    if (target)
        IDirect3DSurface9_Release(target);
    for (int i = 0; i < 3; i++)
        step("Present", IDirect3DDevice9_Present(device, NULL, NULL, window, NULL));
}

int main(void)
{
    D3DPRESENT_PARAMETERS present = {.BackBufferWidth = 256,
                                     .BackBufferHeight = 256,
                                     .BackBufferFormat = D3DFMT_X8R8G8B8,
                                     .BackBufferCount = 1,
                                     .SwapEffect = D3DSWAPEFFECT_COPY,
                                     .Windowed = TRUE,
                                     .PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE};
    D3DADAPTER_IDENTIFIER9 id = {0};
    IDirect3DDevice9 *device = NULL;
    IDirect3D9 *d3d;
    D3DCAPS9 caps;
    HWND window;

    setvbuf(stdout, NULL, _IONBF, 0);
    window = CreateWindowA("STATIC", "poulsback", WS_POPUP | WS_VISIBLE, 0, 0, 256, 256, NULL, NULL,
                           NULL, NULL);
    printf("window %s\n", window ? "made" : "refused");
    d3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (!d3d) {
        printf("Direct3DCreate9 failed\n");
        return 1;
    }
    step("GetAdapterIdentifier", IDirect3D9_GetAdapterIdentifier(d3d, 0, 0, &id));
    printf("adapter \"%s\", driver \"%s\"\n", id.Description, id.Driver);
    if (SUCCEEDED(step("GetDeviceCaps", IDirect3D9_GetDeviceCaps(d3d, 0, D3DDEVTYPE_HAL, &caps))))
        printf("vertex shader 0x%lx, pixel shader 0x%lx\n", caps.VertexShaderVersion,
               caps.PixelShaderVersion);
    present.hDeviceWindow = window;
    if (SUCCEEDED(step("CreateDevice", IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window,
                                                               D3DCREATE_SOFTWARE_VERTEXPROCESSING,
                                                               &present, &device)))) {
        draw(device, window);
        Sleep(3000); /* time for a screenshot */
        printf("device left %lu\n", IDirect3DDevice9_Release(device));
    }
    IDirect3D9_Release(d3d);
    printf("%d failures\n", failures);
    return failures != 0;
}
