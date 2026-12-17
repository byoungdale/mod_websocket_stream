#include "captured_audio_buffer.h"

#include <string.h>

#define MWS_CAPTURED_AUDIO_BUFFER_SNAPSHOT_ATTEMPTS 8U

static void publish_ring_state_locked(mws_captured_audio_buffer_t *buffer)
{
	atomic_fetch_add_explicit(
			&buffer->published_ring_sequence,
			1,
			memory_order_seq_cst);
	atomic_thread_fence(memory_order_seq_cst);
	atomic_store_explicit(
			&buffer->published_ring_used_bytes,
			buffer->ring_used_bytes,
			memory_order_seq_cst);
	atomic_store_explicit(
			&buffer->published_ring_capacity_bytes,
			buffer->ring_capacity_bytes,
			memory_order_relaxed);
	atomic_store_explicit(
			&buffer->published_sample_rate,
			buffer->sample_rate,
			memory_order_relaxed);
	atomic_store_explicit(
			&buffer->published_channels,
			buffer->channels,
			memory_order_relaxed);
	atomic_store_explicit(
			&buffer->published_format_generation,
			buffer->format_generation,
			memory_order_relaxed);
	atomic_fetch_add_explicit(
			&buffer->published_ring_sequence,
			1,
			memory_order_seq_cst);
}

static switch_size_t calculate_pcm_capacity_bytes(
		uint32_t sample_rate,
		uint32_t channels,
		uint32_t duration_ms)
{
	uint64_t sample_count;
	uint64_t capacity_bytes;

	if (!sample_rate || !channels || !duration_ms) {
		return 0;
	}

	sample_count = (uint64_t) sample_rate * duration_ms / 1000;
	if (sample_count > UINT64_MAX / channels / sizeof(int16_t)) {
		return 0;
	}
	capacity_bytes = sample_count * channels * sizeof(int16_t);
	if (capacity_bytes > SIZE_MAX) {
		return 0;
	}

	return (switch_size_t) capacity_bytes;
}

static void record_drop(
		mws_captured_audio_buffer_t *buffer,
		switch_size_t dropped_bytes)
{
	if (!dropped_bytes) {
		return;
	}

	atomic_fetch_add_explicit(
			&buffer->drop_event_count,
			1,
			memory_order_relaxed);
	atomic_fetch_add_explicit(
			&buffer->dropped_byte_count,
			dropped_bytes,
			memory_order_relaxed);
}

static void discard_oldest_ring_bytes(
		mws_captured_audio_buffer_t *buffer,
		switch_size_t data_length)
{
	if (data_length > buffer->ring_used_bytes) {
		data_length = buffer->ring_used_bytes;
	}

	buffer->ring_read_offset_bytes =
			(buffer->ring_read_offset_bytes + data_length) %
			buffer->ring_capacity_bytes;
	buffer->ring_used_bytes -= data_length;
}

static void write_ring(
		mws_captured_audio_buffer_t *buffer,
		const uint8_t *data,
		switch_size_t data_length)
{
	switch_size_t first_copy_length = data_length;
	switch_size_t bytes_to_end = buffer->ring_capacity_bytes -
			buffer->ring_write_offset_bytes;

	if (first_copy_length > bytes_to_end) {
		first_copy_length = bytes_to_end;
	}

	memcpy(
			buffer->ring_storage + buffer->ring_write_offset_bytes,
			data,
			first_copy_length);

	if (first_copy_length < data_length) {
		memcpy(
				buffer->ring_storage,
				data + first_copy_length,
				data_length - first_copy_length);
	}

	buffer->ring_write_offset_bytes =
			(buffer->ring_write_offset_bytes + data_length) %
			buffer->ring_capacity_bytes;
	buffer->ring_used_bytes += data_length;
}

