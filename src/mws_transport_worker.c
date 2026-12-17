#include "mws_internal.h"

static switch_status_t stop_transport_worker(mws_transport_worker_t *worker);
static void stop_transport_worker_for_lifetime_safety(
		mws_transport_worker_t *worker,
		switch_bool_t cleanup_streams);

static void worker_acknowledge_add(mws_stream_t *stream_context)
{
	switch_mutex_lock(stream_context->worker_state_mutex);
	stream_context->worker_attached = SWITCH_TRUE;
	stream_context->worker_removed = SWITCH_FALSE;
	switch_thread_cond_broadcast(stream_context->worker_state_condition);
	switch_mutex_unlock(stream_context->worker_state_mutex);
}

static switch_bool_t worker_claim_assignment_locked(
		mws_stream_t *stream_context)
{
	switch_bool_t claimed = stream_context->worker_assignment_counted;

	stream_context->worker_assignment_counted = SWITCH_FALSE;

	return claimed;
}

static void worker_acknowledge_remove(mws_stream_t *stream_context)
{
	mws_transport_worker_t *worker;
	switch_bool_t release_assignment;

	switch_mutex_lock(stream_context->worker_state_mutex);
	stream_context->worker_attached = SWITCH_FALSE;
	stream_context->worker_remove_queued = SWITCH_FALSE;
	stream_context->worker_removed = SWITCH_TRUE;
	worker = stream_context->transport_worker;
	release_assignment = worker_claim_assignment_locked(stream_context);
	switch_thread_cond_broadcast(stream_context->worker_state_condition);
	switch_mutex_unlock(stream_context->worker_state_mutex);

	if (worker && release_assignment) {
		switch_mutex_lock(worker->mutex);
		switch_assert(worker->assigned_streams > 0);
		worker->assigned_streams--;
		switch_mutex_unlock(worker->mutex);
	}
}

static switch_bool_t transport_worker_is_running(
		mws_transport_worker_t *worker)
{
	switch_bool_t running;

	switch_mutex_lock(worker->mutex);
	running = worker->running;
	switch_mutex_unlock(worker->mutex);

	return running;
}

static mws_transport_worker_t *reserve_transport_worker(void)
{
	mws_transport_worker_t *selected_worker = NULL;
	uint32_t selected_load = UINT32_MAX;
	uint32_t start;
	uint32_t offset;

	switch_mutex_lock(mws_globals.transport_assignment_mutex);
	if (mws_globals.transport_workers_stopping ||
			!mws_globals.transport_workers || !mws_globals.transport_worker_count) {
		switch_mutex_unlock(mws_globals.transport_assignment_mutex);
		return NULL;
	}

	start = mws_globals.next_transport_worker++ % mws_globals.transport_worker_count;
	for (offset = 0; offset < mws_globals.transport_worker_count; offset++) {
		mws_transport_worker_t *worker = &mws_globals.transport_workers[
				(start + offset) % mws_globals.transport_worker_count];

		switch_mutex_lock(worker->mutex);
		if (worker->running && !worker->stopping &&
				worker->assigned_streams < selected_load) {
			selected_worker = worker;
			selected_load = worker->assigned_streams;
		}
		switch_mutex_unlock(worker->mutex);
	}

	if (selected_worker) {
		switch_mutex_lock(selected_worker->mutex);
		if (selected_worker->running && !selected_worker->stopping) {
			selected_worker->assigned_streams++;
		} else {
			switch_mutex_unlock(selected_worker->mutex);
			selected_worker = NULL;
			goto selection_complete;
		}
		switch_mutex_unlock(selected_worker->mutex);
	}

selection_complete:
	switch_mutex_unlock(mws_globals.transport_assignment_mutex);

	return selected_worker;
}

static void release_transport_worker_reservation(
		mws_transport_worker_t *worker)
{
	if (!worker) {
		return;
	}

	switch_mutex_lock(worker->mutex);
	switch_assert(worker->assigned_streams > 0);
	worker->assigned_streams--;
	switch_mutex_unlock(worker->mutex);
}

static switch_bool_t worker_command_uses_regular_slot(
		const mws_worker_command_t *command)
{
	return command && (command->type == MWS_WORKER_COMMAND_ADD ||
			command->type == MWS_WORKER_COMMAND_CLEAR);
}

static switch_bool_t worker_command_is_known(
		const mws_worker_command_t *command)
{
	if (!command) {
		return SWITCH_FALSE;
	}

	switch (command->type) {
	case MWS_WORKER_COMMAND_ADD:
	case MWS_WORKER_COMMAND_REMOVE:
	case MWS_WORKER_COMMAND_CLEAR:
	case MWS_WORKER_COMMAND_STOP:
		return SWITCH_TRUE;
	default:
		return SWITCH_FALSE;
	}
}

static void release_regular_worker_command_slot(
		mws_transport_worker_t *worker,
		const mws_worker_command_t *command)
{
	if (!worker_command_uses_regular_slot(command)) {
		return;
	}

	switch_mutex_lock(worker->mutex);
	switch_assert(worker->regular_commands_queued > 0);
	worker->regular_commands_queued--;
	switch_mutex_unlock(worker->mutex);
}

void mws_wake_transport_worker(mws_transport_worker_t *worker)
{
	if (!worker) {
		return;
	}
	if (atomic_exchange_explicit(
			&worker->wakeup_pending,
			true,
			memory_order_seq_cst)) {
		return;
	}

	switch_mutex_lock(worker->wakeup_mutex);
	if (worker->wakeup_multi) {
		(void) curl_multi_wakeup(worker->wakeup_multi);
	}
	switch_mutex_unlock(worker->wakeup_mutex);
}

static switch_status_t push_worker_command(
		mws_transport_worker_t *worker,
		mws_worker_command_t *command)
{
	switch_bool_t regular = worker_command_uses_regular_slot(command);
	switch_status_t status = SWITCH_STATUS_FALSE;

	if (!worker_command_is_known(command)) {
		return SWITCH_STATUS_FALSE;
	}

	switch_mutex_lock(worker->mutex);
	if (!worker->running) {
		status = SWITCH_STATUS_FALSE;
	} else if (worker->stopping &&
			command->type != MWS_WORKER_COMMAND_REMOVE &&
			command->type != MWS_WORKER_COMMAND_STOP) {
		status = SWITCH_STATUS_FALSE;
	} else if (command->type == MWS_WORKER_COMMAND_STOP &&
			worker->stop_queued) {
		status = SWITCH_STATUS_SUCCESS;
	} else if (!regular || worker->regular_commands_queued <
			MWS_MAXIMUM_QUEUED_REGULAR_WORKER_COMMANDS) {
		if (regular) {
			worker->regular_commands_queued++;
		}
		atomic_fetch_add_explicit(
				&worker->queued_command_count,
				1,
				memory_order_release);
		status = switch_queue_trypush(worker->commands, command);
		if (status != SWITCH_STATUS_SUCCESS) {
			atomic_fetch_sub_explicit(
					&worker->queued_command_count,
					1,
					memory_order_acq_rel);
			if (regular) {
				worker->regular_commands_queued--;
			}
		} else if (command->type == MWS_WORKER_COMMAND_STOP) {
			worker->stop_queued = SWITCH_TRUE;
		}
	}
	switch_mutex_unlock(worker->mutex);

	if (status == SWITCH_STATUS_SUCCESS) {
		mws_wake_transport_worker(worker);
	}

	return status;
}

static void worker_set_transport_state(
		mws_stream_t *stream_context,
		mws_transport_state_t state)
{
	if (stream_context->transport_state == state) {
		return;
	}

	switch_mutex_lock(mws_globals.worker_mutex);

	switch (stream_context->transport_state) {
	case MWS_TRANSPORT_CONNECTING:
		if (mws_globals.connecting_streams > 0) {
			mws_globals.connecting_streams--;
		}
		break;
	case MWS_TRANSPORT_OPEN:
		if (mws_globals.open_streams > 0) {
			mws_globals.open_streams--;
		}
		break;
	case MWS_TRANSPORT_RECONNECTING:
		if (mws_globals.reconnecting_streams > 0) {
			mws_globals.reconnecting_streams--;
		}
		break;
	case MWS_TRANSPORT_FAILED:
		if (mws_globals.failed_streams > 0) {
			mws_globals.failed_streams--;
		}
		break;
	case MWS_TRANSPORT_NEW:
	case MWS_TRANSPORT_CLOSED:
	default:
		break;
	}

	switch (state) {
	case MWS_TRANSPORT_CONNECTING:
		mws_globals.connecting_streams++;
		break;
	case MWS_TRANSPORT_OPEN:
		mws_globals.open_streams++;
		break;
	case MWS_TRANSPORT_RECONNECTING:
		mws_globals.reconnecting_streams++;
		break;
	case MWS_TRANSPORT_FAILED:
		mws_globals.failed_streams++;
		break;
	case MWS_TRANSPORT_NEW:
	case MWS_TRANSPORT_CLOSED:
	default:
		break;
	}

	stream_context->transport_state = state;
	if (state != MWS_TRANSPORT_RECONNECTING) {
		stream_context->next_reconnect_at = 0;
	}
	switch_mutex_unlock(mws_globals.worker_mutex);
}

/* Adds the channel's event data, or just Unique-ID once the session is gone. */
static void worker_mark_transport_open(mws_stream_t *stream_context)
{
	switch_bool_t reconnected;
	switch_time_t now;

	if (stream_context->transport_state != MWS_TRANSPORT_CONNECTING) {
		return;
	}

	now = switch_mono_micro_time_now();
	reconnected = stream_context->consecutive_reconnect_attempts > 0;
	worker_set_transport_state(stream_context, MWS_TRANSPORT_OPEN);
	if (reconnected) {
		switch_mutex_lock(mws_globals.worker_mutex);
		stream_context->reconnect_success_count++;
		switch_mutex_unlock(mws_globals.worker_mutex);
		atomic_fetch_add_explicit(
				&mws_globals.reconnect_success_count,
				1,
				memory_order_relaxed);
	}
	mws_worker_fire_transport_event(
			stream_context,
			MWS_TRANSPORT_OPEN,
			CURLE_OK,
			CURLM_OK,
			curl_easy_strerror(CURLE_OK));
	if (reconnected) {
		switch_mutex_lock(mws_globals.worker_mutex);
		stream_context->consecutive_reconnect_attempts = 0;
		stream_context->next_reconnect_at = 0;
		switch_mutex_unlock(mws_globals.worker_mutex);
	}
	if (stream_context->statistics_interval_ms > 0) {
		stream_context->next_statistics_event_at = now +
				(switch_time_t) stream_context->statistics_interval_ms * 1000;
	}
	mws_ws_keepalive_on_open(&stream_context->keepalive, (int64_t) now);

	switch_log_printf(
			SWITCH_CHANNEL_LOG,
			SWITCH_LOG_NOTICE,
			"WebSocket connection %s: uuid=%s stream_id=%s\n",
			reconnected ? "reconnected" : "open",
			stream_context->session_uuid,
			stream_context->stream_id);
}

static void convert_native_pcm_to_little_endian(
		uint8_t *data,
		switch_size_t data_length)
{
#if SWITCH_BYTE_ORDER == __BIG_ENDIAN
	switch_swap_linear(
			(int16_t *) data,
			(int) (data_length / sizeof(int16_t)));
#else
	(void) data;
	(void) data_length;
#endif
}

static switch_bool_t worker_try_begin_playback_buffer_maintenance(
		mws_stream_t *stream_context)
{
	if (!stream_context->playback_maintenance_requested) {
		mws_playback_audio_buffer_request_maintenance(
				&stream_context->playback_audio_buffer);
		stream_context->playback_maintenance_requested = SWITCH_TRUE;
	}
	if (mws_playback_audio_buffer_consumer_is_active(
			&stream_context->playback_audio_buffer)) {
		return SWITCH_FALSE;
	}

	return SWITCH_TRUE;
}

static void worker_end_playback_buffer_maintenance(
		mws_stream_t *stream_context)
{
	if (stream_context->playback_maintenance_requested) {
		mws_playback_audio_buffer_finish_maintenance(
				&stream_context->playback_audio_buffer);
		stream_context->playback_maintenance_requested = SWITCH_FALSE;
	}
}

static void worker_complete_pending_clear_notification(
		mws_stream_t *stream_context,
		uint64_t discarded_sample_count)
{
	if (!stream_context->pending_clear_notify) {
		return;
	}
	stream_context->pending_clear_notify = SWITCH_FALSE;
	switch_mutex_lock(stream_context->worker_state_mutex);
	stream_context->clear_command_result_sample_count =
			discarded_sample_count;
	stream_context->clear_command_complete = SWITCH_TRUE;
	switch_thread_cond_broadcast(stream_context->worker_state_condition);
	switch_mutex_unlock(stream_context->worker_state_mutex);
}

static void update_playback_peak_queued_bytes(
		mws_stream_t *stream_context,
		uint32_t queued_bytes)
{
	uint32_t current_peak = atomic_load_explicit(
			&stream_context->playback_peak_queued_bytes,
			memory_order_relaxed);

	while (queued_bytes > current_peak &&
			!atomic_compare_exchange_weak_explicit(
				&stream_context->playback_peak_queued_bytes,
				&current_peak,
				queued_bytes,
				memory_order_relaxed,
				memory_order_relaxed)) {
	}
}

static void worker_update_next_mark_offset(mws_stream_t *stream_context)
{
	atomic_store_explicit(
			&stream_context->next_mark_playback_offset,
			mws_playback_marks_next_playback_offset(
					&stream_context->playback_marks),
			memory_order_release);
}

static void worker_request_playback_flush(mws_stream_t *stream_context)
{
	uint32_t token = ++stream_context->playback_flush_sequence;

	if (!token) {
		token = ++stream_context->playback_flush_sequence;
	}
	atomic_store_explicit(
			&stream_context->playback_flush_requested,
			token,
			memory_order_release);
}

static void worker_clear_playback_marks_and_flush(mws_stream_t *stream_context)
{
	mws_playback_marks_clear(&stream_context->playback_marks);
	atomic_store_explicit(
			&stream_context->next_mark_playback_offset,
			UINT64_MAX,
			memory_order_release);
	stream_context->playback_mark_source_enqueued = 0;
	stream_context->playback_mark_source_consumed = 0;
	stream_context->playback_flush_sequence = 0;
	atomic_store_explicit(
			&stream_context->playback_flush_requested,
			0,
			memory_order_release);
	stream_context->playback_flush_on_source_drain = SWITCH_FALSE;
	stream_context->last_inbound_audio_at = 0;
	stream_context->source_overflow_active = SWITCH_FALSE;
}

static void worker_enqueue_outbound_message(
		mws_stream_t *stream_context,
		const char *message,
		switch_size_t message_length)
{
	char *message_copy;
	switch_size_t slot;

	if (!message || !message_length) {
		return;
	}
	message_copy = malloc(message_length);
	if (!message_copy) {
		atomic_fetch_add_explicit(
				&stream_context->dropped_outbound_message_count,
				1,
				memory_order_relaxed);
		return;
	}
	memcpy(message_copy, message, message_length);

	switch_mutex_lock(stream_context->outbound_message_mutex);
	{
		switch_size_t queued_count = atomic_load_explicit(
				&stream_context->outbound_message_count,
				memory_order_relaxed);

		if (queued_count >= MWS_OUTBOUND_MESSAGE_QUEUE_CAPACITY) {
			switch_mutex_unlock(stream_context->outbound_message_mutex);
			free(message_copy);
			atomic_fetch_add_explicit(
					&stream_context->dropped_outbound_message_count,
					1,
					memory_order_relaxed);
			return;
		}
		slot = stream_context->outbound_message_write_index;
		switch_safe_free(stream_context->outbound_messages[slot]);
		stream_context->outbound_messages[slot] = message_copy;
		stream_context->outbound_message_lengths[slot] = message_length;
		stream_context->outbound_message_write_index =
				(slot + 1) % MWS_OUTBOUND_MESSAGE_QUEUE_CAPACITY;
		atomic_store_explicit(
				&stream_context->outbound_message_count,
				queued_count + 1,
				memory_order_release);
	}
	switch_mutex_unlock(stream_context->outbound_message_mutex);
}

static void worker_emit_mark_event(
		mws_stream_t *stream_context,
		const char *mark_name)
{
	cJSON *root = NULL;
	char *serialized = NULL;

	if (zstr(mark_name)) {
		return;
	}
	root = cJSON_CreateObject();
	if (!root ||
			!cJSON_AddStringToObject(root, "event", "mark") ||
			!cJSON_AddStringToObject(root, "name", mark_name) ||
			!cJSON_AddStringToObject(
				root,
				"stream_id",
				stream_context->stream_id)) {
		if (root) {
			cJSON_Delete(root);
		}
		atomic_fetch_add_explicit(
				&stream_context->dropped_outbound_message_count,
				1,
				memory_order_relaxed);
		return;
	}
	serialized = cJSON_PrintUnformatted(root);
	cJSON_Delete(root);
	if (!serialized) {
		atomic_fetch_add_explicit(
				&stream_context->dropped_outbound_message_count,
				1,
				memory_order_relaxed);
		return;
	}
	worker_enqueue_outbound_message(
			stream_context,
			serialized,
			strlen(serialized));
	cJSON_free(serialized);
}

static void worker_process_playback_marks_and_flush(
		mws_stream_t *stream_context,
		switch_time_t now)
{
	uint64_t consumed;
	char mark_name[MWS_MAXIMUM_MARK_NAME_BYTES + 1];

	if (!stream_context->playback_buffers_initialized ||
			stream_context->transport_state != MWS_TRANSPORT_OPEN) {
		return;
	}

	if (stream_context->playback_flush_on_source_drain &&
			mws_source_audio_buffer_queued_bytes(
					&stream_context->source_audio_buffer) == 0) {
		stream_context->playback_flush_on_source_drain = SWITCH_FALSE;
		if (mws_playback_audio_buffer_queued_bytes(
				&stream_context->playback_audio_buffer) > 0) {
			worker_request_playback_flush(stream_context);
		}
	}

	if (stream_context->playback_flush_idle_ms > 0 &&
			stream_context->last_inbound_audio_at > 0 &&
			atomic_load_explicit(
					&stream_context->playback_state,
					memory_order_acquire) == MWS_PLAYBACK_BUFFERING &&
			!atomic_load_explicit(
					&stream_context->playback_flush_requested,
					memory_order_acquire) &&
			mws_source_audio_buffer_queued_bytes(
					&stream_context->source_audio_buffer) == 0 &&
			mws_playback_audio_buffer_queued_bytes(
					&stream_context->playback_audio_buffer) > 0) {
		switch_time_t flush_deadline = stream_context->last_inbound_audio_at +
				(switch_time_t) stream_context->playback_flush_idle_ms * 1000;

		if (now >= flush_deadline) {
			worker_request_playback_flush(stream_context);
		}
	}

	if (mws_playback_marks_count(&stream_context->playback_marks) == 0) {
		return;
	}

	consumed = atomic_load_explicit(
			&stream_context->playback_mark_output_consumed,
			memory_order_acquire);
	while (mws_playback_marks_pop_ready(
			&stream_context->playback_marks,
			consumed,
			mark_name,
			sizeof(mark_name))) {
		worker_emit_mark_event(stream_context, mark_name);
	}
	worker_update_next_mark_offset(stream_context);
}

