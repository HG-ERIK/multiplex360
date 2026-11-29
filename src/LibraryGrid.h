#pragma once

struct LibraryGrid
{
    int columns;
    int rows;
    float left, top, pitch, rowHeight, posterWidth, posterHeight;

    LibraryGrid( float x, float right, float y, float bottom, int requestedColumns, bool compactNormal = false )
        : columns( requestedColumns ), rows( 0 ), left( x ), top( y ), pitch( 0 ),
          rowHeight( 0 ), posterWidth( 0 ), posterHeight( 0 )
    {
        const float width = right - x;
        const float minPitch = 72.0f; // leaves room for artwork, its focus border and a gap
        while( columns > 1 && width / columns < minPitch )
            --columns;
        pitch = width / columns;
        posterWidth = pitch - 14.0f;
        if( posterWidth > 130.0f )
            posterWidth = 130.0f;
        if( posterWidth <= 0.0f || bottom <= top )
            return;

        float captionSpace = 63.0f;
        if( compactNormal && columns >= 5 )
        {
            // Fit another whole row in 4:3 while preserving captions and focus.
            // The focused subtitle ends 49 units below the poster.
            const int targetRows = columns == 7 ? 4 : 3;
            const float compactCaptionSpace = 54.0f;
            const float fittingWidth = ( ( bottom - top ) / targetRows - compactCaptionSpace ) / 1.5f;
            if( fittingWidth >= 48.0f )
            {
                captionSpace = compactCaptionSpace;
                if( posterWidth > fittingWidth )
                    posterWidth = (float)(int)fittingWidth;
            }
        }
        posterHeight = posterWidth * 1.5f;
        rowHeight = posterHeight + captionSpace;
        rows = (int)( ( bottom - top ) / rowHeight );
        left += ( pitch - posterWidth ) * 0.5f;
    }

    int ScrollFor( int selection, int count, int scroll ) const
    {
        const int selectedRow = selection / columns;
        const int lastRow = ( count - 1 ) / columns;
        const int maxScroll = lastRow >= rows ? lastRow - rows + 1 : 0;
        if( scroll > maxScroll ) scroll = maxScroll;
        if( scroll > selectedRow ) scroll = selectedRow;
        if( selectedRow >= scroll + rows ) scroll = selectedRow - rows + 1;
        return scroll;
    }
};
