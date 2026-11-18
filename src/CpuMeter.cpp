#include "CpuMeter.h"
#include "Guard.h"

CpuMeter::CpuMeter() : m_running( 0 ), m_gpu( -1 ), m_probe( NULL )
{
    for( int i = 0; i < THREADS; ++i )
    {
        m_threads[i] = NULL;
        m_busy[i] = 0;
    }
}

CpuMeter::~CpuMeter()
{
    Stop();
}

void CpuMeter::Start()
{
    if( m_running )
        return;
    InterlockedExchange( &m_running, 1 );
    for( int i = 0; i < THREADS; ++i )
    {
        m_slots[i].owner = this;
        m_slots[i].index = i;
        m_threads[i] = Guard_CreateThread( 16 * 1024, Spin, &m_slots[i], CREATE_SUSPENDED );
        XSetThreadProcessor( m_threads[i], i );
        SetThreadPriority( m_threads[i], THREAD_PRIORITY_IDLE );
        ResumeThread( m_threads[i] );
    }
}

void CpuMeter::Stop()
{
    if( !m_running )
        return;
    InterlockedExchange( &m_running, 0 );
    for( int i = 0; i < THREADS; ++i )
    {
        if( m_threads[i] )
        {
            WaitForSingleObject( m_threads[i], 2000 );
            CloseHandle( m_threads[i] );
            m_threads[i] = NULL;
        }
        m_busy[i] = 0;
    }
    m_gpu = -1;
}

DWORD WINAPI CpuMeter::Spin( LPVOID p )
{
    Slot* slot = (Slot*)p;
    CpuMeter* self = slot->owner;
    GpuProbe probe = slot->index == GPU_SLOT ? self->m_probe : NULL;
    LARGE_INTEGER freq, start, last, now;
    QueryPerformanceFrequency( &freq );
    // A gap longer than this between our own timestamps means someone else ran.
    const LONGLONG gap = freq.QuadPart / 20000;           // 50 us
    const LONGLONG window = freq.QuadPart / 2;            // report every 0.5 s

    QueryPerformanceCounter( &start );
    last = start;
    LONGLONG idle = 0, gpuBusy = 0;
    int gpuState = -1;
    bool gpuSeen = false;
    while( self->m_running )
    {
        QueryPerformanceCounter( &now );
        LONGLONG d = now.QuadPart - last.QuadPart;
        if( d < gap )
            idle += d;
        // The GPU state since the last sample counts as unchanged (also across gaps where others ran).
        if( gpuState > 0 )
            gpuBusy += d;
        if( probe )
        {
            gpuState = probe();
            if( gpuState >= 0 )
                gpuSeen = true;
        }
        last = now;
        if( now.QuadPart - start.QuadPart >= window )
        {
            float span = (float)( now.QuadPart - start.QuadPart );
            float busy = 1.0f - (float)idle / span;
            self->m_busy[slot->index] = busy < 0 ? 0 : ( busy > 1 ? 1 : busy );
            if( probe )
                self->m_gpu = gpuSeen ? (float)gpuBusy / span : -1;
            start = now;
            idle = gpuBusy = 0;
            gpuSeen = false;
        }
    }
    return 0;
}
