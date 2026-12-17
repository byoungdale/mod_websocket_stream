#include "mws_internal.h"

switch_xml_config_enum_item_t mws_channel_to_websocket_options[] = {
	{"read", MWS_CHANNEL_TO_WEBSOCKET_READ},
	{"write", MWS_CHANNEL_TO_WEBSOCKET_WRITE},
	{"mixed", MWS_CHANNEL_TO_WEBSOCKET_MIXED},
	{"stereo", MWS_CHANNEL_TO_WEBSOCKET_STEREO},
	{"none", MWS_CHANNEL_TO_WEBSOCKET_NONE},
	{NULL, 0}
};

switch_xml_config_enum_item_t mws_websocket_to_channel_options[] = {
	{"write", MWS_WEBSOCKET_TO_CHANNEL_WRITE},
	{"read", MWS_WEBSOCKET_TO_CHANNEL_READ},
	{"none", MWS_WEBSOCKET_TO_CHANNEL_NONE},
	{NULL, 0}
};

switch_xml_config_enum_item_t mws_playback_overflow_policy_options[] = {
	{"drop_oldest", MWS_PLAYBACK_OVERFLOW_DROP_OLDEST},
	{"drop_newest", MWS_PLAYBACK_OVERFLOW_DROP_NEWEST},
	{NULL, 0}
};

switch_xml_config_enum_item_t mws_playback_mix_mode_options[] = {
	{"mix", MWS_PLAYBACK_MIX_MODE_MIX},
	{"replace", MWS_PLAYBACK_MIX_MODE_REPLACE},
	{"duck", MWS_PLAYBACK_MIX_MODE_DUCK},
	{NULL, 0}
};

switch_xml_config_enum_item_t mws_audio_encoding_options[] = {
	{"l16", MWS_AUDIO_ENCODING_L16},
	{"s16le", MWS_AUDIO_ENCODING_L16},
	{"mulaw", MWS_AUDIO_ENCODING_MULAW},
	{"pcmu", MWS_AUDIO_ENCODING_MULAW},
	{"alaw", MWS_AUDIO_ENCODING_ALAW},
	{"pcma", MWS_AUDIO_ENCODING_ALAW},
	{NULL, 0}
};

static switch_xml_config_int_options_t target_sample_rate_options = {
	SWITCH_TRUE,
	MWS_MINIMUM_SAMPLE_RATE,
	SWITCH_TRUE,
	MWS_MAXIMUM_SAMPLE_RATE
};

static switch_xml_config_int_options_t playback_buffer_ms_options = {
	SWITCH_TRUE,
	MWS_MINIMUM_PLAYBACK_BUFFER_MS,
	SWITCH_TRUE,
	MWS_MAXIMUM_PLAYBACK_BUFFER_MS
};

static switch_xml_config_int_options_t playback_flush_idle_ms_options = {
	SWITCH_TRUE,
	0,
	SWITCH_TRUE,
	MWS_MAXIMUM_PLAYBACK_FLUSH_IDLE_MS
};

static switch_xml_config_int_options_t playback_duck_db_options = {
	SWITCH_TRUE,
	MWS_MINIMUM_PLAYBACK_DUCK_DB,
	SWITCH_TRUE,
	MWS_MAXIMUM_PLAYBACK_DUCK_DB
};

static switch_xml_config_int_options_t split_sample_rate_options = {
	SWITCH_TRUE,
	0,
	SWITCH_TRUE,
	MWS_MAXIMUM_SAMPLE_RATE
};

static switch_xml_config_int_options_t inbound_channels_options = {
	SWITCH_TRUE,
	MWS_MINIMUM_INBOUND_CHANNELS,
	SWITCH_TRUE,
	MWS_MAXIMUM_INBOUND_CHANNELS
};

static switch_xml_config_int_options_t statistics_interval_options = {
	SWITCH_TRUE,
	0,
	SWITCH_TRUE,
	MWS_MAXIMUM_STATISTICS_INTERVAL_MS
};

static switch_xml_config_int_options_t reconnect_attempt_options = {
	SWITCH_TRUE,
	0,
	SWITCH_TRUE,
	MWS_MAXIMUM_RECONNECT_ATTEMPTS
};

static switch_xml_config_int_options_t reconnect_delay_options = {
	SWITCH_TRUE,
	MWS_MINIMUM_RECONNECT_DELAY_MS,
	SWITCH_TRUE,
	MWS_MAXIMUM_RECONNECT_DELAY_MS
};

static switch_xml_config_int_options_t connect_timeout_options = {
	SWITCH_TRUE,
	MWS_MINIMUM_CONNECT_TIMEOUT_MS,
	SWITCH_TRUE,
	MWS_MAXIMUM_CONNECT_TIMEOUT_MS
};

static switch_xml_config_int_options_t ping_interval_options = {
	SWITCH_TRUE,
	0,
	SWITCH_TRUE,
	MWS_MAXIMUM_PING_INTERVAL_MS
};

static switch_xml_config_int_options_t pong_timeout_options = {
	SWITCH_TRUE,
	MWS_MINIMUM_PONG_TIMEOUT_MS,
	SWITCH_TRUE,
	MWS_MAXIMUM_PONG_TIMEOUT_MS
};

static switch_xml_config_int_options_t transport_worker_options = {
	SWITCH_TRUE,
	0,
	SWITCH_TRUE,
	MWS_HARD_MAXIMUM_TRANSPORT_WORKERS
};

static switch_xml_config_int_options_t api_command_worker_options = {
	SWITCH_TRUE,
	MWS_MINIMUM_API_COMMAND_WORKERS,
	SWITCH_TRUE,
	MWS_HARD_MAXIMUM_API_COMMAND_WORKERS
};

static switch_xml_config_string_options_t option_path_string_options = {
	NULL,
	MWS_MAXIMUM_OPTION_PATH_BYTES,
	NULL
};

static switch_xml_config_string_options_t allowed_hosts_string_options = {
	NULL,
	MWS_MAXIMUM_ALLOWED_HOSTS_BYTES,
	NULL
};

#define MWS_LIMIT_OPTIONS(name, minimum, maximum) \
	static switch_xml_config_int_options_t name = { \
		SWITCH_TRUE, minimum, SWITCH_TRUE, maximum \
	}

