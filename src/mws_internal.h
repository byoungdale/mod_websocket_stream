#ifndef MWS_INTERNAL_H
#define MWS_INTERNAL_H

#include <ctype.h>
#include <curl/curl.h>
#include <errno.h>
#include <switch.h>
#include <stdatomic.h>

#include "audio_codec.h"
#include "bounded_stream.h"
#include "captured_audio_buffer.h"
#include "captured_audio_resampler.h"
#include "freeswitch_command.h"
#include "http_headers.h"
#include "playback_audio_buffer.h"
#include "playback_audio_resampler.h"
#include "playback_marks.h"
#include "playback_timing.h"
#include "resource_limits.h"
#include "source_audio_buffer.h"
#include "stream_overrides.h"
#include "transport_timers.h"
#include "websocket_audio_input.h"
#include "websocket_protocol.h"

#define MWS_MINIMUM_CURL_VERSION CURL_VERSION_BITS(8, 21, 0)
#define MWS_API_SYNTAX "status [json]|reload"
#define MWS_UUID_API_SYNTAX \
	"<channel-uuid> start [{key=value,...}]<ws-url>|" \
	"<channel-uuid> stop [stream-id|all]|" \
	"<channel-uuid> clear [stream-id|all]|" \
	"<channel-uuid> send [stream-id|all] <json>|" \
	"<channel-uuid> status [stream-id|all] [json]"
#define MWS_APP_SYNTAX "[{key=value,...}]<ws-url>"
#define MWS_STOP_APP_SYNTAX "[stream-id|all]"
#define MWS_CHANNEL_HEADER_VARIABLE_PREFIX "websocket_stream_header_"
#define MWS_TRANSPORT_EVENT_SUBCLASS "mod_websocket_stream::transport"
#define MWS_STATISTICS_EVENT_SUBCLASS "mod_websocket_stream::statistics"
#define MWS_ERROR_EVENT_SUBCLASS "mod_websocket_stream::error"
#define MWS_MESSAGE_EVENT_SUBCLASS "mod_websocket_stream::message"
#define MWS_API_COMMANDS_VARIABLE "websocket_stream_api_commands"
#define MWS_MAXIMUM_MESSAGE_EVENT_NAME_BYTES 128
#define MWS_PLAYBACK_BUFFER_OVERFLOW_ERROR "playback_buffer_overflow"
#define MWS_TRANSPORT_STATE_VARIABLE "websocket_stream_last_transport_state"
#define MWS_CURL_CODE_VARIABLE "websocket_stream_last_curl_code"
#define MWS_CURL_ERROR_VARIABLE "websocket_stream_last_curl_error"
#define MWS_LAST_STREAM_ID_VARIABLE "websocket_stream_last_stream_id"
#define MWS_LAST_STARTED_STREAM_ID_VARIABLE "websocket_stream_last_started_id"
#define MWS_LAST_TARGET_RATE_HZ_VARIABLE \
	"websocket_stream_last_target_rate_hz"
#define MWS_LAST_CAPTURED_DROP_EVENTS_VARIABLE \
	"websocket_stream_last_captured_drop_events"
#define MWS_LAST_CAPTURED_DROPPED_BYTES_VARIABLE \
	"websocket_stream_last_captured_dropped_bytes"
#define MWS_LAST_PLAYBACK_RECEIVED_SAMPLES_VARIABLE \
	"websocket_stream_last_playback_received_samples"
#define MWS_LAST_PLAYBACK_SOURCE_DROPPED_SAMPLES_VARIABLE \
	"websocket_stream_last_playback_source_dropped_samples"
#define MWS_LAST_PLAYBACK_SOURCE_CAPACITY_BYTES_VARIABLE \
	"websocket_stream_last_playback_source_capacity_bytes"
#define MWS_LAST_PLAYBACK_BUFFERED_SAMPLES_VARIABLE \
	"websocket_stream_last_playback_buffered_samples"
#define MWS_LAST_PLAYBACK_MIXED_SAMPLES_VARIABLE \
	"websocket_stream_last_playback_mixed_samples"
#define MWS_LAST_PLAYBACK_DROPPED_SAMPLES_VARIABLE \
	"websocket_stream_last_playback_dropped_samples"
#define MWS_LAST_PLAYBACK_PEAK_QUEUED_BYTES_VARIABLE \
	"websocket_stream_last_playback_peak_queued_bytes"
#define MWS_LAST_PLAYBACK_CAPACITY_BYTES_VARIABLE \
	"websocket_stream_last_playback_capacity_bytes"
#define MWS_LAST_PLAYBACK_UNDERFLOW_FRAMES_VARIABLE \
	"websocket_stream_last_playback_underflow_frames"
#define MWS_LAST_PLAYBACK_INVALID_FRAMES_VARIABLE \
	"websocket_stream_last_playback_invalid_frames"
#define MWS_LAST_PLAYBACK_RATE_ADJUSTMENT_PPM_VARIABLE \
	"websocket_stream_last_playback_rate_adjustment_ppm"
#define MWS_LAST_PLAYBACK_RATE_MAXIMUM_ADJUSTMENT_PPM_VARIABLE \
	"websocket_stream_last_playback_rate_maximum_adjustment_ppm"
#define MWS_LAST_PLAYBACK_RATE_FILTERED_QUEUE_US_VARIABLE \
	"websocket_stream_last_playback_rate_filtered_queue_us"
#define MWS_LAST_PLAYBACK_RATE_TARGET_QUEUE_US_VARIABLE \
	"websocket_stream_last_playback_rate_target_queue_us"
#define MWS_LAST_PLAYBACK_RATE_UPDATES_VARIABLE \
	"websocket_stream_last_playback_rate_updates"
#define MWS_LAST_PLAYBACK_RATE_LIMIT_DURATION_US_VARIABLE \
	"websocket_stream_last_playback_rate_limit_duration_us"
