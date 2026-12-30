# Gallium Nine on poulsback

Mesa removed Nine, its Direct3D 9 state tracker, after the 25.1 series. `nine-port.patch` moves Nine
from Mesa 25.1.9 to 26.3.3, the release poulsback builds with, and adds a shader model 2.0 mode, a
test program, a layer for the Direct3D 9 DDI and `pbd3d9.dll`, the user-mode display driver.

## State

- `nine-run` draws 39 scenes: fixed function, lighting, fog, depth, a shadow map, pixel shaders 1.1,
  1.4 and 2.0, blurs, tinted glass, texture blending, sRGB, a volume of 256 slices and signed
  textures. On softpipe they are the same bytes with full and with poulsback's capabilities, except
  `srgb` (within 3/255) and the signed textures (within 1/255).
- On a GMA 500 (Sony VAIO P, Linux) all are within the test's tolerance: at most 4/255 from the
  reference, apart from 26 pixels at texel borders in `lighting`.
- Where the GPU has no sRGB conversion, pixel shaders do it: of compressed textures after filtering,
  and of the output before blending, both of which Direct3D 9 allows. Reading costs about 9
  instructions a pixel, writing about 48. A clear encodes its colour on the CPU.
- The Windows build draws the same scenes in Wine, directly and through the DDI layer. The
  layer's call test leaves no object behind. The caller there is a stand-in for
  `d3d9.dll` (`ddi_runtime.c`), so a misread part of Microsoft's documentation would not show.
