// Copyright 2026 Hangouts
// SPDX-License-Identifier: GPL-2.0-or-later

// A game with one picture for all (PLAYER.md, under that heading): Dolphin's NetPlay without its windows. The host's program
// has the server in it, and every program a client, the host's too. Hangouts carries the packets between them.
#pragma once

#include <memory>
#include <string>

#include "engine.h"

struct BootParameters;

namespace Together
{
using Start = bool (*)(std::unique_ptr<BootParameters>);

// Waits until everybody is there and the game has begun. False: it has said why it can't. True also when it was asked to end
// meanwhile.
bool Begin(const std::string& game, const Engine::Others& others, Start start);
// On the main thread, now and then.
void Poll();
// Somebody has left, can't be reached any more, or it ran apart.
bool Over();
// This one goes, in order. Before anything else is done to the game: it may be waiting for the others' buttons, and what
// happens to this console from here on isn't the others' any more. Whether it's a guest's: that one has nothing to save.
bool Leave();
void Close();
}  // namespace Together
