#include "websocket_audio_input.h"

#include <limits.h>
#include <string.h>

switch_status_t mws_websocket_audio_input_initialize_format(
		mws_websocket_audio_input_t *audio_input,
		uint8_t *conversion_buffer,
		uint32_t conversion_capacity_bytes,
		mws_audio_encoding_t encoding,
		uint32_t channels)
{
	uint32_t wire_sample_bytes;
	uint32_t native_frame_bytes;

	if (!audio_input || !conversion_buffer ||
			(channels != 1U && channels != 2U)) {
		return SWITCH_STATUS_FALSE;
	}
	if (encoding != MWS_AUDIO_ENCODING_L16 &&
			encoding != MWS_AUDIO_ENCODING_MULAW &&
			encoding != MWS_AUDIO_ENCODING_ALAW) {
		return SWITCH_STATUS_FALSE;
	}

	wire_sample_bytes = mws_audio_encoding_sample_bytes(encoding);
	native_frame_bytes = channels * (uint32_t) sizeof(int16_t);
	if (conversion_capacity_bytes < native_frame_bytes ||
			conversion_capacity_bytes % native_frame_bytes) {
		return SWITCH_STATUS_FALSE;
	}

	memset(audio_input, 0, sizeof(*audio_input));
	audio_input->conversion_buffer = conversion_buffer;
	audio_input->conversion_capacity_bytes = conversion_capacity_bytes;
	audio_input->encoding = encoding;
	audio_input->channels = channels;
	audio_input->wire_frame_bytes = wire_sample_bytes * channels;
	audio_input->native_frame_bytes = native_frame_bytes;
	return SWITCH_STATUS_SUCCESS;
}

switch_status_t mws_websocket_audio_input_initialize(
		mws_websocket_audio_input_t *audio_input,
		uint8_t *conversion_buffer,
		uint32_t conversion_capacity_bytes)
{
	return mws_websocket_audio_input_initialize_format(
			audio_input,
			conversion_buffer,
			conversion_capacity_bytes,
			MWS_AUDIO_ENCODING_L16,
			1U);
}

static bool decode_and_queue_frames(
		mws_websocket_audio_input_t *audio_input,
		mws_source_audio_buffer_t *source_audio,
		const uint8_t *wire_data,
		uint32_t frame_count,
		mws_playback_overflow_policy_t overflow_policy,
		uint32_t *total_accepted_bytes,
		uint32_t *total_dropped_oldest_bytes,
		uint32_t *total_dropped_newest_bytes)
{
	int16_t pcm_scratch[2048];
	uint32_t max_frames_per_batch;

	if (!frame_count) {
		return true;
	}

#if SWITCH_BYTE_ORDER != __BIG_ENDIAN
	if (audio_input->encoding == MWS_AUDIO_ENCODING_L16) {
		uint32_t accepted_bytes = 0;
		uint32_t dropped_oldest_bytes = 0;
		uint32_t dropped_newest_bytes = 0;

		if (!mws_source_audio_buffer_write_with_policy(
				source_audio,
				wire_data,
				frame_count * audio_input->native_frame_bytes,
				overflow_policy,
				&accepted_bytes,
				&dropped_oldest_bytes,
				&dropped_newest_bytes)) {
			return false;
		}
		*total_accepted_bytes += accepted_bytes;
		*total_dropped_oldest_bytes += dropped_oldest_bytes;
		*total_dropped_newest_bytes += dropped_newest_bytes;
		return true;
	}
#endif

	max_frames_per_batch =
			(uint32_t) (sizeof(pcm_scratch) / audio_input->native_frame_bytes);
	if (audio_input->conversion_capacity_bytes / audio_input->native_frame_bytes <
			max_frames_per_batch) {
		max_frames_per_batch =
				audio_input->conversion_capacity_bytes /
				audio_input->native_frame_bytes;
	}
	if (!max_frames_per_batch) {
		return false;
	}

	while (frame_count) {
		uint32_t batch_frames = frame_count < max_frames_per_batch ?
				frame_count : max_frames_per_batch;
		uint32_t batch_samples = batch_frames * audio_input->channels;
		uint32_t batch_native_bytes =
				batch_frames * audio_input->native_frame_bytes;
		uint32_t accepted_bytes = 0;
		uint32_t dropped_oldest_bytes = 0;
		uint32_t dropped_newest_bytes = 0;

		mws_audio_decode_to_pcm16(
				audio_input->encoding,
				wire_data,
				batch_samples,
				pcm_scratch);
		if (!mws_source_audio_buffer_write_with_policy(
				source_audio,
				(const uint8_t *) pcm_scratch,
				batch_native_bytes,
				overflow_policy,
				&accepted_bytes,
				&dropped_oldest_bytes,
				&dropped_newest_bytes)) {
			return false;
		}
		*total_accepted_bytes += accepted_bytes;
		*total_dropped_oldest_bytes += dropped_oldest_bytes;
		*total_dropped_newest_bytes += dropped_newest_bytes;
		wire_data += batch_frames * audio_input->wire_frame_bytes;
		frame_count -= batch_frames;
	}

	return true;
}

