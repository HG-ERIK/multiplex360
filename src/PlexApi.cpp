#include <stdlib.h>
#include <stdio.h>
#include <ctype.h>
#include <wctype.h>
#include "PlexApi.h"
#include <algorithm>
#include "Http.h"
#include "PlexTv.h"
#include "Xml.h"
#include "Log.h"

namespace
{
    std::string Attr( const Xml::Attributes& a, const char* name )
    {
        Xml::Attributes::const_iterator it = a.find( name );
        return it == a.end() ? std::string() : it->second;
    }

    std::wstring WAttr( const Xml::Attributes& a, const char* name )
    {
        return Xml::Utf8ToWide( Attr( a, name ) );
    }

    int IAttr( const Xml::Attributes& a, const char* name )
    {
        return atoi( Attr( a, name ).c_str() );
    }

    std::string ResolveKey( const std::string& base, const std::string& key )
    {
        if( key.empty() || key[0] == '/' )
            return key;
        std::string b = base.substr( 0, base.find( '?' ) );
        if( !b.empty() && b[b.size() - 1] == '/' )
            b.erase( b.size() - 1 );
        return b + "/" + key;
    }

    std::wstring Subtitle( const Plex::Item& it )
    {
        wchar_t buf[96];
        buf[0] = 0;
        if( it.type == "movie" )
        {
            if( it.year )
                swprintf_s( buf, L"%d", it.year );
        }
        else if( it.type == "show" )
        {
            if( it.childCount )
                swprintf_s( buf, it.childCount == 1 ? L"%d season" : L"%d seasons", it.childCount );
        }
        else if( it.type == "season" )
        {
            if( it.leafCount )
                swprintf_s( buf, L"%d episodes", it.leafCount );
        }
        else if( it.type == "episode" )
        {
            swprintf_s( buf, L"S%d E%d", it.parentIndex, it.index );
        }
        else if( it.type == "album" || it.type == "track" )
        {
            return it.parentTitle;
        }
        return buf;
    }

    bool MetadataId( const std::string& id )
    {
        return !id.empty() && id.find_first_not_of( "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz-_" )
                               == std::string::npos;
    }

    int EpisodeIndex( const Xml::Attributes& a, const char* key )
    {
        const std::string value = Attr( a, key );
        if( value.empty() || value.find_first_not_of( "0123456789" ) != std::string::npos || value.size() > 9 )
            return -1;
        return atoi( value.c_str() );
    }

    Plex::EpisodeOrder ReadEpisodeOrder( const Xml::Attributes& video )
    {
        Plex::EpisodeOrder order;
        if( Attr( video, "type" ) == "episode" )
        {
            order.showKey = Attr( video, "grandparentRatingKey" );
            order.ratingKey = Attr( video, "ratingKey" );
            if( !MetadataId( order.showKey ) || !MetadataId( order.ratingKey ) )
                return Plex::EpisodeOrder();
            order.season = EpisodeIndex( video, "parentIndex" );
            order.episode = EpisodeIndex( video, "index" );
        }
        return order;
    }

    double MarkerSeconds( const Xml::Attributes& a, const char* key )
    {
        const std::string value = Attr( a, key );
        if( value.empty() || value.find_first_not_of( "0123456789" ) != std::string::npos )
            return -1;
        return atof( value.c_str() ) / 1000.0;
    }

    double CreditsStart( const std::string& xml, double duration )
    {
        const std::vector<Xml::Attributes> markers = Xml::FindElements( xml, "Marker" );
        double latest = -1, final = -1;
        for( size_t i = 0; i < markers.size(); ++i )
        {
            if( Attr( markers[i], "type" ) != "credits" )
                continue;
            const double start = MarkerSeconds( markers[i], "startTimeOffset" );
            const double end = MarkerSeconds( markers[i], "endTimeOffset" );
            if( !( start > 0 && start < end && end <= duration ) )
                continue;
            if( start > latest )
                latest = start;
            const std::string last = Attr( markers[i], "final" );
            if( ( last == "1" || last == "true" ) && start > final )
                final = start;
        }
        return final >= 0 ? final : latest;
    }

