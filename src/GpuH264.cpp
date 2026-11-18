#include <xtl.h>
#include <xav.h>
#include <xgraphics.h>
#include <stdio.h>
#include <string.h>
#include "GpuH264.h"
#include "Log.h"

// Not in xav.h; xav.lib has them (YouTube uses the same call).
struct XAVInitEx;
XBOXAPI HRESULT WINAPI XAVInitialize( const XAVInitEx* pInit, DWORD ThreadAffinities[XAVMaxThreadTypes] );

// xav.lib's thin wrappers over the decoder's interface table.
extern "C"
{
    int   H264InitParamStructureEx( void* params, DWORD version, DWORD size );
    void* H264DecodeCreateEx( void* params, void* lowPri );
    int   H264DecodeStart( void* decoder, int flags );
    int   H264DecodeClose( void* decoder );
    int   H264DecodeGetOutputInfo( void* decoder, void* info, DWORD size );
    int   H264DecodeGetOutputGPU( void* decoder, DWORD* frame );
    int   H264DecodeReturnOutputGPU( void* decoder, DWORD handle, DWORD fence );
    int   H264PumpDecoder( void* decoder, int flags );
    // d3d9.lib, not in d3d9.h: the decoder submits its GPU work as low-priority command buffers,
    // and a device has no low-priority queue until this is called (XAV's compositor does the same).
    HRESULT D3DDevice_ResetLowPriorityQueues( D3DDevice* device, DWORD queues, DWORD entries, DWORD flags );
    // Kernel: routines called when the title is being shut down (D3D uses it the same way).
    VOID NTAPI ExRegisterTitleTerminateNotification( void* registration, BOOLEAN create );
}
// d3d9.lib (C++ name): lets the GPU run queued low-priority work at this point.
long D3DDevice_InsertYieldPoint( D3DDevice* device, unsigned long a, unsigned long b );

namespace
{
    IDirect3DDevice9* g_device;
    bool              g_ok;
    void*             g_decoder;
    HANDLE            g_event;
    GpuH264::ReadFn   g_read;
    void*             g_readCtx;
    BYTE              g_params[0x10C];
    DWORD             g_savedQueues;
    long              g_drawn;
    volatile bool     g_closing;        // the read callback returns at once (no data) while we close
    int               g_xav = 1;        // gpu.ini xav=0: WMV through our own path too (CPU), not XAV
    // Decoder settings: 6 threads (the dashboard's player uses 3), pictures up to 1920x1080, an output
    // queue of 8: we hold up to 4 queued + 1 shown + 1 not yet returned, so the decoder keeps 2 free.
    const int         THREADS = 6, MAX_W = 1920, MAX_H = 1080, OUT_QUEUE = 8;

    // The decoder module has its own "motor" thread that pumps every registered decoder now and then,
    // inside the motor's critical section. H264PumpDecoder (and the output calls) take no lock at all, so
    // our pumps ran at the same time as the motor's on the same decoder: random crashes in the decoder
    // (9F98E174, 9F970398, 9F98A114) and, when the motor thread died holding its lock, a console that
    // hung on shutdown. We take the motor's lock around our calls too. Its address is fixed in this
    // build of dash.ExtraAVCodecs.xex (motor object 0x9FB09160, lock at +0xC4); the code that loads the
    // motor object is checked first, so another build simply goes without the lock.
    CRITICAL_SECTION* g_motorLock;
    void FindMotorLock()
    {
        __try
        {
            const DWORD* code = (const DWORD*)0x9F89CAA0;   // lis r11,0x9FB1 / mr r4,r3 / addi r3,r11,-0x6EA0
            if( code[0] == 0x3D609FB1 && code[1] == 0x7C641B78 && code[2] == 0x386B9160 )
                g_motorLock = (CRITICAL_SECTION*)( 0x9FB09160 + 0xC4 );
        }
        __except( EXCEPTION_EXECUTE_HANDLER )
        {
            g_motorLock = NULL;
        }
        Log::Write( "GPU decoder: motor lock %s", g_motorLock ? "found" : "NOT found (other decoder build)" );
    }
    // Frames given back while drawing (the device lock is held then, and the motor may be waiting for
    // it inside a pump) wait here and go back at the next pump, outside the drawing.
    DWORD g_returns[16];
    int   g_returnCount;
    void ReturnPending()
    {
        for( int i = 0; i < g_returnCount; ++i )
            H264DecodeReturnOutputGPU( g_decoder, g_returns[i], 0 );
        g_returnCount = 0;
    }
    struct MotorGuard
    {
        MotorGuard()  { if( g_motorLock ) EnterCriticalSection( g_motorLock ); }
        ~MotorGuard() { if( g_motorLock ) LeaveCriticalSection( g_motorLock ); }
    };
    // The render thread's pump and frame takes: never wait for the motor. At 26 Mbps the motor held its
    // lock 34-43 ms at times and the render thread, waiting there, missed refreshes (a picture a
    // refresh late about every 5 s, 2026-11-11). Busy: skip this refresh, decoded pictures are queued.
    struct MotorTry
    {
        bool ok;
        MotorTry() : ok( !g_motorLock || TryEnterCriticalSection( g_motorLock ) != FALSE ) {}
        ~MotorTry() { if( ok && g_motorLock ) LeaveCriticalSection( g_motorLock ); }
    };

