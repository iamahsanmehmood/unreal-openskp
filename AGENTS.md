# For AI coding agents

Short rules for any AI agent working in this repository. If your tool reads another file (`CLAUDE.md`, `.cursorrules`, ...), point it here.

The human you work for is the author of everything you write. Help them send a PR that a reviewer who cannot run Unreal is able to trust.

## What this is

An Unreal Engine editor plugin that imports SketchUp `.skp` files, built on the OpenSKP C++ library. Version 0.1 is a preview; check what exists before assuming anything.

## Read first

| File | Read it when |
| --- | --- |
| [docs/SPEC.md](docs/SPEC.md) | Always. It says what to build. |
| The issue you were given | Always. Its "Done when" list is the task. |
| [docs/TESTING.md](docs/TESTING.md) | Before writing or running a test, and before writing a test report. |
| [docs/DECISIONS.md](docs/DECISIONS.md) | When you are about to do something a different way than the spec. |
| [CONTRIBUTING.md](CONTRIBUTING.md) | Before opening a PR. |

## Stay on the task

- Do what the issue asks. No extra features, no refactoring of code the issue does not touch, no new dependencies.
- One issue, one PR.
- If the issue is unclear or seems wrong, stop and tell the human. Do not guess and build.

## Never

- **Never write a test result you did not see.** If you could not run a test (for example, there is no Unreal Editor where you run), write "not run" and why. An invented or assumed "passed" is the worst thing you can do here.
- **Never make a failing test pass by weakening it**: no deleting, skipping, or widening tolerances.
- **Never edit `tests/expected/*.json` by hand**, and never edit `OpenSKP/Source/ThirdParty/`.
- **Never copy Unreal Engine source code into this repository**, including parts of the engine's own importers or the Datasmith SketchUp exporter. Calling the engine's API is fine; pasting its source is not. Do not use the SketchUp SDK.
- **Never read `.skp` bytes yourself.** All reading goes through `openskp::build_instanced_scene`.
- **Never let a C++ exception from the library reach Unreal code.**
- **Never commit** build output (`Binaries/`, `Intermediate/`, `Saved/`, `DerivedDataCache/`), engine content, secrets, or `.skp` files from other people.
- **Never add yourself to a commit or PR**: no generated footers, no co-author lines.

## When the spec looks wrong

It may be. It was written before any code. Do not quietly build something else, and do not build something you can show is wrong. Tell the human what you found; they open a proposal ([how](CONTRIBUTING.md#changing-a-decision)). Rules marked **Proposed** in the spec are the ones most likely to change.

## Where code goes

| Code that | Goes in | Tested at |
| --- | --- | --- |
| Converts units, axes, triangle order, names; builds the import plan | `OpenSKPCore` (no Unreal headers) | Level 1, runs in seconds |
| Creates Unreal assets and actors from the import plan | `OpenSKPImporter` | Level 2, needs the editor |

If logic can live in `OpenSKPCore`, put it there. It is the only part that the reviewers and GitHub can run.

## Facts that are easy to get wrong

- The library's scene is in **metres, Y up**. Unreal is **centimetres, Z up, left-handed**. Unreal (X, Y, Z) cm = scene (x, z, y) × 100. Keep each triangle's corner order as the library gives it: the axis swap and Unreal's left-handed front-face rule cancel (measured on all 616 triangles of the garden model). See SPEC section 4.
- The library's colours are **sRGB** (SketchUp value / 255). Convert them to linear for Unreal; compare the sRGB value in tests. See SPEC section 6.
- A node's `matrix` is relative to its parent, column-major, in the library's frame.
- Mesh data is stored once per component. 99 placed parts in the garden model use 13 meshes. Do not create a mesh per placement.
- Back sides of faces arrive as real triangles (`back_triangles`) or as a `double_sided` material. Do not flip faces or recompute normals. See SPEC section 7.
- Texture coordinates already include the texture's size. Do not scale them.
- The order of the library's material and primitive lists is not a contract. Match by name. Material slots on a mesh are ordered by material name, A to Z.

## Before you say you are done

1. Every item on the issue's "Done when" list is done, or listed as not done.
2. Tests exist for the new behaviour.
3. You ran what you can run, and wrote down exactly what you ran and what you could not.
4. The test report in the PR description is filled in from real output.
