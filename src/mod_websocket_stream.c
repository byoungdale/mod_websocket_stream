#include "mws_internal.h"

SWITCH_MODULE_LOAD_FUNCTION(mod_websocket_stream_load);
SWITCH_MODULE_SHUTDOWN_FUNCTION(mod_websocket_stream_shutdown);

SWITCH_MODULE_DEFINITION(
	mod_websocket_stream,
	mod_websocket_stream_load,
	mod_websocket_stream_shutdown,
	NULL);

mws_globals_t mws_globals;

SWITCH_MODULE_LOAD_FUNCTION(mod_websocket_stream_load)
{
	const curl_version_info_data *curl_info =
			curl_version_info(CURLVERSION_NOW);
	CURLcode curl_result;

	memset(&mws_globals, 0, sizeof(mws_globals));
	atomic_init(&mws_globals.event_queue_dropped_count, 0);
	atomic_init(&mws_globals.next_terminal_sequence, 1);
	atomic_init(&mws_globals.pending_automatic_cleanups, 0);
	atomic_init(&mws_globals.reconnect_attempt_count, 0);
	atomic_init(&mws_globals.reconnect_success_count, 0);
	atomic_init(&mws_globals.reconnect_exhausted_count, 0);
	atomic_init(&mws_globals.transport_event_count, 0);
	atomic_init(&mws_globals.statistics_event_count, 0);
	atomic_init(&mws_globals.error_event_count, 0);
	atomic_init(&mws_globals.message_event_count, 0);
	atomic_init(&mws_globals.automatic_cleanup_request_count, 0);

	if (!curl_info || curl_info->version_num < MWS_MINIMUM_CURL_VERSION) {
		switch_log_printf(
				SWITCH_CHANNEL_LOG,
				SWITCH_LOG_CRIT,
				"mod_websocket_stream requires libcurl >= 8.21.0 at runtime\n");
		return SWITCH_STATUS_FALSE;
	}

	if (!(curl_info->features & CURL_VERSION_ASYNCHDNS)) {
		switch_log_printf(
				SWITCH_CHANNEL_LOG,
				SWITCH_LOG_CRIT,
				"mod_websocket_stream requires libcurl asynchronous DNS "
				"support\n");
		return SWITCH_STATUS_FALSE;
	}

	if (switch_mutex_init(
				&mws_globals.config_mutex,
				SWITCH_MUTEX_UNNESTED,
				pool) != SWITCH_STATUS_SUCCESS) {
		switch_log_printf(
				SWITCH_CHANNEL_LOG,
				SWITCH_LOG_CRIT,
				"Could not create configuration mutex\n");
		return SWITCH_STATUS_FALSE;
	}

	if (switch_mutex_init(
				&mws_globals.streams_mutex,
				SWITCH_MUTEX_UNNESTED,
				pool) != SWITCH_STATUS_SUCCESS) {
		switch_log_printf(
				SWITCH_CHANNEL_LOG,
				SWITCH_LOG_CRIT,
				"Could not create active streams mutex\n");
		return SWITCH_STATUS_FALSE;
	}

	if (switch_core_hash_init(&mws_globals.stream_index) !=
			SWITCH_STATUS_SUCCESS) {
		switch_log_printf(
				SWITCH_CHANNEL_LOG,
				SWITCH_LOG_CRIT,
				"Could not create active stream index\n");
		return SWITCH_STATUS_FALSE;
	}

	if (mws_load_config(SWITCH_FALSE) != SWITCH_STATUS_SUCCESS) {
		switch_core_hash_destroy(&mws_globals.stream_index);
		return SWITCH_STATUS_FALSE;
	}

	curl_result = curl_global_init(CURL_GLOBAL_DEFAULT);
	if (curl_result != CURLE_OK) {
		switch_log_printf(
				SWITCH_CHANNEL_LOG,
				SWITCH_LOG_CRIT,
				"Could not initialize libcurl: %s\n",
				curl_easy_strerror(curl_result));
		mws_cleanup_config();
		switch_core_hash_destroy(&mws_globals.stream_index);
		return SWITCH_STATUS_FALSE;
	}

	if (switch_event_reserve_subclass(MWS_TRANSPORT_EVENT_SUBCLASS) !=
			SWITCH_STATUS_SUCCESS) {
		switch_log_printf(
				SWITCH_CHANNEL_LOG,
				SWITCH_LOG_CRIT,
				"Could not reserve FreeSWITCH event subclass %s\n",
				MWS_TRANSPORT_EVENT_SUBCLASS);
		curl_global_cleanup();
		mws_cleanup_config();
		switch_core_hash_destroy(&mws_globals.stream_index);
		return SWITCH_STATUS_FALSE;
	}
	if (switch_event_reserve_subclass(MWS_STATISTICS_EVENT_SUBCLASS) !=
			SWITCH_STATUS_SUCCESS) {
		switch_log_printf(
				SWITCH_CHANNEL_LOG,
				SWITCH_LOG_CRIT,
				"Could not reserve FreeSWITCH event subclass %s\n",
				MWS_STATISTICS_EVENT_SUBCLASS);
		switch_event_free_subclass(MWS_TRANSPORT_EVENT_SUBCLASS);
		curl_global_cleanup();
		mws_cleanup_config();
		switch_core_hash_destroy(&mws_globals.stream_index);
		return SWITCH_STATUS_FALSE;
	}
	if (switch_event_reserve_subclass(MWS_ERROR_EVENT_SUBCLASS) !=
			SWITCH_STATUS_SUCCESS) {
		switch_log_printf(
				SWITCH_CHANNEL_LOG,
				SWITCH_LOG_CRIT,
				"Could not reserve FreeSWITCH event subclass %s\n",
				MWS_ERROR_EVENT_SUBCLASS);
		switch_event_free_subclass(MWS_STATISTICS_EVENT_SUBCLASS);
		switch_event_free_subclass(MWS_TRANSPORT_EVENT_SUBCLASS);
		curl_global_cleanup();
		mws_cleanup_config();
		switch_core_hash_destroy(&mws_globals.stream_index);
		return SWITCH_STATUS_FALSE;
	}
	if (switch_event_reserve_subclass(MWS_MESSAGE_EVENT_SUBCLASS) !=
			SWITCH_STATUS_SUCCESS) {
		switch_log_printf(
				SWITCH_CHANNEL_LOG,
				SWITCH_LOG_CRIT,
				"Could not reserve FreeSWITCH event subclass %s\n",
				MWS_MESSAGE_EVENT_SUBCLASS);
		switch_event_free_subclass(MWS_ERROR_EVENT_SUBCLASS);
		switch_event_free_subclass(MWS_STATISTICS_EVENT_SUBCLASS);
		switch_event_free_subclass(MWS_TRANSPORT_EVENT_SUBCLASS);
		curl_global_cleanup();
		mws_cleanup_config();
		switch_core_hash_destroy(&mws_globals.stream_index);
		return SWITCH_STATUS_FALSE;
	}

	if (mws_start_event_worker(pool) != SWITCH_STATUS_SUCCESS) {
		switch_log_printf(
				SWITCH_CHANNEL_LOG,
				SWITCH_LOG_CRIT,
				"Could not start FreeSWITCH event worker\n");
		switch_event_free_subclass(MWS_MESSAGE_EVENT_SUBCLASS);
		switch_event_free_subclass(MWS_ERROR_EVENT_SUBCLASS);
		switch_event_free_subclass(MWS_STATISTICS_EVENT_SUBCLASS);
		switch_event_free_subclass(MWS_TRANSPORT_EVENT_SUBCLASS);
		curl_global_cleanup();
		mws_cleanup_config();
		return SWITCH_STATUS_FALSE;
	}

	if (mws_start_api_command_worker(pool) != SWITCH_STATUS_SUCCESS) {
		switch_log_printf(
				SWITCH_CHANNEL_LOG,
				SWITCH_LOG_CRIT,
				"Could not start FreeSWITCH API command worker\n");
		(void) mws_stop_event_worker();
		switch_event_free_subclass(MWS_MESSAGE_EVENT_SUBCLASS);
		switch_event_free_subclass(MWS_ERROR_EVENT_SUBCLASS);
		switch_event_free_subclass(MWS_STATISTICS_EVENT_SUBCLASS);
		switch_event_free_subclass(MWS_TRANSPORT_EVENT_SUBCLASS);
		curl_global_cleanup();
		mws_cleanup_config();
		switch_core_hash_destroy(&mws_globals.stream_index);
		return SWITCH_STATUS_FALSE;
	}

	if (mws_start_cleanup_worker(pool) != SWITCH_STATUS_SUCCESS) {
		switch_log_printf(
				SWITCH_CHANNEL_LOG,
				SWITCH_LOG_CRIT,
				"Could not start automatic stream cleanup worker\n");
		(void) mws_stop_api_command_worker();
		(void) mws_stop_event_worker();
		switch_event_free_subclass(MWS_MESSAGE_EVENT_SUBCLASS);
		switch_event_free_subclass(MWS_ERROR_EVENT_SUBCLASS);
		switch_event_free_subclass(MWS_STATISTICS_EVENT_SUBCLASS);
		switch_event_free_subclass(MWS_TRANSPORT_EVENT_SUBCLASS);
		curl_global_cleanup();
		mws_cleanup_config();
		switch_core_hash_destroy(&mws_globals.stream_index);
		return SWITCH_STATUS_FALSE;
	}

	if (mws_start_transport_workers(pool) != SWITCH_STATUS_SUCCESS) {
		switch_log_printf(
				SWITCH_CHANNEL_LOG,
				SWITCH_LOG_CRIT,
				"Could not start WebSocket transport worker\n");
		(void) mws_stop_cleanup_worker();
		(void) mws_stop_api_command_worker();
		(void) mws_stop_event_worker();
		switch_event_free_subclass(MWS_MESSAGE_EVENT_SUBCLASS);
		switch_event_free_subclass(MWS_ERROR_EVENT_SUBCLASS);
		switch_event_free_subclass(MWS_STATISTICS_EVENT_SUBCLASS);
		switch_event_free_subclass(MWS_TRANSPORT_EVENT_SUBCLASS);
		curl_global_cleanup();
		mws_cleanup_config();
		switch_core_hash_destroy(&mws_globals.stream_index);
		return SWITCH_STATUS_FALSE;
	}

	*module_interface =
			switch_loadable_module_create_module_interface(pool, modname);
	mws_register_interfaces(module_interface);

	switch_log_printf(
			SWITCH_CHANNEL_LOG,
			SWITCH_LOG_NOTICE,
			"mod_websocket_stream scaffold loaded with libcurl %s\n",
			curl_info->version);

	return SWITCH_STATUS_SUCCESS;
}

