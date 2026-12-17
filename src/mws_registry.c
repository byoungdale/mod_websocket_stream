#include "mws_internal.h"

void mws_copy_stream_identity(
		mws_stream_identity_t *identity,
		const mws_stream_t *stream_context)
{
	switch_copy_string(
			identity->session_uuid,
			stream_context->session_uuid,
			sizeof(identity->session_uuid));
	switch_copy_string(
			identity->stream_id,
			stream_context->stream_id,
			sizeof(identity->stream_id));
}

static switch_memory_pool_t *claim_stream_resource_pool_locked(
		mws_stream_t *stream_context)
{
	switch_memory_pool_t *pool;

	if (!stream_context->resource_release_requested ||
			stream_context->resource_borrow_count ||
			!stream_context->resource_pool) {
		return NULL;
	}

	pool = stream_context->resource_pool;
	stream_context->resource_pool = NULL;
	return pool;
}

static void destroy_stream_resource_pool(
		mws_stream_t *stream_context,
		switch_memory_pool_t *pool)
{
	switch_size_t index;

	if (!pool) {
		return;
	}

	mws_clear_stream_automatic_cleanup_pending(stream_context);

	if (stream_context->captured_audio_resampler_initialized) {
		mws_captured_audio_resampler_reset(
				&stream_context->captured_audio_resampler);
	}
	if (stream_context->playback_audio_resampler_initialized) {
		mws_playback_audio_resampler_reset(
				&stream_context->playback_audio_resampler);
	}
	mws_source_audio_buffer_destroy(&stream_context->source_audio_buffer);
	for (index = 0; index < MWS_OUTBOUND_MESSAGE_QUEUE_CAPACITY; index++) {
		switch_safe_free(stream_context->outbound_messages[index]);
		stream_context->outbound_message_lengths[index] = 0;
	}
	for (index = 0; index < MWS_TEXT_RESPONSE_QUEUE_CAPACITY; index++) {
		switch_safe_free(stream_context->text_response_queue[index]);
		stream_context->text_response_lengths[index] = 0;
	}
	switch_safe_free(stream_context->api_command_result);
	switch_core_destroy_memory_pool(&pool);
}

void mws_request_stream_resource_release(mws_stream_t *stream_context)
{
	switch_memory_pool_t *pool;

	switch_mutex_lock(mws_globals.streams_mutex);
	stream_context->resource_release_requested = SWITCH_TRUE;
	pool = claim_stream_resource_pool_locked(stream_context);
	switch_mutex_unlock(mws_globals.streams_mutex);

	destroy_stream_resource_pool(stream_context, pool);
}

void mws_retain_stream_resource_borrow(mws_stream_t *stream_context)
{
	switch_mutex_lock(mws_globals.streams_mutex);
	switch_assert(stream_context->resource_pool);
	stream_context->resource_borrow_count++;
	switch_mutex_unlock(mws_globals.streams_mutex);
}

void mws_release_stream_resource_borrow(mws_stream_t *stream_context)
{
	switch_memory_pool_t *pool;

	switch_mutex_lock(mws_globals.streams_mutex);
	switch_assert(stream_context->resource_borrow_count > 0);
	stream_context->resource_borrow_count--;
	pool = claim_stream_resource_pool_locked(stream_context);
	switch_mutex_unlock(mws_globals.streams_mutex);

	destroy_stream_resource_pool(stream_context, pool);
}

switch_size_t mws_calculate_pcm_capacity_bytes(
		uint32_t sample_rate_hz,
		uint32_t channels,
		uint32_t duration_ms)
{
	uint64_t sample_count;

	if (sample_rate_hz < MWS_MINIMUM_SAMPLE_RATE ||
			sample_rate_hz > MWS_MAXIMUM_SAMPLE_RATE ||
			!channels || channels > MWS_MAXIMUM_OUTBOUND_CHANNELS ||
			!duration_ms) {
		return 0;
	}

	sample_count = (uint64_t) sample_rate_hz * duration_ms / 1000;

	return (switch_size_t) (
			sample_count * channels * sizeof(int16_t));
}

switch_status_t mws_build_start_message(
		switch_core_session_t *session,
		mws_stream_t *stream_context)
{
	switch_channel_t *channel = switch_core_session_get_channel(session);
	switch_event_header_t *header;
	switch_bool_t channel_variables_locked = SWITCH_FALSE;
	cJSON *root = NULL;
	cJSON *audio = NULL;
	cJSON *variables = NULL;
	char *serialized = NULL;
	uint32_t variable_count = 0;
	switch_size_t variable_bytes = 0;
	const char *channel_to_websocket;
	const char *websocket_to_channel;
	mws_captured_audio_buffer_statistics_t captured_audio_statistics;
	switch_status_t status = SWITCH_STATUS_FALSE;

	root = cJSON_CreateObject();
	audio = cJSON_CreateObject();
	variables = cJSON_CreateObject();
	if (!root || !audio || !variables) {
		goto done;
	}

	channel_to_websocket = switch_xml_config_enum_int2str(
			mws_channel_to_websocket_options,
			stream_context->channel_to_websocket);
	websocket_to_channel = switch_xml_config_enum_int2str(
			mws_websocket_to_channel_options,
			stream_context->websocket_to_channel);
	memset(&captured_audio_statistics, 0, sizeof(captured_audio_statistics));
	if (stream_context->captured_audio_buffer_initialized) {
		mws_captured_audio_buffer_snapshot(
				&stream_context->captured_audio_buffer,
				&captured_audio_statistics);
	}

	if (!cJSON_AddStringToObject(root, "event", "start") ||
			!cJSON_AddNumberToObject(root, "version", 1) ||
			!cJSON_AddStringToObject(
				root,
				"stream_id",
				stream_context->stream_id) ||
			!cJSON_AddStringToObject(
				root,
				"channel_uuid",
				stream_context->session_uuid) ||
			!cJSON_AddBoolToObject(
				root,
				"api_commands",
				stream_context->api_commands_enabled ? 1 : 0) ||
			!cJSON_AddBoolToObject(
				root,
				"forward_dtmf",
				stream_context->forward_dtmf ? 1 : 0) ||
			!cJSON_AddStringToObject(
				audio,
				"format",
				mws_audio_encoding_wire_format(stream_context->encoding)) ||
			!cJSON_AddStringToObject(
				audio,
				"encoding",
				mws_audio_encoding_name(stream_context->encoding)) ||
			!cJSON_AddNumberToObject(
				audio,
				"sample_rate",
				stream_context->outbound_sample_rate) ||
			!cJSON_AddNumberToObject(
				audio,
				"outbound_sample_rate",
				stream_context->outbound_sample_rate) ||
			!cJSON_AddNumberToObject(
				audio,
				"inbound_sample_rate",
				stream_context->inbound_sample_rate) ||
			!cJSON_AddNumberToObject(
				audio,
				"channels",
				captured_audio_statistics.channels) ||
			!cJSON_AddNumberToObject(
				audio,
				"inbound_channels",
				stream_context->inbound_channels) ||
			!cJSON_AddStringToObject(
				audio,
				"channel_to_websocket",
				channel_to_websocket ? channel_to_websocket : "unknown") ||
			!cJSON_AddStringToObject(
				audio,
				"websocket_to_channel",
				websocket_to_channel ? websocket_to_channel : "unknown")) {
		goto done;
	}

	header = switch_channel_variable_first(channel);
	channel_variables_locked = SWITCH_TRUE;
	for (; header; header = header->next) {
		const char *value;
		switch_size_t name_bytes;
		switch_size_t value_bytes;

		if (zstr(header->name) ||
				mws_is_channel_header_variable(header->name)) {
			continue;
		}
		value = header->value ? header->value : "";
		name_bytes = mws_bounded_string_length(
				header->name,
				MWS_MAXIMUM_START_VARIABLE_NAME_BYTES);
		value_bytes = mws_bounded_string_length(
				value,
				MWS_MAXIMUM_START_VARIABLE_VALUE_BYTES);
		if (name_bytes > MWS_MAXIMUM_START_VARIABLE_NAME_BYTES ||
				value_bytes > MWS_MAXIMUM_START_VARIABLE_VALUE_BYTES ||
				name_bytes > SIZE_MAX - value_bytes ||
				!mws_resource_budget_add(
						&variable_count,
						&variable_bytes,
						name_bytes + value_bytes,
						stream_context->maximum_start_variables,
						stream_context->maximum_start_variable_bytes)) {
			switch_log_printf(
					SWITCH_CHANNEL_SESSION_LOG(session),
					SWITCH_LOG_ERROR,
					"Channel variables exceed the WebSocket start "
					"message limit\n");
			goto done;
		}
		if (!cJSON_AddStringToObject(
				variables,
				header->name,
				value)) {
			goto done;
		}
	}
	switch_channel_variable_last(channel);
	channel_variables_locked = SWITCH_FALSE;

	cJSON_AddItemToObject(root, "audio", audio);
	audio = NULL;
	cJSON_AddItemToObject(root, "channel_variables", variables);
	variables = NULL;

	serialized = malloc(stream_context->maximum_start_message_bytes + 5);
	if (!serialized || !cJSON_PrintPreallocated(
			root,
			serialized,
			(int) stream_context->maximum_start_message_bytes + 5,
			0) || strlen(serialized) >
			stream_context->maximum_start_message_bytes) {
		goto done;
	}

	stream_context->start_message = switch_core_strdup(
			stream_context->resource_pool,
			serialized);
	if (!stream_context->start_message) {
		goto done;
	}
	stream_context->start_message_length_bytes = strlen(serialized);
	status = SWITCH_STATUS_SUCCESS;

done:
	if (channel_variables_locked) {
		switch_channel_variable_last(channel);
	}
	if (serialized) {
		free(serialized);
	}
	if (audio) {
		cJSON_Delete(audio);
	}
	if (variables) {
		cJSON_Delete(variables);
	}
	if (root) {
		cJSON_Delete(root);
	}

	return status;
}