static void worker_write_playback_output_during_maintenance(
		mws_stream_t *stream_context,
		const uint8_t *playback_pcm,
		switch_size_t playback_length_bytes)
{
	uint32_t inbound_channels =
			stream_context->inbound_channels == 2 ? 2U : 1U;
	uint32_t playback_frame_bytes =
			inbound_channels * (uint32_t) sizeof(int16_t);
	uint32_t playback_capacity_bytes = mws_playback_audio_buffer_capacity_bytes(
			&stream_context->playback_audio_buffer);
	uint32_t queued_bytes = mws_playback_audio_buffer_queued_bytes(
			&stream_context->playback_audio_buffer);
	uint64_t buffer_discarded_samples = 0;
	uint64_t overflow_dropped_samples = 0;
	switch_bool_t fire_overflow_event = SWITCH_FALSE;

	if (playback_length_bytes > playback_capacity_bytes) {
		switch_size_t bytes_to_skip = playback_length_bytes -
				playback_capacity_bytes;

		if (bytes_to_skip % playback_frame_bytes) {
			bytes_to_skip += playback_frame_bytes -
					(bytes_to_skip % playback_frame_bytes);
		}
		if (bytes_to_skip > playback_length_bytes) {
			bytes_to_skip = playback_length_bytes;
		}
		buffer_discarded_samples =
				mws_playback_audio_buffer_discard_all_during_maintenance(
						&stream_context->playback_audio_buffer) /
				playback_frame_bytes;
		overflow_dropped_samples = buffer_discarded_samples +
				(bytes_to_skip / playback_frame_bytes);
		playback_pcm += bytes_to_skip;
		playback_length_bytes -= bytes_to_skip;
	} else if (playback_length_bytes >
			playback_capacity_bytes - queued_bytes) {
		uint32_t bytes_to_discard =
				queued_bytes + (uint32_t) playback_length_bytes -
				playback_capacity_bytes;

		buffer_discarded_samples =
				mws_playback_audio_buffer_discard_oldest_during_maintenance(
						&stream_context->playback_audio_buffer,
						bytes_to_discard) /
				playback_frame_bytes;
		overflow_dropped_samples = buffer_discarded_samples;
	}

	mws_playback_audio_buffer_write(
			&stream_context->playback_audio_buffer,
			playback_pcm,
			(uint32_t) playback_length_bytes);
	if (buffer_discarded_samples) {
		atomic_fetch_add_explicit(
				&stream_context->playback_mark_output_consumed,
				buffer_discarded_samples,
				memory_order_acq_rel);
	}
	stream_context->playback_mark_output_produced +=
			playback_length_bytes / playback_frame_bytes;
	mws_playback_timing_note_playback_buffer_write(
			&stream_context->playback_timing,
			(uint64_t) switch_mono_micro_time_now());
	worker_end_playback_buffer_maintenance(stream_context);

	if (overflow_dropped_samples) {
		atomic_fetch_add_explicit(
				&stream_context->playback_dropped_sample_count,
				overflow_dropped_samples,
				memory_order_relaxed);
	}
	queued_bytes = mws_playback_audio_buffer_queued_bytes(
			&stream_context->playback_audio_buffer);
	update_playback_peak_queued_bytes(stream_context, queued_bytes);
	atomic_fetch_add_explicit(
			&stream_context->playback_buffered_sample_count,
			playback_length_bytes / playback_frame_bytes,
			memory_order_relaxed);
	if (overflow_dropped_samples &&
			!atomic_exchange_explicit(
				&stream_context->playback_overflow_active,
				1,
				memory_order_acq_rel)) {
		fire_overflow_event = SWITCH_TRUE;
	}

	if (fire_overflow_event) {
		mws_worker_fire_playback_overflow_event(
				stream_context,
				overflow_dropped_samples);
	}
}

static switch_status_t worker_drive_pending_playback_maintenance(
		mws_stream_t *stream_context)
{
	uint32_t pending = stream_context->playback_maintenance_pending;

	if (!pending) {
		return SWITCH_STATUS_SUCCESS;
	}
	if (!worker_try_begin_playback_buffer_maintenance(stream_context)) {
		return SWITCH_STATUS_BREAK;
	}

	if (pending & (MWS_PLAYBACK_MAINT_CLEAR | MWS_PLAYBACK_MAINT_RESET)) {
		uint32_t target_generation = atomic_load_explicit(
				&stream_context->playback_format_generation,
				memory_order_acquire);
		uint32_t playback_sample_rate = atomic_load_explicit(
				&stream_context->playback_sample_rate,
				memory_order_acquire);
		uint32_t inbound_channels =
				stream_context->inbound_channels == 2 ? 2U : 1U;
		uint32_t playback_frame_bytes =
				inbound_channels * (uint32_t) sizeof(int16_t);
		uint32_t capacity_bytes = (uint32_t) mws_calculate_pcm_capacity_bytes(
				playback_sample_rate,
				inbound_channels,
				MWS_PLAYBACK_BUFFER_DURATION_MS);
		switch_bool_t capacity_valid = capacity_bytes &&
				capacity_bytes <
				stream_context->playback_audio_buffer.allocation_bytes;
		uint64_t discarded_samples;

		if (!capacity_valid) {
			capacity_bytes = mws_playback_audio_buffer_capacity_bytes(
					&stream_context->playback_audio_buffer);
		}
		discarded_samples =
				mws_playback_audio_buffer_reset_during_maintenance(
						&stream_context->playback_audio_buffer,
						capacity_bytes) /
				playback_frame_bytes;
		if (discarded_samples) {
			atomic_fetch_add_explicit(
					&stream_context->playback_mark_output_consumed,
					discarded_samples,
					memory_order_acq_rel);
		}
		if (capacity_valid) {
			stream_context->applied_playback_format_generation =
					target_generation;
			atomic_store_explicit(
					&stream_context->playback_applied_format_generation,
					target_generation,
					memory_order_release);
		}
		atomic_fetch_add_explicit(
				&stream_context->playback_dropped_sample_count,
				discarded_samples,
				memory_order_relaxed);
		atomic_store_explicit(
				&stream_context->playback_state,
				MWS_PLAYBACK_BUFFERING,
				memory_order_release);
		atomic_store_explicit(
				&stream_context->playback_overflow_active,
				0,
				memory_order_release);
		stream_context->applied_playback_clear_generation =
				stream_context->pending_clear_generation;
		atomic_store_explicit(
				&stream_context->playback_applied_clear_generation,
				stream_context->pending_clear_generation,
				memory_order_release);
		worker_end_playback_buffer_maintenance(stream_context);

		if (pending & MWS_PLAYBACK_MAINT_CLEAR) {
			uint64_t total_clear_discarded = discarded_samples +
					stream_context->pending_clear_source_discarded_samples;

			atomic_fetch_add_explicit(
					&stream_context->clear_command_count,
					stream_context->pending_clear_count,
					memory_order_relaxed);
			atomic_fetch_add_explicit(
					&stream_context->clear_discarded_sample_count,
					total_clear_discarded,
					memory_order_relaxed);
			stream_context->pending_clear_count = 0;
			stream_context->pending_clear_source_discarded_samples = 0;
			worker_complete_pending_clear_notification(
					stream_context,
					total_clear_discarded);
		}
		stream_context->pending_playback_output_data = NULL;
		stream_context->pending_playback_output_length_bytes = 0;
		stream_context->playback_maintenance_pending = MWS_PLAYBACK_MAINT_NONE;
		return SWITCH_STATUS_SUCCESS;
	}

	if (pending & MWS_PLAYBACK_MAINT_FORMAT_RESET) {
		uint32_t target_generation = atomic_load_explicit(
				&stream_context->playback_format_generation,
				memory_order_acquire);
		uint32_t playback_sample_rate = atomic_load_explicit(
				&stream_context->playback_sample_rate,
				memory_order_acquire);
		uint32_t inbound_channels =
				stream_context->inbound_channels == 2 ? 2U : 1U;
		uint32_t playback_frame_bytes =
				inbound_channels * (uint32_t) sizeof(int16_t);
		uint32_t capacity_bytes = (uint32_t) mws_calculate_pcm_capacity_bytes(
				playback_sample_rate,
				inbound_channels,
				MWS_PLAYBACK_BUFFER_DURATION_MS);
		uint64_t discarded_samples;

		if (!capacity_bytes || capacity_bytes >=
				stream_context->playback_audio_buffer.allocation_bytes) {
			worker_end_playback_buffer_maintenance(stream_context);
			stream_context->playback_maintenance_pending &=
					~MWS_PLAYBACK_MAINT_FORMAT_RESET;
			return SWITCH_STATUS_FALSE;
		}

		discarded_samples =
				mws_playback_audio_buffer_reset_during_maintenance(
						&stream_context->playback_audio_buffer,
						capacity_bytes) /
				playback_frame_bytes;
		if (discarded_samples) {
			atomic_fetch_add_explicit(
					&stream_context->playback_mark_output_consumed,
					discarded_samples,
					memory_order_acq_rel);
		}
		atomic_fetch_add_explicit(
				&stream_context->playback_dropped_sample_count,
				discarded_samples,
				memory_order_relaxed);
		atomic_store_explicit(
				&stream_context->playback_state,
				MWS_PLAYBACK_BUFFERING,
				memory_order_release);
		atomic_store_explicit(
				&stream_context->playback_overflow_active,
				0,
				memory_order_release);
		stream_context->applied_playback_format_generation = target_generation;
		atomic_store_explicit(
				&stream_context->playback_applied_format_generation,
				target_generation,
				memory_order_release);
		worker_end_playback_buffer_maintenance(stream_context);
		if (stream_context->pending_playback_output_length_bytes) {
			atomic_fetch_add_explicit(
					&stream_context->playback_dropped_sample_count,
					stream_context->pending_playback_output_length_bytes /
							sizeof(int16_t),
					memory_order_relaxed);
			stream_context->pending_playback_output_data = NULL;
			stream_context->pending_playback_output_length_bytes = 0;
		}
		stream_context->playback_maintenance_pending = MWS_PLAYBACK_MAINT_NONE;
		return SWITCH_STATUS_SUCCESS;
	}

	if (pending & MWS_PLAYBACK_MAINT_OVERFLOW) {
		const uint8_t *pending_data =
				stream_context->pending_playback_output_data;
		switch_size_t pending_length =
				stream_context->pending_playback_output_length_bytes;
		uint32_t format_generation =
				stream_context->pending_playback_output_format_generation;
		uint32_t playback_sample_rate =
				stream_context->pending_playback_output_sample_rate;

		stream_context->pending_playback_output_data = NULL;
		stream_context->pending_playback_output_length_bytes = 0;
		stream_context->playback_maintenance_pending = MWS_PLAYBACK_MAINT_NONE;

		if (!pending_data || !pending_length) {
			worker_end_playback_buffer_maintenance(stream_context);
			return SWITCH_STATUS_SUCCESS;
		}
		if (atomic_load_explicit(
					&stream_context->playback_format_generation,
					memory_order_acquire) !=
					stream_context->applied_playback_format_generation ||
				atomic_load_explicit(
					&stream_context->playback_format_generation,
					memory_order_acquire) != format_generation ||
				atomic_load_explicit(
					&stream_context->playback_sample_rate,
					memory_order_acquire) != playback_sample_rate) {
			worker_end_playback_buffer_maintenance(stream_context);
			atomic_fetch_add_explicit(
					&stream_context->playback_dropped_sample_count,
					pending_length / sizeof(int16_t),
					memory_order_relaxed);
			return SWITCH_STATUS_SUCCESS;
		}

		worker_write_playback_output_during_maintenance(
				stream_context,
				pending_data,
				pending_length);
		return SWITCH_STATUS_SUCCESS;
	}

	worker_end_playback_buffer_maintenance(stream_context);
	stream_context->playback_maintenance_pending = MWS_PLAYBACK_MAINT_NONE;
	return SWITCH_STATUS_SUCCESS;
}

static switch_status_t worker_apply_pending_playback_format(
		mws_stream_t *stream_context)
{
	switch_status_t maintenance_status;
	uint32_t target_generation;

	if (!stream_context->playback_buffers_initialized) {
		return SWITCH_STATUS_SUCCESS;
	}

	maintenance_status =
			worker_drive_pending_playback_maintenance(stream_context);

	if (maintenance_status != SWITCH_STATUS_SUCCESS) {
		return maintenance_status;
	}

	target_generation = atomic_load_explicit(
			&stream_context->playback_format_generation,
			memory_order_acquire);
	if (target_generation == stream_context->applied_playback_format_generation) {
		return SWITCH_STATUS_SUCCESS;
	}

	stream_context->playback_maintenance_pending |=
			MWS_PLAYBACK_MAINT_FORMAT_RESET;
	return worker_drive_pending_playback_maintenance(stream_context);
}

uint64_t mws_stream_playback_queued_duration_us(
		mws_stream_t *stream_context,
		uint32_t playback_sample_rate)
{
	uint32_t inbound_channels =
			stream_context->inbound_channels == 2 ? 2U : 1U;
	uint32_t playback_frame_bytes =
			inbound_channels * (uint32_t) sizeof(int16_t);
	uint64_t source_samples;
	uint64_t playback_samples;

	if (!stream_context || !stream_context->playback_buffers_initialized ||
			!playback_sample_rate) {
		return 0;
	}

	source_samples = mws_source_audio_buffer_queued_bytes(
			&stream_context->source_audio_buffer) / playback_frame_bytes;
	playback_samples = mws_playback_audio_buffer_queued_bytes(
			&stream_context->playback_audio_buffer) / playback_frame_bytes;

	return mws_playback_queued_duration_us(
			source_samples,
			(uint32_t) stream_context->inbound_sample_rate,
			playback_samples,
			playback_sample_rate);
}

static switch_status_t worker_buffer_playback_output(
		mws_stream_t *stream_context,
		const uint8_t *playback_pcm,
		switch_size_t playback_length_bytes,
		uint32_t format_generation,
		uint32_t playback_sample_rate)
{
	uint32_t playback_capacity_bytes;
	uint32_t queued_bytes;

	if (!playback_length_bytes) {
		return SWITCH_STATUS_SUCCESS;
	}

	if (atomic_load_explicit(
				&stream_context->playback_format_generation,
				memory_order_acquire) !=
				stream_context->applied_playback_format_generation ||
			atomic_load_explicit(
				&stream_context->playback_format_generation,
				memory_order_acquire) != format_generation ||
			atomic_load_explicit(
				&stream_context->playback_sample_rate,
				memory_order_acquire) != playback_sample_rate) {
		atomic_fetch_add_explicit(
				&stream_context->playback_dropped_sample_count,
				playback_length_bytes / sizeof(int16_t),
				memory_order_relaxed);
		return SWITCH_STATUS_SUCCESS;
	}

	playback_capacity_bytes = mws_playback_audio_buffer_capacity_bytes(
			&stream_context->playback_audio_buffer);
	queued_bytes = mws_playback_audio_buffer_queued_bytes(
			&stream_context->playback_audio_buffer);
	if (playback_length_bytes > playback_capacity_bytes ||
			playback_length_bytes > playback_capacity_bytes - queued_bytes) {
		if (!worker_try_begin_playback_buffer_maintenance(stream_context)) {
			stream_context->pending_playback_output_data = playback_pcm;
			stream_context->pending_playback_output_length_bytes =
					playback_length_bytes;
			stream_context->pending_playback_output_format_generation =
					format_generation;
			stream_context->pending_playback_output_sample_rate =
					playback_sample_rate;
			stream_context->playback_maintenance_pending |=
					MWS_PLAYBACK_MAINT_OVERFLOW;
			return SWITCH_STATUS_BREAK;
		}
		worker_write_playback_output_during_maintenance(
				stream_context,
				playback_pcm,
				playback_length_bytes);
		return SWITCH_STATUS_SUCCESS;
	}

	mws_playback_audio_buffer_write(
			&stream_context->playback_audio_buffer,
			playback_pcm,
			(uint32_t) playback_length_bytes);
	stream_context->playback_mark_output_produced +=
			playback_length_bytes /
			((switch_size_t) (stream_context->inbound_channels == 2 ? 2U : 1U) *
			 sizeof(int16_t));
	mws_playback_timing_note_playback_buffer_write(
			&stream_context->playback_timing,
			(uint64_t) switch_mono_micro_time_now());
	queued_bytes = mws_playback_audio_buffer_queued_bytes(
			&stream_context->playback_audio_buffer);
	update_playback_peak_queued_bytes(stream_context, queued_bytes);
	atomic_fetch_add_explicit(
			&stream_context->playback_buffered_sample_count,
			playback_length_bytes /
					((switch_size_t) (stream_context->inbound_channels == 2 ? 2U : 1U) *
					 sizeof(int16_t)),
			memory_order_relaxed);

	return SWITCH_STATUS_SUCCESS;
}

static switch_status_t worker_process_playback_source(
		mws_stream_t *stream_context,
		switch_time_t now,
		switch_bool_t update_rate_and_visit)
{
	mws_playback_audio_resampler_output_t resampled_audio;
	mws_playback_audio_resampler_result_t resampler_result;
	switch_status_t format_status;
	uint32_t inbound_channels =
			stream_context->inbound_channels == 2 ? 2U : 1U;
	uint32_t playback_frame_bytes =
			inbound_channels * (uint32_t) sizeof(int16_t);
	uint32_t playback_capacity_bytes;
	uint32_t playback_queued_bytes;
	uint32_t playback_free_bytes;
	uint32_t playback_target_bytes;
	uint32_t playback_sample_rate;
	uint32_t format_generation;
	uint32_t source_queued_bytes;
	uint32_t pass;

	if (!stream_context->playback_buffers_initialized ||
			stream_context->transport_state != MWS_TRANSPORT_OPEN) {
		stream_context->playback_source_stalled_on_target = SWITCH_FALSE;
		stream_context->playback_source_target_bytes = 0;
		return SWITCH_STATUS_SUCCESS;
	}

	source_queued_bytes = mws_source_audio_buffer_queued_bytes(
			&stream_context->source_audio_buffer);
	if (!update_rate_and_visit && !source_queued_bytes) {
		stream_context->playback_source_stalled_on_target = SWITCH_FALSE;
		stream_context->playback_source_target_bytes = 0;
		return SWITCH_STATUS_SUCCESS;
	}

	stream_context->playback_source_stalled_on_target = SWITCH_FALSE;
	stream_context->playback_source_target_bytes = 0;

	mws_playback_timing_note_worker_visit(
			&stream_context->playback_timing,
			(uint64_t) now);

	format_status = worker_apply_pending_playback_format(stream_context);
	if (format_status == SWITCH_STATUS_BREAK) {
		return SWITCH_STATUS_SUCCESS;
	}
	if (format_status != SWITCH_STATUS_SUCCESS) {
		return SWITCH_STATUS_FALSE;
	}

	playback_sample_rate = atomic_load_explicit(
			&stream_context->playback_sample_rate,
			memory_order_acquire);
	format_generation = atomic_load_explicit(
			&stream_context->playback_format_generation,
			memory_order_acquire);
	if (mws_playback_audio_resampler_update(
			&stream_context->playback_audio_resampler,
			format_generation,
			playback_sample_rate,
			atomic_load_explicit(
					&stream_context->playback_state,
					memory_order_acquire) == MWS_PLAYBACK_PLAYING,
			source_queued_bytes / playback_frame_bytes,
			mws_playback_audio_buffer_queued_bytes(
					&stream_context->playback_audio_buffer) /
					playback_frame_bytes,
			now) != SWITCH_STATUS_SUCCESS) {
		return SWITCH_STATUS_FALSE;
	}
	if (!source_queued_bytes) {
		return SWITCH_STATUS_SUCCESS;
	}

	playback_capacity_bytes = mws_playback_audio_buffer_capacity_bytes(
			&stream_context->playback_audio_buffer);
	playback_target_bytes = (uint32_t) mws_calculate_pcm_capacity_bytes(
			playback_sample_rate,
			inbound_channels,
			MWS_PLAYBACK_START_BUFFER_MS);
	if (!playback_target_bytes ||
			playback_target_bytes > playback_capacity_bytes) {
		return SWITCH_STATUS_FALSE;
	}

	for (pass = 0; pass < 8; pass++) {
		if (!mws_source_audio_buffer_queued_bytes(
				&stream_context->source_audio_buffer)) {
			break;
		}
		playback_queued_bytes = mws_playback_audio_buffer_queued_bytes(
				&stream_context->playback_audio_buffer);
		if (playback_queued_bytes >= playback_target_bytes) {
			stream_context->playback_source_stalled_on_target = SWITCH_TRUE;
			stream_context->playback_source_target_bytes = playback_target_bytes;
			return SWITCH_STATUS_SUCCESS;
		}
		playback_free_bytes = playback_target_bytes - playback_queued_bytes;
		playback_free_bytes -= playback_free_bytes % playback_frame_bytes;
		if (!playback_free_bytes) {
			stream_context->playback_source_stalled_on_target = SWITCH_TRUE;
			stream_context->playback_source_target_bytes = playback_target_bytes;
			return SWITCH_STATUS_SUCCESS;
		}

		resampler_result = mws_playback_audio_resampler_convert(
				&stream_context->playback_audio_resampler,
				&stream_context->source_audio_buffer,
				playback_free_bytes,
				&resampled_audio);
		if (resampler_result == MWS_PLAYBACK_AUDIO_RESAMPLER_ERROR) {
			return SWITCH_STATUS_FALSE;
		}
		if (resampler_result == MWS_PLAYBACK_AUDIO_RESAMPLER_EMPTY) {
			return SWITCH_STATUS_SUCCESS;
		}

		if (resampled_audio.consumed_source_bytes) {
			mws_source_audio_buffer_consume(
					&stream_context->source_audio_buffer,
					resampled_audio.consumed_source_bytes);
			stream_context->playback_mark_source_consumed +=
					resampled_audio.consumed_source_bytes / playback_frame_bytes;
			if (stream_context->source_overflow_active &&
					mws_source_audio_buffer_queued_bytes(
							&stream_context->source_audio_buffer) <=
					stream_context->source_audio_buffer.capacity_bytes / 2) {
				stream_context->source_overflow_active = SWITCH_FALSE;
			}
		}
		if (resampled_audio.length_bytes) {
			switch_status_t buffer_status = worker_buffer_playback_output(
					stream_context,
					resampled_audio.data,
					resampled_audio.length_bytes,
					format_generation,
					playback_sample_rate);

			if (buffer_status == SWITCH_STATUS_BREAK) {
				mws_playback_marks_resolve_source(
						&stream_context->playback_marks,
						stream_context->playback_mark_source_consumed,
						stream_context->playback_mark_output_produced);
				worker_update_next_mark_offset(stream_context);
				return SWITCH_STATUS_SUCCESS;
			}
			if (buffer_status != SWITCH_STATUS_SUCCESS) {
				return SWITCH_STATUS_FALSE;
			}
		}
		mws_playback_marks_resolve_source(
				&stream_context->playback_marks,
				stream_context->playback_mark_source_consumed,
				stream_context->playback_mark_output_produced);
		worker_update_next_mark_offset(stream_context);
		if (!resampled_audio.length_bytes &&
				!resampled_audio.consumed_source_bytes) {
			break;
		}
	}

	if (mws_source_audio_buffer_queued_bytes(
				&stream_context->source_audio_buffer) == 0 &&
			stream_context->playback_flush_on_source_drain) {
		stream_context->playback_flush_on_source_drain = SWITCH_FALSE;
		if (mws_playback_audio_buffer_queued_bytes(
				&stream_context->playback_audio_buffer) > 0) {
			worker_request_playback_flush(stream_context);
		}
	}

	if (mws_source_audio_buffer_queued_bytes(
				&stream_context->source_audio_buffer) &&
			mws_playback_audio_buffer_queued_bytes(
				&stream_context->playback_audio_buffer) >=
			playback_target_bytes) {
		stream_context->playback_source_stalled_on_target = SWITCH_TRUE;
		stream_context->playback_source_target_bytes = playback_target_bytes;
	}

	return SWITCH_STATUS_SUCCESS;
}

