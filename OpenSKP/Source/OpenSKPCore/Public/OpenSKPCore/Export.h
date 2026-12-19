// Copyright (c) 2026 Noor Ali and Ahsan Mehmood (OpenSKP). MIT License.

#pragma once

// UnrealBuildTool passes -DOPENSKPCORE_API=DLLEXPORT (or DLLIMPORT) on the command line,
// expecting Unreal's HAL/Platform.h to define DLLEXPORT/DLLIMPORT. OpenSKPCore includes
// no Unreal headers, so define them here when absent (SPEC section 3, rule 1).
#ifndef DLLEXPORT
#if defined(_MSC_VER)
#define DLLEXPORT __declspec(dllexport)
#elif defined(__GNUC__) || defined(__clang__)
#define DLLEXPORT __attribute__((visibility("default")))
#else
#define DLLEXPORT
#endif
#endif

#ifndef DLLIMPORT
#if defined(_MSC_VER)
#define DLLIMPORT __declspec(dllimport)
#elif defined(__GNUC__) || defined(__clang__)
#define DLLIMPORT __attribute__((visibility("default")))
#else
#define DLLIMPORT
#endif
#endif

#ifndef OPENSKPCORE_API
#define OPENSKPCORE_API
#endif
