// GameState logger: forwards JSONL diagnostic records to the runtime diagnostics sink.

#ifndef LSS_GAME_STATE_LOGGER_H
#define LSS_GAME_STATE_LOGGER_H

namespace lss::game_state {

bool LoggerStart(const void* dll_instance);
bool LoggerStartAt(const char* diagnostics_directory_utf8);
void LoggerBeginRuntime();
void LoggerStop();

bool LoggerEnabled();
void LoggerSetTracingEnabled(bool enabled);
bool LoggerTracingEnabled();

void LoggerFlushClose(const char* final_line);
void LogLine(const char* line);
void LogDirect(const char* line);

unsigned LoggerNextSeq();
unsigned long LoggerNowMs();
void LoggerWallClock(char* out, unsigned out_size);   // "YYYY-MM-DD HH:MM:SS.mmm"

const char* LoggerPath();
const char* LoggerDirSource();
unsigned long LoggerDropped();

} // namespace lss::game_state

#endif // LSS_GAME_STATE_LOGGER_H