MWS_LIMIT_OPTIONS(maximum_streams_options, 1, MWS_HARD_MAXIMUM_STREAMS);
MWS_LIMIT_OPTIONS(
		maximum_streams_per_channel_options,
		1,
		MWS_HARD_MAXIMUM_STREAMS_PER_CHANNEL);
MWS_LIMIT_OPTIONS(
		maximum_http_headers_options,
		1,
		MWS_HARD_MAXIMUM_HTTP_HEADERS);
MWS_LIMIT_OPTIONS(
		maximum_http_header_bytes_options,
		1,
		MWS_HARD_MAXIMUM_HTTP_HEADER_BYTES);
MWS_LIMIT_OPTIONS(
		maximum_start_variables_options,
		1,
		MWS_HARD_MAXIMUM_START_VARIABLES);
MWS_LIMIT_OPTIONS(
		maximum_start_variable_bytes_options,
		1,
		MWS_HARD_MAXIMUM_START_VARIABLE_BYTES);
MWS_LIMIT_OPTIONS(
		maximum_start_message_bytes_options,
		1,
		MWS_HARD_MAXIMUM_START_MESSAGE_BYTES);
MWS_LIMIT_OPTIONS(
		maximum_api_response_bytes_options,
		MWS_MINIMUM_API_RESPONSE_BYTES,
		MWS_HARD_MAXIMUM_API_RESPONSE_BYTES);

#undef MWS_LIMIT_OPTIONS

