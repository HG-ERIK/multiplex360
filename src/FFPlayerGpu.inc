// GPU decoding part of FFPlayer (included at the end of FFPlayer.cpp when GPUPLAYER is defined).
// Video packets are converted to Annex B and handed to the system's GPU decoder (src/GpuH264) at the
// pace of the audio clock, like a network stream: the decoder must never run ahead, or its output
// waits on the GPU and stalls everything. Decoded frames come back in display order; their times are
// the packets' times in sorted order.

extern volatile LONG g_swapBlank;   // GpuFrame.cpp: vertical blank right before the last Swap

// Times go to the decoder as stamps (100 ns units) and come back with each frame. Shifted by 100 s so
// pre-roll frames (negative times) get positive stamps too, and each seek adds 100000 s, so a frame from
// before a seek back over the same times never matches a new one.
static const double STAMP_SHIFT = 100.0;
static const __int64 STAMP_GEN = 100000LL * 10000000LL;
static __int64 GpuStamp( double t, LONG gen ) { return (__int64)( ( t + STAMP_SHIFT ) * 10000000.0 + 0.5 ) + ( gen & 1023 ) * STAMP_GEN; }
static double GpuStampTime( __int64 s ) { return ( s % STAMP_GEN ) / 10000000.0 - STAMP_SHIFT; }

// An access unit no other picture refers to (its first slice has nal_ref_idc 0): a B-frame that can be
// left out entirely when it would not be shown anyway.
static bool GpuDisposable( const unsigned char* b, int size )
{
    for( int i = 0; i + 3 < size; ++i )
    {
        if( b[i] != 0 || b[i + 1] != 0 || b[i + 2] != 1 )
            continue;
        int type = b[i + 3] & 31;
        if( type == 1 || type == 5 )
            return type == 1 && ( b[i + 3] & 0x60 ) == 0;
        i += 2;
    }
    return false;
}

void FFPlayer::GpuMaybeStart( const FgInfo& info )
{
    if( !m_gpuWanted || !GpuH264::Available() || !info.hasVideo || strcmp( info.videoCodec, "h264" ) != 0 ||
        info.width > 1920 || info.height > 1088 || info.profile > 100 )
        return;
    GpuState* g = new GpuState;
    g->level = info.level;
    // More reference frames than the level allows at this size (Sherlock Holmes: 12 refs, 1280x720, level 4.1 =
    // 9 at most): the decoder sizes its picture buffer from the level and never gives a picture back ("fed 22,
    // taken 0", 2026-11-16). Such a stream is told it is level 5.1 (the SPS byte too, see GpuFeedLoop).
    int mbs = ( ( info.width + 15 ) / 16 ) * ( ( info.height + 15 ) / 16 );
    int dpbMbs = info.level <= 30 ? 8100 : info.level <= 31 ? 18000 : info.level <= 32 ? 20480 : info.level <= 41 ? 32768 :
                 info.level <= 42 ? 34816 : info.level <= 50 ? 110400 : 184320;
    if( mbs > 0 && info.level < 51 && info.refs > dpbMbs / mbs )
    {
        g->level = 51;
        Log::Write( "GPU: %d refs > %d allowed by level %d at this size: told level 51", info.refs, dpbMbs / mbs, info.level );
    }
    // The decoder gives the first picture back only after it holds as many access units as the stream has
    // reference frames (its picture buffer must fill first). 12 refs (21 Jump Street, 1280x534) against a cap of 14
    // in flight: "fed 14, taken 0", sound only (2026-11-15). 9 refs still fitted.
    g->maxInFlight = info.refs + 10 > GpuH264::MAX_IN_FLIGHT ? info.refs + 10 : GpuH264::MAX_IN_FLIGHT;
    g->frameDur = info.fps > 1.0 ? 1.0 / info.fps : 1.0 / 25;
    m_g = g;
    m_info += L"  [GPU]";
    Log::Write( "GPU decoding for this file (level %d)", info.level );
}

