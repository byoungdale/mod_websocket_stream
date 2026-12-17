#include "stream_overrides.h"

#include <arpa/inet.h>
#include <curl/curl.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const k_override_option_names[] = {
	"sample_rate",
	"outbound_sample_rate",
	"inbound_sample_rate",
	"encoding",
	"inbound_channels",
	"channel_to_websocket",
	"websocket_to_channel",
	"reconnect_attempts",
	"reconnect_delay_ms",
	"connect_timeout_ms",
	"tcp_keepalive",
	"ping_interval_ms",
	"pong_timeout_ms",
	"statistics_interval_ms",
	"api_commands",
	"forward_dtmf",
	"tls_ca_file",
	"tls_ca_path",
	"tls_client_cert",
	"tls_client_key",
	"proxy",
	"playback_buffer_ms",
	"playback_overflow_policy",
	"playback_flush_idle_ms",
	"websocket_to_channel_mode",
	"playback_duck_db",
	"redact_url_query",
	"require_tls"
};

static unsigned char ascii_tolower(unsigned char ch)
{
	if (ch >= 'A' && ch <= 'Z') {
		return (unsigned char) (ch - 'A' + 'a');
	}
	return ch;
}

static bool ascii_equals_ignore_case(const char *left, const char *right)
{
	if (!left || !right) {
		return false;
	}
	while (*left && *right) {
		if (ascii_tolower((unsigned char) *left) !=
				ascii_tolower((unsigned char) *right)) {
			return false;
		}
		left++;
		right++;
	}
	return *left == '\0' && *right == '\0';
}

static bool ascii_prefix_ignore_case(const char *text, const char *prefix)
{
	if (!text || !prefix) {
		return false;
	}
	while (*prefix) {
		if (!*text ||
				ascii_tolower((unsigned char) *text) !=
				ascii_tolower((unsigned char) *prefix)) {
			return false;
		}
		text++;
		prefix++;
	}
	return true;
}

static void write_error(
		char *error_out,
		size_t error_capacity,
		const char *message)
{
	if (!error_out || !error_capacity) {
		return;
	}
	(void) snprintf(error_out, error_capacity, "%s", message ? message : "");
}

static bool parse_strict_int_range(
		const char *value,
		int minimum,
		int maximum,
		int *result_out)
{
	char *end = NULL;
	long long parsed;

	if (!value || !*value || !result_out) {
		return false;
	}
	if (value[0] == '-') {
		if (minimum >= 0 || value[1] < '0' || value[1] > '9') {
			return false;
		}
	} else if (value[0] < '0' || value[0] > '9') {
		return false;
	}

	errno = 0;
	parsed = strtoll(value, &end, 10);
	if (errno != 0 || !end || *end != '\0') {
		return false;
	}
	if (parsed < (long long) minimum || parsed > (long long) maximum) {
		return false;
	}

	*result_out = (int) parsed;
	return true;
}

static bool parse_strict_bool(const char *value, bool *result_out)
{
	if (!value || !*value || !result_out) {
		return false;
	}
	if (ascii_equals_ignore_case(value, "true") ||
			ascii_equals_ignore_case(value, "yes") ||
			strcmp(value, "1") == 0) {
		*result_out = true;
		return true;
	}
	if (ascii_equals_ignore_case(value, "false") ||
			ascii_equals_ignore_case(value, "no") ||
			strcmp(value, "0") == 0) {
		*result_out = false;
		return true;
	}
	return false;
}

const char *const *mws_stream_override_option_names(size_t *count_out)
{
	if (count_out) {
		*count_out = sizeof(k_override_option_names) /
				sizeof(k_override_option_names[0]);
	}
	return k_override_option_names;
}

bool mws_is_stream_header_override_name(const char *name)
{
	size_t prefix_length = sizeof(MWS_STREAM_HEADER_VARIABLE_PREFIX) - 1U;

	return name &&
			strncmp(name, MWS_STREAM_HEADER_VARIABLE_PREFIX, prefix_length) == 0 &&
			name[prefix_length] != '\0';
}

bool mws_option_string_is_valid(const char *value, size_t max_bytes)
{
	size_t length = 0;

	if (!value || max_bytes == 0) {
		return false;
	}
	for (; value[length] != '\0'; length++) {
		unsigned char ch = (unsigned char) value[length];

		if (length + 1 >= max_bytes) {
			return false;
		}
		if (ch < 0x20U || ch == 0x7FU) {
			return false;
		}
	}
	return true;
}

static bool is_ascii_host_label_char(unsigned char ch)
{
	return (ch >= 'a' && ch <= 'z') ||
			(ch >= 'A' && ch <= 'Z') ||
			(ch >= '0' && ch <= '9') ||
			ch == '-' || ch == '_';
}