static switch_xml_config_item_t config_instructions[] = {
	SWITCH_CONFIG_ITEM(
			"sample-rate",
			SWITCH_CONFIG_INT,
			CONFIG_RELOADABLE,
			&mws_globals.config.target_sample_rate,
			(void *) MWS_DEFAULT_SAMPLE_RATE,
			&target_sample_rate_options,
			"<integer-hz>",
			"WebSocket PCM sample rate in Hz; accepts any integer from "
			"8000 through 48000 (default: 16000, or 8000 for G.711)."),
	SWITCH_CONFIG_ITEM(
			"outbound-sample-rate",
			SWITCH_CONFIG_INT,
			CONFIG_RELOADABLE,
			&mws_globals.config.outbound_sample_rate,
			(void *) 0,
			&split_sample_rate_options,
			"<integer-hz>",
			"Optional outbound (channel-to-WebSocket) sample rate in Hz "
			"(8000 through 48000); 0 inherits sample-rate (default: 0)."),
	SWITCH_CONFIG_ITEM(
			"inbound-sample-rate",
			SWITCH_CONFIG_INT,
			CONFIG_RELOADABLE,
			&mws_globals.config.inbound_sample_rate,
			(void *) 0,
			&split_sample_rate_options,
			"<integer-hz>",
			"Optional inbound (WebSocket-to-channel) sample rate in Hz "
			"(8000 through 48000); 0 inherits sample-rate (default: 0)."),
	SWITCH_CONFIG_ITEM(
			"encoding",
			SWITCH_CONFIG_ENUM,
			CONFIG_RELOADABLE,
			&mws_globals.config.encoding,
			(void *) MWS_AUDIO_ENCODING_L16,
			&mws_audio_encoding_options,
			"l16|mulaw|alaw",
			"WebSocket wire audio encoding: l16 (s16le), mulaw (PCMU), or "
			"alaw (PCMA) (default: l16)."),
	SWITCH_CONFIG_ITEM(
			"inbound-channels",
			SWITCH_CONFIG_INT,
			CONFIG_RELOADABLE,
			&mws_globals.config.inbound_channels,
			(void *) MWS_DEFAULT_INBOUND_CHANNELS,
			&inbound_channels_options,
			"1|2",
			"Inbound WebSocket audio channel count: 1 (mono) or 2 (stereo) "
			"(default: 1)."),
	SWITCH_CONFIG_ITEM(
			"channel-to-websocket",
			SWITCH_CONFIG_ENUM,
			CONFIG_RELOADABLE,
			&mws_globals.config.channel_to_websocket,
			(void *) MWS_CHANNEL_TO_WEBSOCKET_READ,
			&mws_channel_to_websocket_options,
			"read|write|mixed|stereo|none",
			"Audio FreeSWITCH sends to the WebSocket: read, write, read/write "
			"mixed into mono, two-channel PCM with read on the left and "
			"write on the right, or none (default: read)."),
	SWITCH_CONFIG_ITEM(
			"websocket-to-channel",
			SWITCH_CONFIG_ENUM,
			CONFIG_RELOADABLE,
			&mws_globals.config.websocket_to_channel,
			(void *) MWS_WEBSOCKET_TO_CHANNEL_WRITE,
			&mws_websocket_to_channel_options,
			"write|read|none",
			"Where WebSocket audio enters the attached channel: write sends it "
			"toward the remote side, read treats it as audio arriving from the "
			"remote side, or none (default: write)."),
	SWITCH_CONFIG_ITEM(
			"playback-buffer-ms",
			SWITCH_CONFIG_INT,
			CONFIG_RELOADABLE,
			&mws_globals.config.playback_buffer_ms,
			(void *) MWS_DEFAULT_PLAYBACK_BUFFER_MS,
			&playback_buffer_ms_options,
			"<integer-milliseconds>",
			"Maximum inbound playback source buffer duration in milliseconds, "
			"allocated dynamically in 16 KB chunks (200 through 120000; "
			"default: 30000)."),
	SWITCH_CONFIG_ITEM(
			"playback-overflow-policy",
			SWITCH_CONFIG_ENUM,
			CONFIG_RELOADABLE,
			&mws_globals.config.playback_overflow_policy,
			(void *) MWS_PLAYBACK_OVERFLOW_DROP_OLDEST,
			&mws_playback_overflow_policy_options,
			"drop_oldest|drop_newest",
			"Overflow behavior when inbound playback audio exceeds "
			"playback-buffer-ms (default: drop_oldest)."),
	SWITCH_CONFIG_ITEM(
			"playback-flush-idle-ms",
			SWITCH_CONFIG_INT,
			CONFIG_RELOADABLE,
			&mws_globals.config.playback_flush_idle_ms,
			(void *) MWS_DEFAULT_PLAYBACK_FLUSH_IDLE_MS,
			&playback_flush_idle_ms_options,
			"<integer-milliseconds>",
			"Flush short buffered playback utterances (< 60 ms) after this "
			"many milliseconds without inbound audio; 0 disables idle flush "
			"(default: 50)."),
	SWITCH_CONFIG_ITEM(
			"websocket-to-channel-mode",
			SWITCH_CONFIG_ENUM,
			CONFIG_RELOADABLE,
			&mws_globals.config.websocket_to_channel_mode,
			(void *) MWS_PLAYBACK_MIX_MODE_MIX,
			&mws_playback_mix_mode_options,
			"mix|replace|duck",
			"How inbound WebSocket audio combines with existing channel audio "
			"(default: mix)."),
	SWITCH_CONFIG_ITEM(
			"playback-duck-db",
			SWITCH_CONFIG_INT,
			CONFIG_RELOADABLE,
			&mws_globals.config.playback_duck_db,
			(void *) (intptr_t) MWS_DEFAULT_PLAYBACK_DUCK_DB,
			&playback_duck_db_options,
			"<integer-db>",
			"Attenuation in dB (-60 through 0) applied to existing channel "
			"audio when websocket-to-channel-mode is duck (default: -12)."),
	SWITCH_CONFIG_ITEM(
			"reconnect-attempts",
			SWITCH_CONFIG_INT,
			CONFIG_RELOADABLE,
			&mws_globals.config.reconnect_attempts,
			(void *) MWS_DEFAULT_RECONNECT_ATTEMPTS,
			&reconnect_attempt_options,
			"<integer-attempts>",
			"Maximum reconnection attempts after an unexpected transport "
			"failure; 0 disables reconnection (default: 5)."),
	SWITCH_CONFIG_ITEM(
			"reconnect-delay-ms",
			SWITCH_CONFIG_INT,
			CONFIG_RELOADABLE,
			&mws_globals.config.reconnect_delay_ms,
			(void *) MWS_DEFAULT_RECONNECT_DELAY_MS,
			&reconnect_delay_options,
			"<integer-milliseconds>",
			"Initial reconnection delay; each consecutive retry doubles the "
			"delay up to 30000 milliseconds (default: 1000)."),
	SWITCH_CONFIG_ITEM(
			"connect-timeout-ms",
			SWITCH_CONFIG_INT,
			CONFIG_RELOADABLE,
			&mws_globals.config.connect_timeout_ms,
			(void *) MWS_DEFAULT_CONNECT_TIMEOUT_MS,
			&connect_timeout_options,
			"<integer-milliseconds>",
			"WebSocket connection timeout in milliseconds, from 100 through "
			"60000 (default: 5000)."),
	SWITCH_CONFIG_ITEM(
			"tcp-keepalive",
			SWITCH_CONFIG_BOOL,
			CONFIG_RELOADABLE,
			&mws_globals.config.tcp_keepalive_enabled,
			(void *) SWITCH_TRUE,
			NULL,
			"true|false",
			"Enable OS TCP keepalive probes on WebSocket connections "
			"(default: true)."),
	SWITCH_CONFIG_ITEM(
			"ping-interval-ms",
			SWITCH_CONFIG_INT,
			CONFIG_RELOADABLE,
			&mws_globals.config.ping_interval_ms,
			(void *) MWS_DEFAULT_PING_INTERVAL_MS,
			&ping_interval_options,
			"<integer-milliseconds>",
			"Send WebSocket PING frames after this many milliseconds without "
			"inbound activity; 0 disables PING frames (default: 0)."),
	SWITCH_CONFIG_ITEM(
			"pong-timeout-ms",
			SWITCH_CONFIG_INT,
			CONFIG_RELOADABLE,
			&mws_globals.config.pong_timeout_ms,
			(void *) MWS_DEFAULT_PONG_TIMEOUT_MS,
			&pong_timeout_options,
			"<integer-milliseconds>",
			"Fail a WebSocket connection if no PONG or inbound frame arrives "
			"within this many milliseconds after a PING, from 500 through "
			"60000 (default: 10000)."),
	SWITCH_CONFIG_ITEM(
			"statistics-interval-ms",
			SWITCH_CONFIG_INT,
			CONFIG_RELOADABLE,
			&mws_globals.config.statistics_interval_ms,
			(void *) MWS_DEFAULT_STATISTICS_INTERVAL_MS,
			&statistics_interval_options,
			"<integer-milliseconds>",
			"Interval for per-stream statistics events; 0 disables them "
			"(default: 10000)."),
	SWITCH_CONFIG_ITEM(
			"transport-workers",
			SWITCH_CONFIG_INT,
			0,
			&mws_globals.config.configured_transport_workers,
			(void *) 0,
			&transport_worker_options,
			"<integer-workers>",
			"Transport worker threads. 0 selects half the detected CPUs, "
			"capped at 8. This setting requires a module reload (default: 0)."),
	SWITCH_CONFIG_ITEM(
			"api-command-workers",
			SWITCH_CONFIG_INT,
			0,
			&mws_globals.config.configured_api_command_workers,
			(void *) MWS_DEFAULT_API_COMMAND_WORKERS,
			&api_command_worker_options,
			"<integer-workers>",
			"FreeSWITCH API command worker threads (1 through 16). "
			"This setting requires a module reload (default: 2)."),
	SWITCH_CONFIG_ITEM(
			"maximum-streams",
			SWITCH_CONFIG_INT,
			CONFIG_RELOADABLE,
			&mws_globals.config.maximum_streams,
			(void *) MWS_DEFAULT_MAXIMUM_STREAMS,
			&maximum_streams_options,
			"<integer-streams>",
			"Maximum streams across FreeSWITCH (default: 256)."),
	SWITCH_CONFIG_ITEM(
			"maximum-streams-per-channel",
			SWITCH_CONFIG_INT,
			CONFIG_RELOADABLE,
			&mws_globals.config.maximum_streams_per_channel,
			(void *) MWS_DEFAULT_MAXIMUM_STREAMS_PER_CHANNEL,
			&maximum_streams_per_channel_options,
			"<integer-streams>",
			"Maximum streams on one channel (default: 16)."),
	SWITCH_CONFIG_ITEM(
			"maximum-http-headers",
			SWITCH_CONFIG_INT,
			CONFIG_RELOADABLE,
			&mws_globals.config.maximum_http_headers,
			(void *) MWS_DEFAULT_MAXIMUM_HTTP_HEADERS,
			&maximum_http_headers_options,
			"<integer-headers>",
			"Maximum HTTP headers on a WebSocket request (default: 64)."),
	SWITCH_CONFIG_ITEM(
			"maximum-http-header-bytes",
			SWITCH_CONFIG_INT,
			CONFIG_RELOADABLE,
			&mws_globals.config.maximum_http_header_bytes,
			(void *) MWS_DEFAULT_MAXIMUM_HTTP_HEADER_BYTES,
			&maximum_http_header_bytes_options,
			"<integer-bytes>",
			"Maximum bytes across WebSocket request headers (default: 32768)."),
	SWITCH_CONFIG_ITEM(
			"maximum-start-variables",
			SWITCH_CONFIG_INT,
			CONFIG_RELOADABLE,
			&mws_globals.config.maximum_start_variables,
			(void *) MWS_DEFAULT_MAXIMUM_START_VARIABLES,
			&maximum_start_variables_options,
			"<integer-variables>",
			"Maximum channel variables in the start message (default: 256)."),
	SWITCH_CONFIG_ITEM(
			"maximum-start-variable-bytes",
			SWITCH_CONFIG_INT,
			CONFIG_RELOADABLE,
			&mws_globals.config.maximum_start_variable_bytes,
			(void *) MWS_DEFAULT_MAXIMUM_START_VARIABLE_BYTES,
			&maximum_start_variable_bytes_options,
			"<integer-bytes>",
			"Maximum bytes across start-message variables (default: 32768)."),
	SWITCH_CONFIG_ITEM(
			"maximum-start-message-bytes",
			SWITCH_CONFIG_INT,
			CONFIG_RELOADABLE,
			&mws_globals.config.maximum_start_message_bytes,
			(void *) MWS_DEFAULT_MAXIMUM_START_MESSAGE_BYTES,
			&maximum_start_message_bytes_options,
			"<integer-bytes>",
			"Maximum start-message size (default: 65536)."),
	SWITCH_CONFIG_ITEM(
			"maximum-api-response-bytes",
			SWITCH_CONFIG_INT,
			CONFIG_RELOADABLE,
			&mws_globals.config.maximum_api_response_bytes,
			(void *) MWS_DEFAULT_MAXIMUM_API_RESPONSE_BYTES,
			&maximum_api_response_bytes_options,
			"<integer-bytes>",
			"Maximum API response returned over WebSocket (default: 65536)."),
	SWITCH_CONFIG_ITEM(
			"api-commands",
			SWITCH_CONFIG_BOOL,
			CONFIG_RELOADABLE,
			&mws_globals.config.api_commands_enabled,
			(void *) SWITCH_TRUE,
			NULL,
			"true|false",
			"Execute plain-text WebSocket messages as FreeSWITCH API "
			"commands. JSON messages and clear are accepted either way "
			"(default: true)."),
	SWITCH_CONFIG_ITEM(
			"forward-dtmf",
			SWITCH_CONFIG_BOOL,
			CONFIG_RELOADABLE,
			&mws_globals.config.forward_dtmf,
			(void *) SWITCH_FALSE,
			NULL,
			"true|false",
			"Forward received caller DTMF digits as JSON events over the "
			"WebSocket (default: false)."),
	SWITCH_CONFIG_ITEM(
			"tls-ca-file",
			SWITCH_CONFIG_STRING,
			CONFIG_RELOADABLE,
			mws_globals.config.tls_ca_file,
			"",
			&option_path_string_options,
			"<path>",
			"Custom CA certificate bundle file for wss:// connections "
			"(CURLOPT_CAINFO)."),
	SWITCH_CONFIG_ITEM(
			"tls-ca-path",
			SWITCH_CONFIG_STRING,
			CONFIG_RELOADABLE,
			mws_globals.config.tls_ca_path,
			"",
			&option_path_string_options,
			"<directory>",
			"Custom CA certificate directory for wss:// connections "
			"(CURLOPT_CAPATH)."),
	SWITCH_CONFIG_ITEM(
			"tls-client-cert",
			SWITCH_CONFIG_STRING,
			CONFIG_RELOADABLE,
			mws_globals.config.tls_client_cert,
			"",
			&option_path_string_options,
			"<path>",
			"Client TLS certificate file for mTLS wss:// connections "
			"(CURLOPT_SSLCERT)."),
	SWITCH_CONFIG_ITEM(
			"tls-client-key",
			SWITCH_CONFIG_STRING,
			CONFIG_RELOADABLE,
			mws_globals.config.tls_client_key,
			"",
			&option_path_string_options,
			"<path>",
			"Client TLS private key file for mTLS wss:// connections "
			"(CURLOPT_SSLKEY)."),
	SWITCH_CONFIG_ITEM(
			"proxy",
			SWITCH_CONFIG_STRING,
			CONFIG_RELOADABLE,
			mws_globals.config.proxy,
			"",
			&option_path_string_options,
			"<url|none|>",
			"Explicit outbound proxy URL (CURLOPT_PROXY). Set to empty or "
			"'none' to disable environment proxy inheritance."),
	SWITCH_CONFIG_ITEM(
			"redact-url-query",
			SWITCH_CONFIG_BOOL,
			CONFIG_RELOADABLE,
			&mws_globals.config.redact_url_query,
			(void *) SWITCH_FALSE,
			NULL,
			"true|false",
			"Strip URL query strings, fragments, and userinfo from logs, "
			"status output, and error events (default: false)."),
	SWITCH_CONFIG_ITEM(
			"require-tls",
			SWITCH_CONFIG_BOOL,
			CONFIG_RELOADABLE,
			&mws_globals.config.require_tls,
			(void *) SWITCH_FALSE,
			NULL,
			"true|false",
			"Require wss:// TLS WebSocket URLs and restrict libcurl "
			"protocols to wss only (default: false)."),
	SWITCH_CONFIG_ITEM(
			"allowed-hosts",
			SWITCH_CONFIG_STRING,
			CONFIG_RELOADABLE,
			mws_globals.config.allowed_hosts,
			"",
			&allowed_hosts_string_options,
			"<host|*.domain|ip|cidr,...>",
			"Optional comma-separated allowlist of permitted WebSocket "
			"hosts, wildcard subdomains, IP literals, or CIDRs. Empty allows "
			"all hosts (default: empty)."),
	SWITCH_CONFIG_ITEM_END()
};

