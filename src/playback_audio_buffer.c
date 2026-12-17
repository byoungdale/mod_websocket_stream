#include "playback_audio_buffer.h"

#include <limits.h>
#include <math.h>
#include <string.h>

int32_t mws_playback_duck_gain_q15(int duck_db)
{
	double linear;
	long scaled;

	if (duck_db >= 0) {
		return 32768;
	}
	if (duck_db < -60) {
		duck_db = -60;
	}
	linear = pow(10.0, (double) duck_db / 20.0);
	scaled = (long) (linear * 32768.0 + 0.5);
	if (scaled < 0) {
		return 0;
	}
	if (scaled > 32768) {
		return 32768;
	}
	return (int32_t) scaled;
}

static uint32_t buffer_frame_bytes(const mws_playback_audio_buffer_t *buffer)
{
	uint32_t channels = (buffer && buffer->channels == 2U) ? 2U : 1U;

	return channels * (uint32_t) sizeof(int16_t);
}

static uint32_t clamp_valid_capacity_bytes(
		uint32_t allocation_bytes,
		uint32_t capacity_bytes,
		uint32_t frame_bytes)
{
	uint32_t maximum_capacity_bytes;

	if (!frame_bytes || allocation_bytes < frame_bytes * 2U) {
		return 0;
	}
	maximum_capacity_bytes = allocation_bytes - frame_bytes;
	if (capacity_bytes > maximum_capacity_bytes) {
		capacity_bytes = maximum_capacity_bytes;
	}
	capacity_bytes -= capacity_bytes % frame_bytes;
	return capacity_bytes;
}

void mws_playback_audio_buffer_initialize_channels(
		mws_playback_audio_buffer_t *buffer,
		uint8_t *storage,
		uint32_t allocation_bytes,
		uint32_t capacity_bytes,
		uint32_t channels)
{
	uint32_t frame_bytes;
	uint32_t valid_allocation_bytes;
	uint32_t valid_capacity_bytes;

	if (!buffer) {
		return;
	}

	if (channels != 1U && channels != 2U) {
		channels = 0U;
	}
	frame_bytes = channels * (uint32_t) sizeof(int16_t);
	if (!storage || !frame_bytes || allocation_bytes < frame_bytes * 2U) {
		valid_allocation_bytes = 0;
		valid_capacity_bytes = 0;
		storage = NULL;
		channels = 1U;
	} else {
		valid_allocation_bytes = allocation_bytes -
				(allocation_bytes % frame_bytes);
		valid_capacity_bytes = clamp_valid_capacity_bytes(
				valid_allocation_bytes,
				capacity_bytes,
				frame_bytes);
	}

	buffer->data = storage;
	buffer->allocation_bytes = valid_allocation_bytes;
	buffer->channels = channels;
	atomic_init(&buffer->capacity_bytes, valid_capacity_bytes);
	atomic_init(&buffer->read_offset_bytes, 0);
	atomic_init(&buffer->write_offset_bytes, 0);
	atomic_init(&buffer->maintenance_requested, 0);
	atomic_init(&buffer->consumer_active, 0);
}

void mws_playback_audio_buffer_initialize(
		mws_playback_audio_buffer_t *buffer,
		uint8_t *storage,
		uint32_t allocation_bytes,
		uint32_t capacity_bytes)
{
	mws_playback_audio_buffer_initialize_channels(
			buffer,
			storage,
			allocation_bytes,
			capacity_bytes,
			1U);
}

uint32_t mws_playback_audio_buffer_capacity_bytes(
		const mws_playback_audio_buffer_t *buffer)
{
	if (!buffer) {
		return 0;
	}

	return atomic_load_explicit(
			&buffer->capacity_bytes,
			memory_order_acquire);
}

uint32_t mws_playback_audio_buffer_queued_bytes(
		const mws_playback_audio_buffer_t *buffer)
{
	uint32_t write_offset;
	uint32_t read_offset;

	if (!buffer || !buffer->allocation_bytes) {
		return 0;
	}

	write_offset = atomic_load_explicit(
			&buffer->write_offset_bytes,
			memory_order_acquire);
	read_offset = atomic_load_explicit(
			&buffer->read_offset_bytes,
			memory_order_acquire);

	if (write_offset >= read_offset) {
		return write_offset - read_offset;
	}

	return buffer->allocation_bytes - read_offset + write_offset;
}

