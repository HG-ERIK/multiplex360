#pragma once
#include <string>
#include <vector>
#include "FFPlayer.h"

// Subtitle text as it should be drawn: formatting tags removed, lines split on "\n".
std::wstring CleanSubtitle( const std::string& raw );

// Reads an .srt file. Non-UTF-8 files are read as Windows-1250 (Central European).
bool LoadSrt( const std::string& path, std::vector<SubtitleCue>& out );
// The same for .srt text already in memory (e.g. downloaded from the Plex server).
bool ParseSrt( std::string data, std::vector<SubtitleCue>& out );

class Font;
// Draws subtitle text centred, ending above y = bottom: wrapped to the screen width, black outline.
void DrawSubtitle( Font& font, const std::wstring& text, float bottom );
