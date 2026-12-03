#pragma once

// Render-thread state for one episode. Times are seconds on the full media timeline.
class UpNextTimer
{
public:
    UpNextTimer() { Reset(); }

    void Reset()
    {
        visible = dismissed = cancelled = running = false;
        remaining = lastPosition = 0;
        lastTick = 0;
    }

    void ContinueWatching() { dismissed = true; visible = false; }
    void Cancel() { cancelled = true; visible = false; }
    void Rebase() { running = false; }

    void Update( double position, double duration, double creditsStart,
                 bool ready, bool playing, unsigned tick )
    {
        if( dismissed || cancelled || !ready )
        {
            Rebase();
            return;
        }
        if( !( duration > 0 && position >= 0 ) )
        {
            visible = false;
            Rebase();
            return;
        }
        const double trigger = creditsStart > 0 && creditsStart < duration
                             ? creditsStart : ( duration > 10 ? duration - 10 : 0 );
        if( position < trigger )
        {
            visible = false;
            Rebase();
            return;
        }

        const double left = position < duration ? duration - position : 0;
        if( !visible )
        {
            visible = true;
            remaining = left < 10 ? left : 10;
        }
        else if( playing && running )
        {
            const double elapsed = ( tick - lastTick ) / 1000.0;
            const double progress = position - lastPosition;
            // An inactive interval or a discontinuous clock is not watched time.
            if( elapsed <= 2 && progress > 0 && progress <= elapsed + 0.5 )
            {
                remaining -= progress < elapsed ? progress : elapsed;
                if( remaining < 0 )
                    remaining = 0;
            }
        }
        if( playing && left < remaining )
            remaining = left;
        running = playing;
        lastTick = tick;
        lastPosition = position;
    }

    bool Visible() const { return visible; }
    bool ShouldAdvance( bool enabled, bool naturalEnd ) const
    {
        return enabled && !cancelled && ( naturalEnd || ( visible && remaining <= 0 ) );
    }
    double Remaining() const { return remaining; }

private:
    bool visible, dismissed, cancelled, running;
    double remaining, lastPosition;
    unsigned lastTick;
};