void FFPlayer::GpuRead( void* ctx, unsigned char** data, unsigned long* length, unsigned char* info )
{
    FFPlayer* p = (FFPlayer*)ctx;
    for( ;; )
    {
        GpuState* g = p->m_g;
        if( !g || p->m_quit || GpuH264::Closing() )
            return;
        EnterCriticalSection( &g->lock );
        if( !g->chunks.empty() )
        {
            // As Microsoft's player: one access unit per read, with its time.
            g->stage.clear();
            g->stage.swap( g->chunks.front() );
            g->chunks.pop_front();
            __int64 stamp = g->chunkStamps.front();
            g->chunkStamps.pop_front();
            if( info )
            {
                *(__int64*)( info + 8 ) = stamp;
                *(DWORD*)( info + 0x10 ) = 1;
            }
            static bool first = true;
            if( first )
            {
                first = false;
                Log::Write( "GPU: decoder reads its first bytes (%u)", (unsigned)g->stage.size() );
            }
            *data = &g->stage[0];
            *length = (unsigned long)g->stage.size();
            LeaveCriticalSection( &g->lock );
            return;
        }
        LeaveCriticalSection( &g->lock );
        WaitForSingleObject( g->dataEvent, 10 );
    }
}

void FFPlayer::GpuFeedLoop()
{
    GpuState& g = *m_g;
    bool draining = false;
    while( !m_quit )
    {
        bool eof = false;
        FgPacket* pkt = draining ? NULL : Pop( m_videoQ, m_videoData, eof );
        if( !pkt )
        {
            if( eof )
                draining = true;
            if( !draining )
                continue;
            // End of the file: give the decoder time to deliver what it holds, then finish.
            long last = -1;
            DWORD since = GetTickCount();
            while( !m_quit && !m_flushing && g.taken < g.fed - 3 && GetTickCount() - since < 3000 )
            {
                if( g.taken != last )
                {
                    last = g.taken;
                    since = GetTickCount();
                }
                Sleep( 10 );
            }
            InterlockedExchange( &m_ended, 1 );
            while( !m_quit && !m_flushing )
                Sleep( 10 );
            draining = false;
            if( m_flushing )
            {
                bool dummy;
                Pop( m_videoQ, m_videoData, dummy );   // parks until the seek is done
            }
            continue;
        }

        // A negative time is kept: those frames come before the start (GpuTake drops them). Treating them
        // as "no time" gave them made-up times that collided with the real first frames: an MP4 cut
        // between keyframes dropped 38 pictures and stuttered for its first 3 s (2026-11-12).
        double t = fg_packet_time( m_media, pkt );
        if( !fg_packet_has_time( pkt ) )
            t = g.lastT + g.frameDur;
        // Pace: feed only what is about to be shown (a few frames ahead of the audio clock).
        for( ;; )
        {
            if( m_quit || m_flushing )
                break;
            double clock = Clock();
            long inflight = g.fed - g.taken;
            if( clock < 0 ? inflight < g.maxInFlight - 4 : ( t <= clock + GpuH264::LEAD_MS / 1000.0 && inflight < g.maxInFlight ) )
                break;
            Sleep( 4 );
        }
        if( m_quit || m_flushing )
        {
            fg_free_packet( pkt );
            continue;
        }
        unsigned char* bytes = NULL;
        int size = 0;
        bool headers = g.needHeaders;   // this one may carry SPS/PPS: never left out
        bool ok = fg_packet_annexb( m_media, pkt, &bytes, &size, g.needHeaders ? 1 : 0 ) == 0;
        if( ok && g.needHeaders && size > 10 && bytes[6] == 0 && bytes[7] == 0 && bytes[8] == 0 && bytes[9] == 1 && ( bytes[10] & 31 ) == 7 )
            g.needHeaders = false;       // the SPS went in (after our access unit delimiter)
        // The decoder never gives a picture back for a stream whose SPS has constraint_set4_flag = 1 ("progressive
        // High", Ford v Ferrari): "fed 28, taken 0" with every other SPS field the same as films that play
        // (2026-11-15). The flags are only informative, so they are cleared before the decoder sees them.
        if( ok && headers )
            for( int j = 0; j + 6 < size; ++j )
                if( bytes[j] == 0 && bytes[j + 1] == 0 && bytes[j + 2] == 1 && ( bytes[j + 3] & 31 ) == 7 )
                {
                    if( bytes[j + 4] == 100 || bytes[j + 4] == 110 || bytes[j + 4] == 122 || bytes[j + 4] == 244 )
                        bytes[j + 5] &= (unsigned char)~0x0C;     // constraint_set4 and 5
                    if( bytes[j + 6] < g.level )
                        bytes[j + 6] = (unsigned char)g.level;    // level_idc (raised in GpuMaybeStart)
                    break;
                }
        // On the way to a seek target (or the start, pre-roll) B-frames nobody refers to are not decoded at
        // all: going back 10 s with sparse keyframes decoded 100-230 frames at ~26 a second, 4-9 s
        // (2026-11-12).
        if( ok && !headers && ( t < 0 || ( m_reachingFloor && t < m_seekFloor - 0.02 ) ) && GpuDisposable( bytes, size ) )
        {
            ok = false;
            g.lastT = t;                // the next packet without a time follows this one
        }
        if( ok )
        {
            std::vector<BYTE> chunk( bytes, bytes + size );
            EnterCriticalSection( &g.lock );
            g.chunks.push_back( std::vector<BYTE>() );
            g.chunks.back().swap( chunk );
            __int64 stamp = GpuStamp( t, g.flushGen );
            g.chunkStamps.push_back( stamp );
            g.stamps.insert( stamp );
            ++g.fed;
            g.lastT = t;
            LeaveCriticalSection( &g.lock );
            SetEvent( g.dataEvent );
        }
        fg_free_packet( pkt );
    }
}

