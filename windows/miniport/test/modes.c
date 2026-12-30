// SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
// SPDX-License-Identifier: MIT
// Switches the screen through the installed driver, and says whether Windows followed.
// usage: modes.exe list                       the modes that Windows offers
//        modes.exe gdi W H keep|stretch SEC   a test card in that mode, then the way back
//        modes.exe d3d W H SEC                a full-screen Direct3D 9 device, as a game's
// The exit code is 0 when everything worked.
#define COBJMACROS
#include <windows.h>
#include <d3d9.h>
#include <stdio.h>
#include <stdlib.h>

static int bad;
static DWORD began;

static void say(BOOL ok, const char *what, long code)
{
    printf("%6lu ms %s: %s (%ld, 0x%08lx)\n", GetTickCount() - began, ok ? "ok  " : "FAIL", what,
           code, (unsigned long)code);
    bad |= !ok;
}

static void now_is(int w, int h)
{
    DEVMODEA m = {.dmSize = sizeof(m)};
    char text[160];
    BOOL ok;

    EnumDisplaySettingsA(NULL, ENUM_CURRENT_SETTINGS, &m);
    ok = (int)m.dmPelsWidth == w && (int)m.dmPelsHeight == h &&
         GetSystemMetrics(SM_CXSCREEN) == w && GetSystemMetrics(SM_CYSCREEN) == h;
    snprintf(text, sizeof(text),
             "the screen is %lux%lu, %lu bits, %lu Hz, output %lu, wanted %dx%d", m.dmPelsWidth,
             m.dmPelsHeight, m.dmBitsPerPel, m.dmDisplayFrequency, m.dmDisplayFixedOutput, w, h);
    say(ok, text, 0);
}

static LRESULT CALLBACK proc(HWND window, UINT message, WPARAM a, LPARAM b)
{
    if (message == WM_PAINT) {
        static const COLORREF bars[] = {0xffffff, 0x00ffff, 0xffff00, 0x00ff00,
                                        0xff00ff, 0x0000ff, 0xff0000, 0x000000};
        PAINTSTRUCT p;
        HDC dc = BeginPaint(window, &p);
        RECT r;
        char text[64];

        GetClientRect(window, &r);
        for (int i = 0; i < 8; i++) {
            RECT bar = {r.right * i / 8, 0, r.right * (i + 1) / 8, r.bottom};
            HBRUSH brush = CreateSolidBrush(bars[i]);
            FillRect(dc, &bar, brush);
            DeleteObject(brush);
        }
        /* a line at every edge, and a circle that a wrong shape makes an ellipse */
        SelectObject(dc, GetStockObject(NULL_BRUSH));
        HPEN pen = CreatePen(PS_INSIDEFRAME, 3, 0x0080ff);
        HGDIOBJ old = SelectObject(dc, pen);
        Rectangle(dc, 0, 0, r.right, r.bottom);
        Ellipse(dc, r.right / 2 - r.bottom / 3, r.bottom / 6, r.right / 2 + r.bottom / 3,
                r.bottom * 5 / 6);
        SelectObject(dc, old);
        DeleteObject(pen);
        snprintf(text, sizeof(text), "poulsback %ldx%ld", r.right, r.bottom);
        TextOutA(dc, r.right / 2 - 60, r.bottom / 2, text, lstrlenA(text));
        EndPaint(window, &p);
        return 0;
    }
    return DefWindowProcA(window, message, a, b);
}

static void pump(DWORD ms)
{
    DWORD end = GetTickCount() + ms;
    MSG m;

    do {
        while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageA(&m);
        }
        Sleep(5);
    } while ((LONG)(end - GetTickCount()) > 0);
}

static HWND cover(int w, int h)
{
    WNDCLASSA c = {.lpfnWndProc = proc,
                   .hInstance = GetModuleHandleA(NULL),
                   .lpszClassName = "pbmodes",
                   .hCursor = LoadCursorA(NULL, (char *)IDC_ARROW)};

    RegisterClassA(&c);
    return CreateWindowExA(WS_EX_TOPMOST, "pbmodes", "modes", WS_POPUP | WS_VISIBLE, 0, 0, w, h,
                           NULL, NULL, c.hInstance, NULL);
}

static void list(void)
{
    DEVMODEA m = {.dmSize = sizeof(m)};
    int found = 0;

    for (DWORD i = 0; EnumDisplaySettingsA(NULL, i, &m); i++) {
        printf("mode %lu: %lux%lu, %lu bits, %lu Hz, output %lu\n", i, m.dmPelsWidth,
               m.dmPelsHeight, m.dmBitsPerPel, m.dmDisplayFrequency, m.dmDisplayFixedOutput);
        if (m.dmBitsPerPel == 32)
            found |= (m.dmPelsWidth == 1600) | (m.dmPelsWidth == 1024) << 1 |
                     (m.dmPelsWidth == 800) << 2 | (m.dmPelsWidth == 640) << 3;
    }
    say(found == 15, "1600x768, 1024x768, 800x600 and 640x480 are offered", found);
}