bool mws_playback_audio_buffer_begin_read(
		mws_playback_audio_buffer_t *buffer,
		uint32_t *available_bytes)
{
	if (!buffer || !available_bytes || !buffer->data ||
			!buffer->allocation_bytes) {
		if (available_bytes) {
			*available_bytes = 0;
		}
		return false;
	}

	if (atomic_load_explicit(
			&buffer->maintenance_requested,
			memory_order_seq_cst)) {
		return false;
	}

	atomic_store_explicit(
			&buffer->consumer_active,
			1,
			memory_order_seq_cst);
	if (atomic_load_explicit(
			&buffer->maintenance_requested,
			memory_order_seq_cst)) {
		atomic_store_explicit(
				&buffer->consumer_active,
				0,
				memory_order_seq_cst);
		return false;
	}

	*available_bytes = mws_playback_audio_buffer_queued_bytes(buffer);
	return true;
}

void mws_playback_audio_buffer_end_read(
		mws_playback_audio_buffer_t *buffer)
{
	atomic_store_explicit(
			&buffer->consumer_active,
			0,
			memory_order_seq_cst);
}

static int16_t read_ring_sample(
		const mws_playback_audio_buffer_t *buffer,
		uint32_t *read_offset)
{
	int16_t sample;

	if (*read_offset + sizeof(sample) <= buffer->allocation_bytes) {
		memcpy(&sample, buffer->data + *read_offset, sizeof(sample));
	} else {
		uint8_t split_bytes[sizeof(sample)];

		split_bytes[0] = buffer->data[*read_offset];
		split_bytes[1] = buffer->data[0];
		memcpy(&sample, split_bytes, sizeof(sample));
	}
	*read_offset = (*read_offset + (uint32_t) sizeof(sample)) %
			buffer->allocation_bytes;
	return sample;
}

static int16_t clamp_s16(int32_t value)
{
	if (value > INT16_MAX) {
		return INT16_MAX;
	}
	if (value < INT16_MIN) {
		return INT16_MIN;
	}
	return (int16_t) value;
}

static int16_t apply_mix_mode(
		int16_t base_sample,
		int16_t playback_sample,
		mws_playback_mix_mode_t mix_mode,
		int32_t duck_gain_q15)
{
	int32_t mixed_sample;

	if (mix_mode == MWS_PLAYBACK_MIX_MODE_REPLACE) {
		return playback_sample;
	}
	if (mix_mode == MWS_PLAYBACK_MIX_MODE_DUCK) {
		int32_t ducked = (int32_t) (
				((int64_t) base_sample * (int64_t) duck_gain_q15) / 32768LL);

		mixed_sample = ducked + (int32_t) playback_sample;
	} else {
		mixed_sample = (int32_t) base_sample + (int32_t) playback_sample;
	}
	return clamp_s16(mixed_sample);
}

void mws_playback_audio_buffer_mix_and_consume(
		mws_playback_audio_buffer_t *buffer,
		int16_t *interleaved_pcm,
		uint32_t sample_count,
		uint32_t channel_count)
{
	(void) mws_playback_audio_buffer_apply_and_consume(
			buffer,
			interleaved_pcm,
			sample_count,
			sample_count,
			channel_count,
			MWS_PLAYBACK_MIX_MODE_MIX,
			32768);
}

