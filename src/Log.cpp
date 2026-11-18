#include <xtl.h>
#include <winsockx.h>
#include <stdio.h>
#include <stdarg.h>
#include "Log.h"
#ifdef GPUPLAYER
#include "Guard.h"
#endif

namespace
{
    char             g_path[MAX_PATH] = "";
    CRITICAL_SECTION g_lock;
    SOCKET           g_udp = INVALID_SOCKET;
    sockaddr_in      g_remote;

#ifdef GPUPLAYER
    // GPU builds write each line through to the disk (the GPU decoder can lock the whole console up,
    // and the last lines are what says where). Doing that on the calling thread stalled the picture
    // ~100 ms at every 5 s stats line (measured with the HDMI cadence meter, 2026-11-11), so lines
    // wait here and a writer thread puts them on disk right away.
    char             g_pending[64 * 1024];
    size_t           g_pendingLen;
    CRITICAL_SECTION g_fileLock;        // one writer at a time (the thread, or Flush)
    HANDLE           g_wake;

    void WriteOut( const char* text, size_t len )
    {
        HANDLE h = CreateFile( g_path, GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_ALWAYS, 0, NULL );
        if( h != INVALID_HANDLE_VALUE )
        {
            DWORD wrote;
            SetFilePointer( h, 0, NULL, FILE_END );
            WriteFile( h, text, (DWORD)len, &wrote, NULL );
            FlushFileBuffers( h );
            CloseHandle( h );
        }
    }

    // Takes what is pending and writes it, then extra (a line that did not fit), under one hold of the
    // file lock so the order stays right. wait = false (Flush while leaving): give up after ~0.5 s
    // rather than hang behind a writer stuck on the disk.
    void WritePending( const char* extra = NULL, size_t extraLen = 0, bool wait = true )
    {
        static char s_out[sizeof( g_pending )];
        if( wait )
            EnterCriticalSection( &g_fileLock );
        else
        {
            int i = 0;
            while( !TryEnterCriticalSection( &g_fileLock ) )
            {
                if( ++i > 250 )
                    return;
                Sleep( 2 );
            }
        }
        if( wait )
            EnterCriticalSection( &g_lock );
        else
        {
            int i = 0;
            while( !TryEnterCriticalSection( &g_lock ) )
            {
                if( ++i > 250 )
                {
                    LeaveCriticalSection( &g_fileLock );
                    return;         // a thread that died while logging still owns it
                }
                Sleep( 2 );
            }
        }
        size_t len = g_pendingLen;
        memcpy( s_out, g_pending, len );
        g_pendingLen = 0;
        LeaveCriticalSection( &g_lock );
        if( len )
            WriteOut( s_out, len );
        if( extraLen )
            WriteOut( extra, extraLen );
        LeaveCriticalSection( &g_fileLock );
    }

    DWORD WINAPI Writer( LPVOID )
    {
        for( ;; )
        {
            WaitForSingleObject( g_wake, INFINITE );
            WritePending();
        }
    }
#endif
}

void Log::Open( const char* path )
{
    InitializeCriticalSection( &g_lock );
#ifdef GPUPLAYER
    InitializeCriticalSection( &g_fileLock );
#endif
    strcpy_s( g_path, path );
    FILE* f = fopen( g_path, "w" );   // truncate the previous run's log
    if( f )
        fclose( f );
#ifdef GPUPLAYER
    g_wake = CreateEvent( NULL, FALSE, FALSE, NULL );
    HANDLE t = Guard_CreateThread( 0, Writer, NULL, CREATE_SUSPENDED );
    if( t )
    {
        XSetThreadProcessor( t, 2 );
        ResumeThread( t );
        CloseHandle( t );
    }
    else if( g_wake )
    {
        CloseHandle( g_wake );          // no writer: Write writes each line itself
        g_wake = NULL;
    }
#endif
}

void Log::Flush()
{
#ifdef GPUPLAYER
    if( g_path[0] && g_wake )
        WritePending( NULL, 0, false );
#endif
}

void Log::Write( const char* fmt, ... )
{
    char msg[1024];
    va_list args;
    va_start( args, fmt );
    vsnprintf_s( msg, sizeof( msg ), _TRUNCATE, fmt, args );
    va_end( args );

    char line[1100];
    sprintf_s( line, "[%8.3f] %s\n", GetTickCount() / 1000.0, msg );

#ifndef GPUPLAYER
    // Not in the GPU builds: through xbdm it blocked for long enough to put pictures on screen late
    // at every 5 s stats line (and slowed decoding when moved to the writer thread), 2026-11-11.
    OutputDebugStringA( line );
#endif
    if( g_udp != INVALID_SOCKET )
        sendto( g_udp, line, (int)strlen( line ), 0, (sockaddr*)&g_remote, sizeof( g_remote ) );
    if( g_path[0] )
    {
        // Reopened per line so the file isn't held open and xbcp can pull it while running.
        EnterCriticalSection( &g_lock );
#ifdef GPUPLAYER
        size_t len = strlen( line );
        bool full = g_pendingLen + len > sizeof( g_pending );
        if( !full )
        {
            memcpy( g_pending + g_pendingLen, line, len );
            g_pendingLen += len;
        }
        LeaveCriticalSection( &g_lock );
        if( full || !g_wake )
            WritePending( full ? line : NULL, full ? len : 0 );   // the writer is behind (or not running)
        else
            SetEvent( g_wake );
        return;
#else
        FILE* f = fopen( g_path, "a" );
        if( f )
        {
            fputs( line, f );
            fclose( f );
        }
#endif
        LeaveCriticalSection( &g_lock );
    }
}

void Log::SetRemote( const char* ip, int port )
{
    SOCKET s = socket( AF_INET, SOCK_DGRAM, IPPROTO_UDP );
    if( s == INVALID_SOCKET )
        return;
    BOOL yes = TRUE;
    setsockopt( s, SOL_SOCKET, 0x5801, (const char*)&yes, sizeof( yes ) );   // allow plain UDP to the PC
    ZeroMemory( &g_remote, sizeof( g_remote ) );
    g_remote.sin_family = AF_INET;
    g_remote.sin_port = htons( (u_short)port );
    g_remote.sin_addr.s_addr = inet_addr( ip );
    g_udp = s;
    Write( "Remote log to %s:%d", ip, port );
}