static switch_status_t worker_accept_inbound_pcm(
		mws_stream_t *stream_context,
		const uint8_t *data,
		switch_size_t data_length)
{
	mws_websocket_audio_input_write_result_t write_result;
	mws_websocket_audio_input_result_t result;
	uint64_t dropped_samples;

	if (!stream_context->playback_buffers_initialized) {
		return SWITCH_STATUS_SUCCESS;
	}

	result = mws_websocket_audio_input_write(
			&stream_context->websocket_audio_input,
			&stream_context->source_audio_buffer,
			data,
			data_length,
			stream_context->playback_overflow_policy,
			&write_result);

	if (result != MWS_WEBSOCKET_AUDIO_INPUT_ACCEPTED) {
		return SWITCH_STATUS_FALSE;
	}

	if (write_result.dropped_oldest_sample_count) {
		stream_context->playback_mark_source_consumed +=
				write_result.dropped_oldest_sample_count;
		mws_playback_marks_resolve_source(
				&stream_context->playback_marks,
				stream_context->playback_mark_source_consumed,
				stream_context->playback_mark_output_produced);
		worker_update_next_mark_offset(stream_context);
	}
	stream_context->playback_mark_source_enqueued +=
			write_result.accepted_sample_count;
	atomic_fetch_add_explicit(
			&stream_context->playback_received_sample_count,
			write_result.accepted_sample_count,
			memory_order_relaxed);
	dropped_samples = (uint64_t) write_result.dropped_oldest_sample_count +
			(uint64_t) write_result.dropped_newest_sample_count;
	if (dropped_samples) {
		atomic_fetch_add_explicit(
				&stream_context->playback_source_dropped_sample_count,
				dropped_samples,
				memory_order_relaxed);
		if (!stream_context->source_overflow_active) {
			stream_context->source_overflow_active = SWITCH_TRUE;
			mws_worker_fire_playback_overflow_event(
					stream_context,
					dropped_samples);
		}
	}
	if (write_result.accepted_sample_count) {
		switch_time_t now = switch_mono_micro_time_now();

		stream_context->last_inbound_audio_at = now;
		stream_context->playback_flush_on_source_drain = SWITCH_FALSE;
		atomic_store_explicit(
				&stream_context->playback_flush_requested,
				0,
				memory_order_release);
		mws_playback_timing_note_websocket_audio(
				&stream_context->playback_timing,
				(uint64_t) now);
	}

	return SWITCH_STATUS_SUCCESS;
}

static switch_status_t worker_queue_text_response(
		mws_stream_t *stream_context,
		const char *response)
{
	char *response_copy;
	switch_size_t response_length;
	switch_size_t slot;

	if (zstr(response) || stream_context->text_response_count >=
			MWS_TEXT_RESPONSE_QUEUE_CAPACITY) {
		atomic_fetch_add_explicit(
				&stream_context->dropped_text_response_count,
				1,
				memory_order_relaxed);
		return SWITCH_STATUS_FALSE;
	}

	response_length = strlen(response);
	if (response_length >= MWS_MAXIMUM_INTERNAL_RESPONSE_BYTES) {
		atomic_fetch_add_explicit(
				&stream_context->dropped_text_response_count,
				1,
				memory_order_relaxed);
		return SWITCH_STATUS_FALSE;
	}

	response_copy = malloc(response_length + 1);
	if (!response_copy) {
		stream_context->dropped_text_response_count++;
		return SWITCH_STATUS_FALSE;
	}
	memcpy(response_copy, response, response_length + 1);

	slot = stream_context->text_response_write_index;
	switch_safe_free(stream_context->text_response_queue[slot]);
	stream_context->text_response_queue[slot] = response_copy;
	stream_context->text_response_lengths[slot] = response_length;
	stream_context->text_response_write_index =
			(slot + 1) % MWS_TEXT_RESPONSE_QUEUE_CAPACITY;
	stream_context->text_response_count++;

	return SWITCH_STATUS_SUCCESS;
}

static switch_bool_t api_command_worker_accepts_commands(void)
{
	switch_bool_t accepts_commands;

	switch_mutex_lock(mws_globals.api_command_worker_mutex);
	accepts_commands = mws_globals.api_command_workers_running > 0 &&
			!mws_globals.api_command_worker_stopping;
	switch_mutex_unlock(mws_globals.api_command_worker_mutex);

	return accepts_commands;
}

static void remove_queued_api_command_task_locked(
		mws_api_command_task_t *task)
{
	mws_api_command_task_t **current = &mws_globals.queued_api_command_tasks;

	while (*current && *current != task) {
		current = &(*current)->queued_next;
	}
	switch_assert(*current == task);
	*current = task->queued_next;
	task->queued_next = NULL;
}

static switch_bool_t api_command_task_popped(mws_api_command_task_t *task)
{
	switch_bool_t stopping;

	switch_mutex_lock(mws_globals.api_command_worker_mutex);
	if (task && task != &mws_globals.api_command_stop_task) {
		switch_assert(mws_globals.api_command_tasks_queued > 0);
		remove_queued_api_command_task_locked(task);
		mws_globals.api_command_tasks_queued--;
	}
	stopping = mws_globals.api_command_worker_stopping;
	switch_mutex_unlock(mws_globals.api_command_worker_mutex);

	return stopping;
}

static void worker_enqueue_api_command(
		mws_stream_t *stream_context,
		const char *command,
		switch_size_t command_length)
{
	mws_api_command_task_t *task;
	switch_status_t status;

	if (!command_length) {
		atomic_fetch_add_explicit(
				&stream_context->rejected_api_command_count,
				1,
				memory_order_relaxed);
		(void) worker_queue_text_response(
				stream_context,
				"-ERR empty FreeSWITCH API command\n");
		return;
	}

	if (memchr(command, '\0', command_length)) {
		atomic_fetch_add_explicit(
				&stream_context->rejected_api_command_count,
				1,
				memory_order_relaxed);
		(void) worker_queue_text_response(
				stream_context,
				"-ERR FreeSWITCH API command contains a NUL byte\n");
		return;
	}

	if (!api_command_worker_accepts_commands()) {
		atomic_fetch_add_explicit(
				&stream_context->rejected_api_command_count,
				1,
				memory_order_relaxed);
		(void) worker_queue_text_response(
				stream_context,
				"-ERR FreeSWITCH API command executor is stopping\n");
		return;
	}

	task = malloc(sizeof(*task));
	if (!task) {
		atomic_fetch_add_explicit(
				&stream_context->rejected_api_command_count,
				1,
				memory_order_relaxed);
		(void) worker_queue_text_response(
				stream_context,
				"-ERR could not allocate FreeSWITCH API command\n");
		return;
	}
	mws_copy_stream_identity(&task->identity, stream_context);
	memcpy(task->command, command, command_length);
	task->command[command_length] = '\0';
	task->queued_next = NULL;

	switch_mutex_lock(stream_context->api_command_mutex);
	if (atomic_load_explicit(
			&stream_context->api_command_active,
			memory_order_relaxed)) {
		switch_mutex_unlock(stream_context->api_command_mutex);
		switch_safe_free(task);
		atomic_fetch_add_explicit(
				&stream_context->rejected_api_command_count,
				1,
				memory_order_relaxed);
		(void) worker_queue_text_response(
				stream_context,
				"-ERR another FreeSWITCH API command is already running\n");
		return;
	}

	stream_context->api_command_generation++;
	task->generation = stream_context->api_command_generation;
	atomic_store_explicit(
			&stream_context->api_command_active,
			true,
			memory_order_release);
	atomic_fetch_add_explicit(
			&stream_context->api_command_received_count,
			1,
			memory_order_relaxed);
	switch_mutex_unlock(stream_context->api_command_mutex);

	switch_mutex_lock(mws_globals.api_command_worker_mutex);
	if (mws_globals.api_command_workers_running > 0 &&
			!mws_globals.api_command_worker_stopping &&
			mws_globals.api_command_tasks_queued <
					MWS_API_COMMAND_QUEUE_CAPACITY) {
		task->queued_next = mws_globals.queued_api_command_tasks;
		mws_globals.queued_api_command_tasks = task;
		mws_globals.api_command_tasks_queued++;
		status = switch_queue_trypush(
				mws_globals.api_command_tasks,
				task);
		if (status != SWITCH_STATUS_SUCCESS) {
			remove_queued_api_command_task_locked(task);
			mws_globals.api_command_tasks_queued--;
		}
	} else {
		status = SWITCH_STATUS_FALSE;
	}
	switch_mutex_unlock(mws_globals.api_command_worker_mutex);
	if (status != SWITCH_STATUS_SUCCESS) {
		switch_mutex_lock(stream_context->api_command_mutex);
		stream_context->api_command_generation++;
		atomic_store_explicit(
				&stream_context->api_command_active,
				false,
				memory_order_release);
		switch_mutex_unlock(stream_context->api_command_mutex);
		switch_safe_free(task);
		atomic_fetch_add_explicit(
				&stream_context->rejected_api_command_count,
				1,
				memory_order_relaxed);
		(void) worker_queue_text_response(
				stream_context,
				"-ERR FreeSWITCH API command executor is unavailable\n");
	}
}

static void worker_request_clear_websocket_audio(
		mws_stream_t *stream_context,
		switch_bool_t notify_clear_command)
{
	uint64_t source_discarded_sample_count;
	uint64_t source_discarded_at_playback_rate;
	uint32_t playback_sample_rate;
	uint32_t clear_generation;

	if (!stream_context->playback_buffers_initialized) {
		atomic_fetch_add_explicit(
				&stream_context->clear_command_count,
				1,
				memory_order_relaxed);
		if (notify_clear_command) {
			stream_context->pending_clear_notify = SWITCH_TRUE;
			worker_complete_pending_clear_notification(stream_context, 0);
		}
		return;
	}

	/*
	 * Bump clear generation before requesting buffer maintenance so the media
	 * callback stops mixing stale audio instantaneously without waiting.
	 */
	clear_generation = atomic_fetch_add_explicit(
			&stream_context->playback_clear_generation,
			1,
			memory_order_acq_rel) + 1;
	atomic_store_explicit(
			&stream_context->playback_state,
			MWS_PLAYBACK_BUFFERING,
			memory_order_release);
	atomic_store_explicit(
			&stream_context->playback_overflow_active,
			0,
			memory_order_release);

	mws_playback_audio_resampler_reset(
			&stream_context->playback_audio_resampler);
	mws_websocket_audio_input_clear(
			&stream_context->websocket_audio_input);
	worker_clear_playback_marks_and_flush(stream_context);
	{
		uint32_t playback_frame_bytes =
				(stream_context->inbound_channels == 2 ? 2U : 1U) *
				(uint32_t) sizeof(int16_t);

		source_discarded_sample_count =
				mws_source_audio_buffer_discard_all(
						&stream_context->source_audio_buffer) /
				playback_frame_bytes;
		atomic_fetch_add_explicit(
				&stream_context->playback_source_dropped_sample_count,
				source_discarded_sample_count,
				memory_order_relaxed);

		playback_sample_rate = atomic_load_explicit(
				&stream_context->playback_sample_rate,
				memory_order_acquire);
		source_discarded_at_playback_rate =
				(source_discarded_sample_count * playback_sample_rate +
				 (uint64_t) stream_context->inbound_sample_rate / 2) /
				(uint64_t) stream_context->inbound_sample_rate;
		if (stream_context->pending_playback_output_length_bytes) {
			uint64_t pending_samples =
					stream_context->pending_playback_output_length_bytes /
					playback_frame_bytes;

			atomic_fetch_add_explicit(
					&stream_context->playback_dropped_sample_count,
					pending_samples,
					memory_order_relaxed);
			source_discarded_at_playback_rate += pending_samples;
			stream_context->pending_playback_output_data = NULL;
			stream_context->pending_playback_output_length_bytes = 0;
		}
	}

	stream_context->pending_clear_generation = clear_generation;
	stream_context->pending_clear_count++;
	stream_context->pending_clear_source_discarded_samples +=
			source_discarded_at_playback_rate;
	if (notify_clear_command) {
		stream_context->pending_clear_notify = SWITCH_TRUE;
	}
	stream_context->playback_maintenance_pending |= MWS_PLAYBACK_MAINT_CLEAR;
	(void) worker_drive_pending_playback_maintenance(stream_context);
}

static void worker_reject_json_message(
		mws_stream_t *stream_context,
		const char *error,
		const char *message)
{
	char response[MWS_MAXIMUM_INTERNAL_RESPONSE_BYTES];

	atomic_fetch_add_explicit(
			&stream_context->rejected_message_count,
			1,
			memory_order_relaxed);
	switch_snprintf(
			response,
			sizeof(response),
			"{\"event\":\"error\",\"error\":\"%s\",\"message\":\"%s\"}",
			error,
			message);
	(void) worker_queue_text_response(stream_context, response);
}

static switch_bool_t message_event_name_is_valid(const char *name)
{
	const char *character;

	if (zstr(name) ||
			strlen(name) > MWS_MAXIMUM_MESSAGE_EVENT_NAME_BYTES) {
		return SWITCH_FALSE;
	}
	for (character = name; *character; character++) {
		if (!isalnum((unsigned char) *character) &&
				*character != '_' && *character != '-' &&
				*character != '.' && *character != ':') {
			return SWITCH_FALSE;
		}
	}

	return SWITCH_TRUE;
}

/* Names the module uses itself, or reserves for future control messages. */
static switch_bool_t message_event_name_is_reserved(const char *name)
{
	static const char *reserved_names[] = {
		"start", "stop", "error", "mark", "flush", NULL
	};
	const char **reserved;

	for (reserved = reserved_names; *reserved; reserved++) {
		if (!strcasecmp(name, *reserved)) {
			return SWITCH_TRUE;
		}
	}

	return SWITCH_FALSE;
}

static bool ascii_is_space(unsigned char character)
{
	return character == ' ' || character == '\t' ||
			character == '\r' || character == '\n' ||
			character == '\v' || character == '\f';
}

static cJSON *parse_strict_json_object(
		const char *message,
		switch_size_t message_length)
{
	const char *cursor;
	const char *parse_end = NULL;
	cJSON *document;

	if (!message || !message_length) {
		return NULL;
	}
	cursor = message;
	while (*cursor == ' ' || *cursor == '\t' ||
			*cursor == '\r' || *cursor == '\n') {
		cursor++;
	}
	if (*cursor != '{') {
		return NULL;
	}
	document = cJSON_ParseWithOpts(cursor, &parse_end, 0);
	if (!document || !cJSON_IsObject(document) || !parse_end) {
		if (document) {
			cJSON_Delete(document);
		}
		return NULL;
	}
	while (*parse_end == ' ' || *parse_end == '\t' ||
			*parse_end == '\r' || *parse_end == '\n') {
		parse_end++;
	}
	if (*parse_end != '\0' ||
			(switch_size_t) (parse_end - message) != message_length) {
		cJSON_Delete(document);
		return NULL;
	}

	return document;
}

static void worker_accept_json_message(
		mws_stream_t *stream_context,
		const char *message,
		switch_size_t message_length)
{
	cJSON *root = NULL;
	const char *event_name;

	if (memchr(message, '\0', message_length)) {
		worker_reject_json_message(
				stream_context,
				"invalid_message",
				"message contains a NUL byte");
		return;
	}

	root = parse_strict_json_object(message, message_length);
	if (!root) {
		worker_reject_json_message(
				stream_context,
				"invalid_message",
				"message is not a JSON object");
		goto done;
	}

	event_name = cJSON_GetObjectCstr(root, "event");
	if (!message_event_name_is_valid(event_name)) {
		worker_reject_json_message(
				stream_context,
				"invalid_event",
				"event must be a string of up to 128 letters, digits, "
				"or _ - . : characters");
		goto done;
	}

	if (!strcasecmp(event_name, "clear")) {
		worker_request_clear_websocket_audio(stream_context, SWITCH_FALSE);
		goto done;
	}

	if (!strcasecmp(event_name, "flush")) {
		if (stream_context->playback_buffers_initialized) {
			if (mws_source_audio_buffer_queued_bytes(
					&stream_context->source_audio_buffer) > 0) {
				stream_context->playback_flush_on_source_drain = SWITCH_TRUE;
			} else if (mws_playback_audio_buffer_queued_bytes(
					&stream_context->playback_audio_buffer) > 0) {
				worker_request_playback_flush(stream_context);
			}
		}
		goto done;
	}

	if (!strcasecmp(event_name, "mark")) {
		const char *mark_name = cJSON_GetObjectCstr(root, "name");

		if (!mws_playback_mark_name_is_valid(mark_name)) {
			worker_reject_json_message(
					stream_context,
					"invalid_mark",
					"mark name must be a non-empty string of up to 128 bytes");
			goto done;
		}
		if (!stream_context->playback_buffers_initialized) {
			worker_emit_mark_event(stream_context, mark_name);
			goto done;
		}
		if (!mws_playback_marks_push(
				&stream_context->playback_marks,
				mark_name,
				stream_context->playback_mark_source_enqueued,
				stream_context->playback_mark_source_consumed,
				stream_context->playback_mark_output_produced)) {
			worker_reject_json_message(
					stream_context,
					"mark_queue_full",
					"too many pending playback marks");
			goto done;
		}
		worker_update_next_mark_offset(stream_context);
		if (mws_source_audio_buffer_queued_bytes(
				&stream_context->source_audio_buffer) > 0) {
			stream_context->playback_flush_on_source_drain = SWITCH_TRUE;
		} else if (mws_playback_audio_buffer_queued_bytes(
				&stream_context->playback_audio_buffer) > 0) {
			worker_request_playback_flush(stream_context);
		}
		worker_process_playback_marks_and_flush(
				stream_context,
				switch_mono_micro_time_now());
		goto done;
	}

	if (message_event_name_is_reserved(event_name)) {
		worker_reject_json_message(
				stream_context,
				"reserved_event",
				"event name is reserved by mod_websocket_stream");
		goto done;
	}

	if (mws_worker_fire_message_event(
			stream_context,
			event_name,
			message) != SWITCH_STATUS_SUCCESS) {
		worker_reject_json_message(
				stream_context,
				"event_failed",
				"could not fire FreeSWITCH event");
	}

done:
	if (root) {
		cJSON_Delete(root);
	}
}