static void snapshot_config_locked(mws_config_t *snapshot)
{
	*snapshot = mws_globals.config;
}

static void restore_config_locked(const mws_config_t *snapshot)
{
	mws_globals.config = *snapshot;
}

static switch_bool_t configured_limit_range(
		const char *name,
		long *minimum,
		long *maximum)
{
	*minimum = 1;
	if (!strcasecmp(name, "maximum-streams")) {
		*maximum = MWS_HARD_MAXIMUM_STREAMS;
	} else if (!strcasecmp(name, "maximum-streams-per-channel")) {
		*maximum = MWS_HARD_MAXIMUM_STREAMS_PER_CHANNEL;
	} else if (!strcasecmp(name, "maximum-http-headers")) {
		*maximum = MWS_HARD_MAXIMUM_HTTP_HEADERS;
	} else if (!strcasecmp(name, "maximum-http-header-bytes")) {
		*maximum = MWS_HARD_MAXIMUM_HTTP_HEADER_BYTES;
	} else if (!strcasecmp(name, "maximum-start-variables")) {
		*maximum = MWS_HARD_MAXIMUM_START_VARIABLES;
	} else if (!strcasecmp(name, "maximum-start-variable-bytes")) {
		*maximum = MWS_HARD_MAXIMUM_START_VARIABLE_BYTES;
	} else if (!strcasecmp(name, "maximum-start-message-bytes")) {
		*maximum = MWS_HARD_MAXIMUM_START_MESSAGE_BYTES;
	} else if (!strcasecmp(name, "maximum-api-response-bytes")) {
		*minimum = MWS_MINIMUM_API_RESPONSE_BYTES;
		*maximum = MWS_HARD_MAXIMUM_API_RESPONSE_BYTES;
	} else {
		return SWITCH_FALSE;
	}

	return SWITCH_TRUE;
}