static bool is_valid_hostname_pattern(const char *pattern, bool allow_wildcard)
{
	const char *cursor = pattern;
	size_t label_length = 0;
	size_t total_length = 0;

	if (!pattern || !*pattern) {
		return false;
	}
	if (allow_wildcard && pattern[0] == '*' && pattern[1] == '.') {
		cursor = pattern + 2;
		if (!*cursor) {
			return false;
		}
	}

	while (*cursor) {
		unsigned char ch = (unsigned char) *cursor;

		if (ch == '.') {
			if (label_length == 0) {
				return false;
			}
			label_length = 0;
			if (cursor[1] == '\0') {
				break;
			}
		} else if (is_ascii_host_label_char(ch)) {
			label_length++;
			if (label_length > 63U) {
				return false;
			}
		} else {
			return false;
		}
		total_length++;
		if (total_length > 255U) {
			return false;
		}
		cursor++;
	}

	return total_length > 0;
}

static bool normalize_host_token(
		const char *input,
		size_t input_length,
		char *out,
		size_t out_capacity)
{
	if (!input || !out || out_capacity < 2U) {
		return false;
	}
	if (input_length >= 2U && input[0] == '[' && input[input_length - 1U] == ']') {
		input++;
		input_length -= 2U;
	}
	if (input_length > 1U && input[input_length - 1U] == '.') {
		input_length--;
	}
	if (input_length == 0 || input_length >= out_capacity) {
		return false;
	}
	memcpy(out, input, input_length);
	out[input_length] = '\0';
	return true;
}

static bool parse_ip_address(
		const char *token,
		int *family_out,
		struct in_addr *v4_out,
		struct in6_addr *v6_out)
{
	char normalized[256];

	if (!token || !*token) {
		return false;
	}
	if (!normalize_host_token(token, strlen(token), normalized, sizeof(normalized))) {
		return false;
	}
	if (inet_pton(AF_INET, normalized, v4_out) == 1) {
		*family_out = AF_INET;
		return true;
	}
	if (inet_pton(AF_INET6, normalized, v6_out) == 1) {
		*family_out = AF_INET6;
		return true;
	}
	return false;
}

static bool parse_allowed_host_entry(
		const char *entry,
		size_t entry_length,
		int *kind_out,
		struct in_addr *v4_out,
		struct in6_addr *v6_out,
		int *prefix_out,
		char *host_out,
		size_t host_capacity)
{
	char token[256];
	char *slash;

	/*
	 * kind_out values:
	 * 1 = exact hostname
	 * 2 = wildcard hostname (*.suffix, host_out stores suffix without "*.")
	 * 3 = IPv4 exact/CIDR (prefix_out 0..32)
	 * 4 = IPv6 exact/CIDR (prefix_out 0..128)
	 */
	if (!entry || entry_length == 0 || entry_length >= sizeof(token)) {
		return false;
	}
	memcpy(token, entry, entry_length);
	token[entry_length] = '\0';

	slash = strchr(token, '/');
	if (slash) {
		char addr_part[256];
		size_t addr_length = (size_t) (slash - token);
		const char *prefix_str = slash + 1;
		int family = 0;
		int prefix = 0;

		if (strchr(prefix_str, '/') != NULL || addr_length == 0 ||
				addr_length >= sizeof(addr_part)) {
			return false;
		}
		memcpy(addr_part, token, addr_length);
		addr_part[addr_length] = '\0';
		if (!parse_ip_address(addr_part, &family, v4_out, v6_out)) {
			return false;
		}
		if (!parse_strict_int_range(
				prefix_str,
				0,
				family == AF_INET ? 32 : 128,
				&prefix)) {
			return false;
		}
		if (kind_out) {
			*kind_out = (family == AF_INET) ? 3 : 4;
		}
		if (prefix_out) {
			*prefix_out = prefix;
		}
		return true;
	}

	{
		int family = 0;

		if (parse_ip_address(token, &family, v4_out, v6_out)) {
			if (kind_out) {
				*kind_out = (family == AF_INET) ? 3 : 4;
			}
			if (prefix_out) {
				*prefix_out = (family == AF_INET) ? 32 : 128;
			}
			return true;
		}
	}

	if (!is_valid_hostname_pattern(token, true)) {
		return false;
	}
	if (token[0] == '*' && token[1] == '.') {
		if (kind_out) {
			*kind_out = 2;
		}
		if (host_out && host_capacity) {
			if (!normalize_host_token(
					token + 2,
					strlen(token + 2),
					host_out,
					host_capacity)) {
				return false;
			}
		}
		return true;
	}

	if (kind_out) {
		*kind_out = 1;
	}
	if (host_out && host_capacity) {
		if (!normalize_host_token(token, strlen(token), host_out, host_capacity)) {
			return false;
		}
	}
	return true;
}

static bool ipv4_matches_cidr(
		const struct in_addr *target,
		const struct in_addr *network,
		int prefix)
{
	uint32_t target_host = ntohl(target->s_addr);
	uint32_t network_host = ntohl(network->s_addr);
	uint32_t mask;

	if (prefix <= 0) {
		return true;
	}
	if (prefix >= 32) {
		return target_host == network_host;
	}
	mask = ~0U << (unsigned int) (32 - prefix);
	return (target_host & mask) == (network_host & mask);
}