static void worker_accept_inbound_text(
		mws_stream_t *stream_context,
		const char *data,
		switch_size_t data_length,
		const struct curl_ws_frame *metadata)
{
	switch_size_t available_bytes;
	switch_size_t index;
	switch_bool_t json_message;

	if (!stream_context->inbound_text_message_active) {
		stream_context->inbound_text_message_active = SWITCH_TRUE;
		stream_context->inbound_text_message_length_bytes = 0;
		stream_context->inbound_text_message_too_large = SWITCH_FALSE;
		stream_context->inbound_text_message_first_byte = '\0';
	}

	for (index = 0; !stream_context->inbound_text_message_first_byte &&
			index < data_length; index++) {
		if (!ascii_is_space((unsigned char) data[index])) {
			stream_context->inbound_text_message_first_byte = data[index];
		}
	}

	available_bytes = MWS_MAXIMUM_TEXT_MESSAGE_BYTES -
			stream_context->inbound_text_message_length_bytes;
	if (!stream_context->inbound_text_message_too_large) {
		if (data_length > available_bytes) {
			stream_context->inbound_text_message_too_large = SWITCH_TRUE;
		} else if (data_length) {
			memcpy(
					stream_context->inbound_text_message +
							stream_context->inbound_text_message_length_bytes,
					data,
					data_length);
			stream_context->inbound_text_message_length_bytes += data_length;
		}
	}

	if (metadata->bytesleft || (metadata->flags & CURLWS_CONT)) {
		return;
	}

	/* API command names never begin with '{', so JSON is unambiguous. */
	json_message = stream_context->inbound_text_message_first_byte == '{';
	if (stream_context->inbound_text_message_too_large) {
		if (json_message) {
			worker_reject_json_message(
					stream_context,
					"message_too_large",
					"JSON messages may not exceed 4096 bytes");
		} else {
			atomic_fetch_add_explicit(
					&stream_context->rejected_api_command_count,
					1,
					memory_order_relaxed);
			(void) worker_queue_text_response(
					stream_context,
					"-ERR FreeSWITCH API commands may not exceed 4096 bytes\n");
		}
	} else if (!mws_websocket_text_is_valid_utf8(
			(const uint8_t *) stream_context->inbound_text_message,
			stream_context->inbound_text_message_length_bytes)) {
		stream_context->invalid_inbound_chunk_count++;
		if (json_message) {
			worker_reject_json_message(
					stream_context,
					"invalid_utf8",
					"WebSocket text message is not valid UTF-8");
		} else {
			atomic_fetch_add_explicit(
					&stream_context->rejected_api_command_count,
					1,
					memory_order_relaxed);
			(void) worker_queue_text_response(
					stream_context,
					"-ERR WebSocket text message is not valid UTF-8\n");
		}
	} else if (json_message) {
		stream_context->inbound_text_message
				[stream_context->inbound_text_message_length_bytes] = '\0';
		worker_accept_json_message(
				stream_context,
				stream_context->inbound_text_message,
				stream_context->inbound_text_message_length_bytes);
	} else if (!stream_context->api_commands_enabled) {
		atomic_fetch_add_explicit(
				&stream_context->rejected_api_command_count,
				1,
				memory_order_relaxed);
		(void) worker_queue_text_response(
				stream_context,
				"-ERR FreeSWITCH API commands are disabled for this stream\n");
	} else {
		stream_context->inbound_text_message
				[stream_context->inbound_text_message_length_bytes] = '\0';
		worker_enqueue_api_command(
				stream_context,
				stream_context->inbound_text_message,
				stream_context->inbound_text_message_length_bytes);
	}

	stream_context->inbound_text_message_active = SWITCH_FALSE;
	stream_context->inbound_text_message_length_bytes = 0;
	stream_context->inbound_text_message_too_large = SWITCH_FALSE;
	stream_context->inbound_text_message_first_byte = '\0';
}

static void api_command_abandon_result(mws_stream_t *stream_context)
{
	if (stream_context->active_upload_frame_kind ==
			MWS_UPLOAD_FRAME_API_COMMAND_RESULT) {
		stream_context->active_upload_frame_kind = MWS_UPLOAD_FRAME_NONE;
		stream_context->active_upload_frame_data = NULL;
		stream_context->active_upload_frame_length_bytes = 0;
		stream_context->active_upload_frame_offset_bytes = 0;
		stream_context->active_upload_frame_ws_flags = 0;
	}
	switch_mutex_lock(stream_context->api_command_mutex);
	stream_context->api_command_generation++;
	switch_safe_free(stream_context->api_command_result);
	stream_context->api_command_result_length_bytes = 0;
	atomic_store_explicit(
			&stream_context->api_command_result_ready,
			false,
			memory_order_release);
	atomic_store_explicit(
			&stream_context->api_command_active,
			false,
			memory_order_release);
	switch_mutex_unlock(stream_context->api_command_mutex);
}

static void *SWITCH_THREAD_FUNC api_command_worker(
		switch_thread_t *thread,
		void *data)
{
	(void) thread;
	(void) data;

	for (;;) {
		mws_api_command_task_t *task = NULL;
		mws_stream_t *stream_context = NULL;
		switch_core_session_t *session = NULL;
		switch_stream_handle_t api_stream = { 0 };
		switch_status_t api_status = SWITCH_STATUS_FALSE;
		mws_freeswitch_command_t command;
		bool command_present;
		switch_bool_t command_rejected = SWITCH_FALSE;
		switch_size_t maximum_api_response_bytes = 0;
		switch_bool_t discard_task;

		if (switch_queue_pop(
					mws_globals.api_command_tasks,
					(void **) &task) != SWITCH_STATUS_SUCCESS) {
			break;
		}
		discard_task = api_command_task_popped(task);
		if (task == &mws_globals.api_command_stop_task) {
			break;
		}
		if (!task || discard_task) {
			switch_safe_free(task);
			continue;
		}

		session = switch_core_session_locate(task->identity.session_uuid);
		if (!session) {
			switch_safe_free(task);
			continue;
		}
		stream_context = mws_borrow_registered_stream(
				session,
				&task->identity);
		if (!stream_context) {
			switch_core_session_rwunlock(session);
			switch_safe_free(task);
			continue;
		}

		switch_mutex_lock(stream_context->api_command_mutex);
		if (!atomic_load_explicit(
					&stream_context->api_command_active,
					memory_order_relaxed) ||
				stream_context->api_command_generation != task->generation) {
			switch_mutex_unlock(stream_context->api_command_mutex);
			mws_release_stream_resource_borrow(stream_context);
			switch_core_session_rwunlock(session);
			switch_safe_free(task);
			continue;
		}
		maximum_api_response_bytes =
				stream_context->maximum_api_response_bytes;
		switch_mutex_unlock(stream_context->api_command_mutex);

		/*
		 * Release the stream borrow and session read-lock before running
		 * switch_api_execute() so slow or session-locking API commands never
		 * stall channel teardown or deadlock on session rwlocks.
		 */
		mws_release_stream_resource_borrow(stream_context);
		stream_context = NULL;
		switch_core_session_rwunlock(session);
		session = NULL;

		command_present = mws_freeswitch_command_parse(
				task->command,
				&command);

		if (!mws_bounded_stream_initialize(
				&api_stream,
				maximum_api_response_bytes)) {
			api_status = SWITCH_STATUS_MEMERR;
			if (mws_bounded_stream_initialize(
					&api_stream,
					sizeof(MWS_API_RESPONSE_ALLOCATION_ERROR) - 1)) {
				api_stream.write_function(
						&api_stream,
						MWS_API_RESPONSE_ALLOCATION_ERROR);
			}
		} else if (command_present &&
				mws_freeswitch_command_would_stop_module_or_server(
					&command)) {
			api_stream.write_function(
					&api_stream,
					"-ERR command cannot stop FreeSWITCH or "
					"mod_websocket_stream from its WebSocket worker\n");
			command_rejected = SWITCH_TRUE;
		} else if (command_present) {
			api_status = switch_api_execute(
					command.name,
					command.arguments,
					NULL,
					&api_stream);
		} else {
			api_stream.write_function(
					&api_stream,
					"-ERR empty FreeSWITCH API command\n");
		}

		if (api_stream.data && mws_bounded_stream_overflowed(&api_stream)) {
			mws_bounded_stream_replace(
					&api_stream,
					"-ERR FreeSWITCH API response is too large\n");
			api_status = SWITCH_STATUS_FALSE;
		}
		if (api_stream.data && !*((char *) api_stream.data)) {
			api_stream.write_function(
					&api_stream,
					api_status == SWITCH_STATUS_SUCCESS ?
							"+OK\n" : "-ERR FreeSWITCH API command failed\n");
		}

		session = switch_core_session_locate(task->identity.session_uuid);
		if (session) {
			stream_context = mws_borrow_registered_stream(
					session,
					&task->identity);
		}
		if (!stream_context) {
			if (session) {
				switch_core_session_rwunlock(session);
			}
			switch_safe_free(api_stream.data);
			switch_safe_free(task);
			continue;
		}

		switch_mutex_lock(stream_context->api_command_mutex);
		{
			bool active = atomic_load_explicit(
					&stream_context->api_command_active,
					memory_order_relaxed);

			if (!active ||
					stream_context->api_command_generation != task->generation ||
					!api_stream.data) {
				if (active &&
						stream_context->api_command_generation == task->generation &&
						!api_stream.data) {
					if (command_rejected) {
						atomic_fetch_add_explicit(
								&stream_context->rejected_api_command_count,
								1,
								memory_order_relaxed);
					}
					stream_context->api_command_generation++;
					atomic_store_explicit(
							&stream_context->api_command_active,
							false,
							memory_order_release);
					atomic_fetch_add_explicit(
							&stream_context->api_command_executed_count,
							1,
							memory_order_relaxed);
					atomic_fetch_add_explicit(
							&stream_context->api_command_failed_count,
							1,
							memory_order_relaxed);
				}
				switch_mutex_unlock(stream_context->api_command_mutex);
				mws_release_stream_resource_borrow(stream_context);
				switch_core_session_rwunlock(session);
				switch_safe_free(api_stream.data);
				switch_safe_free(task);
				continue;
			}
		}
		if (command_rejected) {
			atomic_fetch_add_explicit(
					&stream_context->rejected_api_command_count,
					1,
					memory_order_relaxed);
		}
		switch_safe_free(stream_context->api_command_result);
		stream_context->api_command_result = (char *) api_stream.data;
		stream_context->api_command_result_length_bytes =
				strlen((char *) api_stream.data);
		atomic_fetch_add_explicit(
				&stream_context->api_command_executed_count,
				1,
				memory_order_relaxed);
		atomic_fetch_add_explicit(
				&stream_context->api_command_result_byte_count,
				stream_context->api_command_result_length_bytes,
				memory_order_relaxed);
		if (api_status != SWITCH_STATUS_SUCCESS) {
			atomic_fetch_add_explicit(
					&stream_context->api_command_failed_count,
					1,
					memory_order_relaxed);
		}
		atomic_store_explicit(
				&stream_context->api_command_result_ready,
				true,
				memory_order_release);
		switch_mutex_unlock(stream_context->api_command_mutex);
		mws_wake_transport_worker(stream_context->transport_worker);
		api_stream.data = NULL;
		mws_release_stream_resource_borrow(stream_context);
		switch_core_session_rwunlock(session);

		switch_safe_free(api_stream.data);
		switch_safe_free(task);
	}

	switch_mutex_lock(mws_globals.api_command_worker_mutex);
	if (mws_globals.api_command_workers_running > 0) {
		mws_globals.api_command_workers_running--;
	}
	switch_mutex_unlock(mws_globals.api_command_worker_mutex);

	return NULL;
}

static uint32_t configured_api_command_worker_count(void)
{
	int configured = mws_globals.config.configured_api_command_workers;

	if (configured < MWS_MINIMUM_API_COMMAND_WORKERS) {
		return (uint32_t) MWS_DEFAULT_API_COMMAND_WORKERS;
	}
	if ((uint32_t) configured > MWS_HARD_MAXIMUM_API_COMMAND_WORKERS) {
		return MWS_HARD_MAXIMUM_API_COMMAND_WORKERS;
	}

	return (uint32_t) configured;
}

switch_status_t mws_start_api_command_worker(switch_memory_pool_t *pool)
{
	switch_threadattr_t *thread_attributes;
	uint32_t worker_count = configured_api_command_worker_count();
	uint32_t index;
	switch_status_t status = SWITCH_STATUS_SUCCESS;

	if (switch_mutex_init(
				&mws_globals.api_command_worker_mutex,
				SWITCH_MUTEX_UNNESTED,
				pool) != SWITCH_STATUS_SUCCESS ||
			switch_queue_create(
				&mws_globals.api_command_tasks,
				MWS_API_COMMAND_QUEUE_STORAGE_CAPACITY,
				pool) != SWITCH_STATUS_SUCCESS ||
			switch_threadattr_create(
				&thread_attributes,
				pool) != SWITCH_STATUS_SUCCESS) {
		return SWITCH_STATUS_FALSE;
	}

	mws_globals.api_command_worker_threads = switch_core_alloc(
			pool,
			sizeof(*mws_globals.api_command_worker_threads) * worker_count);
	if (!mws_globals.api_command_worker_threads) {
		return SWITCH_STATUS_MEMERR;
	}

	switch_threadattr_detach_set(thread_attributes, 0);
	switch_threadattr_stacksize_set(
			thread_attributes,
			SWITCH_THREAD_STACKSIZE);
	mws_globals.api_command_stop_task.identity.session_uuid[0] = '\0';
	mws_globals.api_command_stop_task.identity.stream_id[0] = '\0';
	mws_globals.api_command_worker_count = worker_count;
	mws_globals.api_command_workers_running = 0;
	mws_globals.api_command_worker_stopping = SWITCH_FALSE;
	mws_globals.api_command_stops_queued = 0;
	mws_globals.api_command_tasks_queued = 0;
	mws_globals.queued_api_command_tasks = NULL;

	for (index = 0; index < worker_count; index++) {
		switch_mutex_lock(mws_globals.api_command_worker_mutex);
		mws_globals.api_command_workers_running++;
		switch_mutex_unlock(mws_globals.api_command_worker_mutex);

		status = switch_thread_create(
				&mws_globals.api_command_worker_threads[index],
				thread_attributes,
				api_command_worker,
				NULL,
				pool);
		if (status != SWITCH_STATUS_SUCCESS) {
			switch_mutex_lock(mws_globals.api_command_worker_mutex);
			mws_globals.api_command_worker_threads[index] = NULL;
			if (mws_globals.api_command_workers_running > 0) {
				mws_globals.api_command_workers_running--;
			}
			mws_globals.api_command_worker_count = index;
			switch_mutex_unlock(mws_globals.api_command_worker_mutex);
			(void) mws_stop_api_command_worker();
			return status;
		}
	}

	return SWITCH_STATUS_SUCCESS;
}

static void discard_queued_api_command_tasks(void)
{
	mws_api_command_task_t *task;

	switch_mutex_lock(mws_globals.api_command_worker_mutex);
	task = mws_globals.queued_api_command_tasks;
	mws_globals.queued_api_command_tasks = NULL;
	mws_globals.api_command_tasks_queued = 0;
	switch_mutex_unlock(mws_globals.api_command_worker_mutex);

	while (task) {
		mws_api_command_task_t *next_task = task->queued_next;

		task->queued_next = NULL;
		switch_safe_free(task);
		task = next_task;
	}
}

switch_status_t mws_stop_api_command_worker(void)
{
	switch_thread_t **worker_threads;
	uint32_t worker_count;
	uint32_t active_threads = 0;
	uint32_t index;
	switch_bool_t push_failed = SWITCH_FALSE;
	switch_status_t result = SWITCH_STATUS_SUCCESS;

	if (!mws_globals.api_command_worker_mutex) {
		return SWITCH_STATUS_SUCCESS;
	}

	switch_mutex_lock(mws_globals.api_command_worker_mutex);
	worker_threads = mws_globals.api_command_worker_threads;
	worker_count = mws_globals.api_command_worker_count;
	if (!worker_threads || !worker_count) {
		mws_globals.api_command_worker_stopping = SWITCH_TRUE;
		mws_globals.api_command_worker_threads = NULL;
		mws_globals.api_command_worker_count = 0;
		mws_globals.api_command_workers_running = 0;
		switch_mutex_unlock(mws_globals.api_command_worker_mutex);
		discard_queued_api_command_tasks();
		return SWITCH_STATUS_SUCCESS;
	}
	mws_globals.api_command_worker_stopping = SWITCH_TRUE;
	for (index = 0; index < worker_count; index++) {
		if (worker_threads[index]) {
			active_threads++;
		}
	}
	while (mws_globals.api_command_stops_queued < active_threads) {
		if (switch_queue_trypush(
					mws_globals.api_command_tasks,
					&mws_globals.api_command_stop_task) ==
				SWITCH_STATUS_SUCCESS) {
			mws_globals.api_command_stops_queued++;
		} else {
			push_failed = SWITCH_TRUE;
			break;
		}
	}
	switch_mutex_unlock(mws_globals.api_command_worker_mutex);

	if (push_failed) {
		switch_queue_term(mws_globals.api_command_tasks);
	}

	for (index = 0; index < worker_count; index++) {
		switch_thread_t *worker_thread = worker_threads[index];
		switch_status_t thread_status = SWITCH_STATUS_SUCCESS;
		switch_status_t join_status;

		if (!worker_thread) {
			continue;
		}
		join_status = switch_thread_join(&thread_status, worker_thread);
		if (join_status != SWITCH_STATUS_SUCCESS) {
			if (result == SWITCH_STATUS_SUCCESS) {
				result = join_status;
			}
			continue;
		}
		worker_threads[index] = NULL;
		if (thread_status != SWITCH_STATUS_SUCCESS &&
				result == SWITCH_STATUS_SUCCESS) {
			result = thread_status;
		}
	}
	if (result != SWITCH_STATUS_SUCCESS) {
		return result;
	}
	discard_queued_api_command_tasks();

	switch_mutex_lock(mws_globals.api_command_worker_mutex);
	mws_globals.api_command_worker_threads = NULL;
	mws_globals.api_command_worker_count = 0;
	mws_globals.api_command_workers_running = 0;
	mws_globals.api_command_stops_queued = 0;
	mws_globals.api_command_tasks_queued = 0;
	switch_mutex_unlock(mws_globals.api_command_worker_mutex);

	return result;
}

static switch_status_t worker_accept_peer_close_frame(
		mws_stream_t *stream_context,
		const char *data,
		switch_size_t data_length,
		const struct curl_ws_frame *metadata)
{
	switch_size_t payload_offset;

	if (metadata->offset < 0 || metadata->bytesleft < 0 ||
			(curl_off_t) MWS_WEBSOCKET_MAXIMUM_CLOSE_PAYLOAD_BYTES <
			metadata->offset) {
		return SWITCH_STATUS_FALSE;
	}
	payload_offset = (switch_size_t) metadata->offset;
	if (data_length > MWS_WEBSOCKET_MAXIMUM_CLOSE_PAYLOAD_BYTES -
			payload_offset) {
		return SWITCH_STATUS_FALSE;
	}
	if ((curl_off_t) (MWS_WEBSOCKET_MAXIMUM_CLOSE_PAYLOAD_BYTES -
			payload_offset - data_length) < metadata->bytesleft) {
		return SWITCH_STATUS_FALSE;
	}

	if (!stream_context->normal_close_requested && data_length) {
		memcpy(
				stream_context->close_frame_payload + payload_offset,
				data,
				data_length);
	}

	if (!metadata->bytesleft &&
			!stream_context->normal_close_requested) {
		stream_context->close_frame_payload_length_bytes =
				payload_offset + data_length;
		if (!mws_websocket_close_payload_is_valid(
				stream_context->close_frame_payload,
				stream_context->close_frame_payload_length_bytes)) {
			stream_context->close_frame_payload_length_bytes = 0;
			return SWITCH_STATUS_FALSE;
		}
		stream_context->peer_close_received = SWITCH_TRUE;
		stream_context->normal_close_requested = SWITCH_TRUE;
		stream_context->normal_close_deadline = switch_mono_micro_time_now() +
				MWS_CLOSE_HANDSHAKE_TIMEOUT_US;
		switch_log_printf(
				SWITCH_CHANNEL_LOG,
				SWITCH_LOG_DEBUG,
				"WebSocket peer close received; reply requested: uuid=%s\n",
				stream_context->session_uuid);
	}

	return SWITCH_STATUS_SUCCESS;
}

static size_t websocket_receive_callback(
		char *data,
		size_t size,
		size_t item_count,
		void *user_data)
{
	mws_stream_t *stream_context = (mws_stream_t *) user_data;
	const struct curl_ws_frame *metadata;
	size_t data_length;

	if (size && item_count > SIZE_MAX / size) {
		atomic_fetch_add_explicit(
				&stream_context->invalid_inbound_chunk_count,
				1,
				memory_order_relaxed);
		return CURL_WRITEFUNC_ERROR;
	}

	data_length = size * item_count;
	metadata = curl_ws_meta(stream_context->easy);

	if (!metadata) {
		atomic_fetch_add_explicit(
				&stream_context->invalid_inbound_chunk_count,
				1,
				memory_order_relaxed);
		return CURL_WRITEFUNC_ERROR;
	}

	worker_mark_transport_open(stream_context);
	mws_ws_keepalive_on_inbound_activity(
			&stream_context->keepalive,
			(int64_t) switch_mono_micro_time_now());
	if (metadata->flags & CURLWS_BINARY) {
		switch_status_t pcm_status = worker_accept_inbound_pcm(
				stream_context,
				(const uint8_t *) data,
				data_length);

		if (pcm_status != SWITCH_STATUS_SUCCESS) {
			atomic_fetch_add_explicit(
					&stream_context->invalid_inbound_chunk_count,
					1,
					memory_order_relaxed);
			return CURL_WRITEFUNC_ERROR;
		}
	}
	if (metadata->offset == 0) {
		atomic_fetch_add_explicit(
				&stream_context->inbound_frame_count,
				1,
				memory_order_relaxed);
	}
	atomic_fetch_add_explicit(
			&stream_context->inbound_byte_count,
			data_length,
			memory_order_relaxed);

	if (metadata->flags & CURLWS_CLOSE) {
		if (worker_accept_peer_close_frame(
				stream_context,
				data,
				data_length,
				metadata) != SWITCH_STATUS_SUCCESS) {
			atomic_fetch_add_explicit(
					&stream_context->invalid_inbound_chunk_count,
					1,
					memory_order_relaxed);
			return CURL_WRITEFUNC_ERROR;
		}
	} else if (metadata->flags & CURLWS_BINARY) {
		if (metadata->offset == 0) {
			atomic_fetch_add_explicit(
					&stream_context->inbound_binary_frame_count,
					1,
					memory_order_relaxed);
		}
		atomic_fetch_add_explicit(
				&stream_context->inbound_binary_byte_count,
				data_length,
				memory_order_relaxed);

		if (stream_context->playback_buffers_initialized &&
				metadata->bytesleft == 0 &&
				!(metadata->flags & CURLWS_CONT) &&
				!mws_websocket_audio_input_finish_frame(
						&stream_context->websocket_audio_input)) {
			atomic_fetch_add_explicit(
					&stream_context->invalid_inbound_chunk_count,
					1,
					memory_order_relaxed);
			atomic_fetch_add_explicit(
					&stream_context->playback_invalid_frame_count,
					1,
					memory_order_relaxed);
		}
	} else if (metadata->flags & CURLWS_TEXT) {
		if (metadata->offset == 0) {
			atomic_fetch_add_explicit(
					&stream_context->inbound_text_frame_count,
					1,
					memory_order_relaxed);
		}
		atomic_fetch_add_explicit(
				&stream_context->inbound_text_byte_count,
				data_length,
				memory_order_relaxed);
		worker_accept_inbound_text(
				stream_context,
				data,
				data_length,
				metadata);
	}

	return data_length;
}

