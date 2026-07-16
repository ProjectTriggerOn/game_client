#pragma once
// File-only diagnostic logger for client-side prediction (corrections, jump
// timing, state mismatch). Configured by [debug] in config.toml; no-op when
// disabled. Main thread only.

#include <string>

void DebugLog_Initialize();
void DebugLog_Finalize();

// Root of the log tree ([log].root), above the per-run timestamp dir.
// CWD-relative in Debug, exe-relative in Release so a wrong CWD can't scatter
// logs. The UI layer puts ultralight.log here too.
std::string DebugLog_LogsRoot();

bool  DebugLog_IsEnabled();
float DebugLog_GetErrorThreshold();
bool  DebugLog_LogEveryCorrection();
bool  DebugLog_LogJumpEvents();
bool  DebugLog_LogSoftModeState();
int   DebugLog_GetSoftStateIntervalTicks();

// printf-style; line is prefixed with "[HH:MM:SS.mmm][TAG] " and flushed.
// No-op when disabled, so callers may invoke unconditionally.
void DebugLog_Printf(const char* tag, const char* fmt, ...);
