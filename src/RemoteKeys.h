#pragma once

enum RemoteAction
{
    REMOTE_UP, REMOTE_DOWN, REMOTE_LEFT, REMOTE_RIGHT,
    REMOTE_SELECT, REMOTE_BACK, REMOTE_X, REMOTE_Y,
    REMOTE_STOP, REMOTE_PAUSE, REMOTE_PLAY,
    REMOTE_SEEK_BACK, REMOTE_SEEK_FORWARD, REMOTE_SKIP_BACK, REMOTE_SKIP_FORWARD,
    REMOTE_DISPLAY, REMOTE_DVD_MENU, REMOTE_INFO,
    REMOTE_ACTION_COUNT
};

inline unsigned RemoteBit( RemoteAction action ) { return 1u << action; }

class RemoteKeys
{
public:
    RemoteKeys() : held( 0 ), pressed( 0 ) {}

    void BeginFrame( unsigned now )
    {
        pressed = 0;
        // Recover from a missing release when the remote goes out of range.
        for( int i = 0; i < REMOTE_ACTION_COUNT; ++i )
            if( ( held & ( 1u << i ) ) && now - lastEvent[i] >= 900 )
                held &= ~( 1u << i );
    }

    void Update( RemoteAction action, bool down, bool up, bool repeat, unsigned now )
    {
        if( action == REMOTE_ACTION_COUNT )
            return;
        const unsigned bit = RemoteBit( action );
        if( up )
            held &= ~bit;
        else if( down || repeat )
        {
            if( down && !repeat && !( held & bit ) )
                pressed |= bit;
            // A repeat may refresh an existing hold but cannot start an action.
            if( !repeat || ( held & bit ) )
            {
                held |= bit;
                lastEvent[action] = now;
            }
        }
    }

    unsigned held, pressed;

private:
    unsigned lastEvent[REMOTE_ACTION_COUNT];
};