static void worker_reset_pcm_state(mws_stream_t *stream_context)
{
	uint64_t discarded_samples;
	uint32_t clear_generation;

	if (stream_context->captured_audio_resampler_initialized) {
		mws_captured_audio_resampler_reset(
				&stream_context->captured_audio_resampler);
	}
	if (stream_context->captured_audio_buffer_initialized) {
		mws_captured_audio_buffer_discard_fallback(
				&stream_context->captured_audio_buffer);
	}
	if (!stream_context->playback_buffers_initialized) {
		return;
	}

	clear_generation = atomic_fetch_add_explicit(
			&stream_context->playback_clear_generation,
			1,
			memory_order_acq_rel) + 1;
	atomic_store_explicit(
			&stream_context->playback_state,
			MWS_PLAYBACK_BUFFERING,
			memory_order_release);
	atomic_store_explicit(
			&stream_context->playback_overflow_active,
			0,
			memory_order_release);

	mws_playback_audio_resampler_reset(
			&stream_context->playback_audio_resampler);
	mws_websocket_audio_input_reset(
			&stream_context->websocket_audio_input);
	worker_clear_playback_marks_and_flush(stream_context);
	{
		uint32_t playback_frame_bytes =
				(stream_context->inbound_channels == 2 ? 2U : 1U) *
				(uint32_t) sizeof(int16_t);

		discarded_samples = mws_source_audio_buffer_discard_all(
				&stream_context->source_audio_buffer) / playback_frame_bytes;
		atomic_fetch_add_explicit(
				&stream_context->playback_source_dropped_sample_count,
				discarded_samples,
				memory_order_relaxed);

		if (stream_context->pending_playback_output_length_bytes) {
			atomic_fetch_add_explicit(
					&stream_context->playback_dropped_sample_count,
					stream_context->pending_playback_output_length_bytes /
							playback_frame_bytes,
					memory_order_relaxed);
			stream_context->pending_playback_output_data = NULL;
			stream_context->pending_playback_output_length_bytes = 0;
		}
	}

	stream_context->pending_clear_generation = clear_generation;
	stream_context->playback_maintenance_pending |= MWS_PLAYBACK_MAINT_RESET;
	(void) worker_drive_pending_playback_maintenance(stream_context);
}

static void worker_discard_captured_audio(mws_stream_t *stream_context)
{
	if (!stream_context->captured_audio_buffer_initialized) {
		return;
	}
	(void) mws_captured_audio_buffer_discard_ring(
			&stream_context->captured_audio_buffer);
}

static void worker_clear_active_upload_frame(mws_stream_t *stream_context)
{
	stream_context->active_upload_frame_kind = MWS_UPLOAD_FRAME_NONE;
	stream_context->active_upload_frame_data = NULL;
	stream_context->active_upload_frame_length_bytes = 0;
	stream_context->active_upload_frame_offset_bytes = 0;
	stream_context->active_upload_frame_ws_flags = 0;
}

static void worker_reset_connection_attempt(mws_stream_t *stream_context)
{
	worker_clear_active_upload_frame(stream_context);
	stream_context->start_message_sent = SWITCH_FALSE;
	atomic_store_explicit(
			&stream_context->upload_paused,
			false,
			memory_order_release);
	stream_context->upload_retry_backoff = SWITCH_FALSE;
	stream_context->playback_source_stalled_on_target = SWITCH_FALSE;
	stream_context->playback_source_target_bytes = 0;
	stream_context->normal_close_requested = SWITCH_FALSE;
	stream_context->close_frame_sent = SWITCH_FALSE;
	stream_context->close_frame_payload_length_bytes = 0;
	stream_context->normal_close_deadline = 0;
	stream_context->next_statistics_event_at = 0;
	mws_ws_keepalive_reset(
			&stream_context->keepalive,
			(uint32_t) stream_context->ping_interval_ms,
			(uint32_t) stream_context->pong_timeout_ms);
	stream_context->inbound_text_message_length_bytes = 0;
	stream_context->inbound_text_message_active = SWITCH_FALSE;
	stream_context->inbound_text_message_too_large = SWITCH_FALSE;
	{
		switch_size_t index;

		for (index = 0; index < MWS_TEXT_RESPONSE_QUEUE_CAPACITY; index++) {
			switch_safe_free(stream_context->text_response_queue[index]);
			stream_context->text_response_lengths[index] = 0;
		}
	}
	atomic_fetch_add_explicit(
			&stream_context->dropped_text_response_count,
			stream_context->text_response_count,
			memory_order_relaxed);
	stream_context->text_response_read_index = 0;
	stream_context->text_response_write_index = 0;
	stream_context->text_response_count = 0;
	stream_context->peer_close_received = SWITCH_FALSE;
	switch_mutex_lock(stream_context->outbound_message_mutex);
	{
		switch_size_t index;
		switch_size_t queued_count = atomic_load_explicit(
				&stream_context->outbound_message_count,
				memory_order_relaxed);

		for (index = 0; index < MWS_OUTBOUND_MESSAGE_QUEUE_CAPACITY; index++) {
			switch_safe_free(stream_context->outbound_messages[index]);
			stream_context->outbound_message_lengths[index] = 0;
		}
		atomic_fetch_add_explicit(
				&stream_context->dropped_outbound_message_count,
				queued_count,
				memory_order_relaxed);
		stream_context->outbound_message_read_index = 0;
		stream_context->outbound_message_write_index = 0;
		atomic_store_explicit(
				&stream_context->outbound_message_count,
				0,
				memory_order_release);
	}
	switch_mutex_unlock(stream_context->outbound_message_mutex);
}

uint32_t mws_calculate_reconnect_delay_ms(mws_stream_t *stream_context)
{
	uint64_t delay_ms = (uint64_t) stream_context->reconnect_delay_ms;
	uint32_t doubling_count =
			stream_context->consecutive_reconnect_attempts > 0 ?
			stream_context->consecutive_reconnect_attempts - 1 : 0;

	while (doubling_count-- && delay_ms < MWS_MAXIMUM_RECONNECT_DELAY_MS) {
		delay_ms *= 2;
		if (delay_ms > MWS_MAXIMUM_RECONNECT_DELAY_MS) {
			delay_ms = MWS_MAXIMUM_RECONNECT_DELAY_MS;
		}
	}

	return (uint32_t) delay_ms;
}

static switch_bool_t worker_has_outbound_message(mws_stream_t *stream_context)
{
	return atomic_load_explicit(
			&stream_context->outbound_message_count,
			memory_order_acquire) ? SWITCH_TRUE : SWITCH_FALSE;
}

static switch_bool_t worker_peek_outbound_message(
		mws_stream_t *stream_context,
		const uint8_t **message_out,
		switch_size_t *length_out)
{
	switch_bool_t has_message = SWITCH_FALSE;

	if (!atomic_load_explicit(
			&stream_context->outbound_message_count,
			memory_order_acquire)) {
		return SWITCH_FALSE;
	}

	switch_mutex_lock(stream_context->outbound_message_mutex);
	if (atomic_load_explicit(
			&stream_context->outbound_message_count,
			memory_order_relaxed)) {
		switch_size_t slot = stream_context->outbound_message_read_index;

		*message_out = (const uint8_t *) stream_context->outbound_messages[slot];
		*length_out = stream_context->outbound_message_lengths[slot];
		has_message = SWITCH_TRUE;
	}
	switch_mutex_unlock(stream_context->outbound_message_mutex);

	return has_message;
}

static void worker_finish_active_upload_frame(mws_stream_t *stream_context)
{
	switch_size_t frame_length_bytes =
			stream_context->active_upload_frame_length_bytes;

	switch (stream_context->active_upload_frame_kind) {
	case MWS_UPLOAD_FRAME_START_MESSAGE:
		stream_context->start_message_sent = SWITCH_TRUE;
		atomic_fetch_add_explicit(
				&stream_context->text_frame_sent_count,
				1,
				memory_order_relaxed);
		atomic_fetch_add_explicit(
				&stream_context->text_byte_sent_count,
				frame_length_bytes,
				memory_order_relaxed);
		break;
	case MWS_UPLOAD_FRAME_PING:
		mws_ws_keepalive_on_ping_sent(&stream_context->keepalive);
		break;
	case MWS_UPLOAD_FRAME_API_COMMAND_RESULT:
		atomic_fetch_add_explicit(
				&stream_context->text_frame_sent_count,
				1,
				memory_order_relaxed);
		atomic_fetch_add_explicit(
				&stream_context->text_byte_sent_count,
				frame_length_bytes,
				memory_order_relaxed);
		switch_mutex_lock(stream_context->api_command_mutex);
		stream_context->api_command_generation++;
		switch_safe_free(stream_context->api_command_result);
		stream_context->api_command_result_length_bytes = 0;
		atomic_store_explicit(
				&stream_context->api_command_result_ready,
				false,
				memory_order_release);
		atomic_store_explicit(
				&stream_context->api_command_active,
				false,
				memory_order_release);
		switch_mutex_unlock(stream_context->api_command_mutex);
		break;
	case MWS_UPLOAD_FRAME_TEXT_RESPONSE:
		{
			switch_size_t slot = stream_context->text_response_read_index;

			switch_safe_free(stream_context->text_response_queue[slot]);
			stream_context->text_response_lengths[slot] = 0;
			stream_context->text_response_read_index =
					(slot + 1) % MWS_TEXT_RESPONSE_QUEUE_CAPACITY;
			stream_context->text_response_count--;
		}
		atomic_fetch_add_explicit(
				&stream_context->text_frame_sent_count,
				1,
				memory_order_relaxed);
		atomic_fetch_add_explicit(
				&stream_context->text_byte_sent_count,
				frame_length_bytes,
				memory_order_relaxed);
		break;
	case MWS_UPLOAD_FRAME_OUTBOUND_MESSAGE:
		{
			char *sent_message = NULL;
			switch_size_t queued_count;

			switch_mutex_lock(stream_context->outbound_message_mutex);
			queued_count = atomic_load_explicit(
					&stream_context->outbound_message_count,
					memory_order_relaxed);
			if (queued_count) {
				switch_size_t slot =
						stream_context->outbound_message_read_index;

				sent_message = stream_context->outbound_messages[slot];
				stream_context->outbound_messages[slot] = NULL;
				stream_context->outbound_message_lengths[slot] = 0;
				stream_context->outbound_message_read_index =
						(slot + 1) % MWS_OUTBOUND_MESSAGE_QUEUE_CAPACITY;
				atomic_store_explicit(
						&stream_context->outbound_message_count,
						queued_count - 1,
						memory_order_release);
			}
			switch_mutex_unlock(stream_context->outbound_message_mutex);
			free(sent_message);
		}
		atomic_fetch_add_explicit(
				&stream_context->outbound_message_sent_count,
				1,
				memory_order_relaxed);
		atomic_fetch_add_explicit(
				&stream_context->text_frame_sent_count,
				1,
				memory_order_relaxed);
		atomic_fetch_add_explicit(
				&stream_context->text_byte_sent_count,
				frame_length_bytes,
				memory_order_relaxed);
		break;
	case MWS_UPLOAD_FRAME_STOP_MESSAGE:
		stream_context->stop_message_sent = SWITCH_TRUE;
		atomic_fetch_add_explicit(
				&stream_context->text_frame_sent_count,
				1,
				memory_order_relaxed);
		atomic_fetch_add_explicit(
				&stream_context->text_byte_sent_count,
				frame_length_bytes,
				memory_order_relaxed);
		break;
	case MWS_UPLOAD_FRAME_CLOSE:
		stream_context->close_frame_sent = SWITCH_TRUE;
		break;
	case MWS_UPLOAD_FRAME_NONE:
	default:
		break;
	}

	worker_clear_active_upload_frame(stream_context);
}

static size_t worker_continue_active_upload_frame(
		mws_stream_t *stream_context,
		char *data,
		switch_size_t upload_capacity_bytes)
{
	switch_size_t remaining_bytes;
	switch_size_t upload_length_bytes;

	if (!upload_capacity_bytes) {
		return CURL_READFUNC_ABORT;
	}

	remaining_bytes = stream_context->active_upload_frame_length_bytes -
			stream_context->active_upload_frame_offset_bytes;
	upload_length_bytes = remaining_bytes < upload_capacity_bytes ?
			remaining_bytes : upload_capacity_bytes;

	if (upload_length_bytes) {
		memcpy(
				data,
				stream_context->active_upload_frame_data +
						stream_context->active_upload_frame_offset_bytes,
				upload_length_bytes);
		stream_context->active_upload_frame_offset_bytes +=
				upload_length_bytes;
	}

	if (stream_context->active_upload_frame_offset_bytes ==
			stream_context->active_upload_frame_length_bytes) {
		worker_finish_active_upload_frame(stream_context);
	}

	/*
	 * Returning 0 is safe for 0-byte frames (such as an empty peer CLOSE
	 * reply) because worker_start_and_upload_frame() called
	 * curl_ws_start_frame() during this callback: libcurl >= 8.16 sends
	 * the 0-byte frame instead of treating 0 as EOF and invokes the upload
	 * callback again, which then pauses once close_frame_sent is set.
	 */
	atomic_store_explicit(
			&stream_context->upload_paused,
			false,
			memory_order_release);
	return upload_length_bytes;
}

static size_t worker_start_and_upload_frame(
		mws_stream_t *stream_context,
		mws_upload_frame_kind_t kind,
		const uint8_t *payload,
		switch_size_t payload_length_bytes,
		unsigned int ws_flags,
		char *data,
		switch_size_t upload_capacity_bytes)
{
	CURLcode result;

	if (!upload_capacity_bytes || (payload_length_bytes && !payload)) {
		return CURL_READFUNC_ABORT;
	}

	result = curl_ws_start_frame(
			stream_context->easy,
			ws_flags,
			(curl_off_t) payload_length_bytes);
	if (result == CURLE_AGAIN) {
		stream_context->upload_retry_backoff = SWITCH_TRUE;
		atomic_store_explicit(
				&stream_context->upload_paused,
				true,
				memory_order_seq_cst);
		return CURL_READFUNC_PAUSE;
	}
	if (result != CURLE_OK) {
		stream_context->curl_result = result;
		return CURL_READFUNC_ABORT;
	}

	stream_context->active_upload_frame_kind = kind;
	stream_context->active_upload_frame_data = payload;
	stream_context->active_upload_frame_length_bytes = payload_length_bytes;
	stream_context->active_upload_frame_offset_bytes = 0;
	stream_context->active_upload_frame_ws_flags = ws_flags;

	return worker_continue_active_upload_frame(
			stream_context,
			data,
			upload_capacity_bytes);
}

static size_t websocket_upload_callback(
		char *data,
		size_t size,
		size_t item_count,
		void *user_data)
{
	mws_stream_t *stream_context = (mws_stream_t *) user_data;
	mws_captured_audio_resampler_result_t resampler_result;
	switch_size_t upload_capacity_bytes;
	switch_size_t upload_length_bytes;
	switch_bool_t api_command_active;
	switch_bool_t api_command_result_ready;

	if (size && item_count > SIZE_MAX / size) {
		return CURL_READFUNC_ABORT;
	}

	worker_mark_transport_open(stream_context);
	upload_capacity_bytes = size * item_count;

	/* Never interleave a new curl_ws_start_frame() while a frame is in flight. */
	if (stream_context->active_upload_frame_kind != MWS_UPLOAD_FRAME_NONE) {
		return worker_continue_active_upload_frame(
				stream_context,
				data,
				upload_capacity_bytes);
	}

	if (stream_context->normal_close_requested) {
		const uint8_t *outbound_message = NULL;
		switch_size_t outbound_message_length_bytes = 0;

		/* Deliver queued application messages before closing. */
		if (stream_context->start_message_sent &&
				!stream_context->peer_close_received &&
				!stream_context->close_frame_sent &&
				worker_peek_outbound_message(
						stream_context,
						&outbound_message,
						&outbound_message_length_bytes)) {
			/*
			 * The producer only writes the slot at write_index, so the heap
			 * payload at read_index remains valid until upload finishes.
			 */
			return worker_start_and_upload_frame(
					stream_context,
					MWS_UPLOAD_FRAME_OUTBOUND_MESSAGE,
					outbound_message,
					outbound_message_length_bytes,
					CURLWS_TEXT,
					data,
					upload_capacity_bytes);
		}
		if (stream_context->start_message_sent &&
				!stream_context->peer_close_received &&
				stream_context->stop_message &&
				stream_context->stop_message_length_bytes &&
				!stream_context->stop_message_sent) {
			return worker_start_and_upload_frame(
					stream_context,
					MWS_UPLOAD_FRAME_STOP_MESSAGE,
					(const uint8_t *) stream_context->stop_message,
					stream_context->stop_message_length_bytes,
					CURLWS_TEXT,
					data,
					upload_capacity_bytes);
		}
		if (stream_context->close_frame_sent) {
			atomic_store_explicit(
					&stream_context->upload_paused,
					true,
					memory_order_seq_cst);
			return CURL_READFUNC_PAUSE;
		}
		return worker_start_and_upload_frame(
				stream_context,
				MWS_UPLOAD_FRAME_CLOSE,
				stream_context->close_frame_payload,
				stream_context->close_frame_payload_length_bytes,
				CURLWS_CLOSE,
				data,
				upload_capacity_bytes);
	}
	if (!stream_context->start_message_sent) {
		if (!stream_context->start_message ||
				!stream_context->start_message_length_bytes) {
			return CURL_READFUNC_ABORT;
		}
		return worker_start_and_upload_frame(
				stream_context,
				MWS_UPLOAD_FRAME_START_MESSAGE,
				(const uint8_t *) stream_context->start_message,
				stream_context->start_message_length_bytes,
				CURLWS_TEXT,
				data,
				upload_capacity_bytes);
	}
	if (mws_ws_keepalive_ping_queued(&stream_context->keepalive)) {
		static const uint8_t ping_payload[4] = { 'p', 'i', 'n', 'g' };

		return worker_start_and_upload_frame(
				stream_context,
				MWS_UPLOAD_FRAME_PING,
				ping_payload,
				sizeof(ping_payload),
				CURLWS_PING,
				data,
				upload_capacity_bytes);
	}
	api_command_result_ready = atomic_load_explicit(
			&stream_context->api_command_result_ready,
			memory_order_acquire) ? SWITCH_TRUE : SWITCH_FALSE;
	if (api_command_result_ready) {
		const uint8_t *result_data = NULL;
		switch_size_t result_length_bytes = 0;

		switch_mutex_lock(stream_context->api_command_mutex);
		if (atomic_load_explicit(
				&stream_context->api_command_result_ready,
				memory_order_relaxed)) {
			result_data = (const uint8_t *) stream_context->api_command_result;
			result_length_bytes =
					stream_context->api_command_result_length_bytes;
		}
		switch_mutex_unlock(stream_context->api_command_mutex);
		if (!result_data || !result_length_bytes) {
			return CURL_READFUNC_ABORT;
		}
		return worker_start_and_upload_frame(
				stream_context,
				MWS_UPLOAD_FRAME_API_COMMAND_RESULT,
				result_data,
				result_length_bytes,
				CURLWS_TEXT,
				data,
				upload_capacity_bytes);
	}
	api_command_active = atomic_load_explicit(
			&stream_context->api_command_active,
			memory_order_acquire) ? SWITCH_TRUE : SWITCH_FALSE;
	if (stream_context->text_response_count &&
			!api_command_active) {
		const uint8_t *response = (const uint8_t *)
				stream_context->text_response_queue
				[stream_context->text_response_read_index];
		switch_size_t response_length_bytes =
				stream_context->text_response_lengths
				[stream_context->text_response_read_index];

		return worker_start_and_upload_frame(
				stream_context,
				MWS_UPLOAD_FRAME_TEXT_RESPONSE,
				response,
				response_length_bytes,
				CURLWS_TEXT,
				data,
				upload_capacity_bytes);
	}
	{
		const uint8_t *outbound_message = NULL;
		switch_size_t outbound_message_length_bytes = 0;

		if (worker_peek_outbound_message(
				stream_context,
				&outbound_message,
				&outbound_message_length_bytes)) {
			return worker_start_and_upload_frame(
					stream_context,
					MWS_UPLOAD_FRAME_OUTBOUND_MESSAGE,
					outbound_message,
					outbound_message_length_bytes,
					CURLWS_TEXT,
					data,
					upload_capacity_bytes);
		}
	}

	if (!stream_context->captured_audio_resampler_initialized ||
			!stream_context->captured_audio_buffer_initialized) {
		atomic_store_explicit(
				&stream_context->upload_paused,
				true,
				memory_order_seq_cst);
		return CURL_READFUNC_PAUSE;
	}

	if (stream_context->encoding == MWS_AUDIO_ENCODING_L16) {
		resampler_result = mws_captured_audio_resampler_read(
				&stream_context->captured_audio_resampler,
				&stream_context->captured_audio_buffer,
				(uint8_t *) data,
				upload_capacity_bytes,
				&upload_length_bytes);
		if (resampler_result == MWS_CAPTURED_AUDIO_RESAMPLER_ERROR) {
			return CURL_READFUNC_ABORT;
		}
		if (resampler_result == MWS_CAPTURED_AUDIO_RESAMPLER_EMPTY) {
			atomic_store_explicit(
					&stream_context->upload_paused,
					true,
					memory_order_seq_cst);
			return CURL_READFUNC_PAUSE;
		}

		convert_native_pcm_to_little_endian(
				(uint8_t *) data,
				upload_length_bytes);
	} else {
		int16_t pcm_scratch[4096];
		uint32_t out_channels = stream_context->channel_to_websocket ==
				MWS_CHANNEL_TO_WEBSOCKET_STEREO ? 2U : 1U;
		switch_size_t frame_bytes = out_channels * sizeof(int16_t);
		switch_size_t max_pcm_bytes = sizeof(pcm_scratch);
		switch_size_t pcm_length_bytes = 0;
		switch_size_t sample_count;

		if (upload_capacity_bytes < sizeof(pcm_scratch) / sizeof(int16_t)) {
			max_pcm_bytes = upload_capacity_bytes * sizeof(int16_t);
		}
		max_pcm_bytes -= max_pcm_bytes % frame_bytes;
		if (!max_pcm_bytes) {
			return CURL_READFUNC_ABORT;
		}

		resampler_result = mws_captured_audio_resampler_read(
				&stream_context->captured_audio_resampler,
				&stream_context->captured_audio_buffer,
				(uint8_t *) pcm_scratch,
				max_pcm_bytes,
				&pcm_length_bytes);
		if (resampler_result == MWS_CAPTURED_AUDIO_RESAMPLER_ERROR) {
			return CURL_READFUNC_ABORT;
		}
		if (resampler_result == MWS_CAPTURED_AUDIO_RESAMPLER_EMPTY) {
			atomic_store_explicit(
					&stream_context->upload_paused,
					true,
					memory_order_seq_cst);
			return CURL_READFUNC_PAUSE;
		}

		sample_count = pcm_length_bytes / sizeof(int16_t);
		mws_audio_encode_pcm16(
				stream_context->encoding,
				pcm_scratch,
				sample_count,
				(uint8_t *) data);
		upload_length_bytes = sample_count;
	}
	atomic_store_explicit(
			&stream_context->upload_paused,
			false,
			memory_order_release);
	atomic_fetch_add_explicit(
			&stream_context->libcurl_submitted_frame_count,
			1,
			memory_order_relaxed);
	atomic_fetch_add_explicit(
			&stream_context->libcurl_submitted_byte_count,
			upload_length_bytes,
			memory_order_relaxed);

	return upload_length_bytes;
}

