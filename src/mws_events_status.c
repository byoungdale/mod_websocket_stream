#include "mws_internal.h"

const char *mws_transport_state_name(mws_transport_state_t state)
{
	switch (state) {
	case MWS_TRANSPORT_NEW:
		return "new";
	case MWS_TRANSPORT_CONNECTING:
		return "connecting";
	case MWS_TRANSPORT_OPEN:
		return "open";
	case MWS_TRANSPORT_RECONNECTING:
		return "reconnecting";
	case MWS_TRANSPORT_CLOSED:
		return "closed";
	case MWS_TRANSPORT_FAILED:
		return "failed";
	default:
		return "unknown";
	}
}

const char *mws_playback_state_name(mws_playback_state_t state)
{
	switch (state) {
	case MWS_PLAYBACK_BUFFERING:
		return "buffering";
	case MWS_PLAYBACK_PLAYING:
		return "playing";
	default:
		return "unknown";
	}
}

static void add_playback_rate_event_headers(
		switch_event_t *event,
		const mws_stream_statistics_t *statistics)
{
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Queued-Duration-Us",
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_queued_duration_us);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Rate-Target-Queue-Us",
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_rate_target_queue_us);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Rate-Filtered-Queue-Us",
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_rate_filtered_queue_us);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Rate-Adjustment-Ppm",
			"%d",
			statistics->playback_rate_adjustment_ppm);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Rate-Maximum-Adjustment-Ppm",
			"%u",
			statistics->playback_rate_maximum_adjustment_ppm);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Rate-Updates",
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_rate_updates);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Rate-Limit-Duration-Us",
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_rate_limit_duration_us);
}

static void add_playback_timing_event_headers(
		switch_event_t *event,
		const mws_stream_statistics_t *statistics)
{
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Callback-Max-Lateness-Us",
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_callback_max_lateness_us);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Callback-Gap-Intervals",
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_callback_gap_intervals);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Module-Dispatch-Max-Delay-Us",
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_module_dispatch_max_delay_us);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Underflow-With-Source-Audio-Count",
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_underflow_with_source_audio_count);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Observation-Snapshot-Misses",
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_observation_snapshot_misses);
	switch_event_add_header_string(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-WebSocket-Audio-Seen",
			statistics->playback_websocket_audio_seen ? "true" : "false");
	switch_event_add_header_string(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Buffer-Write-Seen",
			statistics->playback_buffer_write_seen ? "true" : "false");
	switch_event_add_header_string(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Worker-Visit-Seen",
			statistics->playback_worker_visit_seen ? "true" : "false");
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-WebSocket-Audio-Age-Us",
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_websocket_audio_age_us);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Buffer-Write-Age-Us",
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_buffer_write_age_us);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Worker-Visit-Age-Us",
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_worker_visit_age_us);
	switch_event_add_header_string(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Max-Gap-Observation-Valid",
			statistics->playback_maximum_gap.valid ? "true" : "false");
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Max-Gap-Observed-At-Monotonic-Us",
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_maximum_gap.observed_at_monotonic_us);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Max-Gap-Age-Us",
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_maximum_gap.observation_age_us);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Max-Gap-Callback-Interval-Us",
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_maximum_gap.callback_entry_interval_us);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Max-Gap-Expected-Interval-Us",
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_maximum_gap.callback_expected_interval_us);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Max-Gap-Lateness-Us",
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_maximum_gap.callback_lateness_us);
	switch_event_add_header_string(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Max-Gap-State",
			mws_playback_state_name((mws_playback_state_t)
				statistics->playback_maximum_gap.playback_state));
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Max-Gap-Dispatch-Delay-Us",
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_maximum_gap.module_dispatch_delay_us);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Max-Gap-Source-Queued-Bytes",
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_maximum_gap.source_queued_bytes);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Max-Gap-Queued-Bytes",
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_maximum_gap.playback_queued_bytes);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Max-Gap-WebSocket-Audio-Age-Us",
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_maximum_gap.websocket_audio_age_us);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Max-Gap-Buffer-Write-Age-Us",
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_maximum_gap.playback_buffer_write_age_us);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Max-Gap-Worker-Visit-Age-Us",
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_maximum_gap.worker_visit_age_us);
	switch_event_add_header_string(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Max-Gap-WebSocket-Audio-Seen",
			statistics->playback_maximum_gap.websocket_audio_seen ?
				"true" : "false");
	switch_event_add_header_string(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Max-Gap-Buffer-Write-Seen",
			statistics->playback_maximum_gap.playback_buffer_write_seen ?
				"true" : "false");
	switch_event_add_header_string(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Max-Gap-Worker-Visit-Seen",
			statistics->playback_maximum_gap.worker_visit_seen ?
				"true" : "false");
	switch_event_add_header_string(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Underflow-Observation-Valid",
			statistics->playback_last_underflow.valid ? "true" : "false");
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Underflow-Observed-At-Monotonic-Us",
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_last_underflow.observed_at_monotonic_us);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Underflow-Age-Us",
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_last_underflow.observation_age_us);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Underflow-Callback-Interval-Us",
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_last_underflow.callback_entry_interval_us);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Underflow-Expected-Interval-Us",
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_last_underflow.callback_expected_interval_us);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Underflow-Callback-Lateness-Us",
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_last_underflow.callback_lateness_us);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Underflow-Dispatch-Delay-Us",
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_last_underflow.module_dispatch_delay_us);
	switch_event_add_header_string(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Underflow-State",
			mws_playback_state_name((mws_playback_state_t)
				statistics->playback_last_underflow.playback_state));
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Underflow-Source-Queued-Bytes",
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_last_underflow.source_queued_bytes);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Underflow-Queued-Bytes",
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_last_underflow.playback_queued_bytes);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Underflow-WebSocket-Audio-Age-Us",
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_last_underflow.websocket_audio_age_us);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Underflow-Buffer-Write-Age-Us",
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_last_underflow.playback_buffer_write_age_us);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Underflow-Worker-Visit-Age-Us",
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_last_underflow.worker_visit_age_us);
	switch_event_add_header_string(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Underflow-WebSocket-Audio-Seen",
			statistics->playback_last_underflow.websocket_audio_seen ?
				"true" : "false");
	switch_event_add_header_string(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Underflow-Buffer-Write-Seen",
			statistics->playback_last_underflow.playback_buffer_write_seen ?
				"true" : "false");
	switch_event_add_header_string(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Underflow-Worker-Visit-Seen",
			statistics->playback_last_underflow.worker_visit_seen ?
				"true" : "false");
}

static void add_channel_event_data(
		switch_event_t *event,
		const char *session_uuid)
{
	switch_core_session_t *session =
			switch_core_session_locate(session_uuid);

	if (session) {
		switch_channel_event_set_data(
				switch_core_session_get_channel(session),
				event);
		switch_core_session_rwunlock(session);
		return;
	}
	switch_event_add_header_string(
			event,
			SWITCH_STACK_BOTTOM,
			"Unique-ID",
			session_uuid);
}

/* Reports who closed the connection and, for the peer, its close frame. */
static void add_close_event_headers(
		switch_event_t *event,
		switch_bool_t peer_close_received,
		const uint8_t *payload,
		switch_size_t payload_length)
{
	char close_text[MWS_WEBSOCKET_MAXIMUM_CLOSE_PAYLOAD_BYTES + 1];

	switch_event_add_header_string(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Close-Initiator",
			peer_close_received ? "peer" : "module");
	if (!peer_close_received || payload_length < 2) {
		return;
	}

	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Close-Code",
			"%u",
			(unsigned int) (((unsigned int) payload[0] << 8) | payload[1]));
	if (payload_length > 2) {
		memcpy(close_text, payload + 2, payload_length - 2);
		close_text[payload_length - 2] = '\0';
		switch_event_add_header_string(
				event,
				SWITCH_STACK_BOTTOM,
				"WebSocket-Stream-Close-Text",
				close_text);
	}
}

typedef enum {
	MWS_EVENT_TASK_TRANSPORT = 1,
	MWS_EVENT_TASK_TERMINAL_RESULT,
	MWS_EVENT_TASK_STATISTICS,
	MWS_EVENT_TASK_PLAYBACK_OVERFLOW,
	MWS_EVENT_TASK_MESSAGE
} mws_event_task_type_t;

struct mws_event_task_s {
	mws_event_task_type_t type;
	char session_uuid[SWITCH_UUID_FORMATTED_LENGTH + 1];
	char stream_id[SWITCH_UUID_FORMATTED_LENGTH + 1];
	mws_stream_statistics_t statistics;
	mws_transport_state_t state;
	CURLcode curl_result;
	CURLMcode multi_result;
	char error_message[CURL_ERROR_SIZE];
	uint32_t consecutive_reconnect_attempts;
	uint64_t reconnect_attempt_count;
	int reconnect_attempt_limit;
	uint32_t reconnect_delay_ms;
	switch_bool_t peer_close_received;
	uint8_t close_frame_payload[MWS_WEBSOCKET_MAXIMUM_CLOSE_PAYLOAD_BYTES];
	switch_size_t close_frame_payload_length_bytes;
	switch_bool_t update_channel_variables;
	uint64_t terminal_sequence;
	int target_sample_rate;
	mws_channel_to_websocket_t channel_to_websocket;
	mws_websocket_to_channel_t websocket_to_channel;
	uint64_t dropped_samples;
	char *url;
	char event_name[MWS_MAXIMUM_MESSAGE_EVENT_NAME_BYTES + 1];
	char *body;
	struct mws_event_task_s *queued_prev;
	struct mws_event_task_s *queued_next;
};

static mws_event_task_t event_stop_task;

static void free_event_task(mws_event_task_t *task)
{
	if (!task || task == &event_stop_task) {
		return;
	}
	switch_safe_free(task->url);
	switch_safe_free(task->body);
	free(task);
}

static void insert_queued_event_task_locked(mws_event_task_t *task)
{
	task->queued_prev = NULL;
	task->queued_next = mws_globals.queued_event_tasks;
	if (mws_globals.queued_event_tasks) {
		mws_globals.queued_event_tasks->queued_prev = task;
	}
	mws_globals.queued_event_tasks = task;
}

static void remove_queued_event_task_locked(mws_event_task_t *task)
{
	if (task->queued_prev) {
		task->queued_prev->queued_next = task->queued_next;
	} else if (mws_globals.queued_event_tasks == task) {
		mws_globals.queued_event_tasks = task->queued_next;
	}
	if (task->queued_next) {
		task->queued_next->queued_prev = task->queued_prev;
	}
	task->queued_prev = NULL;
	task->queued_next = NULL;
}