static switch_status_t validate_configured_limits(
		switch_xml_t configuration)
{
	switch_xml_t settings;
	switch_xml_t parameter;
	switch_status_t status = SWITCH_STATUS_SUCCESS;

	settings = switch_xml_child(configuration, "settings");
	if (settings) {
		for (parameter = switch_xml_child(settings, "param"); parameter;
				parameter = parameter->next) {
			const char *name = switch_xml_attr_soft(parameter, "name");
			const char *value = switch_xml_attr_soft(parameter, "value");
			char *end = NULL;
			long minimum;
			long maximum;
			long parsed;

			if (!configured_limit_range(name, &minimum, &maximum)) {
				continue;
			}
			errno = 0;
			parsed = strtol(value, &end, 10);
			if (errno || end == value || *end || parsed < minimum ||
					parsed > maximum) {
				switch_log_printf(
						SWITCH_CHANNEL_LOG,
						SWITCH_LOG_ERROR,
						"Invalid %s value '%s'; expected %ld through %ld\n",
						name,
						value,
						minimum,
						maximum);
				status = SWITCH_STATUS_FALSE;
				break;
			}
		}
	}

	return status;
}

switch_bool_t mws_is_channel_header_variable(const char *name)
{
	return name && !strncasecmp(
			name,
			MWS_CHANNEL_HEADER_VARIABLE_PREFIX,
			strlen(MWS_CHANNEL_HEADER_VARIABLE_PREFIX));
}

static switch_status_t set_http_header(
		mws_http_header_t **headers,
		const char *name,
		const char *value,
		uint32_t maximum_headers,
		switch_size_t maximum_header_bytes)
{
	switch (mws_http_headers_set_limited(
			headers,
			name,
			value,
			maximum_headers,
			MWS_MAXIMUM_HTTP_HEADER_NAME_BYTES,
			MWS_MAXIMUM_HTTP_HEADER_VALUE_BYTES,
			maximum_header_bytes)) {
	case MWS_HTTP_HEADER_SET_OK:
		return SWITCH_STATUS_SUCCESS;
	case MWS_HTTP_HEADER_SET_NO_MEMORY:
		return SWITCH_STATUS_MEMERR;
	case MWS_HTTP_HEADER_SET_LIMIT_EXCEEDED:
	case MWS_HTTP_HEADER_SET_INVALID:
	default:
		return SWITCH_STATUS_FALSE;
	}
}

static switch_status_t parse_configured_tls_and_proxy(
		switch_xml_t settings,
		mws_config_t *config)
{
	switch_xml_t parameter;

	config->proxy_configured = SWITCH_FALSE;
	if (!mws_option_string_is_valid(
				config->tls_ca_file, sizeof(config->tls_ca_file)) ||
			!mws_option_string_is_valid(
				config->tls_ca_path, sizeof(config->tls_ca_path)) ||
			!mws_option_string_is_valid(
				config->tls_client_cert, sizeof(config->tls_client_cert)) ||
			!mws_option_string_is_valid(
				config->tls_client_key, sizeof(config->tls_client_key)) ||
			!mws_option_string_is_valid(
				config->proxy, sizeof(config->proxy)) ||
			!mws_allowed_hosts_is_valid(config->allowed_hosts)) {
		return SWITCH_STATUS_FALSE;
	}
	{
		const char *cursor = config->allowed_hosts;

		while (*cursor == ' ' || *cursor == '\t') {
			cursor++;
		}
		if (*cursor == '\0') {
			config->allowed_hosts[0] = '\0';
		}
	}

	if (!settings) {
		return SWITCH_STATUS_SUCCESS;
	}

	for (parameter = switch_xml_child(settings, "param"); parameter;
			parameter = parameter->next) {
		const char *name = switch_xml_attr_soft(parameter, "name");
		const char *value = switch_xml_attr_soft(parameter, "value");

		if (!strcasecmp(name, "allowed-hosts")) {
			if (!mws_allowed_hosts_is_valid(value)) {
				switch_log_printf(
						SWITCH_CHANNEL_LOG,
						SWITCH_LOG_ERROR,
						"Invalid allowed-hosts configuration value\n");
				return SWITCH_STATUS_FALSE;
			}
		} else if (!strcasecmp(name, "tls-ca-file") ||
				!strcasecmp(name, "tls-ca-path") ||
				!strcasecmp(name, "tls-client-cert") ||
				!strcasecmp(name, "tls-client-key") ||
				!strcasecmp(name, "proxy")) {
			if (!mws_option_string_is_valid(
					value,
					MWS_MAXIMUM_OPTION_PATH_BYTES)) {
				switch_log_printf(
						SWITCH_CHANNEL_LOG,
						SWITCH_LOG_ERROR,
						"Invalid %s configuration value\n",
						name);
				return SWITCH_STATUS_FALSE;
			}
			if (!strcasecmp(name, "proxy")) {
				config->proxy_configured = SWITCH_TRUE;
				if (!*value || !strcasecmp(value, "none")) {
					config->proxy[0] = '\0';
				} else {
					switch_copy_string(
							config->proxy,
							value,
							sizeof(config->proxy));
				}
			}
		}
	}

	return SWITCH_STATUS_SUCCESS;
}