static CURLMcode worker_cleanup_easy(
		CURLM *multi,
		mws_stream_t *stream_context)
{
	CURLMcode result;

	api_command_abandon_result(stream_context);

	if (!stream_context->easy) {
		curl_slist_free_all(stream_context->curl_request_headers);
		stream_context->curl_request_headers = NULL;
		return CURLM_OK;
	}

	if (stream_context->easy_added) {
		result = curl_multi_remove_handle(multi, stream_context->easy);
		if (result != CURLM_OK) {
			stream_context->multi_result = result;
			stream_context->transport_terminal_state = MWS_TRANSPORT_FAILED;
			switch_log_printf(
					SWITCH_CHANNEL_LOG,
					SWITCH_LOG_CRIT,
					"Could not remove WebSocket easy handle: "
					"uuid=%s multi=%s\n",
					stream_context->session_uuid,
					curl_multi_strerror(result));
			return result;
		}
		stream_context->easy_added = SWITCH_FALSE;
	}

	curl_easy_cleanup(stream_context->easy);
	stream_context->easy = NULL;
	curl_slist_free_all(stream_context->curl_request_headers);
	stream_context->curl_request_headers = NULL;
	atomic_store_explicit(
			&stream_context->upload_paused,
			false,
			memory_order_release);
	stream_context->upload_retry_backoff = SWITCH_FALSE;
	stream_context->playback_source_stalled_on_target = SWITCH_FALSE;
	stream_context->playback_source_target_bytes = 0;
	mws_ws_keepalive_reset(
			&stream_context->keepalive,
			(uint32_t) stream_context->ping_interval_ms,
			(uint32_t) stream_context->pong_timeout_ms);

	return CURLM_OK;
}

static switch_status_t worker_build_curl_request_headers(
		mws_stream_t *stream_context)
{
	mws_stream_request_header_t *header;

	for (header = stream_context->request_headers; header;
			header = header->next) {
		struct curl_slist *appended_headers;
		char *header_line = switch_mprintf(
				"%s: %s",
				header->name,
				header->value);

		if (!header_line) {
			goto failed;
		}
		appended_headers = curl_slist_append(
				stream_context->curl_request_headers,
				header_line);
		switch_safe_free(header_line);
		if (!appended_headers) {
			goto failed;
		}
		stream_context->curl_request_headers = appended_headers;
	}

	return SWITCH_STATUS_SUCCESS;

failed:
	curl_slist_free_all(stream_context->curl_request_headers);
	stream_context->curl_request_headers = NULL;
	return SWITCH_STATUS_MEMERR;
}

static void worker_request_automatic_stream_cleanup(
		mws_stream_t *stream_context,
		const char *error_message)
{
	if (atomic_load_explicit(
			&stream_context->automatic_cleanup_requested,
			memory_order_acquire)) {
		return;
	}

	mws_worker_report_terminal_result(stream_context, error_message);

	atomic_store_explicit(
			&stream_context->automatic_cleanup_requested,
			1,
			memory_order_release);
	if (!atomic_exchange_explicit(
			&stream_context->automatic_cleanup_counted,
			1,
			memory_order_acq_rel)) {
		atomic_fetch_add_explicit(
				&mws_globals.pending_automatic_cleanups,
				1,
				memory_order_release);
	}
	atomic_fetch_add_explicit(
			&mws_globals.automatic_cleanup_request_count,
			1,
			memory_order_relaxed);

	if (mws_queue_stream_cleanup(stream_context) != SWITCH_STATUS_SUCCESS) {
		switch_log_printf(
				SWITCH_CHANNEL_LOG,
				SWITCH_LOG_WARNING,
				"Could not queue automatic WebSocket stream cleanup: "
				"uuid=%s stream_id=%s\n",
				stream_context->session_uuid,
				stream_context->stream_id);
	}
}

static void worker_fail_transport_setup(
		mws_stream_t *stream_context,
		CURLcode curl_result,
		CURLMcode multi_result)
{
	const char *error_message = curl_result != CURLE_OK ?
			curl_easy_strerror(curl_result) :
			curl_multi_strerror(multi_result);

	worker_reset_pcm_state(stream_context);
	stream_context->curl_result = curl_result;
	stream_context->multi_result = multi_result;
	stream_context->transport_terminal_state = MWS_TRANSPORT_FAILED;
	worker_set_transport_state(stream_context, MWS_TRANSPORT_FAILED);
	worker_request_automatic_stream_cleanup(
			stream_context,
			error_message);

	switch_log_printf(
			SWITCH_CHANNEL_LOG,
			SWITCH_LOG_ERROR,
			"Could not start WebSocket connection: uuid=%s "
			"curl=%s multi=%s\n",
			stream_context->session_uuid,
			curl_easy_strerror(curl_result),
			curl_multi_strerror(multi_result));
}

static void worker_start_transport(
		CURLM *multi,
		mws_stream_t *stream_context)
{
	CURLcode curl_result;
	CURLMcode multi_result;

	stream_context->easy = curl_easy_init();
	if (!stream_context->easy) {
		worker_fail_transport_setup(
				stream_context,
				CURLE_FAILED_INIT,
				CURLM_OK);
		return;
	}

	stream_context->curl_error[0] = '\0';
	stream_context->curl_result = CURLE_OK;
	stream_context->multi_result = CURLM_OK;
	if (worker_build_curl_request_headers(stream_context) !=
			SWITCH_STATUS_SUCCESS) {
		(void) worker_cleanup_easy(multi, stream_context);
		worker_fail_transport_setup(
				stream_context,
				CURLE_OUT_OF_MEMORY,
				CURLM_OK);
		return;
	}

#define MWS_CURL_SETOPT(option, value) \
	do { \
		curl_result = curl_easy_setopt( \
				stream_context->easy, (option), (value)); \
		if (curl_result != CURLE_OK) { \
			goto setopt_failed; \
		} \
	} while (0)

	MWS_CURL_SETOPT(CURLOPT_ERRORBUFFER, stream_context->curl_error);
	MWS_CURL_SETOPT(CURLOPT_URL, stream_context->url);
	MWS_CURL_SETOPT(
			CURLOPT_PROTOCOLS_STR,
			stream_context->require_tls ? "wss" : "ws,wss");
	if (!zstr(stream_context->tls_ca_file)) {
		MWS_CURL_SETOPT(CURLOPT_CAINFO, stream_context->tls_ca_file);
	}
	if (!zstr(stream_context->tls_ca_path)) {
		MWS_CURL_SETOPT(CURLOPT_CAPATH, stream_context->tls_ca_path);
	}
	if (!zstr(stream_context->tls_client_cert)) {
		MWS_CURL_SETOPT(CURLOPT_SSLCERT, stream_context->tls_client_cert);
	}
	if (!zstr(stream_context->tls_client_key)) {
		MWS_CURL_SETOPT(CURLOPT_SSLKEY, stream_context->tls_client_key);
	}
	if (stream_context->proxy_configured) {
		MWS_CURL_SETOPT(
				CURLOPT_PROXY,
				stream_context->proxy ? stream_context->proxy : "");
	}
	MWS_CURL_SETOPT(CURLOPT_PRIVATE, stream_context);
	MWS_CURL_SETOPT(CURLOPT_NOSIGNAL, 1L);
	MWS_CURL_SETOPT(CURLOPT_TCP_NODELAY, 1L);
	if (stream_context->tcp_keepalive_enabled) {
		MWS_CURL_SETOPT(CURLOPT_TCP_KEEPALIVE, 1L);
		MWS_CURL_SETOPT(CURLOPT_TCP_KEEPIDLE, MWS_TCP_KEEPIDLE_SECONDS);
		MWS_CURL_SETOPT(CURLOPT_TCP_KEEPINTVL, MWS_TCP_KEEPINTVL_SECONDS);
	} else {
		MWS_CURL_SETOPT(CURLOPT_TCP_KEEPALIVE, 0L);
	}
	MWS_CURL_SETOPT(
			CURLOPT_CONNECTTIMEOUT_MS,
			(long) stream_context->connect_timeout_ms);
	MWS_CURL_SETOPT(CURLOPT_USERAGENT, MWS_USER_AGENT);
	if (stream_context->curl_request_headers) {
		MWS_CURL_SETOPT(
				CURLOPT_HTTPHEADER,
				stream_context->curl_request_headers);
	}
	MWS_CURL_SETOPT(CURLOPT_WRITEFUNCTION, websocket_receive_callback);
	MWS_CURL_SETOPT(CURLOPT_WRITEDATA, stream_context);
	MWS_CURL_SETOPT(CURLOPT_READFUNCTION, websocket_upload_callback);
	MWS_CURL_SETOPT(CURLOPT_READDATA, stream_context);
	MWS_CURL_SETOPT(CURLOPT_UPLOAD, 1L);

#undef MWS_CURL_SETOPT

	multi_result = curl_multi_add_handle(multi, stream_context->easy);
	if (multi_result != CURLM_OK) {
		(void) worker_cleanup_easy(multi, stream_context);
		worker_fail_transport_setup(
				stream_context,
				CURLE_OK,
				multi_result);
		return;
	}

	stream_context->easy_added = SWITCH_TRUE;
	worker_set_transport_state(stream_context, MWS_TRANSPORT_CONNECTING);

	switch_log_printf(
			SWITCH_CHANNEL_LOG,
			SWITCH_LOG_NOTICE,
			"WebSocket connection starting: uuid=%s\n",
			stream_context->session_uuid);
	return;

setopt_failed:
#undef MWS_CURL_SETOPT
	(void) worker_cleanup_easy(multi, stream_context);
	worker_fail_transport_setup(
			stream_context,
			curl_result,
			CURLM_OK);
}

static switch_bool_t worker_schedule_reconnect(
		mws_stream_t *stream_context,
		const char *error_message)
{
	uint32_t delay_ms;

	if (atomic_load_explicit(
			&stream_context->shutdown_requested,
			memory_order_acquire) ||
			stream_context->worker_removal_requested ||
			stream_context->normal_close_requested ||
			stream_context->reconnect_attempt_limit <= 0 ||
			stream_context->consecutive_reconnect_attempts >=
					(uint32_t) stream_context->reconnect_attempt_limit) {
		return SWITCH_FALSE;
	}

	switch_mutex_lock(mws_globals.worker_mutex);
	stream_context->consecutive_reconnect_attempts++;
	stream_context->reconnect_attempt_count++;
	delay_ms = mws_calculate_reconnect_delay_ms(stream_context);
	stream_context->next_reconnect_at = switch_mono_micro_time_now() +
			(switch_time_t) delay_ms * 1000;
	switch_mutex_unlock(mws_globals.worker_mutex);
	atomic_fetch_add_explicit(
			&mws_globals.reconnect_attempt_count,
			1,
			memory_order_relaxed);

	worker_set_transport_state(stream_context, MWS_TRANSPORT_RECONNECTING);
	mws_worker_fire_transport_event(
			stream_context,
			MWS_TRANSPORT_RECONNECTING,
			stream_context->curl_result,
			stream_context->multi_result,
			error_message);

	switch_log_printf(
			SWITCH_CHANNEL_LOG,
			SWITCH_LOG_WARNING,
			"WebSocket reconnect scheduled: uuid=%s stream_id=%s "
			"attempt=%u/%d delay_ms=%u error=%s\n",
			stream_context->session_uuid,
			stream_context->stream_id,
			stream_context->consecutive_reconnect_attempts,
			stream_context->reconnect_attempt_limit,
			delay_ms,
			zstr(error_message) ? "unknown" : error_message);

	return SWITCH_TRUE;
}

static switch_bool_t worker_finish_transport(
		CURLM *multi,
		mws_stream_t *stream_context,
		CURLcode result)
{
	const char *error_message;
	CURLMcode multi_result;

	stream_context->curl_result = result;
	error_message = stream_context->curl_error[0] ?
			stream_context->curl_error : curl_easy_strerror(result);

	multi_result = worker_cleanup_easy(multi, stream_context);
	worker_reset_pcm_state(stream_context);
	if (multi_result != CURLM_OK) {
		worker_set_transport_state(stream_context, MWS_TRANSPORT_FAILED);
		return SWITCH_FALSE;
	}

	if (result == CURLE_OK) {
		stream_context->transport_terminal_state = MWS_TRANSPORT_CLOSED;
		worker_set_transport_state(stream_context, MWS_TRANSPORT_CLOSED);
		switch_log_printf(
				SWITCH_CHANNEL_LOG,
				SWITCH_LOG_NOTICE,
				"WebSocket connection closed: uuid=%s\n",
				stream_context->session_uuid);
	} else if (worker_schedule_reconnect(stream_context, error_message)) {
		switch_log_printf(
				SWITCH_CHANNEL_LOG,
				SWITCH_LOG_WARNING,
				"WebSocket connection interrupted: uuid=%s "
				"curl=%d error=%s\n",
				stream_context->session_uuid,
				(int) result,
				error_message);
		return SWITCH_TRUE;
	} else {
		stream_context->transport_terminal_state = MWS_TRANSPORT_FAILED;
		worker_set_transport_state(stream_context, MWS_TRANSPORT_FAILED);
		if (!stream_context->normal_close_requested &&
				stream_context->reconnect_attempt_limit > 0 &&
				stream_context->consecutive_reconnect_attempts >=
						(uint32_t) stream_context->reconnect_attempt_limit) {
			atomic_fetch_add_explicit(
					&mws_globals.reconnect_exhausted_count,
					1,
					memory_order_relaxed);
		}
		switch_log_printf(
				SWITCH_CHANNEL_LOG,
				SWITCH_LOG_ERROR,
				"WebSocket connection failed: uuid=%s "
				"curl=%d error=%s\n",
				stream_context->session_uuid,
				(int) result,
				error_message);
	}
	if (!stream_context->worker_removal_requested) {
		worker_request_automatic_stream_cleanup(
				stream_context,
				error_message);
	}

	return SWITCH_TRUE;
}

static void worker_start_due_reconnects(
		CURLM *multi,
		mws_stream_t *worker_streams,
		switch_time_t now)
{
	mws_stream_t *stream_context;

	for (stream_context = worker_streams; stream_context;
			stream_context = stream_context->worker_next) {
		if (stream_context->transport_state != MWS_TRANSPORT_RECONNECTING ||
				!stream_context->next_reconnect_at ||
				now < stream_context->next_reconnect_at) {
			continue;
		}
		if (atomic_load_explicit(
				&stream_context->shutdown_requested,
				memory_order_acquire)) {
			continue;
		}

		switch_mutex_lock(mws_globals.worker_mutex);
		stream_context->next_reconnect_at = 0;
		switch_mutex_unlock(mws_globals.worker_mutex);

		worker_discard_captured_audio(stream_context);
		worker_reset_connection_attempt(stream_context);
		worker_start_transport(multi, stream_context);
	}
}

static switch_bool_t worker_has_upload_data(
		mws_stream_t *stream_context)
{
	if (stream_context->active_upload_frame_kind != MWS_UPLOAD_FRAME_NONE) {
		return SWITCH_TRUE;
	}
	if (stream_context->normal_close_requested) {
		return stream_context->close_frame_sent ? SWITCH_FALSE : SWITCH_TRUE;
	}
	if (!stream_context->start_message_sent) {
		return SWITCH_TRUE;
	}
	if (mws_ws_keepalive_ping_queued(&stream_context->keepalive)) {
		return SWITCH_TRUE;
	}
	if (atomic_load_explicit(
				&stream_context->api_command_result_ready,
				memory_order_acquire) ||
			(stream_context->text_response_count &&
			 !atomic_load_explicit(
					&stream_context->api_command_active,
					memory_order_acquire)) ||
			worker_has_outbound_message(stream_context)) {
		return SWITCH_TRUE;
	}

	if (!stream_context->captured_audio_resampler_initialized ||
			!stream_context->captured_audio_buffer_initialized) {
		return SWITCH_FALSE;
	}
	if (mws_captured_audio_resampler_has_pending_output(
			&stream_context->captured_audio_resampler)) {
		return SWITCH_TRUE;
	}
	return mws_captured_audio_buffer_has_data(
			&stream_context->captured_audio_buffer);
}

static switch_bool_t worker_resume_stream(
		CURLM *multi,
		mws_stream_t *stream_context,
		switch_bool_t *resumed_out)
{
	CURLcode result;
	bool upload_paused;
	switch_bool_t resume_upload;

	if (resumed_out) {
		*resumed_out = SWITCH_FALSE;
	}
	if (stream_context->transport_state != MWS_TRANSPORT_OPEN ||
			!stream_context->easy) {
		return SWITCH_TRUE;
	}

	upload_paused = atomic_load_explicit(
			&stream_context->upload_paused,
			memory_order_acquire);
	resume_upload = upload_paused &&
			!stream_context->upload_retry_backoff &&
			worker_has_upload_data(stream_context);
	if (!resume_upload) {
		return SWITCH_TRUE;
	}

	atomic_store_explicit(
			&stream_context->upload_paused,
			false,
			memory_order_release);
	result = curl_easy_pause(stream_context->easy, CURLPAUSE_CONT);
	if (result == CURLE_OK) {
		if (resumed_out) {
			*resumed_out = SWITCH_TRUE;
		}
		return SWITCH_TRUE;
	}

	return worker_finish_transport(multi, stream_context, result);
}