- `pbd3d9.dll` is that layer behind `OpenAdapter`, with `nine_wddm.c` joining it to the runtime's
  callbacks and to the miniport by [poulsback_wddm.h](../include/poulsback_wddm.h). When the miniport
  reports a running SGX it renders with poulsback's Gallium driver over the
  [Windows libdrm](../libdrm/README.md). Without the SGX `OpenAdapter` fails and Windows has no
  Direct3D 9 device, unless [softpipe is allowed](#softpipe-in-windows).
- On the CPU the scenes and the call test pass through the DLL in Wine and in Windows 7, where the
  scenes are the same bytes. The kernel there is a stand-in (`ddi_kernel.c`) that takes access to a
  surface away whenever it is unlocked and refuses a present with a locked one.
- In Windows 7 on the GMA 500 model the 29 scenes also run on the SGX through dxgkrnl and the
  installed miniport (`nine-kmt.exe`), and a program that draws a triangle and presents it runs
  through the real `d3d9.dll` without an error. Its window is black, as the model draws no triangle.
- Windows refuses to lock an allocation opened from a shared handle (`D3DKMTLock` returns
  `STATUS_INVALID_PARAMETER`), so copies between surfaces that can be targets are jobs of the GPU.
- For the SGX the stand-in has a second half (`ddi_sgx.c`, on with `DDI_SGX=1`) that checks every
  request and ends the jobs on a thread of its own, but draws nothing. All scenes are accepted there.
  With `DDI_SGX` naming the [SGX engine](../sgx/README.md#build-and-test) for Wine, its jobs run on
  the registers of the GMA 500 model, and with
  [the miniport's DLL](../miniport/README.md#test) through the built kernel driver too. In both the call test's comparisons of drawn pixels fail and
  nothing else does, as no triangle is drawn. No SGX has drawn for the DLL yet.
- The call test also takes memory away (`shortage`): the stand-in refuses one allocation of the driver,
  or every one from it on, for each allocation in turn while a device is made, draws and makes its
  resources anew. The driver answers with an error, gives everything back and draws on once there is
  memory.
- `d3d9.dll` refuses every shader model 2.0 device whose driver does not set `D3DPMISCCAPS_FOGINFVF`,
  a bit that only drivers see: a transformed vertex may carry its own fog value. The layer sets it
  and the call test draws with such vertices.
- `ddraw.dll` allocates its Direct3D data by the size in `D3DDDICAPS_GETD3D3CAPS` and fills it without a
  check: a zero size ends the program, and Explorer asks DirectDraw before each notification. The
  older capabilities are the Direct3D 9 ones with the later bits removed, without colour keys.
- For lights in fixed function `d3d9.dll` makes `vs_2_0` shaders with `ifc`, which the documentation
  has from `vs_2_x` on. The translator takes `ifc`, `break` and `breakc` there, and refuses a shader
  with any other instruction outside its version.
- A wide blur of a stretched texture is drawn in two steps (`nine_blur.c`). The window manager's glass
  reads a picture of a quarter of the width eight times a pixel, moved along y only, and tints the sum.
  The layer runs that shader once for each texel of the picture and the draw reads the result once a
  pixel. Because the shader is linear in the texels, both give the same colour before rounding. The layer
  proves that from the code of both shaders, the constants and the vertices: only sums and products with
  constants, no result past white, no blending, and taps that fall on whole texels along the
  stretched axis. It is done where it is faster by the measured cost of a read, which a window of glass
  reaches and a mere frame does not. In the recorded frames of the window manager no pixel moves by more
  than 1/255 on softpipe. On a GMA 500 (1600x768) the frames in which a window of glass moves take 43 ms
  in place of 48. There the two pictures differ by up to 4/255 at sharp edges, where the filter unit
  rounds eight reads or one, and the one in two steps is no further from softpipe's.
- Signed textures are kept with an offset that makes them unsigned: V8U8 as L8A8, Q8W8V8U8 as BGRA8 and
  V16U16 in the four bytes of BGRA8. The unit filters them and the pixel shader takes the offset off,
  in place of a signed format, for which no hardware source is known. Unfiltered V16U16 keeps its 16
  bits; filtered, it has the 8 bits of the unit's results.
- The desktop window manager draws through Direct3D 10 level 9_1, which takes a device only with
  `MaxAnisotropy` 2, volumes of 256, sRGB reads of DXT1, DXT2 and DXT4, sRGB writes to 32-bit
  targets and textures of V8U8, Q8W8V8U8 (cubes too) and V16U16. The SGX has no anisotropic filter: the layer reports 2, the smallest value that names one,
  and filters linearly.
- A draw looks only at the streams that its vertex declaration names. A program may leave a buffer of
  an earlier draw set in another stream, too short for the vertices of this one.
- `SetDisplayMode` hands the primary to `pfnSetDisplayModeCb`; the window manager calls it before its
  first present.
- After a loss of the SGX every flush, present and call that fails reports a removed device, so that
  the client opens a new one. Other calls do nothing.
- A lock of a surface with `DoNotWait` waits: poulsback has no map of an image that would not.
- With surfaces from the common heap in place of the stand-in's own pages, Wine's heap gave out
  memory still in use and the call test crashed on the CPU path. The cause is not known; the same test
  passes in Windows 7.

## Build

`$POULSBACK` is this repository, `$PORT` this directory. The archives are
[Mesa 26.3.3](https://archive.mesa3d.org/mesa-26.3.3.tar.xz) and
[Mesa 25.1.9](https://archive.mesa3d.org/mesa-25.1.9.tar.xz).

```sh
tar xf mesa-26.3.3.tar.xz && tar xf mesa-25.1.9.tar.xz && cd mesa-26.3.3
for p in $(cat $POULSBACK/src/gallium/mesa/patches/series); do
    patch -p1 < $POULSBACK/src/gallium/mesa/patches/$p; done
PYTHONPATH=$POULSBACK/packaging/tools:$POULSBACK/tools python3 -c "import sys, mesa; from pathlib \
    import Path; mesa.overlay(Path(sys.argv[1]), Path('src/gallium/drivers/poulsback'))" $POULSBACK
cp -r ../mesa-25.1.9/src/gallium/frontends/nine src/gallium/frontends/
cp -r ../mesa-25.1.9/include/D3D9 ../mesa-25.1.9/include/d3dadapter include/
cp -r $POULSBACK/windows/libdrm src/gallium/winsys/poulsback
mkdir -p src/gallium/winsys/poulsback/src
cp -r $POULSBACK/src/va $POULSBACK/src/video src/gallium/winsys/poulsback/src/
cp -r $POULSBACK/include/poulsback src/gallium/winsys/poulsback/include/
patch -p1 < $PORT/nine-port.patch
patch -p1 < $PORT/poulsback-64bit-host.patch   # only to build on 64-bit Linux
```

On Linux, with the pictures on softpipe and the driver on its tests' stub kernel:

```sh
meson setup ../linux -Dgallium-drivers=softpipe,poulsback -Dvulkan-drivers= -Dplatforms= \
    -Dglx=disabled -Degl=disabled -Dgbm=disabled -Dllvm=disabled -Dvalgrind=disabled \
    -Dzstd=disabled -Dpoulsback-selfcheck=true
ninja -C ../linux src/gallium/nine-run
mkdir -p reference && ../linux/src/gallium/nine-run full reference
../linux/src/gallium/nine-run gpu
```

For Windows 7, 32 bit (`min-windows-version=7` is needed, or the program calls a Windows 8 function):

```sh
meson setup ../win --cross-file $PORT/win32-cross.ini -Dgallium-drivers=softpipe \
    -Dvulkan-drivers= -Dplatforms=windows -Degl=disabled -Dllvm=disabled -Dzstd=disabled \
    -Dmin-windows-version=7 -Dc_link_args=-static -Dcpp_link_args=-static
ninja -C ../win src/gallium/nine-run.exe
```

The DDI layer needs `d3dumddi.h` from the NuGet package `Microsoft.Windows.WDK.x64`, and
`d3dukmdt.h` and `d3dkmdt.h` from `Microsoft.Windows.SDK.CPP` (used with 10.0.26100). With the three
in one directory and `-Dc_args="-idirafter DIRECTORY"` above, `nine-ddi.exe` and
`nine-ddi-calls.exe` are targets beside it. With `-I$POULSBACK/windows/include` in `c_args` too, so
are `pbd3d9.dll` and its tests, `nine-dll.exe` and `nine-dll-calls.exe`, which load it from their own
directory. With `d3dkmthk.h` of the SDK package in the same place as `d3dumddi.h` there are also
`nine-kmt.exe` and `nine-kmt-calls.exe`: the same two tests, but the DLL's calls to the kernel go to
Windows and the installed miniport, so they need the package of
[the miniport](../miniport/README.md) installed. For a DLL that can use the SGX, the drivers are `softpipe,poulsback` and
`-I$POULSBACK/include/uapi/poulsback` is in `c_args` too, with `-idirafter` and the directory that
`tools/check-inputs.py libva-headers` prints in this repository; `nine-run.exe gpu` then draws the scenes
with poulsback on its tests' stub kernel, as on Linux.

## The user-mode driver and memory

- A surface is a WDDM allocation when the runtime calls it shared or primary, or when it is a plain
  render target in a display format, since the runtime does not tell a window's back buffer from
  others. Everything else is memory of the process.
- On the SGX a shared surface is a buffer over its allocation, and each job lists the allocations it
  uses. A surface is locked only while the CPU works on it. A surface that is not 32 bits a pixel and
  not shared stays the driver's own memory.
- softpipe keeps what is bound mapped. Before each present, flush and release of an allocation the
  driver unbinds it, so that every lock is undone, and binds it again at the next draw.
- `OpenAdapter` fails where the miniport does not answer with this version's `pbwddm_adapter`.

### softpipe in Windows

softpipe draws on the CPU and is for tests. `pbd3d9.dll` uses it only where the miniport reports no
SGX and this value is set, in Wine too:

```bat
reg add HKLM\SYSTEM\CurrentControlSet\Services\poulsback /v SoftwareD3D /t REG_DWORD /d 1
```

Under Aero a Direct3D window stays without its picture this way, and `util_resource_copy_region:
mapping dst-texture failed` is printed for each frame. The program copies its back buffer into a
surface of the window manager, and Windows refuses to lock a surface that another process made. The
SGX copies it without a lock, which `nine-dll-calls.exe` checks with `DDI_SGX` set.

`nine-dll.exe` and `nine-dll-calls.exe` need it unless `DDI_SGX` is set.

## Test on a GMA 500

One static 32-bit program, for a machine that runs poulsback:

```sh
meson setup ../dev --cross-file $PORT/linux32-cross.ini --prefer-static \
    -Dgallium-drivers=softpipe,poulsback -Dvulkan-drivers= -Dplatforms= -Dglx=disabled \
    -Degl=disabled -Dgbm=disabled -Dllvm=disabled -Dvalgrind=disabled -Dzstd=disabled \
    -Dbuildtype=release -Db_ndebug=true -Dc_link_args=-static -Dcpp_link_args=-static
ninja -C ../dev src/gallium/nine-device
```

Copy `nine-device`, the `reference` directory of the Linux build and `device-test.sh` into one
directory there and run `sh device-test.sh`. It compares the scenes with the reference, times full
frames of 1600x768 and packs the result.

## Play a Windows program on Linux

`ddi_record.c` and `ddi_replay.c` take the frames of a real Windows program to a GMA 500 that runs
Linux: the same layer (`nine_ddi.c`) gets the same calls there, without dxgkrnl.

`pbrec.dll` and `ddi-desk.exe` are targets of the Windows build with `pbd3d9.dll`. To record, on a test
machine with the miniport installed, its SGX off and [softpipe allowed](#softpipe-in-windows):

1. In `System32` rename `pbd3d9.dll` to `pbd3d9r.dll` and copy `pbrec.dll` there as `pbd3d9.dll`.
2. Make `C:\pbt`, writable for everybody.
3. Start the program, or the window manager (`net start uxsms`) and `ddi-desk.exe`, which moves a glass
   window over others and opens the start menu and Flip 3D.

Each program leaves `C:\pbt\NAME-PID.pbr` with every call, shader, texture and the drawing of other
processes in the window manager's surfaces. It sees the capabilities of the GMA 500 (`ddi_caps.h`,
the output of `ddi-replay caps`). Draws are recorded and not made, so the screen stays black: with
`C:\pbt\draw.txt` they are made, slowly. A recording holds the program's own pictures, for the window
manager also those of Windows, so do not publish it.

`ddi-replay-device` is a target beside `nine-device` below when `c_args` also has
`-idirafter DIRECTORY` with the three headers; the `linux` directory of the tests has the little it needs of `windows.h`.

```sh
ddi-replay-device gpu dwm.exe-1708.pbr             # as Windows does it, two frames under way
ddi-replay-device gpu dwm.exe-1708.pbr wait        # the time of each frame alone
ddi-replay-device gpu dwm.exe-1708.pbr every=10    # every tenth frame as a picture
ddi-replay-device cpu dwm.exe-1708.pbr every=10 out=reference
```

A frame's time has no file reading and no drawing of other processes in it; what Windows itself adds
(dxgkrnl, the program's own work, the present) is not measured. The recorded scenes of `nine-dll.exe`
play on the CPU as the same bytes. `ddi-replay` is the same program on the driver's test kernel, which
shows refused calls without a GPU.

## Changes to Nine

- `D3DQUERYTYPE_EVENT` waits on a fence, as poulsback has no `PIPE_QUERY_GPU_FINISHED`.
- A driver with `packed_uniforms` gets its pixel shader constants in dwords.
- Direct3D's depth range 0..1 becomes -1..1 in the vertex shader and the viewport, and the viewport
  moves Direct3D 9's pixel centre by half a pixel.
- Partial clears go through `clear()` with a rectangle, colour and depth at once. A target below a
  larger depth buffer is such a clear too: on its own, that buffer would cost a pass over all of it.
- The integer and Boolean constants of a shader become literals of a program of its own for each set
  of values in use. The compiler then knows how many rounds a loop over lights has.
- Lighting becomes straight-line code for the light types in use.
- Vertex colours are clamped to 0..1 below shader model 3.0, which lets poulsback use its byte forms.
- Mip levels made on the device come from the driver's `generate_mipmap` where it has one: the general
  way draws into the levels, and poulsback's textures that are no render targets cannot be drawn into.
- A device whose creation fails for want of memory is freed without the parts it never had.
- A read of a depth texture compares one texel, whatever the filter
  ([depth textures](#depth-textures)). Fixed-function stages compare too.
- A texture can take memory with contents (`import`), so an opened shared surface is not cleared.
- The softpipe reference draws a pixel whose centre lies on a left edge, as Direct3D 9 does.

## Depth textures

Games draw a scene's depth from the light into a texture and compare with it. `format_ops` in
`nine_ddi.c` offers D16, D24X8 and D24S8 as textures. A read returns 1 where the third coordinate,
clamped to 0..1, is at most the stored depth, else 0. The fourth coordinate divides it in projected
reads. Border addressing compares with the border colour's red.

- The comparison takes one texel, also with a linear filter. The texture unit cannot compare, so the
  pixel shader does. A shader of one read and a multiplication has 25 instructions this way, 35 with a
  border, and 91 or 130 with four texels weighted. Shadow edges are therefore hard unless the game
  takes several reads.
- A shader must not read the depth buffer that the draw tests against. The driver skips such a draw.
- The formats that give the depth itself are not offered. INTZ is meant to be read while it is bound.
  Games that find DF24 also expect to fetch four texels at once, which the driver cannot do. DF16
  would only move the comparison into the game's shader.

`shadow` in `ddi_calls.c` checks all three formats with each filter, addressing and way to read. The
scene `shadow-map` of `nine-run` draws into such a texture and reads it.

## Video

Players decode through DXVA2: they fill the runtime's buffers for each picture, and the decoder writes
an NV12 surface that `VideoProcessBlt` or `StretchRect` then draws. `nine_video.c` turns those buffers
into libva's and gives them to [poulsback's VA driver](../../src/va/), which is linked into the DLL. The
SGX draws the surface where it lies. The CPU copies a picture only when a program locks it.

| | Offered where the miniport reports a decoder |
| --- | --- |
| Modes | `MPEG2_VLD`, `H264_E` (no film grain), up to 1920x1088, bit streams not encrypted |
| Surfaces | NV12, made as one resource whose sub-resources are the decoder's surfaces |
| Processor | one progressive picture to 32-bit RGB, scaled, over a background |

- The processor blends no second stream, changes no colours and does not deinterlace, and offers no
  such function. Interlaced streams decode, and both fields show together.
- `StretchRect` takes NV12 only as its source, with 32-bit RGB as the target. Copies between NV12
  surfaces and `ColorFill` of one are refused.
- `VC1_D` is not offered: DXVA leaves a VC-1 picture's header in the bit stream, while libva wants it
  read.
- Without a decoder no mode and no NV12 is offered, and players decode on the CPU.

`video` in `ddi_calls.c` decodes, locks and draws pictures of both modes. Its stand-in for the kernel
checks each submission as the driver does (`src/video/msvdx_validate.c`) and decodes nothing. With
[`pbsgx.dll`](../sgx/README.md#build-and-test) the submissions reach the real kernel part on the chip's
model, which paints a pattern where the commands put the picture, and `video` looks for it there.
