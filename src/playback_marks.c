#include "playback_marks.h"

#include <stdio.h>
#include <string.h>

void mws_playback_marks_init(mws_playback_marks_t *marks)
{
	if (!marks) {
		return;
	}
	memset(marks, 0, sizeof(*marks));
}

void mws_playback_marks_clear(mws_playback_marks_t *marks)
{
	if (!marks) {
		return;
	}
	marks->read_index = 0;
	marks->write_index = 0;
	marks->count = 0;
}

size_t mws_playback_marks_count(const mws_playback_marks_t *marks)
{
	return marks ? marks->count : 0;
}

bool mws_playback_mark_name_is_valid(const char *name)
{
	size_t length = 0;

	if (!name || !*name) {
		return false;
	}
	for (; name[length] != '\0'; length++) {
		unsigned char ch = (unsigned char) name[length];

		if (length >= MWS_MAXIMUM_MARK_NAME_BYTES) {
			return false;
		}
		if (ch < 0x20U || ch == 0x7FU) {
			return false;
		}
	}
	return length > 0;
}

bool mws_playback_marks_push(
		mws_playback_marks_t *marks,
		const char *name,
		uint64_t source_sample_offset,
		uint64_t current_source_consumed,
		uint64_t current_playback_produced)
{
	mws_playback_mark_t *entry;

	if (!marks || !mws_playback_mark_name_is_valid(name) ||
			marks->count >= MWS_PLAYBACK_MARKS_CAPACITY) {
		return false;
	}

	entry = &marks->entries[marks->write_index];
	(void) snprintf(entry->name, sizeof(entry->name), "%s", name);
	entry->source_sample_offset = source_sample_offset;
	if (current_source_consumed >= source_sample_offset) {
		entry->playback_sample_offset = current_playback_produced;
		entry->resolved = true;
	} else {
		entry->playback_sample_offset = UINT64_MAX;
		entry->resolved = false;
	}
	marks->write_index = (marks->write_index + 1U) % MWS_PLAYBACK_MARKS_CAPACITY;
	marks->count++;
	return true;
}

void mws_playback_marks_resolve_source(
		mws_playback_marks_t *marks,
		uint64_t current_source_consumed,
		uint64_t current_playback_produced)
{
	size_t index;

	if (!marks || !marks->count) {
		return;
	}

	for (index = 0; index < marks->count; index++) {
		size_t slot = (marks->read_index + index) % MWS_PLAYBACK_MARKS_CAPACITY;
		mws_playback_mark_t *entry = &marks->entries[slot];

		if (!entry->resolved &&
				current_source_consumed >= entry->source_sample_offset) {
			entry->playback_sample_offset = current_playback_produced;
			entry->resolved = true;
		}
	}
}

uint64_t mws_playback_marks_next_playback_offset(
		const mws_playback_marks_t *marks)
{
	const mws_playback_mark_t *head;

	if (!marks || !marks->count) {
		return UINT64_MAX;
	}
	head = &marks->entries[marks->read_index];
	return head->resolved ? head->playback_sample_offset : UINT64_MAX;
}

bool mws_playback_marks_pop_ready(
		mws_playback_marks_t *marks,
		uint64_t current_playback_consumed,
		char *name_out,
		size_t name_capacity)
{
	const mws_playback_mark_t *head;

	if (!marks || !marks->count) {
		return false;
	}
	head = &marks->entries[marks->read_index];
	if (!head->resolved ||
			current_playback_consumed < head->playback_sample_offset) {
		return false;
	}

	if (name_out && name_capacity) {
		(void) snprintf(name_out, name_capacity, "%s", head->name);
	}
	marks->read_index = (marks->read_index + 1U) % MWS_PLAYBACK_MARKS_CAPACITY;
	marks->count--;
	return true;
}
