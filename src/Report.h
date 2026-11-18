#pragma once
#include <string>
#include <vector>

// "Report a problem": a QR code that opens a pre-filled GitHub issue on the user's phone. Nothing is sent from the
// console; the user reviews the text and submits it with their own account.
namespace Report
{
    // Before Log::Open truncates the log: keeps the end of the previous run's log in memory.
    void CapturePrevious( const char* logPath );
    // The previous run ended in a crash or a hang (the Guard's line is in its log).
    bool PreviousCrashed();

    // The issue URL with the last log lines that fit, private details removed. previousRun: the log of the run
    // that crashed, else this run's log (read from logPath).
    std::string IssueUrl( bool previousRun, const char* logPath, const std::string& settings );

    // QR code modules (row by row, true = dark) for text; size 0 when it does not fit.
    void QrCode( const std::string& text, std::vector<bool>& modules, int& size );

    // A log line without addresses, server names, tokens or URLs (exposed for tests).
    std::string Scrub( const std::string& line );
}