static switch_status_t enqueue_event_task(mws_event_task_t *task)
{
	switch_status_t status = SWITCH_STATUS_FALSE;

	if (!task) {
		atomic_fetch_add_explicit(
				&mws_globals.event_queue_dropped_count,
				1,
				memory_order_relaxed);
		return SWITCH_STATUS_MEMERR;
	}

	switch_mutex_lock(mws_globals.event_worker_mutex);
	if (mws_globals.event_worker_running &&
			!mws_globals.event_worker_stopping) {
		uint32_t queue_limit =
				task->type == MWS_EVENT_TASK_TERMINAL_RESULT ?
				(MWS_EVENT_QUEUE_CAPACITY + MWS_EVENT_TERMINAL_RESERVE) :
				MWS_EVENT_QUEUE_CAPACITY;

		if (mws_globals.event_tasks_queued < queue_limit) {
			insert_queued_event_task_locked(task);
			mws_globals.event_tasks_queued++;
			status = switch_queue_trypush(mws_globals.event_tasks, task);
			if (status != SWITCH_STATUS_SUCCESS) {
				remove_queued_event_task_locked(task);
				mws_globals.event_tasks_queued--;
			}
		}
	}
	switch_mutex_unlock(mws_globals.event_worker_mutex);

	if (status != SWITCH_STATUS_SUCCESS) {
		atomic_fetch_add_explicit(
				&mws_globals.event_queue_dropped_count,
				1,
				memory_order_relaxed);
		free_event_task(task);
	}

	return status;
}

static switch_event_t *build_transport_event(
		const mws_event_task_t *task,
		switch_core_session_t *session_override,
		switch_bool_t session_looked_up)
{
	switch_event_t *event = NULL;

	if (switch_event_create_subclass(
			&event,
			SWITCH_EVENT_CUSTOM,
			MWS_TRANSPORT_EVENT_SUBCLASS) != SWITCH_STATUS_SUCCESS) {
		return NULL;
	}

	if (session_looked_up) {
		if (session_override) {
			switch_channel_event_set_data(
					switch_core_session_get_channel(session_override),
					event);
		} else {
			switch_event_add_header_string(
					event,
					SWITCH_STACK_BOTTOM,
					"Unique-ID",
					task->session_uuid);
		}
	} else {
		add_channel_event_data(event, task->session_uuid);
	}
	switch_event_add_header_string(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-ID",
			task->stream_id);
	switch_event_add_header_string(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-State",
			mws_transport_state_name(task->state));
	switch_event_add_header_string(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-State",
			mws_playback_state_name(task->statistics.playback_state));
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Curl-Code",
			"%d",
			(int) task->curl_result);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Multi-Code",
			"%d",
			(int) task->multi_result);
	switch_event_add_header_string(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Curl-Error",
			zstr(task->error_message) ? "unknown" : task->error_message);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Reconnect-Attempt",
			"%u",
			task->consecutive_reconnect_attempts);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Reconnect-Attempts-Total",
			"%" SWITCH_UINT64_T_FMT,
			task->reconnect_attempt_count);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Reconnect-Attempt-Limit",
			"%d",
			task->reconnect_attempt_limit);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Reconnect-Delay-Ms",
			"%u",
			task->reconnect_delay_ms);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Captured-Drop-Events",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.captured_drop_events);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Captured-Dropped-Bytes",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.captured_dropped_bytes);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Source-Queued-Bytes",
			"%" SWITCH_SIZE_T_FMT,
			task->statistics.playback_source_queued_bytes);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Source-Capacity-Bytes",
			"%" SWITCH_SIZE_T_FMT,
			task->statistics.playback_source_capacity_bytes);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Source-Dropped-Samples",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_source_dropped_samples);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Received-Samples",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_received_samples);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Buffered-Samples",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_buffered_samples);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Mixed-Samples",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_mixed_samples);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Dropped-Samples",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_dropped_samples);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Peak-Queued-Bytes",
			"%" SWITCH_SIZE_T_FMT,
			task->statistics.playback_peak_queued_bytes);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Capacity-Bytes",
			"%" SWITCH_SIZE_T_FMT,
			task->statistics.playback_capacity_bytes);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Underflow-Frames",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_underflow_frames);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Invalid-Frames",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_invalid_frames);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Callbacks",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_callbacks);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Requested-Samples",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_requested_samples);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Callback-Intervals",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_callback_intervals);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Callback-Interval-Total-Us",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_callback_interval_total_us);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Callback-Max-Interval-Us",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_callback_max_interval_us);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Deferred-Callbacks",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_deferred_callbacks);

	if (task->state == MWS_TRANSPORT_CLOSED) {
		add_close_event_headers(
				event,
				task->peer_close_received,
				task->close_frame_payload,
				task->close_frame_payload_length_bytes);
	}
	add_playback_rate_event_headers(event, &task->statistics);
	add_playback_timing_event_headers(event, &task->statistics);

	return event;
}

static void fire_transport_event_object(switch_event_t *event)
{
	switch_status_t event_status;

	if (!event) {
		return;
	}
	event_status = switch_event_fire(&event);
	if (event_status == SWITCH_STATUS_SUCCESS) {
		atomic_fetch_add_explicit(
				&mws_globals.transport_event_count,
				1,
				memory_order_relaxed);
	} else if (event) {
		switch_event_destroy(&event);
	}
}

static void dispatch_transport_event(const mws_event_task_t *task)
{
	switch_event_t *event = build_transport_event(task, NULL, SWITCH_FALSE);

	fire_transport_event_object(event);
}

static void dispatch_statistics_event(const mws_event_task_t *task)
{
	switch_event_t *event = NULL;
	const char *channel_to_websocket;
	const char *websocket_to_channel;
	switch_status_t event_status;

	channel_to_websocket = switch_xml_config_enum_int2str(
			mws_channel_to_websocket_options,
			task->channel_to_websocket);
	websocket_to_channel = switch_xml_config_enum_int2str(
			mws_websocket_to_channel_options,
			task->websocket_to_channel);

	if (switch_event_create_subclass(
			&event,
			SWITCH_EVENT_CUSTOM,
			MWS_STATISTICS_EVENT_SUBCLASS) != SWITCH_STATUS_SUCCESS) {
		return;
	}

	switch_event_add_header_string(
			event,
			SWITCH_STACK_BOTTOM,
			"Unique-ID",
			task->session_uuid);
	switch_event_add_header_string(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-ID",
			task->stream_id);
	switch_event_add_header_string(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-State",
			mws_transport_state_name(task->statistics.transport_state));
	switch_event_add_header_string(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-State",
			mws_playback_state_name(task->statistics.playback_state));
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Target-Rate-Hz",
			"%d",
			task->target_sample_rate);
	switch_event_add_header_string(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Channel-To-WebSocket",
			channel_to_websocket ? channel_to_websocket : "unknown");
	switch_event_add_header_string(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-WebSocket-To-Channel",
			websocket_to_channel ? websocket_to_channel : "unknown");
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Captured-Queued-Bytes",
			"%" SWITCH_SIZE_T_FMT,
			task->statistics.captured_queued_bytes);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Captured-Capacity-Bytes",
			"%" SWITCH_SIZE_T_FMT,
			task->statistics.captured_capacity_bytes);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Fallback-Queued-Bytes",
			"%" SWITCH_SIZE_T_FMT,
			task->statistics.fallback_queued_bytes);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Source-Queued-Bytes",
			"%" SWITCH_SIZE_T_FMT,
			task->statistics.playback_source_queued_bytes);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Source-Capacity-Bytes",
			"%" SWITCH_SIZE_T_FMT,
			task->statistics.playback_source_capacity_bytes);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Queued-Bytes",
			"%" SWITCH_SIZE_T_FMT,
			task->statistics.playback_queued_bytes);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Capacity-Bytes",
			"%" SWITCH_SIZE_T_FMT,
			task->statistics.playback_capacity_bytes);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Peak-Queued-Bytes",
			"%" SWITCH_SIZE_T_FMT,
			task->statistics.playback_peak_queued_bytes);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Captured-Drop-Events",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.captured_drop_events);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Captured-Dropped-Bytes",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.captured_dropped_bytes);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Received-Samples",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_received_samples);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Source-Dropped-Samples",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_source_dropped_samples);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Buffered-Samples",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_buffered_samples);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Mixed-Samples",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_mixed_samples);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Dropped-Samples",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_dropped_samples);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Underflow-Frames",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_underflow_frames);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Invalid-Frames",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_invalid_frames);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Callbacks",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_callbacks);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Requested-Samples",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_requested_samples);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Callback-Intervals",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_callback_intervals);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Callback-Interval-Total-Us",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_callback_interval_total_us);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Callback-Max-Interval-Us",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_callback_max_interval_us);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Deferred-Callbacks",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_deferred_callbacks);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Reconnect-Attempt",
			"%u",
			task->statistics.consecutive_reconnect_attempts);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Reconnect-Attempts-Total",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.reconnect_attempt_count);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Reconnect-Successes",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.reconnect_success_count);

	add_playback_rate_event_headers(event, &task->statistics);
	add_playback_timing_event_headers(event, &task->statistics);
	event_status = switch_event_fire(&event);
	if (event_status == SWITCH_STATUS_SUCCESS) {
		atomic_fetch_add_explicit(
				&mws_globals.statistics_event_count,
				1,
				memory_order_relaxed);
	} else if (event) {
		switch_event_destroy(&event);
	}
}