    Plex::Item ParseItem( const Xml::Attributes& a, bool browsable, const std::string& base )
    {
        Plex::Item it;
        it.type = Attr( a, "type" );
        it.title = WAttr( a, "title" );
        it.summary = WAttr( a, "summary" );
        it.parentTitle = WAttr( a, "parentTitle" );
        it.grandparentTitle = WAttr( a, "grandparentTitle" );
        it.key = ResolveKey( base, Attr( a, "key" ) );
        it.ratingKey = Attr( a, "ratingKey" );
        it.thumb = Attr( a, "thumb" );
        it.art = Attr( a, "art" );
        it.parentThumb = Attr( a, "parentThumb" );
        it.grandparentThumb = Attr( a, "grandparentThumb" );
        it.contentRating = Attr( a, "contentRating" );
        it.year = IAttr( a, "year" );
        it.durationMs = IAttr( a, "duration" );
        it.viewOffsetMs = IAttr( a, "viewOffset" );
        it.viewCount = IAttr( a, "viewCount" );
        it.leafCount = IAttr( a, "leafCount" );
        it.viewedLeafCount = IAttr( a, "viewedLeafCount" );
        it.childCount = IAttr( a, "childCount" );
        it.index = IAttr( a, "index" );
        it.parentIndex = IAttr( a, "parentIndex" );
        it.rating = (float)atof( Attr( a, "rating" ).c_str() );
        it.audienceRating = (float)atof( Attr( a, "audienceRating" ).c_str() );
        it.ratingImage = Attr( a, "ratingImage" );
        it.audienceRatingImage = Attr( a, "audienceRatingImage" );
        it.browsable = browsable;
        // Episodes in "Continue Watching" lists: show the show's name as the title.
        it.subtitle = Subtitle( it );
        return it;
    }

    void AddItems( const std::string& xml, const char* tag, bool browsable, const std::string& base,
                   std::vector<Plex::Item>& out )
    {
        std::vector<Xml::Attributes> elems = Xml::FindElements( xml, tag );
        for( size_t i = 0; i < elems.size(); ++i )
            out.push_back( ParseItem( elems[i], browsable, base ) );
    }

    void AddAllItems( const std::string& xml, const std::string& base, std::vector<Plex::Item>& out )
    {
        AddItems( xml, "Directory", true, base, out );
        AddItems( xml, "Video", false, base, out );
        AddItems( xml, "Track", false, base, out );
    }
}

std::string Plex::Client::Headers() const
{
    // No token (plex.ini server=, the console is allowed without auth): send no token header at all. An
    // empty one makes the server treat the request as token-signed, and its own follow-up request for a
    // direct play session then fails (401 inside, 503 to us; seen in the server log 2026-11-11).
    if( m_token.empty() )
        return PlexTv::ClientHeaders( m_clientId );
    return PlexTv::ClientHeaders( m_clientId ) + "X-Plex-Token: " + m_token + "\r\n";
}

Plex::Result Plex::Client::Fetch( const std::string& path, std::string& xml, int start, int count )
{
    Result r;
    std::string headers = Headers();
    if( count > 0 )
    {
        char page[96];
        sprintf_s( page, "X-Plex-Container-Start: %d\r\nX-Plex-Container-Size: %d\r\n", start, count );
        headers += page;
    }
    Http::Response resp = Http::Get( m_base + path, headers );
    if( resp.status == 0 )
    {
        r.error = resp.error;
        return r;
    }
    if( resp.status == 401 )
    {
        r.error = "The server rejected this account (401)";
        return r;
    }
    if( resp.status != 200 )
    {
        char buf[64];
        sprintf_s( buf, "Server replied HTTP %d", resp.status );
        r.error = buf;
        return r;
    }
    xml.swap( resp.body );
    r.ok = true;
    return r;
}

