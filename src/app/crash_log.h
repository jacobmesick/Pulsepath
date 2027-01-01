#pragma once

namespace pp::crashlog {
// Writes %APPDATA%\<app>\log.txt as the program starts, and the reason if it ever
// stops by itself. A crash also shows a message that says where the file is.
void start(bool quiet);           // quiet: no message box, for automated runs
void note(const char* fmt, ...);  // what is about to happen; the last line points at the culprit
}  // namespace pp::crashlog