switch_status_t mws_build_stop_message(
		mws_stream_t *stream_context,
		const char *reason,
		const char *hangup_cause,
		const char *sip_hangup_disposition)
{
	cJSON *root = NULL;
	char *serialized = NULL;
	switch_status_t status = SWITCH_STATUS_FALSE;

	if (stream_context->stop_message) {
		return SWITCH_STATUS_SUCCESS;
	}

	root = cJSON_CreateObject();
	if (!root ||
			!cJSON_AddStringToObject(root, "event", "stop") ||
			!cJSON_AddNumberToObject(root, "version", 1) ||
			!cJSON_AddStringToObject(
				root,
				"stream_id",
				stream_context->stream_id) ||
			!cJSON_AddStringToObject(
				root,
				"channel_uuid",
				stream_context->session_uuid) ||
			!cJSON_AddStringToObject(root, "reason", reason)) {
		goto done;
	}

	if (!strcmp(reason, "hangup") &&
			(!cJSON_AddStringToObject(
				root,
				"hangup_cause",
				hangup_cause ? hangup_cause : "") ||
			 !cJSON_AddStringToObject(
				root,
				"sip_hangup_disposition",
				sip_hangup_disposition ?
					sip_hangup_disposition : ""))) {
		goto done;
	}

	serialized = cJSON_PrintUnformatted(root);
	if (!serialized ||
			!(stream_context->stop_message = switch_core_strdup(
				stream_context->resource_pool,
				serialized))) {
		goto done;
	}
	stream_context->stop_message_length_bytes = strlen(serialized);
	status = SWITCH_STATUS_SUCCESS;

done:
	if (serialized) {
		cJSON_free(serialized);
	}
	if (root) {
		cJSON_Delete(root);
	}
	return status;
}

switch_status_t mws_initialize_stream_context(
		switch_core_session_t *session,
		mws_stream_t *stream_context)
{
	switch_codec_implementation_t read_implementation = { 0 };
	switch_codec_implementation_t write_implementation = { 0 };
	const switch_codec_implementation_t *capture_implementation;
	switch_codec_implementation_t *playback_implementation;
	switch_memory_pool_t *resource_pool = stream_context->resource_pool;
	switch_bool_t capture_enabled =
			stream_context->channel_to_websocket !=
			MWS_CHANNEL_TO_WEBSOCKET_NONE;
	switch_bool_t playback_enabled =
			stream_context->websocket_to_channel !=
			MWS_WEBSOCKET_TO_CHANNEL_NONE;
	uint32_t native_channels = 0;
	switch_size_t native_ring_allocation_bytes = 0;
	switch_size_t native_ring_capacity_bytes = 0;
	switch_size_t native_chunk_capacity_bytes = 0;
	switch_size_t pending_target_pcm_capacity_bytes = 0;
	switch_size_t playback_audio_buffer_allocation_bytes = 0;
	switch_size_t playback_audio_buffer_capacity_bytes = 0;
	switch_size_t source_audio_buffer_capacity_bytes = 0;
	switch_size_t playback_resampler_source_capacity_bytes = 0;
	switch_size_t playback_resampler_output_capacity_bytes = 0;
	uint8_t *captured_ring_storage;
	uint8_t *captured_fallback_storage;
	uint8_t *captured_source_storage;
	uint8_t *captured_target_storage;
	uint8_t *playback_audio_storage;
	uint8_t *playback_resampler_source_storage;
	uint8_t *playback_resampler_output_storage;
	uint8_t *websocket_audio_conversion_storage;

	if (!resource_pool) {
		return SWITCH_STATUS_FALSE;
	}

	switch_core_session_get_read_impl(session, &read_implementation);
	switch_core_session_get_write_impl(session, &write_implementation);
	capture_implementation =
			stream_context->channel_to_websocket ==
			MWS_CHANNEL_TO_WEBSOCKET_WRITE &&
			write_implementation.actual_samples_per_second ?
			&write_implementation : &read_implementation;
	playback_implementation =
			stream_context->websocket_to_channel ==
			MWS_WEBSOCKET_TO_CHANNEL_READ ?
			&read_implementation : &write_implementation;

	if (capture_enabled) {
		native_channels = stream_context->channel_to_websocket ==
				MWS_CHANNEL_TO_WEBSOCKET_STEREO ? 2U : 1U;
		native_ring_capacity_bytes = mws_calculate_pcm_capacity_bytes(
				capture_implementation->actual_samples_per_second,
				native_channels,
				MWS_NATIVE_RING_DURATION_MS);
		native_ring_allocation_bytes = mws_calculate_pcm_capacity_bytes(
				MWS_MAXIMUM_SAMPLE_RATE,
				native_channels,
				MWS_NATIVE_RING_DURATION_MS);
		native_chunk_capacity_bytes = mws_calculate_pcm_capacity_bytes(
				MWS_MAXIMUM_SAMPLE_RATE,
				native_channels,
				MWS_NATIVE_CHUNK_DURATION_MS);
		pending_target_pcm_capacity_bytes = native_chunk_capacity_bytes *
				MWS_MAXIMUM_SAMPLE_RATE / MWS_MINIMUM_SAMPLE_RATE;
		if (!native_ring_capacity_bytes || !native_ring_allocation_bytes ||
				!native_chunk_capacity_bytes ||
				!pending_target_pcm_capacity_bytes) {
			return SWITCH_STATUS_FALSE;
		}
	}

	if (playback_enabled) {
		uint32_t inbound_channels = (uint32_t) stream_context->inbound_channels;

		playback_audio_buffer_allocation_bytes = mws_calculate_pcm_capacity_bytes(
				MWS_MAXIMUM_SAMPLE_RATE,
				inbound_channels,
				MWS_PLAYBACK_BUFFER_DURATION_MS);
		if (playback_audio_buffer_allocation_bytes) {
			playback_audio_buffer_allocation_bytes +=
					inbound_channels * sizeof(int16_t);
		}
		playback_audio_buffer_capacity_bytes = mws_calculate_pcm_capacity_bytes(
				playback_implementation->actual_samples_per_second,
				inbound_channels,
				MWS_PLAYBACK_BUFFER_DURATION_MS);
		source_audio_buffer_capacity_bytes = mws_calculate_pcm_capacity_bytes(
				(uint32_t) stream_context->inbound_sample_rate,
				inbound_channels,
				(uint32_t) stream_context->playback_buffer_ms);
		playback_resampler_source_capacity_bytes = mws_calculate_pcm_capacity_bytes(
				MWS_MAXIMUM_SAMPLE_RATE,
				inbound_channels,
				MWS_PLAYBACK_CHUNK_DURATION_MS);
		playback_resampler_output_capacity_bytes = mws_calculate_pcm_capacity_bytes(
				MWS_MAXIMUM_SAMPLE_RATE,
				inbound_channels,
				MWS_PLAYBACK_CHUNK_DURATION_MS);
		if (!playback_audio_buffer_allocation_bytes ||
				!playback_audio_buffer_capacity_bytes ||
				!source_audio_buffer_capacity_bytes ||
				!playback_resampler_source_capacity_bytes ||
				!playback_resampler_output_capacity_bytes) {
			return SWITCH_STATUS_FALSE;
		}
	}

	atomic_init(
			&stream_context->playback_sample_rate,
			playback_enabled ?
			playback_implementation->actual_samples_per_second : 0);
	atomic_init(&stream_context->playback_format_generation, 1);
	atomic_init(&stream_context->playback_applied_format_generation, 1);
	stream_context->applied_playback_format_generation = 1;
	atomic_init(&stream_context->playback_clear_generation, 0);
	atomic_init(&stream_context->playback_applied_clear_generation, 0);
	stream_context->applied_playback_clear_generation = 0;
	atomic_init(&stream_context->captured_media_frame_count, 0);
	atomic_init(&stream_context->captured_native_byte_count, 0);
	atomic_init(&stream_context->media_callback_budget_hit_count, 0);
	atomic_init(&stream_context->libcurl_submitted_frame_count, 0);
	atomic_init(&stream_context->libcurl_submitted_byte_count, 0);
	atomic_init(&stream_context->text_frame_sent_count, 0);
	atomic_init(&stream_context->text_byte_sent_count, 0);
	atomic_init(&stream_context->inbound_frame_count, 0);
	atomic_init(&stream_context->inbound_byte_count, 0);
	atomic_init(&stream_context->invalid_inbound_chunk_count, 0);
	atomic_init(&stream_context->inbound_binary_frame_count, 0);
	atomic_init(&stream_context->inbound_binary_byte_count, 0);
	atomic_init(&stream_context->inbound_text_frame_count, 0);
	atomic_init(&stream_context->inbound_text_byte_count, 0);
	atomic_init(&stream_context->outbound_message_count, 0);
	atomic_init(&stream_context->dropped_outbound_message_count, 0);
	atomic_init(&stream_context->api_command_result_ready, false);
	atomic_init(&stream_context->api_command_active, false);
	atomic_init(&stream_context->clear_command_count, 0);
	atomic_init(&stream_context->clear_discarded_sample_count, 0);
	atomic_init(&stream_context->api_command_received_count, 0);
	atomic_init(&stream_context->api_command_executed_count, 0);
	atomic_init(&stream_context->api_command_failed_count, 0);
	atomic_init(&stream_context->api_command_result_byte_count, 0);
	atomic_init(&stream_context->dropped_text_response_count, 0);
	atomic_init(
			&stream_context->playback_state,
			MWS_PLAYBACK_BUFFERING);
	mws_playback_marks_init(&stream_context->playback_marks);
	stream_context->playback_mark_source_enqueued = 0;
	stream_context->playback_mark_source_consumed = 0;
	stream_context->playback_mark_output_produced = 0;
	atomic_init(&stream_context->playback_mark_output_consumed, 0);
	atomic_init(&stream_context->next_mark_playback_offset, UINT64_MAX);
	atomic_init(&stream_context->playback_flush_requested, 0);
	stream_context->playback_flush_sequence = 0;
	stream_context->playback_flush_on_source_drain = SWITCH_FALSE;
	stream_context->last_inbound_audio_at = 0;
	stream_context->source_overflow_active = SWITCH_FALSE;
	stream_context->playback_duck_gain_q15 = mws_playback_duck_gain_q15(
			stream_context->playback_duck_db);
	atomic_init(&stream_context->playback_received_sample_count, 0);
	atomic_init(&stream_context->playback_source_dropped_sample_count, 0);
	atomic_init(&stream_context->playback_buffered_sample_count, 0);
	atomic_init(&stream_context->playback_mixed_sample_count, 0);
	atomic_init(&stream_context->playback_dropped_sample_count, 0);
	atomic_init(&stream_context->playback_invalid_frame_count, 0);
	mws_playback_timing_init(&stream_context->playback_timing);
	atomic_init(&stream_context->playback_deferred_callback_count, 0);
	atomic_init(&stream_context->playback_peak_queued_bytes, 0);
	atomic_init(&stream_context->playback_overflow_active, 0);
	atomic_init(&stream_context->playback_format_change_count, 0);
	atomic_init(&stream_context->rejected_api_command_count, 0);
	atomic_init(&stream_context->message_event_count, 0);
	atomic_init(&stream_context->rejected_message_count, 0);
	atomic_init(&stream_context->upload_paused, false);
	mws_ws_keepalive_reset(
			&stream_context->keepalive,
			(uint32_t) stream_context->ping_interval_ms,
			(uint32_t) stream_context->pong_timeout_ms);
	atomic_init(&stream_context->shutdown_requested, false);
	atomic_init(&stream_context->startup_complete, false);
	atomic_init(&stream_context->teardown_claimed, false);
	atomic_init(&stream_context->automatic_cleanup_requested, 0);
	atomic_init(&stream_context->automatic_cleanup_counted, 0);
	if (switch_mutex_init(
				&stream_context->worker_state_mutex,
				SWITCH_MUTEX_UNNESTED,
				resource_pool) != SWITCH_STATUS_SUCCESS) {
		return SWITCH_STATUS_FALSE;
	}

	if (switch_mutex_init(
				&stream_context->api_command_mutex,
				SWITCH_MUTEX_UNNESTED,
				resource_pool) != SWITCH_STATUS_SUCCESS) {
		return SWITCH_STATUS_FALSE;
	}

	if (switch_mutex_init(
				&stream_context->outbound_message_mutex,
				SWITCH_MUTEX_UNNESTED,
				resource_pool) != SWITCH_STATUS_SUCCESS) {
		return SWITCH_STATUS_FALSE;
	}
	atomic_init(&stream_context->outbound_message_sent_count, 0);

	if (switch_thread_cond_create(
				&stream_context->worker_state_condition,
				resource_pool) != SWITCH_STATUS_SUCCESS) {
		return SWITCH_STATUS_FALSE;
	}

	stream_context->worker_add_command.type = MWS_WORKER_COMMAND_ADD;
	stream_context->worker_add_command.stream_context = stream_context;
	stream_context->worker_remove_command.type = MWS_WORKER_COMMAND_REMOVE;
	stream_context->worker_remove_command.stream_context = stream_context;
	stream_context->worker_clear_command.type = MWS_WORKER_COMMAND_CLEAR;
	stream_context->worker_clear_command.stream_context = stream_context;

	stream_context->inbound_text_message = switch_core_alloc(
			resource_pool,
			MWS_MAXIMUM_TEXT_MESSAGE_BYTES + 1);
	if (!stream_context->inbound_text_message) {
		return SWITCH_STATUS_MEMERR;
	}

	if (capture_enabled) {
		captured_ring_storage = switch_core_alloc(
				resource_pool,
				native_ring_allocation_bytes);
		captured_source_storage = switch_core_alloc(
				resource_pool,
				native_chunk_capacity_bytes);
		captured_target_storage = switch_core_alloc(
				resource_pool,
				pending_target_pcm_capacity_bytes);
		captured_fallback_storage = switch_core_alloc(
				resource_pool,
				native_chunk_capacity_bytes);
		if (mws_captured_audio_buffer_initialize(
				&stream_context->captured_audio_buffer,
				captured_ring_storage,
				native_ring_allocation_bytes,
				native_ring_capacity_bytes,
				captured_fallback_storage,
				native_chunk_capacity_bytes,
				capture_implementation->actual_samples_per_second,
				native_channels,
				MWS_NATIVE_RING_DURATION_MS,
				MWS_NATIVE_CHUNK_DURATION_MS,
				resource_pool) != SWITCH_STATUS_SUCCESS) {
			return SWITCH_STATUS_FALSE;
		}
		stream_context->captured_audio_buffer_initialized = SWITCH_TRUE;
		if (mws_captured_audio_resampler_initialize(
				&stream_context->captured_audio_resampler,
				captured_source_storage,
				native_chunk_capacity_bytes,
				captured_target_storage,
				pending_target_pcm_capacity_bytes,
				(uint32_t) stream_context->outbound_sample_rate,
				MWS_MINIMUM_SAMPLE_RATE,
				MWS_MAXIMUM_SAMPLE_RATE,
				native_channels,
				stream_context->session_uuid) != SWITCH_STATUS_SUCCESS) {
			return SWITCH_STATUS_FALSE;
		}
		stream_context->captured_audio_resampler_initialized = SWITCH_TRUE;
	}

	if (playback_enabled) {
		uint32_t inbound_channels = (uint32_t) stream_context->inbound_channels;

		playback_audio_storage = switch_core_alloc(
				resource_pool,
				playback_audio_buffer_allocation_bytes);
		mws_playback_audio_buffer_initialize_channels(
				&stream_context->playback_audio_buffer,
				playback_audio_storage,
				(uint32_t) playback_audio_buffer_allocation_bytes,
				(uint32_t) playback_audio_buffer_capacity_bytes,
				inbound_channels);
		mws_source_audio_buffer_initialize_frames(
				&stream_context->source_audio_buffer,
				(uint32_t) source_audio_buffer_capacity_bytes,
				inbound_channels * (uint32_t) sizeof(int16_t));
		playback_resampler_source_storage = switch_core_alloc(
				resource_pool,
				playback_resampler_source_capacity_bytes);
		playback_resampler_output_storage = switch_core_alloc(
				resource_pool,
				playback_resampler_output_capacity_bytes);
		websocket_audio_conversion_storage = switch_core_alloc(
				resource_pool,
				playback_resampler_source_capacity_bytes);
		if (!stream_context->playback_audio_buffer.data) {
			return SWITCH_STATUS_MEMERR;
		}
		if (mws_playback_audio_resampler_initialize_channels(
				&stream_context->playback_audio_resampler,
				playback_resampler_source_storage,
				(uint32_t) playback_resampler_source_capacity_bytes,
				playback_resampler_output_storage,
				(uint32_t) playback_resampler_output_capacity_bytes,
				(uint32_t) stream_context->inbound_sample_rate,
				inbound_channels,
				MWS_MINIMUM_SAMPLE_RATE,
				MWS_MAXIMUM_SAMPLE_RATE,
				MWS_PLAYBACK_START_BUFFER_MS * 1000,
				MWS_PLAYBACK_RATE_UPDATE_INTERVAL_US,
				stream_context->session_uuid) != SWITCH_STATUS_SUCCESS) {
			return SWITCH_STATUS_FALSE;
		}
		stream_context->playback_audio_resampler_initialized = SWITCH_TRUE;
		if (mws_websocket_audio_input_initialize_format(
				&stream_context->websocket_audio_input,
				websocket_audio_conversion_storage,
				(uint32_t) playback_resampler_source_capacity_bytes,
				stream_context->encoding,
				inbound_channels) !=
				SWITCH_STATUS_SUCCESS) {
			return SWITCH_STATUS_FALSE;
		}
		stream_context->playback_buffers_initialized = SWITCH_TRUE;
	}

	return SWITCH_STATUS_SUCCESS;
}