#define MWS_LAST_PLAYBACK_CALLBACK_MAX_LATENESS_US_VARIABLE \
	"websocket_stream_last_playback_callback_max_lateness_us"
#define MWS_LAST_PLAYBACK_CALLBACK_GAP_INTERVALS_VARIABLE \
	"websocket_stream_last_playback_callback_gap_intervals"
#define MWS_LAST_PLAYBACK_MODULE_DISPATCH_MAX_DELAY_US_VARIABLE \
	"websocket_stream_last_playback_module_dispatch_max_delay_us"
#define MWS_LAST_PLAYBACK_UNDERFLOW_WITH_SOURCE_AUDIO_COUNT_VARIABLE \
	"websocket_stream_last_playback_underflow_with_source_audio_count"
#define MWS_LAST_PLAYBACK_MAX_GAP_AGE_US_VARIABLE \
	"websocket_stream_last_playback_max_gap_age_us"
#define MWS_LAST_PLAYBACK_MAX_GAP_LATENESS_US_VARIABLE \
	"websocket_stream_last_playback_max_gap_lateness_us"
#define MWS_LAST_PLAYBACK_MAX_GAP_DISPATCH_DELAY_US_VARIABLE \
	"websocket_stream_last_playback_max_gap_dispatch_delay_us"
#define MWS_LAST_PLAYBACK_MAX_GAP_SOURCE_QUEUED_BYTES_VARIABLE \
	"websocket_stream_last_playback_max_gap_source_queued_bytes"
#define MWS_LAST_PLAYBACK_MAX_GAP_QUEUED_BYTES_VARIABLE \
	"websocket_stream_last_playback_max_gap_queued_bytes"
#define MWS_LAST_PLAYBACK_UNDERFLOW_AGE_US_VARIABLE \
	"websocket_stream_last_playback_underflow_age_us"
#define MWS_LAST_PLAYBACK_UNDERFLOW_CALLBACK_LATENESS_US_VARIABLE \
	"websocket_stream_last_playback_underflow_callback_lateness_us"
#define MWS_LAST_PLAYBACK_UNDERFLOW_DISPATCH_DELAY_US_VARIABLE \
	"websocket_stream_last_playback_underflow_dispatch_delay_us"
#define MWS_LAST_PLAYBACK_UNDERFLOW_SOURCE_QUEUED_BYTES_VARIABLE \
	"websocket_stream_last_playback_underflow_source_queued_bytes"
#define MWS_LAST_PLAYBACK_UNDERFLOW_QUEUED_BYTES_VARIABLE \
	"websocket_stream_last_playback_underflow_queued_bytes"
#define MWS_LAST_PLAYBACK_UNDERFLOW_WEBSOCKET_AUDIO_AGE_US_VARIABLE \
	"websocket_stream_last_playback_underflow_websocket_audio_age_us"
#define MWS_LAST_PLAYBACK_UNDERFLOW_BUFFER_WRITE_AGE_US_VARIABLE \
	"websocket_stream_last_playback_underflow_buffer_write_age_us"
#define MWS_LAST_PLAYBACK_UNDERFLOW_WORKER_VISIT_AGE_US_VARIABLE \
	"websocket_stream_last_playback_underflow_worker_visit_age_us"
#define MWS_NATIVE_RING_DURATION_MS 500
#define MWS_NATIVE_CHUNK_DURATION_MS 20
#define MWS_PLAYBACK_BUFFER_DURATION_MS 500
#define MWS_PLAYBACK_CHUNK_DURATION_MS 20
#define MWS_PLAYBACK_SOURCE_RING_DURATION_MS 2000
#define MWS_PLAYBACK_START_BUFFER_MS 60
#define MWS_PLAYBACK_RATE_UPDATE_INTERVAL_US 200000
#define MWS_MAX_MEDIA_FRAMES_PER_CALLBACK 8
#define MWS_MAXIMUM_OUTBOUND_CHANNELS 2
#define MWS_MAXIMUM_PLAYBACK_CHANNELS 2
/* Two regular commands and one remove per stream, plus module stop. */
#define MWS_MAXIMUM_QUEUED_REGULAR_WORKER_COMMANDS \
	(MWS_HARD_MAXIMUM_STREAMS * 2U)
#define MWS_WORKER_COMMAND_QUEUE_CAPACITY \
	(MWS_MAXIMUM_QUEUED_REGULAR_WORKER_COMMANDS + \
	 MWS_HARD_MAXIMUM_STREAMS + 1U)
#define MWS_WORKER_MAX_POLL_TIMEOUT_MS 1000
#define MWS_WORKER_UPLOAD_RETRY_TIMEOUT_MS 10
#define MWS_WORKER_MAINTENANCE_POLL_INTERVAL_US 1000
#define MWS_WORKER_ACK_POLL_INTERVAL_US 100000
#define MWS_AUTOMATIC_MAXIMUM_TRANSPORT_WORKERS 8U
#define MWS_HARD_MAXIMUM_TRANSPORT_WORKERS 32U
#define MWS_DEFAULT_API_COMMAND_WORKERS 2
#define MWS_MINIMUM_API_COMMAND_WORKERS 1
#define MWS_HARD_MAXIMUM_API_COMMAND_WORKERS 16U
#define MWS_TCP_KEEPIDLE_SECONDS 30L
#define MWS_TCP_KEEPINTVL_SECONDS 10L
#define MWS_CLOSE_HANDSHAKE_TIMEOUT_US 500000
#define MWS_USER_AGENT "mod_websocket_stream/0.0.4"
#ifndef MWS_BUILD_ID
#define MWS_BUILD_ID "unknown"
#endif
#define MWS_CHANNEL_CONTEXT_PRIVATE \
	"mod_websocket_stream::channel_context:" MWS_BUILD_ID