static void store_fallback_chunk(
		mws_captured_audio_buffer_t *buffer,
		const uint8_t *data,
		switch_size_t data_length,
		uint32_t sample_rate,
		uint32_t channels)
{
	const uint8_t *write_data = data;
	switch_size_t write_length = data_length;
	switch_size_t chunk_capacity_bytes = calculate_pcm_capacity_bytes(
			sample_rate,
			channels,
			buffer->chunk_duration_ms);
	switch_size_t dropped_bytes = 0;

	if (!chunk_capacity_bytes || chunk_capacity_bytes >
			buffer->fallback_capacity_bytes) {
		record_drop(buffer, data_length);
		atomic_fetch_add_explicit(
				&buffer->fallback_drop_count,
				1,
				memory_order_relaxed);
		return;
	}

	if (switch_mutex_trylock(buffer->fallback_mutex) !=
			SWITCH_STATUS_SUCCESS) {
		record_drop(buffer, data_length);
		atomic_fetch_add_explicit(
				&buffer->fallback_drop_count,
				1,
				memory_order_relaxed);
		return;
	}

	if (write_length > chunk_capacity_bytes) {
		dropped_bytes += write_length - chunk_capacity_bytes;
		write_data += write_length - chunk_capacity_bytes;
		write_length = chunk_capacity_bytes;
	}

	if (atomic_load_explicit(&buffer->fallback_ready, memory_order_acquire)) {
		dropped_bytes += buffer->fallback_length_bytes;
		atomic_fetch_add_explicit(
				&buffer->fallback_overwrite_count,
				1,
				memory_order_relaxed);
		atomic_fetch_add_explicit(
				&buffer->fallback_overwritten_byte_count,
				buffer->fallback_length_bytes,
				memory_order_relaxed);
	}

	memcpy(buffer->fallback_storage, write_data, write_length);
	buffer->fallback_length_bytes = write_length;
	buffer->fallback_sample_rate = sample_rate;
	buffer->fallback_channels = channels;
	atomic_fetch_add_explicit(
			&buffer->fallback_store_count,
			1,
			memory_order_relaxed);
	atomic_store_explicit(
			&buffer->published_fallback_queued_bytes,
			write_length,
			memory_order_release);
	atomic_store_explicit(&buffer->fallback_ready, 1, memory_order_seq_cst);

	record_drop(buffer, dropped_bytes);
	switch_mutex_unlock(buffer->fallback_mutex);
}

static switch_size_t take_fallback_chunk(
		mws_captured_audio_buffer_t *buffer,
		uint8_t *data,
		switch_size_t data_capacity,
		uint64_t *format_generation,
		uint32_t *sample_rate,
		uint32_t *channels)
{
	switch_size_t data_length;
	switch_size_t ring_capacity_bytes;
	switch_size_t stale_bytes;

	if (switch_mutex_trylock(buffer->fallback_mutex) !=
			SWITCH_STATUS_SUCCESS) {
		return 0;
	}

	if (!atomic_load_explicit(&buffer->fallback_ready, memory_order_acquire)) {
		switch_mutex_unlock(buffer->fallback_mutex);
		return 0;
	}

	if (switch_mutex_trylock(buffer->ring_mutex) != SWITCH_STATUS_SUCCESS) {
		switch_mutex_unlock(buffer->fallback_mutex);
		return 0;
	}

	data_length = buffer->fallback_length_bytes;
	ring_capacity_bytes = calculate_pcm_capacity_bytes(
			buffer->fallback_sample_rate,
			buffer->fallback_channels,
			buffer->ring_duration_ms);

	if (!data_length || data_length > data_capacity ||
			!ring_capacity_bytes || ring_capacity_bytes >
			buffer->ring_allocation_bytes) {
		stale_bytes = buffer->ring_used_bytes;
		buffer->ring_read_offset_bytes = 0;
		buffer->ring_write_offset_bytes = 0;
		buffer->ring_used_bytes = 0;
		publish_ring_state_locked(buffer);
		switch_mutex_unlock(buffer->ring_mutex);

		if (stale_bytes) {
			atomic_fetch_add_explicit(
					&buffer->stale_ring_discarded_byte_count,
					stale_bytes,
					memory_order_relaxed);
		}
		atomic_fetch_add_explicit(
				&buffer->fallback_abandoned_byte_count,
				data_length,
				memory_order_relaxed);
		buffer->fallback_length_bytes = 0;
		atomic_store_explicit(
				&buffer->published_fallback_queued_bytes,
				0,
				memory_order_release);
		atomic_store_explicit(
				&buffer->fallback_ready,
				0,
				memory_order_release);
		switch_mutex_unlock(buffer->fallback_mutex);
		return 0;
	}

	stale_bytes = buffer->ring_used_bytes;
	buffer->ring_capacity_bytes = ring_capacity_bytes;
	buffer->ring_read_offset_bytes = 0;
	buffer->ring_write_offset_bytes = 0;
	buffer->ring_used_bytes = 0;

	if (buffer->fallback_sample_rate != buffer->sample_rate ||
			buffer->fallback_channels != buffer->channels) {
		buffer->sample_rate = buffer->fallback_sample_rate;
		buffer->channels = buffer->fallback_channels;
		buffer->format_generation++;
	}

	publish_ring_state_locked(buffer);
	*format_generation = buffer->format_generation;
	*sample_rate = buffer->sample_rate;
	*channels = buffer->channels;
	switch_mutex_unlock(buffer->ring_mutex);

	memcpy(data, buffer->fallback_storage, data_length);
	buffer->fallback_length_bytes = 0;
	if (stale_bytes) {
		atomic_fetch_add_explicit(
				&buffer->stale_ring_discarded_byte_count,
				stale_bytes,
				memory_order_relaxed);
	}
	atomic_store_explicit(
			&buffer->published_fallback_queued_bytes,
			0,
			memory_order_release);
	atomic_store_explicit(
			&buffer->fallback_ready,
			0,
			memory_order_release);
	switch_mutex_unlock(buffer->fallback_mutex);

	return data_length;
}