static bool ipv6_matches_cidr(
		const struct in6_addr *target,
		const struct in6_addr *network,
		int prefix)
{
	int full_bytes = prefix / 8;
	int rem_bits = prefix % 8;

	if (full_bytes > 0 &&
			memcmp(target->s6_addr, network->s6_addr, (size_t) full_bytes) != 0) {
		return false;
	}
	if (rem_bits > 0) {
		uint8_t mask = (uint8_t) (0xFFU << (8 - rem_bits));

		if ((target->s6_addr[full_bytes] & mask) !=
				(network->s6_addr[full_bytes] & mask)) {
			return false;
		}
	}
	return true;
}

static bool is_list_whitespace(char ch)
{
	return ch == ' ' || ch == '\t';
}

bool mws_allowed_hosts_is_valid(const char *allowed_hosts)
{
	const char *cursor;
	bool saw_any_non_ws = false;

	if (!allowed_hosts) {
		return true;
	}
	if (!mws_option_string_is_valid(
			allowed_hosts,
			MWS_MAXIMUM_ALLOWED_HOSTS_BYTES)) {
		return false;
	}

	cursor = allowed_hosts;
	while (*cursor && is_list_whitespace(*cursor)) {
		cursor++;
	}
	if (*cursor == '\0') {
		return true;
	}

	cursor = allowed_hosts;
	for (;;) {
		const char *start = cursor;
		const char *end;
		struct in_addr v4;
		struct in6_addr v6;

		while (*start && is_list_whitespace(*start)) {
			start++;
		}
		end = start;
		while (*end && *end != ',') {
			end++;
		}
		{
			const char *trimmed_end = end;

			while (trimmed_end > start && is_list_whitespace(trimmed_end[-1])) {
				trimmed_end--;
			}
			if (trimmed_end == start) {
				return false;
			}
			if (!parse_allowed_host_entry(
					start,
					(size_t) (trimmed_end - start),
					NULL,
					&v4,
					&v6,
					NULL,
					NULL,
					0)) {
				return false;
			}
			saw_any_non_ws = true;
		}
		if (*end == '\0') {
			break;
		}
		cursor = end + 1;
	}

	return saw_any_non_ws;
}

bool mws_host_matches_allowed_hosts(
		const char *host,
		const char *allowed_hosts)
{
	char normalized_host[256];
	int host_family = 0;
	struct in_addr host_v4;
	struct in6_addr host_v6;
	bool host_is_ip;
	const char *cursor;

	if (!allowed_hosts) {
		return true;
	}
	cursor = allowed_hosts;
	while (*cursor && is_list_whitespace(*cursor)) {
		cursor++;
	}
	if (*cursor == '\0') {
		return true;
	}
	if (!host || !*host) {
		return false;
	}
	if (!normalize_host_token(
			host,
			strlen(host),
			normalized_host,
			sizeof(normalized_host))) {
		return false;
	}
	host_is_ip = parse_ip_address(
			normalized_host,
			&host_family,
			&host_v4,
			&host_v6);

	cursor = allowed_hosts;
	for (;;) {
		const char *start = cursor;
		const char *end;
		const char *trimmed_end;
		int kind = 0;
		struct in_addr entry_v4;
		struct in6_addr entry_v6;
		int prefix = 0;
		char entry_host[256];

		while (*start && is_list_whitespace(*start)) {
			start++;
		}
		end = start;
		while (*end && *end != ',') {
			end++;
		}
		trimmed_end = end;
		while (trimmed_end > start && is_list_whitespace(trimmed_end[-1])) {
			trimmed_end--;
		}
		if (trimmed_end > start && parse_allowed_host_entry(
				start,
				(size_t) (trimmed_end - start),
				&kind,
				&entry_v4,
				&entry_v6,
				&prefix,
				entry_host,
				sizeof(entry_host))) {
			if (kind == 3 && host_is_ip && host_family == AF_INET) {
				if (ipv4_matches_cidr(&host_v4, &entry_v4, prefix)) {
					return true;
				}
			} else if (kind == 4 && host_is_ip && host_family == AF_INET6) {
				if (ipv6_matches_cidr(&host_v6, &entry_v6, prefix)) {
					return true;
				}
			} else if (kind == 1 && !host_is_ip) {
				if (ascii_equals_ignore_case(normalized_host, entry_host)) {
					return true;
				}
			} else if (kind == 2 && !host_is_ip) {
				size_t host_len = strlen(normalized_host);
				size_t suffix_len = strlen(entry_host);

				if (host_len > suffix_len + 1U &&
						normalized_host[host_len - suffix_len - 1U] == '.' &&
						ascii_equals_ignore_case(
							normalized_host + (host_len - suffix_len),
							entry_host)) {
					return true;
				}
			}
		}

		if (*end == '\0') {
			break;
		}
		cursor = end + 1;
	}

	return false;
}

