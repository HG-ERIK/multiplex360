// Frame pacing and presenting while the GPU decodes. Moved from player/PlayerApp.cpp (2026-11-11) so the
// Simple 360 GPU player and the Multiplex GPU build share one copy. See docs/gpu-decoder.md.
#include "GpuFrame.h"
#include <xav.h>
#include "GpuH264.h"
#include "Log.h"

DWORD g_lastPresent = 0;
HANDLE g_vblankEvent = NULL;     // set at every vertical blank while XAV plays (Present waits on it)
volatile LONG g_vblanks = 0;     // counts vertical blanks (judder measurement in FFPlayer::XavRender)
DWORD g_waitMs = 0;              // time Present waited for blanks (judder log)
volatile LONG g_swapBlank = 0;   // vertical blank right before the last Swap (FFPlayer::GpuSelect's clock)
volatile LONG g_missedBlanks = 0; // refreshes without a swap (the loop was late), for the stats line

namespace
{
    bool  s_locked;                     // Begin started a GPU frame (EndFrame still owed)
    bool  s_endedEarly;                 // Present already ended the frame (self swap): After does nothing
    void WINAPI OnVerticalBlank( D3DVBLANKDATA* ) { InterlockedIncrement( &g_vblanks ); if( g_vblankEvent ) SetEvent( g_vblankEvent ); }
}

bool GpuFrame::Begin( bool gpu )
{
    if( !gpu )
        return true;
    // GPU decoding: draw at once, the pace comes from the blank wait in Present. A 13 ms pause here
    // left ~3 ms to the next blank, and a late wake-up missed the refresh (pictures a refresh late,
    // 2026-11-11).
    if( !GpuH264::BeginFrame() )
    {
        Sleep( 1 );
        return false;
    }
    s_locked = true;
    static bool s_first = true;
    if( s_first )
    {
        s_first = false;
        Log::Write( "GPU: first frame rendered" );
    }
    return true;
}

void GpuFrame::After( bool gpu )
{
    if( s_locked && !s_endedEarly )     // what Begin did, not the caller's flag
        GpuH264::EndFrame();
    s_locked = s_endedEarly = false;
}

void GpuFrame::Present( IDirect3DDevice9* device, const D3DPRESENT_PARAMETERS& pp, bool gpu, bool xav )
{
    DWORD elapsed = GetTickCount() - g_lastPresent;
    if( xav )
        elapsed = 13;       // XAV: paced by the vertical blank wait below, not by sleeping
    if( elapsed < 13 && !gpu )
        Sleep( 13 - elapsed );
    // Every Present, not only while playing: with the decoder's low-priority queue in place, the swap
    // adds a yield point of its own, and in the browser those piled up until the screen froze
    // (about 100 s after start, even without playing anything).
    // Hidden from the very first Present: each Present with the queue visible counts two swap callbacks
    // and leaves the flip count ahead for good (+30 after the old "first 30 visible" rule). XAV's swap
    // yield then thinks every frame is already shown and decodes 3-9 fps instead of 30 (measured after
    // an MKV, 2026-11-11; an MP4 started from the browser got the same lead, so likely the same).
    // A Swap with the queue hidden counts no swap callback at all (-527 after a selfswap MKV): so XAV
    // (Swap) always sees the queue, Present never does.
    // While XAV plays it needs the swap's yield point (that is where the GPU decodes) and its render
    // contract: XAVPostRender right before the swap, XAVPreRender right after.
    // Our GPU path leaves it visible too: that yield point is where the GPU decodes (as for XAV).
    bool hide = !xav && !gpu && GpuH264::Available();
    if( hide )
        GpuH264::PresentBegin();
    // Our GPU path swaps as XAV does: with Present (and our own yield points) the HDMI capture of a 24p
    // MKV held pictures 1-4 refreshes; this way a clean 3:2 (2026-11-11).
    if( xav || gpu )
    {
        // Not Present: it synchronizes to the presentation interval as well, which doubles D3D's swap
        // callbacks, so the swap's yield point thinks its frame is already on screen and the decoder
        // gets one job per frame instead of the whole frame (3-9 fps). The dashboard resolves and
        // swaps itself; the pace comes from waiting for the vertical blank.
        static HANDLE s_vblank = NULL;
        if( !s_vblank )
        {
            s_vblank = CreateEvent( NULL, FALSE, FALSE, NULL );
            device->SetVerticalBlankCallback( OnVerticalBlank );
            g_vblankEvent = s_vblank;
        }
        // Three front buffers of our own, as the dashboard's video device has (923708C8), so resolving
        // never waits for the one being shown. If they can't be made, the device's single one.
        static IDirect3DTexture9* s_fronts[3];
        static int s_frontNext = 0, s_frontCount = -1;
        if( s_frontCount < 0 )
        {
            s_frontCount = 3;
            for( int i = 0; i < s_frontCount; ++i )
                if( FAILED( device->CreateTexture( pp.BackBufferWidth, pp.BackBufferHeight, 1, 0,
                                                   D3DFMT_LE_X8R8G8B8, 0, &s_fronts[i], NULL ) ) )
                    s_frontCount = 0;
            Log::Write( "Own front buffers: %d", s_frontCount );
        }
        IDirect3DTexture9* front = NULL;
        if( s_frontCount > 0 )
        {
            front = s_fronts[s_frontNext];
            front->AddRef();
            s_frontNext = ( s_frontNext + 1 ) % s_frontCount;
        }
        else
            device->GetFrontBuffer( &front );
        // The dashboard's frame end (92181D50): resolve, XAVPostRender, InsertFence, wait for its
        // event, Swap, XAVPreRender. The wait sits between PostRender and Swap, so XAV always gets
        // the same window to pick the next picture; waiting after the swap instead held a quarter of
        // the pictures for 1 or 3 refreshes instead of 2 (visible judder at 30 fps).
        device->Resolve( D3DRESOLVE_RENDERTARGET0, NULL, front, NULL, 0, 0, NULL, 1.0f, 0, NULL );
        if( s_locked && !s_endedEarly )
        {
            GpuH264::EndFrame();        // our fence: the frame goes to the GPU before the blank wait
            s_endedEarly = true;
        }
        if( xav )
        {
            XAVPostRender();
            device->InsertFence();
        }
        // The event is auto-reset and set at each blank: if this frame ran late and a blank already
        // passed, don't lose another whole refresh waiting.
        DWORD w0 = GetTickCount();
        WaitForSingleObject( s_vblank, 50 );
        g_waitMs += GetTickCount() - w0;
        LONG now = g_vblanks;
        if( g_swapBlank && now - g_swapBlank > 1 && now - g_swapBlank < 20 )   // not across files
            g_missedBlanks += now - g_swapBlank - 1;
        g_swapBlank = now;
        device->Swap( front, NULL );
        front->Release();
        if( xav )
            XAVPreRender();
        g_lastPresent = GetTickCount();
        return;
    }
    device->Present( NULL, NULL, NULL, NULL );
    if( hide )
        GpuH264::PresentEnd();
    g_lastPresent = GetTickCount();
}