static switch_bool_t worker_process_keepalives(
		CURLM *multi,
		mws_stream_t *worker_streams,
		switch_time_t now_us)
{
	mws_stream_t *stream_context;
	int64_t now = (int64_t) now_us;

	for (stream_context = worker_streams; stream_context;
			stream_context = stream_context->worker_next) {
		mws_ws_keepalive_action_t action;

		if (stream_context->transport_state != MWS_TRANSPORT_OPEN ||
				!stream_context->easy ||
				stream_context->normal_close_requested) {
			continue;
		}

		action = mws_ws_keepalive_poll(&stream_context->keepalive, now);
		if (action == MWS_WS_KEEPALIVE_TIMED_OUT) {
			switch_copy_string(
					stream_context->curl_error,
					"WebSocket ping timed out",
					sizeof(stream_context->curl_error));
			if (!worker_finish_transport(
					multi,
					stream_context,
					CURLE_OPERATION_TIMEDOUT)) {
				return SWITCH_FALSE;
			}
		}
	}

	return SWITCH_TRUE;
}

static switch_bool_t worker_collect_transport_results(CURLM *multi)
{
	CURLMsg *message;
	int messages_remaining;

	while ((message = curl_multi_info_read(
				multi,
				&messages_remaining)) != NULL) {
		mws_stream_t *stream_context = NULL;

		if (message->msg != CURLMSG_DONE || !message->easy_handle) {
			continue;
		}

		if (curl_easy_getinfo(
					message->easy_handle,
					CURLINFO_PRIVATE,
					&stream_context) != CURLE_OK ||
				!stream_context ||
				stream_context->easy != message->easy_handle) {
			CURLMcode result = curl_multi_remove_handle(
					multi,
					message->easy_handle);

			if (result != CURLM_OK) {
				switch_log_printf(
						SWITCH_CHANNEL_LOG,
						SWITCH_LOG_CRIT,
						"Could not remove unrecognized WebSocket "
						"easy handle: %s\n",
						curl_multi_strerror(result));
				return SWITCH_FALSE;
			}
			curl_easy_cleanup(message->easy_handle);
			continue;
		}

		if (!worker_finish_transport(
				multi,
				stream_context,
				message->data.result)) {
			return SWITCH_FALSE;
		}
	}

	return SWITCH_TRUE;
}

static switch_bool_t worker_drive_transports(
		CURLM *multi,
		mws_stream_t *worker_streams)
{
	CURLMcode result;
	int running_handles;

	result = curl_multi_perform(multi, &running_handles);
	if (result != CURLM_OK) {
		mws_stream_t *stream_context;

		switch_log_printf(
				SWITCH_CHANNEL_LOG,
				SWITCH_LOG_ERROR,
				"WebSocket multi transfer failed: %s\n",
				curl_multi_strerror(result));

		for (stream_context = worker_streams; stream_context;
				stream_context = stream_context->worker_next) {
			if (!stream_context->easy) {
				continue;
			}

			stream_context->multi_result = result;
			stream_context->transport_terminal_state = MWS_TRANSPORT_FAILED;
			worker_set_transport_state(
					stream_context,
					MWS_TRANSPORT_FAILED);
			worker_request_automatic_stream_cleanup(
					stream_context,
					curl_multi_strerror(result));
		}
		return SWITCH_FALSE;
	}

	if (!worker_collect_transport_results(multi)) {
		mws_stream_t *stream_context;

		for (stream_context = worker_streams; stream_context;
				stream_context = stream_context->worker_next) {
			if (!stream_context->easy) {
				continue;
			}

			stream_context->transport_terminal_state = MWS_TRANSPORT_FAILED;
			worker_set_transport_state(
					stream_context,
					MWS_TRANSPORT_FAILED);
			worker_request_automatic_stream_cleanup(
					stream_context,
					"WebSocket transport result collection failed");
		}
		return SWITCH_FALSE;
	}

	return SWITCH_TRUE;
}

static void worker_add_stream(
		CURLM *multi,
		mws_stream_t **worker_streams,
		mws_stream_t *stream_context)
{
	mws_stream_t *current;

	for (current = *worker_streams; current; current = current->worker_next) {
		if (current == stream_context) {
			worker_acknowledge_add(stream_context);
			return;
		}
	}

	stream_context->worker_next = *worker_streams;
	*worker_streams = stream_context;
	worker_reset_connection_attempt(stream_context);
	worker_start_transport(multi, stream_context);
	worker_acknowledge_add(stream_context);
}

static switch_bool_t worker_finish_stream_removal(
		CURLM *multi,
		mws_stream_t **stream_link,
		mws_stream_t *stream_context,
		switch_bool_t normal_close_timed_out)
{
	const char *error_message;

	worker_reset_pcm_state(stream_context);
	worker_complete_pending_clear_notification(
			stream_context,
			stream_context->pending_clear_source_discarded_samples);
	if (worker_cleanup_easy(multi, stream_context) != CURLM_OK) {
		return SWITCH_FALSE;
	}

	if (stream_context->transport_terminal_state != MWS_TRANSPORT_FAILED) {
		stream_context->transport_terminal_state = MWS_TRANSPORT_CLOSED;
	}
	worker_set_transport_state(
			stream_context,
			MWS_TRANSPORT_CLOSED);

	if (normal_close_timed_out) {
		error_message = "WebSocket close handshake timed out";
		switch_log_printf(
				SWITCH_CHANNEL_LOG,
				SWITCH_LOG_WARNING,
				"WebSocket close handshake timed out; "
				"closing transport: uuid=%s\n",
				stream_context->session_uuid);
	} else {
		error_message = stream_context->curl_error[0] ?
				stream_context->curl_error :
				curl_easy_strerror(stream_context->curl_result);
	}
	mws_worker_report_terminal_result(stream_context, error_message);

	*stream_link = stream_context->worker_next;
	stream_context->worker_next = NULL;

	worker_acknowledge_remove(stream_context);

	return SWITCH_TRUE;
}

static switch_bool_t worker_begin_stream_removal(
		CURLM *multi,
		mws_stream_t **worker_streams,
		mws_stream_t *stream_context)
{
	mws_stream_t **current;

	for (current = worker_streams; *current;
			current = &(*current)->worker_next) {
		if (*current != stream_context) {
			continue;
		}

		if (stream_context->worker_removal_requested) {
			return SWITCH_TRUE;
		}
		stream_context->worker_removal_requested = SWITCH_TRUE;

		if (stream_context->easy &&
				stream_context->transport_state == MWS_TRANSPORT_OPEN) {
			if (!stream_context->normal_close_requested) {
				stream_context->close_frame_payload[0] =
						(uint8_t) (MWS_WEBSOCKET_NORMAL_CLOSE_CODE >> 8);
				stream_context->close_frame_payload[1] =
						(uint8_t) MWS_WEBSOCKET_NORMAL_CLOSE_CODE;
				stream_context->close_frame_payload_length_bytes = 2;
				stream_context->normal_close_requested = SWITCH_TRUE;
				stream_context->normal_close_deadline =
						switch_mono_micro_time_now() +
						MWS_CLOSE_HANDSHAKE_TIMEOUT_US;
				switch_log_printf(
						SWITCH_CHANNEL_LOG,
						SWITCH_LOG_DEBUG,
						"WebSocket normal close requested: uuid=%s\n",
						stream_context->session_uuid);
			}
			return SWITCH_TRUE;
		}

		return worker_finish_stream_removal(
				multi,
				current,
				stream_context,
				SWITCH_FALSE);
	}

	worker_acknowledge_remove(stream_context);
	return SWITCH_TRUE;
}

static switch_bool_t worker_finish_pending_stream_removals(
		CURLM *multi,
		mws_stream_t **worker_streams)
{
	mws_stream_t **current = worker_streams;
	switch_time_t now = switch_mono_micro_time_now();

	while (*current) {
		mws_stream_t *stream_context = *current;
		switch_bool_t normal_close_timed_out;

		if (!stream_context->worker_removal_requested) {
			current = &stream_context->worker_next;
			continue;
		}

		normal_close_timed_out = stream_context->easy &&
				now >= stream_context->normal_close_deadline;
		if (stream_context->easy && !normal_close_timed_out) {
			current = &stream_context->worker_next;
			continue;
		}

		if (!worker_finish_stream_removal(
				multi,
				current,
				stream_context,
				normal_close_timed_out)) {
			return SWITCH_FALSE;
		}
	}

	return SWITCH_TRUE;
}

static switch_bool_t worker_expire_peer_close_handshakes(
		CURLM *multi,
		mws_stream_t *worker_streams,
		switch_time_t now)
{
	mws_stream_t *stream_context;

	for (stream_context = worker_streams; stream_context;
			stream_context = stream_context->worker_next) {
		if (!stream_context->normal_close_requested ||
				stream_context->worker_removal_requested ||
				!stream_context->easy ||
				now < stream_context->normal_close_deadline) {
			continue;
		}

		switch_log_printf(
				SWITCH_CHANNEL_LOG,
				SWITCH_LOG_WARNING,
				"WebSocket peer close handshake timed out; "
				"closing transport: uuid=%s\n",
				stream_context->session_uuid);
		worker_reset_pcm_state(stream_context);
		if (worker_cleanup_easy(multi, stream_context) != CURLM_OK) {
			return SWITCH_FALSE;
		}
		stream_context->transport_terminal_state = MWS_TRANSPORT_CLOSED;
		worker_set_transport_state(
				stream_context,
				MWS_TRANSPORT_CLOSED);
		worker_request_automatic_stream_cleanup(
				stream_context,
				"WebSocket peer close handshake timed out");
	}

	return SWITCH_TRUE;
}

static void worker_complete_clear_command(mws_stream_t *stream_context)
{
	worker_request_clear_websocket_audio(stream_context, SWITCH_TRUE);
}

static void worker_fire_due_statistics_events(
		mws_stream_t *worker_streams,
		switch_time_t now)
{
	mws_stream_t *stream_context;

	for (stream_context = worker_streams; stream_context;
			stream_context = stream_context->worker_next) {
		if (stream_context->statistics_interval_ms <= 0 ||
				stream_context->transport_state != MWS_TRANSPORT_OPEN ||
				!stream_context->next_statistics_event_at ||
				now < stream_context->next_statistics_event_at) {
			continue;
		}

		stream_context->next_statistics_event_at = now +
				(switch_time_t) stream_context->statistics_interval_ms * 1000;
		mws_worker_fire_statistics_event(stream_context);
	}
}

static void worker_drain_commands(
		mws_transport_worker_t *worker,
		CURLM *multi,
		mws_stream_t **worker_streams,
		switch_bool_t *running,
		switch_bool_t *cleanup_streams)
{
	for (;;) {
		mws_worker_command_t *command = NULL;
		void *queue_data = NULL;
		switch_status_t status = switch_queue_trypop(
				worker->commands,
				&queue_data);

		if (status == SWITCH_STATUS_TERM) {
			*running = SWITCH_FALSE;
			return;
		}
		if (status != SWITCH_STATUS_SUCCESS || !queue_data) {
			if (atomic_load_explicit(
					&worker->queue_terminated,
					memory_order_acquire)) {
				*running = SWITCH_FALSE;
			}
			return;
		}

		atomic_fetch_sub_explicit(
				&worker->queued_command_count,
				1,
				memory_order_acq_rel);
		command = (mws_worker_command_t *) queue_data;
		release_regular_worker_command_slot(worker, command);

		switch (command->type) {
		case MWS_WORKER_COMMAND_ADD:
			worker_add_stream(
					multi,
					worker_streams,
					command->stream_context);
			break;
		case MWS_WORKER_COMMAND_REMOVE:
			if (!worker_begin_stream_removal(
					multi,
					worker_streams,
					command->stream_context)) {
				*cleanup_streams = SWITCH_TRUE;
				*running = SWITCH_FALSE;
				return;
			}
			break;
		case MWS_WORKER_COMMAND_CLEAR:
			worker_complete_clear_command(command->stream_context);
			break;
		case MWS_WORKER_COMMAND_STOP:
			*running = SWITCH_FALSE;
			return;
		default:
			break;
		}
	}
}

static switch_bool_t worker_has_immediate_work(
		mws_transport_worker_t *worker,
		mws_stream_t *worker_streams)
{
	mws_stream_t *stream_context;

	if (atomic_load_explicit(
				&worker->queued_command_count,
				memory_order_seq_cst) > 0 ||
			atomic_load_explicit(
				&worker->queue_terminated,
				memory_order_seq_cst)) {
		return SWITCH_TRUE;
	}

	for (stream_context = worker_streams; stream_context;
			stream_context = stream_context->worker_next) {
		if (stream_context->playback_buffers_initialized &&
				stream_context->playback_maintenance_pending &&
				!mws_playback_audio_buffer_consumer_is_active(
						&stream_context->playback_audio_buffer)) {
			return SWITCH_TRUE;
		}
		if (stream_context->playback_buffers_initialized &&
				atomic_load_explicit(
				&stream_context->playback_format_generation,
				memory_order_acquire) !=
				stream_context->applied_playback_format_generation) {
			return SWITCH_TRUE;
		}
		if (stream_context->transport_state != MWS_TRANSPORT_OPEN ||
				!stream_context->easy) {
			continue;
		}
		if (atomic_load_explicit(
				&stream_context->upload_paused,
				memory_order_acquire) &&
				!stream_context->upload_retry_backoff &&
				worker_has_upload_data(stream_context)) {
			return SWITCH_TRUE;
		}
		if (stream_context->playback_buffers_initialized &&
				atomic_load_explicit(
					&stream_context->playback_mark_output_consumed,
					memory_order_acquire) >=
				atomic_load_explicit(
					&stream_context->next_mark_playback_offset,
					memory_order_acquire)) {
			return SWITCH_TRUE;
		}
		if (stream_context->playback_buffers_initialized &&
				stream_context->playback_source_stalled_on_target &&
				mws_playback_audio_buffer_queued_bytes(
						&stream_context->playback_audio_buffer) <
				stream_context->playback_source_target_bytes) {
			return SWITCH_TRUE;
		}
	}

	return SWITCH_FALSE;
}

static int worker_compute_poll_timeout_ms(
		mws_stream_t *worker_streams,
		switch_time_t now)
{
	mws_stream_t *stream_context;
	int64_t earliest_deadline_us = 0;
	int max_timeout_ms = MWS_WORKER_MAX_POLL_TIMEOUT_MS;

	for (stream_context = worker_streams; stream_context;
			stream_context = stream_context->worker_next) {
		if (stream_context->playback_maintenance_pending &&
				max_timeout_ms > (int) (MWS_WORKER_MAINTENANCE_POLL_INTERVAL_US / 1000)) {
			max_timeout_ms = (int) (MWS_WORKER_MAINTENANCE_POLL_INTERVAL_US / 1000);
		}
		if (stream_context->upload_retry_backoff &&
				max_timeout_ms > MWS_WORKER_UPLOAD_RETRY_TIMEOUT_MS) {
			max_timeout_ms = MWS_WORKER_UPLOAD_RETRY_TIMEOUT_MS;
		}
		if (stream_context->transport_state == MWS_TRANSPORT_RECONNECTING &&
				stream_context->next_reconnect_at > 0) {
			mws_deadline_add(
					&earliest_deadline_us,
					(int64_t) stream_context->next_reconnect_at);
		}
		if (stream_context->easy &&
				stream_context->normal_close_requested &&
				stream_context->normal_close_deadline > 0) {
			mws_deadline_add(
					&earliest_deadline_us,
					(int64_t) stream_context->normal_close_deadline);
		}
		if (stream_context->transport_state == MWS_TRANSPORT_OPEN &&
				!stream_context->normal_close_requested) {
			mws_deadline_add(
					&earliest_deadline_us,
					mws_ws_keepalive_next_deadline_us(
							&stream_context->keepalive));
		}
		if (stream_context->transport_state == MWS_TRANSPORT_OPEN &&
				stream_context->statistics_interval_ms > 0 &&
				stream_context->next_statistics_event_at > 0) {
			mws_deadline_add(
					&earliest_deadline_us,
					(int64_t) stream_context->next_statistics_event_at);
		}
		if (stream_context->playback_buffers_initialized &&
				stream_context->transport_state == MWS_TRANSPORT_OPEN &&
				stream_context->playback_flush_idle_ms > 0 &&
				stream_context->last_inbound_audio_at > 0 &&
				atomic_load_explicit(
					&stream_context->playback_state,
					memory_order_acquire) == MWS_PLAYBACK_BUFFERING &&
				!atomic_load_explicit(
					&stream_context->playback_flush_requested,
					memory_order_acquire) &&
				mws_source_audio_buffer_queued_bytes(
					&stream_context->source_audio_buffer) == 0 &&
				mws_playback_audio_buffer_queued_bytes(
					&stream_context->playback_audio_buffer) > 0) {
			mws_deadline_add(
					&earliest_deadline_us,
					(int64_t) (stream_context->last_inbound_audio_at +
					(switch_time_t) stream_context->playback_flush_idle_ms *
							1000));
		}
	}

	return mws_deadline_to_timeout_ms(
			(int64_t) now,
			earliest_deadline_us,
			max_timeout_ms);
}

static void *SWITCH_THREAD_FUNC websocket_stream_worker(
		switch_thread_t *thread,
		void *data)
{
	mws_transport_worker_t *worker = (mws_transport_worker_t *) data;
	CURLM *multi = worker->multi;
	mws_stream_t *worker_streams = NULL;
	switch_bool_t running = SWITCH_TRUE;
	switch_bool_t cleanup_streams = SWITCH_FALSE;

	(void) thread;

	while (running) {
		mws_stream_t *stream_context;
		switch_bool_t resumed_any;
		switch_time_t now;
		int timeout_ms;
		CURLMcode poll_result;

		worker_drain_commands(
				worker,
				multi,
				&worker_streams,
				&running,
				&cleanup_streams);
		if (!running) {
			break;
		}

		now = switch_mono_micro_time_now();

		for (stream_context = worker_streams; stream_context;
				stream_context = stream_context->worker_next) {
			switch_status_t format_status;

			stream_context->upload_retry_backoff = SWITCH_FALSE;
			format_status =
					worker_apply_pending_playback_format(stream_context);
			if (format_status != SWITCH_STATUS_SUCCESS &&
					format_status != SWITCH_STATUS_BREAK) {
				atomic_fetch_add_explicit(
						&stream_context->playback_invalid_frame_count,
						1,
						memory_order_relaxed);
			}
		}

		worker_start_due_reconnects(multi, worker_streams, now);

		for (stream_context = worker_streams; stream_context;
				stream_context = stream_context->worker_next) {
			if (worker_process_playback_source(
						stream_context,
						now,
						SWITCH_TRUE) != SWITCH_STATUS_SUCCESS &&
					!worker_finish_transport(
						multi,
						stream_context,
						CURLE_WRITE_ERROR)) {
				cleanup_streams = SWITCH_TRUE;
				running = SWITCH_FALSE;
				break;
			}
			worker_process_playback_marks_and_flush(stream_context, now);
		}
		if (!running) {
			break;
		}

		if (!worker_process_keepalives(multi, worker_streams, now)) {
			cleanup_streams = SWITCH_TRUE;
			running = SWITCH_FALSE;
			break;
		}

		for (stream_context = worker_streams; stream_context;
				stream_context = stream_context->worker_next) {
			if (!worker_resume_stream(multi, stream_context, NULL)) {
				cleanup_streams = SWITCH_TRUE;
				running = SWITCH_FALSE;
				break;
			}
		}
		if (!running) {
			break;
		}

		if (!worker_drive_transports(multi, worker_streams)) {
			cleanup_streams = SWITCH_TRUE;
			running = SWITCH_FALSE;
			break;
		}

		now = switch_mono_micro_time_now();

		for (stream_context = worker_streams; stream_context;
				stream_context = stream_context->worker_next) {
			if (worker_process_playback_source(
						stream_context,
						now,
						SWITCH_FALSE) != SWITCH_STATUS_SUCCESS &&
					!worker_finish_transport(
						multi,
						stream_context,
						CURLE_WRITE_ERROR)) {
				cleanup_streams = SWITCH_TRUE;
				running = SWITCH_FALSE;
				break;
			}
			worker_process_playback_marks_and_flush(stream_context, now);
		}
		if (!running) {
			break;
		}

		resumed_any = SWITCH_FALSE;
		for (stream_context = worker_streams; stream_context;
				stream_context = stream_context->worker_next) {
			switch_bool_t did_resume = SWITCH_FALSE;

			if (!worker_resume_stream(multi, stream_context, &did_resume)) {
				cleanup_streams = SWITCH_TRUE;
				running = SWITCH_FALSE;
				break;
			}
			if (did_resume) {
				resumed_any = SWITCH_TRUE;
			}
		}
		if (!running) {
			break;
		}

		if (resumed_any) {
			if (!worker_drive_transports(multi, worker_streams)) {
				cleanup_streams = SWITCH_TRUE;
				running = SWITCH_FALSE;
				break;
			}
			now = switch_mono_micro_time_now();
			for (stream_context = worker_streams; stream_context;
					stream_context = stream_context->worker_next) {
				if (worker_process_playback_source(
							stream_context,
							now,
							SWITCH_FALSE) != SWITCH_STATUS_SUCCESS &&
						!worker_finish_transport(
							multi,
							stream_context,
							CURLE_WRITE_ERROR)) {
					cleanup_streams = SWITCH_TRUE;
					running = SWITCH_FALSE;
					break;
				}
				worker_process_playback_marks_and_flush(stream_context, now);
			}
			if (!running) {
				break;
			}
		}

		worker_fire_due_statistics_events(worker_streams, now);

		if (!worker_expire_peer_close_handshakes(multi, worker_streams, now)) {
			cleanup_streams = SWITCH_TRUE;
			running = SWITCH_FALSE;
			break;
		}

		if (!worker_finish_pending_stream_removals(multi, &worker_streams)) {
			cleanup_streams = SWITCH_TRUE;
			running = SWITCH_FALSE;
			break;
		}

		atomic_store_explicit(
				&worker->wakeup_pending,
				false,
				memory_order_seq_cst);
		if (worker_has_immediate_work(worker, worker_streams)) {
			continue;
		}

		timeout_ms = worker_compute_poll_timeout_ms(worker_streams, now);
		poll_result = curl_multi_poll(multi, NULL, 0, timeout_ms, NULL);
		if (poll_result != CURLM_OK) {
			switch_log_printf(
					SWITCH_CHANNEL_LOG,
					SWITCH_LOG_ERROR,
					"WebSocket multi poll failed: %s\n",
					curl_multi_strerror(poll_result));
			for (stream_context = worker_streams; stream_context;
					stream_context = stream_context->worker_next) {
				if (!stream_context->easy) {
					continue;
				}
				stream_context->multi_result = poll_result;
				stream_context->transport_terminal_state = MWS_TRANSPORT_FAILED;
				worker_set_transport_state(
						stream_context,
						MWS_TRANSPORT_FAILED);
				worker_request_automatic_stream_cleanup(
						stream_context,
						curl_multi_strerror(poll_result));
			}
			cleanup_streams = SWITCH_TRUE;
			running = SWITCH_FALSE;
			break;
		}
	}

	switch_mutex_lock(worker->mutex);
	if (worker->cleanup_streams_on_stop) {
		cleanup_streams = SWITCH_TRUE;
	}
	worker->stopping = SWITCH_TRUE;
	switch_mutex_unlock(worker->mutex);

	{
		mws_stream_t *stream_context;

		for (stream_context = worker_streams; stream_context;
				stream_context = stream_context->worker_next) {
			if (cleanup_streams) {
				stream_context->transport_terminal_state =
						MWS_TRANSPORT_FAILED;
				worker_set_transport_state(
						stream_context,
						MWS_TRANSPORT_FAILED);
				worker_request_automatic_stream_cleanup(
						stream_context,
						"WebSocket transport worker stopped unexpectedly");
			}
			worker_reset_pcm_state(stream_context);
			(void) worker_cleanup_easy(multi, stream_context);
		}
	}

	switch_mutex_lock(worker->wakeup_mutex);
	worker->wakeup_multi = NULL;
	switch_mutex_unlock(worker->wakeup_mutex);

	curl_multi_cleanup(multi);
	worker->multi = NULL;

	while (worker_streams) {
		mws_stream_t *stream_context = worker_streams;

		worker_reset_pcm_state(stream_context);
		worker_complete_pending_clear_notification(
				stream_context,
				stream_context->pending_clear_source_discarded_samples);
		if (stream_context->easy) {
			stream_context->easy_added = SWITCH_FALSE;
			curl_easy_cleanup(stream_context->easy);
			stream_context->easy = NULL;
			curl_slist_free_all(stream_context->curl_request_headers);
			stream_context->curl_request_headers = NULL;
			atomic_store_explicit(
					&stream_context->upload_paused,
					false,
					memory_order_release);
			stream_context->upload_retry_backoff = SWITCH_FALSE;
		}
		if (!cleanup_streams &&
				stream_context->transport_terminal_state == MWS_TRANSPORT_NEW) {
			stream_context->transport_terminal_state = MWS_TRANSPORT_CLOSED;
		}
		worker_set_transport_state(
				stream_context,
				MWS_TRANSPORT_CLOSED);
		worker_streams = stream_context->worker_next;
		stream_context->worker_next = NULL;
		worker_acknowledge_remove(stream_context);
	}

	switch_mutex_lock(worker->mutex);
	worker->running = SWITCH_FALSE;
	worker->stopping = SWITCH_TRUE;
	switch_mutex_unlock(worker->mutex);

	return NULL;
}

