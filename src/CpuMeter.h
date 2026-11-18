#pragma once
#include <xtl.h>

// Per-hardware-thread load for the stats overlay: an idle-priority thread on each one
// timestamps itself; gaps are time other threads used. With a GPU probe set, one of them also
// samples how much of the time the GPU is busy with decoder work.
class CpuMeter
{
public:
    enum { THREADS = 6, GPU_SLOT = 3 };
    typedef int ( *GpuProbe )();     // 1 busy, 0 idle, -1 nothing to measure

    CpuMeter();
    ~CpuMeter();

    void  Start();
    void  Stop();
    bool  Running() const { return m_running != 0; }
    void  SetGpuProbe( GpuProbe probe ) { m_probe = probe; }

    // Busy fraction 0..1 of hardware thread i over the last half second.
    float Busy( int i ) const { return m_busy[i]; }
    // Busy fraction 0..1 of the GPU with decoder work, or -1 when there is no GPU decoding.
    float GpuBusy() const { return m_gpu; }

private:
    static DWORD WINAPI Spin( LPVOID p );

    struct Slot
    {
        CpuMeter* owner;
        int       index;
    };

    Slot          m_slots[THREADS];
    HANDLE        m_threads[THREADS];
    volatile LONG m_running;
    volatile float m_busy[THREADS];
    volatile float m_gpu;
    GpuProbe      m_probe;
};
