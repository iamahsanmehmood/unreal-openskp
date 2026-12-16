# Contributing

How work moves from an issue to a merged PR, and how to disagree with a decision.

## Before you start

Read these once, in this order:

1. [docs/SPEC.md](docs/SPEC.md): what to build.
2. [docs/TESTING.md](docs/TESTING.md): how it is proven.
3. [docs/DECISIONS.md](docs/DECISIONS.md): what is decided and why.

## From issue to merged PR

1. **Pick an issue.** Every piece of work has an issue with a "Done when" list. If you want to do something that has no issue, open one first and wait for a yes. That saves you from building something that is then refused.
2. **Make a branch** from `main`. Nobody pushes to `main` directly, maintainers included.
3. **Build it, with its tests.** A feature comes with the tests that prove it, in the same PR.
4. **Run the tests on your PC**: level 1, level 2, and the pictures if anything visible changed.
5. **Open a PR** with the test report filled in. One issue per PR. Keep it small enough to review in one sitting.
6. **Review.** A maintainer reads the code and the report and answers with an approval or with specific changes. A maintainer's own PR is reviewed by the other one. The [maintainers](README.md#the-people-behind-it) are Noor Ali ([@nooraliqureshi](https://github.com/nooraliqureshi)) and Ahsan Mehmood ([@iamahsanmehmood](https://github.com/iamahsanmehmood)).
7. **Merge.** A maintainer merges, with a squash, after GitHub's checks are green.

## Done when

A PR is ready for review when all of this is true:

- [ ] Everything on the issue's "Done when" list is done, or the PR says what is left and why.
- [ ] New behaviour has tests at the lowest level that can catch it.
- [ ] Level 1 and level 2 tests were run on the commit in the PR, and the report says so.
- [ ] Pictures are attached if anything visible changed.
- [ ] The code does what [docs/SPEC.md](docs/SPEC.md) says. If it does not, the spec was changed first (see below).
- [ ] `CHANGELOG.md` has a line under "Unreleased" for anything a user would notice.
- [ ] No engine files, no build output, no secrets, no personal files.

## Changing a decision

The documents are our best plan, written before any code. Some of it will turn out wrong once it meets Unreal. When that happens, we change it. Nobody is asked to build something they can show is wrong.

How:

1. Open an issue with the **Proposal** template. Say which rule (section of the spec, or decision ID), what you want instead, and what you found: a test result, a picture, a link to Unreal's documentation, a measurement.
2. We discuss it in that issue. Findings count more than opinions, on both sides.
3. When we agree, the change goes into `docs/` in a PR, with a line in the "Changes" table of [docs/DECISIONS.md](docs/DECISIONS.md). Then the code follows.

Three things to know:

- **You do not need a proposal for how you write the code.** File layout inside a module, class and function names, helper code, which Unreal API to call: those are yours. A proposal is for what the plugin does, what it promises, and the rules in `docs/`.
- **The code never drifts from the documents silently.** If you build something different from the spec without changing the spec, the reviewer cannot tell a decision from a mistake.
- **Do not stay blocked.** If a decision is stopping your task, say so in the issue and carry on with the parts that do not depend on it.

Rules marked **Proposed** are waiting for exactly this. The spike ([report](docs/reports/spike.md)) settled most of them; the ones left are confirmed or replaced by the issue that builds them.

Only three decisions are not open: the license, no code from Epic or Trimble, and reading files only through OpenSKP. The reasons are in [docs/DECISIONS.md](docs/DECISIONS.md).

## Bugs in OpenSKP

If the library reads a file wrongly, do not work around it in the plugin and do not edit the copy in `ThirdParty/`. Open a bug here with the file. The maintainers fix it in OpenSKP.

## Code

- C++ in the engine modules follows Unreal's coding standard. `OpenSKPCore` is plain C++17 with no Unreal headers.
- Include what you use. No warnings in a normal build.
- Comments say why, not what.
- User-facing text is plain English and names things the way SketchUp users know them: component, group, tag, material, scene.

## Commits and PRs

- Titles like `feat: import textures`, `fix: mirrored instances`, `docs: ...`, `test: ...`.
- Commits and PRs are in the name of the person who sends them. No tool-generated footers or co-author lines.
- If you used an AI agent, you are still the author: you read it, you ran the tests, you answer the review.

## Test models

Do not commit a `.skp` file that you did not make yourself or that is not clearly free to share. Models from clients, from 3D Warehouse or from other projects stay out. If a private file shows a bug, describe it in the issue and the maintainers will build a small model that shows the same thing.
