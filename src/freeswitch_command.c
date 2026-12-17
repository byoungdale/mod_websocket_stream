#include "freeswitch_command.h"

#include <stddef.h>
#include <string.h>

#define MWS_MODULE_NAME "mod_websocket_stream"
#define MWS_MODULE_FILENAME MWS_MODULE_NAME ".so"
#define MWS_MAX_COMMAND_UNWRAP_DEPTH 16U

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

static bool ascii_token_is_equal(
		const char *token,
		size_t token_length,
		const char *value)
{
	size_t index;

	if (!token || !value || strlen(value) != token_length) {
		return false;
	}
	for (index = 0; index < token_length; index++) {
		if (ascii_to_lower((unsigned char) token[index]) !=
				ascii_to_lower((unsigned char) value[index])) {
			return false;
		}
	}

	return true;
}

static bool slice_next_token(
		const char **cursor,
		const char *end,
		const char **token_out,
		size_t *token_length_out)
{
	const char *position;
	const char *token;

	if (!cursor || !*cursor || !end || *cursor > end) {
		return false;
	}

	position = *cursor;
	while (position < end && ascii_is_space((unsigned char) *position)) {
		position++;
	}
	if (position >= end) {
		*cursor = end;
		return false;
	}

	token = position;
	while (position < end && !ascii_is_space((unsigned char) *position)) {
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

static bool slice_starts_with_word(
		const char *text,
		size_t text_length,
		const char *word)
{
	const char *cursor;
	const char *end;
	const char *token;
	size_t token_length;

	if (!text || !text_length || !word || !*word) {
		return false;
	}

	cursor = text;
	end = text + text_length;
	if (!slice_next_token(&cursor, end, &token, &token_length)) {
		return false;
	}

	return ascii_token_is_equal(token, token_length, word);
}

static void strip_surrounding_quotes(
		const char **token,
		size_t *token_length)
{
	while (*token_length &&
			((*token)[0] == '"' || (*token)[0] == '\'')) {
		(*token)++;
		(*token_length)--;
	}
	while (*token_length &&
			((*token)[*token_length - 1] == '"' ||
			 (*token)[*token_length - 1] == '\'')) {
		(*token_length)--;
	}
}

static bool token_names_this_module(
		const char *token,
		size_t token_length)
{
	size_t index;
	size_t basename_offset = 0;

	strip_surrounding_quotes(&token, &token_length);
	for (index = 0; index < token_length; index++) {
		if (token[index] == '/' || token[index] == '\\') {
			basename_offset = index + 1;
		}
	}
	token += basename_offset;
	token_length -= basename_offset;
	strip_surrounding_quotes(&token, &token_length);

	return ascii_token_is_equal(token, token_length, MWS_MODULE_NAME) ||
			ascii_token_is_equal(token, token_length, MWS_MODULE_FILENAME);
}

static bool arguments_slice_name_this_module(
		const char *arguments,
		size_t arguments_length)
{
	const char *cursor;
	const char *end;

	if (!arguments || !arguments_length) {
		return false;
	}

	cursor = arguments;
	end = arguments + arguments_length;
	while (cursor < end) {
		const char *token;
		size_t token_length;

		while (cursor < end && ascii_is_space((unsigned char) *cursor)) {
			cursor++;
		}
		if (cursor >= end) {
			break;
		}

		if (*cursor == '"' || *cursor == '\'') {
			char quote = *cursor++;

			token = cursor;
			while (cursor < end && *cursor != quote) {
				cursor++;
			}
			token_length = (size_t) (cursor - token);
			if (cursor < end && *cursor == quote) {
				cursor++;
			}
		} else {
			token = cursor;
			while (cursor < end && !ascii_is_space((unsigned char) *cursor)) {
				cursor++;
			}
			token_length = (size_t) (cursor - token);
		}

		if (token_names_this_module(token, token_length)) {
			return true;
		}
	}

	return false;
}

static bool command_slice_would_stop(
		const char *name,
		size_t name_length,
		const char *arguments,
		size_t arguments_length,
		unsigned int depth);

static bool text_slice_contains_stopping_expansion(
		const char *text,
		size_t text_length,
		unsigned int depth)
{
	size_t index = 0;

	if (depth > MWS_MAX_COMMAND_UNWRAP_DEPTH) {
		return true;
	}
	if (!text || text_length < 4) {
		return false;
	}

	while (index + 1 < text_length) {
		size_t scan;
		unsigned int brace_depth;
		size_t expr_start;
		size_t expr_end;
		size_t name_start;
		size_t name_end;
		size_t open_paren;
		size_t close_paren;
		unsigned int paren_depth;

		if (text[index] != '$' || text[index + 1] != '{') {
			index++;
			continue;
		}

		expr_start = index + 2;
		brace_depth = 1;
		for (scan = expr_start; scan < text_length && brace_depth > 0; scan++) {
			if (text[scan] == '{') {
				brace_depth++;
			} else if (text[scan] == '}') {
				brace_depth--;
			}
		}
		if (brace_depth != 0) {
			index += 2;
			continue;
		}
		expr_end = scan - 1;

		name_start = expr_start;
		while (name_start < expr_end &&
				ascii_is_space((unsigned char) text[name_start])) {
			name_start++;
		}
		open_paren = name_start;
		while (open_paren < expr_end && text[open_paren] != '(') {
			open_paren++;
		}
		if (open_paren < expr_end) {
			name_end = open_paren;
			while (name_end > name_start &&
					ascii_is_space((unsigned char) text[name_end - 1])) {
				name_end--;
			}

			paren_depth = 1;
			for (close_paren = open_paren + 1;
					close_paren < expr_end && paren_depth > 0;
					close_paren++) {
				if (text[close_paren] == '(') {
					paren_depth++;
				} else if (text[close_paren] == ')') {
					paren_depth--;
				}
			}
			if (paren_depth == 0) {
				size_t args_start = open_paren + 1;
				size_t args_length = (close_paren - 1) - args_start;

				if (command_slice_would_stop(
						text + name_start,
						name_end - name_start,
						text + args_start,
						args_length,
						depth + 1)) {
					return true;
				}
			}
		}

		/* Continue scanning inside the expression to catch nested ${...}. */
		index += 2;
	}

	return false;
}

static bool unwrapped_command_slice_would_stop(
		const char *command_text,
		size_t command_length,
		unsigned int depth)
{
	const char *cursor = command_text;
	const char *end = command_text ? command_text + command_length : NULL;
	const char *inner_name;
	size_t inner_name_length;

	if (!command_text || !command_length) {
		return false;
	}
	if (!slice_next_token(&cursor, end, &inner_name, &inner_name_length)) {
		return false;
	}
	while (cursor < end && ascii_is_space((unsigned char) *cursor)) {
		cursor++;
	}

	return command_slice_would_stop(
			inner_name,
			inner_name_length,
			cursor < end ? cursor : NULL,
			cursor < end ? (size_t) (end - cursor) : 0,
			depth + 1);
}

static bool command_slice_would_stop(
		const char *name,
		size_t name_length,
		const char *arguments,
		size_t arguments_length,
		unsigned int depth)
{
	if (depth > MWS_MAX_COMMAND_UNWRAP_DEPTH) {
		return true;
	}
	if (!name || !name_length) {
		return false;
	}

	while (name_length && ascii_is_space((unsigned char) *name)) {
		name++;
		name_length--;
	}
	while (name_length && ascii_is_space((unsigned char) name[name_length - 1])) {
		name_length--;
	}
	if (!name_length) {
		return false;
	}

	if (ascii_token_is_equal(name, name_length, "shutdown")) {
		return true;
	}
	if (ascii_token_is_equal(name, name_length, "fsctl") &&
			(slice_starts_with_word(arguments, arguments_length, "shutdown") ||
			 slice_starts_with_word(arguments, arguments_length, "crash"))) {
		return true;
	}
	if ((ascii_token_is_equal(name, name_length, "unload") ||
			ascii_token_is_equal(name, name_length, "reload")) &&
			arguments_slice_name_this_module(arguments, arguments_length)) {
		return true;
	}
	if (ascii_token_is_equal(name, name_length, "bgapi") ||
			ascii_token_is_equal(name, name_length, "api")) {
		return unwrapped_command_slice_would_stop(
				arguments,
				arguments_length,
				depth);
	}
	if (ascii_token_is_equal(name, name_length, "expand")) {
		if (text_slice_contains_stopping_expansion(
				arguments,
				arguments_length,
				depth + 1)) {
			return true;
		}
		return unwrapped_command_slice_would_stop(
				arguments,
				arguments_length,
				depth);
	}
	if (ascii_token_is_equal(name, name_length, "sched_api")) {
		const char *cursor = arguments;
		const char *end = arguments ? arguments + arguments_length : NULL;

		/* sched_api <time> <group> <command...> */
		if (!arguments || !arguments_length ||
				!slice_next_token(&cursor, end, NULL, NULL) ||
				!slice_next_token(&cursor, end, NULL, NULL)) {
			return false;
		}
		return unwrapped_command_slice_would_stop(
				cursor,
				(size_t) (end - cursor),
				depth);
	}
	if (ascii_token_is_equal(name, name_length, "eval")) {
		return text_slice_contains_stopping_expansion(
				arguments,
				arguments_length,
				depth + 1);
	}

	return false;
}

bool mws_freeswitch_command_parse(
		char *text,
		mws_freeswitch_command_t *command)
{
	char *arguments;

	if (!command) {
		return false;
	}
	command->name = NULL;
	command->arguments = NULL;
	if (!text) {
		return false;
	}

	while (*text && ascii_is_space((unsigned char) *text)) {
		text++;
	}
	if (!*text) {
		return false;
	}

	command->name = text;
	arguments = text;
	while (*arguments && !ascii_is_space((unsigned char) *arguments)) {
		arguments++;
	}
	if (!*arguments) {
		return true;
	}

	*arguments++ = '\0';
	while (*arguments && ascii_is_space((unsigned char) *arguments)) {
		arguments++;
	}
	if (*arguments) {
		command->arguments = arguments;
	}

	return true;
}

bool mws_freeswitch_command_would_stop_module_or_server(
		const mws_freeswitch_command_t *command)
{
	if (!command || !command->name) {
		return false;
	}

	return command_slice_would_stop(
			command->name,
			strlen(command->name),
			command->arguments,
			command->arguments ? strlen(command->arguments) : 0,
			0);
}