uint32_t mws_playback_audio_buffer_apply_and_consume(
		mws_playback_audio_buffer_t *buffer,
		int16_t *interleaved_pcm,
		uint32_t sample_count,
		uint32_t frame_sample_count,
		uint32_t channel_count,
		mws_playback_mix_mode_t mix_mode,
		int32_t duck_gain_q15)
{
	uint32_t frame_bytes;
	uint32_t source_channels;
	uint32_t queued_frames;
	uint32_t read_offset;
	uint32_t sample_index;

	if (!buffer || !buffer->data || !buffer->allocation_bytes ||
			!interleaved_pcm || !sample_count || !channel_count) {
		return 0;
	}

	source_channels = buffer->channels == 2U ? 2U : 1U;
	frame_bytes = source_channels * (uint32_t) sizeof(int16_t);
	queued_frames = mws_playback_audio_buffer_queued_bytes(buffer) /
			frame_bytes;
	if (sample_count > queued_frames) {
		sample_count = queued_frames;
	}
	if (!sample_count) {
		return 0;
	}
	if (frame_sample_count < sample_count) {
		frame_sample_count = sample_count;
	}

	read_offset = atomic_load_explicit(
			&buffer->read_offset_bytes,
			memory_order_relaxed);

	if (source_channels == 1U) {
		for (sample_index = 0; sample_index < sample_count; sample_index++) {
			int16_t playback_sample = read_ring_sample(buffer, &read_offset);
			uint32_t channel_index;

			for (channel_index = 0;
					channel_index < channel_count;
					channel_index++) {
				uint32_t pcm_index =
						sample_index * channel_count + channel_index;

				interleaved_pcm[pcm_index] = apply_mix_mode(
						interleaved_pcm[pcm_index],
						playback_sample,
						mix_mode,
						duck_gain_q15);
			}
		}
	} else {
		for (sample_index = 0; sample_index < sample_count; sample_index++) {
			int16_t left_sample = read_ring_sample(buffer, &read_offset);
			int16_t right_sample = read_ring_sample(buffer, &read_offset);

			if (channel_count == 1U) {
				int16_t downmixed = (int16_t) (
						((int32_t) left_sample + (int32_t) right_sample) / 2);

				interleaved_pcm[sample_index] = apply_mix_mode(
						interleaved_pcm[sample_index],
						downmixed,
						mix_mode,
						duck_gain_q15);
			} else {
				uint32_t channel_index;

				for (channel_index = 0;
						channel_index < channel_count;
						channel_index++) {
					uint32_t pcm_index =
							sample_index * channel_count + channel_index;
					int16_t src = (channel_index % 2U == 0U) ?
							left_sample : right_sample;

					interleaved_pcm[pcm_index] = apply_mix_mode(
							interleaved_pcm[pcm_index],
							src,
							mix_mode,
							duck_gain_q15);
				}
			}
		}
	}

	if (mix_mode == MWS_PLAYBACK_MIX_MODE_REPLACE &&
			sample_count < frame_sample_count) {
		/* Zero-pad the remaining tail of a flushed partial frame in replace mode. */
		memset(
				interleaved_pcm + (size_t) sample_count * channel_count,
				0,
				(size_t) (frame_sample_count - sample_count) *
						channel_count * sizeof(int16_t));
	}

	atomic_store_explicit(
			&buffer->read_offset_bytes,
			read_offset,
			memory_order_release);
	return sample_count;
}

void mws_playback_audio_buffer_request_maintenance(
		mws_playback_audio_buffer_t *buffer)
{
	atomic_store_explicit(
			&buffer->maintenance_requested,
			1,
			memory_order_seq_cst);
}

bool mws_playback_audio_buffer_consumer_is_active(
		const mws_playback_audio_buffer_t *buffer)
{
	return atomic_load_explicit(
			&buffer->consumer_active,
			memory_order_seq_cst) != 0;
}

void mws_playback_audio_buffer_finish_maintenance(
		mws_playback_audio_buffer_t *buffer)
{
	atomic_store_explicit(
			&buffer->maintenance_requested,
			0,
			memory_order_seq_cst);
}

uint32_t mws_playback_audio_buffer_discard_oldest_during_maintenance(
		mws_playback_audio_buffer_t *buffer,
		uint32_t data_length)
{
	uint32_t queued_bytes;
	uint32_t read_offset;

	if (!buffer || !buffer->allocation_bytes) {
		return 0;
	}

	queued_bytes = mws_playback_audio_buffer_queued_bytes(buffer);
	if (data_length > queued_bytes) {
		data_length = queued_bytes;
	}
	data_length -= data_length % buffer_frame_bytes(buffer);
	read_offset = atomic_load_explicit(
			&buffer->read_offset_bytes,
			memory_order_relaxed);
	read_offset = (read_offset + data_length) % buffer->allocation_bytes;
	atomic_store_explicit(
			&buffer->read_offset_bytes,
			read_offset,
			memory_order_relaxed);

	return data_length;
}