// A seek: bytes and times not yet read are dropped. Frames the decoder still owes for what it has read
// come out with stamps that are not in the new list, and GpuTake drops them.
void FFPlayer::GpuFlush()
{
    GpuState& g = *m_g;
    EnterCriticalSection( &g.lock );
    g.chunks.clear();
    g.chunkStamps.clear();
    g.stamps.clear();
    g.fed = g.taken = 0;
    g.needHeaders = true;
    g.firstPts = -1.0;
    g.ready = 0;
    g.flushTick = GetTickCount();
    g.skipped = 0;
    InterlockedIncrement( &g.flushGen );      // under the lock: GpuTake checks it there
    LeaveCriticalSection( &g.lock );
}

void FFPlayer::GpuClose()
{
    if( !m_g )
        return;
    GpuState& g = *m_g;
    GpuH264::Detach();
    for( int i = 0; i < g.qn; ++i )
        GpuH264::Release( g.q[i] );
    if( g.held )
        GpuH264::Release( g.cur );
    // Close the decoder: its threads must not outlive this file (or the app, which would crash the console).
    GpuH264::Close();
    if( g.renderThread && g.renderThread == GetCurrentThreadId() )
    {
        XSetThreadProcessor( GetCurrentThread(), g.oldCore );
        SetThreadPriority( GetCurrentThread(), g.oldPriority );
    }
    else if( g.renderThread )
        Log::Write( "GPU: closed from another thread, render thread stays on its core" );
    delete m_g;
    m_g = NULL;
}

void FFPlayer::GpuPump()
{
    GpuState& g = *m_g;
    if( !g.opened )
    {
        g.opened = true;
        Log::Write( "GPU: opening the decoder" );
        if( !GpuH264::Open( GpuRead, this, g.level ) )
            Log::Write( "GPU decoder could not start" );
        else
        {
            Log::Write( "GPU: decoder open" );
            // As for XAV: the render thread must wake right before each blank. On hardware thread 0 its
            // 13 ms sleep often lasted 20-45 ms (the decoder's motor thread, priority 13, runs there), so
            // a refresh was missed and a picture went on screen late: 4-then-1 holds (measured
            // 2026-11-11). Moved only after the decoder exists: the motor thread starts on its creator's core.
            g.oldCore = GetCurrentProcessorNumber();
            g.renderThread = GetCurrentThreadId();
            g.oldPriority = GetThreadPriority( GetCurrentThread() );
            XSetThreadProcessor( GetCurrentThread(), GpuH264::RENDER_CORE );
            // The decoder's 6 workers (higher priority than us) still woke it late now and then at
            // 30 Mbps. It sleeps nearly all the time and works ~1-3 ms per refresh.
            SetThreadPriority( GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL );
        }
    }
    GpuH264::Pump();
    GpuTake();
}

