#include "mws_internal.h"

static switch_status_t start_websocket_stream(
		switch_core_session_t *session,
		const char *target_spec,
		char *stream_id_out,
		size_t stream_id_capacity,
		char *response_out,
		size_t response_capacity)
{
	switch_channel_t *channel = switch_core_session_get_channel(session);
	mws_channel_t *channel_context;
	mws_stream_t *stream_context;
	mws_stream_options_t resolved_options;
	char *resolved_url = NULL;
	switch_event_t *bracket_vars = NULL;
	char parse_error[256] = "";
	const char *channel_to_websocket;
	const char *websocket_to_channel;
	mws_captured_audio_buffer_statistics_t captured_audio_statistics;
	switch_bool_t add_media_bug = SWITCH_FALSE;
	switch_bool_t teardown_owned;
	switch_memory_pool_t *resource_pool = NULL;
	mws_admission_result_t admission_result;
	switch_status_t status;

	if (stream_id_out && stream_id_capacity) {
		stream_id_out[0] = '\0';
	}
	if (response_out && response_capacity) {
		response_out[0] = '\0';
	}

	status = mws_resolve_stream_target_and_options(
			session,
			target_spec,
			&resolved_options,
			&resolved_url,
			&bracket_vars,
			parse_error,
			sizeof(parse_error));
	if (status != SWITCH_STATUS_SUCCESS) {
		if (response_out && response_capacity) {
			switch_copy_string(
					response_out,
					!zstr(parse_error) ? parse_error :
					"-ERR invalid WebSocket stream arguments",
					response_capacity);
		}
		switch_log_printf(
				SWITCH_CHANNEL_SESSION_LOG(session),
				SWITCH_LOG_ERROR,
				"%s (usage: websocket_stream %s)\n",
				!zstr(parse_error) ? parse_error :
				"-ERR invalid WebSocket stream arguments",
				MWS_APP_SYNTAX);
		return status;
	}

	if (!switch_channel_media_up(channel) ||
			((resolved_options.channel_to_websocket !=
			  MWS_CHANNEL_TO_WEBSOCKET_NONE ||
			  resolved_options.websocket_to_channel !=
			  MWS_WEBSOCKET_TO_CHANNEL_NONE) &&
			 !switch_core_session_get_read_codec(session))) {
		if (bracket_vars) {
			switch_event_destroy(&bracket_vars);
		}
		switch_safe_free(resolved_url);
		if (response_out && response_capacity) {
			switch_copy_string(
					response_out,
					"-ERR media is not established",
					response_capacity);
		}
		switch_log_printf(
				SWITCH_CHANNEL_SESSION_LOG(session),
				SWITCH_LOG_ERROR,
				"Cannot start WebSocket stream before media is established\n");
		return SWITCH_STATUS_FALSE;
	}

	admission_result = mws_reserve_stream_admission(session, &channel_context);
	if (admission_result != MWS_ADMISSION_OK) {
		const char *response =
				admission_result == MWS_ADMISSION_GLOBAL_LIMIT ?
				"-ERR WebSocket stream limit reached" :
				admission_result == MWS_ADMISSION_CHANNEL_LIMIT ?
				"-ERR channel WebSocket stream limit reached" :
				"-ERR could not initialize channel media context";

		if (bracket_vars) {
			switch_event_destroy(&bracket_vars);
		}
		switch_safe_free(resolved_url);
		if (response_out && response_capacity) {
			switch_copy_string(response_out, response, response_capacity);
		}
		return SWITCH_STATUS_FALSE;
	}

	if (switch_core_new_memory_pool(&resource_pool) != SWITCH_STATUS_SUCCESS) {
		if (bracket_vars) {
			switch_event_destroy(&bracket_vars);
		}
		switch_safe_free(resolved_url);
		mws_release_channel_admission(channel_context);
		if (response_out && response_capacity) {
			switch_copy_string(
					response_out,
					"-ERR could not allocate WebSocket stream",
					response_capacity);
		}
		return SWITCH_STATUS_MEMERR;
	}
	stream_context = switch_core_alloc(resource_pool, sizeof(*stream_context));
	if (!stream_context) {
		if (bracket_vars) {
			switch_event_destroy(&bracket_vars);
		}
		switch_safe_free(resolved_url);
		mws_release_channel_admission(channel_context);
		switch_core_destroy_memory_pool(&resource_pool);
		if (response_out && response_capacity) {
			switch_copy_string(
					response_out,
					"-ERR could not allocate WebSocket stream",
					response_capacity);
		}
		return SWITCH_STATUS_MEMERR;
	}
	memset(stream_context, 0, sizeof(*stream_context));
	atomic_init(&stream_context->channel_context, NULL);
	stream_context->resource_pool = resource_pool;
	stream_context->resource_borrow_count = 1;
	stream_context->admission_reserved = SWITCH_TRUE;
	stream_context->admission_channel_context = channel_context;

	stream_context->url = switch_core_strdup(
			resource_pool,
			resolved_url);
	stream_context->redact_url_query =
			resolved_options.redact_url_query ? SWITCH_TRUE : SWITCH_FALSE;
	stream_context->require_tls =
			resolved_options.require_tls ? SWITCH_TRUE : SWITCH_FALSE;
	if (stream_context->redact_url_query) {
		char redacted_url[MWS_MAXIMUM_URL_BYTES + 1];

		(void) mws_redact_url_for_display(
				resolved_url,
				redacted_url,
				sizeof(redacted_url));
		stream_context->display_url = switch_core_strdup(
				resource_pool,
				redacted_url);
	} else {
		stream_context->display_url = stream_context->url;
	}
	switch_safe_free(resolved_url);
	stream_context->session_uuid = switch_core_strdup(
			resource_pool,
			switch_core_session_get_uuid(session));
	if (!stream_context->url || !stream_context->display_url ||
			!stream_context->session_uuid) {
		if (bracket_vars) {
			switch_event_destroy(&bracket_vars);
		}
		mws_release_stream_admission(stream_context);
		mws_request_stream_resource_release(stream_context);
		if (response_out && response_capacity) {
			switch_copy_string(
					response_out,
					"-ERR could not allocate WebSocket stream",
					response_capacity);
		}
		mws_release_stream_resource_borrow(stream_context);
		return SWITCH_STATUS_MEMERR;
	}
	switch_uuid_str(
			stream_context->stream_id,
			sizeof(stream_context->stream_id));

	stream_context->target_sample_rate = resolved_options.target_sample_rate;
	stream_context->outbound_sample_rate = resolved_options.outbound_sample_rate;
	stream_context->inbound_sample_rate = resolved_options.inbound_sample_rate;
	stream_context->encoding = resolved_options.encoding;
	stream_context->inbound_channels = resolved_options.inbound_channels;
	stream_context->channel_to_websocket = resolved_options.channel_to_websocket;
	stream_context->websocket_to_channel = resolved_options.websocket_to_channel;
	stream_context->playback_buffer_ms = resolved_options.playback_buffer_ms;
	stream_context->playback_overflow_policy =
			resolved_options.playback_overflow_policy;
	stream_context->playback_flush_idle_ms =
			resolved_options.playback_flush_idle_ms;
	stream_context->websocket_to_channel_mode =
			resolved_options.websocket_to_channel_mode;
	stream_context->playback_duck_db = resolved_options.playback_duck_db;
	stream_context->reconnect_attempt_limit = resolved_options.reconnect_attempts;
	stream_context->reconnect_delay_ms = resolved_options.reconnect_delay_ms;
	stream_context->connect_timeout_ms = resolved_options.connect_timeout_ms;
	stream_context->tcp_keepalive_enabled =
			resolved_options.tcp_keepalive_enabled ? SWITCH_TRUE : SWITCH_FALSE;
	stream_context->ping_interval_ms = resolved_options.ping_interval_ms;
	stream_context->pong_timeout_ms = resolved_options.pong_timeout_ms;
	stream_context->statistics_interval_ms =
			resolved_options.statistics_interval_ms;
	stream_context->api_commands_enabled =
			resolved_options.api_commands_enabled ? SWITCH_TRUE : SWITCH_FALSE;
	stream_context->forward_dtmf =
			resolved_options.forward_dtmf ? SWITCH_TRUE : SWITCH_FALSE;
	stream_context->proxy_configured =
			resolved_options.proxy_configured ? SWITCH_TRUE : SWITCH_FALSE;
	if ((resolved_options.tls_ca_file[0] &&
				!(stream_context->tls_ca_file = switch_core_strdup(
					resource_pool,
					resolved_options.tls_ca_file))) ||
			(resolved_options.tls_ca_path[0] &&
				!(stream_context->tls_ca_path = switch_core_strdup(
					resource_pool,
					resolved_options.tls_ca_path))) ||
			(resolved_options.tls_client_cert[0] &&
				!(stream_context->tls_client_cert = switch_core_strdup(
					resource_pool,
					resolved_options.tls_client_cert))) ||
			(resolved_options.tls_client_key[0] &&
				!(stream_context->tls_client_key = switch_core_strdup(
					resource_pool,
					resolved_options.tls_client_key))) ||
			(resolved_options.proxy[0] &&
				!(stream_context->proxy = switch_core_strdup(
					resource_pool,
					resolved_options.proxy)))) {
		if (bracket_vars) {
			switch_event_destroy(&bracket_vars);
		}
		mws_release_stream_admission(stream_context);
		mws_request_stream_resource_release(stream_context);
		if (response_out && response_capacity) {
			switch_copy_string(
					response_out,
					"-ERR could not allocate WebSocket TLS/proxy options",
					response_capacity);
		}
		mws_release_stream_resource_borrow(stream_context);
		return SWITCH_STATUS_MEMERR;
	}

	switch_mutex_lock(mws_globals.config_mutex);
	stream_context->maximum_start_variables =
			(uint32_t) mws_globals.config.maximum_start_variables;
	stream_context->maximum_start_variable_bytes =
			(switch_size_t) mws_globals.config.maximum_start_variable_bytes;
	stream_context->maximum_start_message_bytes =
			(switch_size_t) mws_globals.config.maximum_start_message_bytes;
	stream_context->maximum_api_response_bytes =
			(switch_size_t) mws_globals.config.maximum_api_response_bytes;
	switch_mutex_unlock(mws_globals.config_mutex);

	if (mws_initialize_stream_context(session, stream_context) !=
			SWITCH_STATUS_SUCCESS) {
		if (bracket_vars) {
			switch_event_destroy(&bracket_vars);
		}
		if (response_out && response_capacity) {
			switch_copy_string(
					response_out,
					"-ERR could not initialize WebSocket stream",
					response_capacity);
		}
		switch_log_printf(
				SWITCH_CHANNEL_SESSION_LOG(session),
				SWITCH_LOG_ERROR,
				"Could not initialize WebSocket stream context\n");
		mws_release_stream_admission(stream_context);
		mws_request_stream_resource_release(stream_context);
		mws_release_stream_resource_borrow(stream_context);
		return SWITCH_STATUS_FALSE;
	}

	status = mws_build_stream_request_headers(
			session,
			stream_context,
			bracket_vars);
	if (bracket_vars) {
		switch_event_destroy(&bracket_vars);
	}
	if (status != SWITCH_STATUS_SUCCESS) {
		if (response_out && response_capacity) {
			switch_copy_string(
					response_out,
					"-ERR could not build WebSocket request headers",
					response_capacity);
		}
		switch_log_printf(
				SWITCH_CHANNEL_SESSION_LOG(session),
				SWITCH_LOG_ERROR,
				"Could not build WebSocket HTTP request headers\n");
		mws_release_stream_admission(stream_context);
		mws_request_stream_resource_release(stream_context);
		mws_release_stream_resource_borrow(stream_context);
		return SWITCH_STATUS_FALSE;
	}

	if (mws_build_start_message(session, stream_context) !=
			SWITCH_STATUS_SUCCESS) {
		if (response_out && response_capacity) {
			switch_copy_string(
					response_out,
					"-ERR could not build WebSocket start message",
					response_capacity);
		}
		switch_log_printf(
				SWITCH_CHANNEL_SESSION_LOG(session),
				SWITCH_LOG_ERROR,
				"Could not build WebSocket start message\n");
		mws_release_stream_admission(stream_context);
		mws_request_stream_resource_release(stream_context);
		mws_release_stream_resource_borrow(stream_context);
		return SWITCH_STATUS_FALSE;
	}

	if (mws_register_stream(stream_context) != SWITCH_STATUS_SUCCESS) {
		if (response_out && response_capacity) {
			switch_copy_string(
					response_out,
					"-ERR could not register WebSocket stream",
					response_capacity);
		}
		switch_log_printf(
				SWITCH_CHANNEL_SESSION_LOG(session),
				SWITCH_LOG_ERROR,
				"Could not register WebSocket stream\n");
		mws_release_stream_admission(stream_context);
		mws_request_stream_resource_release(stream_context);
		mws_release_stream_resource_borrow(stream_context);
		return SWITCH_STATUS_MEMERR;
	}

	status = mws_start_stream_worker(stream_context);
	if (status != SWITCH_STATUS_SUCCESS) {
		teardown_owned = mws_claim_stream_teardown(stream_context);
		atomic_store_explicit(
				&stream_context->shutdown_requested,
				true,
				memory_order_release);
		(void) mws_complete_stream_startup(stream_context);
		if (teardown_owned) {
			mws_stop_stream_worker(stream_context);
			mws_unregister_stream(stream_context);
		}
		if (response_out && response_capacity) {
			switch_copy_string(
					response_out,
					"-ERR could not attach stream to transport worker",
					response_capacity);
		}

		switch_log_printf(
				SWITCH_CHANNEL_SESSION_LOG(session),
				SWITCH_LOG_ERROR,
				"Could not attach stream to transport worker\n");
		mws_release_stream_resource_borrow(stream_context);
		return SWITCH_STATUS_FALSE;
	}

	status = mws_attach_stream_to_channel(channel_context, stream_context);
	if (status != SWITCH_STATUS_SUCCESS) {
		teardown_owned = mws_claim_stream_teardown(stream_context);
		atomic_store_explicit(
				&stream_context->shutdown_requested,
				true,
				memory_order_release);
		(void) mws_complete_stream_startup(stream_context);
		if (teardown_owned) {
			mws_stop_stream_worker(stream_context);
			mws_unregister_stream(stream_context);
		}
		if (response_out && response_capacity) {
			switch_copy_string(
					response_out,
					"-ERR channel media context is closing",
					response_capacity);
		}
		mws_release_stream_resource_borrow(stream_context);
		return SWITCH_STATUS_FALSE;
	}

	switch_mutex_lock(channel_context->mutex);
	while (channel_context->media_bug_add_in_progress) {
		switch_thread_cond_wait(
				channel_context->condition,
				channel_context->mutex);
	}
	if (channel_context->closing) {
		status = SWITCH_STATUS_FALSE;
	} else if (!channel_context->bug) {
		channel_context->media_bug_add_in_progress = SWITCH_TRUE;
		add_media_bug = SWITCH_TRUE;
		status = SWITCH_STATUS_SUCCESS;
	} else {
		status = SWITCH_STATUS_SUCCESS;
	}
	switch_mutex_unlock(channel_context->mutex);

	if (add_media_bug) {
		switch_media_bug_t *added_bug = NULL;

		status = switch_core_media_bug_add(
				session,
				"websocket_stream",
				channel_context->session_uuid,
				mws_media_bug_callback,
				channel_context,
				0,
				mws_media_bug_flags(),
				&added_bug);

		switch_mutex_lock(channel_context->mutex);
		if (status == SWITCH_STATUS_SUCCESS && !channel_context->bug &&
				!channel_context->closing) {
			channel_context->bug = added_bug;
		}
		channel_context->media_bug_add_in_progress = SWITCH_FALSE;
		switch_thread_cond_broadcast(channel_context->condition);
		switch_mutex_unlock(channel_context->mutex);
	}

	if (status != SWITCH_STATUS_SUCCESS) {
		teardown_owned = mws_claim_stream_teardown(stream_context);
		atomic_store_explicit(
				&stream_context->shutdown_requested,
				true,
				memory_order_release);
		(void) mws_complete_stream_startup(stream_context);
		if (teardown_owned) {
			(void) mws_detach_stream_from_channel(stream_context);
			mws_stop_stream_worker(stream_context);
			mws_unregister_stream(stream_context);
			mws_reopen_empty_channel_context(channel_context);
		}
		if (response_out && response_capacity) {
			switch_copy_string(
					response_out,
					"-ERR could not attach WebSocket media bug",
					response_capacity);
		}

		switch_log_printf(
				SWITCH_CHANNEL_SESSION_LOG(session),
				SWITCH_LOG_ERROR,
				"Could not attach WebSocket media bug\n");
		mws_release_stream_resource_borrow(stream_context);
		return SWITCH_STATUS_FALSE;
	}

	if (!mws_complete_stream_startup(stream_context)) {
		if (response_out && response_capacity) {
			switch_copy_string(
					response_out,
					"-ERR channel closed while WebSocket stream was starting",
					response_capacity);
		}
		switch_log_printf(
				SWITCH_CHANNEL_SESSION_LOG(session),
				SWITCH_LOG_WARNING,
				"Channel closed while WebSocket stream was starting: "
				"stream_id=%s\n",
				stream_context->stream_id);
		mws_release_stream_resource_borrow(stream_context);
		return SWITCH_STATUS_FALSE;
	}

	mws_channel_sync_dtmf_hook(session, channel_context);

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

	switch_channel_set_variable(
			channel,
			MWS_LAST_STARTED_STREAM_ID_VARIABLE,
			stream_context->stream_id);
	if (stream_id_out && stream_id_capacity) {
		switch_copy_string(
				stream_id_out,
				stream_context->stream_id,
				stream_id_capacity);
	}
	if (response_out && response_capacity) {
		switch_snprintf(
				response_out,
				response_capacity,
				"+OK WebSocket stream starting stream_id=%s",
				stream_context->stream_id);
	}

	switch_log_printf(
			SWITCH_CHANNEL_SESSION_LOG(session),
			SWITCH_LOG_NOTICE,
			"WebSocket stream attached: stream_id=%s "
			"target_rate_hz=%d channel_to_websocket=%s "
			"websocket_to_channel=%s "
			"reconnect_attempt_limit=%d reconnect_delay_ms=%d "
			"native_rate_hz=%u native_channels=%u "
			"native_ring_capacity_bytes=%" SWITCH_SIZE_T_FMT "\n",
			stream_context->stream_id,
			stream_context->target_sample_rate,
			channel_to_websocket ? channel_to_websocket : "unknown",
			websocket_to_channel ? websocket_to_channel : "unknown",
			stream_context->reconnect_attempt_limit,
			stream_context->reconnect_delay_ms,
			captured_audio_statistics.sample_rate,
			captured_audio_statistics.channels,
			captured_audio_statistics.capacity_bytes);
	mws_release_stream_resource_borrow(stream_context);
	return SWITCH_STATUS_SUCCESS;
}

