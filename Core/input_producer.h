#pragma once
// Per-frame gameplay input sampler. PlayerFps latches the sample into its
// net::CommandBuilder, which builds one command per 64 Hz predicted tick; the
// sample itself is never sent.

#include "command_builder.h"

class InputProducer
{
public:
    // Neutral (no movement, no buttons, angles kept) while the player is not
    // in live gameplay: paused or in a menu, behind the scene-transition
    // curtain, or during the respawn fade. A frozen match phase is NOT neutral:
    // the server ignores movement then, but the commands still carry the aim.
    net::FrameInput Sample() const;
};

// Set in main.cpp.
extern InputProducer* g_pInputProducer;
