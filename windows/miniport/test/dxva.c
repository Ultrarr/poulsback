// SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
// SPDX-License-Identifier: MIT
// Decodes H.264 through the system's dxva2.dll, and so through the installed user-mode and kernel
// drivers, and shows the pictures in a window. The first picture holds its pixels uncompressed, so
// they are known exactly, and the others repeat it.
// usage: dxva.exe [PICTURES]
// The exit code is 0 when every call worked and the pictures were right: decoded ones, or on the
// GMA 500 model, which decodes nothing, the pattern that it paints instead.
#define COBJMACROS
#include <initguid.h>
#include <d3d9.h>
#include <dxva2api.h>
#include <dxva.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

#define WIDTH 320u
#define HEIGHT 240u
#define BLOCKS (WIDTH * HEIGHT / 256u)
#define SURFACES 4u
#define NV12 ((D3DFORMAT)MAKEFOURCC('N', 'V', '1', '2'))

static int failures;

static HRESULT step(const char *name, HRESULT hr)
{
    printf("%-28s 0x%08lx\n", name, (unsigned long)hr);
    fflush(stdout);
    failures += FAILED(hr);
    return hr;
}
/* For the calls of every picture: only a failure is worth a line. */
static bool worked(const char *name, HRESULT hr)
{
    if (FAILED(hr))
        step(name, hr);
    return SUCCEEDED(hr);
}

/* ---- the bitstream ---- */
struct bits {
    unsigned char *data;
    unsigned count;
};
static void put(struct bits *b, unsigned value, unsigned width)
{
    while (width--) {
        if (!(b->count % 8u))
            b->data[b->count / 8u] = 0;
        b->data[b->count / 8u] |= (unsigned char)((value >> width & 1u) << (7u - b->count % 8u));
        b->count++;
    }
}
static void put_ue(struct bits *b, unsigned value)
{
    unsigned width = 1;

    while ((value + 1u) >> width)
        width++;
    put(b, value + 1u, 2u * width - 1u);
}
/* Never below 32, so the data holds no start code and needs no escape. */
static unsigned luma(unsigned x, unsigned y)
{
    return 32u + (x * 3u + y * 5u + (x ^ y)) % 200u;
}
static unsigned chroma(unsigned x, unsigned y, unsigned plane)
{
    return 32u + (x * 2u + y * 7u + plane * 90u) % 200u;
}
/* One slice of the baseline profile: macroblocks of raw pixels, or all of them skipped. *START is
 * the bit after the header, from the byte after the NAL unit's own. The bytes. */
static unsigned slice(unsigned char *data, unsigned number, unsigned *start)
{
    static const unsigned char head[] = {0, 0, 1};
    struct bits b = {data, 32};

    memcpy(data, head, sizeof(head));
    data[3] = number ? 0x61 : 0x65;
    put_ue(&b, 0);              /* first_mb_in_slice */
    put_ue(&b, number ? 0 : 2); /* slice_type: P or I */
    put_ue(&b, 0);              /* pic_parameter_set_id */
    put(&b, number % 16u, 4);   /* frame_num */
    if (!number)                /* only the first is an IDR picture */
        put_ue(&b, 0);          /* idr_pic_id */
    put(&b, 0, number ? 3 : 2); /* no changes of the references, before or after */
    put_ue(&b, 0);              /* slice_qp_delta */
    *start = b.count - 32u;
    if (number)
        put_ue(&b, BLOCKS); /* mb_skip_run */
    for (unsigned block = 0; !number && block < BLOCKS; block++) {
        const unsigned x = block % (WIDTH / 16u) * 16u, y = block / (WIDTH / 16u) * 16u;

        put_ue(&b, 25); /* I_PCM */
        while (b.count % 8u)
            put(&b, 0, 1);
        for (unsigned i = 0; i < 256; i++)
            put(&b, luma(x + i % 16u, y + i / 16u), 8);
        for (unsigned i = 0; i < 128; i++)
            put(&b, chroma(x / 2u + i % 8u, y / 2u + i % 64u / 8u, i / 64u), 8);
    }
    put(&b, 1, 1); /* rbsp_trailing_bits */
    return (b.count + 7u) / 8u;
}