bool Plex::Client::TransientToken( std::string& token )
{
    if( m_base.compare( 0, 8, "https://" ) != 0 )
        return false;   // only fetch it over an encrypted connection
    Http::Response resp = Http::Get( m_base + "/security/token?type=delegation&scope=all", Headers(), 8000 );
    if( resp.status != 200 )
        return false;
    token = Attr( Xml::FindFirst( resp.body, "MediaContainer" ), "token" );
    return token.compare( 0, 10, "transient-" ) == 0;
}

bool Plex::Client::Ping( unsigned long timeoutMs, std::wstring& version, std::string& error )
{
    Http::Response resp = Http::Get( m_base + "/identity", PlexTv::ClientHeaders( m_clientId ), timeoutMs );
    if( resp.status != 200 )
    {
        if( resp.status == 0 )
            error = resp.error;
        else
        {
            char buf[64];
            sprintf_s( buf, "HTTP %d", resp.status );
            error = buf;
        }
        return false;
    }
    std::wstring v = WAttr( Xml::FindFirst( resp.body, "MediaContainer" ), "version" );
    version = v.substr( 0, v.find( L'-' ) );
    return true;
}

Plex::Result Plex::Client::Sections()
{
    std::string xml;
    Result r = Fetch( "/library/sections", xml );
    if( !r.ok )
        return r;

    std::vector<Xml::Attributes> dirs = Xml::FindElements( xml, "Directory" );
    for( size_t i = 0; i < dirs.size(); ++i )
    {
        Item item;
        item.type = Attr( dirs[i], "type" );
        item.title = WAttr( dirs[i], "title" );
        item.subtitle = Xml::Utf8ToWide( item.type );
        item.sectionId = Attr( dirs[i], "key" );
        item.key = "/library/sections/" + item.sectionId + "/all";
        item.thumb = Attr( dirs[i], "thumb" );
        item.art = Attr( dirs[i], "art" );
        item.browsable = true;
        r.items.push_back( item );
    }
    r.title = L"Libraries";
    r.total = (int)r.items.size();
    Log::Write( "Sections: %u", (unsigned)r.items.size() );
    return r;
}

Plex::Result Plex::Client::Browse( const std::string& path, int start, int count )
{
    std::string xml;
    Result r = Fetch( path, xml, start, count );
    if( !r.ok )
        return r;

    Xml::Attributes mc = Xml::FindFirst( xml, "MediaContainer" );
    r.title = WAttr( mc, "title2" );
    if( r.title.empty() )
        r.title = WAttr( mc, "title1" );

    AddAllItems( xml, path, r.items );
    r.total = IAttr( mc, "totalSize" );
    if( r.total < start + (int)r.items.size() )
        r.total = start + (int)r.items.size();
    Log::Write( "Browse %s [%d+%u of %d]", path.c_str(), start, (unsigned)r.items.size(), r.total );
    return r;
}

bool Plex::Client::Hubs( std::vector<Hub>& hubs, std::string& error )
{
    std::string xml;
    Result r = Fetch( "/hubs?count=20&excludeFields=summary", xml );
    if( !r.ok )
    {
        error = r.error;
        return false;
    }

    size_t pos = 0;
    while( ( pos = xml.find( "<Hub ", pos ) ) != std::string::npos )
    {
        size_t end = xml.find( "</Hub>", pos );
        std::string chunk = xml.substr( pos, end == std::string::npos ? std::string::npos : end - pos );
        pos += 5;
        Xml::Attributes h = Xml::FindFirst( chunk, "Hub" );
        Hub hub;
        hub.title = WAttr( h, "title" );
        hub.key = Attr( h, "key" );
        std::string hubType = Attr( h, "type" );
        if( hubType != "movie" && hubType != "show" && hubType != "episode" && hubType != "season" &&
            hubType != "mixed" )
            continue;   // skip music, photos, playlists
        AddAllItems( chunk, "/", hub.items );
        if( !hub.items.empty() )
            hubs.push_back( hub );
    }
    Log::Write( "Hubs: %u", (unsigned)hubs.size() );
    return true;
}