static void gdi(int w, int h, BOOL stretch, int seconds)
{
    DEVMODEA m = {.dmSize = sizeof(m)};
    int was_w = GetSystemMetrics(SM_CXSCREEN), was_h = GetSystemMetrics(SM_CYSCREEN);
    LONG e;
    HWND window;

    m.dmPelsWidth = w;
    m.dmPelsHeight = h;
    m.dmBitsPerPel = 32;
    m.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL;
    if (stretch) {
        m.dmDisplayFixedOutput = DMDFO_STRETCH;
        m.dmFields |= DM_DISPLAYFIXEDOUTPUT;
    }
    e = ChangeDisplaySettingsA(&m, CDS_FULLSCREEN);
    say(e == DISP_CHANGE_SUCCESSFUL, "mode set", e);
    now_is(w, h);
    window = cover(w, h);
    pump(seconds * 1000);
    DestroyWindow(window);
    e = ChangeDisplaySettingsA(NULL, 0);
    say(e == DISP_CHANGE_SUCCESSFUL, "mode back", e);
    pump(1000);
    now_is(was_w, was_h);
}

static void d3d(int w, int h, int seconds)
{
    D3DPRESENT_PARAMETERS p = {.BackBufferWidth = w,
                               .BackBufferHeight = h,
                               .BackBufferFormat = D3DFMT_X8R8G8B8,
                               .BackBufferCount = 1,
                               .SwapEffect = D3DSWAPEFFECT_DISCARD,
                               .PresentationInterval = D3DPRESENT_INTERVAL_ONE};
    static const D3DCOLOR colours[] = {0xffff0000, 0xff00ff00, 0xff0000ff, 0xffffffff};
    int was_w = GetSystemMetrics(SM_CXSCREEN), was_h = GetSystemMetrics(SM_CYSCREEN);
    IDirect3D9 *d3 = Direct3DCreate9(D3D_SDK_VERSION);
    IDirect3DDevice9 *dev = NULL;
    HWND window = cover(w, h);
    DWORD end, frames = 0, lost = 0, first;
    HRESULT e, was = S_OK;

    say(d3 != NULL, "Direct3DCreate9", 0);
    if (!d3)
        return;
    say(TRUE, "GetAdapterModeCount X8R8G8B8",
        IDirect3D9_GetAdapterModeCount(d3, 0, D3DFMT_X8R8G8B8));
    p.hDeviceWindow = window;
    e = IDirect3D9_CreateDevice(d3, 0, D3DDEVTYPE_HAL, window, D3DCREATE_SOFTWARE_VERTEXPROCESSING,
                                &p, &dev);
    say(SUCCEEDED(e), "CreateDevice, full screen", e);
    if (SUCCEEDED(e)) {
        now_is(w, h);
        first = GetTickCount();
        end = first + seconds * 1000;
        while ((LONG)(end - GetTickCount()) > 0) {
            RECT mark = {frames * 4 % w, h / 2 - 20, frames * 4 % w + 40, h / 2 + 20};

            pump(0);
            e = IDirect3DDevice9_TestCooperativeLevel(dev);
            if (e == D3DERR_DEVICENOTRESET)
                e = IDirect3DDevice9_Reset(dev, &p);
            if (SUCCEEDED(e)) {
                IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET, colours[frames / 60 % 4], 1,
                                       0);
                IDirect3DDevice9_Clear(dev, 1, (D3DRECT *)&mark, D3DCLEAR_TARGET, 0xff000000, 1, 0);
                e = IDirect3DDevice9_Present(dev, NULL, NULL, NULL, NULL);
            }
            if (e != was) {
                printf("%6lu ms       frame %lu: 0x%08lx\n", GetTickCount() - began, frames, e);
                lost += FAILED(e) && SUCCEEDED(was);
                was = e;
            }
            if (SUCCEEDED(e))
                frames++;
            else
                pump(200);
        }
        printf("%6lu ms       %lu frames in %lu ms, %lu losses\n", GetTickCount() - began, frames,
               GetTickCount() - first, lost);
        say(SUCCEEDED(was) && frames, "the last frame was shown", was);
        now_is(w, h);
        IDirect3DDevice9_Release(dev);
    }
    IDirect3D9_Release(d3);
    DestroyWindow(window);
    pump(1500);
    now_is(was_w, was_h);
}

int main(int n, char **v)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    began = GetTickCount();
    if (n == 2 && !strcmp(v[1], "list"))
        list();
    else if (n == 6 && !strcmp(v[1], "gdi"))
        gdi(atoi(v[2]), atoi(v[3]), !strcmp(v[4], "stretch"), atoi(v[5]));
    else if (n == 5 && !strcmp(v[1], "d3d"))
        d3d(atoi(v[2]), atoi(v[3]), atoi(v[4]));
    else
        return 2;
    printf("%s\n", bad ? "RESULT: FAIL" : "RESULT: OK");
    return bad;
}