bool mws_validate_stream_url_policy(
		const char *url,
		bool require_tls,
		const char *allowed_hosts,
		char *error_out,
		size_t error_capacity)
{
	size_t length = 0;
	const unsigned char *cursor;
	CURLU *handle = NULL;
	char *scheme = NULL;
	char *host = NULL;
	bool valid = false;

	if (!url || !*url) {
		write_error(error_out, error_capacity, "-ERR missing WebSocket URL");
		return false;
	}
	if (!ascii_prefix_ignore_case(url, "ws://") &&
			!ascii_prefix_ignore_case(url, "wss://")) {
		write_error(
				error_out,
				error_capacity,
				"-ERR WebSocket URL must begin with ws:// or wss://");
		return false;
	}
	for (cursor = (const unsigned char *) url; *cursor; cursor++) {
		length++;
		if (length > MWS_MAXIMUM_URL_BYTES) {
			write_error(
					error_out,
					error_capacity,
					"-ERR WebSocket URL exceeds 4096 bytes");
			return false;
		}
		if (*cursor <= 0x20U || *cursor == 0x7FU) {
			write_error(
					error_out,
					error_capacity,
					"-ERR WebSocket URL contains invalid whitespace or "
					"control characters");
			return false;
		}
	}

	handle = curl_url();
	if (!handle) {
		write_error(
				error_out,
				error_capacity,
				"-ERR could not allocate WebSocket URL parser");
		return false;
	}
	if (curl_url_set(handle, CURLUPART_URL, url, 0) != CURLUE_OK) {
		write_error(
				error_out,
				error_capacity,
				"-ERR invalid WebSocket URL syntax");
		goto done;
	}
	if (curl_url_get(handle, CURLUPART_SCHEME, &scheme, 0) != CURLUE_OK ||
			!scheme ||
			(!ascii_equals_ignore_case(scheme, "ws") &&
			 !ascii_equals_ignore_case(scheme, "wss"))) {
		write_error(
				error_out,
				error_capacity,
				"-ERR WebSocket URL must begin with ws:// or wss://");
		goto done;
	}
	if (require_tls && !ascii_equals_ignore_case(scheme, "wss")) {
		write_error(
				error_out,
				error_capacity,
				"-ERR WebSocket URL must use wss:// when require_tls is enabled");
		goto done;
	}
	if (curl_url_get(handle, CURLUPART_HOST, &host, 0) != CURLUE_OK ||
			!host || host[0] == '\0') {
		write_error(
				error_out,
				error_capacity,
				"-ERR WebSocket URL must include a non-empty host");
		goto done;
	}
	if (allowed_hosts && *allowed_hosts &&
			!mws_host_matches_allowed_hosts(host, allowed_hosts)) {
		write_error(
				error_out,
				error_capacity,
				"-ERR WebSocket host is not permitted by allowed_hosts policy");
		goto done;
	}
	valid = true;

done:
	if (scheme) {
		curl_free(scheme);
	}
	if (host) {
		curl_free(host);
	}
	curl_url_cleanup(handle);
	return valid;
}

bool mws_validate_stream_url(
		const char *url,
		char *error_out,
		size_t error_capacity)
{
	return mws_validate_stream_url_policy(
			url,
			false,
			NULL,
			error_out,
			error_capacity);
}

static void redact_url_fallback(const char *url, char *out, size_t out_capacity)
{
	const char *scheme_end;
	const char *authority_start;
	const char *authority_end;
	const char *at_sign = NULL;
	const char *query_or_frag;
	const char *cursor;
	size_t written = 0;

	if (!out || !out_capacity) {
		return;
	}
	out[0] = '\0';
	if (!url || !*url) {
		return;
	}

	query_or_frag = url + strlen(url);
	for (cursor = url; *cursor; cursor++) {
		if (*cursor == '?' || *cursor == '#') {
			query_or_frag = cursor;
			break;
		}
	}

	scheme_end = strstr(url, "://");
	if (scheme_end && scheme_end < query_or_frag) {
		authority_start = scheme_end + 3;
		authority_end = authority_start;
		while (authority_end < query_or_frag && *authority_end != '/') {
			if (*authority_end == '@') {
				at_sign = authority_end;
			}
			authority_end++;
		}
		if (at_sign) {
			size_t prefix_len = (size_t) (authority_start - url);
			size_t tail_len = (size_t) (query_or_frag - (at_sign + 1));

			if (prefix_len >= out_capacity) {
				prefix_len = out_capacity - 1U;
			}
			memcpy(out, url, prefix_len);
			written = prefix_len;
			if (tail_len > out_capacity - 1U - written) {
				tail_len = out_capacity - 1U - written;
			}
			memcpy(out + written, at_sign + 1, tail_len);
			written += tail_len;
			out[written] = '\0';
			return;
		}
	}

	written = (size_t) (query_or_frag - url);
	if (written >= out_capacity) {
		written = out_capacity - 1U;
	}
	memcpy(out, url, written);
	out[written] = '\0';
}

bool mws_redact_url_for_display(
		const char *url,
		char *out,
		size_t out_capacity)
{
	CURLU *handle = NULL;
	char *redacted = NULL;
	bool ok = false;

	if (!out || !out_capacity) {
		return false;
	}
	out[0] = '\0';
	if (!url || !*url) {
		return true;
	}

	handle = curl_url();
	if (handle && curl_url_set(handle, CURLUPART_URL, url, 0) == CURLUE_OK) {
		(void) curl_url_set(handle, CURLUPART_USER, NULL, 0);
		(void) curl_url_set(handle, CURLUPART_PASSWORD, NULL, 0);
		(void) curl_url_set(handle, CURLUPART_OPTIONS, NULL, 0);
		(void) curl_url_set(handle, CURLUPART_QUERY, NULL, 0);
		(void) curl_url_set(handle, CURLUPART_FRAGMENT, NULL, 0);
		if (curl_url_get(handle, CURLUPART_URL, &redacted, 0) == CURLUE_OK &&
				redacted) {
			(void) snprintf(out, out_capacity, "%s", redacted);
			ok = true;
		}
	}

	if (redacted) {
		curl_free(redacted);
	}
	if (handle) {
		curl_url_cleanup(handle);
	}
	if (!ok) {
		redact_url_fallback(url, out, out_capacity);
	}
	return ok;
}