mws_stream_t *mws_borrow_registered_stream(
		switch_core_session_t *session,
		const mws_stream_identity_t *identity)
{
	mws_stream_t *current;
	mws_stream_t *match = NULL;
	const char *session_uuid;

	if (!session || !identity || zstr(identity->stream_id)) {
		return NULL;
	}

	session_uuid = switch_core_session_get_uuid(session);
	if (zstr(session_uuid) ||
			strcmp(session_uuid, identity->session_uuid)) {
		return NULL;
	}

	switch_mutex_lock(mws_globals.streams_mutex);
	current = mws_globals.stream_index ?
			(mws_stream_t *) switch_core_hash_find(
					mws_globals.stream_index,
					identity->stream_id) : NULL;
	if (current && !strcmp(current->session_uuid, identity->session_uuid)) {
		current->resource_borrow_count++;
		match = current;
	}
	switch_mutex_unlock(mws_globals.streams_mutex);

	return match;
}

static mws_stream_t *take_pending_detached_cleanups(void)
{
	mws_stream_t *stream_context;

	switch_mutex_lock(mws_globals.cleanup_worker_mutex);
	stream_context = mws_globals.pending_detached_cleanups;
	mws_globals.pending_detached_cleanups = NULL;
	mws_globals.pending_detached_cleanup_count = 0;
	switch_mutex_unlock(mws_globals.cleanup_worker_mutex);

	return stream_context;
}

static void finish_pending_detached_cleanups(void)
{
	mws_stream_t *stream_context = take_pending_detached_cleanups();

	while (stream_context) {
		mws_stream_t *next_stream = stream_context->pending_cleanup_next;

		stream_context->pending_cleanup_next = NULL;
		mws_finish_detached_stream_cleanup(stream_context);
		stream_context = next_stream;
	}
}

static mws_stream_t *take_pending_callback_holds(void)
{
	mws_stream_t *stream_context;

	switch_mutex_lock(mws_globals.cleanup_worker_mutex);
	stream_context = mws_globals.pending_callback_holds;
	mws_globals.pending_callback_holds = NULL;
	mws_globals.pending_callback_hold_count = 0;
	switch_mutex_unlock(mws_globals.cleanup_worker_mutex);

	return stream_context;
}

static void release_callback_hold(mws_stream_t *stream_context)
{
	switch_memory_pool_t *pool;
	switch_bool_t registered;

	switch_mutex_lock(mws_globals.streams_mutex);
	registered = stream_context->registered;
	if (stream_context->cleanup_holds_stream_slot) {
		switch_assert(stream_context->admission_reserved);
		stream_context->cleanup_holds_stream_slot = SWITCH_FALSE;
		if (!registered) {
			switch_assert(mws_globals.reserved_streams > 0);
			mws_globals.reserved_streams--;
			stream_context->admission_reserved = SWITCH_FALSE;
			stream_context->admission_channel_context = NULL;
		}
	}
	switch_assert(stream_context->resource_borrow_count > 0);
	stream_context->resource_borrow_count--;
	pool = claim_stream_resource_pool_locked(stream_context);
	switch_mutex_unlock(mws_globals.streams_mutex);

	destroy_stream_resource_pool(stream_context, pool);
}

static void release_pending_callback_holds(void)
{
	mws_stream_t *stream_context = take_pending_callback_holds();

	while (stream_context) {
		mws_stream_t *next_stream =
				stream_context->pending_callback_hold_next;

		stream_context->pending_callback_hold_next = NULL;
		release_callback_hold(stream_context);
		stream_context = next_stream;
	}
}

static void queue_cleanup_wake_locked(void)
{
	if (mws_globals.cleanup_worker_running &&
			!mws_globals.cleanup_worker_stopping &&
			!mws_globals.cleanup_wake_queued &&
			switch_queue_trypush(
					mws_globals.cleanup_tasks,
					&mws_globals.cleanup_wake_task) ==
					SWITCH_STATUS_SUCCESS) {
		mws_globals.cleanup_wake_queued = SWITCH_TRUE;
	}
}

static void remove_queued_cleanup_task_locked(mws_cleanup_task_t *task)
{
	mws_cleanup_task_t **current = &mws_globals.queued_cleanup_tasks;

	while (*current && *current != task) {
		current = &(*current)->queued_next;
	}
	switch_assert(*current == task);
	*current = task->queued_next;
	task->queued_next = NULL;
}

