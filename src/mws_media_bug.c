#include "mws_internal.h"

switch_media_bug_flag_t mws_media_bug_flags(void)
{
	return SMBF_FIRST | SMBF_READ_PING | SMBF_READ_STREAM | SMBF_WRITE_STREAM |
			SMBF_STEREO | SMBF_READ_REPLACE | SMBF_WRITE_REPLACE;
}

static void fan_out_captured_audio(
		mws_channel_t *channel_context,
		switch_frame_t *frame)
{
	int16_t mono_pcm[(SWITCH_RECOMMENDED_BUFFER_SIZE / 2) / sizeof(int16_t)];
	const int16_t *stereo_pcm;
	switch_size_t sample_count;
	switch_size_t sample_index;
	mws_stream_t *stream_context;
	mws_channel_to_websocket_t channel_to_websocket;
	uint32_t capture_mode_mask;

	if (!atomic_load_explicit(
			&channel_context->active_capture_mode_mask,
			memory_order_acquire)) {
		return;
	}

	if (!frame || !frame->data || !frame->datalen || !frame->rate ||
			frame->channels != 2 ||
			frame->datalen > SWITCH_RECOMMENDED_BUFFER_SIZE ||
			frame->datalen % (2 * sizeof(int16_t))) {
		switch_mutex_lock(channel_context->mutex);
		for (stream_context = channel_context->streams; stream_context;
				stream_context = stream_context->channel_next) {
			if (stream_context->captured_audio_buffer_initialized) {
				mws_captured_audio_buffer_record_invalid_frame(
						&stream_context->captured_audio_buffer);
			}
		}
		switch_mutex_unlock(channel_context->mutex);
		return;
	}

	stereo_pcm = (const int16_t *) frame->data;
	sample_count = frame->datalen / (2 * sizeof(int16_t));

	switch_mutex_lock(channel_context->mutex);
	capture_mode_mask = atomic_load_explicit(
			&channel_context->active_capture_mode_mask,
			memory_order_relaxed);
	for (channel_to_websocket = MWS_CHANNEL_TO_WEBSOCKET_READ;
			channel_to_websocket <= MWS_CHANNEL_TO_WEBSOCKET_STEREO;
			channel_to_websocket++) {
		const void *pcm_data = frame->data;
		switch_size_t pcm_length_bytes = frame->datalen;
		uint32_t channels = 2;

		if (!(capture_mode_mask &
				MWS_CAPTURE_MODE_BIT(channel_to_websocket))) {
			continue;
		}

		if (channel_to_websocket != MWS_CHANNEL_TO_WEBSOCKET_STEREO) {
			for (sample_index = 0; sample_index < sample_count; sample_index++) {
				if (channel_to_websocket == MWS_CHANNEL_TO_WEBSOCKET_READ) {
					mono_pcm[sample_index] = stereo_pcm[sample_index * 2];
				} else if (channel_to_websocket ==
						MWS_CHANNEL_TO_WEBSOCKET_WRITE) {
					mono_pcm[sample_index] = stereo_pcm[sample_index * 2 + 1];
				} else {
					int32_t mixed_sample = stereo_pcm[sample_index * 2] +
							stereo_pcm[sample_index * 2 + 1];

					switch_normalize_to_16bit(mixed_sample);
					mono_pcm[sample_index] = (int16_t) mixed_sample;
				}
			}
			pcm_data = mono_pcm;
			pcm_length_bytes = sample_count * sizeof(int16_t);
			channels = 1;
		}

		for (stream_context = channel_context->streams; stream_context;
				stream_context = stream_context->channel_next) {
			if (stream_context->channel_to_websocket != channel_to_websocket ||
					atomic_load_explicit(
							&stream_context->shutdown_requested,
							memory_order_acquire)) {
				continue;
			}

			atomic_fetch_add_explicit(
					&stream_context->captured_media_frame_count,
					1,
					memory_order_relaxed);
			atomic_fetch_add_explicit(
					&stream_context->captured_native_byte_count,
					pcm_length_bytes,
					memory_order_relaxed);
			mws_captured_audio_buffer_write(
					&stream_context->captured_audio_buffer,
					pcm_data,
					pcm_length_bytes,
					frame->rate,
					channels);
			if (atomic_load_explicit(
					&stream_context->upload_paused,
					memory_order_seq_cst)) {
				mws_wake_transport_worker(stream_context->transport_worker);
			}
		}
	}
	switch_mutex_unlock(channel_context->mutex);
}

