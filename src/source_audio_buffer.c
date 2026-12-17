#include "source_audio_buffer.h"

#include <stdlib.h>
#include <string.h>

static uint32_t align_frame_bytes(
		const mws_source_audio_buffer_t *buffer,
		uint32_t length)
{
	uint32_t frame_bytes = (buffer && buffer->frame_bytes) ?
			buffer->frame_bytes : (uint32_t) sizeof(int16_t);

	return length - (length % frame_bytes);
}

static mws_source_audio_chunk_t *allocate_chunk(
		mws_source_audio_buffer_t *buffer)
{
	mws_source_audio_chunk_t *chunk = malloc(sizeof(*chunk));

	if (!chunk) {
		return NULL;
	}
	chunk->next = NULL;
	chunk->read_offset_bytes = 0;
	chunk->write_offset_bytes = 0;
	buffer->allocated_chunks++;
	return chunk;
}

static void free_head_chunk(mws_source_audio_buffer_t *buffer)
{
	mws_source_audio_chunk_t *chunk = buffer->head;

	if (!chunk) {
		return;
	}
	buffer->head = chunk->next;
	if (!buffer->head) {
		buffer->tail = NULL;
	}
	if (buffer->allocated_chunks > 0) {
		buffer->allocated_chunks--;
	}
	free(chunk);
}

static uint32_t append_raw_bytes(
		mws_source_audio_buffer_t *buffer,
		const uint8_t *data,
		uint32_t data_length)
{
	uint32_t remaining = data_length;
	uint32_t written = 0;
	const uint8_t *cursor = data;

	while (remaining > 0) {
		uint32_t chunk_free;
		uint32_t copy_len;

		if (!buffer->tail ||
				buffer->tail->write_offset_bytes >=
				MWS_SOURCE_AUDIO_CHUNK_BYTES) {
			mws_source_audio_chunk_t *chunk = allocate_chunk(buffer);

			if (!chunk) {
				break;
			}
			if (buffer->tail) {
				buffer->tail->next = chunk;
			} else {
				buffer->head = chunk;
			}
			buffer->tail = chunk;
		}

		chunk_free = MWS_SOURCE_AUDIO_CHUNK_BYTES -
				buffer->tail->write_offset_bytes;
		copy_len = remaining < chunk_free ? remaining : chunk_free;
		memcpy(
				buffer->tail->data + buffer->tail->write_offset_bytes,
				cursor,
				copy_len);
		buffer->tail->write_offset_bytes += copy_len;
		cursor += copy_len;
		remaining -= copy_len;
		written += copy_len;
	}

	return written;
}

void mws_source_audio_buffer_initialize_frames(
		mws_source_audio_buffer_t *buffer,
		uint32_t capacity_bytes,
		uint32_t frame_bytes)
{
	if (!buffer) {
		return;
	}
	if (!frame_bytes || (frame_bytes % (uint32_t) sizeof(int16_t)) != 0 ||
			(MWS_SOURCE_AUDIO_CHUNK_BYTES % frame_bytes) != 0) {
		frame_bytes = (uint32_t) sizeof(int16_t);
	}
	buffer->head = NULL;
	buffer->tail = NULL;
	buffer->frame_bytes = frame_bytes;
	buffer->capacity_bytes = align_frame_bytes(buffer, capacity_bytes);
	buffer->allocated_chunks = 0;
	atomic_init(&buffer->used_bytes, 0);
}

void mws_source_audio_buffer_initialize(
		mws_source_audio_buffer_t *buffer,
		uint32_t capacity_bytes)
{
	mws_source_audio_buffer_initialize_frames(
			buffer,
			capacity_bytes,
			(uint32_t) sizeof(int16_t));
}

void mws_source_audio_buffer_destroy(
		mws_source_audio_buffer_t *buffer)
{
	if (!buffer) {
		return;
	}
	(void) mws_source_audio_buffer_discard_all(buffer);
}