switch_status_t mws_captured_audio_buffer_initialize(
		mws_captured_audio_buffer_t *buffer,
		uint8_t *ring_storage,
		switch_size_t ring_allocation_bytes,
		switch_size_t initial_ring_capacity_bytes,
		uint8_t *fallback_storage,
		switch_size_t fallback_capacity_bytes,
		uint32_t initial_sample_rate,
		uint32_t initial_channels,
		uint32_t ring_duration_ms,
		uint32_t chunk_duration_ms,
		switch_memory_pool_t *pool)
{
	if (!buffer || !ring_storage || !ring_allocation_bytes ||
			!initial_ring_capacity_bytes ||
			initial_ring_capacity_bytes > ring_allocation_bytes ||
			!fallback_storage || !fallback_capacity_bytes ||
			!initial_sample_rate || !initial_channels ||
			!ring_duration_ms || !chunk_duration_ms || !pool) {
		return SWITCH_STATUS_FALSE;
	}

	memset(buffer, 0, sizeof(*buffer));
	buffer->ring_storage = ring_storage;
	buffer->ring_allocation_bytes = ring_allocation_bytes;
	buffer->ring_capacity_bytes = initial_ring_capacity_bytes;
	buffer->sample_rate = initial_sample_rate;
	buffer->channels = initial_channels;
	buffer->format_generation = 1;
	buffer->fallback_storage = fallback_storage;
	buffer->fallback_capacity_bytes = fallback_capacity_bytes;
	buffer->ring_duration_ms = ring_duration_ms;
	buffer->chunk_duration_ms = chunk_duration_ms;
	atomic_init(&buffer->fallback_ready, 0);
	atomic_init(&buffer->published_ring_sequence, 0);
	atomic_init(&buffer->published_ring_used_bytes, 0);
	atomic_init(&buffer->published_ring_capacity_bytes, initial_ring_capacity_bytes);
	atomic_init(&buffer->published_sample_rate, initial_sample_rate);
	atomic_init(&buffer->published_channels, initial_channels);
	atomic_init(&buffer->published_format_generation, 1);
	atomic_init(&buffer->published_fallback_queued_bytes, 0);
	atomic_init(&buffer->drop_event_count, 0);
	atomic_init(&buffer->dropped_byte_count, 0);
	atomic_init(&buffer->invalid_frame_count, 0);
	atomic_init(&buffer->ring_lock_contention_count, 0);
	atomic_init(&buffer->fallback_drop_count, 0);
	atomic_init(&buffer->fallback_store_count, 0);
	atomic_init(&buffer->fallback_overwrite_count, 0);
	atomic_init(&buffer->fallback_overwritten_byte_count, 0);
	atomic_init(&buffer->fallback_abandoned_byte_count, 0);
	atomic_init(&buffer->stale_ring_discarded_byte_count, 0);

	if (switch_mutex_init(
				&buffer->ring_mutex,
				SWITCH_MUTEX_UNNESTED,
				pool) != SWITCH_STATUS_SUCCESS ||
			switch_mutex_init(
				&buffer->fallback_mutex,
				SWITCH_MUTEX_UNNESTED,
				pool) != SWITCH_STATUS_SUCCESS) {
		return SWITCH_STATUS_FALSE;
	}

	return SWITCH_STATUS_SUCCESS;
}