/* ---- decoding ---- */
struct decoder {
    IDirectXVideoDecoder *object;
    IDirect3DSurface9 *surface[SURFACES];
    unsigned char *data;
};
static bool fill(struct decoder *d, unsigned type, const void *from, unsigned bytes,
                 DXVA2_DecodeBufferDesc *desc)
{
    void *to;
    UINT room;

    if (!worked("GetBuffer", IDirectXVideoDecoder_GetBuffer(d->object, type, &to, &room)))
        return false;
    if (bytes > room) {
        printf("the buffer %u holds %u bytes, not %u\n", type, room, bytes);
        failures++;
        bytes = 0;
    }
    memcpy(to, from, bytes);
    *desc = (DXVA2_DecodeBufferDesc){.CompressedBufferType = type, .DataSize = bytes};
    return worked("ReleaseBuffer", IDirectXVideoDecoder_ReleaseBuffer(d->object, type)) && bytes;
}
/* Picture NUMBER goes to the surface of its turn and refers to the one before. */
static bool decode(struct decoder *d, unsigned number)
{
    const unsigned target = number % SURFACES, before = (number + SURFACES - 1u) % SURFACES;
    DXVA_PicParams_H264 p = {.wFrameWidthInMbsMinus1 = WIDTH / 16u - 1u,
                             .wFrameHeightInMbsMinus1 = HEIGHT / 16u - 1u,
                             .num_ref_frames = 1,
                             .chroma_format_idc = 1,
                             .RefPicFlag = 1,
                             .MbsConsecutiveFlag = 1,
                             .frame_mbs_only_flag = 1,
                             .IntraPicFlag = !number,
                             .StatusReportFeedbackNumber = number + 1u,
                             .direct_8x8_inference_flag = 1,
                             .pic_order_cnt_type = 2,
                             .ContinuationFlag = 1,
                             .frame_num = (USHORT)(number % 16u)};
    DXVA_Qmatrix_H264 q;
    DXVA_Slice_H264_Long s = {.NumMbsForSlice = BLOCKS, .slice_type = number ? 0 : 2};
    DXVA2_DecodeBufferDesc desc[4];
    const DXVA2_DecodeExecuteParams execute = {.NumCompBuffers = 4, .pCompressedBuffers = desc};
    unsigned start;
    bool good;

    p.CurrPic.bPicEntry = (UCHAR)target;
    p.CurrFieldOrderCnt[0] = p.CurrFieldOrderCnt[1] = (INT)(2u * number);
    memset(p.RefFrameList, 0xff, sizeof(p.RefFrameList));
    memset(s.RefPicList, 0xff, sizeof(s.RefPicList));
    memset(&q, 16, sizeof(q));
    if (number) {
        p.RefFrameList[0].bPicEntry = (UCHAR)before;
        p.FrameNumList[0] = (USHORT)((number - 1u) % 16u);
        p.FieldOrderCntList[0][0] = p.FieldOrderCntList[0][1] = (INT)(2u * number - 2u);
        p.UsedForReferenceFlags = 3;
        s.RefPicList[0][0].bPicEntry = 0;
    }
    s.SliceBytesInBuffer = slice(d->data, number, &start);
    s.BitOffsetToSliceData = (USHORT)start;
    if (!worked("BeginFrame", IDirectXVideoDecoder_BeginFrame(d->object, d->surface[target], NULL)))
        return false;
    good = fill(d, DXVA2_PictureParametersBufferType, &p, sizeof(p), &desc[0]) &&
           fill(d, DXVA2_InverseQuantizationMatrixBufferType, &q, sizeof(q), &desc[1]) &&
           fill(d, DXVA2_SliceControlBufferType, &s, sizeof(s), &desc[2]) &&
           fill(d, DXVA2_BitStreamDateBufferType, d->data, s.SliceBytesInBuffer, &desc[3]) &&
           worked("Execute", IDirectXVideoDecoder_Execute(d->object, &execute));
    return worked("EndFrame", IDirectXVideoDecoder_EndFrame(d->object, NULL)) && good;
}