uint32_t mws_source_audio_buffer_queued_bytes(
		const mws_source_audio_buffer_t *buffer)
{
	if (!buffer) {
		return 0;
	}
	return atomic_load_explicit(
			&buffer->used_bytes,
			memory_order_acquire);
}

uint32_t mws_source_audio_buffer_free_bytes(
		const mws_source_audio_buffer_t *buffer)
{
	uint32_t used;

	if (!buffer) {
		return 0;
	}
	used = mws_source_audio_buffer_queued_bytes(buffer);
	return buffer->capacity_bytes > used ? buffer->capacity_bytes - used : 0;
}

uint32_t mws_source_audio_buffer_allocated_bytes(
		const mws_source_audio_buffer_t *buffer)
{
	if (!buffer) {
		return 0;
	}
	return buffer->allocated_chunks * MWS_SOURCE_AUDIO_CHUNK_BYTES;
}

void mws_source_audio_buffer_write(
		mws_source_audio_buffer_t *buffer,
		const uint8_t *data,
		uint32_t data_length)
{
	(void) mws_source_audio_buffer_write_with_policy(
			buffer,
			data,
			data_length,
			MWS_PLAYBACK_OVERFLOW_DROP_OLDEST,
			NULL,
			NULL,
			NULL);
}

bool mws_source_audio_buffer_write_with_policy(
		mws_source_audio_buffer_t *buffer,
		const uint8_t *data,
		uint32_t data_length,
		mws_playback_overflow_policy_t policy,
		uint32_t *accepted_bytes_out,
		uint32_t *dropped_oldest_bytes_out,
		uint32_t *dropped_newest_bytes_out)
{
	uint32_t used_bytes;
	uint32_t free_bytes;
	uint32_t accepted = 0;
	uint32_t dropped_oldest = 0;
	uint32_t dropped_newest = 0;

	if (accepted_bytes_out) {
		*accepted_bytes_out = 0;
	}
	if (dropped_oldest_bytes_out) {
		*dropped_oldest_bytes_out = 0;
	}
	if (dropped_newest_bytes_out) {
		*dropped_newest_bytes_out = 0;
	}
	if (!buffer || (data_length && !data)) {
		return false;
	}

	data_length = align_frame_bytes(buffer, data_length);
	if (!data_length) {
		return true;
	}
	if (!buffer->capacity_bytes) {
		if (dropped_newest_bytes_out) {
			*dropped_newest_bytes_out = data_length;
		}
		return true;
	}

	used_bytes = mws_source_audio_buffer_queued_bytes(buffer);
	free_bytes = buffer->capacity_bytes > used_bytes ?
			buffer->capacity_bytes - used_bytes : 0;

	if (data_length > free_bytes) {
		if (policy == MWS_PLAYBACK_OVERFLOW_DROP_NEWEST) {
			accepted = align_frame_bytes(buffer, free_bytes);
			dropped_newest = data_length - accepted;
			data_length = accepted;
		} else {
			/* drop_oldest: evict oldest queued bytes (and head of incoming if incoming > capacity). */
			if (data_length >= buffer->capacity_bytes) {
				uint32_t incoming_skip = align_frame_bytes(
						buffer,
						data_length - buffer->capacity_bytes);

				dropped_oldest = mws_source_audio_buffer_discard_all(buffer);
				used_bytes = 0;
				data += incoming_skip;
				data_length -= incoming_skip;
				dropped_oldest += incoming_skip;
			} else {
				uint32_t need_to_drop = align_frame_bytes(
						buffer,
						data_length - free_bytes);

				mws_source_audio_buffer_consume(buffer, need_to_drop);
				dropped_oldest = need_to_drop;
				used_bytes = mws_source_audio_buffer_queued_bytes(buffer);
			}
			accepted = data_length;
		}
	} else {
		accepted = data_length;
	}

	if (accepted > 0) {
		uint32_t written = append_raw_bytes(buffer, data, accepted);

		if (written > 0) {
			atomic_store_explicit(
					&buffer->used_bytes,
					used_bytes + written,
					memory_order_release);
		}
		if (written < accepted) {
			if (accepted_bytes_out) {
				*accepted_bytes_out = written;
			}
			if (dropped_oldest_bytes_out) {
				*dropped_oldest_bytes_out = dropped_oldest;
			}
			if (dropped_newest_bytes_out) {
				*dropped_newest_bytes_out = dropped_newest + (accepted - written);
			}
			return false;
		}
	}

	if (accepted_bytes_out) {
		*accepted_bytes_out = accepted;
	}
	if (dropped_oldest_bytes_out) {
		*dropped_oldest_bytes_out = dropped_oldest;
	}
	if (dropped_newest_bytes_out) {
		*dropped_newest_bytes_out = dropped_newest;
	}
	return true;
}