#define MWS_MAXIMUM_TEXT_MESSAGE_BYTES 4096
#define MWS_TEXT_RESPONSE_QUEUE_CAPACITY 16
#define MWS_OUTBOUND_MESSAGE_QUEUE_CAPACITY 32
#define MWS_MAXIMUM_INTERNAL_RESPONSE_BYTES 1024
#define MWS_API_COMMAND_QUEUE_CAPACITY 1024
#define MWS_API_COMMAND_QUEUE_STORAGE_CAPACITY \
	(MWS_API_COMMAND_QUEUE_CAPACITY + MWS_HARD_MAXIMUM_API_COMMAND_WORKERS)
#define MWS_EVENT_QUEUE_CAPACITY 4096U
#define MWS_EVENT_TERMINAL_RESERVE MWS_HARD_MAXIMUM_STREAMS
#define MWS_EVENT_QUEUE_STORAGE_CAPACITY \
	(MWS_EVENT_QUEUE_CAPACITY + MWS_EVENT_TERMINAL_RESERVE + 1U)
#define MWS_CLEANUP_QUEUE_CAPACITY 1024
#define MWS_CLEANUP_QUEUE_STORAGE_CAPACITY \
	(MWS_CLEANUP_QUEUE_CAPACITY + 2U)
#define MWS_API_RESPONSE_ALLOCATION_ERROR \
	"-ERR could not allocate FreeSWITCH API response\n"

typedef struct mws_stream_s mws_stream_t;
typedef struct mws_channel_s mws_channel_t;
typedef struct mws_transport_worker_s mws_transport_worker_t;
typedef struct mws_event_task_s mws_event_task_t;

#if defined(__GNUC__) || defined(__clang__)
#define MWS_INTERNAL __attribute__((visibility("hidden")))
#else
#define MWS_INTERNAL
#endif

#define MWS_CAPTURE_MODE_BIT(mode) (1U << (uint32_t) (mode))

typedef struct mws_stream_request_header_s {
	const char *name;
	const char *value;
	struct mws_stream_request_header_s *next;
} mws_stream_request_header_t;

typedef enum {
	MWS_WORKER_COMMAND_ADD = 1,
	MWS_WORKER_COMMAND_REMOVE,
	MWS_WORKER_COMMAND_CLEAR,
	MWS_WORKER_COMMAND_STOP
} mws_worker_command_type_t;

typedef enum {
	MWS_TRANSPORT_NEW = 0,
	MWS_TRANSPORT_CONNECTING,
	MWS_TRANSPORT_OPEN,
	MWS_TRANSPORT_RECONNECTING,
	MWS_TRANSPORT_CLOSED,
	MWS_TRANSPORT_FAILED
} mws_transport_state_t;

typedef enum {
	MWS_PLAYBACK_BUFFERING = 0,
	MWS_PLAYBACK_PLAYING
} mws_playback_state_t;

typedef enum {
	MWS_PLAYBACK_MAINT_NONE = 0,
	MWS_PLAYBACK_MAINT_OVERFLOW = 1U << 0,
	MWS_PLAYBACK_MAINT_FORMAT_RESET = 1U << 1,
	MWS_PLAYBACK_MAINT_RESET = 1U << 2,
	MWS_PLAYBACK_MAINT_CLEAR = 1U << 3
} mws_playback_maintenance_flags_t;

typedef struct {
	mws_worker_command_type_t type;
	mws_stream_t *stream_context;
} mws_worker_command_t;

struct mws_transport_worker_s {
	uint32_t index;
	switch_mutex_t *mutex;
	switch_mutex_t *shutdown_mutex;
	switch_mutex_t *wakeup_mutex;
	switch_queue_t *commands;
	switch_thread_t *thread;
	CURLM *multi;
	CURLM *wakeup_multi;
	_Atomic bool wakeup_pending;
	_Atomic uint32_t queued_command_count;
	_Atomic bool queue_terminated;
	mws_worker_command_t stop_command;
	switch_bool_t running;
	switch_bool_t stopping;
	switch_bool_t stop_queued;
	switch_bool_t cleanup_streams_on_stop;
	uint32_t regular_commands_queued;
	uint32_t assigned_streams;
};

typedef struct {
	char session_uuid[SWITCH_UUID_FORMATTED_LENGTH + 1];
	char stream_id[SWITCH_UUID_FORMATTED_LENGTH + 1];
} mws_stream_identity_t;

typedef enum {
	MWS_UPLOAD_FRAME_NONE = 0,
	MWS_UPLOAD_FRAME_START_MESSAGE,
	MWS_UPLOAD_FRAME_PING,
	MWS_UPLOAD_FRAME_API_COMMAND_RESULT,
	MWS_UPLOAD_FRAME_TEXT_RESPONSE,
	MWS_UPLOAD_FRAME_OUTBOUND_MESSAGE,
	MWS_UPLOAD_FRAME_STOP_MESSAGE,
	MWS_UPLOAD_FRAME_CLOSE
} mws_upload_frame_kind_t;

/* API and cleanup queues identify streams by session and stream ID. */
typedef struct mws_api_command_task_s {
	mws_stream_identity_t identity;
	uint64_t generation;
	char command[MWS_MAXIMUM_TEXT_MESSAGE_BYTES + 1];
	struct mws_api_command_task_s *queued_next;
} mws_api_command_task_t;

typedef struct mws_cleanup_task_s {
	mws_stream_identity_t identity;
	struct mws_cleanup_task_s *queued_next;
} mws_cleanup_task_t;