    // Title shutdown (Guide > Xbox Home, a new title launched) while a file plays: the decoder's threads
    // would keep using our freed memory and device and crash the console, so close it.
    struct TerminateRegistration { void* routine; DWORD priority; LIST_ENTRY list; } g_terminate;
    void TerminateRoutine( TerminateRegistration* reg )
    {
        ExRegisterTitleTerminateNotification( reg, FALSE );    // as D3D does: out of the kernel's list first
        if( g_decoder && g_motorLock )
        {
            // A motor thread that crashed keeps its lock forever, and the decoder's close would wait for
            // it: then leave the decoder open rather than hang the console.
            bool free = false;
            for( int i = 0; i < 500 && !free; ++i )
            {
                free = TryEnterCriticalSection( g_motorLock ) != FALSE;
                if( !free )
                    Sleep( 2 );
            }
            if( !free )
                g_decoder = NULL;
            else
                LeaveCriticalSection( g_motorLock );
        }
        if( g_decoder )
        {
            g_closing = true;
            H264DecodeClose( g_decoder );
            g_decoder = NULL;
        }
    }


    // The decoder's read callback: Annex B bytes from whoever is attached, else wait.
    int __cdecl ReadThunk( void*, BYTE** data, DWORD* length, DWORD, BYTE* info )
    {
        for( ;; )
        {
            if( g_closing )
            {
                *data = NULL;
                *length = 0;
                return 0;
            }
            GpuH264::ReadFn fn = g_read;
            if( fn )
            {
                *data = NULL;
                *length = 0;
                fn( g_readCtx, data, length, info );
                if( *length )
                    return 0;
            }
            Sleep( 2 );
        }
    }
    void __cdecl NotifyThunk( void* ev ) { SetEvent( (HANDLE)ev ); }
}

bool GpuH264::Init( IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* pp )
{
    FILE* ini = fopen( "game:\\gpu.ini", "r" );
    if( ini )
    {
        char line[64];
        while( fgets( line, sizeof( line ), ini ) )
            sscanf_s( line, "xav=%d", &g_xav );
        fclose( ini );
    }
    g_device = device;
    // As YouTube: XAVInitialize with the decoder threads on hardware threads 4, 1, 1.
    DWORD initEx[8] = { (DWORD)device, (DWORD)pp, FALSE, 1, 0, 0, 0, 0 };
    static BYTE initOut[0x80];
    initEx[7] = (DWORD)initOut;
    DWORD affinity[XAVMaxThreadTypes] = { 4, 1, 1 };
    HRESULT hr = XAVInitialize( (const XAVInitEx*)initEx, affinity );
    Log::Write( "GPU decoder: XAVInitialize %08lX", hr );
    if( FAILED( hr ) )
        return false;
    FindMotorLock();
    g_terminate.routine = (void*)TerminateRoutine;
    g_terminate.priority = 100;
    ExRegisterTitleTerminateNotification( &g_terminate, TRUE );
    hr = D3DDevice_ResetLowPriorityQueues( device, 1, 1024, 0 );
    Log::Write( "GPU decoder: low-priority queues %08lX", hr );
    g_ok = SUCCEEDED( hr );
    return g_ok;
}

bool GpuH264::Available() { return g_ok; }
bool GpuH264::XavWanted() { return g_xav != 0; }

// As the YouTube app: the D3D worker thread on hardware thread 1; 2-frame buffering, as the dashboard's
// video compositor creates its device.
DWORD GpuH264::DeviceThreadFlag() { return D3DCREATE_CREATE_THREAD_ON_1 | D3DCREATE_BUFFER_2_FRAMES; }