static switch_bool_t cleanup_task_popped(mws_cleanup_task_t *task)
{
	switch_bool_t stopping;

	switch_mutex_lock(mws_globals.cleanup_worker_mutex);
	if (task == &mws_globals.cleanup_wake_task) {
		mws_globals.cleanup_wake_queued = SWITCH_FALSE;
	} else if (task && task != &mws_globals.cleanup_stop_task) {
		switch_assert(mws_globals.cleanup_tasks_queued > 0);
		remove_queued_cleanup_task_locked(task);
		mws_globals.cleanup_tasks_queued--;
	}
	stopping = mws_globals.cleanup_worker_stopping;
	switch_mutex_unlock(mws_globals.cleanup_worker_mutex);

	return stopping;
}

static void *SWITCH_THREAD_FUNC cleanup_worker(
		switch_thread_t *thread,
		void *data)
{
	(void) thread;
	(void) data;

	for (;;) {
		mws_cleanup_task_t *task = NULL;
		switch_core_session_t *session;
		mws_stream_t *stream_context;
		switch_bool_t discard_task;

		finish_pending_detached_cleanups();
		release_pending_callback_holds();
		if (switch_queue_pop(
					mws_globals.cleanup_tasks,
					(void **) &task) != SWITCH_STATUS_SUCCESS) {
			break;
		}
		discard_task = cleanup_task_popped(task);
		if (task == &mws_globals.cleanup_stop_task) {
			break;
		}
		if (!task || task == &mws_globals.cleanup_wake_task) {
			continue;
		}
		if (discard_task) {
			switch_safe_free(task);
			continue;
		}

		session = switch_core_session_locate(task->identity.session_uuid);
		if (session) {
			stream_context = mws_borrow_registered_stream(
					session,
					&task->identity);
			if (stream_context) {
				mws_wait_for_stream_startup(stream_context);
			}
			if (stream_context && mws_stream_is_registered(stream_context)) {
				(void) mws_stop_registered_stream(
						session,
						stream_context);
			}
			if (stream_context) {
				mws_release_stream_resource_borrow(stream_context);
			}
			switch_core_session_rwunlock(session);
		}
		switch_safe_free(task);
	}

	switch_mutex_lock(mws_globals.cleanup_worker_mutex);
	mws_globals.cleanup_worker_running = SWITCH_FALSE;
	switch_mutex_unlock(mws_globals.cleanup_worker_mutex);

	return NULL;
}

