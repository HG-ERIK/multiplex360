#pragma once
#include <stdlib.h>
#include "PlexApi.h"
#include "Xml.h"

namespace EpisodeMetadata
{
    inline std::string Attr( const Xml::Attributes& attributes, const char* key )
    {
        Xml::Attributes::const_iterator it = attributes.find( key );
        return it == attributes.end() ? std::string() : it->second;
    }

    inline bool MetadataId( const std::string& id )
    {
        return !id.empty() && id.find_first_not_of( "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz-_" )
                               == std::string::npos;
    }

    inline int EpisodeIndex( const Xml::Attributes& a, const char* key )
    {
        const std::string value = Attr( a, key );
        if( value.empty() || value.find_first_not_of( "0123456789" ) != std::string::npos || value.size() > 9 )
            return -1;
        return atoi( value.c_str() );
    }

    inline Plex::EpisodeOrder ReadEpisodeOrder( const Xml::Attributes& video )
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

    inline bool PartAvailable( const Xml::Attributes& part )
    {
        const std::string exists = Attr( part, "exists" );
        const std::string accessible = Attr( part, "accessible" );
        return !Attr( part, "key" ).empty() && exists != "0" && exists != "false" &&
               accessible != "0" && accessible != "false";
    }

    inline double MarkerSeconds( const Xml::Attributes& a, const char* key )
    {
        const std::string value = Attr( a, key );
        if( value.empty() || value.find_first_not_of( "0123456789" ) != std::string::npos )
            return -1;
        return atof( value.c_str() ) / 1000.0;
    }

    inline double CreditsStart( const std::string& xml, double duration )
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
}