static void dispatch_playback_overflow_event(const mws_event_task_t *task)
{
	switch_event_t *event = NULL;
	const char *channel_to_websocket;
	const char *websocket_to_channel;
	switch_status_t event_status;

	channel_to_websocket = switch_xml_config_enum_int2str(
			mws_channel_to_websocket_options,
			task->channel_to_websocket);
	websocket_to_channel = switch_xml_config_enum_int2str(
			mws_websocket_to_channel_options,
			task->websocket_to_channel);

	if (switch_event_create_subclass(
			&event,
			SWITCH_EVENT_CUSTOM,
			MWS_ERROR_EVENT_SUBCLASS) != SWITCH_STATUS_SUCCESS) {
		return;
	}

	add_channel_event_data(event, task->session_uuid);
	switch_event_add_header_string(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-ID",
			task->stream_id);
	switch_event_add_header_string(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Error",
			MWS_PLAYBACK_BUFFER_OVERFLOW_ERROR);
	switch_event_add_header_string(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Error-Message",
			"Playback buffer full; oldest audio discarded");
	switch_event_add_header_string(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-URL",
			task->url ? task->url : "");
	switch_event_add_header_string(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-State",
			mws_transport_state_name(task->statistics.transport_state));
	switch_event_add_header_string(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-State",
			mws_playback_state_name(task->statistics.playback_state));
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Target-Rate-Hz",
			"%d",
			task->target_sample_rate);
	switch_event_add_header_string(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Channel-To-WebSocket",
			channel_to_websocket ? channel_to_websocket : "unknown");
	switch_event_add_header_string(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-WebSocket-To-Channel",
			websocket_to_channel ? websocket_to_channel : "unknown");
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Dropped-Samples-This-Event",
			"%" SWITCH_UINT64_T_FMT,
			task->dropped_samples);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Source-Queued-Bytes",
			"%" SWITCH_SIZE_T_FMT,
			task->statistics.playback_source_queued_bytes);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Source-Capacity-Bytes",
			"%" SWITCH_SIZE_T_FMT,
			task->statistics.playback_source_capacity_bytes);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Source-Dropped-Samples",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_source_dropped_samples);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Queued-Bytes",
			"%" SWITCH_SIZE_T_FMT,
			task->statistics.playback_queued_bytes);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Capacity-Bytes",
			"%" SWITCH_SIZE_T_FMT,
			task->statistics.playback_capacity_bytes);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Peak-Queued-Bytes",
			"%" SWITCH_SIZE_T_FMT,
			task->statistics.playback_peak_queued_bytes);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Received-Samples",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_received_samples);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Buffered-Samples",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_buffered_samples);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Mixed-Samples",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_mixed_samples);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Dropped-Samples",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_dropped_samples);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Underflow-Frames",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_underflow_frames);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Callbacks",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_callbacks);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Requested-Samples",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_requested_samples);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Callback-Intervals",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_callback_intervals);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Callback-Interval-Total-Us",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_callback_interval_total_us);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Callback-Max-Interval-Us",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_callback_max_interval_us);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Deferred-Callbacks",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_deferred_callbacks);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Playback-Invalid-Frames",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.playback_invalid_frames);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Captured-Queued-Bytes",
			"%" SWITCH_SIZE_T_FMT,
			task->statistics.captured_queued_bytes);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Captured-Capacity-Bytes",
			"%" SWITCH_SIZE_T_FMT,
			task->statistics.captured_capacity_bytes);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Captured-Drop-Events",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.captured_drop_events);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Captured-Dropped-Bytes",
			"%" SWITCH_UINT64_T_FMT,
			task->statistics.captured_dropped_bytes);
	switch_event_add_header(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Curl-Code",
			"%d",
			(int) task->curl_result);
	switch_event_add_header_string(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Curl-Error",
			zstr(task->error_message) ? "none" : task->error_message);

	add_playback_rate_event_headers(event, &task->statistics);
	add_playback_timing_event_headers(event, &task->statistics);
	event_status = switch_event_fire(&event);
	if (event_status == SWITCH_STATUS_SUCCESS) {
		atomic_fetch_add_explicit(
				&mws_globals.error_event_count,
				1,
				memory_order_relaxed);
	} else if (event) {
		switch_event_destroy(&event);
	}
}

static void dispatch_message_event(const mws_event_task_t *task)
{
	switch_event_t *event = NULL;
	switch_status_t status;

	if (switch_event_create_subclass(
			&event,
			SWITCH_EVENT_CUSTOM,
			MWS_MESSAGE_EVENT_SUBCLASS) != SWITCH_STATUS_SUCCESS) {
		return;
	}

	add_channel_event_data(event, task->session_uuid);
	switch_event_add_header_string(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-ID",
			task->stream_id);
	switch_event_add_header_string(
			event,
			SWITCH_STACK_BOTTOM,
			"WebSocket-Stream-Message-Event",
			task->event_name);
	switch_event_add_body(event, "%s", task->body ? task->body : "");

	status = switch_event_fire(&event);
	if (status == SWITCH_STATUS_SUCCESS) {
		atomic_fetch_add_explicit(
				&mws_globals.message_event_count,
				1,
				memory_order_relaxed);
	} else if (event) {
		switch_event_destroy(&event);
	}
}

/*
 * A JSON object with a string "event" member. "clear" discards queued
 * WebSocket audio on this stream; any other name is fired as a
 * mod_websocket_stream::message event carrying the original JSON as its body.
 */
static void set_optional_channel_uint64_variable(
		switch_channel_t *channel,
		const char *name,
		bool available,
		uint64_t value)
{
	if (available) {
		switch_channel_set_variable_printf(
				channel,
				name,
				"%" SWITCH_UINT64_T_FMT,
				value);
	} else {
		switch_channel_set_variable(channel, name, NULL);
	}
}

static void set_final_stream_statistics_variables(
		switch_channel_t *channel,
		int target_sample_rate,
		const mws_stream_statistics_t *statistics)
{
	switch_channel_set_variable_printf(
			channel,
			MWS_LAST_TARGET_RATE_HZ_VARIABLE,
			"%d",
			target_sample_rate);
	switch_channel_set_variable_printf(
			channel,
			MWS_LAST_CAPTURED_DROP_EVENTS_VARIABLE,
			"%" SWITCH_UINT64_T_FMT,
			statistics->captured_drop_events);
	switch_channel_set_variable_printf(
			channel,
			MWS_LAST_CAPTURED_DROPPED_BYTES_VARIABLE,
			"%" SWITCH_UINT64_T_FMT,
			statistics->captured_dropped_bytes);
	switch_channel_set_variable_printf(
			channel,
			MWS_LAST_PLAYBACK_RECEIVED_SAMPLES_VARIABLE,
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_received_samples);
	switch_channel_set_variable_printf(
			channel,
			MWS_LAST_PLAYBACK_SOURCE_DROPPED_SAMPLES_VARIABLE,
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_source_dropped_samples);
	switch_channel_set_variable_printf(
			channel,
			MWS_LAST_PLAYBACK_SOURCE_CAPACITY_BYTES_VARIABLE,
			"%" SWITCH_SIZE_T_FMT,
			statistics->playback_source_capacity_bytes);
	switch_channel_set_variable_printf(
			channel,
			MWS_LAST_PLAYBACK_BUFFERED_SAMPLES_VARIABLE,
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_buffered_samples);
	switch_channel_set_variable_printf(
			channel,
			MWS_LAST_PLAYBACK_MIXED_SAMPLES_VARIABLE,
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_mixed_samples);
	switch_channel_set_variable_printf(
			channel,
			MWS_LAST_PLAYBACK_DROPPED_SAMPLES_VARIABLE,
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_dropped_samples);
	switch_channel_set_variable_printf(
			channel,
			MWS_LAST_PLAYBACK_PEAK_QUEUED_BYTES_VARIABLE,
			"%" SWITCH_SIZE_T_FMT,
			statistics->playback_peak_queued_bytes);
	switch_channel_set_variable_printf(
			channel,
			MWS_LAST_PLAYBACK_CAPACITY_BYTES_VARIABLE,
			"%" SWITCH_SIZE_T_FMT,
			statistics->playback_capacity_bytes);
	switch_channel_set_variable_printf(
			channel,
			MWS_LAST_PLAYBACK_UNDERFLOW_FRAMES_VARIABLE,
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_underflow_frames);
	switch_channel_set_variable_printf(
			channel,
			MWS_LAST_PLAYBACK_INVALID_FRAMES_VARIABLE,
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_invalid_frames);
	switch_channel_set_variable_printf(
			channel,
			MWS_LAST_PLAYBACK_RATE_ADJUSTMENT_PPM_VARIABLE,
			"%d",
			statistics->playback_rate_adjustment_ppm);
	switch_channel_set_variable_printf(
			channel,
			MWS_LAST_PLAYBACK_RATE_MAXIMUM_ADJUSTMENT_PPM_VARIABLE,
			"%u",
			statistics->playback_rate_maximum_adjustment_ppm);
	switch_channel_set_variable_printf(
			channel,
			MWS_LAST_PLAYBACK_RATE_FILTERED_QUEUE_US_VARIABLE,
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_rate_filtered_queue_us);
	switch_channel_set_variable_printf(
			channel,
			MWS_LAST_PLAYBACK_RATE_TARGET_QUEUE_US_VARIABLE,
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_rate_target_queue_us);
	switch_channel_set_variable_printf(
			channel,
			MWS_LAST_PLAYBACK_RATE_UPDATES_VARIABLE,
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_rate_updates);
	switch_channel_set_variable_printf(
			channel,
			MWS_LAST_PLAYBACK_RATE_LIMIT_DURATION_US_VARIABLE,
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_rate_limit_duration_us);
	switch_channel_set_variable_printf(
			channel,
			MWS_LAST_PLAYBACK_CALLBACK_MAX_LATENESS_US_VARIABLE,
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_callback_max_lateness_us);
	switch_channel_set_variable_printf(
			channel,
			MWS_LAST_PLAYBACK_CALLBACK_GAP_INTERVALS_VARIABLE,
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_callback_gap_intervals);
	switch_channel_set_variable_printf(
			channel,
			MWS_LAST_PLAYBACK_MODULE_DISPATCH_MAX_DELAY_US_VARIABLE,
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_module_dispatch_max_delay_us);
	switch_channel_set_variable_printf(
			channel,
			MWS_LAST_PLAYBACK_UNDERFLOW_WITH_SOURCE_AUDIO_COUNT_VARIABLE,
			"%" SWITCH_UINT64_T_FMT,
			statistics->playback_underflow_with_source_audio_count);

	set_optional_channel_uint64_variable(
			channel,
			MWS_LAST_PLAYBACK_MAX_GAP_AGE_US_VARIABLE,
			statistics->playback_maximum_gap.valid,
			statistics->playback_maximum_gap.observation_age_us);
	set_optional_channel_uint64_variable(
			channel,
			MWS_LAST_PLAYBACK_MAX_GAP_LATENESS_US_VARIABLE,
			statistics->playback_maximum_gap.valid,
			statistics->playback_maximum_gap.callback_lateness_us);
	set_optional_channel_uint64_variable(
			channel,
			MWS_LAST_PLAYBACK_MAX_GAP_DISPATCH_DELAY_US_VARIABLE,
			statistics->playback_maximum_gap.valid,
			statistics->playback_maximum_gap.module_dispatch_delay_us);
	set_optional_channel_uint64_variable(
			channel,
			MWS_LAST_PLAYBACK_MAX_GAP_SOURCE_QUEUED_BYTES_VARIABLE,
			statistics->playback_maximum_gap.valid,
			statistics->playback_maximum_gap.source_queued_bytes);
	set_optional_channel_uint64_variable(
			channel,
			MWS_LAST_PLAYBACK_MAX_GAP_QUEUED_BYTES_VARIABLE,
			statistics->playback_maximum_gap.valid,
			statistics->playback_maximum_gap.playback_queued_bytes);

	set_optional_channel_uint64_variable(
			channel,
			MWS_LAST_PLAYBACK_UNDERFLOW_AGE_US_VARIABLE,
			statistics->playback_last_underflow.valid,
			statistics->playback_last_underflow.observation_age_us);
	set_optional_channel_uint64_variable(
			channel,
			MWS_LAST_PLAYBACK_UNDERFLOW_CALLBACK_LATENESS_US_VARIABLE,
			statistics->playback_last_underflow.valid,
			statistics->playback_last_underflow.callback_lateness_us);
	set_optional_channel_uint64_variable(
			channel,
			MWS_LAST_PLAYBACK_UNDERFLOW_DISPATCH_DELAY_US_VARIABLE,
			statistics->playback_last_underflow.valid,
			statistics->playback_last_underflow.module_dispatch_delay_us);
	set_optional_channel_uint64_variable(
			channel,
			MWS_LAST_PLAYBACK_UNDERFLOW_SOURCE_QUEUED_BYTES_VARIABLE,
			statistics->playback_last_underflow.valid,
			statistics->playback_last_underflow.source_queued_bytes);
	set_optional_channel_uint64_variable(
			channel,
			MWS_LAST_PLAYBACK_UNDERFLOW_QUEUED_BYTES_VARIABLE,
			statistics->playback_last_underflow.valid,
			statistics->playback_last_underflow.playback_queued_bytes);
	set_optional_channel_uint64_variable(
			channel,
			MWS_LAST_PLAYBACK_UNDERFLOW_WEBSOCKET_AUDIO_AGE_US_VARIABLE,
			statistics->playback_last_underflow.valid &&
				statistics->playback_last_underflow.websocket_audio_seen,
			statistics->playback_last_underflow.websocket_audio_age_us);
	set_optional_channel_uint64_variable(
			channel,
			MWS_LAST_PLAYBACK_UNDERFLOW_BUFFER_WRITE_AGE_US_VARIABLE,
			statistics->playback_last_underflow.valid &&
				statistics->playback_last_underflow.playback_buffer_write_seen,
			statistics->playback_last_underflow.playback_buffer_write_age_us);
	set_optional_channel_uint64_variable(
			channel,
			MWS_LAST_PLAYBACK_UNDERFLOW_WORKER_VISIT_AGE_US_VARIABLE,
			statistics->playback_last_underflow.valid &&
				statistics->playback_last_underflow.worker_visit_seen,
			statistics->playback_last_underflow.worker_visit_age_us);
}

