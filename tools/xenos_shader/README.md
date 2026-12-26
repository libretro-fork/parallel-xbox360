# Direct3D 9 bytecode to Xbox 360 shaders

`xenos_shader` reads a compiled Direct3D 9 shader, a shader model 2 or 3
token stream as `fxc /T vs_3_0` writes it for a PC, and writes the same
program as an Xbox 360 shader: Xenos microcode in the container the
console's Direct3D and libxenon's `Xe_LoadShaderFromMemory` load one from.
It is the opposite direction to the core's shader translators, and it is a
build tool: the core never runs it.

```
cc -O2 tools/xenos_shader/xenos_shader.c tools/xenos_shader/xenos_shader_container.c tools/xenos_shader/xenos_shader_main.c -o xenos_shader
./xenos_shader stock_vs.cso stock_vs.xvu
./xenos_shader --microcode stock_vs.cso stock_vs.ucode
```

Everything is written big-endian. The tool also prints what it put in the
container: each vertex input with the address of its fetch, each
interpolator, the samplers read and the float constants the program
defines.

## What is translated

- Arithmetic: `mov add sub mad mul rcp rsq dp3 dp4 min max slt sge exp log
  lrp frc pow abs nrm sincos cmp dp2add`, with saturation, negation and
  absolute values.
- `texld` from a 2D sampler.
- `ifc`, `else`, `endif`, nested up to eight deep. There is no jump: each
  level of nesting keeps whether it runs in a register, and its
  instructions are predicated on that.
- `rep`, `endrep` whose count is a literal (`defi`). The instructions
  between are written out that many times, so no int constant is needed.
- `mova` and float constants read by `a0` in a vertex shader.
- `dsx`, `dsy`, through the texture unit's gradient fetch.

Refused by name, never approximated: a branch on a bool constant (`if b0`),
a loop whose count the program sets at run time, `loop` and `aL`
addressing, `break`, `texkill`, `texldl`/`texldb`/`texldp`/`texldd`, cube
and volume samplers, `vPos`, `vFace`, fog and point size outputs, predicated
instructions, subroutines.

## The container

| Part | What is in it | How it is known |
| --- | --- | --- |
| Header | magic, where the microcode starts, its size, where the three parts below are | every field |
| Constant table | Direct3D 9's table from the bytecode's `CTAB` comment, in big-endian | every field |
| Definitions | the float constants the program defines: which fours of registers, runs of registers, where their values are | every field |
| Description | microcode size, highest register, interpolator count and components, colour output | every field but the ones below |
| Vertex shader lists | each fetch and what it brings, each interpolator, every instruction that exports one | every field but the ones below |
| Microcode | the defined constants' values, then the program | |

Copied from the console compiler's output without knowing what they mean:

- the one-entry list `0x290` every vertex shader has;
- the flags of a vertex element: 1 on the first, 3 on the last, 0 between.
  The first is the position's in every shader looked at, so the
  position's fetch is put first here. An older compiler wrote 2 on the
  last;
- the pixel shader's sampling word, 8. An older compiler wrote 4;
- the word that says which bool and int constants are used, always 0
  here, because none are.

A pixel shader that writes anything but colour 0 alone gets no container:
no shader looked at shows how depth or several colours are described.

## Where the layout comes from

33 shaders built by the console's compiler that open homebrew carries,
most with their HLSL beside them: libxenon's cube example, ZLX,
libSDLXenon, mupen64-360 and the pair in RetroArch's own libxenon video
driver. `test --containers <files>` takes each apart and describes its
microcode over again with this tool's writer; the description, the
definitions and the microcode come out byte for byte for all 33, apart
from the two older-compiler values and the bool/int word above, and one
shader's int definitions, which this tool never writes. The
RetroArch pair is in the test as a fixture, and those two have to come out
with nothing let pass.

The microcode follows the same shaders where they show a convention:

- A vertex fetch has no format, stride or offset and reads fetch constant
  95. Direct3D fills those in for the vertex declaration bound, finding
  the fetches by the container's list.
- A fetch ends its exec; what reads it is in a later one.
- An `alloc` sits in front of the first exec that writes that kind of
  output.
- An exec whose last instruction sets the predicate says so.
- An empty instruction ends the program.

## What nothing here has confirmed

No console, and no Direct3D from the console's SDK, has loaded a container
this tool wrote. Xenia's interpreter runs the microcode, but texture and
gradient fetches read as zero there, so these are encodings only:

- the gradient fetch behind `dsx` and `dsy` (no shader looked at uses
  one; the layout is Xenia's);
- a texture fetch in a vertex shader, and a fetch under a predicate.

A vertex shader's additions and multiplications round toward zero on the
console, which the interpreter reproduces. A program that multiplies a sine
by tens of thousands and keeps the fraction, the usual shader hash, gives
other pseudo-random numbers there than on a PC.

## How it is checked

`tools/tests/run_xenos_shader_tests.sh` builds Xenia's microcode interpreter
(`src/xenia/gpu/shader_interpreter.cc`) by itself and runs 800 random
programs, vertex and pixel, shader model 2 and 3, half of them with
branches and loops, through both it and a Direct3D 9 evaluator in the
test, from the same inputs. Each program goes through its container: the
test reads the microcode, the vertex elements, the interpolators and the
defined constants back out of it, and fills in the vertex fetches the way
Direct3D does. Given compiled shader files as arguments, the test binary
compares those instead.
