# Direct3D 9 bytecode to Xenos microcode

`xenos_shader` reads a compiled Direct3D 9 shader, a shader model 2 or 3
token stream as `fxc /T vs_3_0` writes it for a PC, and writes the Xenos
microcode for the same program. It is the opposite direction to the core's
shader translators, and it is a build tool: the core never runs it.

```
cc -O2 tools/xenos_shader/xenos_shader.c tools/xenos_shader/xenos_shader_main.c -o xenos_shader
./xenos_shader stock_vs.cso stock_vs.ucode
```

The microcode is written big-endian. The tool also prints what a console
shader container records besides the code: each vertex input with the
address of its fetch, each interpolator, the samplers read and the float
constants the program defines.

## What it does not do yet

- **The container.** The console's Direct3D loads a shader from a container
  (`0x102A11xx`) around the microcode, with a constant table, the literal
  constants and tables of vertex elements and interpolators. Several of its
  header fields are known only as offsets, not as meanings, so writing one
  needs shaders compiled by the console's own compiler to compare with.
  Until then the output cannot be given to `CreateVertexShader` or
  `CreatePixelShader` on the console.
- **Flow control and the rest.** Loops (`rep`, `loop`), branches (`if`),
  relative addressing (`mova`), derivatives (`dsx`, `dsy`), `texkill`,
  projected and biased texture fetches, cube and volume samplers, `vPos`
  and `vFace` are refused by name. Nothing is translated approximately.
- **What only the console can confirm.** Vertex inputs are fetched as four
  floats each from fetch constant 0, on the assumption that Direct3D
  rewrites the fetches for the vertex declaration bound; an instruction
  that reads what a fetch brings is marked to wait for it; each `alloc`
  sits in front of the first exec that writes that kind of output. Xenia
  does not depend on any of the three.

## How it is checked

`tools/tests/run_xenos_shader_tests.sh` builds Xenia's microcode interpreter
(`src/xenia/gpu/shader_interpreter.cc`) by itself and runs 400 random
straight-line programs, vertex and pixel, shader model 2 and 3, through
both it and a Direct3D 9 evaluator in the test, from the same inputs. Given
compiled shader files as arguments, the test binary compares those instead.

A vertex shader's additions and multiplications round toward zero on the
console, which the interpreter reproduces. A program that multiplies a sine
by tens of thousands and keeps the fraction, the usual shader hash, gives
other pseudo-random numbers there than on a PC.
