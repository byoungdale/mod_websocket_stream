#ifndef MWS_WEBSOCKET_AUDIO_INPUT_H
#define MWS_WEBSOCKET_AUDIO_INPUT_H

#include <switch.h>

#include <stdint.h>

#include "audio_codec.h"
#include "source_audio_buffer.h"

typedef enum {
	MWS_WEBSOCKET_AUDIO_INPUT_ERROR = -1,
	MWS_WEBSOCKET_AUDIO_INPUT_ACCEPTED = 0
} mws_websocket_audio_input_result_t;

typedef struct {
	uint32_t accepted_sample_count;
	uint32_t dropped_oldest_sample_count;
	uint32_t dropped_newest_sample_count;
} mws_websocket_audio_input_write_result_t;

typedef struct {
	uint8_t *conversion_buffer;
	uint32_t conversion_capacity_bytes;
	mws_audio_encoding_t encoding;
	uint32_t channels;
	uint32_t wire_frame_bytes;
	uint32_t native_frame_bytes;
	uint8_t partial_frame_bytes[4];
	uint32_t partial_frame_length;
	switch_bool_t frame_active;
	switch_bool_t discard_until_frame_end;
} mws_websocket_audio_input_t;

switch_status_t mws_websocket_audio_input_initialize(
		mws_websocket_audio_input_t *audio_input,
		uint8_t *conversion_buffer,
		uint32_t conversion_capacity_bytes);

switch_status_t mws_websocket_audio_input_initialize_format(
		mws_websocket_audio_input_t *audio_input,
		uint8_t *conversion_buffer,
		uint32_t conversion_capacity_bytes,
		mws_audio_encoding_t encoding,
		uint32_t channels);

mws_websocket_audio_input_result_t mws_websocket_audio_input_write(
		mws_websocket_audio_input_t *audio_input,
		mws_source_audio_buffer_t *source_audio,
		const uint8_t *data,
		switch_size_t data_length,
		mws_playback_overflow_policy_t overflow_policy,
		mws_websocket_audio_input_write_result_t *write_result);

switch_bool_t mws_websocket_audio_input_finish_frame(
		mws_websocket_audio_input_t *audio_input);

void mws_websocket_audio_input_clear(
		mws_websocket_audio_input_t *audio_input);

void mws_websocket_audio_input_reset(
		mws_websocket_audio_input_t *audio_input);

#endif