/* What a decoded surface holds. */
static const char *contents(IDirect3DSurface9 *surface)
{
    unsigned decoded = 0, painted = 0;
    D3DLOCKED_RECT lock;
    D3DSURFACE_DESC desc;

    if (!worked("GetDesc", IDirect3DSurface9_GetDesc(surface, &desc)) ||
        !worked("LockRect", IDirect3DSurface9_LockRect(surface, &lock, NULL, D3DLOCK_READONLY)))
        return NULL;
    const BYTE *y = lock.pBits, *uv = y + desc.Height * (unsigned)lock.Pitch;
    const unsigned first = y[0] - 48u;
    for (unsigned row = 0; row < HEIGHT; row++)
        for (unsigned x = 0; x < WIDTH; x++) {
            const unsigned at = y[row * (unsigned)lock.Pitch + x];

            decoded += at == luma(x, row);
            painted += at == 48u + ((first + x + row) & 127u);
        }
    for (unsigned row = 0; row < HEIGHT / 2u; row++)
        for (unsigned x = 0; x < WIDTH; x++) {
            const unsigned at = uv[row * (unsigned)lock.Pitch + x];

            decoded += at == chroma(x / 2u, row, x % 2u);
            painted += at == (x % 2u ? 104u : 160u);
        }
    worked("UnlockRect", IDirect3DSurface9_UnlockRect(surface));
    if (decoded == WIDTH * HEIGHT * 3u / 2u)
        return "decoded";
    if (painted == WIDTH * HEIGHT * 3u / 2u)
        return "the model's pattern";
    printf("of %u bytes %u are right\n", WIDTH * HEIGHT * 3u / 2u, decoded);
    return NULL;
}

static bool decoder_start(struct decoder *d, IDirect3DDevice9 *device)
{
    IDirectXVideoDecoderService *service;
    const DXVA2_VideoDesc form = {.SampleWidth = WIDTH, .SampleHeight = HEIGHT, .Format = NV12};
    DXVA2_ConfigPictureDecode *configs;
    const DXVA2_ConfigPictureDecode *config = NULL;
    GUID *modes;
    UINT count;
    bool h264 = false;

    if (FAILED(step("DXVA2CreateVideoService",
                    DXVA2CreateVideoService(device, &IID_IDirectXVideoDecoderService,
                                            (void **)&service))) ||
        FAILED(step("GetDecoderDeviceGuids",
                    IDirectXVideoDecoderService_GetDecoderDeviceGuids(service, &count, &modes))))
        return false;
    for (unsigned i = 0; i < count; i++) {
        printf("a mode                       %08lx\n", modes[i].Data1);
        h264 |= !!IsEqualGUID(&modes[i], &DXVA2_ModeH264_E);
    }
    CoTaskMemFree(modes);
    if (!h264 || FAILED(step("GetDecoderConfigurations",
                             IDirectXVideoDecoderService_GetDecoderConfigurations(
                                 service, &DXVA2_ModeH264_E, &form, NULL, &count, &configs))))
        return false;
    for (unsigned i = 0; i < count; i++)
        if (configs[i].ConfigBitstreamRaw == 1)
            config = &configs[i];
    if (!config)
        return false;
    d->data = malloc(BLOCKS * 400u);
    return d->data &&
           SUCCEEDED(step("CreateSurface",
                          IDirectXVideoDecoderService_CreateSurface(
                              service, WIDTH, HEIGHT, SURFACES - 1u, NV12, D3DPOOL_DEFAULT, 0,
                              DXVA2_VideoDecoderRenderTarget, d->surface, NULL))) &&
           SUCCEEDED(step("CreateVideoDecoder", IDirectXVideoDecoderService_CreateVideoDecoder(
                                                    service, &DXVA2_ModeH264_E, &form, config,
                                                    d->surface, SURFACES, &d->object)));
}