// Frames the decoder has finished, into the small queue.
void FFPlayer::GpuTake()
{
    GpuState& g = *m_g;
    LONG gen = g.flushGen;
    if( gen != g.seenGen )
    {
        g.seenGen = gen;
        for( int i = 0; i < g.qn; ++i )
            GpuH264::Release( g.q[i] );
        g.qn = 0;
    }
    while( g.qn < GpuH264::QUEUE_FRAMES )
    {
        GpuH264::Frame f;
        if( !GpuH264::Take( f ) )
            break;
        EnterCriticalSection( &g.lock );
        // Frames from before a seek: their stamps were not fed since. Counting them instead ("the decoder
        // owes 8") went wrong when the decoder dropped some itself: new frames were thrown away as old
        // ones, the feed waited for frames that never came and playback stood still after a long seek
        // (2026-11-12).
        std::multiset<__int64>::iterator it = g.stamps.find( f.stamp );
        if( it == g.stamps.end() )
        {
            LeaveCriticalSection( &g.lock );
            GpuH264::Release( f );
            continue;
        }
        // Frames come out in time order: earlier stamps still waiting were dropped by the decoder.
        while( g.stamps.begin() != it )
        {
            g.stamps.erase( g.stamps.begin() );
            ++g.taken;
        }
        g.stamps.erase( it );
        ++g.taken;
        LONG takenGen = g.flushGen;
        LeaveCriticalSection( &g.lock );
        double pts = GpuStampTime( f.stamp );
        bool preroll = pts < 0;
        if( g.taken == 1 )
            Log::Write( "GPU: first decoded frame (pts %.3f)", pts );
        InterlockedIncrement( &m_decoded );
        if( preroll )
        {
            GpuH264::Release( f );          // before the start: decoded only to get there
            continue;
        }
        if( m_reachingFloor )
        {
            if( pts >= 0 && pts < m_seekFloor - 0.02 )
            {
                GpuH264::Release( f );      // before the seek target: decoded only to get there
                ++g.skipped;
                continue;
            }
            InterlockedExchange( &m_reachingFloor, 0 );
            Log::Write( "GPU: seek target reached in %lu ms (%ld frames decoded on the way)", GetTickCount() - g.flushTick, g.skipped );
        }
        // A seek since this frame was matched (the seek runs on the reader thread): it is an old one.
        EnterCriticalSection( &g.lock );
        bool current = g.flushGen == takenGen;
        if( current )
        {
            if( g.firstPts < 0 )
                g.firstPts = pts;
            ++g.ready;
        }
        LeaveCriticalSection( &g.lock );
        if( !current )
        {
            GpuH264::Release( f );
            continue;
        }
        g.q[g.qn] = f;
        g.qPts[g.qn] = pts;
        ++g.qn;
    }
}

