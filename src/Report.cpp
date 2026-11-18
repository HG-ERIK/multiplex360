#include "Report.h"
#include <xtl.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include "Log.h"
#include "Updater.h"
#include "qrcodegen.h"

namespace
{
    const char* const ISSUE_URL = "https://github.com/HG-ERIK/multiplex360/issues/new";
    // A phone camera still reads a QR code of this many bytes off a TV screen (version 30, 137 modules).
    const size_t MAX_URL = 1700;
    const size_t TAIL_BYTES = 24 * 1024;

    std::string g_previous;
    bool        g_crashed;

    std::string ReadTail( const char* path )
    {
        std::string s;
        FILE* f = fopen( path, "rb" );
        if( !f )
            return s;
        fseek( f, 0, SEEK_END );
        long size = ftell( f );
        if( size <= 0 )
        {
            fclose( f );
            return s;
        }
        long start = size > (long)TAIL_BYTES ? size - (long)TAIL_BYTES : 0;
        fseek( f, start, SEEK_SET );
        s.resize( size - start );
        if( !s.empty() )
            s.resize( fread( &s[0], 1, s.size(), f ) );
        fclose( f );
        if( start > 0 )
        {
            size_t nl = s.find( '\n' );
            s.erase( 0, nl == std::string::npos ? s.size() : nl + 1 );   // a cut first line
        }
        return s;
    }

    bool IsWordChar( char c ) { return isalnum( (unsigned char)c ) || c == '.' || c == '-' || c == '_'; }

    // Four groups of 1-3 digits joined by dots anywhere in the word (also "ip192.168.1.5").
    bool HasIpv4( const std::string& w )
    {
        for( size_t start = 0; start < w.size(); ++start )
        {
            if( !isdigit( (unsigned char)w[start] ) || ( start > 0 && isdigit( (unsigned char)w[start - 1] ) ) )
                continue;
            size_t k = start;
            int groups = 0;
            for( ;; )
            {
                size_t d = k;
                while( d < w.size() && isdigit( (unsigned char)w[d] ) )
                    ++d;
                if( d == k || d - k > 3 )
                    break;
                ++groups;
                if( groups == 4 )
                    return d == w.size() || !isdigit( (unsigned char)w[d] );
                if( d >= w.size() || w[d] != '.' )
                    break;
                k = d + 1;
            }
        }
        return false;
    }

    bool IsFileExtension( const std::string& ext )
    {
        static const char* const known[] = { "xex", "txt", "ini", "xml", "fnt", "dll", "lib", "exe", "log", "mkv", "mp4",
                                             "m4v", "mov", "avi", "wmv", "ts", "webm", "flv", "srt", "ass", "ssa", "sup",
                                             "vtt", "idx", "sub", "jpg", "jpeg", "png", "gif", "mp3", "aac", "ac3", "flac",
                                             "wav", "dts", "m4a", "ogg", "opus", "zip", "cpp", "h", "inc" };
        for( size_t i = 0; i < sizeof( known ) / sizeof( known[0] ); ++i )
            if( ext == known[i] )
                return true;
        return false;
    }

    bool StartsWith( const std::string& s, size_t at, const char* prefix )
    {
        return s.compare( at, strlen( prefix ), prefix ) == 0;
    }

    void Encode( std::string& out, const std::string& text )
    {
        static const char* hex = "0123456789ABCDEF";
        for( size_t i = 0; i < text.size(); ++i )
        {
            unsigned char c = (unsigned char)text[i];
            if( isalnum( c ) || c == '-' || c == '_' || c == '.' || c == '~' )
                out += (char)c;
            else
            {
                out += '%';
                out += hex[c >> 4];
                out += hex[c & 15];
            }
        }
    }

    size_t EncodedLength( const std::string& text )
    {
        size_t n = 0;
        for( size_t i = 0; i < text.size(); ++i )
        {
            unsigned char c = (unsigned char)text[i];
            n += isalnum( c ) || c == '-' || c == '_' || c == '.' || c == '~' ? 1 : 3;
        }
        return n;
    }
}

void Report::CapturePrevious( const char* logPath )
{
    g_previous = ReadTail( logPath );
    g_crashed = g_previous.find( "GUARD: " ) != std::string::npos;
}

bool Report::PreviousCrashed() { return g_crashed; }

