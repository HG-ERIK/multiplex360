#include <algorithm>
#include <assert.h>
#include <math.h>
#include "EpisodeMetadata.h"
#include "UpNextTimer.h"

static Plex::EpisodeOrder Episode( const char* xml )
{
    return EpisodeMetadata::ReadEpisodeOrder( Xml::FindFirst( xml, "Video" ) );
}

static void TestSequence()
{
    const Plex::EpisodeOrder current = Episode( "<Video type='episode' grandparentRatingKey='42' ratingKey='900' parentIndex='1' index='2'/>" );
    assert( current.Numbered() && !current.Follows( current ) );
    const Plex::EpisodeOrder later = Episode( "<Video type='episode' grandparentRatingKey='42' ratingKey='12' parentIndex='1' index='6'/>" );
    const Plex::EpisodeOrder season = Episode( "<Video type='episode' grandparentRatingKey='42' ratingKey='2' parentIndex='2' index='1'/>" );
    assert( later.Follows( current ) && season.Follows( current ) );
    assert( season.Follows( later ) && !later.Follows( season ) );
    std::vector<Plex::EpisodeOrder> choices;
    choices.push_back( season );
    choices.push_back( later );
    std::stable_sort( choices.begin(), choices.end() );
    assert( choices[0].ratingKey == "12" );
    assert( !Episode( "<Video type='episode' grandparentRatingKey='43' ratingKey='3' parentIndex='2' index='1'/>" ).Follows( current ) );
    assert( !Episode( "<Video type='episode' grandparentRatingKey='42' ratingKey='3' parentIndex='1' index='2'/>" ).Follows( current ) );
    assert( !Episode( "<Video type='movie' grandparentRatingKey='42' ratingKey='3' parentIndex='2' index='1'/>" ).Follows( current ) );
    assert( !Episode( "<Video type='episode' grandparentRatingKey='42' ratingKey='3' index='3'/>" ).Numbered() );
    assert( !Episode( "<Video type='episode' grandparentRatingKey='42' ratingKey='3' parentIndex='2broken' index='3'/>" ).Numbered() );
}

static void TestAvailability()
{
    assert( EpisodeMetadata::PartAvailable( Xml::FindFirst( "<Part key='/file' exists='1' accessible='1'/>", "Part" ) ) );
    assert( EpisodeMetadata::PartAvailable( Xml::FindFirst( "<Part key='/file'/>", "Part" ) ) );
    assert( !EpisodeMetadata::PartAvailable( Xml::FindFirst( "<Part key='/file' exists='0'/>", "Part" ) ) );
    assert( !EpisodeMetadata::PartAvailable( Xml::FindFirst( "<Part key='/file' accessible='false'/>", "Part" ) ) );
    assert( !EpisodeMetadata::PartAvailable( Xml::FindFirst( "<Part exists='1'/>", "Part" ) ) );
}

static void TestMarkers()
{
    const char* multiple =
        "<Marker type='intro' startTimeOffset='1000' endTimeOffset='6000'/>"
        "<Marker type='credits' startTimeOffset='70000' endTimeOffset='73000'/>"
        "<Marker type='credits' startTimeOffset='84000' endTimeOffset='88000' final='1'/>"
        "<Marker type='credits' startTimeOffset='90000' endTimeOffset='97000'/>";
    assert( EpisodeMetadata::CreditsStart( multiple, 100 ) == 84 );
    assert( EpisodeMetadata::CreditsStart( multiple, 75 ) == 70 );
    assert( EpisodeMetadata::CreditsStart( multiple, 68 ) < 0 );
    assert( EpisodeMetadata::CreditsStart( "", 100 ) < 0 );
    const char* malformed =
        "<Marker type='credits' startTimeOffset='broken' endTimeOffset='9000'/>"
        "<Marker type='credits' startTimeOffset='1e3' endTimeOffset='9000'/>"
        "<Marker type='credits' startTimeOffset='8000' endTimeOffset='7000'/>"
        "<Marker type='credits' startTimeOffset='8000' endTimeOffset='11000'/>"
        "<Marker type='credits' startTimeOffset='8000'/>";
    assert( EpisodeMetadata::CreditsStart( malformed, 10 ) < 0 );
}

static void TestCountdown()
{
    UpNextTimer timer;
    timer.Update( 69, 160, 70, true, true, 0 );
    assert( !timer.Visible() );
    timer.Update( 70, 160, 70, true, true, 1000 );
    assert( timer.Visible() && timer.Remaining() == 10 );
    timer.Update( 71, 160, 70, true, true, 2000 );
    assert( timer.Remaining() == 9 );
    timer.Update( 71, 160, 70, true, false, 10000 );
    timer.Update( 71, 160, 70, true, true, 11000 );
    assert( timer.Remaining() == 9 );
    timer.Update( 72, 160, 70, false, true, 17000 );
    timer.Update( 72, 160, 70, true, true, 18000 );
    assert( timer.Remaining() == 9 );
    timer.Update( 73, 160, 70, true, true, 23000 );
    assert( timer.Remaining() == 9 );
    timer.Rebase();
    timer.Update( 63, 160, 70, true, true, 24000 );
    assert( !timer.Visible() );
    timer.Update( 154, 160, 70, true, true, 25000 );
    assert( timer.Visible() && timer.Remaining() == 6 );
    for( unsigned i = 1; i <= 6; ++i )
        timer.Update( 154 + i, 160, 70, true, true, 25000 + i * 1000 );
    assert( timer.Remaining() == 0 && timer.ShouldAdvance( true, false ) );
    assert( !timer.ShouldAdvance( false, true ) );
    timer.ContinueWatching();
    timer.Update( 159, 160, 70, true, true, 32500 );
    assert( !timer.Visible() && !timer.ShouldAdvance( true, false ) );
    assert( timer.ShouldAdvance( true, true ) && !timer.ShouldAdvance( false, true ) );
    timer.Cancel();
    timer.Update( 159, 160, 70, true, true, 33000 );
    assert( !timer.Visible() && !timer.ShouldAdvance( true, true ) );

    timer.Reset();
    timer.Update( 89, 100, -1, true, true, 0xffffff00u );
    assert( !timer.Visible() && timer.ShouldAdvance( true, true ) );
    timer.Update( 90, 100, -1, true, true, 0xffffff80u );
    timer.Update( 90.25, 100, -1, true, true, 122 );
    assert( fabs( timer.Remaining() - 9.75 ) < 0.001 );
    timer.Reset();
    timer.Update( 99, 0, -1, true, true, 0 );
    assert( !timer.Visible() && !timer.ShouldAdvance( true, false ) );
}

int main()
{
    TestSequence();
    TestAvailability();
    TestMarkers();
    TestCountdown();
}