static switch_status_t start_transport_worker(
		mws_transport_worker_t *worker,
		uint32_t index,
		switch_memory_pool_t *pool)
{
	CURLM *multi;
	switch_threadattr_t *thread_attributes;
	switch_status_t status;

	if (switch_mutex_init(
				&worker->mutex,
				SWITCH_MUTEX_UNNESTED,
				pool) != SWITCH_STATUS_SUCCESS) {
		return SWITCH_STATUS_FALSE;
	}

	if (switch_mutex_init(
				&worker->shutdown_mutex,
				SWITCH_MUTEX_UNNESTED,
				pool) != SWITCH_STATUS_SUCCESS) {
		return SWITCH_STATUS_FALSE;
	}

	if (switch_mutex_init(
				&worker->wakeup_mutex,
				SWITCH_MUTEX_UNNESTED,
				pool) != SWITCH_STATUS_SUCCESS) {
		return SWITCH_STATUS_FALSE;
	}

	if (switch_queue_create(
				&worker->commands,
				MWS_WORKER_COMMAND_QUEUE_CAPACITY,
				pool) != SWITCH_STATUS_SUCCESS) {
		return SWITCH_STATUS_FALSE;
	}

	if (switch_threadattr_create(&thread_attributes, pool) !=
			SWITCH_STATUS_SUCCESS) {
		return SWITCH_STATUS_FALSE;
	}

	multi = curl_multi_init();
	if (!multi) {
		return SWITCH_STATUS_FALSE;
	}

	switch_threadattr_detach_set(thread_attributes, 0);
	switch_threadattr_stacksize_set(
			thread_attributes,
			SWITCH_THREAD_STACKSIZE);

	worker->multi = multi;
	switch_mutex_lock(worker->wakeup_mutex);
	worker->wakeup_multi = multi;
	switch_mutex_unlock(worker->wakeup_mutex);
	atomic_init(&worker->wakeup_pending, false);
	atomic_init(&worker->queued_command_count, 0);
	atomic_init(&worker->queue_terminated, false);
	worker->index = index;
	worker->stop_command.type = MWS_WORKER_COMMAND_STOP;
	worker->stop_command.stream_context = NULL;
	switch_mutex_lock(worker->mutex);
	worker->running = SWITCH_TRUE;
	worker->stopping = SWITCH_FALSE;
	worker->stop_queued = SWITCH_FALSE;
	worker->cleanup_streams_on_stop = SWITCH_FALSE;
	worker->regular_commands_queued = 0;
	worker->assigned_streams = 0;
	switch_mutex_unlock(worker->mutex);

	status = switch_thread_create(
			&worker->thread,
			thread_attributes,
			websocket_stream_worker,
			worker,
			pool);

	if (status != SWITCH_STATUS_SUCCESS) {
		switch_mutex_lock(worker->wakeup_mutex);
		worker->wakeup_multi = NULL;
		switch_mutex_unlock(worker->wakeup_mutex);
		curl_multi_cleanup(multi);
		worker->multi = NULL;
		switch_mutex_lock(worker->mutex);
		worker->running = SWITCH_FALSE;
		worker->stopping = SWITCH_TRUE;
		worker->thread = NULL;
		switch_mutex_unlock(worker->mutex);
	}

	return status;
}

static uint32_t configured_transport_worker_count(void)
{
	uint32_t cpu_count;
	uint32_t worker_count;

	if (mws_globals.config.configured_transport_workers > 0) {
		return (uint32_t) mws_globals.config.configured_transport_workers;
	}

	cpu_count = switch_core_cpu_count();
	worker_count = cpu_count / 2U;
	if (!worker_count) {
		worker_count = 1;
	}
	if (worker_count > MWS_AUTOMATIC_MAXIMUM_TRANSPORT_WORKERS) {
		worker_count = MWS_AUTOMATIC_MAXIMUM_TRANSPORT_WORKERS;
	}

	return worker_count;
}

switch_status_t mws_start_transport_workers(switch_memory_pool_t *pool)
{
	uint32_t worker_count = configured_transport_worker_count();
	uint32_t index;

	if (switch_mutex_init(
				&mws_globals.worker_mutex,
				SWITCH_MUTEX_UNNESTED,
				pool) != SWITCH_STATUS_SUCCESS ||
			switch_mutex_init(
				&mws_globals.transport_assignment_mutex,
				SWITCH_MUTEX_UNNESTED,
				pool) != SWITCH_STATUS_SUCCESS) {
		return SWITCH_STATUS_FALSE;
	}

	mws_globals.transport_workers = switch_core_alloc(
			pool,
			sizeof(*mws_globals.transport_workers) * worker_count);
	if (!mws_globals.transport_workers) {
		return SWITCH_STATUS_MEMERR;
	}
	mws_globals.transport_worker_count = worker_count;
	mws_globals.next_transport_worker = 0;
	mws_globals.transport_workers_stopping = SWITCH_FALSE;

	switch_mutex_lock(mws_globals.worker_mutex);
	mws_globals.connecting_streams = 0;
	mws_globals.open_streams = 0;
	mws_globals.reconnecting_streams = 0;
	mws_globals.failed_streams = 0;
	switch_mutex_unlock(mws_globals.worker_mutex);

	for (index = 0; index < worker_count; index++) {
		if (start_transport_worker(
				&mws_globals.transport_workers[index],
				index,
				pool) != SWITCH_STATUS_SUCCESS) {
			uint32_t started;

			switch_mutex_lock(mws_globals.transport_assignment_mutex);
			mws_globals.transport_workers_stopping = SWITCH_TRUE;
			switch_mutex_unlock(mws_globals.transport_assignment_mutex);
			for (started = 0; started < index; started++) {
				stop_transport_worker_for_lifetime_safety(
						&mws_globals.transport_workers[started],
						SWITCH_FALSE);
			}
			return SWITCH_STATUS_FALSE;
		}
	}

	return SWITCH_STATUS_SUCCESS;
}

switch_status_t mws_start_stream_worker(mws_stream_t *stream_context)
{
	mws_transport_worker_t *worker = reserve_transport_worker();
	switch_status_t status;

	if (!worker) {
		return SWITCH_STATUS_FALSE;
	}

	switch_mutex_lock(stream_context->worker_state_mutex);
	if (atomic_load_explicit(
			&stream_context->shutdown_requested,
			memory_order_acquire)) {
		switch_mutex_unlock(stream_context->worker_state_mutex);
		release_transport_worker_reservation(worker);
		return SWITCH_STATUS_FALSE;
	}
	stream_context->worker_add_queued = SWITCH_TRUE;
	stream_context->worker_remove_queued = SWITCH_FALSE;
	stream_context->worker_attached = SWITCH_FALSE;
	stream_context->worker_removed = SWITCH_FALSE;
	stream_context->transport_worker = worker;
	stream_context->worker_assignment_counted = SWITCH_TRUE;
	switch_mutex_unlock(stream_context->worker_state_mutex);

	status = push_worker_command(worker, &stream_context->worker_add_command);
	if (status != SWITCH_STATUS_SUCCESS) {
		switch_mutex_lock(stream_context->worker_state_mutex);
		stream_context->worker_add_queued = SWITCH_FALSE;
		stream_context->worker_assignment_counted = SWITCH_FALSE;
		switch_mutex_unlock(stream_context->worker_state_mutex);
		release_transport_worker_reservation(worker);
		return status;
	}

	switch_mutex_lock(stream_context->worker_state_mutex);
	while (!stream_context->worker_attached &&
			!stream_context->worker_removed &&
			!atomic_load_explicit(
					&stream_context->shutdown_requested,
					memory_order_acquire)) {
		switch_thread_cond_timedwait(
				stream_context->worker_state_condition,
				stream_context->worker_state_mutex,
				MWS_WORKER_ACK_POLL_INTERVAL_US);
		if (stream_context->worker_attached ||
				stream_context->worker_removed ||
				atomic_load_explicit(
						&stream_context->shutdown_requested,
						memory_order_acquire)) {
			continue;
		}
		if (!transport_worker_is_running(worker)) {
			switch_bool_t release_assignment;

			stream_context->worker_add_queued = SWITCH_FALSE;
			stream_context->worker_removed = SWITCH_TRUE;
			release_assignment =
					worker_claim_assignment_locked(stream_context);
			switch_mutex_unlock(stream_context->worker_state_mutex);
			if (release_assignment) {
				release_transport_worker_reservation(worker);
			}
			return SWITCH_STATUS_FALSE;
		}
	}
	if (stream_context->worker_removed ||
			atomic_load_explicit(
					&stream_context->shutdown_requested,
					memory_order_acquire)) {
		switch_mutex_unlock(stream_context->worker_state_mutex);
		return SWITCH_STATUS_FALSE;
	}
	switch_mutex_unlock(stream_context->worker_state_mutex);

	return SWITCH_STATUS_SUCCESS;
}

switch_status_t mws_request_stream_worker_stop(
		mws_stream_t *stream_context)
{
	mws_transport_worker_t *worker = stream_context->transport_worker;
	switch_status_t status;

	switch_mutex_lock(stream_context->api_command_mutex);
	stream_context->api_command_generation++;
	atomic_store_explicit(
			&stream_context->api_command_active,
			false,
			memory_order_release);
	switch_mutex_unlock(stream_context->api_command_mutex);

	switch_mutex_lock(stream_context->worker_state_mutex);
	if (!stream_context->worker_add_queued ||
			stream_context->worker_removed ||
			stream_context->worker_remove_queued) {
		switch_mutex_unlock(stream_context->worker_state_mutex);
		return SWITCH_STATUS_SUCCESS;
	}
	stream_context->worker_remove_queued = SWITCH_TRUE;
	switch_mutex_unlock(stream_context->worker_state_mutex);

	if (!worker) {
		return SWITCH_STATUS_FALSE;
	}

	status = push_worker_command(worker, &stream_context->worker_remove_command);
	if (status != SWITCH_STATUS_SUCCESS) {
		switch_mutex_lock(stream_context->worker_state_mutex);
		stream_context->worker_remove_queued = SWITCH_FALSE;
		switch_thread_cond_broadcast(stream_context->worker_state_condition);
		switch_mutex_unlock(stream_context->worker_state_mutex);

		stop_transport_worker_for_lifetime_safety(worker, SWITCH_TRUE);
		return SWITCH_STATUS_SUCCESS;
	}

	return SWITCH_STATUS_SUCCESS;
}

switch_status_t mws_wait_for_stream_worker_stop(
		mws_stream_t *stream_context)
{
	mws_transport_worker_t *worker = stream_context->transport_worker;
	switch_bool_t release_assignment = SWITCH_FALSE;

	switch_mutex_lock(stream_context->worker_state_mutex);
	while (!stream_context->worker_removed) {
		switch_thread_cond_timedwait(
				stream_context->worker_state_condition,
				stream_context->worker_state_mutex,
				MWS_WORKER_ACK_POLL_INTERVAL_US);
		if (!worker || !transport_worker_is_running(worker)) {
			stream_context->worker_attached = SWITCH_FALSE;
			stream_context->worker_removed = SWITCH_TRUE;
			release_assignment =
					worker_claim_assignment_locked(stream_context);
			break;
		}
	}
	switch_mutex_unlock(stream_context->worker_state_mutex);
	if (release_assignment) {
		release_transport_worker_reservation(worker);
	}

	return SWITCH_STATUS_SUCCESS;
}

switch_status_t mws_stop_stream_worker(mws_stream_t *stream_context)
{
	switch_status_t status = mws_request_stream_worker_stop(stream_context);

	if (status != SWITCH_STATUS_SUCCESS) {
		return status;
	}

	return mws_wait_for_stream_worker_stop(stream_context);
}

switch_status_t mws_clear_stream_worker(
		mws_stream_t *stream_context,
		uint64_t *discarded_sample_count)
{
	mws_transport_worker_t *worker = stream_context->transport_worker;
	switch_status_t status;

	if (!worker) {
		return SWITCH_STATUS_FALSE;
	}

	switch_mutex_lock(stream_context->worker_state_mutex);
	if (atomic_load_explicit(
			&stream_context->shutdown_requested,
			memory_order_acquire) ||
			stream_context->clear_command_queued) {
		switch_mutex_unlock(stream_context->worker_state_mutex);
		return SWITCH_STATUS_FALSE;
	}
	stream_context->clear_command_queued = SWITCH_TRUE;
	stream_context->clear_command_complete = SWITCH_FALSE;
	switch_mutex_unlock(stream_context->worker_state_mutex);

	status = push_worker_command(worker, &stream_context->worker_clear_command);
	if (status != SWITCH_STATUS_SUCCESS) {
		switch_mutex_lock(stream_context->worker_state_mutex);
		stream_context->clear_command_queued = SWITCH_FALSE;
		switch_mutex_unlock(stream_context->worker_state_mutex);
		return status;
	}

	switch_mutex_lock(stream_context->worker_state_mutex);
	while (!stream_context->clear_command_complete) {
		switch_thread_cond_timedwait(
				stream_context->worker_state_condition,
				stream_context->worker_state_mutex,
				MWS_WORKER_ACK_POLL_INTERVAL_US);
		if (stream_context->clear_command_complete) {
			break;
		}
		if (stream_context->worker_removed ||
				!transport_worker_is_running(worker)) {
			stream_context->clear_command_queued = SWITCH_FALSE;
			switch_mutex_unlock(stream_context->worker_state_mutex);
			return SWITCH_STATUS_FALSE;
		}
	}
	if (discarded_sample_count) {
		*discarded_sample_count =
				stream_context->clear_command_result_sample_count;
	}
	stream_context->clear_command_queued = SWITCH_FALSE;
	stream_context->clear_command_complete = SWITCH_FALSE;
	switch_mutex_unlock(stream_context->worker_state_mutex);

	return SWITCH_STATUS_SUCCESS;
}

static switch_status_t stop_transport_worker(mws_transport_worker_t *worker)
{
	switch_thread_t *worker_thread;
	switch_status_t thread_status = SWITCH_STATUS_SUCCESS;
	switch_status_t status;

	switch_mutex_lock(worker->shutdown_mutex);
	switch_mutex_lock(worker->mutex);
	worker_thread = worker->thread;
	if (!worker_thread) {
		switch_mutex_unlock(worker->mutex);
		switch_mutex_unlock(worker->shutdown_mutex);
		return SWITCH_STATUS_SUCCESS;
	}
	worker->stopping = SWITCH_TRUE;
	switch_mutex_unlock(worker->mutex);

	status = push_worker_command(worker, &worker->stop_command);
	if (status != SWITCH_STATUS_SUCCESS) {
		switch_queue_term(worker->commands);
		atomic_store_explicit(
				&worker->queue_terminated,
				true,
				memory_order_release);
		mws_wake_transport_worker(worker);
	}

	status = switch_thread_join(&thread_status, worker_thread);

	if (status != SWITCH_STATUS_SUCCESS) {
		switch_mutex_unlock(worker->shutdown_mutex);
		return status;
	}

	switch_mutex_lock(worker->mutex);
	worker->thread = NULL;
	worker->running = SWITCH_FALSE;
	worker->stop_queued = SWITCH_FALSE;
	switch_mutex_unlock(worker->mutex);
	switch_mutex_unlock(worker->shutdown_mutex);

	return thread_status;
}

switch_status_t mws_stop_transport_workers(void)
{
	switch_status_t result = SWITCH_STATUS_SUCCESS;
	uint32_t index;

	switch_mutex_lock(mws_globals.transport_assignment_mutex);
	mws_globals.transport_workers_stopping = SWITCH_TRUE;
	switch_mutex_unlock(mws_globals.transport_assignment_mutex);

	for (index = 0; index < mws_globals.transport_worker_count; index++) {
		mws_transport_worker_t *worker =
				&mws_globals.transport_workers[index];
		switch_status_t status = stop_transport_worker(worker);

		if (status != SWITCH_STATUS_SUCCESS &&
				result == SWITCH_STATUS_SUCCESS) {
			result = status;
		}
		if (status != SWITCH_STATUS_SUCCESS) {
			stop_transport_worker_for_lifetime_safety(
					worker,
					SWITCH_FALSE);
		}
	}

	return result;
}

static void stop_transport_worker_for_lifetime_safety(
		mws_transport_worker_t *worker,
		switch_bool_t cleanup_streams)
{
	if (cleanup_streams) {
		switch_mutex_lock(worker->mutex);
		worker->cleanup_streams_on_stop = SWITCH_TRUE;
		switch_mutex_unlock(worker->mutex);
	}

	for (;;) {
		switch_bool_t has_thread;

		switch_mutex_lock(worker->mutex);
		has_thread = worker->thread != NULL;
		switch_mutex_unlock(worker->mutex);
		if (!has_thread) {
			break;
		}

		if (stop_transport_worker(worker) != SWITCH_STATUS_SUCCESS) {
			switch_log_printf(
					SWITCH_CHANNEL_LOG,
					SWITCH_LOG_CRIT,
					"Could not join WebSocket transport worker %u; retrying\n",
					worker->index);
			switch_yield(1000);
		}
	}
}
