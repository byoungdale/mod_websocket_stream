#ifndef MWS_STREAM_OVERRIDES_H
#define MWS_STREAM_OVERRIDES_H

#include <stdbool.h>
#include <stddef.h>

#include "audio_codec.h"
#include "playback_audio_buffer.h"
#include "resource_limits.h"
#include "source_audio_buffer.h"

#define MWS_DEFAULT_SAMPLE_RATE 16000
#define MWS_DEFAULT_G711_SAMPLE_RATE 8000
#define MWS_MINIMUM_SAMPLE_RATE 8000
#define MWS_MAXIMUM_SAMPLE_RATE 48000
#define MWS_DEFAULT_INBOUND_CHANNELS 1
#define MWS_MINIMUM_INBOUND_CHANNELS 1
#define MWS_MAXIMUM_INBOUND_CHANNELS 2
#define MWS_DEFAULT_RECONNECT_ATTEMPTS 5
#define MWS_MAXIMUM_RECONNECT_ATTEMPTS 100
#define MWS_DEFAULT_RECONNECT_DELAY_MS 1000
#define MWS_MINIMUM_RECONNECT_DELAY_MS 100
#define MWS_MAXIMUM_RECONNECT_DELAY_MS 30000
#define MWS_DEFAULT_CONNECT_TIMEOUT_MS 5000
#define MWS_MINIMUM_CONNECT_TIMEOUT_MS 100
#define MWS_MAXIMUM_CONNECT_TIMEOUT_MS 60000
#define MWS_DEFAULT_PING_INTERVAL_MS 0
#define MWS_MAXIMUM_PING_INTERVAL_MS 300000
#define MWS_DEFAULT_PONG_TIMEOUT_MS 10000
#define MWS_MINIMUM_PONG_TIMEOUT_MS 500
#define MWS_MAXIMUM_PONG_TIMEOUT_MS 60000
#define MWS_DEFAULT_STATISTICS_INTERVAL_MS 10000
#define MWS_MAXIMUM_STATISTICS_INTERVAL_MS 3600000
#define MWS_MAXIMUM_OPTION_PATH_BYTES 1024
#define MWS_MAXIMUM_ALLOWED_HOSTS_BYTES 4096
#define MWS_DEFAULT_PLAYBACK_BUFFER_MS 30000
#define MWS_MINIMUM_PLAYBACK_BUFFER_MS 200
#define MWS_MAXIMUM_PLAYBACK_BUFFER_MS 120000
#define MWS_DEFAULT_PLAYBACK_FLUSH_IDLE_MS 50
#define MWS_MAXIMUM_PLAYBACK_FLUSH_IDLE_MS 5000
#define MWS_DEFAULT_PLAYBACK_DUCK_DB (-12)
#define MWS_MINIMUM_PLAYBACK_DUCK_DB (-60)
#define MWS_MAXIMUM_PLAYBACK_DUCK_DB 0

#define MWS_STREAM_OPTION_VARIABLE_PREFIX "websocket_stream_"
#define MWS_STREAM_HEADER_VARIABLE_PREFIX "websocket_stream_header_"

typedef enum {
	MWS_CHANNEL_TO_WEBSOCKET_READ = 1,
	MWS_CHANNEL_TO_WEBSOCKET_WRITE,
	MWS_CHANNEL_TO_WEBSOCKET_MIXED,
	MWS_CHANNEL_TO_WEBSOCKET_STEREO,
	MWS_CHANNEL_TO_WEBSOCKET_NONE
} mws_channel_to_websocket_t;

typedef enum {
	MWS_WEBSOCKET_TO_CHANNEL_WRITE = 1,
	MWS_WEBSOCKET_TO_CHANNEL_READ,
	MWS_WEBSOCKET_TO_CHANNEL_NONE
} mws_websocket_to_channel_t;

typedef struct {
	int target_sample_rate;
	int outbound_sample_rate;
	int inbound_sample_rate;
	mws_audio_encoding_t encoding;
	int inbound_channels;
	bool sample_rate_overridden;
	bool encoding_overridden;
	mws_channel_to_websocket_t channel_to_websocket;
	mws_websocket_to_channel_t websocket_to_channel;
	int reconnect_attempts;
	int reconnect_delay_ms;
	int connect_timeout_ms;
	bool tcp_keepalive_enabled;
	int ping_interval_ms;
	int pong_timeout_ms;
	int statistics_interval_ms;
	bool api_commands_enabled;
	bool forward_dtmf;
	char tls_ca_file[MWS_MAXIMUM_OPTION_PATH_BYTES];
	char tls_ca_path[MWS_MAXIMUM_OPTION_PATH_BYTES];
	char tls_client_cert[MWS_MAXIMUM_OPTION_PATH_BYTES];
	char tls_client_key[MWS_MAXIMUM_OPTION_PATH_BYTES];
	char proxy[MWS_MAXIMUM_OPTION_PATH_BYTES];
	bool proxy_configured;
	int playback_buffer_ms;
	mws_playback_overflow_policy_t playback_overflow_policy;
	int playback_flush_idle_ms;
	mws_playback_mix_mode_t websocket_to_channel_mode;
	int playback_duck_db;
	bool redact_url_query;
	bool require_tls;
} mws_stream_options_t;

typedef struct {
	bool api_commands_enabled;
	bool require_tls;
	bool redact_url_query;
	bool restrict_proxy_override;
} mws_global_override_policy_t;

typedef enum {
	MWS_OVERRIDE_OK = 0,
	MWS_OVERRIDE_HEADER,
	MWS_OVERRIDE_UNKNOWN_KEY,
	MWS_OVERRIDE_INVALID_VALUE
} mws_override_result_t;

const char *const *mws_stream_override_option_names(size_t *count_out);
bool mws_is_stream_header_override_name(const char *name);
bool mws_option_string_is_valid(const char *value, size_t max_bytes);
bool mws_validate_stream_url(
		const char *url,
		char *error_out,
		size_t error_capacity);
bool mws_allowed_hosts_is_valid(const char *allowed_hosts);
bool mws_host_matches_allowed_hosts(
		const char *host,
		const char *allowed_hosts);
bool mws_validate_stream_url_policy(
		const char *url,
		bool require_tls,
		const char *allowed_hosts,
		char *error_out,
		size_t error_capacity);
bool mws_redact_url_for_display(
		const char *url,
		char *out,
		size_t out_capacity);
mws_override_result_t mws_apply_stream_option_override(
		mws_stream_options_t *options,
		bool global_api_commands_enabled,
		const char *name,
		const char *value,
		char *error_out,
		size_t error_capacity);
mws_override_result_t mws_apply_stream_option_override_with_policy(
		mws_stream_options_t *options,
		const mws_global_override_policy_t *policy,
		const char *name,
		const char *value,
		char *error_out,
		size_t error_capacity);
void mws_resolve_stream_audio_rates(
		mws_stream_options_t *options,
		bool global_sample_rate_configured);

#endif