static void record_playback_callback(
		mws_stream_t *stream_context,
		const mws_media_callback_measurement_t *measurement,
		uint64_t dispatch_at_us,
		uint64_t requested_samples,
		mws_playback_state_t playback_state)
{
	if (mws_playback_timing_record_callback(
			&stream_context->playback_timing,
			measurement,
			dispatch_at_us,
			requested_samples,
			playback_state == MWS_PLAYBACK_PLAYING)) {
		mws_playback_timing_record_maximum_gap(
				&stream_context->playback_timing,
				measurement,
				dispatch_at_us,
				mws_source_audio_buffer_queued_bytes(
						&stream_context->source_audio_buffer),
				mws_playback_audio_buffer_queued_bytes(
						&stream_context->playback_audio_buffer),
				(uint32_t) atomic_load_explicit(
					&stream_context->playback_state,
					memory_order_acquire));
	}
}

static void mix_websocket_audio_into_frame(
		mws_stream_t *stream_context,
		switch_frame_t *frame,
		const mws_media_callback_measurement_t *measurement,
		uint64_t dispatch_at_us)
{
	int16_t *frame_pcm;
	switch_size_t frame_size_bytes;
	switch_size_t available_sample_count;
	switch_size_t minimum_buffered_sample_count;
	switch_size_t sample_count;
	switch_size_t consume_sample_count;
	uint32_t available_bytes;
	uint32_t playback_buffer_capacity_bytes;
	uint32_t flush_token;
	uint64_t consumed_total;
	switch_bool_t flush_requested;
	switch_bool_t source_empty;
	switch_bool_t finish_flush = SWITCH_FALSE;
	mws_playback_state_t playback_state;

	if (!frame || !frame->data || !frame->datalen || !frame->rate ||
			!frame->channels ||
			frame->channels > MWS_MAXIMUM_PLAYBACK_CHANNELS) {
		atomic_fetch_add_explicit(
				&stream_context->playback_invalid_frame_count,
				1,
				memory_order_relaxed);
		return;
	}

	frame_size_bytes = frame->channels * sizeof(int16_t);
	if (frame->datalen % frame_size_bytes) {
		atomic_fetch_add_explicit(
				&stream_context->playback_invalid_frame_count,
				1,
				memory_order_relaxed);
		return;
	}

	playback_buffer_capacity_bytes = (uint32_t) mws_calculate_pcm_capacity_bytes(
			frame->rate,
			(uint32_t) stream_context->inbound_channels,
			MWS_PLAYBACK_BUFFER_DURATION_MS);
	if (!playback_buffer_capacity_bytes || playback_buffer_capacity_bytes >=
			stream_context->playback_audio_buffer.allocation_bytes) {
		atomic_fetch_add_explicit(
				&stream_context->playback_invalid_frame_count,
				1,
				memory_order_relaxed);
		return;
	}

	frame_pcm = (int16_t *) frame->data;
	sample_count = frame->datalen / frame_size_bytes;
	if (frame->samples && sample_count > frame->samples) {
		sample_count = frame->samples;
	}
	playback_state = atomic_load_explicit(
			&stream_context->playback_state,
			memory_order_acquire);
	record_playback_callback(
			stream_context,
			measurement,
			dispatch_at_us,
			sample_count,
			playback_state);

	if (atomic_load_explicit(
			&stream_context->playback_sample_rate,
			memory_order_acquire) != frame->rate) {
		atomic_store_explicit(
				&stream_context->playback_sample_rate,
				frame->rate,
				memory_order_release);
		atomic_fetch_add_explicit(
				&stream_context->playback_format_generation,
				1,
				memory_order_acq_rel);
		atomic_fetch_add_explicit(
				&stream_context->playback_format_change_count,
				1,
				memory_order_relaxed);
		atomic_fetch_add_explicit(
				&stream_context->playback_deferred_callback_count,
				1,
				memory_order_relaxed);
		mws_wake_transport_worker(stream_context->transport_worker);
		return;
	}

	if (atomic_load_explicit(
			&stream_context->playback_applied_format_generation,
			memory_order_acquire) !=
			atomic_load_explicit(
				&stream_context->playback_format_generation,
				memory_order_acquire) ||
			atomic_load_explicit(
				&stream_context->playback_applied_clear_generation,
				memory_order_acquire) !=
			atomic_load_explicit(
				&stream_context->playback_clear_generation,
				memory_order_acquire) ||
			!mws_playback_audio_buffer_begin_read(
					&stream_context->playback_audio_buffer,
					&available_bytes)) {
		atomic_fetch_add_explicit(
				&stream_context->playback_deferred_callback_count,
				1,
				memory_order_relaxed);
		mws_wake_transport_worker(stream_context->transport_worker);
		return;
	}

	available_sample_count = available_bytes /
			((switch_size_t) stream_context->inbound_channels * sizeof(int16_t));
	flush_token = atomic_load_explicit(
			&stream_context->playback_flush_requested,
			memory_order_acquire);
	flush_requested = flush_token != 0 ? SWITCH_TRUE : SWITCH_FALSE;
	source_empty = mws_source_audio_buffer_queued_bytes(
			&stream_context->source_audio_buffer) == 0 ?
			SWITCH_TRUE : SWITCH_FALSE;

	if (playback_state != MWS_PLAYBACK_PLAYING) {
		switch_bool_t can_flush_start = flush_requested && source_empty &&
				available_sample_count > 0;

		minimum_buffered_sample_count = (switch_size_t) (
				((uint64_t) frame->rate * MWS_PLAYBACK_START_BUFFER_MS + 999) /
				1000);
		if (minimum_buffered_sample_count < sample_count) {
			minimum_buffered_sample_count = sample_count;
		}
		if (!can_flush_start &&
				available_sample_count < minimum_buffered_sample_count) {
			if (flush_requested && source_empty && !available_sample_count) {
				(void) atomic_compare_exchange_strong_explicit(
						&stream_context->playback_flush_requested,
						&flush_token,
						0U,
						memory_order_acq_rel,
						memory_order_acquire);
			}
			mws_playback_audio_buffer_end_read(
					&stream_context->playback_audio_buffer);
			if (!source_empty ||
					atomic_load_explicit(
							&stream_context->playback_audio_buffer.
								maintenance_requested,
							memory_order_seq_cst)) {
				mws_wake_transport_worker(stream_context->transport_worker);
			}
			return;
		}
		atomic_store_explicit(
				&stream_context->playback_state,
				MWS_PLAYBACK_PLAYING,
				memory_order_release);
		playback_state = MWS_PLAYBACK_PLAYING;
	}

	if (sample_count > available_sample_count) {
		if (flush_requested && source_empty && available_sample_count > 0) {
			consume_sample_count = available_sample_count;
			finish_flush = SWITCH_TRUE;
		} else {
			if (flush_requested && source_empty) {
				(void) atomic_compare_exchange_strong_explicit(
						&stream_context->playback_flush_requested,
						&flush_token,
						0U,
						memory_order_acq_rel,
						memory_order_acquire);
			} else {
				mws_playback_timing_record_underflow(
						&stream_context->playback_timing,
						measurement,
						dispatch_at_us,
						mws_source_audio_buffer_queued_bytes(
								&stream_context->source_audio_buffer),
						available_bytes,
						(uint32_t) playback_state);
				atomic_fetch_add_explicit(
						&stream_context->playback_deferred_callback_count,
						1,
						memory_order_relaxed);
			}
			atomic_store_explicit(
					&stream_context->playback_state,
					MWS_PLAYBACK_BUFFERING,
					memory_order_release);
			mws_playback_audio_buffer_end_read(
					&stream_context->playback_audio_buffer);
			if (!source_empty ||
					atomic_load_explicit(
							&stream_context->playback_audio_buffer.
								maintenance_requested,
							memory_order_seq_cst)) {
				mws_wake_transport_worker(stream_context->transport_worker);
			}
			return;
		}
	} else {
		consume_sample_count = sample_count;
		if (flush_requested && source_empty &&
				sample_count == available_sample_count) {
			finish_flush = SWITCH_TRUE;
		}
	}

	(void) mws_playback_audio_buffer_apply_and_consume(
			&stream_context->playback_audio_buffer,
			frame_pcm,
			(uint32_t) consume_sample_count,
			(uint32_t) sample_count,
			frame->channels,
			stream_context->websocket_to_channel_mode,
			stream_context->playback_duck_gain_q15);
	if (finish_flush) {
		(void) atomic_compare_exchange_strong_explicit(
				&stream_context->playback_flush_requested,
				&flush_token,
				0U,
				memory_order_acq_rel,
				memory_order_acquire);
		atomic_store_explicit(
				&stream_context->playback_state,
				MWS_PLAYBACK_BUFFERING,
				memory_order_release);
	}
	if (atomic_load_explicit(
			&stream_context->playback_overflow_active,
			memory_order_acquire) &&
			mws_playback_audio_buffer_queued_bytes(
					&stream_context->playback_audio_buffer) <=
			mws_playback_audio_buffer_capacity_bytes(
					&stream_context->playback_audio_buffer) / 2) {
		atomic_store_explicit(
				&stream_context->playback_overflow_active,
				0,
				memory_order_release);
	}
	atomic_fetch_add_explicit(
			&stream_context->playback_mixed_sample_count,
			consume_sample_count,
			memory_order_relaxed);
	consumed_total = atomic_fetch_add_explicit(
			&stream_context->playback_mark_output_consumed,
			consume_sample_count,
			memory_order_acq_rel) + consume_sample_count;
	mws_playback_audio_buffer_end_read(
			&stream_context->playback_audio_buffer);
	if (mws_source_audio_buffer_queued_bytes(
				&stream_context->source_audio_buffer) ||
			atomic_load_explicit(
					&stream_context->playback_audio_buffer.
						maintenance_requested,
					memory_order_seq_cst) ||
			consumed_total >= atomic_load_explicit(
					&stream_context->next_mark_playback_offset,
					memory_order_acquire)) {
		mws_wake_transport_worker(stream_context->transport_worker);
	}
}