switch_status_t mws_start_cleanup_worker(switch_memory_pool_t *pool)
{
	switch_threadattr_t *thread_attributes;
	switch_status_t status;

	if (switch_mutex_init(
				&mws_globals.cleanup_worker_mutex,
				SWITCH_MUTEX_UNNESTED,
				pool) != SWITCH_STATUS_SUCCESS ||
			switch_thread_cond_create(
				&mws_globals.cleanup_worker_condition,
				pool) != SWITCH_STATUS_SUCCESS ||
			switch_queue_create(
				&mws_globals.cleanup_tasks,
				MWS_CLEANUP_QUEUE_STORAGE_CAPACITY,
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
	mws_globals.cleanup_stop_task.identity.session_uuid[0] = '\0';
	mws_globals.cleanup_stop_task.identity.stream_id[0] = '\0';
	mws_globals.cleanup_wake_task.identity.session_uuid[0] = '\0';
	mws_globals.cleanup_wake_task.identity.stream_id[0] = '\0';
	mws_globals.cleanup_worker_running = SWITCH_TRUE;
	mws_globals.cleanup_worker_stopping = SWITCH_FALSE;
	mws_globals.cleanup_stop_queued = SWITCH_FALSE;
	mws_globals.cleanup_wake_queued = SWITCH_FALSE;
	mws_globals.cleanup_tasks_queued = 0;
	mws_globals.queued_cleanup_tasks = NULL;
	mws_globals.pending_detached_cleanups = NULL;
	mws_globals.pending_detached_cleanup_count = 0;
	mws_globals.pending_callback_holds = NULL;
	mws_globals.pending_callback_hold_count = 0;
	mws_globals.cleanup_callback_producers = 0;

	status = switch_thread_create(
			&mws_globals.cleanup_worker_thread,
			thread_attributes,
			cleanup_worker,
			NULL,
			pool);
	if (status != SWITCH_STATUS_SUCCESS) {
		mws_globals.cleanup_worker_thread = NULL;
		mws_globals.cleanup_worker_running = SWITCH_FALSE;
		mws_globals.cleanup_worker_stopping = SWITCH_TRUE;
	}

	return status;
}

static void discard_queued_cleanup_tasks(void)
{
	mws_cleanup_task_t *task;

	switch_mutex_lock(mws_globals.cleanup_worker_mutex);
	task = mws_globals.queued_cleanup_tasks;
	mws_globals.queued_cleanup_tasks = NULL;
	mws_globals.cleanup_tasks_queued = 0;
	switch_mutex_unlock(mws_globals.cleanup_worker_mutex);

	while (task) {
		mws_cleanup_task_t *next_task = task->queued_next;

		task->queued_next = NULL;
		switch_safe_free(task);
		task = next_task;
	}
}

switch_status_t mws_stop_cleanup_worker(void)
{
	switch_thread_t *worker_thread;
	switch_status_t thread_status = SWITCH_STATUS_SUCCESS;
	switch_status_t status;

	switch_mutex_lock(mws_globals.cleanup_worker_mutex);
	worker_thread = mws_globals.cleanup_worker_thread;
	mws_globals.cleanup_worker_stopping = SWITCH_TRUE;
	while (mws_globals.cleanup_callback_producers > 0) {
		switch_thread_cond_wait(
				mws_globals.cleanup_worker_condition,
				mws_globals.cleanup_worker_mutex);
	}
	if (!worker_thread) {
		switch_mutex_unlock(mws_globals.cleanup_worker_mutex);
		finish_pending_detached_cleanups();
		release_pending_callback_holds();
		return SWITCH_STATUS_SUCCESS;
	}
	if (mws_globals.cleanup_stop_queued) {
		status = SWITCH_STATUS_SUCCESS;
	} else {
		status = switch_queue_trypush(
				mws_globals.cleanup_tasks,
				&mws_globals.cleanup_stop_task);
		if (status == SWITCH_STATUS_SUCCESS) {
			mws_globals.cleanup_stop_queued = SWITCH_TRUE;
		}
	}
	switch_mutex_unlock(mws_globals.cleanup_worker_mutex);

	if (status != SWITCH_STATUS_SUCCESS) {
		switch_queue_term(mws_globals.cleanup_tasks);
	}

	status = switch_thread_join(&thread_status, worker_thread);
	if (status != SWITCH_STATUS_SUCCESS) {
		return status;
	}
	discard_queued_cleanup_tasks();

	switch_mutex_lock(mws_globals.cleanup_worker_mutex);
	mws_globals.cleanup_worker_thread = NULL;
	mws_globals.cleanup_worker_running = SWITCH_FALSE;
	mws_globals.cleanup_stop_queued = SWITCH_FALSE;
	mws_globals.cleanup_wake_queued = SWITCH_FALSE;
	mws_globals.cleanup_tasks_queued = 0;
	switch_mutex_unlock(mws_globals.cleanup_worker_mutex);
	finish_pending_detached_cleanups();
	release_pending_callback_holds();

	return thread_status;
}

switch_status_t mws_queue_stream_cleanup(mws_stream_t *stream_context)
{
	mws_cleanup_task_t *task;
	switch_bool_t worker_available;
	switch_status_t status;

	task = calloc(1, sizeof(*task));
	if (!task) {
		return SWITCH_STATUS_MEMERR;
	}
	mws_copy_stream_identity(&task->identity, stream_context);

	switch_mutex_lock(mws_globals.cleanup_worker_mutex);
	worker_available = mws_globals.cleanup_worker_running &&
			!mws_globals.cleanup_worker_stopping &&
			mws_globals.cleanup_tasks_queued < MWS_CLEANUP_QUEUE_CAPACITY;
	if (worker_available) {
		task->queued_next = mws_globals.queued_cleanup_tasks;
		mws_globals.queued_cleanup_tasks = task;
		mws_globals.cleanup_tasks_queued++;
		status = switch_queue_trypush(mws_globals.cleanup_tasks, task);
		if (status != SWITCH_STATUS_SUCCESS) {
			remove_queued_cleanup_task_locked(task);
			mws_globals.cleanup_tasks_queued--;
		}
	} else {
		status = SWITCH_STATUS_FALSE;
	}
	switch_mutex_unlock(mws_globals.cleanup_worker_mutex);
	if (status != SWITCH_STATUS_SUCCESS) {
		switch_safe_free(task);
	}

	return status;
}

static void queue_detached_stream_cleanup(
		mws_stream_t *stream_context)
{
	switch_mutex_lock(mws_globals.cleanup_worker_mutex);
	stream_context->pending_cleanup_next =
			mws_globals.pending_detached_cleanups;
	mws_globals.pending_detached_cleanups = stream_context;
	mws_globals.pending_detached_cleanup_count++;
	queue_cleanup_wake_locked();
	switch_mutex_unlock(mws_globals.cleanup_worker_mutex);
}

void mws_queue_callback_hold(mws_stream_t *stream_context)
{
	switch_mutex_lock(mws_globals.cleanup_worker_mutex);
	stream_context->pending_callback_hold_next =
			mws_globals.pending_callback_holds;
	mws_globals.pending_callback_holds = stream_context;
	mws_globals.pending_callback_hold_count++;
	queue_cleanup_wake_locked();
	switch_mutex_unlock(mws_globals.cleanup_worker_mutex);
}

void mws_begin_cleanup_callback_producer(void)
{
	switch_mutex_lock(mws_globals.cleanup_worker_mutex);
	mws_globals.cleanup_callback_producers++;
	switch_mutex_unlock(mws_globals.cleanup_worker_mutex);
}

void mws_end_cleanup_callback_producer(void)
{
	switch_mutex_lock(mws_globals.cleanup_worker_mutex);
	switch_assert(mws_globals.cleanup_callback_producers > 0);
	mws_globals.cleanup_callback_producers--;
	if (!mws_globals.cleanup_callback_producers) {
		switch_thread_cond_broadcast(mws_globals.cleanup_worker_condition);
	}
	switch_mutex_unlock(mws_globals.cleanup_worker_mutex);
}

switch_status_t mws_register_stream(mws_stream_t *stream_context)
{
	switch_status_t status = SWITCH_STATUS_FALSE;

	switch_mutex_lock(mws_globals.streams_mutex);

	switch_assert(stream_context->admission_reserved);
	switch_assert(!stream_context->registered);
	if (mws_globals.stream_index) {
		status = switch_core_hash_insert(
				mws_globals.stream_index,
				stream_context->stream_id,
				stream_context);
	}
	if (status == SWITCH_STATUS_SUCCESS) {
		stream_context->prev = NULL;
		stream_context->next = mws_globals.streams;
		if (mws_globals.streams) {
			mws_globals.streams->prev = stream_context;
		}
		mws_globals.streams = stream_context;
		stream_context->registered = SWITCH_TRUE;
		mws_globals.active_streams++;
	}

	switch_mutex_unlock(mws_globals.streams_mutex);
	return status;
}

void mws_channel_refresh_hotpath_state_locked(mws_channel_t *channel_context)
{
	uint32_t capture_mode_mask = 0;
	uint32_t read_playback_count = 0;
	uint32_t write_playback_count = 0;
	uint32_t dtmf_stream_count = 0;
	mws_stream_t *stream_context;

	for (stream_context = channel_context->streams; stream_context;
			stream_context = stream_context->channel_next) {
		if (stream_context->channel_to_websocket !=
				MWS_CHANNEL_TO_WEBSOCKET_NONE) {
			capture_mode_mask |=
					MWS_CAPTURE_MODE_BIT(stream_context->channel_to_websocket);
		}
		if (stream_context->websocket_to_channel ==
				MWS_WEBSOCKET_TO_CHANNEL_READ) {
			read_playback_count++;
		} else if (stream_context->websocket_to_channel ==
				MWS_WEBSOCKET_TO_CHANNEL_WRITE) {
			write_playback_count++;
		}
		if (stream_context->forward_dtmf) {
			dtmf_stream_count++;
		}
	}

	if (!read_playback_count) {
		atomic_store_explicit(
				&channel_context->read_playback_clock.previous_entry_at_us,
				0,
				memory_order_relaxed);
		atomic_store_explicit(
				&channel_context->read_playback_clock.
					previous_expected_interval_us,
				0,
				memory_order_relaxed);
	}
	if (!write_playback_count) {
		atomic_store_explicit(
				&channel_context->write_playback_clock.previous_entry_at_us,
				0,
				memory_order_relaxed);
		atomic_store_explicit(
				&channel_context->write_playback_clock.
					previous_expected_interval_us,
				0,
				memory_order_relaxed);
	}

	atomic_store_explicit(
			&channel_context->active_capture_mode_mask,
			capture_mode_mask,
			memory_order_release);
	atomic_store_explicit(
			&channel_context->active_read_playback_count,
			read_playback_count,
			memory_order_release);
	atomic_store_explicit(
			&channel_context->active_write_playback_count,
			write_playback_count,
			memory_order_release);
	atomic_store_explicit(
			&channel_context->active_dtmf_stream_count,
			dtmf_stream_count,
			memory_order_release);
}

void mws_channel_sync_dtmf_hook(
		switch_core_session_t *session,
		mws_channel_t *channel_context)
{
	switch_bool_t should_install;

	if (!session || !channel_context || !channel_context->dtmf_hook_mutex) {
		return;
	}

	switch_mutex_lock(channel_context->dtmf_hook_mutex);
	should_install = atomic_load_explicit(
			&channel_context->active_dtmf_stream_count,
			memory_order_acquire) > 0 ? SWITCH_TRUE : SWITCH_FALSE;
	if (should_install && !channel_context->dtmf_hook_installed) {
		if (switch_core_event_hook_add_recv_dtmf(
				session,
				mws_on_channel_recv_dtmf) == SWITCH_STATUS_SUCCESS) {
			channel_context->dtmf_hook_installed = SWITCH_TRUE;
		} else {
			switch_log_printf(
					SWITCH_CHANNEL_SESSION_LOG(session),
					SWITCH_LOG_ERROR,
					"Could not attach WebSocket DTMF receive hook\n");
		}
	} else if (!should_install && channel_context->dtmf_hook_installed) {
		switch_core_event_hook_remove_recv_dtmf(
				session,
				mws_on_channel_recv_dtmf);
		channel_context->dtmf_hook_installed = SWITCH_FALSE;
	}
	switch_mutex_unlock(channel_context->dtmf_hook_mutex);
}

void mws_clear_stream_automatic_cleanup_pending(mws_stream_t *stream_context)
{
	if (stream_context && atomic_exchange_explicit(
			&stream_context->automatic_cleanup_counted,
			0,
			memory_order_acq_rel)) {
		atomic_fetch_sub_explicit(
				&mws_globals.pending_automatic_cleanups,
				1,
				memory_order_release);
	}
}

switch_bool_t mws_claim_stream_teardown(mws_stream_t *stream_context)
{
	switch_bool_t claimed = SWITCH_FALSE;

	switch_mutex_lock(stream_context->worker_state_mutex);
	if (!atomic_load_explicit(
			&stream_context->teardown_claimed,
			memory_order_acquire)) {
		atomic_store_explicit(
				&stream_context->teardown_claimed,
				true,
				memory_order_release);
		claimed = SWITCH_TRUE;
	}
	switch_mutex_unlock(stream_context->worker_state_mutex);

	return claimed;
}

switch_bool_t mws_complete_stream_startup(mws_stream_t *stream_context)
{
	switch_bool_t committed;

	switch_mutex_lock(stream_context->worker_state_mutex);
	committed = !atomic_load_explicit(
			&stream_context->teardown_claimed,
			memory_order_acquire);
	atomic_store_explicit(
			&stream_context->startup_complete,
			true,
			memory_order_release);
	switch_thread_cond_broadcast(stream_context->worker_state_condition);
	switch_mutex_unlock(stream_context->worker_state_mutex);

	return committed;
}

void mws_wait_for_stream_startup(mws_stream_t *stream_context)
{
	switch_mutex_lock(stream_context->worker_state_mutex);
	while (!atomic_load_explicit(
			&stream_context->startup_complete,
			memory_order_acquire)) {
		switch_thread_cond_wait(
				stream_context->worker_state_condition,
				stream_context->worker_state_mutex);
	}
	switch_mutex_unlock(stream_context->worker_state_mutex);
}

static mws_channel_t *get_or_create_channel_context_locked(
		switch_core_session_t *session)
{
	switch_channel_t *channel = switch_core_session_get_channel(session);
	mws_channel_t *channel_context = switch_channel_get_private(
			channel,
			MWS_CHANNEL_CONTEXT_PRIVATE);

	if (channel_context) {
		return channel_context;
	}

	channel_context = switch_core_session_alloc(
			session,
			sizeof(*channel_context));
	if (!channel_context ||
			switch_mutex_init(
					&channel_context->mutex,
					SWITCH_MUTEX_UNNESTED,
					switch_core_session_get_pool(session)) !=
			SWITCH_STATUS_SUCCESS ||
			switch_mutex_init(
					&channel_context->dtmf_hook_mutex,
					SWITCH_MUTEX_UNNESTED,
					switch_core_session_get_pool(session)) !=
			SWITCH_STATUS_SUCCESS ||
			switch_thread_cond_create(
					&channel_context->condition,
					switch_core_session_get_pool(session)) !=
			SWITCH_STATUS_SUCCESS) {
		return NULL;
	}

	channel_context->session_uuid = switch_core_session_strdup(
			session,
			switch_core_session_get_uuid(session));
	if (!channel_context->session_uuid) {
		return NULL;
	}
	mws_media_callback_clock_init(&channel_context->read_playback_clock);
	mws_media_callback_clock_init(&channel_context->write_playback_clock);
	atomic_init(&channel_context->active_capture_mode_mask, 0);
	atomic_init(&channel_context->active_read_playback_count, 0);
	atomic_init(&channel_context->active_write_playback_count, 0);
	atomic_init(&channel_context->active_dtmf_stream_count, 0);

	switch_channel_set_private(
			channel,
			MWS_CHANNEL_CONTEXT_PRIVATE,
			channel_context);

	return channel_context;
}

mws_admission_result_t mws_reserve_stream_admission(
		switch_core_session_t *session,
		mws_channel_t **reserved_channel)
{
	mws_channel_t *channel_context;
	mws_admission_result_t result = MWS_ADMISSION_OK;
	uint32_t maximum_streams;
	uint32_t maximum_streams_per_channel;

	switch_mutex_lock(mws_globals.config_mutex);
	maximum_streams = (uint32_t) mws_globals.config.maximum_streams;
	maximum_streams_per_channel =
			(uint32_t) mws_globals.config.maximum_streams_per_channel;
	switch_mutex_unlock(mws_globals.config_mutex);

	switch_mutex_lock(mws_globals.streams_mutex);
	if (mws_globals.reserved_streams >= maximum_streams) {
		result = MWS_ADMISSION_GLOBAL_LIMIT;
		goto done;
	}

	channel_context = get_or_create_channel_context_locked(session);
	if (!channel_context) {
		result = MWS_ADMISSION_NO_MEMORY;
		goto done;
	}
	result = mws_stream_admission_reserve(
			&mws_globals.reserved_streams,
			&channel_context->reserved_streams,
			maximum_streams,
			maximum_streams_per_channel);
	if (result == MWS_ADMISSION_OK) {
		*reserved_channel = channel_context;
	}

done:
	switch_mutex_unlock(mws_globals.streams_mutex);
	return result;
}

void mws_release_channel_admission(mws_channel_t *channel_context)
{
	if (!channel_context) {
		return;
	}

	switch_mutex_lock(mws_globals.streams_mutex);
	switch_assert(mws_globals.reserved_streams > 0);
	switch_assert(channel_context->reserved_streams > 0);
	mws_stream_admission_release(
			&mws_globals.reserved_streams,
			&channel_context->reserved_streams);
	switch_mutex_unlock(mws_globals.streams_mutex);
}

void mws_release_stream_admission(mws_stream_t *stream_context)
{
	if (!stream_context || !stream_context->admission_reserved) {
		return;
	}

	switch_mutex_lock(mws_globals.streams_mutex);
	if (stream_context->admission_reserved) {
		switch_assert(mws_globals.reserved_streams > 0);
		switch_assert(stream_context->admission_channel_context);
		switch_assert(
				stream_context->admission_channel_context->reserved_streams > 0);
		mws_stream_admission_release(
				&mws_globals.reserved_streams,
				&stream_context->admission_channel_context->reserved_streams);
		stream_context->admission_reserved = SWITCH_FALSE;
		stream_context->admission_channel_context = NULL;
	}
	switch_mutex_unlock(mws_globals.streams_mutex);
}

void mws_release_stream_channel_admission(mws_stream_t *stream_context)
{
	switch_mutex_lock(mws_globals.streams_mutex);
	if (stream_context->admission_reserved &&
			stream_context->admission_channel_context) {
		switch_assert(
				stream_context->admission_channel_context->reserved_streams > 0);
		stream_context->admission_channel_context->reserved_streams--;
		stream_context->admission_channel_context = NULL;
	}
	switch_mutex_unlock(mws_globals.streams_mutex);
}

void mws_keep_stream_slot_until_cleanup(
		mws_stream_t *stream_context)
{
	switch_mutex_lock(mws_globals.streams_mutex);
	switch_assert(stream_context->admission_reserved);
	stream_context->cleanup_holds_stream_slot = SWITCH_TRUE;
	switch_mutex_unlock(mws_globals.streams_mutex);
}

void mws_defer_claimed_stream_cleanup(mws_stream_t *stream_context)
{
	mws_retain_stream_resource_borrow(stream_context);
	mws_defer_claimed_stream_cleanup_with_borrow(stream_context);
}

void mws_defer_claimed_stream_cleanup_with_borrow(
		mws_stream_t *stream_context)
{
	queue_detached_stream_cleanup(stream_context);
}

void mws_reopen_empty_channel_context(mws_channel_t *channel_context)
{
	switch_mutex_lock(channel_context->mutex);
	if (!channel_context->bug &&
			!channel_context->streams &&
			!channel_context->media_bug_add_in_progress) {
		mws_channel_refresh_hotpath_state_locked(channel_context);
		channel_context->closing = SWITCH_FALSE;
	}
	switch_mutex_unlock(channel_context->mutex);
}

switch_status_t mws_attach_stream_to_channel(
		mws_channel_t *channel_context,
		mws_stream_t *stream_context)
{
	switch_mutex_lock(channel_context->mutex);
	if (channel_context->closing) {
		switch_mutex_unlock(channel_context->mutex);
		return SWITCH_STATUS_FALSE;
	}

	atomic_store_explicit(
			&stream_context->channel_context,
			channel_context,
			memory_order_release);
	stream_context->channel_next = channel_context->streams;
	channel_context->streams = stream_context;
	mws_channel_refresh_hotpath_state_locked(channel_context);
	switch_mutex_unlock(channel_context->mutex);

	return SWITCH_STATUS_SUCCESS;
}

switch_bool_t mws_detach_stream_from_channel(
		mws_stream_t *stream_context)
{
	mws_channel_t *channel_context = atomic_load_explicit(
			&stream_context->channel_context,
			memory_order_acquire);
	mws_stream_t **current;
	switch_bool_t removed = SWITCH_FALSE;
	switch_bool_t last_stream = SWITCH_FALSE;

	if (!channel_context) {
		return SWITCH_FALSE;
	}

	switch_mutex_lock(channel_context->mutex);
	for (current = &channel_context->streams; *current;
			current = &(*current)->channel_next) {
		if (*current == stream_context) {
			*current = stream_context->channel_next;
			stream_context->channel_next = NULL;
			atomic_store_explicit(
					&stream_context->channel_context,
					NULL,
					memory_order_release);
			removed = SWITCH_TRUE;
			break;
		}
	}
	if (removed) {
		mws_clear_stream_automatic_cleanup_pending(stream_context);
		mws_channel_refresh_hotpath_state_locked(channel_context);
	}
	if (removed && !channel_context->streams) {
		channel_context->closing = SWITCH_TRUE;
		last_stream = SWITCH_TRUE;
	}
	switch_mutex_unlock(channel_context->mutex);

	return last_stream;
}

switch_bool_t mws_stream_is_registered(mws_stream_t *stream_context)
{
	switch_bool_t registered;

	switch_mutex_lock(mws_globals.streams_mutex);
	registered = stream_context->registered;
	switch_mutex_unlock(mws_globals.streams_mutex);

	return registered;
}

switch_status_t mws_collect_registered_streams(
		const char *session_uuid,
		const char *stream_id,
		mws_stream_t ***stream_contexts,
		switch_size_t *stream_count)
{
	mws_stream_t *current;
	mws_stream_t **matches = NULL;
	switch_size_t capacity = 0;
	switch_size_t index = 0;

	*stream_contexts = NULL;
	*stream_count = 0;

	switch_mutex_lock(mws_globals.streams_mutex);
	if (!zstr(stream_id)) {
		current = mws_globals.stream_index ?
				(mws_stream_t *) switch_core_hash_find(
						mws_globals.stream_index,
						stream_id) : NULL;
		if (current &&
				!strcmp(current->session_uuid, session_uuid) &&
				atomic_load_explicit(
						&current->startup_complete,
						memory_order_acquire)) {
			matches = calloc(1, sizeof(*matches));
			if (!matches) {
				switch_mutex_unlock(mws_globals.streams_mutex);
				return SWITCH_STATUS_MEMERR;
			}
			current->resource_borrow_count++;
			matches[index++] = current;
		}
		switch_mutex_unlock(mws_globals.streams_mutex);
		*stream_contexts = matches;
		*stream_count = index;
		return SWITCH_STATUS_SUCCESS;
	}
	for (current = mws_globals.streams; current; current = current->next) {
		if (!strcmp(current->session_uuid, session_uuid)) {
			capacity++;
		}
	}
	if (capacity) {
		matches = calloc(capacity, sizeof(*matches));
	}
	if (capacity && !matches) {
		switch_mutex_unlock(mws_globals.streams_mutex);
		return SWITCH_STATUS_MEMERR;
	}
	for (current = mws_globals.streams; current; current = current->next) {
		if (!strcmp(current->session_uuid, session_uuid) &&
				atomic_load_explicit(
						&current->startup_complete,
						memory_order_acquire)) {
			current->resource_borrow_count++;
			matches[index++] = current;
		}
	}
	switch_mutex_unlock(mws_globals.streams_mutex);

	*stream_contexts = matches;
	*stream_count = index;
	return SWITCH_STATUS_SUCCESS;
}

void mws_release_registered_streams(
		mws_stream_t ***stream_contexts,
		switch_size_t stream_count)
{
	mws_stream_t **matches;
	switch_size_t index;

	if (!stream_contexts) {
		return;
	}

	matches = *stream_contexts;
	*stream_contexts = NULL;
	for (index = 0; index < stream_count; index++) {
		mws_release_stream_resource_borrow(matches[index]);
	}
	switch_safe_free(matches);
}

void mws_unregister_stream(mws_stream_t *stream_context)
{
	switch_memory_pool_t *pool = NULL;

	switch_mutex_lock(mws_globals.streams_mutex);

	if (stream_context->registered) {
		if (mws_globals.stream_index) {
			(void) switch_core_hash_delete(
					mws_globals.stream_index,
					stream_context->stream_id);
		}
		if (stream_context->prev) {
			stream_context->prev->next = stream_context->next;
		} else {
			switch_assert(mws_globals.streams == stream_context);
			mws_globals.streams = stream_context->next;
		}
		if (stream_context->next) {
			stream_context->next->prev = stream_context->prev;
		}
		stream_context->prev = NULL;
		stream_context->next = NULL;
		stream_context->registered = SWITCH_FALSE;
		if (mws_globals.active_streams > 0) {
			mws_globals.active_streams--;
		}
		if (stream_context->admission_reserved) {
			if (stream_context->admission_channel_context) {
				switch_assert(
						stream_context->admission_channel_context->
						reserved_streams > 0);
				stream_context->admission_channel_context->
						reserved_streams--;
				stream_context->admission_channel_context = NULL;
			}
			if (!stream_context->cleanup_holds_stream_slot) {
				switch_assert(mws_globals.reserved_streams > 0);
				mws_globals.reserved_streams--;
				stream_context->admission_reserved = SWITCH_FALSE;
			}
		}
		stream_context->resource_release_requested = SWITCH_TRUE;
		pool = claim_stream_resource_pool_locked(stream_context);
	}

	switch_mutex_unlock(mws_globals.streams_mutex);
	destroy_stream_resource_pool(stream_context, pool);
}

void mws_finish_detached_stream_cleanup(mws_stream_t *stream_context)
{
	mws_captured_audio_resampler_statistics_t
			captured_resampler_statistics;
	mws_playback_audio_resampler_statistics_t
			playback_resampler_statistics;
	mws_stream_statistics_t final_statistics;
	switch_size_t native_ring_buffered_bytes = 0;
	switch_status_t worker_status;

	stream_context->channel_next = NULL;
	mws_wait_for_stream_startup(stream_context);
	worker_status = mws_stop_stream_worker(stream_context);
	if (worker_status != SWITCH_STATUS_SUCCESS) {
		switch_log_printf(
			SWITCH_CHANNEL_UUID_LOG(stream_context->session_uuid),
			SWITCH_LOG_CRIT,
			"Could not detach stream from transport worker\n");
	}

	memset(&captured_resampler_statistics, 0,
			sizeof(captured_resampler_statistics));
	memset(&playback_resampler_statistics, 0,
			sizeof(playback_resampler_statistics));
	mws_snapshot_stream_statistics(
			stream_context,
			&final_statistics);
	if (stream_context->captured_audio_resampler_initialized) {
		mws_captured_audio_resampler_snapshot(
				&stream_context->captured_audio_resampler,
				&captured_resampler_statistics);
	}
	if (stream_context->playback_audio_resampler_initialized) {
		mws_playback_audio_resampler_snapshot(
				&stream_context->playback_audio_resampler,
				&playback_resampler_statistics);
	}

	native_ring_buffered_bytes =
			mws_captured_audio_buffer_discard_ring(
				&stream_context->captured_audio_buffer);

	switch_log_printf(
		SWITCH_CHANNEL_UUID_LOG(stream_context->session_uuid),
		SWITCH_LOG_NOTICE,
		"WebSocket stream cleanup complete: stream_id=%s "
		"captured_media_frames=%" SWITCH_UINT64_T_FMT
		" captured_native_bytes=%" SWITCH_UINT64_T_FMT
		" libcurl_submitted_frames=%" SWITCH_UINT64_T_FMT
		" libcurl_submitted_bytes=%" SWITCH_UINT64_T_FMT
		" text_frames_sent=%" SWITCH_UINT64_T_FMT
		" text_bytes_sent=%" SWITCH_UINT64_T_FMT
		" native_pcm_consumed_bytes=%" SWITCH_UINT64_T_FMT
		" target_pcm_produced_bytes=%" SWITCH_UINT64_T_FMT
		" native_ring_buffered_bytes=%" SWITCH_SIZE_T_FMT
		" native_pcm_processing_failed_bytes=%" SWITCH_UINT64_T_FMT
		" pending_target_pcm_dropped_bytes=%" SWITCH_UINT64_T_FMT
		" native_drop_events=%" SWITCH_UINT64_T_FMT
		" native_dropped_bytes=%" SWITCH_UINT64_T_FMT
		" native_format_generation=%" SWITCH_UINT64_T_FMT
		" invalid_native_frames=%" SWITCH_UINT64_T_FMT
		" media_callback_budget_hits=%" SWITCH_UINT64_T_FMT
		" native_ring_lock_contentions=%" SWITCH_UINT64_T_FMT
		" fallback_chunk_drops=%" SWITCH_UINT64_T_FMT
		" fallback_chunk_stores=%" SWITCH_UINT64_T_FMT
		" fallback_chunk_overwrites=%" SWITCH_UINT64_T_FMT
		" fallback_chunk_overwritten_bytes=%" SWITCH_UINT64_T_FMT
		" fallback_chunk_abandoned_bytes=%" SWITCH_UINT64_T_FMT
		" stale_ring_discarded_bytes=%" SWITCH_UINT64_T_FMT
		" worker_source_format_changes=%" SWITCH_UINT64_T_FMT
		" resampler_creates=%" SWITCH_UINT64_T_FMT
		" resampler_errors=%" SWITCH_UINT64_T_FMT
		" native_rate_hz=%u target_rate_hz=%d native_channels=%u"
		" transport=%s curl_result=%d multi_result=%d"
		" inbound_frames=%" SWITCH_UINT64_T_FMT
		" inbound_bytes=%" SWITCH_UINT64_T_FMT
		" inbound_binary_frames=%" SWITCH_UINT64_T_FMT
		" inbound_binary_bytes=%" SWITCH_UINT64_T_FMT
		" inbound_text_frames=%" SWITCH_UINT64_T_FMT
		" inbound_text_bytes=%" SWITCH_UINT64_T_FMT
		" clear_commands=%" SWITCH_UINT64_T_FMT
		" clear_discarded_samples=%" SWITCH_UINT64_T_FMT
		" api_commands_received=%" SWITCH_UINT64_T_FMT
		" api_commands_executed=%" SWITCH_UINT64_T_FMT
		" api_commands_failed=%" SWITCH_UINT64_T_FMT
		" api_command_result_bytes=%" SWITCH_UINT64_T_FMT
		" rejected_api_commands=%" SWITCH_UINT64_T_FMT
		" dropped_text_responses=%" SWITCH_UINT64_T_FMT
		" invalid_inbound_chunks=%" SWITCH_UINT64_T_FMT
		" playback_received_samples=%" SWITCH_UINT64_T_FMT
		" playback_source_dropped_samples=%" SWITCH_UINT64_T_FMT
		" playback_buffered_samples=%" SWITCH_UINT64_T_FMT
		" playback_mixed_samples=%" SWITCH_UINT64_T_FMT
		" playback_dropped_samples=%" SWITCH_UINT64_T_FMT
		" playback_underflow_frames=%" SWITCH_UINT64_T_FMT
		" playback_invalid_frames=%" SWITCH_UINT64_T_FMT
		" playback_callbacks=%" SWITCH_UINT64_T_FMT
		" playback_requested_samples=%" SWITCH_UINT64_T_FMT
		" playback_callback_intervals=%" SWITCH_UINT64_T_FMT
		" playback_callback_interval_total_us=%" SWITCH_UINT64_T_FMT
		" playback_callback_max_interval_us=%" SWITCH_UINT64_T_FMT
		" playback_deferred_callbacks=%" SWITCH_UINT64_T_FMT
		" playback_queued_duration_us=%" SWITCH_UINT64_T_FMT
		" playback_rate_target_queue_us=%" SWITCH_UINT64_T_FMT
		" playback_rate_filtered_queue_us=%" SWITCH_UINT64_T_FMT
		" playback_rate_adjustment_ppm=%d"
		" playback_rate_maximum_adjustment_ppm=%u"
		" playback_rate_updates=%" SWITCH_UINT64_T_FMT
		" playback_rate_limit_duration_us=%" SWITCH_UINT64_T_FMT
		" playback_format_changes=%" SWITCH_UINT64_T_FMT
		" playback_resampler_creates=%" SWITCH_UINT64_T_FMT
		" playback_resampler_errors=%" SWITCH_UINT64_T_FMT "\n",
		stream_context->stream_id,
		atomic_load_explicit(
				&stream_context->captured_media_frame_count,
				memory_order_relaxed),
		atomic_load_explicit(
				&stream_context->captured_native_byte_count,
				memory_order_relaxed),
		atomic_load_explicit(
				&stream_context->libcurl_submitted_frame_count,
				memory_order_relaxed),
		atomic_load_explicit(
				&stream_context->libcurl_submitted_byte_count,
				memory_order_relaxed),
		atomic_load_explicit(
				&stream_context->text_frame_sent_count,
				memory_order_relaxed),
		atomic_load_explicit(
				&stream_context->text_byte_sent_count,
				memory_order_relaxed),
		captured_resampler_statistics.source_consumed_bytes,
		captured_resampler_statistics.target_produced_bytes,
		native_ring_buffered_bytes,
		captured_resampler_statistics.
			source_processing_failed_bytes,
		captured_resampler_statistics.
			pending_target_dropped_bytes,
		final_statistics.captured_drop_events,
		final_statistics.captured_dropped_bytes,
		final_statistics.captured_format_generation,
		final_statistics.captured_invalid_frames,
		atomic_load_explicit(
				&stream_context->media_callback_budget_hit_count,
				memory_order_relaxed),
		final_statistics.captured_ring_lock_contentions,
		final_statistics.captured_fallback_drops,
		final_statistics.captured_fallback_stores,
		final_statistics.captured_fallback_overwrites,
		final_statistics.captured_fallback_overwritten_bytes,
		final_statistics.captured_fallback_abandoned_bytes,
		final_statistics.captured_stale_ring_discarded_bytes,
		captured_resampler_statistics.source_format_changes,
		captured_resampler_statistics.resampler_creates,
		captured_resampler_statistics.resampler_errors,
		captured_resampler_statistics.source_sample_rate,
		stream_context->target_sample_rate,
		captured_resampler_statistics.source_channels,
		mws_transport_state_name(
				stream_context->transport_terminal_state),
		(int) stream_context->curl_result,
		(int) stream_context->multi_result,
		atomic_load_explicit(
				&stream_context->inbound_frame_count,
				memory_order_relaxed),
		atomic_load_explicit(
				&stream_context->inbound_byte_count,
				memory_order_relaxed),
		atomic_load_explicit(
				&stream_context->inbound_binary_frame_count,
				memory_order_relaxed),
		atomic_load_explicit(
				&stream_context->inbound_binary_byte_count,
				memory_order_relaxed),
		atomic_load_explicit(
				&stream_context->inbound_text_frame_count,
				memory_order_relaxed),
		atomic_load_explicit(
				&stream_context->inbound_text_byte_count,
				memory_order_relaxed),
		atomic_load_explicit(
				&stream_context->clear_command_count,
				memory_order_relaxed),
		atomic_load_explicit(
				&stream_context->clear_discarded_sample_count,
				memory_order_relaxed),
		atomic_load_explicit(
				&stream_context->api_command_received_count,
				memory_order_relaxed),
		atomic_load_explicit(
				&stream_context->api_command_executed_count,
				memory_order_relaxed),
		atomic_load_explicit(
				&stream_context->api_command_failed_count,
				memory_order_relaxed),
		atomic_load_explicit(
				&stream_context->api_command_result_byte_count,
				memory_order_relaxed),
		atomic_load_explicit(
				&stream_context->rejected_api_command_count,
				memory_order_relaxed),
		atomic_load_explicit(
				&stream_context->dropped_text_response_count,
				memory_order_relaxed),
		atomic_load_explicit(
				&stream_context->invalid_inbound_chunk_count,
				memory_order_relaxed),
		final_statistics.playback_received_samples,
		final_statistics.playback_source_dropped_samples,
		final_statistics.playback_buffered_samples,
		final_statistics.playback_mixed_samples,
		final_statistics.playback_dropped_samples,
		final_statistics.playback_underflow_frames,
		final_statistics.playback_invalid_frames,
		final_statistics.playback_callbacks,
		final_statistics.playback_requested_samples,
		final_statistics.playback_callback_intervals,
		final_statistics.playback_callback_interval_total_us,
		final_statistics.playback_callback_max_interval_us,
		final_statistics.playback_deferred_callbacks,
		final_statistics.playback_queued_duration_us,
		final_statistics.playback_rate_target_queue_us,
		final_statistics.playback_rate_filtered_queue_us,
		final_statistics.playback_rate_adjustment_ppm,
		final_statistics.playback_rate_maximum_adjustment_ppm,
		final_statistics.playback_rate_updates,
		final_statistics.playback_rate_limit_duration_us,
		atomic_load_explicit(
				&stream_context->playback_format_change_count,
				memory_order_relaxed),
		playback_resampler_statistics.resampler_create_count,
		playback_resampler_statistics.resampler_error_count);
	switch_log_printf(
		SWITCH_CHANNEL_UUID_LOG(stream_context->session_uuid),
		SWITCH_LOG_NOTICE,
		"WebSocket playback callback timing: stream_id=%s"
		" callback_max_interval_us=%" SWITCH_UINT64_T_FMT
		" callback_max_lateness_us=%" SWITCH_UINT64_T_FMT
		" callback_gap_intervals=%" SWITCH_UINT64_T_FMT
		" module_dispatch_max_delay_us=%" SWITCH_UINT64_T_FMT
		" observation_snapshot_misses=%" SWITCH_UINT64_T_FMT
		" max_gap_valid=%d"
		" max_gap_observed_at_monotonic_us=%" SWITCH_UINT64_T_FMT
		" max_gap_age_us=%" SWITCH_UINT64_T_FMT
		" max_gap_callback_interval_us=%" SWITCH_UINT64_T_FMT
		" max_gap_expected_interval_us=%" SWITCH_UINT64_T_FMT
		" max_gap_lateness_us=%" SWITCH_UINT64_T_FMT
		" max_gap_state=%s"
		" max_gap_dispatch_delay_us=%" SWITCH_UINT64_T_FMT
		" max_gap_source_queued_bytes=%" SWITCH_UINT64_T_FMT
		" max_gap_queued_bytes=%" SWITCH_UINT64_T_FMT
		" max_gap_websocket_audio_seen=%d"
		" max_gap_websocket_audio_age_us=%" SWITCH_UINT64_T_FMT
		" max_gap_buffer_write_seen=%d"
		" max_gap_buffer_write_age_us=%" SWITCH_UINT64_T_FMT
		" max_gap_worker_visit_seen=%d"
		" max_gap_worker_visit_age_us=%" SWITCH_UINT64_T_FMT "\n",
		stream_context->stream_id,
		final_statistics.playback_callback_max_interval_us,
		final_statistics.playback_callback_max_lateness_us,
		final_statistics.playback_callback_gap_intervals,
		final_statistics.playback_module_dispatch_max_delay_us,
		final_statistics.playback_observation_snapshot_misses,
		final_statistics.playback_maximum_gap.valid ? 1 : 0,
		final_statistics.playback_maximum_gap.
			observed_at_monotonic_us,
		final_statistics.playback_maximum_gap.observation_age_us,
		final_statistics.playback_maximum_gap.
			callback_entry_interval_us,
		final_statistics.playback_maximum_gap.
			callback_expected_interval_us,
		final_statistics.playback_maximum_gap.callback_lateness_us,
		mws_playback_state_name((mws_playback_state_t)
			final_statistics.playback_maximum_gap.playback_state),
		final_statistics.playback_maximum_gap.
			module_dispatch_delay_us,
		final_statistics.playback_maximum_gap.source_queued_bytes,
		final_statistics.playback_maximum_gap.playback_queued_bytes,
		final_statistics.playback_maximum_gap.websocket_audio_seen ?
			1 : 0,
		final_statistics.playback_maximum_gap.websocket_audio_age_us,
		final_statistics.playback_maximum_gap.
			playback_buffer_write_seen ? 1 : 0,
		final_statistics.playback_maximum_gap.
			playback_buffer_write_age_us,
		final_statistics.playback_maximum_gap.worker_visit_seen ? 1 : 0,
		final_statistics.playback_maximum_gap.worker_visit_age_us);
	switch_log_printf(
		SWITCH_CHANNEL_UUID_LOG(stream_context->session_uuid),
		SWITCH_LOG_NOTICE,
		"WebSocket playback underflow timing: stream_id=%s"
		" underflow_count=%" SWITCH_UINT64_T_FMT
		" underflow_with_source_audio_count=%" SWITCH_UINT64_T_FMT
		" underflow_valid=%d"
		" underflow_observed_at_monotonic_us=%" SWITCH_UINT64_T_FMT
		" underflow_age_us=%" SWITCH_UINT64_T_FMT
		" underflow_callback_interval_us=%" SWITCH_UINT64_T_FMT
		" underflow_expected_interval_us=%" SWITCH_UINT64_T_FMT
		" underflow_callback_lateness_us=%" SWITCH_UINT64_T_FMT
		" underflow_state=%s"
		" underflow_dispatch_delay_us=%" SWITCH_UINT64_T_FMT
		" underflow_source_queued_bytes=%" SWITCH_UINT64_T_FMT
		" underflow_queued_bytes=%" SWITCH_UINT64_T_FMT
		" underflow_websocket_audio_seen=%d"
		" underflow_websocket_audio_age_us=%" SWITCH_UINT64_T_FMT
		" underflow_buffer_write_seen=%d"
		" underflow_buffer_write_age_us=%" SWITCH_UINT64_T_FMT
		" underflow_worker_visit_seen=%d"
		" underflow_worker_visit_age_us=%" SWITCH_UINT64_T_FMT "\n",
		stream_context->stream_id,
		final_statistics.playback_underflow_frames,
		final_statistics.playback_underflow_with_source_audio_count,
		final_statistics.playback_last_underflow.valid ? 1 : 0,
		final_statistics.playback_last_underflow.
			observed_at_monotonic_us,
		final_statistics.playback_last_underflow.observation_age_us,
		final_statistics.playback_last_underflow.
			callback_entry_interval_us,
		final_statistics.playback_last_underflow.
			callback_expected_interval_us,
		final_statistics.playback_last_underflow.callback_lateness_us,
		mws_playback_state_name((mws_playback_state_t)
			final_statistics.playback_last_underflow.playback_state),
		final_statistics.playback_last_underflow.
			module_dispatch_delay_us,
		final_statistics.playback_last_underflow.source_queued_bytes,
		final_statistics.playback_last_underflow.playback_queued_bytes,
		final_statistics.playback_last_underflow.websocket_audio_seen ?
			1 : 0,
		final_statistics.playback_last_underflow.
			websocket_audio_age_us,
		final_statistics.playback_last_underflow.
			playback_buffer_write_seen ? 1 : 0,
		final_statistics.playback_last_underflow.
			playback_buffer_write_age_us,
		final_statistics.playback_last_underflow.worker_visit_seen ?
			1 : 0,
		final_statistics.playback_last_underflow.worker_visit_age_us);
	if (mws_stream_is_registered(stream_context)) {
		mws_unregister_stream(stream_context);
	}
	mws_release_stream_resource_borrow(stream_context);
}
void mws_stop_all_streams(void)
{
	uint32_t idle_iterations = 0;
	const uint32_t max_idle_iterations = 10000;

	for (;;) {
		char uuid[SWITCH_UUID_FORMATTED_LENGTH + 1] = "";
		switch_core_session_t *session;

		switch_mutex_lock(mws_globals.streams_mutex);

		if (mws_globals.streams) {
			switch_copy_string(
					uuid,
					mws_globals.streams->session_uuid,
					sizeof(uuid));
		}

		switch_mutex_unlock(mws_globals.streams_mutex);

		if (zstr(uuid)) {
			break;
		}

		if ((session = switch_core_session_locate(uuid))) {
			mws_stream_t **stream_contexts = NULL;
			switch_size_t stream_count = 0;
			switch_size_t stopped_count = 0;

			if (mws_collect_registered_streams(
					uuid,
					NULL,
					&stream_contexts,
					&stream_count) != SWITCH_STATUS_SUCCESS) {
				switch_core_session_rwunlock(session);
				switch_yield(1000);
				if (++idle_iterations >= max_idle_iterations) {
					switch_log_printf(
							SWITCH_CHANNEL_LOG,
							SWITCH_LOG_CRIT,
							"Timed out waiting for registered WebSocket "
							"streams to drain during shutdown\n");
					break;
				}
				continue;
			}

			if (stream_count) {
				(void) mws_stop_registered_streams(
						session,
						stream_contexts,
						stream_count,
						&stopped_count);
			}

			mws_release_registered_streams(&stream_contexts, stream_count);
			switch_core_session_rwunlock(session);
			if (stopped_count) {
				idle_iterations = 0;
			} else {
				switch_yield(1000);
				if (++idle_iterations >= max_idle_iterations) {
					switch_log_printf(
							SWITCH_CHANNEL_LOG,
							SWITCH_LOG_CRIT,
							"Timed out waiting for WebSocket streams to stop "
							"during shutdown\n");
					break;
				}
			}
		} else {
			switch_yield(1000);
			if (++idle_iterations >= max_idle_iterations) {
				switch_log_printf(
						SWITCH_CHANNEL_LOG,
						SWITCH_LOG_CRIT,
						"Timed out waiting for detached WebSocket streams "
						"during shutdown\n");
				break;
			}
		}
	}
}

switch_status_t mws_stop_registered_streams(
		switch_core_session_t *session,
		mws_stream_t **stream_contexts,
		switch_size_t stream_count,
		switch_size_t *stopped_count)
{
	mws_channel_t *channel_context = NULL;
	mws_channel_t *empty_channel_context = NULL;
	switch_media_bug_t *bug;
	switch_bool_t *claimed;
	switch_size_t index;
	switch_status_t overall_status = SWITCH_STATUS_SUCCESS;

	if (stopped_count) {
		*stopped_count = 0;
	}
	if (!stream_count) {
		return SWITCH_STATUS_SUCCESS;
	}
	claimed = calloc(stream_count, sizeof(*claimed));
	if (!claimed) {
		return SWITCH_STATUS_MEMERR;
	}

	for (index = 0; index < stream_count; index++) {
		mws_stream_t *stream_context = stream_contexts[index];

		if (!mws_claim_stream_teardown(stream_context)) {
			continue;
		}
		claimed[index] = SWITCH_TRUE;
		if (mws_build_stop_message(
				stream_context,
				"stopped",
				NULL,
				NULL) != SWITCH_STATUS_SUCCESS) {
			overall_status = SWITCH_STATUS_FALSE;
			switch_log_printf(
					SWITCH_CHANNEL_SESSION_LOG(session),
					SWITCH_LOG_ERROR,
					"Could not build WebSocket stop message: "
					"stream_id=%s\n",
					stream_context->stream_id);
		}
		atomic_store_explicit(
				&stream_context->shutdown_requested,
				true,
				memory_order_release);
		if (!channel_context) {
			channel_context = atomic_load_explicit(
					&stream_context->channel_context,
					memory_order_acquire);
		}
	}

	if (channel_context) {
		switch_mutex_lock(channel_context->mutex);
		while (channel_context->media_bug_add_in_progress) {
			switch_thread_cond_wait(
					channel_context->condition,
					channel_context->mutex);
		}
		switch_mutex_unlock(channel_context->mutex);
	}

	for (index = 0; index < stream_count; index++) {
		mws_stream_t *stream_context = stream_contexts[index];
		mws_channel_t *stream_channel_context = atomic_load_explicit(
				&stream_context->channel_context,
				memory_order_acquire);

		if (!claimed[index]) {
			continue;
		}

		if (mws_detach_stream_from_channel(stream_context)) {
			empty_channel_context = stream_channel_context;
		}
		if (mws_request_stream_worker_stop(stream_context) !=
				SWITCH_STATUS_SUCCESS) {
			overall_status = SWITCH_STATUS_FALSE;
		}
	}

	if (channel_context) {
		mws_channel_sync_dtmf_hook(session, channel_context);
	}

	for (index = 0; index < stream_count; index++) {
		mws_stream_t *stream_context = stream_contexts[index];

		if (!claimed[index]) {
			continue;
		}

		if (mws_wait_for_stream_worker_stop(stream_context) !=
				SWITCH_STATUS_SUCCESS) {
			overall_status = SWITCH_STATUS_FALSE;
			continue;
		}
		if (mws_stream_is_registered(stream_context)) {
			mws_apply_stream_terminal_variables(session, stream_context);
			mws_unregister_stream(stream_context);
		}
		if (stopped_count) {
			(*stopped_count)++;
		}
	}

	if (empty_channel_context) {
		switch_mutex_lock(empty_channel_context->mutex);
		bug = empty_channel_context->bug;
		switch_mutex_unlock(empty_channel_context->mutex);
		if (bug) {
			if (switch_core_media_bug_remove(session, &bug) !=
					SWITCH_STATUS_SUCCESS) {
				overall_status = SWITCH_STATUS_FALSE;
			} else {
				mws_reopen_empty_channel_context(empty_channel_context);
			}
		} else {
			mws_reopen_empty_channel_context(empty_channel_context);
		}
	}

	switch_safe_free(claimed);
	return overall_status;
}

switch_status_t mws_stop_registered_stream(
		switch_core_session_t *session,
		mws_stream_t *stream_context)
{
	mws_stream_t *stream_contexts[] = {stream_context};

	return mws_stop_registered_streams(
			session,
			stream_contexts,
			1,
			NULL);
}