typedef struct {
	mws_transport_state_t transport_state;
	mws_playback_state_t playback_state;
	switch_size_t captured_queued_bytes;
	switch_size_t captured_capacity_bytes;
	switch_size_t fallback_queued_bytes;
	switch_size_t playback_source_queued_bytes;
	switch_size_t playback_source_capacity_bytes;
	switch_size_t playback_queued_bytes;
	switch_size_t playback_capacity_bytes;
	switch_size_t playback_peak_queued_bytes;
	uint64_t captured_drop_events;
	uint64_t captured_dropped_bytes;
	uint32_t captured_sample_rate;
	uint32_t captured_channels;
	uint64_t captured_format_generation;
	uint64_t captured_invalid_frames;
	uint64_t captured_ring_lock_contentions;
	uint64_t captured_fallback_drops;
	uint64_t captured_fallback_stores;
	uint64_t captured_fallback_overwrites;
	uint64_t captured_fallback_overwritten_bytes;
	uint64_t captured_fallback_abandoned_bytes;
	uint64_t captured_stale_ring_discarded_bytes;
	uint64_t playback_received_samples;
	uint64_t playback_source_dropped_samples;
	uint64_t playback_buffered_samples;
	uint64_t playback_mixed_samples;
	uint64_t playback_dropped_samples;
	uint64_t playback_underflow_frames;
	uint64_t playback_invalid_frames;
	uint64_t playback_callbacks;
	uint64_t playback_requested_samples;
	uint64_t playback_callback_intervals;
	uint64_t playback_callback_interval_total_us;
	uint64_t playback_callback_max_interval_us;
	uint64_t playback_callback_max_lateness_us;
	uint64_t playback_callback_gap_intervals;
	uint64_t playback_module_dispatch_max_delay_us;
	uint64_t playback_underflow_with_source_audio_count;
	uint64_t playback_observation_snapshot_misses;
	bool playback_websocket_audio_seen;
	bool playback_buffer_write_seen;
	bool playback_worker_visit_seen;
	uint64_t playback_websocket_audio_age_us;
	uint64_t playback_buffer_write_age_us;
	uint64_t playback_worker_visit_age_us;
	mws_playback_timing_observation_t playback_maximum_gap;
	mws_playback_timing_observation_t playback_last_underflow;
	uint64_t playback_deferred_callbacks;
	uint64_t playback_queued_duration_us;
	uint64_t playback_rate_target_queue_us;
	uint64_t playback_rate_filtered_queue_us;
	int32_t playback_rate_adjustment_ppm;
	uint32_t playback_rate_maximum_adjustment_ppm;
	uint64_t playback_rate_updates;
	uint64_t playback_rate_limit_duration_us;
	uint32_t consecutive_reconnect_attempts;
	uint64_t reconnect_attempt_count;
	uint64_t reconnect_success_count;
	uint64_t reconnect_in_ms;
} mws_stream_statistics_t;

