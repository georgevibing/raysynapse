# Coding conventions

New C++ and Slang code follows this page and the [C++ Core Guidelines](https://isocpp.github.io/CppCoreGuidelines/CppCoreGuidelines). Where the two differ, this page decides. Where a rule makes code harder to read, choose the clearer form and say so in the review.

## Names

- **Use the term of the field.** Name things as the graphics APIs, the C++ standard or the textbook do. One word has one meaning. A noun is cheap to call, and work starts with a verb: `bounds()`, `computeBounds()`.
- **Case.** `PascalCase` types. `camelCase` functions, variables and enum values. `kPascalCase` constants. `UPPER_CASE` for macros only. Private members end in `_`. Files are `kebab-case`. An enum value that would be a keyword takes another word, such as `automatic`. Names use American spelling, as the APIs do: `color`, `center`.
- **Units and spaces.** SI units, radians, world space and linear colour need no mark. Anything else is the last word of the name, unless the type says it: `angleDegrees`, `sizeBytes`, `normalView`, `colorSrgb`. A matrix names both spaces, so that neighbours match: `clipFromView * viewFromWorld`.
- **Coordinates.** Right-handed with Y up, and a camera looks along −Z of its view space. Depth is 0 at the near plane and 1 at the far plane, and `Quality::reversedDepth` swaps them in the camera's depth image only. Front faces wind counterclockwise. Texture and screen coordinates start at the top left. Vectors are columns, so the matrix on the right acts first.

## Interfaces

- **Show who owns what.** `std::unique_ptr` owns. References, raw pointers and `std::span` borrow, and the header says for how long. A GPU object is released after the GPU has finished with it.
- **Make wrong use hard.** Options go in a struct with defaults. Prefer an enum to a `bool` argument. Each kind of handle has its own type, and a stale one is refused.
- **Separate bugs, failures and ordinary outcomes.** `assert` what only a bug of ours can break. It is active in [Debug builds](../../ARCHITECTURE.md#a-test) only, so it never replaces a check. Check a caller's input before any work starts. Throw for wrong input, a failed setup and a lost device, and keep the last good state. Return what ordinary play can meet, such as the handle of a removed object or a file that is not ready.
- **Write an error for the person who reads it.** Name the call, setting or file, the value it got, the allowed range and what to do. When the system refused something, add its reason.
- **Keep headers small and self-contained.** A header compiles on its own and starts with `#pragma once`. A source file includes its own header first. Longer function bodies go in the source file, except in templates and in `RaySynapse::render`, which is header-only. No `using namespace` in a header.
- **Keep the steady frame free of hitches.** It creates no pipeline and reuses its buffers. It waits for the GPU only when all frames in flight are in use. What a first use costs is documented. A public class says which thread may call it.

## Functions

- **One job for each function, one statement on each line.** Past about 60 lines, look for a part that deserves its own name. Do not chain expressions with the comma operator or nest `?:`.
- **Let the compiler check it.** Use `const`, `constexpr`, `enum class` and `static_assert`, and initialize every variable. Use `auto` where the line shows the type or where the type cannot be written.
- **Use a macro only when the language has no other way.** In C++ it starts with `RAYSYNAPSE_`. An `#ifdef` changes a public type only for native handles.

## Comments and numbers

- **Comment the reason.** Good names and small functions come first. A comment says what the code cannot: why this way, an invariant, a memory layout, numerical stability, a driver bug. It is short and neutral and changes with the code. It does not repeat the code, tell its history or refer to a task.
- **Document the contract in the header.** For each public type, function and option: effect, unit, range, default, cost, failure and lifetime. Implementation reasons stay in the source file.
- **Give every number its origin.** That is a derivation, a source, or a choice with its useful range. Cite a paper by author, year, title and equation, and keep its symbols in that function.
- **Give every limit a cause.** It follows from an API, the hardware, a storage format or numerical stability. What depends on taste or content is a setting with a default. Refuse and report a value that does not fit. Never clamp it silently.

## Shaders

- **Match the layout of shared data.** A struct that a shader reads is written in C++ and in Slang. C++ asserts its size and offsets, and its padding is written out. Avoid three-component vectors, `bool` and arrays of small elements, because their layouts differ between the APIs.
- **Run with validation.** A change to a pass or a shader is clean under the Direct3D 12 debug layer and the Vulkan validation layers.

## Old and new code

Older code differs in case, spelling and layout. Until a file is converted, in a change of its own, new lines follow the file in these three. Everything else here applies to new code at once. Leave unrelated lines alone.