mws_override_result_t mws_apply_stream_option_override(
		mws_stream_options_t *options,
		bool global_api_commands_enabled,
		const char *name,
		const char *value,
		char *error_out,
		size_t error_capacity)
{
	mws_global_override_policy_t policy;

	policy.api_commands_enabled = global_api_commands_enabled;
	policy.require_tls = false;
	policy.redact_url_query = false;
	policy.restrict_proxy_override = false;
	return mws_apply_stream_option_override_with_policy(
			options,
			&policy,
			name,
			value,
			error_out,
			error_capacity);
}

mws_override_result_t mws_apply_stream_option_override_with_policy(
		mws_stream_options_t *options,
		const mws_global_override_policy_t *policy,
		const char *name,
		const char *value,
		char *error_out,
		size_t error_capacity)
{
	int parsed_int;
	bool parsed_bool;
	bool global_api_commands_enabled = policy ?
			policy->api_commands_enabled : true;
	bool global_require_tls = policy ? policy->require_tls : false;
	bool global_redact_url_query = policy ? policy->redact_url_query : false;

	if (!options || !name || !*name) {
		write_error(
				error_out,
				error_capacity,
				"-ERR invalid WebSocket stream option");
		return MWS_OVERRIDE_INVALID_VALUE;
	}

	if (mws_is_stream_header_override_name(name)) {
		return MWS_OVERRIDE_HEADER;
	}

	if (strcmp(name, "sample_rate") == 0) {
		if (!parse_strict_int_range(
				value,
				MWS_MINIMUM_SAMPLE_RATE,
				MWS_MAXIMUM_SAMPLE_RATE,
				&parsed_int)) {
			write_error(
					error_out,
					error_capacity,
					"-ERR sample_rate must be an integer between 8000 and 48000");
			return MWS_OVERRIDE_INVALID_VALUE;
		}
		options->target_sample_rate = parsed_int;
		options->sample_rate_overridden = true;
		return MWS_OVERRIDE_OK;
	}

	if (strcmp(name, "outbound_sample_rate") == 0) {
		if (!parse_strict_int_range(
				value,
				MWS_MINIMUM_SAMPLE_RATE,
				MWS_MAXIMUM_SAMPLE_RATE,
				&parsed_int)) {
			write_error(
					error_out,
					error_capacity,
					"-ERR outbound_sample_rate must be an integer between 8000 and 48000");
			return MWS_OVERRIDE_INVALID_VALUE;
		}
		options->outbound_sample_rate = parsed_int;
		return MWS_OVERRIDE_OK;
	}

	if (strcmp(name, "inbound_sample_rate") == 0) {
		if (!parse_strict_int_range(
				value,
				MWS_MINIMUM_SAMPLE_RATE,
				MWS_MAXIMUM_SAMPLE_RATE,
				&parsed_int)) {
			write_error(
					error_out,
					error_capacity,
					"-ERR inbound_sample_rate must be an integer between 8000 and 48000");
			return MWS_OVERRIDE_INVALID_VALUE;
		}
		options->inbound_sample_rate = parsed_int;
		return MWS_OVERRIDE_OK;
	}

	if (strcmp(name, "encoding") == 0) {
		if (ascii_equals_ignore_case(value, "l16") ||
				ascii_equals_ignore_case(value, "s16le")) {
			options->encoding = MWS_AUDIO_ENCODING_L16;
		} else if (ascii_equals_ignore_case(value, "mulaw") ||
				ascii_equals_ignore_case(value, "pcmu")) {
			options->encoding = MWS_AUDIO_ENCODING_MULAW;
		} else if (ascii_equals_ignore_case(value, "alaw") ||
				ascii_equals_ignore_case(value, "pcma")) {
			options->encoding = MWS_AUDIO_ENCODING_ALAW;
		} else {
			write_error(
					error_out,
					error_capacity,
					"-ERR encoding must be l16, mulaw, or alaw");
			return MWS_OVERRIDE_INVALID_VALUE;
		}
		options->encoding_overridden = true;
		return MWS_OVERRIDE_OK;
	}

	if (strcmp(name, "inbound_channels") == 0) {
		if (!parse_strict_int_range(
				value,
				MWS_MINIMUM_INBOUND_CHANNELS,
				MWS_MAXIMUM_INBOUND_CHANNELS,
				&parsed_int)) {
			write_error(
					error_out,
					error_capacity,
					"-ERR inbound_channels must be 1 or 2");
			return MWS_OVERRIDE_INVALID_VALUE;
		}
		options->inbound_channels = parsed_int;
		return MWS_OVERRIDE_OK;
	}

	if (strcmp(name, "channel_to_websocket") == 0) {
		if (ascii_equals_ignore_case(value, "read")) {
			options->channel_to_websocket = MWS_CHANNEL_TO_WEBSOCKET_READ;
		} else if (ascii_equals_ignore_case(value, "write")) {
			options->channel_to_websocket = MWS_CHANNEL_TO_WEBSOCKET_WRITE;
		} else if (ascii_equals_ignore_case(value, "mixed")) {
			options->channel_to_websocket = MWS_CHANNEL_TO_WEBSOCKET_MIXED;
		} else if (ascii_equals_ignore_case(value, "stereo")) {
			options->channel_to_websocket = MWS_CHANNEL_TO_WEBSOCKET_STEREO;
		} else if (ascii_equals_ignore_case(value, "none")) {
			options->channel_to_websocket = MWS_CHANNEL_TO_WEBSOCKET_NONE;
		} else {
			write_error(
					error_out,
					error_capacity,
					"-ERR channel_to_websocket must be read, write, mixed, "
					"stereo, or none");
			return MWS_OVERRIDE_INVALID_VALUE;
		}
		return MWS_OVERRIDE_OK;
	}

	if (strcmp(name, "websocket_to_channel") == 0) {
		if (ascii_equals_ignore_case(value, "write")) {
			options->websocket_to_channel = MWS_WEBSOCKET_TO_CHANNEL_WRITE;
		} else if (ascii_equals_ignore_case(value, "read")) {
			options->websocket_to_channel = MWS_WEBSOCKET_TO_CHANNEL_READ;
		} else if (ascii_equals_ignore_case(value, "none")) {
			options->websocket_to_channel = MWS_WEBSOCKET_TO_CHANNEL_NONE;
		} else {
			write_error(
					error_out,
					error_capacity,
					"-ERR websocket_to_channel must be write, read, or none");
			return MWS_OVERRIDE_INVALID_VALUE;
		}
		return MWS_OVERRIDE_OK;
	}

	if (strcmp(name, "reconnect_attempts") == 0) {
		if (!parse_strict_int_range(
				value,
				0,
				MWS_MAXIMUM_RECONNECT_ATTEMPTS,
				&parsed_int)) {
			write_error(
					error_out,
					error_capacity,
					"-ERR reconnect_attempts must be an integer between 0 and 100");
			return MWS_OVERRIDE_INVALID_VALUE;
		}
		options->reconnect_attempts = parsed_int;
		return MWS_OVERRIDE_OK;
	}

	if (strcmp(name, "reconnect_delay_ms") == 0) {
		if (!parse_strict_int_range(
				value,
				MWS_MINIMUM_RECONNECT_DELAY_MS,
				MWS_MAXIMUM_RECONNECT_DELAY_MS,
				&parsed_int)) {
			write_error(
					error_out,
					error_capacity,
					"-ERR reconnect_delay_ms must be an integer between 100 and 30000");
			return MWS_OVERRIDE_INVALID_VALUE;
		}
		options->reconnect_delay_ms = parsed_int;
		return MWS_OVERRIDE_OK;
	}

	if (strcmp(name, "connect_timeout_ms") == 0) {
		if (!parse_strict_int_range(
				value,
				MWS_MINIMUM_CONNECT_TIMEOUT_MS,
				MWS_MAXIMUM_CONNECT_TIMEOUT_MS,
				&parsed_int)) {
			write_error(
					error_out,
					error_capacity,
					"-ERR connect_timeout_ms must be an integer between 100 and 60000");
			return MWS_OVERRIDE_INVALID_VALUE;
		}
		options->connect_timeout_ms = parsed_int;
		return MWS_OVERRIDE_OK;
	}

	if (strcmp(name, "tcp_keepalive") == 0) {
		if (!parse_strict_bool(value, &parsed_bool)) {
			write_error(
					error_out,
					error_capacity,
					"-ERR tcp_keepalive must be a boolean");
			return MWS_OVERRIDE_INVALID_VALUE;
		}
		options->tcp_keepalive_enabled = parsed_bool;
		return MWS_OVERRIDE_OK;
	}

	if (strcmp(name, "ping_interval_ms") == 0) {
		if (!parse_strict_int_range(
				value,
				0,
				MWS_MAXIMUM_PING_INTERVAL_MS,
				&parsed_int)) {
			write_error(
					error_out,
					error_capacity,
					"-ERR ping_interval_ms must be an integer between 0 and 300000");
			return MWS_OVERRIDE_INVALID_VALUE;
		}
		options->ping_interval_ms = parsed_int;
		return MWS_OVERRIDE_OK;
	}

	if (strcmp(name, "pong_timeout_ms") == 0) {
		if (!parse_strict_int_range(
				value,
				MWS_MINIMUM_PONG_TIMEOUT_MS,
				MWS_MAXIMUM_PONG_TIMEOUT_MS,
				&parsed_int)) {
			write_error(
					error_out,
					error_capacity,
					"-ERR pong_timeout_ms must be an integer between 500 and 60000");
			return MWS_OVERRIDE_INVALID_VALUE;
		}
		options->pong_timeout_ms = parsed_int;
		return MWS_OVERRIDE_OK;
	}

	if (strcmp(name, "statistics_interval_ms") == 0) {
		if (!parse_strict_int_range(
				value,
				0,
				MWS_MAXIMUM_STATISTICS_INTERVAL_MS,
				&parsed_int)) {
			write_error(
					error_out,
					error_capacity,
					"-ERR statistics_interval_ms must be an integer between 0 and 3600000");
			return MWS_OVERRIDE_INVALID_VALUE;
		}
		options->statistics_interval_ms = parsed_int;
		return MWS_OVERRIDE_OK;
	}

	if (strcmp(name, "api_commands") == 0) {
		if (!parse_strict_bool(value, &parsed_bool)) {
			write_error(
					error_out,
					error_capacity,
					"-ERR api_commands must be a boolean");
			return MWS_OVERRIDE_INVALID_VALUE;
		}
		options->api_commands_enabled =
				global_api_commands_enabled && parsed_bool;
		return MWS_OVERRIDE_OK;
	}

	if (strcmp(name, "forward_dtmf") == 0) {
		if (!parse_strict_bool(value, &parsed_bool)) {
			write_error(
					error_out,
					error_capacity,
					"-ERR forward_dtmf must be a boolean");
			return MWS_OVERRIDE_INVALID_VALUE;
		}
		options->forward_dtmf = parsed_bool;
		return MWS_OVERRIDE_OK;
	}

	if (strcmp(name, "tls_ca_file") == 0) {
		if (!mws_option_string_is_valid(value, sizeof(options->tls_ca_file))) {
			write_error(
					error_out,
					error_capacity,
					"-ERR tls_ca_file must be a valid path under 1024 bytes");
			return MWS_OVERRIDE_INVALID_VALUE;
		}
		(void) snprintf(
				options->tls_ca_file,
				sizeof(options->tls_ca_file),
				"%s",
				value);
		return MWS_OVERRIDE_OK;
	}

	if (strcmp(name, "tls_ca_path") == 0) {
		if (!mws_option_string_is_valid(value, sizeof(options->tls_ca_path))) {
			write_error(
					error_out,
					error_capacity,
					"-ERR tls_ca_path must be a valid path under 1024 bytes");
			return MWS_OVERRIDE_INVALID_VALUE;
		}
		(void) snprintf(
				options->tls_ca_path,
				sizeof(options->tls_ca_path),
				"%s",
				value);
		return MWS_OVERRIDE_OK;
	}

	if (strcmp(name, "tls_client_cert") == 0) {
		if (!mws_option_string_is_valid(value, sizeof(options->tls_client_cert))) {
			write_error(
					error_out,
					error_capacity,
					"-ERR tls_client_cert must be a valid path under 1024 bytes");
			return MWS_OVERRIDE_INVALID_VALUE;
		}
		(void) snprintf(
				options->tls_client_cert,
				sizeof(options->tls_client_cert),
				"%s",
				value);
		return MWS_OVERRIDE_OK;
	}

	if (strcmp(name, "tls_client_key") == 0) {
		if (!mws_option_string_is_valid(value, sizeof(options->tls_client_key))) {
			write_error(
					error_out,
					error_capacity,
					"-ERR tls_client_key must be a valid path under 1024 bytes");
			return MWS_OVERRIDE_INVALID_VALUE;
		}
		(void) snprintf(
				options->tls_client_key,
				sizeof(options->tls_client_key),
				"%s",
				value);
		return MWS_OVERRIDE_OK;
	}

	if (strcmp(name, "proxy") == 0) {
		if (!mws_option_string_is_valid(value, sizeof(options->proxy))) {
			write_error(
					error_out,
					error_capacity,
					"-ERR proxy must be a valid string under 1024 bytes");
			return MWS_OVERRIDE_INVALID_VALUE;
		}
		if (policy && policy->restrict_proxy_override &&
				value[0] != '\0' && !ascii_equals_ignore_case(value, "none")) {
			write_error(
					error_out,
					error_capacity,
					"-ERR proxy override is not permitted when allowed_hosts "
					"is configured");
			return MWS_OVERRIDE_INVALID_VALUE;
		}
		options->proxy_configured = true;
		if (value[0] == '\0' || ascii_equals_ignore_case(value, "none")) {
			options->proxy[0] = '\0';
		} else {
			(void) snprintf(
					options->proxy,
					sizeof(options->proxy),
					"%s",
					value);
		}
		return MWS_OVERRIDE_OK;
	}

	if (strcmp(name, "playback_buffer_ms") == 0) {
		if (!parse_strict_int_range(
				value,
				MWS_MINIMUM_PLAYBACK_BUFFER_MS,
				MWS_MAXIMUM_PLAYBACK_BUFFER_MS,
				&parsed_int)) {
			write_error(
					error_out,
					error_capacity,
					"-ERR playback_buffer_ms must be an integer between "
					"200 and 120000");
			return MWS_OVERRIDE_INVALID_VALUE;
		}
		options->playback_buffer_ms = parsed_int;
		return MWS_OVERRIDE_OK;
	}

	if (strcmp(name, "playback_overflow_policy") == 0) {
		if (ascii_equals_ignore_case(value, "drop_oldest")) {
			options->playback_overflow_policy =
					MWS_PLAYBACK_OVERFLOW_DROP_OLDEST;
		} else if (ascii_equals_ignore_case(value, "drop_newest")) {
			options->playback_overflow_policy =
					MWS_PLAYBACK_OVERFLOW_DROP_NEWEST;
		} else {
			write_error(
					error_out,
					error_capacity,
					"-ERR playback_overflow_policy must be drop_oldest "
					"or drop_newest");
			return MWS_OVERRIDE_INVALID_VALUE;
		}
		return MWS_OVERRIDE_OK;
	}

	if (strcmp(name, "playback_flush_idle_ms") == 0) {
		if (!parse_strict_int_range(
				value,
				0,
				MWS_MAXIMUM_PLAYBACK_FLUSH_IDLE_MS,
				&parsed_int)) {
			write_error(
					error_out,
					error_capacity,
					"-ERR playback_flush_idle_ms must be an integer "
					"between 0 and 5000");
			return MWS_OVERRIDE_INVALID_VALUE;
		}
		options->playback_flush_idle_ms = parsed_int;
		return MWS_OVERRIDE_OK;
	}

	if (strcmp(name, "websocket_to_channel_mode") == 0) {
		if (ascii_equals_ignore_case(value, "mix")) {
			options->websocket_to_channel_mode = MWS_PLAYBACK_MIX_MODE_MIX;
		} else if (ascii_equals_ignore_case(value, "replace")) {
			options->websocket_to_channel_mode = MWS_PLAYBACK_MIX_MODE_REPLACE;
		} else if (ascii_equals_ignore_case(value, "duck")) {
			options->websocket_to_channel_mode = MWS_PLAYBACK_MIX_MODE_DUCK;
		} else {
			write_error(
					error_out,
					error_capacity,
					"-ERR websocket_to_channel_mode must be mix, replace, "
					"or duck");
			return MWS_OVERRIDE_INVALID_VALUE;
		}
		return MWS_OVERRIDE_OK;
	}

	if (strcmp(name, "playback_duck_db") == 0) {
		if (!parse_strict_int_range(
				value,
				MWS_MINIMUM_PLAYBACK_DUCK_DB,
				MWS_MAXIMUM_PLAYBACK_DUCK_DB,
				&parsed_int)) {
			write_error(
					error_out,
					error_capacity,
					"-ERR playback_duck_db must be an integer between "
					"-60 and 0");
			return MWS_OVERRIDE_INVALID_VALUE;
		}
		options->playback_duck_db = parsed_int;
		return MWS_OVERRIDE_OK;
	}

	if (strcmp(name, "redact_url_query") == 0) {
		if (!parse_strict_bool(value, &parsed_bool)) {
			write_error(
					error_out,
					error_capacity,
					"-ERR redact_url_query must be a boolean");
			return MWS_OVERRIDE_INVALID_VALUE;
		}
		options->redact_url_query = global_redact_url_query || parsed_bool;
		return MWS_OVERRIDE_OK;
	}

	if (strcmp(name, "require_tls") == 0) {
		if (!parse_strict_bool(value, &parsed_bool)) {
			write_error(
					error_out,
					error_capacity,
					"-ERR require_tls must be a boolean");
			return MWS_OVERRIDE_INVALID_VALUE;
		}
		options->require_tls = global_require_tls || parsed_bool;
		return MWS_OVERRIDE_OK;
	}
	if (error_out && error_capacity) {
		(void) snprintf(
				error_out,
				error_capacity,
				"-ERR unknown WebSocket stream option '%.64s'",
				name);
	}
	return MWS_OVERRIDE_UNKNOWN_KEY;
}