static switch_bool_t defer_automatic_cleanup_streams(
		switch_media_bug_t *bug,
		mws_channel_t *channel_context)
{
	switch_bool_t detached_any = SWITCH_FALSE;

	if (!atomic_load_explicit(
			&mws_globals.pending_automatic_cleanups,
			memory_order_acquire)) {
		return SWITCH_FALSE;
	}

	for (;;) {
		mws_stream_t *stream_context = NULL;
		switch_bool_t last_stream;

		switch_mutex_lock(channel_context->mutex);
		for (stream_context = channel_context->streams; stream_context;
				stream_context = stream_context->channel_next) {
			if (atomic_load_explicit(
						&stream_context->automatic_cleanup_requested,
						memory_order_acquire) &&
					atomic_load_explicit(
							&stream_context->startup_complete,
							memory_order_acquire) &&
					mws_claim_stream_teardown(stream_context)) {
				break;
			}
		}
		switch_mutex_unlock(channel_context->mutex);

		if (!stream_context) {
			if (detached_any &&
					atomic_load_explicit(
						&channel_context->active_dtmf_stream_count,
						memory_order_acquire) == 0) {
				mws_channel_sync_dtmf_hook(
						switch_core_media_bug_get_session(bug),
						channel_context);
			}
			return SWITCH_FALSE;
		}

		detached_any = SWITCH_TRUE;
		atomic_store_explicit(
				&stream_context->shutdown_requested,
				true,
				memory_order_release);
		last_stream = mws_detach_stream_from_channel(stream_context);
		mws_release_stream_channel_admission(stream_context);
		mws_defer_claimed_stream_cleanup(stream_context);
		if (last_stream) {
			return SWITCH_TRUE;
		}
	}
}