Plex::Result Plex::Client::Details( const std::string& ratingKey )
{
    std::string xml;
    std::string path = "/library/metadata/" + ratingKey;
    Result r = Fetch( path + "?includeReviews=1", xml );
    if( !r.ok )
        return r;
    AddAllItems( xml, path, r.items );
    r.total = (int)r.items.size();
    if( r.items.empty() )
        return r;
    Item& it = r.items[0];

    // Format of the first version: "1080p H.264", "4K HEVC".
    Xml::Attributes media = Xml::FindFirst( xml, "Media" );
    std::string res = Attr( media, "videoResolution" ), codec = Attr( media, "videoCodec" );
    if( !res.empty() || !codec.empty() )
    {
        std::wstring f = res == "4k" ? L"4K" : res == "sd" ? L"SD" : !res.empty() && isdigit( (unsigned char)res[0] ) ?
                         Xml::Utf8ToWide( res ) + L"p" : Xml::Utf8ToWide( res );
        std::wstring c = codec == "h264" ? L"H.264" : codec == "hevc" ? L"HEVC" : codec == "mpeg4" ? L"MPEG-4" :
                         codec == "vc1" ? L"VC-1" : codec == "mpeg2video" ? L"MPEG-2" : codec == "av1" ? L"AV1" : Xml::Utf8ToWide( codec );
        for( size_t i = 0; codec != "h264" && i < c.size(); ++i )
            c[i] = towupper( c[i] );
        it.format = f + ( f.empty() || c.empty() ? L"" : L" " ) + c;
    }

    std::vector<Xml::Attributes> reviews = Xml::FindElements( xml, "Review" );
    for( size_t i = 0; i < reviews.size(); ++i )
    {
        Review rv;
        rv.author = WAttr( reviews[i], "tag" );
        rv.source = WAttr( reviews[i], "source" );
        rv.text = WAttr( reviews[i], "text" );
        std::string img = Attr( reviews[i], "image" );
        rv.verdict = img.find( "fresh" ) != std::string::npos ? 1 : img.find( "rotten" ) != std::string::npos ? -1 : 0;
        if( !rv.text.empty() )
            it.reviews.push_back( rv );
    }
    Log::Write( "Details %s: %u reviews, format %ls, ratings %.1f %s / %.1f %s", ratingKey.c_str(),
                (unsigned)it.reviews.size(), it.format.c_str(), it.rating, it.ratingImage.c_str(), it.audienceRating,
                it.audienceRatingImage.c_str() );
    return r;
}