SWITCH_STANDARD_APP(websocket_stream_app)
{
	switch_channel_t *channel = switch_core_session_get_channel(session);
	char started_stream_id[SWITCH_UUID_FORMATTED_LENGTH + 1] = "";
	char response[256] = "";

	switch_channel_set_variable(
			channel,
			MWS_LAST_STARTED_STREAM_ID_VARIABLE,
			NULL);

	(void) start_websocket_stream(
			session,
			data,
			started_stream_id,
			sizeof(started_stream_id),
			response,
			sizeof(response));
	if (!zstr(response)) {
		switch_channel_set_variable(
				channel,
				SWITCH_CURRENT_APPLICATION_RESPONSE_VARIABLE,
				response);
	}
}

SWITCH_STANDARD_APP(websocket_stream_session_app)
{
	switch_channel_t *channel = switch_core_session_get_channel(session);
	char started_stream_id[SWITCH_UUID_FORMATTED_LENGTH + 1] = "";
	char response[256] = "";
	mws_stream_identity_t identity;
	mws_stream_t *stream_context = NULL;
	switch_codec_implementation_t write_impl = { 0 };
	switch_codec_implementation_t read_impl = { 0 };
	const switch_codec_implementation_t *clock_impl;
	switch_memory_pool_t *codec_pool = NULL;
	switch_codec_t write_codec = { 0 };
	switch_bool_t write_codec_ready = SWITCH_FALSE;
	uint8_t silence_buf[SWITCH_RECOMMENDED_BUFFER_SIZE];
	switch_frame_t write_frame = { 0 };
	switch_frame_t *read_frame = NULL;

	switch_channel_set_variable(
			channel,
			MWS_LAST_STARTED_STREAM_ID_VARIABLE,
			NULL);

	if (start_websocket_stream(
				session,
				data,
				started_stream_id,
				sizeof(started_stream_id),
				response,
				sizeof(response)) != SWITCH_STATUS_SUCCESS) {
		if (!zstr(response)) {
			switch_channel_set_variable(
					channel,
					SWITCH_CURRENT_APPLICATION_RESPONSE_VARIABLE,
					response);
		}
		return;
	}
	if (!zstr(response)) {
		switch_channel_set_variable(
				channel,
				SWITCH_CURRENT_APPLICATION_RESPONSE_VARIABLE,
				response);
	}

	switch_copy_string(
			identity.session_uuid,
			switch_core_session_get_uuid(session),
			sizeof(identity.session_uuid));
	switch_copy_string(
			identity.stream_id,
			started_stream_id,
			sizeof(identity.stream_id));

	stream_context = mws_borrow_registered_stream(session, &identity);
	if (!stream_context) {
		return;
	}

	switch_core_session_get_write_impl(session, &write_impl);
	switch_core_session_get_read_impl(session, &read_impl);
	clock_impl = write_impl.actual_samples_per_second ? &write_impl : &read_impl;
	if (clock_impl->actual_samples_per_second &&
			clock_impl->decoded_bytes_per_packet &&
			clock_impl->decoded_bytes_per_packet <= sizeof(silence_buf) &&
			switch_core_new_memory_pool(&codec_pool) == SWITCH_STATUS_SUCCESS) {
		if (switch_core_codec_init(
				&write_codec,
				"L16",
				NULL,
				NULL,
				clock_impl->actual_samples_per_second,
				clock_impl->microseconds_per_packet / 1000,
				clock_impl->number_of_channels ? clock_impl->number_of_channels : 1,
				SWITCH_CODEC_FLAG_ENCODE | SWITCH_CODEC_FLAG_DECODE,
				NULL,
				codec_pool) == SWITCH_STATUS_SUCCESS) {
			write_codec_ready = SWITCH_TRUE;
			write_frame.codec = &write_codec;
			write_frame.data = silence_buf;
			write_frame.buflen = sizeof(silence_buf);
			write_frame.datalen = clock_impl->decoded_bytes_per_packet;
			write_frame.samples = clock_impl->samples_per_packet;
			write_frame.rate = clock_impl->actual_samples_per_second;
			write_frame.channels = clock_impl->number_of_channels ?
					clock_impl->number_of_channels : 1;
		}
	}

	while (switch_channel_ready(channel)) {
		mws_transport_state_t transport_state;
		switch_status_t read_status;

		if (!mws_stream_is_registered(stream_context) ||
				atomic_load_explicit(
					&stream_context->shutdown_requested,
					memory_order_acquire)) {
			break;
		}
		switch_mutex_lock(mws_globals.worker_mutex);
		transport_state = stream_context->transport_state;
		switch_mutex_unlock(mws_globals.worker_mutex);
		if (transport_state == MWS_TRANSPORT_CLOSED ||
				transport_state == MWS_TRANSPORT_FAILED) {
			break;
		}

		read_status = switch_core_session_read_frame(
				session,
				&read_frame,
				SWITCH_IO_FLAG_NONE,
				0);
		if (!SWITCH_READ_ACCEPTABLE(read_status)) {
			break;
		}

		if (write_codec_ready && switch_channel_ready(channel)) {
			memset(silence_buf, 0, write_frame.datalen);
			if (switch_core_session_write_frame(
					session,
					&write_frame,
					SWITCH_IO_FLAG_NONE,
					0) != SWITCH_STATUS_SUCCESS) {
				break;
			}
		}
	}

	if (write_codec_ready) {
		switch_core_codec_destroy(&write_codec);
	}
	if (codec_pool) {
		switch_core_destroy_memory_pool(&codec_pool);
	}

	mws_release_stream_resource_borrow(stream_context);

	if (switch_channel_ready(channel)) {
		mws_stream_t **stream_contexts = NULL;
		switch_size_t stream_count = 0;

		if (mws_collect_registered_streams(
				switch_core_session_get_uuid(session),
				started_stream_id,
				&stream_contexts,
				&stream_count) == SWITCH_STATUS_SUCCESS) {
			if (stream_count) {
				(void) mws_stop_registered_streams(
						session,
						stream_contexts,
						stream_count,
						NULL);
			}
			mws_release_registered_streams(&stream_contexts, stream_count);
		}
	}
}