uint32_t mws_source_audio_buffer_copy(
		const mws_source_audio_buffer_t *buffer,
		uint8_t *destination,
		uint32_t destination_capacity_bytes)
{
	uint32_t data_length;
	uint32_t copied = 0;
	const mws_source_audio_chunk_t *chunk;

	if (!buffer || !destination || !destination_capacity_bytes) {
		return 0;
	}

	data_length = mws_source_audio_buffer_queued_bytes(buffer);
	if (data_length > destination_capacity_bytes) {
		data_length = destination_capacity_bytes;
	}
	data_length = align_frame_bytes(buffer, data_length);

	for (chunk = buffer->head; chunk && copied < data_length;
			chunk = chunk->next) {
		uint32_t chunk_avail = chunk->write_offset_bytes -
				chunk->read_offset_bytes;
		uint32_t to_copy = data_length - copied;

		if (to_copy > chunk_avail) {
			to_copy = chunk_avail;
		}
		if (to_copy > 0) {
			memcpy(
					destination + copied,
					chunk->data + chunk->read_offset_bytes,
					to_copy);
			copied += to_copy;
		}
	}

	return copied;
}

void mws_source_audio_buffer_consume(
		mws_source_audio_buffer_t *buffer,
		uint32_t data_length)
{
	uint32_t used_bytes;
	uint32_t remaining;

	if (!buffer) {
		return;
	}
	used_bytes = mws_source_audio_buffer_queued_bytes(buffer);
	if (data_length > used_bytes) {
		data_length = used_bytes;
	}
	data_length = align_frame_bytes(buffer, data_length);
	remaining = data_length;

	while (remaining > 0 && buffer->head) {
		uint32_t chunk_avail = buffer->head->write_offset_bytes -
				buffer->head->read_offset_bytes;

		if (remaining >= chunk_avail) {
			remaining -= chunk_avail;
			if (buffer->head->next) {
				free_head_chunk(buffer);
			} else {
				/*
				 * Retain and reuse the sole chunk across steady-state 20 ms
				 * frames to avoid per-frame malloc/free churn. Burst chunks
				 * (head->next != NULL) are still freed immediately, and
				 * discard_all()/destroy() frees the retained chunk back to 0.
				 */
				buffer->head->read_offset_bytes = 0;
				buffer->head->write_offset_bytes = 0;
				break;
			}
		} else {
			buffer->head->read_offset_bytes += remaining;
			remaining = 0;
		}
	}

	atomic_store_explicit(
			&buffer->used_bytes,
			used_bytes - data_length,
			memory_order_release);
}

uint32_t mws_source_audio_buffer_discard_all(
		mws_source_audio_buffer_t *buffer)
{
	uint32_t discarded_bytes;

	if (!buffer) {
		return 0;
	}
	discarded_bytes = mws_source_audio_buffer_queued_bytes(buffer);
	while (buffer->head) {
		free_head_chunk(buffer);
	}
	atomic_store_explicit(&buffer->used_bytes, 0, memory_order_release);
	return discarded_bytes;
}