static void apply_terminal_variables_to_session(
		switch_core_session_t *session,
		uint64_t terminal_sequence,
		const char *stream_id,
		mws_transport_state_t state,
		CURLcode curl_result,
		const char *error_message,
		int target_sample_rate,
		const mws_stream_statistics_t *statistics)
{
	switch_channel_t *channel;
	mws_channel_t *channel_context;
	char curl_code[32];

	if (!session || !statistics) {
		return;
	}

	channel = switch_core_session_get_channel(session);
	channel_context = switch_channel_get_private(
			channel,
			MWS_CHANNEL_CONTEXT_PRIVATE);
	if (channel_context) {
		switch_mutex_lock(channel_context->mutex);
		if (terminal_sequence &&
				terminal_sequence <= channel_context->last_terminal_sequence) {
			switch_mutex_unlock(channel_context->mutex);
			return;
		}
		if (terminal_sequence) {
			channel_context->last_terminal_sequence = terminal_sequence;
		}
	}

	switch_snprintf(
			curl_code,
			sizeof(curl_code),
			"%d",
			(int) curl_result);
	switch_channel_set_variable(
			channel,
			MWS_TRANSPORT_STATE_VARIABLE,
			mws_transport_state_name(state));
	switch_channel_set_variable(
			channel,
			MWS_CURL_CODE_VARIABLE,
			curl_code);
	switch_channel_set_variable(
			channel,
			MWS_CURL_ERROR_VARIABLE,
			zstr(error_message) ? "unknown" : error_message);
	switch_channel_set_variable(
			channel,
			MWS_LAST_STREAM_ID_VARIABLE,
			stream_id ? stream_id : "");
	set_final_stream_statistics_variables(
			channel,
			target_sample_rate,
			statistics);

	if (channel_context) {
		switch_mutex_unlock(channel_context->mutex);
	}
}

static void dispatch_terminal_result(const mws_event_task_t *task)
{
	switch_event_t *event = NULL;

	if (task->update_channel_variables) {
		switch_core_session_t *session =
				switch_core_session_locate(task->session_uuid);

		if (session) {
			apply_terminal_variables_to_session(
					session,
					task->terminal_sequence,
					task->stream_id,
					task->state,
					task->curl_result,
					task->error_message,
					task->target_sample_rate,
					&task->statistics);
			event = build_transport_event(task, session, SWITCH_TRUE);
			switch_core_session_rwunlock(session);
		} else {
			event = build_transport_event(task, NULL, SWITCH_TRUE);
		}
	} else {
		event = build_transport_event(task, NULL, SWITCH_FALSE);
	}

	fire_transport_event_object(event);
}

static void dispatch_event_task(const mws_event_task_t *task)
{
	switch (task->type) {
	case MWS_EVENT_TASK_TRANSPORT:
		dispatch_transport_event(task);
		break;
	case MWS_EVENT_TASK_TERMINAL_RESULT:
		dispatch_terminal_result(task);
		break;
	case MWS_EVENT_TASK_STATISTICS:
		dispatch_statistics_event(task);
		break;
	case MWS_EVENT_TASK_PLAYBACK_OVERFLOW:
		dispatch_playback_overflow_event(task);
		break;
	case MWS_EVENT_TASK_MESSAGE:
		dispatch_message_event(task);
		break;
	default:
		break;
	}
}

static void *SWITCH_THREAD_FUNC event_worker(
		switch_thread_t *thread,
		void *data)
{
	(void) thread;
	(void) data;

	for (;;) {
		mws_event_task_t *task = NULL;

		if (switch_queue_pop(
					mws_globals.event_tasks,
					(void **) &task) != SWITCH_STATUS_SUCCESS) {
			break;
		}
		if (task == &event_stop_task) {
			break;
		}
		if (!task) {
			continue;
		}

		switch_mutex_lock(mws_globals.event_worker_mutex);
		switch_assert(mws_globals.event_tasks_queued > 0);
		remove_queued_event_task_locked(task);
		mws_globals.event_tasks_queued--;
		switch_mutex_unlock(mws_globals.event_worker_mutex);

		dispatch_event_task(task);
		free_event_task(task);
	}

	switch_mutex_lock(mws_globals.event_worker_mutex);
	mws_globals.event_worker_running = SWITCH_FALSE;
	switch_mutex_unlock(mws_globals.event_worker_mutex);

	return NULL;
}

static void discard_queued_event_tasks(void)
{
	mws_event_task_t *task;

	switch_mutex_lock(mws_globals.event_worker_mutex);
	task = mws_globals.queued_event_tasks;
	mws_globals.queued_event_tasks = NULL;
	mws_globals.event_tasks_queued = 0;
	switch_mutex_unlock(mws_globals.event_worker_mutex);

	while (task) {
		mws_event_task_t *next_task = task->queued_next;

		task->queued_prev = NULL;
		task->queued_next = NULL;
		free_event_task(task);
		task = next_task;
	}
}

switch_status_t mws_start_event_worker(switch_memory_pool_t *pool)
{
	switch_threadattr_t *thread_attributes;
	switch_status_t status;

	if (switch_mutex_init(
				&mws_globals.event_worker_mutex,
				SWITCH_MUTEX_UNNESTED,
				pool) != SWITCH_STATUS_SUCCESS ||
			switch_queue_create(
				&mws_globals.event_tasks,
				MWS_EVENT_QUEUE_STORAGE_CAPACITY,
				pool) != SWITCH_STATUS_SUCCESS ||
			switch_threadattr_create(
				&thread_attributes,
				pool) != SWITCH_STATUS_SUCCESS) {
		return SWITCH_STATUS_FALSE;
	}

	switch_threadattr_detach_set(thread_attributes, 0);
	switch_threadattr_stacksize_set(
			thread_attributes,
			SWITCH_THREAD_STACKSIZE);
	memset(&event_stop_task, 0, sizeof(event_stop_task));
	mws_globals.event_worker_running = SWITCH_TRUE;
	mws_globals.event_worker_stopping = SWITCH_FALSE;
	mws_globals.event_stop_queued = SWITCH_FALSE;
	mws_globals.event_tasks_queued = 0;
	mws_globals.queued_event_tasks = NULL;

	status = switch_thread_create(
			&mws_globals.event_worker_thread,
			thread_attributes,
			event_worker,
			NULL,
			pool);
	if (status != SWITCH_STATUS_SUCCESS) {
		mws_globals.event_worker_thread = NULL;
		mws_globals.event_worker_running = SWITCH_FALSE;
		mws_globals.event_worker_stopping = SWITCH_TRUE;
	}

	return status;
}

switch_status_t mws_stop_event_worker(void)
{
	switch_thread_t *worker_thread;
	switch_status_t thread_status = SWITCH_STATUS_SUCCESS;
	switch_status_t status;

	if (!mws_globals.event_worker_mutex) {
		return SWITCH_STATUS_SUCCESS;
	}

	switch_mutex_lock(mws_globals.event_worker_mutex);
	worker_thread = mws_globals.event_worker_thread;
	if (!worker_thread) {
		switch_mutex_unlock(mws_globals.event_worker_mutex);
		return SWITCH_STATUS_SUCCESS;
	}
	mws_globals.event_worker_stopping = SWITCH_TRUE;
	if (mws_globals.event_stop_queued) {
		status = SWITCH_STATUS_SUCCESS;
	} else {
		status = switch_queue_trypush(
				mws_globals.event_tasks,
				&event_stop_task);
		if (status == SWITCH_STATUS_SUCCESS) {
			mws_globals.event_stop_queued = SWITCH_TRUE;
		}
	}
	switch_mutex_unlock(mws_globals.event_worker_mutex);

	if (status != SWITCH_STATUS_SUCCESS) {
		switch_queue_term(mws_globals.event_tasks);
	}

	status = switch_thread_join(&thread_status, worker_thread);
	if (status != SWITCH_STATUS_SUCCESS) {
		return status;
	}
	discard_queued_event_tasks();

	switch_mutex_lock(mws_globals.event_worker_mutex);
	mws_globals.event_worker_thread = NULL;
	mws_globals.event_worker_running = SWITCH_FALSE;
	mws_globals.event_stop_queued = SWITCH_FALSE;
	mws_globals.event_tasks_queued = 0;
	switch_mutex_unlock(mws_globals.event_worker_mutex);

	return thread_status;
}

