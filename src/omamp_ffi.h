#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct OmampCore;
typedef void (*OmampNotifyFn)(void *ctx);

struct OmampTelemetry {
    bool playing;
    bool track_ended;
    uint64_t position_ms;
    float level_left;
    float level_right;
    float spectrum[32];
};

struct OmampCore *omamp_new(const char *db_path, bool enable_audio, bool enable_ipc);
void omamp_set_ipc_callback(struct OmampCore *ptr, OmampNotifyFn cb, void *ctx);
void omamp_free(struct OmampCore *ptr);
char *omamp_command(struct OmampCore *ptr, const char *cmd_json);
bool omamp_poll_telemetry(struct OmampCore *ptr, struct OmampTelemetry *out);
char *omamp_ipc_call(const char *cmd_json);
void omamp_string_free(char *s);

#ifdef __cplusplus
}
#endif