struct mws_stream_s {
	switch_memory_pool_t *resource_pool;
	uint32_t resource_borrow_count;
	switch_bool_t resource_release_requested;
	switch_bool_t admission_reserved;
	switch_bool_t cleanup_holds_stream_slot;
	mws_channel_t *admission_channel_context;
	_Atomic(mws_channel_t *) channel_context;
	CURL *easy;
	mws_transport_state_t transport_state;
	mws_transport_state_t transport_terminal_state;
	CURLcode curl_result;
	CURLMcode multi_result;
	char curl_error[CURL_ERROR_SIZE];
	switch_bool_t easy_added;
	_Atomic bool upload_paused;
	switch_bool_t upload_retry_backoff;
	switch_bool_t playback_source_stalled_on_target;
	uint32_t playback_source_target_bytes;
	switch_bool_t normal_close_requested;
	switch_bool_t worker_removal_requested;
	mws_upload_frame_kind_t active_upload_frame_kind;
	const uint8_t *active_upload_frame_data;
	switch_size_t active_upload_frame_length_bytes;
	switch_size_t active_upload_frame_offset_bytes;
	unsigned int active_upload_frame_ws_flags;
	switch_bool_t close_frame_sent;
	uint8_t close_frame_payload[MWS_WEBSOCKET_MAXIMUM_CLOSE_PAYLOAD_BYTES];
	switch_size_t close_frame_payload_length_bytes;
	switch_time_t normal_close_deadline;
	switch_bool_t terminal_result_reported;
	switch_bool_t terminal_snapshot_valid;
	uint64_t terminal_sequence;
	mws_transport_state_t terminal_snapshot_state;
	CURLcode terminal_snapshot_curl_result;
	char terminal_snapshot_error_message[CURL_ERROR_SIZE];
	mws_stream_statistics_t terminal_snapshot_statistics;
	mws_captured_audio_buffer_t captured_audio_buffer;
	switch_bool_t captured_audio_buffer_initialized;
	char *url;
	char *display_url;
	char *session_uuid;
	char stream_id[SWITCH_UUID_FORMATTED_LENGTH + 1];
	mws_stream_request_header_t *request_headers;
	struct curl_slist *curl_request_headers;
	char *start_message;
	switch_size_t start_message_length_bytes;
	switch_bool_t start_message_sent;
	char *stop_message;
	switch_size_t stop_message_length_bytes;
	switch_bool_t stop_message_sent;
	int target_sample_rate;
	int outbound_sample_rate;
	int inbound_sample_rate;
	mws_audio_encoding_t encoding;
	int inbound_channels;
	mws_channel_to_websocket_t channel_to_websocket;
	mws_websocket_to_channel_t websocket_to_channel;
	int playback_buffer_ms;
	mws_playback_overflow_policy_t playback_overflow_policy;
	int playback_flush_idle_ms;
	mws_playback_mix_mode_t websocket_to_channel_mode;
	int playback_duck_db;
	int32_t playback_duck_gain_q15;
	int reconnect_attempt_limit;
	int reconnect_delay_ms;
	int connect_timeout_ms;
	switch_bool_t tcp_keepalive_enabled;
	int ping_interval_ms;
	int pong_timeout_ms;
	mws_ws_keepalive_t keepalive;
	uint32_t consecutive_reconnect_attempts;
	uint64_t reconnect_attempt_count;
	uint64_t reconnect_success_count;
	switch_time_t next_reconnect_at;
	int statistics_interval_ms;
	uint32_t maximum_start_variables;
	switch_size_t maximum_start_variable_bytes;
	switch_size_t maximum_start_message_bytes;
	switch_size_t maximum_api_response_bytes;
	switch_bool_t api_commands_enabled;
	switch_bool_t forward_dtmf;
	char *tls_ca_file;
	char *tls_ca_path;
	char *tls_client_cert;
	char *tls_client_key;
	char *proxy;
	switch_bool_t proxy_configured;
	switch_bool_t redact_url_query;
	switch_bool_t require_tls;
	switch_bool_t peer_close_received;
	_Atomic uint64_t captured_media_frame_count;
	_Atomic uint64_t captured_native_byte_count;
	_Atomic uint64_t media_callback_budget_hit_count;
	_Atomic uint64_t libcurl_submitted_frame_count;
	_Atomic uint64_t libcurl_submitted_byte_count;
	_Atomic uint64_t text_frame_sent_count;
	_Atomic uint64_t text_byte_sent_count;
	mws_captured_audio_resampler_t captured_audio_resampler;
	switch_bool_t captured_audio_resampler_initialized;
	_Atomic uint64_t inbound_frame_count;
	_Atomic uint64_t inbound_byte_count;
	_Atomic uint64_t invalid_inbound_chunk_count;
	_Atomic uint64_t inbound_binary_frame_count;
	_Atomic uint64_t inbound_binary_byte_count;
	_Atomic uint64_t inbound_text_frame_count;
	_Atomic uint64_t inbound_text_byte_count;
	char *inbound_text_message;
	switch_size_t inbound_text_message_length_bytes;
	switch_bool_t inbound_text_message_active;
	switch_bool_t inbound_text_message_too_large;
	char inbound_text_message_first_byte;
	switch_mutex_t *outbound_message_mutex;
	char *outbound_messages[MWS_OUTBOUND_MESSAGE_QUEUE_CAPACITY];
	switch_size_t outbound_message_lengths[MWS_OUTBOUND_MESSAGE_QUEUE_CAPACITY];
	switch_size_t outbound_message_read_index;
	switch_size_t outbound_message_write_index;
	_Atomic switch_size_t outbound_message_count;
	_Atomic uint64_t outbound_message_sent_count;
	_Atomic uint64_t dropped_outbound_message_count;
	char *text_response_queue[MWS_TEXT_RESPONSE_QUEUE_CAPACITY];
	switch_size_t text_response_lengths[MWS_TEXT_RESPONSE_QUEUE_CAPACITY];
	switch_size_t text_response_read_index;
	switch_size_t text_response_write_index;
	switch_size_t text_response_count;
	switch_mutex_t *api_command_mutex;
	uint64_t api_command_generation;
	char *api_command_result;
	switch_size_t api_command_result_length_bytes;
	_Atomic bool api_command_result_ready;
	_Atomic bool api_command_active;
	switch_bool_t clear_command_queued;
	switch_bool_t clear_command_complete;
	uint64_t clear_command_result_sample_count;
	_Atomic uint64_t clear_command_count;
	_Atomic uint64_t clear_discarded_sample_count;
	_Atomic uint64_t api_command_received_count;
	_Atomic uint64_t api_command_executed_count;
	_Atomic uint64_t api_command_failed_count;
	_Atomic uint64_t api_command_result_byte_count;
	_Atomic uint64_t rejected_api_command_count;
	_Atomic uint64_t message_event_count;
	_Atomic uint64_t rejected_message_count;
	_Atomic uint64_t dropped_text_response_count;
	mws_playback_audio_buffer_t playback_audio_buffer;
	mws_source_audio_buffer_t source_audio_buffer;
	switch_bool_t playback_buffers_initialized;
	_Atomic uint32_t playback_sample_rate;
	_Atomic uint32_t playback_format_generation;
	_Atomic uint32_t playback_applied_format_generation;
	uint32_t applied_playback_format_generation;
	_Atomic uint32_t playback_clear_generation;
	_Atomic uint32_t playback_applied_clear_generation;
	uint32_t applied_playback_clear_generation;
	uint32_t playback_maintenance_pending;
	switch_bool_t playback_maintenance_requested;
	uint32_t pending_clear_generation;
	uint64_t pending_clear_count;
	uint64_t pending_clear_source_discarded_samples;
	switch_bool_t pending_clear_notify;
	const uint8_t *pending_playback_output_data;
	switch_size_t pending_playback_output_length_bytes;
	uint32_t pending_playback_output_format_generation;
	uint32_t pending_playback_output_sample_rate;
	mws_playback_audio_resampler_t playback_audio_resampler;
	switch_bool_t playback_audio_resampler_initialized;
	mws_websocket_audio_input_t websocket_audio_input;
	mws_playback_marks_t playback_marks;
	uint64_t playback_mark_source_enqueued;
	uint64_t playback_mark_source_consumed;
	uint64_t playback_mark_output_produced;
	_Atomic uint64_t playback_mark_output_consumed;
	_Atomic uint64_t next_mark_playback_offset;
	_Atomic uint32_t playback_flush_requested;
	uint32_t playback_flush_sequence;
	switch_bool_t playback_flush_on_source_drain;
	switch_time_t last_inbound_audio_at;
	switch_bool_t source_overflow_active;
	_Atomic mws_playback_state_t playback_state;
	_Atomic uint64_t playback_received_sample_count;
	_Atomic uint64_t playback_source_dropped_sample_count;
	_Atomic uint64_t playback_buffered_sample_count;
	_Atomic uint64_t playback_mixed_sample_count;
	_Atomic uint64_t playback_dropped_sample_count;
	_Atomic uint64_t playback_invalid_frame_count;
	mws_playback_timing_t playback_timing;
	_Atomic uint64_t playback_deferred_callback_count;
	_Atomic uint32_t playback_peak_queued_bytes;
	_Atomic uint32_t playback_overflow_active;
	_Atomic uint64_t playback_format_change_count;
	switch_mutex_t *worker_state_mutex;
	switch_thread_cond_t *worker_state_condition;
	mws_transport_worker_t *transport_worker;
	switch_bool_t worker_assignment_counted;
	switch_bool_t worker_add_queued;
	switch_bool_t worker_remove_queued;
	switch_bool_t worker_attached;
	switch_bool_t worker_removed;
	_Atomic bool shutdown_requested;
	_Atomic bool startup_complete;
	_Atomic bool teardown_claimed;
	_Atomic uint32_t automatic_cleanup_requested;
	_Atomic uint32_t automatic_cleanup_counted;
	switch_time_t next_statistics_event_at;
	mws_worker_command_t worker_add_command;
	mws_worker_command_t worker_remove_command;
	mws_worker_command_t worker_clear_command;
	mws_stream_t *prev;
	mws_stream_t *next;
	switch_bool_t registered;
	mws_stream_t *channel_next;
	mws_stream_t *deferred_cleanup_next;
	mws_stream_t *pending_cleanup_next;
	mws_stream_t *pending_callback_hold_next;
	switch_bool_t close_cleanup_owned;
	mws_stream_t *worker_next;
};