static void populate_transport_task_snapshot(
		mws_event_task_t *task,
		mws_stream_t *stream_context,
		mws_transport_state_t state,
		CURLcode curl_result,
		CURLMcode multi_result,
		const char *error_message)
{
	switch_copy_string(
			task->session_uuid,
			stream_context->session_uuid,
			sizeof(task->session_uuid));
	switch_copy_string(
			task->stream_id,
			stream_context->stream_id,
			sizeof(task->stream_id));
	mws_snapshot_stream_statistics(stream_context, &task->statistics);
	task->state = state;
	task->curl_result = curl_result;
	task->multi_result = multi_result;
	switch_copy_string(
			task->error_message,
			zstr(error_message) ? "unknown" : error_message,
			sizeof(task->error_message));
	task->consecutive_reconnect_attempts =
			stream_context->consecutive_reconnect_attempts;
	task->reconnect_attempt_count = stream_context->reconnect_attempt_count;
	task->reconnect_attempt_limit = stream_context->reconnect_attempt_limit;
	task->reconnect_delay_ms = stream_context->consecutive_reconnect_attempts ?
			mws_calculate_reconnect_delay_ms(stream_context) : 0;
	if (state == MWS_TRANSPORT_CLOSED) {
		task->peer_close_received = stream_context->peer_close_received;
		task->close_frame_payload_length_bytes =
				stream_context->close_frame_payload_length_bytes;
		if (task->close_frame_payload_length_bytes >
				sizeof(task->close_frame_payload)) {
			task->close_frame_payload_length_bytes =
					sizeof(task->close_frame_payload);
		}
		if (task->close_frame_payload_length_bytes) {
			memcpy(
					task->close_frame_payload,
					stream_context->close_frame_payload,
					task->close_frame_payload_length_bytes);
		}
	}
}

void mws_worker_fire_transport_event(
		mws_stream_t *stream_context,
		mws_transport_state_t state,
		CURLcode curl_result,
		CURLMcode multi_result,
		const char *error_message)
{
	mws_event_task_t *task = calloc(1, sizeof(*task));

	if (!task) {
		atomic_fetch_add_explicit(
				&mws_globals.event_queue_dropped_count,
				1,
				memory_order_relaxed);
		return;
	}

	task->type = MWS_EVENT_TASK_TRANSPORT;
	populate_transport_task_snapshot(
			task,
			stream_context,
			state,
			curl_result,
			multi_result,
			error_message);
	(void) enqueue_event_task(task);
}

void mws_worker_fire_statistics_event(mws_stream_t *stream_context)
{
	mws_event_task_t *task = calloc(1, sizeof(*task));

	if (!task) {
		atomic_fetch_add_explicit(
				&mws_globals.event_queue_dropped_count,
				1,
				memory_order_relaxed);
		return;
	}

	task->type = MWS_EVENT_TASK_STATISTICS;
	switch_copy_string(
			task->session_uuid,
			stream_context->session_uuid,
			sizeof(task->session_uuid));
	switch_copy_string(
			task->stream_id,
			stream_context->stream_id,
			sizeof(task->stream_id));
	mws_snapshot_stream_statistics(stream_context, &task->statistics);
	task->target_sample_rate = stream_context->target_sample_rate;
	task->channel_to_websocket = stream_context->channel_to_websocket;
	task->websocket_to_channel = stream_context->websocket_to_channel;
	(void) enqueue_event_task(task);
}

void mws_worker_fire_playback_overflow_event(
		mws_stream_t *stream_context,
		uint64_t dropped_samples)
{
	mws_event_task_t *task = calloc(1, sizeof(*task));

	if (!task) {
		atomic_fetch_add_explicit(
				&mws_globals.event_queue_dropped_count,
				1,
				memory_order_relaxed);
		return;
	}

	task->type = MWS_EVENT_TASK_PLAYBACK_OVERFLOW;
	switch_copy_string(
			task->session_uuid,
			stream_context->session_uuid,
			sizeof(task->session_uuid));
	switch_copy_string(
			task->stream_id,
			stream_context->stream_id,
			sizeof(task->stream_id));
	task->url = strdup(
			stream_context->display_url ? stream_context->display_url : "");
	if (!task->url) {
		atomic_fetch_add_explicit(
				&mws_globals.event_queue_dropped_count,
				1,
				memory_order_relaxed);
		free_event_task(task);
		return;
	}
	mws_snapshot_stream_statistics(stream_context, &task->statistics);
	task->target_sample_rate = stream_context->target_sample_rate;
	task->channel_to_websocket = stream_context->channel_to_websocket;
	task->websocket_to_channel = stream_context->websocket_to_channel;
	task->dropped_samples = dropped_samples;
	task->curl_result = stream_context->curl_result;
	switch_copy_string(
			task->error_message,
			zstr(stream_context->curl_error) ? "none" :
			stream_context->curl_error,
			sizeof(task->error_message));
	(void) enqueue_event_task(task);
}

switch_status_t mws_worker_fire_message_event(
		mws_stream_t *stream_context,
		const char *event_name,
		const char *body)
{
	mws_event_task_t *task = calloc(1, sizeof(*task));
	switch_status_t status;

	if (!task) {
		atomic_fetch_add_explicit(
				&mws_globals.event_queue_dropped_count,
				1,
				memory_order_relaxed);
		return SWITCH_STATUS_MEMERR;
	}

	task->type = MWS_EVENT_TASK_MESSAGE;
	switch_copy_string(
			task->session_uuid,
			stream_context->session_uuid,
			sizeof(task->session_uuid));
	switch_copy_string(
			task->stream_id,
			stream_context->stream_id,
			sizeof(task->stream_id));
	switch_copy_string(
			task->event_name,
			event_name ? event_name : "",
			sizeof(task->event_name));
	task->body = strdup(body ? body : "");
	if (!task->body) {
		atomic_fetch_add_explicit(
				&mws_globals.event_queue_dropped_count,
				1,
				memory_order_relaxed);
		free_event_task(task);
		return SWITCH_STATUS_MEMERR;
	}

	status = enqueue_event_task(task);
	if (status == SWITCH_STATUS_SUCCESS) {
		atomic_fetch_add_explicit(
				&stream_context->message_event_count,
				1,
				memory_order_relaxed);
	}

	return status;
}

void mws_worker_report_terminal_result(
		mws_stream_t *stream_context,
		const char *error_message)
{
	mws_event_task_t *task;
	uint64_t terminal_sequence;

	if (stream_context->terminal_result_reported) {
		return;
	}
	stream_context->terminal_result_reported = SWITCH_TRUE;

	terminal_sequence = atomic_fetch_add_explicit(
			&mws_globals.next_terminal_sequence,
			1,
			memory_order_relaxed);
	stream_context->terminal_sequence = terminal_sequence;
	stream_context->terminal_snapshot_state =
			stream_context->transport_terminal_state;
	stream_context->terminal_snapshot_curl_result =
			stream_context->curl_result;
	switch_copy_string(
			stream_context->terminal_snapshot_error_message,
			zstr(error_message) ? "unknown" : error_message,
			sizeof(stream_context->terminal_snapshot_error_message));
	mws_snapshot_stream_statistics(
			stream_context,
			&stream_context->terminal_snapshot_statistics);
	stream_context->terminal_snapshot_valid = SWITCH_TRUE;

	task = calloc(1, sizeof(*task));
	if (!task) {
		atomic_fetch_add_explicit(
				&mws_globals.event_queue_dropped_count,
				1,
				memory_order_relaxed);
		return;
	}

	task->type = MWS_EVENT_TASK_TERMINAL_RESULT;
	task->update_channel_variables = mws_stream_is_registered(stream_context);
	task->terminal_sequence = terminal_sequence;
	task->target_sample_rate = stream_context->target_sample_rate;
	populate_transport_task_snapshot(
			task,
			stream_context,
			stream_context->terminal_snapshot_state,
			stream_context->terminal_snapshot_curl_result,
			stream_context->multi_result,
			stream_context->terminal_snapshot_error_message);
	task->statistics = stream_context->terminal_snapshot_statistics;
	(void) enqueue_event_task(task);
}

void mws_apply_stream_terminal_variables(
		switch_core_session_t *session,
		mws_stream_t *stream_context)
{
	if (!session || !stream_context || !stream_context->terminal_snapshot_valid) {
		return;
	}

	apply_terminal_variables_to_session(
			session,
			stream_context->terminal_sequence,
			stream_context->stream_id,
			stream_context->terminal_snapshot_state,
			stream_context->terminal_snapshot_curl_result,
			stream_context->terminal_snapshot_error_message,
			stream_context->target_sample_rate,
			&stream_context->terminal_snapshot_statistics);
}