void mws_captured_audio_buffer_write(
		mws_captured_audio_buffer_t *buffer,
		const void *data,
		switch_size_t data_length,
		uint32_t sample_rate,
		uint32_t channels)
{
	const uint8_t *write_data = (const uint8_t *) data;
	switch_size_t write_length = data_length;
	switch_size_t ring_capacity_bytes;
	switch_size_t pcm_frame_size;
	switch_size_t dropped_bytes = 0;

	if (!buffer || !buffer->ring_storage || !data || !data_length) {
		return;
	}

	ring_capacity_bytes = calculate_pcm_capacity_bytes(
			sample_rate,
			channels,
			buffer->ring_duration_ms);
	if (!ring_capacity_bytes || ring_capacity_bytes >
			buffer->ring_allocation_bytes) {
		mws_captured_audio_buffer_record_invalid_frame(buffer);
		record_drop(buffer, data_length);
		return;
	}

	pcm_frame_size = channels * sizeof(int16_t);
	if (!pcm_frame_size || data_length % pcm_frame_size) {
		mws_captured_audio_buffer_record_invalid_frame(buffer);
		record_drop(buffer, data_length);
		return;
	}

	if (atomic_load_explicit(&buffer->fallback_ready, memory_order_acquire)) {
		store_fallback_chunk(
				buffer,
				write_data,
				write_length,
				sample_rate,
				channels);
		return;
	}

	if (switch_mutex_trylock(buffer->ring_mutex) != SWITCH_STATUS_SUCCESS) {
		atomic_fetch_add_explicit(
				&buffer->ring_lock_contention_count,
				1,
				memory_order_relaxed);
		store_fallback_chunk(
				buffer,
				write_data,
				write_length,
				sample_rate,
				channels);
		return;
	}

	if (sample_rate != buffer->sample_rate || channels != buffer->channels) {
		dropped_bytes = buffer->ring_used_bytes;
		buffer->ring_capacity_bytes = ring_capacity_bytes;
		buffer->ring_read_offset_bytes = 0;
		buffer->ring_write_offset_bytes = 0;
		buffer->ring_used_bytes = 0;
		buffer->sample_rate = sample_rate;
		buffer->channels = channels;
		buffer->format_generation++;
	}

	if (write_length > buffer->ring_capacity_bytes) {
		dropped_bytes += buffer->ring_used_bytes + write_length -
				buffer->ring_capacity_bytes;
		write_data += write_length - buffer->ring_capacity_bytes;
		write_length = buffer->ring_capacity_bytes;
		buffer->ring_read_offset_bytes = 0;
		buffer->ring_write_offset_bytes = 0;
		buffer->ring_used_bytes = 0;
	}

	if (buffer->ring_capacity_bytes - buffer->ring_used_bytes < write_length) {
		switch_size_t bytes_to_drop = write_length -
				(buffer->ring_capacity_bytes - buffer->ring_used_bytes);

		discard_oldest_ring_bytes(buffer, bytes_to_drop);
		dropped_bytes += bytes_to_drop;
	}

	write_ring(buffer, write_data, write_length);
	publish_ring_state_locked(buffer);
	record_drop(buffer, dropped_bytes);
	switch_mutex_unlock(buffer->ring_mutex);
}