mws_websocket_audio_input_result_t mws_websocket_audio_input_write(
		mws_websocket_audio_input_t *audio_input,
		mws_source_audio_buffer_t *source_audio,
		const uint8_t *data,
		switch_size_t data_length,
		mws_playback_overflow_policy_t overflow_policy,
		mws_websocket_audio_input_write_result_t *write_result)
{
	uint64_t total_wire_bytes;
	uint64_t complete_frame_count;
	uint32_t wire_frame_bytes;
	uint32_t native_frame_bytes;
	uint32_t total_accepted_bytes = 0;
	uint32_t total_dropped_oldest_bytes = 0;
	uint32_t total_dropped_newest_bytes = 0;

	if (write_result) {
		memset(write_result, 0, sizeof(*write_result));
	}
	if (!audio_input || !source_audio || !write_result ||
			!audio_input->wire_frame_bytes ||
			!audio_input->native_frame_bytes ||
			(data_length && !data) ||
			data_length > UINT32_MAX - audio_input->partial_frame_length) {
		return MWS_WEBSOCKET_AUDIO_INPUT_ERROR;
	}
	if (audio_input->discard_until_frame_end) {
		return MWS_WEBSOCKET_AUDIO_INPUT_ACCEPTED;
	}

	wire_frame_bytes = audio_input->wire_frame_bytes;
	native_frame_bytes = audio_input->native_frame_bytes;
	total_wire_bytes = (uint64_t) data_length + audio_input->partial_frame_length;
	complete_frame_count = total_wire_bytes / wire_frame_bytes;
	if (complete_frame_count > UINT32_MAX / native_frame_bytes) {
		return MWS_WEBSOCKET_AUDIO_INPUT_ERROR;
	}
	if (data_length) {
		audio_input->frame_active = SWITCH_TRUE;
	}

	if (audio_input->partial_frame_length && data_length) {
		uint32_t needed = wire_frame_bytes - audio_input->partial_frame_length;

		if (data_length < needed) {
			memcpy(
					audio_input->partial_frame_bytes +
							audio_input->partial_frame_length,
					data,
					data_length);
			audio_input->partial_frame_length += (uint32_t) data_length;
			return MWS_WEBSOCKET_AUDIO_INPUT_ACCEPTED;
		}
		memcpy(
				audio_input->partial_frame_bytes +
						audio_input->partial_frame_length,
				data,
				needed);
		data += needed;
		data_length -= needed;
		audio_input->partial_frame_length = 0;
		if (!decode_and_queue_frames(
				audio_input,
				source_audio,
				audio_input->partial_frame_bytes,
				1U,
				overflow_policy,
				&total_accepted_bytes,
				&total_dropped_oldest_bytes,
				&total_dropped_newest_bytes)) {
			return MWS_WEBSOCKET_AUDIO_INPUT_ERROR;
		}
	}

	if (data_length >= wire_frame_bytes) {
		uint32_t direct_frames = (uint32_t) (data_length / wire_frame_bytes);
		uint32_t direct_wire_bytes = direct_frames * wire_frame_bytes;

		if (!decode_and_queue_frames(
				audio_input,
				source_audio,
				data,
				direct_frames,
				overflow_policy,
				&total_accepted_bytes,
				&total_dropped_oldest_bytes,
				&total_dropped_newest_bytes)) {
			return MWS_WEBSOCKET_AUDIO_INPUT_ERROR;
		}
		data += direct_wire_bytes;
		data_length -= direct_wire_bytes;
	}

	if (data_length) {
		memcpy(audio_input->partial_frame_bytes, data, data_length);
		audio_input->partial_frame_length = (uint32_t) data_length;
	}

	write_result->accepted_sample_count =
			total_accepted_bytes / native_frame_bytes;
	write_result->dropped_oldest_sample_count =
			total_dropped_oldest_bytes / native_frame_bytes;
	write_result->dropped_newest_sample_count =
			total_dropped_newest_bytes / native_frame_bytes;
	return MWS_WEBSOCKET_AUDIO_INPUT_ACCEPTED;
}

switch_bool_t mws_websocket_audio_input_finish_frame(
		mws_websocket_audio_input_t *audio_input)
{
	if (!audio_input) {
		return SWITCH_FALSE;
	}

	audio_input->frame_active = SWITCH_FALSE;
	if (audio_input->discard_until_frame_end) {
		audio_input->discard_until_frame_end = SWITCH_FALSE;
		return SWITCH_TRUE;
	}
	if (audio_input->partial_frame_length) {
		mws_websocket_audio_input_reset(audio_input);
		return SWITCH_FALSE;
	}

	return SWITCH_TRUE;
}

void mws_websocket_audio_input_clear(
		mws_websocket_audio_input_t *audio_input)
{
	if (!audio_input) {
		return;
	}

	if (audio_input->frame_active || audio_input->partial_frame_length) {
		memset(
				audio_input->partial_frame_bytes,
				0,
				sizeof(audio_input->partial_frame_bytes));
		audio_input->partial_frame_length = 0;
		audio_input->discard_until_frame_end = SWITCH_TRUE;
	}
}

void mws_websocket_audio_input_reset(
		mws_websocket_audio_input_t *audio_input)
{
	if (!audio_input) {
		return;
	}

	memset(
			audio_input->partial_frame_bytes,
			0,
			sizeof(audio_input->partial_frame_bytes));
	audio_input->partial_frame_length = 0;
	audio_input->frame_active = SWITCH_FALSE;
	audio_input->discard_until_frame_end = SWITCH_FALSE;
}
