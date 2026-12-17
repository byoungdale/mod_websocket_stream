#ifndef MWS_PLAYBACK_MARKS_H
#define MWS_PLAYBACK_MARKS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MWS_PLAYBACK_MARKS_CAPACITY 64
#define MWS_MAXIMUM_MARK_NAME_BYTES 128

typedef struct {
	char name[MWS_MAXIMUM_MARK_NAME_BYTES + 1];
	uint64_t source_sample_offset;
	uint64_t playback_sample_offset;
	bool resolved;
} mws_playback_mark_t;

typedef struct {
	mws_playback_mark_t entries[MWS_PLAYBACK_MARKS_CAPACITY];
	size_t read_index;
	size_t write_index;
	size_t count;
} mws_playback_marks_t;

void mws_playback_marks_init(mws_playback_marks_t *marks);
void mws_playback_marks_clear(mws_playback_marks_t *marks);
size_t mws_playback_marks_count(const mws_playback_marks_t *marks);
bool mws_playback_mark_name_is_valid(const char *name);

bool mws_playback_marks_push(
		mws_playback_marks_t *marks,
		const char *name,
		uint64_t source_sample_offset,
		uint64_t current_source_consumed,
		uint64_t current_playback_produced);

void mws_playback_marks_resolve_source(
		mws_playback_marks_t *marks,
		uint64_t current_source_consumed,
		uint64_t current_playback_produced);

uint64_t mws_playback_marks_next_playback_offset(
		const mws_playback_marks_t *marks);

bool mws_playback_marks_pop_ready(
		mws_playback_marks_t *marks,
		uint64_t current_playback_consumed,
		char *name_out,
		size_t name_capacity);

#endif