uint32_t mws_playback_audio_buffer_discard_all_during_maintenance(
		mws_playback_audio_buffer_t *buffer)
{
	uint32_t queued_bytes;
	uint32_t write_offset;

	if (!buffer || !buffer->allocation_bytes) {
		return 0;
	}

	queued_bytes = mws_playback_audio_buffer_queued_bytes(buffer);
	write_offset = atomic_load_explicit(
			&buffer->write_offset_bytes,
			memory_order_relaxed);

	atomic_store_explicit(
			&buffer->read_offset_bytes,
			write_offset,
			memory_order_relaxed);

	return queued_bytes;
}

uint32_t mws_playback_audio_buffer_reset_during_maintenance(
		mws_playback_audio_buffer_t *buffer,
		uint32_t capacity_bytes)
{
	uint32_t discarded_bytes;
	uint32_t valid_capacity_bytes;

	if (!buffer || !buffer->allocation_bytes) {
		return 0;
	}

	discarded_bytes = mws_playback_audio_buffer_queued_bytes(buffer);
	valid_capacity_bytes = clamp_valid_capacity_bytes(
			buffer->allocation_bytes,
			capacity_bytes,
			buffer_frame_bytes(buffer));

	atomic_store_explicit(
			&buffer->read_offset_bytes,
			0,
			memory_order_relaxed);
	atomic_store_explicit(
			&buffer->write_offset_bytes,
			0,
			memory_order_release);
	atomic_store_explicit(
			&buffer->capacity_bytes,
			valid_capacity_bytes,
			memory_order_release);

	return discarded_bytes;
}

void mws_playback_audio_buffer_write(
		mws_playback_audio_buffer_t *buffer,
		const uint8_t *data,
		uint32_t data_length)
{
	uint32_t frame_bytes;
	uint32_t queued_bytes;
	uint32_t capacity_bytes;
	uint32_t free_bytes;
	uint32_t write_offset;
	uint32_t first_copy_length;
	uint32_t bytes_to_end;

	if (!buffer || !buffer->data || !buffer->allocation_bytes ||
			!data || !data_length) {
		return;
	}

	frame_bytes = buffer_frame_bytes(buffer);
	data_length -= data_length % frame_bytes;
	if (!data_length) {
		return;
	}

	queued_bytes = mws_playback_audio_buffer_queued_bytes(buffer);
	capacity_bytes = mws_playback_audio_buffer_capacity_bytes(buffer);
	if (capacity_bytes >= buffer->allocation_bytes) {
		capacity_bytes = clamp_valid_capacity_bytes(
				buffer->allocation_bytes,
				capacity_bytes,
				frame_bytes);
	}
	free_bytes = capacity_bytes > queued_bytes ?
			capacity_bytes - queued_bytes : 0;
	if (data_length > free_bytes) {
		data_length = free_bytes;
		data_length -= data_length % frame_bytes;
	}
	if (!data_length) {
		return;
	}

	write_offset = atomic_load_explicit(
			&buffer->write_offset_bytes,
			memory_order_relaxed);
	first_copy_length = data_length;
	bytes_to_end = buffer->allocation_bytes - write_offset;

	if (first_copy_length > bytes_to_end) {
		first_copy_length = bytes_to_end;
	}

	memcpy(buffer->data + write_offset, data, first_copy_length);
	if (first_copy_length < data_length) {
		memcpy(
				buffer->data,
				data + first_copy_length,
				data_length - first_copy_length);
	}

	write_offset = (write_offset + data_length) % buffer->allocation_bytes;
	atomic_store_explicit(
			&buffer->write_offset_bytes,
			write_offset,
			memory_order_release);
}