static switch_status_t parse_configured_headers(
		switch_xml_t configuration,
		mws_http_header_t **configured_headers,
		uint32_t maximum_headers,
		switch_size_t maximum_header_bytes)
{
	switch_xml_t headers;
	switch_xml_t header;
	mws_http_header_t *parsed_headers = NULL;
	switch_status_t status = SWITCH_STATUS_SUCCESS;

	for (headers = switch_xml_child(configuration, "headers"); headers;
			headers = headers->next) {
		for (header = switch_xml_child(headers, "header"); header;
				header = header->next) {
			const char *name = switch_xml_attr_soft(header, "name");
			const char *value = switch_xml_attr_soft(header, "value");

			status = set_http_header(
					&parsed_headers,
					name,
					value,
					maximum_headers,
					maximum_header_bytes);
			if (status != SWITCH_STATUS_SUCCESS) {
				switch_log_printf(
						SWITCH_CHANNEL_LOG,
						SWITCH_LOG_ERROR,
						"Invalid or unallocatable WebSocket HTTP header "
						"in configuration: name=%s\n",
						zstr(name) ? "(empty)" : name);
				goto done;
			}
		}
	}

	*configured_headers = parsed_headers;
	parsed_headers = NULL;

done:
	mws_http_headers_free(parsed_headers);

	return status;
}