struct mws_channel_s {
	switch_media_bug_t *bug;
	switch_mutex_t *mutex;
	switch_mutex_t *dtmf_hook_mutex;
	switch_thread_cond_t *condition;
	char *session_uuid;
	mws_stream_t *streams;
	uint32_t reserved_streams;
	_Atomic uint32_t active_capture_mode_mask;
	_Atomic uint32_t active_read_playback_count;
	_Atomic uint32_t active_write_playback_count;
	_Atomic uint32_t active_dtmf_stream_count;
	mws_media_callback_clock_t read_playback_clock;
	mws_media_callback_clock_t write_playback_clock;
	switch_bool_t media_bug_add_in_progress;
	switch_bool_t dtmf_hook_installed;
	switch_bool_t closing;
	uint64_t last_terminal_sequence;
};

typedef struct {
	int target_sample_rate;
	int outbound_sample_rate;
	int inbound_sample_rate;
	mws_audio_encoding_t encoding;
	int inbound_channels;
	switch_bool_t sample_rate_configured;
	mws_channel_to_websocket_t channel_to_websocket;
	mws_websocket_to_channel_t websocket_to_channel;
	int playback_buffer_ms;
	mws_playback_overflow_policy_t playback_overflow_policy;
	int playback_flush_idle_ms;
	mws_playback_mix_mode_t websocket_to_channel_mode;
	int playback_duck_db;
	int reconnect_attempts;
	int reconnect_delay_ms;
	int connect_timeout_ms;
	switch_bool_t tcp_keepalive_enabled;
	int ping_interval_ms;
	int pong_timeout_ms;
	int statistics_interval_ms;
	int configured_transport_workers;
	int configured_api_command_workers;
	int maximum_streams;
	int maximum_streams_per_channel;
	int maximum_http_headers;
	int maximum_http_header_bytes;
	int maximum_start_variables;
	int maximum_start_variable_bytes;
	int maximum_start_message_bytes;
	int maximum_api_response_bytes;
	switch_bool_t api_commands_enabled;
	switch_bool_t forward_dtmf;
	char tls_ca_file[MWS_MAXIMUM_OPTION_PATH_BYTES];
	char tls_ca_path[MWS_MAXIMUM_OPTION_PATH_BYTES];
	char tls_client_cert[MWS_MAXIMUM_OPTION_PATH_BYTES];
	char tls_client_key[MWS_MAXIMUM_OPTION_PATH_BYTES];
	char proxy[MWS_MAXIMUM_OPTION_PATH_BYTES];
	switch_bool_t proxy_configured;
	switch_bool_t redact_url_query;
	switch_bool_t require_tls;
	char allowed_hosts[MWS_MAXIMUM_ALLOWED_HOSTS_BYTES];
} mws_config_t;

typedef struct {
	switch_mutex_t *config_mutex;
	switch_mutex_t *streams_mutex;
	switch_mutex_t *worker_mutex;
	switch_mutex_t *transport_assignment_mutex;
	mws_transport_worker_t *transport_workers;
	uint32_t transport_worker_count;
	uint32_t next_transport_worker;
	switch_bool_t transport_workers_stopping;
	switch_mutex_t *api_command_worker_mutex;
	switch_queue_t *api_command_tasks;
	switch_thread_t **api_command_worker_threads;
	uint32_t api_command_worker_count;
	uint32_t api_command_workers_running;
	mws_api_command_task_t api_command_stop_task;
	switch_bool_t api_command_worker_stopping;
	uint32_t api_command_stops_queued;
	uint32_t api_command_tasks_queued;
	mws_api_command_task_t *queued_api_command_tasks;
	switch_mutex_t *event_worker_mutex;
	switch_queue_t *event_tasks;
	switch_thread_t *event_worker_thread;
	switch_bool_t event_worker_running;
	switch_bool_t event_worker_stopping;
	switch_bool_t event_stop_queued;
	uint32_t event_tasks_queued;
	mws_event_task_t *queued_event_tasks;
	_Atomic uint64_t event_queue_dropped_count;
	_Atomic uint64_t next_terminal_sequence;
	switch_mutex_t *cleanup_worker_mutex;
	switch_thread_cond_t *cleanup_worker_condition;
	switch_queue_t *cleanup_tasks;
	switch_thread_t *cleanup_worker_thread;
	mws_cleanup_task_t cleanup_stop_task;
	mws_cleanup_task_t cleanup_wake_task;
	switch_bool_t cleanup_worker_running;
	switch_bool_t cleanup_worker_stopping;
	switch_bool_t cleanup_stop_queued;
	switch_bool_t cleanup_wake_queued;
	uint32_t cleanup_tasks_queued;
	mws_cleanup_task_t *queued_cleanup_tasks;
	mws_stream_t *pending_detached_cleanups;
	uint32_t pending_detached_cleanup_count;
	mws_stream_t *pending_callback_holds;
	uint32_t pending_callback_hold_count;
	uint32_t cleanup_callback_producers;
	_Atomic uint32_t pending_automatic_cleanups;
	uint32_t connecting_streams;
	uint32_t open_streams;
	uint32_t reconnecting_streams;
	uint32_t failed_streams;
	_Atomic uint64_t reconnect_attempt_count;
	_Atomic uint64_t reconnect_success_count;
	_Atomic uint64_t reconnect_exhausted_count;
	_Atomic uint64_t transport_event_count;
	_Atomic uint64_t statistics_event_count;
	_Atomic uint64_t error_event_count;
	_Atomic uint64_t message_event_count;
	_Atomic uint64_t automatic_cleanup_request_count;
	switch_hash_t *stream_index;
	mws_stream_t *streams;
	uint32_t active_streams;
	uint32_t reserved_streams;
	mws_http_header_t *configured_headers;
	uint32_t configured_header_count;
	mws_config_t config;
} mws_globals_t;