void mws_snapshot_stream_statistics(
		mws_stream_t *stream_context,
		mws_stream_statistics_t *statistics)
{
	switch_time_t now = switch_mono_micro_time_now();
	uint64_t playback_rate_limit_updates;
	uint32_t playback_sample_rate;
	mws_captured_audio_buffer_statistics_t captured_audio_statistics;
	mws_playback_audio_resampler_statistics_t playback_resampler_statistics;
	mws_playback_timing_statistics_t playback_timing_statistics;

	memset(statistics, 0, sizeof(*statistics));

	switch_mutex_lock(mws_globals.worker_mutex);
	statistics->transport_state = stream_context->transport_state;
	statistics->consecutive_reconnect_attempts =
			stream_context->consecutive_reconnect_attempts;
	statistics->reconnect_attempt_count =
			stream_context->reconnect_attempt_count;
	statistics->reconnect_success_count =
			stream_context->reconnect_success_count;
	if (stream_context->transport_state == MWS_TRANSPORT_RECONNECTING &&
			stream_context->next_reconnect_at > now) {
		statistics->reconnect_in_ms = (uint64_t) (
				(stream_context->next_reconnect_at - now + 999) /
				1000);
	}
	switch_mutex_unlock(mws_globals.worker_mutex);

	memset(&captured_audio_statistics, 0, sizeof(captured_audio_statistics));
	if (stream_context->captured_audio_buffer_initialized) {
		mws_captured_audio_buffer_snapshot(
				&stream_context->captured_audio_buffer,
				&captured_audio_statistics);
	}
	statistics->captured_queued_bytes = captured_audio_statistics.queued_bytes;
	statistics->captured_capacity_bytes =
			captured_audio_statistics.capacity_bytes;
	statistics->fallback_queued_bytes =
			captured_audio_statistics.fallback_queued_bytes;
	statistics->captured_sample_rate = captured_audio_statistics.sample_rate;
	statistics->captured_channels = captured_audio_statistics.channels;
	statistics->captured_format_generation =
			captured_audio_statistics.format_generation;
	statistics->captured_invalid_frames =
			captured_audio_statistics.invalid_frames;
	statistics->captured_ring_lock_contentions =
			captured_audio_statistics.ring_lock_contentions;
	statistics->captured_fallback_drops =
			captured_audio_statistics.fallback_drops;
	statistics->captured_fallback_stores =
			captured_audio_statistics.fallback_stores;
	statistics->captured_fallback_overwrites =
			captured_audio_statistics.fallback_overwrites;
	statistics->captured_fallback_overwritten_bytes =
			captured_audio_statistics.fallback_overwritten_bytes;
	statistics->captured_fallback_abandoned_bytes =
			captured_audio_statistics.fallback_abandoned_bytes;
	statistics->captured_stale_ring_discarded_bytes =
			captured_audio_statistics.stale_ring_discarded_bytes;

	memset(&playback_resampler_statistics, 0,
			sizeof(playback_resampler_statistics));
	if (stream_context->playback_buffers_initialized) {
		statistics->playback_queued_bytes =
				mws_playback_audio_buffer_queued_bytes(
						&stream_context->playback_audio_buffer);
		statistics->playback_source_queued_bytes =
				mws_source_audio_buffer_queued_bytes(
						&stream_context->source_audio_buffer);
		statistics->playback_source_capacity_bytes =
				stream_context->source_audio_buffer.capacity_bytes;
		statistics->playback_capacity_bytes =
				mws_playback_audio_buffer_capacity_bytes(
						&stream_context->playback_audio_buffer);
		statistics->playback_peak_queued_bytes =
				atomic_load_explicit(
					&stream_context->playback_peak_queued_bytes,
					memory_order_relaxed);
		statistics->playback_state = atomic_load_explicit(
				&stream_context->playback_state,
				memory_order_acquire);
		playback_sample_rate = atomic_load_explicit(
				&stream_context->playback_sample_rate,
				memory_order_acquire);
		statistics->playback_queued_duration_us =
				mws_stream_playback_queued_duration_us(
					stream_context,
					playback_sample_rate);
		if (stream_context->playback_audio_resampler_initialized) {
			mws_playback_audio_resampler_snapshot(
					&stream_context->playback_audio_resampler,
					&playback_resampler_statistics);
		}
	}
	statistics->playback_rate_target_queue_us =
			playback_resampler_statistics.target_queue_us;
	statistics->playback_rate_filtered_queue_us =
			playback_resampler_statistics.filtered_queue_us;
	statistics->playback_rate_adjustment_ppm =
			playback_resampler_statistics.rate_adjustment_ppm;
	statistics->playback_rate_maximum_adjustment_ppm =
			playback_resampler_statistics.maximum_rate_adjustment_ppm;
	statistics->playback_rate_updates =
			playback_resampler_statistics.rate_update_count;
	playback_rate_limit_updates =
			playback_resampler_statistics.rate_limit_count;
	statistics->playback_rate_limit_duration_us =
			playback_rate_limit_updates *
			MWS_PLAYBACK_RATE_UPDATE_INTERVAL_US;

	statistics->captured_drop_events = captured_audio_statistics.drop_events;
	statistics->captured_dropped_bytes = captured_audio_statistics.dropped_bytes;
	statistics->playback_received_samples = atomic_load_explicit(
			&stream_context->playback_received_sample_count,
			memory_order_relaxed);
	statistics->playback_source_dropped_samples = atomic_load_explicit(
			&stream_context->playback_source_dropped_sample_count,
			memory_order_relaxed);
	statistics->playback_buffered_samples = atomic_load_explicit(
			&stream_context->playback_buffered_sample_count,
			memory_order_relaxed);
	statistics->playback_mixed_samples = atomic_load_explicit(
			&stream_context->playback_mixed_sample_count,
			memory_order_relaxed);
	statistics->playback_dropped_samples = atomic_load_explicit(
			&stream_context->playback_dropped_sample_count,
			memory_order_relaxed);
	statistics->playback_invalid_frames = atomic_load_explicit(
			&stream_context->playback_invalid_frame_count,
			memory_order_relaxed);
	mws_playback_timing_snapshot(
			&stream_context->playback_timing,
			(uint64_t) switch_mono_micro_time_now(),
			&playback_timing_statistics);
	statistics->playback_underflow_frames =
			playback_timing_statistics.underflow_transition_count;
	statistics->playback_callbacks = playback_timing_statistics.callback_count;
	statistics->playback_requested_samples =
			playback_timing_statistics.callback_requested_samples;
	statistics->playback_callback_intervals =
			playback_timing_statistics.callback_interval_count;
	statistics->playback_callback_interval_total_us =
			playback_timing_statistics.callback_interval_total_us;
	statistics->playback_callback_max_interval_us =
			playback_timing_statistics.callback_maximum_interval_us;
	statistics->playback_callback_max_lateness_us =
			playback_timing_statistics.callback_maximum_lateness_us;
	statistics->playback_callback_gap_intervals =
			playback_timing_statistics.callback_gap_interval_count;
	statistics->playback_module_dispatch_max_delay_us =
			playback_timing_statistics.module_dispatch_maximum_delay_us;
	statistics->playback_underflow_with_source_audio_count =
			playback_timing_statistics.underflow_with_source_audio_count;
	statistics->playback_observation_snapshot_misses =
			playback_timing_statistics.observation_snapshot_miss_count;
	statistics->playback_websocket_audio_seen =
			playback_timing_statistics.websocket_audio_seen;
	statistics->playback_buffer_write_seen =
			playback_timing_statistics.playback_buffer_write_seen;
	statistics->playback_worker_visit_seen =
			playback_timing_statistics.worker_visit_seen;
	statistics->playback_websocket_audio_age_us =
			playback_timing_statistics.websocket_audio_age_us;
	statistics->playback_buffer_write_age_us =
			playback_timing_statistics.playback_buffer_write_age_us;
	statistics->playback_worker_visit_age_us =
			playback_timing_statistics.worker_visit_age_us;
	statistics->playback_maximum_gap = playback_timing_statistics.maximum_gap;
	statistics->playback_last_underflow =
			playback_timing_statistics.last_underflow;
	statistics->playback_deferred_callbacks = atomic_load_explicit(
			&stream_context->playback_deferred_callback_count,
			memory_order_relaxed);
}

switch_status_t mws_write_json_document(
		switch_stream_handle_t *stream,
		cJSON *document)
{
	char *serialized = cJSON_PrintUnformatted(document);

	if (!serialized) {
		return SWITCH_STATUS_MEMERR;
	}

	stream->write_function(stream, "%s\n", serialized);
	cJSON_free(serialized);
	return SWITCH_STATUS_SUCCESS;
}

void mws_write_json_error(
		switch_stream_handle_t *stream,
		const char *error,
		const char *detail_name,
		const char *detail_value)
{
	cJSON *document = cJSON_CreateObject();

	if (!document ||
			!cJSON_AddBoolToObject(document, "ok", 0) ||
			!cJSON_AddStringToObject(document, "error", error) ||
			(!zstr(detail_name) &&
			 !cJSON_AddStringToObject(
				document,
				detail_name,
				detail_value ? detail_value : "")) ||
			mws_write_json_document(stream, document) != SWITCH_STATUS_SUCCESS) {
		stream->write_function(stream, "-ERR %s\n", error);
	}

	if (document) {
		cJSON_Delete(document);
	}
}