bool GpuH264::Open( ReadFn read, void* ctx, int level )
{
    if( !g_ok )
        return false;
    g_readCtx = ctx;
    g_read = read;
    if( g_decoder )
        return true;
    g_returnCount = 0;              // handles of a decoder closed at title shutdown are not this one's
    g_event = CreateEvent( NULL, TRUE, FALSE, NULL );
    H264InitParamStructureEx( g_params, 0x47, sizeof( g_params ) );
#define FIELD( off ) ( *(DWORD*)( g_params + ( off ) ) )
    g_params[0xE] = 1;
    FIELD( 0x10 ) = 1;
    FIELD( 0x14 ) = (DWORD)ReadThunk;
    FIELD( 0x18 ) = 0;
    FIELD( 0x1C ) = (DWORD)NotifyThunk;
    FIELD( 0x20 ) = (DWORD)g_event;
    FIELD( 0x24 ) = THREADS;            // decoder threads
    FIELD( 0x48 ) = 1;
    FIELD( 0x58 ) = MAX_W;              // largest picture
    FIELD( 0x5C ) = MAX_H;
    FIELD( 0x68 ) = 0;
    FIELD( 0x70 ) = level < 41 ? 41 : level > 51 ? 51 : level;
    FIELD( 0x80 ) = (DWORD)g_device;    // output stays on the GPU
    FIELD( 0x94 ) = OUT_QUEUE;          // decoder output queue
    FIELD( 0x9C ) = 1;
    FIELD( 0x100 ) = 1;
    FIELD( 0x104 ) = 1;
#undef FIELD
    g_decoder = H264DecodeCreateEx( g_params, NULL );
    Log::Write( "GPU decoder: created %p", g_decoder );
    if( !g_decoder )
        return false;
    H264DecodeStart( g_decoder, 0 );
    return true;
}

void GpuH264::Detach() { g_read = NULL; }

// We never pump the decoder ourselves: its motor thread does, as for Microsoft's player (XAV), whose
// pump after each Present does nothing in low-priority mode.
void GpuH264::Pump()
{
    if( !g_decoder )
        return;
    MotorTry lock;
    if( lock.ok )
        ReturnPending();
}

bool GpuH264::Take( Frame& f )
{
    if( !g_decoder )
        return false;
    __declspec( align( 8 ) ) BYTE info[0xA0] = { 0 };     // +0x60: the frame's 64-bit time stamp
    MotorTry lock;
    if( !lock.ok )
        return false;
    ReturnPending();
    ResetEvent( g_event );
    if( H264DecodeGetOutputInfo( g_decoder, info, sizeof( info ) ) != 0 )
        return false;
    DWORD fr[15] = { 0 };
    if( H264DecodeGetOutputGPU( g_decoder, fr ) != 0 )
        return false;
    f.pitchY = fr[4];  f.heightY = fr[1];
    f.pitchC = fr[5];  f.heightC = fr[3];
    f.y = fr[6];  f.u = fr[7];  f.v = fr[8];
    f.cropX = fr[9];  f.cropY = fr[10];
    f.showW = fr[11]; f.showH = fr[12];
    f.handle = fr[14];
    // The time stamp given with this frame's access unit (sample info +0x08) comes back at +0x60
    // (found 2026-11-12: the decoder output info, in display order).
    f.stamp = *(const __int64*)( info + 0x60 );
    static bool logged = false;
    if( !logged )
    {
        logged = true;
        Log::Write( "GPU decoder: frame %lux%lu (pitch %lu, chroma %lux%lu pitch %lu), shown %lux%lu", fr[0], fr[1], fr[4], fr[2], fr[3], fr[5], fr[11], fr[12] );
    }
    return true;
}

void GpuH264::Release( const Frame& f )
{
    if( !g_decoder )
        return;
    if( g_returnCount < 16 )
        g_returns[g_returnCount++] = f.handle;
    else
    {
        MotorGuard lock;            // never happens in practice (a pump comes between frames)
        ReturnPending();
        H264DecodeReturnOutputGPU( g_decoder, f.handle, 0 );
    }
}

// The XAV way (found in xav.lib, measured on the HDMI capture 2026-11-11): no waiting for the GPU and
// no yield points of our own; the swap's own yield point runs the decoder. Our earlier way (Present,
// waiting for the last frame's fence, 64 yield points per frame) drew only ~40 of 60 refreshes and
// held 24p pictures 1-4 refreshes instead of 3,2,3,2. The decoder records its GPU work from its own
// threads at the same time as we draw, as with XAV (a lock around that made the swap miss refreshes).
bool GpuH264::BeginFrame() { return g_ok; }

