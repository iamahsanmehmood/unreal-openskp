---
name: Linux test report
about: Results from running the core and Unreal 5.8 tests on Linux (D-11)
title: "Linux test report: "
---

## Where

- Unreal version (for example, 5.8.3 or 5.8.4, and whether downloaded from Epic or built from source):
- Linux distribution and kernel (`uname -a` / `/etc/os-release`):
- Hardware and compiler (`clang --version`, `g++ --version`):
- Plugin commit or release tag (`git rev-parse HEAD`):

## Command used

```bash
python3 tools/run_unreal_tests.py --ue-root "<UE_5.8>"
```

(If you used a different command or flags, write the exact command above.)

## Level 1: core tests

- Result: __ passed, __ failed, __ not run

## Level 2: Unreal tests

- Result: __ passed, __ failed, __ not run
- Import time, `garden_studio.skp`: __ s
- Report file (`build/unreal_report/index.json`): attach it, or paste it inside a `<details>` block below

## What failed

Paste any compiler errors, failing test lines, or the relevant part of `build/unreal_report/UnrealAutomation.log`. Write "nothing" if everything built and passed.
