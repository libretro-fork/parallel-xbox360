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
- `ifc`, `else`, `endif`, nested up to eight deep. There is no jump: each
  level of nesting keeps whether it runs in a register, and its
  instructions are predicated on that.
- `rep` and `loop`, as loops of the console's own. A literal count
  (`defi`) goes in an int constant the container defines, given out from
  the stage's last down past those the program is given; a count the
  program is given is the console's int constant of the same number, a
  pixel shader's from 16 on. A `rep` past 255 turns, which one constant
  cannot count, is written out that many times instead.
- Float constants read by `aL` in a vertex shader.
- `break` and `break_lt` and the like. The loop's turns get a level of
  their own, as a branch does, which the break clears: the rest of the turn
  does nothing and the console's loop ends on its predicate.
- `setp`, instructions predicated on `p0`, `if p0` and `breakp`, with any
  swizzle and with a not. `p0` is a register of ones and zeros: what a
  predicated instruction makes is made beside its destination and goes into
  it where `p0` is set, component for component. An output, which can't be
  read back, is written under the console's own predicate instead, and so is
  a pixel killed.
- `call`, `callnz` and what they call, written out where they are called,
  up to four one in another.
- `if b0` and `if !b0`, `else`, `endif` on a bool constant: of one that the
  program defines itself (`defb`) the side that runs, and of others as jumps
  on the console's own bool constants: over what follows where the bool is
  not as asked, and from the end of that over the `else`. A
  vertex shader's bools are the first 128, a pixel shader's the next. The
  jump waits for fetches before it by an instruction that does nothing
  else, as the console compiler has it.
- `oDepth`, its first component alone, as the console compiler writes it.
- A point's size (`oPts`, `dcl_psize`), and fog (`oFog`, `dcl_fog`) as the
  console compiler has it: an interpolator like any other. The console
  blends no fog of its own, so a pixel shader has to read it.
- `texkill`, as one comparison of the register with its own negative that
  writes nothing.
- `vPos`, in the register after the interpolators; and `vFace`, which is
  the sign of that register's first component, made one above or below
  zero once at the start.
- In a pixel shader `texld`, `texldp`, `texldb`, `texldl` and `texldd`, and
  in a vertex shader `texldl`, of 2D, cube and volume samplers. A bias, a
  level or the gradients are set by fetches of their own right before the
  one that uses them. A vertex shader's samplers are the console's from 16
  on. A fetch from what the one before it brings waits for it. A projected
  fetch
  divides first; a cube is fetched by its face and the place on it, which
  the console's cube operation gives.
- `mova` and float constants read by `a0` in a vertex shader.
- `dsx`, `dsy`, through the texture unit's gradient fetch.

Refused by name, never approximated: a `loop` past 255 turns, and `aL` read
inside a `rep` in its loop or for anything but a float constant.

`vFace` and cube fetches need numbers the program does not have. They go
in the last float constant the program does not read, which the container
defines like any the program does itself. A vertex shader that addresses
constants relatively needs its `CTAB` for that: without it nothing says how
far its arrays go, and the program is refused.

The console compiler's own shaders with a `break` in them do not compute
what Direct3D 9 says when Xenia's interpreter runs them, not even a simple
one: it keeps a counter with the `setp_*_push` and `setp_pop` operations.
Which of the two is wrong is not known here. This tool uses `setp_ne`
alone, and the ending of a loop on its predicate, which that compiler
writes the same way.

## The container

| Part | What is in it | How it is known |
| --- | --- | --- |
| Header | magic, where the microcode starts, its size, where the three parts below are | every field |
| Constant table | Direct3D 9's table from the bytecode's `CTAB` comment, in big-endian | every field |
| Definitions | the float constants the program defines: which fours of registers, runs of registers, where their values are | every field |
| Description | microcode size, highest register, interpolator count and components, how they are sampled, the colours and depth written, whether a vertex shader fetches before its position | every field but the ones below |
| Vertex shader lists | each fetch and what it brings, each interpolator, every instruction that exports one | every field but the ones below |
| Microcode | the defined constants' values, then the program | |

Copied from the console compiler's output without knowing what they mean:

- the one-entry list `0x290` a vertex shader with inputs has;
- the marks on vertex elements when there are two or more: 1 on the
  first, 3 on the last, 0 between (an older compiler wrote 2 on the
  last);
- nothing else: the word that says which int constants loops read and
  which bool constants branches read is understood (a bit for every two
  ints, one for every 64 bools).

A pixel shader has to write colour 0 and, if more, the colours right after
it. One that kills says so beside the colours it writes; one that reads
`vPos` says so, and in which register it arrives.

## Where the layout comes from

Two sources of shaders the console's own compiler built:

- 33 that open homebrew carries, most with their HLSL beside them:
  libxenon's cube example, ZLX, libSDLXenon, mupen64-360 and the pair in
  RetroArch's own libxenon video driver.
