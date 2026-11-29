# TV episode autoplay and Up Next

Open Settings and set **Auto Play Next Episode** to On to advance automatically
between TV episodes. It is Off by default. With Auto Play off, the Up Next card
is still available for manual playback.

Up Next appears at a valid credits marker, or during the last ten seconds when
the server provides no usable marker. With Auto Play on, the countdown starts
at ten seconds or the remaining episode time, whichever is shorter. Pausing,
buffering, seeking or opening playback options suspends the countdown. Seeking
before the trigger hides the card and resets the countdown.

Press **A** to choose **Play Next**, or use **Down** to highlight
**Continue Watching** and press **A** to dismiss the card and watch to the end. **Up** returns
focus to Play Next. **Start** still toggles pause and Left/Right still seek.
A supported media remote's **OK** uses the same A action when remote support is
present. Stopping or leaving playback does not advance. At natural completion,
an already resolved next episode can start when Auto Play is on, including
after Continue Watching. With Auto Play off, playback returns to browsing.

The app follows the Plex server's season and episode numbers in the same show,
including across seasons. Unnumbered items and media the server reports as
unavailable are skipped. The lookup is bounded, so there may be no card for
very large libraries, unavailable metadata or an unusually long sequence of
unavailable episodes. The selected source is checked against metadata, so a
file that disappears later can still fail to start.

Plex credits markers depend on server analysis, library settings and account
capabilities. The app prefers valid final credits and falls back to the end of
the episode if markers are missing, malformed, or refer to a differently timed
version. This feature uses normal Plex timeline reporting and leaves watched
status to Plex. The next episode starts at the beginning with the current
playback quality choice and its own server-selected audio and subtitle tracks.

See the [Plex credits detection documentation](https://support.plex.tv/articles/credits-detection/)
for server-side availability.
