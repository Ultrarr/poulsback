// SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
// SPDX-License-Identifier: MIT
// Has the video decoder of the GMA 500 model paint pictures through the installed driver, without the
// user-mode driver, and reads them back.
// usage: video.exe SECONDS   a picture, then another once it is there; every loss is printed
// The exit code is 0 when every picture was right.
#include "../../sgx/test/picture.h"
#include "poulsback_bo_uapi.h"
#include "poulsback_video_uapi.h"
#include "poulsback_wddm.h"
#include <windows.h>
#include <winternl.h> /* NTSTATUS */
#include <d3dkmthk.h>
#include <stdio.h>
#include <stdlib.h>

static D3DKMT_HANDLE adapter, device;

/* DATA goes out and comes back; MORE goes after it. */
static int ask(unsigned op, void *data, unsigned bytes, const void *more, unsigned more_bytes)
{
    struct {
        struct pbwddm_escape head;
        char data[256];
    } r = {.head = {.magic = PBWDDM_MAGIC,
                    .version = PBWDDM_VERSION,
                    .op = op,
                    .size = sizeof(r.head) + bytes + more_bytes}};
    const D3DKMT_ESCAPE escape = {.hAdapter = adapter,
                                  .hDevice = device,
                                  .Type = D3DKMT_ESCAPE_DRIVERPRIVATE,
                                  .pPrivateDriverData = &r,
                                  .PrivateDriverDataSize = sizeof(r)};

    memcpy(r.data, data, bytes);
    if (more_bytes)
        memcpy(r.data + bytes, more, more_bytes);
    const NTSTATUS status = D3DKMTEscape(&escape);
    if (status < 0) {
        printf("request %u: status 0x%08lx\n", op, (unsigned long)status);
        exit(1);
    }
    memcpy(data, r.data, bytes);
    return r.head.result;
}

static void must(int result, const char *what)
{
    if (!result)
        return;
    printf("%s: %d, 0x%08x\n", what, result, (unsigned)result);
    exit(1);
}

static void *buffer(struct poulsback_video_bo *entry, unsigned *address)
{
    struct poulsback_bo_create b = {
        .abi = POULSBACK_BO_ABI, .bo_class = POULSBACK_BO_CLASS_GENERAL, .size = PICTURE_BYTES};
    struct pbwddm_bo map = {0};

    must(ask(PBWDDM_ESCAPE_BO_CREATE, &b, sizeof(b), NULL, 0), "a buffer");
    map.handle = entry->handle = b.handle;
    must(ask(PBWDDM_ESCAPE_BO_MAP, &map, sizeof(map), NULL, 0), "its view");
    *address = (unsigned)b.gpu_va;
    return (void *)(uintptr_t)map.address;
}

int main(int argc, char **argv)
{
    D3DKMT_OPENADAPTERFROMHDC open_adapter = {.hDc = GetDC(NULL)};
    D3DKMT_CREATEDEVICE create = {0};
    struct pbwddm_adapter info = {0};
    const D3DKMT_QUERYADAPTERINFO query = {.Type = KMTQAITYPE_UMDRIVERPRIVATE,
                                           .pPrivateDriverData = &info,
                                           .PrivateDriverDataSize = sizeof(info)};
    D3DKMT_QUERYADAPTERINFO q = query;
    const HANDLE event = CreateEventA(NULL, FALSE, FALSE, NULL);
    struct pbwddm_open open = {.event = (unsigned)(uintptr_t)event};
    struct poulsback_video_bo list[3] = {{0}, {0}, {0, POULSBACK_VIDEO_BO_WRITE}};
    unsigned at[3], right = 0, lost = 0, wrong = 0, longest = 0;
    void *view[3];
    const DWORD began = GetTickCount(), ms = argc > 1 ? (DWORD)atoi(argv[1]) * 1000u : 0;

    must((int)D3DKMTOpenAdapterFromHdc(&open_adapter), "the screen's adapter");
    create.hAdapter = q.hAdapter = adapter = open_adapter.hAdapter;
    must((int)D3DKMTQueryAdapterInfo(&q), "the adapter");
    printf("adapter flags %u, 2 is the decoder\n", info.flags);
    must((int)D3DKMTCreateDevice(&create), "a device");
    device = create.hDevice;
    must(ask(PBWDDM_ESCAPE_OPEN, &open, sizeof(open), NULL, 0), "the opening");
    volatile LONG *const status = (volatile LONG *)(uintptr_t)open.status;
    for (unsigned i = 0; i < 3; i++)
        view[i] = buffer(&list[i], &at[i]);
    if (!picture_commands(view[0], at[0], at[1], at[2]))
        return 1;
    do {
        struct poulsback_video_submit s = {
            .abi = POULSBACK_VIDEO_ABI,
            .context_id = 1,
            .cmd_bo_handle = list[0].handle,
            .msg_offset = PICTURE_MESSAGE,
            .msg_count = 1,
            .msg_bytes = PICTURE_MESSAGE_BYTES,
            .bo_count = 3,
            .bos = sizeof(struct pbwddm_escape) + sizeof(s),
            .out_syncobj = 1,
        };
        const DWORD from = GetTickCount();
        int result;

        memset(view[2], 0, PICTURE_BYTES);
        result = ask(PBWDDM_ESCAPE_VIDEO_SUBMIT, &s, sizeof(s), list, sizeof(list));
        while (!result && !status[1] && GetTickCount() - from < 10000u)
            WaitForSingleObject(event, 100);
        longest = max(longest, GetTickCount() - from);
        if (!result)
            result = status[1];
        if (result != 1) {
            printf("%6lu ms: picture %u ended with %d after %lu ms\n", from - began,
                   right + lost + wrong, result, GetTickCount() - from);
            fflush(stdout);
            lost++;
            Sleep(500);
        } else if (picture_painted(view[2])) {
            right++;
        } else {
            wrong++;
        }
    } while (GetTickCount() - began < ms);
    printf("%u pictures right, %u wrong, %u lost, the longest took %u ms: %s\n", right, wrong, lost,
           longest, right && !wrong && !lost ? "RESULT: OK" : "RESULT: not every picture");
    return !right || wrong || lost;
}