Plex::Media Plex::Client::GetMedia( const std::string& key, int maxHeight )
{
    Media m;
    std::string xml;
    Result r = Fetch( key + ( key.find( '?' ) == std::string::npos ? "?includeMarkers=1" : "&includeMarkers=1" ), xml );
    if( !r.ok )
    {
        // The server once took over 10 s to answer for a film (2026-11-11); the second try was instant.
        Log::Write( "Item details failed (%s), trying once more", r.error.c_str() );
        xml.clear();
        r = Fetch( key, xml );
    }
    if( !r.ok )
    {
        m.error = r.error;
        return m;
    }

    Xml::Attributes video = Xml::FindFirst( xml, "Video" );

    // Pick the best <Media> version: H.264 within maxHeight if any, else the best source to
    // transcode. Only its own <Stream>s are parsed.
    std::string block = xml;
    int bestScore = -1, versions = 0;
    m.mediaIndex = 0;
    for( size_t pos = xml.find( "<Media " ); pos != std::string::npos; pos = xml.find( "<Media ", pos + 1 ), ++versions )
    {
        size_t end = xml.find( "</Media>", pos );
        std::string b = xml.substr( pos, end == std::string::npos ? std::string::npos : end - pos );
        Xml::Attributes a = Xml::FindFirst( b, "Media" );
        int h = IAttr( a, "height" ), kbps = IAttr( a, "bitrate" );
        bool fits = Attr( a, "videoCodec" ) == "h264" && h > 0 && h <= maxHeight;
#ifdef GPUPLAYER
        // GPU build: 10-bit and 4:2:2/4:4:4 H.264 don't decode on the GPU, so a 720p 8-bit version wins.
        std::string profile = Attr( a, "videoProfile" );
        if( profile.find( "10" ) != std::string::npos || profile.find( "4:" ) != std::string::npos )
            fits = false;
#endif
        int score = ( fits ? 1 << 30 : 0 ) + ( ( h < 4096 ? h : 4095 ) << 15 ) + ( kbps < 0x7FFF ? kbps : 0x7FFF );
        if( score > bestScore )
        {
            bestScore = score;
            block = b;
            m.mediaIndex = versions;
        }
    }
    if( versions > 1 )
        Log::Write( "Media %s: %d versions, using #%d", key.c_str(), versions, m.mediaIndex );
    Xml::Attributes media = Xml::FindFirst( block, "Media" );
    Xml::Attributes part = Xml::FindFirst( block, "Part" );
    m.ratingKey = Attr( video, "ratingKey" );
    m.title = WAttr( video, "title" );
    m.episodeOrder = ReadEpisodeOrder( video );
    if( Attr( video, "type" ) == "episode" )
    {
        m.episodeTitle = m.title;
        wchar_t buf[48];
        swprintf_s( buf, L"S%d E%d  ", IAttr( video, "parentIndex" ), IAttr( video, "index" ) );
        m.title = WAttr( video, "grandparentTitle" ) + L"  -  " + buf + m.title;
    }
    m.viewOffset = IAttr( video, "viewOffset" ) / 1000.0;
    m.partKey = Attr( part, "key" );
    m.partId = Attr( part, "id" );
    m.hasPreviews = Attr( part, "indexes" ).find( "sd" ) != std::string::npos;
    m.container = Attr( media, "container" );
    m.videoCodec = Attr( media, "videoCodec" );
    m.videoProfile = Attr( media, "videoProfile" );
    m.audioCodec = Attr( media, "audioCodec" );
    m.frameRate = Attr( media, "videoFrameRate" );
    m.width = IAttr( media, "width" );
    m.height = IAttr( media, "height" );
    m.bitrate = IAttr( media, "bitrate" );
    m.duration = atof( Attr( media, "duration" ).c_str() ) / 1000.0;
    if( m.episodeOrder.Numbered() )
    {
        if( m.duration <= 0 )
            m.duration = IAttr( video, "duration" ) / 1000.0;
        m.creditsStart = CreditsStart( xml, m.duration );
    }

    std::vector<Xml::Attributes> streams = Xml::FindElements( block, "Stream" );
    for( size_t i = 0; i < streams.size(); ++i )
    {
        Stream s;
        s.streamType = IAttr( streams[i], "streamType" );
        if( s.streamType != 2 && s.streamType != 3 )
            continue;
        s.id = IAttr( streams[i], "id" );
        s.index = Attr( streams[i], "index" ).empty() ? -1 : IAttr( streams[i], "index" );
        s.channels = IAttr( streams[i], "channels" );
        s.codec = Attr( streams[i], "codec" );
        s.key = Attr( streams[i], "key" );
        s.language = Attr( streams[i], "languageCode" );
        s.shortTitle = WAttr( streams[i], "displayTitle" );
        s.title = WAttr( streams[i], "extendedDisplayTitle" );
        if( s.title.empty() )
            s.title = WAttr( streams[i], "displayTitle" );
        s.selected = Attr( streams[i], "selected" ) == "1";
        m.streams.push_back( s );
    }

    if( m.partKey.empty() )
    {
        m.error = "This item has no playable file";
        return m;
    }
    Log::Write( "Media %s: %s %s/%s %dx%d %s, %u tracks", key.c_str(), m.container.c_str(), m.videoCodec.c_str(),
                m.audioCodec.c_str(), m.width, m.height, m.frameRate.c_str(), (unsigned)m.streams.size() );
    m.ok = true;
    return m;
}

