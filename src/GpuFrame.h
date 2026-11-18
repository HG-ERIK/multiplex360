#pragma once
// Frame pacing and presenting while the GPU decodes (GpuH264 / XAV). Shared by the Simple 360 GPU player
// (player/PlayerApp.cpp) and the Multiplex GPU build (main.cpp). Only built with GPUPLAYER.
#include <xtl.h>

namespace GpuFrame
{
    // Before drawing a frame. gpu = our own GPU decoder is playing. False: skip this frame (the GPU is
    // still busy with the last one or a decoder thread is recording); the caller returns at once.
    bool Begin( bool gpu );
    // Instead of Present. xav = XAV is playing (it needs its own render contract around the swap).
    void Present( IDirect3DDevice9* device, const D3DPRESENT_PARAMETERS& pp, bool gpu, bool xav );
    // After Present, when Begin( true ) was used for this frame.
    void After( bool gpu );
}