void GpuH264::EndFrame()
{
    ++g_drawn;
    g_device->InsertFence();
}

// D3DDevice_Swap queues a yield point itself when the device has low-priority queues (count at +0x6008).
// Outside playback those piled up until the browser froze (~100 s after start): hide the queues for the
// duration of the Present.
void GpuH264::PresentBegin()
{
    DWORD* q = (DWORD*)( (BYTE*)g_device + 0x6008 );
    g_savedQueues = *q;
    *q = 0;
}

void GpuH264::PresentEnd()
{
    *(DWORD*)( (BYTE*)g_device + 0x6008 ) = g_savedQueues;
}

long GpuH264::TakeDrawn()
{
    long n = g_drawn;
    g_drawn = 0;
    return n;
}

void GpuH264::Close()
{
    if( !g_decoder )
        return;
    g_read = NULL;
    {
        MotorGuard lock;
        ReturnPending();
    }
    g_closing = true;
    DWORD start = GetTickCount();
    // The system close (9F89CCB0) waits for every job in the decoder's GPU queue (+0x63E4 waiting),
    // sleeping 20 ms at a time for at most 5 s, then frees them even if the GPU still has them. Those
    // jobs only run at yield points, and once the player stops nothing adds any (the browser hides the
    // swap's own): so the close always timed out and left dead jobs in the low-priority queue, after
    // which XAV never started and our next decoder wedged (2026-11-11). Feed yield points until the
    // queue is empty (at most 3 s), then close.
    long waiting = 0, most = 0, before = 0;
    Backlog( before, most );
    for( ;; )
    {
        Backlog( waiting, most );
        if( waiting <= 0 || GetTickCount() - start > 3000 )
            break;
        for( int i = 0; i < 16; ++i )
            D3DDevice_InsertYieldPoint( g_device, 64, 0 );
        DWORD fence = g_device->InsertFence();
        DWORD wait = GetTickCount();
        while( g_device->IsFencePending( fence ) && GetTickCount() - wait < 50 )
            Sleep( 1 );
    }
    // "Waiting" jobs are the ones the decoder has not handed to the GPU yet. One it already kicked is still on the
    // GPU (JobOnGpu); closing under it left the GPU stuck: the next Present spun in D3D's KickOff and the
    // watchdog left to the dashboard after 30 s (2026-11-15: B right after a long seek, 4 of 9 runs, backlog
    // 24-47 jobs at the close; with 0 jobs it never happened).
    DWORD gpuStart = GetTickCount();
    while( JobOnGpu() == 1 && GetTickCount() - gpuStart < 2000 )
    {
        for( int i = 0; i < 16; ++i )
            D3DDevice_InsertYieldPoint( g_device, 64, 0 );
        DWORD fence = g_device->InsertFence();
        DWORD wait = GetTickCount();
        while( g_device->IsFencePending( fence ) && GetTickCount() - wait < 50 )
            Sleep( 1 );
    }
    Log::Write( "GPU decoder: job on GPU %d after %lu ms", JobOnGpu(), GetTickCount() - gpuStart );
    Log::Write( "GPU decoder: queue %ld -> %ld jobs in %lu ms", before, waiting, GetTickCount() - start );
    int r = H264DecodeClose( g_decoder );
    Log::Write( "GPU decoder: closed (%d) in %lu ms", r, GetTickCount() - start );
    g_decoder = NULL;
    g_closing = false;
    if( g_event )
    {
        CloseHandle( g_event );
        g_event = NULL;
    }
}

bool GpuH264::Closing() { return g_closing; }

int GpuH264::JobOnGpu()
{
    // Read only, the same fences as the GPU job timeline of 2026-11-12 (docs/gpu-decoder.md section 7):
    // low-priority queue 0 (device +0x5F9C) kicked fence +0x18 against the GPU-written completed fence.
    if( !g_device || !g_decoder )
        return -1;
    BYTE* dev = (BYTE*)g_device;
    BYTE* shared = *(BYTE* volatile*)( dev + 0x2B10 );
    if( !shared )
        return -1;
    return *(volatile DWORD*)( dev + 0x5F9C + 0x18 ) != *(volatile DWORD*)( shared + 0x64 ) ? 1 : 0;
}

void GpuH264::Backlog( long& waiting, long& most )
{
    waiting = most = -1;
    if( g_decoder && *(DWORD*)g_decoder == 0x20000420 )
    {
        waiting = *(long*)( (BYTE*)g_decoder + 0x63E4 );
        most = *(long*)( (BYTE*)g_decoder + 0x63E8 );
    }
}