switch_status_t mws_add_stream_status_json(
		cJSON *streams,
		mws_stream_t *stream_context)
{
	mws_stream_statistics_t statistics;
	const char *channel_to_websocket = switch_xml_config_enum_int2str(
			mws_channel_to_websocket_options,
			stream_context->channel_to_websocket);
	const char *websocket_to_channel = switch_xml_config_enum_int2str(
			mws_websocket_to_channel_options,
			stream_context->websocket_to_channel);
	const char *websocket_to_channel_mode = switch_xml_config_enum_int2str(
			mws_playback_mix_mode_options,
			stream_context->websocket_to_channel_mode);
	const char *playback_overflow_policy = switch_xml_config_enum_int2str(
			mws_playback_overflow_policy_options,
			stream_context->playback_overflow_policy);
	cJSON *stream_status = cJSON_CreateObject();

	if (!stream_status) {
		return SWITCH_STATUS_MEMERR;
	}

	mws_snapshot_stream_statistics(stream_context, &statistics);
	if (!cJSON_AddStringToObject(
			stream_status,
			"stream_id",
			stream_context->stream_id) ||
			!cJSON_AddStringToObject(
				stream_status,
				"state",
				mws_transport_state_name(statistics.transport_state)) ||
			!cJSON_AddStringToObject(
				stream_status,
				"url",
				stream_context->display_url ?
					stream_context->display_url : "") ||
			!cJSON_AddNumberToObject(
				stream_status,
				"target_rate_hz",
				stream_context->outbound_sample_rate) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"outbound_sample_rate",
				stream_context->outbound_sample_rate) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"inbound_sample_rate",
				stream_context->inbound_sample_rate) ||
			!cJSON_AddStringToObject(
				stream_status,
				"encoding",
				mws_audio_encoding_name(stream_context->encoding)) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"inbound_channels",
				stream_context->inbound_channels) ||
			!cJSON_AddStringToObject(
				stream_status,
				"channel_to_websocket",
				channel_to_websocket ? channel_to_websocket : "unknown") ||
			!cJSON_AddStringToObject(
				stream_status,
				"websocket_to_channel",
				websocket_to_channel ? websocket_to_channel : "unknown") ||
			!cJSON_AddStringToObject(
				stream_status,
				"websocket_to_channel_mode",
				websocket_to_channel_mode ?
					websocket_to_channel_mode : "unknown") ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_buffer_ms",
				stream_context->playback_buffer_ms) ||
			!cJSON_AddStringToObject(
				stream_status,
				"playback_overflow_policy",
				playback_overflow_policy ?
					playback_overflow_policy : "unknown") ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_flush_idle_ms",
				stream_context->playback_flush_idle_ms) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_duck_db",
				stream_context->playback_duck_db) ||
			!cJSON_AddBoolToObject(
				stream_status,
				"api_commands",
				stream_context->api_commands_enabled ? 1 : 0) ||
			!cJSON_AddBoolToObject(
				stream_status,
				"forward_dtmf",
				stream_context->forward_dtmf ? 1 : 0) ||
			!cJSON_AddBoolToObject(
				stream_status,
				"redact_url_query",
				stream_context->redact_url_query ? 1 : 0) ||
			!cJSON_AddBoolToObject(
				stream_status,
				"require_tls",
				stream_context->require_tls ? 1 : 0) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"message_events",
				(double) atomic_load_explicit(
					&stream_context->message_event_count,
					memory_order_relaxed)) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"rejected_messages",
				(double) atomic_load_explicit(
					&stream_context->rejected_message_count,
					memory_order_relaxed)) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"outbound_messages_sent",
				(double) atomic_load_explicit(
					&stream_context->outbound_message_sent_count,
					memory_order_relaxed)) ||
			!cJSON_AddStringToObject(
				stream_status,
				"playback_state",
				mws_playback_state_name(statistics.playback_state)) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"captured_queued_bytes",
				(double) statistics.captured_queued_bytes) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"captured_capacity_bytes",
				(double) statistics.captured_capacity_bytes) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"fallback_queued_bytes",
				(double) statistics.fallback_queued_bytes) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_source_queued_bytes",
				(double) statistics.playback_source_queued_bytes) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_source_capacity_bytes",
				(double) statistics.playback_source_capacity_bytes) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_queued_bytes",
				(double) statistics.playback_queued_bytes) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_capacity_bytes",
				(double) statistics.playback_capacity_bytes) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_peak_queued_bytes",
				(double) statistics.playback_peak_queued_bytes) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"captured_drop_events",
				(double) statistics.captured_drop_events) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"captured_dropped_bytes",
				(double) statistics.captured_dropped_bytes) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_received_samples",
				(double) statistics.playback_received_samples) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_source_dropped_samples",
				(double) statistics.playback_source_dropped_samples) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_buffered_samples",
				(double) statistics.playback_buffered_samples) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_mixed_samples",
				(double) statistics.playback_mixed_samples) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_dropped_samples",
				(double) statistics.playback_dropped_samples) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_underflow_frames",
				(double) statistics.playback_underflow_frames) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_invalid_frames",
				(double) statistics.playback_invalid_frames) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_callbacks",
				(double) statistics.playback_callbacks) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_requested_samples",
				(double) statistics.playback_requested_samples) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_callback_intervals",
				(double) statistics.playback_callback_intervals) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_callback_interval_total_us",
				(double) statistics.playback_callback_interval_total_us) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_callback_max_interval_us",
				(double) statistics.playback_callback_max_interval_us) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_callback_max_lateness_us",
				(double) statistics.playback_callback_max_lateness_us) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_callback_gap_intervals",
				(double) statistics.playback_callback_gap_intervals) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_module_dispatch_max_delay_us",
				(double) statistics.playback_module_dispatch_max_delay_us) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_underflow_with_source_audio_count",
				(double) statistics.playback_underflow_with_source_audio_count) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_observation_snapshot_misses",
				(double) statistics.playback_observation_snapshot_misses) ||
			!cJSON_AddBoolToObject(
				stream_status,
				"playback_websocket_audio_seen",
				statistics.playback_websocket_audio_seen) ||
			!cJSON_AddBoolToObject(
				stream_status,
				"playback_buffer_write_seen",
				statistics.playback_buffer_write_seen) ||
			!cJSON_AddBoolToObject(
				stream_status,
				"playback_worker_visit_seen",
				statistics.playback_worker_visit_seen) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_websocket_audio_age_us",
				(double) statistics.playback_websocket_audio_age_us) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_buffer_write_age_us",
				(double) statistics.playback_buffer_write_age_us) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_worker_visit_age_us",
				(double) statistics.playback_worker_visit_age_us) ||
			!cJSON_AddBoolToObject(
				stream_status,
				"playback_max_gap_observation_valid",
				statistics.playback_maximum_gap.valid) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_max_gap_observed_at_monotonic_us",
				(double) statistics.playback_maximum_gap.
					observed_at_monotonic_us) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_max_gap_age_us",
				(double) statistics.playback_maximum_gap.observation_age_us) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_max_gap_callback_interval_us",
				(double) statistics.playback_maximum_gap.
					callback_entry_interval_us) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_max_gap_expected_interval_us",
				(double) statistics.playback_maximum_gap.
					callback_expected_interval_us) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_max_gap_lateness_us",
				(double) statistics.playback_maximum_gap.callback_lateness_us) ||
			!cJSON_AddStringToObject(
				stream_status,
				"playback_max_gap_state",
				mws_playback_state_name((mws_playback_state_t)
					statistics.playback_maximum_gap.playback_state)) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_max_gap_dispatch_delay_us",
				(double) statistics.playback_maximum_gap.module_dispatch_delay_us) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_max_gap_source_queued_bytes",
				(double) statistics.playback_maximum_gap.source_queued_bytes) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_max_gap_queued_bytes",
				(double) statistics.playback_maximum_gap.playback_queued_bytes) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_max_gap_websocket_audio_age_us",
				(double) statistics.playback_maximum_gap.websocket_audio_age_us) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_max_gap_buffer_write_age_us",
				(double) statistics.playback_maximum_gap.playback_buffer_write_age_us) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_max_gap_worker_visit_age_us",
				(double) statistics.playback_maximum_gap.worker_visit_age_us) ||
			!cJSON_AddBoolToObject(
				stream_status,
				"playback_max_gap_websocket_audio_seen",
				statistics.playback_maximum_gap.websocket_audio_seen) ||
			!cJSON_AddBoolToObject(
				stream_status,
				"playback_max_gap_buffer_write_seen",
				statistics.playback_maximum_gap.playback_buffer_write_seen) ||
			!cJSON_AddBoolToObject(
				stream_status,
				"playback_max_gap_worker_visit_seen",
				statistics.playback_maximum_gap.worker_visit_seen) ||
			!cJSON_AddBoolToObject(
				stream_status,
				"playback_underflow_observation_valid",
				statistics.playback_last_underflow.valid) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_underflow_observed_at_monotonic_us",
				(double) statistics.playback_last_underflow.
					observed_at_monotonic_us) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_underflow_age_us",
				(double) statistics.playback_last_underflow.observation_age_us) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_underflow_callback_interval_us",
				(double) statistics.playback_last_underflow.
					callback_entry_interval_us) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_underflow_expected_interval_us",
				(double) statistics.playback_last_underflow.
					callback_expected_interval_us) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_underflow_callback_lateness_us",
				(double) statistics.playback_last_underflow.callback_lateness_us) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_underflow_dispatch_delay_us",
				(double) statistics.playback_last_underflow.module_dispatch_delay_us) ||
			!cJSON_AddStringToObject(
				stream_status,
				"playback_underflow_state",
				mws_playback_state_name((mws_playback_state_t)
					statistics.playback_last_underflow.playback_state)) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_underflow_source_queued_bytes",
				(double) statistics.playback_last_underflow.source_queued_bytes) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_underflow_queued_bytes",
				(double) statistics.playback_last_underflow.playback_queued_bytes) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_underflow_websocket_audio_age_us",
				(double) statistics.playback_last_underflow.websocket_audio_age_us) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_underflow_buffer_write_age_us",
				(double) statistics.playback_last_underflow.playback_buffer_write_age_us) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_underflow_worker_visit_age_us",
				(double) statistics.playback_last_underflow.worker_visit_age_us) ||
			!cJSON_AddBoolToObject(
				stream_status,
				"playback_underflow_websocket_audio_seen",
				statistics.playback_last_underflow.websocket_audio_seen) ||
			!cJSON_AddBoolToObject(
				stream_status,
				"playback_underflow_buffer_write_seen",
				statistics.playback_last_underflow.playback_buffer_write_seen) ||
			!cJSON_AddBoolToObject(
				stream_status,
				"playback_underflow_worker_visit_seen",
				statistics.playback_last_underflow.worker_visit_seen) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_deferred_callbacks",
				(double) statistics.playback_deferred_callbacks) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_queued_duration_us",
				(double) statistics.playback_queued_duration_us) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_rate_target_queue_us",
				(double) statistics.playback_rate_target_queue_us) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_rate_filtered_queue_us",
				(double) statistics.playback_rate_filtered_queue_us) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_rate_adjustment_ppm",
				statistics.playback_rate_adjustment_ppm) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_rate_maximum_adjustment_ppm",
				statistics.playback_rate_maximum_adjustment_ppm) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_rate_updates",
				(double) statistics.playback_rate_updates) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"playback_rate_limit_duration_us",
				(double) statistics.playback_rate_limit_duration_us) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"reconnect_attempt_limit",
				stream_context->reconnect_attempt_limit) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"reconnect_delay_ms",
				stream_context->reconnect_delay_ms) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"reconnect_attempt",
				statistics.consecutive_reconnect_attempts) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"reconnect_attempts_total",
				(double) statistics.reconnect_attempt_count) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"reconnect_successes",
				(double) statistics.reconnect_success_count) ||
			!cJSON_AddNumberToObject(
				stream_status,
				"reconnect_in_ms",
				(double) statistics.reconnect_in_ms)) {
		cJSON_Delete(stream_status);
		return SWITCH_STATUS_MEMERR;
	}

	cJSON_AddItemToArray(streams, stream_status);
	return SWITCH_STATUS_SUCCESS;
}