void mws_resolve_stream_audio_rates(
		mws_stream_options_t *options,
		bool global_sample_rate_configured)
{
	bool is_g711;

	if (!options) {
		return;
	}
	if (options->encoding != MWS_AUDIO_ENCODING_L16 &&
			options->encoding != MWS_AUDIO_ENCODING_MULAW &&
			options->encoding != MWS_AUDIO_ENCODING_ALAW) {
		options->encoding = MWS_AUDIO_ENCODING_L16;
	}
	if (options->inbound_channels != 1 && options->inbound_channels != 2) {
		options->inbound_channels = MWS_DEFAULT_INBOUND_CHANNELS;
	}
	is_g711 = options->encoding == MWS_AUDIO_ENCODING_MULAW ||
			options->encoding == MWS_AUDIO_ENCODING_ALAW;
	if (is_g711 && !options->sample_rate_overridden &&
			(options->encoding_overridden || !global_sample_rate_configured)) {
		options->target_sample_rate = MWS_DEFAULT_G711_SAMPLE_RATE;
	}
	if (options->outbound_sample_rate < MWS_MINIMUM_SAMPLE_RATE ||
			options->outbound_sample_rate > MWS_MAXIMUM_SAMPLE_RATE) {
		options->outbound_sample_rate = options->target_sample_rate;
	}
	if (options->inbound_sample_rate < MWS_MINIMUM_SAMPLE_RATE ||
			options->inbound_sample_rate > MWS_MAXIMUM_SAMPLE_RATE) {
		options->inbound_sample_rate = options->target_sample_rate;
	}
}