Plex::Media Plex::Client::GetNextEpisode( const EpisodeOrder& current, int maxHeight )
{
    if( !current.Numbered() || !MetadataId( current.showKey ) )
        return Media();

    const std::string path = "/library/metadata/" + current.showKey + "/allLeaves";
    const int pageSize = 100;
    std::vector<EpisodeOrder> candidates;
    for( int start = 0; start < 5000; )
    {
        std::string xml;
        Result r = Fetch( path, xml, start, pageSize );
        if( !r.ok )
            return Media();
        const std::vector<Xml::Attributes> videos = Xml::FindElements( xml, "Video" );
        for( size_t i = 0; i < videos.size(); ++i )
        {
            EpisodeOrder order = ReadEpisodeOrder( videos[i] );
            if( order.Follows( current ) )
                candidates.push_back( order );
        }
        int total = IAttr( Xml::FindFirst( xml, "MediaContainer" ), "totalSize" );
        start += (int)videos.size();
        if( videos.empty() || ( total > 0 ? start >= total : (int)videos.size() < pageSize ) )
            break;
    }

    std::stable_sort( candidates.begin(), candidates.end() );
    for( size_t i = 0; i < candidates.size() && i < 4; ++i )
    {
        Media next = GetMedia( "/library/metadata/" + candidates[i].ratingKey, maxHeight );
        if( next.ok && next.ratingKey == candidates[i].ratingKey && next.episodeOrder.Follows( current ) )
            return next;
    }
    return Media();
}

bool Plex::Client::SelectStreams( const std::string& partId, int audioStreamId, int subtitleStreamId )
{
    char q[128];
    sprintf_s( q, "/library/parts/%s?allParts=1&audioStreamID=%d&subtitleStreamID=%d", partId.c_str(),
               audioStreamId, subtitleStreamId );
    Http::Response r = Http::Request( "PUT", m_base + q, Headers(), std::string(), 8000 );
    Log::Write( "Select streams audio %d subs %d -> %d", audioStreamId, subtitleStreamId, r.status );
    return r.status == 200;
}

void Plex::Client::Timeline( const std::string& ratingKey, const char* state, double seconds, double duration )
{
    char q[256];
    sprintf_s( q, "/:/timeline?ratingKey=%s&key=%%2Flibrary%%2Fmetadata%%2F%s&state=%s&time=%d&duration=%d",
               ratingKey.c_str(), ratingKey.c_str(), state, (int)( seconds * 1000 ), (int)( duration * 1000 ) );
    Http::Get( m_base + q, Headers(), 5000 );
}

void Plex::Client::SetWatched( const std::string& ratingKey, bool watched )
{
    std::string q = std::string( watched ? "/:/scrobble" : "/:/unscrobble" ) +
                    "?identifier=com.plexapp.plugins.library&key=" + ratingKey;
    Http::Get( m_base + q, Headers(), 5000 );
}

std::string Plex::Client::TranscodeUrl( const std::string& key, double offsetSeconds, int maxHeight, int maxKbps,
                                        const std::string& session, bool burnSubtitles, int mediaIndex ) const
{
    int width = maxHeight * 16 / 9;
    char buf[600];
    sprintf_s( buf, "/video/:/transcode/universal/start?path=%s&mediaIndex=%d&partIndex=0&offset=%d"
               "&fastSeek=1&directPlay=0&directStream=1&directStreamAudio=1&protocol=http"
               "&videoResolution=%dx%d&maxVideoBitrate=%d&videoQuality=100&session=%s&subtitles=%s",
               Http::Escape( key ).c_str(), mediaIndex, (int)offsetSeconds, width, maxHeight, maxKbps, session.c_str(),
               burnSubtitles ? "burn" : "none" );
    return m_base + buf;
}

std::string Plex::Client::TranscodeHeaders() const
{
    // What this client can decode: H.264 video, AAC/AC3 up to 5.1, in Matroska.
    return Headers() +
           "X-Plex-Client-Profile-Extra: add-transcode-target(type=videoProfile&context=streaming"
           "&protocol=http&container=mkv&videoCodec=h264&audioCodec=aac,ac3)"
           "+add-limitation(scope=videoAudioCodec&scopeName=*&type=upperBound&name=audio.channels&value=6)\r\n";
}

void Plex::Client::StopTranscode( const std::string& session )
{
    Http::Get( m_base + "/video/:/transcode/universal/stop?session=" + session, Headers(), 3000 );
}