- The console SDK's `fxc` (2.0.21256.0) run on RetroArch's Direct3D 9
  programs and on small shaders written to isolate one field each.

`test --containers <files>` takes each apart and describes its microcode
over again with this tool's writer; the description, the definitions and
the microcode have to come out byte for byte. What is let pass there is
only the older compiler's mark on the last vertex element. Five of them are
in the test as fixtures with nothing let pass: the RetroArch libxenon pair,
two of RetroArch's programs as the SDK's `fxc` builds them, and one that
writes a point's size.

`test --pair <pc.cso> <console shader>` runs a shader the console compiler
built in the interpreter, with the constants the PC bytecode's table names
and the same inputs, against the Direct3D 9 meaning of the PC bytecode.
For RetroArch's programs the console compiler's code and this tool's give
the same results, including where both differ from a PC (below).

The microcode follows the same shaders where they show a convention:

- A vertex fetch has no format, stride or offset and reads fetch constant
  95. Direct3D fills those in for the vertex declaration bound, finding
  the fetches by the container's list.
- A fetch ends its exec; what reads it is in a later one.
- An `alloc` sits in front of the first exec that writes that kind of
  output, and in front of a loop that does.
- A loop's start names the control flow instruction after its end, and
  its end the one after its start.
- An exec whose last instruction sets the predicate says so.
- An empty instruction ends the program.

## What nothing here has confirmed

No console, and no Direct3D from the console's SDK, has loaded a container
this tool wrote. Xenia's interpreter runs the microcode, but texture and
gradient fetches read as zero there, so a texture fetch in a vertex shader
and a fetch under a predicate are encodings only. The gradient fetch
behind `dsx` and `dsy` is written the way the console compiler writes
`ddx` and `ddy`.

## Against the console's compiler

The translation goes instruction by instruction from bytecode that was
optimised for a PC, and then uses what a Xenos instruction has that a PC's
has not: its vector and its scalar half. What one component alone needs
(`rcp`, `rsq`, `exp`, `log`, a sine or cosine, a one-component `mov` or
`frc`) is made by a scalar half. So can an addition, multiplication,
minimum or maximum of one component be, of two components of the same
register or constant or of a constant and a register. Between two places
the control flow goes to or from, arithmetic is put in another order, what
most waits for first, two at a time where they go together. That is done
in a few ways and the one kept that costs least, a register counting for
one part in 64 of a program's instructions.

Before all of that, what a copy was made of is read where the copy was: a
PC's bytecode copies constants and inputs because one of its instructions
reads few of them. What nothing reads is then not worked out, and what was
only worked out to be copied out of the program goes out at once. After
it, registers are given out anew, the lowest that is free for as long as a
value is held: a console's shader runs on as many vertices or pixels at
once as their registers have room for.

Before the pairing, two instructions up to eight apart that do the same operation
into the same register from the same registers, a part of it each, become
one: a PC's bytecode, shader model 2's above all, has those wherever its
swizzles could not say the operation in one.

The console's compiler, starting from HLSL, is still shorter: on
RetroArch's 26 programs it needs 1,279 instructions where this tool
writes 1,451, with 139 registers together in both. It works three snow layers as one three-component vector where a PC's bytecode has them one
after the other, which nothing here does. Where that compiler is at hand,
its output is the one to ship; this tool is for building without it.

A vertex shader's additions and multiplications round toward zero on the
console, which the interpreter reproduces. A program that multiplies a sine
by tens of thousands and keeps the fraction, the usual shader hash, gives
other pseudo-random numbers there than on a PC.

## How it is checked

`tools/tests/run_xenos_shader_tests.sh` builds Xenia's microcode interpreter
(`src/xenia/gpu/shader_interpreter.cc`) by itself and runs 4,000 random
programs, vertex and pixel, shader model 2 and 3, half of them with
branches and loops, through both it and a Direct3D 9 evaluator in the
test, from the same inputs. Each program goes through its container: the
test reads the microcode, the vertex elements, the interpolators and the
defined constants back out of it, and fills in the vertex fetches the way
Direct3D does. The interpreter discards no pixel: the test has each kill write what it
compared to a register, and looks there. It has no textures: the test makes each texture
fetch into arithmetic on what it is asked (its coordinates, level and
gradients) and has its evaluator give the same, so that a fetch from the
wrong register shows. `--random <programs> [seed]` runs more programs, or
others. Given compiled shader files as arguments, the test binary
compares those instead. Some shaders take numbers apart by their fractions,
a texture's bits for one, and a last bit then decides a whole digit: where
the two sides differ in such a place, the Direct3D 9 program is run again
with its results a last bit off here and there, and what it does not agree
with itself on is counted apart ("hang on a last bit"). The 147 shaders of the
Direct3D 9 renderers of prboom, tyrquake and Supermodel have no other
difference.
