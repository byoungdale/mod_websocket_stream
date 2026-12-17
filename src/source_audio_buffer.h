#ifndef MWS_SOURCE_AUDIO_BUFFER_H
#define MWS_SOURCE_AUDIO_BUFFER_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

/* Sized so sizeof(mws_source_audio_chunk_t) == 4096 bytes (slab-friendly, 4-byte frame aligned). */
#define MWS_SOURCE_AUDIO_CHUNK_BYTES 4080U

typedef enum {
	MWS_PLAYBACK_OVERFLOW_DROP_OLDEST = 1,
	MWS_PLAYBACK_OVERFLOW_DROP_NEWEST
} mws_playback_overflow_policy_t;

typedef struct mws_source_audio_chunk_s {
	struct mws_source_audio_chunk_s *next;
	uint32_t read_offset_bytes;
	uint32_t write_offset_bytes;
	uint8_t data[MWS_SOURCE_AUDIO_CHUNK_BYTES];
} mws_source_audio_chunk_t;

typedef struct {
	mws_source_audio_chunk_t *head;
	mws_source_audio_chunk_t *tail;
	uint32_t capacity_bytes;
	uint32_t frame_bytes;
	uint32_t allocated_chunks;
	_Atomic uint32_t used_bytes;
} mws_source_audio_buffer_t;

void mws_source_audio_buffer_initialize(
		mws_source_audio_buffer_t *buffer,
		uint32_t capacity_bytes);

void mws_source_audio_buffer_initialize_frames(
		mws_source_audio_buffer_t *buffer,
		uint32_t capacity_bytes,
		uint32_t frame_bytes);

void mws_source_audio_buffer_destroy(
		mws_source_audio_buffer_t *buffer);

uint32_t mws_source_audio_buffer_queued_bytes(
		const mws_source_audio_buffer_t *buffer);

uint32_t mws_source_audio_buffer_free_bytes(
		const mws_source_audio_buffer_t *buffer);

uint32_t mws_source_audio_buffer_allocated_bytes(
		const mws_source_audio_buffer_t *buffer);

void mws_source_audio_buffer_write(
		mws_source_audio_buffer_t *buffer,
		const uint8_t *data,
		uint32_t data_length);

bool mws_source_audio_buffer_write_with_policy(
		mws_source_audio_buffer_t *buffer,
		const uint8_t *data,
		uint32_t data_length,
		mws_playback_overflow_policy_t policy,
		uint32_t *accepted_bytes_out,
		uint32_t *dropped_oldest_bytes_out,
		uint32_t *dropped_newest_bytes_out);

uint32_t mws_source_audio_buffer_copy(
		const mws_source_audio_buffer_t *buffer,
		uint8_t *destination,
		uint32_t destination_capacity_bytes);

void mws_source_audio_buffer_consume(
		mws_source_audio_buffer_t *buffer,
		uint32_t data_length);

uint32_t mws_source_audio_buffer_discard_all(
		mws_source_audio_buffer_t *buffer);

#endif