std::string Report::Scrub( const std::string& in )
{
    std::string s = in;
    // The time stamp "[  12.345] " costs bytes the log lines need more.
    if( !s.empty() && s[0] == '[' )
    {
        size_t close = s.find( "] " );
        if( close != std::string::npos && close < 12 )
            s.erase( 0, close + 2 );
    }
    // Lines that are about the account or carry request headers go entirely.
    if( StartsWith( s, 0, "Link code" ) || s.find( "request:" ) != std::string::npos )
        return std::string();
    if( StartsWith( s, 0, "Server '" ) )
    {
        size_t end = s.rfind( "': " );       // the name itself may hold an apostrophe
        if( end != std::string::npos && end >= 8 )
            s.replace( 8, end - 8, "<name>" );
    }
    std::string out;
    for( size_t i = 0; i < s.size(); )
    {
        // scheme://... up to the next space
        size_t scheme = i;
        while( scheme < s.size() && isalpha( (unsigned char)s[scheme] ) )
            ++scheme;
        if( scheme > i && StartsWith( s, scheme, "://" ) )
        {
            size_t end = s.find_first_of( " \t\r\n", scheme );
            out += "<url>";
            i = end == std::string::npos ? s.size() : end;
            continue;
        }
        // A word (letters, digits, . - _): tokens, IPv4 addresses and host names go
        if( IsWordChar( s[i] ) && ( i == 0 || !IsWordChar( s[i - 1] ) ) )
        {
            size_t end = i;
            while( end < s.size() && IsWordChar( s[end] ) )
                ++end;
            std::string word = s.substr( i, end - i );
            while( !word.empty() && word[word.size() - 1] == '.' )
            {
                word.erase( word.size() - 1 );
                --end;
            }
            std::string lower = word;
            for( size_t k = 0; k < lower.size(); ++k )
                lower[k] = (char)tolower( (unsigned char)lower[k] );
            // token=..., X-Plex-Token=..., authToken: ...
            if( lower.size() >= 5 && lower.compare( lower.size() - 5, 5, "token" ) == 0 && end < s.size() &&
                ( s[end] == '=' || s[end] == ':' ) )
            {
                out += word + "=<removed>";
                size_t next = s.find_first_of( " &\t\r\n", end + 1 );
                i = next == std::string::npos ? s.size() : next;
                continue;
            }
            size_t lastDot = word.rfind( '.' );
            std::string ext = lastDot == std::string::npos ? std::string() : lower.substr( lastDot + 1 );
            bool alphaEnd = ext.size() >= 2;
            for( size_t k = 0; alphaEnd && k < ext.size(); ++k )
                alphaEnd = isalpha( (unsigned char)ext[k] ) != 0;
            if( HasIpv4( word ) )
                out += "<ip>";
            // Plex hosts and any name.tld (a server's own domain), but not file names (default.xex)
            else if( lower.find( "plex.direct" ) != std::string::npos || lower.find( "plex.tv" ) != std::string::npos ||
                     ( alphaEnd && !IsFileExtension( ext ) ) )
                out += "<host>";
            else
                out += word;
            i = end;
            continue;
        }
        out += s[i++];
    }
    return out;
}

std::string Report::IssueUrl( bool previousRun, const char* logPath, const std::string& settings )
{
    std::string text;
    if( previousRun )
        text = g_previous;
    else
    {
        Log::Flush();
        text = ReadTail( logPath );
    }
    std::vector<std::string> lines;
    std::vector<int> counts;
    for( size_t i = 0; i < text.size(); )
    {
        size_t nl = text.find( '\n', i );
        std::string line = text.substr( i, ( nl == std::string::npos ? text.size() : nl ) - i );
        i = nl == std::string::npos ? text.size() : nl + 1;
        if( !line.empty() && line[line.size() - 1] == '\r' )
            line.erase( line.size() - 1 );
        line = Scrub( line );
        if( line.empty() )
            continue;
        // Repeated lines (memory and stats lines every few seconds) once, with a count.
        if( !lines.empty() && lines.back() == line )
        {
            ++counts.back();
            continue;
        }
        lines.push_back( line );
        counts.push_back( 1 );
    }
    for( size_t i = 0; i < lines.size(); ++i )
        if( counts[i] > 1 )
        {
            char count[16];
            sprintf_s( count, " (x%d)", counts[i] );
            lines[i] += count;
        }

#ifdef GPUPLAYER
    const char* build = "GPU build";
#else
    const char* build = "CPU build";
#endif
    char head[512];
    sprintf_s( head, "**What happened?**\n(Describe what you did and what went wrong.)\n\n"
                     "**Version:** Multiplex %s (%s)\n**Settings:** %s\n\n"
                     "**%s** (last lines; addresses, names and tokens removed)\n```\n",
               MULTIPLEX_VERSION, build, settings.c_str(),
               previousRun ? "Log of the run that crashed" : "Log of this run" );
    const char* tail = "```\n";
    std::string title = std::string( "Multiplex " ) + MULTIPLEX_VERSION + ( previousRun ? ": crash" : ": problem report" );

    std::string url = ISSUE_URL;
    url += "?title=";
    Encode( url, title );
    url += "&body=";
    size_t fixed = url.size() + EncodedLength( head ) + EncodedLength( tail );
    size_t budget = fixed < MAX_URL ? MAX_URL - fixed : 0;
    // The newest line always goes in (shortened if needed: it is usually the crash line), then older ones that fit.
    if( !lines.empty() )
        while( lines.back().size() > 1 && EncodedLength( lines.back() ) + 3 > budget )
            lines.back().erase( lines.back().size() - 1 );
    size_t first = lines.size(), used = 0;
    while( first > 0 )
    {
        size_t n = EncodedLength( lines[first - 1] ) + 3;     // + the newline
        if( used + n > budget )
            break;
        used += n;
        --first;
    }
    std::string body = head;
    for( size_t i = first; i < lines.size(); ++i )
        body += lines[i] + "\n";
    body += tail;
    Encode( url, body );
    return url;
}

void Report::QrCode( const std::string& text, std::vector<bool>& modules, int& size )
{
    size = 0;
    modules.clear();
    // Own buffers per call: the sign-in job thread and the render thread can both make a code.
    std::vector<uint8_t> qrBuf( qrcodegen_BUFFER_LEN_MAX ), tempBuf( qrcodegen_BUFFER_LEN_MAX );
    uint8_t* qr = &qrBuf[0];
    if( !qrcodegen_encodeText( text.c_str(), &tempBuf[0], qr, qrcodegen_Ecc_LOW, qrcodegen_VERSION_MIN,
                               qrcodegen_VERSION_MAX, qrcodegen_Mask_AUTO, true ) )
        return;
    size = qrcodegen_getSize( qr );
    modules.resize( size * size );
    for( int y = 0; y < size; ++y )
        for( int x = 0; x < size; ++x )
            modules[y * size + x] = qrcodegen_getModule( qr, x, y );
}