extern MWS_INTERNAL mws_globals_t mws_globals;
extern MWS_INTERNAL switch_xml_config_enum_item_t mws_channel_to_websocket_options[];
extern MWS_INTERNAL switch_xml_config_enum_item_t mws_websocket_to_channel_options[];
extern MWS_INTERNAL switch_xml_config_enum_item_t mws_playback_overflow_policy_options[];
extern MWS_INTERNAL switch_xml_config_enum_item_t mws_playback_mix_mode_options[];
extern MWS_INTERNAL switch_xml_config_enum_item_t mws_audio_encoding_options[];

/* mws_config.c */
MWS_INTERNAL switch_bool_t mws_is_channel_header_variable(const char *name);
MWS_INTERNAL switch_status_t mws_resolve_stream_target_and_options(
		switch_core_session_t *session,
		const char *target_spec,
		mws_stream_options_t *options_out,
		char **url_out,
		switch_event_t **bracket_vars_out,
		char *error_out,
		size_t error_capacity);
MWS_INTERNAL switch_status_t mws_build_stream_request_headers(
		switch_core_session_t *session,
		mws_stream_t *stream_context,
		const switch_event_t *bracket_vars);
MWS_INTERNAL switch_status_t mws_load_config(switch_bool_t reload);
MWS_INTERNAL void mws_cleanup_config(void);

/* mws_events_status.c */
MWS_INTERNAL switch_status_t mws_start_event_worker(switch_memory_pool_t *pool);
MWS_INTERNAL switch_status_t mws_stop_event_worker(void);
MWS_INTERNAL const char *mws_transport_state_name(mws_transport_state_t state);
MWS_INTERNAL const char *mws_playback_state_name(mws_playback_state_t state);
MWS_INTERNAL void mws_worker_fire_transport_event(
		mws_stream_t *stream_context,
		mws_transport_state_t state,
		CURLcode curl_result,
		CURLMcode multi_result,
		const char *error_message);
MWS_INTERNAL void mws_worker_fire_statistics_event(mws_stream_t *stream_context);
MWS_INTERNAL void mws_worker_fire_playback_overflow_event(
		mws_stream_t *stream_context,
		uint64_t dropped_samples);
MWS_INTERNAL switch_status_t mws_worker_fire_message_event(
		mws_stream_t *stream_context,
		const char *event_name,
		const char *json_body);
MWS_INTERNAL void mws_worker_report_terminal_result(
		mws_stream_t *stream_context,
		const char *error_message);
MWS_INTERNAL void mws_apply_stream_terminal_variables(
		switch_core_session_t *session,
		mws_stream_t *stream_context);
MWS_INTERNAL void mws_snapshot_stream_statistics(
		mws_stream_t *stream_context,
		mws_stream_statistics_t *statistics);
MWS_INTERNAL switch_status_t mws_write_json_document(
		switch_stream_handle_t *stream,
		cJSON *document);
MWS_INTERNAL void mws_write_json_error(
		switch_stream_handle_t *stream,
		const char *error_code,
		const char *detail_key,
		const char *detail_value);
MWS_INTERNAL switch_status_t mws_add_stream_status_json(
		cJSON *target,
		mws_stream_t *stream_context);
MWS_INTERNAL void mws_write_stream_status(
		switch_stream_handle_t *stream,
		mws_stream_t *stream_context);

/* mws_registry.c */
MWS_INTERNAL void mws_copy_stream_identity(
		mws_stream_identity_t *identity,
		const mws_stream_t *stream_context);
MWS_INTERNAL void mws_request_stream_resource_release(mws_stream_t *stream_context);
MWS_INTERNAL void mws_retain_stream_resource_borrow(mws_stream_t *stream_context);
MWS_INTERNAL void mws_release_stream_resource_borrow(mws_stream_t *stream_context);
MWS_INTERNAL switch_size_t mws_calculate_pcm_capacity_bytes(
		uint32_t sample_rate,
		uint32_t channels,
		uint32_t duration_ms);
MWS_INTERNAL switch_status_t mws_build_start_message(
		switch_core_session_t *session,
		mws_stream_t *stream_context);
MWS_INTERNAL switch_status_t mws_build_stop_message(
		mws_stream_t *stream_context,
		const char *reason,
		const char *hangup_cause,
		const char *sip_hangup_disposition);
MWS_INTERNAL switch_status_t mws_initialize_stream_context(
		switch_core_session_t *session,
		mws_stream_t *stream_context);
