#pragma once
#include <xtl.h>

// H.264 decoding on the console's GPU through the system's own decoder (dash.ExtraAVCodecs.xex).
// All calls except the read callback come from the render thread (the thread that owns the D3D
// device). How it works and why it is built like this: see docs/gpu-decoder.md.
namespace GpuH264
{
    // Called on the decoder's threads: give one access unit of Annex B bytes per call (data stays valid
    // until the next call), as Microsoft's player does. info: the decoder's sample info: +0x08 time
    // (100 ns units, 64 bit), +0x10 = 1 when the time is set.
    typedef void ( *ReadFn )( void* ctx, BYTE** data, DWORD* length, BYTE* info );

    // One decoded frame: three linear 8-bit planes in GPU-visible memory.
    struct Frame
    {
        DWORD handle;                       // for Release
        DWORD pitchY, heightY, pitchC, heightC;
        DWORD y, u, v;                      // plane addresses
        DWORD cropX, cropY, showW, showH;   // the visible part
        __int64 stamp;                      // the time given with its access unit (100 ns units)
    };

    // Feeding: how far ahead of the clock packets go to the decoder, and how many it may hold.
    // lead 1000 ms (was 350): 30 Mbps MKV dropped 2-7 of 892 instead of 25 (800: 5, 1500: 6, 2000: 13;
    // 2026-11-11).
    const int LEAD_MS = 1000, MAX_IN_FLIGHT = 14;
    // Decoded frames the player keeps waiting. 4 (was 2): with the render thread skipping its takes
    // while the motor is busy, 2 ran out at 26 Mbps (2 late pictures in 75 s); 4: none (2026-11-11).
    const int QUEUE_FRAMES = 4;
    // The render thread's hardware thread while a file plays, as the dashboard draws from thread 5: on
    // thread 0 the decoder's motor (priority 13) woke it late and pictures were held 4-then-1 refreshes.
    const int RENDER_CORE = 5;

    // Once at start, before anything else: XAVInitialize, low-priority GPU queues.
    bool Init( IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* pp );
    bool Available();
    bool XavWanted();                       // gpu.ini xav=0: WMV through our own path too (CPU), not XAV
    DWORD DeviceThreadFlag();               // D3D worker thread on hardware thread 1, 2-frame buffering

    // Creates the decoder on first use; later calls only switch the reader. level: H.264 level x 10.
    bool Open( ReadFn read, void* ctx, int level );
    void Detach();                          // no reader: the decoder's threads wait
    void Close();                           // closes the decoder (all frames given back first); Open makes a new one
    bool Closing();                         // true while closing: readers must return without data

    // Once per refresh: gives back the frames released since the last call (the decoder's own motor
    // thread does the pumping).
    void Pump();
    bool Take( Frame& f );                  // next decoded frame, in display order
    void Release( const Frame& f );

    // Around every rendered frame: EndFrame counts it and sends its commands to the GPU (a fence).
    bool BeginFrame();
    void EndFrame();
    // Around a Present outside playback: hides the swap's own yield point (they piled up in the browser).
    void PresentBegin();
    void PresentEnd();

    // Decoder work submitted to the GPU's low-priority queue and not finished yet (decoder object
    // +0x63E4), and the most seen (+0x63E8). The dashboard's player keeps this at 0.
    void Backlog( long& waiting, long& most );
    // For the stats overlay, any thread: 1 while a decoder job is on the GPU, 0 when not, -1 with no decoder.
    int JobOnGpu();
    // Rendered frames since the last call.
    long TakeDrawn();
}