// The frame whose time has come goes on screen (headers over its planes).
void FFPlayer::GpuSelect( double clock )
{
    GpuState& g = *m_g;
    // The audio clock moves in steps (XAudio2 counts samples in ~5 ms batches) and this runs a few ms
    // later or earlier after each blank, so a picture whose time sat near a refresh edge went on screen
    // one refresh early or late at random: on the HDMI capture a 4-then-1 hold every few seconds instead
    // of a clean 3,2,3,2 (2026-11-11). This clock advances exactly one refresh per vertical blank and is
    // pulled gently toward the audio clock; a jump (start, seek, pause) resets it.
    static double s_refresh = 0;
    if( !s_refresh )
    {
        XVIDEO_MODE vm;
        XGetVideoMode( &vm );
        s_refresh = vm.RefreshRate > 20.0f ? 1.0 / vm.RefreshRate : 1001.0 / 60000.0;
        Log::Write( "GPU: refresh %.3f Hz", 1.0 / s_refresh );
    }
    // Counted from the blank before the last swap, not from now: this runs ~13-15 ms after a blank, right
    // around the next one, so "blanks so far" was randomly one off (more 4-then-1 holds, measured).
    LONG blank = g_swapBlank;
    if( clock >= 0 && !m_paused && blank != 0 )
    {
        if( g.vOn )
            g.vClock += ( blank - g.vBlank ) * s_refresh;
        g.vBlank = blank;
        double err = clock - g.vClock;
        if( !g.vOn || err > 0.05 || err < -0.05 )
        {
            g.vClock = clock;
            g.vBias = 0;
            g.vOn = true;
        }
        else
            g.vClock += err * 0.02;
        clock = g.vClock + g.vBias;
    }
    else
        g.vOn = false;
    while( g.qn > 0 )
    {
        if( clock < 0 ? m_haveFrame : g.qPts[0] > clock + 0.005 )
            break;
        // Frames go on screen in order, one per refresh. Below 60 fps a late picture is caught up by showing
        // the next ones shorter, so only one more than two frames late is skipped. At 60 fps every picture is
        // already up for one refresh: a frame behind never caught up (720p60 ran 16 ms behind the sound for
        // good, ~250 "late" a 5 s, 2026-11-12), so there one frame behind is enough to skip once.
        double behind = g.frameDur < s_refresh * 1.5 ? 0.0 : 2 * g.frameDur;
        if( g.qn > 1 && clock >= 0 && g.qPts[1] < clock - behind )
        {
            GpuH264::Release( g.q[0] );     // far behind: skip
            g.PopFront();
            InterlockedIncrement( &m_dropped );
            continue;
        }
        // Safe to give the old frame back: the last frame's GPU work finished before this one started.
        if( g.held )
            GpuH264::Release( g.cur );
        g.cur = g.q[0];
        g.held = true;
        m_lastPts = g.qPts[0];
        g.PopFront();
        // Picture times right at the refresh edge flip between two refreshes: 30 fps MKV times are
        // rounded to whole ms (33/33/34) and at 60 Hz each one is due exactly on a refresh, so when the
        // clocks drifted there, pictures were held 1 or 3 refreshes in bunches (HDMI capture,
        // 2026-11-11). Chosen with under 2 ms to spare: move the edge 3 ms (a refresh = one slip).
        if( g.vOn && clock + 0.005 - m_lastPts < 0.002 )
        {
            g.vBias += 0.003;
            if( g.vBias > s_refresh * 0.5 )
                g.vBias -= s_refresh;
        }
        XGSetTextureHeader( g.cur.pitchY, g.cur.heightY, 1, 0, D3DFMT_LIN_L8, 0, 0, 0, 0, &g.tex[0], NULL, NULL );
        XGSetTextureHeader( g.cur.pitchC, g.cur.heightC, 1, 0, D3DFMT_LIN_L8, 0, 0, 0, 0, &g.tex[1], NULL, NULL );
        XGSetTextureHeader( g.cur.pitchC, g.cur.heightC, 1, 0, D3DFMT_LIN_L8, 0, 0, 0, 0, &g.tex[2], NULL, NULL );
        XGOffsetResourceAddress( &g.tex[0], (void*)g.cur.y );
        XGOffsetResourceAddress( &g.tex[1], (void*)g.cur.u );
        XGOffsetResourceAddress( &g.tex[2], (void*)g.cur.v );
        m_frameW = g.cur.showW;
        m_frameH = g.cur.showH;
        m_frameColorspace = FG_CS_UNKNOWN;
        m_frameFullRange = 0;
        if( !m_haveFrame )
            Log::Write( "GPU: first frame on screen" );
        m_haveFrame = true;
        m_lastShowTick = GetTickCount();
        InterlockedIncrement( &m_shown );
        if( g.vOn && m_lastPts + s_refresh * 0.75 < clock )
            ++s_lateFrames;
        break;
    }
}