void mws_write_stream_status(
		switch_stream_handle_t *stream,
		mws_stream_t *stream_context)
{
	mws_stream_statistics_t statistics;
	const char *channel_to_websocket = switch_xml_config_enum_int2str(
			mws_channel_to_websocket_options,
			stream_context->channel_to_websocket);
	const char *websocket_to_channel = switch_xml_config_enum_int2str(
			mws_websocket_to_channel_options,
			stream_context->websocket_to_channel);
	const char *websocket_to_channel_mode = switch_xml_config_enum_int2str(
			mws_playback_mix_mode_options,
			stream_context->websocket_to_channel_mode);
	const char *playback_overflow_policy = switch_xml_config_enum_int2str(
			mws_playback_overflow_policy_options,
			stream_context->playback_overflow_policy);

	mws_snapshot_stream_statistics(stream_context, &statistics);
	stream->write_function(
			stream,
			"stream_id=%s state=%s url=%s target_rate_hz=%d "
			"outbound_sample_rate=%d inbound_sample_rate=%d "
			"encoding=%s inbound_channels=%d "
			"channel_to_websocket=%s websocket_to_channel=%s "
			"websocket_to_channel_mode=%s playback_buffer_ms=%d "
			"playback_overflow_policy=%s playback_flush_idle_ms=%d "
			"playback_duck_db=%d "
			"api_commands=%s forward_dtmf=%s "
			"redact_url_query=%s require_tls=%s "
			"message_events=%" SWITCH_UINT64_T_FMT " "
			"rejected_messages=%" SWITCH_UINT64_T_FMT " "
			"outbound_messages_sent=%" SWITCH_UINT64_T_FMT " "
			"playback_state=%s "
			"captured_queued_bytes=%" SWITCH_SIZE_T_FMT " "
			"captured_capacity_bytes=%" SWITCH_SIZE_T_FMT " "
			"fallback_queued_bytes=%" SWITCH_SIZE_T_FMT " "
			"playback_source_queued_bytes=%" SWITCH_SIZE_T_FMT " "
			"playback_source_capacity_bytes=%" SWITCH_SIZE_T_FMT " "
			"playback_queued_bytes=%" SWITCH_SIZE_T_FMT " "
			"playback_capacity_bytes=%" SWITCH_SIZE_T_FMT " "
			"playback_peak_queued_bytes=%" SWITCH_SIZE_T_FMT " "
			"captured_drop_events=%" SWITCH_UINT64_T_FMT " "
			"captured_dropped_bytes=%" SWITCH_UINT64_T_FMT " "
			"playback_received_samples=%" SWITCH_UINT64_T_FMT " "
			"playback_source_dropped_samples=%" SWITCH_UINT64_T_FMT " "
			"playback_buffered_samples=%" SWITCH_UINT64_T_FMT " "
			"playback_mixed_samples=%" SWITCH_UINT64_T_FMT " "
			"playback_dropped_samples=%" SWITCH_UINT64_T_FMT " "
			"playback_underflow_frames=%" SWITCH_UINT64_T_FMT " "
			"playback_invalid_frames=%" SWITCH_UINT64_T_FMT " "
			"playback_callbacks=%" SWITCH_UINT64_T_FMT " "
			"playback_requested_samples=%" SWITCH_UINT64_T_FMT " "
			"playback_callback_intervals=%" SWITCH_UINT64_T_FMT " "
			"playback_callback_interval_total_us=%" SWITCH_UINT64_T_FMT " "
			"playback_callback_max_interval_us=%" SWITCH_UINT64_T_FMT " "
			"playback_callback_max_lateness_us=%" SWITCH_UINT64_T_FMT " "
			"playback_callback_gap_intervals=%" SWITCH_UINT64_T_FMT " "
			"playback_module_dispatch_max_delay_us=%" SWITCH_UINT64_T_FMT " "
			"playback_underflow_with_source_audio_count=%" SWITCH_UINT64_T_FMT " "
			"playback_observation_snapshot_misses=%" SWITCH_UINT64_T_FMT " "
			"playback_websocket_audio_seen=%d "
			"playback_buffer_write_seen=%d "
			"playback_worker_visit_seen=%d "
			"playback_websocket_audio_age_us=%" SWITCH_UINT64_T_FMT " "
			"playback_buffer_write_age_us=%" SWITCH_UINT64_T_FMT " "
			"playback_worker_visit_age_us=%" SWITCH_UINT64_T_FMT " "
			"playback_max_gap_observation_valid=%d "
			"playback_max_gap_observed_at_monotonic_us=%" SWITCH_UINT64_T_FMT " "
			"playback_max_gap_age_us=%" SWITCH_UINT64_T_FMT " "
			"playback_max_gap_callback_interval_us=%" SWITCH_UINT64_T_FMT " "
			"playback_max_gap_expected_interval_us=%" SWITCH_UINT64_T_FMT " "
			"playback_max_gap_lateness_us=%" SWITCH_UINT64_T_FMT " "
			"playback_max_gap_state=%s "
			"playback_max_gap_dispatch_delay_us=%" SWITCH_UINT64_T_FMT " "
			"playback_max_gap_source_queued_bytes=%" SWITCH_UINT64_T_FMT " "
			"playback_max_gap_queued_bytes=%" SWITCH_UINT64_T_FMT " "
			"playback_max_gap_websocket_audio_age_us=%" SWITCH_UINT64_T_FMT " "
			"playback_max_gap_buffer_write_age_us=%" SWITCH_UINT64_T_FMT " "
			"playback_max_gap_worker_visit_age_us=%" SWITCH_UINT64_T_FMT " "
			"playback_max_gap_websocket_audio_seen=%d "
			"playback_max_gap_buffer_write_seen=%d "
			"playback_max_gap_worker_visit_seen=%d "
			"playback_underflow_observation_valid=%d "
			"playback_underflow_observed_at_monotonic_us=%" SWITCH_UINT64_T_FMT " "
			"playback_underflow_age_us=%" SWITCH_UINT64_T_FMT " "
			"playback_underflow_callback_interval_us=%" SWITCH_UINT64_T_FMT " "
			"playback_underflow_expected_interval_us=%" SWITCH_UINT64_T_FMT " "
			"playback_underflow_callback_lateness_us=%" SWITCH_UINT64_T_FMT " "
			"playback_underflow_dispatch_delay_us=%" SWITCH_UINT64_T_FMT " "
			"playback_underflow_state=%s "
			"playback_underflow_source_queued_bytes=%" SWITCH_UINT64_T_FMT " "
			"playback_underflow_queued_bytes=%" SWITCH_UINT64_T_FMT " "
			"playback_underflow_websocket_audio_age_us=%" SWITCH_UINT64_T_FMT " "
			"playback_underflow_buffer_write_age_us=%" SWITCH_UINT64_T_FMT " "
			"playback_underflow_worker_visit_age_us=%" SWITCH_UINT64_T_FMT " "
			"playback_underflow_websocket_audio_seen=%d "
			"playback_underflow_buffer_write_seen=%d "
			"playback_underflow_worker_visit_seen=%d "
			"playback_deferred_callbacks=%" SWITCH_UINT64_T_FMT " "
			"playback_queued_duration_us=%" SWITCH_UINT64_T_FMT " "
			"playback_rate_target_queue_us=%" SWITCH_UINT64_T_FMT " "
			"playback_rate_filtered_queue_us=%" SWITCH_UINT64_T_FMT " "
			"playback_rate_adjustment_ppm=%d "
			"playback_rate_maximum_adjustment_ppm=%u "
			"playback_rate_updates=%" SWITCH_UINT64_T_FMT " "
			"playback_rate_limit_duration_us=%" SWITCH_UINT64_T_FMT " "
			"reconnect_attempt_limit=%d reconnect_delay_ms=%d "
			"reconnect_attempt=%u "
			"reconnect_attempts_total=%" SWITCH_UINT64_T_FMT " "
			"reconnect_successes=%" SWITCH_UINT64_T_FMT " "
			"reconnect_in_ms=%" SWITCH_UINT64_T_FMT "\n",
			stream_context->stream_id,
			mws_transport_state_name(statistics.transport_state),
			stream_context->display_url ? stream_context->display_url : "",
			stream_context->outbound_sample_rate,
			stream_context->outbound_sample_rate,
			stream_context->inbound_sample_rate,
			mws_audio_encoding_name(stream_context->encoding),
			stream_context->inbound_channels,
			channel_to_websocket ? channel_to_websocket : "unknown",
			websocket_to_channel ? websocket_to_channel : "unknown",
			websocket_to_channel_mode ?
				websocket_to_channel_mode : "unknown",
			stream_context->playback_buffer_ms,
			playback_overflow_policy ?
				playback_overflow_policy : "unknown",
			stream_context->playback_flush_idle_ms,
			stream_context->playback_duck_db,
			stream_context->api_commands_enabled ? "true" : "false",
			stream_context->forward_dtmf ? "true" : "false",
			stream_context->redact_url_query ? "true" : "false",
			stream_context->require_tls ? "true" : "false",
			atomic_load_explicit(
					&stream_context->message_event_count,
					memory_order_relaxed),
			atomic_load_explicit(
					&stream_context->rejected_message_count,
					memory_order_relaxed),
			atomic_load_explicit(
					&stream_context->outbound_message_sent_count,
					memory_order_relaxed),
			mws_playback_state_name(statistics.playback_state),
			statistics.captured_queued_bytes,
			statistics.captured_capacity_bytes,
			statistics.fallback_queued_bytes,
			statistics.playback_source_queued_bytes,
			statistics.playback_source_capacity_bytes,
			statistics.playback_queued_bytes,
			statistics.playback_capacity_bytes,
			statistics.playback_peak_queued_bytes,
			statistics.captured_drop_events,
			statistics.captured_dropped_bytes,
			statistics.playback_received_samples,
			statistics.playback_source_dropped_samples,
			statistics.playback_buffered_samples,
			statistics.playback_mixed_samples,
			statistics.playback_dropped_samples,
			statistics.playback_underflow_frames,
			statistics.playback_invalid_frames,
			statistics.playback_callbacks,
			statistics.playback_requested_samples,
			statistics.playback_callback_intervals,
			statistics.playback_callback_interval_total_us,
			statistics.playback_callback_max_interval_us,
			statistics.playback_callback_max_lateness_us,
			statistics.playback_callback_gap_intervals,
			statistics.playback_module_dispatch_max_delay_us,
			statistics.playback_underflow_with_source_audio_count,
			statistics.playback_observation_snapshot_misses,
			statistics.playback_websocket_audio_seen ? 1 : 0,
			statistics.playback_buffer_write_seen ? 1 : 0,
			statistics.playback_worker_visit_seen ? 1 : 0,
			statistics.playback_websocket_audio_age_us,
			statistics.playback_buffer_write_age_us,
			statistics.playback_worker_visit_age_us,
			statistics.playback_maximum_gap.valid ? 1 : 0,
			statistics.playback_maximum_gap.observed_at_monotonic_us,
			statistics.playback_maximum_gap.observation_age_us,
			statistics.playback_maximum_gap.callback_entry_interval_us,
			statistics.playback_maximum_gap.callback_expected_interval_us,
			statistics.playback_maximum_gap.callback_lateness_us,
			mws_playback_state_name((mws_playback_state_t)
				statistics.playback_maximum_gap.playback_state),
			statistics.playback_maximum_gap.module_dispatch_delay_us,
			statistics.playback_maximum_gap.source_queued_bytes,
			statistics.playback_maximum_gap.playback_queued_bytes,
			statistics.playback_maximum_gap.websocket_audio_age_us,
			statistics.playback_maximum_gap.playback_buffer_write_age_us,
			statistics.playback_maximum_gap.worker_visit_age_us,
			statistics.playback_maximum_gap.websocket_audio_seen ? 1 : 0,
			statistics.playback_maximum_gap.playback_buffer_write_seen ? 1 : 0,
			statistics.playback_maximum_gap.worker_visit_seen ? 1 : 0,
			statistics.playback_last_underflow.valid ? 1 : 0,
			statistics.playback_last_underflow.observed_at_monotonic_us,
			statistics.playback_last_underflow.observation_age_us,
			statistics.playback_last_underflow.callback_entry_interval_us,
			statistics.playback_last_underflow.callback_expected_interval_us,
			statistics.playback_last_underflow.callback_lateness_us,
			statistics.playback_last_underflow.module_dispatch_delay_us,
			mws_playback_state_name((mws_playback_state_t)
				statistics.playback_last_underflow.playback_state),
			statistics.playback_last_underflow.source_queued_bytes,
			statistics.playback_last_underflow.playback_queued_bytes,
			statistics.playback_last_underflow.websocket_audio_age_us,
			statistics.playback_last_underflow.playback_buffer_write_age_us,
			statistics.playback_last_underflow.worker_visit_age_us,
			statistics.playback_last_underflow.websocket_audio_seen ? 1 : 0,
			statistics.playback_last_underflow.playback_buffer_write_seen ? 1 : 0,
			statistics.playback_last_underflow.worker_visit_seen ? 1 : 0,
			statistics.playback_deferred_callbacks,
			statistics.playback_queued_duration_us,
			statistics.playback_rate_target_queue_us,
			statistics.playback_rate_filtered_queue_us,
			statistics.playback_rate_adjustment_ppm,
			statistics.playback_rate_maximum_adjustment_ppm,
			statistics.playback_rate_updates,
			statistics.playback_rate_limit_duration_us,
			stream_context->reconnect_attempt_limit,
			stream_context->reconnect_delay_ms,
			statistics.consecutive_reconnect_attempts,
			statistics.reconnect_attempt_count,
			statistics.reconnect_success_count,
			statistics.reconnect_in_ms);
}