switch_size_t mws_captured_audio_buffer_read(
		mws_captured_audio_buffer_t *buffer,
		uint8_t *data,
		switch_size_t data_capacity,
		uint64_t *format_generation,
		uint32_t *sample_rate,
		uint32_t *channels)
{
	switch_size_t data_length;
	switch_size_t first_copy_length;
	switch_size_t bytes_to_end;
	switch_size_t chunk_capacity_bytes;
	switch_size_t pcm_frame_size;
	switch_size_t fallback_chunk_length;

	if (!buffer || !data || !data_capacity || !format_generation ||
			!sample_rate || !channels) {
		return 0;
	}

	if (atomic_load_explicit(&buffer->fallback_ready, memory_order_acquire)) {
		fallback_chunk_length = take_fallback_chunk(
				buffer,
				data,
				data_capacity,
				format_generation,
				sample_rate,
				channels);
		if (fallback_chunk_length ||
				atomic_load_explicit(
						&buffer->fallback_ready,
						memory_order_acquire)) {
			return fallback_chunk_length;
		}
	}

	if (switch_mutex_trylock(buffer->ring_mutex) != SWITCH_STATUS_SUCCESS) {
		return 0;
	}

	pcm_frame_size = buffer->channels * sizeof(int16_t);
	chunk_capacity_bytes = calculate_pcm_capacity_bytes(
			buffer->sample_rate,
			buffer->channels,
			buffer->chunk_duration_ms);
	if (!pcm_frame_size || !chunk_capacity_bytes) {
		switch_mutex_unlock(buffer->ring_mutex);
		return 0;
	}
	data_length = buffer->ring_used_bytes;
	if (data_length > data_capacity) {
		data_length = data_capacity;
	}
	if (data_length > chunk_capacity_bytes) {
		data_length = chunk_capacity_bytes;
	}
	data_length -= data_length % pcm_frame_size;

	if (!data_length) {
		switch_mutex_unlock(buffer->ring_mutex);
		return 0;
	}

	first_copy_length = data_length;
	bytes_to_end = buffer->ring_capacity_bytes -
			buffer->ring_read_offset_bytes;
	if (first_copy_length > bytes_to_end) {
		first_copy_length = bytes_to_end;
	}

	memcpy(
			data,
			buffer->ring_storage + buffer->ring_read_offset_bytes,
			first_copy_length);

	if (first_copy_length < data_length) {
		memcpy(
				data + first_copy_length,
				buffer->ring_storage,
				data_length - first_copy_length);
	}

	discard_oldest_ring_bytes(buffer, data_length);
	publish_ring_state_locked(buffer);
	*format_generation = buffer->format_generation;
	*sample_rate = buffer->sample_rate;
	*channels = buffer->channels;
	switch_mutex_unlock(buffer->ring_mutex);

	return data_length;
}

switch_bool_t mws_captured_audio_buffer_has_data(
		mws_captured_audio_buffer_t *buffer)
{
	if (!buffer) {
		return SWITCH_FALSE;
	}
	if (atomic_load_explicit(&buffer->fallback_ready, memory_order_seq_cst)) {
		return SWITCH_TRUE;
	}

	return atomic_load_explicit(
			&buffer->published_ring_used_bytes,
			memory_order_seq_cst) ? SWITCH_TRUE : SWITCH_FALSE;
}

switch_size_t mws_captured_audio_buffer_discard_ring(
		mws_captured_audio_buffer_t *buffer)
{
	switch_size_t discarded_bytes;

	if (!buffer || !buffer->ring_mutex) {
		return 0;
	}

	switch_mutex_lock(buffer->ring_mutex);
	discarded_bytes = buffer->ring_used_bytes;
	buffer->ring_read_offset_bytes = 0;
	buffer->ring_write_offset_bytes = 0;
	buffer->ring_used_bytes = 0;
	publish_ring_state_locked(buffer);
	switch_mutex_unlock(buffer->ring_mutex);
	record_drop(buffer, discarded_bytes);

	return discarded_bytes;
}

void mws_captured_audio_buffer_discard_fallback(
		mws_captured_audio_buffer_t *buffer)
{
	if (!buffer || !buffer->fallback_mutex) {
		return;
	}

	switch_mutex_lock(buffer->fallback_mutex);
	if (atomic_load_explicit(&buffer->fallback_ready, memory_order_acquire)) {
		atomic_fetch_add_explicit(
				&buffer->fallback_abandoned_byte_count,
				buffer->fallback_length_bytes,
				memory_order_relaxed);
	}
	buffer->fallback_length_bytes = 0;
	atomic_store_explicit(
			&buffer->published_fallback_queued_bytes,
			0,
			memory_order_release);
	atomic_store_explicit(&buffer->fallback_ready, 0, memory_order_release);
	switch_mutex_unlock(buffer->fallback_mutex);
}

void mws_captured_audio_buffer_record_invalid_frame(
		mws_captured_audio_buffer_t *buffer)
{
	if (buffer) {
		atomic_fetch_add_explicit(
				&buffer->invalid_frame_count,
				1,
				memory_order_relaxed);
	}
}