static switch_bool_t dtmf_digit_is_valid(char digit)
{
	switch (digit) {
	case '0':
	case '1':
	case '2':
	case '3':
	case '4':
	case '5':
	case '6':
	case '7':
	case '8':
	case '9':
	case '*':
	case '#':
	case 'A':
	case 'B':
	case 'C':
	case 'D':
	case 'a':
	case 'b':
	case 'c':
	case 'd':
		return SWITCH_TRUE;
	default:
		return SWITCH_FALSE;
	}
}

switch_status_t mws_on_channel_recv_dtmf(
		switch_core_session_t *session,
		const switch_dtmf_t *dtmf,
		switch_dtmf_direction_t direction)
{
	switch_channel_t *channel;
	mws_channel_t *channel_context;
	mws_stream_t *targets[MWS_HARD_MAXIMUM_STREAMS_PER_CHANNEL];
	switch_size_t target_count = 0;
	switch_size_t index;
	uint32_t duration_ms;

	if (!session || !dtmf || direction != SWITCH_DTMF_RECV ||
			!dtmf_digit_is_valid(dtmf->digit)) {
		return SWITCH_STATUS_SUCCESS;
	}

	channel = switch_core_session_get_channel(session);
	channel_context = channel ?
			switch_channel_get_private(channel, MWS_CHANNEL_CONTEXT_PRIVATE) :
			NULL;
	if (!channel_context ||
			atomic_load_explicit(
				&channel_context->active_dtmf_stream_count,
				memory_order_acquire) == 0) {
		return SWITCH_STATUS_SUCCESS;
	}

	switch_mutex_lock(channel_context->mutex);
	{
		mws_stream_t *stream_context;

		for (stream_context = channel_context->streams;
				stream_context &&
				target_count < MWS_HARD_MAXIMUM_STREAMS_PER_CHANNEL;
				stream_context = stream_context->channel_next) {
			if (!stream_context->forward_dtmf ||
					atomic_load_explicit(
						&stream_context->shutdown_requested,
						memory_order_acquire)) {
				continue;
			}
			mws_retain_stream_resource_borrow(stream_context);
			targets[target_count++] = stream_context;
		}
	}
	switch_mutex_unlock(channel_context->mutex);

	/* FreeSWITCH stores DTMF duration in 8 kHz RTP clock samples. */
	duration_ms = dtmf->duration ? (uint32_t) (((uint64_t) dtmf->duration + 4ULL) / 8ULL) : 0U;

	for (index = 0; index < target_count; index++) {
		char payload[256];
		int written;
		const char *queue_error;

		written = switch_snprintf(
				payload,
				sizeof(payload),
				"{\"event\":\"dtmf\",\"stream_id\":\"%s\","
				"\"digit\":\"%c\",\"duration\":%u}",
				targets[index]->stream_id,
				dtmf->digit,
				duration_ms);
		if (written > 0 && (switch_size_t) written < sizeof(payload)) {
			queue_error = mws_queue_outbound_message(
					targets[index],
					payload,
					(switch_size_t) written);
			if (queue_error &&
					!strcmp(queue_error, "outbound message queue is full")) {
				atomic_fetch_add_explicit(
						&targets[index]->dropped_outbound_message_count,
						1,
						memory_order_relaxed);
			}
		}
		mws_release_stream_resource_borrow(targets[index]);
	}

	return SWITCH_STATUS_SUCCESS;
}

