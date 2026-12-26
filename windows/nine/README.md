# Gallium Nine on poulsback

Mesa removed Nine, its Direct3D 9 state tracker, after the 25.1 series. `nine-port.patch` moves Nine
from Mesa 25.1.9 to 26.3.3, the release poulsback builds with, and adds a shader model 2.0 mode, a
test program and a layer for the Direct3D 9 DDI.

## State

- `nine-run` draws 29 scenes: fixed function, lighting, fog, depth, pixel shaders 1.1, 1.4 and 2.0,
  blurs and texture blending. On softpipe they are the same bytes with full and with poulsback's
  capabilities.
- On a GMA 500 (Sony VAIO P, Linux) all 29 are within the test's tolerance: at most 3/255 from the
  reference, apart from 26 pixels at texel borders in `lighting`.
- The Windows build draws the same 29 scenes in Wine, directly and through the DDI layer. The
  layer's call test makes 860 checks and leaves no object behind. The caller there is a stand-in for
  `d3d9.dll` (`ddi_runtime.c`), so a misread part of Microsoft's documentation would not show.
- `nine_ddi_platform` (`nine_ddi.h`) is where memory, shared surfaces and presentation join the
  Windows kernel; the tests give it ordinary memory. No DLL is built.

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
`nine-ddi-calls.exe` are targets beside it.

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

## Changes to Nine

- `D3DQUERYTYPE_EVENT` waits on a fence, as poulsback has no `PIPE_QUERY_GPU_FINISHED`.
- A driver with `packed_uniforms` gets its pixel shader constants in dwords.
- Direct3D's depth range 0..1 becomes -1..1 in the vertex shader and the viewport, and the viewport
  moves Direct3D 9's pixel centre by half a pixel.
- Partial clears go through `clear()` with a rectangle.
- Lighting becomes straight-line code for the light types in use.
- Vertex colours are clamped to 0..1 below shader model 3.0, which lets poulsback use its byte forms.
- A texture can take memory with contents (`import`), so an opened shared surface is not cleared.
- The softpipe reference draws a pixel whose centre lies on a left edge, as Direct3D 9 does.
