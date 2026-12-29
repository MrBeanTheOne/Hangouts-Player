// Copyright 2026 Hangouts
// SPDX-License-Identifier: GPL-2.0-or-later

// Lends the game's finished picture to Hangouts, on the graphics card (PLAYER.md, "Lending the picture"). For engines
// that draw with Direct3D 11.
#pragma once

#include <Windows.h>
#include <d3d11.h>

namespace Lend
{
// Makes the shared memory and says its name. Once, when the game runs.
void Open();
// The size to show the picture at, on the same thread. The stored one can be squeezed.
void Shape(int width, int height);
// This part of `texture` is the newest picture. On the thread that draws, with that device's own context. It waits 2 ms at
// most for the reader, then this one is left out.
void Picture(ID3D11Texture2D* texture, const RECT& part);
}  // namespace Lend