void mws_captured_audio_buffer_snapshot(
		mws_captured_audio_buffer_t *buffer,
		mws_captured_audio_buffer_statistics_t *statistics)
{
	uint32_t attempt;
	uint64_t sequence_before;
	uint64_t sequence_after;
	switch_size_t queued_bytes = 0;
	switch_size_t capacity_bytes = 0;
	uint32_t sample_rate = 0;
	uint32_t channels = 0;
	uint64_t format_generation = 0;
	switch_bool_t ring_consistent = SWITCH_FALSE;

	if (!buffer || !statistics) {
		return;
	}

	memset(statistics, 0, sizeof(*statistics));
	for (attempt = 0; attempt < MWS_CAPTURED_AUDIO_BUFFER_SNAPSHOT_ATTEMPTS;
			attempt++) {
		sequence_before = atomic_load_explicit(
				&buffer->published_ring_sequence,
				memory_order_seq_cst);
		if (sequence_before & 1) {
			continue;
		}
		queued_bytes = atomic_load_explicit(
				&buffer->published_ring_used_bytes,
				memory_order_relaxed);
		capacity_bytes = atomic_load_explicit(
				&buffer->published_ring_capacity_bytes,
				memory_order_relaxed);
		sample_rate = atomic_load_explicit(
				&buffer->published_sample_rate,
				memory_order_relaxed);
		channels = atomic_load_explicit(
				&buffer->published_channels,
				memory_order_relaxed);
		format_generation = atomic_load_explicit(
				&buffer->published_format_generation,
				memory_order_relaxed);
		atomic_thread_fence(memory_order_seq_cst);
		sequence_after = atomic_load_explicit(
				&buffer->published_ring_sequence,
				memory_order_seq_cst);
		if (sequence_before == sequence_after) {
			ring_consistent = SWITCH_TRUE;
			break;
		}
	}
	if (!ring_consistent) {
		queued_bytes = atomic_load_explicit(
				&buffer->published_ring_used_bytes,
				memory_order_relaxed);
		capacity_bytes = atomic_load_explicit(
				&buffer->published_ring_capacity_bytes,
				memory_order_relaxed);
		sample_rate = atomic_load_explicit(
				&buffer->published_sample_rate,
				memory_order_relaxed);
		channels = atomic_load_explicit(
				&buffer->published_channels,
				memory_order_relaxed);
		format_generation = atomic_load_explicit(
				&buffer->published_format_generation,
				memory_order_relaxed);
		if (queued_bytes > capacity_bytes) {
			queued_bytes = capacity_bytes;
		}
	}
	statistics->queued_bytes = queued_bytes;
	statistics->capacity_bytes = capacity_bytes;
	statistics->sample_rate = sample_rate;
	statistics->channels = channels;
	statistics->format_generation = format_generation;
	statistics->fallback_queued_bytes = atomic_load_explicit(
			&buffer->published_fallback_queued_bytes,
			memory_order_acquire);

	statistics->drop_events = atomic_load_explicit(
			&buffer->drop_event_count,
			memory_order_relaxed);
	statistics->dropped_bytes = atomic_load_explicit(
			&buffer->dropped_byte_count,
			memory_order_relaxed);
	statistics->invalid_frames = atomic_load_explicit(
			&buffer->invalid_frame_count,
			memory_order_relaxed);
	statistics->ring_lock_contentions = atomic_load_explicit(
			&buffer->ring_lock_contention_count,
			memory_order_relaxed);
	statistics->fallback_drops = atomic_load_explicit(
			&buffer->fallback_drop_count,
			memory_order_relaxed);
	statistics->fallback_stores = atomic_load_explicit(
			&buffer->fallback_store_count,
			memory_order_relaxed);
	statistics->fallback_overwrites = atomic_load_explicit(
			&buffer->fallback_overwrite_count,
			memory_order_relaxed);
	statistics->fallback_overwritten_bytes = atomic_load_explicit(
			&buffer->fallback_overwritten_byte_count,
			memory_order_relaxed);
	statistics->fallback_abandoned_bytes = atomic_load_explicit(
			&buffer->fallback_abandoned_byte_count,
			memory_order_relaxed);
	statistics->stale_ring_discarded_bytes = atomic_load_explicit(
			&buffer->stale_ring_discarded_byte_count,
			memory_order_relaxed);
}