SWITCH_MODULE_SHUTDOWN_FUNCTION(mod_websocket_stream_shutdown)
{
	switch_status_t api_worker_status;
	switch_status_t cleanup_worker_status;
	switch_status_t worker_status;
	switch_status_t event_worker_status;

	api_worker_status = mws_stop_api_command_worker();

	switch_mutex_lock(mws_globals.transport_assignment_mutex);
	mws_globals.transport_workers_stopping = SWITCH_TRUE;
	switch_mutex_unlock(mws_globals.transport_assignment_mutex);

	mws_stop_all_streams();
	cleanup_worker_status = mws_stop_cleanup_worker();
	worker_status = mws_stop_transport_workers();
	event_worker_status = mws_stop_event_worker();

	if (api_worker_status != SWITCH_STATUS_SUCCESS) {
		switch_log_printf(
				SWITCH_CHANNEL_LOG,
				SWITCH_LOG_CRIT,
				"Could not stop FreeSWITCH API command worker cleanly\n");
	}
	if (cleanup_worker_status != SWITCH_STATUS_SUCCESS) {
		switch_log_printf(
				SWITCH_CHANNEL_LOG,
				SWITCH_LOG_CRIT,
				"Could not stop automatic stream cleanup worker cleanly\n");
	}
	if (event_worker_status != SWITCH_STATUS_SUCCESS) {
		switch_log_printf(
				SWITCH_CHANNEL_LOG,
				SWITCH_LOG_CRIT,
				"Could not stop FreeSWITCH event worker cleanly\n");
	}

	if (worker_status != SWITCH_STATUS_SUCCESS ||
			api_worker_status != SWITCH_STATUS_SUCCESS ||
			cleanup_worker_status != SWITCH_STATUS_SUCCESS ||
			event_worker_status != SWITCH_STATUS_SUCCESS) {
		switch_log_printf(
				SWITCH_CHANNEL_LOG,
				SWITCH_LOG_CRIT,
				"Could not stop WebSocket transport worker cleanly\n");
		return SWITCH_STATUS_FALSE;
	}

	switch_event_free_subclass(MWS_MESSAGE_EVENT_SUBCLASS);
	switch_event_free_subclass(MWS_ERROR_EVENT_SUBCLASS);
	switch_event_free_subclass(MWS_STATISTICS_EVENT_SUBCLASS);
	switch_event_free_subclass(MWS_TRANSPORT_EVENT_SUBCLASS);
	if (mws_globals.stream_index) {
		switch_core_hash_destroy(&mws_globals.stream_index);
	}
	mws_cleanup_config();
	curl_global_cleanup();

	switch_log_printf(
			SWITCH_CHANNEL_LOG,
			SWITCH_LOG_NOTICE,
			"mod_websocket_stream scaffold unloaded\n");

	return SWITCH_STATUS_SUCCESS;
}

/* For Emacs:
 * Local Variables:
 * mode:c
 * indent-tabs-mode:t
 * tab-width:4
 * c-basic-offset:4
 * End:
 * For VIM:
 * vim:set softtabstop=4 shiftwidth=4 tabstop=4 noet:
 */
