# Move a field through a grid

Use the experimental [flow solver](../engine/device/flow.hpp) to move four user-defined values per cell. For example, put dye concentrations in the first two channels and leave the other two zero. You choose the field, velocities and visualization.

## Plan a step

~~~cpp
#include <engine/device/flow.hpp>
namespace flow = engine::device::flow;

int main() {
    flow::Params params{
        {9, 5, 7, .125f},   // Width, height, depth and cell width in metres
        {0, 0, 0, .5f},     // Lower corner and seconds per tick
        {.25f, 0, 0, 0},    // Inflow in m/s, no speed cap
        {}                  // Cold pressure solve and linear sampling
    };
    auto grid = flow::layout(params);
    unsigned passes = 0;
    flow::step(8, [&](flow::Dispatch pass) { ++passes; });
    return grid.cells == 315 && grid.bytes == 25200 && passes == 11 ? 0 : 1;
}
~~~

This calculates storage and dispatches on the CPU. To run it, use the [CMake setup for a standalone host](fx-runtime.md). The default [Slang kernels](../engine/device/shaders/flow.slang) transport a passive field. They do not inject material or issue draws.

## Supply buffers

Allocate two sets of the following buffers. Store X first, then Y, then Z. Each cell needs 80 bytes total across both sets. Check each allocation against your device limits.

| Data | Per cell | Read binding | Write binding |
| --- | --- | --- | --- |
| Velocity on positive faces and spare component | float4 | 1 | 3 |
| Four scalar values | float4 | 2 | 4 |
| Pressure and divergence | float2 | 5 | 6 |

Bind the 64-byte `Params` block at 0. Initialize both sets, including pressure, before the first tick. Start with a uniform velocity of (0.25, 0, 0, 0). Set a single cell at (2, 2, 2) to (0.25, 0.5, 0.75, 1). In this example the whole value moves to (3, 2, 2) in one tick.

For each callback, bind velocity and scalars from `pass.field`, pressure from `pass.pressure` and writes to the opposite slots. Dispatch `grid.groups` and finish writes before the next dependent pass. The kernel order is `advectMain`, `divergenceMain`, an even 2–64 sweeps of `pressureMain` and `projectMain`. Draw from slot zero. Reuse it for extra cameras. Pause by skipping the step.

The default boundary supplies inflow at the negative faces. The positive faces open to zero pressure. Set `boundary.w` to a positive speed cap if needed. Set `options.x` to a fraction in [0,1] to retain pressure between ticks and `options.y` to 1 for bounded quadratic scalar sampling. Clear both sets on reset. Each dimension must be an integer from 3 to 2,048, with at most 2²⁸ cells total. Invalid layouts throw before scheduling. Validate storage and binding sizes in your host.

## Add a different source

Define `FLOW_CUSTOM` and supply a compatible `FlowParams` with `grid` and `origin`, your own advection step, inflow, expansion, pressure retention and speed limit. Write velocity W below −1.5 only to mark a solid in the intermediate field. The [example shader](../examples/last-coal/combustion.slang) implements these hooks. Its block, lighting and optical model belong to that example.

## Check the kernels

`make check` checks the layout, rejected inputs and dispatch order. To run the translation test for both interpolation modes, use a Visual Studio developer PowerShell with Slang 2026.24 on PATH. The following commands assume a fresh `make coal` has fetched GLM into its default directory. Substitute your own GLM include path if needed.

~~~powershell
New-Item -ItemType Directory -Force out/flow | Out-Null
$source = 'engine/device/shaders/flow.slang'
$entries = @()
foreach ($pass in 'advectMain','divergenceMain','pressureMain','projectMain') {
    $entries += @('-entry', $pass, '-stage', 'compute')
    slangc $source -entry $pass -stage compute -I . -matrix-layout-column-major -O2 -target dxil -profile sm_6_5 -o "out/flow/$pass.dxil"
    if ($LASTEXITCODE) { throw 'DXIL build failed' }
    slangc $source -entry $pass -stage compute -I . -matrix-layout-column-major -O2 -target wgsl -DWEB=1 -o "out/flow/$pass.wgsl"
    if ($LASTEXITCODE) { throw 'WGSL build failed' }
}
slangc $source @entries -I . -matrix-layout-column-major -O2 -target cpp -o out/flow/flow-cpu.hpp
if ($LASTEXITCODE) { throw 'CPU translation failed' }
cl /nologo /O2 /std:c++latest /EHsc /I. /Iout/flow /Iout/coal-native/_deps/glm-src examples/last-coal/review/flow-tests.cpp /Fo:out/flow/flow.obj /Fe:out/flow/check.exe
if ($LASTEXITCODE){throw 'Build failed'}
& out/flow/check.exe
if ($LASTEXITCODE){throw 'Flow test failed'}
~~~

The [translation test](../examples/last-coal/review/flow-tests.cpp) runs the translated kernels on the CPU. It checks all four components and a padded dispatch. It does not measure optical quality or device cost.