static switch_bool_t is_ascii_whitespace_char(char ch)
{
	return (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') ?
			SWITCH_TRUE : SWITCH_FALSE;
}

switch_status_t mws_resolve_stream_target_and_options(
		switch_core_session_t *session,
		const char *target_spec,
		mws_stream_options_t *options_out,
		char **url_out,
		switch_event_t **bracket_vars_out,
		char *error_out,
		size_t error_capacity)
{
	switch_channel_t *channel;
	char *spec_copy = NULL;
	char *trimmed;
	char *end;
	char *stripped_url = NULL;
	char *resolved_url = NULL;
	switch_event_t *parsed_brackets = NULL;
	mws_stream_options_t options;
	mws_global_override_policy_t global_policy;
	char allowed_hosts[MWS_MAXIMUM_ALLOWED_HOSTS_BYTES];
	bool global_sample_rate_configured;
	const char *const *option_names;
	size_t option_count = 0;
	size_t index;
	switch_event_header_t *header;
	switch_status_t status = SWITCH_STATUS_FALSE;

	if (url_out) {
		*url_out = NULL;
	}
	if (bracket_vars_out) {
		*bracket_vars_out = NULL;
	}
	if (error_out && error_capacity) {
		error_out[0] = '\0';
	}
	if (!session || !options_out || !url_out || !bracket_vars_out) {
		return SWITCH_STATUS_FALSE;
	}
	if (zstr(target_spec)) {
		if (error_out && error_capacity) {
			switch_copy_string(
					error_out,
					"-ERR missing WebSocket URL",
					error_capacity);
		}
		return SWITCH_STATUS_FALSE;
	}

	spec_copy = strdup(target_spec);
	if (!spec_copy) {
		if (error_out && error_capacity) {
			switch_copy_string(
					error_out,
					"-ERR could not allocate WebSocket URL",
					error_capacity);
		}
		return SWITCH_STATUS_MEMERR;
	}

	trimmed = spec_copy;
	while (*trimmed && is_ascii_whitespace_char(*trimmed)) {
		trimmed++;
	}
	end = trimmed + strlen(trimmed);
	while (end > trimmed && is_ascii_whitespace_char(end[-1])) {
		*--end = '\0';
	}
	if (!*trimmed) {
		if (error_out && error_capacity) {
			switch_copy_string(
					error_out,
					"-ERR missing WebSocket URL",
					error_capacity);
		}
		goto done;
	}

	if (trimmed[0] == '{') {
		if (trimmed[1] == '}') {
			stripped_url = trimmed + 2;
		} else {
			if (switch_event_create_brackets(
					trimmed,
					'{',
					'}',
					',',
					&parsed_brackets,
					&stripped_url,
					SWITCH_FALSE) != SWITCH_STATUS_SUCCESS ||
					!stripped_url) {
				if (error_out && error_capacity) {
					switch_copy_string(
							error_out,
							"-ERR invalid WebSocket stream option brackets",
							error_capacity);
				}
				goto done;
			}
		}
	} else {
		stripped_url = trimmed;
	}

	if (!mws_validate_stream_url(stripped_url, error_out, error_capacity)) {
		goto done;
	}

	memset(&options, 0, sizeof(options));
	switch_mutex_lock(mws_globals.config_mutex);
	options.target_sample_rate = mws_globals.config.target_sample_rate;
	options.outbound_sample_rate = mws_globals.config.outbound_sample_rate;
	options.inbound_sample_rate = mws_globals.config.inbound_sample_rate;
	options.encoding = mws_globals.config.encoding;
	options.inbound_channels = mws_globals.config.inbound_channels;
	global_sample_rate_configured =
			mws_globals.config.sample_rate_configured ? true : false;
	options.channel_to_websocket = mws_globals.config.channel_to_websocket;
	options.websocket_to_channel = mws_globals.config.websocket_to_channel;
	options.playback_buffer_ms = mws_globals.config.playback_buffer_ms;
	options.playback_overflow_policy =
			mws_globals.config.playback_overflow_policy;
	options.playback_flush_idle_ms =
			mws_globals.config.playback_flush_idle_ms;
	options.websocket_to_channel_mode =
			mws_globals.config.websocket_to_channel_mode;
	options.playback_duck_db = mws_globals.config.playback_duck_db;
	options.reconnect_attempts = mws_globals.config.reconnect_attempts;
	options.reconnect_delay_ms = mws_globals.config.reconnect_delay_ms;
	options.connect_timeout_ms = mws_globals.config.connect_timeout_ms;
	options.tcp_keepalive_enabled =
			mws_globals.config.tcp_keepalive_enabled ? true : false;
	options.ping_interval_ms = mws_globals.config.ping_interval_ms;
	options.pong_timeout_ms = mws_globals.config.pong_timeout_ms;
	options.statistics_interval_ms = mws_globals.config.statistics_interval_ms;
	global_policy.api_commands_enabled =
			mws_globals.config.api_commands_enabled ? true : false;
	global_policy.require_tls =
			mws_globals.config.require_tls ? true : false;
	global_policy.redact_url_query =
			mws_globals.config.redact_url_query ? true : false;
	options.api_commands_enabled = global_policy.api_commands_enabled;
	options.forward_dtmf = mws_globals.config.forward_dtmf ? true : false;
	options.redact_url_query = global_policy.redact_url_query;
	options.require_tls = global_policy.require_tls;
	switch_copy_string(
			options.tls_ca_file,
			mws_globals.config.tls_ca_file,
			sizeof(options.tls_ca_file));
	switch_copy_string(
			options.tls_ca_path,
			mws_globals.config.tls_ca_path,
			sizeof(options.tls_ca_path));
	switch_copy_string(
			options.tls_client_cert,
			mws_globals.config.tls_client_cert,
			sizeof(options.tls_client_cert));
	switch_copy_string(
			options.tls_client_key,
			mws_globals.config.tls_client_key,
			sizeof(options.tls_client_key));
	switch_copy_string(
			options.proxy,
			mws_globals.config.proxy,
			sizeof(options.proxy));
	options.proxy_configured =
			mws_globals.config.proxy_configured ? true : false;
	switch_copy_string(
			allowed_hosts,
			mws_globals.config.allowed_hosts,
			sizeof(allowed_hosts));
	global_policy.restrict_proxy_override = (allowed_hosts[0] != '\0');
	switch_mutex_unlock(mws_globals.config_mutex);

	channel = switch_core_session_get_channel(session);
	option_names = mws_stream_override_option_names(&option_count);
	for (index = 0; index < option_count; index++) {
		char variable_name[64];
		const char *channel_value;

		if (parsed_brackets &&
				switch_event_get_header(parsed_brackets, option_names[index])) {
			continue;
		}
		switch_snprintf(
				variable_name,
				sizeof(variable_name),
				"%s%s",
				MWS_STREAM_OPTION_VARIABLE_PREFIX,
				option_names[index]);
		channel_value = switch_channel_get_variable(channel, variable_name);
		if (zstr(channel_value)) {
			continue;
		}
		if (mws_apply_stream_option_override_with_policy(
				&options,
				&global_policy,
				option_names[index],
				channel_value,
				error_out,
				error_capacity) != MWS_OVERRIDE_OK) {
			goto done;
		}
	}

	if (parsed_brackets) {
		for (header = parsed_brackets->headers; header; header = header->next) {
			mws_override_result_t override_result =
					mws_apply_stream_option_override_with_policy(
						&options,
						&global_policy,
						header->name,
						header->value ? header->value : "",
						error_out,
						error_capacity);

			if (override_result != MWS_OVERRIDE_OK &&
					override_result != MWS_OVERRIDE_HEADER) {
				goto done;
			}
		}
	}

	if (!mws_validate_stream_url_policy(
			stripped_url,
			options.require_tls,
			allowed_hosts,
			error_out,
			error_capacity)) {
		goto done;
	}

	mws_resolve_stream_audio_rates(&options, global_sample_rate_configured);

	resolved_url = strdup(stripped_url);
	if (!resolved_url) {
		if (error_out && error_capacity) {
			switch_copy_string(
					error_out,
					"-ERR could not allocate WebSocket URL",
					error_capacity);
		}
		status = SWITCH_STATUS_MEMERR;
		goto done;
	}

	*options_out = options;
	*url_out = resolved_url;
	*bracket_vars_out = parsed_brackets;
	parsed_brackets = NULL;
	status = SWITCH_STATUS_SUCCESS;

done:
	if (parsed_brackets) {
		switch_event_destroy(&parsed_brackets);
	}
	switch_safe_free(spec_copy);
	return status;
}

switch_status_t mws_build_stream_request_headers(
		switch_core_session_t *session,
		mws_stream_t *stream_context,
		const switch_event_t *bracket_vars)
{
	switch_channel_t *channel = switch_core_session_get_channel(session);
	switch_event_header_t *variable;
	switch_bool_t channel_variables_locked = SWITCH_FALSE;
	mws_http_header_t *merged_headers = NULL;
	mws_http_header_t *header;
	mws_stream_request_header_t **stream_tail =
			&stream_context->request_headers;
	uint32_t maximum_headers;
	switch_size_t maximum_header_bytes;
	switch_status_t status = SWITCH_STATUS_SUCCESS;

	switch_mutex_lock(mws_globals.config_mutex);
	maximum_headers = (uint32_t) mws_globals.config.maximum_http_headers;
	maximum_header_bytes =
			(switch_size_t) mws_globals.config.maximum_http_header_bytes;
	for (header = mws_globals.configured_headers; header; header = header->next) {
		status = set_http_header(
				&merged_headers,
				header->name,
				header->value,
				maximum_headers,
				maximum_header_bytes);
		if (status != SWITCH_STATUS_SUCCESS) {
			break;
		}
	}
	switch_mutex_unlock(mws_globals.config_mutex);
	if (status != SWITCH_STATUS_SUCCESS) {
		goto done;
	}

	variable = switch_channel_variable_first(channel);
	channel_variables_locked = SWITCH_TRUE;
	for (; variable; variable = variable->next) {
		const char *header_name;

		if (!mws_is_channel_header_variable(variable->name)) {
			continue;
		}

		header_name = variable->name +
				strlen(MWS_CHANNEL_HEADER_VARIABLE_PREFIX);
		status = set_http_header(
				&merged_headers,
				header_name,
				variable->value ? variable->value : "",
				maximum_headers,
				maximum_header_bytes);
		if (status != SWITCH_STATUS_SUCCESS) {
			switch_log_printf(
					SWITCH_CHANNEL_SESSION_LOG(session),
					SWITCH_LOG_ERROR,
					"Invalid or unallocatable WebSocket HTTP header "
					"channel variable: %s\n",
					variable->name);
			goto done;
		}
	}
	switch_channel_variable_last(channel);
	channel_variables_locked = SWITCH_FALSE;

	if (bracket_vars) {
		for (variable = bracket_vars->headers; variable;
				variable = variable->next) {
			const char *header_name;

			if (!mws_is_channel_header_variable(variable->name)) {
				continue;
			}

			header_name = variable->name +
					strlen(MWS_CHANNEL_HEADER_VARIABLE_PREFIX);
			status = set_http_header(
					&merged_headers,
					header_name,
					variable->value ? variable->value : "",
					maximum_headers,
					maximum_header_bytes);
			if (status != SWITCH_STATUS_SUCCESS) {
				switch_log_printf(
						SWITCH_CHANNEL_SESSION_LOG(session),
						SWITCH_LOG_ERROR,
						"Invalid or unallocatable WebSocket HTTP header "
						"override: %s\n",
						variable->name);
				goto done;
			}
		}
	}

	for (header = merged_headers; header; header = header->next) {
		mws_stream_request_header_t *stream_header =
				switch_core_alloc(
				stream_context->resource_pool,
				sizeof(*stream_header));

		if (!stream_header ||
				!(stream_header->name = switch_core_strdup(
					stream_context->resource_pool,
					header->name)) ||
				!(stream_header->value = switch_core_strdup(
					stream_context->resource_pool,
					header->value))) {
			status = SWITCH_STATUS_MEMERR;
			goto done;
		}
		*stream_tail = stream_header;
		stream_tail = &stream_header->next;
	}

done:
	if (channel_variables_locked) {
		switch_channel_variable_last(channel);
	}
	mws_http_headers_free(merged_headers);

	return status;
}

switch_status_t mws_load_config(switch_bool_t reload)
{
	switch_xml_t xml = NULL;
	switch_xml_t configuration = NULL;
	switch_xml_t settings;
	mws_http_header_t *new_headers = NULL;
	mws_http_header_t *old_headers = NULL;
	mws_config_t old_config;
	switch_status_t status;

	if (!(xml = switch_xml_open_cfg(
			"websocket_stream.conf",
			&configuration,
			NULL))) {
		return SWITCH_STATUS_FALSE;
	}

	if (validate_configured_limits(configuration) != SWITCH_STATUS_SUCCESS) {
		switch_xml_free(xml);
		return SWITCH_STATUS_FALSE;
	}

	switch_mutex_lock(mws_globals.config_mutex);
	snapshot_config_locked(&old_config);

	settings = switch_xml_child(configuration, "settings");
	status = settings ? switch_xml_config_parse(
			switch_xml_child(settings, "param"),
			reload,
			config_instructions) : SWITCH_STATUS_SUCCESS;
	if (status == SWITCH_STATUS_SUCCESS) {
		status = parse_configured_tls_and_proxy(settings, &mws_globals.config);
	}
	if (status == SWITCH_STATUS_SUCCESS) {
		switch_bool_t sample_rate_seen = SWITCH_FALSE;
		switch_xml_t parameter;

		if (settings) {
			for (parameter = switch_xml_child(settings, "param"); parameter;
					parameter = parameter->next) {
				const char *name = switch_xml_attr_soft(parameter, "name");

				if (!strcasecmp(name, "sample-rate")) {
					sample_rate_seen = SWITCH_TRUE;
					break;
				}
			}
		}
		mws_globals.config.sample_rate_configured = sample_rate_seen;
		if ((mws_globals.config.outbound_sample_rate != 0 &&
					mws_globals.config.outbound_sample_rate <
					MWS_MINIMUM_SAMPLE_RATE) ||
				(mws_globals.config.inbound_sample_rate != 0 &&
					mws_globals.config.inbound_sample_rate <
					MWS_MINIMUM_SAMPLE_RATE)) {
			switch_log_printf(
					SWITCH_CHANNEL_LOG,
					SWITCH_LOG_ERROR,
					"Invalid outbound-sample-rate or inbound-sample-rate; "
					"expected 0 or %d through %d\n",
					MWS_MINIMUM_SAMPLE_RATE,
					MWS_MAXIMUM_SAMPLE_RATE);
			status = SWITCH_STATUS_FALSE;
		}
	}
	if (status == SWITCH_STATUS_SUCCESS) {
		status = parse_configured_headers(
				configuration,
				&new_headers,
				(uint32_t) mws_globals.config.maximum_http_headers,
				(switch_size_t) mws_globals.config.maximum_http_header_bytes);
	}
	if (status == SWITCH_STATUS_SUCCESS) {
		old_headers = mws_globals.configured_headers;
		mws_globals.configured_headers = new_headers;
		mws_globals.configured_header_count = mws_http_headers_count(new_headers);
		new_headers = NULL;
	} else {
		restore_config_locked(&old_config);
	}

	switch_mutex_unlock(mws_globals.config_mutex);
	mws_http_headers_free(old_headers);
	mws_http_headers_free(new_headers);
	switch_xml_free(xml);

	if (status != SWITCH_STATUS_SUCCESS) {
		switch_log_printf(
				SWITCH_CHANNEL_LOG,
				SWITCH_LOG_ERROR,
				"Could not load websocket_stream.conf.xml\n");

		return SWITCH_STATUS_FALSE;
	}

	return SWITCH_STATUS_SUCCESS;
}

void mws_cleanup_config(void)
{
	mws_http_header_t *configured_headers;

	switch_mutex_lock(mws_globals.config_mutex);
	configured_headers = mws_globals.configured_headers;
	mws_globals.configured_headers = NULL;
	mws_globals.configured_header_count = 0;
	switch_xml_config_cleanup(config_instructions);
	switch_mutex_unlock(mws_globals.config_mutex);

	mws_http_headers_free(configured_headers);
}