SWITCH_STANDARD_APP(websocket_stream_stop_app)
{
	switch_channel_t *channel = switch_core_session_get_channel(session);
	mws_stream_t **stream_contexts = NULL;
	switch_size_t stream_count = 0;
	const char *stream_id = zstr(data) || !strcasecmp(data, "all") ?
			NULL : data;
	switch_size_t stopped_count = 0;
	switch_status_t stop_status;

	if (mws_collect_registered_streams(
				switch_core_session_get_uuid(session),
				stream_id,
				&stream_contexts,
				&stream_count) != SWITCH_STATUS_SUCCESS) {
		switch_channel_set_variable(
				channel,
				SWITCH_CURRENT_APPLICATION_RESPONSE_VARIABLE,
				"-ERR could not inspect WebSocket streams");
		return;
	}

	if (!stream_count) {
		if (zstr(stream_id)) {
			switch_channel_set_variable(
					channel,
					SWITCH_CURRENT_APPLICATION_RESPONSE_VARIABLE,
					"-ERR no WebSocket stream is active");
		} else {
			switch_channel_set_variable_printf(
					channel,
					SWITCH_CURRENT_APPLICATION_RESPONSE_VARIABLE,
					"-ERR WebSocket stream %s was not found",
					stream_id);
		}
		mws_release_registered_streams(&stream_contexts, stream_count);
		return;
	}

	stop_status = mws_stop_registered_streams(
			session,
			stream_contexts,
			stream_count,
			&stopped_count);
	if (stop_status != SWITCH_STATUS_SUCCESS) {
		switch_log_printf(
				SWITCH_CHANNEL_SESSION_LOG(session),
				SWITCH_LOG_ERROR,
				"Could not stop every WebSocket stream cleanly\n");
	}
	mws_release_registered_streams(&stream_contexts, stream_count);

	switch_channel_set_variable_printf(
			channel,
			SWITCH_CURRENT_APPLICATION_RESPONSE_VARIABLE,
			stopped_count == stream_count ?
					"+OK stopped_streams=%" SWITCH_SIZE_T_FMT :
					"-ERR stopped_streams=%" SWITCH_SIZE_T_FMT
					" failed_streams=%" SWITCH_SIZE_T_FMT,
			stopped_count,
			stream_count - stopped_count);
	switch_log_printf(
			SWITCH_CHANNEL_SESSION_LOG(session),
			SWITCH_LOG_NOTICE,
			"Stopped %" SWITCH_SIZE_T_FMT
			" WebSocket stream(s); channel remains active\n",
			stopped_count);
}