MWS_INTERNAL mws_stream_t *mws_borrow_registered_stream(
		switch_core_session_t *session,
		const mws_stream_identity_t *identity);
MWS_INTERNAL switch_status_t mws_start_cleanup_worker(switch_memory_pool_t *pool);
MWS_INTERNAL switch_status_t mws_stop_cleanup_worker(void);
MWS_INTERNAL switch_status_t mws_queue_stream_cleanup(mws_stream_t *stream_context);
MWS_INTERNAL void mws_queue_callback_hold(mws_stream_t *stream_context);
MWS_INTERNAL void mws_begin_cleanup_callback_producer(void);
MWS_INTERNAL void mws_end_cleanup_callback_producer(void);
MWS_INTERNAL switch_status_t mws_register_stream(mws_stream_t *stream_context);
MWS_INTERNAL void mws_channel_refresh_hotpath_state_locked(
		mws_channel_t *channel_context);
MWS_INTERNAL void mws_clear_stream_automatic_cleanup_pending(
		mws_stream_t *stream_context);
MWS_INTERNAL switch_bool_t mws_claim_stream_teardown(mws_stream_t *stream_context);
MWS_INTERNAL switch_bool_t mws_complete_stream_startup(mws_stream_t *stream_context);
MWS_INTERNAL void mws_wait_for_stream_startup(mws_stream_t *stream_context);
MWS_INTERNAL mws_admission_result_t mws_reserve_stream_admission(
		switch_core_session_t *session,
		mws_channel_t **channel_context_out);
MWS_INTERNAL void mws_release_channel_admission(mws_channel_t *channel_context);
MWS_INTERNAL void mws_release_stream_admission(mws_stream_t *stream_context);
MWS_INTERNAL void mws_release_stream_channel_admission(mws_stream_t *stream_context);
MWS_INTERNAL void mws_keep_stream_slot_until_cleanup(mws_stream_t *stream_context);
MWS_INTERNAL void mws_defer_claimed_stream_cleanup(mws_stream_t *stream_context);
MWS_INTERNAL void mws_defer_claimed_stream_cleanup_with_borrow(
		mws_stream_t *stream_context);
MWS_INTERNAL void mws_reopen_empty_channel_context(mws_channel_t *channel_context);
MWS_INTERNAL switch_status_t mws_attach_stream_to_channel(
		mws_channel_t *channel_context,
		mws_stream_t *stream_context);
MWS_INTERNAL switch_bool_t mws_detach_stream_from_channel(
		mws_stream_t *stream_context);
MWS_INTERNAL switch_bool_t mws_stream_is_registered(mws_stream_t *stream_context);
MWS_INTERNAL switch_status_t mws_collect_registered_streams(
		const char *session_uuid,
		const char *stream_id,
		mws_stream_t ***stream_contexts_out,
		switch_size_t *stream_count_out);
MWS_INTERNAL void mws_release_registered_streams(
		mws_stream_t ***stream_contexts,
		switch_size_t stream_count);
MWS_INTERNAL void mws_unregister_stream(mws_stream_t *stream_context);
MWS_INTERNAL void mws_finish_detached_stream_cleanup(mws_stream_t *stream_context);
MWS_INTERNAL void mws_stop_all_streams(void);
MWS_INTERNAL switch_status_t mws_stop_registered_streams(
		switch_core_session_t *session,
		mws_stream_t **stream_contexts,
		switch_size_t stream_count,
		switch_size_t *stopped_count);
MWS_INTERNAL switch_status_t mws_stop_registered_stream(
		switch_core_session_t *session,
		mws_stream_t *stream_context);

/* mws_media_bug.c */
MWS_INTERNAL switch_media_bug_flag_t mws_media_bug_flags(void);
MWS_INTERNAL switch_bool_t mws_media_bug_callback(
		switch_media_bug_t *bug,
		void *user_data,
		switch_abc_type_t type);
MWS_INTERNAL switch_status_t mws_on_channel_recv_dtmf(
		switch_core_session_t *session,
		const switch_dtmf_t *dtmf,
		switch_dtmf_direction_t direction);
MWS_INTERNAL void mws_channel_sync_dtmf_hook(
		switch_core_session_t *session,
		mws_channel_t *channel_context);
MWS_INTERNAL const char *mws_queue_outbound_message(
		mws_stream_t *stream_context,
		const char *message,
		switch_size_t message_length);

/* mws_transport_worker.c */
MWS_INTERNAL void mws_wake_transport_worker(mws_transport_worker_t *worker);
MWS_INTERNAL switch_status_t mws_start_api_command_worker(switch_memory_pool_t *pool);
MWS_INTERNAL switch_status_t mws_stop_api_command_worker(void);
MWS_INTERNAL uint32_t mws_calculate_reconnect_delay_ms(mws_stream_t *stream_context);
MWS_INTERNAL switch_status_t mws_start_transport_workers(switch_memory_pool_t *pool);
MWS_INTERNAL switch_status_t mws_start_stream_worker(mws_stream_t *stream_context);
MWS_INTERNAL switch_status_t mws_request_stream_worker_stop(
		mws_stream_t *stream_context);
MWS_INTERNAL switch_status_t mws_wait_for_stream_worker_stop(
		mws_stream_t *stream_context);
MWS_INTERNAL switch_status_t mws_stop_stream_worker(mws_stream_t *stream_context);
MWS_INTERNAL switch_status_t mws_clear_stream_worker(
		mws_stream_t *stream_context,
		uint64_t *discarded_sample_count);
MWS_INTERNAL uint64_t mws_stream_playback_queued_duration_us(
		mws_stream_t *stream_context,
		uint32_t playback_sample_rate);
MWS_INTERNAL switch_status_t mws_stop_transport_workers(void);

/* mws_api.c */
MWS_INTERNAL void mws_register_interfaces(
		switch_loadable_module_interface_t **module_interface);

#endif