static IDirectXVideoProcessor *processor_start(IDirect3DDevice9 *device)
{
    IDirectXVideoProcessorService *service;
    IDirectXVideoProcessor *processor = NULL;
    const DXVA2_VideoDesc form = {.SampleWidth = WIDTH, .SampleHeight = HEIGHT, .Format = NV12};

    if (SUCCEEDED(step("the processor's service",
                       DXVA2CreateVideoService(device, &IID_IDirectXVideoProcessorService,
                                               (void **)&service))))
        step("CreateVideoProcessor", IDirectXVideoProcessorService_CreateVideoProcessor(
                                         service, &DXVA2_VideoProcProgressiveDevice, &form,
                                         D3DFMT_X8R8G8B8, 0, &processor));
    return processor;
}
static bool show(IDirect3DDevice9 *device, IDirectXVideoProcessor *processor,
                 IDirect3DSurface9 *picture)
{
    const RECT whole = {0, 0, WIDTH, HEIGHT}, window = {0, 0, 2 * WIDTH, 2 * HEIGHT};
    DXVA2_VideoSample sample = {.End = 1,
                                .SampleFormat.SampleFormat = DXVA2_SampleProgressiveFrame,
                                .SrcSurface = picture,
                                .SrcRect = whole,
                                .DstRect = window,
                                .PlanarAlpha.Value = 1};
    const DXVA2_VideoProcessBltParams blt = {.TargetRect = window,
                                             .BackgroundColor = {0x8000, 0x8000, 0x1000, 0xffff},
                                             .Alpha.Value = 1};
    IDirect3DSurface9 *target;
    bool good;

    if (!worked("GetBackBuffer",
                IDirect3DDevice9_GetBackBuffer(device, 0, 0, D3DBACKBUFFER_TYPE_MONO, &target)))
        return false;
    good = worked("VideoProcessBlt", IDirectXVideoProcessor_VideoProcessBlt(processor, target, &blt,
                                                                            &sample, 1, NULL));
    IDirect3DSurface9_Release(target);
    return good && worked("Present", IDirect3DDevice9_Present(device, NULL, NULL, NULL, NULL));
}

int main(int argc, char **argv)
{
    const unsigned pictures = argc > 1 ? (unsigned)atoi(argv[1]) : 200u;
    D3DPRESENT_PARAMETERS p = {.BackBufferWidth = 2 * WIDTH,
                               .BackBufferHeight = 2 * HEIGHT,
                               .BackBufferFormat = D3DFMT_X8R8G8B8,
                               .SwapEffect = D3DSWAPEFFECT_DISCARD,
                               .Windowed = TRUE,
                               .PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE};
    RECT frame = {0, 0, 2 * WIDTH, 2 * HEIGHT};
    IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
    IDirect3DDevice9 *device;
    IDirectXVideoProcessor *processor;
    struct decoder d = {0};
    const char *first = NULL, *last = NULL;
    unsigned sent = 0;
    DWORD from;

    AdjustWindowRect(&frame, WS_OVERLAPPEDWINDOW, FALSE);
    p.hDeviceWindow =
        CreateWindowA("STATIC", "dxva", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 60, 60,
                      frame.right - frame.left, frame.bottom - frame.top, NULL, NULL, NULL, NULL);
    if (!d3d || FAILED(step("CreateDevice", IDirect3D9_CreateDevice(
                                                d3d, 0, D3DDEVTYPE_HAL, p.hDeviceWindow,
                                                D3DCREATE_HARDWARE_VERTEXPROCESSING, &p, &device))))
        return 1;
    processor = processor_start(device);
    if (!decoder_start(&d, device) || !processor) {
        printf("RESULT: no decoder\n");
        return 1;
    }
    from = GetTickCount();
    for (; sent < pictures; sent++) {
        MSG message;

        while (PeekMessageA(&message, NULL, 0, 0, PM_REMOVE))
            DispatchMessageA(&message);
        if (!decode(&d, sent) || (!sent && !(first = contents(d.surface[0]))) ||
            !show(device, processor, d.surface[sent % SURFACES]))
            break;
    }
    if (sent)
        last = contents(d.surface[(sent - 1u) % SURFACES]);
    printf("%u pictures in %lu ms, the first: %s, the last: %s\n", sent, GetTickCount() - from,
           first ? first : "wrong", last ? last : "wrong");
    failures += sent != pictures || !first || !last;
    for (unsigned i = 0; i < SURFACES; i++)
        IDirect3DSurface9_Release(d.surface[i]);
    IDirectXVideoDecoder_Release(d.object);
    IDirectXVideoProcessor_Release(processor);
    printf("RESULT: %s, %d failures\n", failures ? "not right" : "OK", failures);
    return failures != 0;
}