const char *mws_queue_outbound_message(
		mws_stream_t *stream_context,
		const char *message,
		switch_size_t message_length)
{
	mws_transport_state_t transport_state;
	switch_size_t slot;
	char *message_copy;

	if (atomic_load_explicit(
			&stream_context->shutdown_requested,
			memory_order_acquire)) {
		return "stream is stopping";
	}
	switch_mutex_lock(mws_globals.worker_mutex);
	transport_state = stream_context->transport_state;
	switch_mutex_unlock(mws_globals.worker_mutex);
	if (transport_state != MWS_TRANSPORT_OPEN) {
		return "stream is not connected";
	}

	message_copy = malloc(message_length ? message_length : 1);
	if (!message_copy) {
		return "could not allocate outbound message";
	}
	if (message_length) {
		memcpy(message_copy, message, message_length);
	}

	switch_mutex_lock(stream_context->outbound_message_mutex);
	{
		switch_size_t queued_count = atomic_load_explicit(
				&stream_context->outbound_message_count,
				memory_order_relaxed);

		if (queued_count >= MWS_OUTBOUND_MESSAGE_QUEUE_CAPACITY) {
			switch_mutex_unlock(stream_context->outbound_message_mutex);
			free(message_copy);
			return "outbound message queue is full";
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
	mws_wake_transport_worker(stream_context->transport_worker);

	return NULL;
}

static bool ascii_is_space(unsigned char character)
{
	return character == ' ' || character == '\t' ||
			character == '\r' || character == '\n' ||
			character == '\v' || character == '\f';
}

static unsigned char ascii_to_lower(unsigned char character)
{
	if (character >= 'A' && character <= 'Z') {
		return (unsigned char) (character + ('a' - 'A'));
	}

	return character;
}

static bool ascii_slice_is_equal(
		const char *slice,
		size_t slice_length,
		const char *word)
{
	size_t index;

	if (!slice || !word || strlen(word) != slice_length) {
		return false;
	}
	for (index = 0; index < slice_length; index++) {
		if (ascii_to_lower((unsigned char) slice[index]) !=
				ascii_to_lower((unsigned char) word[index])) {
			return false;
		}
	}

	return true;
}

static char *next_whitespace_token(char **cursor)
{
	char *position = *cursor;
	char *token;

	while (*position && ascii_is_space((unsigned char) *position)) {
		position++;
	}
	if (!*position) {
		*cursor = position;
		return NULL;
	}

	token = position;
	while (*position && !ascii_is_space((unsigned char) *position)) {
		position++;
	}
	if (*position) {
		*position++ = '\0';
	}
	*cursor = position;

	return token;
}

static int split_whitespace_tokens(
		char *text,
		char **tokens,
		int max_tokens)
{
	char *cursor = text;
	int count = 0;

	while (count < max_tokens) {
		char *token = next_whitespace_token(&cursor);

		if (!token) {
			break;
		}
		tokens[count++] = token;
	}

	return count;
}

static bool next_const_whitespace_token(
		const char **cursor,
		const char **token_out,
		size_t *token_length_out)
{
	const char *position = *cursor;
	const char *token;

	while (*position && ascii_is_space((unsigned char) *position)) {
		position++;
	}
	if (!*position) {
		*cursor = position;
		return false;
	}

	token = position;
	while (*position && !ascii_is_space((unsigned char) *position)) {
		position++;
	}
	*cursor = position;
	if (token_out) {
		*token_out = token;
	}
	if (token_length_out) {
		*token_length_out = (size_t) (position - token);
	}

	return true;
}

static cJSON *parse_strict_json_object(
		const char *message,
		switch_size_t message_length)
{
	const char *cursor;
	const char *parse_end = NULL;
	cJSON *document;

	if (!message || !message_length || memchr(message, '\0', message_length)) {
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

/* <channel-uuid> send [stream-id|all] <json>; the JSON may contain spaces. */
static void uuid_websocket_stream_send(
		const char *channel_uuid,
		char *remainder,
		switch_stream_handle_t *stream)
{
	const char *target;
	char *message;
	char *cursor = remainder;
	switch_size_t message_length;
	cJSON *document = NULL;
	switch_core_session_t *target_session = NULL;
	mws_stream_t **stream_contexts = NULL;
	switch_size_t stream_count = 0;
	switch_size_t sent_stream_count = 0;
	const char *last_error = NULL;
	switch_size_t index;

	while (*cursor && ascii_is_space((unsigned char) *cursor)) {
		cursor++;
	}
	/* Stream IDs never begin with '{', so a missing target means all. */
	if (*cursor == '{') {
		target = "all";
	} else {
		target = next_whitespace_token(&cursor);
		while (*cursor && ascii_is_space((unsigned char) *cursor)) {
			cursor++;
		}
	}
	message = cursor;
	message_length = strlen(message);
	while (message_length &&
			ascii_is_space((unsigned char) message[message_length - 1])) {
		message[--message_length] = '\0';
	}

	if (zstr(channel_uuid) || zstr(target) || !message_length) {
		stream->write_function(
				stream,
				"-USAGE: uuid_websocket_stream %s\n",
				MWS_UUID_API_SYNTAX);
		goto done;
	}
	if (message_length > MWS_MAXIMUM_TEXT_MESSAGE_BYTES) {
		stream->write_function(
				stream,
				"-ERR messages may not exceed %u bytes\n",
				(unsigned int) MWS_MAXIMUM_TEXT_MESSAGE_BYTES);
		goto done;
	}
	if (!mws_websocket_text_is_valid_utf8(
				(const uint8_t *) message,
				message_length) ||
			!(document = parse_strict_json_object(message, message_length))) {
		stream->write_function(
				stream,
				"-ERR message must be a UTF-8 JSON object\n");
		goto done;
	}

	target_session = switch_core_session_locate(channel_uuid);
	if (!target_session) {
		stream->write_function(
				stream,
				"-ERR channel %s was not found\n",
				channel_uuid);
		goto done;
	}
	if (mws_collect_registered_streams(
			channel_uuid,
			strcasecmp(target, "all") ? target : NULL,
			&stream_contexts,
			&stream_count) != SWITCH_STATUS_SUCCESS) {
		stream->write_function(
				stream,
				"-ERR could not inspect WebSocket streams\n");
		goto done;
	}
	if (!stream_count) {
		stream->write_function(
				stream,
				"-ERR no matching WebSocket stream on channel %s\n",
				channel_uuid);
		goto done;
	}

	for (index = 0; index < stream_count; index++) {
		const char *error = mws_queue_outbound_message(
				stream_contexts[index],
				message,
				message_length);

		if (error) {
			last_error = error;
		} else {
			sent_stream_count++;
		}
	}
	if (sent_stream_count == stream_count) {
		stream->write_function(
				stream,
				"+OK queued_streams=%" SWITCH_SIZE_T_FMT "\n",
				sent_stream_count);
	} else {
		stream->write_function(
				stream,
				"-ERR %s queued_streams=%" SWITCH_SIZE_T_FMT
				" failed_streams=%" SWITCH_SIZE_T_FMT "\n",
				last_error,
				sent_stream_count,
				stream_count - sent_stream_count);
	}

done:
	mws_release_registered_streams(&stream_contexts, stream_count);
	if (target_session) {
		switch_core_session_rwunlock(target_session);
	}
	if (document) {
		cJSON_Delete(document);
	}
}

SWITCH_STANDARD_API(uuid_websocket_stream_api)
{
	char *command_copy = NULL;
	char *cursor;
	char *arguments[5] = { 0 };
	int argument_count = 0;
	switch_core_session_t *target_session = NULL;
	mws_stream_t **stream_contexts = NULL;
	switch_size_t stream_count = 0;
	switch_size_t index;
	uint64_t total_discarded_sample_count = 0;
	switch_size_t cleared_stream_count = 0;
	const char *stream_id = NULL;
	const char *start_url = NULL;
	switch_bool_t start_requested = SWITCH_FALSE;
	switch_bool_t stop_requested = SWITCH_FALSE;
	switch_bool_t status_requested = SWITCH_FALSE;
	switch_bool_t json_requested = SWITCH_FALSE;
	switch_bool_t valid_command = SWITCH_FALSE;

	(void) session;

	if (zstr(cmd)) {
		stream->write_function(
				stream,
				"-USAGE: uuid_websocket_stream %s\n",
				MWS_UUID_API_SYNTAX);
		goto done;
	}
	if (!(command_copy = strdup(cmd))) {
		stream->write_function(stream, "-ERR could not allocate command\n");
		goto done;
	}

	cursor = command_copy;
	arguments[0] = next_whitespace_token(&cursor);
	if (arguments[0]) {
		argument_count = 1;
		arguments[1] = next_whitespace_token(&cursor);
		if (arguments[1]) {
			if (!strcasecmp(arguments[1], "send")) {
				uuid_websocket_stream_send(arguments[0], cursor, stream);
				goto done;
			}
			if (!strcasecmp(arguments[1], "start")) {
				char *target_end;

				while (cursor && *cursor &&
						ascii_is_space((unsigned char) *cursor)) {
					cursor++;
				}
				if (cursor) {
					target_end = cursor + strlen(cursor);
					while (target_end > cursor &&
							ascii_is_space((unsigned char) target_end[-1])) {
						*--target_end = '\0';
					}
				}
				if (!zstr(cursor)) {
					arguments[2] = cursor;
					argument_count = 3;
					start_requested = SWITCH_TRUE;
					start_url = cursor;
					valid_command = SWITCH_TRUE;
				}
			} else {
				argument_count = 2 + split_whitespace_tokens(
						cursor,
						arguments + 2,
						3);
			}
		}
	}

	if (argument_count == 3 && !zstr(arguments[0]) &&
			!strcasecmp(arguments[1], "start") &&
			!zstr(arguments[2])) {
		start_requested = SWITCH_TRUE;
		start_url = arguments[2];
		valid_command = SWITCH_TRUE;
	} else if (argument_count >= 2 && argument_count <= 3 &&
			!zstr(arguments[0]) &&
			!strcasecmp(arguments[1], "stop") &&
			(argument_count == 2 || !zstr(arguments[2]))) {
		stop_requested = SWITCH_TRUE;
		stream_id = argument_count == 3 &&
				strcasecmp(arguments[2], "all") ? arguments[2] : NULL;
		valid_command = SWITCH_TRUE;
	} else if (argument_count >= 2 && !zstr(arguments[0]) &&
			!strcasecmp(arguments[1], "status")) {
		status_requested = SWITCH_TRUE;
		if (argument_count == 2) {
			valid_command = SWITCH_TRUE;
		} else if (argument_count == 3) {
			if (!strcasecmp(arguments[2], "json")) {
				json_requested = SWITCH_TRUE;
			} else if (!zstr(arguments[2]) &&
					strcasecmp(arguments[2], "all")) {
				stream_id = arguments[2];
			}
			valid_command = SWITCH_TRUE;
		} else if (argument_count == 4 &&
				!zstr(arguments[2]) &&
				strcasecmp(arguments[2], "json") &&
				!strcasecmp(arguments[3], "json")) {
			stream_id = strcasecmp(arguments[2], "all") ? arguments[2] : NULL;
			json_requested = SWITCH_TRUE;
			valid_command = SWITCH_TRUE;
		}
	} else if (argument_count >= 2 && !zstr(arguments[0]) &&
			!strcasecmp(arguments[1], "clear") &&
			(argument_count == 2 ||
			 (argument_count == 3 &&
			  !zstr(arguments[2]) &&
			  strcasecmp(arguments[2], "json")))) {
		stream_id = argument_count == 3 &&
				strcasecmp(arguments[2], "all") ? arguments[2] : NULL;
		valid_command = SWITCH_TRUE;
	}
	if (!valid_command) {
		if (argument_count > 0 &&
				!strcasecmp(arguments[argument_count - 1], "json")) {
			mws_write_json_error(
					stream,
					"usage",
					"usage",
					MWS_UUID_API_SYNTAX);
		} else {
			stream->write_function(
					stream,
					"-USAGE: uuid_websocket_stream %s\n",
					MWS_UUID_API_SYNTAX);
		}
		goto done;
	}

	target_session = switch_core_session_locate(arguments[0]);
	if (!target_session) {
		if (json_requested) {
			mws_write_json_error(
					stream,
					"channel_not_found",
					"channel_uuid",
					arguments[0]);
		} else {
			stream->write_function(
					stream,
					"-ERR channel %s was not found\n",
					arguments[0]);
		}
		goto done;
	}

	if (start_requested) {
		char started_id[SWITCH_UUID_FORMATTED_LENGTH + 1] = "";
		char start_response[256] = "";
		switch_status_t start_status = start_websocket_stream(
				target_session,
				start_url,
				started_id,
				sizeof(started_id),
				start_response,
				sizeof(start_response));

		if (start_status == SWITCH_STATUS_SUCCESS && !zstr(started_id)) {
			stream->write_function(stream, "+OK %s\n", started_id);
		} else if (!zstr(start_response)) {
			stream->write_function(stream, "%s\n", start_response);
		} else {
			stream->write_function(
					stream,
					"-ERR could not start WebSocket stream\n");
		}
		goto done;
	}

	if (mws_collect_registered_streams(
			arguments[0],
			stream_id,
			&stream_contexts,
			&stream_count) != SWITCH_STATUS_SUCCESS) {
		if (json_requested) {
			mws_write_json_error(stream, "inspection_failed", NULL, NULL);
		} else {
			stream->write_function(
					stream,
					"-ERR could not inspect WebSocket streams\n");
		}
		goto done;
	}
	if (!stream_count) {
		if (json_requested) {
			mws_write_json_error(
					stream,
					zstr(stream_id) ? "no_streams" : "stream_not_found",
					zstr(stream_id) ? "channel_uuid" : "stream_id",
					zstr(stream_id) ? arguments[0] : stream_id);
		} else {
			if (zstr(stream_id)) {
				stream->write_function(
						stream,
						"-ERR channel %s has no WebSocket stream\n",
						arguments[0]);
			} else {
				stream->write_function(
						stream,
						"-ERR stream %s was not found on channel %s\n",
						stream_id,
						arguments[0]);
			}
		}
		goto done;
	}

	if (stop_requested) {
		switch_size_t stopped_count = 0;
		switch_status_t stop_status = mws_stop_registered_streams(
				target_session,
				stream_contexts,
				stream_count,
				&stopped_count);

		if (stop_status == SWITCH_STATUS_SUCCESS &&
				stopped_count == stream_count) {
			stream->write_function(stream, "+OK\n");
		} else {
			stream->write_function(
					stream,
					"-ERR could not stop every WebSocket stream "
					"stopped_streams=%" SWITCH_SIZE_T_FMT
					" failed_streams=%" SWITCH_SIZE_T_FMT "\n",
					stopped_count,
					stream_count - stopped_count);
		}
		goto done;
	}

	if (status_requested) {
		if (json_requested) {
			cJSON *document = cJSON_CreateObject();
			cJSON *streams = cJSON_CreateArray();
			switch_status_t json_status = SWITCH_STATUS_SUCCESS;

			if (!document || !streams ||
					!cJSON_AddBoolToObject(document, "ok", 1) ||
					!cJSON_AddNumberToObject(document, "version", 1) ||
					!cJSON_AddStringToObject(
						document,
						"channel_uuid",
						arguments[0]) ||
					!cJSON_AddNumberToObject(
						document,
						"stream_count",
						(double) stream_count)) {
				json_status = SWITCH_STATUS_MEMERR;
			}
			for (index = 0;
					json_status == SWITCH_STATUS_SUCCESS &&
					index < stream_count;
					index++) {
				json_status = mws_add_stream_status_json(
						streams,
						stream_contexts[index]);
			}
			if (json_status == SWITCH_STATUS_SUCCESS) {
				cJSON_AddItemToObject(document, "streams", streams);
				streams = NULL;
				json_status = mws_write_json_document(stream, document);
			}
			if (json_status != SWITCH_STATUS_SUCCESS) {
				stream->write_function(
						stream,
						"-ERR could not build JSON status\n");
			}
			if (streams) {
				cJSON_Delete(streams);
			}
			if (document) {
				cJSON_Delete(document);
			}
		} else {
			stream->write_function(
					stream,
					"+OK streams=%" SWITCH_SIZE_T_FMT "\n",
					stream_count);
			for (index = 0; index < stream_count; index++) {
				mws_write_stream_status(stream, stream_contexts[index]);
			}
		}
		goto done;
	}

	for (index = 0; index < stream_count; index++) {
		uint64_t discarded_sample_count = 0;

		if (mws_clear_stream_worker(
				stream_contexts[index],
				&discarded_sample_count) != SWITCH_STATUS_SUCCESS) {
			continue;
		}
		total_discarded_sample_count += discarded_sample_count;
		cleared_stream_count++;
	}
	stream->write_function(
			stream,
			cleared_stream_count == stream_count ? "+OK" : "-ERR");
	stream->write_function(
			stream,
			" cleared_streams=%" SWITCH_SIZE_T_FMT
			" failed_streams=%" SWITCH_SIZE_T_FMT
			" cleared_samples=%" SWITCH_UINT64_T_FMT "\n",
			cleared_stream_count,
			stream_count - cleared_stream_count,
			total_discarded_sample_count);

done:
	mws_release_registered_streams(&stream_contexts, stream_count);
	if (target_session) {
		switch_core_session_rwunlock(target_session);
	}
	switch_safe_free(command_copy);
	return SWITCH_STATUS_SUCCESS;
}

SWITCH_STANDARD_API(websocket_stream_api)
{
	const curl_version_info_data *curl_info;
	const char *channel_to_websocket;
	const char *websocket_to_channel;
	int target_sample_rate;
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
	switch_bool_t forward_dtmf_enabled;
	switch_bool_t redact_url_query_enabled;
	switch_bool_t require_tls_enabled;
	char allowed_hosts[MWS_MAXIMUM_ALLOWED_HOSTS_BYTES];
	mws_channel_to_websocket_t channel_to_websocket_value;
	mws_websocket_to_channel_t websocket_to_channel_value;
	uint32_t configured_header_count;
	uint32_t active_streams;
	uint32_t reserved_streams;
	uint32_t connecting_streams;
	uint32_t open_streams;
	uint32_t reconnecting_streams;
	uint32_t failed_streams;
	uint64_t reconnect_attempt_count;
	uint64_t reconnect_success_count;
	uint64_t reconnect_exhausted_count;
	uint64_t transport_event_count;
	uint64_t statistics_event_count;
	uint64_t error_event_count;
	uint64_t message_event_count;
	uint64_t automatic_cleanup_request_count;
	uint64_t event_queue_dropped_count;
	unsigned int worker_queue_size;
	uint32_t transport_workers;
	uint32_t transport_workers_running;
	uint32_t transport_workers_used;
	uint32_t transport_worker_max_streams;
	uint32_t api_command_workers;
	uint32_t api_command_workers_running;
	unsigned int api_command_queue_size;
	unsigned int event_queue_size;
	unsigned int cleanup_queue_size;
	switch_bool_t worker_running;
	switch_bool_t api_command_worker_running;
	switch_bool_t event_worker_running;
	switch_bool_t cleanup_worker_running;
	switch_bool_t json_requested = SWITCH_FALSE;
	const char *cursor;
	const char *first_token = NULL;
	const char *second_token = NULL;
	size_t first_token_length = 0;
	size_t second_token_length = 0;
	bool has_first_token = false;
	bool has_second_token = false;
	bool has_extra_token = false;

	(void) session;

	if (!zstr(cmd)) {
		cursor = cmd;
		has_first_token = next_const_whitespace_token(
				&cursor,
				&first_token,
				&first_token_length);
		if (has_first_token) {
			has_second_token = next_const_whitespace_token(
					&cursor,
					&second_token,
					&second_token_length);
			if (has_second_token) {
				has_extra_token = next_const_whitespace_token(
						&cursor,
						NULL,
						NULL);
			}
		}
	}

	if (has_first_token && !has_second_token &&
			ascii_slice_is_equal(first_token, first_token_length, "reload")) {
		if (mws_load_config(SWITCH_TRUE) != SWITCH_STATUS_SUCCESS) {
			stream->write_function(
					stream,
					"-ERR configuration reload failed\n");

			return SWITCH_STATUS_SUCCESS;
		}

		stream->write_function(
				stream,
				"+OK configuration reloaded\n");

		return SWITCH_STATUS_SUCCESS;
	}

	if (has_first_token && has_second_token && !has_extra_token &&
			ascii_slice_is_equal(first_token, first_token_length, "status") &&
			ascii_slice_is_equal(second_token, second_token_length, "json")) {
		json_requested = SWITCH_TRUE;
	} else if (!has_first_token || has_second_token ||
			!ascii_slice_is_equal(first_token, first_token_length, "status")) {
		stream->write_function(
			stream,
			"-USAGE: websocket_stream %s\n",
			MWS_API_SYNTAX);

		return SWITCH_STATUS_SUCCESS;
	}

	curl_info = curl_version_info(CURLVERSION_NOW);

	switch_mutex_lock(mws_globals.config_mutex);

	target_sample_rate = mws_globals.config.target_sample_rate;
	channel_to_websocket_value = mws_globals.config.channel_to_websocket;
	websocket_to_channel_value = mws_globals.config.websocket_to_channel;
	reconnect_attempts = mws_globals.config.reconnect_attempts;
	reconnect_delay_ms = mws_globals.config.reconnect_delay_ms;
	connect_timeout_ms = mws_globals.config.connect_timeout_ms;
	tcp_keepalive_enabled = mws_globals.config.tcp_keepalive_enabled;
	ping_interval_ms = mws_globals.config.ping_interval_ms;
	pong_timeout_ms = mws_globals.config.pong_timeout_ms;
	configured_header_count = mws_globals.configured_header_count;
	statistics_interval_ms = mws_globals.config.statistics_interval_ms;
	configured_transport_workers = mws_globals.config.configured_transport_workers;
	configured_api_command_workers = mws_globals.config.configured_api_command_workers;
	maximum_streams = mws_globals.config.maximum_streams;
	maximum_streams_per_channel = mws_globals.config.maximum_streams_per_channel;
	maximum_http_headers = mws_globals.config.maximum_http_headers;
	maximum_http_header_bytes = mws_globals.config.maximum_http_header_bytes;
	maximum_start_variables = mws_globals.config.maximum_start_variables;
	maximum_start_variable_bytes = mws_globals.config.maximum_start_variable_bytes;
	maximum_start_message_bytes = mws_globals.config.maximum_start_message_bytes;
	maximum_api_response_bytes = mws_globals.config.maximum_api_response_bytes;
	api_commands_enabled = mws_globals.config.api_commands_enabled;
	forward_dtmf_enabled = mws_globals.config.forward_dtmf;
	redact_url_query_enabled = mws_globals.config.redact_url_query;
	require_tls_enabled = mws_globals.config.require_tls;
	switch_copy_string(
			allowed_hosts,
			mws_globals.config.allowed_hosts,
			sizeof(allowed_hosts));

	switch_mutex_unlock(mws_globals.config_mutex);

	channel_to_websocket = switch_xml_config_enum_int2str(
			mws_channel_to_websocket_options,
			channel_to_websocket_value);
	websocket_to_channel = switch_xml_config_enum_int2str(
			mws_websocket_to_channel_options,
			websocket_to_channel_value);

	switch_mutex_lock(mws_globals.streams_mutex);
	active_streams = mws_globals.active_streams;
	reserved_streams = mws_globals.reserved_streams;
	switch_mutex_unlock(mws_globals.streams_mutex);

	transport_workers = mws_globals.transport_worker_count;
	transport_workers_running = 0;
	transport_workers_used = 0;
	transport_worker_max_streams = 0;
	worker_queue_size = 0;
	{
		uint32_t index;

		for (index = 0; index < transport_workers; index++) {
			mws_transport_worker_t *worker =
					&mws_globals.transport_workers[index];
			uint32_t assigned_streams;

			switch_mutex_lock(worker->mutex);
			if (worker->running) {
				transport_workers_running++;
			}
			assigned_streams = worker->assigned_streams;
			switch_mutex_unlock(worker->mutex);
			if (assigned_streams) {
				transport_workers_used++;
			}
			if (assigned_streams > transport_worker_max_streams) {
				transport_worker_max_streams = assigned_streams;
			}
			worker_queue_size += switch_queue_size(worker->commands);
		}
	}
	worker_running = transport_workers_running == transport_workers;
	switch_mutex_lock(mws_globals.worker_mutex);
	connecting_streams = mws_globals.connecting_streams;
	open_streams = mws_globals.open_streams;
	reconnecting_streams = mws_globals.reconnecting_streams;
	failed_streams = mws_globals.failed_streams;
	switch_mutex_unlock(mws_globals.worker_mutex);
	reconnect_attempt_count = atomic_load_explicit(
			&mws_globals.reconnect_attempt_count,
			memory_order_relaxed);
	reconnect_success_count = atomic_load_explicit(
			&mws_globals.reconnect_success_count,
			memory_order_relaxed);
	reconnect_exhausted_count = atomic_load_explicit(
			&mws_globals.reconnect_exhausted_count,
			memory_order_relaxed);
	transport_event_count = atomic_load_explicit(
			&mws_globals.transport_event_count,
			memory_order_relaxed);
	statistics_event_count = atomic_load_explicit(
			&mws_globals.statistics_event_count,
			memory_order_relaxed);
	error_event_count = atomic_load_explicit(
			&mws_globals.error_event_count,
			memory_order_relaxed);
	message_event_count = atomic_load_explicit(
			&mws_globals.message_event_count,
			memory_order_relaxed);
	automatic_cleanup_request_count = atomic_load_explicit(
			&mws_globals.automatic_cleanup_request_count,
			memory_order_relaxed);
	event_queue_dropped_count = atomic_load_explicit(
			&mws_globals.event_queue_dropped_count,
			memory_order_relaxed);

	switch_mutex_lock(mws_globals.api_command_worker_mutex);
	api_command_workers = mws_globals.api_command_worker_count;
	api_command_workers_running = mws_globals.api_command_workers_running;
	switch_mutex_unlock(mws_globals.api_command_worker_mutex);
	api_command_worker_running = api_command_workers > 0 &&
			api_command_workers_running == api_command_workers;
	api_command_queue_size = switch_queue_size(mws_globals.api_command_tasks);
	switch_mutex_lock(mws_globals.event_worker_mutex);
	event_worker_running = mws_globals.event_worker_running;
	switch_mutex_unlock(mws_globals.event_worker_mutex);
	event_queue_size = switch_queue_size(mws_globals.event_tasks);
	switch_mutex_lock(mws_globals.cleanup_worker_mutex);
	cleanup_worker_running = mws_globals.cleanup_worker_running;
	cleanup_queue_size = switch_queue_size(mws_globals.cleanup_tasks) +
			mws_globals.pending_detached_cleanup_count +
			mws_globals.pending_callback_hold_count;
	switch_mutex_unlock(mws_globals.cleanup_worker_mutex);

	if (json_requested) {
		cJSON *document = cJSON_CreateObject();
		switch_status_t json_status = SWITCH_STATUS_SUCCESS;

		if (!document ||
				!cJSON_AddBoolToObject(document, "ok", 1) ||
				!cJSON_AddNumberToObject(document, "version", 1) ||
				!cJSON_AddStringToObject(
					document,
					"module",
					"mod_websocket_stream") ||
				!cJSON_AddStringToObject(document, "state", "loaded") ||
				!cJSON_AddStringToObject(document, "build_id", MWS_BUILD_ID) ||
				!cJSON_AddStringToObject(
					document,
					"curl_version",
					curl_info ? curl_info->version : "unknown") ||
				!cJSON_AddNumberToObject(
					document,
					"target_rate_hz",
					target_sample_rate) ||
				!cJSON_AddStringToObject(
					document,
					"channel_to_websocket",
					channel_to_websocket ? channel_to_websocket : "unknown") ||
				!cJSON_AddStringToObject(
					document,
					"websocket_to_channel",
					websocket_to_channel ? websocket_to_channel : "unknown") ||
				!cJSON_AddNumberToObject(
					document,
					"reconnect_attempts",
					reconnect_attempts) ||
				!cJSON_AddNumberToObject(
					document,
					"reconnect_delay_ms",
					reconnect_delay_ms) ||
				!cJSON_AddNumberToObject(
					document,
					"connect_timeout_ms",
					connect_timeout_ms) ||
				!cJSON_AddBoolToObject(
					document,
					"tcp_keepalive",
					tcp_keepalive_enabled ? 1 : 0) ||
				!cJSON_AddNumberToObject(
					document,
					"ping_interval_ms",
					ping_interval_ms) ||
				!cJSON_AddNumberToObject(
					document,
					"pong_timeout_ms",
					pong_timeout_ms) ||
				!cJSON_AddNumberToObject(
					document,
					"configured_headers",
					configured_header_count) ||
				!cJSON_AddNumberToObject(
					document,
					"statistics_interval_ms",
					statistics_interval_ms) ||
				!cJSON_AddNumberToObject(
					document,
					"configured_transport_workers",
					configured_transport_workers) ||
				!cJSON_AddNumberToObject(
					document,
					"transport_workers",
					transport_workers) ||
				!cJSON_AddNumberToObject(
					document,
					"transport_workers_running",
					transport_workers_running) ||
				!cJSON_AddNumberToObject(
					document,
					"transport_workers_used",
					transport_workers_used) ||
				!cJSON_AddNumberToObject(
					document,
					"transport_worker_max_streams",
					transport_worker_max_streams) ||
				!cJSON_AddNumberToObject(
					document,
					"hard_maximum_transport_workers",
					MWS_HARD_MAXIMUM_TRANSPORT_WORKERS) ||
				!cJSON_AddNumberToObject(
					document,
					"configured_api_command_workers",
					configured_api_command_workers) ||
				!cJSON_AddNumberToObject(
					document,
					"api_command_workers",
					api_command_workers) ||
				!cJSON_AddNumberToObject(
					document,
					"api_command_workers_running",
					api_command_workers_running) ||
				!cJSON_AddNumberToObject(
					document,
					"hard_maximum_api_command_workers",
					MWS_HARD_MAXIMUM_API_COMMAND_WORKERS) ||
				!cJSON_AddNumberToObject(
					document,
					"active_streams",
					active_streams) ||
				!cJSON_AddNumberToObject(
					document,
					"reserved_streams",
					reserved_streams) ||
				!cJSON_AddNumberToObject(
					document,
					"maximum_streams",
					maximum_streams) ||
				!cJSON_AddNumberToObject(
					document,
					"maximum_streams_per_channel",
					maximum_streams_per_channel) ||
				!cJSON_AddNumberToObject(
					document,
					"maximum_http_headers",
					maximum_http_headers) ||
				!cJSON_AddNumberToObject(
					document,
					"maximum_http_header_bytes",
					maximum_http_header_bytes) ||
				!cJSON_AddNumberToObject(
					document,
					"maximum_start_variables",
					maximum_start_variables) ||
				!cJSON_AddNumberToObject(
					document,
					"maximum_start_variable_bytes",
					maximum_start_variable_bytes) ||
				!cJSON_AddNumberToObject(
					document,
					"maximum_start_message_bytes",
					maximum_start_message_bytes) ||
				!cJSON_AddNumberToObject(
					document,
					"maximum_api_response_bytes",
					maximum_api_response_bytes) ||
				!cJSON_AddBoolToObject(
					document,
					"api_commands",
					api_commands_enabled ? 1 : 0) ||
				!cJSON_AddBoolToObject(
					document,
					"forward_dtmf",
					forward_dtmf_enabled ? 1 : 0) ||
				!cJSON_AddBoolToObject(
					document,
					"redact_url_query",
					redact_url_query_enabled ? 1 : 0) ||
				!cJSON_AddBoolToObject(
					document,
					"require_tls",
					require_tls_enabled ? 1 : 0) ||
				!cJSON_AddStringToObject(
					document,
					"allowed_hosts",
					allowed_hosts) ||
				!cJSON_AddNumberToObject(
					document,
					"hard_maximum_streams",
					MWS_HARD_MAXIMUM_STREAMS) ||
				!cJSON_AddNumberToObject(
					document,
					"hard_maximum_streams_per_channel",
					MWS_HARD_MAXIMUM_STREAMS_PER_CHANNEL) ||
				!cJSON_AddNumberToObject(
					document,
					"hard_maximum_http_headers",
					MWS_HARD_MAXIMUM_HTTP_HEADERS) ||
				!cJSON_AddNumberToObject(
					document,
					"hard_maximum_http_header_bytes",
					MWS_HARD_MAXIMUM_HTTP_HEADER_BYTES) ||
				!cJSON_AddNumberToObject(
					document,
					"hard_maximum_start_variables",
					MWS_HARD_MAXIMUM_START_VARIABLES) ||
				!cJSON_AddNumberToObject(
					document,
					"hard_maximum_start_variable_bytes",
					MWS_HARD_MAXIMUM_START_VARIABLE_BYTES) ||
				!cJSON_AddNumberToObject(
					document,
					"hard_maximum_start_message_bytes",
					MWS_HARD_MAXIMUM_START_MESSAGE_BYTES) ||
				!cJSON_AddNumberToObject(
					document,
					"hard_maximum_api_response_bytes",
					MWS_HARD_MAXIMUM_API_RESPONSE_BYTES) ||
				!cJSON_AddStringToObject(
					document,
					"worker",
					worker_running ? "running" : "stopped") ||
				!cJSON_AddNumberToObject(
					document,
					"worker_queue",
					worker_queue_size) ||
				!cJSON_AddStringToObject(
					document,
					"api_worker",
					api_command_worker_running ? "running" : "stopped") ||
				!cJSON_AddNumberToObject(
					document,
					"api_queue",
					api_command_queue_size) ||
				!cJSON_AddStringToObject(
					document,
					"event_worker",
					event_worker_running ? "running" : "stopped") ||
				!cJSON_AddNumberToObject(
					document,
					"event_queue",
					event_queue_size) ||
				!cJSON_AddNumberToObject(
					document,
					"event_queue_dropped",
					(double) event_queue_dropped_count) ||
				!cJSON_AddStringToObject(
					document,
					"cleanup_worker",
					cleanup_worker_running ? "running" : "stopped") ||
				!cJSON_AddNumberToObject(
					document,
					"cleanup_queue",
					cleanup_queue_size) ||
				!cJSON_AddNumberToObject(
					document,
					"connections_connecting",
					connecting_streams) ||
				!cJSON_AddNumberToObject(
					document,
					"connections_open",
					open_streams) ||
				!cJSON_AddNumberToObject(
					document,
					"connections_reconnecting",
					reconnecting_streams) ||
				!cJSON_AddNumberToObject(
					document,
					"connections_failed",
					failed_streams) ||
				!cJSON_AddNumberToObject(
					document,
					"transport_events",
					(double) transport_event_count) ||
				!cJSON_AddNumberToObject(
					document,
					"statistics_events",
					(double) statistics_event_count) ||
				!cJSON_AddNumberToObject(
					document,
					"error_events",
					(double) error_event_count) ||
				!cJSON_AddNumberToObject(
					document,
					"message_events",
					(double) message_event_count) ||
				!cJSON_AddNumberToObject(
					document,
					"automatic_cleanup_requests",
					(double) automatic_cleanup_request_count) ||
				!cJSON_AddNumberToObject(
					document,
					"reconnect_attempts_total",
					(double) reconnect_attempt_count) ||
				!cJSON_AddNumberToObject(
					document,
					"reconnect_successes",
					(double) reconnect_success_count) ||
				!cJSON_AddNumberToObject(
					document,
					"reconnect_exhausted",
					(double) reconnect_exhausted_count)) {
			json_status = SWITCH_STATUS_MEMERR;
		} else {
			json_status = mws_write_json_document(stream, document);
		}
		if (document) {
			cJSON_Delete(document);
		}
		if (json_status != SWITCH_STATUS_SUCCESS) {
			stream->write_function(
					stream,
					"-ERR could not build JSON status\n");
		}
		return SWITCH_STATUS_SUCCESS;
	}

	stream->write_function(
			stream,
			"+OK module=mod_websocket_stream state=loaded "
			"build_id=%s curl=%s target_rate_hz=%d "
			"channel_to_websocket=%s websocket_to_channel=%s "
			"reconnect_attempts=%d reconnect_delay_ms=%d "
			"connect_timeout_ms=%d tcp_keepalive=%s "
			"ping_interval_ms=%d pong_timeout_ms=%d "
			"configured_headers=%u statistics_interval_ms=%d "
			"configured_transport_workers=%d transport_workers=%u "
			"transport_workers_running=%u transport_workers_used=%u "
			"transport_worker_max_streams=%u "
			"hard_maximum_transport_workers=%u "
			"configured_api_command_workers=%d api_command_workers=%u "
			"api_command_workers_running=%u "
			"hard_maximum_api_command_workers=%u "
			"active_streams=%u reserved_streams=%u "
			"maximum_streams=%d hard_maximum_streams=%u "
			"maximum_streams_per_channel=%d "
			"hard_maximum_streams_per_channel=%u "
			"maximum_http_headers=%d hard_maximum_http_headers=%u "
			"maximum_http_header_bytes=%d "
			"hard_maximum_http_header_bytes=%u "
			"maximum_start_variables=%d "
			"hard_maximum_start_variables=%u "
			"maximum_start_variable_bytes=%d "
			"hard_maximum_start_variable_bytes=%u "
			"maximum_start_message_bytes=%d "
			"hard_maximum_start_message_bytes=%u "
			"maximum_api_response_bytes=%d "
			"hard_maximum_api_response_bytes=%u "
			"api_commands=%s forward_dtmf=%s "
			"redact_url_query=%s require_tls=%s allowed_hosts_configured=%s "
			"worker=%s worker_queue=%u api_worker=%s api_queue=%u "
			"event_worker=%s event_queue=%u "
			"event_queue_dropped=%" SWITCH_UINT64_T_FMT " "
			"cleanup_worker=%s cleanup_queue=%u "
			"connections_connecting=%u "
			"connections_open=%u connections_reconnecting=%u "
			"connections_failed=%u "
			"transport_events=%" SWITCH_UINT64_T_FMT " "
			"statistics_events=%" SWITCH_UINT64_T_FMT " "
			"error_events=%" SWITCH_UINT64_T_FMT " "
			"message_events=%" SWITCH_UINT64_T_FMT " "
			"automatic_cleanup_requests=%" SWITCH_UINT64_T_FMT " "
			"reconnect_attempts_total=%" SWITCH_UINT64_T_FMT " "
			"reconnect_successes=%" SWITCH_UINT64_T_FMT " "
			"reconnect_exhausted=%" SWITCH_UINT64_T_FMT "\n",
			MWS_BUILD_ID,
			curl_info ? curl_info->version : "unknown",
			target_sample_rate,
			channel_to_websocket ? channel_to_websocket : "unknown",
			websocket_to_channel ? websocket_to_channel : "unknown",
			reconnect_attempts,
			reconnect_delay_ms,
			connect_timeout_ms,
			tcp_keepalive_enabled ? "true" : "false",
			ping_interval_ms,
			pong_timeout_ms,
			configured_header_count,
			statistics_interval_ms,
			configured_transport_workers,
			transport_workers,
			transport_workers_running,
			transport_workers_used,
			transport_worker_max_streams,
			MWS_HARD_MAXIMUM_TRANSPORT_WORKERS,
			configured_api_command_workers,
			api_command_workers,
			api_command_workers_running,
			MWS_HARD_MAXIMUM_API_COMMAND_WORKERS,
			active_streams,
			reserved_streams,
			maximum_streams,
			MWS_HARD_MAXIMUM_STREAMS,
			maximum_streams_per_channel,
			MWS_HARD_MAXIMUM_STREAMS_PER_CHANNEL,
			maximum_http_headers,
			MWS_HARD_MAXIMUM_HTTP_HEADERS,
			maximum_http_header_bytes,
			MWS_HARD_MAXIMUM_HTTP_HEADER_BYTES,
			maximum_start_variables,
			MWS_HARD_MAXIMUM_START_VARIABLES,
			maximum_start_variable_bytes,
			MWS_HARD_MAXIMUM_START_VARIABLE_BYTES,
			maximum_start_message_bytes,
			MWS_HARD_MAXIMUM_START_MESSAGE_BYTES,
			maximum_api_response_bytes,
			MWS_HARD_MAXIMUM_API_RESPONSE_BYTES,
			api_commands_enabled ? "true" : "false",
			forward_dtmf_enabled ? "true" : "false",
			redact_url_query_enabled ? "true" : "false",
			require_tls_enabled ? "true" : "false",
			allowed_hosts[0] != '\0' ? "true" : "false",
			worker_running ? "running" : "stopped",
			worker_queue_size,
			api_command_worker_running ? "running" : "stopped",
			api_command_queue_size,
			event_worker_running ? "running" : "stopped",
			event_queue_size,
			event_queue_dropped_count,
			cleanup_worker_running ? "running" : "stopped",
			cleanup_queue_size,
			connecting_streams,
			open_streams,
			reconnecting_streams,
			failed_streams,
			transport_event_count,
			statistics_event_count,
			error_event_count,
			message_event_count,
			automatic_cleanup_request_count,
			reconnect_attempt_count,
			reconnect_success_count,
			reconnect_exhausted_count);

	return SWITCH_STATUS_SUCCESS;
}

void mws_register_interfaces(
		switch_loadable_module_interface_t **module_interface)
{
	switch_application_interface_t *app_interface;
	switch_api_interface_t *api_interface;

	SWITCH_ADD_API(
			api_interface,
			"websocket_stream",
			"WebSocket stream module status",
			websocket_stream_api,
			MWS_API_SYNTAX);

	SWITCH_ADD_API(
			api_interface,
			"uuid_websocket_stream",
			"Control a channel WebSocket stream",
			uuid_websocket_stream_api,
			MWS_UUID_API_SYNTAX);

	SWITCH_ADD_APP(
			app_interface,
			"websocket_stream",
			"Stream channel audio over WebSocket",
			"Stream channel audio over a bidirectional WebSocket connection",
			websocket_stream_app,
			MWS_APP_SYNTAX,
			SAF_MEDIA_TAP);

	SWITCH_ADD_APP(
			app_interface,
			"websocket_stream_session",
			"Run a blocking WebSocket media stream session",
			"Block dialplan execution while streaming audio over WebSocket "
			"until the stream closes or the channel hangs up",
			websocket_stream_session_app,
			MWS_APP_SYNTAX,
			SAF_NONE);

	SWITCH_ADD_APP(
			app_interface,
			"websocket_stream_stop",
			"Stop a channel WebSocket stream",
			"Stop the channel's WebSocket stream without ending the call",
			websocket_stream_stop_app,
			MWS_STOP_APP_SYNTAX,
			SAF_SUPPORT_NOMEDIA);
}
