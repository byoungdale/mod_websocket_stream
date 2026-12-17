#include "transport_timers.h"

#include <limits.h>
#include <string.h>

static int64_t add_duration_us(int64_t base_us, uint32_t duration_ms)
{
	int64_t duration_us = (int64_t) duration_ms * 1000;

	if (base_us > INT64_MAX - duration_us) {
		return INT64_MAX;
	}

	return base_us + duration_us;
}

void mws_deadline_add(int64_t *earliest_deadline_us, int64_t deadline_us)
{
	if (!earliest_deadline_us || deadline_us <= 0) {
		return;
	}

	if (*earliest_deadline_us <= 0 || deadline_us < *earliest_deadline_us) {
		*earliest_deadline_us = deadline_us;
	}
}

int mws_deadline_to_timeout_ms(
		int64_t now_us,
		int64_t earliest_deadline_us,
		int max_timeout_ms)
{
	uint64_t delta_us;
	uint64_t delta_ms;

	if (max_timeout_ms < 0) {
		max_timeout_ms = 0;
	}
	if (earliest_deadline_us <= 0) {
		return max_timeout_ms;
	}
	if (earliest_deadline_us <= now_us) {
		return 0;
	}

	delta_us = (uint64_t) earliest_deadline_us - (uint64_t) now_us;
	delta_ms = (delta_us / 1000U) + ((delta_us % 1000U) ? 1U : 0U);
	if (max_timeout_ms > 0 && delta_ms > (uint64_t) max_timeout_ms) {
		delta_ms = (uint64_t) max_timeout_ms;
	}
	if (delta_ms > (uint64_t) INT_MAX) {
		delta_ms = (uint64_t) INT_MAX;
	}

	return (int) delta_ms;
}

void mws_ws_keepalive_reset(
		mws_ws_keepalive_t *keepalive,
		uint32_t ping_interval_ms,
		uint32_t pong_timeout_ms)
{
	if (!keepalive) {
		return;
	}

	memset(keepalive, 0, sizeof(*keepalive));
	keepalive->ping_interval_ms = ping_interval_ms;
	keepalive->pong_timeout_ms = pong_timeout_ms;
}

void mws_ws_keepalive_on_open(
		mws_ws_keepalive_t *keepalive,
		int64_t now_us)
{
	if (!keepalive) {
		return;
	}

	keepalive->active = true;
	keepalive->last_activity_at_us = now_us;
	keepalive->ping_queued = false;
	keepalive->ping_pending = false;
	keepalive->pong_deadline_us = 0;
	if (keepalive->ping_interval_ms > 0) {
		keepalive->next_ping_at_us =
				add_duration_us(now_us, keepalive->ping_interval_ms);
	} else {
		keepalive->next_ping_at_us = 0;
	}
}

void mws_ws_keepalive_on_inbound_activity(
		mws_ws_keepalive_t *keepalive,
		int64_t now_us)
{
	if (!keepalive) {
		return;
	}

	keepalive->last_activity_at_us = now_us;
	keepalive->ping_queued = false;
	keepalive->ping_pending = false;
	keepalive->pong_deadline_us = 0;
	if (keepalive->active && keepalive->ping_interval_ms > 0) {
		keepalive->next_ping_at_us =
				add_duration_us(now_us, keepalive->ping_interval_ms);
	} else {
		keepalive->next_ping_at_us = 0;
	}
}

void mws_ws_keepalive_on_ping_sent(mws_ws_keepalive_t *keepalive)
{
	if (!keepalive) {
		return;
	}

	keepalive->ping_queued = false;
}

bool mws_ws_keepalive_ping_queued(const mws_ws_keepalive_t *keepalive)
{
	return keepalive ? keepalive->ping_queued : false;
}

mws_ws_keepalive_action_t mws_ws_keepalive_poll(
		mws_ws_keepalive_t *keepalive,
		int64_t now_us)
{
	if (!keepalive || !keepalive->active || !keepalive->ping_interval_ms) {
		return MWS_WS_KEEPALIVE_NONE;
	}

	if (keepalive->ping_pending) {
		if (now_us >= keepalive->pong_deadline_us) {
			return MWS_WS_KEEPALIVE_TIMED_OUT;
		}
		return MWS_WS_KEEPALIVE_NONE;
	}

	if (now_us >= keepalive->next_ping_at_us) {
		keepalive->ping_queued = true;
		keepalive->ping_pending = true;
		keepalive->next_ping_at_us = 0;
		keepalive->pong_deadline_us =
				add_duration_us(now_us, keepalive->pong_timeout_ms);
		return MWS_WS_KEEPALIVE_SEND_PING;
	}

	return MWS_WS_KEEPALIVE_NONE;
}

int64_t mws_ws_keepalive_next_deadline_us(
		const mws_ws_keepalive_t *keepalive)
{
	if (!keepalive || !keepalive->active || !keepalive->ping_interval_ms) {
		return 0;
	}

	if (keepalive->ping_pending) {
		return keepalive->pong_deadline_us;
	}

	return keepalive->next_ping_at_us;
}