static uint64_t playback_frame_duration_us(const switch_frame_t *frame)
{
	switch_size_t frame_size_bytes;
	switch_size_t sample_count;

	if (!frame || !frame->datalen || !frame->rate || !frame->channels ||
			frame->channels > MWS_MAXIMUM_PLAYBACK_CHANNELS) {
		return 0;
	}
	frame_size_bytes = frame->channels * sizeof(int16_t);
	if (frame->datalen % frame_size_bytes) {
		return 0;
	}
	sample_count = frame->datalen / frame_size_bytes;
	if (frame->samples && sample_count > frame->samples) {
		sample_count = frame->samples;
	}

	return mws_playback_frame_duration_us(sample_count, frame->rate);
}

switch_bool_t mws_media_bug_callback(
		switch_media_bug_t *bug,
		void *user_data,
		switch_abc_type_t type)
{
	mws_channel_t *channel_context = (mws_channel_t *) user_data;
	uint64_t callback_entry_at_us = 0;

	if (type != SWITCH_ABC_TYPE_INIT &&
			type != SWITCH_ABC_TYPE_CLOSE &&
			defer_automatic_cleanup_streams(bug, channel_context)) {
		return SWITCH_FALSE;
	}

	switch (type) {
	case SWITCH_ABC_TYPE_INIT:
		switch_mutex_lock(channel_context->mutex);
		channel_context->bug = bug;
		switch_mutex_unlock(channel_context->mutex);
		break;

	case SWITCH_ABC_TYPE_READ_PING:
		{
			uint8_t data[SWITCH_RECOMMENDED_BUFFER_SIZE];
			switch_frame_t frame = { 0 };
			switch_bool_t fill = SWITCH_FALSE;
			uint32_t frames_read = 0;

			frame.data = data;
			frame.buflen = sizeof(data);

			while (frames_read < MWS_MAX_MEDIA_FRAMES_PER_CALLBACK &&
					switch_core_media_bug_read(bug, &frame, fill) ==
					SWITCH_STATUS_SUCCESS) {
				if (!frame.datalen) {
					break;
				}

				fan_out_captured_audio(channel_context, &frame);
				frames_read++;
				fill = SWITCH_TRUE;
			}

			if (frames_read == MWS_MAX_MEDIA_FRAMES_PER_CALLBACK) {
				mws_stream_t *stream_context;

				switch_mutex_lock(channel_context->mutex);
				for (stream_context = channel_context->streams; stream_context;
						stream_context = stream_context->channel_next) {
					atomic_fetch_add_explicit(
							&stream_context->media_callback_budget_hit_count,
							1,
							memory_order_relaxed);
				}
				switch_mutex_unlock(channel_context->mutex);
			}
		}
		break;

	case SWITCH_ABC_TYPE_WRITE_REPLACE:
		{
			switch_frame_t *frame;
			mws_media_callback_measurement_t measurement;
			mws_stream_t *stream_context;

			if (!atomic_load_explicit(
					&channel_context->active_write_playback_count,
					memory_order_acquire)) {
				break;
			}
			callback_entry_at_us = (uint64_t) switch_mono_micro_time_now();
			frame = switch_core_media_bug_get_write_replace_frame(bug);
			measurement = mws_media_callback_clock_measure(
					&channel_context->write_playback_clock,
					callback_entry_at_us,
					playback_frame_duration_us(frame));

			switch_mutex_lock(channel_context->mutex);
			for (stream_context = channel_context->streams; stream_context;
					stream_context = stream_context->channel_next) {
				if (!atomic_load_explicit(
						&stream_context->shutdown_requested,
						memory_order_acquire) &&
						stream_context->websocket_to_channel ==
						MWS_WEBSOCKET_TO_CHANNEL_WRITE) {
					mix_websocket_audio_into_frame(
							stream_context,
							frame,
							&measurement,
							(uint64_t) switch_mono_micro_time_now());
				}
			}
			switch_mutex_unlock(channel_context->mutex);
			if (frame) {
				switch_core_media_bug_set_write_replace_frame(bug, frame);
			}
		}
		break;

	case SWITCH_ABC_TYPE_READ_REPLACE:
		{
			switch_frame_t *frame;
			mws_media_callback_measurement_t measurement;
			mws_stream_t *stream_context;

			if (!atomic_load_explicit(
					&channel_context->active_read_playback_count,
					memory_order_acquire)) {
				break;
			}
			callback_entry_at_us = (uint64_t) switch_mono_micro_time_now();
			frame = switch_core_media_bug_get_read_replace_frame(bug);
			measurement = mws_media_callback_clock_measure(
					&channel_context->read_playback_clock,
					callback_entry_at_us,
					playback_frame_duration_us(frame));

			switch_mutex_lock(channel_context->mutex);
			for (stream_context = channel_context->streams; stream_context;
					stream_context = stream_context->channel_next) {
				if (!atomic_load_explicit(
						&stream_context->shutdown_requested,
						memory_order_acquire) &&
						stream_context->websocket_to_channel ==
						MWS_WEBSOCKET_TO_CHANNEL_READ) {
					mix_websocket_audio_into_frame(
							stream_context,
							frame,
							&measurement,
							(uint64_t) switch_mono_micro_time_now());
				}
			}
			switch_mutex_unlock(channel_context->mutex);
			if (frame) {
				switch_core_media_bug_set_read_replace_frame(bug, frame);
			}
		}
		break;

	case SWITCH_ABC_TYPE_CLOSE:
		{
			switch_core_session_t *bug_session =
					switch_core_media_bug_get_session(bug);
			switch_channel_t *channel = bug_session ?
					switch_core_session_get_channel(bug_session) : NULL;
			switch_call_cause_t channel_cause = channel ?
					switch_channel_get_cause(channel) : SWITCH_CAUSE_NONE;
			switch_bool_t channel_hung_up = channel &&
					(switch_channel_get_state(channel) >= CS_HANGUP ||
					 channel_cause != SWITCH_CAUSE_NONE);
			const char *hangup_cause = NULL;
			const char *sip_hangup_disposition = NULL;
			mws_stream_t *all_streams;
			mws_stream_t *deferred_streams = NULL;
			mws_stream_t *stream_context;

			if (channel_hung_up) {
				hangup_cause = switch_channel_get_variable(
						channel,
						"hangup_cause");
				if (zstr(hangup_cause)) {
					hangup_cause = switch_channel_cause2str(
							channel_cause);
				}
				sip_hangup_disposition = switch_channel_get_variable(
						channel,
						"sip_hangup_disposition");
			}

			mws_begin_cleanup_callback_producer();
			switch_mutex_lock(channel_context->mutex);
			channel_context->bug = NULL;
			channel_context->closing = SWITCH_TRUE;
			all_streams = channel_context->streams;
			channel_context->streams = NULL;
			mws_channel_refresh_hotpath_state_locked(channel_context);
			for (stream_context = all_streams; stream_context;
					stream_context = stream_context->channel_next) {
				mws_retain_stream_resource_borrow(stream_context);
				stream_context->deferred_cleanup_next = NULL;
				stream_context->close_cleanup_owned = SWITCH_FALSE;
				atomic_store_explicit(
						&stream_context->shutdown_requested,
						true,
						memory_order_release);
				if (mws_claim_stream_teardown(stream_context)) {
					stream_context->close_cleanup_owned = SWITCH_TRUE;
					stream_context->deferred_cleanup_next = deferred_streams;
					deferred_streams = stream_context;
				} else {
					mws_keep_stream_slot_until_cleanup(stream_context);
				}
				atomic_store_explicit(
						&stream_context->channel_context,
						NULL,
						memory_order_release);
				mws_clear_stream_automatic_cleanup_pending(stream_context);
			}
			switch_mutex_unlock(channel_context->mutex);

			mws_channel_sync_dtmf_hook(bug_session, channel_context);

			if (!channel_hung_up) {
				mws_reopen_empty_channel_context(channel_context);
			}

			stream_context = all_streams;
			while (stream_context) {
				mws_stream_t *next_stream = stream_context->channel_next;

				stream_context->channel_next = NULL;
				mws_release_stream_channel_admission(stream_context);
				if (!stream_context->close_cleanup_owned) {
					mws_queue_callback_hold(stream_context);
				}
				stream_context = next_stream;
			}

			stream_context = deferred_streams;
			while (stream_context) {
				mws_stream_t *next_stream =
						stream_context->deferred_cleanup_next;

				stream_context->deferred_cleanup_next = NULL;
				stream_context->close_cleanup_owned = SWITCH_FALSE;
				if (mws_build_stop_message(
						stream_context,
						channel_hung_up ? "hangup" : "stopped",
						hangup_cause,
						sip_hangup_disposition) !=
						SWITCH_STATUS_SUCCESS) {
					switch_log_printf(
							SWITCH_CHANNEL_UUID_LOG(
								stream_context->session_uuid),
							SWITCH_LOG_ERROR,
							"Could not build WebSocket stop message: "
							"stream_id=%s\n",
							stream_context->stream_id);
				}
				mws_defer_claimed_stream_cleanup_with_borrow(stream_context);
				stream_context = next_stream;
			}
			mws_end_cleanup_callback_producer();
		}
		break;
	case SWITCH_ABC_TYPE_READ:
	case SWITCH_ABC_TYPE_WRITE:
	default:
		break;
	}

	return SWITCH_TRUE;
}
